"""Server-side map provider configuration & reverse geocoding.

Supports:
  1. Mapbox Satellite Streets (`MAPBOX_ACCESS_TOKEN`, primary when configured)
     + Mapbox Geocoding API v6 reverse lookup.
  2. Google Maps Platform (`GOOGLE_MAPS_API_KEY`, server-side only)
     - Map Tiles API proxy (when billing + Map Tiles API are active)
     - Places API (New) nearby lookup (works with Maps Demo Key)
  3. Zero-key automatic fallback:
     - Esri World Imagery satellite tiles (client-side via MapLibre)
     - OpenStreetMap Nominatim reverse geocoding (rate-limited & cached)
"""
from __future__ import annotations

import json
import logging
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from collections import OrderedDict
from typing import Any

from . import config

log = logging.getLogger("wsb.maps")

ESRI_TILE_URL = (
    "https://server.arcgisonline.com/ArcGIS/rest/services/"
    "World_Imagery/MapServer/tile/{z}/{y}/{x}"
)
MAPBOX_RASTER_TILE_URL = (
    "https://api.mapbox.com/styles/v1/mapbox/satellite-streets-v12/tiles/256/"
    "{z}/{x}/{y}@2x?access_token="
)
MAPBOX_GEOCODE_URL = "https://api.mapbox.com/search/geocode/v6/reverse"
GOOGLE_SESSION_URL = "https://tile.googleapis.com/v1/createSession"
GOOGLE_TILE_URL = "https://tile.googleapis.com/v1/2dtiles/{z}/{x}/{y}"
GOOGLE_PLACES_NEARBY_URL = "https://places.googleapis.com/v1/places:searchNearby"
NOMINATIM_URL = "https://nominatim.openstreetmap.org/reverse"

_RETRY_COOLDOWN_SEC = 60.0
_TILE_CACHE_MAX = 256
_GEOCODE_CACHE_MAX = 512
_GEOCODE_TTL_SEC = 24 * 3600.0
_NOMINATIM_MIN_INTERVAL_SEC = 1.1

_lock = threading.Lock()
_tile_session: str | None = None
_tile_session_expiry: float = 0.0
_tile_retry_after: float = 0.0
_tile_error: str = ""

_mapbox_geo_retry_after: float = 0.0
_google_places_retry_after: float = 0.0
_last_nominatim_ts: float = 0.0

_tile_cache: OrderedDict[tuple[int, int, int], tuple[bytes, str]] = OrderedDict()
_geocode_cache: OrderedDict[tuple[float, float], tuple[float, dict[str, Any]]] = OrderedDict()


def _mapbox_token() -> str:
    return (config.MAPBOX_ACCESS_TOKEN or "").strip()


def _google_key() -> str:
    return (config.GOOGLE_MAPS_API_KEY or "").strip()


def reset_state() -> None:
    """Clear cached sessions, tiles, and geocode results (used by tests)."""
    global _tile_session, _tile_session_expiry, _tile_retry_after, _tile_error
    global _mapbox_geo_retry_after, _google_places_retry_after, _last_nominatim_ts
    with _lock:
        _tile_session = None
        _tile_session_expiry = 0.0
        _tile_retry_after = 0.0
        _tile_error = ""
        _mapbox_geo_retry_after = 0.0
        _google_places_retry_after = 0.0
        _last_nominatim_ts = 0.0
        _tile_cache.clear()
        _geocode_cache.clear()


def _extract_error_reason(raw_body: str, fallback: str) -> str:
    try:
        parsed = json.loads(raw_body)
        if isinstance(parsed, dict):
            if isinstance(parsed.get("error"), dict) and parsed["error"].get("message"):
                return str(parsed["error"]["message"])
            if parsed.get("message"):
                return str(parsed["message"])
    except Exception:
        pass
    return fallback


