#include "ble.h"

#include <ArduinoJson.h>
#include <NimBLEDevice.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include "config.h"
#include "net.h"
#include "ota.h"
#include "portal.h"
#include "sdlog.h"
#include "settings.h"
#include "ui.h"

namespace {

SemaphoreHandle_t s_bleMutex = nullptr;
BleStatus s_status;
uint32_t s_advStartedMs = 0;
uint32_t s_rebootAtMs = 0;
size_t s_lastNotifiedOtaBytes = 0;

NimBLEServer* s_server = nullptr;
NimBLECharacteristic* s_telemetryChar = nullptr;
NimBLECharacteristic* s_commandChar = nullptr;
NimBLECharacteristic* s_configChar = nullptr;
NimBLECharacteristic* s_otaChar = nullptr;
NimBLECharacteristic* s_ridesChar = nullptr;

void buildConfigJson(String& out) {
  DeviceConfig cfg = settingsGet();
  DeviceCredentials cred = settingsGetCredentials();
  NetStatus net = netGetStatus();

  JsonDocument doc;
  doc["device_id"] = cred.device_id;
  doc["fw"] = FW_VERSION;
  doc["wifi_ssid"] = cred.wifi_ssid;
  doc["wifi_connected"] = net.wifiConnected;
  doc["ip"] = net.ip;
  doc["version"] = cfg.version;
  doc["telemetry_interval_s"] = cfg.telemetry_interval_s;
  doc["temp_offset_c"] = cfg.temp_offset_c;
  doc["humidity_offset"] = cfg.humidity_offset;
  doc["pressure_offset_hpa"] = cfg.pressure_offset_hpa;
  doc["sea_level_hpa"] = cfg.sea_level_hpa;
  doc["gas_baseline_kohm"] = cfg.gas_baseline_kohm;
  doc["display_brightness"] = cfg.display_brightness;
  doc["auto_brightness"] = cfg.auto_brightness;
  doc["screen_dim_s"] = cfg.screen_dim_s;
  doc["screen_off_s"] = cfg.screen_off_s;
  doc["gps_baud"] = cfg.gps_baud;
  doc["gps_consent"] = (cfg.gps_consent == GPS_CONSENT_ACCEPTED)
                           ? "accepted"
                           : (cfg.gps_consent == GPS_CONSENT_DECLINED ? "declined" : "pending");
  doc["gps_offset_enabled"] = cfg.gps_offset_enabled;
  doc["gps_offset_north_m"] = cfg.gps_offset_north_m;
  doc["gps_offset_east_m"] = cfg.gps_offset_east_m;
  serializeJson(doc, out);
}

void notifyOtaJson(const char* ev, const char* msg = nullptr, size_t written = 0) {
  if (!s_otaChar) return;
  JsonDocument doc;
  doc["ev"] = ev;
  if (msg && msg[0]) doc["msg"] = msg;
  if (written > 0) doc["written"] = written;
  String out;
  serializeJson(doc, out);
  s_otaChar->setValue(reinterpret_cast<const uint8_t*>(out.c_str()), out.length());
  s_otaChar->notify();
}

class ServerCallbacks : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer* pServer, ble_gap_conn_desc* desc) override {
    (void)pServer;
    if (desc) {
      NimBLEDevice::getServer()->updateConnParams(desc->conn_handle, 12, 24, 0, 200);
    }
    if (s_bleMutex) {
      xSemaphoreTake(s_bleMutex, portMAX_DELAY);
      s_status.connected = true;
      s_status.advertising = false;
      xSemaphoreGive(s_bleMutex);
    }
    uiShowToast("Bluetooth connected", 2500);
    netLogEvent("INFO", "ble_connect", "Client connected over BLE");
    netRequestStatusPublish();
  }

  void onDisconnect(NimBLEServer* pServer) override {
    (void)pServer;
    otaBleAbort("BLE disconnected");
    bool restartAdv = false;
    if (s_bleMutex) {
      xSemaphoreTake(s_bleMutex, portMAX_DELAY);
      s_status.connected = false;
      s_status.passkeyVisible = false;
      if (s_advStartedMs != 0 && (millis() - s_advStartedMs) < BLE_ADV_IDLE_TIMEOUT_MS) {
        s_status.advertising = true;
        restartAdv = true;
      }
      xSemaphoreGive(s_bleMutex);
    }
    if (restartAdv) {
      NimBLEDevice::startAdvertising();
    }
    uiShowToast("Bluetooth disconnected", 2000);
    netLogEvent("INFO", "ble_disconnect", "BLE client disconnected");
    netRequestStatusPublish();
  }

  uint32_t onPassKeyRequest() override {
    uint32_t pin = 100000UL + (esp_random() % 900000UL);
    NimBLEDevice::setSecurityPasskey(pin);
    if (s_bleMutex) {
      xSemaphoreTake(s_bleMutex, portMAX_DELAY);
      s_status.passkey = pin;
      s_status.passkeyVisible = true;
      xSemaphoreGive(s_bleMutex);
    }
    Serial.printf("[BLE] Passkey requested -> %06lu\n", static_cast<unsigned long>(pin));
    return pin;
  }

  void onAuthenticationComplete(ble_gap_conn_desc* desc) override {
    if (s_bleMutex) {
      xSemaphoreTake(s_bleMutex, portMAX_DELAY);
      s_status.passkeyVisible = false;
      xSemaphoreGive(s_bleMutex);
    }
    if (desc && !desc->sec_state.encrypted) {
      uiShowToast("BLE pairing rejected", 3000);
      NimBLEDevice::getServer()->disconnect(desc->conn_handle);
      return;
    }
    uiShowToast("BLE paired securely", 2500);
  }
};

