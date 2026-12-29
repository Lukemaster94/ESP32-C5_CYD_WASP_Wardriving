#pragma once

#include <stdint.h>

// What one scanner listens to. The Nest edits it, the scanner applies it.
// The channel bits are the ones of esp_wifi's channel_bitmap, so the masks can
// be passed to the driver as they are.

struct scan_cfg_t {
  uint16_t ch2g;   // bit n = channel n (1..13), 0 = band off
  uint32_t ch5g;   // bit i + 1 = SCAN_5G_CHANNELS[i], 0 = band off
  uint8_t  ble;    // 1 = scan Bluetooth too
};

static const uint8_t SCAN_5G_CHANNELS[] = {
  36, 40, 44, 48, 52, 56, 60, 64,
  100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144,
  149, 153, 157, 161, 165,
};
#define SCAN_5G_COUNT  ((int)sizeof(SCAN_5G_CHANNELS))
#define SCAN_2G_COUNT  13
#define SCAN_2G_ALL    0x3FFE
// Channel 144 is in the table to keep the bits in order, but the EU does not allow it.
#define SCAN_5G_ALL    ((((1UL << SCAN_5G_COUNT) - 1) << 1) & ~(1UL << 20))

// How a scanner spends its rounds. The Nest counts on this when it shares out channels.
// 2.4 GHz and 36-48 carry most networks and are quick to scan, so they get every
// round. 52-144 allow listening only and take three times as long, and 149-165 are
// hardly used in the EU. These take turns: each one is due every RARE_ROUNDS rounds.
#define SCAN_5G_FAST     0x0000001EUL   // 36..48
#define RARE_ROUNDS      3

static const scan_cfg_t SCAN_CFG_ALL = { SCAN_2G_ALL, SCAN_5G_ALL, 1 };

static inline bool scanCfgValid(const scan_cfg_t& c) {
  return (c.ch2g & ~SCAN_2G_ALL) == 0 && (c.ch5g & ~SCAN_5G_ALL) == 0 &&
         (c.ch2g || c.ch5g || c.ble);
}

static inline bool scanCfgSame(const scan_cfg_t& a, const scan_cfg_t& b) {
  return a.ch2g == b.ch2g && a.ch5g == b.ch5g && !a.ble == !b.ble;
}