def _ensure_tile_session() -> tuple[str | None, str]:
    """Return a valid Google Map Tiles session token or (None, reason)."""
    global _tile_session, _tile_session_expiry, _tile_retry_after, _tile_error

    key = _google_key()
    if not key:
        return None, "GOOGLE_MAPS_API_KEY not configured"

    now = time.time()
    with _lock:
        if _tile_session and now < _tile_session_expiry - 300:
            return _tile_session, ""
        if now < _tile_retry_after:
            return None, _tile_error or "Google Map Tiles API unavailable"

    payload = json.dumps({
        "mapType": "satellite",
        "language": "en-US",
        "region": "PL",
        "layerTypes": ["layerRoadmap"],
    }).encode("utf-8")
    url = f"{GOOGLE_SESSION_URL}?key={urllib.parse.quote(key, safe='')}"
    req = urllib.request.Request(
        url,
        data=payload,
        headers={"Content-Type": "application/json"},
        method="POST",
    )
    try:
        with urllib.request.urlopen(req, timeout=8) as resp:
            body = json.loads(resp.read().decode("utf-8"))
        token = str(body.get("session") or "").strip()
        expiry = float(body.get("expiry") or (time.time() + 3600))
        if not token:
            raise ValueError("missing session token in Google response")
        with _lock:
            _tile_session = token
            _tile_session_expiry = expiry
            _tile_retry_after = 0.0
            _tile_error = ""
        log.info("Google Map Tiles session acquired (expires %d)", int(expiry))
        return token, ""
    except urllib.error.HTTPError as exc:
        detail = ""
        try:
            detail = exc.read().decode("utf-8", errors="replace")
        except Exception:
            pass
        reason = _extract_error_reason(detail, f"HTTP {exc.code}")
        with _lock:
            _tile_session = None
            _tile_session_expiry = 0.0
            _tile_retry_after = time.time() + _RETRY_COOLDOWN_SEC
            _tile_error = reason
        log.warning("Google Map Tiles session unavailable: %s", reason)
        return None, reason
    except Exception as exc:
        reason = str(exc) or "network error"
        with _lock:
            _tile_retry_after = time.time() + _RETRY_COOLDOWN_SEC
            _tile_error = reason
        log.warning("Google Map Tiles session error: %s", reason)
        return None, reason


def get_map_status() -> dict[str, Any]:
    """Return active satellite map provider configuration for authenticated UI."""
    mb_token = _mapbox_token()
    if mb_token:
        # Mapbox Static Tiles API: satellite-streets imagery as plain raster tiles,
        # rendered by MapLibre (no mapbox-gl worker / WASM required).
        return {
            "provider": "mapbox-satellite",
            "label": "Mapbox Satellite",
            "google_tiles": False,
            "tile_url": MAPBOX_RASTER_TILE_URL + urllib.parse.quote(mb_token, safe=""),
            "attribution": "© Mapbox © OpenStreetMap © Maxar",
            "notice": "",
        }

    if _google_key():
        session, reason = _ensure_tile_session()
        if session:
            return {
                "provider": "google-hybrid",
                "label": "Google Satellite",
                "google_tiles": True,
                "tile_url": "/api/maps/tiles/{z}/{x}/{y}",
                "attribution": "Imagery © Google",
                "notice": "",
            }
        return {
            "provider": "esri-satellite",
            "label": "Satellite",
            "google_tiles": False,
            "tile_url": ESRI_TILE_URL,
            "attribution": "Tiles © Esri",
            "notice": reason,
        }

    return {
        "provider": "esri-satellite",
        "label": "Satellite",
        "google_tiles": False,
        "tile_url": ESRI_TILE_URL,
        "attribution": "Tiles © Esri",
        "notice": "",
    }


