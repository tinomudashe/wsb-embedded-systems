import React, { useEffect, useMemo, useRef, useState } from 'react';
import Icon from './Icon';
import WsbLogo from './WsbLogo';
import { SelectField } from './FormControls';
import { NAV_PAGES } from './VerticalTabsNav';

const METRIC_ITEMS = [
  { id: 'temp_c', label: 'Temperature (°C)', icon: 'temperature-high', keywords: 'temp temperature celsius heat' },
  { id: 'humidity', label: 'Humidity (%RH)', icon: 'humidity', keywords: 'humidity rh moisture' },
  { id: 'pressure_hpa', label: 'Barometric Pressure (hPa)', icon: 'gauge-circle-bolt', keywords: 'pressure hpa barometer' },
  { id: 'aqi', label: 'Air Quality Index (AQI)', icon: 'wind', keywords: 'aqi air quality gas voc pm' },
];

function LiveUtcClock() {
  const [clock, setClock] = useState(() => `${new Date().toISOString().slice(11, 19)} UTC`);
  useEffect(() => {
    const id = setInterval(() => {
      setClock(`${new Date().toISOString().slice(11, 19)} UTC`);
    }, 1000);
    return () => clearInterval(id);
  }, []);
  return (
    <span className="mono muted small topbar-clock">
      <Icon name="clock" /> {clock}
    </span>
  );
}

