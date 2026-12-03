#include "ui.h"

#include <Preferences.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>
#include <atomic>
#include <cmath>
#include <cstring>
#include <ctime>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <qrcode.h>

#include "ble.h"
#include "config.h"
#include "ota.h"
#include "portal.h"
#include "power.h"
#include "roboto_fonts.h"
#include "sdlog.h"

namespace {

// Strict Flat White + Black Text + Solid Merito Blue (#0066FF) palette (RGB565)
constexpr uint16_t COL_BG = 0xFFFF;           // #FFFFFF pure white
constexpr uint16_t COL_CARD = 0xFFFF;         // #FFFFFF card white
constexpr uint16_t COL_SURFACE_ALT = 0xF79E;  // #F4F4F5 subtle light grey surface
constexpr uint16_t COL_BORDER = 0xE71C;       // #E4E4E7 1px light grey border
constexpr uint16_t COL_TEXT = 0x0000;         // #000000 black primary text
constexpr uint16_t COL_MUTED = 0x52AA;        // #52525B dark grey labels
constexpr uint16_t COL_WHITE = 0xFFFF;        // #FFFFFF white
constexpr uint16_t COL_BLUE = 0x033F;         // #0066FF solid Merito Blue
constexpr uint16_t COL_BLUE_DARK = 0x0255;    // deeper Merito Blue for inactive bars

constexpr int TOP_BAR_H = 24;
constexpr int NAV_BAR_Y = 212;
constexpr int NAV_BAR_H = 28;
constexpr int CONTENT_H = NAV_BAR_Y - TOP_BAR_H;  // 188px

constexpr int TOAST_X = 16;
constexpr int TOAST_Y = 28;
constexpr int TOAST_W = 288;
constexpr int TOAST_H = 26;

constexpr float CONSENT_OFFSET_RADIUS_M = 500.0f;

TFT_eSPI s_tft;
TFT_eSprite s_statusSpr(&s_tft);
TFT_eSprite s_toastSpr(&s_tft);
XPT2046_Touchscreen s_touch(PIN_TOUCH_CS, PIN_TOUCH_IRQ);

const uint8_t* s_activeTftFont = nullptr;

void setTftRoboto(const uint8_t* fontArr) {
  if (s_activeTftFont == fontArr) return;
  s_tft.unloadFont();
  if (fontArr != nullptr) {
    s_tft.loadFont(fontArr);
  }
  s_activeTftFont = fontArr;
}

std::atomic<uint8_t> s_page{PAGE_ENV};
std::atomic<bool> s_needFullPageRedraw{true};
std::atomic<bool> s_displayInverted{true};
std::atomic<bool> s_pendingInvertChange{false};
bool s_wasScreenOff = false;
uint32_t s_lastUiUpdateMs = 0;

// Touch debounce state
bool s_touchWasDown = false;
uint32_t s_lastTouchActionMs = 0;

// Boot splash state (procedural single active step)
int s_splashStepCount = 0;

// Procedural sub-step state per page
uint8_t s_consentStep = 0;     // 0 = Allow GPS?, 1 = Exact vs Offset
uint8_t s_envMetricStep = 0;   // 0=Temp, 1=Humidity, 2=Pressure, 3=AQI
bool s_envGridMode = false;    // false = procedural 1-by-1 hero, true = 2x2 summary
bool s_gpsShowCoords = false;  // false = status + ride action, true = detailed coords
uint8_t s_linkStep = 0;        // 0 = method menu, 1 = phone QR, 2 = Wi-Fi AP QR, 3 = Bluetooth
bool s_sysShowDiag = false;    // false = clean summary, true = technical diagnostics

// Redraw caches to keep updates crisp and flicker-free
char s_lastHeroVal[32] = "";
char s_lastHeroSub[48] = "";
char s_lastQrPayload[196] = "";
bool s_consentDrawn = false;
uint8_t s_lastConsentStepDrawn = 255;
bool s_otaOverlayWasActive = false;
bool s_passkeyOverlayWasActive = false;
uint32_t s_lastPasskeyPin = 0;
bool s_lastGpsRecState = false;

// Thread-safe onboard toast state
SemaphoreHandle_t s_toastMutex = nullptr;
char s_toastMsg[64] = "";
uint32_t s_toastUntilMs = 0;
bool s_toastWasVisible = false;

const char* aqiLabelText(bool valid, int16_t aqi) {
  if (!valid) return "NO AQI";
  if (aqi <= 50) return "GOOD";
  if (aqi <= 100) return "MODERATE";
  if (aqi <= 150) return "SENSITIVE";
  if (aqi <= 200) return "UNHEALTHY";
  if (aqi <= 300) return "VERY POOR";
  return "HAZARD";
}

void drawCardFrame(int x, int y, int w, int h, bool blueTop = true, int barH = 4) {
  s_tft.fillRoundRect(x, y, w, h, 5, COL_CARD);
  s_tft.drawRoundRect(x, y, w, h, 5, COL_BORDER);
  if (blueTop) {
    s_tft.fillRect(x + 2, y + 1, w - 4, barH, COL_BLUE);
  }
}

void drawSolidButton(int x, int y, int w, int h, const char* label, bool primary = true) {
  if (primary) {
    s_tft.fillRoundRect(x, y, w, h, 4, COL_BLUE);
    setTftRoboto(ROBOTO_14);
    s_tft.setTextDatum(MC_DATUM);
    s_tft.setTextColor(COL_WHITE, COL_BLUE, true);
    s_tft.drawString(label, x + (w / 2), y + (h / 2) + 1);
  } else {
    s_tft.fillRoundRect(x, y, w, h, 4, COL_SURFACE_ALT);
    s_tft.drawRoundRect(x, y, w, h, 4, COL_BORDER);
    setTftRoboto(ROBOTO_14);
    s_tft.setTextDatum(MC_DATUM);
    s_tft.setTextColor(COL_TEXT, COL_SURFACE_ALT, true);
    s_tft.drawString(label, x + (w / 2), y + (h / 2) + 1);
  }
}

void drawStepPill(int x, int y, const char* text) {
  int w = strlen(text) * 7 + 16;
  s_tft.fillRoundRect(x, y, w, 18, 3, COL_SURFACE_ALT);
  s_tft.drawRoundRect(x, y, w, 18, 3, COL_BORDER);
  setTftRoboto(ROBOTO_11);
  s_tft.setTextDatum(MC_DATUM);
  s_tft.setTextColor(COL_BLUE, COL_SURFACE_ALT, true);
  s_tft.drawString(text, x + w / 2, y + 10);
}

void drawBottomNav(UiPage activePage) {
  static const char* kLabels[PAGE_COUNT] = {"ENV", "GPS", "LINK", "SYS"};
  s_tft.fillRect(0, NAV_BAR_Y, SCREEN_W, NAV_BAR_H, COL_WHITE);
  s_tft.drawFastHLine(0, NAV_BAR_Y, SCREEN_W, COL_BORDER);

  setTftRoboto(ROBOTO_14);
  for (int i = 0; i < PAGE_COUNT; ++i) {
    int x0 = i * 80;
    bool sel = (i == static_cast<int>(activePage));
    if (sel) {
      s_tft.fillRoundRect(x0 + 4, NAV_BAR_Y + 3, 72, NAV_BAR_H - 6, 4, COL_BLUE);
      s_tft.setTextColor(COL_WHITE, COL_BLUE, true);
    } else {
      s_tft.setTextColor(COL_TEXT, COL_WHITE, true);
    }
    s_tft.setTextDatum(MC_DATUM);
    s_tft.drawString(kLabels[i], x0 + 40, NAV_BAR_Y + (NAV_BAR_H / 2) + 1);
  }
}

void drawStatusBar(const GpsReading& gps, const NetStatus& net, size_t bufferedCount) {
  s_statusSpr.fillSprite(COL_BLUE);

  // Brand pill
  s_statusSpr.fillRoundRect(4, 3, 56, 18, 3, COL_WHITE);
  s_statusSpr.setTextDatum(MC_DATUM);
  s_statusSpr.setTextColor(COL_BLUE, COL_WHITE);
  s_statusSpr.drawString("MERITO", 32, 13);

  // Link status pill
  BleStatus ble = bleGetStatus();
  const char* linkTxt = net.apActive ? "AP SETUP"
                      : net.mqttConnected ? "MQTT OK"
                      : (net.wifiConnected && net.httpHealthy) ? "WIFI OK"
                      : ble.connected ? "BLE OK"
                      : ble.advertising ? "BLE PAIR"
                                        : "OFFLINE";
  s_statusSpr.setTextDatum(ML_DATUM);
  s_statusSpr.setTextColor(COL_WHITE, COL_BLUE);
  s_statusSpr.drawString(linkTxt, 68, 13);

  // GPS concise indicator
  const char* gpsTxt = gps.fix ? "GPS" : (gps.hasData ? "WAIT" : "NOGPS");
  s_statusSpr.drawString(gpsTxt, 152, 13);

  // UTC clock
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
    snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d", tmUtc.tm_hour, tmUtc.tm_min);
  }
  s_statusSpr.drawString(timeBuf, 206, 13);

