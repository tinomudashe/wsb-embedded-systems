"""GPS consent and coordinate-offset enforcement."""
from __future__ import annotations

import math

import pytest

from app.schemas import (
    DeviceConfig,
    DeviceConfigUpdate,
    gps_privacy_from_config,
    normalize_telemetry,
    offset_latlon,
    random_offset,
)

DEVICE = "cyd-priv"


def _msg(**gps_extra) -> dict:
    return {
        "device_id": DEVICE,
        "gps": {"fix": True, "lat": 54.3757, "lon": 18.5987, "alt": 30.0,
                "speed_kmh": 12.0, "course": 90.0, "sats": 8, "hdop": 1.0, **gps_extra},
        "env": {"temp_c": 21.0, "humidity": 40.0},
        "sys": {},
    }


def _priv(consent="accepted", enabled=False, north=0.0, east=0.0) -> dict:
    return {"consent": consent, "offset_enabled": enabled, "north_m": north, "east_m": east}


def test_defaults_are_pending_with_no_offset():
    cfg = DeviceConfig()
    assert cfg.gps_consent == "pending"
    assert cfg.gps_offset_enabled is False
    assert gps_privacy_from_config(None)["consent"] == "pending"
    assert gps_privacy_from_config({"gps_consent": "bogus"})["consent"] == "pending"


@pytest.mark.parametrize("consent", ["pending", "declined"])
def test_no_consent_strips_location_and_agps(consent):
    rec, _ = normalize_telemetry(_msg(), DEVICE, "http", gps_privacy=_priv(consent))
    assert rec["gps_fix"] == 0
    assert rec["lat"] is None and rec["lon"] is None
    assert rec["alt"] is None and rec["speed_kmh"] is None and rec["course"] is None
    assert rec["temp_c"] == 21.0  # environmental data is unaffected


def test_no_consent_blocks_synthetic_agps_fallback():
    msg = _msg()
    msg["gps"]["fix"] = False
    rec, _ = normalize_telemetry(msg, DEVICE, "http", gps_privacy=_priv("pending"))
    assert rec["gps_fix"] == 0 and rec["lat"] is None


def test_accepted_without_offset_is_exact():
    rec, _ = normalize_telemetry(_msg(), DEVICE, "http", gps_privacy=_priv())
    assert rec["lat"] == pytest.approx(54.3757) and rec["lon"] == pytest.approx(18.5987)


def test_offset_math_and_direction():
    rec, _ = normalize_telemetry(_msg(), DEVICE, "http",
                                 gps_privacy=_priv(enabled=True, north=500.0, east=-300.0))
    assert rec["lat"] == pytest.approx(54.3757 + 500 / 111320, abs=2e-6)
    expected_dlon = -300 / (111320 * math.cos(math.radians(54.3757)))
    assert rec["lon"] == pytest.approx(18.5987 + expected_dlon, abs=2e-6)


def test_no_double_offset_when_device_already_applied():
    rec, _ = normalize_telemetry(_msg(offset_applied=True), DEVICE, "mqtt",
                                 gps_privacy=_priv(enabled=True, north=500.0, east=500.0))
    assert rec["lat"] == pytest.approx(54.3757) and rec["lon"] == pytest.approx(18.5987)


def test_apply_offset_false_skips_server_shift():
    rec, _ = normalize_telemetry(_msg(), DEVICE, "upload", gps_privacy=_priv(enabled=True, north=900.0),
                                 apply_offset=False)
    assert rec["lat"] == pytest.approx(54.3757)


def test_offset_disabled_ignores_distances():
    rec, _ = normalize_telemetry(_msg(), DEVICE, "http", gps_privacy=_priv(enabled=False, north=900.0))
    assert rec["lat"] == pytest.approx(54.3757)


def test_no_privacy_argument_keeps_legacy_behaviour():
    rec, _ = normalize_telemetry(_msg(), DEVICE, "http")
    assert rec["lat"] == pytest.approx(54.3757)


