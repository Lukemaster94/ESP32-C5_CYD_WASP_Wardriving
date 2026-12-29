#include "nest_qr.h"
#include <string.h>

// QR code with everything fixed that the Nest does not need to vary: version 3,
// error correction M, byte mode, mask 0 (ISO/IEC 18004).
#define DATA_BYTES 44
#define ECC_BYTES  26

static uint8_t gfMul(uint8_t a, uint8_t b) {
  uint8_t r = 0;
  for (; b; b >>= 1) {
    if (b & 1) r ^= a;
    a = (a << 1) ^ (a & 0x80 ? 0x1D : 0);
  }
  return r;
}

// Reed-Solomon remainder of code[0..DATA_BYTES), stored right behind it.
static void addEcc(uint8_t* code) {
  uint8_t gen[ECC_BYTES] = {};      // generator without its leading 1
  gen[ECC_BYTES - 1] = 1;
  uint8_t root = 1;
  for (int i = 0; i < ECC_BYTES; i++) {
    for (int k = 0; k < ECC_BYTES; k++) {
      gen[k] = gfMul(gen[k], root);
      if (k + 1 < ECC_BYTES) gen[k] ^= gen[k + 1];
    }
    root = gfMul(root, 2);
  }
  uint8_t* ecc = code + DATA_BYTES;
  memset(ecc, 0, ECC_BYTES);
  for (int i = 0; i < DATA_BYTES; i++) {
    uint8_t f = code[i] ^ ecc[0];
    memmove(ecc, ecc + 1, ECC_BYTES - 1);
    ecc[ECC_BYTES - 1] = 0;
    for (int k = 0; k < ECC_BYTES; k++) ecc[k] ^= gfMul(gen[k], f);
  }
}

bool qrEncode(const char* text, uint32_t rows[QR_SIZE]) {
  size_t len = strlen(text);
  if (len > QR_MAX_TEXT) return false;

  // Mode 0100 and the 8 bit length shift the text by half a byte.
  uint8_t code[DATA_BYTES + ECC_BYTES] = {};
  code[0] = 0x40 | len >> 4;
  code[1] = len << 4;
  for (size_t i = 0; i < len; i++) {
    code[i + 1] |= (uint8_t)text[i] >> 4;
    code[i + 2]  = (uint8_t)text[i] << 4;
  }
  for (int i = len + 2, pad = 0xEC; i < DATA_BYTES; i++, pad ^= 0xEC ^ 0x11) code[i] = pad;
  addEcc(code);

  uint32_t fixed[QR_SIZE] = {};     // modules that carry no data
  memset(rows, 0, QR_SIZE * sizeof(rows[0]));
  auto set = [&](int x, int y, bool dark) {
    fixed[y] |= 1UL << x;
    if (dark) rows[y] |= 1UL << x;
    else      rows[y] &= ~(1UL << x);
  };

  for (int i = 0; i < QR_SIZE; i++) { set(6, i, i % 2 == 0); set(i, 6, i % 2 == 0); }
  static const uint8_t finder[3][2] = { {3, 3}, {QR_SIZE - 4, 3}, {3, QR_SIZE - 4} };
  for (auto& c : finder)
    for (int dy = -4; dy <= 4; dy++)
      for (int dx = -4; dx <= 4; dx++) {
        int x = c[0] + dx, y = c[1] + dy;
        if (x < 0 || y < 0 || x >= QR_SIZE || y >= QR_SIZE) continue;
        int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy, d = ax > ay ? ax : ay;
        set(x, y, d != 2 && d != 4);
      }
  for (int dy = -2; dy <= 2; dy++)
    for (int dx = -2; dx <= 2; dx++)
      set(22 + dx, 22 + dy, dx == -2 || dx == 2 || dy == -2 || dy == 2 || (!dx && !dy));

  // Format information for level M with mask 0, written twice.
  const uint16_t format = 0x5412;
  for (int i = 0; i < 15; i++) {
    bool bit = format >> i & 1;
    if (i < 6)       set(8, i, bit);
    else if (i < 8)  set(8, i + 1, bit);
    else if (i == 8) set(7, 8, bit);
    else             set(14 - i, 8, bit);
    if (i < 8) set(QR_SIZE - 1 - i, 8, bit);
    else       set(8, QR_SIZE - 15 + i, bit);
  }
  set(8, QR_SIZE - 8, true);

  int n = 0;
  for (int right = QR_SIZE - 1; right > 0; right -= 2) {
    if (right == 6) right = 5;
    bool up = ((right + 1) & 2) == 0;
    for (int v = 0; v < QR_SIZE; v++)
      for (int k = 0; k < 2; k++) {
        int x = right - k, y = up ? QR_SIZE - 1 - v : v;
        if (fixed[y] >> x & 1) continue;
        bool bit = n < (int)sizeof(code) * 8 && (code[n >> 3] >> (7 - (n & 7)) & 1);
        n++;
        if (bit != ((x + y) % 2 == 0)) rows[y] |= 1UL << x;
      }
  }
  return true;
}
