import React from 'react';
import Icon from './Icon';
import { NumberField, SelectField, SwitchField } from './FormControls';

export const CONSENT_OPTIONS = [
  { value: 'pending', label: 'Not decided (GPS off)' },
  { value: 'accepted', label: 'Accepted' },
  { value: 'declined', label: 'Declined (GPS off)' },
];

const PRESETS = [
  { label: '250 m', radius: 250 },
  { label: '500 m', radius: 500 },
  { label: '1 km', radius: 1000 },
  { label: '2 km', radius: 2000 },
];

/** Pick a random offset roughly `radius` metres away (mirrors server random_offset). */
export function randomOffset(radius) {
  const ang = Math.random() * 2 * Math.PI;
  const dist = radius * (0.6 + Math.random() * 0.4);
  return {
    gps_offset_north_m: Math.round(dist * Math.cos(ang) * 10) / 10,
    gps_offset_east_m: Math.round(dist * Math.sin(ang) * 10) / 10,
  };
}

export function describeOffset(north, east) {
  const n = Number(north) || 0;
  const e = Number(east) || 0;
  const dist = Math.round(Math.hypot(n, e));
  if (!dist) return 'No shift';
  const ns = n === 0 ? '' : n > 0 ? 'N' : 'S';
  const ew = e === 0 ? '' : e > 0 ? 'E' : 'W';
  return `${dist} m ${ns}${ew}`;
}

/**
 * GPS tracking consent + coordinate privacy offset controls.
 * `value` holds gps_consent, gps_offset_enabled, gps_offset_north_m, gps_offset_east_m.
 * `showConsent` hides the consent dropdown inside the consent modal (it uses buttons).
 */
export function GpsPrivacyControlsBody({ value, onChange }) {
  return <GpsPrivacyControls value={value} onChange={onChange} showConsent={false} />;
}

export default function GpsPrivacyControls({ value, onChange, showConsent = true }) {
  const enabled = !!value.gps_offset_enabled;
  const north = value.gps_offset_north_m ?? 0;
  const east = value.gps_offset_east_m ?? 0;

  function applyPreset(radius) {
    onChange({ gps_offset_enabled: true, ...randomOffset(radius) });
  }

  return (
    <div className="gps-privacy">
      {showConsent && (
        <div className="cfg-field">
          <span className="cfg-label">GPS tracking consent</span>
          <SelectField
            value={value.gps_consent || 'pending'}
            options={CONSENT_OPTIONS}
            onChange={(v) => onChange({ gps_consent: v })}
            ariaLabel="GPS tracking consent"
          />
        </div>
      )}

      <div className="cfg-full">
        <SwitchField
          checked={enabled}
          onChange={(v) => onChange({ gps_offset_enabled: v })}
          label="Privacy offset: shift reported coordinates"
        />
      </div>

      {enabled && (
        <>
          <div className="cfg-field">
            <span className="cfg-label">North (+) / South (-)</span>
            <NumberField
              value={north}
              min={-5000}
              max={5000}
              step={10}
              unit="m"
              onChange={(v) => onChange({ gps_offset_north_m: v })}
            />
          </div>
          <div className="cfg-field">
            <span className="cfg-label">East (+) / West (-)</span>
            <NumberField
              value={east}
              min={-5000}
              max={5000}
              step={10}
              unit="m"
              onChange={(v) => onChange({ gps_offset_east_m: v })}
            />
          </div>
          <div className="cfg-full gps-presets">
            {PRESETS.map((p) => (
              <button key={p.radius} type="button" className="btn" onClick={() => applyPreset(p.radius)}>
                Random {p.label}
              </button>
            ))}
            <button
              type="button"
              className="btn"
              onClick={() => onChange({ gps_offset_north_m: 0, gps_offset_east_m: 0 })}
            >
              Reset to 0
            </button>
          </div>
          <p className="small cfg-full">
            <Icon name="marker" /> Shift applied: {describeOffset(north, east)}. Stored and displayed
            coordinates are moved by this amount; the true location is never saved.
          </p>
        </>
      )}
    </div>
  );
}
