import React, { useCallback, useEffect, useRef, useState } from 'react';
import Icon from './Icon';
import { SwitchField } from './FormControls';
import { isWebBluetoothSupported } from '../lib/bleClient';

function formatBytes(n) {
  if (!Number.isFinite(n)) return '--';
  if (n >= 1024 * 1024) return `${(n / (1024 * 1024)).toFixed(2)} MB`;
  return `${(n / 1024).toFixed(1)} KB`;
}

export default function FirmwareBluetoothPanel({
  mode = 'both', // 'ble' | 'ota' | 'both'
  device,
  deviceId,
  api,
  bleState,
  onConnectBle,
  onDisconnectBle,
  onToggleBleRelay,
  onProvisionWifiBle,
  onFlashFirmwareBle,
  onSyncRidesBle,
  onSendCommand,
  onNotify,
  stepFooter,
}) {
  const [releases, setReleases] = useState([]);
  const [loadingRel, setLoadingRel] = useState(false);
  const [showUploadForm, setShowUploadForm] = useState(false);
  const [showWifiForm, setShowWifiForm] = useState(false);

  // Release upload state
  const [verInput, setVerInput] = useState('1.2.0');
  const [notesInput, setNotesInput] = useState('');
  const [selectedFile, setSelectedFile] = useState(null);
  const [uploading, setUploading] = useState(false);
  const fileRef = useRef(null);

  // BLE Wi-Fi provisioning state
  const [wifiSsid, setWifiSsid] = useState('');
  const [wifiPass, setWifiPass] = useState('');
  const [savingWifi, setSavingWifi] = useState(false);

  // BLE OTA & Ride sync state
  const [bleOtaBusy, setBleOtaBusy] = useState(false);
  const [bleOtaPct, setBleOtaPct] = useState(0);
  const [bleRideBusy, setBleRideBusy] = useState(false);
  const [bleRideStatus, setBleRideStatus] = useState('');

  const loadReleases = useCallback(async () => {
    if (mode === 'ble') return;
    setLoadingRel(true);
    try {
      const list = await api('/api/firmware/releases');
      setReleases(Array.isArray(list) ? list : []);
    } catch {
      // Non-fatal
    } finally {
      setLoadingRel(false);
    }
  }, [api, mode]);

  useEffect(() => {
    loadReleases();
  }, [loadReleases]);

  async function handleUploadRelease(e) {
    e.preventDefault();
    if (!selectedFile) {
      onNotify?.('Choose a compiled ESP32 firmware.bin file first', 'warn');
      return;
    }
    if (!verInput.trim()) {
      onNotify?.('Enter a firmware version tag (e.g. 1.2.0)', 'warn');
      return;
    }
    setUploading(true);
    try {
      const fd = new FormData();
      fd.append('version', verInput.trim());
      fd.append('notes', notesInput.trim());
      fd.append('file', selectedFile);
      const res = await fetch('/api/firmware/releases', {
        method: 'POST',
        credentials: 'same-origin',
        body: fd,
      });
      const data = await res.json().catch(() => ({}));
      if (!res.ok) {
        throw new Error(data.detail || `Upload failed (HTTP ${res.status})`);
      }
      onNotify?.(`Uploaded firmware v${data.version} (${formatBytes(data.size_bytes)})`);
      setSelectedFile(null);
      setNotesInput('');
      setShowUploadForm(false);
      if (fileRef.current) fileRef.current.value = '';
      await loadReleases();
    } catch (err) {
      onNotify?.(err.message, 'err');
    } finally {
      setUploading(false);
    }
  }

  async function handleDeleteRelease(version) {
    try {
      await api(`/api/firmware/releases/${encodeURIComponent(version)}`, { method: 'DELETE' });
      onNotify?.(`Removed firmware release v${version}`);
      await loadReleases();
    } catch (err) {
      onNotify?.(err.message, 'err');
    }
  }

  async function handleWifiOta(version) {
    try {
      await onSendCommand(
        { cmd: 'ota_update', version },
        `Sent Wi-Fi OTA update (v${version}) to ${deviceId} — watch progress on the ESP32 screen`
      );
    } catch (err) {
      onNotify?.(err.message, 'err');
    }
  }

  async function handleBleOtaFromRelease(rel) {
    if (!bleState?.connected) {
      onNotify?.('Connect to the ESP32 via Bluetooth in Step 1 first', 'warn');
      return;
    }
    setBleOtaBusy(true);
    setBleOtaPct(0);
    try {
      const res = await fetch(`/api/firmware/releases/${encodeURIComponent(rel.version)}/download`, {
        credentials: 'same-origin',
      });
      if (!res.ok) throw new Error(`Failed to download v${rel.version} binary`);
      const buf = await res.arrayBuffer();
      await onFlashFirmwareBle(buf, {
        version: rel.version,
        sha256: rel.sha256,
        onProgress: (pct) => setBleOtaPct(pct),
      });
      onNotify?.(`Bluetooth OTA v${rel.version} verified — ESP32 is rebooting`);
    } catch (err) {
      onNotify?.(err.message, 'err');
    } finally {
      setBleOtaBusy(false);
    }
  }

  async function handleBleWifiSubmit(e) {
    e.preventDefault();
    if (!wifiSsid.trim()) {
      onNotify?.('Enter a Wi-Fi network SSID', 'warn');
      return;
    }
    setSavingWifi(true);
    try {
      await onProvisionWifiBle(wifiSsid.trim(), wifiPass);
      onNotify?.(`Saved Wi-Fi "${wifiSsid.trim()}" over Bluetooth`);
      setWifiPass('');
      setShowWifiForm(false);
    } catch (err) {
      onNotify?.(err.message, 'err');
    } finally {
      setSavingWifi(false);
    }
  }

  const btSupported = isWebBluetoothSupported();
  const latestRel = releases[0] || null;
  const currentFw = device?.fw || '1.0.0';
  const updateAvailable = latestRel && latestRel.version !== currentFw;

  if (mode === 'ble') {
    return (
      <article className="card panel">
        <header className="panel-head">
          <h2>
            <Icon name="signal-alt-2" /> Step 1 · Bluetooth &amp; Wi-Fi Link
          </h2>
          <span className="pill mono">
            {bleState?.connected ? `CONNECTED · ${bleState.name}` : 'BLUETOOTH IDLE'}
          </span>
        </header>

        {!bleState?.connected ? (
          <>
            <p className="small muted" style={{ marginTop: 0 }}>
              1. On your ESP32 CYD, tap <strong>LINK</strong> → <strong>Bluetooth Direct Pair</strong> →{' '}
              <strong>Start Bluetooth Pairing</strong> (or wake BLE remotely below).
              <br />
              2. Click <strong>Pair / Connect Bluetooth</strong> and confirm the 6-digit PIN shown on
              the ESP32 screen.
            </p>
            {!btSupported && (
              <p className="small" role="note">
                Web Bluetooth requires Chrome, Edge, Brave, or Opera (or Bluefy on iOS).
              </p>
            )}
            <div className="cfg-actions" style={{ justifyContent: 'flex-start' }}>
              <button
                type="button"
                className="btn btn-primary"
                disabled={!btSupported || bleState?.connecting}
                onClick={onConnectBle}
              >
                {bleState?.connecting ? 'Pairing…' : 'Pair / Connect Bluetooth'}
              </button>
              <button
                type="button"
                className="btn"
                onClick={() =>
                  onSendCommand(
                    { cmd: 'ble_start' },
                    `Enabled Bluetooth pairing on ${deviceId} for 5 minutes`
                  )
                }
              >
                Wake Board BLE via MQTT
              </button>
            </div>
          </>
        ) : (
          <>
            <p className="small" style={{ marginTop: 0 }}>
              Connected to <strong>{bleState.name}</strong> ({bleState.packets || 0} live packets
              received). Choose what to do over Bluetooth:
            </p>
            <div className="cfg-actions" style={{ justifyContent: 'flex-start', marginBottom: 12 }}>
              <button
                type="button"
                className="btn btn-primary"
                onClick={() => setShowWifiForm((s) => !s)}
              >
                {showWifiForm ? 'Hide Wi-Fi Form' : 'Configure Wi-Fi Network'}
              </button>
              <button
                type="button"
                className="btn"
                disabled={bleRideBusy || bleOtaBusy}
                onClick={async () => {
                  setBleRideBusy(true);
                  setBleRideStatus('Checking board storage…');
                  try {
                    const count = await onSyncRidesBle?.((p) => {
                      const pct = p.total
                        ? `${Math.round((p.offset * 100) / p.total)}%`
                        : `${p.offset} B`;
                      setBleRideStatus(`Pulling ${p.file} (${p.index}/${p.count}) · ${pct}`);
                    });
                    setBleRideStatus('');
                    onNotify?.(
                      count > 0
                        ? `Synced ${count} offline ride(s) over Bluetooth`
                        : 'No queued offline rides on board storage'
                    );
                  } catch (err) {
                    setBleRideStatus('');
                    onNotify?.(err.message, 'err');
                  } finally {
                    setBleRideBusy(false);
                  }
                }}
              >
                {bleRideBusy ? 'Syncing Rides…' : 'Sync Offline Rides'}
              </button>
              <button type="button" className="btn" onClick={onDisconnectBle}>
                Disconnect
              </button>
            </div>

            <div className="cfg-full" style={{ marginBottom: 12 }}>
              <SwitchField
                checked={Boolean(bleState?.relayToServer)}
                onChange={(v) => onToggleBleRelay?.(v)}
                label="Relay live Bluetooth telemetry packets to cloud server"
              />
              {bleRideStatus && (
                <p className="small mono" role="status" style={{ marginTop: 6 }}>
                  {bleRideStatus}
                </p>
              )}
            </div>

            {showWifiForm && (
              <form onSubmit={handleBleWifiSubmit} className="cfg-grid" style={{ marginBottom: 12 }}>
                <div className="cfg-field">
                  <span className="cfg-label">Wi-Fi SSID</span>
                  <input
                    type="text"
                    placeholder="Network name"
                    value={wifiSsid}
                    onChange={(e) => setWifiSsid(e.target.value)}
                  />
                </div>
                <div className="cfg-field">
                  <span className="cfg-label">Wi-Fi Password</span>
                  <input
                    type="password"
                    placeholder="WPA2 password"
                    value={wifiPass}
                    onChange={(e) => setWifiPass(e.target.value)}
                  />
                </div>
                <div className="cfg-actions">
                  <button type="submit" className="btn btn-primary" disabled={savingWifi}>
                    {savingWifi ? 'Sending…' : 'Save Wi-Fi to ESP32'}
                  </button>
                </div>
              </form>
            )}
          </>
        )}

        {stepFooter}
      </article>
    );
  }

  return (
    <article className="card panel">
      <header className="panel-head">
        <h2>
          <Icon name="cloud-upload" /> Step 3 · Wireless Firmware Updates (OTA)
        </h2>
        <div style={{ display: 'flex', gap: 8, alignItems: 'center' }}>
          <span className="pill mono">
            INSTALLED v{currentFw}
            {updateAvailable ? ` -> v${latestRel.version} READY` : ''}
          </span>
          <button
            type="button"
            className="btn"
            onClick={() => setShowUploadForm((s) => !s)}
          >
            {showUploadForm ? 'Close Upload' : 'Upload New .bin'}
          </button>
          <button type="button" className="btn" onClick={loadReleases} disabled={loadingRel}>
            Refresh
          </button>
        </div>
      </header>

      {showUploadForm && (
        <form onSubmit={handleUploadRelease} className="cfg-grid" style={{ marginBottom: 16 }}>
          <div className="cfg-field">
            <span className="cfg-label">Release Version</span>
            <input
              type="text"
              className="mono"
              placeholder="1.2.0"
              value={verInput}
              onChange={(e) => setVerInput(e.target.value)}
            />
          </div>
          <div className="cfg-field">
            <span className="cfg-label">Compiled Binary (.bin)</span>
            <input
              ref={fileRef}
              type="file"
              accept=".bin,application/octet-stream"
              onChange={(e) => setSelectedFile(e.target.files?.[0] || null)}
            />
          </div>
          <div className="cfg-full">
            <span className="cfg-label">Release Notes (optional)</span>
            <input
              type="text"
              placeholder="e.g. Procedural UX + Roboto smooth fonts"
              value={notesInput}
              onChange={(e) => setNotesInput(e.target.value)}
            />
          </div>
          <div className="cfg-actions">
            <button type="submit" className="btn btn-primary" disabled={uploading}>
              {uploading ? 'Uploading…' : 'Publish Release'}
            </button>
          </div>
        </form>
      )}

      {bleOtaBusy && (
        <p className="small mono" role="status">
          Flashing over Bluetooth: {bleOtaPct}% (keep browser tab open)…
        </p>
      )}

      {releases.length === 0 ? (
        <p className="small muted">
          No firmware releases uploaded yet. Click <strong>Upload New .bin</strong> above to publish
          a release for Wi-Fi OTA and Bluetooth OTA updates.
        </p>
      ) : (
        <div className="table-wrap">
          <table>
            <thead>
              <tr>
                <th>Version</th>
                <th>Size / SHA-256</th>
                <th>Notes</th>
                <th>Install Step</th>
              </tr>
            </thead>
            <tbody>
              {releases.map((rel) => (
                <tr key={rel.version}>
                  <td className="mono">
                    <strong>v{rel.version}</strong>
                  </td>
                  <td className="mono small">
                    {formatBytes(rel.size_bytes)} · {rel.sha256?.slice(0, 8)}
                  </td>
                  <td className="small">{rel.notes || '--'}</td>
                  <td>
                    <div style={{ display: 'flex', gap: 6, flexWrap: 'wrap' }}>
                      <button
                        type="button"
                        className="btn btn-primary"
                        onClick={() => handleWifiOta(rel.version)}
                      >
                        Install via Wi-Fi OTA
                      </button>
                      <button
                        type="button"
                        className="btn"
                        disabled={!bleState?.connected || bleOtaBusy}
                        onClick={() => handleBleOtaFromRelease(rel)}
                      >
                        Install via BLE
                      </button>
                      <button
                        type="button"
                        className="btn"
                        onClick={() => handleDeleteRelease(rel.version)}
                      >
                        Delete
                      </button>
                    </div>
                  </td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      )}

      {stepFooter}
    </article>
  );
}
