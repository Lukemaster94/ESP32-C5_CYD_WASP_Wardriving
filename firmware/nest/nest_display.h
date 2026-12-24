#pragma once

#include "nest_types.h"
#include <TFT_eSPI.h>

extern TFT_eSPI tft;

// Only the loop task (and setup) may call anything in here: the display has no lock.

void displayBegin();
void drawBootMsg(const char* msg);
// Calibration screen with one cross to press. x < 0 = no cross.
void drawCalibration(int x, int y, bool retry);

// Redraws whatever changed on the current screen. Cheap when nothing did.
void refreshDisplay();

// Touch, called from nest_ui: press highlights the button under the finger,
// release triggers it.
void uiPress(int px, int py);
void uiRelease(bool trigger);
