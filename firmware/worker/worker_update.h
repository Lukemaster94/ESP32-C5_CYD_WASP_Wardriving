#pragma once

#include "worker_types.h"

// Firmware from the Nest, see common/wasp_update.h.

void updateBegin(bool drone);                         // at the start, after WiFi is on
void updateOnPacket(const uint8_t* data, int len);    // ESP-NOW callback: KEY and UPDATE
// Reports the running build now and then and installs an update when one is
// offered. Restarts on success. Radio is on the ESP-NOW channel.
void updateTick();
// Goes back to the old build when the new one never reaches the Nest. Call it always.
void updateTrialTick();
