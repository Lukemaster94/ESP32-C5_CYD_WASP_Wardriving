#pragma once

#include <mbedtls/md.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "wasp_packets.h"

// Firmware updates for the scanners over the air, Nest and Worker side.
//
// About every 5 s a scanner says which build it runs (INFO) and listens for a
// moment. The Nest answers with a KEY when the scanner has none yet, or with an
// UPDATE when one was started on its screen. The scanner then joins the Nest's
// WiFi, loads /worker.bin and restarts.
//
// The key is made up by the Nest and given to a scanner once, the first time they
// meet after flashing by USB. From then on the scanner takes updates only from
// that Nest: the UPDATE packet carries the SHA-256 of the file, signed with the
// key. Without this anybody nearby could put their own firmware on the scanners.

#define WASP_PKT_INFO      0x07
#define WASP_PKT_KEY       0x08
#define WASP_PKT_UPDATE    0x09

#define UPDATE_SSID        "WASP-Update"
#define UPDATE_PATH        "/worker.bin"
#define UPDATE_KEY_LEN     16
#define UPDATE_BUILD_LEN   4        // first bytes of the image's ELF hash
#define UPDATE_NVS         "wasp-upd"

enum : uint8_t { INFO_HAS_KEY = 1, INFO_CAN_UPDATE = 2 };
enum UpdateError : uint8_t { UPDATE_OK, UPDATE_NO_WIFI, UPDATE_NO_FILE, UPDATE_BROKEN, UPDATE_FLASH, UPDATE_ROLLED_BACK };

typedef struct __attribute__((packed)) {
  uint8_t  type;
  uint8_t  workerMac[6];
  uint32_t nonce;                    // random per start, so an old UPDATE is worth nothing
  uint8_t  build[UPDATE_BUILD_LEN];
  uint8_t  flags;
  uint8_t  error;                    // UpdateError of the last try
  uint8_t  keyCheck[4];              // proves which key it has without telling it
  uint8_t  crc;
} info_pkt_t;

typedef struct __attribute__((packed)) {
  uint8_t  type;
  uint8_t  workerMac[6];
  uint32_t nonce;
  uint8_t  key[UPDATE_KEY_LEN];
  uint8_t  crc;
} key_pkt_t;

typedef struct __attribute__((packed)) {
  uint8_t  type;
  uint8_t  workerMac[6];
  uint32_t nonce;
  uint32_t size;
  uint8_t  sha[32];
  uint8_t  sign[16];                 // over everything before it
  uint8_t  crc;
} update_pkt_t;

static inline void updateMac(const uint8_t key[UPDATE_KEY_LEN], const void* data, size_t len, uint8_t out[32]) {
  mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, UPDATE_KEY_LEN, (const uint8_t*)data, len, out);
}

static inline void updateSign(const uint8_t key[UPDATE_KEY_LEN], const update_pkt_t& p, uint8_t out[16]) {
  uint8_t full[32];
  updateMac(key, &p, offsetof(update_pkt_t, sign), full);
  memcpy(out, full, 16);
}

static inline void updateKeyCheck(const uint8_t key[UPDATE_KEY_LEN], const uint8_t mac[6], uint32_t nonce, uint8_t out[4]) {
  uint8_t in[15] = { 'c', 'h', 'e', 'c', 'k' }, full[32];
  memcpy(in + 5, mac, 6);
  memcpy(in + 11, &nonce, 4);
  updateMac(key, in, sizeof(in), full);
  memcpy(out, full, 4);
}

// Password of the WiFi the file is loaded over.
static inline void updatePassword(const uint8_t key[UPDATE_KEY_LEN], char out[17]) {
  uint8_t full[32];
  updateMac(key, "wifi", 4, full);
  for (int i = 0; i < 8; i++) snprintf(out + 2 * i, 3, "%02x", full[i]);
}
