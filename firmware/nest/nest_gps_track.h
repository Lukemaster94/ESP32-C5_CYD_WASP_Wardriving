#pragma once

#include <stdint.h>

// Recent GPS fixes, so a scan result can be given the position the rig had when
// the scan ran instead of the position when the packet arrived. No Arduino
// dependencies. Not thread-safe: nest_gps.cpp holds the lock.

#define GPS_TRACK_LEN      128     // about two minutes at 1 Hz, matches WASP_MAX_AGE_MS
#define GPS_TRACK_GAP_MS   5000    // never interpolate across a longer gap
#define GPS_TRACK_HOLD_MS  2500    // how far past the newest fix it still counts

struct GpsFix {
  uint32_t ms;       // millis() when the fix arrived
  uint32_t utc;      // Unix time, 0 = date not known yet
  double   lat, lon;
  float    altM;
  float    hdop;
  uint8_t  sats;
};

// Position at time ms from the newest fix alone.
static inline bool gpsHold(const GpsFix& newest, uint32_t ms, GpsFix& out) {
  uint32_t past = ms - newest.ms;
  if (past > GPS_TRACK_HOLD_MS) return false;
  out = newest;
  out.ms = ms;
  if (out.utc) out.utc += past / 1000;
  return true;
}

struct GpsTrack {
  GpsFix fix[GPS_TRACK_LEN];
  int    head  = 0;   // next slot to write
  int    count = 0;

  void add(const GpsFix& f) {
    fix[head] = f;
    head = (head + 1) % GPS_TRACK_LEN;
    if (count < GPS_TRACK_LEN) count++;
  }

  // i = 0 is the newest fix.
  const GpsFix& back(int i) const {
    return fix[(head - 1 - i + 2 * GPS_TRACK_LEN) % GPS_TRACK_LEN];
  }

  // Position at time ms. False when there was no usable fix around that time.
  bool at(uint32_t ms, GpsFix& out) const {
    if (count == 0) return false;
    if ((int32_t)(ms - back(0).ms) >= 0) return gpsHold(back(0), ms, out);
    for (int i = 1; i < count; i++) {
      const GpsFix& a = back(i);        // older
      const GpsFix& b = back(i - 1);    // newer
      if ((int32_t)(ms - a.ms) < 0) continue;
      uint32_t span = b.ms - a.ms;
      if (span == 0 || span > GPS_TRACK_GAP_MS) return false;
      double t = (double)(ms - a.ms) / span;
      double dLon = b.lon - a.lon;
      out = (t < 0.5) ? a : b;
      out.ms   = ms;
      out.lat  = a.lat + (b.lat - a.lat) * t;
      // Across the 180 degree meridian the straight line runs the wrong way round.
      if (dLon < 180.0 && dLon > -180.0) out.lon = a.lon + dLon * t;
      out.altM = a.altM + (b.altM - a.altM) * (float)t;
      out.utc  = a.utc ? a.utc + (ms - a.ms) / 1000 : 0;
      return true;
    }
    return false;   // older than the track
  }
};

// Days-from-civil (proleptic Gregorian), then seconds. Year 2000 or later.
static inline uint32_t gpsUnixTime(int y, int mo, int d, int h, int mi, int s) {
  y -= mo <= 2;
  int era = y / 400;
  int yoe = y - era * 400;
  int doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  uint32_t days = (uint32_t)(era * 146097 + doe - 719468);
  return days * 86400UL + h * 3600UL + mi * 60UL + s;
}
