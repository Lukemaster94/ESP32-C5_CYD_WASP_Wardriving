#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>

// Decides whether a sighting is worth another CSV row: the network is new, much
// stronger than before, or the rig has moved on. Forgets old networks when full,
// which only costs an extra row. No Arduino dependencies.

#define SEEN_SLOTS       1024   // 16 bytes each
#define SEEN_PROBE       4
#define SEEN_RSSI_GAIN   6      // dB
#define SEEN_MOVED_M     50.0f

struct SeenEntry {
  uint8_t mac[6];
  int8_t  rssi;
  uint8_t used;
  float   lat, lon;
};

struct SeenTable {
  SeenEntry slot[SEEN_SLOTS];
  uint8_t   victim = 0;

  static float distanceM(float lat1, float lon1, float lat2, float lon2) {
    float dy = (lat2 - lat1) * 111320.0f;
    float dx = (lon2 - lon1) * 111320.0f * cosf(lat1 * 0.0174533f);
    return sqrtf(dx * dx + dy * dy);
  }

  bool worthLogging(const uint8_t mac[6], int8_t rssi, float lat, float lon) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < 6; i++) h = (h ^ mac[i]) * 16777619u;
    SeenEntry* target = nullptr;
    for (int i = 0; i < SEEN_PROBE; i++) {
      SeenEntry& e = slot[(h + i) % SEEN_SLOTS];
      if (!e.used) { if (!target) target = &e; continue; }
      if (memcmp(e.mac, mac, 6) != 0) continue;
      if (rssi < e.rssi + SEEN_RSSI_GAIN &&
          distanceM(e.lat, e.lon, lat, lon) < SEEN_MOVED_M) return false;
      target = &e;
      break;
    }
    if (!target) target = &slot[(h + victim++ % SEEN_PROBE) % SEEN_SLOTS];
    memcpy(target->mac, mac, 6);
    target->rssi = rssi;
    target->used = 1;
    target->lat  = lat;
    target->lon  = lon;
    return true;
  }
};
