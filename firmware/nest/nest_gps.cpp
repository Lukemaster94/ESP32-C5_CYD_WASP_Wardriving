#include "nest_gps.h"
#include <Arduino.h>

#ifdef NEST_GPS_RX

#include <TinyGPS++.h>
#include <new>

#define GPS_SILENT_MS  5000
#define GPS_LOG_MS     10000
#define GPS_REPLY_MS   3000    // per try
#define GPS_TRIES      3
#define GPS_PIN_MS     3000    // listening time per pin, the module talks once a second

static HardwareSerial gpsSerial(2);
static TinyGPSPlus    gps;
static int            rxPin = NEST_GPS_RX;   // gpsTask only, once it runs

// Choosing the satellite systems. wantedMode is set by the loop task, the rest
// belongs to gpsTask.
static volatile int      wantedMode = 0;
static volatile bool     modeDue    = false;
static volatile GpsReply reply      = GPS_REPLY_NONE;
static bool              txOn       = false;
static uint32_t          askedMs    = 0;
static int               tries      = 0;
static char              line[84];
static size_t            lineLen    = 0;

// Shared with other tasks, guarded by gpsMux.
static char              systems[8] = "";      // letters of the module: G, B, R
static portMUX_TYPE   gpsMux     = portMUX_INITIALIZER_UNLOCKED;
static GpsTrack*      track      = nullptr;   // none during an upload
static GpsFix         newest     = {};
static bool           anyFix     = false;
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
  if (track) track->add(f);
  newest = f;
  anyFix = true;
  taskEXIT_CRITICAL(&gpsMux);
}

static int otherPin() { return rxPin == NEST_GPS_RX ? NEST_GPS_RX_ALT : NEST_GPS_RX; }

static void gpsSend(const char* body) {
  uint8_t sum = 0;
  for (const char* p = body; *p; p++) sum ^= (uint8_t)*p;
  gpsSerial.printf("$%s*%02X\r\n", body, sum);
}

// The module answers PCAS06,2 with $GPTXT,01,01,02,MO=GB*77. It sends other TXT
// lines by itself, so only MO= counts.
static void onLine() {
  const char* mo = strncmp(line + 3, "TXT,", 4) == 0 ? strstr(line, "MO=") : nullptr;
  if (!mo) return;
  mo += 3;
  char got[sizeof(systems)] = "";
  size_t n = strcspn(mo, "*, ");
  if (n == 0 || n >= sizeof(got)) return;
  memcpy(got, mo, n);
  taskENTER_CRITICAL(&gpsMux);
  memcpy(systems, got, sizeof(systems));
  taskEXIT_CRITICAL(&gpsMux);
  int mode = wantedMode;
  bool ok = strchr(got, 'G') && !!strchr(got, 'B') == !!(mode & 2) && !!strchr(got, 'R') == !!(mode & 4);
  reply = ok ? GPS_REPLY_OK : GPS_REPLY_OTHER;
  Serial.printf("[GPS] module uses %s\n", got);
}

// Loop of gpsTask: sends the wanted mode, then asks what the module made of it.
static void gpsModeTick() {
  if (gpsStatus().state == GPS_ABSENT) { if (reply != GPS_REPLY_NONE) modeDue = true; return; }
  uint32_t now = millis();
  if (modeDue) {
    modeDue = false;
    tries   = 0;
    reply   = GPS_REPLY_WAITING;
  } else if (reply != GPS_REPLY_WAITING || now - askedMs < GPS_REPLY_MS) {
    return;
  }
  if (tries++ >= GPS_TRIES) {
    reply = GPS_REPLY_SILENT;
    Serial.printf("[GPS] no answer, is the module's RX on IO%d?\n", otherPin());
    return;
  }
  if (!txOn) { gpsSerial.setPins(rxPin, otherPin()); txOn = true; }
  char cmd[16];
  snprintf(cmd, sizeof(cmd), "PCAS04,%d", wantedMode);
  gpsSend(cmd);
  gpsSend("PCAS06,2");
  askedMs = now;
}

static void gpsPoll() {
  while (gpsSerial.available()) {
    char c = (char)gpsSerial.read();
    if (c == '$') lineLen = 0;
    if (c == '\n') { line[lineLen] = '\0'; if (lineLen > 10) onLine(); lineLen = 0; }
    else if (lineLen < sizeof(line) - 1) line[lineLen++] = c;
    if (!gps.encode(c)) continue;   // true = sentence with good checksum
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
  txOn  = false;
}

// No module on this pin: try the other one. Stays put as soon as sentences arrive.
static void gpsFindPin() {
  static uint32_t pinSince = millis();
  uint32_t now = millis();
  if (gpsStatus().state != GPS_ABSENT) { pinSince = now; return; }
  if (now - pinSince < GPS_PIN_MS) return;
  gpsListen(otherPin());
  pinSince = now;
}

// Own task: drawing and SD access block loop() for longer than the UART can buffer.
static void gpsTask(void*) {
  uint32_t lastLog = millis();
  for (;;) {
    gpsPoll();
    gpsFindPin();
    gpsModeTick();
    if (millis() - lastLog >= GPS_LOG_MS) { lastLog = millis(); gpsLog(); }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

void gpsBegin() {
  gpsListen(NEST_GPS_RX);
  xTaskCreatePinnedToCore(gpsTask, "gps", 4096, NULL, 2, NULL, 1);
}

void gpsSetMode(int mode) {
  wantedMode = mode;
  modeDue    = mode != 0;
  if (modeDue) reply = GPS_REPLY_WAITING;
}

GpsReply gpsReply() { return reply; }

void gpsSystems(char* out, size_t len) {
  taskENTER_CRITICAL(&gpsMux);
  strlcpy(out, systems, len);
  taskEXIT_CRITICAL(&gpsMux);
}

int gpsTxPin() { return gpsStatus().state == GPS_ABSENT ? -1 : otherPin(); }

GpsStatus gpsStatus() {
  GpsStatus s = {};
  taskENTER_CRITICAL(&gpsMux);
  uint32_t now = millis();
  bool talking = nmeaSeen && now - lastNmeaMs < GPS_SILENT_MS;
  bool fixed   = anyFix && gpsHold(newest, now, s.last);
  s.sats = satsNow;
  taskEXIT_CRITICAL(&gpsMux);
  s.state = !talking ? GPS_ABSENT : fixed ? GPS_FIX : GPS_SEARCHING;
  return s;
}

bool gpsFixAt(uint32_t ms, GpsFix& out) {
  taskENTER_CRITICAL(&gpsMux);
  bool ok = track && track->at(ms, out);
  taskEXIT_CRITICAL(&gpsMux);
  return ok;
}

void gpsKeepTrack(bool on) {
  if (on == (track != nullptr)) return;          // only the caller changes it
  GpsTrack* next = on ? new (std::nothrow) GpsTrack() : nullptr;
  taskENTER_CRITICAL(&gpsMux);
  GpsTrack* old = track;
  track = next;
  taskEXIT_CRITICAL(&gpsMux);
  delete old;
}

#else   // board without a Nest GPS

void      gpsBegin() {}
void      gpsSetMode(int) {}
GpsReply  gpsReply() { return GPS_REPLY_NONE; }
void      gpsSystems(char* out, size_t len) { if (len) out[0] = 0; }
int       gpsTxPin() { return -1; }
GpsStatus gpsStatus() { return {}; }
bool      gpsFixAt(uint32_t, GpsFix&) { return false; }
void      gpsKeepTrack(bool) {}

#endif
