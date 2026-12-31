#pragma once

#include "../common/wasp_scan_cfg.h"

// Shares all channels out among n scanners so that networks are met as often as
// possible: channels with many networks go to scanners with short rounds, nearly
// empty ones are collected where they hold up little. No Arduino dependencies.

// Milliseconds per channel, from the scan steps measured on a XIAO ESP32-C5.
#define COST_2G          55
#define COST_5G_ACTIVE   40
#define COST_5G_PASSIVE  125
#define COST_STEP        40     // estimate: sending the finds after each scan step
#define SHARE_MAX        32
#define REVISIT_MAX_MS   2000   // no channel should wait longer, however empty it is
#define REVISIT_PENALTY  50

// Networks per thousand on this channel, rounded from 2500 networks of a WiGLE export, Germany.
static inline int share2g(int ch) { return ch == 1 || ch == 6 || ch == 11 ? 155 : 7; }
static inline int share5g(int ch) {
  switch (ch) {
    case 36: case 40: case 44: case 48: return 50;
    case 52:  return 34;
    case 100: return 73;
    case 104: case 108: case 112: case 116: return 17;
  }
  return ch > 149 ? 2 : 9;
}

static inline int cost5g(int ch) {
  return ch >= 52 && ch <= 144 ? COST_5G_PASSIVE : COST_5G_ACTIVE;
}

// How long networks wait for their channel on this scanner: the time between two
// visits, times the networks on the channel, summed up. Follows ScanPlan.
static inline int32_t shareWait(const scan_cfg_t& c) {
  int fastMs = 0, rareMs = 0, n2 = 0, n5 = 0, nRare = 0;
  int32_t fastNets = 0, rareNets = 0;
  for (int i = 1; i <= SCAN_2G_COUNT; i++)
    if (c.ch2g & (1U << i)) { n2++; fastMs += COST_2G; fastNets += share2g(i); }
  for (int i = 0; i < SCAN_5G_COUNT; i++) {
    uint32_t bit = 1UL << (i + 1);
    if (!(c.ch5g & bit)) continue;
    int ch = SCAN_5G_CHANNELS[i];
    if (bit & SCAN_5G_FAST) { n5++;    fastMs += cost5g(ch); fastNets += share5g(ch); }
    else                    { nRare++; rareMs += cost5g(ch); rareNets += share5g(ch); }
  }
  int rounds = 1;
  if (nRare && (n2 || n5)) {
    int perTurn = (nRare + RARE_ROUNDS - 1) / RARE_ROUNDS;
    rounds = (nRare + perTurn - 1) / perTurn;
  }
  int perRound = (nRare + rounds - 1) / rounds;
  int steps    = (n2 + 6) / 7 + (n5 ? 1 : 0) + (perRound + 3) / 4;
  int ms       = fastMs + rareMs / rounds + steps * COST_STEP;
  if (c.ble) ms = ms * 5 / 4;          // BLE takes 1 s of every 5
  int longest  = nRare ? ms * rounds : ms;
  int32_t wait = fastNets * ms + rareNets * ms * rounds;
  if (longest > REVISIT_MAX_MS) wait += (int32_t)(longest - REVISIT_MAX_MS) * REVISIT_PENALTY;
  return wait;
}

// bit 1..13: 2.4 GHz channel, from 14 on: SCAN_5G_CHANNELS
static inline void shareToggle(scan_cfg_t& c, int id) {
  if (id <= SCAN_2G_COUNT) c.ch2g ^= 1U << id;
  else                     c.ch5g ^= 1UL << (id - SCAN_2G_COUNT);
}

