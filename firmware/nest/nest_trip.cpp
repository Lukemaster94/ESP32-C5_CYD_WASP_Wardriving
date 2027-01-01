#include "nest_trip.h"
#include "nest_gps_track.h"
#include "nest_home.h"
#include "nest_log.h"
#include "nest_sd.h"
#include <Arduino.h>
#include <SD.h>
#include <time.h>
#include <new>

#define TRIP_MAX_HDOP  5.0f
#define TRIP_MIN_M     200       // shorter is a test on the desk
#define TRIP_SAVE_MS   60000
#define TRIPS_PATH     "/trips.csv"
#define NOW_PATH       "/trip.now"    // the running trip, one line like in trips.csv
#define NOW_TEMP       "/trip.new"
// The counters themselves, so that a trip can go on later without counting networks
// twice. About 6 kB, in COUNTERS_DIR under the start time of the trip.
#define COUNTERS_DIR   "/trips"
#define COUNTERS_NOW   "/tripcnt.now"
#define COUNTERS_TEMP  "/tripcnt.new"

extern bool sdOk;

struct Trip {
  DistinctCounter wifi, ble;
  Counter<8192>   wifi5;
  Counter<4096>   open, wpa3;
  uint32_t        fresh = 0;
  Odometer        way;
};

static Trip*             trip      = nullptr;   // only the log task changes what is inside
static volatile uint32_t startMs   = 0;
static volatile uint32_t startRows = 0;
static volatile uint32_t startUtc  = 0;
static volatile bool     resetDue  = false;
static volatile uint32_t resumeUtc = 0;         // with resetDue: go on with this earlier trip
static volatile bool     paused    = false;
static volatile uint32_t pausedMs  = 0;
static volatile bool     gap       = false;     // the way since the last point does not count
static volatile bool     saveDue   = false;
static uint32_t          savedMs   = 0;

static TripStats* list = nullptr;     // loop task only, ring, only while a trip screen is open
static int       listNext = 0, listLen = 0;

static TripStats current() {
  TripStats s = {};
  s.startUtc = startUtc;
  s.seconds  = ((paused ? pausedMs : millis()) - startMs) / 1000;
  s.rows     = nestLogStats().rows - startRows;
  if (!trip) return s;
  s.wifi   = trip->wifi.count();
  s.ble    = trip->ble.count();
  s.metres = (uint32_t)trip->way.metres;
  s.detailed = true;
  s.fresh  = trip->fresh;
  s.wifi5  = min(trip->wifi5.count(), s.wifi);     // estimates, so keep the sums sane
  s.open   = min(trip->open.count(), s.wifi);
  s.wpa3   = min(trip->wpa3.count(), s.wifi - s.open);
  return s;
}

// ── One line per trip ────────────────────────────────────────────────────────
static String toLine(const TripStats& t) {
  char line[160], when[24];
  time_t utc = t.startUtc;
  struct tm tm;
  gmtime_r(&utc, &tm);
  strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", &tm);
  snprintf(line, sizeof(line), "%s,%lu,%lu,%lu,%lu,%lu", when, (unsigned long)t.seconds,
           (unsigned long)t.metres, (unsigned long)t.wifi, (unsigned long)t.ble, (unsigned long)t.rows);
  size_t n = strlen(line);
  if (t.detailed) snprintf(line + n, sizeof(line) - n, ",%lu,%lu,%lu,%lu", (unsigned long)t.fresh,
                           (unsigned long)t.wifi5, (unsigned long)t.open, (unsigned long)t.wpa3);
  return String(line) + "\n";
}

static bool fromLine(const String& line, TripStats& t) {
  int y, mo, d, h, mi, s;
  unsigned long v[9] = {};
  int got = sscanf(line.c_str(), "%4d-%2d-%2d %2d:%2d:%2d,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu", &y, &mo, &d, &h, &mi, &s,
             &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8]);
  if (got < 11) return false;
  t = { gpsUnixTime(y, mo, d, h, mi, s), (uint32_t)v[0], (uint32_t)v[1], (uint32_t)v[2], (uint32_t)v[3], (uint32_t)v[4],
        got == 15, (uint32_t)v[5], (uint32_t)v[6], (uint32_t)v[7], (uint32_t)v[8] };
  return true;
}

static bool worthKeeping(const TripStats& t) { return t.startUtc && t.metres >= TRIP_MIN_M; }

