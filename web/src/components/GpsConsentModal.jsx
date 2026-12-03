import React, { useState } from 'react';
import Icon from './Icon';
import { GpsPrivacyControlsBody } from './GpsPrivacyControls';

export default function GpsConsentModal({ device, onSave, onDismiss }) {
  const [step, setStep] = useState(1); // 1 = Allow GPS?, 2 = Exact vs Offset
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
        gps_offset_enabled: consent === 'accepted' ? Boolean(form.gps_offset_enabled) : false,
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
            <Icon name="marker" />{' '}
            {step === 1 ? 'Step 1 of 2 · GPS Tracking' : 'Step 2 of 2 · Location Precision'}
          </h2>
          <button type="button" className="btn" onClick={onDismiss}>
            Decide later
          </button>
        </header>

        {step === 1 ? (
          <>
            <p className="small">
              Allow <strong>{device?.name || device?.id || 'this ESP32'}</strong> to record GPS
              coordinates, altitude, and route tracks? Temperature, humidity, pressure, and air
              quality continue working even if GPS stays off.
            </p>
            {err && (
              <p className="small form-error" role="alert">
                {err}
              </p>
            )}
            <div className="cfg-actions">
              <button
                type="button"
                className="btn"
                disabled={busy}
                onClick={() => submit('declined')}
              >
                Sensors Only (Decline GPS)
              </button>
              <button
                type="button"
                className="btn btn-primary"
                disabled={busy}
                onClick={() => setStep(2)}
              >
                Allow GPS · Next Step
              </button>
            </div>
          </>
        ) : (
          <>
            <p className="small">
              Choose whether to store exact coordinates or shift every reported point by a fixed
              privacy offset so your exact starting address is never saved.
            </p>
            <GpsPrivacyControlsBody
              value={form}
              onChange={(patch) => setForm((prev) => ({ ...prev, ...patch }))}
            />
            {err && (
              <p className="small form-error" role="alert">
                {err}
              </p>
            )}
            <div className="cfg-actions">
              <button type="button" className="btn" disabled={busy} onClick={() => setStep(1)}>
                Back
              </button>
              <button
                type="button"
                className="btn btn-primary"
                disabled={busy}
                onClick={() => submit('accepted')}
              >
                {busy
                  ? 'Saving…'
                  : form.gps_offset_enabled
                    ? 'Save with Privacy Offset'
                    : 'Save Exact GPS'}
              </button>
            </div>
          </>
        )}
      </div>
    </div>
  );
}
