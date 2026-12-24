#pragma once

#include "../common/wasp_scan_cfg.h"

// Shares all channels out among n scanners so that their rounds take about
// equally long. What counts is the time per channel, not the number of channels.
// No Arduino dependencies.

// Milliseconds per channel. Matches the scan times in worker_relay.cpp; most
// 5 GHz channels are empty and left early, so they count between min and max.
#define COST_2G          60
#define COST_5G_ACTIVE   45
#define COST_5G_PASSIVE  110

static inline int cost5g(uint8_t channel) {
  return channel >= 52 && channel <= 144 ? COST_5G_PASSIVE : COST_5G_ACTIVE;
}

static inline void scanShareOut(scan_cfg_t* out, int n) {
  if (n <= 0) return;
  int total = SCAN_2G_COUNT * COST_2G;
  for (int i = 0; i < SCAN_5G_COUNT; i++)
    if (SCAN_5G_ALL & (1UL << (i + 1))) total += cost5g(SCAN_5G_CHANNELS[i]);

  int load[16] = {};
  if (n > 16) n = 16;
  for (int i = 0; i < n; i++) out[i] = { 0, 0, 0 };

  // One scanner does BLE for all. That takes a fifth of its time (1 s every 5 s),
  // so it gets that much less WiFi.
  out[n - 1].ble = 1;
  load[n - 1] = total / (5 * n - 1);

  auto lightest = [&]() {
    int best = 0;
    for (int i = 1; i < n; i++) if (load[i] < load[best]) best = i;
    return best;
  };
  // Longest channels first, each to the scanner with the least to do so far.
  for (int cost : { COST_5G_PASSIVE, COST_2G, COST_5G_ACTIVE }) {
    if (cost == COST_2G) {
      for (int ch = 1; ch <= SCAN_2G_COUNT; ch++) {
        int w = lightest();
        out[w].ch2g |= 1U << ch;
        load[w] += cost;
      }
      continue;
    }
    for (int i = 0; i < SCAN_5G_COUNT; i++) {
      uint32_t bit = 1UL << (i + 1);
      if (!(SCAN_5G_ALL & bit) || cost5g(SCAN_5G_CHANNELS[i]) != cost) continue;
      int w = lightest();
      out[w].ch5g |= bit;
      load[w] += cost;
    }
  }
}
