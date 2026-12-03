#include "sdlog.h"

#include <ArduinoJson.h>
#include <FS.h>
#include <HTTPClient.h>
#include <LittleFS.h>
#include <SD.h>
#include <SPI.h>
#include <WiFi.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "config.h"
#include "gps.h"
#include "net.h"
#include "settings.h"

namespace {

constexpr const char* CSV_HEADER =
    "ts,lat,lon,alt,speed_kmh,sats,hdop,temp_c,humidity,pressure_hpa,"
    "pm1,pm2_5,pm4,pm10,nc0_5,nc1,nc2_5,nc4,nc10,aqi,gas_kohm,eco2_ppm,tvoc_ppb";

constexpr size_t SDLOG_LINE_MAX = 280;
constexpr size_t BUFFER_MAX = SDLOG_FLUSH_SAMPLES * SDLOG_LINE_MAX;

enum StorageKind : uint8_t {
  STORAGE_NONE = 0,
  STORAGE_SD = 1,
  STORAGE_FLASH = 2,
};

SemaphoreHandle_t s_mutex = nullptr;
std::atomic<bool> s_active{false};
std::atomic<bool> s_uploading{false};
// Set while the bus is routed to the SD pins and the state mutex is released
// (during the streaming HTTP upload on SD). Touch code skips SPI then.
std::atomic<bool> s_busBusy{false};
std::atomic<size_t> s_pending{0};
std::atomic<size_t> s_problems{0};
std::atomic<uint8_t> s_storage{STORAGE_NONE};
std::atomic<uint32_t> s_recordedRows{0};
std::atomic<uint32_t> s_startedMs{0};
std::atomic<bool> s_limitReached{false};

bool s_sdMounted = false;
bool s_flashMounted = false;
fs::FS* s_fs = nullptr;
bool s_fileCreated = false;
char s_path[48] = "";
char s_buf[BUFFER_MAX];
size_t s_bufLen = 0;
size_t s_bufSamples = 0;
uint32_t s_dropped = 0;

struct UploadGuard {
  ~UploadGuard() { s_uploading.store(false); }
};

const char* baseName(const char* path) {
  if (!path) return "";
  const char* slash = strrchr(path, '/');
  return slash ? slash + 1 : path;
}

bool endsWith(const char* text, const char* suffix) {
  size_t textLen = strlen(text);
  size_t suffixLen = strlen(suffix);
  return textLen >= suffixLen && strcmp(text + textLen - suffixLen, suffix) == 0;
}

bool isRideCsv(const char* name) {
  const char* base = baseName(name);
  return strlen(base) > 9 && strncmp(base, "ride_", 5) == 0 && endsWith(base, ".csv");
}

bool isProblemFile(const char* name) {
  const char* base = baseName(name);
  return endsWith(base, ".csv.big") || endsWith(base, ".csv.bad");
}

// The logger removes a ride after the server verifies the upload. If removal
// fails, it renames the file to this suffix and prunes it later.
bool isDoneFile(const char* name) {
  const char* base = baseName(name);
  return endsWith(base, ".csv.done");
}

bool takeMutex() {
  return s_mutex && xSemaphoreTake(s_mutex, portMAX_DELAY) == pdTRUE;
}

void giveMutex() {
  if (s_mutex) xSemaphoreGive(s_mutex);
}

// The TF slot and the XPT2046 touch panel share VSPI. ESP32 SPIClass::begin()
// is a no-op while active, so call SPI.end() before re-attaching pins.
void busToSdLocked() {
  pinMode(PIN_TOUCH_CS, OUTPUT);
  digitalWrite(PIN_TOUCH_CS, HIGH);
  SPI.end();
  SPI.begin(PIN_SD_SCK, PIN_SD_MISO, PIN_SD_MOSI, PIN_SD_CS);
}

void busToTouchLocked() {
  pinMode(PIN_SD_CS, OUTPUT);
  digitalWrite(PIN_SD_CS, HIGH);
  pinMode(PIN_TOUCH_CS, OUTPUT);
  digitalWrite(PIN_TOUCH_CS, HIGH);
  SPI.end();
  SPI.begin(PIN_TOUCH_CLK, PIN_TOUCH_MISO, PIN_TOUCH_MOSI, PIN_TOUCH_CS);
}

bool mountSdLocked() {
  busToSdLocked();
  if (!SD.begin(PIN_SD_CS, SPI, SD_SPI_FREQ_HZ)) {
    busToTouchLocked();
    return false;
  }
  s_sdMounted = true;
  return true;
}

fs::FS* mountStorageLocked() {
  if (s_sdMounted) {
    s_fs = &SD;
    s_storage.store(STORAGE_SD);
    return s_fs;
  }
  if (mountSdLocked()) {
    busToTouchLocked();
    s_fs = &SD;
    s_storage.store(STORAGE_SD);
    return s_fs;
  }
  if (s_flashMounted || LittleFS.begin(true)) {
    s_flashMounted = true;
    s_fs = &LittleFS;
    s_storage.store(STORAGE_FLASH);
    return s_fs;
  }
  s_fs = nullptr;
  s_storage.store(STORAGE_NONE);
  return nullptr;
}

void releaseStorageLocked() {
  if (s_sdMounted) {
    SD.end();
    s_sdMounted = false;
    busToTouchLocked();
  }
  if (!s_active.load()) {
    s_fs = s_flashMounted ? static_cast<fs::FS*>(&LittleFS) : nullptr;
  }
}

void scanLocked(fs::FS& fs) {
  size_t pending = 0;
  size_t problems = 0;
  if (&fs == &SD) busToSdLocked();
  File dir = fs.open("/");
  if (dir) {
    for (;;) {
      File entry = dir.openNextFile();
      if (!entry) break;
      const char* name = entry.name();
      bool current = s_active.load() && s_path[0] != '\0' &&
                     strcmp(baseName(name), baseName(s_path)) == 0;
      if (!entry.isDirectory()) {
        if (isRideCsv(name) && !current) {
          ++pending;
        } else if (isProblemFile(name)) {
          ++problems;
        }
      }
      entry.close();
    }
    dir.close();
  }
  if (&fs == &SD) busToTouchLocked();
  s_pending.store(pending);
  s_problems.store(problems);
}

bool flushLocked() {
  if (s_bufLen == 0) return true;
  if (!s_fs && !mountStorageLocked()) return false;
  if (s_path[0] == '\0') return false;

  bool usingSd = (s_fs == &SD);
  if (usingSd) busToSdLocked();
  File f = s_fs->open(s_path, s_fileCreated ? FILE_APPEND : FILE_WRITE);
  bool ok = false;
  if (f) {
    if (!s_fileCreated) {
      f.print(CSV_HEADER);
      f.print("\n");
    }
    size_t written = f.write(reinterpret_cast<const uint8_t*>(s_buf), s_bufLen);
    f.flush();
    f.close();
    ok = (written == s_bufLen);
    if (ok) s_fileCreated = true;
  }
  if (usingSd) busToTouchLocked();

  if (ok) {
    s_bufLen = 0;
    s_bufSamples = 0;
  }
  return ok;
}

void appendField(char* out, size_t outLen, bool valid, const char* fmt, double value) {
  if (valid) {
    snprintf(out, outLen, fmt, value);
  } else {
    out[0] = '\0';
  }
}

bool formatRow(const TelemetrySample& s, char* line, size_t lineLen) {
  if (s.ts_source == TS_NONE || s.ts_epoch_ms <= 0) return false;

  char ts[32];
  telemetryFormatIsoUtc(s.ts_epoch_ms, ts, sizeof(ts));

  char lat[16] = "";
  char lon[16] = "";
  char alt[14] = "";
  char speed[14] = "";
  char sats[8] = "";
  char hdop[12] = "";
  char temp[12] = "";
  char hum[12] = "";
  char pres[12] = "";
  char aqi[8] = "";
  char gas[12] = "";
  char eco2[8] = "";
  char tvoc[8] = "";

  bool fix = s.gps_fix;
  appendField(lat, sizeof(lat), fix, "%.6f", s.lat);
  appendField(lon, sizeof(lon), fix, "%.6f", s.lon);
  appendField(alt, sizeof(alt), fix && (s.gps_valid_mask & GPS_BIT_ALT), "%.1f", s.gps_alt);
  appendField(speed, sizeof(speed), fix && (s.gps_valid_mask & GPS_BIT_SPEED), "%.2f", s.speed_kmh);
  if (s.gps_valid_mask & GPS_BIT_SATS) {
    snprintf(sats, sizeof(sats), "%u", static_cast<unsigned>(s.sats));
  }
  appendField(hdop, sizeof(hdop), (s.gps_valid_mask & GPS_BIT_HDOP) != 0, "%.2f", s.hdop);
  appendField(temp, sizeof(temp), (s.env_valid_mask & ENV_BIT_TEMP) != 0, "%.2f", s.temp_c);
  appendField(hum, sizeof(hum), (s.env_valid_mask & ENV_BIT_HUM) != 0, "%.2f", s.humidity);
  appendField(pres, sizeof(pres), (s.env_valid_mask & ENV_BIT_PRES) != 0, "%.2f", s.pressure_hpa);
  if (s.env_valid_mask & ENV_BIT_AQI) {
    snprintf(aqi, sizeof(aqi), "%d", static_cast<int>(s.aqi));
  }
  appendField(gas, sizeof(gas), (s.env_valid_mask & ENV_BIT_GAS) != 0, "%.2f", s.gas_kohm);
  if (s.env_valid_mask & ENV_BIT_ECO2) {
    snprintf(eco2, sizeof(eco2), "%u", static_cast<unsigned>(s.eco2_ppm));
  }
  if (s.env_valid_mask & ENV_BIT_TVOC) {
    snprintf(tvoc, sizeof(tvoc), "%u", static_cast<unsigned>(s.tvoc_ppb));
  }

  // PM1..NC10 stay empty until an SPS30 (or similar) driver is added.
  int n = snprintf(line, lineLen,
                   "%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,,,,,,,,,,%s,%s,%s,%s\n",
                   ts, lat, lon, alt, speed, sats, hdop, temp, hum, pres, aqi, gas, eco2, tvoc);
  return n > 0 && static_cast<size_t>(n) < lineLen;
}

bool makeRidePath(char* out, size_t outLen, time_t stamp) {
  if (stamp < 1700000000L) return false;
  struct tm tmUtc;
  gmtime_r(&stamp, &tmUtc);
  snprintf(out, outLen, "/ride_%04d%02d%02d_%02d%02d%02d.csv",
           tmUtc.tm_year + 1900, tmUtc.tm_mon + 1, tmUtc.tm_mday,
           tmUtc.tm_hour, tmUtc.tm_min, tmUtc.tm_sec);
  return true;
}

time_t bestEpoch() {
  time_t now = time(nullptr);
  if (now >= 1700000000L) return now;
  GpsReading gps = gpsGetReading();
  if (gps.utcValid && gps.utcEpochMs > 0) {
    return static_cast<time_t>(gps.utcEpochMs / 1000LL);
  }
  return 0;
}

bool countDataRows(File& f, size_t& rows) {
  if (!f.seek(0)) return false;
  size_t newlines = 0;
  int last = '\n';
  uint8_t chunk[256];
  for (;;) {
    int n = f.read(chunk, sizeof(chunk));
    if (n <= 0) break;
    for (int i = 0; i < n; ++i) {
      if (chunk[i] == '\n') ++newlines;
    }
    last = chunk[n - 1];
  }
  if (!f.seek(0)) return false;
  size_t lines = newlines + ((last != '\n') ? 1 : 0);
  rows = (lines > 0) ? lines - 1 : 0;  // exclude the header
  return true;
}

bool renameFileLocked(fs::FS& fs, const char* path, const char* suffix) {
  char renamed[64];
  snprintf(renamed, sizeof(renamed), "%s%s", path, suffix);
  return fs.rename(path, renamed);
}

// Removes uploaded *.csv.done files. The server accepted these rows, so the
// local copy is redundant. Stops after maxRemove files to bound SPI time.
size_t removeDoneFilesLocked(fs::FS& fs, size_t maxRemove) {
  if (maxRemove == 0) return 0;
  bool usingSd = (&fs == &SD);
  if (usingSd) busToSdLocked();
  size_t removed = 0;
  bool again = true;
  while (again && removed < maxRemove) {
    again = false;
    char name[64] = "";
    File dir = fs.open("/");
    if (dir) {
      for (;;) {
        File entry = dir.openNextFile();
        if (!entry) break;
        if (!entry.isDirectory() && isDoneFile(entry.name())) {
          snprintf(name, sizeof(name), "/%s", baseName(entry.name()));
          entry.close();
          again = true;
          break;
        }
        entry.close();
      }
      dir.close();
    }
    if (!again) break;
    if (!fs.remove(name)) {
      Serial.printf("[SD] could not remove uploaded %s\n", name);
      break;
    }
    ++removed;
  }
  if (usingSd) busToTouchLocked();
  return removed;
}

}  // namespace

