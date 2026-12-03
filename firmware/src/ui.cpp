#include "ui.h"

#include <Preferences.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <atomic>
#include <cmath>
#include <cstring>
#include <ctime>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <lvgl.h>

#include "ble.h"
#include "config.h"
#include "lv_roboto_fonts.h"
#include "ota.h"
#include "portal.h"
#include "power.h"
#include "sdlog.h"

namespace {

// Strict Swiss / Merito Flat Palette (White + Carbon Black + Solid Merito Blue
// #0066FF)
constexpr uint32_t HEX_BG = 0xFFFFFF;
constexpr uint32_t HEX_CARD = 0xFFFFFF;
constexpr uint32_t HEX_SURFACE_ALT = 0xF4F4F5;
constexpr uint32_t HEX_SURFACE_PRESSED = 0xD4D4D8;
constexpr uint32_t HEX_BORDER = 0xE4E4E7;
constexpr uint32_t HEX_TEXT = 0x09090B;
constexpr uint32_t HEX_MUTED = 0x52525B;
constexpr uint32_t HEX_WHITE = 0xFFFFFF;
constexpr uint32_t HEX_BLUE = 0x0066FF;
constexpr uint32_t HEX_BLUE_PRESSED = 0x0047B3;

constexpr int TOP_BAR_H = 24;
constexpr int NAV_BAR_Y = 204;
constexpr int NAV_BAR_H = 36;  // Generous 36px bottom touch bar clear of CYD bezel

constexpr float CONSENT_OFFSET_RADIUS_M = 500.0f;

// Direct XPT2046 SPI settings (2.5 MHz, Mode 0, shared VSPI guarded by
// sdlogBusLock)
const SPISettings kTouchSpiSettings(2500000, MSBFIRST, SPI_MODE0);

TFT_eSPI s_tft;
lv_display_t *s_disp = nullptr;
lv_indev_t *s_indev = nullptr;
alignas(4) uint16_t s_lvDrawBuf[SCREEN_W * 24];
bool s_lvInitialized = false;

// State flags (thread-safe across Core 0 network callbacks & Core 1 UI loop)
std::atomic<uint8_t> s_page{PAGE_ENV};
std::atomic<bool> s_uiDirty{true};
std::atomic<bool> s_displayInverted{true};
std::atomic<bool> s_pendingInvertChange{false};
bool s_wasScreenOff = false;
uint32_t s_lastUiUpdateMs = 0;
bool s_liveStarted = false;

// Direct XPT2046 pointer state
lv_point_t s_lastTouchPt{SCREEN_W / 2, SCREEN_H / 2};
bool s_rawTouchDown = false;
bool s_swallowUntilRelease = false;

// Boot splash counter
int s_splashStepCount = 0;

// Procedural step state per page
uint8_t s_consentStep = 0;   // 0 = Allow GPS?, 1 = Exact vs Offset
uint8_t s_envMetricStep = 0; // 0=Temp, 1=Humidity, 2=Pressure, 3=AQI
bool s_envGridMode =
    false; // false = 1-by-1 hero stepper, true = 2x2 summary grid
bool s_gpsShowCoords =
    false; // false = summary + ride action, true = coordinates view
uint8_t s_linkStep =
    0; // 0 = chooser, 1 = Phone QR, 2 = Wi-Fi AP QR, 3 = Bluetooth
bool s_sysShowDiag = false; // false = system summary, true = diagnostics

// Cached QR payload so lv_qrcode_update runs only when URL/AP string changes
char s_lastQrPayload[196] = "";

// Thread-safe toast state
SemaphoreHandle_t s_toastMutex = nullptr;
char s_toastMsg[64] = "";
uint32_t s_toastUntilMs = 0;

// ---------------- LVGL Styles ----------------

lv_style_t s_styleScreen;
lv_style_t s_styleCard;
lv_style_t s_styleAccentBar;
lv_style_t s_stylePill;
lv_style_t s_styleBtnPrimary;
lv_style_t s_styleBtnPrimaryPressed;
lv_style_t s_styleBtnSecondary;
lv_style_t s_styleBtnSecondaryPressed;
lv_style_t s_styleNavBtn;
lv_style_t s_styleNavBtnActive;
lv_style_t s_styleNavBtnPressed;

// ---------------- Persistent LVGL Widget Tree ----------------

// Splash view
lv_obj_t *s_splashView = nullptr;
lv_obj_t *s_splashStepLbl = nullptr;
lv_obj_t *s_splashTextLbl = nullptr;
lv_obj_t *s_splashBar = nullptr;

// Live shell
lv_obj_t *s_liveShell = nullptr;
lv_obj_t *s_lblTopLink = nullptr;
lv_obj_t *s_lblTopGps = nullptr;
lv_obj_t *s_lblTopClock = nullptr;
lv_obj_t *s_lblTopQueue = nullptr;
lv_obj_t *s_navBtns[PAGE_COUNT] = {nullptr, nullptr, nullptr, nullptr};

// Toast (on lv_layer_top() for clean automatic dirty-rect compositing)
lv_obj_t *s_toastBox = nullptr;
lv_obj_t *s_toastLbl = nullptr;

// Overlays
lv_obj_t *s_otaView = nullptr;
lv_obj_t *s_otaTitleLbl = nullptr;
lv_obj_t *s_otaStageLbl = nullptr;
lv_obj_t *s_otaBar = nullptr;
lv_obj_t *s_otaPctLbl = nullptr;

lv_obj_t *s_blePinView = nullptr;
lv_obj_t *s_blePinCodeLbl = nullptr;

// Consent wizard (shown on GPS tab when consent is pending)
lv_obj_t *s_consentView = nullptr;
lv_obj_t *s_consentPillLbl = nullptr;
lv_obj_t *s_consentBackBtn = nullptr;
lv_obj_t *s_consentTitleLbl = nullptr;
lv_obj_t *s_consentBodyLbl = nullptr;
lv_obj_t *s_consentLeftBtnLbl = nullptr;
lv_obj_t *s_consentRightBtnLbl = nullptr;

// Page 0: ENV (Hero stepper + 2x2 Grid)
lv_obj_t *s_envHeroView = nullptr;
lv_obj_t *s_envPillLbl = nullptr;
lv_obj_t *s_envValLbl = nullptr;
lv_obj_t *s_envSubLbl = nullptr;

lv_obj_t *s_envGridView = nullptr;
lv_obj_t *s_envGridVals[4] = {nullptr, nullptr, nullptr, nullptr};

// Page 1: GPS (Summary + Active Recording + Coords)
lv_obj_t *s_gpsMainView = nullptr;
lv_obj_t *s_gpsHeadLbl = nullptr;
lv_obj_t *s_gpsSub1Lbl = nullptr;
lv_obj_t *s_gpsSub2Lbl = nullptr;

lv_obj_t *s_gpsRecView = nullptr;
lv_obj_t *s_gpsRecTimerLbl = nullptr;
lv_obj_t *s_gpsRecMetaLbl = nullptr;

lv_obj_t *s_gpsCoordView = nullptr;
lv_obj_t *s_gpsCoordL1 = nullptr;
lv_obj_t *s_gpsCoordL2 = nullptr;
lv_obj_t *s_gpsCoordL3 = nullptr;

// Page 2: LINK (Menu + QR + BLE)
lv_obj_t *s_linkMenuView = nullptr;

lv_obj_t *s_linkQrView = nullptr;
lv_obj_t *s_linkQrObj = nullptr;
lv_obj_t *s_linkQrTitleLbl = nullptr;
lv_obj_t *s_linkQrL1 = nullptr;
lv_obj_t *s_linkQrL2 = nullptr;
lv_obj_t *s_linkQrL3 = nullptr;
lv_obj_t *s_linkHotspotBtn = nullptr;
lv_obj_t *s_linkHotspotBtnLbl = nullptr;

lv_obj_t *s_linkBleView = nullptr;
lv_obj_t *s_linkBleTitleLbl = nullptr;
lv_obj_t *s_linkBleUnitLbl = nullptr;
lv_obj_t *s_linkBleToggleBtn = nullptr;
lv_obj_t *s_linkBleToggleBtnLbl = nullptr;

// Page 3: SYS (Summary + Diagnostics)
lv_obj_t *s_sysSumView = nullptr;
lv_obj_t *s_sysHeadLbl = nullptr;
lv_obj_t *s_sysLine1Lbl = nullptr;
lv_obj_t *s_sysLine2Lbl = nullptr;

lv_obj_t *s_sysDiagView = nullptr;
lv_obj_t *s_sysDiagL1 = nullptr;
lv_obj_t *s_sysDiagL2 = nullptr;
lv_obj_t *s_sysDiagL3 = nullptr;
lv_obj_t *s_sysDiagL4 = nullptr;

// ---------------- Helpers ----------------

uint32_t lvTickMs() { return millis(); }

void lvFlushCb(lv_display_t *disp, const lv_area_t *area, uint8_t *pxMap) {
  uint32_t w = static_cast<uint32_t>(area->x2 - area->x1 + 1);
  uint32_t h = static_cast<uint32_t>(area->y2 - area->y1 + 1);
  s_tft.startWrite();
  s_tft.setAddrWindow(area->x1, area->y1, w, h);
  s_tft.pushColors(reinterpret_cast<uint16_t *>(pxMap), w * h, true);
  s_tft.endWrite();
  lv_display_flush_ready(disp);
}

int16_t bestTwoAvg(int16_t a, int16_t b, int16_t c) {
  int16_t da = (a > b) ? (a - b) : (b - a);
  int16_t db = (a > c) ? (a - c) : (c - a);
  int16_t dc = (c > b) ? (c - b) : (b - c);
  if (da <= db && da <= dc)
    return static_cast<int16_t>((a + b) >> 1);
  if (db <= da && db <= dc)
    return static_cast<int16_t>((a + c) >> 1);
  return static_cast<int16_t>((b + c) >> 1);
}

void selectNavTabIndex(int idx) {
  idx = constrain(idx, 0, PAGE_COUNT - 1);
  if (idx != static_cast<int>(s_page.load())) {
    s_page.store(static_cast<uint8_t>(idx));
    s_uiDirty.store(true);
    netRequestStatusPublish();
  }
}

// Direct level-triggered XPT2046 read on shared VSPI (rotation=1 landscape mapping).
bool readTouchRaw(int& outScreenX, int& outScreenY, int* outRawX = nullptr, int* outRawY = nullptr, int* outZ = nullptr) {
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
    data[4] =
        static_cast<int16_t>(SPI.transfer16(0xD0 /* Y power down */) >> 3);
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
  outScreenX = constrain(mx, 0, SCREEN_W - 1);
  outScreenY = constrain(my, 0, SCREEN_H - 1);
  if (outRawX) *outRawX = rawX;
  if (outRawY) *outRawY = rawY;
  if (outZ) *outZ = z;
  return true;
}

void lvTouchReadCb(lv_indev_t * /*indev*/, lv_indev_data_t *data) {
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
    // If dimmed/off, first tap wakes the display without clicking underlying
    // widgets
    if (powerNotifyTouch()) {
      s_swallowUntilRelease = true;
      s_uiDirty.store(true);
    }
  } else {
    powerNotifyTouch();
  }

