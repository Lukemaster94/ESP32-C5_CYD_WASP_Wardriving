#include "nest_update.h"
#include "nest_espnow.h"
#include "nest_home.h"
#include "nest_registry.h"
#include "nest_sd.h"
#include "nest_setup.h"
#include "nest_upload.h"
#include "../common/wasp_update.h"
#include <Arduino.h>
#include <Preferences.h>
#include <SD.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <mbedtls/sha256.h>

#define HASH_STEP       4096
#define CHUNK           2048
#define OFFER_MS        45000     // the scanner asks every 5 s, but joining can take a while
#define LOAD_STALL_MS   20000
#define RESTART_MS      90000
#define CHIP_ESP32_C5   23

extern bool sdOk;

struct Known {
  bool     used, canUpdate, paired, foreign;
  uint8_t  mac[6];
  uint32_t nonce, seenMs;
  uint8_t  build[UPDATE_BUILD_LEN];
  uint8_t  error;
  bool     waiting, failed;
};

static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;     // guards known, target, stage
static Known        known[MAX_WORKERS];
static uint8_t      key[UPDATE_KEY_LEN];
static bool         keyOk   = false;
static volatile UpdateStage stage = UPD_CLOSED;

static uint32_t     fileSize = 0, hashed = 0;
static uint8_t      fileSha[32];
static uint8_t      fileBuild[UPDATE_BUILD_LEN];
static mbedtls_sha256_context sha;
static bool         shaOpen = false;

static volatile int           target = -1;                  // index in known
static volatile UpdateScanner phase  = UPS_WAITING;
static volatile uint32_t      phaseMs = 0;
static volatile uint32_t      served  = 0;

void updateBegin() {
  Preferences prefs;
  if (!prefs.begin(UPDATE_NVS, false)) return;
  keyOk = prefs.getBytes("key", key, sizeof(key)) == sizeof(key);
  if (!keyOk) {
    esp_fill_random(key, sizeof(key));      // the radio is on, so this is real randomness
    keyOk = prefs.putBytes("key", key, sizeof(key)) == sizeof(key);
  }
  prefs.end();
  if (!keyOk) Serial.println("[UPDATE] no key, updates by radio are off");
}

static int findKnown(const uint8_t mac[6]) {
  for (int i = 0; i < MAX_WORKERS; i++) if (known[i].used && !memcmp(known[i].mac, mac, 6)) return i;
  return -1;
}

static void enterPhase(UpdateScanner p) { phase = p; phaseMs = millis(); }