  // Queue / Active REC badge
  char bufTxt[12];
  if (sdlogIsActive()) {
    uint32_t rows = sdlogRecordedRows();
    snprintf(bufTxt, sizeof(bufTxt), rows > 999 ? "REC+" : "R:%u", static_cast<unsigned>(rows));
  } else {
    snprintf(bufTxt, sizeof(bufTxt), "Q:%u", static_cast<unsigned>(bufferedCount));
  }
  s_statusSpr.fillRoundRect(264, 3, 52, 18, 3, COL_WHITE);
  s_statusSpr.setTextDatum(MC_DATUM);
  s_statusSpr.setTextColor(COL_BLUE, COL_WHITE);
  s_statusSpr.drawString(bufTxt, 290, 13);

  s_statusSpr.pushSprite(0, 0);
}

void drawToastBanner(const char* msg) {
  s_toastSpr.fillSprite(COL_WHITE);
  s_toastSpr.fillRoundRect(0, 0, TOAST_W, TOAST_H, 5, COL_BLUE);
  s_toastSpr.setTextDatum(MC_DATUM);
  s_toastSpr.setTextColor(COL_WHITE, COL_BLUE);
  s_toastSpr.drawString(msg, TOAST_W / 2, (TOAST_H / 2) + 1);
  s_toastSpr.pushSprite(TOAST_X, TOAST_Y);
}

void drawQrMatrix(const char* payload) {
  QRCode qrcode;
  uint8_t qrcodeBytes[200];
  uint8_t ver = (strlen(payload) > 62) ? 5 : 4;
  qrcode_initText(&qrcode, qrcodeBytes, ver, ECC_LOW, payload);

  int scale = (qrcode.size <= 33) ? 4 : 3;
  int qrPx = qrcode.size * scale;
  int pad = 6;
  int boxSize = qrPx + pad * 2;
  int boxX = 12 + (136 - boxSize) / 2;
  int boxY = TOP_BAR_H + (CONTENT_H - boxSize) / 2;

  s_tft.fillRoundRect(boxX, boxY, boxSize, boxSize, 4, COL_WHITE);
  s_tft.drawRoundRect(boxX, boxY, boxSize, boxSize, 4, COL_BORDER);

  int startX = boxX + pad;
  int startY = boxY + pad;
  for (uint8_t y = 0; y < qrcode.size; ++y) {
    for (uint8_t x = 0; x < qrcode.size; ++x) {
      uint16_t color = qrcode_getModule(&qrcode, x, y) ? COL_TEXT : COL_WHITE;
      s_tft.fillRect(startX + x * scale, startY + y * scale, scale, scale, color);
    }
  }
}

// ---------------- Overlays (OTA & BLE PIN) ----------------

void drawOtaOverlay(const OtaStatus& ota, bool full) {
  if (full) {
    s_tft.fillRect(0, TOP_BAR_H, SCREEN_W, CONTENT_H, COL_BG);
    drawCardFrame(8, 30, 304, 174, true, 4);
  }
  drawStepPill(18, 40, "WIRELESS UPDATE");

  setTftRoboto(ROBOTO_18_BOLD);
  s_tft.setTextDatum(TL_DATUM);
  s_tft.setTextColor(COL_TEXT, COL_CARD, true);
  char title[48];
  snprintf(title, sizeof(title), "Installing v%s", ota.version[0] ? ota.version : "OTA");
  s_tft.fillRect(18, 64, 280, 24, COL_CARD);
  s_tft.drawString(title, 18, 64);

  setTftRoboto(ROBOTO_14);
  s_tft.setTextColor(COL_MUTED, COL_CARD, true);
  s_tft.fillRect(18, 90, 280, 20, COL_CARD);
  s_tft.drawString(ota.stage[0] ? ota.stage : "Transferring...", 18, 90);

  constexpr int barX = 18, barY = 118, barW = 284, barH = 16;
  s_tft.drawRoundRect(barX, barY, barW, barH, 4, COL_BORDER);
  int innerW = ((barW - 4) * constrain(static_cast<int>(ota.pct), 0, 100)) / 100;
  if (innerW > 0) s_tft.fillRect(barX + 2, barY + 2, innerW, barH - 4, COL_BLUE);
  if (innerW < (barW - 4)) {
    s_tft.fillRect(barX + 2 + innerW, barY + 2, (barW - 4) - innerW, barH - 4, COL_SURFACE_ALT);
  }

  char pctBuf[16];
  snprintf(pctBuf, sizeof(pctBuf), "%u%%", static_cast<unsigned>(ota.pct));
  s_tft.fillRect(110, 142, 100, 34, COL_CARD);
  setTftRoboto(ROBOTO_28_BOLD);
  s_tft.setTextDatum(TC_DATUM);
  s_tft.setTextColor(COL_BLUE, COL_CARD, true);
  s_tft.drawString(pctBuf, 160, 144);
}

