#include "nest_log.h"
#include "nest_types.h"
#include "nest_config.h"
#include "nest_espnow.h"
#include "nest_fellow.h"
#include "nest_gps.h"
#include "nest_home.h"
#include "nest_ignore.h"
#include "nest_antenna_test.h"
#include "nest_gfx.h"
#include "nest_known.h"
#include "nest_scan_cfg.h"
#include "nest_sd.h"
#include "nest_seen.h"
#include "nest_trip.h"
#include "nest_drones.h"
#include "nest_update.h"
#include "nest_zone.h"
#include "../common/wasp_update.h"
#include "../common/wasp_wigle.h"
#include <Arduino.h>
#include <SD.h>
#include <SPI.h>
#include <WiFi.h>
#include <esp_mac.h>
#include <freertos/queue.h>
#include <new>

#define LOG_QUEUE_LEN    56
#define LOG_FLUSH_MS     5000
#define LOG_RETRY_MS     10000   // wait this long after an SD error
#define LOG_REPORT_MS    10000
#define SPACE_CHECK_MS   30000
#define FELLOW_MAX_HDOP  5.0f

extern bool     sdOk;
extern SPIClass sdSpi;

struct QueueItem {
  uint32_t rxMs;
  uint8_t  len;                  // 0 = answer a worker that is looking for the Nest
  uint8_t  data[WASP_ESPNOW_MAX];
};

struct WorkerSeq {
  uint8_t  mac[6];
  uint16_t bootId, seq;
  bool     used;
};

static QueueHandle_t volatile queue = nullptr;   // none while asleep
static bool          running = false;
static SeenTable*    seen  = nullptr;
static FellowTable*  fellows = nullptr;
static WorkerSeq     workerSeq[MAX_WORKERS];
static int           workerSeqNext = 0;

// Guarded by the SD mutex.
static File   logFile;
static String logPath;                 // without the .part suffix

static portMUX_TYPE statsMux = portMUX_INITIALIZER_UNLOCKED;
static NestLogStats stats    = {};
static uint32_t     sdRetryAt = 0;
static bool         sdFailed  = false;
static volatile bool newCard  = false;
static volatile bool sleepWanted = false, asleep = false;
static volatile uint32_t freeMb = UINT32_MAX;
static uint8_t      ownBssid[6];         // of the own WiFi and of HORNET-Setup, not a find

static void count(uint32_t NestLogStats::*field, uint32_t n = 1) {
  taskENTER_CRITICAL(&statsMux);
  stats.*field += n;
  taskEXIT_CRITICAL(&statsMux);
}

static String logDir() {
  uint8_t mac[6];
  char    mac12[13];
  WiFi.macAddress(mac);
  formatMac12(mac, mac12, sizeof(mac12));
  return String("/logs/") + mac12;
}

// ── File handling, SD mutex held ─────────────────────────────────────────────
static void closeLocked() {
  if (!logFile) return;
  logFile.close();
  if (!SD.rename((logPath + ".part").c_str(), logPath.c_str()))
    Serial.printf("[LOG] rename failed: %s\n", logPath.c_str());
}

// The first call after mounting can take seconds, later ones are instant.
static void checkSpaceLocked() {
  uint64_t total = SD.totalBytes();
  freeMb = total ? (uint32_t)((total - SD.usedBytes()) >> 20) : UINT32_MAX;
}

static bool openLocked(uint32_t utc) {
  if (freeMb == 0) return false;       // full: do not litter the card with empty files
  String dir = logDir();
  if (!SD.exists("/logs")) SD.mkdir("/logs");
  if (!SD.exists(dir))     SD.mkdir(dir);

  time_t t = utc;
  struct tm tm;
  gmtime_r(&t, &tm);
  char name[32];
  strftime(name, sizeof(name), "/HORNET_%Y%m%d_%H%M%S.csv", &tm);
  logPath = dir + name;
  logFile = SD.open((logPath + ".part").c_str(), FILE_WRITE);
  if (!logFile) return false;
  logFile.print("WigleWifi-1.6,appRelease=1,model=HORNET-Nest,release=1,device=HORNET-Nest,"
                "display=,board=" WASP_BOARD_NAME ",brand=Espressif,star=Sol,body=3,subBody=0\n" WIGLE_COLUMNS "\n");
  logFile.flush();
  Serial.printf("[LOG] writing %s\n", logPath.c_str());
  return true;
}

// After a power cut the last file is still called .part.
static void recoverParts() {
  String dir = logDir();
  for (int i = 0; i < 50; i++) {
    File d = SD.open(dir.c_str());
    if (!d) return;
    String found;
    while (found.isEmpty()) {
      File f = d.openNextFile();
      if (!f) break;
      if (!f.isDirectory() && String(f.name()).endsWith(".csv.part")) found = f.name();
      f.close();
    }
    d.close();
    if (found.isEmpty()) return;
    String part = dir + "/" + found;
    if (!SD.rename(part.c_str(), part.substring(0, part.length() - 5).c_str())) return;
    Serial.printf("[LOG] recovered %s\n", found.c_str());
  }
}

