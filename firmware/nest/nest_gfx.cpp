#include "nest_gfx.h"
#include "nest_fonts.h"
#include "nest_qr.h"
#include "nest_display.h"
#include <Arduino.h>
#include <math.h>
#include <string.h>

#define SCREEN_W   240
#define SCREEN_H   320
#define MAX_SHAPES  88        // 24 lost scanners on the home screen need 86
#define MAX_TEXT    40
#define TEXT_POOL  512        // all texts of one screen, the fullest one needs 225

enum ShapeKind : uint8_t { SHAPE_RECT, SHAPE_HEX, SHAPE_TEXT, SHAPE_QR };

struct Shape {
  int16_t         x, y, w, h;    // everything the shape may touch
  uint16_t        color;
  ShapeKind       kind;
  uint8_t         size;          // corner radius, inner radius of the hexagon, QR scale
  int16_t         baseline;
  uint16_t        text;          // where it starts in texts, 0 = none
  const GfxFont4* font;
};

static Shape   lists[2][MAX_SHAPES];
static int     counts[2]  = {0, 0};
static char    texts[2][TEXT_POOL];         // the first byte stays empty
static int     textEnd[2] = {1, 1};
static int     cur        = 0;
static bool    firstPaint = true;
static volatile bool painting = false;
// Changed columns per row, empty when x0 >= x1.
static uint8_t dirtyX0[SCREEN_H], dirtyX1[SCREEN_H];

// ── Text ─────────────────────────────────────────────────────────────────────
static uint16_t nextCode(const char*& s) {
  uint8_t c = (uint8_t)*s++;
  if (c < 0x80) return c;
  int more = c >= 0xE0 ? 2 : 1;
  uint16_t code = c & (more == 2 ? 0x0F : 0x1F);
  while (more-- && (*s & 0xC0) == 0x80) code = (code << 6) | (*s++ & 0x3F);
  return code;
}

static const GfxGlyph* findGlyph(const GfxFont4& f, uint16_t code) {
  int lo = 0, hi = f.count - 1;
  while (lo <= hi) {
    int mid = (lo + hi) / 2;
    if (f.glyphs[mid].code == code) return &f.glyphs[mid];
    if (f.glyphs[mid].code < code) lo = mid + 1;
    else                           hi = mid - 1;
  }
  return nullptr;
}

int gfxTextWidth(const GfxFont4& font, const char* s) {
  int w = 0;
  while (*s) {
    const GfxGlyph* g = findGlyph(font, nextCode(s));
    if (g) w += g->advance;
  }
  return w;
}

// ── Building the list ────────────────────────────────────────────────────────
static Shape* addShape(ShapeKind kind, int x, int y, int w, int h, uint16_t color) {
  if (counts[cur] >= MAX_SHAPES) {
    Serial.println("[GFX] too many shapes");
    return nullptr;
  }
  Shape* s = &lists[cur][counts[cur]++];
  memset(s, 0, sizeof(*s));
  s->kind = kind;
  s->x = x; s->y = y; s->w = w; s->h = h;
  s->color = color;
  return s;
}

static bool addText(Shape* s, const char* text) {
  size_t size = strlen(text) + 1;
  if (textEnd[cur] + size > TEXT_POOL) {
    Serial.println("[GFX] too many texts");
    counts[cur]--;
    return false;
  }
  s->text = textEnd[cur];
  memcpy(texts[cur] + s->text, text, size);
  textEnd[cur] += size;
  return true;
}

void gfxBegin() {
  cur = 1 - cur;
  counts[cur]  = 0;
  textEnd[cur] = 1;
}

void gfxRect(int x, int y, int w, int h, int radius, uint16_t color) {
  Shape* s = addShape(SHAPE_RECT, x, y, w, h, color);
  if (s) s->size = radius;
}

void gfxHex(int cx, int cy, int inner, uint16_t color) {
  int outer = (int)ceilf(inner * 1.1547f) + 1;
  Shape* s = addShape(SHAPE_HEX, cx - inner - 1, cy - outer, 2 * inner + 2, 2 * outer, color);
  if (s) s->size = inner;
}