def fetch_google_tile(z: int, x: int, y: int) -> tuple[bytes, str] | None:
    """Fetch a 256px hybrid Google satellite tile via cached session."""
    key = _google_key()
    if not key:
        return None

    cache_key = (z, x, y)
    with _lock:
        cached = _tile_cache.get(cache_key)
        if cached is not None:
            _tile_cache.move_to_end(cache_key)
            return cached

    session, _ = _ensure_tile_session()
    if not session:
        return None

    url = (
        GOOGLE_TILE_URL.format(z=z, x=x, y=y)
        + f"?session={urllib.parse.quote(session, safe='')}"
        + f"&key={urllib.parse.quote(key, safe='')}"
    )
    req = urllib.request.Request(url, method="GET")
    try:
        with urllib.request.urlopen(req, timeout=8) as resp:
            data = resp.read()
            ctype = resp.headers.get("Content-Type", "image/jpeg").split(";")[0].strip()
        with _lock:
            _tile_cache[cache_key] = (data, ctype)
            _tile_cache.move_to_end(cache_key)
            while len(_tile_cache) > _TILE_CACHE_MAX:
                _tile_cache.popitem(last=False)
        return data, ctype
    except urllib.error.HTTPError as exc:
        if exc.code in (400, 401, 403):
            with _lock:
                global _tile_session, _tile_session_expiry
                _tile_session = None
                _tile_session_expiry = 0.0
        log.warning("Google tile (%d/%d/%d) failed: HTTP %s", z, x, y, exc.code)
        return None
    except Exception as exc:
        log.warning("Google tile (%d/%d/%d) error: %s", z, x, y, exc)
        return None


def _try_mapbox_geocode(lat: float, lon: float) -> dict[str, Any] | None:
    global _mapbox_geo_retry_after

    token = _mapbox_token()
    if not token or time.time() < _mapbox_geo_retry_after:
        return None

    url = (
        f"{MAPBOX_GEOCODE_URL}?longitude={lon:.5f}&latitude={lat:.5f}"
        f"&language=en&limit=1&access_token={urllib.parse.quote(token, safe='')}"
    )
    try:
        with urllib.request.urlopen(url, timeout=6) as resp:
            body = json.loads(resp.read().decode("utf-8"))
        feats = body.get("features") or []
        if not feats:
            return None
        props = feats[0].get("properties") or {}
        ctx = props.get("context") or {}
        name = str(props.get("name") or "").strip()
        full_addr = str(props.get("full_address") or props.get("place_formatted") or name).strip()
        city = str((ctx.get("place") or {}).get("name") or "").strip()
        country = str((ctx.get("country") or {}).get("name") or "").strip()
        short_parts = [p for p in (name, city) if p]
        short_label = ", ".join(dict.fromkeys(short_parts)) if short_parts else full_addr
        if not short_label:
            return None
        with _lock:
            _mapbox_geo_retry_after = 0.0
        return {
            "address": full_addr or short_label,
            "short": short_label,
            "city": city,
            "country": country,
            "provider": "mapbox",
        }
    except Exception as exc:
        with _lock:
            _mapbox_geo_retry_after = time.time() + _RETRY_COOLDOWN_SEC
        log.warning("Mapbox reverse geocode failed: %s", exc)
        return None


