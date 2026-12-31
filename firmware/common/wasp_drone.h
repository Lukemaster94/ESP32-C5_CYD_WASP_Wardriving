#pragma once

#include <string.h>
#include "wasp_packets.h"

// Remote ID of drones (ASTM F3411, ASD-STAN EN 4709-002). A drone broadcasts
// 25-byte messages by Bluetooth or in WiFi beacons. The scanner collects them per
// sender and passes them on as they are, the Nest reads them.

#define WASP_PKT_DRONE     0x0A
#define DRONE_MSG_LEN      25
#define DRONE_MSG_TYPES    6        // 0 id, 1 position, 2 signature, 3 text, 4 pilot, 5 operator id
#define DRONE_WANTED       (1 << 0 | 1 << 1 | 1 << 4)

typedef struct __attribute__((packed)) {
  uint8_t type;
  uint8_t workerMac[6];
  uint8_t mac[6];                   // sender
  int8_t  rssi;
  uint8_t count;
  uint8_t msg[3][DRONE_MSG_LEN];    // only count of them are sent, then the crc
} drone_pkt_t;
#define DRONE_PKT_FIXED  15

// Calls take(message) for a single message or each one in a message pack.
template <class Take>
static inline void droneMessages(const uint8_t* p, size_t len, Take take) {
  if (len < DRONE_MSG_LEN && !(len >= 3 && p[0] >> 4 == 0xF)) return;
  if (p[0] >> 4 != 0xF) { take(p); return; }
  if (p[1] != DRONE_MSG_LEN) return;
  for (int i = 0; i < p[2] && 3 + (i + 1) * DRONE_MSG_LEN <= (int)len; i++) take(p + 3 + i * DRONE_MSG_LEN);
}
