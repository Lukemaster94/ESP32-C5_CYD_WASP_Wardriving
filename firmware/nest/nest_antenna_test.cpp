#include "nest_antenna_test.h"
#include "nest_scan_cfg.h"
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <new>

static portMUX_TYPE  mux   = portMUX_INITIALIZER_UNLOCKED;   // guards table while running
static AntennaTable* table = nullptr;
static bool          running = false;
static uint32_t      startMs = 0;

bool antennaStart() {
  antennaStop();
  AntennaTable* t = new (std::nothrow) AntennaTable();
  if (!t) return false;
  taskENTER_CRITICAL(&mux);
  table   = t;
  startMs = millis();
  running = true;
  taskEXIT_CRITICAL(&mux);
  scanTestSet(true);
  return true;
}

void antennaStop() {
  scanTestSet(false);
  taskENTER_CRITICAL(&mux);
  AntennaTable* t = table;
  table   = nullptr;
  running = false;
  taskEXIT_CRITICAL(&mux);
  delete t;
}

AntennaState antennaState() {
  if (!table) return ANTENNA_OFF;
  if (running && millis() - startMs >= ANTENNA_TEST_MS) {
    taskENTER_CRITICAL(&mux);
    running = false;
    taskEXIT_CRITICAL(&mux);
    scanTestSet(false);
  }
  return running ? ANTENNA_RUNNING : ANTENNA_DONE;
}

int antennaSecondsLeft() {
  uint32_t gone = millis() - startMs;
  return gone >= ANTENNA_TEST_MS ? 0 : (ANTENNA_TEST_MS - gone + 999) / 1000;
}

int antennaScanners() { return table ? table->scanners : 0; }

const uint8_t* antennaScanner(int i, AntennaResult& out) {
  out = table->result(i);
  return table->scanner[i];
}

static bool measuring() { return running && table && millis() - startMs >= ANTENNA_SETTLE_MS; }

void antennaFind(const uint8_t from[6], const uint8_t mac[6], uint8_t channel, int8_t rssi) {
  if (!running) return;
  taskENTER_CRITICAL(&mux);
  if (measuring()) table->heard(from, mac, channel > 14, rssi);
  taskEXIT_CRITICAL(&mux);
}

void antennaJoin(const uint8_t from[6]) {
  if (!running) return;
  taskENTER_CRITICAL(&mux);
  if (measuring()) table->join(from);
  taskEXIT_CRITICAL(&mux);
}