bool sdlogBusLock(uint32_t timeoutMs) {
  if (!s_mutex || s_busBusy.load()) return false;
  if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(timeoutMs)) != pdTRUE) return false;
  if (s_busBusy.load()) {
    xSemaphoreGive(s_mutex);
    return false;
  }
  return true;
}

void sdlogBusUnlock() {
  if (s_mutex) xSemaphoreGive(s_mutex);
}

bool sdlogInit() {
  if (!s_mutex) {
    s_mutex = xSemaphoreCreateMutex();
  }
  if (!s_mutex) return false;

  if (!takeMutex()) return false;
  bool ok = false;
  fs::FS* fs = mountStorageLocked();
  if (fs) {
    size_t removed = removeDoneFilesLocked(*fs, 8);
    if (removed > 0) {
      Serial.printf("[REC] pruned %u uploaded (.done) file(s) on mount\n",
                    static_cast<unsigned>(removed));
    }
    scanLocked(*fs);
    releaseStorageLocked();
    ok = true;
  }
  giveMutex();
  Serial.printf("[REC] init %s storage=%s pending=%u parked=%u\n",
                ok ? "ok" : "failed",
                sdlogStorageName(),
                static_cast<unsigned>(s_pending.load()),
                static_cast<unsigned>(s_problems.load()));
  return ok;
}

