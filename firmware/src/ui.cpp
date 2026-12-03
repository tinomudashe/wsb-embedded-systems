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

constexpr int TOP_BAR_H = 24;
constexpr int NAV_BAR_Y = 212;
constexpr int NAV_BAR_H = 28;
constexpr int CONTENT_H = NAV_BAR_Y - TOP_BAR_H;  // 188px

constexpr int TOAST_X = 16;
constexpr int TOAST_Y = 28;
constexpr int TOAST_W = 288;
constexpr int TOAST_H = 26;

constexpr int BAND_MAX_W = 284;
constexpr int BAND_MAX_H = 44;

constexpr float CONSENT_OFFSET_RADIUS_M = 500.0f;

TFT_eSPI s_tft;
TFT_eSprite s_statusSpr(&s_tft);
TFT_eSprite s_toastSpr(&s_tft);
TFT_eSprite s_bandSpr(&s_tft);  // Reusable RAM double-buffer for tear-free text updates
XPT2046_Touchscreen s_touch(PIN_TOUCH_CS, PIN_TOUCH_IRQ);

const uint8_t* s_activeTftFont = nullptr;
const uint8_t* s_activeBandFont = nullptr;

void setTftRoboto(const uint8_t* fontArr) {
  if (s_activeTftFont == fontArr) return;
  s_tft.unloadFont();
  if (fontArr != nullptr) s_tft.loadFont(fontArr);
  s_activeTftFont = fontArr;
}

void setBandRoboto(const uint8_t* fontArr) {
  if (s_activeBandFont == fontArr) return;
  s_bandSpr.unloadFont();
  if (fontArr != nullptr) s_bandSpr.loadFont(fontArr);
  s_activeBandFont = fontArr;
}

// Draws one flicker-free single-line text region via RAM sprite burst push.
void pushBandLine(int x,
                  int y,
                  int w,
                  int h,
                  const uint8_t* fontArr,
                  const char* text,
                  uint16_t fg,
                  uint16_t bg = COL_CARD,
                  uint8_t datum = ML_DATUM) {
  w = constrain(w, 4, BAND_MAX_W);
  h = constrain(h, 4, BAND_MAX_H);
  setBandRoboto(fontArr);
  s_bandSpr.fillRect(0, 0, w, h, bg);
  s_bandSpr.setTextDatum(datum);
  s_bandSpr.setTextColor(fg, bg, true);
  int tx = (datum == MC_DATUM || datum == TC_DATUM) ? (w / 2) : 0;
  int ty = (datum == ML_DATUM || datum == MC_DATUM) ? (h / 2) : 0;
  s_bandSpr.drawString(text, tx, ty);
  s_bandSpr.pushSprite(x, y, 0, 0, w, h);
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

// Boot splash state
int s_splashStepCount = 0;

// Procedural sub-step state per page
uint8_t s_consentStep = 0;     // 0 = Allow GPS?, 1 = Exact vs Offset
uint8_t s_envMetricStep = 0;   // 0=Temp, 1=Humidity, 2=Pressure, 3=AQI
bool s_envGridMode = false;    // false = procedural 1-by-1 hero, true = 2x2 summary
bool s_gpsShowCoords = false;  // false = status + ride action, true = detailed coords
uint8_t s_linkStep = 0;        // 0 = method menu, 1 = phone QR, 2 = Wi-Fi AP QR, 3 = Bluetooth
bool s_sysShowDiag = false;    // false = clean summary, true = technical diagnostics

// Strict dirty caches — zero SPI writes when state is unchanged
char s_lastStatusSig[80] = "";
char s_lastPageSig[256] = "";
char s_lastQrPayload[196] = "";
bool s_consentDrawn = false;
uint8_t s_lastConsentStepDrawn = 255;
bool s_otaOverlayWasActive = false;
int s_lastOtaPct = -1;
char s_lastOtaStage[36] = "";
bool s_passkeyOverlayWasActive = false;
uint32_t s_lastPasskeyPin = 0;
bool s_lastGpsRecState = false;
bool s_lastBleActiveBtn = false;

// Thread-safe onboard toast state
SemaphoreHandle_t s_toastMutex = nullptr;
char s_toastMsg[64] = "";
uint32_t s_toastUntilMs = 0;
bool s_toastWasVisible = false;

void invalidatePageCache() {
  s_lastPageSig[0] = '\0';
}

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
    setTftRoboto(ROBOTO_16);
    s_tft.setTextDatum(MC_DATUM);
    s_tft.setTextColor(COL_WHITE, COL_BLUE, true);
    s_tft.drawString(label, x + (w / 2), y + (h / 2));
  } else {
    s_tft.fillRoundRect(x, y, w, h, 4, COL_SURFACE_ALT);
    s_tft.drawRoundRect(x, y, w, h, 4, COL_BORDER);
    setTftRoboto(ROBOTO_16);
    s_tft.setTextDatum(MC_DATUM);
    s_tft.setTextColor(COL_TEXT, COL_SURFACE_ALT, true);
    s_tft.drawString(label, x + (w / 2), y + (h / 2));
  }
}

