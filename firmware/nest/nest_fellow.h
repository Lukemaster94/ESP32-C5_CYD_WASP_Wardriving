#pragma once

#include "nest_seen.h"

// Finds what travels with the rig, like the car's own hotspot. Being seen often
// proves nothing: at a red light that is true for the whole street. But nothing
// that stays in place is heard again and again 500 m further on.
// No Arduino dependencies.

#define FELLOW_SLOTS   512    // 20 bytes each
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

// Copies CSV text and leaves out the rows whose MAC drop(mac) wants gone. Takes
// the text in pieces of any size.
struct RowFilter {
  char   head[17];            // "AA:BB:CC:DD:EE:FF"
  int    have  = 0;
  bool   known = false, skip = false;

  // out needs room for n + sizeof(head) bytes. Returns how many were written.
  template <class Drop>
  size_t run(const uint8_t* in, size_t n, uint8_t* out, Drop drop) {
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
      char c = (char)in[i];
      if (known) {
        if (!skip) out[o++] = c;
      } else {
        head[have++] = c;
        if (have == (int)sizeof(head) || c == '\n') {
          uint8_t mac[6];
          skip = c != '\n' && parse(mac) && drop(mac);
          if (!skip) { memcpy(out + o, head, have); o += have; }
          known = true;
        }
      }
      if (c == '\n') { have = 0; known = skip = false; }
    }
    return o;
  }

  // The last line may end without a line break.
  size_t finish(uint8_t* out) {
    size_t n = known ? 0 : have;
    memcpy(out, head, n);
    have = 0; known = skip = false;
    return n;
  }

private:
  bool parse(uint8_t mac[6]) const {
    for (int i = 0; i < 17; i++) {
      char c = head[i];
      if (i % 3 == 2) { if (c != ':') return false; continue; }
      int v = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10
            : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
      if (v < 0) return false;
      mac[i / 3] = i % 3 ? mac[i / 3] << 4 | v : v;
    }
    return true;
  }
};