void sdlogRefreshPending() {
  if (!s_mutex) return;
  if (s_active.load() || s_uploading.load()) return;
  if (!sdlogBusLock(200)) return;
  if (!s_active.load() && !s_uploading.load()) {
    fs::FS* fs = mountStorageLocked();
    if (fs) {
      scanLocked(*fs);
      releaseStorageLocked();
    }
  }
  sdlogBusUnlock();
}

bool sdlogStart() {
  if (s_uploading.load()) return false;
  if (!sdlogBusLock(200)) return false;
  if (s_active.load()) {
    giveMutex();
    return true;
  }

  time_t now = bestEpoch();
  char path[48] = "";
  if (!makeRidePath(path, sizeof(path), now)) {
    giveMutex();
    Serial.println("[REC] start refused: no UTC clock (NTP/GPS)");
    return false;
  }
  fs::FS* fs = mountStorageLocked();
  if (!fs) {
    giveMutex();
    Serial.println("[REC] start refused: no SD card or flash filesystem");
    return false;
  }

  bool usingSd = (fs == &SD);
  if (usingSd) busToSdLocked();
  // Avoid truncating a ride if start is tapped twice within the same second.
  for (int bump = 1; bump < 6 && path[0] != '\0' && fs->exists(path); ++bump) {
    if (!makeRidePath(path, sizeof(path), now + bump)) path[0] = '\0';
  }
  bool exists = (path[0] != '\0') && fs->exists(path);
  if (usingSd) busToTouchLocked();

  if (path[0] == '\0' || exists) {
    releaseStorageLocked();
    giveMutex();
    Serial.println("[REC] start refused: could not allocate a unique filename");
    return false;
  }

  snprintf(s_path, sizeof(s_path), "%s", path);
  s_fs = fs;
  s_fileCreated = false;
  s_bufLen = 0;
  s_bufSamples = 0;
  s_dropped = 0;
  s_recordedRows.store(0);
  s_startedMs.store(millis());
  s_limitReached.store(false);
  s_active.store(true);
  scanLocked(*fs);  // excludes the still-empty current file
  giveMutex();

  Serial.printf("[REC] recording (%s) -> %s\n", sdlogStorageName(), s_path);
  return true;
}

