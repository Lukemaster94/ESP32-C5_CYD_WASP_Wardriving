#pragma once

#include <stddef.h>
#include "../common/wasp_scan_cfg.h"

// Scan settings per scanner, stored on the Nest and sent by ESP-NOW.
// scanCfgGet, scanCfgSet and scanRoundMs are for the display code in the loop task.

enum ScanCfgState : uint8_t {
  SCAN_CFG_UNKNOWN,   // the scanner has not reported its settings yet
  SCAN_CFG_PENDING,   // set on the Nest, not confirmed by the scanner
  SCAN_CFG_APPLIED,   // the scanner reported exactly these settings
};

// Settings the scanner should have. Everything on when nothing was ever set.
ScanCfgState scanCfgGet(const uint8_t mac[6], scan_cfg_t& out);
// Stores the settings, the scanner gets them with its next report. Writes to flash,
// so call it once when saving. False = invalid or not stored.
bool         scanCfgSet(const uint8_t mac[6], const scan_cfg_t& cfg);
// Antenna test: all scanners listen to the same few channels while it is on.
void         scanTestSet(bool on);
// Duration of the scanner's last complete WiFi round, 0 = unknown.
uint16_t     scanRoundMs(const uint8_t mac[6]);

// In both automatic modes the Nest shares the channels out among the scanners it
// hears, and scanCfgGet returns each one's share. Switching to manual keeps the
// current shares as the starting point. Applies to the whole rig and is stored.
enum ScanMode : uint8_t {
  SCAN_MODE_MIX,      // a scanner may get channels of both bands
  SCAN_MODE_SPLIT,    // each scanner stays on one band. A single one still gets both
  SCAN_MODE_MANUAL,
};
ScanMode     scanModeGet();
bool         scanModeSet(ScanMode mode);   // false = not stored

void         scanCfgBegin();
// Log task: notices lost scanners and shares the channels out again.
void         scanCfgTick();
// Log task: a scanner reported its settings. The caller has checked the crc.
void         scanCfgOnState(const uint8_t* data, size_t len);
