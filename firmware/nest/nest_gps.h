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

// Satellite systems as in the module's PCAS04 command, 0 = leave it as it is.
#define GPS_MODE_BEIDOU   3    // GPS + BeiDou, how the ATGM336H is delivered
#define GPS_MODE_GLONASS  5    // GPS + GLONASS
#define GPS_MODE_ALL      7    // not every module can do all three

enum GpsReply : uint8_t {
  GPS_REPLY_NONE = 0,  // nothing was sent
  GPS_REPLY_WAITING,
  GPS_REPLY_OK,        // the module says that it uses these systems
  GPS_REPLY_OTHER,     // it answered with other systems, see gpsSystems()
  GPS_REPLY_SILENT,    // no answer, probably no wire to its RX
};

// Tells the module which systems to use, now and after every start.
void      gpsSetMode(int mode);
GpsReply  gpsReply();
void      gpsSystems(char* out, size_t len);   // as reported by the module, "" = never
int       gpsTxPin();                          // where its RX belongs, -1 = no module heard yet

void      gpsBegin();
GpsStatus gpsStatus();
// Position at a past millis() value. False = no fix around then: do not log 0,0.
bool      gpsFixAt(uint32_t ms, GpsFix& out);
// The past positions take 5 kB that an upload needs. Log task, and before it starts.
void      gpsKeepTrack(bool on);
