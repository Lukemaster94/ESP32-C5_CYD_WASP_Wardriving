#pragma once

#include "nest_types.h"

extern wasp_config_t cfg;

bool loadConfig();
// Writes home WiFi, WiGLE token and WDGWars key of next into /wasp.cfg, keeps
// every other line, and uses them from now on. Returns what went wrong, or nullptr.
const char* saveLogins(const wasp_config_t& next);
const char* saveHomeZone(float lat, float lon, int radiusM);   // radius 0 = off
const char* saveNumber(const char* key, int value);            // one line, does not touch cfg
const char* saveDisplay(int brightness, int dimAfterMin);
bool parseNestLedEvent(const String& val, LedEvent& ev);