void drawBlePasskeyOverlay(uint32_t passkey) {
  s_tft.fillRect(0, TOP_BAR_H, SCREEN_W, CONTENT_H, COL_BG);
  drawCardFrame(8, 30, 304, 174, true, 4);
  drawStepPill(18, 40, "BLUETOOTH SECURITY");

  setTftRoboto(ROBOTO_18_BOLD);
  s_tft.setTextDatum(TC_DATUM);
  s_tft.setTextColor(COL_TEXT, COL_CARD, true);
  s_tft.drawString("Enter Pairing Code", 160, 66);

  char pinBuf[16];
  snprintf(pinBuf, sizeof(pinBuf), "%06lu", static_cast<unsigned long>(passkey));
  setTftRoboto(ROBOTO_28_BOLD);
  s_tft.setTextColor(COL_BLUE, COL_CARD, true);
  s_tft.drawString(pinBuf, 160, 102);

  setTftRoboto(ROBOTO_14);
  s_tft.setTextColor(COL_MUTED, COL_CARD, true);
  s_tft.drawString("Confirm this 6-digit PIN in Chrome", 160, 152);
  s_tft.drawString("to unlock telemetry & settings.", 160, 172);
}

// ---------------- Procedural 2-Step GPS Consent Wizard ----------------

void drawConsentWizard() {
  s_tft.fillRect(0, TOP_BAR_H, SCREEN_W, CONTENT_H, COL_BG);
  drawCardFrame(8, 30, 304, 174, true, 4);

  if (s_consentStep == 0) {
    drawStepPill(18, 40, "STEP 1 OF 2 · PRIVACY");
    setTftRoboto(ROBOTO_18_BOLD);
    s_tft.setTextDatum(TL_DATUM);
    s_tft.setTextColor(COL_TEXT, COL_CARD, true);
    s_tft.drawString("Allow GPS tracking?", 18, 68);

    setTftRoboto(ROBOTO_14);
    s_tft.setTextColor(COL_MUTED, COL_CARD, true);
    s_tft.drawString("Location is off until you approve.", 18, 98);
    s_tft.drawString("Air & climate sensors work either way.", 18, 118);

    drawSolidButton(18, 154, 136, 36, "Allow GPS", true);
    drawSolidButton(166, 154, 136, 36, "Sensors Only", false);
  } else {
    drawStepPill(18, 40, "STEP 2 OF 2 · PRECISION");
    drawSolidButton(242, 38, 60, 22, "< Back", false);

    setTftRoboto(ROBOTO_18_BOLD);
    s_tft.setTextDatum(TL_DATUM);
    s_tft.setTextColor(COL_TEXT, COL_CARD, true);
    s_tft.drawString("Choose GPS accuracy", 18, 68);

    setTftRoboto(ROBOTO_14);
    s_tft.setTextColor(COL_MUTED, COL_CARD, true);
    s_tft.drawString("Exact stores true position; Offset", 18, 98);
    s_tft.drawString("shifts coordinates ~500 m for privacy.", 18, 118);

    drawSolidButton(18, 154, 136, 36, "Exact GPS", true);
    drawSolidButton(166, 154, 136, 36, "Offset ~500m", false);
  }

  s_consentDrawn = true;
  s_lastConsentStepDrawn = s_consentStep;
}

bool handleConsentTouch(int x, int y) {
  if (s_consentStep == 1 && x >= 238 && x <= 306 && y >= 34 && y <= 64) {
    s_consentStep = 0;
    s_consentDrawn = false;
    s_lastUiUpdateMs = 0;
    return true;
  }

  if (y < 150 || y > 194) return true;
  bool leftBtn = (x >= 14 && x <= 156);
  bool rightBtn = (x >= 162 && x <= 306);
  if (!leftBtn && !rightBtn) return true;

  if (s_consentStep == 0) {
    if (leftBtn) {
      s_consentStep = 1;
      s_consentDrawn = false;
      s_lastUiUpdateMs = 0;
      return true;
    }
    settingsSetGpsPrivacy(GPS_CONSENT_DECLINED, false, 0.0f, 0.0f);
    uiShowToast("Sensors-only mode active", 2500);
    netLogEvent("INFO", "gps_privacy", "GPS declined on board");
  } else {
    if (leftBtn) {
      settingsSetGpsPrivacy(GPS_CONSENT_ACCEPTED, false, 0.0f, 0.0f);
      uiShowToast("Exact GPS enabled", 2500);
    } else {
      const float ang = (esp_random() % 36000) * 0.01f * 0.0174533f;
      const float dist = CONSENT_OFFSET_RADIUS_M * (0.6f + 0.4f * ((esp_random() % 1000) / 1000.0f));
      settingsSetGpsPrivacy(GPS_CONSENT_ACCEPTED, true, roundf(dist * cosf(ang)), roundf(dist * sinf(ang)));
      uiShowToast("GPS enabled (~500 m offset)", 2500);
    }
    netLogEvent("INFO", "gps_privacy", "GPS accepted on board");
  }

  s_consentStep = 0;
  s_consentDrawn = false;
  netRequestGpsConsentSync();
  netRequestStatusPublish();
  s_needFullPageRedraw.store(true);
  s_lastUiUpdateMs = 0;
  return true;
}

// ---------------- Page 0: ENV (Procedural Metric Stepper) ----------------

