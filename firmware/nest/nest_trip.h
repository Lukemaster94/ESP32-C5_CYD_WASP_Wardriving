#pragma once

#include <math.h>
#include <string.h>
#include "nest_seen.h"

// Numbers of the current trip: different networks, distance and time. Lives in
// RAM and starts at power-on or with "New trip".

enum NetSecurity : uint8_t { NET_OPEN, NET_WPA2, NET_WPA3 };   // WPA2 stands for everything older too

// Counts different addresses without storing them: every address sets one bit,
// and the share of bits still free tells how many there were. Off by about 1 % up
// to 50,000 and 3 % at 100,000, for 2 KB.
template <uint32_t COUNTER_BITS>
struct Counter {
  uint8_t  bits[COUNTER_BITS / 8] = {};
  uint32_t set = 0;

  void add(const uint8_t mac[6]) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < 6; i++) h = (h ^ mac[i]) * 16777619u;
    h ^= h >> 15; h *= 0x85EBCA6Bu; h ^= h >> 13;
    uint32_t b = h % COUNTER_BITS;
    if (bits[b / 8] & (1 << b % 8)) return;
    bits[b / 8] |= 1 << b % 8;
    set++;
  }
  uint32_t count() const {
    if (set >= COUNTER_BITS) return COUNTER_BITS * 11;
    return (uint32_t)lroundf(-(float)COUNTER_BITS * logf(1.0f - (float)set / COUNTER_BITS));
  }
};

using DistinctCounter = Counter<16384>;

// Adds up the way in steps of at least STEP_M, so a parked rig does not collect
// metres from GPS noise.
struct Odometer {
  static constexpr float STEP_M  = 30.0f;
  static constexpr float MAX_MPS = 100.0f;    // faster is a GPS jump
  bool     started = false;
  float    lat = 0, lon = 0;
  uint32_t ms = 0;
  double   metres = 0;

  void move(float newLat, float newLon, uint32_t now) {
    float d = started ? SeenTable::distanceM(lat, lon, newLat, newLon) : 0;
    if (started && d < STEP_M) return;
    if (started && d <= MAX_MPS * ((now - ms) / 1000.0f + 1)) metres += d;
    started = true;
    lat = newLat; lon = newLon; ms = now;
  }
};

struct TripStats {
  uint32_t startUtc;   // 0 = no GPS time yet
  uint32_t seconds;
  uint32_t metres;
  uint32_t wifi, ble;  // different ones
  uint32_t rows;       // written to SD
  // Not kept by older versions, then detailed is false:
  bool     detailed;
  uint32_t fresh;      // WiFi never seen on any trip before
  uint32_t wifi5, open, wpa3;   // different ones, the rest is 2.4 GHz or WPA2 and older
};

// Log task:
void tripBegin();
void tripRecover();    // SD mutex held: a trip cut off by switching off goes to the list
void tripFind(const uint8_t mac[6], bool ble, bool is5g = false, NetSecurity sec = NET_WPA2);
void tripFresh();      // a network never seen before
void tripMove(double lat, double lon, float hdop, uint32_t ms, uint32_t utc);
void tripTick();       // saves the running trip once a minute

// Loop task:
TripStats tripStats();
void      tripReset();
// While paused nothing is saved, and neither time nor distance count.
void      tripPause(bool on);
bool      tripPaused();
// Ends the running trip and goes on with an earlier one, t.startUtc says which. Only
// trips whose counters are on the card, older versions did not keep them.
bool      tripCanResume(uint32_t startUtc);
void      tripResume(uint32_t startUtc);
#define TRIPS_MAX  30
int              tripsLoad();        // reads /trips.csv, -1 = card busy
const TripStats& tripAt(int i);      // newest first
void             tripsFree();        // when no trip screen is open
