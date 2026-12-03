import React, { useEffect, useMemo, useRef, useState } from 'react';
import Map, { AttributionControl, Layer, Marker, Source } from 'react-map-gl/maplibre';
import * as maplibregl from 'maplibre-gl';
// MapLibre v6 derives its worker URL from import.meta.url, which points at the
// bundled chunk after a Vite build. Emit the worker as an asset and set the URL.
import maplibreWorkerUrl from 'maplibre-gl/dist/maplibre-gl-worker.mjs?url';
import 'maplibre-gl/dist/maplibre-gl.css';
import Icon from './Icon';
import { fmt } from './MetricCards';

maplibregl.setWorkerUrl(maplibreWorkerUrl);

const ESRI_TILE_URL =
  'https://server.arcgisonline.com/ArcGIS/rest/services/World_Imagery/MapServer/tile/{z}/{y}/{x}';

function buildSatelliteStyle(tileUrl, attribution) {
  const resolvedUrl =
    tileUrl && tileUrl.startsWith('/') && typeof window !== 'undefined'
      ? `${window.location.origin}${tileUrl}`
      : tileUrl || ESRI_TILE_URL;
  return {
    version: 8,
    sources: {
      sat: {
        type: 'raster',
        tiles: [resolvedUrl],
        tileSize: 256,
        attribution: attribution || 'Tiles © Esri',
      },
    },
    layers: [{ id: 'wsb-sat-layer', type: 'raster', source: 'sat' }],
  };
}

const TRACK_LINE_LAYER = {
  id: 'wsb-track-line',
  type: 'line',
  layout: { 'line-join': 'round', 'line-cap': 'round' },
  paint: { 'line-color': '#0066ff', 'line-width': 3.5, 'line-opacity': 0.95 },
};

const ACCURACY_FILL_LAYER = {
  id: 'wsb-accuracy-fill',
  type: 'fill',
  paint: { 'fill-color': '#0066ff', 'fill-opacity': 0.14 },
};

const ACCURACY_OUTLINE_LAYER = {
  id: 'wsb-accuracy-outline',
  type: 'line',
  paint: { 'line-color': '#0066ff', 'line-width': 1.5, 'line-dasharray': [2, 2] },
};

const RIDE_CASING_LAYER = {
  id: 'wsb-ride-casing',
  type: 'line',
  layout: { 'line-join': 'round', 'line-cap': 'round' },
  paint: { 'line-color': '#ffffff', 'line-width': 6, 'line-opacity': 0.92 },
};

const RIDE_LINE_LAYER = {
  id: 'wsb-ride-line',
  type: 'line',
  layout: { 'line-join': 'round', 'line-cap': 'round' },
  paint: { 'line-color': '#0066ff', 'line-width': 3.5, 'line-opacity': 0.98 },
};

/** Generate a 64-vertex GeoJSON polygon circle around [lon, lat] with radiusMeters */
function createGeoJSONCircle(lon, lat, radiusMeters, points = 64) {
  if (lon === null || lat === null || lon === undefined || lat === undefined) {
    return { type: 'FeatureCollection', features: [] };
  }
  const km = radiusMeters / 1000;
  const ret = [];
  const distanceX = km / (111.32 * Math.cos((lat * Math.PI) / 180));
  const distanceY = km / 110.574;
  for (let i = 0; i < points; i++) {
    const theta = (i / points) * (2 * Math.PI);
    const x = distanceX * Math.cos(theta);
    const y = distanceY * Math.sin(theta);
    ret.push([lon + x, lat + y]);
  }
  ret.push(ret[0]);
  return {
    type: 'FeatureCollection',
    features: [
      {
        type: 'Feature',
        geometry: { type: 'Polygon', coordinates: [ret] },
      },
    ],
  };
}

/**
 * Interactive GPS Satellite Map powered by react-map-gl (MapLibre GL, Esri World Imagery).
 */