// SD mutex held.
static bool appendLocked(const TripStats& t) {
  bool fresh = !SD.exists(TRIPS_PATH);
  File f = SD.open(TRIPS_PATH, FILE_APPEND);
  if (!f) return false;
  if (fresh) f.print(String("start_utc,seconds,metres,wifi,bluetooth,finds,new_wifi,wifi_5ghz,open,wpa3\n"));
  String line = toLine(t);
  bool ok = f.print(line) == line.length();
  f.close();
  return ok;
}

struct CountersHead {
  char     magic[8];
  uint32_t size, startUtc, seconds, rows;
};
static const char COUNTERS_MAGIC[8] = "HTRIP1";

static String countersPath(uint32_t utc) { return String(COUNTERS_DIR "/") + String((unsigned long)utc) + ".cnt"; }

// SD mutex held, like the next ones.
static bool saveCounters(const TripStats& t) {
  if (!trip) return false;
  CountersHead h = { {}, sizeof(Trip), t.startUtc, t.seconds, t.rows };
  memcpy(h.magic, COUNTERS_MAGIC, sizeof(h.magic));
  File f = SD.open(COUNTERS_TEMP, FILE_WRITE);
  bool ok = f && f.write((const uint8_t*)&h, sizeof(h)) == sizeof(h) &&
            f.write((const uint8_t*)trip, sizeof(Trip)) == sizeof(Trip);
  if (f) f.close();
  if (!ok) return false;
  SD.remove(COUNTERS_NOW);
  return SD.rename(COUNTERS_TEMP, COUNTERS_NOW);
}

static bool readHead(File& f, CountersHead& h, uint32_t utc) {
  return f && f.read((uint8_t*)&h, sizeof(h)) == sizeof(h) && memcmp(h.magic, COUNTERS_MAGIC, sizeof(h.magic)) == 0 &&
         h.size == sizeof(Trip) && h.startUtc == utc && f.size() == sizeof(h) + sizeof(Trip);
}

static bool countersFit(const char* path, uint32_t utc) {
  if (!SD.exists(path)) return false;
  File f = SD.open(path);
  CountersHead h;
  bool ok = readHead(f, h, utc);
  if (f) f.close();
  return ok;
}

// The trip is over: its counters move to the folder.
static void keepCounters(uint32_t utc) {
  const char* from = countersFit(COUNTERS_NOW, utc) ? COUNTERS_NOW : COUNTERS_TEMP;
  if (countersFit(from, utc)) {
    String to = countersPath(utc);
    if (!SD.exists(COUNTERS_DIR)) SD.mkdir(COUNTERS_DIR);
    SD.remove(to.c_str());
    SD.rename(from, to.c_str());
  }
  SD.remove(COUNTERS_NOW);
  SD.remove(COUNTERS_TEMP);
}

// Fills the empty trip with an earlier one. Its line in trips.csv stays until the
// trip is over again, then the later line counts.
static bool loadCounters(uint32_t utc) {
  File f = SD.open(countersPath(utc).c_str());
  CountersHead h;
  bool ok = trip && readHead(f, h, utc) && f.read((uint8_t*)trip, sizeof(Trip)) == sizeof(Trip);
  if (f) f.close();
  if (!ok) return false;
  startMs   = millis() - h.seconds * 1000;
  startRows = nestLogStats().rows - h.rows;
  startUtc  = utc;
  gap       = true;
  return true;
}

void tripRecover() {
  const char* path = SD.exists(NOW_PATH) ? NOW_PATH : NOW_TEMP;
  if (!SD.exists(path)) return;
  File f = SD.open(path);
  if (!f) return;
  TripStats t;
  bool ok = f.available() && fromLine(f.readStringUntil('\n'), t);
  f.close();
  if (ok && t.startUtc == startUtc) return;        // the card was only out for a moment
  if (ok && !appendLocked(t)) return;
  if (ok) keepCounters(t.startUtc);
  SD.remove(NOW_PATH);
  SD.remove(NOW_TEMP);
}

// ── Log task ─────────────────────────────────────────────────────────────────
void tripBegin() {
  trip = new (std::nothrow) Trip();
  if (!trip) Serial.println("[TRIP] no memory for the statistics");
}

void tripFind(const uint8_t mac[6], bool ble, bool is5g, NetSecurity sec) {
  if (!trip) return;
  if (ble) { trip->ble.add(mac); return; }
  trip->wifi.add(mac);
  if (is5g)            trip->wifi5.add(mac);
  if (sec == NET_OPEN) trip->open.add(mac);
  if (sec == NET_WPA3) trip->wpa3.add(mac);
}

