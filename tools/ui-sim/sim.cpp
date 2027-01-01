// Runs the Nest screens on a PC and writes them as PPM images. The drawing code
// is the firmware's own, only the hardware is replaced. See run.sh.
#include "nest_antenna_test.h"
#include "nest_config.h"
#include "nest_display.h"
#include "nest_files.h"
#include "nest_fellow.h"
#include "nest_gfx.h"
#include "nest_gps.h"
#include "nest_memory.h"
#include "nest_home.h"
#include "nest_ignore.h"
#include "nest_known.h"
#include "nest_drones.h"
#include "nest_update.h"
#include "nest_log.h"
#include "nest_registry.h"
#include "nest_rows.h"
#include "nest_trip.h"
#include "nest_zone.h"
#include "nest_scan_cfg.h"
#include "nest_led.h"
#include "nest_setup.h"
#include "nest_touch.h"
#include "nest_ui.h"
#include "nest_upload.h"
#include "nest_upload_state.h"
#include <Arduino.h>
#include <SD.h>
#include <WiFi.h>

SerialStub Serial;
WiFiStub   WiFi;
SDStub     SD;
uint32_t   simMillis = 100000;
int        simLight  = 255;

bool              sdOk = true;
SemaphoreHandle_t sdMutex = nullptr;
WebServer         server;
LedEvent          evNestBoot, evNestHeartbeat, evNestChunk, evNestUploadAct, evNestUploadOK, evNestUploadFail, evNestNormal;
worker_entry_t    workers[MAX_WORKERS] = {};
portMUX_TYPE      gLock = 0;
char              lastWigleStr[32] = "never", lastWdgStr[32] = "never";
uint8_t           homeStatus = HOME_IDLE;
volatile bool     nestRadioFailed = false;

static bool         uploading = false;
static NestLogStats logStats  = { 0, 0, 0, 0, 0, false, UINT32_MAX };
static GpsStatus    gps       = {};

bool         isHomeUploadRunning() { return uploading; }
void         requestHomeUpload()   { uploading = true; }
MemoryLow    memoryLowest()        { return { 24310, "joining WiFi" }; }
static bool  uploadReady = false;
bool         homeUploadReady()     { return uploadReady; }
void         homeFilesChanged()    {}
void         homeUploadStage(char* out, size_t len) { snprintf(out, len, "WDGWars, 45 %%"); }
NestLogStats nestLogStats()        { return logStats; }
GpsStatus    gpsStatus()           { return gps; }
static GpsReply gpsAnswer = GPS_REPLY_NONE;
static int      gpsMode   = 0;
void         gpsSetMode(int m)     { gpsMode = m; gpsAnswer = GPS_REPLY_WAITING; }
GpsReply     gpsReply()            { return gpsAnswer; }
void         gpsSystems(char* out, size_t len) { snprintf(out, len, "GB"); }
int          gpsTxPin()            { return gps.state == GPS_ABSENT ? -1 : 27; }
static bool  knownDone = true;
bool         knownReady()          { return knownDone; }
static UpdateStage   upStage = UPD_CLOSED;
static UpdateScanner upState[MAX_WORKERS];
void          updateOpen()    { upStage = UPD_CHECKING; }
void          updateStart()   { upStage = UPD_RUNNING; }
void          updateClose()   { if (upStage != UPD_RUNNING) upStage = UPD_CLOSED; }
UpdateStage   updateStage()   { return upStage; }
bool          updateRunning() { return upStage == UPD_RUNNING; }
int           updatePercent() { return 45; }
UpdateScanner updateScanner(const uint8_t* mac) {
  for (int i = 0; i < MAX_WORKERS; i++) if (!memcmp(workers[i].mac, mac, 6)) return upState[i];
  return UPS_UNKNOWN;
}
static bool  testing = false;
void         scanTestSet(bool on)  { testing = on; }
static bool touching = false;
static int  touchX, touchY;
bool touchRead(int* x, int* y) { *x = touchX; *y = touchY; return touching; }
void touchCalibrate() {}

static scan_cfg_t   scanCfg      = { SCAN_2G_ALL, SCAN_5G_ALL, 1 };
static ScanCfgState scanCfgState = SCAN_CFG_UNKNOWN;
static bool         demoSplit = false;
static ScanMode     scanMode  = SCAN_MODE_MANUAL;
ScanMode scanModeGet() { return scanMode; }
bool scanModeSet(ScanMode m) { scanMode = m; return true; }
ScanCfgState scanCfgGet(const uint8_t* mac, scan_cfg_t& out) {
  static const scan_cfg_t split[6] = {
    { 0x3FFE, 0, 0 }, { 1 << 1 | 1 << 6 | 1 << 11, 0, 1 }, { 0, 0x3E0001E, 0 },
    { 0, 0x1E0, 0 }, { 0, 0x1FE00, 0 }, { 0, 0xE0000, 0 } };
  out = scanCfg;
  if (!demoSplit) return scanCfgState;
  for (int i = 0; i < 6; i++) if (!memcmp(workers[i].mac, mac, 6)) out = split[i];
  return mac[5] == 0x33 ? SCAN_CFG_PENDING : SCAN_CFG_APPLIED;
}
uint16_t scanRoundMs(const uint8_t*) { return 3440; }
bool scanCfgSet(const uint8_t*, const scan_cfg_t& c) { scanCfg = c; scanCfgState = SCAN_CFG_PENDING; return true; }

static int failures = 0;
static void check(bool ok, const char* what) {
  if (!ok) { failures++; printf("FAILED: %s\n", what); }
}

static void shot(const char* name) {
  refreshDisplay();
  // An incremental update has to look exactly like a full repaint.
  static uint16_t before[320][240];
  memcpy(before, tft.fb, sizeof(before));
  memset(tft.fb, 0x55, sizeof(tft.fb));
  gfxBegin(); gfxRect(0, 0, 240, 320, 0, 1); gfxEnd();
  refreshDisplay();
  check(memcmp(before, tft.fb, sizeof(before)) == 0, name);
  char path[96];
  snprintf(path, sizeof(path), "%s.ppm", name);
  FILE* f = fopen(path, "wb");
  fprintf(f, "P6 240 320 255\n");
  for (auto& row : tft.fb)
    for (uint16_t p : row) {
      fputc((p >> 11) * 255 / 31, f);
      fputc((p >> 5 & 63) * 255 / 63, f);
      fputc((p & 31) * 255 / 31, f);
    }
  fclose(f);
}

static void hold(int x, int y) {
  touching = true; touchX = x; touchY = y;
  for (int i = 0; i < 5; i++) { handleTouch(); simMillis += 10; }
}
static void release() { touching = false; handleTouch(); }
static void tap(int x, int y) { hold(x, y); release(); }

