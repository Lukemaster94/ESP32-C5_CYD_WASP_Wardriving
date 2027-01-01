#include "nest_drones.h"
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static DroneTable   table;

void dronesPacket(const uint8_t* data, size_t len) {
  drone_pkt_t p;
  if (len < DRONE_PKT_FIXED + 1 || len > sizeof(p) + 1) return;
  memcpy(&p, data, len - 1);
  if (p.count > 3 || len != (size_t)DRONE_PKT_FIXED + p.count * DRONE_MSG_LEN + 1) return;
  taskENTER_CRITICAL(&mux);
  for (int i = 0; i < p.count; i++) table.message(p.mac, p.rssi, p.msg[i], millis());
  taskEXIT_CRITICAL(&mux);
}

int dronesList(Drone out[DRONES_MAX]) {
  taskENTER_CRITICAL(&mux);
  int n = table.list(out, millis());
  taskEXIT_CRITICAL(&mux);
  return n;
}

bool dronesNews(Drone& out) {
  taskENTER_CRITICAL(&mux);
  bool any = table.news(out, millis());
  taskEXIT_CRITICAL(&mux);
  return any;
}
