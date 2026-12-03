import React, { useLayoutEffect, useRef, useState } from 'react';

export const NAV_PAGES = [
  {
    path: '/',
    label: 'Overview',
    icon: 'apps',
    meta: 'Live KPIs & Trend',
    keywords: 'home dashboard kpi temperature humidity pressure aqi chart trend map live',
  },
  {
    path: '/rides',
    label: 'GPS & Rides',
    icon: 'map-marker-track',
    meta: 'Satellite & SD',
    keywords: 'gps satellite mapbox track ride recorder sd flash csv pm2.5 route location',
  },
  {
    path: '/board',
    label: '3D Board & Control',
    icon: 'display-code',
    meta: 'Three.js, BLE & MQTT',
    keywords: '3d cyd esp32 twin screen touch qr mqtt bluetooth ble ota remote led backlight reboot',
  },
  {
    path: '/calibration',
    label: 'Calibration & Hardware',
    icon: 'settings-sliders',
    meta: 'Sensors, BLE & OTA',
    keywords: 'calibration offset bme280 bme680 sensor config timeout wifi bluetooth ble ota firmware update privacy hardware',
  },
  {
    path: '/logs',
    label: 'Samples & Logs',
    icon: 'terminal',
    meta: 'Packets & Events',
    keywords: 'logs events packets samples table export csv diagnostics mqtt server device',
  },
];

export default function VerticalTabsNav({
  activeRoute,
  onNavigate,
  device,
  rideCount,
  logCount,
  configVersion,
}) {
  const [indicator, setIndicator] = useState({ top: 0, height: 0, ready: false });
  const tabRefs = useRef([]);

  const recActive = Boolean(device?.live_state?.rec_active);
  const activeIndex = Math.max(
    0,
    NAV_PAGES.findIndex((p) => p.path === activeRoute)
  );

  useLayoutEffect(() => {
    const el = tabRefs.current[activeIndex];
    if (!el) return;
    setIndicator({
      top: el.offsetTop,
      height: el.offsetHeight,
      ready: true,
    });
  }, [activeIndex, rideCount, recActive, logCount, configVersion]);

  function getMeta(item) {
    if (item.path === '/rides') {
      if (recActive) return 'REC Active';
      if (rideCount !== null && rideCount !== undefined) return `${rideCount} recorded`;
      return item.meta;
    }
    if (item.path === '/calibration' && configVersion) return `Config v${configVersion}`;
    if (item.path === '/logs' && Number.isFinite(logCount)) return `${logCount} events`;
    return item.meta;
  }

  function handleTabKeyDown(e, idx) {
    let nextIdx = null;
    if (e.key === 'ArrowDown') nextIdx = (idx + 1) % NAV_PAGES.length;
    else if (e.key === 'ArrowUp') nextIdx = (idx - 1 + NAV_PAGES.length) % NAV_PAGES.length;
    else if (e.key === 'Home') nextIdx = 0;
    else if (e.key === 'End') nextIdx = NAV_PAGES.length - 1;
    if (nextIdx === null) return;
    e.preventDefault();
    tabRefs.current[nextIdx]?.focus();
    onNavigate(NAV_PAGES[nextIdx].path);
  }

  return (
    <aside id="wsb-vertical-nav" className="vnav-rail" aria-label="Dashboard pages">
      <nav className="vtabs-scroll" aria-label="Dashboard pages">
        <div
          className="vtabs-list"
          role="tablist"
          aria-orientation="vertical"
          aria-label="Dashboard pages"
        >
          {NAV_PAGES.map((item, idx) => {
            const active = item.path === activeRoute;
            const isRides = item.path === '/rides';
            return (
              <button
                key={item.path}
                ref={(el) => {
                  tabRefs.current[idx] = el;
                }}
                id={`vertical-tab-${idx}`}
                type="button"
                role="tab"
                aria-selected={active}
                aria-controls={`vertical-tabpanel-${idx}`}
                tabIndex={active ? 0 : -1}
                className={`vtab-item ${active ? 'active' : ''}`}
                onClick={() => onNavigate(item.path)}
                onKeyDown={(e) => handleTabKeyDown(e, idx)}
              >
                <span className="vtab-text">
                  <strong>{item.label}</strong>
                  <small>{getMeta(item)}</small>
                </span>
                {isRides && recActive && <span className="rec-dot-pill">REC</span>}
              </button>
            );
          })}

          {indicator.ready && (
            <span
              className="vtabs-indicator"
              aria-hidden="true"
              style={{
                transform: `translateY(${indicator.top}px)`,
                height: `${indicator.height}px`,
              }}
            />
          )}
        </div>
      </nav>
    </aside>
  );
}