static void scanner(int i, uint8_t a, uint8_t b, int w2, int w5, int bt, int rssi) {
  worker_entry_t& w = workers[i];
  w = {};
  const uint8_t mac[6] = {0xD8, 0x3B, 0xDA, 0x10, a, b};
  memcpy(w.mac, mac, 6);
  w.lastSeenMs = w.lastSummaryMs = simMillis;
  w.nodeType = 1;
  w.rssi = rssi; w.wifi2g = w2; w.wifi5g = w5; w.wifiTotal = w2 + w5; w.bleCount = bt;
  w.cycleCount = 214;
}

static void wait(uint32_t ms, uint32_t rowsPerSecond, int silent = -1) {
  for (uint32_t t = 0; t < ms; t += 1000) {
    simMillis += 1000;
    logStats.rows += rowsPerSecond;
    for (int i = 0; i < MAX_WORKERS; i++)
      if (workers[i].lastSeenMs && i != silent) workers[i].lastSeenMs = simMillis;
    refreshDisplay();
  }
}

// The form on the phone. Fields go in like the web server hands them over.
static void form(std::map<std::string, String> fields, int code, const char* expect) {
  size_t at = server.body.find("name=k value=");
  server.args = fields;
  if (at != std::string::npos) server.args["k"] = server.body.substr(at + 13, 16);
  server.routes["/save"]();
  if (server.code != code || server.body.find(expect) == std::string::npos)
    printf("form: %d %s\n", server.code, server.body.substr(0, 1500).c_str());
  check(server.code == code && server.body.find(expect) != std::string::npos, expect);
}

static void savePage(const char* name) {
  server.routes["/"]();
  FILE* f = fopen(name, "w");
  fputs(server.body.c_str(), f);
  fclose(f);
}

static void logins() {
  const String wdg(64, 'a'), wigle = "QUlEdGVzdDpzZWNyZXQ=";      // AIDtest:secret
  SD.texts["/wasp.cfg"] = "# my rig\r\nhomeSsid=Old\nhomePsk=oldsecret1\nnestLedBoot=FFFFFF,3,50,50\nhomeSsid=Twice\napPsk=beeswarm1";
  loadConfig();
  shot("23-setup-vorher");
  server.routes["/"]();
  check(server.code == 404, "no form before setup starts");
  WiFi.found = {"FRITZ!Box 1234 AB", "It's <me> & \"you\"", "FRITZ!Box 1234 AB", "", "Vodafone-A1B2"};
  tap(120, 164);
  check(uiCurrent() == SCR_LOGINS && WiFi.scan == WIFI_SCAN_RUNNING, "setup starts with a scan");
  setupTick();
  shot("24-setup-sucht");
  WiFi.scan = 5; setupTick();
  check(WiFi.apSsid == SETUP_SSID && WiFi.apPsk == setupPassword() && WiFi.apPsk.size() == 10, "own WiFi with password");
  shot("25-setup-qr-wlan");
  WiFi.stations = 1;
  shot("26-setup-qr-seite");
  savePage("form.html");
  check(server.body.find("oldsecret1") == std::string::npos, "password stays on the Nest");
  check(server.body.find("It&#39;s &lt;me> &amp; &quot;you&quot;") != std::string::npos, "names are escaped");

  server.args = {{"ssid", "x"}, {"no_psk", "on"}, {"k", "wrong"}};
  server.routes["/save"]();
  check(server.code == 403, "foreign page is refused");
  server.routes["/"]();
  form({{"ssid", "New"}}, 400, "Enter the password");
  form({{"ssid", "New"}, {"psk", "short"}}, 400, "8 to 63");
  form({{"ssid", "New\napPsk=evil"}, {"psk", "longenough"}}, 400, "cannot be used");
  form({{"ssid", "Twice"}, {"wigle", "AIDtest"}}, 400, "Encoded for use");
  form({{"ssid", "Twice"}, {"wdg", "abc"}}, 400, "64 characters");
  check(SD.texts["/wasp.cfg"].rfind("# my rig", 0) == 0 && !strcmp(cfg.homeSsid, "Twice"), "errors change nothing");
  form({{"ssid", "Hive 2.4"}, {"psk", "honey=comb #1"}, {"wigle", " Basic " + wigle}, {"wdg", wdg + "\n"}}, 200, "Saved");
  const std::string want = "# my rig\r\nhomeSsid=Hive 2.4\nhomePsk=honey=comb #1\nnestLedBoot=FFFFFF,3,50,50\napPsk=beeswarm1\n"
                           "wigleBasicToken=" + wigle + "\nwdgwarsApiKey=" + wdg + "\n";
  check(SD.texts["/wasp.cfg"] == want && !SD.exists("/wasp.new"), "wasp.cfg rewritten");
  wasp_config_t live = cfg;
  cfg = {};
  loadConfig();
  check(!memcmp(&live, &cfg, sizeof(cfg)), "same after a restart");
  check(!strcmp(cfg.homePsk, "honey=comb #1") && !strcmp(cfg.wigleBasicToken, wigle.c_str()), "values arrive");
  shot("27-setup-gespeichert");
  simMillis += 5000; setupTick(); refreshDisplay();
  check(uiCurrent() == SCR_SETTINGS && WiFi.apSsid.empty(), "no own WiFi without apSsid");
  shot("28-setup-nachher");

  WiFi.stations = 0;
  tap(120, 164); WiFi.scan = 0; setupTick();
  String first = WiFi.apPsk;
  savePage("form2.html");
  check(server.body.find(wdg) == std::string::npos && server.body.find(wigle) == std::string::npos, "keys stay on the Nest");
  form({{"ssid", "Hive 2.4"}, {"no_wdg", "on"}}, 200, "Saved");
  check(SD.texts["/wasp.cfg"].find("wdgwars") == std::string::npos && !cfg.wdgwarsApiKey[0] && cfg.homePsk[0], "remove one key, keep the rest");
  tap(30, 24);
  check(uiCurrent() == SCR_SETTINGS && setupState() == SETUP_OFF, "back ends setup");
  tap(120, 164); WiFi.scan = 0; setupTick();
  check(WiFi.apPsk != first, "new password every time");
  simMillis += 601000; setupTick(); refreshDisplay();
  check(uiCurrent() == SCR_SETTINGS && WiFi.apSsid == cfg.apSsid, "closes by itself");
  SD.texts["/wasp.new"] = SD.texts["/wasp.cfg"]; SD.texts.erase("/wasp.cfg");
  cfg = {}; loadConfig();
  check(!strcmp(cfg.homeSsid, "Hive 2.4"), "power loss while saving");
}

