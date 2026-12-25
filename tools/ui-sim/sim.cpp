// Runs the Nest screens on a PC and writes them as PPM images. The drawing code
// is the firmware's own, only the hardware is replaced. See run.sh.
#include "nest_config.h"
#include "nest_display.h"
#include "nest_files.h"
#include "nest_gfx.h"
#include "nest_gps.h"
#include "nest_home.h"
#include "nest_log.h"
#include "nest_registry.h"
#include "nest_scan_cfg.h"
#include "nest_touch.h"
#include "nest_ui.h"
#include <Arduino.h>
#include <SD.h>
#include <WiFi.h>

SerialStub Serial;
WiFiStub   WiFi;
SDStub     SD;
uint32_t   simMillis = 100000;

bool              sdOk = true;
SemaphoreHandle_t sdMutex = nullptr;
wasp_config_t     cfg = {};
worker_entry_t    workers[MAX_WORKERS] = {};
portMUX_TYPE      gLock = 0;
char              lastWigleStr[32] = "never", lastWdgStr[32] = "never";
uint8_t           homeStatus = HOME_IDLE;
volatile bool     nestRadioFailed = false;

static bool         uploading = false;
static NestLogStats logStats  = {};
static GpsStatus    gps       = {};

bool         isHomeUploadRunning() { return uploading; }
void         requestHomeUpload()   { uploading = true; }
NestLogStats nestLogStats()        { return logStats; }
GpsStatus    gpsStatus()           { return gps; }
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

int main() {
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
  nest = {{"WASP_20261224_233012.csv.part", 40000}, {"WASP_20261224_170501.csv", 1834211},
          {"WASP_20261223_081500.csv.done", 412000}, {"WASP_20260702_201500.csv.done", 23811000},
          {"WASP_20261220_101010.csv", 300}, {"alte_aufzeichnung_vom_testlauf.csv", 9000}};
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
  SD.tree["D83BDA103FA2"] = {{"WASP_20261201_120000.csv", 88000}};
  tap(114, 290);
  shot("18-ordner");
  tap(30, 24);

  tap(195, 290);
  shot("19-optionen-leer");
  strcpy(cfg.homeSsid, "Heimnetz"); strcpy(cfg.wigleBasicToken, "x"); strcpy(lastWigleStr, "3 files OK");
  homeStatus = HOME_OK;
  shot("20-optionen");
  tap(120, 208);
  check(uploading, "upload button");
  shot("21-upload");
  tap(30, 24);
  shot("22-upload-start");
  uploading = false;
  // sliding off a button must not trigger it
  hold(114, 290); touchY = 100;
  for (int i = 0; i < 20; i++) { handleTouch(); simMillis += 10; }
  release();
  check(uiCurrent() == SCR_HOME, "sliding away cancels");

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

  remove("00-scratch.ppm");
  printf("%s\n", failures ? "screens FAILED" : "all screens OK");
  return failures != 0;
}
