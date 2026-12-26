#pragma once
#include "nest_types.h"

#define UI_STACK_MAX 6

ScreenId uiCurrent();
void     uiPush(ScreenId s);
void     uiPop();
void     uiHome();
void     handleTouch();
