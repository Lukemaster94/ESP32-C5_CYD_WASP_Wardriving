#pragma once

#include "nest_antenna.h"

// Runs the antenna comparison of nest_antenna.h on the rig.

#define ANTENNA_TEST_MS    30000
#define ANTENNA_SETTLE_MS  4000     // until every scanner has the test channels

enum AntennaState : uint8_t { ANTENNA_OFF, ANTENNA_RUNNING, ANTENNA_DONE };

// Loop task:
bool         antennaStart();        // false = no memory
void         antennaStop();         // ends the test and forgets the result
AntennaState antennaState();
int          antennaSecondsLeft();
// Only when done:
int          antennaScanners();
const uint8_t* antennaScanner(int i, AntennaResult& out);   // returns its MAC

// Log task: a scanner heard this network.
void antennaFind(const uint8_t from[6], const uint8_t mac[6], uint8_t channel, int8_t rssi);
// Log task: a scanner reported that it runs the test channels.
void antennaJoin(const uint8_t from[6]);
