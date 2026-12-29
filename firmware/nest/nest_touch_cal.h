#pragma once

#include <stdint.h>
#include <stdlib.h>

// Resistive touch calibration maths. No Arduino dependencies.
//
// The panel can be mounted with its axes swapped or mirrored, so three corner
// samples decide which raw channel follows screen X, and in which direction.

struct touch_raw_t { int a, b; };           // the two raw ADC channels, 0..4095

struct touch_cal_t {
  uint8_t swapAxes;                         // 1 = channel b follows screen X
  int16_t x0, x1;                           // raw X-channel value at the left / right target
  int16_t y0, y1;                           // raw Y-channel value at the top / bottom target
};

#define TOUCH_SCREEN_W   240
#define TOUCH_SCREEN_H   320
#define TOUCH_CAL_INSET   20                // targets sit this far from the edges
#define TOUCH_CAL_MIN_SPAN 1000             // fewer raw counts between targets = bad sample

static inline bool touchCalValid(const touch_cal_t& c) {
  return abs(c.x1 - c.x0) >= TOUCH_CAL_MIN_SPAN && abs(c.y1 - c.y0) >= TOUCH_CAL_MIN_SPAN;
}

// Samples from the top-left, top-right and bottom-left targets.
static inline bool touchCalCompute(touch_raw_t tl, touch_raw_t tr, touch_raw_t bl,
                                   touch_cal_t* out) {
  touch_cal_t c;
  c.swapAxes = abs(tr.b - tl.b) > abs(tr.a - tl.a);
  if (c.swapAxes) {
    c.x0 = (int16_t)tl.b; c.x1 = (int16_t)tr.b;
    c.y0 = (int16_t)tl.a; c.y1 = (int16_t)bl.a;
  } else {
    c.x0 = (int16_t)tl.a; c.x1 = (int16_t)tr.a;
    c.y0 = (int16_t)tl.b; c.y1 = (int16_t)bl.b;
  }
  if (!touchCalValid(c)) return false;
  *out = c;
  return true;
}

static inline int touchCalAxis(int raw, int r0, int r1, int size) {
  long span = size - 1 - 2 * TOUCH_CAL_INSET;
  long px   = TOUCH_CAL_INSET + (long)(raw - r0) * span / (r1 - r0);
  if (px < 0) return 0;
  if (px > size - 1) return size - 1;
  return (int)px;
}

// c must satisfy touchCalValid().
static inline void touchCalApply(const touch_cal_t& c, touch_raw_t r, int* px, int* py) {
  int rx = c.swapAxes ? r.b : r.a;
  int ry = c.swapAxes ? r.a : r.b;
  *px = touchCalAxis(rx, c.x0, c.x1, TOUCH_SCREEN_W);
  *py = touchCalAxis(ry, c.y0, c.y1, TOUCH_SCREEN_H);
}
