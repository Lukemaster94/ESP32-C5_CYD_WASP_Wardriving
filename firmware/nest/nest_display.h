#pragma once

#include "nest_types.h"
#include <TFT_eSPI.h>

extern TFT_eSPI tft;

// Only the loop task (and setup) may call anything in here: the display has no lock.

void displayBegin();
void drawBootMsg(const char* msg);
// Calibration screen with one cross to press. x < 0 = no cross.
void drawCalibration(int x, int y, bool retry);
// Scanners report and finds are saved, as of the last refreshDisplay().
bool rigIsRecording();

// Redraws whatever changed on the current screen. Cheap when nothing did.
void refreshDisplay();

// Backlight: dims after cfg.dimAfterMin without a touch, an alarm lights it up.
void dimTick();
// Counts as use. True = it was dark, so this touch should do nothing else.
bool displayWake();

// Touch, called from nest_ui: press highlights the button under the finger,
// release triggers it.
void uiPress(int px, int py);
void uiRelease(bool trigger);
