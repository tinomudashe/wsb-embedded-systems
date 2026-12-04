#pragma once

#include <stddef.h>
#include <stdint.h>

enum UiTabId : uint8_t {
  UI_TAB_CLIMATE = 0,
  UI_TAB_RIDE    = 1,
  UI_TAB_CONNECT = 2,
  UI_TAB_SYSTEM  = 3,
  UI_TAB_COUNT   = 4,
};

// Pure C++ ViewModel decoupling LVGL screens from ESP32 / SDL2 hardware
struct UiViewModel {
  uint32_t nowMs = 0;

  // Environmental sensors
  bool sensorDetected = false;
  char sensorName[24] = "Waiting";
  bool tempValid = false;
  float tempC = 0.0f;
  bool humValid = false;
  float humidity = 0.0f;
  bool presValid = false;
  float pressureHpa = 0.0f;
  bool baroAltValid = false;
  float baroAltM = 0.0f;
  bool aqiValid = false;
  int16_t aqi = 0;

  // GPS & Privacy (0=pending, 1=accepted, 2=declined)
  uint8_t gpsConsent = 0;
  bool gpsOffsetEnabled = false;
  bool gpsFix = false;
  bool gpsHasData = false;
  uint8_t gpsSats = 0;
  bool latLonValid = false;
  double lat = 0.0;
  double lon = 0.0;
  bool altValid = false;
  float altM = 0.0f;
  bool speedValid = false;
  float speedKmh = 0.0f;
  bool hdopValid = false;
  float hdop = 0.0f;
  bool utcValid = false;
  char utcHhMm[8] = "--:--";

  // Ride recorder & storage
  bool rideActive = false;
  uint32_t rideElapsedSec = 0;
  uint32_t rideRows = 0;
  char storageName[12] = "Flash";
  size_t pendingRides = 0;
  size_t bufferedSamples = 0;

  // Connectivity & BLE / SoftAP
  bool wifiConnected = false;
  bool mqttConnected = false;
  bool httpHealthy = false;
  bool apActive = false;
  bool hasWifiCreds = true;
  bool bleAdvertising = false;
  bool bleConnected = false;
  bool blePasskeyVisible = false;
  uint32_t blePasskey = 0;

  // OTA firmware update modal
  bool otaActive = false;
  uint8_t otaPct = 0;
  char otaVersion[24] = "";
  char otaStage[32] = "";

  // Device & diagnostics metadata
  char deviceId[40] = "cyd-01";
  char fwVersion[16] = "1.4.0";
  char ip[24] = "";
  char claimCode[16] = "";
  char pairUrl[196] = "";
  char apSsid[24] = "WSB-CYD-Setup";
  char apPass[24] = "merito2026";
  uint32_t uptimeSec = 0;
  uint32_t freeHeapKb = 0;
  uint16_t cfgVersion = 1;
  uint32_t mqttSent = 0;
  uint32_t mqttFailed = 0;
  uint32_t httpSent = 0;
  uint32_t httpFailed = 0;
};

struct UiActions {
  void* ctx = nullptr;
  bool (*startRide)(void* ctx) = nullptr;
  void (*commitStopRide)(void* ctx) = nullptr;
  void (*syncRides)(void* ctx) = nullptr;
  void (*toggleBle)(void* ctx) = nullptr;
  void (*toggleHotspot)(void* ctx, bool wantActive) = nullptr;
  void (*setGpsConsent)(void* ctx, uint8_t consentState, bool offsetEnabled) = nullptr;
  void (*onTabChanged)(void* ctx, uint8_t newTab) = nullptr;
};

void uiScreensInit(const UiActions& actions);
void uiScreensShowSplash(const char* fwVersion, const char* deviceId);
void uiScreensSplashStep(bool ok, const char* text);
void uiScreensBeginLive(uint8_t initialTab = UI_TAB_CLIMATE);

void uiScreensSetTab(uint8_t tab);
uint8_t uiScreensGetTab();
void uiScreensRequestRefresh();

void uiScreensShowToast(const char* iconAndMsg, uint32_t nowMs, uint32_t durationMs = 3000);
void uiScreensBind(const UiViewModel& vm);
