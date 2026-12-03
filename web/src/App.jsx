import React, { useCallback, useEffect, useRef, useState } from 'react';
import Icon from './components/Icon';
import TopHeader from './components/TopHeader';
import VerticalTabsNav, { NAV_PAGES } from './components/VerticalTabsNav';
import LoginView from './components/LoginView';
import MetricCards from './components/MetricCards';
import TrendChart from './components/TrendChart';
import InteractiveMap from './components/InteractiveMap';
import CalibrationPanel from './components/CalibrationPanel';
import RecentReadingsTable from './components/RecentReadingsTable';
import LogsPanel from './components/LogsPanel';
import RidesPanel from './components/RidesPanel';
import CydBoardEmulator from './components/CydBoardEmulator';
import ProfileModal from './components/ProfileModal';
import GpsConsentModal from './components/GpsConsentModal';
import { describeOffset } from './components/GpsPrivacyControls';
import RegisterDeviceModal from './components/RegisterDeviceModal';
import FirmwareBluetoothPanel from './components/FirmwareBluetoothPanel';
import { WsbBleClient } from './lib/bleClient';

const LS = typeof window !== 'undefined' ? window.localStorage : null;

function describeCommandToast(payload, deviceId) {
  const unit = deviceId || 'ESP32';
  switch (payload?.cmd) {
    case 'set_page': {
      const tabs = ['Environment', 'GPS Fix', 'QR & Wi-Fi', 'System Info'];
      const tabName = tabs[payload.page] || `Page ${payload.page}`;
      return `Switched ${unit} screen to the ${tabName} tab`;
    }
    case 'toast':
      return `Displayed banner on ${unit} screen: "${payload.message}"`;
    case 'led': {
      const modes = {
        auto: 'Auto Status',
        blue: 'Solid Blue',
        green: 'Solid Green',
        red: 'Solid Red',
        off: 'Off',
      };
      return `Set ${unit} RGB status LED to ${modes[payload.mode] || payload.mode}`;
    }
    case 'screen':
      if (payload.state === 'wake' || payload.state === 'active') {
        return `Woke up ${unit} screen (full brightness)`;
      }
      if (payload.state === 'dim') {
        return `Dimmed ${unit} screen to 10% power`;
      }
      if (payload.state === 'off') {
        return `Put ${unit} screen to sleep`;
      }
      return `Updated ${unit} screen power mode`;
    case 'sample_now':
      return `Requested immediate sensor reading & MQTT publish from ${unit}`;
    case 'invert':
      return `Flipped ${unit} display color polarity (saved to onboard memory)`;
    case 'start_ap':
      return `Opened ${unit} Wi-Fi Setup hotspot (WSB-CYD-Setup at 192.168.4.1)`;
    case 'stop_ap':
      return `Closed ${unit} Wi-Fi Setup hotspot and resumed normal Wi-Fi`;
    case 'start_ride':
      return `Started ride recording on ${unit} (auto-selects microSD or Flash)`;
    case 'stop_ride':
      return `Stopped ride recording on ${unit} — uploading track to dashboard`;
    case 'sync_rides':
      return `Requested immediate upload of queued ride files on ${unit}`;
    case 'ble_start':
      return `Enabled Bluetooth pairing mode on ${unit} for 5 minutes`;
    case 'ble_stop':
      return `Turned off Bluetooth advertising on ${unit}`;
    case 'ota_update':
      return `Triggered wireless OTA firmware update on ${unit}`;
    case 'reboot':
      return `Restarting ${unit} board — reconnecting in ~5 seconds`;
    default:
      return `Sent ${payload?.cmd || 'control'} update to ${unit}`;
  }
}

const VALID_ROUTES = new Set(['/', '/rides', '/board', '/calibration', '/logs']);

function normalizeRoute(pathname) {
  if (!pathname || pathname === '/overview' || pathname === '/login') return '/';
  const trimmed = pathname.length > 1 && pathname.endsWith('/') ? pathname.slice(0, -1) : pathname;
  return VALID_ROUTES.has(trimmed) ? trimmed : '/';
}