  if (s_swallowUntilRelease || otaGetStatus().active ||
      bleGetStatus().passkeyVisible) {
    data->state = LV_INDEV_STATE_RELEASED;
    return;
  }

  // Direct bottom-bar guarantee: any initial press in y >= 200 immediately activates that tab
  if (firstPress && s_liveStarted && sy >= (NAV_BAR_Y - 4)) {
    selectNavTabIndex(sx / 80);
  }

  data->state = LV_INDEV_STATE_PRESSED;
}

void setVisible(lv_obj_t *obj, bool visible) {
  if (!obj)
    return;
  bool hidden = lv_obj_is_hidden(obj);
  if (visible && hidden) {
    lv_obj_set_hidden(obj, false);
  } else if (!visible && !hidden) {
    lv_obj_set_hidden(obj, true);
  }
}

void setLabelIfChanged(lv_obj_t *lbl, const char *text) {
  if (!lbl || !text)
    return;
  const char *cur = lv_label_get_text(lbl);
  if (!cur || strcmp(cur, text) != 0) {
    lv_label_set_text(lbl, text);
  }
}

void setLabelColorIfChanged(lv_obj_t *lbl, uint32_t hexColor) {
  if (!lbl)
    return;
  lv_obj_set_style_text_color(lbl, lv_color_hex(hexColor), LV_PART_MAIN);
}

void applyButtonRole(lv_obj_t *btn, bool primary) {
  if (!btn)
    return;
  lv_obj_remove_style_all(btn);
  if (primary) {
    lv_obj_add_style(btn, &s_styleBtnPrimary, LV_PART_MAIN);
    lv_obj_add_style(btn, &s_styleBtnPrimaryPressed, LV_STATE_PRESSED);
  } else {
    lv_obj_add_style(btn, &s_styleBtnSecondary, LV_PART_MAIN);
    lv_obj_add_style(btn, &s_styleBtnSecondaryPressed, LV_STATE_PRESSED);
  }
}

const char *aqiLabelText(bool valid, int16_t aqi) {
  if (!valid)
    return "NO AQI";
  if (aqi <= 50)
    return "GOOD";
  if (aqi <= 100)
    return "MODERATE";
  if (aqi <= 150)
    return "SENSITIVE";
  if (aqi <= 200)
    return "UNHEALTHY";
  if (aqi <= 300)
    return "VERY POOR";
  return "HAZARD";
}

// ---------------- Widget Factory Helpers ----------------

void disableScroll(lv_obj_t *obj) { lv_obj_set_scrollable(obj, false); }

lv_obj_t *makeViewContainer(lv_obj_t *parent) {
  lv_obj_t *cont = lv_obj_create(parent);
  lv_obj_remove_style_all(cont);
  lv_obj_set_pos(cont, 0, TOP_BAR_H);
  lv_obj_set_size(cont, SCREEN_W, NAV_BAR_Y - TOP_BAR_H);
  lv_obj_set_style_bg_color(cont, lv_color_hex(HEX_BG), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(cont, LV_OPA_COVER, LV_PART_MAIN);
  disableScroll(cont);
  lv_obj_set_hidden(cont, true);
  return cont;
}

lv_obj_t *makeCard(lv_obj_t *parent, int x, int y, int w, int h,
                   bool blueTop = true) {
  lv_obj_t *card = lv_obj_create(parent);
  lv_obj_remove_style_all(card);
  lv_obj_add_style(card, &s_styleCard, LV_PART_MAIN);
  lv_obj_set_pos(card, x, y);
  lv_obj_set_size(card, w, h);
  disableScroll(card);

  if (blueTop) {
    lv_obj_t *bar = lv_obj_create(card);
    lv_obj_remove_style_all(bar);
    lv_obj_add_style(bar, &s_styleAccentBar, LV_PART_MAIN);
    lv_obj_set_pos(bar, 3, 0);
    lv_obj_set_size(bar, w - 6, 3);
    disableScroll(bar);
  }
  return card;
}

lv_obj_t *makeStepPill(lv_obj_t *parent, int x, int y, const char *text) {
  lv_obj_t *pill = lv_obj_create(parent);
  lv_obj_remove_style_all(pill);
  lv_obj_add_style(pill, &s_stylePill, LV_PART_MAIN);
  lv_obj_set_pos(pill, x, y);
  lv_obj_set_size(pill, LV_SIZE_CONTENT, 18);
  disableScroll(pill);

  lv_obj_t *lbl = lv_label_create(pill);
  lv_label_set_text(lbl, text);
  lv_obj_center(lbl);
  return lbl;
}

lv_obj_t *makeLabel(lv_obj_t *parent, int x, int y, int w,
                    const lv_font_t *font, uint32_t hexColor,
                    const char *initText = "",
                    lv_text_align_t align = LV_TEXT_ALIGN_LEFT) {
  lv_obj_t *lbl = lv_label_create(parent);
  lv_obj_set_pos(lbl, x, y);
  if (w > 0) {
    lv_obj_set_width(lbl, w);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_CLIP);
  }
  lv_obj_set_style_text_font(lbl, font, LV_PART_MAIN);
  lv_obj_set_style_text_color(lbl, lv_color_hex(hexColor), LV_PART_MAIN);
  lv_obj_set_style_text_align(lbl, align, LV_PART_MAIN);
  lv_label_set_text(lbl, initText);
  return lbl;
}

lv_obj_t *makeButton(lv_obj_t *parent, int x, int y, int w, int h,
                     const char *text, bool primary, lv_event_cb_t cb,
                     void *userData = nullptr, lv_obj_t **outLbl = nullptr) {
  lv_obj_t *btn = lv_button_create(parent);
  applyButtonRole(btn, primary);
  lv_obj_set_pos(btn, x, y);
  lv_obj_set_size(btn, w, h);
  lv_obj_set_ext_click_area(btn, 6);
  disableScroll(btn);
  if (cb) {
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, userData);
  }

  lv_obj_t *lbl = lv_label_create(btn);
  lv_label_set_text(lbl, text);
  lv_obj_center(lbl);
  if (outLbl)
    *outLbl = lbl;
  return btn;
}

// ---------------- Event Callbacks ----------------

void onNavTabPressed(lv_event_t* e) {
  int idx = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  selectNavTabIndex(idx);
}

void onConsentBackClicked(lv_event_t * /*e*/) {
  s_consentStep = 0;
  s_uiDirty.store(true);
}

void onConsentChoiceClicked(lv_event_t *e) {
  bool isLeft = (reinterpret_cast<intptr_t>(lv_event_get_user_data(e)) == 0);
  if (s_consentStep == 0) {
    if (isLeft) {
      s_consentStep = 1;
      s_uiDirty.store(true);
      return;
    }
    settingsSetGpsPrivacy(GPS_CONSENT_DECLINED, false, 0.0f, 0.0f);
    uiShowToast("Sensors-only mode active", 2500);
    netLogEvent("INFO", "gps_privacy", "GPS declined on board");
  } else {
    if (isLeft) {
      settingsSetGpsPrivacy(GPS_CONSENT_ACCEPTED, false, 0.0f, 0.0f);
      uiShowToast("Exact GPS enabled", 2500);
    } else {
      const float ang = (esp_random() % 36000) * 0.01f * 0.0174533f;
      const float dist = CONSENT_OFFSET_RADIUS_M *
                         (0.6f + 0.4f * ((esp_random() % 1000) / 1000.0f));
      settingsSetGpsPrivacy(GPS_CONSENT_ACCEPTED, true,
                            roundf(dist * cosf(ang)), roundf(dist * sinf(ang)));
      uiShowToast("GPS enabled (~500 m offset)", 2500);
    }
    netLogEvent("INFO", "gps_privacy", "GPS accepted on board");
  }

  s_consentStep = 0;
  netRequestGpsConsentSync();
  netRequestStatusPublish();
  s_uiDirty.store(true);
}

