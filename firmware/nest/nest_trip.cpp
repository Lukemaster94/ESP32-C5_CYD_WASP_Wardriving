#include "nest_trip.h"
#include "nest_log.h"
#include <Arduino.h>
#include <new>

#define TRIP_MAX_HDOP 5.0f

struct Trip {
  DistinctCounter wifi, ble;
  Odometer        way;
};

static Trip*         trip      = nullptr;    // only the log task changes what is inside
static uint32_t      startMs   = 0;
static uint32_t      startRows = 0;
static volatile bool resetDue  = false;

// The log task clears its own data, so nobody needs a lock for 16 KB.
static void takeReset() {
  if (!resetDue) return;
  trip->~Trip();
  new (trip) Trip();        // in place, a temporary would not fit on the stack
  resetDue = false;
}

void tripBegin() {
  trip = new (std::nothrow) Trip();
  if (!trip) Serial.println("[TRIP] no memory for the statistics");
}

void tripFind(const uint8_t mac[6], bool ble) {
  if (!trip) return;
  takeReset();
  (ble ? trip->ble : trip->wifi).add(mac);
}

void tripMove(double lat, double lon, float hdop, uint32_t ms) {
  if (!trip) return;
  takeReset();
  if (hdop <= TRIP_MAX_HDOP) trip->way.move((float)lat, (float)lon, ms);
}

TripStats tripStats() {
  TripStats s = {};
  s.ms   = millis() - startMs;
  s.rows = nestLogStats().rows - startRows;
  if (!trip || resetDue) return s;
  s.wifi   = trip->wifi.count();
  s.ble    = trip->ble.count();
  s.metres = (uint32_t)trip->way.metres;
  return s;
}

void tripReset() {
  startMs   = millis();
  startRows = nestLogStats().rows;
  resetDue  = true;
}
