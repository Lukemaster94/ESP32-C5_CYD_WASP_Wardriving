#include "nest_memory.h"
#include <Arduino.h>
#include <esp_heap_caps.h>

static portMUX_TYPE mux   = portMUX_INITIALIZER_UNLOCKED;
static MemoryLow    worst = { UINT32_MAX, nullptr };   // of the finished steps
static const char*  step  = nullptr;

// Not ESP.getMinFreeHeap(): it also counts about 35 kB that TLS cannot use.
static uint32_t lowestNow() { return heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }

void memoryStep(const char* name) {
  uint32_t low = lowestNow();
  Serial.printf("[MEM] %s: lowest %lu\n", step ? step : "normal", (unsigned long)low);
  taskENTER_CRITICAL(&mux);
  if (low < worst.bytes) worst = { low, step };
  step = name;
  taskEXIT_CRITICAL(&mux);
  heap_caps_monitor_local_minimum_free_size_start();     // counts from here on, may be called again and again
}

MemoryLow memoryLowest() {
  uint32_t low = lowestNow();
  taskENTER_CRITICAL(&mux);
  MemoryLow m = low < worst.bytes ? MemoryLow{ low, step } : worst;
  taskEXIT_CRITICAL(&mux);
  return m;
}
