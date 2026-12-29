#pragma once

// Home zone: a circle in which nothing is saved. Its centre is moved by a random
// bit, because the middle of a perfect hole in the map would be the front door.

bool        inHomeZone(float lat, float lon);
// Around the given place. Returns what went wrong, or nullptr.
const char* homeZoneSet(float lat, float lon, int radiusM);
const char* homeZoneOff();
