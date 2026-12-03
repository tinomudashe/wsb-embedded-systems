#include "ota.h"

#include <HTTPClient.h>
#include <Update.h>
#include <WiFi.h>
#include <esp_ota_ops.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <mbedtls/sha256.h>
#include <strings.h>
#include "config.h"
#include "net.h"
#include "sdlog.h"
#include "ui.h"

namespace {

SemaphoreHandle_t s_otaMutex = nullptr;
OtaStatus s_status;
bool s_bootConfirmed = false;

bool s_httpPending = false;
char s_reqPath[128] = "";
char s_reqVersion[24] = "";
char s_reqSha256[68] = "";

// Active BLE OTA session state
bool s_bleSession = false;
size_t s_bleTotal = 0;
size_t s_bleWritten = 0;
char s_bleExpectedSha[68] = "";
char s_bleVersion[24] = "";
mbedtls_sha256_context s_bleShaCtx;

void setStatus(bool active, uint8_t pct, const char* ver, const char* stage, const char* err = "") {
  if (!s_otaMutex) return;
  xSemaphoreTake(s_otaMutex, portMAX_DELAY);
  s_status.active = active;
  s_status.pct = pct;
  if (ver) snprintf(s_status.version, sizeof(s_status.version), "%s", ver);
  if (stage) snprintf(s_status.stage, sizeof(s_status.stage), "%s", stage);
  if (err) snprintf(s_status.error, sizeof(s_status.error), "%s", err);
  xSemaphoreGive(s_otaMutex);
}

void formatHexLower(const uint8_t* digest, size_t len, char* out, size_t outCap) {
  if (outCap < len * 2 + 1) return;
  static const char kHex[] = "0123456789abcdef";
  for (size_t i = 0; i < len; ++i) {
    out[i * 2] = kHex[(digest[i] >> 4) & 0x0F];
    out[i * 2 + 1] = kHex[digest[i] & 0x0F];
  }
  out[len * 2] = '\0';
}

}  // namespace

void otaInit() {
  if (!s_otaMutex) {
    s_otaMutex = xSemaphoreCreateMutex();
  }
}

void otaConfirmBootIfPending() {
  if (s_bootConfirmed || millis() < 10000UL) return;
  s_bootConfirmed = true;
  esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
  if (err == ESP_OK) {
    Serial.println("[OTA] Boot verified, rollback cancelled");
  }
}

OtaStatus otaGetStatus() {
  if (!s_otaMutex) return s_status;
  xSemaphoreTake(s_otaMutex, portMAX_DELAY);
  OtaStatus copy = s_status;
  xSemaphoreGive(s_otaMutex);
  return copy;
}

void otaRequestHttpUpdate(const char* path, const char* version, const char* expectedSha256) {
  if (!s_otaMutex) otaInit();
  xSemaphoreTake(s_otaMutex, portMAX_DELAY);
  snprintf(s_reqPath, sizeof(s_reqPath), "%s", (path && path[0]) ? path : "");
  snprintf(s_reqVersion, sizeof(s_reqVersion), "%s", (version && version[0]) ? version : "latest");
  snprintf(s_reqSha256, sizeof(s_reqSha256), "%s", expectedSha256 ? expectedSha256 : "");
  s_httpPending = true;
  xSemaphoreGive(s_otaMutex);
}

