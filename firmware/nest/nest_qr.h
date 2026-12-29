#pragma once

#include <stdint.h>

#define QR_SIZE      29     // version 3
#define QR_MAX_TEXT  42     // bytes that fit at error correction level M

// Bit x of rows[y] is set for a dark module. False when the text is too long.
bool qrEncode(const char* text, uint32_t rows[QR_SIZE]);