static void uploadStates() {
  auto name = [](const char* from, int sent, const char* want) {
    char out[80];
    uploadName(from, sent, out, sizeof(out));
    check(!strcmp(out, want), want);
    check(uploadSentTo(want) == sent, want);
  };
  name("WASP_1.csv", 0, "WASP_1.csv");
  name("WASP_1.csv", SENT_WIGLE, "WASP_1.csv.wigle");
  name("WASP_1.csv.wigle", SENT_ALL, "WASP_1.csv.done");
  name("WASP_1.csv.wigle", SENT_WIGLE | UNSURE(SENT_WDG), "WASP_1.csv.unsure9");
  name("WASP_1.csv.unsure9", SENT_ALL, "WASP_1.csv.done");
  check(uploadBlocked(UNSURE(SENT_WDG)) == SENT_WDG && uploadBlocked(UNSURE_ALL) == SENT_ALL, "unsure blocks sending");
  check(uploadSentTo("a.csv.unsure") == -1 && uploadSentTo("a.csv.unsure3") == -1 && uploadSentTo("a.csv.unsure16") == -1, "bad unsure names");
  name("WASP_1.csv", SENT_WDG, "WASP_1.csv.wdg");
  check(uploadSentTo("WASP_1.csv.part") == -1 && uploadSentTo("notes.txt") == -1, "other files stay out");
  check(uploadAnswer("{\"success\":false,\"message\":\"x\"}", "\"success\"") == 0, "refused");
  check(uploadAnswer("1f\r\n{\"success\" : true}", "\"success\"") == 1, "accepted");
  check(uploadAnswer("OK", "\"success\"") == -1 && uploadAnswer("{\"success\":", "\"success\"") == -1, "no answer");
}

// 0.001 degrees of latitude are 111 m.
static void fellows() {
  static FellowTable t;
  const uint8_t car[6] = {2, 0, 0, 0, 0, 1}, house[6] = {2, 0, 0, 0, 0, 2}, vague[6] = {2, 0, 0, 0, 0, 3};
  uint32_t now = 0;
  for (int i = 0; i < 5000; i++) check(!t.travels(house, 50.0f, 8.0f, now += 2000, true), "standing still for hours");
  int foundAt = -1;
  for (int m = 0; m <= 3000; m += 25) {            // 25 m per sighting through a dense city
    float lat = 50.0f + m / 111320.0f;
    now += 2000;
    if (t.travels(car, lat, 8.0f, now, true) && foundAt < 0) foundAt = m;
    check(!t.travels(vague, lat, 8.0f, now, false), "vague positions do not count");
    if (m <= 600) check(!t.travels(house, lat, 8.0f, now, true), "house on the way");
    for (int k = 0; k < 40; k++) {
      uint8_t other[6] = {4, 0, (uint8_t)k, 0, (uint8_t)(m / 25), 0};
      check(!t.travels(other, lat, 8.0f, now, true), "seen once");
    }
  }
  check(foundAt >= 1500 && foundAt <= 1600, "car hotspot found after 1.5 km");
  for (int i = 0; i < 20; i++)                     // up and down the same street
    check(!t.travels(house, 50.0f + (i % 2) * 300 / 111320.0f, 8.0f, now += 60000, true), "same street again");

  const std::string head = "WigleWifi-1.6,x\r\nMAC,SSID,AuthMode,FirstSeen,Channel,Frequency,RSSI,CurrentLatitude,CurrentLongitude\r\n";
  auto row = [](const char* mac, const char* name, const char* lat) {
    return std::string(mac) + ",\"" + name + "\",[WPA2][ESS],2026-12-26 10:00:00,1,2412,-50," + lat + ",8.000000,100,5.0,WIFI,,\r\n";
  };
  const std::string keep1 = row("02:00:00:00:00:02", "a, \"\"b\"\", c", "50.100000"), keep2 = row("02:00:00:00:00:03", "", "50.200000");
  const std::string longLine(900, 'x');
  const std::string text = head + row("02:00:00:00:00:01", "car", "50.100000") + keep1 + row("02:00:00:00:00:04", "at, home", "50.000100") +
                           longLine + "\r\n" + keep2 + "02:00:00:00:00:05,cut";
  auto today = [](std::string s) {      // columns and line ends as they are today
    for (size_t i; (i = s.find(",WIFI,,\r\n")) != std::string::npos;) s.replace(i, 9, ",,,WIFI\n");
    for (size_t i; (i = s.find("\r\n")) != std::string::npos;) s.erase(i, 1);
    return s;
  };
  const std::string want = today(head + keep1) + longLine + "\r\n" + today(keep2) + "02:00:00:00:00:05,cut";
  cfg.zoneLat = 50.0f; cfg.zoneLon = 8.0f; cfg.zoneM = 300;
  for (size_t step = 1; step < 600; step += 7) {
    RowFilter rows;
    std::string got;
    auto drop = [&](const RowInfo& r) { return !memcmp(r.mac, car, 6) || inHomeZone(r.lat, r.lon); };
    auto put  = [&](const char* l, size_t n) { got.append(l, n); return true; };
    for (size_t i = 0; i < text.size(); i += step)
      rows.run((const uint8_t*)text.data() + i, min(step, text.size() - i), drop, put);
    rows.flush(drop, put);
    check(got == want, "rows of the car and from home are left out");
  }
  cfg.zoneLat = cfg.zoneLon = 0; cfg.zoneM = 0;
}

static void tripNumbers() {
  static DistinctCounter c;
  int seen = 0;
  for (int goal : { 10, 1000, 20000, 60000 }) {
    for (; seen < goal; seen++)
      for (int twice = 0; twice < 2; twice++) {
        uint8_t m[6] = { 0x10, 0x20, (uint8_t)(seen % 7), (uint8_t)(seen >> 16), (uint8_t)(seen >> 8), (uint8_t)seen };
        c.add(m);
      }
    check(abs((int)c.count() - goal) <= goal * 0.02 + 1, "different networks counted");
  }
  Odometer o;
  uint32_t t = 0;
  for (int i = 0; i < 3600; i++) o.move(50.0f + (i % 3) * 8 / 111320.0f, 8.0f, t += 1000);
  check(o.metres < 1, "parking adds nothing");
  for (int i = 0; i < 1000; i++) o.move(50.0f + i * 14 / 111320.0f, 8.0f, t += 1000);
  check(fabs(o.metres - 13986) < 150, "14 km");
  o.move(51.5f, 8.0f, t += 1000);
  check(o.metres < 14200, "GPS jump does not count");
}

