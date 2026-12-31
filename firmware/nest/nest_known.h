#pragma once

#include <stdint.h>

// Remembers every WiFi network ever logged, so a trip can tell which ones are
// really new. /known.bin on the SD card holds one bit per hash value: 2 MB, and
// with 100,000 networks about 1 in 170 new ones is taken for a known one.
// When the file is missing it is built from the recordings on the card.
// Log task only. The functions take the SD mutex themselves unless noted.

#define KNOWN_PATH    "/known.bin"
#define KNOWN_BITS    (1UL << 24)
#define KNOWN_HEADER  512

static inline uint32_t knownHash(const uint8_t mac[6]) {
  uint32_t h = 2166136261u;
  for (int i = 0; i < 6; i++) h = (h ^ mac[i]) * 16777619u;
  h ^= h >> 15; h *= 0x85EBCA6Bu; h ^= h >> 13;
  return h & (KNOWN_BITS - 1);
}

// Remembers the network. True = it was never seen before.
bool knownAdd(const uint8_t mac[6]);
// A small step of building the file. True = there is more to do.
bool knownTick();
// Everything on the card has been read. Until then nothing counts as new.
bool knownReady();
void knownFlush();        // SD mutex held
void knownClose();        // SD mutex held. Opens again by itself