bool sdlogStop() {
  if (!s_active.load()) return true;
  if (!sdlogBusLock(250)) {
    Serial.println("[REC] stop failed: storage bus busy; still recording");
    netLogEvent("WARN", "sd", "Stop REC timed out on storage bus; still recording");
    return false;
  }
  if (!s_active.load()) {
    giveMutex();
    return true;
  }

  bool ok = flushLocked();
  if (!ok && s_bufLen > 0) {
    Serial.println("[REC] final flush failed; buffered rows were lost");
    s_dropped += s_bufSamples;
  }
  uint32_t dropped = s_dropped;
  s_active.store(false);
  s_recordedRows.store(0);
  s_startedMs.store(0);
  s_limitReached.store(false);

  if (s_fs) {
    bool usingSd = (s_fs == &SD);
    if (s_path[0] != '\0') {
      if (usingSd) busToSdLocked();
      File f = s_fs->open(s_path, FILE_READ);
      size_t size = f ? f.size() : 0;
      if (f) f.close();
      if (size <= strlen(CSV_HEADER) + 2) {
        s_fs->remove(s_path);
      }
      if (usingSd) busToTouchLocked();
    }
    scanLocked(*s_fs);
    releaseStorageLocked();
  }

  Serial.printf("[REC] stopped %s (dropped=%lu)\n", s_path,
                static_cast<unsigned long>(dropped));
  if (dropped > 0) {
    netLogEvent("WARN", "sd", "Stop REC: rows were dropped (storage write failed)");
  }
  s_path[0] = '\0';
  s_fileCreated = false;
  s_bufLen = 0;
  s_bufSamples = 0;
  giveMutex();
  return ok && dropped == 0;
}