void drawEnvPage(const EnvReading& env, bool fullRedraw) {
  if (s_envGridMode) {
    if (fullRedraw) {
      drawCardFrame(6, 28, 151, 84, true, 4);
      drawCardFrame(163, 28, 151, 84, true, 4);
      drawCardFrame(6, 118, 151, 86, true, 4);
      drawCardFrame(163, 118, 151, 86, true, 4);

      setTftRoboto(ROBOTO_11);
      s_tft.setTextDatum(TL_DATUM);
      s_tft.setTextColor(COL_MUTED, COL_CARD, true);
      s_tft.drawString("TEMPERATURE", 14, 38);
      s_tft.drawString("HUMIDITY", 171, 38);
      s_tft.drawString("PRESSURE", 14, 128);
      s_tft.drawString("AIR QUALITY", 171, 128);
    }

    char buf[28];
    setTftRoboto(ROBOTO_18_BOLD);
    s_tft.setTextDatum(TL_DATUM);

    s_tft.fillRect(14, 58, 134, 28, COL_CARD);
    snprintf(buf, sizeof(buf), env.tempValid ? "%.1f °C" : "--.- °C", env.tempC);
    s_tft.setTextColor(COL_TEXT, COL_CARD, true);
    s_tft.drawString(buf, 14, 60);

    s_tft.fillRect(171, 58, 134, 28, COL_CARD);
    snprintf(buf, sizeof(buf), env.humValid ? "%.1f %%" : "--.- %%", env.humidity);
    s_tft.setTextColor(COL_BLUE, COL_CARD, true);
    s_tft.drawString(buf, 171, 60);

    s_tft.fillRect(14, 148, 134, 28, COL_CARD);
    snprintf(buf, sizeof(buf), env.presValid ? "%.1f hPa" : "---- hPa", env.pressureHpa);
    s_tft.setTextColor(COL_TEXT, COL_CARD, true);
    s_tft.drawString(buf, 14, 150);

    s_tft.fillRect(171, 148, 134, 28, COL_CARD);
    if (env.aqiValid) {
      snprintf(buf, sizeof(buf), "%d · %s", env.aqi, aqiLabelText(true, env.aqi));
    } else {
      snprintf(buf, sizeof(buf), "-- AQI");
    }
    s_tft.setTextColor(COL_BLUE, COL_CARD, true);
    s_tft.drawString(buf, 171, 150);

    if (fullRedraw) {
      setTftRoboto(ROBOTO_11);
      s_tft.setTextColor(COL_MUTED, COL_CARD, true);
      s_tft.drawString("Tap any card for step view", 14, 184);
    }
    return;
  }

  if (fullRedraw) {
    s_lastHeroVal[0] = '\0';
    s_lastHeroSub[0] = '\0';
    drawCardFrame(8, 28, 304, 176, true, 4);

    char stepTag[28];
    static const char* kNames[4] = {"TEMPERATURE", "HUMIDITY", "PRESSURE", "AIR QUALITY"};
    snprintf(stepTag, sizeof(stepTag), "%u / 4 · %s", static_cast<unsigned>(s_envMetricStep + 1),
             kNames[s_envMetricStep % 4]);
    drawStepPill(18, 38, stepTag);

    drawSolidButton(18, 166, 78, 30, "< Prev", false);
    drawSolidButton(106, 166, 108, 30, "All 4 Grid", false);
    drawSolidButton(224, 166, 78, 30, "Next >", true);
  }

  char valBuf[32] = "";
  char subBuf[48] = "";

  switch (s_envMetricStep % 4) {
    case 0:
      snprintf(valBuf, sizeof(valBuf), env.tempValid ? "%.1f °C" : "--.- °C", env.tempC);
      snprintf(subBuf, sizeof(subBuf), "Sensor: %s",
               env.envChip == ENV_BME680 ? "BME680" : (env.envChip == ENV_BME280 ? "BME280" : "Waiting"));
      break;
    case 1:
      snprintf(valBuf, sizeof(valBuf), env.humValid ? "%.1f %%" : "--.- %%", env.humidity);
      snprintf(subBuf, sizeof(subBuf), "%s",
               env.humValid ? (env.humidity >= 35.0f && env.humidity <= 60.0f
                                   ? "Comfort zone (35-60%)"
                                   : "Outside ideal 35-60% range")
                            : "Waiting for humidity reading");
      break;
    case 2:
      snprintf(valBuf, sizeof(valBuf), env.presValid ? "%.1f hPa" : "----.- hPa", env.pressureHpa);
      if (env.baroAltValid) {
        snprintf(subBuf, sizeof(subBuf), "Est. Barometric Altitude: %.0f m", env.baroAltM);
      } else {
        snprintf(subBuf, sizeof(subBuf), "Barometric station pressure");
      }
      break;
    default:
      if (env.aqiValid) {
        snprintf(valBuf, sizeof(valBuf), "%d AQI", env.aqi);
        snprintf(subBuf, sizeof(subBuf), "Air Quality Rating: %s", aqiLabelText(true, env.aqi));
      } else {
        snprintf(valBuf, sizeof(valBuf), "-- AQI");
        snprintf(subBuf, sizeof(subBuf), "Warming up IAQ estimation...");
      }
      break;
  }

  if (strcmp(valBuf, s_lastHeroVal) != 0) {
    snprintf(s_lastHeroVal, sizeof(s_lastHeroVal), "%s", valBuf);
    s_tft.fillRect(18, 70, 284, 44, COL_CARD);
    setTftRoboto(ROBOTO_28_BOLD);
    s_tft.setTextDatum(TL_DATUM);
    s_tft.setTextColor(COL_TEXT, COL_CARD, true);
    s_tft.drawString(valBuf, 18, 76);
  }

  if (strcmp(subBuf, s_lastHeroSub) != 0) {
    snprintf(s_lastHeroSub, sizeof(s_lastHeroSub), "%s", subBuf);
    s_tft.fillRect(18, 122, 284, 28, COL_CARD);
    setTftRoboto(ROBOTO_14);
    s_tft.setTextDatum(TL_DATUM);
    s_tft.setTextColor(COL_MUTED, COL_CARD, true);
    s_tft.drawString(subBuf, 18, 126);
  }
}

// ---------------- Page 1: GPS & Procedural Ride Recorder ----------------