class CommandCallbacks : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* pCharacteristic) override {
    std::string val = pCharacteristic->getValue();
    if (val.empty()) return;
    if (s_bleMutex) {
      xSemaphoreTake(s_bleMutex, portMAX_DELAY);
      ++s_status.rxCount;
      xSemaphoreGive(s_bleMutex);
    }
    netExecuteCommandJson(val.data(), val.size());
  }
};

class ConfigCallbacks : public NimBLECharacteristicCallbacks {
  void onRead(NimBLECharacteristic* pCharacteristic) override {
    String out;
    buildConfigJson(out);
    pCharacteristic->setValue(reinterpret_cast<const uint8_t*>(out.c_str()), out.length());
  }

  void onWrite(NimBLECharacteristic* pCharacteristic) override {
    std::string val = pCharacteristic->getValue();
    if (val.empty()) return;
    if (s_bleMutex) {
      xSemaphoreTake(s_bleMutex, portMAX_DELAY);
      ++s_status.rxCount;
      xSemaphoreGive(s_bleMutex);
    }

    JsonDocument doc;
    if (deserializeJson(doc, val.data(), val.size()) || !doc.is<JsonObject>()) {
      return;
    }

    // Handle optional Wi-Fi provisioning over BLE
    if (doc["wifi_ssid"].is<const char*>()) {
      String ssid = doc["wifi_ssid"].as<String>();
      String pass = doc["wifi_pass"] | String("");
      String devId = doc["device_id"] | String("");
      ssid.trim();
      if (ssid.length() > 0) {
        settingsSaveCredentials(ssid, pass, devId);
        if (portalIsActive()) {
          portalStop();
        }
        netNotifyWifiCredentialsChanged();
        uiShowToast("Wi-Fi saved via BLE!", 2500);
        netLogEvent("INFO", "ble_wifi", "Updated Wi-Fi credentials over Bluetooth");
      }
    }

    bool baudChanged = false;
    if (settingsApplyJson(val.data(), val.size(), &baudChanged)) {
      if (baudChanged) {
        netNotifyGpsBaudChanged(settingsGet().gps_baud);
      }
      if (doc["gps_consent"].is<const char*>() || !doc["gps_offset_enabled"].isNull()) {
        netRequestGpsConsentSync();
      }
      netRequestStatusPublish();
      uiShowToast("Settings saved via BLE", 2000);
    }
  }
};

class OtaCallbacks : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* pCharacteristic) override {
    std::string val = pCharacteristic->getValue();
    if (val.empty()) return;
    const uint8_t* raw = reinterpret_cast<const uint8_t*>(val.data());
    size_t len = val.size();

    // Binary data frame: [0x01][firmware chunk...]
    if (raw[0] == 0x01 && len > 1) {
      size_t written = 0;
      char err[48] = "";
      if (!otaBleWriteChunk(raw + 1, len - 1, &written, err, sizeof(err))) {
        notifyOtaJson("error", err);
        return;
      }
      if (written - s_lastNotifiedOtaBytes >= 16384) {
        s_lastNotifiedOtaBytes = written;
        notifyOtaJson("progress", nullptr, written);
      }
      return;
    }

