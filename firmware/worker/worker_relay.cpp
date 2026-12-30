#include "worker_relay.h"
#include "worker_config.h"
#include "worker_espnow.h"
#include "worker_scan.h"
#include "worker_drone.h"
#include "worker_update.h"
#include "worker_plan.h"
#include "../common/wasp_finds.h"
#include "../common/wasp_mac.h"
#include <WiFi.h>
#include <esp_wifi.h>

#define RELAY_QUEUE_LEN  160    // packets of 256 bytes
#define RELAY_TRIES      3
#define RELAY_GIVE_UP    10     // failed flushes before searching for the Nest again
#define NEST_ANSWER_MS   300
#define NEST_SEARCH_MS   3000   // searching costs scan time, so only this often
#define CFG_ANSWER_MS    30     // how long to listen after reporting the settings
#define CFG_REPORT_MS    1000
#define CHAN_MIN_MS      30     // leave an active channel after this when nobody answers
#define CHAN_PASSIVE_MS  110    // just over the usual beacon interval of 102 ms
#define SKIP_BAND        1      // bitmap bit 0: leave this band out. 0 would mean all of its channels
#define BLE_EVERY_MS     5000   // share the radio: BLE gets one window this often
#define ONBOARD_LED      27     // XIAO ESP32-C5 user LED
#define WIFI_COUNTRY     "DE"   // decides which channels may be scanned

static FindsPacket* ring     = nullptr;
static int          ringHead = 0;      // oldest
static int          ringLen  = 0;
static uint16_t     bootId   = 0;
static uint16_t     nextSeq  = 0;
static uint8_t      myMac[6];
static uint32_t     expired  = 0;      // too old for the Nest's GPS history, or pushed out
static int          failedFlushes = 0;

static scan_cfg_t   cfg      = SCAN_CFG_ALL;
static ScanPlan     plan;
static bool         cfgChanged   = false;
static uint16_t     roundMs      = 0;
static uint16_t     stepMs[PLAN_MAX_STEPS];   // pure scan time, for the serial report
static uint32_t     lastReportMs = 0;
static RecentTable* recent       = nullptr;

bool relayBegin() {
  ring = (FindsPacket*)malloc(RELAY_QUEUE_LEN * sizeof(FindsPacket));
  recent = (RecentTable*)malloc(sizeof(RecentTable));
  if (!ring || !recent) return false;
  recent->clear();
  plan.build(cfg);
  bootId = (uint16_t)esp_random();
  WiFi.macAddress(myMac);
  pinMode(ONBOARD_LED, OUTPUT);
  droneBegin();
  WiFi.setBandMode(WIFI_BAND_MODE_AUTO);
  esp_err_t err = esp_wifi_set_country_code(WIFI_COUNTRY, true);
  if (err != ESP_OK) Serial.printf("[RELAY] country code: %s\n", esp_err_to_name(err));
  return true;
}

// ── Queue ────────────────────────────────────────────────────────────────────
static FindsPacket& newPacket(uint32_t baseMs) {
  if (ringLen == RELAY_QUEUE_LEN) {
    ringHead = (ringHead + 1) % RELAY_QUEUE_LEN;
    ringLen--;
    expired++;
  }
  FindsPacket& p = ring[(ringHead + ringLen++) % RELAY_QUEUE_LEN];
  p.begin(myMac, bootId, baseMs);
  p.hdr()->seq = nextSeq++;
  return p;
}

static void queueFind(FindsPacket*& p, const wasp_find_t& f, uint32_t baseMs) {
  if (!recent->worthSending(f.mac, f.rssi, f.seenMs)) return;
  if (p && p->add(f)) return;
  p = &newPacket(baseMs);
  p->add(f);
}

// ── Sending ──────────────────────────────────────────────────────────────────
static bool findNest() {
  static uint32_t lastSearchMs = 0;
  if (nestKnown()) return true;
  if (lastSearchMs && millis() - lastSearchMs < NEST_SEARCH_MS) return false;
  lastSearchMs = millis();
  sendHeartbeat();   // goes to everyone while the Nest is unknown, the Nest answers
  uint32_t t0 = millis();
  while (!nestKnown() && millis() - t0 < NEST_ANSWER_MS) delay(5);
  return nestKnown();
}

