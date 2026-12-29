#pragma once

#include <stddef.h>
#include <stdint.h>

// WiFi networks the user does not want in the log, such as the car's hotspot.
// Only the Ignored screen puts one on the list. It offers what is nearby, with
// networks that ride along (see nest_fellow.h) on top. The list is kept in
// /ignore.csv on the SD card: one MAC,name per line.

#define IGNORE_MAX  40
#define NEARBY_MAX  24

struct IgnoreEntry {
  uint8_t mac[6];
  char    name[33];
  int8_t  rssi;        // nearby only
  bool    rides;       // nearby only: travels with the rig
};

bool ignoreHas(const uint8_t mac[6]);
bool ignoreSet(const uint8_t mac[6], const char* name, bool on);   // false = list full

// Log task: a network that is not ignored was just heard.
void nearbySeen(const uint8_t mac[6], const char* name, int8_t rssi, bool rides, uint32_t now);
// The list to choose from: ignored ones, then riding along, then the strongest.
int  ignoreChoices(IgnoreEntry out[IGNORE_MAX + NEARBY_MAX]);

void ignoreLoad();     // SD mutex held
void ignoreSaveTick(); // log task: writes the file after a change
