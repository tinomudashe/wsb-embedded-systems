#ifdef UI_SIMULATOR_SDL

#include <SDL2/SDL.h>
#include <lvgl.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "ui_theme.h"
#include "ui_viewmodel.h"

namespace {

struct SimState {
  bool sensorDetected = true;
  bool utcSynced = true;
  bool gpsFix = true;
  bool cloudOnline = true;
  bool apActive = false;
  bool bleAdvertising = false;
  bool bleConnected = false;
  bool blePinModal = false;
  bool otaModal = false;
  uint8_t otaPct = 0;
  uint8_t gpsConsent = 1;
  bool gpsOffset = false;
  bool rideActive = false;
  uint32_t rideStartMs = 0;
  size_t pendingRides = 1;
};

SimState g_sim;

uint32_t simTickMs() {
  return SDL_GetTicks();
}

void simLogCb(lv_log_level_t /*level*/, const char* buf) {
  if (buf) std::fputs(buf, stderr);
}

bool simStartRide(void* /*ctx*/) {
  if (!g_sim.utcSynced) return false;
  g_sim.rideActive = true;
  g_sim.rideStartMs = SDL_GetTicks();
  return true;
}

void simCommitStopRide(void* /*ctx*/) {
  if (g_sim.rideActive) {
    g_sim.rideActive = false;
    g_sim.pendingRides += 1;
  }
}

void simSyncRides(void* /*ctx*/) {
  if (g_sim.cloudOnline) {
    g_sim.pendingRides = 0;
  }
}

void simToggleBle(void* /*ctx*/) {
  g_sim.bleAdvertising = !g_sim.bleAdvertising;
  if (!g_sim.bleAdvertising) g_sim.bleConnected = false;
}

void simToggleHotspot(void* /*ctx*/, bool wantActive) {
  g_sim.apActive = wantActive;
}

void simSetGpsConsent(void* /*ctx*/, uint8_t state, bool offsetEnabled) {
  g_sim.gpsConsent = state;
  g_sim.gpsOffset = offsetEnabled;
}

void populateSimViewModel(UiViewModel& vm, uint32_t nowMs) {
  vm.nowMs = nowMs;
  float phase = static_cast<float>(nowMs % 20000UL) / 20000.0f * 6.2831853f;

  vm.sensorDetected = g_sim.sensorDetected;
  std::snprintf(vm.sensorName, sizeof(vm.sensorName), "%s", g_sim.sensorDetected ? "BME680+ENS160" : "None");
  vm.tempValid = g_sim.sensorDetected;
  vm.tempC = 22.4f + 0.6f * std::sin(phase);
  vm.humValid = g_sim.sensorDetected;
  vm.humidity = 46.0f + 2.0f * std::cos(phase);
  vm.presValid = g_sim.sensorDetected;
  vm.pressureHpa = 1013.4f;
  vm.baroAltValid = g_sim.sensorDetected;
  vm.baroAltM = 86.0f;
  vm.aqiValid = g_sim.sensorDetected;
  vm.aqi = 36;

  vm.gpsConsent = g_sim.gpsConsent;
  vm.gpsOffsetEnabled = g_sim.gpsOffset;
  vm.gpsFix = g_sim.gpsFix;
  vm.gpsHasData = true;
  vm.gpsSats = g_sim.gpsFix ? 9 : 2;
  vm.latLonValid = g_sim.gpsFix;
  vm.lat = 52.4064 + (g_sim.gpsOffset ? 0.0038 : 0.0);
  vm.lon = 16.9252 + (g_sim.gpsOffset ? 0.0045 : 0.0);
  vm.altValid = g_sim.gpsFix;
  vm.altM = 88.0f;
  vm.speedValid = g_sim.gpsFix;
  vm.speedKmh = g_sim.rideActive ? 18.4f : 0.0f;
  vm.hdopValid = g_sim.gpsFix;
  vm.hdop = 0.9f;

  vm.utcValid = g_sim.utcSynced;
  if (g_sim.utcSynced) {
    std::time_t nowSec = std::time(nullptr);
    struct tm tmUtc{};
    gmtime_r(&nowSec, &tmUtc);
    std::snprintf(vm.utcHhMm, sizeof(vm.utcHhMm), "%02d:%02d", tmUtc.tm_hour, tmUtc.tm_min);
  } else {
    std::snprintf(vm.utcHhMm, sizeof(vm.utcHhMm), "--:--");
  }

  vm.rideActive = g_sim.rideActive;
  vm.rideElapsedSec = g_sim.rideActive ? ((nowMs - g_sim.rideStartMs) / 1000UL) : 0;
  vm.rideRows = vm.rideElapsedSec / 2;
  std::snprintf(vm.storageName, sizeof(vm.storageName), "microSD");
  vm.pendingRides = g_sim.pendingRides;
  vm.bufferedSamples = g_sim.cloudOnline ? 0 : 14;

  vm.wifiConnected = g_sim.cloudOnline;
  vm.mqttConnected = g_sim.cloudOnline;
  vm.httpHealthy = g_sim.cloudOnline;
  vm.apActive = g_sim.apActive;
  vm.hasWifiCreds = true;
  vm.bleAdvertising = g_sim.bleAdvertising;
  vm.bleConnected = g_sim.bleConnected;
  vm.blePasskeyVisible = g_sim.blePinModal;
  vm.blePasskey = 482915;

  vm.otaActive = g_sim.otaModal;
  vm.otaPct = g_sim.otaPct;
  std::snprintf(vm.otaVersion, sizeof(vm.otaVersion), "1.4.0");
  std::snprintf(vm.otaStage, sizeof(vm.otaStage), "Verifying SHA-256...");

  std::snprintf(vm.deviceId, sizeof(vm.deviceId), "cyd-01");
  std::snprintf(vm.fwVersion, sizeof(vm.fwVersion), "1.4.0-sim");
  std::snprintf(vm.ip, sizeof(vm.ip), "192.168.1.42");
  std::snprintf(vm.claimCode, sizeof(vm.claimCode), "19E5C5");
  std::snprintf(vm.pairUrl, sizeof(vm.pairUrl), "https://wsbtelemetry.pl/?device=cyd-01&code=19E5C5");

  vm.uptimeSec = nowMs / 1000UL;
  vm.freeHeapKb = 218;
  vm.cfgVersion = 9;
  vm.mqttSent = 142 + (nowMs / 5000UL);
  vm.mqttFailed = g_sim.cloudOnline ? 0 : 3;
  vm.httpSent = 12;
  vm.httpFailed = 0;
}

void pollSimHotkeys(uint32_t nowMs) {
  static uint8_t prevKeys[SDL_NUM_SCANCODES] = {0};
  int numKeys = 0;
  const uint8_t* keys = SDL_GetKeyboardState(&numKeys);
  if (!keys) return;

  auto tapped = [&](SDL_Scancode sc) -> bool {
    if (sc >= numKeys) return false;
    bool edge = (keys[sc] != 0 && prevKeys[sc] == 0);
    prevKeys[sc] = keys[sc];
    return edge;
  };

  if (tapped(SDL_SCANCODE_1)) uiScreensSetTab(UI_TAB_CLIMATE);
  if (tapped(SDL_SCANCODE_2)) uiScreensSetTab(UI_TAB_RIDE);
  if (tapped(SDL_SCANCODE_3)) uiScreensSetTab(UI_TAB_CONNECT);
  if (tapped(SDL_SCANCODE_4)) uiScreensSetTab(UI_TAB_SYSTEM);
  if (tapped(SDL_SCANCODE_F)) {
    g_sim.gpsFix = !g_sim.gpsFix;
    uiScreensShowToast(g_sim.gpsFix ? LV_SYMBOL_GPS " Sim: GPS fix ON" : LV_SYMBOL_WARNING " Sim: GPS lost", nowMs, 1800);
  }
  if (tapped(SDL_SCANCODE_T)) {
    g_sim.utcSynced = !g_sim.utcSynced;
    uiScreensShowToast(g_sim.utcSynced ? LV_SYMBOL_OK " Sim: Clock synced" : LV_SYMBOL_WARNING " Sim: Clock unsynced", nowMs, 1800);
  }
  if (tapped(SDL_SCANCODE_S)) {
    g_sim.sensorDetected = !g_sim.sensorDetected;
  }
  if (tapped(SDL_SCANCODE_W)) {
    g_sim.cloudOnline = !g_sim.cloudOnline;
    uiScreensShowToast(g_sim.cloudOnline ? LV_SYMBOL_WIFI " Sim: Cloud online" : LV_SYMBOL_WARNING " Sim: Cloud offline", nowMs, 1800);
  }
  if (tapped(SDL_SCANCODE_P)) {
    g_sim.blePinModal = !g_sim.blePinModal;
  }
  if (tapped(SDL_SCANCODE_O)) {
    g_sim.otaModal = !g_sim.otaModal;
    g_sim.otaPct = 0;
  }
}

}  // namespace

