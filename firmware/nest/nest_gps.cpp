#include "nest_gps.h"
#include <Arduino.h>

#ifdef NEST_GPS_RX

#include <TinyGPS++.h>

#define GPS_SILENT_MS  5000
#define GPS_LOG_MS     10000
#define GPS_PIN_MS     3000    // listening time per pin, the module talks once a second

static HardwareSerial gpsSerial(2);
static TinyGPSPlus    gps;
static int            rxPin = NEST_GPS_RX;   // gpsTask only, once it runs

// Shared with other tasks, guarded by gpsMux.
static portMUX_TYPE   gpsMux     = portMUX_INITIALIZER_UNLOCKED;
static GpsTrack       track;
static uint32_t       lastNmeaMs = 0;
static bool           nmeaSeen   = false;
static uint8_t        satsNow    = 0;

// RMC carries position and date together, so one RMC makes one track point.
// TinyGPS++ commits the location only from sentences that report a valid fix.
static void onRmc(uint32_t now) {
  int y = gps.date.year(), mo = gps.date.month(), d = gps.date.day();
  if (!gps.location.isUpdated() || !gps.location.isValid()) return;

  GpsFix f = {};
  f.ms   = now;
  f.lat  = gps.location.lat();
  f.lon  = gps.location.lng();
  if (f.lat == 0.0 && f.lon == 0.0) return;
  f.altM = gps.altitude.isValid()   ? (float)gps.altitude.meters() : 0.0f;
  f.hdop = gps.hdop.isValid()       ? (float)gps.hdop.hdop()       : 99.9f;
  f.sats = gps.satellites.isValid() ? (uint8_t)gps.satellites.value() : 0;
  if (gps.time.isValid() && y >= 2024 && mo >= 1 && d >= 1)
    f.utc = gpsUnixTime(y, mo, d, gps.time.hour(), gps.time.minute(), gps.time.second());

  taskENTER_CRITICAL(&gpsMux);
  track.add(f);
  taskEXIT_CRITICAL(&gpsMux);
}

static void gpsPoll() {
  while (gpsSerial.available()) {
    if (!gps.encode(gpsSerial.read())) continue;   // true = sentence with good checksum
    uint32_t now = millis();
    uint8_t sats = gps.satellites.isValid() ? (uint8_t)gps.satellites.value() : 0;
    taskENTER_CRITICAL(&gpsMux);
    lastNmeaMs = now;
    nmeaSeen   = true;
    satsNow    = sats;
    taskEXIT_CRITICAL(&gpsMux);
    if (gps.date.isUpdated()) onRmc(now);
  }
}

static void gpsLog() {
  GpsStatus s = gpsStatus();
  if (s.state == GPS_FIX)
    Serial.printf("[GPS] fix %.6f,%.6f alt=%.0fm sats=%u hdop=%.1f utc=%lu\n",
                  s.last.lat, s.last.lon, s.last.altM, s.last.sats, s.last.hdop,
                  (unsigned long)s.last.utc);
  else
    Serial.printf("[GPS] %s on IO%d, bytes=%lu checksum errors=%lu\n",
                  s.state == GPS_ABSENT ? "no data" : "searching", rxPin,
                  (unsigned long)gps.charsProcessed(), (unsigned long)gps.failedChecksum());
}

static void gpsListen(int pin) {
  gpsSerial.end();
  gpsSerial.setRxBufferSize(1024);
  gpsSerial.begin(NEST_GPS_BAUD, SERIAL_8N1, pin, -1);
  rxPin = pin;
}

// No module on this pin: try the other one. Stays put as soon as sentences arrive.
static void gpsFindPin() {
  static uint32_t pinSince = millis();
  uint32_t now = millis();
  if (gpsStatus().state != GPS_ABSENT) { pinSince = now; return; }
  if (now - pinSince < GPS_PIN_MS) return;
  gpsListen(rxPin == NEST_GPS_RX ? NEST_GPS_RX_ALT : NEST_GPS_RX);
  pinSince = now;
}

// Own task: drawing and SD access block loop() for longer than the UART can buffer.
static void gpsTask(void*) {
  uint32_t lastLog = millis();
  for (;;) {
    gpsPoll();
    gpsFindPin();
    if (millis() - lastLog >= GPS_LOG_MS) { lastLog = millis(); gpsLog(); }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

void gpsBegin() {
  gpsListen(NEST_GPS_RX);
  xTaskCreatePinnedToCore(gpsTask, "gps", 4096, NULL, 2, NULL, 1);
}

GpsStatus gpsStatus() {
  GpsStatus s = {};
  taskENTER_CRITICAL(&gpsMux);
  uint32_t now = millis();
  bool talking = nmeaSeen && now - lastNmeaMs < GPS_SILENT_MS;
  bool fixed   = track.at(now, s.last);
  s.sats = satsNow;
  taskEXIT_CRITICAL(&gpsMux);
  s.state = !talking ? GPS_ABSENT : fixed ? GPS_FIX : GPS_SEARCHING;
  return s;
}

bool gpsFixAt(uint32_t ms, GpsFix& out) {
  taskENTER_CRITICAL(&gpsMux);
  bool ok = track.at(ms, out);
  taskEXIT_CRITICAL(&gpsMux);
  return ok;
}

#else   // board without a Nest GPS

void      gpsBegin() {}
GpsStatus gpsStatus() { return {}; }
bool      gpsFixAt(uint32_t, GpsFix&) { return false; }

#endif
