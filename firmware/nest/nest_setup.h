#pragma once

#include "nest_types.h"

// Setup mode: the Nest swaps its own WiFi for "WASP-Setup" with a one-time
// password and serves a form for home WiFi, WiGLE token and WDGWars key.

#define SETUP_SSID     "WASP-Setup"
#define SETUP_ADDRESS  "192.168.4.1"

enum SetupState : uint8_t {
  SETUP_OFF,
  SETUP_SCANNING,    // looking for home networks to suggest
  SETUP_OPEN,        // WiFi and form are available
  SETUP_SAVED,       // done, the WiFi closes in a moment
};

void setupRoutes();             // before server.begin()

// Loop task only:
void        setupStart();
void        setupStop();
void        setupTick();
SetupState  setupState();
const char* setupPassword();
bool        setupPhoneJoined();
