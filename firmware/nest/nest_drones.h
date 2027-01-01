#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>
#include "../common/wasp_drone.h"

// Drones nearby that broadcast a Remote ID. Kept in RAM only, nothing is saved.
// The table has no Arduino dependencies.

#define DRONES_MAX      8
#define DRONE_NEAR_MS   30000      // the home screen mentions it this long
#define DRONE_KEEP_MS   600000     // heard again after that, it counts as new
#define DRONE_WAIT_MS   4000       // for id and position before the pop-up

struct Drone {
  uint8_t  mac[6];
  char     id[21];                 // "" = not received yet
  bool     hasPos, hasPilot, flying;
  float    lat, lon, pilotLat, pilotLon;
  float    heightM;                // above take-off or ground, NAN = unknown
  float    speedMps;               // NAN = unknown
  int8_t   rssi;
  uint32_t seenMs;                 // 0 = slot is free
  uint32_t firstMs;
  bool     told;                   // the pop-up was shown
};

struct DroneTable {
  Drone slot[DRONES_MAX] = {};

  static int32_t  i32(const uint8_t* p) { return (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24); }
  static uint16_t u16(const uint8_t* p) { return p[0] | p[1] << 8; }
  static bool place(const uint8_t* p, float& lat, float& lon) {
    int32_t a = i32(p), o = i32(p + 4);
    if ((!a && !o) || a > 900000000 || a < -900000000 || o > 1800000000 || o < -1800000000) return false;
    lat = (float)(a * 1e-7); lon = (float)(o * 1e-7);
    return true;
  }

  Drone* find(const uint8_t mac[6], uint32_t now) {
    Drone* target = &slot[0];
    for (Drone& d : slot) {
      if (d.seenMs && !memcmp(d.mac, mac, 6)) return &d;
      if (target->seenMs && (!d.seenMs || now - d.seenMs > now - target->seenMs)) target = &d;
    }
    *target = {};
    memcpy(target->mac, mac, 6);
    target->heightM = target->speedMps = NAN;
    target->firstMs = now;
    return target;
  }

  void message(const uint8_t mac[6], int8_t rssi, const uint8_t* m, uint32_t now) {
    int type = m[0] >> 4;
    if (type != 0 && type != 1 && type != 4) return;
    Drone& d = *find(mac, now);
    d.seenMs = now ? now : 1;
    d.rssi   = rssi;
    if (type == 0) {
      // Several ids can be sent in turn. The serial number (1) is the best one.
      int idType = m[1] >> 4;
      if (!idType || (d.id[0] && idType != 1)) return;
      int n = 0;
      if (idType <= 2) { for (; n < 20 && m[2 + n]; n++) d.id[n] = m[2 + n] > 32 && m[2 + n] < 127 ? (char)m[2 + n] : '?'; }
      else for (; n < 20; n++) d.id[n] = "0123456789ABCDEF"[n % 2 ? m[2 + n / 2] & 15 : m[2 + n / 2] >> 4];
      d.id[n] = '\0';
    } else if (type == 1) {
      int status = m[1] >> 4;
      d.flying = status == 2 || status == 3;
      d.hasPos = place(m + 5, d.lat, d.lon) || d.hasPos;
      d.speedMps = m[3] == 255 ? NAN : m[1] & 1 ? m[3] * 0.75f + 63.75f : m[3] * 0.25f;
      uint16_t h = u16(m + 17);
      d.heightM = h ? h * 0.5f - 1000.0f : NAN;
    } else {
      d.hasPilot = place(m + 2, d.pilotLat, d.pilotLon) || d.hasPilot;
    }
  }

  // A drone that nobody was told about yet. Each one comes once.
  bool news(Drone& out, uint32_t now) {
    for (Drone& d : slot) {
      if (!d.seenMs || d.told || now - d.seenMs > DRONE_NEAR_MS) continue;
      if (!(d.id[0] && d.hasPos) && now - d.firstMs < DRONE_WAIT_MS) continue;
      d.told = true;
      bool known = false;            // some send by WiFi and Bluetooth with two addresses
      for (const Drone& o : slot) known |= &o != &d && o.seenMs && o.told && d.id[0] && !strcmp(o.id, d.id);
      if (known) continue;
      out = d;
      return true;
    }
    return false;
  }

  // Newest contact first. Forgets old ones.
  int list(Drone out[DRONES_MAX], uint32_t now) {
    int n = 0;
    for (Drone& d : slot) {
      if (!d.seenMs) continue;
      if ((int32_t)(now - d.seenMs) > DRONE_KEEP_MS) { d = {}; continue; }
      int i = n++;
      for (; i > 0 && (int32_t)(d.seenMs - out[i - 1].seenMs) > 0; i--) out[i] = out[i - 1];
      out[i] = d;
    }
    return n;
  }
};

// Eight points of the compass from one place to another.
static inline const char* compass(float lat1, float lon1, float lat2, float lon2) {
  static const char* const names[] = { "N", "NE", "E", "SE", "S", "SW", "W", "NW" };
  float north = lat2 - lat1, east = (lon2 - lon1) * cosf(lat1 * 0.0174533f);
  return names[(int)lroundf(atan2f(east, north) / 0.785398f + 8) % 8];
}

void dronesPacket(const uint8_t* data, size_t len);     // log task, crc checked
int  dronesList(Drone out[DRONES_MAX]);
bool dronesNews(Drone& out);                            // one that just turned up