// ── Packet handling, log task only ───────────────────────────────────────────

// False = the packet was already handled, its acknowledgement got lost.
static bool checkSeq(const finds_hdr_t& h) {
  for (WorkerSeq& w : workerSeq) {
    if (!w.used || memcmp(w.mac, h.workerMac, 6) != 0) continue;
    if (w.bootId == h.bootId) {
      uint16_t step = h.seq - w.seq;
      if (step == 0) return false;
      if (step > 1 && step < 0x8000) count(&NestLogStats::lostPkts, step - 1);
    }
    w.bootId = h.bootId;
    w.seq    = h.seq;
    return true;
  }
  WorkerSeq& w = workerSeq[workerSeqNext++ % MAX_WORKERS];
  memcpy(w.mac, h.workerMac, 6);
  w.bootId = h.bootId;
  w.seq    = h.seq;
  w.used   = true;
  return true;
}

static void sdError() {
  sdFailed  = true;
  sdRetryAt = millis() + LOG_RETRY_MS;
  Serial.println("[LOG] SD write failed");
}

static bool writeRow(const char* line, int len, uint32_t utc) {
  if (!sdOk || sdFailed) return false;   // remountTick() brings the card back
  sdTake();
  bool ok = logFile || openLocked(utc);
  if (ok) {
    ok = logFile.write((const uint8_t*)line, len) == (size_t)len;
    if (!ok) closeLocked();
  }
  sdGive();
  if (!ok) sdError();
  return ok;
}

// The card was missing at the start, pulled out or failed: try to mount it again.
static void remountTick() {
  if ((sdOk && !sdFailed) || (int32_t)(millis() - sdRetryAt) < 0 || isHomeUploadRunning()) return;
  sdTake();
  knownClose();
  SD.end();
  bool ok = SD.begin(SD_CS, sdSpi);
  if (ok) { recoverParts(); ignoreLoad(); tripRecover(); checkSpaceLocked(); }
  sdGive();
  sdRetryAt = millis() + LOG_RETRY_MS;
  if (!ok) return;
  Serial.println("[LOG] SD card is back");
  if (!sdOk) newCard = true;
  sdOk     = true;
  sdFailed = false;
}

static NetSecurity securityOf(uint8_t auth) {
  switch ((wifi_auth_mode_t)auth) {
    case WIFI_AUTH_OPEN: return NET_OPEN;
    case WIFI_AUTH_WPA3_PSK: case WIFI_AUTH_WPA2_WPA3_PSK: case WIFI_AUTH_WPA3_ENTERPRISE:
    case WIFI_AUTH_WPA3_ENT_192: case WIFI_AUTH_WPA2_WPA3_ENTERPRISE:
    case WIFI_AUTH_WPA3_EXT_PSK: case WIFI_AUTH_WPA3_EXT_PSK_MIXED_MODE: return NET_WPA3;
    default: return NET_WPA2;
  }
}

static void handlePacket(const QueueItem& q) {
  if (q.data[0] == WASP_PKT_SCAN_STATE) { scanCfgOnState(q.data, q.len); return; }
  if (q.data[0] == WASP_PKT_INFO)  { updateOnInfo(q.data, q.len); return; }
  if (q.data[0] == WASP_PKT_DRONE) { dronesPacket(q.data, q.len); return; }
  FindsReader rd;
  if (!rd.begin(q.data, q.len, q.rxMs)) return;
  finds_hdr_t h;
  memcpy(&h, q.data, sizeof(h));
  if (!checkSeq(h)) return;

  wasp_find_t f;
  while (rd.next(f)) {
    if (!f.ble && f.channel <= 14 && f.nameLen && strcmp(f.name, cfg.homeSsid) == 0) homeWifiHeard(f.rssi, f.seenMs);
    if (!f.ble && (memcmp(f.mac, ownBssid, 6) == 0 || ignoreHas(f.mac))) continue;
    if (!f.ble) antennaFind(h.workerMac, f.mac, f.channel, f.rssi);
    GpsFix fix;
    bool located = gpsFixAt(f.seenMs, fix) && fix.utc != 0;
    if (!f.ble) {
      bool rides = located && fellows &&
                   fellows->travels(f.mac, (float)fix.lat, (float)fix.lon, f.seenMs, fix.hdop <= FELLOW_MAX_HDOP);
      nearbySeen(f.mac, f.name, f.rssi, rides, f.seenMs);
    }
    if (tripPaused()) continue;
    if (!located) { count(&NestLogStats::noFix); continue; }
    if (inHomeZone((float)fix.lat, (float)fix.lon)) continue;
    tripFind(f.mac, f.ble, f.channel > 14, securityOf(f.auth));
    if (seen && !seen->worthLogging(f.mac, f.rssi, (float)fix.lat, (float)fix.lon)) {
      count(&NestLogStats::repeats);
      continue;
    }
    if (!f.ble && knownAdd(f.mac)) tripFresh();
    char line[256];
    int n = wigleRow(line, sizeof(line) - 2, f, fix.utc, fix.lat, fix.lon, fix.altM, fix.hdop * 5.0);
    if (n <= 0 || n >= (int)sizeof(line) - 2) continue;
    line[n++] = '\n';
    count(writeRow(line, n, fix.utc) ? &NestLogStats::rows : &NestLogStats::noSd);
  }
}