bool sdlogIsActive() {
  return s_active.load();
}

const char* sdlogStorageName() {
  uint8_t st = s_storage.load();
  if (st == STORAGE_SD) return "sd";
  if (st == STORAGE_FLASH) return "flash";
  return "none";
}

uint32_t sdlogRecordedRows() {
  return s_active.load() ? s_recordedRows.load() : 0;
}

uint32_t sdlogElapsedSeconds() {
  if (!s_active.load()) return 0;
  uint32_t started = s_startedMs.load();
  if (started == 0) return 0;
  return (millis() - started) / 1000UL;
}

bool sdlogReachedLimit() {
  return s_active.load() && s_limitReached.load();
}

size_t sdlogPendingCount() {
  return s_pending.load();
}

size_t sdlogProblemCount() {
  return s_problems.load();
}

void sdlogWriteSample(const TelemetrySample& sample) {
  if (!s_active.load()) return;

  char line[SDLOG_LINE_MAX];
  if (!formatRow(sample, line, sizeof(line))) {
    return;  // no valid UTC timestamp -> server would reject the row
  }
  size_t lineLen = strlen(line);

  if (!takeMutex()) return;
  if (!s_active.load()) {
    giveMutex();
    return;
  }

  if (s_bufLen + lineLen >= sizeof(s_buf)) {
    if (!flushLocked()) {
      s_dropped += s_bufSamples;
      s_bufLen = 0;
      s_bufSamples = 0;
    }
  }

  if (s_bufLen + lineLen < sizeof(s_buf)) {
    memcpy(s_buf + s_bufLen, line, lineLen);
    s_bufLen += lineLen;
    ++s_bufSamples;
    uint32_t totalRows = s_recordedRows.fetch_add(1) + 1;
    uint32_t maxRows = (s_storage.load() == STORAGE_FLASH)
                           ? FLASHLOG_MAX_UPLOAD_ROWS
                           : SDLOG_MAX_UPLOAD_ROWS;
    if (totalRows >= maxRows) {
      s_limitReached.store(true);
    }
  } else {
    ++s_dropped;
  }

  if (s_bufSamples >= SDLOG_FLUSH_SAMPLES) {
    if (!flushLocked()) {
      s_dropped += s_bufSamples;
      s_bufLen = 0;
      s_bufSamples = 0;
    }
  }
  giveMutex();
}