void drawStepPill(int x, int y, const char* text) {
  setTftRoboto(ROBOTO_13);
  int tw = s_tft.textWidth(text);
  int w = max(64, tw + 16);
  s_tft.fillRoundRect(x, y, w, 20, 3, COL_SURFACE_ALT);
  s_tft.drawRoundRect(x, y, w, 20, 3, COL_BORDER);
  s_tft.setTextDatum(MC_DATUM);
  s_tft.setTextColor(COL_BLUE, COL_SURFACE_ALT, true);
  s_tft.drawString(text, x + w / 2, y + 10);
}

void drawBottomNav(UiPage activePage) {
  static const char* kLabels[PAGE_COUNT] = {"ENV", "GPS", "LINK", "SYS"};
  s_tft.fillRect(0, NAV_BAR_Y, SCREEN_W, NAV_BAR_H, COL_WHITE);
  s_tft.drawFastHLine(0, NAV_BAR_Y, SCREEN_W, COL_BORDER);

  setTftRoboto(ROBOTO_16);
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
    s_tft.drawString(kLabels[i], x0 + 40, NAV_BAR_Y + (NAV_BAR_H / 2));
  }
}

void drawStatusBar(const GpsReading& gps,
                   const NetStatus& net,
                   size_t bufferedCount,
                   bool force) {
  BleStatus ble = bleGetStatus();
  const char* linkTxt = net.apActive ? "AP SETUP"
                      : net.mqttConnected ? "MQTT OK"
                      : (net.wifiConnected && net.httpHealthy) ? "WIFI OK"
                      : ble.connected ? "BLE OK"
                      : ble.advertising ? "BLE PAIR"
                                        : "OFFLINE";
  const char* gpsTxt = gps.fix ? "GPS" : (gps.hasData ? "WAIT" : "NOGPS");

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

  char bufTxt[12];
  if (sdlogIsActive()) {
    uint32_t rows = sdlogRecordedRows();
    snprintf(bufTxt, sizeof(bufTxt), rows > 999 ? "REC+" : "R:%u", static_cast<unsigned>(rows));
  } else {
    snprintf(bufTxt, sizeof(bufTxt), "Q:%u", static_cast<unsigned>(bufferedCount));
  }

  char sig[80];
  snprintf(sig, sizeof(sig), "%s|%s|%s|%s", linkTxt, gpsTxt, timeBuf, bufTxt);
  if (!force && strcmp(sig, s_lastStatusSig) == 0) {
    return;  // Unchanged -> zero SPI traffic
  }
  snprintf(s_lastStatusSig, sizeof(s_lastStatusSig), "%s", sig);

  s_statusSpr.fillSprite(COL_BLUE);

  s_statusSpr.fillRoundRect(4, 3, 62, 18, 3, COL_WHITE);
  s_statusSpr.setTextDatum(MC_DATUM);
  s_statusSpr.setTextColor(COL_BLUE, COL_WHITE);
  s_statusSpr.drawString("MERITO", 35, 12);

  s_statusSpr.setTextDatum(ML_DATUM);
  s_statusSpr.setTextColor(COL_WHITE, COL_BLUE);
  s_statusSpr.drawString(linkTxt, 72, 12);
  s_statusSpr.drawString(gpsTxt, 152, 12);
  s_statusSpr.drawString(timeBuf, 206, 12);

  s_statusSpr.fillRoundRect(262, 3, 54, 18, 3, COL_WHITE);
  s_statusSpr.setTextDatum(MC_DATUM);
  s_statusSpr.setTextColor(COL_BLUE, COL_WHITE);
  s_statusSpr.drawString(bufTxt, 289, 12);

  s_statusSpr.pushSprite(0, 0);
}