    // JSON control frame
    JsonDocument doc;
    if (deserializeJson(doc, val.data(), val.size()) || !doc.is<JsonObject>()) {
      notifyOtaJson("error", "invalid control JSON");
      return;
    }
    const char* op = doc["op"] | "";
    char err[48] = "";
    if (strcmp(op, "begin") == 0) {
      size_t total = doc["size"] | 0U;
      const char* ver = doc["version"] | "ble";
      const char* sha = doc["sha256"] | "";
      s_lastNotifiedOtaBytes = 0;
      if (otaBleBegin(total, ver, sha, err, sizeof(err))) {
        notifyOtaJson("ready");
      } else {
        notifyOtaJson("error", err);
      }
    } else if (strcmp(op, "end") == 0) {
      if (otaBleFinish(err, sizeof(err))) {
        notifyOtaJson("done");
        s_rebootAtMs = millis() + 900UL;
      } else {
        notifyOtaJson("error", err);
      }
    } else if (strcmp(op, "abort") == 0) {
      otaBleAbort("aborted by browser");
      notifyOtaJson("aborted");
    }
  }
};

class RidesCallbacks : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* pCharacteristic) override {
    if (!s_ridesChar) return;
    std::string val = pCharacteristic->getValue();
    if (val.empty()) return;

    JsonDocument doc;
    if (deserializeJson(doc, val.data(), val.size()) || !doc.is<JsonObject>()) {
      const char* errJson = "{\"ev\":\"error\",\"msg\":\"invalid JSON\"}";
      s_ridesChar->setValue(reinterpret_cast<const uint8_t*>(errJson), strlen(errJson));
      s_ridesChar->notify();
      return;
    }

    const char* op = doc["op"] | "";
    if (strcmp(op, "list") == 0) {
      String out;
      if (sdlogBleListPending(out)) {
        s_ridesChar->setValue(reinterpret_cast<const uint8_t*>(out.c_str()), out.length());
      } else {
        const char* busyJson = "{\"ev\":\"error\",\"msg\":\"storage busy\"}";
        s_ridesChar->setValue(reinterpret_cast<const uint8_t*>(busyJson), strlen(busyJson));
      }
      s_ridesChar->notify();
    } else if (strcmp(op, "read") == 0) {
      const char* name = doc["name"] | "";
      size_t offset = doc["offset"] | 0U;
      uint8_t pkt[224];
      pkt[0] = 0x02;
      int n = sdlogBleReadChunk(name, offset, pkt + 1, sizeof(pkt) - 1);
      if (n > 0) {
        s_ridesChar->setValue(pkt, static_cast<size_t>(n + 1));
        s_ridesChar->notify();
      } else if (n == 0) {
        JsonDocument eofDoc;
        eofDoc["ev"] = "eof";
        eofDoc["name"] = name;
        String out;
        serializeJson(eofDoc, out);
        s_ridesChar->setValue(reinterpret_cast<const uint8_t*>(out.c_str()), out.length());
        s_ridesChar->notify();
      } else {
        const char* errJson = "{\"ev\":\"error\",\"msg\":\"read failed\"}";
        s_ridesChar->setValue(reinterpret_cast<const uint8_t*>(errJson), strlen(errJson));
        s_ridesChar->notify();
      }
    } else if (strcmp(op, "delete") == 0) {
      const char* name = doc["name"] | "";
      bool ok = sdlogBleDeleteRide(name);
      JsonDocument delDoc;
      delDoc["ev"] = ok ? "deleted" : "error";
      delDoc["name"] = name;
      if (!ok) delDoc["msg"] = "delete failed";
      String out;
      serializeJson(delDoc, out);
      s_ridesChar->setValue(reinterpret_cast<const uint8_t*>(out.c_str()), out.length());
      s_ridesChar->notify();
    }
  }
};

ServerCallbacks s_serverCb;
CommandCallbacks s_cmdCb;
ConfigCallbacks s_cfgCb;
OtaCallbacks s_otaCb;
RidesCallbacks s_ridesCb;

void ensureBleInitialized() {
  if (s_server != nullptr) return;

  char devId[36] = "";
  settingsGetDeviceId(devId, sizeof(devId));
  char bleName[29];
  snprintf(bleName, sizeof(bleName), "WSB-CYD-%.18s", devId[0] ? devId : "node");

  NimBLEDevice::init(bleName);
  NimBLEDevice::setMTU(512);
  NimBLEDevice::setPower(ESP_PWR_LVL_P6);

  uint32_t initialPin = 100000UL + (esp_random() % 900000UL);
  NimBLEDevice::setSecurityPasskey(initialPin);
  NimBLEDevice::setSecurityAuth(true, true, true);
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_DISPLAY_ONLY);

  s_server = NimBLEDevice::createServer();
  s_server->setCallbacks(&s_serverCb);

  NimBLEService* svc = s_server->createService(BLE_SERVICE_UUID);

  s_telemetryChar = svc->createCharacteristic(
      BLE_CHAR_TELEMETRY_UUID,
      NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);

  s_commandChar = svc->createCharacteristic(
      BLE_CHAR_COMMAND_UUID,
      NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR | NIMBLE_PROPERTY::WRITE_ENC);
  s_commandChar->setCallbacks(&s_cmdCb);

  s_configChar = svc->createCharacteristic(
      BLE_CHAR_CONFIG_UUID,
      NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::READ_ENC |
          NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC);
  s_configChar->setCallbacks(&s_cfgCb);

  s_otaChar = svc->createCharacteristic(
      BLE_CHAR_OTA_UUID,
      NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR |
          NIMBLE_PROPERTY::WRITE_ENC | NIMBLE_PROPERTY::NOTIFY);
  s_otaChar->setCallbacks(&s_otaCb);

  s_ridesChar = svc->createCharacteristic(
      BLE_CHAR_RIDES_UUID,
      NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC | NIMBLE_PROPERTY::NOTIFY);
  s_ridesChar->setCallbacks(&s_ridesCb);

  svc->start();

  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  adv->addServiceUUID(BLE_SERVICE_UUID);
  adv->setScanResponse(true);

  if (s_bleMutex) {
    xSemaphoreTake(s_bleMutex, portMAX_DELAY);
    s_status.initialized = true;
    xSemaphoreGive(s_bleMutex);
  }
  Serial.printf("[BLE] Initialized NimBLE GATT server '%s'\n", bleName);
}

}  // namespace

