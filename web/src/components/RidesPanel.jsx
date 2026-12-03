import React, { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import Icon from './Icon';
import { SelectField, SwitchField } from './FormControls';
import { fmt } from './MetricCards';

const FILTER_OPTIONS = [
  { value: 'all', label: 'All Sessions' },
  { value: 'ride', label: 'Mobile Rides' },
  { value: 'station', label: 'Fixed Stations' },
];

const KIND_OPTIONS = [
  { value: 'ride', label: 'Mobile Ride (Route Track)' },
  { value: 'station', label: 'Fixed Station (Stationary Pin)' },
];

const WINDOW_OPTIONS = [
  { value: '0.25', label: 'Last 15 minutes' },
  { value: '1', label: 'Last 1 hour' },
  { value: '6', label: 'Last 6 hours' },
  { value: '24', label: 'Last 24 hours' },
];

function formatDuration(seconds) {
  if (seconds === null || seconds === undefined || Number.isNaN(Number(seconds))) return '--';
  const total = Math.max(0, Math.round(Number(seconds)));
  const h = Math.floor(total / 3600);
  const m = Math.floor((total % 3600) / 60);
  const s = total % 60;
  if (h > 0) return `${h}h ${String(m).padStart(2, '0')}m`;
  if (m > 0) return `${m}m ${String(s).padStart(2, '0')}s`;
  return `${s}s`;
}

function formatDistance(meters) {
  if (meters === null || meters === undefined || Number.isNaN(Number(meters))) return '--';
  const m = Number(meters);
  return m >= 1000 ? `${(m / 1000).toFixed(2)} km` : `${Math.round(m)} m`;
}

function formatDate(iso) {
  if (!iso) return '--';
  const d = new Date(iso);
  if (Number.isNaN(d.getTime())) return iso;
  return d.toLocaleString(undefined, {
    year: 'numeric',
    month: 'short',
    day: '2-digit',
    hour: '2-digit',
    minute: '2-digit',
  });
}

function metric(stats, field, aggregate = 'avg', digits = 1) {
  const v = stats?.[field]?.[aggregate];
  return v === null || v === undefined ? '--' : fmt(v, digits);
}

function hasPM(stats) {
  return ['pm2_5', 'pm10'].some((field) =>
    ['avg', 'max', 'min'].some((agg) => stats?.[field]?.[agg] !== null && stats?.[field]?.[agg] !== undefined)
  );
}

export default function RidesPanel({
  deviceId,
  device,
  api,
  onNotify,
  onSendCommand,
  rideEventSeq = 0,
  requestedRideId = null,
  onSelectRideDetail,
  onRidesCountChange,
}) {
  const [rides, setRides] = useState([]);
  const [kindFilter, setKindFilter] = useState('all');
  const [selectedId, setSelectedId] = useState(null);
  const [detail, setDetail] = useState(null);
  const [loading, setLoading] = useState(true);
  const [detailLoading, setDetailLoading] = useState(false);
  const [detailError, setDetailError] = useState('');
  const [detailNonce, setDetailNonce] = useState(0);
  const [error, setError] = useState('');
  const [cmdBusy, setCmdBusy] = useState(false);
  const [savingLive, setSavingLive] = useState(false);
  const [importingCsv, setImportingCsv] = useState(false);
  const [deleting, setDeleting] = useState(false);
  const [updatingMeta, setUpdatingMeta] = useState(false);
  const [routeLabel, setRouteLabel] = useState('');

  // Store live / CSV controls
  const [actionMode, setActionMode] = useState('recorder'); // 'recorder' | 'live' | 'import'
  const [captureKind, setCaptureKind] = useState('ride');
  const [captureHours, setCaptureHours] = useState('1');
  const [captureLabel, setCaptureLabel] = useState('');

  // Edit label on selected session
  const [labelDraft, setLabelDraft] = useState('');

  const loadSeqRef = useRef(0);
  const fileInputRef = useRef(null);

  const loadRides = useCallback(
    async (preferredId) => {
      if (!deviceId) return [];
      const requestId = ++loadSeqRef.current;
      const rows = await api(`/api/devices/${encodeURIComponent(deviceId)}/rides?limit=100`);
      if (requestId !== loadSeqRef.current) return [];
      const list = Array.isArray(rows) ? rows : [];
      setRides(list);
      onRidesCountChange?.(list.length);
      setSelectedId((prev) => {
        const wanted = preferredId || prev;
        return list.some((r) => r.id === wanted) ? wanted : list[0]?.id ?? null;
      });
      return list;
    },
    [api, deviceId, onRidesCountChange]
  );

  useEffect(() => {
    let cancelled = false;
    loadSeqRef.current += 1;
    setLoading(true);
    setError('');
    setRides([]);
    setDetail(null);
    onSelectRideDetail?.(null);
    setDetailError('');
    setSelectedId(null);
    loadRides()
      .catch((e) => {
        if (!cancelled && e.message !== 'unauthorized') setError(e.message);
      })
      .finally(() => {
        if (!cancelled) setLoading(false);
      });
    return () => {
      cancelled = true;
    };
  }, [loadRides]);

  useEffect(() => {
    if (!rideEventSeq) return;
    loadRides().catch(() => {});
  }, [rideEventSeq, loadRides]);

  useEffect(() => {
    if (requestedRideId && rides.some((r) => r.id === requestedRideId)) {
      setKindFilter('all');
      setSelectedId(requestedRideId);
    }
  }, [requestedRideId, rides]);

  const filteredRides = useMemo(() => {
    if (kindFilter === 'all') return rides;
    return rides.filter((r) => (r.kind || 'ride') === kindFilter);
  }, [rides, kindFilter]);

  useEffect(() => {
    if (!filteredRides.length) return;
    if (!filteredRides.some((r) => r.id === selectedId)) {
      setSelectedId(filteredRides[0].id);
    }
  }, [filteredRides, selectedId]);

  useEffect(() => {
    let cancelled = false;
    if (!selectedId) {
      setDetail(null);
      onSelectRideDetail?.(null);
      setDetailError('');
      return undefined;
    }
    setDetailLoading(true);
    setDetailError('');
    setDetail(null);
    api(`/api/rides/${encodeURIComponent(selectedId)}`)
      .then((data) => {
        if (!cancelled) {
          setDetail(data);
          setLabelDraft(data?.label || '');
          onSelectRideDetail?.(data);
        }
      })
      .catch((e) => {
        if (!cancelled && e.message !== 'unauthorized') {
          setDetailError(e.message);
          onSelectRideDetail?.(null);
        }
      })
      .finally(() => {
        if (!cancelled) setDetailLoading(false);
      });
    return () => {
      cancelled = true;
    };
  }, [api, selectedId, detailNonce, onSelectRideDetail]);

  useEffect(() => {
    const valid = (detail?.track || []).filter((p) => p && p.lat !== null && p.lon !== null);
    if (!valid.length) {
      setRouteLabel('');
      return undefined;
    }
    let cancelled = false;
    const isStation = detail?.kind === 'station';

    const lookup = (lat, lon) =>
      api(`/api/maps/geocode?lat=${encodeURIComponent(lat.toFixed(5))}&lon=${encodeURIComponent(lon.toFixed(5))}`)
        .then((res) => res?.short || '')
        .catch(() => '');

    if (isStation) {
      const avgLat = valid.reduce((s, p) => s + p.lat, 0) / valid.length;
      const avgLon = valid.reduce((s, p) => s + p.lon, 0) / valid.length;
      lookup(avgLat, avgLon).then((addr) => {
        if (!cancelled) setRouteLabel(addr || '');
      });
    } else {
      const start = valid[0];
      const end = valid[valid.length - 1];
      const startKey = `${start.lat.toFixed(4)},${start.lon.toFixed(4)}`;
      const endKey = `${end.lat.toFixed(4)},${end.lon.toFixed(4)}`;
      Promise.all([
        lookup(start.lat, start.lon),
        startKey === endKey ? Promise.resolve('') : lookup(end.lat, end.lon),
      ]).then(([startAddr, endAddr]) => {
        if (cancelled) return;
        if (startAddr && endAddr && startAddr !== endAddr) {
          setRouteLabel(`${startAddr} → ${endAddr}`);
        } else {
          setRouteLabel(startAddr || endAddr || '');
        }
      });
    }

    return () => {
      cancelled = true;
    };
  }, [api, detail]);

  async function handleRefresh() {
    setError('');
    setLoading(true);
    try {
      await loadRides();
      onNotify?.('Refreshed stored rides & stations');
    } catch (e) {
      if (e.message !== 'unauthorized') setError(e.message);
    } finally {
      setLoading(false);
    }
  }

  async function handleRideCmd(cmd) {
    if (!onSendCommand) return;
    setCmdBusy(true);
    try {
      await onSendCommand({ cmd });
    } catch (e) {
      if (e.message !== 'unauthorized') onNotify?.(e.message, 'err');
    } finally {
      setCmdBusy(false);
    }
  }

  async function handleSaveLiveSession(e) {
    e.preventDefault();
    if (!deviceId || savingLive) return;
    setSavingLive(true);
    setError('');
    try {
      const res = await api(`/api/devices/${encodeURIComponent(deviceId)}/rides/from-live`, {
        method: 'POST',
        body: JSON.stringify({
          hours: parseFloat(captureHours) || 1,
          kind: captureKind,
          label: captureLabel.trim(),
        }),
      });
      const saved = res?.ride;
      setCaptureLabel('');
      setKindFilter('all');
      await loadRides(saved?.id);
      onNotify?.(
        res?.duplicate
          ? `That ${captureKind} window is already stored`
          : `Stored live ${captureKind} (${saved?.sample_count ?? 0} samples)`
      );
    } catch (e2) {
      if (e2.message !== 'unauthorized') {
        setError(e2.message);
        onNotify?.(e2.message, 'err');
      }
    } finally {
      setSavingLive(false);
    }
  }

  async function handleImportCsvFile(e) {
    const file = e.target.files?.[0];
    e.target.value = '';
    if (!file || !deviceId) return;
    setImportingCsv(true);
    setError('');
    try {
      const form = new FormData();
      form.append('file', file);
      const qs = new URLSearchParams({
        kind: captureKind,
        label: captureLabel.trim(),
      });
      const r = await fetch(
        `/api/devices/${encodeURIComponent(deviceId)}/rides/import?${qs.toString()}`,
        {
          method: 'POST',
          credentials: 'same-origin',
          body: form,
        }
      );
      const body = await r.json().catch(() => ({}));
      if (!r.ok) {
        const msg =
          typeof body?.detail === 'string'
            ? body.detail
            : body?.detail?.message || `HTTP ${r.status}`;
        throw new Error(msg);
      }
      setCaptureLabel('');
      setKindFilter('all');
      await loadRides(body.ride_id);
      onNotify?.(
        body.duplicate
          ? `${file.name} was already stored`
          : `Imported ${file.name} as ${captureKind} (${body.samples} samples)`
      );
    } catch (err) {
      setError(err.message);
      onNotify?.(err.message, 'err');
    } finally {
      setImportingCsv(false);
    }
  }

  async function handlePatchMeta(patch) {
    if (!detail?.id || updatingMeta) return;
    setUpdatingMeta(true);
    try {
      const updated = await api(`/api/rides/${encodeURIComponent(detail.id)}`, {
        method: 'PATCH',
        body: JSON.stringify(patch),
      });
      const merged = { ...detail, ...updated };
      setDetail(merged);
      setLabelDraft(merged.label || '');
      onSelectRideDetail?.(merged);
      setRides((prev) => prev.map((r) => (r.id === merged.id ? { ...r, ...updated } : r)));
      onNotify?.('Updated stored session settings');
    } catch (e) {
      if (e.message !== 'unauthorized') onNotify?.(e.message, 'err');
    } finally {
      setUpdatingMeta(false);
    }
  }

  async function handleDeleteSelected() {
    if (!detail?.id || deleting) return;
    setDeleting(true);
    try {
      const res = await api(`/api/rides/${encodeURIComponent(detail.id)}`, { method: 'DELETE' });
      onNotify?.(
        `Deleted ${detail.label || detail.filename} (${res?.deleted_samples ?? 0} samples removed)`
      );
      setDetail(null);
      onSelectRideDetail?.(null);
      setSelectedId(null);
      await loadRides();
    } catch (e) {
      if (e.message !== 'unauthorized') onNotify?.(e.message, 'err');
    } finally {
      setDeleting(false);
    }
  }

  const ls = device?.live_state || {};
  const recActive = Boolean(ls.rec_active);
  const storageLabel =
    ls.rec_storage === 'sd'
      ? 'microSD'
      : ls.rec_storage === 'flash'
        ? 'Internal Flash'
        : 'Auto (SD / Flash)';

  const stats = detail?.stats || {};
  const isDetailStation = detail?.kind === 'station';

  return (
    <article className="card panel rides-panel">
      <header className="panel-head">
        <h2>
          <Icon name="map-marker-track" /> Stored Rides &amp; Station Sessions
        </h2>

        <div className="rides-head-actions">
          <SelectField
            icon="table-list"
            ariaLabel="Filter stored sessions"
            value={kindFilter}
            options={FILTER_OPTIONS}
            onChange={(val) => setKindFilter(val)}
          />
          <span className="badge">
            {filteredRides.length} session{filteredRides.length === 1 ? '' : 's'}
          </span>
          <button type="button" className="btn" onClick={handleRefresh} disabled={loading}>
            Refresh
          </button>
        </div>
      </header>

      {/* Procedural 3-Mode Action Switcher: shows one focused workflow at a time */}
      <div style={{ marginBottom: 14 }}>
        <div className="seg" role="tablist" style={{ marginBottom: 10, flexWrap: 'wrap' }}>
          {onSendCommand && (
            <button
              type="button"
              role="tab"
              aria-selected={actionMode === 'recorder'}
              className={actionMode === 'recorder' ? 'active' : ''}
              onClick={() => setActionMode('recorder')}
            >
              1. Record on ESP32
            </button>
          )}
          <button
            type="button"
            role="tab"
            aria-selected={actionMode === 'live'}
            className={actionMode === 'live' ? 'active' : ''}
            onClick={() => setActionMode('live')}
          >
            2. Snapshot Live Stream
          </button>
          <button
            type="button"
            role="tab"
            aria-selected={actionMode === 'import'}
            className={actionMode === 'import' ? 'active' : ''}
            onClick={() => setActionMode('import')}
          >
            3. Import CSV File
          </button>
        </div>

        {actionMode === 'recorder' && onSendCommand && (
          <section className="rides-ctrl-card">
            <div className="rides-ctrl-head">
              <strong>ESP32 Hardware Recorder ({deviceId})</strong>
              <span className="mono muted small">
                {recActive
                  ? `REC · ${storageLabel} · ${ls.rec_rows ?? 0} rows`
                  : `Standby · ${storageLabel} · ${ls.rec_pending ?? 0} queued`}
              </span>
            </div>

            <div className="rides-hw-row">
              <SwitchField
                checked={recActive}
                onChange={(enable) => handleRideCmd(enable ? 'start_ride' : 'stop_ride')}
                label={
                  recActive
                    ? 'Recording on ESP32 (toggle off to stop & upload)'
                    : 'Start 2s GPS & sensor recording on ESP32'
                }
              />
              <button
                type="button"
                className="btn"
                disabled={cmdBusy || recActive}
                onClick={() => handleRideCmd('sync_rides')}
              >
                Sync Queued
              </button>
            </div>
          </section>
        )}

        {actionMode === 'live' && (
          <form className="rides-ctrl-card" onSubmit={handleSaveLiveSession}>
            <div className="rides-ctrl-head">
              <strong>Snapshot Recent Live Stream</strong>
              <span className="muted small">Step 1: Mode &amp; Window · Step 2: Save</span>
            </div>

            <div className="rides-capture-selects">
              <SelectField
                icon="map-marker-track"
                ariaLabel="Select session mode"
                value={captureKind}
                options={KIND_OPTIONS}
                onChange={(val) => setCaptureKind(val)}
              />
              <SelectField
                icon="clock"
                ariaLabel="Select live telemetry time window"
                value={captureHours}
                options={WINDOW_OPTIONS}
                onChange={(val) => setCaptureHours(val)}
              />
            </div>

            <div className="rides-capture-actions">
              <input
                type="text"
                className="flex-1"
                maxLength={80}
                placeholder={
                  captureKind === 'station'
                    ? 'Label (e.g. Lab Bench Station)'
                    : 'Label (e.g. Morning Campus Loop)'
                }
                value={captureLabel}
                onChange={(e) => setCaptureLabel(e.target.value)}
              />
              <button type="submit" className="btn btn-primary" disabled={savingLive}>
                {savingLive ? 'Storing…' : 'Save Snapshot'}
              </button>
            </div>
          </form>
        )}

        {actionMode === 'import' && (
          <div className="rides-ctrl-card">
            <div className="rides-ctrl-head">
              <strong>Import Recorded CSV File</strong>
              <span className="muted small">Upload from microSD card or computer</span>
            </div>

            <div className="rides-capture-actions">
              <SelectField
                icon="map-marker-track"
                ariaLabel="Select imported session mode"
                value={captureKind}
                options={KIND_OPTIONS}
                onChange={(val) => setCaptureKind(val)}
              />
              <input
                type="text"
                className="flex-1"
                maxLength={80}
                placeholder="Optional session label"
                value={captureLabel}
                onChange={(e) => setCaptureLabel(e.target.value)}
              />
              <button
                type="button"
                className="btn btn-primary"
                disabled={importingCsv}
                onClick={() => fileInputRef.current?.click()}
              >
                {importingCsv ? 'Importing…' : 'Choose CSV File'}
              </button>
              <input
                ref={fileInputRef}
                type="file"
                accept=".csv,text/csv"
                hidden
                onChange={handleImportCsvFile}
              />
            </div>
          </div>
        )}
      </div>

      {error && (
        <div className="form-error" role="alert">
          <Icon name="triangle-warning" /> <span>{error}</span>
        </div>
      )}

      {loading && rides.length === 0 ? (
        <div className="rides-empty muted">
          <span className="spinner-dot" /> Loading stored sessions…
        </div>
      ) : filteredRides.length === 0 ? (
        <div className="rides-empty">
          <Icon name="map-marker-track" />
          <strong>No stored {kindFilter === 'all' ? 'sessions' : `${kindFilter}s`} yet</strong>
          <p className="muted small">
            Use <b>Store Live</b> above to snapshot recent MQTT telemetry as a Ride or Fixed
            Station, import a CSV file, or toggle <b>Record on ESP32</b>.
          </p>
        </div>
      ) : (
        <div className="rides-layout">
          <div className="ride-list" role="list" aria-label="Stored rides and stations">
            {filteredRides.map((ride) => {
              const active = ride.id === selectedId;
              const isStation = ride.kind === 'station';
              return (
                <button
                  type="button"
                  key={ride.id}
                  role="listitem"
                  className={`ride-item ${active ? 'active' : ''}`}
                  onClick={() => setSelectedId(ride.id)}
                  aria-pressed={active}
                >
                  <div className="ride-item-head">
                    <span className="ride-item-title">
                      <span className={`session-kind-pill ${isStation ? 'station' : 'ride'}`}>
                        {isStation ? 'Station' : 'Ride'}
                      </span>
                      <strong>{ride.label || formatDate(ride.started_at)}</strong>
                    </span>
                    <span className="muted small mono ride-item-file">{ride.filename}</span>
                  </div>
                  <div className="ride-item-metrics">
                    <span>
                      <small>Duration</small>
                      <strong>{formatDuration(ride.duration_s)}</strong>
                    </span>
                    <span>
                      <small>{isStation ? 'Temp / AQI' : 'Distance'}</small>
                      <strong>
                        {isStation
                          ? `${metric(ride.stats, 'temp_c', 'avg')}°C · ${metric(ride.stats, 'aqi', 'avg', 0)}`
                          : formatDistance(ride.distance_m)}
                      </strong>
                    </span>
                    <span>
                      <small>Samples</small>
                      <strong>{ride.sample_count ?? '--'}</strong>
                    </span>
                    {hasPM(ride.stats) && (
                      <span>
                        <small>PM2.5 avg</small>
                        <strong>{metric(ride.stats, 'pm2_5', 'avg')}</strong>
                      </span>
                    )}
                  </div>
                </button>
              );
            })}
          </div>

          <div className="ride-detail">
            {detailLoading ? (
              <div className="rides-empty muted">
                <span className="spinner-dot" /> Loading session statistics…
              </div>
            ) : detailError ? (
              <div className="rides-empty">
                <Icon name="triangle-warning" />
                <strong>Could not load this session</strong>
                <p className="muted small">{detailError}</p>
                <button type="button" className="btn" onClick={() => setDetailNonce((n) => n + 1)}>
                  Retry
                </button>
              </div>
            ) : !detail ? (
              <div className="rides-empty muted">
                <Icon name="map-marker-track" />
                <span>Select a stored ride or station on the left to inspect its telemetry.</span>
              </div>
            ) : (
              <>
                <div className="ride-detail-head">
                  <div>
                    <div className="ride-detail-title-row">
                      <span className={`session-kind-pill ${isDetailStation ? 'station' : 'ride'}`}>
                        {isDetailStation ? 'Fixed Station' : 'Mobile Ride'}
                      </span>
                      <h3>{detail.label || detail.filename}</h3>
                    </div>
                    <p className="muted small">
                      {formatDate(detail.started_at)} → {formatDate(detail.ended_at)} ·{' '}
                      {detail.device_id}
                    </p>
                    {routeLabel && (
                      <p className="ride-route-address small">
                        <Icon name="marker" />
                        <span>{routeLabel}</span>
                      </p>
                    )}
                  </div>

                  <div className="cyd-action-row">
                    <a
                      className="btn"
                      href={`/api/rides/${encodeURIComponent(detail.id)}/export.csv`}
                      download
                    >
                      Export CSV
                    </a>
                    <button
                      type="button"
                      className="btn"
                      disabled={deleting}
                      onClick={handleDeleteSelected}
                    >
                      {deleting ? 'Deleting…' : 'Delete'}
                    </button>
                  </div>
                </div>

                {/* Session Mode & Label Editor */}
                <div className="ride-meta-bar">
                  <SelectField
                    icon="settings-sliders"
                    ariaLabel="Change session mode"
                    value={detail.kind || 'ride'}
                    options={KIND_OPTIONS}
                    onChange={(nextKind) => handlePatchMeta({ kind: nextKind })}
                  />
                  <form
                    className="ride-label-form"
                    onSubmit={(e) => {
                      e.preventDefault();
                      handlePatchMeta({ label: labelDraft });
                    }}
                  >
                    <input
                      type="text"
                      maxLength={120}
                      placeholder="Set a custom session title…"
                      value={labelDraft}
                      onChange={(e) => setLabelDraft(e.target.value)}
                    />
                    <button
                      type="submit"
                      className="btn"
                      disabled={updatingMeta || labelDraft === (detail.label || '')}
                    >
                      Save Label
                    </button>
                  </form>
                </div>

                <div className="ride-stats-grid">
                  <div>
                    <span className="muted small">{isDetailStation ? 'Mode' : 'Distance'}</span>
                    <strong>
                      {isDetailStation ? 'Stationary' : formatDistance(detail.distance_m)}
                    </strong>
                  </div>
                  <div>
                    <span className="muted small">Duration</span>
                    <strong>{formatDuration(detail.duration_s)}</strong>
                  </div>
                  <div>
                    <span className="muted small">Samples / GPS fixes</span>
                    <strong>
                      {detail.sample_count ?? '--'} / {stats.fixes ?? '--'}
                    </strong>
                  </div>
                  <div>
                    <span className="muted small">Temp avg (min..max)</span>
                    <strong>
                      {metric(stats, 'temp_c', 'avg')} °C ({metric(stats, 'temp_c', 'min')}..
                      {metric(stats, 'temp_c', 'max')})
                    </strong>
                  </div>
                  <div>
                    <span className="muted small">Humidity avg</span>
                    <strong>{metric(stats, 'humidity', 'avg')} %</strong>
                  </div>
                  <div>
                    <span className="muted small">Pressure avg</span>
                    <strong>{metric(stats, 'pressure_hpa', 'avg')} hPa</strong>
                  </div>
                  <div>
                    <span className="muted small">AQI avg / max</span>
                    <strong>
                      {metric(stats, 'aqi', 'avg', 0)} / {metric(stats, 'aqi', 'max', 0)}
                    </strong>
                  </div>
                  {hasPM(stats) && (
                    <>
                      <div>
                        <span className="muted small">PM2.5 avg / max</span>
                        <strong>
                          {metric(stats, 'pm2_5', 'avg')} / {metric(stats, 'pm2_5', 'max')} µg/m³
                        </strong>
                      </div>
                      <div>
                        <span className="muted small">PM10 avg / max</span>
                        <strong>
                          {metric(stats, 'pm10', 'avg')} / {metric(stats, 'pm10', 'max')} µg/m³
                        </strong>
                      </div>
                    </>
                  )}
                </div>

                <p className="muted small ride-detail-foot">
                  <Icon name="clock" /> Stored {formatDate(detail.uploaded_at)} ·{' '}
                  {detail.track?.length || 0} GPS points shown on the satellite map above
                </p>
              </>
            )}
          </div>
        </div>
      )}
    </article>
  );
}