void drawToastBanner(const char* msg) {
  s_toastSpr.fillSprite(COL_WHITE);
  s_toastSpr.fillRoundRect(0, 0, TOAST_W, TOAST_H, 5, COL_BLUE);
  s_toastSpr.setTextDatum(MC_DATUM);
  s_toastSpr.setTextColor(COL_WHITE, COL_BLUE);
  s_toastSpr.drawString(msg, TOAST_W / 2, TOAST_H / 2);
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
    s_lastOtaPct = -1;
    s_lastOtaStage[0] = '\0';
    s_tft.fillRect(0, TOP_BAR_H, SCREEN_W, CONTENT_H, COL_BG);
    drawCardFrame(8, 30, 304, 174, true, 4);
    drawStepPill(18, 40, "WIRELESS UPDATE");

    char title[48];
    snprintf(title, sizeof(title), "Installing v%s", ota.version[0] ? ota.version : "OTA");
    pushBandLine(18, 64, 280, 26, ROBOTO_20_BOLD, title, COL_TEXT);
  }

  const char* stg = ota.stage[0] ? ota.stage : "Transferring...";
  if (strcmp(stg, s_lastOtaStage) != 0) {
    snprintf(s_lastOtaStage, sizeof(s_lastOtaStage), "%s", stg);
    pushBandLine(18, 92, 280, 22, ROBOTO_16, stg, COL_MUTED);
  }

  int pct = constrain(static_cast<int>(ota.pct), 0, 100);
  if (pct != s_lastOtaPct) {
    s_lastOtaPct = pct;
    constexpr int barX = 18, barY = 120, barW = 284, barH = 16;
    s_tft.drawRoundRect(barX, barY, barW, barH, 4, COL_BORDER);
    int innerW = ((barW - 4) * pct) / 100;
    if (innerW > 0) s_tft.fillRect(barX + 2, barY + 2, innerW, barH - 4, COL_BLUE);
    if (innerW < (barW - 4)) {
      s_tft.fillRect(barX + 2 + innerW, barY + 2, (barW - 4) - innerW, barH - 4, COL_SURFACE_ALT);
    }

    char pctBuf[16];
    snprintf(pctBuf, sizeof(pctBuf), "%d%%", pct);
    pushBandLine(100, 144, 120, 42, ROBOTO_32_BOLD, pctBuf, COL_BLUE, COL_CARD, MC_DATUM);
  }
}

void drawBlePasskeyOverlay(uint32_t passkey) {
  s_tft.fillRect(0, TOP_BAR_H, SCREEN_W, CONTENT_H, COL_BG);
  drawCardFrame(8, 30, 304, 174, true, 4);
  drawStepPill(18, 40, "BLUETOOTH SECURITY");

  pushBandLine(18, 64, 284, 26, ROBOTO_20_BOLD, "Enter Pairing Code", COL_TEXT, COL_CARD, MC_DATUM);

  char pinBuf[16];
  snprintf(pinBuf, sizeof(pinBuf), "%06lu", static_cast<unsigned long>(passkey));
  pushBandLine(18, 96, 284, 44, ROBOTO_32_BOLD, pinBuf, COL_BLUE, COL_CARD, MC_DATUM);

  pushBandLine(18, 148, 284, 22, ROBOTO_16, "Confirm PIN in browser prompt", COL_MUTED, COL_CARD, MC_DATUM);
}

// ---------------- Procedural 2-Step GPS Consent Wizard ----------------

void drawConsentWizard() {
  s_tft.fillRect(0, TOP_BAR_H, SCREEN_W, CONTENT_H, COL_BG);
  drawCardFrame(8, 30, 304, 174, true, 4);

  if (s_consentStep == 0) {
    drawStepPill(18, 40, "STEP 1 OF 2 · PRIVACY");
    pushBandLine(18, 68, 284, 26, ROBOTO_20_BOLD, "Allow GPS tracking?", COL_TEXT);
    pushBandLine(18, 98, 284, 22, ROBOTO_16, "Location stays off until approved.", COL_MUTED);
    pushBandLine(18, 120, 284, 22, ROBOTO_16, "Climate sensors work either way.", COL_MUTED);

    drawSolidButton(18, 154, 136, 36, "Allow GPS", true);
    drawSolidButton(166, 154, 136, 36, "Sensors Only", false);
  } else {
    drawStepPill(18, 40, "STEP 2 OF 2 · PRECISION");
    drawSolidButton(238, 38, 64, 24, "< Back", false);

    pushBandLine(18, 68, 284, 26, ROBOTO_20_BOLD, "Choose GPS accuracy", COL_TEXT);
    pushBandLine(18, 98, 284, 22, ROBOTO_16, "Exact stores true coordinates;", COL_MUTED);
    pushBandLine(18, 120, 284, 22, ROBOTO_16, "Offset shifts ~500 m for privacy.", COL_MUTED);

    drawSolidButton(18, 154, 136, 36, "Exact GPS", true);
    drawSolidButton(166, 154, 136, 36, "Offset ~500m", false);
  }

  s_consentDrawn = true;
  s_lastConsentStepDrawn = s_consentStep;
}

