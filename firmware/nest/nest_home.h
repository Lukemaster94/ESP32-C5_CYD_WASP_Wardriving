#pragma once

#include "nest_types.h"

extern char     lastWigleStr[32];
extern char     lastWdgStr[32];
extern volatile bool nestRadioFailed;   // ESP-NOW did not come back after an upload

enum HomeStatus : uint8_t { HOME_IDLE = 0, HOME_OK, HOME_FAILED, HOME_NOTHING };
extern uint8_t  homeStatus;

void restoreNestAP();
void runHomeUploads();
void requestHomeUpload();
void startHomeUploadTask();
bool isHomeUploadRunning();
