#include "worker_espnow.h"
#include "worker_gps.h"
#include "worker_led.h"
#include "worker_config.h"
#include "worker_update.h"
#include "../common/wasp_update.h"
#include <WiFi.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#define TX_TIMEOUT_MS 100

uint32_t lastHeartbeatMs = 0;
bool     espNowOk        = false;
static uint8_t hbSeq     = 0;
static uint8_t sumSeq    = 0;

static uint32_t effectiveHeartbeatMs() {
  static uint32_t interval = 0;
  if (interval == 0) {
    uint8_t mac[6];
    WiFi.macAddress(mac);
    interval = heartbeatIntervalMs + (uint32_t)(mac[5] % 20) * 100U;
  }
  return interval;
}

static SemaphoreHandle_t txDone = nullptr;
static volatile bool     txOk   = false;

// Written by the receive callback, picked up by nestKnown() in the main loop.
static uint8_t       helloMac[6];
static volatile bool helloPending = false;
static bool          nestLearned  = false;
static uint8_t       ownMac[6];
static portMUX_TYPE  cfgMux       = portMUX_INITIALIZER_UNLOCKED;
static scan_cfg_t    cfgReceived;
static bool          cfgPending   = false;

static bool isBroadcast(const uint8_t mac[6]) {
  for (int i = 0; i < 6; i++) if (mac[i] != 0xFF) return false;
  return true;
}

static void addNestPeer() {
  if (esp_now_is_peer_exist(nestMac)) return;
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, nestMac, 6);
  peer.channel = ESPNOW_CHANNEL;
  peer.encrypt = false;
  esp_now_add_peer(&peer);
}

void onSendResult(const wifi_tx_info_t*, esp_now_send_status_t status) {
  txOk = status == ESP_NOW_SEND_SUCCESS;
  if (txDone) xSemaphoreGive(txDone);
}

static void onScanCfg(const uint8_t* data, int len) {
  if (len != (int)sizeof(scan_cfg_pkt_t) || !waspVerify(data, len)) return;
  scan_cfg_pkt_t pkt;
  memcpy(&pkt, data, sizeof(pkt));
  scan_cfg_t c = { pkt.ch2g, pkt.ch5g, pkt.ble };
  if (memcmp(pkt.workerMac, ownMac, 6) != 0 || !scanCfgValid(c)) return;
  taskENTER_CRITICAL(&cfgMux);
  cfgReceived = c;
  cfgPending  = true;
  taskEXIT_CRITICAL(&cfgMux);
}

bool takeScanCfg(scan_cfg_t& out) {
  taskENTER_CRITICAL(&cfgMux);
  bool got = cfgPending;
  if (got) out = cfgReceived;
  cfgPending = false;
  taskEXIT_CRITICAL(&cfgMux);
  return got;
}

static void onNestPacket(const esp_now_recv_info_t*, const uint8_t* data, int len) {
  if (len > 0 && data[0] == WASP_PKT_SCAN_CFG) { onScanCfg(data, len); return; }
  if (len > 0 && (data[0] == WASP_PKT_KEY || data[0] == WASP_PKT_UPDATE)) { updateOnPacket(data, len); return; }
  if (len != (int)sizeof(nest_hello_t) || data[0] != WASP_PKT_HELLO) return;
  if (helloPending || !waspVerify(data, len)) return;
  memcpy(helloMac, ((const nest_hello_t*)data)->nestMac, 6);
  helloPending = true;
}

bool nestKnown() {
  if (!isBroadcast(nestMac)) return true;
  if (!helloPending) return false;
  memcpy(nestMac, helloMac, 6);
  helloPending = false;
  nestLearned  = true;
  addNestPeer();
  Serial.printf("[WORKER] Nest found: %02X:%02X:%02X:%02X:%02X:%02X\n",
                nestMac[0], nestMac[1], nestMac[2], nestMac[3], nestMac[4], nestMac[5]);
  return true;
}