static void zone() {
  cfg.dimAfterMin = 0;
  auto open = [] { tap(195, 290); tap(120, 290); };
  auto leave = [] { tap(30, 24); tap(30, 24); };
  gps.last.lat = 50.0; gps.last.lon = 8.0; gps.last.hdop = 1.2f;
  open();
  check(uiCurrent() == SCR_ZONE, "zone opens");
  gps.last.hdop = 12.0f;                       // rough fix, as indoors
  tap(45, 150); tap(120, 234);
  check(cfg.zoneM == 0, "fix too rough for 300 m");
  wait(1000, 0);
  shot("33-zone-gps-ungenau");
  tap(120, 150); tap(120, 234);
  check(cfg.zoneM == 500, "good enough for 500 m");
  tap(120, 290);
  check(cfg.zoneM == 0, "off again");
  gps.last.hdop = 1.2f;
  wait(1000, 0);
  shot("33-zone-aus");
  for (int i = 0; i < 200; i++) {
    tap(120, 234);
    check(cfg.zoneM == 500 && inHomeZone(50.0f, 8.0f) && inHomeZone(50.0f + 240 / 111320.0f, 8.0f), "home is well inside");
    check(!inHomeZone(50.0f + 760 / 111320.0f, 8.0f), "ends in time");
  }
  check(cfg.zoneLat != 50.0f, "centre is moved");
  shot("34-zone-an");
  wasp_config_t live = cfg;
  cfg.zoneM = 0; cfg.zoneLat = 0;
  loadConfig();
  check(cfg.zoneM == 500 && fabsf(cfg.zoneLat - live.zoneLat) < 0.00002f, "zone after a restart");
  cfg.dimAfterMin = 0;
  leave();
  wait(1000, 0);
  shot("35-in-der-zone");
  open(); tap(195, 150); tap(120, 290);
  check(cfg.zoneM == 0 && SD.texts["/wasp.cfg"].find("homeZone") == std::string::npos, "off");
  leave();

  tripBegin();
  tripReset(); tripTick();
  for (int i = 0; i < 2000; i++) {
    uint8_t m[6] = { 1, 2, 3, 4, (uint8_t)(i >> 8), (uint8_t)i };
    tripFind(m, i % 3 == 0, i % 5 < 2, i % 20 == 1 ? NET_OPEN : i % 4 == 1 ? NET_WPA3 : NET_WPA2);
    if (i % 3 && i % 7 == 0) tripFresh();
    tripMove(50.0 + i * 10 / 111320.0, 8.0, 1.0f, simMillis += 1000, 1798273920 + i);
  }
  for (int i = 0; i < MAX_WORKERS; i++) if (workers[i].lastSeenMs) workers[i].lastSeenMs = simMillis;
  logStats.rows += 2750; simMillis += 3000000;
  for (int i = 0; i < MAX_WORKERS; i++) if (workers[i].lastSeenMs) workers[i].lastSeenMs = simMillis;
  tap(60, 90);
  check(uiCurrent() == SCR_TRIP, "tap on the finds opens the trip");
  shot("36-fahrt");
  // Paused: the clock and the way stand still, the home screen says so.
  {
    TripStats a = tripStats();
    tap(60, 240);
    check(tripPaused(), "pause");
    shot("36a-fahrt-pause");
    for (int i = 0; i < 50; i++) tripMove(50.5 + i * 10 / 111320.0, 8.0, 1.0f, simMillis += 1000, 1798276000 + i);
    for (int i = 0; i < MAX_WORKERS; i++) if (workers[i].lastSeenMs) workers[i].lastSeenMs = simMillis;
    TripStats b = tripStats();
    check(a.seconds == b.seconds && a.metres == b.metres, "nothing counts while paused");
    tap(30, 24);
    shot("36b-start-pause");
    tap(100, 20);
    check(!tripPaused() && uiCurrent() == SCR_HOME, "tap on the title goes on");
    tripMove(50.5, 8.0, 1.0f, simMillis, 1798276050);
    check(tripStats().metres == a.metres && tripStats().seconds == a.seconds, "the gap does not count");
    tap(60, 90);
  }
  tap(40, 290);
  check(uiCurrent() == SCR_TRIP_MORE, "details open");
  shot("53-fahrt-details");
  TripStats d = tripStats();
  check(d.fresh == 190 && abs((int)d.wifi5 - 533) < 20 && abs((int)d.open - 67) < 8 && d.wpa3 > 230, "details counted");
  tap(30, 24);
  knownDone = false; shot("54-fahrt-karte-wird-gelesen"); knownDone = true;
  // Switching off loses at most the last minute.
  tripTick();
  const std::string now = SD.texts["/trip.now"];
  check(now.rfind("2026-12-26 08:", 0) == 0 && !SD.exists("/trips.csv"), "running trip is on the card");
  tripRecover();
  check(SD.exists("/trip.now") && !SD.exists("/trips.csv"), "card out and in again");
  tap(195, 240);
  check(tripStats().wifi == 0 && tripStats().rows == 0, "new trip");
  tripTick();
  check(!SD.exists("/trip.now") && SD.texts["/trips.csv"].find(now.substr(0, 19)) != std::string::npos, "finished trip is in the list");
  {
    // Going on with it: the same networks again add nothing, a new one does.
    tap(195, 290); tap(100, 80);
    shot("44a-fahrt-fortsetzen");
    TripStats old = tripAt(0);
    check(old.wifi == d.wifi && uiCurrent() == SCR_TRIP, "earlier trip on show");
    simMillis += 5000000;
    tap(180, 290);
    tripTick();
    TripStats t = tripStats();
    check(uiCurrent() == SCR_TRIP && t.startUtc == old.startUtc && t.seconds == old.seconds && t.metres == old.metres &&
          t.wifi == old.wifi && t.rows == old.rows && t.fresh == old.fresh, "earlier trip goes on");
    for (int i = 0; i < 2000; i++) { uint8_t m[6] = { 1, 2, 3, 4, (uint8_t)(i >> 8), (uint8_t)i }; tripFind(m, i % 3 == 0, i % 5 < 2); }
    check(tripStats().wifi == old.wifi && tripStats().ble == old.ble, "known networks are not counted twice");
    for (int i = 0; i < 300; i++) { uint8_t m[6] = { 9, 2, 3, 4, (uint8_t)(i >> 8), (uint8_t)i }; tripFind(m, false); }
    check(tripsLoad() == 0, "the running trip is not in the list");
    uploading = true;  simMillis += 70000; tripTick();
    check(!SD.exists("/trip.now"), "no saving during an upload");
    uploading = false; tripTick();
    check(SD.exists("/trip.now") && SD.exists("/tripcnt.now"), "saved after it");
    for (int i = 0; i < MAX_WORKERS; i++) if (workers[i].lastSeenMs) workers[i].lastSeenMs = simMillis;
    tap(195, 240); tripTick();
    check(tripsLoad() == 1 && tripAt(0).wifi > old.wifi + 250 && tripCanResume(old.startUtc), "one entry with the new numbers");
    std::string path = "/trips/" + std::to_string(old.startUtc) + ".cnt", whole = SD.texts[path];
    SD.texts[path].resize(3000);
    check(!tripCanResume(old.startUtc), "damaged counters are refused");
    tripResume(old.startUtc); tripTick();
    check(tripStats().wifi == 0 && tripStats().startUtc == 0, "a new trip instead");
    SD.texts[path] = whole;
  }
  SD.texts["/trip.now"] = "2026-12-27 17:05:00,5400,48210,3120,1822,6001\n";
  tripRecover(); tripRecover();
  SD.texts["/trip.now"] = "2026-12-27 17:05:00,5400,48210,3120,1822,6001\n";    // power cut before tidying up
  tripRecover();
  SD.texts["/trip.now"] = "2026-12-"; tripRecover();
  check(!SD.exists("/trip.now"), "damaged trip does not stay");
  tap(195, 290);
  check(uiCurrent() == SCR_TRIPS && tripsLoad() == 2, "two trips");
  shot("43-fahrten");
  tap(100, 80);
  shot("44-fahrt-frueher");
  check(tripAt(0).metres == 48210 && !tripAt(0).detailed && tripAt(1).detailed && tripAt(1).fresh == 190, "newest first, details survive");
  tap(30, 24);
  check(uiCurrent() == SCR_TRIPS, "back to the list");
  for (int i = 0; i < 100; i++) { char l[64]; snprintf(l, sizeof(l), "2027-01-01 00:%02d:%02d,60,%d,1,1,1\n", i / 60, i % 60, i + 1000); SD.texts["/trips.csv"] += l; }
  check(tripsLoad() == TRIPS_MAX && tripAt(0).metres == 1099 && tripAt(29).metres == 1070, "the last 30");
  tap(30, 24); tap(30, 24);
  check(uiCurrent() == SCR_HOME, "home from trips");
  for (int i = 0; i < 100; i++) { simMillis += 1000; tripTick(); }
  check(!SD.exists("/trip.now"), "standing still is no trip");

  wait(1000, 0);
  uploadReady = true;
  shot("45-upload-erst-heimzone");
  tap(120, 25);
  check(uiCurrent() == SCR_ZONE, "home zone comes before the upload");
  tap(30, 24);
  cfg.zoneLat = 10; cfg.zoneLon = 10; cfg.zoneM = 500;
  wait(1000, 0);
  shot("45-upload-moeglich");
  tap(120, 25);
  check(uiCurrent() == SCR_SETTINGS, "hint leads to the upload");
  cfg.zoneLat = cfg.zoneLon = 0; cfg.zoneM = 0;
  uploadReady = false;
  tap(195, 290);
  check(uiCurrent() == SCR_MORE, "more opens");
  shot("52-mehr");
  tap(60, 76);
  check(uiCurrent() == SCR_DISPLAY, "display opens");
  tap(8 + 45 + 20, 106); tap(8 + 57 * 2 + 20, 190);
  check(cfg.brightness == 2 && simLight == 28 && cfg.dimAfterMin == 5, "night brightness");
  shot("46-display");
  check(SD.texts["/wasp.cfg"].find("brightness=2\ndimAfterMin=5\n") != std::string::npos, "display settings on the card");
  sdOk = false; tap(8 + 20, 106);
  check(simLight == 8, "works without a card");
  shot("47-display-ohne-sd");
  sdOk = true; tap(8 + 45 * 4 + 20, 106);
  check(simLight == 255, "bright");
  tap(30, 24); tap(30, 24); tap(30, 24);
}