void drawGpsPage(const GpsReading& gps, const DeviceConfig& cfg, bool fullRedraw) {
  bool rec = sdlogIsActive();
  if (rec != s_lastGpsRecState) {
    s_lastGpsRecState = rec;
    fullRedraw = true;
  }

  if (rec) {
    if (fullRedraw) {
      s_tft.fillRect(0, TOP_BAR_H, SCREEN_W, CONTENT_H, COL_BG);
      drawCardFrame(8, 28, 304, 176, true, 4);
      drawStepPill(18, 38, "ACTIVE RIDE RECORDING");
      drawSolidButton(18, 164, 284, 32, "Stop & Save Ride", true);
    }

    uint32_t sec = sdlogElapsedSeconds();
    char timerBuf[32];
    snprintf(timerBuf, sizeof(timerBuf), "%02lu:%02lu",
             static_cast<unsigned long>(sec / 60), static_cast<unsigned long>(sec % 60));
    s_tft.fillRect(18, 68, 180, 42, COL_CARD);
    setTftRoboto(ROBOTO_28_BOLD);
    s_tft.setTextDatum(TL_DATUM);
    s_tft.setTextColor(COL_BLUE, COL_CARD, true);
    s_tft.drawString(timerBuf, 18, 72);

    char metaBuf[56];
    snprintf(metaBuf, sizeof(metaBuf), "%lu samples · %s storage",
             static_cast<unsigned long>(sdlogRecordedRows()),
             strcmp(sdlogStorageName(), "sd") == 0 ? "microSD" : "Flash");
    s_tft.fillRect(18, 120, 284, 26, COL_CARD);
    setTftRoboto(ROBOTO_14);
    s_tft.setTextColor(COL_TEXT, COL_CARD, true);
    s_tft.drawString(metaBuf, 18, 124);
    return;
  }

  if (s_gpsShowCoords) {
    if (fullRedraw) {
      drawCardFrame(8, 28, 304, 176, true, 4);
      drawStepPill(18, 38, "GPS COORDINATES");
      drawSolidButton(236, 36, 66, 24, "< Back", false);
    }

    char buf[52];
    s_tft.fillRect(18, 68, 284, 126, COL_CARD);
    setTftRoboto(ROBOTO_14);
    s_tft.setTextDatum(TL_DATUM);

    if (cfg.gps_consent != GPS_CONSENT_ACCEPTED) {
      s_tft.setTextColor(COL_MUTED, COL_CARD, true);
      s_tft.drawString("GPS tracking is disabled by your", 18, 82);
      s_tft.drawString("privacy preference.", 18, 104);
      return;
    }

    if (gps.fix && gps.latLonValid) {
      s_tft.setTextColor(COL_TEXT, COL_CARD, true);
      snprintf(buf, sizeof(buf), "Lat: %.5f    Lon: %.5f", gps.lat, gps.lon);
      s_tft.drawString(buf, 18, 72);
      snprintf(buf, sizeof(buf), "Alt: %.1f m    Speed: %.1f km/h",
               gps.altValid ? gps.altM : 0.0f, gps.speedValid ? gps.speedKmh : 0.0f);
      s_tft.drawString(buf, 18, 98);
      snprintf(buf, sizeof(buf), "Satellites: %u    HDOP: %.1f",
               gps.sats, gps.hdopValid ? gps.hdop : 0.0f);
      s_tft.setTextColor(COL_MUTED, COL_CARD, true);
      s_tft.drawString(buf, 18, 124);
      if (cfg.gps_offset_enabled) {
        s_tft.setTextColor(COL_BLUE, COL_CARD, true);
        s_tft.drawString("Privacy offset applied on transmit", 18, 152);
      }
    } else {
      s_tft.setTextColor(COL_MUTED, COL_CARD, true);
      snprintf(buf, sizeof(buf), "Searching sky... (%u satellites)", gps.sats);
      s_tft.drawString(buf, 18, 88);
    }
    return;
  }

  if (fullRedraw) {
    drawCardFrame(8, 28, 304, 176, true, 4);
    drawStepPill(18, 38, "LOCATION & RECORDER");
    drawSolidButton(18, 164, 182, 32, "Start Ride REC", true);
    drawSolidButton(208, 164, 94, 32, "Coords >", false);
  }

  s_tft.fillRect(18, 68, 284, 84, COL_CARD);
  setTftRoboto(ROBOTO_18_BOLD);
  s_tft.setTextDatum(TL_DATUM);

  if (cfg.gps_consent != GPS_CONSENT_ACCEPTED) {
    s_tft.setTextColor(COL_TEXT, COL_CARD, true);
    s_tft.drawString("Sensors-Only Mode", 18, 74);
    setTftRoboto(ROBOTO_14);
    s_tft.setTextColor(COL_MUTED, COL_CARD, true);
    s_tft.drawString("GPS coordinates are not recorded.", 18, 104);
    s_tft.drawString("Change anytime in dashboard Privacy.", 18, 124);
  } else {
    s_tft.setTextColor(gps.fix ? COL_BLUE : COL_TEXT, COL_CARD, true);
    s_tft.drawString(gps.fix ? "GPS Position Ready" : "Acquiring Satellites...", 18, 74);
    setTftRoboto(ROBOTO_14);
    s_tft.setTextColor(COL_MUTED, COL_CARD, true);
    char info[56];
    snprintf(info, sizeof(info), "%u sats · %s",
             gps.sats, cfg.gps_offset_enabled ? "Privacy offset ON" : "Exact mode");
    s_tft.drawString(info, 18, 104);
    snprintf(info, sizeof(info), "Queued rides: %u", static_cast<unsigned>(sdlogPendingCount()));
    s_tft.drawString(info, 18, 124);
  }
}

// ---------------- Page 2: LINK (Procedural Connection Chooser) ----------------

