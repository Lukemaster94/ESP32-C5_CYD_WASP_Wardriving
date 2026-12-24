#pragma once
#include "nest_types.h"

void touchBegin();
bool touchRead(int* px, int* py);  // true while touched; fills calibrated pixel coords
void touchDiag();                  // raw-state print, at most 1Hz; call every loop iteration