static void alarms() {
  auto idle = [](int s, int silent = -1) { for (int i = 0; i < s; i++) { wait(1000, 1, silent); dimTick(); } };
  cfg.dimAfterMin = 2; cfg.brightness = 5;
  displayWake();
  idle(125);
  check(simLight < 50, "dark again");
  tap(195, 290); tap(195, 290);
  check(uiCurrent() == SCR_SETTINGS, "in setup");
  idle(130, 2);
  shot("37-scanner-verloren");
  check(uiCurrent() == SCR_HOME, "a lost scanner brings the home screen back");
  tap(120, 25); if (uiCurrent() != SCR_HOME) check(false, "still home");
  tap(120, 25);
  shot("38-weggetippt");
  gps.state = GPS_SEARCHING;
  idle(8);
  check(simLight == 255 , "short gap is quiet");
  int changes = 0, last = simLight;
  for (int i = 0; i < 12; i++) { idle(1); changes += simLight != last; last = simLight; }
  check(changes >= 4, "blinks");
  shot("39-gps-weg");
  gps.state = GPS_FIX;
  logStats.freeMb = 12;
  idle(2);
  shot("40-sd-fast-voll");
  tap(120, 25);
  shot("41-sd-weggetippt");
  logStats.freeMb = 0;
  shot("42-sd-voll");
  logStats.freeMb = 9000;
  idle(2);
}

static void ignored() {
  auto open = [] { tap(195, 290); tap(40, 290); };
  auto leave = [] { tap(30, 24); tap(30, 24); };
  open();
  check(uiCurrent() == SCR_IGNORED, "ignored opens");
  shot("30-ignorieren-leer");
  leave();
  uint8_t m[6] = {0x5E, 0x3B, 0xDA, 0x10, 0x7C, 0};
  auto heard = [&](int id, const char* name, int rssi, bool rides = false) {
    m[5] = id; nearbySeen(m, name, rssi, rides, simMillis);
  };
  heard(1, "FRITZ!Box 1234 AB", -61); heard(2, "", -70); heard(3, "Skoda_WLAN_4711", -64, true);
  heard(3, "Skoda_WLAN_4711", -66); heard(4, "Vodafone-A1B2", -48);
  open();
  m[5] = 3;
  check(!ignoreHas(m), "nothing is ignored by itself");
  shot("31-ignorieren-auswahl");
  tap(190, 54 + 25);
  check(ignoreHas(m), "tapping ignores, riding along comes first");
  m[5] = 4; check(!ignoreHas(m), "only that one");
  shot("32-ignorieren-an");
  ignoreSaveTick();
  check(SD.texts["/ignore.csv"] == "5E:3B:DA:10:7C:03,Skoda_WLAN_4711\n", "ignore.csv");
  m[5] = 3;
  tap(190, 54 + 25);
  check(!ignoreHas(m), "allowed again");
  ignoreSaveTick();
  check(SD.texts["/ignore.csv"].empty(), "gone from the card");
  leave();
  for (int i = 0; i < 60; i++) heard(100 + i, "street", -80 + i % 30);
  IgnoreEntry all[IGNORE_MAX + NEARBY_MAX];
  int n = ignoreChoices(all);
  check(n == NEARBY_MAX && all[0].rides && all[1].rssi == -48, "crowded street keeps the rider and the strongest");
  simMillis += 61000;
  check(ignoreChoices(all) == 0, "gone after a minute");
  SD.texts["/ignore.csv"] = "bad\r\n02:00:00:00:00:09,Back, again\r\n02:00:00:00:00:0A\n";
  ignoreLoad();
  check(ignoreChoices(all) == 2 && !strcmp(all[1].name, "Back, again") && !strcmp(all[0].name, ""), "loaded");
  bool room = true;
  for (int i = 0; i < IGNORE_MAX; i++) { m[5] = i; room = ignoreSet(m, "x", true); }
  check(!room && ignoreChoices(all) == IGNORE_MAX, "a full list says so");
}