void drawLinkPage(const NetStatus& net, bool fullRedraw) {
  // Auto-jump to Wi-Fi AP QR if AP mode was explicitly started
  if (net.apActive && s_linkStep == 0) {
    s_linkStep = 2;
    fullRedraw = true;
  }

  if (s_linkStep == 0) {
    if (fullRedraw) {
      drawCardFrame(8, 28, 304, 176, true, 4);
      drawStepPill(18, 38, "CHOOSE CONNECTION");
      drawSolidButton(18, 66, 284, 38, "1. Phone QR Sign-In", true);
      drawSolidButton(18, 112, 284, 38, "2. Bluetooth Direct Pair", false);
      drawSolidButton(18, 158, 284, 38, "3. Wi-Fi Hotspot Setup", false);
    }
    return;
  }

  if (s_linkStep == 3) {
    BleStatus ble = bleGetStatus();
    bool active = ble.advertising || ble.connected;
    if (fullRedraw) {
      drawCardFrame(8, 28, 304, 176, true, 4);
      drawStepPill(18, 38, "BLUETOOTH LINK");
      drawSolidButton(236, 36, 66, 24, "< Back", false);
    }
    s_tft.fillRect(18, 68, 284, 86, COL_CARD);
    setTftRoboto(ROBOTO_18_BOLD);
    s_tft.setTextDatum(TL_DATUM);
    s_tft.setTextColor(active ? COL_BLUE : COL_TEXT, COL_CARD, true);
    s_tft.drawString(ble.connected ? "Connected to Browser"
                                   : (ble.advertising ? "Ready to Pair (5m)" : "Bluetooth Idle"),
                     18, 72);

    setTftRoboto(ROBOTO_14);
    s_tft.setTextColor(COL_MUTED, COL_CARD, true);
    char nameBuf[64];
    const char* id = net.deviceId[0] ? net.deviceId : DEVICE_ID;
    snprintf(nameBuf, sizeof(nameBuf), "Unit: WSB-CYD-%s", id);
    s_tft.drawString(nameBuf, 18, 102);
    s_tft.drawString("Open dashboard > Pair Bluetooth", 18, 124);

    drawSolidButton(18, 162, 284, 34, active ? "Turn Bluetooth Off" : "Start Bluetooth Pairing", !active);
    return;
  }

  // Step 1 (Phone QR) or Step 2 (Wi-Fi AP QR)
  bool isAp = (s_linkStep == 2);
  char qrPayload[196];
  if (isAp) {
    snprintf(qrPayload, sizeof(qrPayload), "WIFI:T:WPA;S:%s;P:%s;;", AP_SETUP_SSID, AP_SETUP_PASS);
  } else if (net.pairUrl[0] != '\0') {
    snprintf(qrPayload, sizeof(qrPayload), "%s", net.pairUrl);
  } else {
    const char* id = net.deviceId[0] ? net.deviceId : DEVICE_ID;
    snprintf(qrPayload, sizeof(qrPayload), "%s/?device=%s", DASHBOARD_BASE_URL, id);
  }

  if (fullRedraw || strcmp(qrPayload, s_lastQrPayload) != 0) {
    snprintf(s_lastQrPayload, sizeof(s_lastQrPayload), "%s", qrPayload);
    s_tft.fillRect(0, TOP_BAR_H, SCREEN_W, CONTENT_H, COL_BG);
    drawQrMatrix(qrPayload);

    drawSolidButton(244, 32, 66, 24, "< Back", false);
    setTftRoboto(ROBOTO_18_BOLD);
    s_tft.setTextDatum(TL_DATUM);
    s_tft.setTextColor(COL_TEXT, COL_BG, true);
    s_tft.drawString(isAp ? "Join Setup Wi-Fi" : "Scan on Phone", 160, 64);

    setTftRoboto(ROBOTO_14);
    s_tft.setTextColor(COL_MUTED, COL_BG, true);
    if (isAp) {
      s_tft.drawString(AP_SETUP_SSID, 160, 92);
      char pbuf[32];
      snprintf(pbuf, sizeof(pbuf), "Pass: %s", AP_SETUP_PASS);
      s_tft.drawString(pbuf, 160, 114);
      s_tft.setTextColor(COL_BLUE, COL_BG, true);
      s_tft.drawString("http://192.168.4.1", 160, 136);
      drawSolidButton(160, 166, 150, 32, net.apActive ? "Stop Hotspot" : "Start Hotspot", !net.apActive);
    } else {
      char cbuf[32];
      snprintf(cbuf, sizeof(cbuf), "Code: %s", net.claimCode[0] ? net.claimCode : "syncing...");
      s_tft.setTextColor(COL_BLUE, COL_BG, true);
      s_tft.drawString(cbuf, 160, 94);
      s_tft.setTextColor(COL_MUTED, COL_BG, true);
      s_tft.drawString(net.wifiConnected ? net.ip : "Waiting for Wi-Fi", 160, 118);
    }
  }
}

// ---------------- Page 3: SYS (Summary -> Diagnostics Step) ----------------

void drawSysPage(const NetStatus& net, const DeviceConfig& cfg, size_t bufferedCount, bool fullRedraw) {
  if (s_sysShowDiag) {
    if (fullRedraw) {
      drawCardFrame(8, 28, 304, 176, true, 4);
      drawStepPill(18, 38, "DIAGNOSTICS");
      drawSolidButton(236, 36, 66, 24, "< Back", false);
    }
    s_tft.fillRect(18, 68, 284, 126, COL_CARD);
    setTftRoboto(ROBOTO_14);
    s_tft.setTextDatum(TL_DATUM);
    s_tft.setTextColor(COL_TEXT, COL_CARD, true);

    char buf[56];
    uint32_t upSec = millis() / 1000UL;
    snprintf(buf, sizeof(buf), "Uptime: %02lu:%02lu:%02lu · Cfg v%u",
             static_cast<unsigned long>(upSec / 3600),
             static_cast<unsigned long>((upSec % 3600) / 60),
             static_cast<unsigned long>(upSec % 60), cfg.version);
    s_tft.drawString(buf, 18, 72);

    snprintf(buf, sizeof(buf), "Free Heap: %.1f KB · Queue: %u",
             ESP.getFreeHeap() / 1024.0f, static_cast<unsigned>(bufferedCount));
    s_tft.drawString(buf, 18, 96);

    snprintf(buf, sizeof(buf), "MQTT: %lu ok / %lu err",
             static_cast<unsigned long>(net.mqttSent), static_cast<unsigned long>(net.mqttFailed));
    s_tft.setTextColor(COL_MUTED, COL_CARD, true);
    s_tft.drawString(buf, 18, 120);

    snprintf(buf, sizeof(buf), "HTTP: %lu ok / %lu err · LDR %u",
             static_cast<unsigned long>(net.httpSent), static_cast<unsigned long>(net.httpFailed),
             powerGetLdrRaw());
    s_tft.drawString(buf, 18, 144);
    return;
  }

  if (fullRedraw) {
    drawCardFrame(8, 28, 304, 176, true, 4);
    drawStepPill(18, 38, "SYSTEM SUMMARY");
    drawSolidButton(18, 164, 138, 32, "Sync Rides", true);
    drawSolidButton(164, 164, 138, 32, "Diagnostics >", false);
  }

  s_tft.fillRect(18, 68, 284, 86, COL_CARD);
  const char* devId = net.deviceId[0] ? net.deviceId : DEVICE_ID;
  char head[64];
  snprintf(head, sizeof(head), "%s · FW v%s", devId, FW_VERSION);
  setTftRoboto(ROBOTO_18_BOLD);
  s_tft.setTextDatum(TL_DATUM);
  s_tft.setTextColor(COL_TEXT, COL_CARD, true);
  s_tft.drawString(head, 18, 72);

  setTftRoboto(ROBOTO_14);
  s_tft.setTextColor(COL_MUTED, COL_CARD, true);
  char line1[56];
  snprintf(line1, sizeof(line1), "Network: %s",
           net.mqttConnected ? "Cloud MQTT Connected"
                             : (net.wifiConnected ? net.ip : "Offline (buffering)"));
  s_tft.drawString(line1, 18, 102);

  char line2[56];
  snprintf(line2, sizeof(line2), "Ride Storage: %s · %u queued",
           strcmp(sdlogStorageName(), "sd") == 0 ? "microSD" : "Flash",
           static_cast<unsigned>(sdlogPendingCount()));
  s_tft.drawString(line2, 18, 124);
}

}  // namespace

