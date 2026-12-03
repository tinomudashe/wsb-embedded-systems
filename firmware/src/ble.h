#pragma once

#include <Arduino.h>
#include "telemetry.h"

struct BleStatus {
  bool initialized = false;
  bool advertising = false;
  bool connected = false;
  bool passkeyVisible = false;
  uint32_t passkey = 0;
  uint32_t rxCount = 0;
  uint32_t txCount = 0;
};

void bleInit();
void bleStartAdvertising();
void bleStop();
void bleToggle();
void bleUpdate();
BleStatus bleGetStatus();
void bleNotifyTelemetry(const TelemetrySample& sample);