// Tells the Nest what is being scanned and takes over what it wants instead.
static void syncSettings() {
  if (lastReportMs && millis() - lastReportMs < CFG_REPORT_MS) return;
  for (int i = 0; i < 2; i++) {        // second report confirms a change at once
    lastReportMs = millis();
    scan_cfg_t want;
    takeScanCfg(want);                 // drop a late answer
    scan_state_t st = {};
    st.type        = WASP_PKT_SCAN_STATE;
    st.firmwareVer = WASP_FIRMWARE_VER;
    memcpy(st.workerMac, myMac, 6);
    st.ch2g    = cfg.ch2g;
    st.ch5g    = cfg.ch5g;
    st.ble     = cfg.ble;
    st.roundMs = roundMs;
    waspSeal(&st, sizeof(st));
    if (!sendToNest(&st, sizeof(st))) return;
    bool got = false;
    for (uint32_t t0 = millis(); !(got = takeScanCfg(want)) && millis() - t0 < CFG_ANSWER_MS;) delay(1);
    if (!got || scanCfgSame(want, cfg)) return;
    cfg = want;
    plan.build(cfg);
    roundMs    = 0;
    cfgChanged = true;
    Serial.printf("[RELAY] new settings: 2.4G=%04X 5G=%07lX BLE=%u, all channels within %d round(s)\n",
                  cfg.ch2g, (unsigned long)cfg.ch5g, cfg.ble, plan.rounds);
  }
}

static void flushQueue() {
  esp_wifi_set_channel(ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE);
  updateTrialTick();           // also and especially when the Nest is not found
  if (!findNest()) return;
  maybeHeartbeat();
  syncSettings();
  updateTick();
  droneFlush();

  bool sentAny = false;
  while (ringLen > 0) {
    FindsPacket& p = ring[ringHead];
    if (millis() - p.baseMs > WASP_MAX_AGE_MS) {
      expired++;
    } else {
      bool ok = false;
      for (int i = 0; i < RELAY_TRIES && !ok; i++) {
        size_t n = p.seal(millis());
        ok = sendToNest(p.data, n);
      }
      if (!ok) {
        if (++failedFlushes >= RELAY_GIVE_UP) { failedFlushes = 0; forgetNest(); }
        return;
      }
      sentAny = true;
      failedFlushes = 0;
    }
    ringHead = (ringHead + 1) % RELAY_QUEUE_LEN;
    ringLen--;
  }
  // Blinks as long as finds reach the Nest.
  if (sentAny) digitalWrite(ONBOARD_LED, !digitalRead(ONBOARD_LED));
}

// ── Scanning ─────────────────────────────────────────────────────────────────
static void scanStep(const ScanStep& s, WiFiScanResult& total) {
  wifi_scan_config_t c = {};
  c.show_hidden = true;
  c.scan_type   = WIFI_SCAN_TYPE_ACTIVE;
  c.scan_time.active.min = min(CHAN_MIN_MS, wifiChanMs);
  c.scan_time.active.max = wifiChanMs;
  c.scan_time.passive    = CHAN_PASSIVE_MS;
  c.channel_bitmap.ghz_2_channels = s.ch2g ? s.ch2g : SKIP_BAND;
  c.channel_bitmap.ghz_5_channels = s.ch5g ? s.ch5g : SKIP_BAND;

  uint32_t t0 = millis();
  esp_err_t err = esp_wifi_scan_start(&c, true);
  if (err != ESP_OK) {
    Serial.printf("[RELAY] scan 2.4G=%04X 5G=%07lX failed: %s\n",
                  s.ch2g, (unsigned long)s.ch5g, esp_err_to_name(err));
    delay(100);   // do not spin when nothing can be scanned
    return;
  }
  uint32_t seenMs = t0 + (millis() - t0) / 2;   // the driver gives no time per network

  uint16_t n = 0;
  esp_wifi_scan_get_ap_num(&n);
  wifi_ap_record_t* ap = n ? (wifi_ap_record_t*)malloc(n * sizeof(wifi_ap_record_t)) : nullptr;
  if (!ap) { esp_wifi_clear_ap_list(); return; }
  if (esp_wifi_scan_get_ap_records(&n, ap) != ESP_OK) n = 0;

  FindsPacket* p = nullptr;
  for (int i = 0; i < n; i++) {
    wasp_find_t f = {};
    memcpy(f.mac, ap[i].bssid, 6);
    f.rssi    = ap[i].rssi;
    f.seenMs  = seenMs;
    f.auth    = (uint8_t)ap[i].authmode;
    f.channel = ap[i].primary;
    f.nameLen = strnlen((const char*)ap[i].ssid, FIND_NAME_MAX);
    memcpy(f.name, ap[i].ssid, f.nameLen);
    queueFind(p, f, seenMs);

    total.total++;
    (f.channel > 14 ? total.g5 : total.g2)++;
    if (f.rssi > total.bestRssi) total.bestRssi = f.rssi;
    if (verboseSerial) {
      char mac[18];
      formatMacColon(f.mac, mac, sizeof(mac));
      Serial.printf("  ch %3d  %4d dBm  %s  %s\n", f.channel, f.rssi, mac,
                    f.nameLen ? f.name : "[hidden]");
    }
  }
  free(ap);
}