static void backlight() {
  auto idle = [](int s) { for (int i = 0; i < s; i++) { wait(1000, 1); dimTick(); } };
  displayWake();
  dimTick();
  idle(110);
  check(simLight == 255, "bright for two minutes");
  idle(15);
  check(simLight < 50, "dims");
  tap(195, 290);
  check(simLight == 255 && uiCurrent() == SCR_HOME, "first touch only lights up");
  tap(195, 290);
  check(uiCurrent() == SCR_SETTINGS, "second touch works");
  tap(30, 24);
  idle(130);
  sdOk = false; idle(17);
  check(simLight == 255, "alarm lights up");
  idle(130);
  check(simLight < 50, "and dims again");
  sdOk = true; dimTick();
  cfg.dimAfterMin = 0; dimTick(); idle(200);
  check(simLight == 255, "0 = never");
}

static void manyScanners() {
  auto setup = [](int n) {
    for (int i = 0; i < MAX_WORKERS; i++) workers[i] = {};
    for (int i = 0; i < n; i++) scanner(i, 0x20 + i * 7, 0x11 * (i % 15) + i, 8 + i * 5 % 40, 5 + i * 3 % 30, i == 0 ? 31 : 0, -45 - i);
  };
  auto forget = [] {                       // like a restart of the Nest
    for (auto& w : workers) w.lastSeenMs = 0;
    simMillis += WORKER_TIMEOUT_MS + 1000; refreshDisplay();
    tap(195, 290); tap(195, 290);
    while (cfg.scanners > 1) tap(40, 268);
    tap(30, 24); tap(30, 24);
  };
  for (int n : { 1, 2, 4, 7, 12, 13, 20, 24 }) {
    forget();
    tap(195, 290); tap(195, 290);
    while (cfg.scanners < n) tap(200, 268);
    if (n == 20) shot("55-mehr-20");
    tap(30, 24); tap(30, 24);
    setup(n - (n == 20));
    char name[40];
    snprintf(name, sizeof(name), "56-waben-%02d", n);
    shot(name);
  }
  check(SD.texts["/wasp.cfg"].find("scanners=24") != std::string::npos, "number is saved");
  tap(200, 240); check(uiCurrent() == SCR_WORKER_DETAIL, "small cells can be tapped"); tap(30, 24);
  tap(39, 290);
  shot("57-verteilung-24");
  tap(200, 292); tap(120, 120);
  check(uiCurrent() == SCR_SCAN, "scanner on page 2 opens");
  tap(30, 24); shot("58-verteilung-24-seite-2");
  tap(30, 24);

  forget(); setup(8); refreshDisplay();
  shot("59-mehr-als-erwartet");
  tap(195, 290); tap(195, 290); tap(60, 126);
  check(uiCurrent() == SCR_ANTENNAS, "antennas open");
  shot("60-antennen");
  tap(120, 282);
  check(testing && antennaState() == ANTENNA_RUNNING, "test runs");
  wait(10000, 0);
  shot("61-antennen-laeuft");
  for (int round = 0; round < 10; round++)
    for (int s = 0; s < 8; s++) {
      antennaJoin(workers[s].mac);
      for (int k = 0; k < 20; k++) {
        uint8_t m[6] = { 2, 2, 2, 2, 2, (uint8_t)k };
        int rssi = -50 - k + (s * 3 + round) % 5 - 2 - (s == 3 ? 14 : 0) - (s == 5 && k % 2 ? 9 : 0);
        if (s == 6 && k > 3) continue;     // nearly deaf
        antennaFind(workers[s].mac, m, k % 2 ? 36 : 6, rssi);
      }
    }
  wait(21000, 0);
  check(antennaState() == ANTENNA_DONE && !testing, "test ends by itself");
  shot("62-antennen-ergebnis");
  AntennaResult r;
  antennaScanner(0, r); check(r.g2.valid && abs(r.g2.db) <= 2 && abs(r.g5.db) <= 2, "good antenna");
  antennaScanner(3, r); check(r.g2.db < -11 && r.g5.db < -11, "bad cable");
  antennaScanner(5, r); check(r.g2.db > -3 && r.g5.db <= -7, "bad on 5 GHz only");
  antennaScanner(6, r); check(r.g2.db <= -15, "deaf");
  tap(200, 292); shot("63-antennen-seite-2");
  tap(30, 24);
  check(antennaState() == ANTENNA_OFF, "forgotten when leaving");
  tap(180, 76);
  check(uiCurrent() == SCR_GPS, "gps opens");
  shot("64-gps");
  tap(120, 210);
  check(gpsMode == GPS_MODE_ALL && cfg.gpsMode == 7 && SD.texts["/wasp.cfg"].find("gpsMode=7") != std::string::npos, "mode is sent and saved");
  shot("65-gps-fragt");
  gpsAnswer = GPS_REPLY_OK;     shot("66-gps-bestaetigt");
  gpsAnswer = GPS_REPLY_OTHER;  shot("67-gps-kann-nicht");
  gpsAnswer = GPS_REPLY_SILENT; shot("68-gps-stumm");
  tap(30, 24); tap(30, 24); tap(30, 24);
  check(uiCurrent() == SCR_HOME, "home");
}

static void updates() {
  tap(195, 290); tap(195, 290); tap(120, 176);
  check(uiCurrent() == SCR_UPDATE, "update opens");
  shot("70-update-prueft");
  upStage = UPD_NO_FILE;  shot("71-update-keine-datei");
  upStage = UPD_BAD_FILE; shot("72-update-falsche-datei");
  const UpdateScanner s[8] = { UPS_CURRENT, UPS_OLD, UPS_OLD, UPS_UNKNOWN, UPS_FAILED, UPS_FOREIGN, UPS_OLD, UPS_NO_ROOM };
  memcpy(upState, s, sizeof(s));
  upStage = UPD_READY; shot("73-update-bereit");
  tap(200, 236); shot("74-update-seite-2"); tap(40, 236);
  tap(120, 290);
  check(upStage == UPD_RUNNING, "update starts");
  upState[1] = UPS_LOADING; upState[2] = UPS_WAITING; upState[4] = UPS_RESTARTING;
  shot("75-update-laeuft");
  tap(30, 24); tap(30, 24); tap(30, 24);
  check(upStage == UPD_RUNNING, "goes on in the background");
  shot("76-update-start");
  upStage = UPD_CLOSED;
}