export default function InteractiveMap({
  latest,
  lastFix,
  track,
  selectedRide = null,
  onClearSelectedRide = null,
  tall = false,
  deviceId,
  gpsConsent = 'accepted',
  gpsOffsetLabel = '',
  onOpenPrivacy = null,
}) {
  const mapRef = useRef(null);
  const hasCenteredRef = useRef(false);

  const [follow, setFollow] = useState(true);
  const [is3D, setIs3D] = useState(false);
  const [expanded, setExpanded] = useState(false);
  const [showPopup, setShowPopup] = useState(true);
  const [mapLoaded, setMapLoaded] = useState(false);
  const [statusReady, setStatusReady] = useState(false);
  const [mapStatus, setMapStatus] = useState({
    provider: 'esri-satellite',
    google_tiles: false,
    label: 'Satellite',
    tile_url: ESRI_TILE_URL,
    attribution: 'Tiles © Esri',
  });
  const [fixAddress, setFixAddress] = useState(null);

  useEffect(() => {
    let cancelled = false;
    fetch('/api/maps/status', { credentials: 'same-origin' })
      .then((res) => (res.ok ? res.json() : null))
      .then((data) => {
        if (!cancelled && data && data.tile_url) {
          setMapStatus((prev) => ({ ...prev, ...data }));
        }
      })
      .catch(() => { })
      .finally(() => {
        if (!cancelled) setStatusReady(true);
      });
    return () => {
      cancelled = true;
    };
  }, []);

  const mapStyle = useMemo(
    () => buildSatelliteStyle(mapStatus.tile_url, mapStatus.attribution),
    [mapStatus.tile_url, mapStatus.attribution]
  );

  const transformRequest = useMemo(() => {
    const origin = typeof window !== 'undefined' ? window.location.origin : '';
    return (url) => {
      if (origin && url.startsWith(origin)) {
        return { url, credentials: 'include' };
      }
      return { url };
    };
  }, []);

  const fix = useMemo(() => {
    if (latest?.gps_fix && latest.lat !== null && latest.lon !== null) {
      return {
        lat: latest.lat,
        lon: latest.lon,
        alt: latest.alt,
        speed_kmh: latest.speed_kmh,
        course: latest.course,
        sats: latest.sats,
        hdop: latest.hdop,
        ts: latest.ts,
        live: true,
      };
    }
    if (lastFix && lastFix.lat !== null && lastFix.lon !== null) {
      return { ...lastFix, live: false };
    }
    if (track?.length) {
      const last = track[track.length - 1];
      return { ...last, live: false };
    }
    return null;
  }, [latest, lastFix, track]);

  const trackGeoJSON = useMemo(
    () => ({
      type: 'FeatureCollection',
      features:
        track && track.length > 1
          ? [
            {
              type: 'Feature',
              geometry: {
                type: 'LineString',
                coordinates: track
                  .filter((p) => p && p.lon !== null && p.lat !== null)
                  .map((p) => [p.lon, p.lat]),
              },
            },
          ]
          : [],
    }),
    [track]
  );

  const isStationSession = selectedRide?.kind === 'station';

  const rideCoords = useMemo(() => {
    if (!selectedRide?.track?.length) return [];
    return selectedRide.track
      .filter((p) => p && p.lon !== null && p.lat !== null)
      .map((p) => [p.lon, p.lat]);
  }, [selectedRide]);

  const stationCenter = useMemo(() => {
    if (!isStationSession || rideCoords.length === 0) return null;
    let sumLon = 0;
    let sumLat = 0;
    for (const [lon, lat] of rideCoords) {
      sumLon += lon;
      sumLat += lat;
    }
    return [sumLon / rideCoords.length, sumLat / rideCoords.length];
  }, [isStationSession, rideCoords]);

  const rideTrackGeoJSON = useMemo(
    () => ({
      type: 'FeatureCollection',
      features:
        !isStationSession && rideCoords.length > 1
          ? [
            {
              type: 'Feature',
              geometry: {
                type: 'LineString',
                coordinates: rideCoords,
              },
            },
          ]
          : [],
    }),
    [isStationSession, rideCoords]
  );

  const circleGeoJSON = useMemo(() => {
    if (!fix) return { type: 'FeatureCollection', features: [] };
    const radiusMeters = Math.max(6, (fix.hdop || 1.5) * 5);
    return createGeoJSONCircle(fix.lon, fix.lat, radiusMeters);
  }, [fix]);

  useEffect(() => {
    hasCenteredRef.current = false;
  }, [deviceId]);

  const fixGeoKey = fix ? `${fix.lat.toFixed(4)},${fix.lon.toFixed(4)}` : '';

  useEffect(() => {
    if (!fixGeoKey) {
      setFixAddress(null);
      return;
    }
    const [latStr, lonStr] = fixGeoKey.split(',');
    let cancelled = false;
    fetch(`/api/maps/geocode?lat=${encodeURIComponent(latStr)}&lon=${encodeURIComponent(lonStr)}`, {
      credentials: 'same-origin',
    })
      .then((res) => (res.ok ? res.json() : null))
      .then((data) => {
        if (!cancelled) {
          setFixAddress(data && data.short ? data : null);
        }
      })
      .catch(() => { });
    return () => {
      cancelled = true;
    };
  }, [fixGeoKey]);

  useEffect(() => {
    const map = mapRef.current;
    if (!map || !mapLoaded || !fix || rideCoords.length > 0) return;

    if (!hasCenteredRef.current) {
      hasCenteredRef.current = true;
      map.jumpTo({ center: [fix.lon, fix.lat], zoom: 15.5 });
    } else if (follow) {
      map.easeTo({ center: [fix.lon, fix.lat], duration: 650 });
    }
  }, [fix, follow, mapLoaded, rideCoords.length]);

  useEffect(() => {
    const map = mapRef.current;
    if (!map || !mapLoaded || rideCoords.length === 0) return;
    if (isStationSession && stationCenter) {
      map.flyTo({ center: stationCenter, zoom: 16.5, duration: 650 });
      return;
    }
    if (rideCoords.length === 1) {
      map.flyTo({ center: rideCoords[0], zoom: 15.5, duration: 650 });
      return;
    }
    let minLon = rideCoords[0][0];
    let maxLon = rideCoords[0][0];
    let minLat = rideCoords[0][1];
    let maxLat = rideCoords[0][1];
    for (const [lon, lat] of rideCoords) {
      if (lon < minLon) minLon = lon;
      if (lon > maxLon) maxLon = lon;
      if (lat < minLat) minLat = lat;
      if (lat > maxLat) maxLat = lat;
    }
    map.fitBounds(
      [
        [minLon, minLat],
        [maxLon, maxLat],
      ],
      { padding: 48, duration: 650, maxZoom: 16.5 }
    );
  }, [selectedRide?.id, selectedRide?.kind, isStationSession, stationCenter, rideCoords, mapLoaded]);

  useEffect(() => {
    const map = mapRef.current;
    if (!map) return;
    const t = setTimeout(() => map.resize(), 60);
    return () => clearTimeout(t);
  }, [expanded, tall]);

  function handleRecenter() {
    const map = mapRef.current;
    if (!map) return;
    if (isStationSession && stationCenter) {
      map.flyTo({ center: stationCenter, zoom: 16.5, duration: 650 });
      return;
    }
    if (rideCoords.length > 1) {
      let minLon = rideCoords[0][0];
      let maxLon = rideCoords[0][0];
      let minLat = rideCoords[0][1];
      let maxLat = rideCoords[0][1];
      for (const [lon, lat] of rideCoords) {
        if (lon < minLon) minLon = lon;
        if (lon > maxLon) maxLon = lon;
        if (lat < minLat) minLat = lat;
        if (lat > maxLat) maxLat = lat;
      }
      map.fitBounds(
        [
          [minLon, minLat],
          [maxLon, maxLat],
        ],
        { padding: 48, duration: 650, maxZoom: 16.5 }
      );
      return;
    }
    if (!fix) return;
    map.flyTo({
      center: [fix.lon, fix.lat],
      zoom: Math.max(map.getZoom(), 15.5),
      duration: 700,
    });
  }

  function handleToggle3D() {
    const next = !is3D;
    setIs3D(next);
    if (mapRef.current) {
      mapRef.current.easeTo({
        pitch: next ? 52 : 0,
        bearing: next ? -15 : 0,
        duration: 500,
      });
    }
  }

  function handleZoom(delta) {
    if (!mapRef.current) return;
    mapRef.current.zoomTo(mapRef.current.getZoom() + delta, { duration: 250 });
  }

  const rideStart = isStationSession
    ? stationCenter
    : rideCoords.length > 0
      ? rideCoords[0]
      : null;
  const rideEnd = !isStationSession && rideCoords.length > 1 ? rideCoords[rideCoords.length - 1] : null;
  const sessionTitle = selectedRide ? selectedRide.label || selectedRide.filename : '';

  const initialViewState = useMemo(
    () => ({
      longitude: fix ? fix.lon : 18.5989,
      latitude: fix ? fix.lat : 54.3757,
      zoom: fix ? 16 : 6,
      pitch: 0,
      bearing: 0,
    }),
    // Only capture the initial center when the map instance mounts
    // eslint-disable-next-line react-hooks/exhaustive-deps
    [statusReady]
  );

  return (
    <article className={`card panel mapcn-panel ${expanded ? 'mapcn-expanded' : ''}`}>
      <header className="panel-head">
        <h2>
          <Icon name="map-marker-track" />{' '}
          {selectedRide
            ? `${isStationSession ? 'Station Location' : 'Ride Track'}: ${sessionTitle}`
            : 'GPS Location & Trajectory'}
        </h2>

        <span className="mono muted small mapcn-coords-pill">
          <Icon name="marker" />
          {selectedRide && rideCoords.length > 0
            ? isStationSession && stationCenter
              ? `Station · ${stationCenter[1].toFixed(5)}, ${stationCenter[0].toFixed(5)}`
              : `${rideCoords.length} recorded pts`
            : fix
              ? `${fix.lat.toFixed(6)}, ${fix.lon.toFixed(6)}`
              : 'Waiting for GPS fix'}
        </span>

        <span className="mapcn-sat-badge" title={mapStatus.attribution || 'Satellite imagery'}>
          <Icon name="globe" />
          <span>{mapStatus.label || 'Satellite'}</span>
        </span>
      </header>

      {gpsConsent !== 'accepted' ? (
        <div className="gps-notice" role="status">
          <Icon name="marker" />
          <span>
            GPS tracking is {gpsConsent === 'declined' ? 'declined' : 'not enabled'} for this unit, so no
            location is recorded or shown.
          </span>
          {onOpenPrivacy && (
            <button type="button" className="btn" onClick={onOpenPrivacy}>
              GPS privacy settings
            </button>
          )}
        </div>
      ) : (
        gpsOffsetLabel && (
          <div className="gps-notice" role="status">
            <Icon name="marker" />
            <span>Location offset active ({gpsOffsetLabel}). Map positions are intentionally shifted.</span>
            {onOpenPrivacy && (
              <button type="button" className="btn" onClick={onOpenPrivacy}>
                Change
              </button>
            )}
          </div>
        )
      )}

      <div className="mapcn-stage">
        <div className={`map-box ${tall ? 'map-box-tall' : ''}`}>
          {statusReady && (
            <Map
              ref={mapRef}
              initialViewState={initialViewState}
              mapLib={maplibregl}
              mapStyle={mapStyle}
              transformRequest={transformRequest}
              attributionControl={false}
              style={{ width: '100%', height: '100%' }}
              onLoad={() => setMapLoaded(true)}
            >
              <AttributionControl compact position="bottom-right" />

              <Source id="wsb-accuracy" type="geojson" data={circleGeoJSON}>
                <Layer {...ACCURACY_FILL_LAYER} />
                <Layer {...ACCURACY_OUTLINE_LAYER} />
              </Source>

              <Source id="wsb-track" type="geojson" data={trackGeoJSON}>
                <Layer {...TRACK_LINE_LAYER} />
              </Source>

              <Source id="wsb-ride-track" type="geojson" data={rideTrackGeoJSON}>
                <Layer {...RIDE_CASING_LAYER} />
                <Layer {...RIDE_LINE_LAYER} />
              </Source>

              {fix && (
                <Marker longitude={fix.lon} latitude={fix.lat} anchor="center">
                  <button
                    type="button"
                    className="mapcn-pin"
                    aria-label="ESP32 GPS Marker"
                    onClick={(e) => {
                      e.stopPropagation();
                      setShowPopup((v) => !v);
                    }}
                  >
                    <span className="mapcn-pin-core" />
                  </button>
                </Marker>
              )}

              {rideStart && (
                <Marker longitude={rideStart[0]} latitude={rideStart[1]} anchor="center">
                  <span className="mapcn-ride-dot mapcn-ride-start" title="Ride start" />
                </Marker>
              )}

              {rideEnd && (
                <Marker longitude={rideEnd[0]} latitude={rideEnd[1]} anchor="center">
                  <span className="mapcn-ride-dot mapcn-ride-end" title="Ride end" />
                </Marker>
              )}
            </Map>
          )}
        </div>

        <div className="mapcn-controls">
          <button
            type="button"
            className={`mapcn-ctrl-btn ${follow ? 'active' : ''}`}
            onClick={() => setFollow((v) => !v)}
            title="Auto-follow live GPS updates"
          >
            Follow
          </button>
          <button
            type="button"
            className="mapcn-ctrl-btn"
            onClick={handleRecenter}
            disabled={!fix && rideCoords.length === 0}
            title="Center on current GPS fix or ride track"
          >
            Center
          </button>
          <button
            type="button"
            className={`mapcn-ctrl-btn ${is3D ? 'active' : ''}`}
            onClick={handleToggle3D}
            title="Toggle 3D perspective pitch"
          >
            3D
          </button>
          <button
            type="button"
            className="mapcn-ctrl-btn"
            onClick={() => handleZoom(1)}
            title="Zoom in"
          >
            +
          </button>
          <button
            type="button"
            className="mapcn-ctrl-btn"
            onClick={() => handleZoom(-1)}
            title="Zoom out"
          >
            -
          </button>
          <button
            type="button"
            className="mapcn-ctrl-btn"
            onClick={() => setExpanded((v) => !v)}
            title={expanded ? 'Exit full screen' : 'Expand map'}
          >
            {expanded ? 'Collapse' : 'Expand'}
          </button>
          {selectedRide && onClearSelectedRide && (
            <button
              type="button"
              className="mapcn-ctrl-btn"
              onClick={onClearSelectedRide}
              title="Return map to live telemetry track"
            >
              Show Live Fix
            </button>
          )}
        </div>

        {fix && showPopup && (
          <div className="mapcn-popup" role="dialog" aria-label="Telemetry marker details">
            <div className="mapcn-popup-head">
              <span className={`mapcn-status-dot ${fix.live ? 'live' : 'cached'}`} />
              <strong>{deviceId}</strong>
              <span className="muted small">
                {fix.live ? 'Live 3D Fix' : 'Last Known Fix'}
              </span>
              <button
                type="button"
                className="mapcn-popup-close"
                onClick={() => setShowPopup(false)}
                aria-label="Close popup"
              >
                Close
              </button>
            </div>
            <div className="mapcn-popup-grid">
              {fixAddress?.short && (
                <div className="mapcn-popup-address">
                  <span className="muted">Location</span>
                  <strong title={fixAddress.address || fixAddress.short}>{fixAddress.short}</strong>
                </div>
              )}
              <div>
                <span className="muted">Coordinates</span>
                <strong className="mono">
                  {fix.lat.toFixed(5)}, {fix.lon.toFixed(5)}
                </strong>
              </div>
              <div>
                <span className="muted">Altitude</span>
                <strong className="mono">{fmt(fix.alt, 1)} m</strong>
              </div>
              <div>
                <span className="muted">Speed</span>
                <strong className="mono">{fmt(fix.speed_kmh, 1)} km/h</strong>
              </div>
              <div>
                <span className="muted">Satellites / HDOP</span>
                <strong className="mono">
                  {fix.sats ?? '--'} / {fmt(fix.hdop, 1)}
                </strong>
              </div>
            </div>
            <div className="mapcn-popup-foot muted small">
              <Icon name="clock" />
              <span>{fix.ts ? new Date(fix.ts).toLocaleString() : '--'}</span>
              <span className="spacer" />
              <span>{track?.length || 0} pts</span>
            </div>
          </div>
        )}
      </div>
    </article>
  );
}