// Shares out ch2g among scanners 0..n2-1 and ch5g among from5..n-1. The first one
// does BLE for all. Returns the summed wait.
static inline int32_t shareSearch(scan_cfg_t* out, int n, int n2, int from5) {
  uint8_t id[SCAN_2G_COUNT + SCAN_5G_COUNT], at[SCAN_2G_COUNT + SCAN_5G_COUNT];
  int32_t wait[SHARE_MAX];
  int count = 0;
  for (int i = 1; i <= SCAN_2G_COUNT + SCAN_5G_COUNT; i++)
    if (i <= SCAN_2G_COUNT || (SCAN_5G_ALL & (1UL << (i - SCAN_2G_COUNT)))) id[count++] = i;
  for (int k = 0; k < n; k++) {
    out[k] = { 0, 0, (uint8_t)(k == 0) };
    wait[k] = 0;
  }
  auto first = [&](int c) { return id[c] <= SCAN_2G_COUNT ? 0 : from5; };
  auto last  = [&](int c) { return id[c] <= SCAN_2G_COUNT ? n2 : n; };

  // Each channel where it hurts least, then move and swap as long as that helps.
  for (int c = 0; c < count; c++) {
    int best = -1;
    int32_t bestAdd = 0;
    for (int k = first(c); k < last(c); k++) {
      scan_cfg_t t = out[k];
      shareToggle(t, id[c]);
      int32_t add = shareWait(t) - wait[k];
      if (best < 0 || add < bestAdd) { best = k; bestAdd = add; }
    }
    shareToggle(out[best], id[c]);
    wait[best] += bestAdd;
    at[c] = best;
  }
  bool better = true;
  for (int pass = 0; better && pass < 30; pass++) {
    better = false;
    for (int c = 0; c < count; c++) {
      for (int k = first(c); k < last(c); k++) {
        // d == c: just move c to k, otherwise swap it with d from there
        for (int d = c; d < count && k != at[c]; d++) {
          if (d != c && (at[d] != k || at[c] < first(d) || at[c] >= last(d))) continue;
          int from = at[c];
          scan_cfg_t a = out[from], b = out[k];
          shareToggle(a, id[c]);
          shareToggle(b, id[c]);
          if (d != c) { shareToggle(a, id[d]); shareToggle(b, id[d]); }
          int32_t wa = shareWait(a), wb = shareWait(b);
          if (wa + wb >= wait[from] + wait[k]) continue;
          out[from] = a; wait[from] = wa;
          out[k]    = b; wait[k]    = wb;
          if (d != c) at[d] = from;
          at[c] = k;
          better = true;
        }
      }
    }
  }
  // More scanners than channels: the idle ones help where the wait is longest.
  uint8_t helpers[SHARE_MAX] = {};
  for (int k = 0; k < n; k++) {
    if (out[k].ch2g || out[k].ch5g) continue;
    int from = k < n2 ? 0 : from5, to = k < n2 ? n2 : n, busy = -1;
    for (int j = from; j < to; j++) {
      if (wait[j] == 0) continue;
      if (busy < 0 || wait[j] / (1 + helpers[j]) > wait[busy] / (1 + helpers[busy])) busy = j;
    }
    if (busy < 0) continue;
    out[k].ch2g = out[busy].ch2g;
    out[k].ch5g = out[busy].ch5g;
    helpers[busy]++;
  }
  int32_t sum = 0;
  for (int k = 0; k < n; k++) sum += wait[k];
  return sum;
}

// split: every scanner stays on one band, BLE runs on a 2.4 GHz one. A single
// scanner does everything in either mode. Takes some milliseconds with many scanners.
static inline void scanShareOut(scan_cfg_t* out, int n, bool split) {
  if (n <= 0) return;
  if (n > SHARE_MAX) n = SHARE_MAX;
  if (!split || n == 1) { shareSearch(out, n, n, 0); return; }
  // Try every number of 2.4 GHz scanners and keep the best.
  int32_t best = -1;
  const int max5 = __builtin_popcount(SCAN_5G_ALL);
  for (int k = 1; k < n; k++) {
    if (n <= SCAN_2G_COUNT + max5 && (k > SCAN_2G_COUNT || n - k > max5)) continue;
    scan_cfg_t t[SHARE_MAX];
    int32_t w = shareSearch(t, n, k, k);
    if (best >= 0 && w >= best) continue;
    best = w;
    for (int i = 0; i < n; i++) out[i] = t[i];
  }
}