void onEnvPrevClicked(lv_event_t * /*e*/) {
  s_envMetricStep = (s_envMetricStep + 3) % 4;
  s_uiDirty.store(true);
}

void onEnvNextClicked(lv_event_t * /*e*/) {
  s_envMetricStep = (s_envMetricStep + 1) % 4;
  s_uiDirty.store(true);
}

void onEnvGridToggleClicked(lv_event_t * /*e*/) {
  s_envGridMode = true;
  s_uiDirty.store(true);
}

void onEnvGridCardClicked(lv_event_t *e) {
  int metricIdx =
      static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  s_envMetricStep = static_cast<uint8_t>(constrain(metricIdx, 0, 3));
  s_envGridMode = false;
  s_uiDirty.store(true);
}

void onGpsStartRideClicked(lv_event_t * /*e*/) {
  if (sdlogStart()) {
    uiShowToast("Ride recording started", 2500);
  } else {
    uiShowToast("Wait for UTC clock first", 3000);
  }
  netRequestStatusPublish();
  s_uiDirty.store(true);
}

void onGpsStopRideClicked(lv_event_t * /*e*/) {
  sdlogStop();
  netRequestRideUpload();
  uiShowToast("Ride saved - syncing", 2500);
  netRequestStatusPublish();
  s_uiDirty.store(true);
}

void onGpsShowCoordsClicked(lv_event_t * /*e*/) {
  s_gpsShowCoords = true;
  s_uiDirty.store(true);
}

void onGpsBackClicked(lv_event_t * /*e*/) {
  s_gpsShowCoords = false;
  s_uiDirty.store(true);
}

void onLinkMenuChoiceClicked(lv_event_t *e) {
  int step =
      static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  s_linkStep = static_cast<uint8_t>(constrain(step, 1, 3));
  s_lastQrPayload[0] = '\0';
  s_uiDirty.store(true);
}

void onLinkBackClicked(lv_event_t * /*e*/) {
  if (s_linkStep == 2 && portalIsActive() && settingsHasWifiCredentials()) {
    portalStop();
  }
  s_linkStep = 0;
  s_lastQrPayload[0] = '\0';
  s_uiDirty.store(true);
}

void onLinkHotspotToggleClicked(lv_event_t * /*e*/) {
  if (portalIsActive()) {
    if (settingsHasWifiCredentials()) {
      portalStop();
    }
  } else {
    portalStart();
  }
  s_lastQrPayload[0] = '\0';
  netRequestStatusPublish();
  s_uiDirty.store(true);
}

void onLinkBleToggleClicked(lv_event_t * /*e*/) {
  bleToggle();
  s_uiDirty.store(true);
}

void onSysSyncRidesClicked(lv_event_t * /*e*/) {
  netRequestRideUpload();
  uiShowToast("Syncing queued rides...", 2500);
  s_uiDirty.store(true);
}

void onSysShowDiagClicked(lv_event_t * /*e*/) {
  s_sysShowDiag = true;
  s_uiDirty.store(true);
}

void onSysBackClicked(lv_event_t * /*e*/) {
  s_sysShowDiag = false;
  s_uiDirty.store(true);
}

// ---------------- Style & Widget Tree Initialization ----------------

void initStyles() {
  lv_style_init(&s_styleScreen);
  lv_style_set_bg_color(&s_styleScreen, lv_color_hex(HEX_BG));
  lv_style_set_bg_opa(&s_styleScreen, LV_OPA_COVER);
  lv_style_set_text_color(&s_styleScreen, lv_color_hex(HEX_TEXT));
  lv_style_set_text_font(&s_styleScreen, &lv_font_roboto_14);
  lv_style_set_pad_all(&s_styleScreen, 0);
  lv_style_set_border_width(&s_styleScreen, 0);

  lv_style_init(&s_styleCard);
  lv_style_set_bg_color(&s_styleCard, lv_color_hex(HEX_CARD));
  lv_style_set_bg_opa(&s_styleCard, LV_OPA_COVER);
  lv_style_set_border_color(&s_styleCard, lv_color_hex(HEX_BORDER));
  lv_style_set_border_width(&s_styleCard, 1);
  lv_style_set_radius(&s_styleCard, 6);
  lv_style_set_pad_all(&s_styleCard, 0);
  lv_style_set_shadow_width(&s_styleCard, 0);

  lv_style_init(&s_styleAccentBar);
  lv_style_set_bg_color(&s_styleAccentBar, lv_color_hex(HEX_BLUE));
  lv_style_set_bg_opa(&s_styleAccentBar, LV_OPA_COVER);
  lv_style_set_radius(&s_styleAccentBar, 2);
  lv_style_set_border_width(&s_styleAccentBar, 0);

  lv_style_init(&s_stylePill);
  lv_style_set_bg_color(&s_stylePill, lv_color_hex(HEX_SURFACE_ALT));
  lv_style_set_bg_opa(&s_stylePill, LV_OPA_COVER);
  lv_style_set_border_color(&s_stylePill, lv_color_hex(HEX_BORDER));
  lv_style_set_border_width(&s_stylePill, 1);
  lv_style_set_radius(&s_stylePill, 4);
  lv_style_set_pad_hor(&s_stylePill, 7);
  lv_style_set_pad_ver(&s_stylePill, 2);
  lv_style_set_text_color(&s_stylePill, lv_color_hex(HEX_BLUE));
  lv_style_set_text_font(&s_stylePill, &lv_font_roboto_12);

  lv_style_init(&s_styleBtnPrimary);
  lv_style_set_bg_color(&s_styleBtnPrimary, lv_color_hex(HEX_BLUE));
  lv_style_set_bg_opa(&s_styleBtnPrimary, LV_OPA_COVER);
  lv_style_set_border_width(&s_styleBtnPrimary, 0);
  lv_style_set_radius(&s_styleBtnPrimary, 5);
  lv_style_set_shadow_width(&s_styleBtnPrimary, 0);
  lv_style_set_text_color(&s_styleBtnPrimary, lv_color_hex(HEX_WHITE));
  lv_style_set_text_font(&s_styleBtnPrimary, &lv_font_roboto_14);

  lv_style_init(&s_styleBtnPrimaryPressed);
  lv_style_set_bg_color(&s_styleBtnPrimaryPressed,
                        lv_color_hex(HEX_BLUE_PRESSED));
  lv_style_set_bg_opa(&s_styleBtnPrimaryPressed, LV_OPA_COVER);

  lv_style_init(&s_styleBtnSecondary);
  lv_style_set_bg_color(&s_styleBtnSecondary, lv_color_hex(HEX_SURFACE_ALT));
  lv_style_set_bg_opa(&s_styleBtnSecondary, LV_OPA_COVER);
  lv_style_set_border_color(&s_styleBtnSecondary, lv_color_hex(HEX_BORDER));
  lv_style_set_border_width(&s_styleBtnSecondary, 1);
  lv_style_set_radius(&s_styleBtnSecondary, 5);
  lv_style_set_shadow_width(&s_styleBtnSecondary, 0);
  lv_style_set_text_color(&s_styleBtnSecondary, lv_color_hex(HEX_TEXT));
  lv_style_set_text_font(&s_styleBtnSecondary, &lv_font_roboto_14);

  lv_style_init(&s_styleBtnSecondaryPressed);
  lv_style_set_bg_color(&s_styleBtnSecondaryPressed,
                        lv_color_hex(HEX_SURFACE_PRESSED));
  lv_style_set_bg_opa(&s_styleBtnSecondaryPressed, LV_OPA_COVER);

  lv_style_init(&s_styleNavBtn);
  lv_style_set_bg_color(&s_styleNavBtn, lv_color_hex(HEX_WHITE));
  lv_style_set_bg_opa(&s_styleNavBtn, LV_OPA_COVER);
  lv_style_set_border_width(&s_styleNavBtn, 0);
  lv_style_set_radius(&s_styleNavBtn, 5);
  lv_style_set_shadow_width(&s_styleNavBtn, 0);
  lv_style_set_text_color(&s_styleNavBtn, lv_color_hex(HEX_MUTED));
  lv_style_set_text_font(&s_styleNavBtn, &lv_font_roboto_14);

  lv_style_init(&s_styleNavBtnActive);
  lv_style_set_bg_color(&s_styleNavBtnActive, lv_color_hex(HEX_BLUE));
  lv_style_set_bg_opa(&s_styleNavBtnActive, LV_OPA_COVER);
  lv_style_set_text_color(&s_styleNavBtnActive, lv_color_hex(HEX_WHITE));

  lv_style_init(&s_styleNavBtnPressed);
  lv_style_set_bg_color(&s_styleNavBtnPressed,
                        lv_color_hex(HEX_SURFACE_PRESSED));
  lv_style_set_bg_opa(&s_styleNavBtnPressed, LV_OPA_COVER);
}