static void drones() {
  uint8_t mac[6] = { 0x60, 0x60, 0x1F, 1, 2, 3 };
  auto put32 = [](uint8_t* p, double deg) { int32_t v = (int32_t)llround(deg * 1e7); memcpy(p, &v, 4); };
  uint8_t id[25] = { 0x02, 0x12 }, pos[25] = { 0x12, 0x20 }, sys[25] = { 0x42 };
  memcpy(id + 2, "1581F5FKD229400A1B2C", 20);
  pos[3] = 48; put32(pos + 5, 50.01); put32(pos + 9, 8.01);
  uint16_t h = (uint16_t)((85 + 1000) * 2); memcpy(pos + 17, &h, 2);
  put32(sys + 2, 49.997); put32(sys + 6, 8.0);
  auto send = [&](std::initializer_list<const uint8_t*> list) {
    uint8_t buf[sizeof(drone_pkt_t) + 1] = { WASP_PKT_DRONE };
    memcpy(buf + 7, mac, 6); buf[13] = (uint8_t)-71; buf[14] = list.size();
    int i = 0;
    for (const uint8_t* m : list) memcpy(buf + DRONE_PKT_FIXED + 25 * i++, m, 25);
    dronesPacket(buf, DRONE_PKT_FIXED + 25 * i + 1);
  };
  tap(195, 290); tap(195, 290); tap(180, 126);
  check(uiCurrent() == SCR_DRONES, "drones open");
  shot("80-drohnen-keine");
  send({ id });
  Drone d[DRONES_MAX];
  check(dronesList(d) == 1 && !strcmp(d[0].id, "1581F5FKD229400A1B2C") && !d[0].hasPos, "id");
  send({ pos, sys });
  check(dronesList(d) == 1 && d[0].hasPos && d[0].flying && fabsf(d[0].lat - 50.01f) < 1e-4f && fabsf(d[0].heightM - 85) < 1 && fabsf(d[0].speedMps - 12) < 0.1f && d[0].hasPilot, "position");
  mac[5] = 4; put32(pos + 5, 0); put32(pos + 9, 0); pos[17] = pos[18] = 0; pos[3] = 255;
  send({ pos });
  check(dronesList(d) == 2, "second drone");
  shot("81-drohnen");
  // A pack as it is in a WiFi beacon, and a cut one.
  uint8_t pack[3 + 50] = { 0xF2, 25, 2 };
  memcpy(pack + 3, id, 25); memcpy(pack + 28, sys, 25);
  int got = 0;
  droneMessages(pack, sizeof(pack), [&](const uint8_t* m) { got += m[0]; });
  check(got == 0x02 + 0x42, "pack");
  got = 0;
  droneMessages(pack, 40, [&](const uint8_t*) { got++; });
  droneMessages(id, 20, [&](const uint8_t*) { got += 10; });
  check(got == 1, "cut pack");
  check(!strcmp(compass(50, 8, 51, 8), "N") && !strcmp(compass(50, 8, 50, 9), "E") && !strcmp(compass(50, 8, 49, 7), "SW") && !strcmp(compass(50, 8, 50.5f, 7), "NW"), "compass");
  tap(30, 24); tap(30, 24); tap(30, 24);
  mac[5] = 3; put32(pos + 5, 50.01); put32(pos + 9, 8.01); send({ pos });
  shot("82-drohne-start");
  tap(120, 25);
  check(uiCurrent() == SCR_DRONES, "hint leads to the drones");
  tap(30, 24);
  wait(DRONE_KEEP_MS + 1000, 0);
  check(dronesList(d) == 0, "forgotten");
  // The pop-up comes on any screen, once per drone, and goes away by itself.
  auto tick = [] { simMillis += 1000; for (int i = 0; i < MAX_WORKERS; i++) if (workers[i].lastSeenMs) workers[i].lastSeenMs = simMillis; refreshDisplay(); dimTick(); refreshDisplay(); };
  tap(195, 290);
  check(uiCurrent() == SCR_SETTINGS, "setup");
  pos[3] = 48; h = (uint16_t)((85 + 1000) * 2); memcpy(pos + 17, &h, 2);
  send({ pos });
  tick();
  tap(30, 24); check(uiCurrent() == SCR_HOME, "waits for the id first"); tap(195, 290);
  send({ id, pos, sys });
  tick();
  shot("83-drohne-popup");
  tap(60, 275);
  check(uiCurrent() == SCR_SETTINGS, "closed, the screen below is still there");
  send({ pos }); tick();
  tap(30, 24);
  check(uiCurrent() == SCR_HOME, "no second pop-up for the same drone");
  mac[5] = 9; send({ id, pos }); tick();
  tap(195, 290);
  check(uiCurrent() == SCR_SETTINGS, "same id with another address is no news");
  mac[5] = 10; id[5] = 'X'; send({ id, pos }); tick();
  tap(180, 275);
  check(uiCurrent() == SCR_DRONES, "button leads to the drones");
  tap(30, 24);
  mac[5] = 11; id[5] = 'Y'; send({ id, pos }); tick();
  for (int i = 0; i < 21; i++) tick();
  tap(195, 290);
  check(uiCurrent() == SCR_SETTINGS, "gone by itself");
  tap(30, 24);
  wait(DRONE_KEEP_MS + 1000, 0);
}

