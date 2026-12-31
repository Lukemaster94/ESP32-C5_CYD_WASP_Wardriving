#pragma once

#include "nest_types.h"

extern char     lastWigleStr[32];
extern char     lastWdgStr[32];
extern volatile bool nestRadioFailed;   // ESP-NOW did not come back after an upload

enum HomeStatus : uint8_t { HOME_IDLE = 0, HOME_OK, HOME_FAILED, HOME_NOTHING, HOME_NO_WIFI, HOME_PARTIAL, HOME_ONLY_HOME, HOME_UNSURE };
extern uint8_t  homeStatus;

void runHomeUploads();
void requestHomeUpload();
uint32_t homeLowestHeap();      // free memory at its lowest since the start
// Home WiFi is in range and there is something to send.
bool homeUploadReady();
void homeWifiHeard(int8_t rssi, uint32_t ms);   // log task
void homeFilesChanged();                        // look at the card again
void homeUploadTick();                          // upload task, blocks while uploading
bool isHomeUploadRunning();
void homeUploadStage(char* out, size_t len);   // "WiGLE, 45 %" for the screen