bool sdlogUploadPending() {
  if (!s_mutex || s_active.load()) return false;
  if (s_uploading.exchange(true)) return false;
  UploadGuard guard;

  DeviceCredentials cred = settingsGetCredentials();
  if (WiFi.status() != WL_CONNECTED || cred.device_id.length() == 0 || cred.device_key.length() == 0) {
    return false;
  }

  if (!takeMutex()) return false;
  if (s_active.load()) {
    giveMutex();
    return false;
  }
  fs::FS* fs = mountStorageLocked();
  if (!fs) {
    giveMutex();
    return false;
  }

  bool usingSd = (fs == &SD);
  if (usingSd) busToSdLocked();

  char path[48] = "";
  char filename[48] = "";
  File file;
  File dir = fs->open("/");
  if (dir) {
    for (;;) {
      File entry = dir.openNextFile();
      if (!entry) break;
      if (!entry.isDirectory() && isRideCsv(entry.name())) {
        snprintf(path, sizeof(path), "/%s", baseName(entry.name()));
        snprintf(filename, sizeof(filename), "%s", baseName(entry.name()));
        entry.close();
        file = fs->open(path, FILE_READ);
        break;
      }
      entry.close();
    }
    dir.close();
  }

  if (path[0] == '\0' || !file) {
    if (file) file.close();
    if (usingSd) busToTouchLocked();
    scanLocked(*fs);
    releaseStorageLocked();
    giveMutex();
    return false;
  }

  size_t size = file.size();
  size_t dataRows = 0;
  if (!countDataRows(file, dataRows)) {
    file.close();
    if (usingSd) busToTouchLocked();
    scanLocked(*fs);
    releaseStorageLocked();
    giveMutex();
    Serial.printf("[REC] could not read %s; leaving queued\n", path);
    netLogEvent("WARN", "sd", "Could not read ride CSV from storage; will retry");
    return false;
  }

  size_t maxBytes = (s_storage.load() == STORAGE_FLASH) ? FLASHLOG_MAX_UPLOAD_BYTES
                                                        : SDLOG_MAX_UPLOAD_BYTES;
  size_t maxRows = (s_storage.load() == STORAGE_FLASH) ? FLASHLOG_MAX_UPLOAD_ROWS
                                                       : SDLOG_MAX_UPLOAD_ROWS;
  const char* reason = nullptr;
  if (size == 0 || size > maxBytes) {
    reason = "empty or larger than upload byte limit";
  } else if (dataRows == 0) {
    reason = "header-only";
  } else if (dataRows > maxRows) {
    reason = "more than upload row limit";
  }
  if (reason) {
    file.close();
    bool renamed = renameFileLocked(*fs, path, ".big");
    if (usingSd) busToTouchLocked();
    scanLocked(*fs);
    releaseStorageLocked();
    giveMutex();
    Serial.printf("[REC] parked %s (%s: size=%u rows=%u; %s)\n", path, reason,
                  static_cast<unsigned>(size), static_cast<unsigned>(dataRows),
                  renamed ? "renamed .big" : "rename failed");
    if (renamed) netLogEvent("WARN", "sd", "Parked ride CSV that exceeds upload limits");
    return false;
  }

  WiFiClient client;
  HTTPClient http;
  String url = String("http://") + SERVER_HOST + ":" + String(HTTP_PORT) +
               "/api/devices/" + cred.device_id + "/rides";
  http.setTimeout(15000);
  http.setReuse(false);
  if (!http.begin(client, url)) {
    file.close();
    if (usingSd) busToTouchLocked();
    scanLocked(*fs);
    releaseStorageLocked();
    giveMutex();
    return false;
  }
  http.addHeader("Content-Type", "text/csv");
  http.addHeader("X-Device-Id", cred.device_id);
  http.addHeader("X-Device-Key", cred.device_key);
  http.addHeader("X-Filename", filename);
  // Rows were already consent-filtered and offset on the device.
  http.addHeader("X-GPS-Offset-Applied", "1");

  // Stream directly from file instead of buffering in RAM.
  if (usingSd) {
    busToSdLocked();
    s_busBusy.store(true);
  }
  giveMutex();
  int code = http.sendRequest("POST", &file, size);
  String resp = (code > 0) ? http.getString() : "";
  http.end();
  file.close();
  if (!takeMutex()) {
    s_busBusy.store(false);
    return false;
  }
  s_busBusy.store(false);
  if (usingSd) busToSdLocked();

  bool uploadOk = false;
  bool terminal = false;
  if (code >= 200 && code < 300) {
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, resp);
    long samples = doc["samples"] | -1L;
    long inserted = doc["inserted"] | -1L;
    long rejected = doc["rejected"] | -1L;
    bool duplicate = doc["duplicate"] | false;
    bool serverOk = doc["ok"] | false;
    bool consistent = !err && serverOk && samples >= 0 && inserted >= 0 && rejected >= 0 &&
                      static_cast<size_t>(samples + rejected) == dataRows &&
                      (duplicate ? inserted == 0 : inserted == samples);
    if (consistent) {
      uploadOk = true;
    } else {
      Serial.printf("[REC] ride response inconsistent (%s, rows=%u): %s\n",
                    err.c_str(), static_cast<unsigned>(dataRows), resp.c_str());
      netLogEvent("WARN", "sd", "Ride upload response mismatch; will retry");
    }
  } else {
    terminal = code >= 400 && code < 500 && code != 401 && code != 403 &&
               code != 408 && code != 429;
    Serial.printf("[REC] ride upload %s failed -> %d (%s)\n", filename, code,
                  HTTPClient::errorToString(code).c_str());
  }

  if (uploadOk) {
    if (!fs->remove(path)) {
      if (renameFileLocked(*fs, path, ".done")) {
        Serial.printf("[REC] uploaded %s, queued .done for pruning\n", path);
      } else {
        netLogEvent("WARN", "sd", "Uploaded ride could not be removed from storage");
      }
    }
  } else if (terminal) {
    if (renameFileLocked(*fs, path, ".bad")) {
      netLogEvent("WARN", "sd", "Ride CSV rejected permanently; parked as .bad");
    }
  }

  size_t pruned = removeDoneFilesLocked(*fs, 4);
  if (usingSd) busToTouchLocked();
  scanLocked(*fs);
  releaseStorageLocked();
  giveMutex();

  if (uploadOk) {
    Serial.printf("[REC] uploaded %s -> %d %s (pruned=%u)\n", filename, code,
                  resp.c_str(), static_cast<unsigned>(pruned));
    netLogEvent("INFO", "sd", "Ride CSV uploaded to dashboard");
  }
  return uploadOk;
}