bool otaPollHttpUpdate(const DeviceCredentials& cred) {
  if (!s_otaMutex) return false;
  char path[128] = "";
  char ver[24] = "";
  char expectedSha[68] = "";

  xSemaphoreTake(s_otaMutex, portMAX_DELAY);
  bool pending = s_httpPending;
  if (pending) {
    s_httpPending = false;
    snprintf(path, sizeof(path), "%s", s_reqPath);
    snprintf(ver, sizeof(ver), "%s", s_reqVersion);
    snprintf(expectedSha, sizeof(expectedSha), "%s", s_reqSha256);
  }
  xSemaphoreGive(s_otaMutex);

  if (!pending) return false;

  if (WiFi.status() != WL_CONNECTED) {
    uiShowToast("OTA failed: no Wi-Fi", 3500);
    netLogEvent("ERROR", "ota_error", "Wi-Fi not connected for HTTP OTA");
    return false;
  }

  if (sdlogIsActive()) {
    sdlogStop();
  }

  // If no explicit path was supplied, query /api/device/firmware/latest first.
  if (path[0] == '\0') {
    WiFiClient metaClient;
    HTTPClient metaHttp;
    char metaUrl[160];
    snprintf(metaUrl, sizeof(metaUrl), "http://%s:%d/api/device/firmware/latest", SERVER_HOST, HTTP_PORT);
    metaHttp.setTimeout(5000);
    if (metaHttp.begin(metaClient, metaUrl)) {
      metaHttp.addHeader("X-Device-Id", cred.device_id);
      metaHttp.addHeader("X-Device-Key", cred.device_key);
      int mcode = metaHttp.GET();
      String mbody = (mcode == 200) ? metaHttp.getString() : "";
      metaHttp.end();
      if (mcode == 200) {
        JsonDocument mdoc;
        if (!deserializeJson(mdoc, mbody) && (mdoc["available"] | false)) {
          snprintf(path, sizeof(path), "%s", mdoc["path"] | "");
          snprintf(ver, sizeof(ver), "%s", mdoc["version"] | ver);
          snprintf(expectedSha, sizeof(expectedSha), "%s", mdoc["sha256"] | expectedSha);
        }
      }
    }
  }

  if (path[0] == '\0') {
    uiShowToast("No OTA release found", 3500);
    netLogEvent("WARN", "ota_skip", "No firmware release available on server");
    return false;
  }

  setStatus(true, 0, ver, "Connecting to server...", "");
  char url[192];
  if (strncmp(path, "http://", 7) == 0 || strncmp(path, "https://", 8) == 0) {
    snprintf(url, sizeof(url), "%s", path);
  } else {
    snprintf(url, sizeof(url), "http://%s:%d%s", SERVER_HOST, HTTP_PORT, path);
  }

  WiFiClient client;
  HTTPClient http;
  http.setTimeout(15000);
  http.setReuse(false);
  if (!http.begin(client, url)) {
    setStatus(false, 0, ver, "", "HTTP init failed");
    uiShowToast("OTA HTTP init failed", 3500);
    netLogEvent("ERROR", "ota_error", "HTTPClient.begin failed");
    return false;
  }
  http.addHeader("X-Device-Id", cred.device_id);
  http.addHeader("X-Device-Key", cred.device_key);

  const char* headerKeys[] = {"X-Firmware-Sha256", "X-Firmware-Version"};
  http.collectHeaders(headerKeys, 2);

  int code = http.GET();
  if (code != 200) {
    http.end();
    char err[64];
    snprintf(err, sizeof(err), "HTTP %d downloading firmware", code);
    setStatus(false, 0, ver, "", err);
    uiShowToast("OTA download failed", 3500);
    netLogEvent("ERROR", "ota_error", err);
    return false;
  }

  if (expectedSha[0] == '\0' && http.hasHeader("X-Firmware-Sha256")) {
    snprintf(expectedSha, sizeof(expectedSha), "%s", http.header("X-Firmware-Sha256").c_str());
  }

  int totalLen = http.getSize();
  if (totalLen <= 0 || !Update.begin(static_cast<size_t>(totalLen), U_FLASH)) {
    http.end();
    Update.abort();
    setStatus(false, 0, ver, "", "Insufficient OTA slot space");
    uiShowToast("OTA slot begin failed", 3500);
    netLogEvent("ERROR", "ota_error", "Update.begin failed (partition size or header)");
    return false;
  }

  mbedtls_sha256_context shaCtx;
  mbedtls_sha256_init(&shaCtx);
  mbedtls_sha256_starts(&shaCtx, 0);

  WiFiClient* stream = http.getStreamPtr();
  uint8_t buf[1024];
  size_t written = 0;
  uint32_t lastReadMs = millis();
  uint8_t lastPct = 255;

  setStatus(true, 1, ver, "Downloading firmware...", "");

  while (http.connected() && written < static_cast<size_t>(totalLen)) {
    size_t avail = stream->available();
    if (avail > 0) {
      size_t toRead = min(avail, sizeof(buf));
      int n = stream->readBytes(buf, toRead);
      if (n > 0) {
        if (written == 0 && buf[0] != 0xE9) {
          Update.abort();
          mbedtls_sha256_free(&shaCtx);
          http.end();
          setStatus(false, 0, ver, "", "Invalid 0xE9 magic byte");
          uiShowToast("OTA invalid image", 3500);
          netLogEvent("ERROR", "ota_error", "Downloaded binary missing 0xE9 header");
          return false;
        }
        size_t w = Update.write(buf, static_cast<size_t>(n));
        if (w != static_cast<size_t>(n)) {
          Update.abort();
          mbedtls_sha256_free(&shaCtx);
          http.end();
          setStatus(false, 0, ver, "", "Flash write error");
          uiShowToast("OTA flash write error", 3500);
          netLogEvent("ERROR", "ota_error", "Update.write short count");
          return false;
        }
        mbedtls_sha256_update(&shaCtx, buf, static_cast<size_t>(n));
        written += w;
        lastReadMs = millis();

        uint8_t pct = static_cast<uint8_t>((written * 100ULL) / static_cast<size_t>(totalLen));
        if (pct != lastPct) {
          lastPct = pct;
          setStatus(true, pct, ver, "Downloading & flashing...", "");
        }
      }
    } else {
      if ((millis() - lastReadMs) > 15000UL) {
        break;
      }
      vTaskDelay(pdMS_TO_TICKS(5));
    }
  }
  http.end();

  if (written != static_cast<size_t>(totalLen)) {
    Update.abort();
    mbedtls_sha256_free(&shaCtx);
    setStatus(false, 0, ver, "", "Download incomplete");
    uiShowToast("OTA stream interrupted", 3500);
    netLogEvent("ERROR", "ota_error", "Incomplete firmware stream");
    return false;
  }

  setStatus(true, 100, ver, "Verifying SHA-256...", "");
  uint8_t digest[32];
  mbedtls_sha256_finish(&shaCtx, digest);
  mbedtls_sha256_free(&shaCtx);

  char actualSha[65];
  formatHexLower(digest, sizeof(digest), actualSha, sizeof(actualSha));

  if (expectedSha[0] != '\0' && strcasecmp(actualSha, expectedSha) != 0) {
    Update.abort();
    setStatus(false, 0, ver, "", "SHA-256 mismatch");
    uiShowToast("OTA SHA-256 mismatch!", 4000);
    netLogEvent("ERROR", "ota_error", "SHA-256 verification failed");
    return false;
  }

  if (!Update.end(true)) {
    setStatus(false, 0, ver, "", "Update finalize failed");
    uiShowToast("OTA finalize failed", 4000);
    netLogEvent("ERROR", "ota_error", "Update.end failed");
    return false;
  }

  setStatus(true, 100, ver, "Rebooting into new FW...", "");
  char okMsg[96];
  snprintf(okMsg, sizeof(okMsg), "OTA updated to v%s (%u B), rebooting", ver, static_cast<unsigned>(written));
  netLogEvent("INFO", "ota_ok", okMsg);
  Serial.printf("[OTA] %s\n", okMsg);
  vTaskDelay(pdMS_TO_TICKS(800));
  ESP.restart();
  return true;
}