int main(int argc, char** argv) {
  bool headlessSmoke = false;
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--headless-smoke") == 0) {
      headlessSmoke = true;
      setenv("SDL_VIDEODRIVER", "dummy", 1);
    }
  }

  lv_init();
  lv_tick_set_cb(simTickMs);
  lv_log_register_print_cb(simLogCb);

  lv_display_t* disp = lv_sdl_window_create(UI_SCREEN_W, UI_SCREEN_H);
  lv_sdl_window_set_title(disp, "WSB Merito CYD Simulator (320x240 LVGL 9)  [Keys: 1-4 Tabs, F Fix, T Time, S Sensor, W WiFi, P PIN, O OTA]");
  if (!headlessSmoke) {
    lv_sdl_window_set_zoom(disp, 2.0f);
  }
  lv_sdl_mouse_create();
  lv_sdl_mousewheel_create();

  UiActions actions{};
  actions.startRide = simStartRide;
  actions.commitStopRide = simCommitStopRide;
  actions.syncRides = simSyncRides;
  actions.toggleBle = simToggleBle;
  actions.toggleHotspot = simToggleHotspot;
  actions.setGpsConsent = simSetGpsConsent;

  uiScreensInit(actions);
  uiScreensShowSplash("1.4.0-sim", "cyd-01");
  uiScreensSplashStep(true, "SDL2 320x240 @ 2x Zoom");
  uiScreensSplashStep(true, "LVGL 9 + Inter + IBM Plex Mono");
  lv_timer_handler();

  uiScreensBeginLive(UI_TAB_CLIMATE);

  if (headlessSmoke) {
    for (uint8_t tab = 0; tab < UI_TAB_COUNT; ++tab) {
      uiScreensSetTab(tab);
      UiViewModel vm{};
      populateSimViewModel(vm, 4000 + tab * 250);
      uiScreensBind(vm);
      lv_timer_handler();
    }
    std::puts("[SIM] Headless smoke check passed across all 4 LVGL tabs.");
    return 0;
  }

  uint32_t lastBindMs = 0;
  for (;;) {
    uint32_t now = SDL_GetTicks();
    pollSimHotkeys(now);

    if (g_sim.otaModal && (now - lastBindMs) >= 120) {
      g_sim.otaPct = static_cast<uint8_t>((g_sim.otaPct + 2) % 101);
    }

    if (lastBindMs == 0 || (now - lastBindMs) >= 100) {
      lastBindMs = now;
      UiViewModel vm{};
      populateSimViewModel(vm, now);
      uiScreensBind(vm);
    }

    lv_timer_handler();
    SDL_Delay(5);
  }
}

#endif  // UI_SIMULATOR_SDL