function getInitialQrToken() {
  if (typeof window === 'undefined') return null;
  const sp = new URLSearchParams(window.location.search);
  return sp.get('p') || sp.get('pair') || null;
}

export default function App() {
  const [authState, setAuthState] = useState('checking'); // 'checking' | 'guest' | 'authed'
  const [user, setUser] = useState('');
  const [profile, setProfile] = useState(null);
  const [pairToken, setPairToken] = useState(() => getInitialQrToken());

  const [devices, setDevices] = useState([]);
  const [deviceId, setDeviceId] = useState(() => LS?.getItem('wsb.device') || '');
  const [metric, setMetric] = useState(() => LS?.getItem('wsb.metric') || 'temp_c');
  const [hours, setHours] = useState(() => parseFloat(LS?.getItem('wsb.hours') || '1'));

  const [detail, setDetail] = useState(null);
  const [seriesPoints, setSeriesPoints] = useState([]);
  const [trackPoints, setTrackPoints] = useState([]);
  const [recent, setRecent] = useState([]);
  const [logs, setLogs] = useState([]);

  const [showProfileModal, setShowProfileModal] = useState(false);
  const [showRegisterModal, setShowRegisterModal] = useState(false);
  const [consentDismissed, setConsentDismissed] = useState({});

  const [liveStatus, setLiveStatus] = useState({ mode: 'connecting', text: 'connecting…' });
  const [pulse, setPulse] = useState(false);
  const [utcClock, setUtcClock] = useState('');
  const [toast, setToast] = useState(null);
  const [activeRoute, setActiveRoute] = useState(() =>
    typeof window !== 'undefined' ? normalizeRoute(window.location.pathname) : '/'
  );
  const [rideEventSeq, setRideEventSeq] = useState(0);
  const [rideCount, setRideCount] = useState(null);
  const [ridesIndex, setRidesIndex] = useState([]);
  const [requestedRideId, setRequestedRideId] = useState(null);
  const [selectedRideDetail, setSelectedRideDetail] = useState(null);
  const [logSearchQuery, setLogSearchQuery] = useState('');
  const [bleState, setBleState] = useState({
    connected: false,
    connecting: false,
    name: '',
    packets: 0,
    relayToServer: true,
  });

  const bleClientRef = useRef(null);
  const bleRelayRef = useRef(true);
  bleRelayRef.current = bleState.relayToServer;

  const deviceIdRef = useRef(deviceId);
  deviceIdRef.current = deviceId;

  const showToast = useCallback((msg, kind = 'ok') => {
    setToast({ msg, kind });
  }, []);

  const navigateTo = useCallback((path) => {
    const next = normalizeRoute(path);
    setActiveRoute(next);
    if (typeof window !== 'undefined' && window.location.pathname !== next) {
      window.history.pushState({}, '', next);
    }
  }, []);

  useEffect(() => {
    if (typeof window === 'undefined') return undefined;
    function onPopState() {
      setActiveRoute(normalizeRoute(window.location.pathname));
    }
    window.addEventListener('popstate', onPopState);
    return () => window.removeEventListener('popstate', onPopState);
  }, []);

  useEffect(() => {
    if (!toast) return;
    const t = setTimeout(() => setToast(null), 3500);
    return () => clearTimeout(t);
  }, [toast]);

  const api = useCallback(async (path, opts = {}) => {
    const r = await fetch(path, {
      credentials: 'same-origin',
      headers: opts.body ? { 'Content-Type': 'application/json' } : {},
      ...opts,
    });
    if (r.status === 401) {
      setAuthState('guest');
      throw new Error('unauthorized');
    }
    const body = r.headers.get('content-type')?.includes('json')
      ? await r.json()
      : await r.text();
    if (!r.ok) {
      throw new Error(typeof body?.detail === 'string' ? body.detail : `HTTP ${r.status}`);
    }
    return body;
  }, []);

  const refreshDevices = useCallback(
    async (preferredId) => {
      const list = await api('/api/devices');
      setDevices(list);
      if (list.length > 0) {
        const saved = preferredId || LS?.getItem('wsb.device');
        const chosen = list.some((d) => d.id === saved) ? saved : list[0].id;
        setDeviceId(chosen);
      }
      return list;
    },
    [api]
  );

  // Check session on startup
  useEffect(() => {
    fetch('/api/auth/me', { credentials: 'same-origin' })
      .then(async (r) => {
        if (!r.ok) {
          setAuthState('guest');
          return;
        }
        const data = await r.json();
        setUser(data.user);
        setProfile(data.profile || { username: data.user });
        setAuthState('authed');
      })
      .catch(() => setAuthState('guest'));
  }, []);

  // Load device list when authenticated (and auto-claim if opened via QR code)
  useEffect(() => {
    if (authState !== 'authed') return;
    (async () => {
      let preferred = null;
      if (pairToken) {
        try {
          const res = await api('/api/devices/claim', {
            method: 'POST',
            body: JSON.stringify({ code: pairToken }),
          });
          preferred = res.device?.id;
          showToast(`Linked ESP32 unit ${preferred} to your profile`);
        } catch {
          // ignore if token expired
        }
        setPairToken(null);
        window.history.replaceState({}, '', '/');
      }
      await refreshDevices(preferred);
    })().catch((e) => {
      if (e.message !== 'unauthorized') showToast(e.message, 'err');
    });
  }, [authState]);

  const loadDeviceDetail = useCallback(
    async (id) => {
      if (!id) return;
      const d = await api(`/api/devices/${encodeURIComponent(id)}`);
      setDetail(d);
    },
    [api]
  );

  const loadSeries = useCallback(
    async (id, h) => {
      if (!id) return;
      const pts = Math.min(600, Math.max(60, Math.round((h * 3600) / 10)));
      const res = await api(
        `/api/devices/${encodeURIComponent(id)}/series?hours=${h}&points=${pts}`
      );
      setSeriesPoints(res.points || []);
    },
    [api]
  );

  const loadTrack = useCallback(
    async (id, h) => {
      if (!id) return;
      const pts = await api(
        `/api/devices/${encodeURIComponent(id)}/track?hours=${Math.max(h, 24)}`
      );
      setTrackPoints(pts || []);
    },
    [api]
  );

  const loadRecent = useCallback(
    async (id) => {
      if (!id) return;
      const rows = await api(
        `/api/devices/${encodeURIComponent(id)}/telemetry?limit=25&order=desc&hours=720`
      );
      setRecent(rows || []);
    },
    [api]
  );

  const loadLogs = useCallback(
    async (id) => {
      const q = id ? `?device_id=${encodeURIComponent(id)}&limit=120` : '?limit=120';
      const rows = await api(`/api/logs${q}`);
      setLogs(rows || []);
    },
    [api]
  );

  const loadRidesIndex = useCallback(
    async (id) => {
      if (!id) {
        setRidesIndex([]);
        setRideCount(null);
        return;
      }
      const rows = await api(`/api/devices/${encodeURIComponent(id)}/rides?limit=50`);
      const list = Array.isArray(rows) ? rows : [];
      setRidesIndex(list);
      setRideCount(list.length);
    },
    [api]
  );

  // Load device data when deviceId changes
  useEffect(() => {
    if (authState !== 'authed' || !deviceId) return;
    LS?.setItem('wsb.device', deviceId);
    Promise.all([
      loadDeviceDetail(deviceId),
      loadSeries(deviceId, hours),
      loadTrack(deviceId, hours),
      loadRecent(deviceId),
      loadLogs(deviceId),
      loadRidesIndex(deviceId),
    ]).catch((e) => {
      if (e.message !== 'unauthorized') showToast(e.message, 'err');
    });
  }, [authState, deviceId]);

  useEffect(() => {
    if (authState !== 'authed' || !deviceId || !rideEventSeq) return;
    loadRidesIndex(deviceId).catch(() => {});
  }, [authState, deviceId, rideEventSeq, loadRidesIndex]);

  useEffect(() => {
    if (authState !== 'authed' || !deviceId) return;
    LS?.setItem('wsb.hours', String(hours));
    loadSeries(deviceId, hours).catch(() => {});
    loadTrack(deviceId, hours).catch(() => {});
  }, [hours]);

  useEffect(() => {
    LS?.setItem('wsb.metric', metric);
  }, [metric]);

  // WebSocket live stream + automatic HTTP polling fallback
  useEffect(() => {
    if (authState !== 'authed') return;
    let ws = null;
    let pollTimer = null;
    let reconnectTimer = null;
    let backoff = 1000;
    let unmounted = false;

    function startPolling() {
      if (pollTimer || unmounted) return;
      pollTimer = setInterval(() => {
        const id = deviceIdRef.current;
        if (!id) return;
        Promise.all([loadDeviceDetail(id), loadRecent(id)]).catch(() => {
          setLiveStatus({ mode: 'off', text: 'offline' });
        });
      }, 5000);
    }

    function stopPolling() {
      if (pollTimer) {
        clearInterval(pollTimer);
        pollTimer = null;
      }
    }

    function handleEvent(ev) {
      const activeId = deviceIdRef.current;
      if (ev.type === 'telemetry' && ev.data?.device_id === activeId) {
        const t = ev.data;
        const tsSec = Math.floor(Date.parse(t.ts) / 1000);
        setDetail((prev) =>
          prev
            ? {
                ...prev,
                latest: t,
                last_fix: t.gps_fix
                  ? {
                      ts: t.ts,
                      lat: t.lat,
                      lon: t.lon,
                      alt: t.alt,
                      sats: t.sats,
                      hdop: t.hdop,
                    }
                  : prev.last_fix,
              }
            : prev
        );
        setSeriesPoints((prev) => [
          ...prev,
          {
            t: tsSec,
            temp_c: t.temp_c,
            humidity: t.humidity,
            pressure_hpa: t.pressure_hpa,
            aqi: t.aqi,
          },
        ]);
        if (t.gps_fix && t.lat !== null && t.lon !== null) {
          setTrackPoints((prev) => [
            ...prev,
            { ts: t.ts, lat: t.lat, lon: t.lon, alt: t.alt, speed_kmh: t.speed_kmh },
          ]);
        }
        setRecent((prev) => {
          const next = [t, ...prev];
          next.sort((a, b) => (a.ts < b.ts ? 1 : -1));
          return next.slice(0, 25);
        });
        setPulse(true);
        setTimeout(() => setPulse(false), 300);
      } else if (ev.type === 'status' && ev.device?.id === activeId) {
        setDetail((prev) => (prev ? { ...prev, device: ev.device } : prev));
      } else if (ev.type === 'config' && ev.device_id === activeId) {
        setDetail((prev) =>
          prev
            ? {
                ...prev,
                config: { ...ev.config, _updated_at: new Date().toISOString() },
              }
            : prev
        );
      } else if (ev.type === 'log' && ev.data) {
        setLogs((prev) => [ev.data, ...prev].slice(0, 150));
      } else if (ev.type === 'ride' && ev.device_id === activeId) {
        setRideEventSeq((n) => n + 1);
        if (ev.action === 'uploaded' && ev.ride) {
          showToast(
            `Uploaded ride ${ev.ride.filename} (${ev.ride.sample_count} samples) from ${activeId}`
          );
        }
      }
    }

    function connect() {
      if (unmounted) return;
      const proto = window.location.protocol === 'https:' ? 'wss' : 'ws';
      ws = new WebSocket(`${proto}://${window.location.host}/ws`);
      setLiveStatus({ mode: 'connecting', text: 'connecting…' });

      ws.onopen = () => {
        if (unmounted) return;
        backoff = 1000;
        setLiveStatus({ mode: 'on', text: 'live stream' });
        stopPolling();
      };

      ws.onmessage = (m) => {
        try {
          handleEvent(JSON.parse(m.data));
        } catch {
          // ignore
        }
      };

      ws.onclose = (e) => {
        if (unmounted) return;
        if (e.code === 4401) {
          setAuthState('guest');
          return;
        }
        setLiveStatus({ mode: 'poll', text: 'polling (5s)' });
        startPolling();
        reconnectTimer = setTimeout(connect, backoff);
        backoff = Math.min(backoff * 2, 30000);
      };
    }

    connect();
    const statsRefresh = setInterval(() => {
      if (deviceIdRef.current) loadDeviceDetail(deviceIdRef.current).catch(() => {});
    }, 60000);

    return () => {
      unmounted = true;
      stopPolling();
      clearTimeout(reconnectTimer);
      clearInterval(statsRefresh);
      if (ws) ws.close();
    };
  }, [authState, loadDeviceDetail, loadRecent]);

  // 1-second UTC clock
  useEffect(() => {
    const updateClock = () => {
      setUtcClock(`${new Date().toISOString().slice(11, 19)} UTC`);
    };
    updateClock();
    const id = setInterval(updateClock, 1000);
    return () => clearInterval(id);
  }, []);

  async function handleSaveConfig(payload) {
    const saved = await api(`/api/devices/${encodeURIComponent(deviceId)}/config`, {
      method: 'PUT',
      body: JSON.stringify(payload),
    });
    setDetail((prev) =>
      prev
        ? {
            ...prev,
            config: { ...saved, _updated_at: new Date().toISOString(), _updated_by: user },
          }
        : prev
    );
    showToast(
      saved.pushed
        ? `Saved calibration v${saved.version} and pushed live to ${deviceId}`
        : `Saved calibration v${saved.version} for ${deviceId} (queued for next connection)`,
      'ok'
    );
    return saved;
  }

  async function handleSaveProfile(payload) {
    const updated = await api('/api/auth/profile', {
      method: 'PUT',
      body: JSON.stringify(payload),
    });
    setProfile(updated);
    showToast('Saved your user profile details');
  }

  async function handleChangePassword(payload) {
    await api('/api/auth/password', {
      method: 'POST',
      body: JSON.stringify(payload),
    });
    showToast('Updated your account password');
  }

  async function handleRegisterDevice(payload) {
    const created = await api('/api/devices', {
      method: 'POST',
      body: JSON.stringify(payload),
    });
    await refreshDevices(created.device?.id);
    showToast(`Registered new ESP32 unit ${created.device?.id}`);
    return created;
  }

  async function handleClaimDevice(payload) {
    const res = await api('/api/devices/claim', {
      method: 'POST',
      body: JSON.stringify(payload),
    });
    await refreshDevices(res.device?.id);
    showToast(`Linked ESP32 unit ${res.device?.id} to your profile`);
    return res;
  }

  async function handleLogout() {
    await fetch('/api/auth/logout', { method: 'POST', credentials: 'same-origin' });
    setAuthState('guest');
    setUser('');
    setProfile(null);
    showToast('Signed out of WSB Merito Telemetry Hub');
  }

  async function handleClearLogs() {
    await api(`/api/logs?device_id=${encodeURIComponent(deviceId)}`, { method: 'DELETE' });
    await loadLogs(deviceId);
    showToast(`Cleared diagnostic logs for ${deviceId || 'all devices'}`);
  }

  async function handleSendCommand(payload, customToast) {
    if (bleClientRef.current?.connected && payload?.cmd !== 'ota_update') {
      try {
        await bleClientRef.current.sendCommand(payload);
        if (customToast !== null) {
          showToast(customToast || `${describeCommandToast(payload, deviceId)} (via Bluetooth)`);
        }
        return { ok: true, sent: true, transport: 'ble', command: payload };
      } catch {
        // Fall back to server MQTT dispatch if BLE write fails
      }
    }
    const res = await api(`/api/devices/${encodeURIComponent(deviceId)}/command`, {
      method: 'POST',
      body: JSON.stringify(payload),
    });
    if (customToast !== null) {
      showToast(customToast || describeCommandToast(payload, deviceId));
    }
    return res;
  }

  async function handleConnectBle() {
    if (!bleClientRef.current) {
      bleClientRef.current = new WsbBleClient();
    }
    setBleState((prev) => ({ ...prev, connecting: true }));
    try {
      const info = await bleClientRef.current.connect({
        onTelemetry: async (pkt) => {
          setBleState((prev) => ({ ...prev, packets: prev.packets + 1 }));
          setPulse(true);
          setTimeout(() => setPulse(false), 380);

          const flat = {
            ts: pkt.ts || new Date().toISOString(),
            seq: pkt.seq,
            transport: 'ble',
            gps_fix: pkt.gps?.fix ? 1 : 0,
            lat: pkt.gps?.fix ? pkt.gps.lat : null,
            lon: pkt.gps?.fix ? pkt.gps.lon : null,
            alt: pkt.gps?.alt ?? null,
            speed_kmh: pkt.gps?.speed_kmh ?? null,
            course: pkt.gps?.course ?? null,
            sats: pkt.gps?.sats ?? null,
            hdop: pkt.gps?.hdop ?? null,
            temp_c: pkt.env?.temp_c ?? null,
            humidity: pkt.env?.humidity ?? null,
            pressure_hpa: pkt.env?.pressure_hpa ?? null,
            gas_kohm: pkt.env?.gas_kohm ?? null,
            aqi: pkt.env?.aqi ?? null,
            aqi_source: pkt.env?.aqi_source ?? null,
            eco2_ppm: pkt.env?.eco2_ppm ?? null,
            tvoc_ppb: pkt.env?.tvoc_ppb ?? null,
            rssi: pkt.sys?.rssi ?? null,
            heap: pkt.sys?.heap ?? null,
            fw: pkt.sys?.fw ?? null,
          };
          setDetail((prev) => (prev ? { ...prev, latest: { ...(prev.latest || {}), ...flat } } : prev));

          const targetId = pkt.device_id || deviceIdRef.current;
          if (bleRelayRef.current && targetId) {
            try {
              await api(`/api/devices/${encodeURIComponent(targetId)}/ble-ingest`, {
                method: 'POST',
                body: JSON.stringify(pkt),
              });
            } catch {
              // Offline or unreachable server: local live UI still updates
            }
          }
        },
        onDisconnect: () => {
          setBleState((prev) => ({ ...prev, connected: false, connecting: false, name: '' }));
          showToast('Bluetooth disconnected from ESP32', 'warn');
        },
      });
      setBleState((prev) => ({
        ...prev,
        connected: true,
        connecting: false,
        name: info.name,
        packets: 0,
      }));
      showToast(`Connected to ${info.name} over Bluetooth`);
    } catch (err) {
      setBleState((prev) => ({ ...prev, connected: false, connecting: false }));
      if (err?.name !== 'NotFoundError') {
        showToast(err.message || 'Bluetooth connection failed', 'err');
      }
    }
  }

  function handleDisconnectBle() {
    bleClientRef.current?.disconnect();
    setBleState((prev) => ({ ...prev, connected: false, connecting: false, name: '' }));
  }

  async function handleProvisionWifiBle(ssid, pass) {
    if (!bleClientRef.current?.connected) {
      throw new Error('Connect to the ESP32 via Bluetooth first');
    }
    await bleClientRef.current.writeConfig({ wifi_ssid: ssid, wifi_pass: pass });
  }

  async function handleFlashFirmwareBle(arrayBuffer, opts) {
    if (!bleClientRef.current?.connected) {
      throw new Error('Connect to the ESP32 via Bluetooth first');
    }
    return bleClientRef.current.flashFirmware(arrayBuffer, opts);
  }

  async function handleSyncRidesBle(onProgress) {
    if (!bleClientRef.current?.connected) {
      throw new Error('Connect to the ESP32 via Bluetooth first');
    }
    const pulled = await bleClientRef.current.pullPendingRides({ onProgress });
    let imported = 0;
    for (const item of pulled) {
      const res = await fetch(
        `/api/devices/${encodeURIComponent(deviceIdRef.current)}/rides/import?kind=ride`,
        {
          method: 'POST',
          credentials: 'same-origin',
          headers: {
            'Content-Type': 'text/csv',
            'X-Filename': item.name,
            'X-GPS-Offset-Applied': '1',
          },
          body: item.bytes,
        }
      );
      if (!res.ok) {
        const errBody = await res.json().catch(() => ({}));
        throw new Error(errBody.detail?.message || errBody.detail || `Failed importing ${item.name}`);
      }
      await bleClientRef.current.deleteSyncedRide(item.name);
      imported += 1;
    }
    if (imported > 0) {
      setRideEventSeq((s) => s + 1);
    }
    return imported;
  }

  async function handleSimulatePacket(payload) {
    const res = await api(`/api/devices/${encodeURIComponent(deviceId)}/simulate`, {
      method: 'POST',
      body: JSON.stringify(payload),
    });
    const t = Number(payload.temp_c).toFixed(1);
    const h = Number(payload.humidity).toFixed(1);
    const p = Number(payload.pressure_hpa).toFixed(1);
    showToast(`Published simulated reading (${t} °C, ${h} %RH, ${p} hPa) for ${deviceId}`);
    return res;
  }

  if (authState === 'checking') {
    return (
      <div className="login-body">
        <div className="muted small">Loading telemetry session…</div>
      </div>
    );
  }

  if (authState === 'guest') {
    return (
      <>
        <LoginView
          pairToken={pairToken}
          onLoginSuccess={(u, prof, claimedId) => {
            setUser(u);
            setProfile(prof || { username: u });
            setPairToken(null);
            if (claimedId) {
              LS?.setItem('wsb.device', claimedId);
              setDeviceId(claimedId);
            }
            setAuthState('authed');
            window.history.replaceState({}, '', '/');
            showToast(
              claimedId
                ? `Signed in as ${prof?.full_name || u} · paired ${claimedId}`
                : `Signed in successfully as ${prof?.full_name || u}`,
              'ok'
            );
          }}
        />
        {toast && (
          <div className={`toast toast-${toast.kind}`} role="status">
            <Icon name="check-circle" />
            <span>{toast.msg}</span>
          </div>
        )}
      </>
    );
  }

  const device = detail?.device;
  const gpsConsent = detail?.config?.gps_consent ?? 'pending';
  const gpsOffsetLabel = detail?.config?.gps_offset_enabled
    ? describeOffset(detail.config.gps_offset_north_m, detail.config.gps_offset_east_m)
    : '';
  const showConsentModal =
    !!device && device.id === deviceId && gpsConsent === 'pending' && !consentDismissed[deviceId] &&
    !showProfileModal && !showRegisterModal;
  const activeTabIdx = Math.max(
    0,
    NAV_PAGES.findIndex((p) => p.path === activeRoute)
  );

  return (
    <div className="app-frame">
      <TopHeader
        onNavigate={navigateTo}
        devices={devices}
        deviceId={deviceId}
        onSelectDevice={(val) => {
          setSelectedRideDetail(null);
          setRequestedRideId(null);
          setRideCount(null);
          setRidesIndex([]);
          setDeviceId(val);
        }}
        device={device}
        rides={ridesIndex}
        logs={logs}
        liveStatus={liveStatus}
        pulse={pulse}
        utcClock={utcClock}
        userLabel={profile?.full_name || user}
        rideCount={rideCount}
        logCount={logs.length}
        configVersion={detail?.config?.version}
        onSelectMetric={setMetric}
        onSelectRideById={(rid) => setRequestedRideId(rid)}
        onFilterLogs={(q) => setLogSearchQuery(q)}
        onSendCommand={handleSendCommand}
        onOpenRegister={() => setShowRegisterModal(true)}
        onOpenProfile={() => setShowProfileModal(true)}
        onLogout={handleLogout}
      />

      <div className="workspace-body">
        <VerticalTabsNav
          activeRoute={activeRoute}
          onNavigate={navigateTo}
          device={device}
          rideCount={rideCount}
          logCount={logs.length}
          configVersion={detail?.config?.version}
        />

        <div className="app-main">
          <main
            className="container"
            role="tabpanel"
            id={`vertical-tabpanel-${activeTabIdx}`}
            aria-labelledby={`vertical-tab-${activeTabIdx}`}
          >
          {activeRoute === '/' && (
            <>
              <MetricCards
                latest={detail?.latest}
                stats={detail?.stats_24h}
                device={device}
                activeMetric={metric}
                onSelectMetric={setMetric}
              />

              <section className="grid-2">
                <TrendChart
                  metric={metric}
                  hours={hours}
                  points={seriesPoints}
                  onMetricChange={setMetric}
                  onHoursChange={setHours}
                />

                <InteractiveMap
                  latest={detail?.latest}
                  lastFix={detail?.last_fix}
                  track={trackPoints}
                  deviceId={deviceId}
                  gpsConsent={gpsConsent}
                  gpsOffsetLabel={gpsOffsetLabel}
                  onOpenPrivacy={() => navigateTo('/calibration')}
                />
              </section>
            </>
          )}

          {activeRoute === '/rides' && (
            <>
              <InteractiveMap
                tall
                latest={detail?.latest}
                lastFix={detail?.last_fix}
                track={trackPoints}
                selectedRide={selectedRideDetail}
                onClearSelectedRide={() => setSelectedRideDetail(null)}
                deviceId={deviceId}
                gpsConsent={gpsConsent}
                gpsOffsetLabel={gpsOffsetLabel}
                onOpenPrivacy={() => navigateTo('/calibration')}
              />

              <RidesPanel
                deviceId={deviceId}
                device={device}
                api={api}
                onNotify={showToast}
                onSendCommand={handleSendCommand}
                rideEventSeq={rideEventSeq}
                requestedRideId={requestedRideId}
                onSelectRideDetail={setSelectedRideDetail}
                onRidesCountChange={setRideCount}
              />
            </>
          )}

          {activeRoute === '/board' && (
            <CydBoardEmulator
              deviceId={deviceId}
              device={device}
              pairing={detail?.pairing}
              latest={detail?.latest}
              seriesPoints={seriesPoints}
              config={detail?.config}
              bleState={bleState}
              onConnectBle={handleConnectBle}
              onDisconnectBle={handleDisconnectBle}
              onSendCommand={handleSendCommand}
              onSimulatePacket={handleSimulatePacket}
              onNotify={showToast}
            />
          )}

          {activeRoute === '/calibration' && (
            <>
              <CalibrationPanel
                device={device}
                latest={detail?.latest}
                stats={detail?.stats_24h}
                mqtt={detail?.mqtt}
                config={detail?.config}
                onSaveConfig={handleSaveConfig}
              />

              <FirmwareBluetoothPanel
                device={device}
                deviceId={deviceId}
                api={api}
                bleState={bleState}
                onConnectBle={handleConnectBle}
                onDisconnectBle={handleDisconnectBle}
                onToggleBleRelay={(v) => setBleState((prev) => ({ ...prev, relayToServer: v }))}
                onProvisionWifiBle={handleProvisionWifiBle}
                onFlashFirmwareBle={handleFlashFirmwareBle}
                onSyncRidesBle={handleSyncRidesBle}
                onSendCommand={handleSendCommand}
                onNotify={showToast}
              />
            </>
          )}

          {activeRoute === '/logs' && (
            <>
              <RecentReadingsTable deviceId={deviceId} recent={recent} />

              <LogsPanel
                logs={logs}
                deviceId={deviceId}
                initialSearch={logSearchQuery}
                onRefresh={() => loadLogs(deviceId)}
                onClear={handleClearLogs}
              />
            </>
          )}
          </main>
        </div>
      </div>

      {showConsentModal && (
        <GpsConsentModal
          device={device}
          onSave={async (payload) => {
            await handleSaveConfig(payload);
            setConsentDismissed((prev) => ({ ...prev, [deviceId]: true }));
          }}
          onDismiss={() => setConsentDismissed((prev) => ({ ...prev, [deviceId]: true }))}
        />
      )}

      {showProfileModal && (
        <ProfileModal
          profile={profile || { username: user }}
          onClose={() => setShowProfileModal(false)}
          onSaveProfile={handleSaveProfile}
          onChangePassword={handleChangePassword}
        />
      )}

      {showRegisterModal && (
        <RegisterDeviceModal
          onClose={() => setShowRegisterModal(false)}
          onRegisterDevice={handleRegisterDevice}
          onClaimDevice={handleClaimDevice}
        />
      )}

      {toast && (
        <div className={`toast toast-${toast.kind}`} role="status">
          <Icon
            name={
              toast.kind === 'err'
                ? 'triangle-warning'
                : toast.kind === 'warn'
                  ? 'exclamation'
                  : 'check-circle'
            }
          />
          <span>{toast.msg}</span>
        </div>
      )}
    </div>
  );
}