void gfxText(const GfxFont4& font, int x, int y, GfxAlign align, uint16_t color,
             const char* utf8, int maxW) {
  char buf[MAX_TEXT];
  strncpy(buf, utf8, sizeof(buf) - 1);
  buf[sizeof(buf) - 1] = '\0';
  int len = strlen(buf);
  int w   = gfxTextWidth(font, buf);
  bool cut = w > maxW || strlen(utf8) >= sizeof(buf);
  while (cut && len > 0) {
    // Drop one whole UTF-8 character, then try with the ellipsis.
    do len--; while (len > 0 && (buf[len] & 0xC0) == 0x80);
    if (len + 4 > MAX_TEXT) continue;
    strcpy(buf + len, "…");
    w = gfxTextWidth(font, buf);
    if (w <= maxW) break;
  }
  if (!buf[0]) return;
  if (align == ALIGN_CENTER) x -= w / 2;
  if (align == ALIGN_RIGHT)  x -= w;
  int cap = font.capHeight;
  int baseline = y + (cap + 1) / 2;
  // Room for umlaut dots above and descenders below.
  Shape* s = addShape(SHAPE_TEXT, x - 2, baseline - cap * 3 / 2, w + 4, cap * 2, color);
  if (!s) return;
  s->font     = &font;
  s->baseline = baseline;
  addText(s, buf);
}

// One code at a time is enough, so its modules live outside the list.
static uint32_t qrRows[QR_SIZE];

void gfxQr(int x, int y, int scale, uint16_t color, const char* text) {
  Shape* s = addShape(SHAPE_QR, x, y, QR_SIZE * scale, QR_SIZE * scale, color);
  if (!s) return;
  s->size = scale;
  static char encoded[QR_MAX_TEXT + 1] = "";
  if (!addText(s, text) || strcmp(encoded, text) == 0) return;
  strlcpy(encoded, text, sizeof(encoded));
  qrEncode(encoded, qrRows);
}

// ── Painting ─────────────────────────────────────────────────────────────────
static inline void blend(uint16_t& dst, uint16_t src, int alpha) {   // alpha 0..32
  if (alpha <= 0) return;
  if (alpha >= 32) { dst = src; return; }
  uint32_t d = (dst | (uint32_t)dst << 16) & 0x07E0F81F;
  uint32_t s = (src | (uint32_t)src << 16) & 0x07E0F81F;
  uint32_t r = ((d * (32 - alpha) + s * alpha) >> 5) & 0x07E0F81F;
  dst = (uint16_t)(r | r >> 16);
}

static void paintRect(const Shape& s, int row, uint16_t* line, int x0, int x1) {
  int   r    = s.size;
  float dy   = 0;
  int   in   = row - s.y;
  if (in < r)             dy = r - (in + 0.5f);
  else if (in >= s.h - r) dy = in + 0.5f - (s.h - r);
  int from = max(x0, (int)s.x), to = min(x1, s.x + s.w);
  for (int x = from; x < to; x++) {
    int   ix = x - s.x;
    float dx = 0;
    if (ix < r)             dx = r - (ix + 0.5f);
    else if (ix >= s.w - r) dx = ix + 0.5f - (s.w - r);
    if (dx > 0 && dy > 0) blend(line[x], s.color, (int)((r - sqrtf(dx * dx + dy * dy) + 0.5f) * 32));
    else                  line[x] = s.color;
  }
}

static void paintHex(const Shape& s, int row, uint16_t* line, int x0, int x1) {
  float cx = s.x + s.w * 0.5f, dy = fabsf(row + 0.5f - (s.y + s.h * 0.5f));
  int from = max(x0, (int)s.x), to = min(x1, s.x + s.w);
  for (int x = from; x < to; x++) {
    float dx = fabsf(x + 0.5f - cx);
    float d  = max(dx, dx * 0.5f + dy * 0.8660f) - s.size;
    blend(line[x], s.color, (int)((0.5f - d) * 32));
  }
}