bool handleConsentTouch(int x, int y) {
  if (s_consentStep == 1 && x >= 234 && x <= 306 && y >= 34 && y <= 66) {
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
  invalidatePageCache();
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
      invalidatePageCache();
      drawCardFrame(6, 28, 151, 84, true, 4);
      drawCardFrame(163, 28, 151, 84, true, 4);
      drawCardFrame(6, 118, 151, 86, true, 4);
      drawCardFrame(163, 118, 151, 86, true, 4);

      setTftRoboto(ROBOTO_13);
      s_tft.setTextDatum(TL_DATUM);
      s_tft.setTextColor(COL_MUTED, COL_CARD, true);
      s_tft.drawString("TEMPERATURE", 14, 38);
      s_tft.drawString("HUMIDITY", 171, 38);
      s_tft.drawString("PRESSURE", 14, 128);
      s_tft.drawString("AIR QUALITY", 171, 128);
    }

    char tBuf[24], hBuf[24], pBuf[24], aBuf[24];
    snprintf(tBuf, sizeof(tBuf), env.tempValid ? "%.1f °C" : "--.- °C", env.tempC);
    snprintf(hBuf, sizeof(hBuf), env.humValid ? "%.1f %%" : "--.- %%", env.humidity);
    snprintf(pBuf, sizeof(pBuf), env.presValid ? "%.1f hPa" : "---- hPa", env.pressureHpa);
    if (env.aqiValid) {
      snprintf(aBuf, sizeof(aBuf), "%d AQI", env.aqi);
    } else {
      snprintf(aBuf, sizeof(aBuf), "-- AQI");
    }

    char sig[128];
    snprintf(sig, sizeof(sig), "GRID|%s|%s|%s|%s", tBuf, hBuf, pBuf, aBuf);
    if (!fullRedraw && strcmp(sig, s_lastPageSig) == 0) return;
    snprintf(s_lastPageSig, sizeof(s_lastPageSig), "%s", sig);

    pushBandLine(14, 62, 136, 30, ROBOTO_20_BOLD, tBuf, COL_TEXT);
    pushBandLine(171, 62, 136, 30, ROBOTO_20_BOLD, hBuf, COL_BLUE);
    pushBandLine(14, 152, 136, 30, ROBOTO_20_BOLD, pBuf, COL_TEXT);
    pushBandLine(171, 152, 136, 30, ROBOTO_20_BOLD, aBuf, COL_BLUE);
    return;
  }

  if (fullRedraw) {
    invalidatePageCache();
    drawCardFrame(8, 28, 304, 176, true, 4);

    char stepTag[32];
    static const char* kNames[4] = {"TEMPERATURE", "HUMIDITY", "PRESSURE", "AIR QUALITY"};
    snprintf(stepTag, sizeof(stepTag), "%u / 4 · %s", static_cast<unsigned>(s_envMetricStep + 1),
             kNames[s_envMetricStep % 4]);
    drawStepPill(18, 38, stepTag);

    drawSolidButton(18, 164, 78, 32, "< Prev", false);
    drawSolidButton(106, 164, 108, 32, "All 4 Grid", false);
    drawSolidButton(224, 164, 78, 32, "Next >", true);
  }

  char valBuf[32] = "";
  char subBuf[56] = "";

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
                                   : "Outside 35-60% range")
                            : "Waiting for humidity sensor");
      break;
    case 2:
      snprintf(valBuf, sizeof(valBuf), env.presValid ? "%.1f hPa" : "----.- hPa", env.pressureHpa);
      if (env.baroAltValid) {
        snprintf(subBuf, sizeof(subBuf), "Barometric altitude: %.0f m", env.baroAltM);
      } else {
        snprintf(subBuf, sizeof(subBuf), "Station atmospheric pressure");
      }
      break;
    default:
      if (env.aqiValid) {
        snprintf(valBuf, sizeof(valBuf), "%d AQI", env.aqi);
        snprintf(subBuf, sizeof(subBuf), "Rating: %s", aqiLabelText(true, env.aqi));
      } else {
        snprintf(valBuf, sizeof(valBuf), "-- AQI");
        snprintf(subBuf, sizeof(subBuf), "Estimating indoor air quality...");
      }
      break;
  }

  char sig[128];
  snprintf(sig, sizeof(sig), "HERO|%u|%s|%s", static_cast<unsigned>(s_envMetricStep), valBuf, subBuf);
  if (!fullRedraw && strcmp(sig, s_lastPageSig) == 0) return;
  snprintf(s_lastPageSig, sizeof(s_lastPageSig), "%s", sig);

  pushBandLine(18, 70, 280, 44, ROBOTO_32_BOLD, valBuf, COL_TEXT);
  pushBandLine(18, 122, 280, 26, ROBOTO_16, subBuf, COL_MUTED);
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
      invalidatePageCache();
      s_tft.fillRect(0, TOP_BAR_H, SCREEN_W, CONTENT_H, COL_BG);
      drawCardFrame(8, 28, 304, 176, true, 4);
      drawStepPill(18, 38, "ACTIVE RIDE RECORDING");
      drawSolidButton(18, 164, 284, 32, "Stop & Save Ride", true);
    }

    uint32_t sec = sdlogElapsedSeconds();
    char timerBuf[32];
    snprintf(timerBuf, sizeof(timerBuf), "%02lu:%02lu",
             static_cast<unsigned long>(sec / 60), static_cast<unsigned long>(sec % 60));

    char metaBuf[56];
    snprintf(metaBuf, sizeof(metaBuf), "%lu samples · %s",
             static_cast<unsigned long>(sdlogRecordedRows()),
             strcmp(sdlogStorageName(), "sd") == 0 ? "microSD" : "Flash");

    char sig[128];
    snprintf(sig, sizeof(sig), "REC|%s|%s", timerBuf, metaBuf);
    if (!fullRedraw && strcmp(sig, s_lastPageSig) == 0) return;
    snprintf(s_lastPageSig, sizeof(s_lastPageSig), "%s", sig);

    pushBandLine(18, 68, 220, 44, ROBOTO_32_BOLD, timerBuf, COL_BLUE);
    pushBandLine(18, 120, 280, 26, ROBOTO_16, metaBuf, COL_TEXT);
    return;
  }

  if (s_gpsShowCoords) {
    if (fullRedraw) {
      invalidatePageCache();
      drawCardFrame(8, 28, 304, 176, true, 4);
      drawStepPill(18, 38, "GPS COORDINATES");
      drawSolidButton(236, 36, 66, 24, "< Back", false);
    }

    char l1[52] = "", l2[52] = "", l3[52] = "";
    if (cfg.gps_consent != GPS_CONSENT_ACCEPTED) {
      snprintf(l1, sizeof(l1), "GPS disabled by privacy setting.");
      snprintf(l2, sizeof(l2), "Enable in dashboard Step 2.");
    } else if (gps.fix && gps.latLonValid) {
      snprintf(l1, sizeof(l1), "Lat %.4f   Lon %.4f", gps.lat, gps.lon);
      snprintf(l2, sizeof(l2), "Alt %.0fm   Spd %.1f km/h",
               gps.altValid ? gps.altM : 0.0f, gps.speedValid ? gps.speedKmh : 0.0f);
      snprintf(l3, sizeof(l3), "Sats %u · HDOP %.1f%s",
               gps.sats, gps.hdopValid ? gps.hdop : 0.0f,
               cfg.gps_offset_enabled ? " · Offset" : "");
    } else {
      snprintf(l1, sizeof(l1), "Searching sky (%u satellites)...", gps.sats);
    }

    char sig[192];
    snprintf(sig, sizeof(sig), "GCOORD|%s|%s|%s", l1, l2, l3);
    if (!fullRedraw && strcmp(sig, s_lastPageSig) == 0) return;
    snprintf(s_lastPageSig, sizeof(s_lastPageSig), "%s", sig);

    pushBandLine(18, 74, 280, 26, ROBOTO_16, l1, COL_TEXT);
    pushBandLine(18, 106, 280, 26, ROBOTO_16, l2, COL_TEXT);
    pushBandLine(18, 138, 280, 26, ROBOTO_16, l3, COL_MUTED);
    return;
  }

  if (fullRedraw) {
    invalidatePageCache();
    drawCardFrame(8, 28, 304, 176, true, 4);
    drawStepPill(18, 38, "LOCATION & RECORDER");
    drawSolidButton(18, 164, 182, 32, "Start Ride REC", true);
    drawSolidButton(208, 164, 94, 32, "Coords >", false);
  }

  char h1[48] = "", s1[52] = "", s2[52] = "";
  uint16_t hCol = COL_TEXT;
  if (cfg.gps_consent != GPS_CONSENT_ACCEPTED) {
    snprintf(h1, sizeof(h1), "Sensors-Only Mode");
    snprintf(s1, sizeof(s1), "GPS coordinates are not stored.");
    snprintf(s2, sizeof(s2), "Queued rides: %u", static_cast<unsigned>(sdlogPendingCount()));
  } else {
    hCol = gps.fix ? COL_BLUE : COL_TEXT;
    snprintf(h1, sizeof(h1), "%s", gps.fix ? "GPS Position Ready" : "Acquiring Satellites...");
    snprintf(s1, sizeof(s1), "%u sats · %s",
             gps.sats, cfg.gps_offset_enabled ? "Privacy offset ON" : "Exact mode");
    snprintf(s2, sizeof(s2), "Queued rides: %u", static_cast<unsigned>(sdlogPendingCount()));
  }

  char sig[192];
  snprintf(sig, sizeof(sig), "GSUM|%s|%s|%s", h1, s1, s2);
  if (!fullRedraw && strcmp(sig, s_lastPageSig) == 0) return;
  snprintf(s_lastPageSig, sizeof(s_lastPageSig), "%s", sig);

  pushBandLine(18, 70, 280, 28, ROBOTO_20_BOLD, h1, hCol);
  pushBandLine(18, 102, 280, 24, ROBOTO_16, s1, COL_MUTED);
  pushBandLine(18, 128, 280, 24, ROBOTO_16, s2, COL_MUTED);
}