void uiInit() {
  if (!s_toastMutex) {
    s_toastMutex = xSemaphoreCreateMutex();
  }

  SPI.begin(PIN_TOUCH_CLK, PIN_TOUCH_MISO, PIN_TOUCH_MOSI, PIN_TOUCH_CS);
  s_touch.begin();
  s_touch.setRotation(1);

  s_tft.init();
  s_tft.setRotation(1);
  s_tft.invertDisplay(s_displayInverted.load());
  s_tft.fillScreen(COL_BG);

  s_statusSpr.setColorDepth(16);
  s_statusSpr.createSprite(SCREEN_W, TOP_BAR_H);
  s_statusSpr.loadFont(ROBOTO_11);

  s_toastSpr.setColorDepth(16);
  s_toastSpr.createSprite(TOAST_W, TOAST_H);
  s_toastSpr.loadFont(ROBOTO_14);
}

void uiShowSplash() {
  s_splashStepCount = 0;
  s_tft.fillScreen(COL_BG);
  s_tft.fillRect(0, 0, SCREEN_W, 44, COL_BLUE);

  setTftRoboto(ROBOTO_18_BOLD);
  s_tft.setTextDatum(TL_DATUM);
  s_tft.setTextColor(COL_WHITE, COL_BLUE, true);
  s_tft.drawString("WSB Merito Telemetry", 16, 12);

  drawCardFrame(12, 58, 296, 150, true, 4);
  drawStepPill(24, 70, "STARTING HARDWARE");
}

void uiSplashStep(bool ok, const char* text) {
  ++s_splashStepCount;
  // Procedural splash: update one clean focused progress step instead of dumping 8 lines
  s_tft.fillRect(24, 98, 272, 92, COL_CARD);

  char stepLbl[28];
  snprintf(stepLbl, sizeof(stepLbl), "Check %d", s_splashStepCount);
  setTftRoboto(ROBOTO_14);
  s_tft.setTextDatum(TL_DATUM);
  s_tft.setTextColor(ok ? COL_BLUE : COL_MUTED, COL_CARD, true);
  s_tft.drawString(stepLbl, 24, 102);

  setTftRoboto(ROBOTO_18_BOLD);
  s_tft.setTextColor(COL_TEXT, COL_CARD, true);
  s_tft.drawString(text, 24, 128);

  int barW = min(272, s_splashStepCount * 38);
  s_tft.drawRoundRect(24, 166, 272, 12, 3, COL_BORDER);
  s_tft.fillRect(26, 168, max(4, barW - 4), 8, COL_BLUE);
}

void uiBeginLive(UiPage initialPage) {
  if (initialPage == PAGE_QR && !settingsHasWifiCredentials()) {
    s_linkStep = 2;
  }
  s_page.store(static_cast<uint8_t>(initialPage));
  s_needFullPageRedraw.store(true);
  s_lastUiUpdateMs = 0;
}

void uiSetPage(UiPage page) {
  uint8_t p = static_cast<uint8_t>(page) % PAGE_COUNT;
  s_page.store(p);
  s_needFullPageRedraw.store(true);
  s_lastUiUpdateMs = 0;
}

UiPage uiGetPage() {
  return static_cast<UiPage>(s_page.load() % PAGE_COUNT);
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
  snprintf(s_toastMsg, sizeof(s_toastMsg), "%s", msg);
  s_toastUntilMs = millis() + durationMs;
  xSemaphoreGive(s_toastMutex);
}

