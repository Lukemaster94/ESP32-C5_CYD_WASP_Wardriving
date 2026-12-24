#pragma once

#include "../common/wasp_scan_cfg.h"

// Scan settings per scanner, stored on the Nest and sent by ESP-NOW.
// Both functions are called by the display code in the loop task and must not block.

enum ScanCfgState : uint8_t {
  SCAN_CFG_UNKNOWN,   // the scanner has not reported its settings yet
  SCAN_CFG_PENDING,   // set on the Nest, not confirmed by the scanner
  SCAN_CFG_APPLIED,   // the scanner reported exactly these settings
};

// Settings the scanner should have. Everything on when nothing was ever set.
ScanCfgState scanCfgGet(const uint8_t mac[6], scan_cfg_t& out);
// Stores the settings and starts sending them. False = invalid or not stored.
bool         scanCfgSet(const uint8_t mac[6], const scan_cfg_t& cfg);
