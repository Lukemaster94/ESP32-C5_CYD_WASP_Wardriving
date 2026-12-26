#pragma once

#include "nest_seen.h"

// Finds what travels with the rig, like the car's own hotspot. Being seen often
// proves nothing: at a red light that is true for the whole street. But nothing
// that stays in place is heard again and again 500 m further on.
// No Arduino dependencies.

#define FELLOW_SLOTS   256    // 20 bytes each
#define FELLOW_PROBE   8
#define FELLOW_HOP_M   500.0f // farther than a normal network reaches
#define FELLOW_HOPS    3

struct FellowTable {
  struct Entry { uint8_t mac[6]; uint8_t used, hops; float lat, lon; uint32_t seenMs; };
  Entry slot[FELLOW_SLOTS] = {};

  // Call for every sighting. True = it has come along for FELLOW_HOPS hops.
  // goodFix false: the position is too vague to count a hop.
  bool travels(const uint8_t mac[6], float lat, float lon, uint32_t now, bool goodFix) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < 6; i++) h = (h ^ mac[i]) * 16777619u;
    Entry* oldest = nullptr;
    for (int i = 0; i < FELLOW_PROBE; i++) {
      Entry& e = slot[(h + i) % FELLOW_SLOTS];
      if (e.used && memcmp(e.mac, mac, 6) == 0) {
        e.seenMs = now;
        if (goodFix && e.hops < FELLOW_HOPS &&
            SeenTable::distanceM(e.lat, e.lon, lat, lon) >= FELLOW_HOP_M) {
          e.hops++;
          e.lat = lat;
          e.lon = lon;
        }
        return e.hops >= FELLOW_HOPS;
      }
      // A fellow is heard all the time, so the one unheard for longest can go.
      if (!oldest || (oldest->used && (!e.used || now - e.seenMs > now - oldest->seenMs))) oldest = &e;
    }
    if (!goodFix) return false;
    memcpy(oldest->mac, mac, 6);
    oldest->used   = 1;
    oldest->hops   = 0;
    oldest->lat    = lat;
    oldest->lon    = lon;
    oldest->seenMs = now;
    return false;
  }
};
