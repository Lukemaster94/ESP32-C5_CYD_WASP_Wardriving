#pragma once

#include "worker_types.h"

// Drone mode: no SD, no GPS. Every scan goes to the Nest by ESP-NOW right away,
// the Nest adds position and time. Packets wait in RAM while the Nest is away.

bool relayBegin();   // false = out of memory
void relayCycle();   // all chosen channels once, BLE when it is due
