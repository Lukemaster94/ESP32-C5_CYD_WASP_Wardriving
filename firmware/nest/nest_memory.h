#pragma once

#include <stdint.h>

// Where does memory get short? Each step of an upload is measured on its own. The
// system only keeps the lowest value of every memory block since the start and adds
// them up, even when they were reached at different times, so that sum is too low.

// Starts a step, name = nullptr: normal operation. The text has to stay valid.
void memoryStep(const char* name);

struct MemoryLow {
  uint32_t    bytes;
  const char* step;     // nullptr = normal operation
};
MemoryLow memoryLowest();   // since the start