bool sdlogBleListPending(String& outJson) {
  if (!takeMutex()) return false;
  if (s_active.load()) {
    giveMutex();
    outJson = "{\"ev\":\"list\",\"busy\":true,\"files\":[]}";
    return true;
  }
  fs::FS* fs = mountStorageLocked();
  if (!fs) {
    giveMutex();
    outJson = "{\"ev\":\"list\",\"files\":[]}";
    return true;
  }

  bool usingSd = (fs == &SD);
  if (usingSd) busToSdLocked();

  JsonDocument doc;
  doc["ev"] = "list";
  JsonArray arr = doc["files"].to<JsonArray>();
  File dir = fs->open("/");
  if (dir) {
    int count = 0;
    for (; count < 16;) {
      File entry = dir.openNextFile();
      if (!entry) break;
      if (!entry.isDirectory() && isRideCsv(entry.name())) {
        JsonObject item = arr.add<JsonObject>();
        item["name"] = baseName(entry.name());
        item["size"] = static_cast<uint32_t>(entry.size());
        ++count;
      }
      entry.close();
    }
    dir.close();
  }

  if (usingSd) busToTouchLocked();
  scanLocked(*fs);
  releaseStorageLocked();
  giveMutex();

  serializeJson(doc, outJson);
  return true;
}