void bleInit() {
  if (!s_bleMutex) {
    s_bleMutex = xSemaphoreCreateMutex();
  }
}

void bleStartAdvertising() {
  ensureBleInitialized();
  s_advStartedMs = millis();
  if (!s_server->getConnectedCount()) {
    NimBLEDevice::startAdvertising();
    if (s_bleMutex) {
      xSemaphoreTake(s_bleMutex, portMAX_DELAY);
      s_status.advertising = true;
      xSemaphoreGive(s_bleMutex);
    }
    uiShowToast("BLE pairing active (5m)", 2500);
    netLogEvent("INFO", "ble_adv", "Started BLE advertising for 5 minutes");
  }
  netRequestStatusPublish();
}

void bleStop() {
  if (s_server == nullptr) return;
  s_advStartedMs = 0;
  NimBLEDevice::stopAdvertising();
  if (s_server->getConnectedCount() > 0) {
    auto peers = s_server->getPeerDevices();
    for (uint16_t connHandle : peers) {
      s_server->disconnect(connHandle);
    }
  }
  if (s_bleMutex) {
    xSemaphoreTake(s_bleMutex, portMAX_DELAY);
    s_status.advertising = false;
    s_status.connected = false;
    s_status.passkeyVisible = false;
    xSemaphoreGive(s_bleMutex);
  }
  uiShowToast("BLE turned off", 2000);
  netLogEvent("INFO", "ble_stop", "Stopped BLE advertising and connections");
  netRequestStatusPublish();
}

void bleToggle() {
  BleStatus st = bleGetStatus();
  if (st.advertising || st.connected) {
    bleStop();
  } else {
    bleStartAdvertising();
  }
}

void bleUpdate() {
  if (s_rebootAtMs != 0 && static_cast<int32_t>(millis() - s_rebootAtMs) >= 0) {
    s_rebootAtMs = 0;
    ESP.restart();
  }

  BleStatus st = bleGetStatus();
  if (st.advertising && !st.connected && s_advStartedMs != 0 &&
      (millis() - s_advStartedMs) >= BLE_ADV_IDLE_TIMEOUT_MS) {
    s_advStartedMs = 0;
    NimBLEDevice::stopAdvertising();
    if (s_bleMutex) {
      xSemaphoreTake(s_bleMutex, portMAX_DELAY);
      s_status.advertising = false;
      xSemaphoreGive(s_bleMutex);
    }
    uiShowToast("BLE idle timeout -> off", 2000);
    netRequestStatusPublish();
  }
}

BleStatus bleGetStatus() {
  if (!s_bleMutex) return s_status;
  xSemaphoreTake(s_bleMutex, portMAX_DELAY);
  BleStatus copy = s_status;
  xSemaphoreGive(s_bleMutex);
  return copy;
}

void bleNotifyTelemetry(const TelemetrySample& sample) {
  if (!s_telemetryChar) return;
  BleStatus st = bleGetStatus();
  if (!st.initialized) return;

  char jsonBuf[768];
  size_t len = telemetrySerializeSingle(sample, jsonBuf, sizeof(jsonBuf));
  if (len == 0) return;

  s_telemetryChar->setValue(reinterpret_cast<const uint8_t*>(jsonBuf), len);
  if (st.connected) {
    s_telemetryChar->notify();
    if (s_bleMutex) {
      xSemaphoreTake(s_bleMutex, portMAX_DELAY);
      ++s_status.txCount;
      xSemaphoreGive(s_bleMutex);
    }
  }
}
