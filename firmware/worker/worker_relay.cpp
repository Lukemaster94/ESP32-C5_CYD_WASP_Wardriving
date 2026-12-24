#include "worker_relay.h"
#include "worker_config.h"
#include "worker_espnow.h"
#include "worker_scan.h"
#include "../common/wasp_finds.h"
#include "../common/wasp_mac.h"
#include <WiFi.h>
#include <esp_wifi.h>

#define RELAY_QUEUE_LEN  160    // packets of 256 bytes
#define RELAY_TRIES      3
#define RELAY_GIVE_UP    10     // failed flushes before searching for the Nest again
#define NEST_ANSWER_MS   300
#define ONBOARD_LED      27     // XIAO ESP32-C5 user LED
#define WIFI_COUNTRY     "DE"   // decides which channels may be scanned

// Short groups keep the time between seeing a network and sending it small.
struct ChannelGroup {
  const char* name;
  uint16_t    ch2g;
  uint32_t    ch5g;
};

static const ChannelGroup GROUPS[] = {
  { "1-7",             0x00FE, 0 },
  { "8-13",            0x3F00, 0 },
  { "36-48, 149-165",  0, WIFI_CHANNEL_36 | WIFI_CHANNEL_40 | WIFI_CHANNEL_44 | WIFI_CHANNEL_48 |
                          WIFI_CHANNEL_149 | WIFI_CHANNEL_153 | WIFI_CHANNEL_157 |
                          WIFI_CHANNEL_161 | WIFI_CHANNEL_165 },
  { "52-64",           0, WIFI_CHANNEL_52 | WIFI_CHANNEL_56 | WIFI_CHANNEL_60 | WIFI_CHANNEL_64 },
  { "100-116",         0, WIFI_CHANNEL_100 | WIFI_CHANNEL_104 | WIFI_CHANNEL_108 |
                          WIFI_CHANNEL_112 | WIFI_CHANNEL_116 },
  { "120-140",         0, WIFI_CHANNEL_120 | WIFI_CHANNEL_124 | WIFI_CHANNEL_128 |
                          WIFI_CHANNEL_132 | WIFI_CHANNEL_136 | WIFI_CHANNEL_140 },
};

static FindsPacket* ring     = nullptr;
static int          ringHead = 0;      // oldest
static int          ringLen  = 0;
static uint16_t     bootId   = 0;
static uint16_t     nextSeq  = 0;
static uint8_t      myMac[6];
static uint32_t     expired  = 0;      // too old for the Nest's GPS history, or pushed out
static int          failedFlushes = 0;

bool relayBegin() {
  ring = (FindsPacket*)malloc(RELAY_QUEUE_LEN * sizeof(FindsPacket));
  if (!ring) return false;
  bootId = (uint16_t)esp_random();
  WiFi.macAddress(myMac);
  pinMode(ONBOARD_LED, OUTPUT);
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
  if (p && p->add(f)) return;
  p = &newPacket(baseMs);
  p->add(f);
}

// ── Sending ──────────────────────────────────────────────────────────────────
static bool findNest() {
  if (nestKnown()) return true;
  sendHeartbeat();   // goes to everyone while the Nest is unknown, the Nest answers
  uint32_t t0 = millis();
  while (!nestKnown() && millis() - t0 < NEST_ANSWER_MS) delay(5);
  return nestKnown();
}

static void flushQueue() {
  esp_wifi_set_channel(ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE);
  if (!findNest()) return;
  maybeHeartbeat();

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
static void scanGroup(const ChannelGroup& g, WiFiScanResult& total) {
  wifi_scan_config_t c = {};
  c.show_hidden = true;
  c.scan_type   = WIFI_SCAN_TYPE_ACTIVE;
  c.scan_time.active.max = wifiChanMs;
  c.scan_time.passive    = 120;        // radar channels are always scanned passively
  c.channel_bitmap.ghz_2_channels = g.ch2g;
  c.channel_bitmap.ghz_5_channels = g.ch5g;

  uint32_t t0 = millis();
  esp_err_t err = esp_wifi_scan_start(&c, true);
  if (err != ESP_OK) {
    Serial.printf("[RELAY] scan %s failed: %s\n", g.name, esp_err_to_name(err));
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
  WiFiScanResult wifi = {0, 0, 0, -127};
  for (const ChannelGroup& g : GROUPS) {
    scanGroup(g, wifi);
    flushQueue();
  }
  uint32_t bleStart = millis();
  runBLEScan();
  int ble = queueBle(bleStart);
  flushQueue();
  sendSummary(wifi.total, min(wifi.g2, 255), min(wifi.g5, 255), ble, wifi.bestRssi);

  Serial.printf("[RELAY] WiFi %d (2.4G %d, 5G %d)  BLE %d | nest %s | waiting %d, dropped %lu\n",
                wifi.total, wifi.g2, wifi.g5, ble, nestKnown() ? "found" : "NOT FOUND",
                ringLen, (unsigned long)expired);
}
