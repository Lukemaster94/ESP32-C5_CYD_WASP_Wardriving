#pragma once
#include <cstdint>
using portMUX_TYPE = int;
#define portMUX_INITIALIZER_UNLOCKED 0
using SemaphoreHandle_t = void*;
#define pdTRUE 1
#define portMAX_DELAY 0
#define pdMS_TO_TICKS(x) (x)
#define taskENTER_CRITICAL(m) ((void)(m))
#define taskEXIT_CRITICAL(m) ((void)(m))
inline int  xSemaphoreTake(SemaphoreHandle_t, int) { return pdTRUE; }
inline void xSemaphoreGive(SemaphoreHandle_t) {}
