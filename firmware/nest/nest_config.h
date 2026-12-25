#pragma once

#include "nest_types.h"

extern wasp_config_t cfg;

bool loadConfig();
// Writes home WiFi, WiGLE token and WDGWars key of next into /wasp.cfg, keeps
// every other line, and uses them from now on. Returns what went wrong, or nullptr.
const char* saveLogins(const wasp_config_t& next);
bool parseNestLedEvent(const String& val, LedEvent& ev);
