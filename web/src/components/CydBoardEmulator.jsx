import React, { useEffect, useMemo, useRef, useState } from 'react';
import Icon from './Icon';
import { NumberField, SelectField, SwitchField } from './FormControls';
import { formatDuration } from './CalibrationPanel';
import { aqiCategory, fmt } from './MetricCards';
import CydThreeView from './CydThreeView';

const PAGE_LABELS = ['Env', 'GPS', 'QR/Wi-Fi', 'System'];
const PAGE_TITLES = ['Environment', 'GPS Fix', 'QR & Wi-Fi', 'System Info'];
const LED_OPTIONS = [
  { key: 'auto', label: 'Auto' },
  { key: 'blue', label: 'Blue' },
  { key: 'green', label: 'Green' },
  { key: 'red', label: 'Red' },
  { key: 'off', label: 'Off' },
];
const SCREEN_OPTIONS = [
  { key: 'wake', label: 'Wake' },
  { key: 'dim', label: 'Dim (10%)' },
  { key: 'off', label: 'Sleep' },
];

const VIEW_STYLE_OPTIONS = [
  { value: '3d', label: 'Interactive 3D (Three.js)' },
  { value: 'flat', label: 'Flat 2D PCB View' },
];

const DRAWER_CATEGORY_OPTIONS = [
  { value: 'screen', label: 'Screen, Backlight & RGB LED' },
  { value: 'recorder', label: 'Ride Recorder & Sensors' },
  { value: 'system', label: 'System, Wi-Fi AP & USB Serial' },
  { value: 'simulate', label: 'Simulate & Inject Telemetry' },
];

const SCREEN_TAB_OPTIONS = [
  { value: 0, label: '0 · Environment (Temp, RH, hPa, AQI)' },
  { value: 1, label: '1 · GPS Fix & Coordinates' },
  { value: 2, label: '2 · QR Pairing & Wi-Fi Setup' },
  { value: 3, label: '3 · System Info & Ride Recorder' },
];

const SCREEN_POWER_OPTIONS = [
  { value: 'wake', label: 'Wake — Active (100% Backlight)' },
  { value: 'dim', label: 'Dim — Power Save (10%)' },
  { value: 'off', label: 'Sleep — Screen Off' },
];

const LED_SELECT_OPTIONS = [
  { value: 'auto', label: 'Auto Status (Default)' },
  { value: 'blue', label: 'Solid Merito Blue' },
  { value: 'green', label: 'Solid Green' },
  { value: 'red', label: 'Solid Red' },
  { value: 'off', label: 'LED Off' },
];

const SIM_PRESET_OPTIONS = [
  { value: 'custom', label: 'Custom Manual Values' },
  { value: 'campus', label: 'WSB Merito Gdańsk Campus (22.4 °C, AQI 28)' },
  { value: 'ride', label: 'Outdoor Cycling Route (17.2 °C, 9 Sats)' },
  { value: 'voc_alert', label: 'High VOC / Poor Air Alert (29.0 °C, AQI 185)' },
  { value: 'indoor', label: 'Indoor Lab Bench (24.1 °C, Weak Signal)' },
];

const SIM_PRESETS = {
  campus: { temp_c: 22.4, humidity: 46.0, pressure_hpa: 1014.2, aqi: 28, lat: 54.3879, lon: 18.5912, sats: 8, hdop: 0.9, rssi: -54, ldr: 680 },
  ride: { temp_c: 17.2, humidity: 58.0, pressure_hpa: 1011.8, aqi: 36, lat: 54.3757, lon: 18.5989, sats: 10, hdop: 0.8, rssi: -63, ldr: 1450 },
  voc_alert: { temp_c: 29.0, humidity: 64.5, pressure_hpa: 1004.5, aqi: 185, lat: 54.3879, lon: 18.5912, sats: 6, hdop: 1.4, rssi: -61, ldr: 420 },
  indoor: { temp_c: 24.1, humidity: 41.0, pressure_hpa: 1012.6, aqi: 44, lat: 54.3879, lon: 18.5912, sats: 4, hdop: 2.3, rssi: -81, ldr: 290 },
};

const LS = typeof window !== 'undefined' ? window.localStorage : null;

/**
 * Deterministic visual QR matrix generator (25x25 Version 2 layout with finder patterns,
 * timing lines, and payload-seeded data modules) for the 320x240 TFT canvas.
 */
function buildVisualQrMatrix(text) {
  const size = 25;
  const grid = Array.from({ length: size }, () => Array(size).fill(false));
  const reserved = Array.from({ length: size }, () => Array(size).fill(false));

  function placeFinder(r0, c0) {
    for (let r = -1; r <= 7; r++) {
      for (let c = -1; c <= 7; c++) {
        const rr = r0 + r;
        const cc = c0 + c;
        if (rr < 0 || rr >= size || cc < 0 || cc >= size) continue;
        reserved[rr][cc] = true;
        const inOuter = r >= 0 && r <= 6 && c >= 0 && c <= 6 && (r === 0 || r === 6 || c === 0 || c === 6);
        const inInner = r >= 2 && r <= 4 && c >= 2 && c <= 4;
        grid[rr][cc] = inOuter || inInner;
      }
    }
  }

  placeFinder(0, 0);
  placeFinder(0, size - 7);
  placeFinder(size - 7, 0);

  // Timing patterns
  for (let i = 8; i < size - 8; i++) {
    reserved[6][i] = true;
    reserved[i][6] = true;
    grid[6][i] = i % 2 === 0;
    grid[i][6] = i % 2 === 0;
  }

  // Alignment pattern at (16, 16)
  for (let r = 16; r <= 20; r++) {
    for (let c = 16; c <= 20; c++) {
      reserved[r][c] = true;
      grid[r][c] = r === 16 || r === 20 || c === 16 || c === 20 || (r === 18 && c === 18);
    }
  }

  let hash = 2166136261;
  const s = text || 'https://wsbtelemetry.pl/';
  for (let i = 0; i < s.length; i++) {
    hash ^= s.charCodeAt(i);
    hash = Math.imul(hash, 16777619);
  }

  for (let r = 0; r < size; r++) {
    for (let c = 0; c < size; c++) {
      if (reserved[r][c]) continue;
      hash ^= (r * 31 + c * 17 + s.charCodeAt((r * size + c) % s.length)) & 0xff;
      hash = Math.imul(hash, 16777619);
      grid[r][c] = (hash >>> 3) % 2 === 0;
    }
  }
  return grid;
}