int sdlogBleReadChunk(const char* filename, size_t offset, uint8_t* outBuf, size_t maxLen) {
  if (!filename || !outBuf || maxLen == 0) return -1;
  const char* clean = baseName(filename);
  if (!isRideCsv(clean) || strchr(clean, '/') != nullptr) return -1;

  if (!takeMutex()) return -1;
  if (s_active.load()) {
    giveMutex();
    return -1;
  }
  fs::FS* fs = mountStorageLocked();
  if (!fs) {
    giveMutex();
    return -1;
  }

  bool usingSd = (fs == &SD);
  if (usingSd) busToSdLocked();

  char path[48];
  snprintf(path, sizeof(path), "/%s", clean);
  int readBytes = -1;
  File f = fs->open(path, FILE_READ);
  if (f) {
    size_t sz = f.size();
    if (offset >= sz) {
      readBytes = 0;
    } else if (f.seek(offset)) {
      size_t want = min(maxLen, sz - offset);
      readBytes = static_cast<int>(f.read(outBuf, want));
    }
    f.close();
  }

  if (usingSd) busToTouchLocked();
  releaseStorageLocked();
  giveMutex();
  return readBytes;
}

bool sdlogBleDeleteRide(const char* filename) {
  if (!filename) return false;
  const char* clean = baseName(filename);
  if (!isRideCsv(clean) || strchr(clean, '/') != nullptr) return false;

  if (!takeMutex()) return false;
  if (s_active.load()) {
    giveMutex();
    return false;
  }
  fs::FS* fs = mountStorageLocked();
  if (!fs) {
    giveMutex();
    return false;
  }

  bool usingSd = (fs == &SD);
  if (usingSd) busToSdLocked();

  char path[48];
  snprintf(path, sizeof(path), "/%s", clean);
  bool removed = fs->remove(path);
  if (!removed) {
    removed = renameFileLocked(*fs, path, ".done");
  }
  removeDoneFilesLocked(*fs, 4);

  if (usingSd) busToTouchLocked();
  scanLocked(*fs);
  releaseStorageLocked();
  giveMutex();

  if (removed) {
    netLogEvent("INFO", "ble_ride", "Synced and removed offline ride CSV via Bluetooth");
    netRequestStatusPublish();
  }
  return removed;
}