static void paintText(const Shape& s, int row, uint16_t* line, int x0, int x1) {
  int pen = s.x + 2;
  const char* p = texts[cur] + s.text;
  while (*p) {
    const GfxGlyph* g = findGlyph(*s.font, nextCode(p));
    if (!g) continue;
    int gy = row - (s.baseline + g->y);
    if (gy >= 0 && gy < g->h) {
      const uint8_t* bits = s.font->bits + g->offset + gy * ((g->w + 1) / 2);
      for (int i = 0; i < g->w; i++) {
        int x = pen + g->x + i;
        if (x < x0 || x >= x1) continue;
        int a = (i & 1) ? bits[i / 2] & 15 : bits[i / 2] >> 4;
        blend(line[x], s.color, (a * 32 + 7) / 15);
      }
    }
    pen += g->advance;
  }
}

static void paintQr(const Shape& s, int row, uint16_t* line, int x0, int x1) {
  uint32_t bits = qrRows[(row - s.y) / s.size];
  for (int x = max(x0, (int)s.x); x < min(x1, s.x + s.w); x++)
    if (bits >> ((x - s.x) / s.size) & 1) line[x] = s.color;
}

static void markDirty(const Shape& s) {
  int x0 = max(0, (int)s.x), x1 = min(SCREEN_W, s.x + s.w);
  for (int y = max(0, (int)s.y); y < min(SCREEN_H, s.y + s.h); y++) {
    dirtyX0[y] = min((int)dirtyX0[y], x0);
    dirtyX1[y] = max((int)dirtyX1[y], x1);
  }
}

// The text may have moved in the pool, so it is compared by content.
static bool sameShape(const Shape& a, const Shape& b) {      // a = new, b = old
  return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h && a.color == b.color &&
         a.kind == b.kind && a.size == b.size && a.baseline == b.baseline && a.font == b.font &&
         strcmp(texts[cur] + a.text, texts[1 - cur] + b.text) == 0;
}

void gfxEnd() {
  const Shape* now  = lists[cur];
  const Shape* prev = lists[1 - cur];
  memset(dirtyX0, firstPaint ? 0 : SCREEN_W, sizeof(dirtyX0));
  memset(dirtyX1, firstPaint ? SCREEN_W : 0, sizeof(dirtyX1));
  firstPaint = false;
  for (int i = 0; i < max(counts[0], counts[1]); i++) {
    bool inNow = i < counts[cur], inPrev = i < counts[1 - cur];
    if (inNow && inPrev && sameShape(now[i], prev[i])) continue;
    if (inNow)  markDirty(now[i]);
    if (inPrev) markDirty(prev[i]);
  }

  static uint16_t line[SCREEN_W];
  painting = true;
  tft.startWrite();
  for (int y = 0; y < SCREEN_H;) {
    int x0 = dirtyX0[y], x1 = dirtyX1[y];
    int end = y + 1;
    while (end < SCREEN_H && dirtyX0[end] == x0 && dirtyX1[end] == x1) end++;
    if (x0 < x1) {
      tft.setAddrWindow(x0, y, x1 - x0, end - y);
      for (int row = y; row < end; row++) {
        for (int x = x0; x < x1; x++) line[x] = CLR_BG;
        for (int i = 0; i < counts[cur]; i++) {
          const Shape& s = now[i];
          if (row < s.y || row >= s.y + s.h) continue;
          if (s.kind == SHAPE_RECT)     paintRect(s, row, line, x0, x1);
          else if (s.kind == SHAPE_HEX) paintHex(s, row, line, x0, x1);
          else if (s.kind == SHAPE_QR)  paintQr(s, row, line, x0, x1);
          else                          paintText(s, row, line, x0, x1);
        }
        tft.pushColors(line + x0, x1 - x0, true);
      }
    }
    y = end;
  }
  tft.endWrite();
  painting = false;
}

bool gfxPainting() { return painting; }