void forgetNest() {
  if (!nestLearned) return;
  Serial.println("[WORKER] Nest does not answer, searching again");
  if (espNowOk) esp_now_del_peer(nestMac);
  memcpy(nestMac, NEST_MAC_DEFAULT, 6);
  nestLearned  = false;
  helloPending = false;
  if (espNowOk) addNestPeer();
}

bool sendToNest(const void* data, size_t len) {
  if (!espNowOk || !txDone) return false;
  xSemaphoreTake(txDone, 0);   // drop a late result of an earlier packet
  esp_err_t err = esp_now_send(nestMac, (const uint8_t*)data, len);
  if (err != ESP_OK) {
    Serial.printf("[WARN] esp_now_send failed: %s\n", esp_err_to_name(err));
    delay(5);
    return false;
  }
  return xSemaphoreTake(txDone, pdMS_TO_TICKS(TX_TIMEOUT_MS)) == pdTRUE && txOk;
}

void initEspNow() {
  espNowOk = false;
  if (!txDone) txDone = xSemaphoreCreateBinary();
  esp_wifi_set_channel(ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE);
  if (esp_now_init() != ESP_OK) {
    Serial.println("[WORKER] ESP-NOW init FAILED");
    ledSyncFail();
    return;
  }
  esp_now_register_send_cb(onSendResult);
  WiFi.macAddress(ownMac);
  esp_now_register_recv_cb(onNestPacket);
  addNestPeer();
  espNowOk = true;
}

void deinitEspNow() {
  if (!espNowOk) return;
  esp_now_deinit();
  espNowOk = false;
}

void sendHeartbeat() {
  if (!espNowOk) return;
  extern bool droneMode;
  nestKnown();   // use an answer that came in meanwhile
  heartbeat_t pkt = {};
  pkt.type        = WASP_PKT_HEARTBEAT;
  pkt.nodeType    = droneMode ? 1 : 0;
  pkt.firmwareVer = WASP_FIRMWARE_VER;
  pkt.seq         = ++hbSeq;
  WiFi.macAddress(pkt.workerMac);
  waspSeal(&pkt, sizeof(pkt));
  bool ok = sendToNest(&pkt, sizeof(pkt));
  if (verboseSerial) Serial.printf("[WORKER] heartbeat %s\n", ok ? "OK" : "FAILED");
  lastHeartbeatMs = millis();
  ledHeartbeat();
}

void maybeHeartbeat() {
  if (millis() - lastHeartbeatMs >= effectiveHeartbeatMs()) sendHeartbeat();
}

void sendSummary(int wifiTotal, int wifi2g, int wifi5g,
                 int bleCount, int8_t bestRssi) {
  if (!espNowOk) return;
  extern uint32_t cycleCount;
  esp_wifi_set_channel(ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE);
  scan_summary_t pkt = {};
  pkt.type        = WASP_PKT_SUMMARY;
  pkt.firmwareVer = WASP_FIRMWARE_VER;
  WiFi.macAddress(pkt.workerMac);
  pkt.gpsFix     = (gpsOk && gps.location.isValid()) ? 1 : 0;
  pkt.lat        = pkt.gpsFix ? (float)gps.location.lat() : 0.0f;
  pkt.lon        = pkt.gpsFix ? (float)gps.location.lng() : 0.0f;
  pkt.altM       = (pkt.gpsFix && gps.altitude.isValid()) ? (float)gps.altitude.meters() : 0.0f;
  pkt.sats       = (gpsOk && gps.satellites.isValid()) ? (uint8_t)gps.satellites.value() : 0;
  pkt.hdop       = (gpsOk && gps.hdop.isValid())       ? gps.hdop.hdop() : 99.99f;
  pkt.wifiTotal  = (uint16_t)wifiTotal;
  pkt.wifi2g     = (uint8_t)wifi2g;
  pkt.wifi5g     = (uint8_t)wifi5g;
  pkt.bleCount   = (uint16_t)bleCount;
  pkt.bestRssi   = bestRssi;
  pkt.cycleCount = cycleCount + 1;
  pkt.seq        = ++sumSeq;
  waspSeal(&pkt, sizeof(pkt));
  if (!sendToNest(&pkt, sizeof(pkt))) Serial.println("[WARN] summary not acknowledged");
}