def test_offset_latlon_clamps_poles_and_wraps_dateline():
    lat, _ = offset_latlon(89.9999, 0.0, 5000.0, 0.0)
    assert lat <= 90.0
    _, lon = offset_latlon(0.0, 179.9999, 0.0, 5000.0)
    assert -180.0 <= lon <= 180.0


def test_random_offset_stays_within_radius():
    for _ in range(50):
        n, e = random_offset(500.0)
        assert math.hypot(n, e) <= 500.1


def test_config_bounds():
    with pytest.raises(Exception):
        DeviceConfig(gps_offset_north_m=5001)
    with pytest.raises(Exception):
        DeviceConfigUpdate(gps_consent="maybe")
    assert DeviceConfigUpdate(gps_consent="accepted", gps_offset_east_m=-5000).gps_offset_east_m == -5000


# ---------------------------- API-level behaviour ----------------------------

def _device_headers(device_id: str, key: str) -> dict:
    return {"X-Device-Id": device_id, "X-Device-Key": key}


def test_device_gps_consent_endpoint_updates_config(client):
    from app import store

    key = store.create_device("cyd-consent", "Consent Test")
    h = _device_headers("cyd-consent", key)

    # Before any decision the device config defaults to pending.
    assert store.gps_privacy("cyd-consent")["consent"] == "pending"

    r = client.post("/api/device/gps-consent", headers=h,
                    json={"consent": "accepted", "offset_enabled": True, "north_m": 300, "east_m": -120})
    assert r.status_code == 200, r.text
    assert r.json()["version"] >= 1

    cfg = client.get("/api/device/config", headers=h).json()
    assert cfg["gps_consent"] == "accepted"
    assert cfg["gps_offset_enabled"] is True
    assert cfg["gps_offset_north_m"] == 300 and cfg["gps_offset_east_m"] == -120

    # Declining clears any offset and blocks location again.
    r = client.post("/api/device/gps-consent", headers=h, json={"consent": "declined", "north_m": 50})
    assert r.status_code == 200
    priv = store.gps_privacy("cyd-consent")
    assert priv["consent"] == "declined" and priv["offset_enabled"] is False and priv["north_m"] == 0.0


def test_device_gps_consent_requires_device_auth_and_valid_body(client):
    from app import store

    key = store.create_device("cyd-consent2", "Consent Test 2")
    assert client.post("/api/device/gps-consent", json={"consent": "accepted"}).status_code in (401, 403)
    h = _device_headers("cyd-consent2", key)
    assert client.post("/api/device/gps-consent", headers=h, json={"consent": "maybe"}).status_code == 422
    assert client.post("/api/device/gps-consent", headers=h,
                       json={"consent": "accepted", "north_m": 99999}).status_code == 422


def test_ingest_respects_consent_and_applies_offset(client):
    from app import store

    key = store.create_device("cyd-ingest", "Ingest Test")
    h = _device_headers("cyd-ingest", key)
    msg = _msg()
    msg["device_id"] = "cyd-ingest"

    # pending: environmental data stored, location dropped
    assert client.post("/api/ingest", headers=h, json=msg).status_code == 200
    row = store.latest_telemetry("cyd-ingest")
    assert row["gps_fix"] == 0 and row["lat"] is None and row["temp_c"] == 21.0

    # accepted with offset: server shifts coordinates
    client.post("/api/device/gps-consent", headers=h,
                json={"consent": "accepted", "offset_enabled": True, "north_m": 1000, "east_m": 0})
    msg2 = _msg()
    msg2["device_id"] = "cyd-ingest"
    msg2["seq"] = 2
    assert client.post("/api/ingest", headers=h, json=msg2).status_code == 200
    row = store.latest_telemetry("cyd-ingest")
    assert row["lat"] == pytest.approx(54.3757 + 1000 / 111320, abs=2e-6)