export default function CydBoardEmulator({
  deviceId,
  device,
  pairing,
  latest,
  seriesPoints,
  config,
  bleState,
  onConnectBle,
  onDisconnectBle,
  onSendCommand,
  onSimulatePacket,
  onNotify,
}) {
  const [viewStyle, setViewStyle] = useState('3d'); // '3d' | 'flat'
  const [drawerOpen, setDrawerOpen] = useState(() => LS?.getItem('wsb.cydDrawerOpen') === '1');
  const [drawerTab, setDrawerTab] = useState('screen'); // 'screen' | 'recorder' | 'system' | 'simulate'
  const [page, setPage] = useState(0);
  const [apPreview, setApPreview] = useState(false);
  const [screenState, setScreenState] = useState('active'); // 'active' | 'dim' | 'off'
  const [ledMode, setLedMode] = useState('auto'); // 'auto' | 'blue' | 'green' | 'red' | 'off'
  const [ledBlink, setLedBlink] = useState(false);
  const [inverted, setInverted] = useState(true);
  const [recActive, setRecActive] = useState(false);
  const [tftToast, setTftToast] = useState('');
  const [toastInput, setToastInput] = useState('WSB Merito Lab Check');

  // Impersonation state
  const [simPreset, setSimPreset] = useState('custom');
  const [simPreview, setSimPreview] = useState(true);
  const [autoStream, setAutoStream] = useState(false);
  const [sim, setSim] = useState({
    temp_c: 25.4,
    humidity: 45.2,
    pressure_hpa: 988.2,
    aqi: 30,
    lat: 54.3757,
    lon: 18.5987,
    sats: 7,
    hdop: 1.1,
    rssi: -59,
    ldr: 580,
  });

  // WebSerial state
  const [usbConnected, setUsbConnected] = useState(false);
  const [usbLogs, setUsbLogs] = useState([]);
  const portRef = useRef(null);
  const readerRef = useRef(null);

  // Sync virtual page/LED/screen from physical device live_state when reported
  useEffect(() => {
    const ls = device?.live_state;
    if (!ls) return;
    if (Number.isInteger(ls.page) && ls.page >= 0 && ls.page <= 3) {
      setPage(ls.page);
    }
    if (typeof ls.screen_state === 'string') {
      setScreenState(ls.screen_state);
    }
    if (typeof ls.led_mode === 'string') {
      setLedMode(ls.led_mode);
    }
    if (typeof ls.inverted === 'boolean') {
      setInverted(ls.inverted);
    }
    if (typeof ls.rec_active === 'boolean') {
      setRecActive(ls.rec_active);
    }
  }, [device?.live_state]);

  // Seed impersonator values from latest real reading once
  const seededRef = useRef(false);
  useEffect(() => {
    if (!latest || seededRef.current) return;
    seededRef.current = true;
    setSim((prev) => ({
      ...prev,
      temp_c: latest.temp_c ?? prev.temp_c,
      humidity: latest.humidity ?? prev.humidity,
      pressure_hpa: latest.pressure_hpa ?? prev.pressure_hpa,
      aqi: latest.aqi ?? prev.aqi,
      lat: latest.lat ?? prev.lat,
      lon: latest.lon ?? prev.lon,
      sats: latest.sats ?? prev.sats,
      hdop: latest.hdop ?? prev.hdop,
      rssi: latest.rssi ?? prev.rssi,
    }));
  }, [latest]);

  // Flash virtual LED when new telemetry arrives
  useEffect(() => {
    if (!latest?.ts) return;
    setLedBlink(true);
    const t = setTimeout(() => setLedBlink(false), 320);
    return () => clearTimeout(t);
  }, [latest?.ts, latest?.seq]);

  // Clear virtual TFT toast after 3.5s
  useEffect(() => {
    if (!tftToast) return;
    const t = setTimeout(() => setTftToast(''), 3500);
    return () => clearTimeout(t);
  }, [tftToast]);

  // Auto-stream impersonated packets every 5s when enabled
  useEffect(() => {
    if (!autoStream || !deviceId) return;
    const id = setInterval(() => {
      handleSendSimPacket();
    }, 5000);
    return () => clearInterval(id);
  }, [autoStream, deviceId, sim, page]);

  useEffect(() => {
    LS?.setItem('wsb.cydDrawerOpen', drawerOpen ? '1' : '0');
  }, [drawerOpen]);

  useEffect(() => {
    if (!drawerOpen) return undefined;
    function onKeyDown(e) {
      if (e.key === 'Escape') setDrawerOpen(false);
    }
    window.addEventListener('keydown', onKeyDown);
    return () => window.removeEventListener('keydown', onKeyDown);
  }, [drawerOpen]);

  // Active data displayed on the virtual 320x240 TFT screen
  const activeData = useMemo(() => {
    const useSim = (drawerOpen && drawerTab === 'simulate' && simPreview) || autoStream;
    const temp = useSim ? Number(sim.temp_c) : latest?.temp_c;
    const hum = useSim ? Number(sim.humidity) : latest?.humidity;
    const pres = useSim ? Number(sim.pressure_hpa) : latest?.pressure_hpa;
    const aqi = useSim ? Number(sim.aqi) : latest?.aqi;
    const lat = useSim ? Number(sim.lat) : latest?.lat;
    const lon = useSim ? Number(sim.lon) : latest?.lon;
    const sats = useSim ? Number(sim.sats) : (latest?.sats ?? 7);
    const hdop = useSim ? Number(sim.hdop) : (latest?.hdop ?? 1.1);
    const rssi = useSim ? Number(sim.rssi) : (latest?.rssi ?? -60);
    const slp = config?.sea_level_hpa || 1013.25;
    const baroAlt =
      pres && pres > 0 ? 44330.0 * (1.0 - Math.pow(pres / slp, 0.190295)) : null;
    const gpsAlt = latest?.alt ?? baroAlt ?? 35.0;

    return {
      temp,
      hum,
      pres,
      aqi,
      lat,
      lon,
      sats,
      hdop,
      rssi,
      baroAlt,
      gpsAlt,
      fix: lat !== null && lat !== undefined && lon !== null && lon !== undefined,
      uptime_ms: latest?.uptime_ms ?? 120000,
      heap: latest?.heap ?? 199352,
      buffered: latest?.buffered ?? 0,
      ldr: useSim ? Number(sim.ldr) : (device?.live_state?.ldr ?? 580),
      backlight: device?.live_state?.backlight ?? config?.display_brightness ?? 200,
      recActive,
      recStorage: device?.live_state?.rec_storage || 'sd',
      recRows: device?.live_state?.rec_rows ?? 0,
      recPending: device?.live_state?.rec_pending ?? 0,
    };
  }, [drawerOpen, drawerTab, simPreview, autoStream, sim, latest, config, device, recActive]);

  const qrText = apPreview
    ? 'WIFI:T:WPA;S:WSB-CYD-Setup;P:merito2026;;'
    : pairing?.pair_url || `https://wsbtelemetry.pl/?device=${deviceId}`;

  const qrMatrix = useMemo(() => buildVisualQrMatrix(qrText), [qrText]);

  const sparkPoints = useMemo(() => {
    const pts = (seriesPoints || [])
      .map((p) => p.temp_c)
      .filter((v) => v !== null && v !== undefined)
      .slice(-40);
    if (activeData.temp !== null && activeData.temp !== undefined) {
      pts.push(Number(activeData.temp));
    }
    return pts;
  }, [seriesPoints, activeData.temp]);

  const sparkCoords = useMemo(() => {
    const pts = sparkPoints;
    if (pts.length < 2) return { path: 'M 6 22 L 266 22', range: '--' };
    let min = Math.min(...pts);
    let max = Math.max(...pts);
    if (max - min < 0.5) {
      min -= 0.25;
      max += 0.25;
    }
    const coords = pts.map((v, i) => {
      const x = 6 + (i / (pts.length - 1)) * 260;
      const y = 32 - ((v - min) / (max - min)) * 24;
      return `${i === 0 ? 'M' : 'L'} ${x.toFixed(1)} ${y.toFixed(1)}`;
    });
    return {
      path: coords.join(' '),
      range: `${min.toFixed(1)}..${max.toFixed(1)}C`,
    };
  }, [sparkPoints]);

  async function handleSelectTab(nextPage) {
    setPage(nextPage);
    if (screenState !== 'active') setScreenState('active');
    try {
      await onSendCommand({ cmd: 'set_page', page: nextPage });
    } catch {
      // ignore if offline
    }
  }

  async function handleRemoteToast(e) {
    e.preventDefault();
    if (!toastInput.trim()) return;
    setTftToast(toastInput.trim());
    await onSendCommand({ cmd: 'toast', message: toastInput.trim() });
  }

  async function handleLedChange(nextMode) {
    setLedMode(nextMode);
    await onSendCommand({ cmd: 'led', mode: nextMode });
  }

  async function handleScreenChange(nextState) {
    setScreenState(nextState === 'wake' ? 'active' : nextState);
    await onSendCommand({ cmd: 'screen', state: nextState });
  }

  async function handleToggleRideRec() {
    const next = !recActive;
    setRecActive(next);
    setTftToast(next ? 'Ride REC started' : 'Ride saved - uploading');
    try {
      await onSendCommand({ cmd: next ? 'start_ride' : 'stop_ride' });
    } catch {
      // ignore if offline
    }
  }

  async function handleSendSimPacket() {
    setLedBlink(true);
    setTimeout(() => setLedBlink(false), 320);
    await onSimulatePacket({
      temp_c: Number(sim.temp_c),
      humidity: Number(sim.humidity),
      pressure_hpa: Number(sim.pressure_hpa),
      aqi: Number(sim.aqi),
      lat: Number(sim.lat),
      lon: Number(sim.lon),
      sats: Number(sim.sats),
      hdop: Number(sim.hdop),
      rssi: Number(sim.rssi),
      ldr: Number(sim.ldr),
      page,
    });
  }

  async function handleToggleUsbSerial() {
    if (usbConnected) {
      try {
        if (readerRef.current) await readerRef.current.cancel();
        if (portRef.current) await portRef.current.close();
      } catch {
        // ignore
      }
      setUsbConnected(false);
      setTftToast('USB Serial disconnected');
      onNotify?.('Disconnected USB Serial monitor');
      return;
    }
    if (!('serial' in navigator)) {
      setTftToast('WebSerial requires Chrome or Edge');
      onNotify?.('USB Serial monitor requires Google Chrome or Microsoft Edge', 'warn');
      return;
    }
    try {
      const port = await navigator.serial.requestPort();
      await port.open({ baudRate: 115200 });
      portRef.current = port;
      setUsbConnected(true);
      setTftToast('USB Serial connected (115200)');
      onNotify?.('Connected to ESP32 USB Serial port at 115200 baud');

      const decoder = new TextDecoderStream();
      port.readable.pipeTo(decoder.writable);
      const reader = decoder.readable.getReader();
      readerRef.current = reader;

      let buf = '';
      while (true) {
        const { value, done } = await reader.read();
        if (done) break;
        if (value) {
          buf += value;
          const lines = buf.split(/\r?\n/);
          buf = lines.pop() || '';
          if (lines.length) {
            setUsbLogs((prev) => [...lines.reverse(), ...prev].slice(0, 40));
          }
        }
      }
    } catch {
      setUsbConnected(false);
    }
  }

  // Compute physical RGB LED color class
  const activeLedClass = useMemo(() => {
    if (ledMode === 'off') return 'led-off';
    if (ledMode === 'red') return 'led-red';
    if (ledMode === 'green') return 'led-green';
    if (ledMode === 'blue' || ledBlink) return 'led-blue';
    if (apPreview) return 'led-blue';
    if (!device?.online && !(drawerOpen && drawerTab === 'simulate') && !autoStream) return 'led-red';
    return 'led-blue';
  }, [ledMode, ledBlink, apPreview, device?.online, drawerOpen, drawerTab, autoStream]);

  // Render the 320x240 TFT Screen DOM
  const tftScreen = (
    <div
      className={`cyd-tft ${screenState === 'dim' ? 'tft-dim' : ''} ${screenState === 'off' ? 'tft-off' : ''}`}
      onClick={() => {
        if (screenState !== 'active') handleScreenChange('wake');
      }}
    >
      {/* Top Status Bar (320x24 Solid Merito Blue) */}
      <div className="cyd-tft-topbar">
        <span className="cyd-tft-brand">WSB MERITO</span>
        {apPreview ? (
          <span className="cyd-tft-pill">AP SETUP</span>
        ) : (
          <span className="cyd-tft-stat">{activeData.rssi}dB</span>
        )}
        <span className="cyd-tft-pill">MQTT</span>
        <span className="cyd-tft-stat">
          {activeData.fix ? `GPS:${activeData.sats}` : 'NOGPS'}
        </span>
        <span className="cyd-tft-stat">
          {new Date().toISOString().slice(11, 19)}
        </span>
        <span className="cyd-tft-pill">Q:{activeData.buffered}</span>
      </div>

      {/* Onboard Toast Overlay */}
      {tftToast && <div className="cyd-tft-toast">{tftToast}</div>}

      {/* Content Area (320x188) */}
      <div className="cyd-tft-body">
        {page === 0 && (
          <div className="cyd-page-env">
            <div className="cyd-env-grid">
              <div className="cyd-mini-card">
                <div className="cyd-mini-accent" />
                <div className="cyd-mini-head">
                  <span>TEMPERATURE</span>
                  <span>BME280</span>
                </div>
                <div className="cyd-mini-val">{fmt(activeData.temp, 1)} C</div>
              </div>

              <div className="cyd-mini-card">
                <div className="cyd-mini-accent" />
                <div className="cyd-mini-head">
                  <span>HUMIDITY</span>
                </div>
                <div className="cyd-mini-val cyd-blue-text">
                  {fmt(activeData.hum, 1)} %
                </div>
              </div>

              <div className="cyd-mini-card">
                <div className="cyd-mini-accent" />
                <div className="cyd-mini-head">
                  <span>PRESSURE</span>
                  <span className="cyd-blue-text">
                    Alt:{fmt(activeData.baroAlt, 0)}m
                  </span>
                </div>
                <div className="cyd-mini-val">
                  {fmt(activeData.pres, 1)} <small>hPa</small>
                </div>
              </div>

              <div className="cyd-mini-card">
                <div className="cyd-mini-accent" />
                <div className="cyd-mini-head">
                  <span>AIR QUALITY</span>
                  <span className="cyd-aqi-pill">
                    {aqiCategory(activeData.aqi).name.toUpperCase()}
                  </span>
                </div>
                <div className="cyd-mini-val">{fmt(activeData.aqi, 0)}</div>
              </div>
            </div>

            <div className="cyd-spark-card">
              <div className="cyd-mini-accent" />
              <div className="cyd-mini-head">
                <span>TEMP TREND (60 SAMPLES)</span>
                <span className="cyd-blue-text">{sparkCoords.range}</span>
              </div>
              <svg viewBox="0 0 272 36" className="cyd-spark-svg">
                <line x1="6" y1="18" x2="266" y2="18" stroke="#e4e4e7" strokeWidth="1" />
                <path d={sparkCoords.path} fill="none" stroke="#0066ff" strokeWidth="2" />
              </svg>
            </div>
          </div>
        )}

        {page === 1 && (
          <div className="cyd-page-gps">
            <div className="cyd-gps-bar">
              <div className="cyd-mini-accent" />
              <span className="cyd-blue-text">
                STATUS: {activeData.fix ? '3D FIX' : 'SEARCHING'}
              </span>
              <span className="cyd-muted-text">FixAge: 0.4s (9600b)</span>
            </div>

            <div className="cyd-gps-coords">
              <div className="cyd-mini-accent" />
              <div>
                <span className="cyd-muted-text">LAT</span>
                <strong>{fmt(activeData.lat, 6)}</strong>
              </div>
              <div>
                <span className="cyd-muted-text">LON</span>
                <strong>{fmt(activeData.lon, 6)}</strong>
              </div>
            </div>

            <div className="cyd-env-grid">
              <div className="cyd-mini-card">
                <div className="cyd-mini-accent" />
                <div className="cyd-mini-head"><span>GPS ALTITUDE</span></div>
                <div className="cyd-mini-subval">{fmt(activeData.gpsAlt, 1)} m</div>
              </div>
              <div className="cyd-mini-card">
                <div className="cyd-mini-accent" />
                <div className="cyd-mini-head"><span>BARO ALTITUDE</span></div>
                <div className="cyd-mini-subval cyd-blue-text">{fmt(activeData.baroAlt, 1)} m</div>
              </div>
              <div className="cyd-mini-card">
                <div className="cyd-mini-accent" />
                <div className="cyd-mini-head"><span>SPEED / COURSE</span></div>
                <div className="cyd-mini-subval">0.0 km/h 0d</div>
              </div>
              <div className="cyd-mini-card">
                <div className="cyd-mini-accent" />
                <div className="cyd-mini-head"><span>SATS / HDOP</span></div>
                <div className="cyd-mini-subval cyd-blue-text">
                  {activeData.sats} sats {fmt(activeData.hdop, 2)}
                </div>
              </div>
            </div>
          </div>
        )}

        {page === 2 && (
          <div className="cyd-page-qr">
            <div className="cyd-qr-box">
              <div className="cyd-qr-grid">
                {qrMatrix.map((row, rIdx) =>
                  row.map((cell, cIdx) => (
                    <span
                      key={`${rIdx}-${cIdx}`}
                      className={cell ? 'qr-on' : 'qr-off'}
                    />
                  ))
                )}
              </div>
              <span className="cyd-qr-caption">
                {apPreview ? 'Scan camera to join Wi-Fi' : 'Scan to pair on phone'}
              </span>
            </div>

            <div className="cyd-qr-info">
              <div className="cyd-qr-pill">
                {apPreview ? '1. Scan for Wi-Fi' : 'Phone Sign-In QR'}
              </div>
              {apPreview ? (
                <>
                  <p>AP: WSB-CYD-Setup</p>
                  <p>Pass: merito2026</p>
                  <p className="cyd-blue-text">Portal: 192.168.4.1</p>
                </>
              ) : (
                <>
                  <p>Scan to sign in &amp; link unit</p>
                  <p className="cyd-blue-text">
                    Code: {pairing?.claim_code || device?.claim_code || '------'}
                  </p>
                  <p className="cyd-muted-text">IP: {device?.ip || '--'}</p>
                </>
              )}
              <button
                type="button"
                className="cyd-tft-btn"
                onClick={(e) => {
                  e.stopPropagation();
                  const next = !apPreview;
                  setApPreview(next);
                  onSendCommand({ cmd: next ? 'start_ap' : 'stop_ap' }).catch(() => {});
                }}
              >
                {apPreview ? 'Exit Setup' : 'Wi-Fi Setup'}
              </button>
            </div>
          </div>
        )}

        {page === 3 && (
          <div className="cyd-page-sys">
            <div className="cyd-mini-accent" />
            <div className="cyd-sys-row">
              <span>Device / FW</span>
              <strong className="cyd-blue-text">{deviceId} (FW {device?.fw || '1.0.0'})</strong>
            </div>
            <div className="cyd-sys-row">
              <span>IP Address</span>
              <strong>{device?.ip || '--'}</strong>
            </div>
            <div className="cyd-sys-row">
              <span>Config Ver</span>
              <strong>v{config?.version || 1} ({config?.telemetry_interval_s || 10}s)</strong>
            </div>
            <div className="cyd-sys-row">
              <span>Uptime</span>
              <strong>{formatDuration(activeData.uptime_ms)}</strong>
            </div>
            <div className="cyd-sys-row">
              <span>Free Heap</span>
              <strong>{(activeData.heap / 1024).toFixed(1)} KB (Q:{activeData.buffered})</strong>
            </div>
            <div className="cyd-sys-row">
              <span>Sensors</span>
              <strong className="cyd-blue-text">BME280 | GPS:OK</strong>
            </div>
            <div className="cyd-sys-row">
              <span>Ride REC ({activeData.recStorage})</span>
              <strong className={activeData.recActive ? 'cyd-blue-text' : ''}>
                {activeData.recActive
                  ? `REC ${activeData.recRows} rows`
                  : `${activeData.recPending} queued`}
              </strong>
            </div>
            <button
              type="button"
              className="cyd-tft-btn"
              onClick={(e) => {
                e.stopPropagation();
                handleToggleRideRec();
              }}
            >
              {activeData.recActive ? 'Stop REC & Upload' : 'Start REC'}
            </button>
          </div>
        )}
      </div>

      {/* Bottom 4-Tab Bar (y=212..240) */}
      <div className="cyd-tft-navbar">
        {PAGE_LABELS.map((label, idx) => (
          <button
            key={label}
            type="button"
            className={page === idx ? 'active' : ''}
            onClick={(e) => {
              e.stopPropagation();
              handleSelectTab(idx);
            }}
          >
            {label}
          </button>
        ))}
      </div>
    </div>
  );

  return (
    <article className="card panel cyd-board-panel">
      <header className="panel-head">
        <h2>
          <Icon name="display-code" /> ESP32-2432S028R Visual Digital Twin
        </h2>

        <div className="cyd-head-actions">
          <SelectField
            icon="display-code"
            ariaLabel="Select hardware mockup view"
            value={viewStyle}
            options={VIEW_STYLE_OPTIONS}
            onChange={(val) => setViewStyle(val)}
          />

          <SwitchField
            checked={drawerOpen}
            onChange={(open) => setDrawerOpen(open)}
            label="Board Controls"
          />
        </div>
      </header>

      <div className={`cyd-split-shell ${drawerOpen ? 'drawer-open' : ''}`}>
        {/* Main Stage: Full-Width 3D or 2D CYD Hardware Mockup */}
        <div className="cyd-stage-wrap">
          {viewStyle === 'flat' ? (
            <div className="cyd-pcb-board">
              <span className="cyd-hole hole-tl" />
              <span className="cyd-hole hole-tr" />
              <span className="cyd-hole hole-bl" />
              <span className="cyd-hole hole-br" />
              <div className="cyd-ribbon" title="TFT FPC Ribbon" />
              <div className="cyd-bezel">{tftScreen}</div>
              <div className="cyd-right-rail">
                <div
                  className={`cyd-rgb-led ${activeLedClass}`}
                  title="Onboard RGB LED (GPIO 4/16/17)"
                />
                <div className="cyd-ic-block" />
                <div className="cyd-ldr-sensor" title={`LDR GPIO 34 (${activeData.ldr})`} />
              </div>
            </div>
          ) : (
            <CydThreeView
              page={page}
              apPreview={apPreview}
              screenState={screenState}
              tftToast={tftToast}
              activeData={activeData}
              activeLedClass={activeLedClass}
              ledMode={ledMode}
              deviceId={deviceId}
              device={device}
              pairing={pairing}
              config={config}
              qrMatrix={qrMatrix}
              sparkPoints={sparkPoints}
              onSelectTab={handleSelectTab}
              onToggleAp={() => {
                const next = !apPreview;
                setApPreview(next);
                onSendCommand({ cmd: next ? 'start_ap' : 'stop_ap' }).catch(() => {});
              }}
              onToggleRideRec={handleToggleRideRec}
              onWakeScreen={() => handleScreenChange('wake')}
              onPressBootButton={() => {
                const next = (page + 1) % 4;
                setTftToast(`BOOT: ${PAGE_TITLES[next]} + sensor read`);
                setPage(next);
                if (screenState !== 'active') setScreenState('active');
                onSendCommand(
                  { cmd: 'set_page', page: next },
                  `Pressed BOOT button: switched ${deviceId} to ${PAGE_TITLES[next]} tab & sampled sensors`
                ).catch(() => {});
                onSendCommand({ cmd: 'sample_now' }, null).catch(() => {});
              }}
              onPressResetButton={() => {
                setTftToast('RST: Restarting ESP32 board...');
                onSendCommand({ cmd: 'reboot' }).catch(() => {});
              }}
              onCycleLedMode={(nextMode) => {
                const ledLabel =
                  LED_OPTIONS.find((o) => o.key === nextMode)?.label || nextMode.toUpperCase();
                setTftToast(`RGB LED: ${ledLabel}`);
                handleLedChange(nextMode);
              }}
            />
          )}
          <p className="muted small center">
            Click the bottom tabs (<strong>Env</strong>, <strong>GPS</strong>, <strong>QR/Wi-Fi</strong>, <strong>System</strong>) on the screen above to switch both the mockup and your physical ESP32 screen.
          </p>
        </div>

        {/* Docked Right Control Drawer (4 Regrouped Tabs) */}
        {drawerOpen && (
          <aside
            id="cyd-controls-drawer"
            className="cyd-right-drawer"
            aria-label="Board remote controls and simulator"
          >
            <div className="cyd-drawer-head">
              <div className="cyd-drawer-title">
                <h3>Board Controls</h3>
                <span className="mono muted small">
                  {deviceId} · {device?.online ? 'MQTT online' : 'offline'}
                </span>
              </div>
              <button
                type="button"
                className="btn"
                onClick={() => setDrawerOpen(false)}
              >
                Close
              </button>
            </div>

            <div className="cyd-drawer-cat">
              <span className="cfg-label">Control Group</span>
              <SelectField
                icon="settings-sliders"
                ariaLabel="Select board control group"
                value={drawerTab}
                options={DRAWER_CATEGORY_OPTIONS}
                onChange={(val) => setDrawerTab(val)}
              />
            </div>

            <div className="cyd-drawer-body">
              {/* Tab 1: Screen & LED */}
              {drawerTab === 'screen' && (
                <div className="cyd-drawer-pane">
                  <div className="cfg-field">
                    <span className="cfg-label">Onboard Screen Page</span>
                    <SelectField
                      icon="display-code"
                      ariaLabel="Select onboard screen tab"
                      value={page}
                      options={SCREEN_TAB_OPTIONS}
                      onChange={(val) => handleSelectTab(Number(val))}
                    />
                  </div>

                  <div className="cfg-field">
                    <span className="cfg-label">Backlight Power Mode</span>
                    <SelectField
                      icon="bulb"
                      ariaLabel="Select backlight power mode"
                      value={screenState === 'active' ? 'wake' : screenState}
                      options={SCREEN_POWER_OPTIONS}
                      onChange={(val) => handleScreenChange(val)}
                    />
                  </div>

                  <div className="cfg-field">
                    <span className="cfg-label">5050 RGB Status LED</span>
                    <SelectField
                      icon="bulb"
                      ariaLabel="Select RGB status LED color"
                      value={ledMode}
                      options={LED_SELECT_OPTIONS}
                      onChange={(val) => handleLedChange(val)}
                    />
                  </div>

                  <div className="cyd-toggle-list">
                    <SwitchField
                      checked={screenState !== 'off'}
                      onChange={(awake) => handleScreenChange(awake ? 'wake' : 'off')}
                      label="Screen Backlight Awake"
                    />
                    <SwitchField
                      checked={inverted}
                      onChange={(nextInv) => {
                        setInverted(nextInv);
                        setTftToast('Display color polarity flipped');
                        onSendCommand({ cmd: 'invert' });
                      }}
                      label="Inverted TFT Color Polarity"
                    />
                  </div>

                  <form className="cfg-field" onSubmit={handleRemoteToast}>
                    <span className="cfg-label">On-Screen Banner Message</span>
                    <div className="pw-row">
                      <input
                        type="text"
                        className="flex-1"
                        maxLength={42}
                        value={toastInput}
                        onChange={(e) => setToastInput(e.target.value)}
                        placeholder="Message for ESP32 screen"
                      />
                      <button type="submit" className="btn">
                        Send
                      </button>
                    </div>
                  </form>
                </div>
              )}

              {/* Tab 2: Recorder & Sensors */}
              {drawerTab === 'recorder' && (
                <div className="cyd-drawer-pane">
                  <div className="cyd-rec-summary">
                    <div>
                      <span className="muted small">Storage</span>
                      <strong className="mono">{String(activeData.recStorage || 'sd').toUpperCase()}</strong>
                    </div>
                    <div>
                      <span className="muted small">State</span>
                      <strong>{activeData.recActive ? `REC (${activeData.recRows})` : 'Idle'}</strong>
                    </div>
                    <div>
                      <span className="muted small">Queued</span>
                      <strong className="mono">{activeData.recPending}</strong>
                    </div>
                  </div>

                  <div className="cyd-toggle-list">
                    <SwitchField
                      checked={recActive}
                      onChange={(enable) => {
                        setRecActive(enable);
                        setTftToast(enable ? 'Ride REC started' : 'Ride saved - uploading');
                        onSendCommand({ cmd: enable ? 'start_ride' : 'stop_ride' });
                      }}
                      label="Active Ride Recording (2s GPS & Sensors)"
                    />
                  </div>

                  <div className="cfg-field">
                    <span className="cfg-label">Sync &amp; Sensor Polling</span>
                    <button
                      type="button"
                      className="btn cyd-full-btn"
                      onClick={() => {
                        setTftToast('Syncing queued rides...');
                        onSendCommand({ cmd: 'sync_rides' });
                      }}
                    >
                      Sync Queued Rides
                    </button>
                    <button
                      type="button"
                      className="btn cyd-full-btn"
                      onClick={() => {
                        setTftToast('Reading BME280 + GPS sensors now...');
                        onSendCommand({ cmd: 'sample_now' });
                      }}
                    >
                      Read Sensors Now
                    </button>
                  </div>
                </div>
              )}

              {/* Tab 3: System & Serial */}
              {drawerTab === 'system' && (
                <div className="cyd-drawer-pane">
                  <div className="cyd-toggle-list">
                    <SwitchField
                      checked={apPreview}
                      onChange={(next) => {
                        setApPreview(next);
                        if (next) setPage(2);
                        setTftToast(
                          next
                            ? 'Wi-Fi Setup AP active (192.168.4.1)'
                            : 'Closed Wi-Fi Setup AP'
                        );
                        onSendCommand({ cmd: next ? 'start_ap' : 'stop_ap' });
                      }}
                      label="Wi-Fi Setup Hotspot (192.168.4.1)"
                    />
                    <SwitchField
                      checked={usbConnected}
                      onChange={() => handleToggleUsbSerial()}
                      label="USB Serial Monitor (115200 baud)"
                    />
                    <SwitchField
                      checked={Boolean(bleState?.connected)}
                      onChange={(want) => (want ? onConnectBle?.() : onDisconnectBle?.())}
                      label={
                        bleState?.connected
                          ? `Bluetooth Connected (${bleState.name})`
                          : 'Bluetooth (BLE) Direct Link'
                      }
                    />
                  </div>

                  {usbConnected && (
                    <div className="cyd-usb-console mono small">
                      {usbLogs.length === 0
                        ? 'Listening on USB Serial (115200 baud)...'
                        : usbLogs.map((l, i) => <div key={i}>{l}</div>)}
                    </div>
                  )}

                  <div className="cfg-field">
                    <span className="cfg-label">Wireless &amp; Hardware Actions</span>
                    <button
                      type="button"
                      className="btn cyd-full-btn"
                      onClick={() => {
                        setTftToast('Starting Wi-Fi OTA update...');
                        onSendCommand({ cmd: 'ota_update' });
                      }}
                    >
                      Install Latest OTA Firmware
                    </button>
                    <button
                      type="button"
                      className="btn cyd-full-btn"
                      onClick={() => {
                        setTftToast('Restarting ESP32 firmware...');
                        onSendCommand({ cmd: 'reboot' });
                      }}
                    >
                      Restart ESP32 Board
                    </button>
                  </div>
                </div>
              )}

              {/* Tab 4: Simulate / Impersonate */}
              {drawerTab === 'simulate' && (
                <div className="cyd-drawer-pane">
                  <div className="cfg-field">
                    <span className="cfg-label">Scenario Preset</span>
                    <SelectField
                      icon="chart-line-up"
                      ariaLabel="Select simulation scenario preset"
                      value={simPreset}
                      options={SIM_PRESET_OPTIONS}
                      onChange={(presetKey) => {
                        setSimPreset(presetKey);
                        if (SIM_PRESETS[presetKey]) {
                          setSim((prev) => ({ ...prev, ...SIM_PRESETS[presetKey] }));
                        }
                      }}
                    />
                  </div>

                  <div className="cyd-toggle-list">
                    <SwitchField
                      checked={simPreview}
                      onChange={(v) => setSimPreview(v)}
                      label="Live Preview on 3D TFT Screen"
                    />
                    <SwitchField
                      checked={autoStream}
                      onChange={(enabled) => {
                        setAutoStream(enabled);
                        onNotify?.(
                          enabled
                            ? `Started streaming simulated readings every 5 seconds for ${deviceId}`
                            : `Stopped automatic simulated stream for ${deviceId}`
                        );
                      }}
                      label="Auto-stream Every 5 Seconds"
                    />
                  </div>

                  <div className="cfg-field">
                    <span className="cfg-label">Environment Sensors</span>
                    <div className="cyd-sim-grid-2">
                      <div>
                        <small className="muted">Temp (°C)</small>
                        <NumberField
                          value={sim.temp_c}
                          min={-20}
                          max={60}
                          step={0.5}
                          unit="°C"
                          onChange={(v) => {
                            setSimPreset('custom');
                            setSim((p) => ({ ...p, temp_c: v }));
                          }}
                        />
                      </div>
                      <div>
                        <small className="muted">Humidity (%)</small>
                        <NumberField
                          value={sim.humidity}
                          min={0}
                          max={100}
                          step={1}
                          unit="%"
                          onChange={(v) => {
                            setSimPreset('custom');
                            setSim((p) => ({ ...p, humidity: v }));
                          }}
                        />
                      </div>
                      <div>
                        <small className="muted">Pressure (hPa)</small>
                        <NumberField
                          value={sim.pressure_hpa}
                          min={880}
                          max={1080}
                          step={0.5}
                          unit="hPa"
                          onChange={(v) => {
                            setSimPreset('custom');
                            setSim((p) => ({ ...p, pressure_hpa: v }));
                          }}
                        />
                      </div>
                      <div>
                        <small className="muted">AQI (0–500)</small>
                        <NumberField
                          value={sim.aqi}
                          min={0}
                          max={500}
                          step={5}
                          onChange={(v) => {
                            setSimPreset('custom');
                            setSim((p) => ({ ...p, aqi: v }));
                          }}
                        />
                      </div>
                    </div>
                  </div>

                  <div className="cfg-field">
                    <span className="cfg-label">GPS, Wi-Fi &amp; Light</span>
                    <div className="cyd-sim-grid-2">
                      <div>
                        <small className="muted">Latitude</small>
                        <NumberField
                          value={sim.lat}
                          min={-90}
                          max={90}
                          step={0.0005}
                          onChange={(v) => {
                            setSimPreset('custom');
                            setSim((p) => ({ ...p, lat: v }));
                          }}
                        />
                      </div>
                      <div>
                        <small className="muted">Longitude</small>
                        <NumberField
                          value={sim.lon}
                          min={-180}
                          max={180}
                          step={0.0005}
                          onChange={(v) => {
                            setSimPreset('custom');
                            setSim((p) => ({ ...p, lon: v }));
                          }}
                        />
                      </div>
                      <div>
                        <small className="muted">RSSI (dBm)</small>
                        <NumberField
                          value={sim.rssi}
                          min={-105}
                          max={-25}
                          step={2}
                          unit="dBm"
                          onChange={(v) => {
                            setSimPreset('custom');
                            setSim((p) => ({ ...p, rssi: v }));
                          }}
                        />
                      </div>
                      <div>
                        <small className="muted">Light (LDR)</small>
                        <NumberField
                          value={sim.ldr}
                          min={0}
                          max={4095}
                          step={100}
                          onChange={(v) => {
                            setSimPreset('custom');
                            setSim((p) => ({ ...p, ldr: v }));
                          }}
                        />
                      </div>
                    </div>
                  </div>

                  <div className="cyd-sim-footer">
                    <button
                      type="button"
                      className="btn cyd-full-btn"
                      onClick={handleSendSimPacket}
                    >
                      Publish Simulated Reading
                    </button>
                  </div>
                </div>
              )}
            </div>
          </aside>
        )}
      </div>
    </article>
  );
}
