import React, { useState } from 'react';
import Icon from './Icon';
import { isWebBluetoothSupported } from '../lib/bleClient';

export default function RegisterDeviceModal({
  onClose,
  onRegisterDevice,
  onClaimDevice,
  onConnectBle,
}) {
  const [step, setStep] = useState(1); // 1 = pick method, 2 = form, 3 = credentials ready
  const [method, setMethod] = useState('claim'); // 'claim' | 'ble' | 'create'
  const [claimCode, setClaimCode] = useState('');
  const [name, setName] = useState('');
  const [deviceId, setDeviceId] = useState('');
  const [locationLabel, setLocationLabel] = useState('');
  const [createdCreds, setCreatedCreds] = useState(null);
  const [error, setError] = useState('');
  const [busy, setBusy] = useState(false);

  function chooseMethod(nextMethod) {
    setMethod(nextMethod);
    setError('');
    setStep(2);
  }

  async function handleClaim(e) {
    e.preventDefault();
    setError('');
    if (!claimCode.trim()) {
      setError('Enter the 6-character Claim Code displayed on the ESP32 LINK screen.');
      return;
    }
    setBusy(true);
    try {
      await onClaimDevice({
        code: claimCode.trim(),
        name: name.trim() || undefined,
        location_label: locationLabel.trim() || undefined,
      });
      onClose();
    } catch (err) {
      setError(err.message);
    } finally {
      setBusy(false);
    }
  }

  async function handleCreate(e) {
    e.preventDefault();
    setError('');
    if (!name.trim()) {
      setError('Enter a station name for the new ESP32 unit.');
      return;
    }
    setBusy(true);
    try {
      const res = await onRegisterDevice({
        device_id: deviceId.trim() || undefined,
        name: name.trim(),
        location_label: locationLabel.trim(),
      });
      setCreatedCreds(res);
      setStep(3);
    } catch (err) {
      setError(err.message);
    } finally {
      setBusy(false);
    }
  }

  async function handlePairBle() {
    setError('');
    setBusy(true);
    try {
      await onConnectBle?.();
      onClose();
    } catch (err) {
      setError(err.message);
    } finally {
      setBusy(false);
    }
  }

  const btSupported = isWebBluetoothSupported();

  return (
    <div className="modal-backdrop" onClick={onClose}>
      <div
        className="modal-card"
        onClick={(e) => e.stopPropagation()}
        role="dialog"
        aria-label="Connect or Register ESP32 Unit"
      >
        <header className="panel-head">
          <h2>
            <Icon name="microchip" /> Step {step} of {method === 'create' ? 3 : 2} · Connect ESP32
          </h2>
          <button type="button" className="btn" onClick={onClose}>
            Close
          </button>
        </header>

        {step === 1 && (
          <div className="modal-form">
            <p className="muted small">
              Select one way to connect your ESP32 CYD unit:
            </p>
            <div style={{ display: 'grid', gap: 10 }}>
              <button
                type="button"
                className="btn btn-primary"
                style={{ justifyContent: 'space-between', padding: '12px 14px' }}
                onClick={() => chooseMethod('claim')}
              >
                <span>1. Claim Existing Board by Code (from ESP32 LINK screen)</span>
                <span>Next</span>
              </button>
              <button
                type="button"
                className="btn"
                disabled={!btSupported}
                style={{ justifyContent: 'space-between', padding: '12px 14px' }}
                onClick={() => chooseMethod('ble')}
              >
                <span>
                  2. Pair Nearby Board via Bluetooth (BLE)
                  {!btSupported ? ' — Chrome / Edge required' : ''}
                </span>
                <span>Next</span>
              </button>
              <button
                type="button"
                className="btn"
                style={{ justifyContent: 'space-between', padding: '12px 14px' }}
                onClick={() => chooseMethod('create')}
              >
                <span>3. Register New Device ID &amp; Key (for flashing new board)</span>
                <span>Next</span>
              </button>
            </div>
          </div>
        )}

        {step === 2 && method === 'claim' && (
          <form className="modal-form" onSubmit={handleClaim}>
            <p className="muted small">
              On your ESP32, tap <strong>LINK</strong> → <strong>Phone QR Sign-In</strong> and enter
              the 6-character code shown on screen.
            </p>
            <div className="cfg-field">
              <span className="cfg-label">ESP32 Claim Code (or Device ID)</span>
              <input
                type="text"
                placeholder="e.g. A1C801 or cyd-01"
                value={claimCode}
                onChange={(e) => setClaimCode(e.target.value)}
                required
              />
            </div>
            <div className="cfg-field">
              <span className="cfg-label">Friendly Name (optional)</span>
              <input
                type="text"
                placeholder="Lab Bench CYD"
                value={name}
                onChange={(e) => setName(e.target.value)}
              />
            </div>

            {error && <p className="form-error">{error}</p>}

            <div className="cfg-actions">
              <button type="button" className="btn" onClick={() => setStep(1)}>
                Back
              </button>
              <button type="submit" className="btn btn-primary" disabled={busy}>
                {busy ? 'Linking…' : 'Claim & Link Device'}
              </button>
            </div>
          </form>
        )}

        {step === 2 && method === 'ble' && (
          <div className="modal-form">
            <p className="small">
              1. On your ESP32 screen, tap <strong>LINK</strong> →{' '}
              <strong>Bluetooth Direct Pair</strong> → <strong>Start Bluetooth Pairing</strong>.
              <br />
              2. Click <strong>Pair Now</strong> below and enter the 6-digit PIN shown on the ESP32.
            </p>
            {error && <p className="form-error">{error}</p>}
            <div className="cfg-actions">
              <button type="button" className="btn" onClick={() => setStep(1)}>
                Back
              </button>
              <button type="button" className="btn btn-primary" disabled={busy} onClick={handlePairBle}>
                {busy ? 'Pairing…' : 'Pair Now via Bluetooth'}
              </button>
            </div>
          </div>
        )}

        {step === 2 && method === 'create' && (
          <form className="modal-form" onSubmit={handleCreate}>
            <div className="cfg-field">
              <span className="cfg-label">Station Name</span>
              <input
                type="text"
                placeholder="Field Sensor Node 2"
                value={name}
                onChange={(e) => setName(e.target.value)}
                required
              />
            </div>
            <div className="cfg-field">
              <span className="cfg-label">Custom Device ID (optional, e.g. cyd-02)</span>
              <input
                type="text"
                placeholder="Auto-generated if left blank"
                value={deviceId}
                onChange={(e) => setDeviceId(e.target.value)}
              />
            </div>
            <div className="cfg-field">
              <span className="cfg-label">Location Label (optional)</span>
              <input
                type="text"
                placeholder="Building A · Room 204"
                value={locationLabel}
                onChange={(e) => setLocationLabel(e.target.value)}
              />
            </div>

            {error && <p className="form-error">{error}</p>}

            <div className="cfg-actions">
              <button type="button" className="btn" onClick={() => setStep(1)}>
                Back
              </button>
              <button type="submit" className="btn btn-primary" disabled={busy}>
                {busy ? 'Creating…' : 'Generate Credentials'}
              </button>
            </div>
          </form>
        )}

        {step === 3 && createdCreds && (
          <div className="modal-form">
            <p className="small">
              Device registered. Copy these values into <code>secrets.h</code> or provision over
              Bluetooth:
            </p>
            <dl className="kv cred-box">
              <dt>DEVICE_ID</dt>
              <dd className="mono">{createdCreds.device?.id}</dd>
              <dt>DEVICE_KEY</dt>
              <dd className="mono">{createdCreds.device_key}</dd>
              <dt>CLAIM_CODE</dt>
              <dd className="mono">{createdCreds.claim_code}</dd>
            </dl>
            <div className="cfg-actions">
              <button type="button" className="btn btn-primary" onClick={onClose}>
                Done
              </button>
            </div>
          </div>
        )}
      </div>
    </div>
  );
}
