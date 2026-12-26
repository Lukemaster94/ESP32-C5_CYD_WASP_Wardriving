#include "nest_ui.h"
#include "nest_display.h"
#include "nest_touch.h"
#include <Arduino.h>

#define PRESS_MS      30   // shorter contacts are noise, and the first samples are unsteady
#define PRESS_SLOP_PX 40   // sliding further than this cancels the tap

static ScreenId stack[UI_STACK_MAX] = { SCR_HOME };
static int      depth = 1;

ScreenId uiCurrent() { return stack[depth - 1]; }

void uiPush(ScreenId s) {
  if (depth < UI_STACK_MAX) stack[depth++] = s;
  else Serial.printf("[UI] WARNING: stack full, dropped screen=%d\n", (int)s);
}

void uiPop() { if (depth > 1) depth--; }

void uiHome() { depth = 1; }

// The position counts from the moment the press is steady. A resistive panel
// reports nonsense while the finger lifts off, so the last sample is not used.
void handleTouch() {
  enum { IDLE, SETTLING, PRESSED, CANCELLED };
  static uint8_t  state = IDLE;
  static uint32_t downMs = 0;
  static int      startX = 0, startY = 0, strayed = 0;

  int px, py;
  if (!touchRead(&px, &py)) {
    if (state == PRESSED) { displayWake(); uiRelease(true); }
    state = IDLE;
    return;
  }
  if (state == IDLE) {
    state  = SETTLING;
    downMs = millis();
  } else if (state == SETTLING && millis() - downMs >= PRESS_MS) {
    if (displayWake()) { state = CANCELLED; return; }
    state = PRESSED;
    startX = px; startY = py; strayed = 0;
    Serial.printf("[TOUCH] press @ %d,%d  screen=%d\n", px, py, (int)uiCurrent());
    uiPress(px, py);
    downMs = millis();
  } else if (state == PRESSED && millis() - downMs >= PRESS_MS) {
    downMs = millis();
    bool away = abs(px - startX) > PRESS_SLOP_PX || abs(py - startY) > PRESS_SLOP_PX;
    strayed = away ? strayed + 1 : 0;
    if (strayed >= 4) { uiRelease(false); state = CANCELLED; }
  }
}
