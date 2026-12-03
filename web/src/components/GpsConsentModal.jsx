import React, { useState } from 'react';
import Icon from './Icon';
import GpsPrivacyControls from './GpsPrivacyControls';

export default function GpsConsentModal({ device, onSave, onDismiss }) {
  const [form, setForm] = useState({
    gps_offset_enabled: false,
    gps_offset_north_m: 0,
    gps_offset_east_m: 0,
  });
  const [busy, setBusy] = useState(false);
  const [err, setErr] = useState('');

  async function submit(consent) {
    setBusy(true);
    setErr('');
    try {
      await onSave({
        gps_consent: consent,
        gps_offset_enabled: consent === 'accepted' ? !!form.gps_offset_enabled : false,
        gps_offset_north_m: Number(form.gps_offset_north_m) || 0,
        gps_offset_east_m: Number(form.gps_offset_east_m) || 0,
      });
    } catch (e) {
      setErr(e.message);
      setBusy(false);
    }
  }

  return (
    <div className="modal-backdrop">
      <div className="modal-card" role="dialog" aria-label="GPS tracking consent">
        <header className="panel-head">
          <h2>
            <Icon name="marker" /> Allow GPS tracking?
          </h2>
          <button type="button" className="btn" onClick={onDismiss}>
            Decide later
          </button>
        </header>
        <p className="small">
          {device?.name || 'This device'} ({device?.id}) can record where it is: latitude, longitude,
          altitude and speed, shown on the map and saved with rides. Until you accept, no location is
          stored and only environmental sensor data is recorded. You can change this at any time on the
          Calibration page.
        </p>
        <GpsPrivacyControls value={form} showConsent={false} onChange={(p) => setForm((f) => ({ ...f, ...p }))} />
        {err && (
          <p className="small" role="alert">
            {err}
          </p>
        )}
        <div className="cfg-actions">
          <button type="button" className="btn" disabled={busy} onClick={() => submit('declined')}>
            Decline GPS tracking
          </button>
          <button type="button" className="btn btn-primary" disabled={busy} onClick={() => submit('accepted')}>
            {form.gps_offset_enabled ? 'Accept with privacy offset' : 'Accept exact GPS tracking'}
          </button>
        </div>
      </div>
    </div>
  );
}
