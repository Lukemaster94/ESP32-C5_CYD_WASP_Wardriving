#pragma once

#include <stddef.h>
#include <stdint.h>

// Takes finds packets from the ESP-NOW callback, adds position and time from the
// Nest's GPS and writes one WiGLE CSV per boot to /logs/<Nest MAC>/. The file is
// called *.part while it is open, so the upload skips it.

struct NestLogStats {
  uint32_t rows;       // written to SD
  uint32_t repeats;    // already logged nearby, no new row
  uint32_t noFix;      // no GPS position for that moment
  uint32_t noSd;       // SD missing or write failed
  uint32_t lostPkts;   // gaps in the workers' sequence numbers
  bool     sdFailed;   // the last write failed
  uint32_t freeMb;     // on the SD card, UINT32_MAX = not known
};

void         nestLogBegin();
// Called from the WiFi task: copies and returns, never blocks.
void         nestLogPacket(const uint8_t* data, size_t len);
void         nestLogRequestHello();
// Finishes the current file as .csv. The next row starts a new one.
void         nestLogClose();
// Hands back about 20 KB while the radio is busy uploading, TLS needs them.
// Costs one more row per network afterwards. Waits until it is done.
void         nestLogSleep(bool on);
NestLogStats nestLogStats();
// True once after a card was found that was missing at the start.
bool         nestLogNewCard();