void tripFresh() { if (trip) trip->fresh++; }

void tripMove(double lat, double lon, float hdop, uint32_t ms, uint32_t utc) {
  if (paused) return;
  if (!startUtc && utc) startUtc = utc - (ms - startMs) / 1000;
  if (gap && trip) { trip->way.started = false; gap = false; }
  if (trip && hdop <= TRIP_MAX_HDOP) trip->way.move((float)lat, (float)lon, ms);
}

void tripTick() {
  if (isHomeUploadRunning()) return;     // it needs the memory, and the card all the time
  bool reset = resetDue;
  if (!reset && !saveDue && millis() - savedMs < TRIP_SAVE_MS) return;
  saveDue = false;
  savedMs = millis();
  TripStats t = current();
  if (sdOk && worthKeeping(t) && !nestLogStats().sdFailed) {
    sdTake();
    if (reset) {
      if (appendLocked(t)) {
        saveCounters(t);
        keepCounters(t.startUtc);
        SD.remove(NOW_PATH);
        SD.remove(NOW_TEMP);
      }
    } else {
      saveCounters(t);
      String line = toLine(t);
      File f = SD.open(NOW_TEMP, FILE_WRITE);
      bool ok = f && f.print(line) == line.length();
      if (f) f.close();
      if (ok) { SD.remove(NOW_PATH); SD.rename(NOW_TEMP, NOW_PATH); }
    }
    sdGive();
  }
  if (!reset) return;
  auto empty = [] { if (trip) { trip->~Trip(); new (trip) Trip(); } };   // in place, a temporary is too big for the stack
  empty();
  startMs   = millis();
  startRows = nestLogStats().rows;
  startUtc  = 0;
  paused    = false;
  gap       = false;
  if (uint32_t utc = resumeUtc) {
    sdTake();
    bool ok = loadCounters(utc);
    sdGive();
    if (!ok) empty();
    Serial.printf("[TRIP] going on with an earlier trip: %s\n", ok ? "OK" : "FAILED, new trip instead");
  }
  resumeUtc = 0;
  resetDue  = false;
}

// ── Loop task ────────────────────────────────────────────────────────────────
TripStats tripStats() { return resetDue ? TripStats{} : current(); }
void      tripReset() { resetDue = true; }
bool      tripPaused() { return paused && !resetDue; }

void tripPause(bool on) {
  if (resetDue || paused == on) return;
  if (on) {
    pausedMs = millis();
    paused   = true;
    saveDue  = true;              // the ignition may go off next
  } else {
    startMs += millis() - pausedMs;
    gap      = true;
    paused   = false;
  }
}

bool tripCanResume(uint32_t utc) {
  if (!trip || !sdOk || xSemaphoreTake(sdMutex, pdMS_TO_TICKS(1500)) != pdTRUE) return false;
  bool ok = countersFit(countersPath(utc).c_str(), utc);
  sdGive();
  return ok;
}

void tripResume(uint32_t utc) {
  if (resetDue) return;
  resumeUtc = utc;
  resetDue  = true;
}

void tripsFree() {
  delete[] list;
  list = nullptr;
  listNext = listLen = 0;
}

int tripsLoad() {
  listNext = listLen = 0;
  if (!sdOk) return 0;
  if (!list) list = new (std::nothrow) TripStats[TRIPS_MAX];
  if (!list) return -1;
  if (xSemaphoreTake(sdMutex, pdMS_TO_TICKS(1500)) != pdTRUE) return -1;
  if (SD.exists(TRIPS_PATH)) {
    File f = SD.open(TRIPS_PATH);
    while (f && f.available()) {
      TripStats t;
      if (!fromLine(f.readStringUntil('\n'), t)) continue;
      if (t.startUtc == startUtc) continue;        // it is running again
      // The same trip twice: it went on later, or the power went away while tidying up.
      bool again = false;
      for (int i = 0; i < listLen && !again; i++) if (list[i].startUtc == t.startUtc) { list[i] = t; again = true; }
      if (again) continue;
      list[listNext] = t;
      listNext = (listNext + 1) % TRIPS_MAX;
      if (listLen < TRIPS_MAX) listLen++;
    }
    if (f) f.close();
  }
  sdGive();
  return listLen;
}

const TripStats& tripAt(int i) {
  static const TripStats none = {};
  if (!list) return none;
  return list[(listNext + 2 * TRIPS_MAX - 1 - i) % TRIPS_MAX];
}
