#pragma once

#include "nest_types.h"

extern char     lastWigleStr[32];
extern char     lastWdgStr[32];
extern volatile bool nestRadioFailed;   // ESP-NOW did not come back after an upload

enum HomeStatus : uint8_t { HOME_IDLE = 0, HOME_OK, HOME_FAILED, HOME_NOTHING, HOME_NO_WIFI, HOME_PARTIAL };
extern uint8_t  homeStatus;

void runHomeUploads();
void requestHomeUpload();
void startHomeUploadTask();
bool isHomeUploadRunning();
void homeUploadStage(char* out, size_t len);   // "WiGLE, 45 %" for the screen
