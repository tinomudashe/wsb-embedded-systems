#pragma once

#include <Arduino.h>
#include "settings.h"

struct OtaStatus {
  bool active = false;
  uint8_t pct = 0;
  char version[24] = "";
  char stage[32] = "";
  char error[48] = "";
};

void otaInit();
void otaConfirmBootIfPending();
OtaStatus otaGetStatus();

// Queue a Wi-Fi HTTP OTA update (executed on Core 0 network task).
void otaRequestHttpUpdate(const char* path, const char* version, const char* expectedSha256);
bool otaPollHttpUpdate(const DeviceCredentials& cred);

// Streaming BLE OTA hooks (called from NimBLE write callbacks).
bool otaBleBegin(size_t totalBytes,
                 const char* version,
                 const char* expectedSha256,
                 char* errOut,
                 size_t errCap);
bool otaBleWriteChunk(const uint8_t* data,
                      size_t len,
                      size_t* outWritten,
                      char* errOut,
                      size_t errCap);
bool otaBleFinish(char* errOut, size_t errCap);
void otaBleAbort(const char* reason);
