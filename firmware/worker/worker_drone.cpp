#include "worker_drone.h"
#include "worker_espnow.h"
#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>

#define SOURCES       4
#define SEND_EVERY_MS 1000       // per drone
#define APP_CODE      0x0D       // both on Bluetooth and as OUI type in beacons

struct Source {
  uint8_t  mac[6];
  int8_t   rssi;
  uint8_t  have;                 // bit per message type, new since the last packet
  uint8_t  msg[DRONE_MSG_TYPES][DRONE_MSG_LEN];
  uint32_t heardMs, sentMs;
};
static Source       sources[SOURCES];
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;   // filled by the WiFi and Bluetooth tasks

static void collect(const uint8_t mac[6], int8_t rssi, const uint8_t* data, size_t len) {
  taskENTER_CRITICAL(&mux);
  droneMessages(data, len, [&](const uint8_t* m) {
    int type = m[0] >> 4;
    if (type >= DRONE_MSG_TYPES || !(DRONE_WANTED >> type & 1)) return;
    Source* s = &sources[0];
    for (Source& c : sources) {
      if (c.heardMs && !memcmp(c.mac, mac, 6)) { s = &c; break; }
      if ((int32_t)(c.heardMs - s->heardMs) < 0) s = &c;
    }
    if (memcmp(s->mac, mac, 6)) { *s = {}; memcpy(s->mac, mac, 6); }
    memcpy(s->msg[type], m, DRONE_MSG_LEN);
    s->have   |= 1 << type;
    s->rssi    = rssi;
    s->heardMs = millis() | 1;
  });
  taskEXIT_CRITICAL(&mux);
}

// WiFi beacon: vendor element FA-0B-BC, type 0D, a counter, then the messages.
static void onVendorElement(void*, wifi_vendor_ie_type_t, const uint8_t sa[6], const vendor_ie_data_t* ie, int rssi) {
  if (!ie || ie->length < 5 + 3) return;
  if (ie->vendor_oui[0] != 0xFA || ie->vendor_oui[1] != 0x0B || ie->vendor_oui[2] != 0xBC || ie->vendor_oui_type != APP_CODE) return;
  collect(sa, (int8_t)rssi, ie->payload + 1, ie->length - 5);
}

void droneBegin() {
  esp_err_t err = esp_wifi_set_vendor_ie_cb(onVendorElement, nullptr);
  if (err != ESP_OK) Serial.printf("[DRONE] no beacons: %s\n", esp_err_to_name(err));
}

void droneBluetooth(const uint8_t mac[6], int8_t rssi, const uint8_t* data, size_t len) {
  if (len < 2 + DRONE_MSG_LEN || data[0] != APP_CODE) return;
  collect(mac, rssi, data + 2, len - 2);
}

void droneFlush() {
  for (Source& s : sources) {
    if (!s.have || millis() - s.sentMs < SEND_EVERY_MS) continue;
    uint8_t buf[sizeof(drone_pkt_t) + 1];
    drone_pkt_t* p = (drone_pkt_t*)buf;
    p->type  = WASP_PKT_DRONE;
    p->count = 0;
    WiFi.macAddress(p->workerMac);
    taskENTER_CRITICAL(&mux);
    uint8_t have = s.have;
    memcpy(p->mac, s.mac, 6);
    p->rssi = s.rssi;
    for (int t = 0; t < DRONE_MSG_TYPES; t++)
      if (have >> t & 1) memcpy(p->msg[p->count++], s.msg[t], DRONE_MSG_LEN);
    s.have   = 0;
    s.sentMs = millis();
    taskEXIT_CRITICAL(&mux);
    size_t len = DRONE_PKT_FIXED + p->count * DRONE_MSG_LEN + 1;
    waspSeal(buf, len);
    if (!sendToNest(buf, len)) { taskENTER_CRITICAL(&mux); s.have |= have; taskEXIT_CRITICAL(&mux); }
  }
}
