#include "nest_display.h"
#include "nest_config.h"
#include "nest_files.h"
#include "nest_gfx.h"
#include "nest_gps.h"
#include "nest_home.h"
#include "nest_log.h"
#include "nest_registry.h"
#include "nest_scan_cfg.h"
#include "nest_touch.h"
#include "nest_ui.h"
#include "../common/wasp_mac.h"
#include <Arduino.h>

TFT_eSPI tft = TFT_eSPI();

extern bool sdOk;

#define W 240

// ── Buttons ──────────────────────────────────────────────────────────────────
// Every build registers its touch areas again, so what is drawn and what reacts
// can never drift apart.
enum TargetId : uint8_t {
  T_NONE = 0,
  T_BACK, T_FILES, T_OPTIONS, T_WORKER_FILES, T_PREV, T_NEXT,
  T_UPLOAD, T_CALIBRATE, T_DELETE, T_KEEP,
  T_SCAN, T_TOGGLE_2G, T_TOGGLE_5G, T_TOGGLE_BLE, T_PICK_2G, T_PICK_5G,
  T_SPLIT, T_AUTO, T_MANUAL, T_APPLY, T_ALL, T_NONE_ON, T_QUICK,
  T_CELL   = 32,     // + cell index
  T_ROW    = 48,     // + row on this page
  T_REMOVE = 64,     // + row on this page
  T_SPLIT_ROW = 80,  // + cell index
  T_CHANNEL = 96,    // + channel index
};

struct Target { uint8_t id; int16_t x, y, w, h; };
static Target  targets[36];
static int     targetCount = 0;
static uint8_t pressed     = T_NONE;

