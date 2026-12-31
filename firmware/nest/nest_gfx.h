#pragma once

#include <stdint.h>

// Flicker-free drawing for the Nest. A screen is described from scratch as a
// list of shapes. gfxEnd() compares it with the last list and sends only the
// changed pixels, each one exactly once and already blended. Loop task only.

struct GfxGlyph {
  uint16_t code, offset;
  uint8_t  w, h;
  int8_t   x, y;       // from the pen position on the baseline
  uint8_t  advance;
};

struct GfxFont4 {
  const uint8_t*  bits;     // 4 bit alpha, rows padded to a byte
  const GfxGlyph* glyphs;   // sorted by code
  uint16_t        count;
  uint8_t         capHeight;
};

extern const GfxFont4 fontBody, fontBold, fontCount, fontHero;

enum GfxAlign : uint8_t { ALIGN_LEFT, ALIGN_CENTER, ALIGN_RIGHT };

void gfxBegin();
void gfxRect(int x, int y, int w, int h, int radius, uint16_t color);
// Honeycomb cell standing on a corner. inner = distance from centre to edge.
void gfxHex(int cx, int cy, int inner, uint16_t color);
// y is the middle of the capital letters. Text wider than maxW ends in "…".
void gfxText(const GfxFont4& font, int x, int y, GfxAlign align, uint16_t color,
             const char* utf8, int maxW = 240);
// QR code without its quiet zone, scale pixels per module. Up to 42 characters.
void gfxQr(int x, int y, int scale, uint16_t color, const char* text);
int  gfxTextWidth(const GfxFont4& font, const char* utf8);
void gfxEnd();
// True while pixels are being sent. Background work on the same core waits then.
bool gfxPainting();
