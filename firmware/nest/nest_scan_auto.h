#pragma once

#include "../common/wasp_scan_cfg.h"

// Shares all channels out among n scanners so that their rounds take about
// equally long. What counts is the time per channel, not the number of channels.
// No Arduino dependencies.

// Milliseconds per channel, from the scan steps measured on a XIAO ESP32-C5.
#define COST_2G          55
#define COST_5G_ACTIVE   40
#define COST_5G_PASSIVE  125
#define SHARE_MAX        16

static inline int cost5g(uint8_t channel) {
  return channel >= 52 && channel <= 144 ? COST_5G_PASSIVE : COST_5G_ACTIVE;
}

// Adds the channels in the masks to n empty shares. With ble the first scanner does
// BLE for all. That takes a fifth of its time (1 s every 5 s), so it gets less WiFi.
// Returns the time of the longest round.
static inline int scanShareMasks(scan_cfg_t* out, int n, uint16_t ch2g, uint32_t ch5g, bool ble) {
  struct { uint8_t bit; bool is2g; int cost; } ch[SCAN_2G_COUNT + SCAN_5G_COUNT];
  int count = 0, total = 0;
  // Longest channels first, each to the scanner with the least to do so far.
  for (int i = 0; i < SCAN_5G_COUNT; i++)
    if ((ch5g & (1UL << (i + 1))) && cost5g(SCAN_5G_CHANNELS[i]) == COST_5G_PASSIVE)
      ch[count++] = { (uint8_t)(i + 1), false, COST_5G_PASSIVE };
  for (int i = 1; i <= SCAN_2G_COUNT; i++)
    if (ch2g & (1U << i)) ch[count++] = { (uint8_t)i, true, COST_2G };
  for (int i = 0; i < SCAN_5G_COUNT; i++)
    if ((ch5g & (1UL << (i + 1))) && cost5g(SCAN_5G_CHANNELS[i]) == COST_5G_ACTIVE)
      ch[count++] = { (uint8_t)(i + 1), false, COST_5G_ACTIVE };
  for (int i = 0; i < count; i++) total += ch[i].cost;

  int load[SHARE_MAX] = {};
  if (ble) {
    out[0].ble = 1;
    load[0] = total / (5 * n - 1);
  }
  for (int i = 0; i < count; i++) {
    int w = 0;
    for (int k = 1; k < n; k++) if (load[k] < load[w]) w = k;
    if (ch[i].is2g) out[w].ch2g |= 1U << ch[i].bit;
    else            out[w].ch5g |= 1UL << ch[i].bit;
    load[w] += ch[i].cost;
  }
  int longest = 0;
  for (int k = 0; k < n; k++) if (load[k] > longest) longest = load[k];
  return longest;
}

// split: every scanner stays on one band, BLE runs on a 2.4 GHz one. A single
// scanner does everything in either mode.
static inline void scanShareOut(scan_cfg_t* out, int n, bool split) {
  if (n <= 0) return;
  if (n > SHARE_MAX) n = SHARE_MAX;
  scan_cfg_t none = { 0, 0, 0 };
  if (!split || n == 1) {
    for (int i = 0; i < n; i++) out[i] = none;
    scanShareMasks(out, n, SCAN_2G_ALL, SCAN_5G_ALL, true);
    return;
  }
  // Try every number of 2.4 GHz scanners and keep the one with the shortest round.
  int bestMs = 0;
  for (int k = 1; k < n; k++) {
    scan_cfg_t t[SHARE_MAX];
    for (int i = 0; i < n; i++) t[i] = none;
    int ms2 = scanShareMasks(t, k, SCAN_2G_ALL, 0, true);
    int ms5 = scanShareMasks(t + k, n - k, 0, SCAN_5G_ALL, false);
    int ms  = ms2 > ms5 ? ms2 : ms5;
    if (bestMs && ms >= bestMs) continue;
    bestMs = ms;
    for (int i = 0; i < n; i++) out[i] = t[i];
  }
}
