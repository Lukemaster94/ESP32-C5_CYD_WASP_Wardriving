#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

// Shared ESP-NOW constants and packet layouts (Nest + Worker must match).
#define ESPNOW_CHANNEL        1
#define WASP_PKT_SUMMARY      0x01
#define WASP_PKT_HEARTBEAT    0x02
#define WASP_PKT_FINDS        0x03   // layout in wasp_finds.h
#define WASP_PKT_HELLO        0x04
#define WASP_PKT_SCAN_CFG     0x05
#define WASP_PKT_SCAN_STATE   0x06
#define WASP_FIRMWARE_VER     19
#define WASP_ESPNOW_MAX       250    // ESP-NOW v1 payload limit
#define WASP_MAX_AGE_MS       120000 // finds older than this have no position any more

static inline uint8_t waspCrc8(const uint8_t* data, size_t len) {
  uint8_t crc = 0;
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (int b = 0; b < 8; b++)
      crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x07) : (uint8_t)(crc << 1);
  }
  return crc;
}

static inline void waspSeal(void* pkt, size_t size) {
  uint8_t* b = (uint8_t*)pkt;
  b[size - 1] = waspCrc8(b, size - 1);
}

static inline bool waspVerify(const void* pkt, size_t size) {
  const uint8_t* b = (const uint8_t*)pkt;
  return b[size - 1] == waspCrc8(b, size - 1);
}

typedef struct __attribute__((packed)) {
  uint8_t type;
  uint8_t workerMac[6];
  uint8_t nodeType;      // 0 = worker (SD), 1 = drone (sends finds to the Nest)
  uint8_t firmwareVer;
  uint8_t seq;
  uint8_t crc;
} heartbeat_t;           // 11 bytes

// What a drone scans right now. The Nest answers each one with a scan_cfg_pkt_t.
typedef struct __attribute__((packed)) {
  uint8_t  type;
  uint8_t  workerMac[6];
  uint8_t  firmwareVer;
  uint16_t ch2g;         // fields of scan_cfg_t, see wasp_scan_cfg.h
  uint32_t ch5g;
  uint8_t  ble;
  uint16_t roundMs;      // duration of the last complete round, 0 = none yet
  uint8_t  crc;
} scan_state_t;          // 18 bytes

// Broadcast by the Nest, only the named worker applies it.
typedef struct __attribute__((packed)) {
  uint8_t  type;
  uint8_t  workerMac[6];
  uint16_t ch2g;
  uint32_t ch5g;
  uint8_t  ble;
  uint8_t  crc;
} scan_cfg_pkt_t;        // 15 bytes

// Broadcast by the Nest when a worker sent its heartbeat to everyone.
typedef struct __attribute__((packed)) {
  uint8_t type;
  uint8_t nestMac[6];
  uint8_t firmwareVer;
  uint8_t crc;
} nest_hello_t;          // 9 bytes

typedef struct __attribute__((packed)) {
  uint8_t  type;
  uint8_t  workerMac[6];
  uint8_t  gpsFix;
  float    lat, lon, altM;
  uint8_t  sats;
  float    hdop;
  uint16_t wifiTotal;
  uint8_t  wifi2g, wifi5g;
  uint16_t bleCount;
  int8_t   bestRssi;
  uint32_t cycleCount;
  uint8_t  firmwareVer;
  uint8_t  seq;
  uint8_t  crc;
} scan_summary_t;          // 39 bytes