export default function TopHeader({
  onNavigate,
  devices,
  deviceId,
  onSelectDevice,
  device,
  rides = [],
  logs = [],
  liveStatus,
  pulse,
  utcClock,
  userLabel,
  rideCount,
  logCount,
  configVersion,
  onSelectMetric,
  onSelectRideById,
  onFilterLogs,
  onSendCommand,
  onOpenRegister,
  onOpenProfile,
  onLogout,
}) {
  const [query, setQuery] = useState('');
  const [searchOpen, setSearchOpen] = useState(false);
  const [highlightIdx, setHighlightIdx] = useState(0);

  const searchWrapRef = useRef(null);
  const searchInputRef = useRef(null);

  const recActive = Boolean(device?.live_state?.rec_active);

  useEffect(() => {
    function onKeyDown(e) {
      const target = e.target;
      const inInput =
        target &&
        (target.tagName === 'INPUT' ||
          target.tagName === 'TEXTAREA' ||
          target.tagName === 'SELECT' ||
          target.isContentEditable);

      if ((e.metaKey || e.ctrlKey) && e.key.toLowerCase() === 'k') {
        e.preventDefault();
        setSearchOpen(true);
        searchInputRef.current?.focus();
        return;
      }

      if (!inInput && e.key === '/') {
        e.preventDefault();
        setSearchOpen(true);
        searchInputRef.current?.focus();
        return;
      }

      if (e.key === 'Escape' && searchOpen) {
        setSearchOpen(false);
        searchInputRef.current?.blur();
      }
    }
    window.addEventListener('keydown', onKeyDown);
    return () => window.removeEventListener('keydown', onKeyDown);
  }, [searchOpen]);

  useEffect(() => {
    if (!searchOpen) return undefined;
    function onClickOutside(e) {
      if (searchWrapRef.current && !searchWrapRef.current.contains(e.target)) {
        setSearchOpen(false);
      }
    }
    document.addEventListener('mousedown', onClickOutside);
    return () => document.removeEventListener('mousedown', onClickOutside);
  }, [searchOpen]);

  function getPageMeta(item) {
    if (item.path === '/rides') {
      if (recActive) return 'REC Active';
      if (rideCount !== null && rideCount !== undefined) return `${rideCount} recorded`;
      return item.meta;
    }
    if (item.path === '/calibration' && configVersion) return `Config v${configVersion}`;
    if (item.path === '/logs' && Number.isFinite(logCount)) return `${logCount} events`;
    return item.meta;
  }

  const searchResults = useMemo(() => {
    const q = query.trim().toLowerCase();
    const out = [];

    for (const p of NAV_PAGES) {
      const hay = `${p.label} ${p.meta} ${p.keywords} ${p.path}`.toLowerCase();
      if (!q || hay.includes(q)) {
        out.push({
          key: `page:${p.path}`,
          group: 'Pages',
          icon: p.icon,
          title: p.label,
          subtitle: getPageMeta(p),
          run: () => onNavigate(p.path),
        });
      }
    }

    if (q) {
      for (const m of METRIC_ITEMS) {
        if (`${m.label} ${m.keywords}`.toLowerCase().includes(q)) {
          out.push({
            key: `metric:${m.id}`,
            group: 'Metrics',
            icon: m.icon,
            title: m.label,
            subtitle: 'Open on Overview chart',
            run: () => {
              onSelectMetric?.(m.id);
              onNavigate('/');
            },
          });
        }
      }
    }

    for (const d of devices || []) {
      const hay = `${d.id} ${d.name || ''} ${d.location_label || ''}`.toLowerCase();
      if (!q ? d.id !== deviceId : hay.includes(q)) {
        out.push({
          key: `dev:${d.id}`,
          group: 'Devices',
          icon: 'microchip',
          title: d.name && d.name !== d.id ? `${d.name} (${d.id})` : d.id,
          subtitle: d.id === deviceId ? 'Active device' : d.online ? 'Switch · online' : 'Switch · offline',
          run: () => onSelectDevice?.(d.id),
        });
      }
    }

    if (q && rides.length > 0) {
      let count = 0;
      for (const r of rides) {
        const hay = `${r.filename || ''} ${r.started_at || ''} ${r.device_id || ''}`.toLowerCase();
        if (hay.includes(q)) {
          out.push({
            key: `ride:${r.id}`,
            group: 'Recorded Rides',
            icon: 'map-marker-track',
            title: r.filename || `Ride #${r.id}`,
            subtitle: `${r.sample_count ?? 0} samples · open on Rides`,
            run: () => {
              onSelectRideById?.(r.id);
              onNavigate('/rides');
            },
          });
          if (++count >= 4) break;
        }
      }
    }

    const actions = [
      {
        id: 'start_ride',
        title: recActive ? 'Stop & Upload Ride' : 'Start Ride Recording',
        subtitle: recActive ? 'Stop ESP32 recording & upload CSV' : 'Begin 2s GPS/sensor logging on ESP32',
        icon: 'record-vinyl',
        keywords: 'start stop rec record ride esp32',
        run: () => onSendCommand?.({ cmd: recActive ? 'stop_ride' : 'start_ride' }),
      },
      {
        id: 'sync_rides',
        title: 'Sync Queued Rides',
        subtitle: 'Request immediate upload from ESP32 storage',
        icon: 'satellite-dish',
        keywords: 'sync upload rides sd flash esp32',
        run: () => onSendCommand?.({ cmd: 'sync_rides' }),
      },
      {
        id: 'sample_now',
        title: 'Sample Sensors Now',
        subtitle: 'Force immediate MQTT telemetry packet',
        icon: 'bolt',
        keywords: 'sample now force read refresh telemetry',
        run: () => onSendCommand?.({ cmd: 'sample_now' }),
      },
      {
        id: 'register_dev',
        title: 'Register or Pair Device',
        subtitle: 'Add a new ESP32 CYD station',
        icon: 'microchip',
        keywords: 'register add pair claim new device esp32',
        run: () => onOpenRegister?.(),
      },
      {
        id: 'profile',
        title: 'Profile & Account',
        subtitle: `Signed in as ${userLabel}`,
        icon: 'user',
        keywords: 'profile account password user settings',
        run: () => onOpenProfile?.(),
      },
    ];
    for (const act of actions) {
      if (
        !q
          ? act.id === 'start_ride' || act.id === 'register_dev'
          : `${act.title} ${act.subtitle} ${act.keywords}`.toLowerCase().includes(q)
      ) {
        out.push({
          key: `act:${act.id}`,
          group: 'Quick Actions',
          icon: act.icon,
          title: act.title,
          subtitle: act.subtitle,
          run: act.run,
        });
      }
    }

    if (q.length >= 2 && logs.length > 0) {
      const matchingLogs = logs.filter((item) =>
        `${item.event || ''} ${item.detail || ''} ${item.level || ''}`.toLowerCase().includes(q)
      );
      if (matchingLogs.length > 0) {
        out.push({
          key: `logs-filter:${q}`,
          group: 'Logs',
          icon: 'terminal',
          title: `Filter Logs for "${query.trim()}"`,
          subtitle: `${matchingLogs.length} matching event${matchingLogs.length === 1 ? '' : 's'}`,
          run: () => {
            onFilterLogs?.(query.trim());
            onNavigate('/logs');
          },
        });
      }
    }

    return out.slice(0, 10);
  }, [
    query,
    devices,
    deviceId,
    rides,
    logs,
    recActive,
    rideCount,
    logCount,
    configVersion,
    userLabel,
  ]);

  useEffect(() => {
    setHighlightIdx(0);
  }, [query, searchOpen]);

  function executeResult(item) {
    if (!item) return;
    item.run();
    setSearchOpen(false);
    setQuery('');
    searchInputRef.current?.blur();
  }

  function handleSearchKeyDown(e) {
    if (!searchOpen) setSearchOpen(true);
    if (e.key === 'ArrowDown') {
      e.preventDefault();
      setHighlightIdx((i) => (searchResults.length ? (i + 1) % searchResults.length : 0));
    } else if (e.key === 'ArrowUp') {
      e.preventDefault();
      setHighlightIdx((i) =>
        searchResults.length ? (i - 1 + searchResults.length) % searchResults.length : 0
      );
    } else if (e.key === 'Enter' && searchResults[highlightIdx]) {
      e.preventDefault();
      executeResult(searchResults[highlightIdx]);
    } else if (e.key === 'Escape') {
      e.preventDefault();
      setSearchOpen(false);
      searchInputRef.current?.blur();
    }
  }

  return (
    <header className="top-header">
      <div className="top-header-left">
        <WsbLogo size="sm" />
      </div>

      <div className="top-header-search" ref={searchWrapRef}>
        <div className={`header-search-box ${searchOpen ? 'focused' : ''}`}>
          <Icon name="search" className="sidebar-search-icon" />
          <input
            ref={searchInputRef}
            type="text"
            className="sidebar-search-input"
            placeholder="Search pages, rides, devices, logs…"
            aria-label="Search dashboard"
            aria-expanded={searchOpen}
            aria-controls="wsb-search-results"
            value={query}
            onFocus={() => setSearchOpen(true)}
            onChange={(e) => {
              setQuery(e.target.value);
              setSearchOpen(true);
            }}
            onKeyDown={handleSearchKeyDown}
          />
          {query ? (
            <button
              type="button"
              className="sidebar-search-clear"
              aria-label="Clear search"
              onClick={() => {
                setQuery('');
                searchInputRef.current?.focus();
              }}
            >
              <Icon name="cross-small" />
            </button>
          ) : (
            <kbd className="sidebar-kbd" aria-hidden="true">
              ⌘K
            </kbd>
          )}
        </div>

        {searchOpen && (
          <div
            id="wsb-search-results"
            className="header-search-dropdown"
            role="listbox"
            aria-label="Search results"
          >
            {searchResults.length === 0 ? (
              <div className="search-empty muted small">
                No matches for &ldquo;{query.trim()}&rdquo;
              </div>
            ) : (
              searchResults.map((item, idx) => {
                const prevGroup = idx > 0 ? searchResults[idx - 1].group : null;
                const showHeader = item.group !== prevGroup;
                return (
                  <React.Fragment key={item.key}>
                    {showHeader && <div className="search-group-label">{item.group}</div>}
                    <button
                      type="button"
                      role="option"
                      aria-selected={idx === highlightIdx}
                      className={`search-hit ${idx === highlightIdx ? 'active' : ''}`}
                      onMouseEnter={() => setHighlightIdx(idx)}
                      onClick={() => executeResult(item)}
                    >
                      <Icon name={item.icon} />
                      <span className="search-hit-text">
                        <strong>{item.title}</strong>
                        <small>{item.subtitle}</small>
                      </span>
                    </button>
                  </React.Fragment>
                );
              })
            )}
          </div>
        )}
      </div>

      <div className="top-header-controls">
        <SelectField
          icon="microchip"
          ariaLabel="Select ESP32 device"
          value={deviceId}
          options={devices.map((d) => ({
            value: d.id,
            label: d.name && d.name !== d.id ? `${d.name} (${d.id})` : d.id,
          }))}
          onChange={(val) => onSelectDevice(val)}
        />

        <span className={`badge ${device?.online ? 'badge-on' : 'badge-off'}`}>
          <Icon name={device?.online ? 'check-circle' : 'circle-xmark'} />
          <span>{device?.online ? 'online' : 'offline'}</span>
        </span>

        <button type="button" className="btn" onClick={onOpenRegister}>
          Register Device
        </button>

        <span
          className={`live live-${liveStatus.mode} ${pulse ? 'pulse' : ''}`}
          title="WebSocket connection status"
        >
          <i className="live-dot" />
          <span>{liveStatus.text}</span>
        </span>

        <LiveUtcClock />

        <button type="button" className="btn" onClick={onLogout}>
          Sign out
        </button>

        <button type="button" className="btn top-header-profile-btn" onClick={onOpenProfile}>
          Profile ({userLabel})
        </button>
      </div>
    </header>
  );
}
