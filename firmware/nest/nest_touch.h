#pragma once
#include "nest_types.h"

void touchBegin();
bool touchRead(int* px, int* py);  // true while touched; fills calibrated pixel coords
void touchCalibrate();             // asks for three crosses, up to 20 s each
void touchDiag();                  // raw-state print, at most 1Hz; call every loop iteration
