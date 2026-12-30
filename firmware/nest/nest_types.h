#pragma once

#include <stdint.h>
#include <WString.h>
#include "../common/wasp_packets.h"
#include "nest_board.h"   // board selection + touch pins

// ── Pins ──────────────────────────────────────────────────────────────────────
#define TFT_BACKLIGHT  21
#define SD_CS           5
#define SD_SCK         18
#define SD_MISO        19
#define SD_MOSI        23

// ── CYD onboard RGB LED (active LOW) ─────────────────────────────────────────
// JC2432W328C: GPIO 4 is shared with TFT_RST — safe to use after tft.init().
#define NEST_LED_R  4
#define NEST_LED_G  16
#define NEST_LED_B  17

// ── Network ───────────────────────────────────────────────────────────────────
#define WASP_DEFAULT_UPLOAD_TOKEN "waspswarm"
#define HOME_CONNECT_TIMEOUT_MS  15000

// ── Worker registry ───────────────────────────────────────────────────────────
#define MAX_WORKERS        24      // also the number of cells the home screen has room for
#define WORKER_TIMEOUT_MS  30000   // active / in-range; shown as lost after this
#define WORKER_STALE_MS     10000   // cell is only outlined after this
#define WORKER_REMOVE_MS  300000   // free registry slot after 5 min

// ── Colours ───────────────────────────────────────────────────────────────────
constexpr uint16_t rgb565(uint32_t rgb) {
  return ((rgb >> 8) & 0xF800) | ((rgb >> 5) & 0x07E0) | ((rgb >> 3) & 0x001F);
}
#define CLR_BG          rgb565(0x12110D)
#define CLR_PANEL       rgb565(0x2A271E)   // buttons, separators
#define CLR_OUTLINE     rgb565(0x5A5442)   // cells without a scanner
#define CLR_TEXT        rgb565(0xF6F1E3)
#define CLR_MUTED       rgb565(0xA79F8A)   // labels
#define CLR_ACCENT      rgb565(0xFFC61A)   // recording, live scanners
#define CLR_ALARM       rgb565(0xD93A1A)   // areas: finds are being lost
#define CLR_ALARM_TEXT  rgb565(0xFF7A55)   // alarm as text on the dark background

// ── Screen IDs ────────────────────────────────────────────────────────────────
enum ScreenId {
  SCR_HOME = 0,
  SCR_WORKER_DETAIL,
  SCR_SPLIT,         // who scans what
  SCR_SCAN,          // bands of one scanner
  SCR_CHANNELS,      // channels of one band
  SCR_FILE_BROWSER,
  SCR_FILE_LIST,
  SCR_FILE_DELETE,
  SCR_SETTINGS,
  SCR_LOGINS,        // form on the phone
  SCR_ZONE,          // home zone
  SCR_TRIP,          // numbers of one trip
  SCR_TRIPS,         // earlier trips
  SCR_DISPLAY,       // brightness, dimming, calibration
  SCR_MORE,          // display, GPS, antennas, number of scanners
  SCR_GPS,           // satellite systems
  SCR_UPDATE,        // firmware for the scanners
  SCR_DRONES,        // Remote ID
  SCR_ANTENNAS,      // compares the antennas
  SCR_TRIP_MORE,     // bands and encryption of one trip
  SCR_IGNORED,       // choose networks to ignore
};

// ── LED event descriptor ──────────────────────────────────────────────────────
// colour = 24-bit RGB; CYD LED is binary so only non-zero channels are checked.
// flashes = 0 means solid on (used for upload-in-progress indicator).
struct LedEvent {
  uint32_t colour;
  int      flashes;
  int      onMs;
  int      offMs;
};

// ── Worker registry entry ─────────────────────────────────────────────────────
struct worker_entry_t {
  uint8_t  mac[6];
  uint32_t lastSeenMs;
  uint32_t lastSummaryMs;
  int8_t   rssi;
  uint8_t  gpsFix;
  float    lat, lon, altM;
  uint8_t  sats;
  float    hdop;
  uint16_t wifiTotal;
  uint8_t  wifi2g, wifi5g;
  uint16_t bleCount;
  uint32_t cycleCount;
  uint8_t  nodeType;   // 0 = worker, 1 = drone
  bool     offlineNotified;  // track if offline transition has been logged
};

// ── Config struct ─────────────────────────────────────────────────────────────
struct wasp_config_t {
  char homeSsid[64];
  char homePsk[64];
  char apSsid[32];
  char apPsk[32];
  char uploadToken[64];
  char wigleBasicToken[128];
  char wdgwarsApiKey[72];
  float zoneLat, zoneLon;  // home zone, see nest_zone.h
  volatile int zoneM;      // radius, 0 = off
  int  brightness;         // 1 (night) to 5
  int  dimAfterMin;        // 0 = display always bright
  int  scanners;           // expected ones, cells on the home screen. More are shown when heard
  int  gpsMode;            // satellite systems, see nest_gps.h. 0 = leave the module alone
};

// ESP-NOW packet layouts: firmware/common/wasp_packets.h
