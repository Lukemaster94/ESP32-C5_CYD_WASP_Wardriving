#pragma once

#include <string.h>
#include "wasp_packets.h"

// WASP_PKT_FINDS: scan results from a worker without SD and GPS.
//
//   finds_hdr_t | record | record | ... | crc8
//   record = kind, mac[6], rssi, dt (u16, 10 ms), x (u16), nameLen, name
//
// Neither side needs a shared clock. The header says how old the oldest record
// was when the packet left the worker, dt says how much later each record was
// seen. The Nest turns that into its own millis() and looks up the position.

#define FIND_KIND_BLE    0x01   // unset = WiFi
#define FIND_KIND_MFGR   0x02   // BLE: x holds the manufacturer id
#define FIND_REC_FIXED   13
#define FIND_NAME_MAX    32

typedef struct __attribute__((packed)) {
  uint8_t  type;
  uint8_t  workerMac[6];
  uint8_t  firmwareVer;
  uint16_t bootId;       // random per worker boot, so a restarted seq is not a repeat
  uint16_t seq;
  uint32_t ageMs;        // age of the packet's base time when it was sent
  uint8_t  count;
} finds_hdr_t;           // 17 bytes

struct wasp_find_t {
  bool     ble;
  uint8_t  mac[6];
  int8_t   rssi;
  uint32_t seenMs;       // millis() of whoever holds the struct
  uint8_t  auth;         // WiFi: wifi_auth_mode_t
  uint8_t  channel;      // WiFi
  bool     hasMfgr;      // BLE
  uint16_t mfgrId;       // BLE
  uint8_t  nameLen;
  char     name[FIND_NAME_MAX + 1];
};

struct FindsPacket {
  uint8_t  data[WASP_ESPNOW_MAX];
  uint8_t  len;          // without crc
  uint32_t baseMs;

  finds_hdr_t* hdr() { return (finds_hdr_t*)data; }

  void begin(const uint8_t mac[6], uint16_t bootId, uint32_t base) {
    memset(data, 0, sizeof(finds_hdr_t));
    hdr()->type        = WASP_PKT_FINDS;
    hdr()->firmwareVer = WASP_FIRMWARE_VER;
    hdr()->bootId      = bootId;
    memcpy(hdr()->workerMac, mac, 6);
    len    = sizeof(finds_hdr_t);
    baseMs = base;
  }

  // False = does not fit any more, start another packet.
  bool add(const wasp_find_t& f) {
    uint8_t n = f.nameLen > FIND_NAME_MAX ? FIND_NAME_MAX : f.nameLen;
    if (len + FIND_REC_FIXED + n + 1 > WASP_ESPNOW_MAX) return false;
    int32_t  after = (int32_t)(f.seenMs - baseMs);
    uint32_t dt    = after > 0 ? (uint32_t)after / 10 : 0;
    if (dt > 0xFFFF) dt = 0xFFFF;
    uint16_t x = f.ble ? f.mfgrId : (uint16_t)(f.auth << 8 | f.channel);
    uint8_t* p = data + len;
    p[0] = (f.ble ? FIND_KIND_BLE : 0) | (f.ble && f.hasMfgr ? FIND_KIND_MFGR : 0);
    memcpy(p + 1, f.mac, 6);
    p[7]  = (uint8_t)f.rssi;
    p[8]  = dt & 0xFF;  p[9]  = dt >> 8;
    p[10] = x & 0xFF;   p[11] = x >> 8;
    p[12] = n;
    memcpy(p + FIND_REC_FIXED, f.name, n);
    len += FIND_REC_FIXED + n;
    hdr()->count++;
    return true;
  }

  // Call right before every transmission, also before a retry. Returns the size.
  size_t seal(uint32_t now) {
    hdr()->ageMs = now - baseMs;
    waspSeal(data, len + 1);
    return len + 1;
  }
};

// Walks the records of a received packet. The caller has checked the crc.
struct FindsReader {
  const uint8_t* data;
  size_t         end;     // offset of the crc
  size_t         pos;
  uint8_t        left;
  uint32_t       baseMs;  // in the receiver's millis()

  bool begin(const uint8_t* d, size_t size, uint32_t rxMs) {
    if (size < sizeof(finds_hdr_t) + 1 || d[0] != WASP_PKT_FINDS) return false;
    finds_hdr_t h;
    memcpy(&h, d, sizeof(h));
    data = d; end = size - 1; pos = sizeof(finds_hdr_t);
    left = h.count;
    baseMs = rxMs - h.ageMs;
    return true;
  }

  bool next(wasp_find_t& f) {
    if (left == 0 || pos + FIND_REC_FIXED > end) return false;
    const uint8_t* p = data + pos;
    uint8_t n = p[12];
    if (n > FIND_NAME_MAX || pos + FIND_REC_FIXED + n > end) return false;
    uint16_t x = p[10] | p[11] << 8;
    f.ble     = p[0] & FIND_KIND_BLE;
    f.hasMfgr = p[0] & FIND_KIND_MFGR;
    memcpy(f.mac, p + 1, 6);
    f.rssi    = (int8_t)p[7];
    f.seenMs  = baseMs + (uint32_t)(p[8] | p[9] << 8) * 10;
    f.auth    = f.ble ? 0 : x >> 8;
    f.channel = f.ble ? 0 : x & 0xFF;
    f.mfgrId  = f.ble ? x : 0;
    f.nameLen = n;
    memcpy(f.name, p + FIND_REC_FIXED, n);
    f.name[n] = '\0';
    pos += FIND_REC_FIXED + n;
    left--;
    return true;
  }
};