// ── Answers, log task ────────────────────────────────────────────────────────
static void sendTo(const void* pkt, size_t len) {
  static const uint8_t everyone[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
  esp_now_send(everyone, (const uint8_t*)pkt, len);
}

void updateOnInfo(const uint8_t* data, size_t len) {
  info_pkt_t p;
  if (len != sizeof(p) || !keyOk) return;
  memcpy(&p, data, sizeof(p));
  uint8_t check[4];
  updateKeyCheck(key, p.workerMac, p.nonce, check);
  const bool hasKey = p.flags & INFO_HAS_KEY, ours = hasKey && !memcmp(check, p.keyCheck, 4);
  bool offer = false;

  taskENTER_CRITICAL(&mux);
  int i = findKnown(p.workerMac);
  if (i < 0) {
    i = 0;                                   // a free slot, or the one unheard for longest
    for (int k = 1; k < MAX_WORKERS; k++)
      if (known[i].used && (!known[k].used || (int32_t)(known[k].seenMs - known[i].seenMs) < 0)) i = k;
    known[i] = {};
    known[i].used = true;
    memcpy(known[i].mac, p.workerMac, 6);
  }
  Known& w = known[i];
  bool restarted = w.nonce != p.nonce;
  w.nonce     = p.nonce;
  w.seenMs    = millis();
  w.canUpdate = p.flags & INFO_CAN_UPDATE;
  w.paired    = ours;
  w.foreign   = hasKey && !ours;
  w.error     = p.error;
  memcpy(w.build, p.build, sizeof(w.build));
  if (stage == UPD_RUNNING && i == target) {
    if (!memcmp(w.build, fileBuild, sizeof(fileBuild))) {
      w.waiting = false;
      target    = -1;
    } else if (phase == UPS_RESTARTING || (phase == UPS_LOADING && (restarted || served == 0) && millis() - phaseMs > 5000)) {
      w.waiting = false;                     // came back with the old build
      w.failed  = true;
      target    = -1;
    } else {
      offer = phase == UPS_WAITING;
    }
  }
  taskEXIT_CRITICAL(&mux);

  if (!hasKey) {
    key_pkt_t k = {};
    k.type = WASP_PKT_KEY;
    memcpy(k.workerMac, p.workerMac, 6);
    k.nonce = p.nonce;
    memcpy(k.key, key, sizeof(key));
    waspSeal(&k, sizeof(k));
    sendTo(&k, sizeof(k));
  } else if (offer) {
    update_pkt_t u = {};
    u.type = WASP_PKT_UPDATE;
    memcpy(u.workerMac, p.workerMac, 6);
    u.nonce = p.nonce;
    u.size  = fileSize;
    memcpy(u.sha, fileSha, 32);
    updateSign(key, u, u.sign);
    waspSeal(&u, sizeof(u));
    sendTo(&u, sizeof(u));
  }
}

// ── The file, upload task ────────────────────────────────────────────────────
static void handleFile() {
  if (stage != UPD_RUNNING || target < 0) { server.send(404, "text/plain", "Not now"); return; }
  uint8_t* buf = (uint8_t*)malloc(CHUNK);
  sdTake();
  File f = SD.open(UPDATE_PATH);
  bool ok = buf && f && f.size() == fileSize;
  sdGive();
  if (!ok) {
    sdTake(); if (f) f.close(); sdGive();
    free(buf);
    server.send(500, "text/plain", "SD card");
    return;
  }
  served = 0;
  enterPhase(UPS_LOADING);
  server.setContentLength(fileSize);
  server.send(200, "application/octet-stream", "");
  auto& client = server.client();
  while (served < fileSize && client.connected()) {
    sdTake();
    int n = f.read(buf, CHUNK);
    sdGive();
    if (n <= 0 || client.write(buf, n) != (size_t)n) break;
    served  = served + n;
    phaseMs = millis();
    vTaskDelay(1);
  }
  sdTake(); f.close(); sdGive();
  free(buf);
  if (served >= fileSize) enterPhase(UPS_RESTARTING);
}

void updateRoutes() { server.on(UPDATE_PATH, HTTP_GET, handleFile); }

// ── Loop task ────────────────────────────────────────────────────────────────
static void endHash() {
  if (shaOpen) mbedtls_sha256_free(&sha);
  shaOpen = false;
}

void updateOpen() {
  if (stage == UPD_RUNNING || stage == UPD_CHECKING) return;
  endHash();
  fileSize = hashed = 0;
  if (!sdOk) { stage = UPD_NO_FILE; return; }
  uint8_t h[0xB0 + UPDATE_BUILD_LEN];
  sdTake();
  File f = SD.open(UPDATE_PATH);
  bool there = f && !f.isDirectory(), full = false;
  if (there) {
    fileSize = f.size();
    full = f.read(h, sizeof(h)) == (int)sizeof(h);
  }
  if (f) f.close();
  sdGive();
  // Image header, then at 0x20 the app description with the ELF hash at 0xB0.
  static const uint8_t DESC[] = { 0x32, 0x54, 0xCD, 0xAB };
  if (!there) { stage = UPD_NO_FILE; return; }
  if (!full || h[0] != 0xE9 || h[12] != CHIP_ESP32_C5 || memcmp(h + 0x20, DESC, 4) != 0) { stage = UPD_BAD_FILE; return; }
  memcpy(fileBuild, h + 0xB0, sizeof(fileBuild));
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts(&sha, 0);
  shaOpen = true;
  taskENTER_CRITICAL(&mux);
  for (Known& w : known) w.failed = w.waiting = false;
  taskEXIT_CRITICAL(&mux);
  stage = UPD_CHECKING;
}

static void hashStep() {
  uint8_t* buf = (uint8_t*)malloc(HASH_STEP);
  if (!buf) return;
  if (xSemaphoreTake(sdMutex, pdMS_TO_TICKS(50)) != pdTRUE) { free(buf); return; }
  File f = SD.open(UPDATE_PATH);
  int  n = 0;
  if (f && f.seek(hashed))
    for (int i = 0; i < 8 && hashed < fileSize; i++) {      // opening costs time, so some steps at once
      n = f.read(buf, HASH_STEP);
      if (n <= 0) break;
      mbedtls_sha256_update(&sha, buf, n);
      hashed += n;
    }
  if (f) f.close();
  sdGive();
  free(buf);
  if (n <= 0) { endHash(); stage = UPD_BAD_FILE; return; }
  if (hashed < fileSize) return;
  mbedtls_sha256_finish(&sha, fileSha);
  endHash();
  stage = UPD_READY;
}

static bool due(const Known& w) {
  return w.used && w.canUpdate && w.paired && millis() - w.seenMs < WORKER_TIMEOUT_MS &&
         memcmp(w.build, fileBuild, sizeof(fileBuild)) != 0;
}

void updateStart() {
  if (stage != UPD_READY || isHomeUploadRunning() || setupState() != SETUP_OFF) return;
  int n = 0;
  taskENTER_CRITICAL(&mux);
  for (Known& w : known) { w.failed = false; w.waiting = due(w); n += w.waiting; }
  taskEXIT_CRITICAL(&mux);
  if (!n) return;
  char password[17];
  updatePassword(key, password);
  WiFi.softAP(UPDATE_SSID, password, ESPNOW_CHANNEL, 0, 1);
  esp_wifi_set_channel(ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE);
  target = -1;
  stage  = UPD_RUNNING;
  Serial.printf("[UPDATE] started for %d scanner(s)\n", n);
}

static void finish() {
  taskENTER_CRITICAL(&mux);
  target = -1;
  for (Known& w : known) w.waiting = false;
  stage = UPD_READY;
  taskEXIT_CRITICAL(&mux);
  WiFi.softAPdisconnect(true);
  nestWifiBegin();
  Serial.println("[UPDATE] finished");
}

void updateClose() {
  if (stage == UPD_RUNNING) return;       // goes on in the background
  endHash();
  stage = UPD_CLOSED;
}

void updateTick() {
  if (stage == UPD_CHECKING) { hashStep(); return; }
  if (stage != UPD_RUNNING) return;
  bool more = false;
  taskENTER_CRITICAL(&mux);
  uint32_t now = millis();
  if (target >= 0) {
    uint32_t limit = phase == UPS_WAITING ? OFFER_MS : phase == UPS_LOADING ? LOAD_STALL_MS : RESTART_MS;
    if ((int32_t)(now - phaseMs) > (int32_t)limit) {
      known[target].waiting = false;
      known[target].failed  = true;
      target = -1;
    }
  }
  if (target < 0)
    for (int i = 0; i < MAX_WORKERS && target < 0; i++)
      if (known[i].used && known[i].waiting) { target = i; served = 0; enterPhase(UPS_WAITING); }
  more = target >= 0;
  taskEXIT_CRITICAL(&mux);
  if (!more) finish();
}

UpdateStage updateStage()   { return stage; }
bool        updateRunning() { return stage == UPD_RUNNING; }

int updatePercent() {
  uint32_t at = stage == UPD_CHECKING ? hashed : served;
  return fileSize ? (int)((uint64_t)at * 100 / fileSize) : 0;
}

UpdateScanner updateScanner(const uint8_t mac[6]) {
  UpdateScanner s = UPS_UNKNOWN;
  taskENTER_CRITICAL(&mux);
  int i = findKnown(mac);
  if (i >= 0) {
    const Known& w = known[i];
    if (stage == UPD_RUNNING && i == target) s = phase;
    else if (w.waiting)    s = UPS_WAITING;
    else if (!w.canUpdate) s = UPS_NO_ROOM;
    else if (w.foreign)    s = UPS_FOREIGN;
    else if (!memcmp(w.build, fileBuild, sizeof(fileBuild))) s = UPS_CURRENT;
    else if (w.failed)     s = UPS_FAILED;
    else                   s = UPS_OLD;
  }
  taskEXIT_CRITICAL(&mux);
  return s;
}
