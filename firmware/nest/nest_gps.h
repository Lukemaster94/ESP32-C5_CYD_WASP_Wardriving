#pragma once

#include "nest_types.h"
#include "nest_gps_track.h"

enum GpsState : uint8_t {
  GPS_ABSENT = 0,   // no valid NMEA for GPS_SILENT_MS (not connected, wrong pin or baud)
  GPS_SEARCHING,    // module talks, no current fix
  GPS_FIX,
};

struct GpsStatus {
  GpsState state;
  uint8_t  sats;
  GpsFix   last;    // only meaningful when state == GPS_FIX
};

void      gpsBegin();
GpsStatus gpsStatus();
// Position at a past millis() value. False = no fix around then: do not log 0,0.
bool      gpsFixAt(uint32_t ms, GpsFix& out);
