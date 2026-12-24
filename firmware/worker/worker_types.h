#pragma once

#include <cstdint>
#include "../common/wasp_packets.h"

// ── Nest AP ───────────────────────────────────────────────────────────────────
#define NEST_UPLOAD_PORT      8080
#define WASP_DEFAULT_UPLOAD_TOKEN "waspswarm"

// ── SD card pins ──────────────────────────────────────────────────────────────
#define SD_CS    25
#define SD_SCK    8
#define SD_MISO   9
#define SD_MOSI  10

// ── LED ────────────────────────────────────────────────────────────────────────
#define LED_COUNT             1
#define GPS_DETECT_MS         2000
#define GPS_FEED_MS           500

#define MAX_BLE_PER_CYCLE     128

// ── Nest MAC default: unknown, the worker asks and the Nest answers ───────────
// Set nestMac in worker.cfg or over serial to pin one Nest.
static const uint8_t NEST_MAC_DEFAULT[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// ── LED type enum ─────────────────────────────────────────────────────────────
enum LedType { LED_WS2812, LED_RGB4PIN };

// ── LED event descriptor ──────────────────────────────────────────────────────
// Holds colour + timing for one named LED state.
// flashes=0 in evGPSAcquire / evConnecting means "continuous toggle" (inline loops).
struct LedEvent {
  uint32_t colour;
  int      flashes;
  int      onMs;
  int      offMs;
};

// ── WiFi scan result ──────────────────────────────────────────────────────────
struct WiFiScanResult {
  int total, g2, g5;
  int8_t bestRssi;
};

// ESP-NOW packet layouts: firmware/common/wasp_packets.h