void uiPollTouch() {
  if (!sdlogBusLock(5)) return;
  bool touched = s_touch.tirqTouched() && s_touch.touched();
  TS_Point pt = touched ? s_touch.getPoint() : TS_Point();
  sdlogBusUnlock();

  if (!touched) {
    s_touchWasDown = false;
    return;
  }
  uint32_t now = millis();
  if (s_touchWasDown || (now - s_lastTouchActionMs) < TOUCH_DEBOUNCE_MS) return;
  s_touchWasDown = true;
  s_lastTouchActionMs = now;

  int mappedX = map(pt.x, TOUCH_RAW_MIN_X, TOUCH_RAW_MAX_X, 0, SCREEN_W - 1);
  int mappedY = map(pt.y, TOUCH_RAW_MIN_Y, TOUCH_RAW_MAX_Y, 0, SCREEN_H - 1);
  mappedX = constrain(mappedX, 0, SCREEN_W - 1);
  mappedY = constrain(mappedY, 0, SCREEN_H - 1);

  if (powerNotifyTouch()) {
    s_needFullPageRedraw.store(true);
    s_lastUiUpdateMs = 0;
    return;
  }

  if (otaGetStatus().active || bleGetStatus().passkeyVisible) {
    return;
  }

  if (settingsGet().gps_consent == GPS_CONSENT_PENDING && mappedY < 208) {
    handleConsentTouch(mappedX, mappedY);
    return;
  }

  // Bottom navigation bar
  if (mappedY >= 208) {
    int tab = constrain(mappedX / 80, 0, PAGE_COUNT - 1);
    s_page.store(static_cast<uint8_t>(tab));
    s_needFullPageRedraw.store(true);
    s_lastUiUpdateMs = 0;
    netRequestStatusPublish();
    return;
  }

  UiPage cur = uiGetPage();

  if (cur == PAGE_ENV) {
    if (s_envGridMode) {
      s_envGridMode = false;
    } else if (mappedY >= 160 && mappedY <= 202) {
      if (mappedX < 102) {
        s_envMetricStep = (s_envMetricStep + 3) % 4;
      } else if (mappedX <= 218) {
        s_envGridMode = true;
      } else {
        s_envMetricStep = (s_envMetricStep + 1) % 4;
      }
    } else {
      s_envMetricStep = (s_envMetricStep + 1) % 4;
    }
    s_needFullPageRedraw.store(true);
    s_lastUiUpdateMs = 0;
    return;
  }

  if (cur == PAGE_GPS) {
    if (sdlogIsActive()) {
      if (mappedY >= 158 && mappedY <= 202) {
        sdlogStop();
        netRequestRideUpload();
        uiShowToast("Ride saved - syncing", 2500);
        netRequestStatusPublish();
        s_needFullPageRedraw.store(true);
        s_lastUiUpdateMs = 0;
      }
      return;
    }
    if (s_gpsShowCoords) {
      if (mappedX >= 230 && mappedY <= 66) {
        s_gpsShowCoords = false;
        s_needFullPageRedraw.store(true);
        s_lastUiUpdateMs = 0;
      }
      return;
    }
    if (mappedY >= 158 && mappedY <= 202) {
      if (mappedX < 204) {
        if (sdlogStart()) {
          uiShowToast("Ride recording started", 2500);
        } else {
          uiShowToast("Wait for UTC clock first", 3000);
        }
        netRequestStatusPublish();
      } else {
        s_gpsShowCoords = true;
      }
      s_needFullPageRedraw.store(true);
      s_lastUiUpdateMs = 0;
    }
    return;
  }

  if (cur == PAGE_QR) {
    if (s_linkStep == 0) {
      if (mappedY >= 62 && mappedY <= 106) s_linkStep = 1;
      else if (mappedY >= 108 && mappedY <= 152) s_linkStep = 3;
      else if (mappedY >= 154 && mappedY <= 202) s_linkStep = 2;
      s_lastQrPayload[0] = '\0';
      s_needFullPageRedraw.store(true);
      s_lastUiUpdateMs = 0;
      return;
    }
    // < Back button in top-right
    if (mappedX >= 232 && mappedY >= 28 && mappedY <= 64) {
      if (s_linkStep == 2 && portalIsActive() && settingsHasWifiCredentials()) {
        portalStop();
      }
      s_linkStep = 0;
      s_lastQrPayload[0] = '\0';
      s_needFullPageRedraw.store(true);
      s_lastUiUpdateMs = 0;
      return;
    }
    if (s_linkStep == 3 && mappedY >= 156 && mappedY <= 202) {
      bleToggle();
      s_needFullPageRedraw.store(true);
      s_lastUiUpdateMs = 0;
      return;
    }
    if (s_linkStep == 2 && mappedX >= 156 && mappedY >= 160 && mappedY <= 202) {
      if (portalIsActive()) {
        if (settingsHasWifiCredentials()) portalStop();
      } else {
        portalStart();
      }
      s_lastQrPayload[0] = '\0';
      s_needFullPageRedraw.store(true);
      s_lastUiUpdateMs = 0;
      netRequestStatusPublish();
      return;
    }
    return;
  }

  if (cur == PAGE_SYS) {
    if (s_sysShowDiag) {
      if (mappedX >= 230 && mappedY <= 66) {
        s_sysShowDiag = false;
        s_needFullPageRedraw.store(true);
        s_lastUiUpdateMs = 0;
      }
      return;
    }
    if (mappedY >= 158 && mappedY <= 202) {
      if (mappedX < 160) {
        netRequestRideUpload();
        uiShowToast("Syncing queued rides...", 2500);
      } else {
        s_sysShowDiag = true;
      }
      s_needFullPageRedraw.store(true);
      s_lastUiUpdateMs = 0;
    }
  }
}

void uiUpdate(const EnvReading& env,
              const GpsReading& gps,
              const NetStatus& net,
              const DeviceConfig& cfg,
              size_t bufferedCount,
              bool forceRedraw) {
  if (powerIsScreenOff()) {
    s_wasScreenOff = true;
    return;
  }
  if (s_wasScreenOff) {
    s_wasScreenOff = false;
    s_needFullPageRedraw.store(true);
  }
  if (s_pendingInvertChange.exchange(false)) {
    s_tft.invertDisplay(s_displayInverted.load());
    s_needFullPageRedraw.store(true);
  }

  uint32_t now = millis();
  char toastMsg[64] = "";
  bool toastActive = false;
  if (s_toastMutex) {
    xSemaphoreTake(s_toastMutex, portMAX_DELAY);
    if (s_toastUntilMs != 0 && static_cast<int32_t>(s_toastUntilMs - now) > 0) {
      toastActive = true;
      snprintf(toastMsg, sizeof(toastMsg), "%s", s_toastMsg);
    } else {
      s_toastUntilMs = 0;
    }
    xSemaphoreGive(s_toastMutex);
  }
  bool toastExpired = (s_toastWasVisible && !toastActive);
  if (toastExpired) s_toastWasVisible = false;

  bool urgent = s_needFullPageRedraw.load() || forceRedraw || toastExpired;
  if (!urgent && (now - s_lastUiUpdateMs) < UI_REFRESH_MS) return;
  s_lastUiUpdateMs = now;

  bool full = s_needFullPageRedraw.exchange(false) || forceRedraw || toastExpired;
  UiPage activePage = uiGetPage();
  if (full) {
    s_tft.fillRect(0, TOP_BAR_H, SCREEN_W, CONTENT_H, COL_BG);
    drawBottomNav(activePage);
  }

  drawStatusBar(gps, net, bufferedCount);

  OtaStatus ota = otaGetStatus();
  if (ota.active) {
    drawOtaOverlay(ota, full || !s_otaOverlayWasActive);
    s_otaOverlayWasActive = true;
    return;
  }
  if (s_otaOverlayWasActive) {
    s_otaOverlayWasActive = false;
    s_needFullPageRedraw.store(true);
    return;
  }

  BleStatus ble = bleGetStatus();
  if (ble.passkeyVisible) {
    if (full || !s_passkeyOverlayWasActive || ble.passkey != s_lastPasskeyPin) {
      s_lastPasskeyPin = ble.passkey;
      drawBlePasskeyOverlay(ble.passkey);
    }
    s_passkeyOverlayWasActive = true;
    return;
  }
  if (s_passkeyOverlayWasActive) {
    s_passkeyOverlayWasActive = false;
    s_needFullPageRedraw.store(true);
    return;
  }

  if (cfg.gps_consent == GPS_CONSENT_PENDING) {
    if (full || !s_consentDrawn || s_lastConsentStepDrawn != s_consentStep) {
      drawConsentWizard();
    }
    if (toastActive) {
      drawToastBanner(toastMsg);
      s_toastWasVisible = true;
    }
    return;
  }
  s_consentDrawn = false;

  switch (activePage) {
    case PAGE_ENV:
      drawEnvPage(env, full);
      break;
    case PAGE_GPS:
      drawGpsPage(gps, cfg, full);
      break;
    case PAGE_QR:
      drawLinkPage(net, full);
      break;
    case PAGE_SYS:
      drawSysPage(net, cfg, bufferedCount, full);
      break;
    default:
      break;
  }

  if (toastActive) {
    drawToastBanner(toastMsg);
    s_toastWasVisible = true;
  }
}
