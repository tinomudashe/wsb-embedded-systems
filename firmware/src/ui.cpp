#include "ui.h"

#include <Preferences.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <lvgl.h>
#include <atomic>
#include <cmath>
#include <cstring>
#include <ctime>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "ble.h"
#include "config.h"
#include "ota.h"
#include "portal.h"
#include "power.h"
#include "sdlog.h"
#include "ui_theme.h"
#include "ui_viewmodel.h"

namespace {

constexpr float CONSENT_OFFSET_RADIUS_M = 500.0f;
const SPISettings kTouchSpiSettings(2500000, MSBFIRST, SPI_MODE0);

TFT_eSPI s_tft;
lv_display_t* s_disp = nullptr;
lv_indev_t* s_indev = nullptr;
alignas(4) uint16_t s_lvDrawBuf[SCREEN_W * 16];
bool s_lvInitialized = false;

std::atomic<bool> s_uiDirty{true};
std::atomic<bool> s_displayInverted{true};
std::atomic<bool> s_pendingInvertChange{false};
bool s_wasScreenOff = false;
uint32_t s_lastUiUpdateMs = 0;

// Cross-core toast queue (Core 0 network callbacks -> Core 1 LVGL UI)
SemaphoreHandle_t s_toastMutex = nullptr;
char s_pendingToastMsg[64] = "";
uint32_t s_pendingToastDurMs = 0;
bool s_hasPendingToast = false;

// Direct XPT2046 pointer state
lv_point_t s_lastTouchPt{SCREEN_W / 2, SCREEN_H / 2};
bool s_rawTouchDown = false;
bool s_swallowUntilRelease = false;

uint32_t lvTickMs() {
  return millis();
}

void lvSerialLogCb(lv_log_level_t /*level*/, const char* buf) {
  if (buf) {
    Serial.write(buf);
  }
}

void lvFlushCb(lv_display_t* disp, const lv_area_t* area, uint8_t* pxMap) {
  uint32_t w = static_cast<uint32_t>(area->x2 - area->x1 + 1);
  uint32_t h = static_cast<uint32_t>(area->y2 - area->y1 + 1);
  s_tft.startWrite();
  s_tft.setAddrWindow(area->x1, area->y1, w, h);
  s_tft.pushColors(reinterpret_cast<uint16_t*>(pxMap), w * h, true);
  s_tft.endWrite();
  lv_display_flush_ready(disp);
}

int16_t bestTwoAvg(int16_t a, int16_t b, int16_t c) {
  int16_t da = (a > b) ? (a - b) : (b - a);
  int16_t db = (a > c) ? (a - c) : (c - a);
  int16_t dc = (c > b) ? (c - b) : (b - c);
  if (da <= db && da <= dc) return static_cast<int16_t>((a + b) >> 1);
  if (db <= da && db <= dc) return static_cast<int16_t>((a + c) >> 1);
  return static_cast<int16_t>((b + c) >> 1);
}

bool readTouchRaw(int& outX, int& outY, int* outRawX = nullptr, int* outRawY = nullptr, int* outZ = nullptr) {
  if (digitalRead(PIN_TOUCH_IRQ) != LOW) {
    return false;
  }
  if (!sdlogBusLock(2)) {
    return s_rawTouchDown;
  }

  int16_t data[6] = {0, 0, 0, 0, 0, 0};
  SPI.beginTransaction(kTouchSpiSettings);
  digitalWrite(PIN_TOUCH_CS, LOW);

  SPI.transfer(0xB1 /* Z1 */);
  int16_t z1 = static_cast<int16_t>(SPI.transfer16(0xC1 /* Z2 */) >> 3);
  int z = z1 + 4095;
  int16_t z2 = static_cast<int16_t>(SPI.transfer16(0x91 /* X */) >> 3);
  z -= z2;

  if (z >= TOUCH_Z_THRESHOLD) {
    SPI.transfer16(0x91 /* dummy X */);
    data[0] = static_cast<int16_t>(SPI.transfer16(0xD1 /* Y */) >> 3);
    data[1] = static_cast<int16_t>(SPI.transfer16(0x91 /* X */) >> 3);
    data[2] = static_cast<int16_t>(SPI.transfer16(0xD1 /* Y */) >> 3);
    data[3] = static_cast<int16_t>(SPI.transfer16(0x91 /* X */) >> 3);
    data[4] = static_cast<int16_t>(SPI.transfer16(0xD0 /* Y power down */) >> 3);
    data[5] = static_cast<int16_t>(SPI.transfer16(0x00) >> 3);
  } else {
    SPI.transfer16(0xD0);
    SPI.transfer16(0x00);
  }

  digitalWrite(PIN_TOUCH_CS, HIGH);
  SPI.endTransaction();
  sdlogBusUnlock();

  if (z < TOUCH_Z_THRESHOLD) {
    return false;
  }

  int16_t rawX = bestTwoAvg(data[0], data[2], data[4]);
  int16_t rawY = bestTwoAvg(data[1], data[3], data[5]);

  int mx = map(rawX, TOUCH_RAW_MIN_X, TOUCH_RAW_MAX_X, 0, SCREEN_W - 1);
  int my = map(rawY, TOUCH_RAW_MIN_Y, TOUCH_RAW_MAX_Y, 0, SCREEN_H - 1);
  outX = constrain(mx, 0, SCREEN_W - 1);
  outY = constrain(my, 0, SCREEN_H - 1);
  if (outRawX) *outRawX = rawX;
  if (outRawY) *outRawY = rawY;
  if (outZ) *outZ = z;
  return true;
}

void lvTouchReadCb(lv_indev_t* /*indev*/, lv_indev_data_t* data) {
  int sx = 0, sy = 0, rx = 0, ry = 0, rz = 0;
  bool pressed = readTouchRaw(sx, sy, &rx, &ry, &rz);

  if (!pressed) {
    s_rawTouchDown = false;
    s_swallowUntilRelease = false;
    data->point = s_lastTouchPt;
    data->state = LV_INDEV_STATE_RELEASED;
    return;
  }

  s_lastTouchPt.x = sx;
  s_lastTouchPt.y = sy;
  data->point = s_lastTouchPt;

  bool firstPress = !s_rawTouchDown;
  if (firstPress) {
    s_rawTouchDown = true;
    Serial.printf("[TOUCH] raw=(%d,%d) z=%d -> x=%d y=%d\n", rx, ry, rz, sx, sy);
    if (powerNotifyTouch()) {
      s_swallowUntilRelease = true;
      s_uiDirty.store(true);
    }
  } else {
    powerNotifyTouch();
  }

  if (s_swallowUntilRelease || otaGetStatus().active || bleGetStatus().passkeyVisible) {
    data->state = LV_INDEV_STATE_RELEASED;
    return;
  }

  // Direct 48px bottom navigation bar guarantee across y = 192..240
  if (firstPress && sy >= UI_NAV_BAR_Y) {
    uint8_t tab = static_cast<uint8_t>(constrain(sx / 80, 0, PAGE_COUNT - 1));
    if (tab != uiScreensGetTab()) {
      uiScreensSetTab(tab);
      s_uiDirty.store(true);
      netRequestStatusPublish();
    }
  }

  data->state = LV_INDEV_STATE_PRESSED;
}

// ---------------- UiActions Hardware Bridges ----------------

bool actionStartRide(void* /*ctx*/) {
  bool ok = sdlogStart();
  netRequestStatusPublish();
  s_uiDirty.store(true);
  return ok;
}

void actionCommitStopRide(void* /*ctx*/) {
  sdlogStop();
  netRequestRideUpload();
  netRequestStatusPublish();
  s_uiDirty.store(true);
}

void actionSyncRides(void* /*ctx*/) {
  netRequestRideUpload();
  netRequestStatusPublish();
  s_uiDirty.store(true);
}

void actionToggleBle(void* /*ctx*/) {
  bleToggle();
  s_uiDirty.store(true);
}

void actionToggleHotspot(void* /*ctx*/, bool wantActive) {
  if (wantActive) {
    portalStart();
  } else if (settingsHasWifiCredentials()) {
    portalStop();
  }
  netRequestStatusPublish();
  s_uiDirty.store(true);
}

void actionSetGpsConsent(void* /*ctx*/, uint8_t state, bool offsetEnabled) {
  if (state == GPS_CONSENT_ACCEPTED && offsetEnabled) {
    const float ang = (esp_random() % 36000) * 0.01f * 0.0174533f;
    const float dist = CONSENT_OFFSET_RADIUS_M * (0.6f + 0.4f * ((esp_random() % 1000) / 1000.0f));
    settingsSetGpsPrivacy(GPS_CONSENT_ACCEPTED, true, roundf(dist * cosf(ang)), roundf(dist * sinf(ang)));
  } else {
    settingsSetGpsPrivacy(state, false, 0.0f, 0.0f);
  }
  netLogEvent("INFO", "gps_privacy", state == GPS_CONSENT_ACCEPTED ? "GPS accepted on board" : "GPS updated on board");
  netRequestGpsConsentSync();
  netRequestStatusPublish();
  s_uiDirty.store(true);
}

void actionTabChanged(void* /*ctx*/, uint8_t /*newTab*/) {
  netRequestStatusPublish();
  s_uiDirty.store(true);
}

}  // namespace