bool otaBleBegin(size_t totalBytes,
                 const char* version,
                 const char* expectedSha256,
                 char* errOut,
                 size_t errCap) {
  if (!s_otaMutex) otaInit();
  if (s_bleSession) {
    otaBleAbort("restarted");
  }
  if (totalBytes < 256 || totalBytes > (1792 * 1024)) {
    if (errOut && errCap) snprintf(errOut, errCap, "invalid firmware size");
    return false;
  }
  if (sdlogIsActive()) {
    sdlogStop();
  }
  if (!Update.begin(totalBytes, U_FLASH)) {
    if (errOut && errCap) snprintf(errOut, errCap, "Update.begin failed");
    return false;
  }

  mbedtls_sha256_init(&s_bleShaCtx);
  mbedtls_sha256_starts(&s_bleShaCtx, 0);
  s_bleSession = true;
  s_bleTotal = totalBytes;
  s_bleWritten = 0;
  snprintf(s_bleVersion, sizeof(s_bleVersion), "%s", (version && version[0]) ? version : "ble");
  snprintf(s_bleExpectedSha, sizeof(s_bleExpectedSha), "%s", expectedSha256 ? expectedSha256 : "");
  setStatus(true, 0, s_bleVersion, "BLE OTA starting...", "");
  return true;
}