// The tables only save rows and give hints, so the log works without them too.
static void tableTick() {
  gpsKeepTrack(!sleepWanted);
  if (sleepWanted) {
    if (!asleep) { sdTake(); knownClose(); sdGive(); }
    delete seen;     seen    = nullptr;
    delete fellows;  fellows = nullptr;
    if (QueueHandle_t old = queue) {
      queue = nullptr;
      delay(50);              // the WiFi task may be adding a packet right now
      vQueueDelete(old);
    }
  } else {
    if (!queue)   queue   = xQueueCreate(LOG_QUEUE_LEN, sizeof(QueueItem));
    if (!seen)    seen    = new (std::nothrow) SeenTable();
    if (!fellows) fellows = new (std::nothrow) FellowTable();
  }
  asleep = sleepWanted;
}

static void logTask(void*) {
  static QueueItem item;
  bool     moreToRead = false;     // the list of known networks is being built
  uint32_t lastFlush = 0, lastReport = 0, reported = 0, lastSpace = 0, lastMove = 0;
  for (;;) {
    if (!queue) {
      delay(100);             // asleep
    } else if (xQueueReceive(queue, &item, pdMS_TO_TICKS(moreToRead ? 10 : 500)) == pdTRUE) {
      if (item.len == 0) sendHello();
      else               handlePacket(item);
    }
    tableTick();
    scanCfgTick();
    remountTick();
    ignoreSaveTick();
    tripTick();
    // Finds come first, and so does the display: this task has the higher priority on
    // its core, without the pauses a page would take seconds to appear.
    if (!asleep && queue && uxQueueMessagesWaiting(queue) == 0 && !gfxPainting()) moreToRead = knownTick();
    uint32_t now = millis();
    if (now - lastFlush >= LOG_FLUSH_MS) {
      lastFlush = now;
      sdTake();
      if (logFile) logFile.flush();
      knownFlush();
      sdGive();
    }
    if (now - lastSpace >= SPACE_CHECK_MS && sdOk && !sdFailed) {
      lastSpace = now;
      sdTake();
      checkSpaceLocked();
      sdGive();
    }
    if (now - lastMove >= 1000) {
      lastMove = now;
      GpsStatus gps = gpsStatus();
      if (gps.state == GPS_FIX) tripMove(gps.last.lat, gps.last.lon, gps.last.hdop, now, gps.last.utc);
    }
    if (now - lastReport >= LOG_REPORT_MS) {
      lastReport = now;
      NestLogStats s = nestLogStats();
      uint32_t sum = s.rows + s.repeats + s.noFix + s.noSd + s.lostPkts;
      if (sum != reported)
        Serial.printf("[LOG] rows=%lu repeats=%lu no fix=%lu no SD=%lu lost packets=%lu\n",
                      (unsigned long)s.rows, (unsigned long)s.repeats, (unsigned long)s.noFix,
                      (unsigned long)s.noSd, (unsigned long)s.lostPkts);
      reported = sum;
    }
  }
}

// ── Public ───────────────────────────────────────────────────────────────────
void nestLogBegin() {
  esp_read_mac(ownBssid, ESP_MAC_WIFI_SOFTAP);
  if (sdOk) { sdTake(); recoverParts(); ignoreLoad(); tripRecover(); checkSpaceLocked(); sdGive(); }
  tableTick();
  if (!seen || !fellows) Serial.println("[LOG] not enough memory for the tables");
  tripBegin();
  if (!queue) { Serial.println("[LOG] ERROR: queue alloc failed"); return; }
  running = true;
  xTaskCreatePinnedToCore(logTask, "log", 6144, NULL, 2, NULL, 1);
}

void nestLogPacket(const uint8_t* data, size_t len) {
  static QueueItem item;   // WiFi task only, too big for its stack
  QueueHandle_t q = queue;
  if (!q || len == 0 || len > sizeof(item.data)) return;
  item.rxMs = millis();
  item.len  = (uint8_t)len;
  memcpy(item.data, data, len);
  // A full queue shows up as a sequence gap, so it is counted as lost.
  xQueueSend(q, &item, 0);
}

void nestLogRequestHello() {
  static QueueItem item;
  QueueHandle_t q = queue;
  if (!q) return;
  item.len = 0;
  xQueueSend(q, &item, 0);
}

void nestLogClose() {
  sdTake();
  closeLocked();
  sdGive();
}

void nestLogSleep(bool on) {
  sleepWanted = on;
  for (int i = 0; running && asleep != on && i < 200; i++) delay(10);
}

bool nestLogNewCard() {
  if (!newCard) return false;
  newCard = false;
  return true;
}

NestLogStats nestLogStats() {
  taskENTER_CRITICAL(&statsMux);
  NestLogStats s = stats;
  taskEXIT_CRITICAL(&statsMux);
  s.sdFailed = sdFailed;
  s.freeMb   = freeMb;
  return s;
}