int main() {
  cfg.brightness = 5;
  uploadStates();
  fellows();
  tripNumbers();
  cfg.dimAfterMin = 2; cfg.brightness = 5; cfg.scanners = 6;
  setupRoutes();
  drawBootMsg("Reading SD card…");
  shot("00-scratch");                 // first paint
  drawBootMsg("Reading SD card…");
  // shot() shows the current screen, so save these two by hand
  auto raw = [](const char* n) {
    FILE* f = fopen(n, "wb");
    fprintf(f, "P6 240 320 255\n");
    for (auto& r : tft.fb) for (uint16_t p : r) {
      fputc((p >> 11) * 255 / 31, f); fputc((p >> 5 & 63) * 255 / 63, f); fputc((p & 31) * 255 / 31, f);
    }
    fclose(f);
  };
  raw("01-start.ppm");
  drawCalibration(20, 20, false);
  raw("02-touch.ppm");

  shot("03-wartet-gps-stumm");
  gps.state = GPS_SEARCHING;
  scanner(0, 0x3F, 0xA2, 54, 32, 21, -48);
  shot("04-gps-sucht");
  gps.state = GPS_FIX; gps.last.sats = 9; gps.last.utc = 1;
  wait(60000, 1);
  shot("05-ein-scanner");
  scanner(1, 0x41, 0x0C, 38, 27, 19, -52);
  scanner(2, 0x9B, 0xE7, 61, 40, 24, -45);
  scanner(3, 0xC2, 0x15, 47, 29, 17, -67);
  scanner(4, 0xD8, 0x6A, 52, 35, 22, -50);
  scanner(5, 0xF0, 0x33, 44, 30, 20, -78);
  logStats.rows = 12500;
  wait(65000, 5);
  shot("06-sechs-scanner");
  long before = tft.pushed;
  refreshDisplay();
  check(tft.pushed == before, "nothing changed, nothing drawn");
  hold(37, 164);
  shot("07-wabe-gedrueckt");
  release();
  check(uiCurrent() == SCR_WORKER_DETAIL, "cell opens the scanner");
  shot("08-scanner");
  tap(120, 290);
  shot("08a-kanaele");
  tap(180, 140);
  shot("08b-kanaele-5ghz");
  tap(196, 290);
  shot("08c-kanaele-5ghz-schnell");
  tap(30, 24);
  tap(180, 82);
  tap(120, 290); tap(8 + 20, 54 + 20); tap(8 + 56 + 20, 54 + 50 + 20);
  shot("08d-kanaele-24ghz");
  tap(30, 24);
  tap(70, 199);
  shot("08e-kanaele-geaendert");
  tap(120, 290);
  check(scanCfg.ch2g == (1 << 1 | 1 << 6) && __builtin_popcount(scanCfg.ch5g) == 9 && !scanCfg.ble, "settings sent");
  shot("08f-kanaele-gesendet");
  scanCfgState = SCAN_CFG_APPLIED;
  shot("08g-kanaele-bestaetigt");
  tap(70, 82); tap(70, 140);
  shot("08h-kanaele-alles-aus");
  tap(30, 24);
  check(uiCurrent() == SCR_WORKER_DETAIL, "back to scanner");
  tap(30, 24);
  demoSplit = true;
  tap(39, 290); tap(44, 75);
  check(scanMode == SCAN_MODE_MIX, "mix on");
  tap(120, 75);
  check(scanMode == SCAN_MODE_SPLIT, "split on");
  shot("08i-verteilung");
  tap(120, 104 + 35 * 2 + 16);
  shot("08j-zugeteilt");
  tap(70, 199);
  shot("08k-von-hand");
  tap(120, 290);
  check(scanMode == SCAN_MODE_MANUAL, "applying by hand ends automatic");
  demoSplit = false;
  tap(30, 24); tap(30, 24);
  check(uiCurrent() == SCR_HOME, "home again");
  wait(15000, 4, 4);
  shot("09-scanner-stockt");
  wait(25000, 4, 4);
  shot("10-scanner-weg");
  tap(140, 221);
  shot("11-scanner-weg-detail");
  tap(30, 24);
  sdOk = false; shot("12-keine-sd"); sdOk = true;

  logStats.rows = 1234567;
  workers[1].wifiTotal = 1180;
  shot("13-grosse-zahlen");

  tap(114, 290);
  shot("14-dateien-leer");
  tap(30, 24);
  auto& nest = SD.tree["A4CF12057B90"];
  nest = {{"HORNET_20261224_233012.csv.part", 40000}, {"HORNET_20261224_170501.csv", 1834211},
          {"WASP_20261223_081500.csv.done", 412000}, {"WASP_20260702_201500.csv.done", 23811000},
          {"WASP_20261220_101010.csv.wigle", 300}, {"alte_aufzeichnung_vom_testlauf.csv", 9000}};
  tap(114, 290);
  check(uiCurrent() == SCR_FILE_LIST, "single folder opens directly");
  check(fileAt(0).state == FILE_NEW || fileAt(0).state == FILE_OPEN, "states");
  shot("15-dateien");
  tap(200, 292);
  shot("16-dateien-seite-2");
  tap(40, 292);
  tap(212, 54 + 52 * 2 + 25);
  check(uiCurrent() == SCR_FILE_DELETE, "x asks first");
  shot("17-loeschen");
  size_t n = nest.size();
  tap(120, 204);
  check(nest.size() == n - 1 && uiCurrent() == SCR_FILE_LIST, "delete removes one file");
  tap(30, 24);
  check(uiCurrent() == SCR_HOME, "back to home");
  {
    auto keep = nest;
    nest = {{"WASP_20261224_170501.csv.unsure4", 1834211}, {"WASP_20261223_081500.csv.unsure9", 412000},
            {"WASP_20261220_101010.csv.unsure12", 23811000}};
    tap(114, 290);
    check(fileAt(1).state == FILE_UNSURE && fileAt(1).sent == (SENT_WIGLE | UNSURE(SENT_WDG)), "unsure states");
    shot("49-dateien-unklar");
    tap(212, 54 + 52 + 25);
    shot("50-unklar");
    tap(120, 290);
    check(uiCurrent() == SCR_FILE_LIST && nest[1].name == "WASP_20261223_081500.csv.unsure9", "keep changes nothing");
    tap(212, 54 + 52 + 25);
    tap(120, 186);
    check(uiCurrent() == SCR_FILE_LIST && nest[1].name == "WASP_20261223_081500.csv.wigle", "send again releases WDGWars only");
    tap(30, 24);
    nest = keep;
  }
  SD.tree["D83BDA103FA2"] = {{"WASP_20261201_120000.csv", 88000}};
  tap(114, 290);
  shot("18-ordner");
  tap(30, 24);

  tap(195, 290);
  shot("19-optionen-leer");
  strcpy(cfg.homeSsid, "Heimnetz"); strcpy(cfg.wigleBasicToken, "x"); strcpy(lastWigleStr, "3 files OK");
  homeStatus = HOME_OK;
  shot("20-optionen");
  tap(120, 240);
  check(uploading, "upload button");
  shot("21-upload");
  uploading = false;
  logins();
  uploading = true;
  tap(30, 24);
  shot("22-upload-start");
  uploading = false;
  // sliding off a button must not trigger it
  hold(114, 290); touchY = 100;
  for (int i = 0; i < 20; i++) { handleTouch(); simMillis += 10; }
  release();
  check(uiCurrent() == SCR_HOME, "sliding away cancels");

  cfg.dimAfterMin = 2; cfg.brightness = 5;
  backlight();
  homeStatus = HOME_ONLY_HOME; strcpy(lastWigleStr, "nothing to send"); strcpy(lastWdgStr, "nothing to send");
  tap(195, 290);
  shot("48-upload-nur-zuhause");
  tap(30, 24);
  homeStatus = HOME_UNSURE; strcpy(lastWigleStr, "no answer");
  tap(195, 290);
  shot("51-upload-unklar");
  tap(30, 24);
  strcpy(lastWigleStr, "3 files OK");
  homeStatus = HOME_PARTIAL; strcpy(lastWdgStr, "file refused");
  strcpy(cfg.wigleBasicToken, "x"); strcpy(cfg.wdgwarsApiKey, "x");
  tap(195, 290);
  shot("29-upload-teilweise");
  tap(30, 24);
  ignored();
  zone();
  alarms();
  cfg.dimAfterMin = 0;
  manyScanners();
  updates();
  drones();

  FileEntry e = {};
  char t[32];
  auto title = [&](const char* name, const char* want) {
    strcpy(e.name, name); fileTitle(e, t, sizeof(t));
    if (strcmp(t, want)) printf("%s -> %s\n", name, t);
    check(strcmp(t, want) == 0, "file title");
  };
  title("WASP_20260329_005959.csv", "2026-03-29 01:59");
  title("WASP_20260329_010000.csv", "2026-03-29 03:00");
  title("WASP_20261025_005959.csv", "2026-10-25 02:59");
  title("WASP_20261025_010000.csv", "2026-10-25 02:00");
  title("WASP_20261231_233000.csv", "2027-01-01 00:30");
  title("HORNET_20261231_233000.csv", "2027-01-01 00:30");

  remove("00-scratch.ppm");
  printf("%s\n", failures ? "screens FAILED" : "all screens OK");
  return failures != 0;
}