bool otaBleWriteChunk(const uint8_t* data,
                      size_t len,
                      size_t* outWritten,
                      char* errOut,
                      size_t errCap) {
  if (!s_bleSession || !data || len == 0) {
    if (errOut && errCap) snprintf(errOut, errCap, "no active BLE OTA session");
    return false;
  }
  if (s_bleWritten == 0 && data[0] != 0xE9) {
    otaBleAbort("missing 0xE9 magic");
    if (errOut && errCap) snprintf(errOut, errCap, "missing 0xE9 magic header");
    return false;
  }
  if (s_bleWritten + len > s_bleTotal) {
    otaBleAbort("overflow");
    if (errOut && errCap) snprintf(errOut, errCap, "chunk exceeds declared size");
    return false;
  }

  size_t w = Update.write(const_cast<uint8_t*>(data), len);
  if (w != len) {
    otaBleAbort("flash write error");
    if (errOut && errCap) snprintf(errOut, errCap, "flash write failed");
    return false;
  }
  mbedtls_sha256_update(&s_bleShaCtx, data, len);
  s_bleWritten += w;
  if (outWritten) *outWritten = s_bleWritten;

  uint8_t pct = static_cast<uint8_t>((s_bleWritten * 100ULL) / s_bleTotal);
  setStatus(true, pct, s_bleVersion, "Receiving via Bluetooth...", "");
  return true;
}

bool otaBleFinish(char* errOut, size_t errCap) {
  if (!s_bleSession) {
    if (errOut && errCap) snprintf(errOut, errCap, "no active BLE OTA session");
    return false;
  }
  if (s_bleWritten != s_bleTotal) {
    otaBleAbort("size mismatch");
    if (errOut && errCap) snprintf(errOut, errCap, "incomplete transfer");
    return false;
  }

  setStatus(true, 100, s_bleVersion, "Verifying SHA-256...", "");
  uint8_t digest[32];
  mbedtls_sha256_finish(&s_bleShaCtx, digest);
  mbedtls_sha256_free(&s_bleShaCtx);
  s_bleSession = false;

  char actualSha[65];
  formatHexLower(digest, sizeof(digest), actualSha, sizeof(actualSha));
  if (s_bleExpectedSha[0] != '\0' && strcasecmp(actualSha, s_bleExpectedSha) != 0) {
    Update.abort();
    setStatus(false, 0, s_bleVersion, "", "SHA-256 mismatch");
    if (errOut && errCap) snprintf(errOut, errCap, "SHA-256 mismatch");
    return false;
  }

  if (!Update.end(true)) {
    setStatus(false, 0, s_bleVersion, "", "Finalize failed");
    if (errOut && errCap) snprintf(errOut, errCap, "Update.end failed");
    return false;
  }

  setStatus(true, 100, s_bleVersion, "BLE OTA complete! Rebooting...", "");
  netLogEvent("INFO", "ota_ok", "BLE OTA update verified, rebooting");
  return true;
}

void otaBleAbort(const char* reason) {
  if (s_bleSession) {
    Update.abort();
    mbedtls_sha256_free(&s_bleShaCtx);
    s_bleSession = false;
  }
  setStatus(false, 0, s_bleVersion, "", reason ? reason : "aborted");
}