def _try_google_places_nearby(lat: float, lon: float) -> dict[str, Any] | None:
    """Resolve nearby address via Google Places API (New) — works on Maps Demo Keys."""
    global _google_places_retry_after

    key = _google_key()
    if not key or time.time() < _google_places_retry_after:
        return None

    payload = json.dumps({
        "maxResultCount": 1,
        "rankPreference": "DISTANCE",
        "languageCode": "en",
        "locationRestriction": {
            "circle": {
                "center": {"latitude": lat, "longitude": lon},
                "radius": 200.0,
            }
        },
    }).encode("utf-8")
    req = urllib.request.Request(
        GOOGLE_PLACES_NEARBY_URL,
        data=payload,
        headers={
            "Content-Type": "application/json",
            "X-Goog-Api-Key": key,
            "X-Goog-FieldMask": "places.displayName,places.formattedAddress,places.shortFormattedAddress",
        },
        method="POST",
    )
    try:
        with urllib.request.urlopen(req, timeout=6) as resp:
            body = json.loads(resp.read().decode("utf-8"))
        places = body.get("places") or []
        if not places:
            return None
        top = places[0]
        short_addr = str(top.get("shortFormattedAddress") or "").strip()
        full_addr = str(top.get("formattedAddress") or short_addr).strip()
        if not short_addr and not full_addr:
            return None
        with _lock:
            _google_places_retry_after = 0.0
        return {
            "address": full_addr or short_addr,
            "short": short_addr or full_addr,
            "city": "",
            "country": "",
            "provider": "google-places",
        }
    except Exception as exc:
        with _lock:
            _google_places_retry_after = time.time() + _RETRY_COOLDOWN_SEC
        log.warning("Google Places nearby lookup failed: %s", exc)
        return None


def _try_nominatim_geocode(lat: float, lon: float) -> dict[str, Any] | None:
    global _last_nominatim_ts
    with _lock:
        wait = _NOMINATIM_MIN_INTERVAL_SEC - (time.time() - _last_nominatim_ts)
    if wait > 0:
        time.sleep(min(wait, _NOMINATIM_MIN_INTERVAL_SEC))

    url = (
        f"{NOMINATIM_URL}?format=jsonv2&lat={lat:.5f}&lon={lon:.5f}"
        "&zoom=17&addressdetails=1&accept-language=en"
    )
    req = urllib.request.Request(
        url,
        headers={"User-Agent": "WSB-Merito-ESP32-Telemetry/1.0 (academic-demo)"},
        method="GET",
    )
    try:
        with _lock:
            _last_nominatim_ts = time.time()
        with urllib.request.urlopen(req, timeout=6) as resp:
            body = json.loads(resp.read().decode("utf-8"))
        addr = body.get("address") or {}
        road = str(addr.get("road") or addr.get("pedestrian") or addr.get("footway") or "").strip()
        house = str(addr.get("house_number") or "").strip()
        suburb = str(addr.get("suburb") or addr.get("neighbourhood") or addr.get("quarter") or "").strip()
        city = str(
            addr.get("city")
            or addr.get("town")
            or addr.get("village")
            or addr.get("municipality")
            or ""
        ).strip()
        country = str(addr.get("country") or "").strip()
        street = " ".join(part for part in (road, house) if part).strip()
        short_parts = [p for p in (street or suburb, city) if p]
        formatted = str(body.get("display_name") or "").strip()
        short_label = ", ".join(short_parts) if short_parts else formatted
        if not short_label:
            return None
        return {
            "address": formatted or short_label,
            "short": short_label,
            "city": city,
            "country": country,
            "provider": "osm",
        }
    except Exception as exc:
        log.warning("Nominatim reverse geocode failed: %s", exc)
        return None


def reverse_geocode(lat: float, lon: float) -> dict[str, Any]:
    """Resolve (lat, lon) to a human-readable street/city address with caching."""
    cache_key = (round(lat, 4), round(lon, 4))
    now = time.time()
    with _lock:
        cached = _geocode_cache.get(cache_key)
        if cached is not None and now - cached[0] < _GEOCODE_TTL_SEC:
            _geocode_cache.move_to_end(cache_key)
            return cached[1]

    result = (
        _try_mapbox_geocode(lat, lon)
        or _try_google_places_nearby(lat, lon)
        or _try_nominatim_geocode(lat, lon)
    )
    if result is None:
        return {
            "address": "",
            "short": "",
            "city": "",
            "country": "",
            "provider": "none",
        }

    with _lock:
        _geocode_cache[cache_key] = (now, result)
        _geocode_cache.move_to_end(cache_key)
        while len(_geocode_cache) > _GEOCODE_CACHE_MAX:
            _geocode_cache.popitem(last=False)
    return result