void buildUiTree() {
  lv_obj_t *scr = lv_screen_active();
  lv_obj_remove_style_all(scr);
  lv_obj_add_style(scr, &s_styleScreen, LV_PART_MAIN);
  disableScroll(scr);

  // ---------------- 1. Boot Splash View ----------------
  s_splashView = lv_obj_create(scr);
  lv_obj_remove_style_all(s_splashView);
  lv_obj_set_pos(s_splashView, 0, 0);
  lv_obj_set_size(s_splashView, SCREEN_W, SCREEN_H);
  lv_obj_set_style_bg_color(s_splashView, lv_color_hex(HEX_BG), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(s_splashView, LV_OPA_COVER, LV_PART_MAIN);
  disableScroll(s_splashView);
  lv_obj_set_hidden(s_splashView, true);

  lv_obj_t *splashHdr = lv_obj_create(s_splashView);
  lv_obj_remove_style_all(splashHdr);
  lv_obj_set_pos(splashHdr, 0, 0);
  lv_obj_set_size(splashHdr, SCREEN_W, 40);
  lv_obj_set_style_bg_color(splashHdr, lv_color_hex(HEX_BLUE), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(splashHdr, LV_OPA_COVER, LV_PART_MAIN);
  disableScroll(splashHdr);
  makeLabel(splashHdr, 16, 11, 288, &lv_font_roboto_17, HEX_WHITE, "WSB Merito Telemetry");

  lv_obj_t* splashCard = makeCard(s_splashView, 12, 54, 296, 152, true);
  makeStepPill(splashCard, 14, 14, "STARTING HARDWARE");
  s_splashStepLbl = makeLabel(splashCard, 14, 42, 268, &lv_font_roboto_14, HEX_BLUE, "Step 0");
  s_splashTextLbl = makeLabel(splashCard, 14, 66, 268, &lv_font_roboto_17, HEX_TEXT, "Initializing...");

  s_splashBar = lv_bar_create(splashCard);
  lv_obj_set_pos(s_splashBar, 14, 112);
  lv_obj_set_size(s_splashBar, 268, 10);
  lv_bar_set_range(s_splashBar, 0, 7);
  lv_bar_set_value(s_splashBar, 0, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(s_splashBar, lv_color_hex(HEX_SURFACE_ALT),
                            LV_PART_MAIN);
  lv_obj_set_style_bg_opa(s_splashBar, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_border_color(s_splashBar, lv_color_hex(HEX_BORDER),
                                LV_PART_MAIN);
  lv_obj_set_style_border_width(s_splashBar, 1, LV_PART_MAIN);
  lv_obj_set_style_radius(s_splashBar, 4, LV_PART_MAIN);
  lv_obj_set_style_bg_color(s_splashBar, lv_color_hex(HEX_BLUE),
                            LV_PART_INDICATOR);
  lv_obj_set_style_bg_opa(s_splashBar, LV_OPA_COVER, LV_PART_INDICATOR);
  lv_obj_set_style_radius(s_splashBar, 4, LV_PART_INDICATOR);

  // ---------------- 2. Live Shell ----------------
  s_liveShell = lv_obj_create(scr);
  lv_obj_remove_style_all(s_liveShell);
  lv_obj_set_pos(s_liveShell, 0, 0);
  lv_obj_set_size(s_liveShell, SCREEN_W, SCREEN_H);
  lv_obj_set_style_bg_color(s_liveShell, lv_color_hex(HEX_BG), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(s_liveShell, LV_OPA_COVER, LV_PART_MAIN);
  disableScroll(s_liveShell);
  lv_obj_set_hidden(s_liveShell, true);

  // Top status bar (0..24)
  lv_obj_t *topBar = lv_obj_create(s_liveShell);
  lv_obj_remove_style_all(topBar);
  lv_obj_set_pos(topBar, 0, 0);
  lv_obj_set_size(topBar, SCREEN_W, TOP_BAR_H);
  lv_obj_set_style_bg_color(topBar, lv_color_hex(HEX_BLUE), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(topBar, LV_OPA_COVER, LV_PART_MAIN);
  disableScroll(topBar);

  lv_obj_t *brandPill = lv_obj_create(topBar);
  lv_obj_remove_style_all(brandPill);
  lv_obj_set_pos(brandPill, 4, 3);
  lv_obj_set_size(brandPill, 58, 18);
  lv_obj_set_style_bg_color(brandPill, lv_color_hex(HEX_WHITE), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(brandPill, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_radius(brandPill, 3, LV_PART_MAIN);
  disableScroll(brandPill);
  lv_obj_t *brandLbl = lv_label_create(brandPill);
  lv_obj_set_style_text_font(brandLbl, &lv_font_roboto_12, LV_PART_MAIN);
  lv_obj_set_style_text_color(brandLbl, lv_color_hex(HEX_BLUE), LV_PART_MAIN);
  lv_label_set_text(brandLbl, "MERITO");
  lv_obj_center(brandLbl);

  s_lblTopLink = makeLabel(topBar, 68, 5, 76, &lv_font_roboto_12, HEX_WHITE, "OFFLINE");
  s_lblTopGps = makeLabel(topBar, 148, 5, 52, &lv_font_roboto_12, HEX_WHITE, "NOGPS");
  s_lblTopClock = makeLabel(topBar, 204, 5, 52, &lv_font_roboto_12, HEX_WHITE, "--:--");

  lv_obj_t *qPill = lv_obj_create(topBar);
  lv_obj_remove_style_all(qPill);
  lv_obj_set_pos(qPill, 260, 3);
  lv_obj_set_size(qPill, 56, 18);
  lv_obj_set_style_bg_color(qPill, lv_color_hex(HEX_WHITE), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(qPill, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_radius(qPill, 3, LV_PART_MAIN);
  disableScroll(qPill);
  s_lblTopQueue = lv_label_create(qPill);
  lv_obj_set_style_text_font(s_lblTopQueue, &lv_font_roboto_12, LV_PART_MAIN);
  lv_obj_set_style_text_color(s_lblTopQueue, lv_color_hex(HEX_BLUE),
                              LV_PART_MAIN);
  lv_label_set_text(s_lblTopQueue, "Q:0");
  lv_obj_center(s_lblTopQueue);

  // ---------------- Overlay A: OTA Update ----------------
  s_otaView = makeViewContainer(s_liveShell);
  {
    lv_obj_t* card = makeCard(s_otaView, 8, 4, 304, 172, true);
    makeStepPill(card, 12, 11, "WIRELESS UPDATE");
    s_otaTitleLbl = makeLabel(card, 12, 36, 280, &lv_font_roboto_17, HEX_TEXT, "Installing OTA");
    s_otaStageLbl = makeLabel(card, 12, 62, 280, &lv_font_roboto_14, HEX_MUTED, "Transferring...");

    s_otaBar = lv_bar_create(card);
    lv_obj_set_pos(s_otaBar, 12, 90);
    lv_obj_set_size(s_otaBar, 280, 12);
    lv_bar_set_range(s_otaBar, 0, 100);
    lv_bar_set_value(s_otaBar, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_otaBar, lv_color_hex(HEX_SURFACE_ALT),
                              LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_otaBar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_otaBar, lv_color_hex(HEX_BORDER),
                                  LV_PART_MAIN);
    lv_obj_set_style_border_width(s_otaBar, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(s_otaBar, 4, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_otaBar, lv_color_hex(HEX_BLUE),
                              LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_otaBar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(s_otaBar, 4, LV_PART_INDICATOR);

    s_otaPctLbl = makeLabel(card, 12, 116, 280, &lv_font_roboto_24, HEX_BLUE, "0%", LV_TEXT_ALIGN_CENTER);
  }

  // ---------------- Overlay B: BLE 6-Digit PIN ----------------
  s_blePinView = makeViewContainer(s_liveShell);
  {
    lv_obj_t* card = makeCard(s_blePinView, 8, 4, 304, 172, true);
    makeStepPill(card, 12, 11, "BLUETOOTH SECURITY");
    makeLabel(card, 12, 38, 280, &lv_font_roboto_17, HEX_TEXT, "Enter Pairing Code", LV_TEXT_ALIGN_CENTER);
    s_blePinCodeLbl = makeLabel(card, 12, 74, 280, &lv_font_roboto_24, HEX_BLUE, "000000", LV_TEXT_ALIGN_CENTER);
    makeLabel(card, 12, 122, 280, &lv_font_roboto_14, HEX_MUTED, "Confirm PIN in browser prompt", LV_TEXT_ALIGN_CENTER);
  }

  // ---------------- View C: 2-Step GPS Consent Wizard ----------------
  s_consentView = makeViewContainer(s_liveShell);
  {
    lv_obj_t* card = makeCard(s_consentView, 8, 4, 304, 172, true);
    s_consentPillLbl = makeStepPill(card, 12, 11, "STEP 1 OF 2 · PRIVACY");
    s_consentBackBtn = makeButton(card, 228, 9, 64, 24, "< Back", false, onConsentBackClicked);
    s_consentTitleLbl = makeLabel(card, 12, 40, 280, &lv_font_roboto_17, HEX_TEXT, "Allow GPS tracking?");
    s_consentBodyLbl = makeLabel(card, 12, 68, 280, &lv_font_roboto_14, HEX_MUTED,
                                 "Location stays off until approved.\nClimate sensors work either way.");
    lv_label_set_long_mode(s_consentBodyLbl, LV_LABEL_LONG_WRAP);

    makeButton(card, 12, 126, 134, 34, "Allow GPS", true, onConsentChoiceClicked,
               reinterpret_cast<void*>(0), &s_consentLeftBtnLbl);
    makeButton(card, 158, 126, 134, 34, "Sensors Only", false, onConsentChoiceClicked,
               reinterpret_cast<void*>(1), &s_consentRightBtnLbl);
  }

  // ---------------- Page 0: ENV (Hero Stepper + 2x2 Grid) ----------------
  s_envHeroView = makeViewContainer(s_liveShell);
  {
    lv_obj_t* card = makeCard(s_envHeroView, 8, 4, 304, 172, true);
    s_envPillLbl = makeStepPill(card, 12, 11, "1 / 4 · TEMPERATURE");
    s_envValLbl = makeLabel(card, 14, 46, 276, &lv_font_roboto_24, HEX_TEXT, "--.- °C");
    s_envSubLbl = makeLabel(card, 14, 86, 276, &lv_font_roboto_14, HEX_MUTED, "Sensor: Waiting");

    // Tap hero area to advance metric too
    lv_obj_t *heroHit = lv_obj_create(card);
    lv_obj_remove_style_all(heroHit);
    lv_obj_set_pos(heroHit, 8, 36);
    lv_obj_set_size(heroHit, 288, 82);
    lv_obj_set_style_bg_opa(heroHit, LV_OPA_TRANSP, LV_PART_MAIN);
    disableScroll(heroHit);
    lv_obj_add_event_cb(heroHit, onEnvNextClicked, LV_EVENT_CLICKED, nullptr);

    makeButton(card, 12, 126, 78, 34, "< Prev", false, onEnvPrevClicked);
    makeButton(card, 98, 126, 108, 34, "All 4 Grid", false, onEnvGridToggleClicked);
    makeButton(card, 214, 126, 78, 34, "Next >", true, onEnvNextClicked);
  }

  s_envGridView = makeViewContainer(s_liveShell);
  {
    static const char *kGridTitles[4] = {"TEMPERATURE", "HUMIDITY", "PRESSURE",
                                         "AIR QUALITY"};
    const int gx[4] = {6, 163, 6, 163};
    const int gy[4] = {4, 4, 92, 92};
    const uint32_t gCol[4] = {HEX_TEXT, HEX_BLUE, HEX_TEXT, HEX_BLUE};
    for (int i = 0; i < 4; ++i) {
      lv_obj_t* c = makeCard(s_envGridView, gx[i], gy[i], 151, 82, true);
      lv_obj_set_clickable(c, true);
      lv_obj_add_event_cb(c, onEnvGridCardClicked, LV_EVENT_CLICKED,
                          reinterpret_cast<void *>(static_cast<intptr_t>(i)));
      makeLabel(c, 10, 12, 132, &lv_font_roboto_12, HEX_MUTED, kGridTitles[i]);
      s_envGridVals[i] = makeLabel(c, 10, 38, 134, &lv_font_roboto_17, gCol[i], "--");
    }
  }

  // ---------------- Page 1: GPS & Ride Recorder ----------------
  s_gpsMainView = makeViewContainer(s_liveShell);
  {
    lv_obj_t* card = makeCard(s_gpsMainView, 8, 4, 304, 172, true);
    makeStepPill(card, 12, 11, "LOCATION & RECORDER");
    s_gpsHeadLbl = makeLabel(card, 14, 40, 276, &lv_font_roboto_17, HEX_TEXT, "Acquiring Satellites...");
    s_gpsSub1Lbl = makeLabel(card, 14, 68, 276, &lv_font_roboto_14, HEX_MUTED, "0 sats");
    s_gpsSub2Lbl = makeLabel(card, 14, 92, 276, &lv_font_roboto_14, HEX_MUTED, "Queued rides: 0");
    makeButton(card, 12, 126, 180, 34, "Start Ride REC", true, onGpsStartRideClicked);
    makeButton(card, 200, 126, 92, 34, "Coords >", false, onGpsShowCoordsClicked);
  }

  s_gpsRecView = makeViewContainer(s_liveShell);
  {
    lv_obj_t* card = makeCard(s_gpsRecView, 8, 4, 304, 172, true);
    makeStepPill(card, 12, 11, "ACTIVE RIDE RECORDING");
    s_gpsRecTimerLbl = makeLabel(card, 14, 42, 276, &lv_font_roboto_24, HEX_BLUE, "00:00");
    s_gpsRecMetaLbl = makeLabel(card, 14, 84, 276, &lv_font_roboto_14, HEX_TEXT, "0 samples · Flash");
    makeButton(card, 12, 126, 280, 34, "Stop & Save Ride", true, onGpsStopRideClicked);
  }

  s_gpsCoordView = makeViewContainer(s_liveShell);
  {
    lv_obj_t* card = makeCard(s_gpsCoordView, 8, 4, 304, 172, true);
    makeStepPill(card, 12, 11, "GPS COORDINATES");
    makeButton(card, 228, 9, 64, 24, "< Back", false, onGpsBackClicked);
    s_gpsCoordL1 = makeLabel(card, 14, 48, 276, &lv_font_roboto_14, HEX_TEXT, "");
    s_gpsCoordL2 = makeLabel(card, 14, 78, 276, &lv_font_roboto_14, HEX_TEXT, "");
    s_gpsCoordL3 = makeLabel(card, 14, 108, 276, &lv_font_roboto_14, HEX_MUTED, "");
  }

  // ---------------- Page 2: LINK (Menu + QR + BLE) ----------------
  s_linkMenuView = makeViewContainer(s_liveShell);
  {
    lv_obj_t* card = makeCard(s_linkMenuView, 8, 4, 304, 172, true);
    makeStepPill(card, 12, 11, "CHOOSE CONNECTION");
    makeButton(card, 12, 38, 280, 36, "1. Phone QR Sign-In", true, onLinkMenuChoiceClicked, reinterpret_cast<void*>(1));
    makeButton(card, 12, 82, 280, 36, "2. Bluetooth Direct Pair", false, onLinkMenuChoiceClicked, reinterpret_cast<void*>(3));
    makeButton(card, 12, 126, 280, 36, "3. Wi-Fi Hotspot Setup", false, onLinkMenuChoiceClicked, reinterpret_cast<void*>(2));
  }

  s_linkQrView = makeViewContainer(s_liveShell);
  {
    lv_obj_t* qrCard = makeCard(s_linkQrView, 8, 18, 138, 138, false);
    s_linkQrObj = lv_qrcode_create(qrCard);
    lv_qrcode_set_size(s_linkQrObj, 122);
    lv_qrcode_set_dark_color(s_linkQrObj, lv_color_hex(HEX_TEXT));
    lv_qrcode_set_light_color(s_linkQrObj, lv_color_hex(HEX_WHITE));
    lv_obj_center(s_linkQrObj);

    makeButton(s_linkQrView, 246, 6, 66, 24, "< Back", false, onLinkBackClicked);
    s_linkQrTitleLbl = makeLabel(s_linkQrView, 154, 36, 158, &lv_font_roboto_17, HEX_TEXT, "Scan QR");
    s_linkQrL1 = makeLabel(s_linkQrView, 154, 62, 158, &lv_font_roboto_14, HEX_BLUE, "");
    s_linkQrL2 = makeLabel(s_linkQrView, 154, 86, 158, &lv_font_roboto_14, HEX_MUTED, "");
    s_linkQrL3 = makeLabel(s_linkQrView, 154, 110, 158, &lv_font_roboto_14, HEX_BLUE, "");
    s_linkHotspotBtn = makeButton(s_linkQrView, 154, 136, 158, 32, "Start Hotspot", true,
                                  onLinkHotspotToggleClicked, nullptr, &s_linkHotspotBtnLbl);
  }

  s_linkBleView = makeViewContainer(s_liveShell);
  {
    lv_obj_t* card = makeCard(s_linkBleView, 8, 4, 304, 172, true);
    makeStepPill(card, 12, 11, "BLUETOOTH LINK");
    makeButton(card, 228, 9, 64, 24, "< Back", false, onLinkBackClicked);
    s_linkBleTitleLbl = makeLabel(card, 14, 42, 276, &lv_font_roboto_17, HEX_TEXT, "Bluetooth Idle");
    s_linkBleUnitLbl = makeLabel(card, 14, 70, 276, &lv_font_roboto_14, HEX_MUTED, "Unit: WSB-CYD");
    makeLabel(card, 14, 94, 276, &lv_font_roboto_14, HEX_MUTED, "Open dashboard > Connect Link");
    s_linkBleToggleBtn = makeButton(card, 12, 126, 280, 34, "Start Bluetooth Pairing", true,
                                    onLinkBleToggleClicked, nullptr, &s_linkBleToggleBtnLbl);
  }

  // ---------------- Page 3: SYS (Summary + Diagnostics) ----------------
  s_sysSumView = makeViewContainer(s_liveShell);
  {
    lv_obj_t* card = makeCard(s_sysSumView, 8, 4, 304, 172, true);
    makeStepPill(card, 12, 11, "SYSTEM SUMMARY");
    s_sysHeadLbl = makeLabel(card, 14, 42, 276, &lv_font_roboto_17, HEX_TEXT, "cyd-01 · FW v1.3.1");
    s_sysLine1Lbl = makeLabel(card, 14, 70, 276, &lv_font_roboto_14, HEX_MUTED, "Link: Offline");
    s_sysLine2Lbl = makeLabel(card, 14, 94, 276, &lv_font_roboto_14, HEX_MUTED, "Storage: Flash · 0 queued");
    makeButton(card, 12, 126, 136, 34, "Sync Rides", true, onSysSyncRidesClicked);
    makeButton(card, 156, 126, 136, 34, "Diagnostics >", false, onSysShowDiagClicked);
  }

  s_sysDiagView = makeViewContainer(s_liveShell);
  {
    lv_obj_t* card = makeCard(s_sysDiagView, 8, 4, 304, 172, true);
    makeStepPill(card, 12, 11, "DIAGNOSTICS");
    makeButton(card, 228, 9, 64, 24, "< Back", false, onSysBackClicked);
    s_sysDiagL1 = makeLabel(card, 14, 44, 276, &lv_font_roboto_14, HEX_TEXT, "");
    s_sysDiagL2 = makeLabel(card, 14, 70, 276, &lv_font_roboto_14, HEX_TEXT, "");
    s_sysDiagL3 = makeLabel(card, 14, 96, 276, &lv_font_roboto_14, HEX_MUTED, "");
    s_sysDiagL4 = makeLabel(card, 14, 122, 276, &lv_font_roboto_14, HEX_MUTED, "");
  }

  // ---------------- Bottom Navigation Bar (204..240, Topmost in s_liveShell) ----------------
  lv_obj_t* navBar = lv_obj_create(s_liveShell);
  lv_obj_remove_style_all(navBar);
  lv_obj_set_pos(navBar, 0, NAV_BAR_Y);
  lv_obj_set_size(navBar, SCREEN_W, NAV_BAR_H);
  lv_obj_set_style_bg_color(navBar, lv_color_hex(HEX_WHITE), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(navBar, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_border_color(navBar, lv_color_hex(HEX_BORDER), LV_PART_MAIN);
  lv_obj_set_style_border_width(navBar, 1, LV_PART_MAIN);
  lv_obj_set_style_border_side(navBar, LV_BORDER_SIDE_TOP, LV_PART_MAIN);
  disableScroll(navBar);

  static const char* kNavNames[PAGE_COUNT] = {"ENV", "GPS", "LINK", "SYS"};
  for (int i = 0; i < PAGE_COUNT; ++i) {
    lv_obj_t* b = lv_button_create(navBar);
    lv_obj_remove_style_all(b);
    lv_obj_add_style(b, &s_styleNavBtn, LV_PART_MAIN);
    lv_obj_add_style(b, &s_styleNavBtnActive, LV_STATE_CHECKED);
    lv_obj_add_style(b, &s_styleNavBtnPressed, LV_STATE_PRESSED);
    lv_obj_set_pos(b, i * 80 + 3, 3);
    lv_obj_set_size(b, 74, NAV_BAR_H - 7);
    lv_obj_set_ext_click_area(b, 8);
    disableScroll(b);
    lv_obj_add_event_cb(b, onNavTabPressed, LV_EVENT_PRESSED, reinterpret_cast<void*>(static_cast<intptr_t>(i)));
    lv_obj_add_event_cb(b, onNavTabPressed, LV_EVENT_CLICKED, reinterpret_cast<void*>(static_cast<intptr_t>(i)));

    lv_obj_t* l = lv_label_create(b);
    lv_label_set_text(l, kNavNames[i]);
    lv_obj_center(l);
    s_navBtns[i] = b;
  }

  // ---------------- Top-Layer Floating Toast ----------------
  s_toastBox = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(s_toastBox);
  lv_obj_set_pos(s_toastBox, 16, 28);
  lv_obj_set_size(s_toastBox, 288, 26);
  lv_obj_set_style_bg_color(s_toastBox, lv_color_hex(HEX_BLUE), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(s_toastBox, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_radius(s_toastBox, 5, LV_PART_MAIN);
  disableScroll(s_toastBox);
  lv_obj_set_hidden(s_toastBox, true);

  s_toastLbl = lv_label_create(s_toastBox);
  lv_obj_set_style_text_font(s_toastLbl, &lv_font_roboto_14, LV_PART_MAIN);
  lv_obj_set_style_text_color(s_toastLbl, lv_color_hex(HEX_WHITE),
                              LV_PART_MAIN);
  lv_label_set_long_mode(s_toastLbl, LV_LABEL_LONG_CLIP);
  lv_obj_set_width(s_toastLbl, 272);
  lv_obj_set_style_text_align(s_toastLbl, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
  lv_label_set_text(s_toastLbl, "");
  lv_obj_center(s_toastLbl);
}

// ---------------- Data Binding Updaters ----------------

void hideAllContentViewsExcept(lv_obj_t* activeView) {
  lv_obj_t* allViews[] = {
      s_otaView,      s_blePinView,  s_consentView, s_envHeroView,
      s_envGridView,  s_gpsMainView, s_gpsRecView,  s_gpsCoordView,
      s_linkMenuView, s_linkQrView,  s_linkBleView, s_sysSumView,
      s_sysDiagView,
  };
  for (lv_obj_t *v : allViews) {
    setVisible(v, v == activeView);
  }
}

void updateTopAndNavBars(const GpsReading &gps, const NetStatus &net,
                         size_t bufferedCount, UiPage activePage) {
  BleStatus ble = bleGetStatus();
  const char *linkTxt = net.apActive                             ? "AP SETUP"
                        : net.mqttConnected                      ? "MQTT OK"
                        : (net.wifiConnected && net.httpHealthy) ? "WIFI OK"
                        : ble.connected                          ? "BLE OK"
                        : ble.advertising                        ? "BLE PAIR"
                                                                 : "OFFLINE";
  const char *gpsTxt = gps.fix ? "GPS" : (gps.hasData ? "WAIT" : "NOGPS");

  char timeBuf[12] = "--:--";
  int64_t epochMs = 0;
  bool haveTime = netGetNtpEpochMs(epochMs);
  if (!haveTime && gps.utcValid) {
    epochMs = gps.utcEpochMs;
    haveTime = true;
  }
  if (haveTime && epochMs > 0) {
    time_t sec = static_cast<time_t>(epochMs / 1000LL);
    struct tm tmUtc;
    gmtime_r(&sec, &tmUtc);
    snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d", tmUtc.tm_hour,
             tmUtc.tm_min);
  }

  char bufTxt[16];
  if (sdlogIsActive()) {
    uint32_t rows = sdlogRecordedRows();
    snprintf(bufTxt, sizeof(bufTxt), rows > 999 ? "REC+" : "R:%u",
             static_cast<unsigned>(rows));
  } else {
    snprintf(bufTxt, sizeof(bufTxt), "Q:%u",
             static_cast<unsigned>(bufferedCount));
  }

  setLabelIfChanged(s_lblTopLink, linkTxt);
  setLabelIfChanged(s_lblTopGps, gpsTxt);
  setLabelIfChanged(s_lblTopClock, timeBuf);
  setLabelIfChanged(s_lblTopQueue, bufTxt);

  for (int i = 0; i < PAGE_COUNT; ++i) {
    bool sel = (i == static_cast<int>(activePage));
    bool checked = lv_obj_has_state(s_navBtns[i], LV_STATE_CHECKED);
    if (sel && !checked) {
      lv_obj_add_state(s_navBtns[i], LV_STATE_CHECKED);
    } else if (!sel && checked) {
      lv_obj_remove_state(s_navBtns[i], LV_STATE_CHECKED);
    }
  }
}

void updateToastBanner(uint32_t now) {
  char msg[64] = "";
  bool active = false;
  if (s_toastMutex) {
    xSemaphoreTake(s_toastMutex, portMAX_DELAY);
    if (s_toastUntilMs != 0 && static_cast<int32_t>(s_toastUntilMs - now) > 0) {
      active = true;
      snprintf(msg, sizeof(msg), "%s", s_toastMsg);
    } else {
      s_toastUntilMs = 0;
    }
    xSemaphoreGive(s_toastMutex);
  }

  if (active) {
    setLabelIfChanged(s_toastLbl, msg);
  }
  setVisible(s_toastBox, active);
}

void bindConsentView() {
  hideAllContentViewsExcept(s_consentView);
  if (s_consentStep == 0) {
    setLabelIfChanged(s_consentPillLbl, "STEP 1 OF 2 · PRIVACY");
    setVisible(s_consentBackBtn, false);
    setLabelIfChanged(s_consentTitleLbl, "Allow GPS tracking?");
    setLabelIfChanged(
        s_consentBodyLbl,
        "Location stays off until approved.\nClimate sensors work either way.");
    setLabelIfChanged(s_consentLeftBtnLbl, "Allow GPS");
    setLabelIfChanged(s_consentRightBtnLbl, "Sensors Only");
  } else {
    setLabelIfChanged(s_consentPillLbl, "STEP 2 OF 2 · PRECISION");
    setVisible(s_consentBackBtn, true);
    setLabelIfChanged(s_consentTitleLbl, "Choose GPS accuracy");
    setLabelIfChanged(
        s_consentBodyLbl,
        "Exact stores true coordinates;\nOffset shifts ~500 m for privacy.");
    setLabelIfChanged(s_consentLeftBtnLbl, "Exact GPS");
    setLabelIfChanged(s_consentRightBtnLbl, "Offset ~500m");
  }
}

void bindEnvView(const EnvReading &env) {
  if (s_envGridMode) {
    hideAllContentViewsExcept(s_envGridView);
    char tBuf[24], hBuf[24], pBuf[24], aBuf[24];
    snprintf(tBuf, sizeof(tBuf), env.tempValid ? "%.1f °C" : "--.- °C",
             env.tempC);
    snprintf(hBuf, sizeof(hBuf), env.humValid ? "%.1f %%" : "--.- %%",
             env.humidity);
    snprintf(pBuf, sizeof(pBuf), env.presValid ? "%.1f hPa" : "---- hPa",
             env.pressureHpa);
    if (env.aqiValid) {
      snprintf(aBuf, sizeof(aBuf), "%d AQI", env.aqi);
    } else {
      snprintf(aBuf, sizeof(aBuf), "-- AQI");
    }
    setLabelIfChanged(s_envGridVals[0], tBuf);
    setLabelIfChanged(s_envGridVals[1], hBuf);
    setLabelIfChanged(s_envGridVals[2], pBuf);
    setLabelIfChanged(s_envGridVals[3], aBuf);
    return;
  }

  hideAllContentViewsExcept(s_envHeroView);
  static const char *kNames[4] = {"TEMPERATURE", "HUMIDITY", "PRESSURE",
                                  "AIR QUALITY"};
  char stepTag[36];
  snprintf(stepTag, sizeof(stepTag), "%u / 4 · %s",
           static_cast<unsigned>((s_envMetricStep % 4) + 1),
           kNames[s_envMetricStep % 4]);
  setLabelIfChanged(s_envPillLbl, stepTag);

  char valBuf[32] = "";
  char subBuf[64] = "";
  switch (s_envMetricStep % 4) {
  case 0:
    snprintf(valBuf, sizeof(valBuf), env.tempValid ? "%.1f °C" : "--.- °C",
             env.tempC);
    snprintf(subBuf, sizeof(subBuf), "Sensor: %s",
             env.envChip == ENV_BME680
                 ? "BME680"
                 : (env.envChip == ENV_BME280 ? "BME280" : "Waiting"));
    break;
  case 1:
    snprintf(valBuf, sizeof(valBuf), env.humValid ? "%.1f %%" : "--.- %%",
             env.humidity);
    snprintf(subBuf, sizeof(subBuf), "%s",
             env.humValid ? (env.humidity >= 35.0f && env.humidity <= 60.0f
                                 ? "Comfort zone (35-60%)"
                                 : "Outside 35-60% range")
                          : "Waiting for humidity sensor");
    break;
  case 2:
    snprintf(valBuf, sizeof(valBuf), env.presValid ? "%.1f hPa" : "----.- hPa",
             env.pressureHpa);
    if (env.baroAltValid) {
      snprintf(subBuf, sizeof(subBuf), "Barometric altitude: %.0f m",
               env.baroAltM);
    } else {
      snprintf(subBuf, sizeof(subBuf), "Station atmospheric pressure");
    }
    break;
  default:
    if (env.aqiValid) {
      snprintf(valBuf, sizeof(valBuf), "%d AQI", env.aqi);
      snprintf(subBuf, sizeof(subBuf), "Rating: %s",
               aqiLabelText(true, env.aqi));
    } else {
      snprintf(valBuf, sizeof(valBuf), "-- AQI");
      snprintf(subBuf, sizeof(subBuf), "Estimating indoor air quality...");
    }
    break;
  }
  setLabelIfChanged(s_envValLbl, valBuf);
  setLabelIfChanged(s_envSubLbl, subBuf);
}

void bindGpsView(const GpsReading &gps, const DeviceConfig &cfg) {
  if (cfg.gps_consent == GPS_CONSENT_PENDING) {
    bindConsentView();
    return;
  }

  if (sdlogIsActive()) {
    hideAllContentViewsExcept(s_gpsRecView);
    uint32_t sec = sdlogElapsedSeconds();
    char timerBuf[32];
    snprintf(timerBuf, sizeof(timerBuf), "%02lu:%02lu",
             static_cast<unsigned long>(sec / 60),
             static_cast<unsigned long>(sec % 60));
    char metaBuf[56];
    snprintf(metaBuf, sizeof(metaBuf), "%lu samples · %s",
             static_cast<unsigned long>(sdlogRecordedRows()),
             strcmp(sdlogStorageName(), "sd") == 0 ? "microSD" : "Flash");
    setLabelIfChanged(s_gpsRecTimerLbl, timerBuf);
    setLabelIfChanged(s_gpsRecMetaLbl, metaBuf);
    return;
  }

  if (s_gpsShowCoords) {
    hideAllContentViewsExcept(s_gpsCoordView);
    char l1[56] = "", l2[56] = "", l3[56] = "";
    if (cfg.gps_consent != GPS_CONSENT_ACCEPTED) {
      snprintf(l1, sizeof(l1), "GPS disabled by privacy setting.");
      snprintf(l2, sizeof(l2), "Enable in dashboard Step 2.");
    } else if (gps.fix && gps.latLonValid) {
      snprintf(l1, sizeof(l1), "Lat %.4f   Lon %.4f", gps.lat, gps.lon);
      snprintf(l2, sizeof(l2), "Alt %.0fm   Spd %.1f km/h",
               gps.altValid ? gps.altM : 0.0f,
               gps.speedValid ? gps.speedKmh : 0.0f);
      snprintf(l3, sizeof(l3), "Sats %u · HDOP %.1f%s", gps.sats,
               gps.hdopValid ? gps.hdop : 0.0f,
               cfg.gps_offset_enabled ? " · Offset" : "");
    } else {
      snprintf(l1, sizeof(l1), "Searching sky (%u satellites)...", gps.sats);
    }
    setLabelIfChanged(s_gpsCoordL1, l1);
    setLabelIfChanged(s_gpsCoordL2, l2);
    setLabelIfChanged(s_gpsCoordL3, l3);
    return;
  }

  hideAllContentViewsExcept(s_gpsMainView);
  char h1[48] = "", s1[56] = "", s2[56] = "";
  if (cfg.gps_consent != GPS_CONSENT_ACCEPTED) {
    setLabelColorIfChanged(s_gpsHeadLbl, HEX_TEXT);
    snprintf(h1, sizeof(h1), "Sensors-Only Mode");
    snprintf(s1, sizeof(s1), "GPS coordinates are not stored.");
    snprintf(s2, sizeof(s2), "Queued rides: %u",
             static_cast<unsigned>(sdlogPendingCount()));
  } else {
    setLabelColorIfChanged(s_gpsHeadLbl, gps.fix ? HEX_BLUE : HEX_TEXT);
    snprintf(h1, sizeof(h1), "%s",
             gps.fix ? "GPS Position Ready" : "Acquiring Satellites...");
    snprintf(s1, sizeof(s1), "%u sats · %s", gps.sats,
             cfg.gps_offset_enabled ? "Privacy offset ON" : "Exact mode");
    snprintf(s2, sizeof(s2), "Queued rides: %u",
             static_cast<unsigned>(sdlogPendingCount()));
  }
  setLabelIfChanged(s_gpsHeadLbl, h1);
  setLabelIfChanged(s_gpsSub1Lbl, s1);
  setLabelIfChanged(s_gpsSub2Lbl, s2);
}

void bindLinkView(const NetStatus &net) {
  if (net.apActive && s_linkStep == 0) {
    s_linkStep = 2;
  }

  if (s_linkStep == 0) {
    hideAllContentViewsExcept(s_linkMenuView);
    return;
  }

  if (s_linkStep == 3) {
    hideAllContentViewsExcept(s_linkBleView);
    BleStatus ble = bleGetStatus();
    bool active = ble.advertising || ble.connected;
    const char *title = ble.connected ? "Connected to Browser"
                                      : (ble.advertising ? "Ready to Pair (5m)"
                                                         : "Bluetooth Idle");
    const char *id = net.deviceId[0] ? net.deviceId : DEVICE_ID;
    char nameBuf[64];
    snprintf(nameBuf, sizeof(nameBuf), "Unit: WSB-CYD-%s", id);

    setLabelColorIfChanged(s_linkBleTitleLbl, active ? HEX_BLUE : HEX_TEXT);
    setLabelIfChanged(s_linkBleTitleLbl, title);
    setLabelIfChanged(s_linkBleUnitLbl, nameBuf);
    setLabelIfChanged(s_linkBleToggleBtnLbl, active
                                                 ? "Turn Bluetooth Off"
                                                 : "Start Bluetooth Pairing");
    applyButtonRole(s_linkBleToggleBtn, !active);
    return;
  }

  hideAllContentViewsExcept(s_linkQrView);
  bool isAp = (s_linkStep == 2);
  char qrPayload[196];
  if (isAp) {
    snprintf(qrPayload, sizeof(qrPayload), "WIFI:T:WPA;S:%s;P:%s;;",
             AP_SETUP_SSID, AP_SETUP_PASS);
  } else if (net.pairUrl[0] != '\0') {
    snprintf(qrPayload, sizeof(qrPayload), "%s", net.pairUrl);
  } else {
    const char *id = net.deviceId[0] ? net.deviceId : DEVICE_ID;
    snprintf(qrPayload, sizeof(qrPayload), "%s/?device=%s", DASHBOARD_BASE_URL,
             id);
  }

  if (strcmp(qrPayload, s_lastQrPayload) != 0) {
    snprintf(s_lastQrPayload, sizeof(s_lastQrPayload), "%s", qrPayload);
    lv_qrcode_update(s_linkQrObj, qrPayload, strlen(qrPayload));
  }

  if (isAp) {
    setLabelIfChanged(s_linkQrTitleLbl, "Setup AP");
    setLabelColorIfChanged(s_linkQrL1, HEX_MUTED);
    setLabelIfChanged(s_linkQrL1, AP_SETUP_SSID);
    char pbuf[36];
    snprintf(pbuf, sizeof(pbuf), "Pass: %s", AP_SETUP_PASS);
    setLabelIfChanged(s_linkQrL2, pbuf);
    setLabelIfChanged(s_linkQrL3, "192.168.4.1");
    setVisible(s_linkQrL3, true);
    setVisible(s_linkHotspotBtn, true);
    setLabelIfChanged(s_linkHotspotBtnLbl,
                      net.apActive ? "Stop Hotspot" : "Start Hotspot");
    applyButtonRole(s_linkHotspotBtn, !net.apActive);
  } else {
    setLabelIfChanged(s_linkQrTitleLbl, "Scan QR");
    setLabelColorIfChanged(s_linkQrL1, HEX_BLUE);
    char codeLine[40];
    snprintf(codeLine, sizeof(codeLine), "Code: %s",
             net.claimCode[0] ? net.claimCode : "syncing...");
    setLabelIfChanged(s_linkQrL1, codeLine);
    setLabelIfChanged(s_linkQrL2,
                      net.wifiConnected ? net.ip : "Waiting for Wi-Fi");
    setVisible(s_linkQrL3, false);
    setVisible(s_linkHotspotBtn, false);
  }
}

void bindSysView(const NetStatus &net, const DeviceConfig &cfg,
                 size_t bufferedCount) {
  if (s_sysShowDiag) {
    hideAllContentViewsExcept(s_sysDiagView);
    uint32_t upSec = millis() / 1000UL;
    uint32_t heapKb = ESP.getFreeHeap() / 1024UL;
    char l1[56], l2[56], l3[56], l4[56];
    snprintf(l1, sizeof(l1), "Up %02lu:%02lu:%02lu · Cfg v%u",
             static_cast<unsigned long>(upSec / 3600),
             static_cast<unsigned long>((upSec % 3600) / 60),
             static_cast<unsigned long>(upSec % 60), cfg.version);
    snprintf(l2, sizeof(l2), "Free Heap %lu KB · Q %u",
             static_cast<unsigned long>(heapKb),
             static_cast<unsigned>(bufferedCount));
    snprintf(l3, sizeof(l3), "MQTT %lu ok / %lu err",
             static_cast<unsigned long>(net.mqttSent),
             static_cast<unsigned long>(net.mqttFailed));
    snprintf(l4, sizeof(l4), "HTTP %lu ok / %lu err",
             static_cast<unsigned long>(net.httpSent),
             static_cast<unsigned long>(net.httpFailed));
    setLabelIfChanged(s_sysDiagL1, l1);
    setLabelIfChanged(s_sysDiagL2, l2);
    setLabelIfChanged(s_sysDiagL3, l3);
    setLabelIfChanged(s_sysDiagL4, l4);
    return;
  }

  hideAllContentViewsExcept(s_sysSumView);
  const char *devId = net.deviceId[0] ? net.deviceId : DEVICE_ID;
  char head[64], line1[56], line2[56];
  snprintf(head, sizeof(head), "%s · FW v%s", devId, FW_VERSION);
  snprintf(line1, sizeof(line1), "Link: %s",
           net.mqttConnected
               ? "Cloud MQTT Connected"
               : (net.wifiConnected ? net.ip : "Offline (buffering)"));
  snprintf(line2, sizeof(line2), "Storage: %s · %u queued",
           strcmp(sdlogStorageName(), "sd") == 0 ? "microSD" : "Flash",
           static_cast<unsigned>(sdlogPendingCount()));
  setLabelIfChanged(s_sysHeadLbl, head);
  setLabelIfChanged(s_sysLine1Lbl, line1);
  setLabelIfChanged(s_sysLine2Lbl, line2);
}

} // namespace

// ---------------- Public UI API ----------------

void uiInit() {
  if (!s_toastMutex) {
    s_toastMutex = xSemaphoreCreateMutex();
  }

  Preferences prefs;
  if (prefs.begin("wsb_ui", true)) {
    s_displayInverted.store(prefs.getBool("inv", true));
    prefs.end();
  }

  // Configure XPT2046 touch pins & VSPI explicitly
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

  s_disp = lv_display_create(SCREEN_W, SCREEN_H);
  lv_display_set_flush_cb(s_disp, lvFlushCb);
  lv_display_set_buffers(s_disp, s_lvDrawBuf, nullptr, sizeof(s_lvDrawBuf),
                         LV_DISPLAY_RENDER_MODE_PARTIAL);

  s_indev = lv_indev_create();
  lv_indev_set_type(s_indev, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(s_indev, lvTouchReadCb);
  lv_indev_set_scroll_limit(s_indev, 32);
  if (lv_timer_t *indevTimer = lv_indev_get_read_timer(s_indev)) {
    lv_timer_set_period(indevTimer, 5);
  }

  initStyles();
  buildUiTree();
  s_lvInitialized = true;
}

void uiShowSplash() {
  if (!s_lvInitialized)
    return;
  s_splashStepCount = 0;
  setVisible(s_liveShell, false);
  setVisible(s_splashView, true);
  lv_bar_set_value(s_splashBar, 0, LV_ANIM_OFF);
  lv_refr_now(s_disp);
}

void uiSplashStep(bool ok, const char *text) {
  if (!s_lvInitialized)
    return;
  ++s_splashStepCount;
  char stepBuf[28];
  snprintf(stepBuf, sizeof(stepBuf), "Step %d", s_splashStepCount);
  setLabelColorIfChanged(s_splashStepLbl, ok ? HEX_BLUE : HEX_MUTED);
  setLabelIfChanged(s_splashStepLbl, stepBuf);
  setLabelIfChanged(s_splashTextLbl, text ? text : "");
  lv_bar_set_value(s_splashBar, min(7, s_splashStepCount), LV_ANIM_OFF);
  lv_refr_now(s_disp);
}

void uiBeginLive(UiPage initialPage) {
  if (initialPage == PAGE_QR && !settingsHasWifiCredentials()) {
    s_linkStep = 2;
  }
  s_page.store(static_cast<uint8_t>(initialPage) % PAGE_COUNT);
  s_liveStarted = true;
  setVisible(s_splashView, false);
  setVisible(s_liveShell, true);
  s_uiDirty.store(true);
  s_lastUiUpdateMs = 0;
}

void uiSetPage(UiPage page) {
  s_page.store(static_cast<uint8_t>(page) % PAGE_COUNT);
  s_uiDirty.store(true);
  s_lastUiUpdateMs = 0;
}

UiPage uiGetPage() { return static_cast<UiPage>(s_page.load() % PAGE_COUNT); }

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

bool uiIsDisplayInverted() { return s_displayInverted.load(); }

void uiShowToast(const char *msg, uint32_t durationMs) {
  if (!msg || !s_toastMutex)
    return;
  xSemaphoreTake(s_toastMutex, portMAX_DELAY);
  snprintf(s_toastMsg, sizeof(s_toastMsg), "%s", msg);
  s_toastUntilMs = millis() + durationMs;
  xSemaphoreGive(s_toastMutex);
  s_uiDirty.store(true);
}

void uiPollTouch() {
  if (!s_lvInitialized)
    return;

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

void uiUpdate(const EnvReading &env, const GpsReading &gps,
              const NetStatus &net, const DeviceConfig &cfg,
              size_t bufferedCount, bool forceRedraw) {
  if (!s_lvInitialized || !s_liveStarted)
    return;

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
  updateToastBanner(now);

  bool dirty = s_uiDirty.exchange(false) || forceRedraw;
  if (!dirty && (now - s_lastUiUpdateMs) < UI_REFRESH_MS) {
    lv_timer_handler();
    return;
  }
  s_lastUiUpdateMs = now;

  UiPage activePage = uiGetPage();
  updateTopAndNavBars(gps, net, bufferedCount, activePage);

  OtaStatus ota = otaGetStatus();
  if (ota.active) {
    hideAllContentViewsExcept(s_otaView);
    char title[48];
    snprintf(title, sizeof(title), "Installing v%s",
             ota.version[0] ? ota.version : "OTA");
    setLabelIfChanged(s_otaTitleLbl, title);
    setLabelIfChanged(s_otaStageLbl,
                      ota.stage[0] ? ota.stage : "Transferring...");
    int pct = constrain(static_cast<int>(ota.pct), 0, 100);
    lv_bar_set_value(s_otaBar, pct, LV_ANIM_OFF);
    char pctBuf[16];
    snprintf(pctBuf, sizeof(pctBuf), "%d%%", pct);
    setLabelIfChanged(s_otaPctLbl, pctBuf);
    lv_timer_handler();
    return;
  }

  BleStatus ble = bleGetStatus();
  if (ble.passkeyVisible) {
    hideAllContentViewsExcept(s_blePinView);
    char pinBuf[16];
    snprintf(pinBuf, sizeof(pinBuf), "%06lu",
             static_cast<unsigned long>(ble.passkey));
    setLabelIfChanged(s_blePinCodeLbl, pinBuf);
    lv_timer_handler();
    return;
  }

  switch (activePage) {
  case PAGE_ENV:
    bindEnvView(env);
    break;
  case PAGE_GPS:
    bindGpsView(gps, cfg);
    break;
  case PAGE_QR:
    bindLinkView(net);
    break;
  case PAGE_SYS:
    bindSysView(net, cfg, bufferedCount);
    break;
  default:
    break;
  }

  lv_timer_handler();
}