static int queueBle(uint32_t startMs) {
  FindsPacket* p = nullptr;
  for (size_t i = 0; i < bleAddrs.size(); i++) {
    wasp_find_t f = {};
    f.ble = true;
    if (sscanf(bleAddrs[i].c_str(), "%hhx:%hhx:%hhx:%hhx:%hhx:%hhx",
               &f.mac[0], &f.mac[1], &f.mac[2], &f.mac[3], &f.mac[4], &f.mac[5]) != 6) continue;
    f.rssi    = (int8_t)bleRssis[i];
    f.seenMs  = bleSeenMs[i];
    f.hasMfgr = bleMfgrFlags[i];
    f.mfgrId  = bleMfgrIds[i];
    f.nameLen = strnlen(bleNames[i].c_str(), FIND_NAME_MAX);
    memcpy(f.name, bleNames[i].c_str(), f.nameLen);
    queueFind(p, f, startMs);
  }
  return (int)bleAddrs.size();
}

void relayCycle() {
  static uint32_t lastBleMs = 0, lastPrintMs = 0;
  static int      ble = 0;
  // What the channels taking turns found in the last rounds, so the numbers on the
  // Nest do not jump from round to round.
  static WiFiScanResult turns[RARE_ROUNDS];
  static int            turn = 0;
  WiFiScanResult  wifi = {0, 0, 0, -127};

  if (cfgChanged) memset(turns, 0, sizeof(turns));
  cfgChanged = false;
  plan.next();
  turn = (turn + 1) % plan.rounds;
  turns[turn] = {0, 0, 0, -127};
  uint32_t start = millis();
  for (int i = 0; i < plan.count; i++) {
    uint32_t t0 = millis();
    scanStep(plan.step[i], i < plan.rareFrom ? wifi : turns[turn]);
    stepMs[i] = (uint16_t)min(millis() - t0, (uint32_t)UINT16_MAX);
    flushQueue();
    if (cfgChanged) return;   // the plan is a new one, start over
  }
  if (plan.count) roundMs = (uint16_t)min(millis() - start, (uint32_t)UINT16_MAX);

  for (int i = 0; i < plan.rounds; i++) {
    if (!turns[i].total) continue;
    wifi.total += turns[i].total;
    wifi.g5    += turns[i].g5;
    if (turns[i].bestRssi > wifi.bestRssi) wifi.bestRssi = turns[i].bestRssi;
  }

  if (!cfg.ble) {
    ble = 0;
  } else if (!plan.count || !lastBleMs || millis() - lastBleMs >= BLE_EVERY_MS) {
    lastBleMs = millis();
    runBLEScan();
    ble = queueBle(lastBleMs);
    if (!plan.count) roundMs = (uint16_t)(millis() - lastBleMs);
    flushQueue();
    if (cfgChanged) return;
  }
  sendSummary(wifi.total, min(wifi.g2, 255), min(wifi.g5, 255), ble, wifi.bestRssi);

  if (millis() - lastPrintMs < 2000) return;
  lastPrintMs = millis();
  Serial.printf("[RELAY] round %u ms  WiFi %d (2.4G %d, 5G %d)  BLE %d | nest %s | waiting %d, dropped %lu\n",
                roundMs, wifi.total, wifi.g2, wifi.g5, ble, nestKnown() ? "found" : "NOT FOUND",
                ringLen, (unsigned long)expired);
  Serial.print("[RELAY] scan steps (ms):");
  for (int i = 0; i < plan.count; i++) Serial.printf(" %u", stepMs[i]);
  Serial.println();
}
