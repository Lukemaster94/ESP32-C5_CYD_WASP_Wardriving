#pragma once

#include "worker_types.h"
#include "../common/wasp_drone.h"

// Collects the Remote ID broadcasts of drones while scanning, for the Nest.

void droneBegin();                       // listens to WiFi beacons too
// From Bluetooth: service data of UUID FFFA.
void droneBluetooth(const uint8_t mac[6], int8_t rssi, const uint8_t* data, size_t len);
void droneFlush();                       // sends what is new. Radio is on the ESP-NOW channel
