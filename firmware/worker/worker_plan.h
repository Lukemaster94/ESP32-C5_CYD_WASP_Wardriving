#pragma once

#include <string.h>
#include "../common/wasp_scan_cfg.h"

// Splits the chosen channels into short scans, and decides which finds are worth
// sending again. No Arduino dependencies.

// 2.4 GHz and 36-48 carry most networks and are quick to scan, so they get every
// round. 52-144 allow listening only and take three times as long, and 149-165 are
// hardly used in the EU. These take turns: each one is due every RARE_ROUNDS rounds.
#define SCAN_5G_FAST     0x0000001EUL   // 36..48
#define RARE_ROUNDS      3

struct ScanStep {
  uint16_t ch2g;
  uint32_t ch5g;
};

#define PLAN_MAX_STEPS  8

struct ScanPlan {
  ScanStep step[PLAN_MAX_STEPS];
  int      count    = 0;
  int      rareFrom = 0;     // the steps from here on belong to the channels taking turns
  int      rounds   = 1;     // until every channel had its turn

  void build(const scan_cfg_t& c) {
    fast2g = c.ch2g;
    fast5g = c.ch5g & SCAN_5G_FAST;
    rare   = c.ch5g & ~SCAN_5G_FAST;
    if (!fast2g && !fast5g) { fast5g = rare; rare = 0; }   // nothing to save time for
    int n   = __builtin_popcount(rare);
    perTurn = (n + RARE_ROUNDS - 1) / RARE_ROUNDS;
    rounds  = n ? (n + perTurn - 1) / perTurn : 1;
    pending = rare;
  }

  // Fills step[] for the next round. The Nest gets one time per step, so a step
  // should stay below half a second.
  void next() {
    count = 0;
    split(fast2g, 7, true);
    split(fast5g & SCAN_5G_FAST, 9, false);
    split(fast5g & ~SCAN_5G_FAST, 4, false);
    rareFrom = count;
    if (!pending) pending = rare;
    uint32_t turn = 0;
    for (int i = 0; pending && i < perTurn; i++) {
      uint32_t low = pending & (0u - pending);
      turn    |= low;
      pending &= ~low;
    }
    split(turn, 4, false);
  }

private:
  uint16_t fast2g = 0;
  uint32_t fast5g = 0, rare = 0, pending = 0;
  int      perTurn = 0;

  void split(uint32_t mask, int perStep, bool is2g) {
    while (mask && count < PLAN_MAX_STEPS) {
      uint32_t part = 0;
      for (int n = 0; mask && n < perStep; n++) {
        uint32_t low = mask & (0u - mask);
        part |= low;
        mask &= ~low;
      }
      step[count].ch2g = is2g ? (uint16_t)part : 0;
      step[count].ch5g = is2g ? 0 : part;
      count++;
    }
  }
};

// With few channels a round takes a fraction of a second. Sending every network
// every time would only fill the air, so it goes out again after RECENT_MS or as
// soon as it is clearly stronger.
#define RECENT_SLOTS      1024    // 12 bytes each
#define RECENT_PROBE      8
#define RECENT_MS         2000
#define RECENT_RSSI_GAIN  4       // dB

struct RecentTable {
  struct Entry { uint8_t mac[6]; int8_t rssi; bool used; uint32_t sentMs; };
  Entry slot[RECENT_SLOTS];

  void clear() { memset(slot, 0, sizeof(slot)); }

  bool worthSending(const uint8_t mac[6], int8_t rssi, uint32_t now) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < 6; i++) h = (h ^ mac[i]) * 16777619u;
    Entry* target = nullptr;
    for (int i = 0; i < RECENT_PROBE; i++) {
      Entry& e = slot[(h + i) % RECENT_SLOTS];
      if (e.used && memcmp(e.mac, mac, 6) == 0) {
        if (now - e.sentMs < RECENT_MS && rssi < e.rssi + RECENT_RSSI_GAIN) return false;
        target = &e;
        break;
      }
      // Otherwise reuse a free slot or the one that was sent longest ago.
      if (!target || (target->used && (!e.used || now - e.sentMs > now - target->sentMs))) target = &e;
    }
    memcpy(target->mac, mac, 6);
    target->rssi   = rssi;
    target->used   = true;
    target->sentMs = now;
    return true;
  }
};