// ============================================================================
// Public ESP32 UI API (ui.h)
// ============================================================================

void uiInit() {
  if (!s_toastMutex) {
    s_toastMutex = xSemaphoreCreateMutex();
  }

  Preferences prefs;
  if (prefs.begin("wsb_ui", true)) {
    s_displayInverted.store(prefs.getBool("inv", true));
    prefs.end();
  }

  pinMode(PIN_TOUCH_CS, OUTPUT);
  digitalWrite(PIN_TOUCH_CS, HIGH);
  pinMode(PIN_TOUCH_IRQ, INPUT);
  SPI.begin(PIN_TOUCH_CLK, PIN_TOUCH_MISO, PIN_TOUCH_MOSI, PIN_TOUCH_CS);

  s_tft.init();
  s_tft.setRotation(1);
  s_tft.invertDisplay(s_displayInverted.load());
  s_tft.fillScreen(0xFFFF);

  lv_init();
  lv_tick_set_cb(lvTickMs);
  lv_log_register_print_cb(lvSerialLogCb);

  s_disp = lv_display_create(SCREEN_W, SCREEN_H);
  lv_display_set_flush_cb(s_disp, lvFlushCb);
  lv_display_set_buffers(s_disp, s_lvDrawBuf, nullptr, sizeof(s_lvDrawBuf),
                         LV_DISPLAY_RENDER_MODE_PARTIAL);

  s_indev = lv_indev_create();
  lv_indev_set_type(s_indev, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(s_indev, lvTouchReadCb);
  lv_indev_set_scroll_limit(s_indev, 18);
  if (lv_timer_t* indevTimer = lv_indev_get_read_timer(s_indev)) {
    lv_timer_set_period(indevTimer, 5);
  }

  UiActions actions{};
  actions.startRide = actionStartRide;
  actions.commitStopRide = actionCommitStopRide;
  actions.syncRides = actionSyncRides;
  actions.toggleBle = actionToggleBle;
  actions.toggleHotspot = actionToggleHotspot;
  actions.setGpsConsent = actionSetGpsConsent;
  actions.onTabChanged = actionTabChanged;

  uiScreensInit(actions);
  s_lvInitialized = true;
}

void uiShowSplash() {
  if (!s_lvInitialized) return;
  DeviceCredentials cred = settingsGetCredentials();
  uiScreensShowSplash(FW_VERSION, cred.device_id.c_str());
  lv_refr_now(s_disp);
}

void uiSplashStep(bool ok, const char* text) {
  if (!s_lvInitialized) return;
  uiScreensSplashStep(ok, text);
  lv_refr_now(s_disp);
}

void uiBeginLive(UiPage initialPage) {
  if (!s_lvInitialized) return;
  uiScreensBeginLive(static_cast<uint8_t>(initialPage));
  s_uiDirty.store(true);
  s_lastUiUpdateMs = 0;
}

void uiSetPage(UiPage page) {
  uiScreensSetTab(static_cast<uint8_t>(page));
  s_uiDirty.store(true);
  s_lastUiUpdateMs = 0;
}

UiPage uiGetPage() {
  return static_cast<UiPage>(uiScreensGetTab() % PAGE_COUNT);
}

void uiToggleInvertDisplay() {
  Preferences prefs;
  bool next = !s_displayInverted.load();
  s_displayInverted.store(next);
  if (prefs.begin("wsb_ui", false)) {
    prefs.putBool("inv", next);
    prefs.end();
  }
  s_pendingInvertChange.store(true);
}

bool uiIsDisplayInverted() {
  return s_displayInverted.load();
}

void uiShowToast(const char* msg, uint32_t durationMs) {
  if (!msg || !s_toastMutex) return;
  xSemaphoreTake(s_toastMutex, portMAX_DELAY);
  snprintf(s_pendingToastMsg, sizeof(s_pendingToastMsg), "%s", msg);
  s_pendingToastDurMs = durationMs;
  s_hasPendingToast = true;
  xSemaphoreGive(s_toastMutex);
  s_uiDirty.store(true);
}

void uiPollTouch() {
  if (!s_lvInitialized) return;

  if (powerIsScreenOff()) {
    if (digitalRead(PIN_TOUCH_IRQ) == LOW) {
      int sx = 0, sy = 0;
      if (readTouchRaw(sx, sy) && !s_rawTouchDown) {
        s_rawTouchDown = true;
        s_swallowUntilRelease = true;
        powerNotifyTouch();
        s_uiDirty.store(true);
      }
    } else {
      s_rawTouchDown = false;
      s_swallowUntilRelease = false;
    }
    return;
  }

  lv_timer_handler();
}

void uiUpdate(const EnvReading& env,
              const GpsReading& gps,
              const NetStatus& net,
              const DeviceConfig& cfg,
              size_t bufferedCount,
              bool forceRedraw) {
  if (!s_lvInitialized) return;

  if (powerIsScreenOff()) {
    s_wasScreenOff = true;
    return;
  }
  if (s_wasScreenOff) {
    s_wasScreenOff = false;
    lv_obj_invalidate(lv_screen_active());
    s_uiDirty.store(true);
  }
  if (s_pendingInvertChange.exchange(false)) {
    s_tft.invertDisplay(s_displayInverted.load());
    lv_obj_invalidate(lv_screen_active());
    s_uiDirty.store(true);
  }

  uint32_t now = millis();
  static uint32_t s_lastHeapLogMs = 0;
  if (now - s_lastHeapLogMs >= 10000UL) {
    s_lastHeapLogMs = now;
    Serial.printf("[HEAP] free=%u KB  largest_block=%u KB\n",
                  static_cast<unsigned>(ESP.getFreeHeap() / 1024),
                  static_cast<unsigned>(ESP.getMaxAllocHeap() / 1024));
  }
  if (s_toastMutex) {
    char msg[64] = "";
    uint32_t dur = 0;
    bool got = false;
    xSemaphoreTake(s_toastMutex, portMAX_DELAY);
    if (s_hasPendingToast) {
      snprintf(msg, sizeof(msg), "%s", s_pendingToastMsg);
      dur = s_pendingToastDurMs;
      s_hasPendingToast = false;
      got = true;
    }
    xSemaphoreGive(s_toastMutex);
    if (got) {
      uiScreensShowToast(msg, now, dur);
    }
  }

  bool dirty = s_uiDirty.exchange(false) || forceRedraw;
  if (!dirty && (now - s_lastUiUpdateMs) < UI_REFRESH_MS) {
    lv_timer_handler();
    return;
  }
  s_lastUiUpdateMs = now;

  UiViewModel vm{};
  vm.nowMs = now;

  // Environmental
  vm.sensorDetected = (env.envChip != ENV_NONE) || env.hasEns160;
  sensorsSummaryString(vm.sensorName, sizeof(vm.sensorName));
  vm.tempValid = env.tempValid;
  vm.tempC = env.tempC;
  vm.humValid = env.humValid;
  vm.humidity = env.humidity;
  vm.presValid = env.presValid;
  vm.pressureHpa = env.pressureHpa;
  vm.baroAltValid = env.baroAltValid;
  vm.baroAltM = env.baroAltM;
  vm.aqiValid = env.aqiValid;
  vm.aqi = env.aqi;

  // GPS & UTC clock
  vm.gpsConsent = cfg.gps_consent;
  vm.gpsOffsetEnabled = cfg.gps_offset_enabled;
  vm.gpsFix = gps.fix;
  vm.gpsHasData = gps.hasData;
  vm.gpsSats = gps.sats;
  vm.latLonValid = gps.latLonValid;
  vm.lat = gps.lat;
  vm.lon = gps.lon;
  vm.altValid = gps.altValid;
  vm.altM = gps.altM;
  vm.speedValid = gps.speedValid;
  vm.speedKmh = gps.speedKmh;
  vm.hdopValid = gps.hdopValid;
  vm.hdop = gps.hdop;

  int64_t epochMs = 0;
  bool haveTime = netGetNtpEpochMs(epochMs);
  if (!haveTime && gps.utcValid) {
    epochMs = gps.utcEpochMs;
    haveTime = true;
  }
  vm.utcValid = haveTime && epochMs > 0;
  if (vm.utcValid) {
    time_t sec = static_cast<time_t>(epochMs / 1000LL);
    struct tm tmUtc;
    gmtime_r(&sec, &tmUtc);
    snprintf(vm.utcHhMm, sizeof(vm.utcHhMm), "%02d:%02d", tmUtc.tm_hour, tmUtc.tm_min);
  } else {
    snprintf(vm.utcHhMm, sizeof(vm.utcHhMm), "--:--");
  }

  // Ride recorder & storage
  vm.rideActive = sdlogIsActive();
  vm.rideElapsedSec = sdlogElapsedSeconds();
  vm.rideRows = sdlogRecordedRows();
  snprintf(vm.storageName, sizeof(vm.storageName), "%s",
           strcmp(sdlogStorageName(), "sd") == 0 ? "microSD" : "Flash");
  vm.pendingRides = sdlogPendingCount();
  vm.bufferedSamples = bufferedCount;

  // Network & BLE & OTA
  BleStatus ble = bleGetStatus();
  OtaStatus ota = otaGetStatus();
  vm.wifiConnected = net.wifiConnected;
  vm.mqttConnected = net.mqttConnected;
  vm.httpHealthy = net.httpHealthy;
  vm.apActive = net.apActive;
  vm.hasWifiCreds = settingsHasWifiCredentials();
  vm.bleAdvertising = ble.advertising;
  vm.bleConnected = ble.connected;
  vm.blePasskeyVisible = ble.passkeyVisible;
  vm.blePasskey = ble.passkey;

  vm.otaActive = ota.active;
  vm.otaPct = ota.pct;
  snprintf(vm.otaVersion, sizeof(vm.otaVersion), "%s", ota.version);
  snprintf(vm.otaStage, sizeof(vm.otaStage), "%s", ota.stage);

  snprintf(vm.deviceId, sizeof(vm.deviceId), "%s", net.deviceId[0] ? net.deviceId : DEVICE_ID);
  snprintf(vm.fwVersion, sizeof(vm.fwVersion), "%s", FW_VERSION);
  snprintf(vm.ip, sizeof(vm.ip), "%s", net.ip);
  snprintf(vm.claimCode, sizeof(vm.claimCode), "%s", net.claimCode);
  snprintf(vm.pairUrl, sizeof(vm.pairUrl), "%s", net.pairUrl);
  snprintf(vm.apSsid, sizeof(vm.apSsid), "%s", AP_SETUP_SSID);
  snprintf(vm.apPass, sizeof(vm.apPass), "%s", AP_SETUP_PASS);

  vm.uptimeSec = now / 1000UL;
  vm.freeHeapKb = ESP.getFreeHeap() / 1024UL;
  vm.cfgVersion = cfg.version;
  vm.mqttSent = net.mqttSent;
  vm.mqttFailed = net.mqttFailed;
  vm.httpSent = net.httpSent;
  vm.httpFailed = net.httpFailed;

  uiScreensBind(vm);
  lv_timer_handler();
}