// ---------------- Page 2: LINK (Procedural Connection Chooser) ----------------

void drawLinkPage(const NetStatus& net, bool fullRedraw) {
  if (net.apActive && s_linkStep == 0) {
    s_linkStep = 2;
    fullRedraw = true;
  }

  if (s_linkStep == 0) {
    if (fullRedraw) {
      invalidatePageCache();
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
    if (fullRedraw || active != s_lastBleActiveBtn) {
      s_lastBleActiveBtn = active;
      invalidatePageCache();
      drawCardFrame(8, 28, 304, 176, true, 4);
      drawStepPill(18, 38, "BLUETOOTH LINK");
      drawSolidButton(236, 36, 66, 24, "< Back", false);
      drawSolidButton(18, 162, 284, 34, active ? "Turn Bluetooth Off" : "Start Bluetooth Pairing", !active);
    }

    const char* title = ble.connected ? "Connected to Browser"
                      : (ble.advertising ? "Ready to Pair (5m)" : "Bluetooth Idle");
    const char* id = net.deviceId[0] ? net.deviceId : DEVICE_ID;
    char nameBuf[64];
    snprintf(nameBuf, sizeof(nameBuf), "Unit: WSB-CYD-%s", id);

    char sig[160];
    snprintf(sig, sizeof(sig), "BLE|%s|%s", title, nameBuf);
    if (!fullRedraw && strcmp(sig, s_lastPageSig) == 0) return;
    snprintf(s_lastPageSig, sizeof(s_lastPageSig), "%s", sig);

    pushBandLine(18, 70, 280, 28, ROBOTO_20_BOLD, title, active ? COL_BLUE : COL_TEXT);
    pushBandLine(18, 102, 280, 24, ROBOTO_16, nameBuf, COL_MUTED);
    pushBandLine(18, 128, 280, 24, ROBOTO_16, "Open dashboard > Connect Link", COL_MUTED);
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

  char rightLine[40];
  if (isAp) {
    snprintf(rightLine, sizeof(rightLine), "%s", net.apActive ? "AP Active" : "AP Standby");
  } else {
    snprintf(rightLine, sizeof(rightLine), "Code: %s", net.claimCode[0] ? net.claimCode : "syncing...");
  }

  if (fullRedraw || strcmp(qrPayload, s_lastQrPayload) != 0) {
    snprintf(s_lastQrPayload, sizeof(s_lastQrPayload), "%s", qrPayload);
    invalidatePageCache();
    s_tft.fillRect(0, TOP_BAR_H, SCREEN_W, CONTENT_H, COL_BG);
    drawQrMatrix(qrPayload);

    drawSolidButton(244, 32, 66, 24, "< Back", false);
    pushBandLine(158, 62, 154, 26, ROBOTO_20_BOLD, isAp ? "Join Setup AP" : "Scan on Phone", COL_TEXT, COL_BG);

    if (isAp) {
      pushBandLine(158, 92, 154, 22, ROBOTO_16, AP_SETUP_SSID, COL_MUTED, COL_BG);
      char pbuf[32];
      snprintf(pbuf, sizeof(pbuf), "Pass: %s", AP_SETUP_PASS);
      pushBandLine(158, 116, 154, 22, ROBOTO_16, pbuf, COL_MUTED, COL_BG);
      pushBandLine(158, 140, 154, 22, ROBOTO_16, "192.168.4.1", COL_BLUE, COL_BG);
      drawSolidButton(158, 168, 152, 30, net.apActive ? "Stop Hotspot" : "Start Hotspot", !net.apActive);
    }
  }

  if (!isAp) {
    const char* subIp = net.wifiConnected ? net.ip : "Waiting for Wi-Fi";
    char sig[128];
    snprintf(sig, sizeof(sig), "QR1|%s|%s", rightLine, subIp);
    if (!fullRedraw && strcmp(sig, s_lastPageSig) == 0) return;
    snprintf(s_lastPageSig, sizeof(s_lastPageSig), "%s", sig);

    pushBandLine(158, 94, 154, 24, ROBOTO_16, rightLine, COL_BLUE, COL_BG);
    pushBandLine(158, 122, 154, 24, ROBOTO_16, subIp, COL_MUTED, COL_BG);
  }
}

// ---------------- Page 3: SYS (Summary -> Diagnostics Step) ----------------

void drawSysPage(const NetStatus& net, const DeviceConfig& cfg, size_t bufferedCount, bool fullRedraw) {
  if (s_sysShowDiag) {
    if (fullRedraw) {
      invalidatePageCache();
      drawCardFrame(8, 28, 304, 176, true, 4);
      drawStepPill(18, 38, "DIAGNOSTICS");
      drawSolidButton(236, 36, 66, 24, "< Back", false);
    }

    // Quantize uptime to 1-second steps and heap to whole KB so we redraw at most 1 Hz, not 3 Hz
    uint32_t upSec = millis() / 1000UL;
    uint32_t heapKb = ESP.getFreeHeap() / 1024UL;
    char l1[56], l2[56], l3[56], l4[56];
    snprintf(l1, sizeof(l1), "Up %02lu:%02lu:%02lu · Cfg v%u",
             static_cast<unsigned long>(upSec / 3600),
             static_cast<unsigned long>((upSec % 3600) / 60),
             static_cast<unsigned long>(upSec % 60), cfg.version);
    snprintf(l2, sizeof(l2), "Free Heap %lu KB · Q %u",
             static_cast<unsigned long>(heapKb), static_cast<unsigned>(bufferedCount));
    snprintf(l3, sizeof(l3), "MQTT %lu ok / %lu err",
             static_cast<unsigned long>(net.mqttSent), static_cast<unsigned long>(net.mqttFailed));
    snprintf(l4, sizeof(l4), "HTTP %lu ok / %lu err",
             static_cast<unsigned long>(net.httpSent), static_cast<unsigned long>(net.httpFailed));

    char sig[256];
    snprintf(sig, sizeof(sig), "DIAG|%s|%s|%s|%s", l1, l2, l3, l4);
    if (!fullRedraw && strcmp(sig, s_lastPageSig) == 0) return;
    snprintf(s_lastPageSig, sizeof(s_lastPageSig), "%s", sig);

    pushBandLine(18, 70, 280, 24, ROBOTO_16, l1, COL_TEXT);
    pushBandLine(18, 98, 280, 24, ROBOTO_16, l2, COL_TEXT);
    pushBandLine(18, 126, 280, 24, ROBOTO_16, l3, COL_MUTED);
    pushBandLine(18, 154, 280, 24, ROBOTO_16, l4, COL_MUTED);
    return;
  }

  if (fullRedraw) {
    invalidatePageCache();
    drawCardFrame(8, 28, 304, 176, true, 4);
    drawStepPill(18, 38, "SYSTEM SUMMARY");
    drawSolidButton(18, 164, 138, 32, "Sync Rides", true);
    drawSolidButton(164, 164, 138, 32, "Diagnostics >", false);
  }

  const char* devId = net.deviceId[0] ? net.deviceId : DEVICE_ID;
  char head[64], line1[56], line2[56];
  snprintf(head, sizeof(head), "%s · FW v%s", devId, FW_VERSION);
  snprintf(line1, sizeof(line1), "Link: %s",
           net.mqttConnected ? "Cloud MQTT Connected"
                             : (net.wifiConnected ? net.ip : "Offline (buffering)"));
  snprintf(line2, sizeof(line2), "Storage: %s · %u queued",
           strcmp(sdlogStorageName(), "sd") == 0 ? "microSD" : "Flash",
           static_cast<unsigned>(sdlogPendingCount()));

  char sig[192];
  snprintf(sig, sizeof(sig), "SYS|%s|%s|%s", head, line1, line2);
  if (!fullRedraw && strcmp(sig, s_lastPageSig) == 0) return;
  snprintf(s_lastPageSig, sizeof(s_lastPageSig), "%s", sig);

  pushBandLine(18, 70, 280, 28, ROBOTO_20_BOLD, head, COL_TEXT);
  pushBandLine(18, 102, 280, 24, ROBOTO_16, line1, COL_MUTED);
  pushBandLine(18, 128, 280, 24, ROBOTO_16, line2, COL_MUTED);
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
  s_statusSpr.loadFont(ROBOTO_13);

  s_toastSpr.setColorDepth(16);
  s_toastSpr.createSprite(TOAST_W, TOAST_H);
  s_toastSpr.loadFont(ROBOTO_16);

  s_bandSpr.setColorDepth(16);
  s_bandSpr.createSprite(BAND_MAX_W, BAND_MAX_H);
}

void uiShowSplash() {
  s_splashStepCount = 0;
  s_tft.fillScreen(COL_BG);
  s_tft.fillRect(0, 0, SCREEN_W, 44, COL_BLUE);

  setTftRoboto(ROBOTO_20_BOLD);
  s_tft.setTextDatum(ML_DATUM);
  s_tft.setTextColor(COL_WHITE, COL_BLUE, true);
  s_tft.drawString("WSB Merito Telemetry", 16, 22);

  drawCardFrame(12, 58, 296, 150, true, 4);
  drawStepPill(24, 70, "STARTING HARDWARE");
}

void uiSplashStep(bool ok, const char* text) {
  ++s_splashStepCount;
  char stepLbl[28];
  snprintf(stepLbl, sizeof(stepLbl), "Step %d", s_splashStepCount);
  pushBandLine(24, 98, 268, 24, ROBOTO_16, stepLbl, ok ? COL_BLUE : COL_MUTED);
  pushBandLine(24, 124, 268, 28, ROBOTO_20_BOLD, text, COL_TEXT);

  int barW = min(272, s_splashStepCount * 38);
  s_tft.drawRoundRect(24, 166, 272, 12, 3, COL_BORDER);
  s_tft.fillRect(26, 168, max(4, barW - 4), 8, COL_BLUE);
}

void uiBeginLive(UiPage initialPage) {
  if (initialPage == PAGE_QR && !settingsHasWifiCredentials()) {
    s_linkStep = 2;
  }
  s_lastStatusSig[0] = '\0';
  invalidatePageCache();
  s_page.store(static_cast<uint8_t>(initialPage));
  s_needFullPageRedraw.store(true);
  s_lastUiUpdateMs = 0;
}

void uiSetPage(UiPage page) {
  uint8_t p = static_cast<uint8_t>(page) % PAGE_COUNT;
  s_page.store(p);
  invalidatePageCache();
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

  if (mappedY >= 208) {
    int tab = constrain(mappedX / 80, 0, PAGE_COUNT - 1);
    if (tab != static_cast<int>(s_page.load())) {
      s_page.store(static_cast<uint8_t>(tab));
      invalidatePageCache();
      s_needFullPageRedraw.store(true);
      s_lastUiUpdateMs = 0;
      netRequestStatusPublish();
    }
    return;
  }

  UiPage cur = uiGetPage();

  if (cur == PAGE_ENV) {
    if (s_envGridMode) {
      s_envGridMode = false;
    } else if (mappedY >= 158 && mappedY <= 202) {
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
    invalidatePageCache();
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
        invalidatePageCache();
        s_needFullPageRedraw.store(true);
        s_lastUiUpdateMs = 0;
      }
      return;
    }
    if (s_gpsShowCoords) {
      if (mappedX >= 230 && mappedY <= 66) {
        s_gpsShowCoords = false;
        invalidatePageCache();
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
      invalidatePageCache();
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
      invalidatePageCache();
      s_needFullPageRedraw.store(true);
      s_lastUiUpdateMs = 0;
      return;
    }
    if (mappedX >= 232 && mappedY >= 28 && mappedY <= 64) {
      if (s_linkStep == 2 && portalIsActive() && settingsHasWifiCredentials()) {
        portalStop();
      }
      s_linkStep = 0;
      s_lastQrPayload[0] = '\0';
      invalidatePageCache();
      s_needFullPageRedraw.store(true);
      s_lastUiUpdateMs = 0;
      return;
    }
    if (s_linkStep == 3 && mappedY >= 156 && mappedY <= 202) {
      bleToggle();
      invalidatePageCache();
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
      invalidatePageCache();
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
        invalidatePageCache();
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
      invalidatePageCache();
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
    s_lastStatusSig[0] = '\0';
    invalidatePageCache();
    s_needFullPageRedraw.store(true);
  }
  if (s_pendingInvertChange.exchange(false)) {
    s_tft.invertDisplay(s_displayInverted.load());
    s_lastStatusSig[0] = '\0';
    invalidatePageCache();
    s_needFullPageRedraw.store(true);
  }

  uint32_t now = millis();
  char toastMsg[64] = "";
  bool toastActive = false;
  static char s_lastDrawnToast[64] = "";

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
  if (toastExpired) {
    s_toastWasVisible = false;
    s_lastDrawnToast[0] = '\0';
    invalidatePageCache();
  }

  bool urgent = s_needFullPageRedraw.load() || forceRedraw || toastExpired;
  if (!urgent && (now - s_lastUiUpdateMs) < UI_REFRESH_MS) return;
  s_lastUiUpdateMs = now;

  bool full = s_needFullPageRedraw.exchange(false) || forceRedraw || toastExpired;
  UiPage activePage = uiGetPage();
  if (full) {
    s_tft.fillRect(0, TOP_BAR_H, SCREEN_W, CONTENT_H, COL_BG);
    drawBottomNav(activePage);
  }

  drawStatusBar(gps, net, bufferedCount, full);

  OtaStatus ota = otaGetStatus();
  if (ota.active) {
    drawOtaOverlay(ota, full || !s_otaOverlayWasActive);
    s_otaOverlayWasActive = true;
    return;
  }
  if (s_otaOverlayWasActive) {
    s_otaOverlayWasActive = false;
    invalidatePageCache();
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
    invalidatePageCache();
    s_needFullPageRedraw.store(true);
    return;
  }

  if (cfg.gps_consent == GPS_CONSENT_PENDING) {
    if (full || !s_consentDrawn || s_lastConsentStepDrawn != s_consentStep) {
      drawConsentWizard();
    }
    if (toastActive && (!s_toastWasVisible || strcmp(toastMsg, s_lastDrawnToast) != 0)) {
      snprintf(s_lastDrawnToast, sizeof(s_lastDrawnToast), "%s", toastMsg);
      drawToastBanner(toastMsg);
      s_toastWasVisible = true;
    }
    return;
  }
  s_consentDrawn = false;

  // Do not redraw underlying card lines while toast banner overlaps y=28..54 unless full redraw
  if (!toastActive || full) {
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
  }

  if (toastActive && (full || !s_toastWasVisible || strcmp(toastMsg, s_lastDrawnToast) != 0)) {
    snprintf(s_lastDrawnToast, sizeof(s_lastDrawnToast), "%s", toastMsg);
    drawToastBanner(toastMsg);
    s_toastWasVisible = true;
  }
}