static bool target(uint8_t id, int x, int y, int w, int h) {
  if (targetCount < (int)(sizeof(targets) / sizeof(targets[0])))
    targets[targetCount++] = { id, (int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h };
  return pressed == id;
}

static void button(uint8_t id, int x, int y, int w, int h, const char* label,
                   uint16_t bg = CLR_PANEL, uint16_t fg = CLR_TEXT) {
  bool down = target(id, x, y, w, h);
  gfxRect(x, y, w, h, 6, down ? CLR_TEXT : bg);
  gfxText(fontBold, x + w / 2, y + h / 2, ALIGN_CENTER, down ? CLR_BG : fg, label, w - 6);
}

static void header(const char* title) {
  bool down = target(T_BACK, 0, 0, 64, 52);
  gfxRect(8, 6, 44, 38, 6, down ? CLR_TEXT : CLR_PANEL);
  gfxText(fontCount, 30, 22, ALIGN_CENTER, down ? CLR_BG : CLR_TEXT, "‹");
  gfxText(fontBold, 64, 25, ALIGN_LEFT, CLR_TEXT, title, W - 72);
}

static void infoRow(int y, const char* label, const char* value, uint16_t color = CLR_TEXT) {
  int lw = gfxTextWidth(fontBody, label);
  gfxText(fontBody, 12, y, ALIGN_LEFT, CLR_MUTED, label);
  gfxText(fontBold, W - 12, y, ALIGN_RIGHT, color, value, W - 24 - lw - 10);
}

static void centerNote(const char* a, const char* b = "") {
  gfxText(fontBold, W / 2, 146, ALIGN_CENTER, CLR_TEXT, a, W - 16);
  gfxText(fontBody, W / 2, 174, ALIGN_CENTER, CLR_MUTED, b, W - 16);
}

// ── Number formats ───────────────────────────────────────────────────────────
static const char* fmtCount(uint32_t n, char* buf, size_t len) {
  if (n >= 1000000)
    snprintf(buf, len, "%lu,%02lu Mio", (unsigned long)(n / 1000000),
             (unsigned long)(n % 1000000 / 10000));
  else if (n >= 1000)
    snprintf(buf, len, "%lu.%03lu", (unsigned long)(n / 1000), (unsigned long)(n % 1000));
  else
    snprintf(buf, len, "%lu", (unsigned long)n);
  return buf;
}

static const char* fmtAge(uint32_t ms, char* buf, size_t len) {
  uint32_t s = ms / 1000;
  if (s < 120)       snprintf(buf, len, "vor %lu s", (unsigned long)s);
  else if (s < 7200) snprintf(buf, len, "vor %lu min", (unsigned long)(s / 60));
  else               snprintf(buf, len, "vor %lu h", (unsigned long)(s / 3600));
  return buf;
}

static const char* fmtSize(uint32_t bytes, char* buf, size_t len) {
  if (bytes < 1024)          snprintf(buf, len, "unter 1 KB");
  else if (bytes < 10240000) snprintf(buf, len, "%lu KB", (unsigned long)(bytes / 1024));
  else snprintf(buf, len, "%lu,%lu MB", (unsigned long)(bytes / 1048576),
                (unsigned long)(bytes % 1048576 * 10 / 1048576));
  return buf;
}

// ── Scanner cells ────────────────────────────────────────────────────────────
// A scanner keeps its cell until the Nest restarts, even when the registry has
// dropped it. That way a failed board stays visible.
#define CELLS 6

enum CellState : uint8_t { CELL_EMPTY, CELL_LIVE, CELL_STALE, CELL_LOST };
struct Cell {
  CellState      state;
  worker_entry_t w;         // last known values
};
static Cell cells[CELLS];
static int  selectedCell = 0;

static void updateCells() {
  worker_entry_t snap[MAX_WORKERS];
  taskENTER_CRITICAL(&gLock);
  memcpy(snap, workers, sizeof(snap));
  taskEXIT_CRITICAL(&gLock);
  uint32_t now = millis();

  for (const worker_entry_t& w : snap) {
    if (w.lastSeenMs == 0) continue;
    Cell* slot = nullptr;
    for (Cell& c : cells)
      if (c.state != CELL_EMPTY && memcmp(c.w.mac, w.mac, 6) == 0) slot = &c;
    bool active = now - w.lastSeenMs < WORKER_TIMEOUT_MS;
    // Newcomer: a free cell first, then the one of a lost scanner.
    for (Cell& c : cells) if (!slot && active && c.state == CELL_EMPTY) slot = &c;
    for (Cell& c : cells) if (!slot && active && c.state == CELL_LOST)  slot = &c;
    if (!slot) continue;
    slot->w     = w;
    slot->state = CELL_LIVE;
  }
  for (Cell& c : cells) {
    if (c.state == CELL_EMPTY) continue;
    uint32_t age = now - c.w.lastSeenMs;
    c.state = age < WORKER_STALE_MS ? CELL_LIVE : age < WORKER_TIMEOUT_MS ? CELL_STALE : CELL_LOST;
  }
}

static int countCells(bool lost) {
  int n = 0;
  for (const Cell& c : cells)
    if (c.state != CELL_EMPTY && (c.state == CELL_LOST) == lost) n++;
  return n;
}

static void shortMac(const uint8_t mac[6], char* buf, size_t len) {
  snprintf(buf, len, "%02X:%02X", mac[4], mac[5]);
}

// ── Finds in the last minute ─────────────────────────────────────────────────
#define RATE_STEP_MS 5000
#define RATE_STEPS   13     // the oldest is 60 s back

static uint32_t rowsPerMinute = 0;

static void updateRate() {
  static uint32_t past[RATE_STEPS] = {};   // total at the last steps, oldest at next
  static int      next   = 0;
  static uint32_t stepMs = 0;
  uint32_t rows = nestLogStats().rows;
  while (millis() - stepMs >= RATE_STEP_MS) {
    past[next] = rows;
    next = (next + 1) % RATE_STEPS;
    stepMs += RATE_STEP_MS;
  }
  rowsPerMinute = rows - past[next];
}

// ── HOME ─────────────────────────────────────────────────────────────────────
enum Level : uint8_t { LEVEL_OK, LEVEL_WAIT, LEVEL_ALARM };
struct Status {
  Level       level;
  const char* title;
  char        detail[40];
};

// The most important thing first: is the rig recording, and if not, why?
static Status rigStatus(const NestLogStats& log) {
  Status s = { LEVEL_ALARM, "", "" };
  int live = countCells(false), lost = countCells(true);
  auto detail = [&s](const char* t) { strncpy(s.detail, t, sizeof(s.detail) - 1); };

  if (isHomeUploadRunning()) {
    s.level = LEVEL_WAIT; s.title = "Upload läuft"; detail("Scannen ist solange pausiert");
    return s;
  }
  if (nestRadioFailed) { s.title = "Funk gestört"; detail("Bitte Nest neu starten"); return s; }
  if (!sdOk)           { s.title = "Keine SD-Karte"; detail("Einstecken und Nest neu starten"); return s; }
  if (log.sdFailed)    { s.title = "SD-Fehler"; detail("Funde werden nicht gespeichert"); return s; }
#ifdef NEST_GPS_RX
  GpsStatus gps = gpsStatus();
  if (gps.state == GPS_ABSENT) {
    s.title = "GPS antwortet nicht"; detail("Kabel an IO22 prüfen");
    return s;
  }
  if (gps.state != GPS_FIX || gps.last.utc == 0) {
    s.title = "GPS sucht Satelliten"; detail("Funde werden nicht gespeichert");
    return s;
  }
#endif
  if (live == 0) {
    s.level = lost ? LEVEL_ALARM : LEVEL_WAIT;
    s.title = lost ? "Kein Scanner erreichbar" : "Wartet auf Scanner";
    detail("Strom an den XIAO prüfen");
    return s;
  }
  s.level = LEVEL_OK;
  s.title = "Zeichnet auf";
  if (lost) {
    s.level = LEVEL_WAIT;
    snprintf(s.detail, sizeof(s.detail), "%d Scanner, %d ausgefallen", live, lost);
    return s;
  }
#ifdef NEST_GPS_RX
  snprintf(s.detail, sizeof(s.detail), "%u Satelliten, %d Scanner", gps.last.sats, live);
#else
  snprintf(s.detail, sizeof(s.detail), "%d Scanner", live);
#endif
  return s;
}

static void drawCell(int i) {
  const Cell& c = cells[i];
  const int R = 32;
  int row = i / 3;
  int cx = 36 + (i % 3) * 67 + row * 34, cy = 164 + row * 57;
  if (c.state == CELL_EMPTY) {
    gfxHex(cx, cy, R, CLR_OUTLINE);
    gfxHex(cx, cy, R - 2, CLR_BG);
    return;
  }
  bool down = target(T_CELL + i, cx - 33, cy - 28, 66, 56);
  bool live = c.state == CELL_LIVE;
  uint16_t edge = down ? CLR_TEXT : c.state == CELL_LOST ? CLR_ALARM : CLR_ACCENT;
  gfxHex(cx, cy, R, edge);
  if (!live && !down) gfxHex(cx, cy, R - 2, CLR_BG);
  uint16_t ink = live || down ? CLR_BG : CLR_TEXT;

  char num[12], mac[8];
  shortMac(c.w.mac, mac, sizeof(mac));
  if (c.state == CELL_LOST) {
    gfxText(fontBold, cx, cy - 7, ALIGN_CENTER, ink, "weg");
  } else {
    if (c.w.lastSummaryMs) snprintf(num, sizeof(num), "%u", (unsigned)(c.w.wifiTotal + c.w.bleCount));
    else                   strcpy(num, "…");
    bool fits = gfxTextWidth(fontCount, num) <= 56;
    gfxText(fits ? fontCount : fontBold, cx, cy - 7, ALIGN_CENTER, ink, num, 60);
  }
  gfxText(fontBody, cx, cy + 14, ALIGN_CENTER, ink, mac);
}

static void buildHome() {
  NestLogStats log = nestLogStats();
  Status s = rigStatus(log);
  if (s.level == LEVEL_ALARM) gfxRect(0, 0, W, 52, 0, CLR_ALARM);
  uint16_t titleColor  = s.level == LEVEL_OK ? CLR_ACCENT : CLR_TEXT;
  uint16_t detailColor = CLR_TEXT;
  if (s.level == LEVEL_WAIT) detailColor = CLR_ACCENT;
  gfxText(fontBold, 12, 17, ALIGN_LEFT, titleColor, s.title, W - 20);
  gfxText(fontBody, 12, 38, ALIGN_LEFT, detailColor, s.detail, W - 20);

  char buf[24];
  gfxText(fontHero, 12, 80, ALIGN_LEFT, CLR_TEXT, fmtCount(log.rows, buf, sizeof(buf)), 170);
  gfxText(fontBody, 12, 112, ALIGN_LEFT, CLR_MUTED, "Funde gespeichert");
  gfxText(fontCount, W - 12, 86, ALIGN_RIGHT, rowsPerMinute ? CLR_TEXT : CLR_MUTED,
          fmtCount(rowsPerMinute, buf, sizeof(buf)), 60);
  gfxText(fontBody, W - 12, 112, ALIGN_RIGHT, CLR_MUTED, "pro Minute");

  for (int i = 0; i < CELLS; i++) drawCell(i);

  button(T_SPLIT,     4, 270, 74, 44, "Kanäle");
  button(T_FILES,    83, 270, 74, 44, "Dateien");
  button(T_OPTIONS, 162, 270, 74, 44, "Setup");
}

// ── ONE SCANNER ──────────────────────────────────────────────────────────────
static void signalBars(int x, int bottom, int rssi) {
  for (int i = 0; i < 4; i++) {
    static const int need[4] = { -127, -75, -65, -55 };
    int h = 5 + i * 4;
    gfxRect(x + i * 7, bottom - h, 5, h, 0, rssi >= need[i] ? CLR_ACCENT : CLR_PANEL);
  }
}

static void buildScanner() {
  const Cell& c = cells[selectedCell];
  const worker_entry_t& w = c.w;
  char buf[32];
  char mac[8];
  shortMac(w.mac, mac, sizeof(mac));
  snprintf(buf, sizeof(buf), "Scanner %s", mac);
  header(buf);

  int y = 72;
  const int step = 31;
  bool lost = c.state == CELL_LOST;
  infoRow(y, "Zuletzt gehört", fmtAge(millis() - w.lastSeenMs, buf, sizeof(buf)),
          lost ? CLR_ALARM_TEXT : CLR_TEXT);
  y += step;
  snprintf(buf, sizeof(buf), "%d dBm", w.rssi);
  infoRow(y, "Funk zum Nest", buf, lost ? CLR_MUTED : CLR_TEXT);
  if (!lost) signalBars(124, y + 8, w.rssi);
  y += step + 6;

  gfxRect(12, y - 20, W - 24, 1, 0, CLR_PANEL);
  uint16_t col = lost ? CLR_MUTED : CLR_TEXT;
  if (!w.lastSummaryMs) {
    gfxText(fontBody, 12, y, ALIGN_LEFT, CLR_MUTED, "Noch keine Runde fertig");
    y += step * 4;
  } else {
    snprintf(buf, sizeof(buf), "%u", w.wifi2g);                       infoRow(y, "WLAN 2,4 GHz", buf, col); y += step;
    snprintf(buf, sizeof(buf), "%u", w.wifi5g);                       infoRow(y, "WLAN 5 GHz", buf, col);   y += step;
    snprintf(buf, sizeof(buf), "%u", w.bleCount);                     infoRow(y, "Bluetooth", buf, col);    y += step;
    unsigned tenths = (scanRoundMs(w.mac) + 50) / 100;
    if (tenths) snprintf(buf, sizeof(buf), "%u,%u s", tenths / 10, tenths % 10);
    else        strcpy(buf, "…");
    infoRow(y, "Dauer einer Runde", buf, col);
    y += step;
  }

  // Drones hand everything to the Nest. Workers with their own GPS and SD do not.
  if (w.nodeType == 1) {
    char full[18];
    formatMacColon(w.mac, full, sizeof(full));
    gfxText(fontBody, W / 2, 255, ALIGN_CENTER, CLR_MUTED, full);
    button(T_SCAN, 8, 270, W - 16, 44, "Band und Kanäle");
  } else {
    infoRow(y, "GPS", w.gpsFix ? "Fix" : "sucht", col);
    button(T_WORKER_FILES, 8, 270, W - 16, 44, "Dateien ansehen");
  }
}

// ── BANDS AND CHANNELS ───────────────────────────────────────────────────────
// Changes stay in this draft until "Übernehmen", so the scanner is told once.
static uint8_t    scanMac[6];
static scan_cfg_t draft     = {};
static bool       pick5g    = false;    // which band SCR_CHANNELS edits
static bool       scanError = false;
static bool       edited    = false;    // untouched drafts follow the automatic

#define SCAN_2G_QUICK  ((1 << 1) | (1 << 6) | (1 << 11))
#define SCAN_5G_QUICK  (0x1FUL << 21 | 0x0FUL << 1)   // 36-48 and 149-165, no radar channels

static void bandRow(int y, const char* name, bool on, uint8_t toggleId, uint8_t pickId,
                    uint32_t mask, int total) {
  bool down = target(toggleId, 8, y, pickId ? 124 : W - 16, 50);
  uint16_t bg = down ? CLR_TEXT : on ? CLR_ACCENT : CLR_PANEL;
  gfxRect(8, y, 124, 50, 6, bg);
  gfxText(fontBold, 70, y + 25, ALIGN_CENTER, on || down ? CLR_BG : CLR_MUTED, name);
  if (!on) {
    gfxText(fontBody, 144, y + 25, ALIGN_LEFT, CLR_MUTED, "aus");
  } else if (!pickId) {
    gfxText(fontBody, 144, y + 25, ALIGN_LEFT, CLR_TEXT, "an");
  }
  if (!pickId) return;
  if (on) {
    char buf[16];
    snprintf(buf, sizeof(buf), "%d von %d", __builtin_popcount(mask), total);
    bool d = target(pickId, 136, y, 96, 50);
    gfxRect(136, y, 96, 50, 6, d ? CLR_TEXT : CLR_PANEL);
    gfxText(fontBody, 146, y + 25, ALIGN_LEFT, d ? CLR_BG : CLR_TEXT, buf);
    gfxText(fontCount, 224, y + 23, ALIGN_RIGHT, d ? CLR_BG : CLR_MUTED, "›");
  }
}

// "1-13, 36-48": neighbours in the channel list are joined.
static void channelText(uint32_t mask, bool is5g, char* out, size_t len) {
  int count = is5g ? SCAN_5G_COUNT : SCAN_2G_COUNT;
  uint32_t all = is5g ? SCAN_5G_ALL : SCAN_2G_ALL;
  auto number = [is5g](int i) { return is5g ? SCAN_5G_CHANNELS[i] : i + 1; };
  for (int i = 0; i < count; i++) {
    if (!(mask >> (i + 1) & 1)) continue;
    int last = i;
    for (int k = i + 1; k < count; k++) {
      if (mask >> (k + 1) & 1)     last = k;
      else if (all >> (k + 1) & 1) break;     // off. Forbidden channels do not split a range
    }
    size_t used = strlen(out);
    if (used >= len - 1) return;
    const char* sep = used ? ", " : "";
    if (last == i) snprintf(out + used, len - used, "%s%d", sep, number(i));
    else           snprintf(out + used, len - used, "%s%d-%d", sep, number(i), number(last));
    i = last;
  }
}

static void buildSplit() {
  header("Kanäle");
  bool automatic = scanAutoGet();
  button(T_AUTO,     8, 54, 110, 42, "Automatik", automatic ? CLR_ACCENT : CLR_PANEL,
         automatic ? CLR_BG : CLR_MUTED);
  button(T_MANUAL, 122, 54, 110, 42, "Von Hand", automatic ? CLR_PANEL : CLR_ACCENT,
         automatic ? CLR_MUTED : CLR_BG);
  if (scanError)
    gfxText(fontBody, W - 8, 25, ALIGN_RIGHT, CLR_ALARM_TEXT, "nicht gespeichert");

  int y = 104;
  for (int i = 0; i < CELLS; i++) {
    const Cell& c = cells[i];
    if (c.state == CELL_EMPTY || c.w.nodeType != 1) continue;   // workers with SD scan everything
    if (target(T_SPLIT_ROW + i, 0, y, W, 35)) gfxRect(4, y, W - 8, 33, 6, CLR_PANEL);
    char mac[8], text[40] = "";
    shortMac(c.w.mac, mac, sizeof(mac));
    scan_cfg_t cfg;
    ScanCfgState state = scanCfgGet(c.w.mac, cfg);
    channelText(cfg.ch2g, false, text, sizeof(text));
    channelText(cfg.ch5g, true, text, sizeof(text));
    if (cfg.ble) snprintf(text + strlen(text), sizeof(text) - strlen(text), "%sBT", text[0] ? ", " : "");
    bool lost = c.state == CELL_LOST;
    gfxText(fontBold, 12, y + 16, ALIGN_LEFT, lost ? CLR_MUTED : CLR_TEXT, mac);
    gfxText(fontBody, 74, y + 16, ALIGN_LEFT,
            lost ? CLR_ALARM_TEXT : state == SCAN_CFG_APPLIED ? CLR_TEXT : CLR_ACCENT,
            lost ? "weg" : text, 142);
    gfxText(fontCount, W - 10, y + 14, ALIGN_RIGHT, CLR_MUTED, "›");
    y += 35;
  }
  if (y == 104) centerNote("Noch kein Scanner da");
}

static void buildScan() {
  scan_cfg_t   wanted;
  ScanCfgState state = scanCfgGet(scanMac, wanted);
  if (!edited) draft = wanted;

  char buf[32], mac[8];
  shortMac(scanMac, mac, sizeof(mac));
  snprintf(buf, sizeof(buf), "Scanner %s", mac);
  header(buf);
  bandRow( 58, "2,4 GHz",   draft.ch2g != 0, T_TOGGLE_2G,  T_PICK_2G, draft.ch2g, SCAN_2G_COUNT);
  bandRow(116, "5 GHz",     draft.ch5g != 0, T_TOGGLE_5G,  T_PICK_5G, draft.ch5g, __builtin_popcount(SCAN_5G_ALL));
  bandRow(174, "Bluetooth", draft.ble  != 0, T_TOGGLE_BLE, T_NONE, 0, 0);

  if (!scanCfgValid(draft)) {
    gfxText(fontBody, W / 2, 246, ALIGN_CENTER, CLR_ALARM_TEXT, "Mindestens eins muss an sein");
  } else if (scanError) {
    gfxText(fontBody, W / 2, 246, ALIGN_CENTER, CLR_ALARM_TEXT, "Speichern hat nicht geklappt");
  }
  if (!scanCfgSame(draft, wanted)) {
    if (scanCfgValid(draft))
      button(T_APPLY, 8, 264, W - 16, 50, scanAutoGet() ? "Von Hand übernehmen" : "Übernehmen",
             CLR_ACCENT, CLR_BG);
    return;
  }
  const Cell& c = cells[selectedCell];
  bool away = c.state == CELL_LOST && memcmp(c.w.mac, scanMac, 6) == 0;
  const char* text = away ? "Kommt an, sobald er wieder funkt"
                   : state == SCAN_CFG_APPLIED && scanAutoGet() ? "Automatisch zugeteilt"
                   : state == SCAN_CFG_APPLIED ? "Scanner nutzt diese Kanäle"
                   : state == SCAN_CFG_PENDING ? "Wird übertragen…"
                   :                             "Noch keine Rückmeldung";
  gfxText(fontBody, W / 2, 288, ALIGN_CENTER,
          state == SCAN_CFG_APPLIED && !away ? CLR_TEXT : CLR_ACCENT, text, W - 8);
}

static void buildChannels() {
  int      count = pick5g ? SCAN_5G_COUNT : SCAN_2G_COUNT;
  uint32_t all   = pick5g ? SCAN_5G_ALL : SCAN_2G_ALL;
  uint32_t mask  = pick5g ? draft.ch5g : draft.ch2g;
  char buf[32];
  snprintf(buf, sizeof(buf), "%s: %d von %d", pick5g ? "5 GHz" : "2,4 GHz",
           __builtin_popcount(mask), __builtin_popcount(all));
  header(buf);

  int cols = pick5g ? 5 : 4;
  int pw = pick5g ? 45 : 56, ph = pick5g ? 38 : 50;
  int shown = 0;
  for (int i = 0; i < count; i++) {
    if (!(all >> (i + 1) & 1)) continue;   // not allowed in this country
    int x = 8 + shown % cols * pw, y = 54 + shown / cols * ph;
    shown++;
    bool on   = mask >> (i + 1) & 1;
    bool down = target(T_CHANNEL + i, x, y, pw, ph);
    gfxRect(x, y, pw - 4, ph - 4, 5, down ? CLR_TEXT : on ? CLR_ACCENT : CLR_PANEL);
    snprintf(buf, sizeof(buf), "%d", pick5g ? SCAN_5G_CHANNELS[i] : i + 1);
    gfxText(fontBold, x + (pw - 4) / 2, y + (ph - 4) / 2, ALIGN_CENTER,
            on || down ? CLR_BG : CLR_MUTED, buf);
  }
  // The driver may only listen on radar channels, which takes longer.
  if (pick5g)
    gfxText(fontBody, W / 2, 255, ALIGN_CENTER, CLR_MUTED, "52 bis 140 dauern länger", W - 16);
  button(T_ALL,       8, 270, 62, 44, "Alle");
  button(T_NONE_ON,  74, 270, 68, 44, "Keine");
  button(T_QUICK,   146, 270, 86, 44, pick5g ? "Schnell" : "1 6 11");
}

static void setMask(uint32_t mask) {
  if (pick5g) draft.ch5g = mask;
  else        draft.ch2g = (uint16_t)mask;
  edited = true;
}

static void openScan(int cell) {
  selectedCell = cell;
  memcpy(scanMac, cells[selectedCell].w.mac, 6);
  scanCfgGet(scanMac, draft);
  scanError = false;
  edited    = false;
  uiPush(SCR_SCAN);
}

// ── FILES ────────────────────────────────────────────────────────────────────
#define FILE_ROWS  4
#define FILE_ROW_H 52

static int     page = 0;
static int     deleteIndex = -1;
static bool    sdReading   = false;
static uint8_t fileMessage = 0;       // 1 = deleting failed

// Shows a note instead of the list. False = draw the list.
static bool fileNote(int entries) {
  if (sdReading)                      centerNote("Liest SD-Karte…");
  else if (!sdOk)                     centerNote("Keine SD-Karte", "Einstecken und Nest neu starten");
  else if (filesState() == FILES_BUSY) centerNote("SD-Karte ist beschäftigt", "Gleich noch mal versuchen");
  else if (entries == 0)              centerNote("Noch keine Dateien", "Die erste entsteht mit GPS-Fix");
  else return false;
  return true;
}

static void pager(int entries) {
  int pages = (entries + FILE_ROWS - 1) / FILE_ROWS;
  if (page >= pages) page = max(0, pages - 1);
  if (pages < 2) return;
  char buf[32];
  snprintf(buf, sizeof(buf), "%d von %d", page + 1, pages);
  gfxText(fontBody, W / 2, 292, ALIGN_CENTER, CLR_MUTED, buf);
  if (page > 0)         button(T_PREV,   8, 270, 64, 44, "‹");
  if (page < pages - 1) button(T_NEXT, 168, 270, 64, 44, "›");
}

static void buildFolders() {
  header("Dateien");
  int n = folderCount();
  if (fileNote(n)) return;
  pager(n);
  for (int r = 0; r < FILE_ROWS && page * FILE_ROWS + r < n; r++) {
    const FolderEntry& f = folderAt(page * FILE_ROWS + r);
    int y = 54 + r * FILE_ROW_H;
    bool down = target(T_ROW + r, 0, y, W, FILE_ROW_H);
    if (down) gfxRect(4, y, W - 8, FILE_ROW_H - 2, 6, CLR_PANEL);
    char name[24], info[40], size[16];
    if (f.isNest) strcpy(name, "Dieses Nest");
    else snprintf(name, sizeof(name), "Scanner %.2s:%.2s", f.mac12 + 8, f.mac12 + 10);
    snprintf(info, sizeof(info), "%d %s, %s", f.files, f.files == 1 ? "Datei" : "Dateien",
             fmtSize(f.bytes, size, sizeof(size)));
    gfxText(fontBold, 12, y + 16, ALIGN_LEFT, CLR_TEXT, name);
    gfxText(fontBody, 12, y + 37, ALIGN_LEFT, CLR_MUTED, info);
    gfxText(fontCount, W - 16, y + 24, ALIGN_RIGHT, CLR_MUTED, "›");
  }
}

static const char* fileStateText(const FileEntry& f) {
  switch (f.state) {
    case FILE_OPEN:     return "läuft gerade";
    case FILE_UPLOADED: return "hochgeladen";
    case FILE_NEW:      return "neu";
    default:            return "";
  }
}

static void buildFiles() {
  header("Dateien");
  int n = fileCount();
  if (fileNote(n)) return;
  pager(n);
  for (int r = 0; r < FILE_ROWS && page * FILE_ROWS + r < n; r++) {
    const FileEntry& f = fileAt(page * FILE_ROWS + r);
    int y = 54 + r * FILE_ROW_H;
    char title[32], info[48], size[16];
    fileTitle(f, title, sizeof(title));
    snprintf(info, sizeof(info), "%s, %s", fmtSize(f.bytes, size, sizeof(size)), fileStateText(f));
    gfxText(fontBold, 12, y + 16, ALIGN_LEFT, CLR_TEXT, title, 176);
    gfxText(fontBody, 12, y + 37, ALIGN_LEFT, f.state == FILE_OPEN ? CLR_ACCENT : CLR_MUTED,
            f.state == FILE_OPEN ? fileStateText(f) : info, 176);
    if (f.state != FILE_OPEN) {
      bool down = target(T_REMOVE + r, 184, y, 56, FILE_ROW_H);
      gfxRect(192, y + 5, 40, 40, 6, down ? CLR_TEXT : CLR_PANEL);
      gfxText(fontCount, 212, y + 25, ALIGN_CENTER, down ? CLR_BG : CLR_TEXT, "×");
    }
    gfxRect(12, y + FILE_ROW_H - 2, W - 24, 1, 0, CLR_PANEL);
  }
}

static void buildDelete() {
  if (deleteIndex < 0 || deleteIndex >= fileCount()) return;
  const FileEntry& f = fileAt(deleteIndex);
  char title[32], info[48], size[16];
  fileTitle(f, title, sizeof(title));
  snprintf(info, sizeof(info), "%s, %s", fmtSize(f.bytes, size, sizeof(size)), fileStateText(f));
  gfxText(fontBold, W / 2, 50, ALIGN_CENTER, CLR_TEXT, "Datei löschen?");
  gfxText(fontBold, W / 2, 92, ALIGN_CENTER, CLR_ACCENT, title, W - 16);
  gfxText(fontBody, W / 2, 118, ALIGN_CENTER, CLR_MUTED, info, W - 16);
  if (fileMessage)
    gfxText(fontBody, W / 2, 150, ALIGN_CENTER, CLR_ALARM_TEXT, "Löschen hat nicht geklappt");
  button(T_DELETE, 8, 176, W - 16, 56, "Löschen", CLR_ALARM);
  button(T_KEEP,   8, 244, W - 16, 56, "Behalten");
}

// ── OPTIONS ──────────────────────────────────────────────────────────────────
static bool uploadConfigured() {
  return cfg.homeSsid[0] && (cfg.wigleBasicToken[0] || cfg.wdgwarsApiKey[0]);
}

static void buildOptions() {
  char wigle[sizeof(lastWigleStr)], wdg[sizeof(lastWdgStr)];
  taskENTER_CRITICAL(&gLock);
  memcpy(wigle, lastWigleStr, sizeof(wigle));
  memcpy(wdg,   lastWdgStr,   sizeof(wdg));
  taskEXIT_CRITICAL(&gLock);

  header("Setup");
  infoRow( 70, "Heim-WLAN", cfg.homeSsid[0] ? cfg.homeSsid : "fehlt");
  infoRow(100, "WiGLE",   cfg.wigleBasicToken[0] ? wigle : "kein Token");
  infoRow(130, "WDGWars", cfg.wdgwarsApiKey[0]   ? wdg   : "kein Schlüssel");

  bool running = isHomeUploadRunning();
  const char* note;
  uint16_t noteColor = CLR_MUTED;
  if (running)                  { note = "Scannen ist solange pausiert"; noteColor = CLR_ACCENT; }
  else if (!sdOk)               note = "Keine SD-Karte";
  else if (!uploadConfigured()) note = "Zugangsdaten fehlen in wasp.cfg";
  else if (homeStatus == HOME_FAILED)  { note = "Letzter Upload ging schief"; noteColor = CLR_ALARM_TEXT; }
  else if (homeStatus == HOME_NOTHING) note = "Nichts Neues zum Hochladen";
  else if (homeStatus == HOME_OK)      note = "Alles hochgeladen";
  else                                 note = "Hält den Scan kurz an";
  gfxText(fontBody, W / 2, 162, ALIGN_CENTER, noteColor, note, W - 16);

  if (running || !sdOk || !uploadConfigured()) {
    gfxRect(8, 180, W - 16, 56, 6, CLR_PANEL);
    gfxText(fontBold, W / 2, 208, ALIGN_CENTER, CLR_MUTED, running ? "Lädt hoch…" : "Jetzt hochladen");
  } else {
    button(T_UPLOAD, 8, 180, W - 16, 56, "Jetzt hochladen", CLR_ACCENT, CLR_BG);
  }
#ifdef TOUCH_XPT2046
  button(T_CALIBRATE, 8, 258, W - 16, 56, "Touch neu einstellen");
#endif
}

// ── Boot and calibration ─────────────────────────────────────────────────────
void drawBootMsg(const char* msg) {
  gfxBegin();
  gfxHex(W / 2, 124, 84, CLR_ACCENT);
  gfxText(fontHero, W / 2, 124, ALIGN_CENTER, CLR_BG, "WASP");
  gfxText(fontBody, W / 2, 262, ALIGN_CENTER, CLR_MUTED, msg, W - 16);
  gfxEnd();
}

void drawCalibration(int x, int y, bool retry) {
  gfxBegin();
  gfxText(fontBold, W / 2, 144, ALIGN_CENTER, CLR_TEXT, "Touch einstellen");
  gfxText(fontBody, W / 2, 170, ALIGN_CENTER, CLR_MUTED,
          retry ? "Noch mal, genau auf das Kreuz" : "Kreuz gedrückt halten", W - 8);
  if (x >= 0) {
    gfxRect(x - 12, y - 1, 25, 3, 0, CLR_ACCENT);
    gfxRect(x - 1, y - 12, 3, 25, 0, CLR_ACCENT);
  }
  gfxEnd();
}

void displayBegin() {
  tft.init();
  tft.setRotation(0);
}

// ── Screen selection ─────────────────────────────────────────────────────────
void refreshDisplay() {
  updateCells();
  updateRate();
  targetCount = 0;
  gfxBegin();
  switch (uiCurrent()) {
    case SCR_HOME:          buildHome();    break;
    case SCR_WORKER_DETAIL: buildScanner(); break;
    case SCR_SPLIT:         buildSplit();    break;
    case SCR_SCAN:          buildScan();     break;
    case SCR_CHANNELS:      buildChannels(); break;
    case SCR_FILE_BROWSER:  buildFolders(); break;
    case SCR_FILE_LIST:     buildFiles();   break;
    case SCR_FILE_DELETE:   buildDelete();  break;
    case SCR_SETTINGS:      buildOptions(); break;
  }
  gfxEnd();
}

// Reading the card takes a moment, so say so first.
static void readFolders() {
  sdReading = true;  refreshDisplay();
  loadFolders();
  sdReading = false;
}

static void readFiles(const char* mac12) {
  sdReading = true;  refreshDisplay();
  loadFiles(mac12);
  sdReading = false;
}

static void trigger(uint8_t id) {
  if (id >= T_CHANNEL) {
    setMask((pick5g ? draft.ch5g : draft.ch2g) ^ (1UL << (id - T_CHANNEL + 1)));
    return;
  }
  if (id >= T_SPLIT_ROW) { openScan(id - T_SPLIT_ROW); return; }
  if (id >= T_REMOVE) {
    deleteIndex = page * FILE_ROWS + id - T_REMOVE;
    fileMessage = 0;
    uiPush(SCR_FILE_DELETE);
    return;
  }
  if (id >= T_ROW) {
    char mac12[13];
    strcpy(mac12, folderAt(page * FILE_ROWS + id - T_ROW).mac12);
    page = 0;
    uiPush(SCR_FILE_LIST);
    readFiles(mac12);
    return;
  }
  if (id >= T_CELL) {
    selectedCell = id - T_CELL;
    uiPush(SCR_WORKER_DETAIL);
    return;
  }
  switch (id) {
    case T_BACK:
      page = 0;
      uiPop();
      break;
    case T_FILES:
      page = 0;
      uiPush(SCR_FILE_BROWSER);
      readFolders();
      if (folderCount() == 1) {        // a list with one entry is only an extra tap
        uiPop();
        uiPush(SCR_FILE_LIST);
        readFiles(folderAt(0).mac12);
      }
      break;
    case T_WORKER_FILES: {
      char mac12[13];
      formatMac12(cells[selectedCell].w.mac, mac12, sizeof(mac12));
      page = 0;
      uiPush(SCR_FILE_LIST);
      readFiles(mac12);
      break;
    }
    case T_SCAN:       openScan(selectedCell); break;
    case T_TOGGLE_2G:  draft.ch2g = draft.ch2g ? 0 : SCAN_2G_ALL; edited = true; break;
    case T_TOGGLE_5G:  draft.ch5g = draft.ch5g ? 0 : SCAN_5G_ALL; edited = true; break;
    case T_TOGGLE_BLE: draft.ble  = !draft.ble; edited = true; break;
    case T_PICK_2G:    pick5g = false; uiPush(SCR_CHANNELS); break;
    case T_PICK_5G:    pick5g = true;  uiPush(SCR_CHANNELS); break;
    case T_ALL:        setMask(pick5g ? SCAN_5G_ALL : SCAN_2G_ALL); break;
    case T_NONE_ON:    setMask(0); break;
    case T_QUICK:      setMask(pick5g ? SCAN_5G_QUICK : SCAN_2G_QUICK); break;
    case T_SPLIT:      scanError = false; uiPush(SCR_SPLIT); break;
    case T_AUTO:       scanError = !scanAutoSet(true);  break;
    case T_MANUAL:     scanError = !scanAutoSet(false); break;
    case T_APPLY:
      scanError = (scanAutoGet() && !scanAutoSet(false)) || !scanCfgSet(scanMac, draft);
      edited = scanError;
      break;
    case T_OPTIONS: uiPush(SCR_SETTINGS); break;
    case T_PREV:    page--; break;
    case T_NEXT:    page++; break;
    case T_KEEP:    uiPop(); break;
    case T_DELETE:
      if (deleteFile(deleteIndex)) uiPop();
      else                         fileMessage = 1;
      break;
    case T_UPLOAD:    requestHomeUpload(); break;
    case T_CALIBRATE: touchCalibrate();    break;
  }
}

void uiPress(int px, int py) {
  for (int i = 0; i < targetCount; i++) {
    const Target& t = targets[i];
    if (px >= t.x && px < t.x + t.w && py >= t.y && py < t.y + t.h) {
      pressed = t.id;
      refreshDisplay();
      return;
    }
  }
}

void uiRelease(bool fire) {
  uint8_t id = pressed;
  if (id == T_NONE) return;
  pressed = T_NONE;
  // The page may have changed under the finger, an upload can start or end.
  bool there = false;
  for (int i = 0; i < targetCount; i++) there |= targets[i].id == id;
  if (fire && there) trigger(id);
  refreshDisplay();
}
