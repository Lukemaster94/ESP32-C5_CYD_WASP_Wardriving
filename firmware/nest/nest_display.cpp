#include "nest_display.h"
#include "nest_config.h"
#include "nest_files.h"
#include "nest_gfx.h"
#include "nest_gps.h"
#include "nest_home.h"
#include "nest_ignore.h"
#include "nest_log.h"
#include "nest_registry.h"
#include "nest_scan_cfg.h"
#include "nest_setup.h"
#include "nest_touch.h"
#include "nest_trip.h"
#include "nest_ui.h"
#include "nest_upload_state.h"
#include "nest_zone.h"
#include "../common/wasp_mac.h"
#include <Arduino.h>
#include <time.h>

TFT_eSPI tft = TFT_eSPI();

extern bool sdOk;

#define W 240

// ── Buttons ──────────────────────────────────────────────────────────────────
// Every build registers its touch areas again, so what is drawn and what reacts
// can never drift apart.
enum TargetId : uint8_t {
  T_NONE = 0,
  T_BACK, T_FILES, T_OPTIONS, T_WORKER_FILES, T_PREV, T_NEXT,
  T_UPLOAD, T_LOGINS, T_CALIBRATE, T_DELETE, T_KEEP, T_RESEND,
  T_SCAN, T_TOGGLE_2G, T_TOGGLE_5G, T_TOGGLE_BLE, T_PICK_2G, T_PICK_5G,
  T_SPLIT, T_MIX, T_SPLIT_BANDS, T_MANUAL, T_APPLY, T_ALL, T_NONE_ON, T_QUICK,
  T_IGNORED, T_ZONE, T_ZONE_SET, T_ZONE_OFF, T_TRIP, T_NEW_TRIP, T_TRIPS, T_ACK, T_GO_UPLOAD,
  T_DISPLAY,
  T_CELL   = 40,     // + cell index
  T_ROW    = 48,     // + row on this page
  T_REMOVE = 64,     // + row on this page
  T_ALLOW = 72,      // + row on this page
  T_LEVEL = 136,     // + brightness step
  T_DIM_AFTER = 144, // + choice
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
    snprintf(buf, len, "%lu.%02luM", (unsigned long)(n / 1000000),
             (unsigned long)(n % 1000000 / 10000));
  else if (n >= 1000)
    snprintf(buf, len, "%lu,%03lu", (unsigned long)(n / 1000), (unsigned long)(n % 1000));
  else
    snprintf(buf, len, "%lu", (unsigned long)n);
  return buf;
}

static const char* fmtAge(uint32_t ms, char* buf, size_t len) {
  uint32_t s = ms / 1000;
  if (s < 120)       snprintf(buf, len, "%lu s ago", (unsigned long)s);
  else if (s < 7200) snprintf(buf, len, "%lu min ago", (unsigned long)(s / 60));
  else               snprintf(buf, len, "%lu h ago", (unsigned long)(s / 3600));
  return buf;
}

static const char* fmtSize(uint32_t bytes, char* buf, size_t len) {
  if (bytes < 1024)          snprintf(buf, len, "under 1 KB");
  else if (bytes < 10240000) snprintf(buf, len, "%lu KB", (unsigned long)(bytes / 1024));
  else snprintf(buf, len, "%lu.%lu MB", (unsigned long)(bytes / 1048576),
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
  bool           acked;     // the user knows it is lost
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
    if (c.state != CELL_LOST) c.acked = false;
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
#define LOW_SPACE_MB 20      // still enough for hours

static bool lowSpaceAcked = false;
static const char* const fullTitle = "SD card almost full";

struct Status {
  Level       level;
  const char* title;
  char        detail[40];
  bool        canAck;      // tapping the red bar puts it away
};

// The most important thing first: is the rig recording, and if not, why?
static Status rigStatus(const NestLogStats& log) {
  Status s = { LEVEL_ALARM, "", "", false };
  int live = countCells(false), lost = countCells(true);
  auto detail = [&s](const char* t) { strncpy(s.detail, t, sizeof(s.detail) - 1); };

  if (isHomeUploadRunning()) {
    s.level = LEVEL_WAIT; s.title = "Uploading";
    homeUploadStage(s.detail, sizeof(s.detail));
    return s;
  }
  if (nestRadioFailed) { s.title = "Radio failed"; detail("Restart the Nest"); return s; }
  if (!sdOk)           { s.title = "No SD card"; detail("Insert one, it starts by itself"); return s; }
  if (log.freeMb == 0) { s.title = "SD card full"; detail("Finds are not being saved"); return s; }
  if (log.sdFailed)    { s.title = "SD card error"; detail("Finds are not being saved"); return s; }
#ifdef NEST_GPS_RX
  static bool hadFix = false;
  GpsStatus gps = gpsStatus();
  if (gps.state == GPS_ABSENT) {
    s.title = "No GPS module"; detail("Check wires on IO22, IO27");
    return s;
  }
  if (gps.state != GPS_FIX || gps.last.utc == 0) {
    s.title = hadFix ? "GPS signal lost" : "Searching for GPS"; detail("Finds are not being saved");
    return s;
  }
#endif
#ifdef NEST_GPS_RX
  hadFix = true;
#endif
  if (live == 0) {
    s.level = lost ? LEVEL_ALARM : LEVEL_WAIT;
    s.title = lost ? "All scanners lost" : "Waiting for scanners";
    detail("Check their power");
    return s;
  }
  int  news = 0;
  char mac[8] = "";
  for (const Cell& c : cells) {
    if (c.state != CELL_LOST || c.acked) continue;
    if (!news++) shortMac(c.w.mac, mac, sizeof(mac));
  }
  s.canAck = true;
  if (news) {
    s.title = news == 1 ? "Scanner lost" : "Several scanners lost";
    snprintf(s.detail, sizeof(s.detail), "%s%stap to dismiss", news == 1 ? mac : "", news == 1 ? ", " : "");
    return s;
  }
  if (log.freeMb >= LOW_SPACE_MB) lowSpaceAcked = false;
  else if (!lowSpaceAcked) { s.title = fullTitle; detail("Tap to dismiss"); return s; }
  s.canAck = false;
#ifdef NEST_GPS_RX
  if (inHomeZone((float)gps.last.lat, (float)gps.last.lon)) {
    s.level = LEVEL_WAIT; s.title = "Home zone"; detail("Nothing is saved here");
    return s;
  }
#endif
  s.level = LEVEL_OK;
  s.title = "Recording";
  if (lost) {
    s.level = LEVEL_WAIT;
    snprintf(s.detail, sizeof(s.detail), "%d active, %d lost", live, lost);
    return s;
  }
  snprintf(s.detail, sizeof(s.detail), "%d scanner%s", live, live == 1 ? "" : "s");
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
    gfxText(fontBold, cx, cy - 7, ALIGN_CENTER, ink, "lost");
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
  if (s.canAck) target(T_ACK, 0, 0, W, 52);
  uint16_t titleColor  = s.level == LEVEL_OK ? CLR_ACCENT : CLR_TEXT;
  uint16_t detailColor = CLR_TEXT;
  if (s.level == LEVEL_WAIT) detailColor = CLR_ACCENT;
  if (s.level != LEVEL_ALARM && homeUploadReady()) {
    bool zoneFirst = false;
#ifdef NEST_GPS_RX
    zoneFirst = !cfg.zoneM;      // otherwise the upload would show where home is
#endif
    target(zoneFirst ? T_ZONE : T_GO_UPLOAD, 0, 0, W, 52);
    strcpy(s.detail, zoneFirst ? "Upload: set a home zone first" : "Home WiFi found, tap to upload");
    detailColor = CLR_ACCENT;
  }
  int titleW = W - 20;
#ifdef NEST_GPS_RX
  GpsStatus gps = gpsStatus();
  if (s.level != LEVEL_ALARM && gps.state == GPS_FIX) {
    char sats[12];
    snprintf(sats, sizeof(sats), "%u sats", gps.last.sats);
    gfxText(fontBody, W - 12, 17, ALIGN_RIGHT, CLR_MUTED, sats);
    titleW = W - 80;
  }
#endif
  gfxText(fontBold, 12, 17, ALIGN_LEFT, titleColor, s.title, titleW);
  gfxText(fontBody, 12, 38, ALIGN_LEFT, detailColor, s.detail, W - 20);

  char buf[24];
  gfxText(fontHero, 12, 80, ALIGN_LEFT, CLR_TEXT, fmtCount(log.rows, buf, sizeof(buf)), 170);
  bool trip = target(T_TRIP, 0, 54, W, 72);
  gfxText(fontBody, 12, 112, ALIGN_LEFT, trip ? CLR_TEXT : CLR_ACCENT, "finds saved ›");
  gfxText(fontCount, W - 12, 86, ALIGN_RIGHT, rowsPerMinute ? CLR_TEXT : CLR_MUTED,
          fmtCount(rowsPerMinute, buf, sizeof(buf)), 60);
  gfxText(fontBody, W - 12, 112, ALIGN_RIGHT, CLR_MUTED, "per minute");

  for (int i = 0; i < CELLS; i++) drawCell(i);

  button(T_SPLIT,     4, 270, 94, 44, "Channels");
  button(T_FILES,   102, 270, 65, 44, "Files");
  button(T_OPTIONS, 171, 270, 65, 44, "Setup");
}

// ── TRIPS ───────────────────────────────────────────────────────────────────
static int  shownTrip = -1;       // -1 = the running one
static int  tripCount = 0;        // -1 = card was busy

static void tripDate(const TripStats& t, char* out, size_t len) {
  time_t local = localTime(t.startUtc);
  struct tm tm;
  gmtime_r(&local, &tm);
  strftime(out, len, "%Y-%m-%d %H:%M", &tm);
}

static void buildTrip() {
  TripStats t = shownTrip < 0 ? tripStats() : tripAt(shownTrip);
  char title[24] = "This trip";
  if (shownTrip >= 0) tripDate(t, title, sizeof(title));
  header(title);
  char buf[32];
  uint32_t min = t.seconds / 60;
  if (min < 60) snprintf(buf, sizeof(buf), "%lu min", (unsigned long)min);
  else          snprintf(buf, sizeof(buf), "%lu h %02lu min", (unsigned long)(min / 60), (unsigned long)(min % 60));
  infoRow(72, "Time", buf);
  snprintf(buf, sizeof(buf), "%lu.%lu km", (unsigned long)(t.metres / 1000), (unsigned long)(t.metres % 1000 / 100));
  infoRow(103, "Distance", buf);
  infoRow(134, "WiFi networks", fmtCount(t.wifi, buf, sizeof(buf)), CLR_ACCENT);
  infoRow(165, "Bluetooth", fmtCount(t.ble, buf, sizeof(buf)));
  infoRow(196, "Finds saved", fmtCount(t.rows, buf, sizeof(buf)));
  if (t.metres >= 1000) infoRow(227, "WiFi per km", fmtCount((uint32_t)((uint64_t)t.wifi * 1000 / t.metres), buf, sizeof(buf)));
  if (shownTrip >= 0) return;
  button(T_TRIPS,      8, 270, 110, 44, "All trips");
  button(T_NEW_TRIP, 122, 270, 110, 44, "New trip");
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
  infoRow(y, "Last heard", fmtAge(millis() - w.lastSeenMs, buf, sizeof(buf)),
          lost ? CLR_ALARM_TEXT : CLR_TEXT);
  y += step;
  snprintf(buf, sizeof(buf), "%d dBm", w.rssi);
  infoRow(y, "Link to Nest", buf, lost ? CLR_MUTED : CLR_TEXT);
  if (!lost) signalBars(124, y + 8, w.rssi);
  y += step + 6;

  gfxRect(12, y - 20, W - 24, 1, 0, CLR_PANEL);
  uint16_t col = lost ? CLR_MUTED : CLR_TEXT;
  if (!w.lastSummaryMs) {
    gfxText(fontBody, 12, y, ALIGN_LEFT, CLR_MUTED, "First round not finished");
    y += step * 4;
  } else {
    snprintf(buf, sizeof(buf), "%u", w.wifi2g);                       infoRow(y, "WiFi 2.4 GHz", buf, col); y += step;
    snprintf(buf, sizeof(buf), "%u", w.wifi5g);                       infoRow(y, "WiFi 5 GHz", buf, col);   y += step;
    snprintf(buf, sizeof(buf), "%u", w.bleCount);                     infoRow(y, "Bluetooth", buf, col);    y += step;
    unsigned tenths = (scanRoundMs(w.mac) + 50) / 100;
    if (tenths) snprintf(buf, sizeof(buf), "%u.%u s", tenths / 10, tenths % 10);
    else        strcpy(buf, "…");
    infoRow(y, "Scan round", buf, col);
    y += step;
  }

  // Drones hand everything to the Nest. Workers with their own GPS and SD do not.
  if (w.nodeType == 1) {
    char full[18];
    formatMacColon(w.mac, full, sizeof(full));
    gfxText(fontBody, W / 2, 255, ALIGN_CENTER, CLR_MUTED, full);
    button(T_SCAN, 8, 270, W - 16, 44, "Bands and channels");
  } else {
    infoRow(y, "GPS", w.gpsFix ? "fix" : "searching", col);
    button(T_WORKER_FILES, 8, 270, W - 16, 44, "View files");
  }
}

// ── BANDS AND CHANNELS ───────────────────────────────────────────────────────
// Changes stay in this draft until "Apply", so the scanner is told once.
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
    gfxText(fontBody, 144, y + 25, ALIGN_LEFT, CLR_MUTED, "off");
  } else if (!pickId) {
    gfxText(fontBody, 144, y + 25, ALIGN_LEFT, CLR_TEXT, "on");
  }
  if (!pickId) return;
  if (on) {
    char buf[16];
    snprintf(buf, sizeof(buf), "%d of %d", __builtin_popcount(mask), total);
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
  header("Channels");
  static const char* const modes[] = { "Auto Mix", "Auto Split", "Manual" };   // order of ScanMode
  static const uint8_t     ids[]   = { T_MIX, T_SPLIT_BANDS, T_MANUAL };
  for (int i = 0; i < 3; i++) {
    int  x    = 8 + i * 76;
    bool on   = scanModeGet() == i;
    bool down = target(ids[i], x - 2, 50, 76, 50);
    gfxRect(x, 54, 72, 42, 6, down ? CLR_TEXT : on ? CLR_ACCENT : CLR_PANEL);
    gfxText(fontBody, x + 36, 75, ALIGN_CENTER, down || on ? CLR_BG : CLR_TEXT, modes[i], 70);
  }
  if (scanError)
    gfxText(fontBody, W - 8, 25, ALIGN_RIGHT, CLR_ALARM_TEXT, "not saved");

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
            lost ? "lost" : text, 142);
    gfxText(fontCount, W - 10, y + 14, ALIGN_RIGHT, CLR_MUTED, "›");
    y += 35;
  }
  if (y == 104) centerNote("No scanners yet");
}

static void buildScan() {
  scan_cfg_t   wanted;
  ScanCfgState state = scanCfgGet(scanMac, wanted);
  if (!edited) draft = wanted;

  char buf[32], mac[8];
  shortMac(scanMac, mac, sizeof(mac));
  snprintf(buf, sizeof(buf), "Scanner %s", mac);
  header(buf);
  bandRow( 58, "2.4 GHz",   draft.ch2g != 0, T_TOGGLE_2G,  T_PICK_2G, draft.ch2g, SCAN_2G_COUNT);
  bandRow(116, "5 GHz",     draft.ch5g != 0, T_TOGGLE_5G,  T_PICK_5G, draft.ch5g, __builtin_popcount(SCAN_5G_ALL));
  bandRow(174, "Bluetooth", draft.ble  != 0, T_TOGGLE_BLE, T_NONE, 0, 0);

  if (!scanCfgValid(draft)) {
    gfxText(fontBody, W / 2, 246, ALIGN_CENTER, CLR_ALARM_TEXT, "Switch on at least one");
  } else if (scanError) {
    gfxText(fontBody, W / 2, 246, ALIGN_CENTER, CLR_ALARM_TEXT, "Saving failed");
  }
  if (!scanCfgSame(draft, wanted)) {
    if (scanCfgValid(draft))
      button(T_APPLY, 8, 264, W - 16, 50, scanModeGet() != SCAN_MODE_MANUAL ? "Apply as Manual" : "Apply",
             CLR_ACCENT, CLR_BG);
    return;
  }
  const Cell& c = cells[selectedCell];
  bool away = c.state == CELL_LOST && memcmp(c.w.mac, scanMac, 6) == 0;
  const char* text = away ? "Sent when the scanner is back"
                   : state == SCAN_CFG_APPLIED && scanModeGet() != SCAN_MODE_MANUAL ? "Assigned by Auto"
                   : state == SCAN_CFG_APPLIED ? "Confirmed by scanner"
                   : state == SCAN_CFG_PENDING ? "Sending…"
                   :                             "No reply from scanner yet";
  gfxText(fontBody, W / 2, 288, ALIGN_CENTER,
          state == SCAN_CFG_APPLIED && !away ? CLR_TEXT : CLR_ACCENT, text, W - 8);
}

static void buildChannels() {
  int      count = pick5g ? SCAN_5G_COUNT : SCAN_2G_COUNT;
  uint32_t all   = pick5g ? SCAN_5G_ALL : SCAN_2G_ALL;
  uint32_t mask  = pick5g ? draft.ch5g : draft.ch2g;
  char buf[32];
  snprintf(buf, sizeof(buf), "%s: %d of %d", pick5g ? "5 GHz" : "2.4 GHz",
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
    gfxText(fontBody, W / 2, 255, ALIGN_CENTER, CLR_MUTED, "52 to 140 take longer", W - 16);
  button(T_ALL,       8, 270, 62, 44, "All");
  button(T_NONE_ON,  74, 270, 68, 44, "None");
  button(T_QUICK,   146, 270, 86, 44, pick5g ? "Fast" : "1 6 11");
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
static uint8_t fileMessage = 0;       // 1 = deleting failed, 2 = releasing failed

// Shows a note instead of the list. False = draw the list.
static bool fileNote(int entries) {
  if (sdReading)                      centerNote("Reading SD card…");
  else if (!sdOk)                     centerNote("No SD card", "Insert one, it starts by itself");
  else if (filesState() == FILES_BUSY) centerNote("SD card is busy", "Try again in a moment");
  else if (entries == 0)              centerNote("No files yet", "The first one needs a GPS fix");
  else return false;
  return true;
}

static void pager(int entries) {
  int pages = (entries + FILE_ROWS - 1) / FILE_ROWS;
  if (page >= pages) page = max(0, pages - 1);
  if (pages < 2) return;
  char buf[32];
  snprintf(buf, sizeof(buf), "%d of %d", page + 1, pages);
  gfxText(fontBody, W / 2, 292, ALIGN_CENTER, CLR_MUTED, buf);
  if (page > 0)         button(T_PREV,   8, 270, 64, 44, "‹");
  if (page < pages - 1) button(T_NEXT, 168, 270, 64, 44, "›");
}

static void buildFolders() {
  header("Files");
  int n = folderCount();
  if (fileNote(n)) return;
  pager(n);
  for (int r = 0; r < FILE_ROWS && page * FILE_ROWS + r < n; r++) {
    const FolderEntry& f = folderAt(page * FILE_ROWS + r);
    int y = 54 + r * FILE_ROW_H;
    bool down = target(T_ROW + r, 0, y, W, FILE_ROW_H);
    if (down) gfxRect(4, y, W - 8, FILE_ROW_H - 2, 6, CLR_PANEL);
    char name[24], info[40], size[16];
    if (f.isNest) strcpy(name, "This Nest");
    else snprintf(name, sizeof(name), "Scanner %.2s:%.2s", f.mac12 + 8, f.mac12 + 10);
    snprintf(info, sizeof(info), "%d %s, %s", f.files, f.files == 1 ? "file" : "files",
             fmtSize(f.bytes, size, sizeof(size)));
    gfxText(fontBold, 12, y + 16, ALIGN_LEFT, CLR_TEXT, name);
    gfxText(fontBody, 12, y + 37, ALIGN_LEFT, CLR_MUTED, info);
    gfxText(fontCount, W - 16, y + 24, ALIGN_RIGHT, CLR_MUTED, "›");
  }
}

static const char* fileStateText(const FileEntry& f) {
  switch (f.state) {
    case FILE_OPEN:     return "recording";
    case FILE_UPLOADED: return "uploaded";
    case FILE_NEW:      return "new";
    case FILE_WIGLE_ONLY: return "WiGLE only";
    case FILE_WDG_ONLY:   return "WDGWars only";
    case FILE_UNSURE:
      return (f.sent & UNSURE_ALL) == UNSURE_ALL ? "both?"
           : f.sent & UNSURE(SENT_WIGLE)         ? "WiGLE?" : "WDGWars?";
    default:            return "";
  }
}

static void buildFiles() {
  header("Files");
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
      const bool unsure = f.state == FILE_UNSURE;      // the big font has no question mark
      gfxText(unsure ? fontBold : fontCount, 212, y + 25, ALIGN_CENTER, down ? CLR_BG : CLR_TEXT, unsure ? "?" : "×");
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
  const bool unsure = f.state == FILE_UNSURE;
  gfxText(fontBold, W / 2, 50, ALIGN_CENTER, CLR_TEXT, unsure ? "No answer came back" : "Delete file?");
  gfxText(fontBold, W / 2, 92, ALIGN_CENTER, CLR_ACCENT, title, W - 16);
  gfxText(fontBody, W / 2, 118, ALIGN_CENTER, CLR_MUTED, info, W - 16);
  if (fileMessage)
    gfxText(fontBody, W / 2, 144, ALIGN_CENTER, CLR_ALARM_TEXT, fileMessage == 1 ? "Deleting failed" : "Not possible right now");
  else if (unsure)
    gfxText(fontBody, W / 2, 144, ALIGN_CENTER, CLR_TEXT, "Check the website first", W - 16);
  if (unsure) {
    button(T_RESEND, 8, 164, W - 16, 44, "Send again");
    button(T_DELETE, 8, 216, W - 16, 44, "Delete", CLR_ALARM);
    button(T_KEEP,   8, 268, W - 16, 44, "Keep, do not send", CLR_ACCENT, CLR_BG);
    return;
  }
  button(T_DELETE, 8, 176, W - 16, 56, "Delete", CLR_ALARM);
  button(T_KEEP,   8, 244, W - 16, 56, "Keep");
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
  auto upload = [](const char* last) { return strcmp(last, "never") ? last : "ready"; };

  header("Setup");
  infoRow( 66, "Home WiFi", cfg.homeSsid[0] ? cfg.homeSsid : "not set");
  infoRow( 94, "WiGLE",   cfg.wigleBasicToken[0] ? upload(wigle) : "no token");
  infoRow(122, "WDGWars", cfg.wdgwarsApiKey[0]   ? upload(wdg)   : "no key");

  bool running = isHomeUploadRunning(), configured = uploadConfigured();
  auto action = [](bool enabled, uint8_t id, int y, const char* label, bool main) {
    if (enabled) {
      button(id, 8, y, W - 16, 44, label, main ? CLR_ACCENT : CLR_PANEL, main ? CLR_BG : CLR_TEXT);
    } else {
      gfxRect(8, y, W - 16, 44, 6, CLR_PANEL);
      gfxText(fontBold, W / 2, y + 22, ALIGN_CENTER, CLR_MUTED, label);
    }
  };
  action(!running && sdOk, T_LOGINS, 142, "Edit WiFi and keys", !configured);

  const char* note;
  char stage[32];
  uint16_t noteColor = CLR_MUTED;
  if (running)          { homeUploadStage(stage, sizeof(stage)); note = stage; noteColor = CLR_ACCENT; }
  else if (!sdOk)       note = "No SD card";
  else if (!configured) note = "Needs WiFi and one key";
  else if (homeStatus == HOME_FAILED)  { note = "Last upload failed"; noteColor = CLR_ALARM_TEXT; }
  else if (homeStatus == HOME_NO_WIFI) { note = "Home WiFi not reached"; noteColor = CLR_ALARM_TEXT; }
  else if (homeStatus == HOME_PARTIAL) { note = "Upload again for the rest"; noteColor = CLR_ALARM_TEXT; }
  else if (homeStatus == HOME_UNSURE)  { note = "Maybe arrived, see Files"; noteColor = CLR_ALARM_TEXT; }
  else if (homeStatus == HOME_ONLY_HOME) note = "Only finds from home, not sent";
  else if (homeStatus == HOME_NOTHING) note = "Nothing new to upload";
  else if (homeStatus == HOME_OK)      note = "Everything is uploaded";
  else                                 note = "Uploading pauses scanning";
  gfxText(fontBody, W / 2, 203, ALIGN_CENTER, noteColor, note, W - 16);

  action(!running && sdOk && configured, T_UPLOAD, 218, running ? "Uploading…" : "Upload now", true);
  button(T_IGNORED,   8, 270, 72, 44, "Ignore");
  button(T_ZONE,     84, 270, 72, 44, "Home");
  button(T_DISPLAY, 160, 270, 72, 44, "Display");
}

static void buildTrips() {
  header("Trips");
  if (!sdOk)          { centerNote("No SD card", "Insert one, it starts by itself"); return; }
  if (tripCount < 0)  { centerNote("SD card is busy", "Try again in a moment"); return; }
  if (tripCount == 0) { centerNote("No trips yet", "Finished ones are listed here"); return; }
  pager(tripCount);
  for (int r = 0; r < FILE_ROWS && page * FILE_ROWS + r < tripCount; r++) {
    const TripStats& t = tripAt(page * FILE_ROWS + r);
    int  y = 54 + r * FILE_ROW_H;
    if (target(T_ROW + r, 0, y, W, FILE_ROW_H)) gfxRect(4, y, W - 8, FILE_ROW_H - 2, 6, CLR_PANEL);
    char date[24], info[48], wifi[16];
    tripDate(t, date, sizeof(date));
    snprintf(info, sizeof(info), "%lu.%lu km, %s WiFi", (unsigned long)(t.metres / 1000),
             (unsigned long)(t.metres % 1000 / 100), fmtCount(t.wifi, wifi, sizeof(wifi)));
    gfxText(fontBold, 12, y + 16, ALIGN_LEFT, CLR_TEXT, date);
    gfxText(fontBody, 12, y + 37, ALIGN_LEFT, CLR_MUTED, info, 200);
    gfxText(fontCount, W - 16, y + 24, ALIGN_RIGHT, CLR_MUTED, "›");
  }
}

// ── DISPLAY ──────────────────────────────────────────────────────────────────
static const int DIM_AFTER[] = { 1, 2, 5, 0 };
static bool      displayUnsaved = false;

static void buildDisplay() {
  header("Display");
  gfxText(fontBody, 12, 68, ALIGN_LEFT, CLR_MUTED, "Brightness");
  for (int i = 1; i <= 5; i++) {
    int  x    = 8 + (i - 1) * 45;
    bool on   = i <= cfg.brightness;
    bool down = target(T_LEVEL + i, x, 80, 45, 52);
    gfxRect(x, 84, 41, 44, 6, down ? CLR_TEXT : on ? CLR_ACCENT : CLR_PANEL);
  }
  gfxText(fontBody, 12, 152, ALIGN_LEFT, CLR_MUTED, "Dims after");
  for (int i = 0; i < 4; i++) {
    int  x    = 8 + i * 57;
    bool on   = cfg.dimAfterMin == DIM_AFTER[i];
    bool down = target(T_DIM_AFTER + i, x - 2, 164, 57, 52);
    char label[12];
    if (DIM_AFTER[i]) snprintf(label, sizeof(label), "%d min", DIM_AFTER[i]);
    else              strcpy(label, "Never");
    gfxRect(x, 168, 53, 44, 6, down ? CLR_TEXT : on ? CLR_ACCENT : CLR_PANEL);
    gfxText(fontBody, x + 26, 190, ALIGN_CENTER, down || on ? CLR_BG : CLR_TEXT, label, 51);
  }
  if (displayUnsaved) gfxText(fontBody, W / 2, 240, ALIGN_CENTER, CLR_ALARM_TEXT, "Lasts until the next restart", W - 16);
#ifdef TOUCH_XPT2046
  if (!isHomeUploadRunning()) button(T_CALIBRATE, 8, 270, W - 16, 44, "Calibrate touch");
#endif
}

// ── HOME ZONE ────────────────────────────────────────────────────────────────
static const int   ZONE_M[]   = { 300, 500, 1000 };
static int         zoneChoice = 1;
static const char* zoneError  = nullptr;

// Indoors a fix is often rough. The centre moves by up to half the radius anyway,
// so what counts is how far off the fix may be compared to the zone: with about
// 5 m per HDOP this allows a sixth of the radius.
static bool zoneFixOk(const GpsStatus& gps) {
  return gps.state == GPS_FIX && gps.last.hdop * 30.0f <= ZONE_M[zoneChoice];
}

static void buildZone() {
  header("Home zone");
  GpsStatus gps = gpsStatus();
  bool fix = gps.state == GPS_FIX;
  bool canSet = zoneFixOk(gps) && sdOk;
  char buf[40];
  if (cfg.zoneM) {
    snprintf(buf, sizeof(buf), "On, %d m", (int)cfg.zoneM);
    infoRow(72, "Zone", buf, CLR_ACCENT);
    infoRow(100, "You are", !fix ? "no GPS" : inHomeZone((float)gps.last.lat, (float)gps.last.lon) ? "inside" : "outside");
  } else {
    infoRow(72, "Zone", "not set");
    gfxText(fontBody, 12, 100, ALIGN_LEFT, CLR_MUTED, "Nothing is saved inside", W - 24);
  }
  for (int i = 0; i < 3; i++) {
    int  x    = 8 + i * 76;
    bool on   = zoneChoice == i;
    bool down = target(T_ALLOW + i, x - 2, 124, 76, 52);
    gfxRect(x, 128, 72, 44, 6, down ? CLR_TEXT : on ? CLR_ACCENT : CLR_PANEL);
    snprintf(buf, sizeof(buf), "%d m", ZONE_M[i]);
    gfxText(fontBold, x + 36, 150, ALIGN_CENTER, down || on ? CLR_BG : CLR_TEXT, buf, 70);
  }
  if (zoneError)  gfxText(fontBody, W / 2, 194, ALIGN_CENTER, CLR_ALARM_TEXT, "Saving failed", W - 16);
  else if (!sdOk) gfxText(fontBody, W / 2, 194, ALIGN_CENTER, CLR_MUTED, "Needs the SD card", W - 16);
  else if (!fix)  gfxText(fontBody, W / 2, 194, ALIGN_CENTER, CLR_MUTED, "Needs a GPS fix at home", W - 16);
  else if (!canSet) {
    snprintf(buf, sizeof(buf), "GPS too rough for %d m", ZONE_M[zoneChoice]);
    gfxText(fontBody, W / 2, 194, ALIGN_CENTER, CLR_ACCENT, buf, W - 16);
    gfxText(fontBody, W / 2, 222, ALIGN_CENTER, CLR_MUTED, "Go to a window or", W - 16);
    gfxText(fontBody, W / 2, 242, ALIGN_CENTER, CLR_MUTED, "pick a larger zone", W - 16);
  }
  else            gfxText(fontBody, W / 2, 194, ALIGN_CENTER, CLR_MUTED, "Stand at home, then tap", W - 16);
  if (canSet) button(T_ZONE_SET, 8, 210, W - 16, 48, cfg.zoneM ? "Move it here" : "Set it here", CLR_ACCENT, CLR_BG);
  if (cfg.zoneM && sdOk) button(T_ZONE_OFF, 8, 266, W - 16, 48, "Switch off");
}

// Nothing is ignored unless it is tapped here. The choices stay put while the
// screen is open, so no row moves away under the finger.
static IgnoreEntry choices[IGNORE_MAX + NEARBY_MAX];
static int         choiceCount = 0;
static bool        ignoreFull  = false;

static void buildIgnored() {
  header("Ignore WiFi");
  if (ignoreFull) gfxText(fontBody, W - 8, 25, ALIGN_RIGHT, CLR_ALARM_TEXT, "list full");
  if (choiceCount == 0) { centerNote("No WiFi nearby", "Come back in a moment"); return; }
  pager(choiceCount);
  for (int r = 0; r < FILE_ROWS && page * FILE_ROWS + r < choiceCount; r++) {
    const IgnoreEntry& e = choices[page * FILE_ROWS + r];
    int  y  = 54 + r * FILE_ROW_H;
    bool on = ignoreHas(e.mac);
    char mac[8], info[32];
    shortMac(e.mac, mac, sizeof(mac));
    if (on)           snprintf(info, sizeof(info), "%s, ignored", mac);
    else if (e.rides) snprintf(info, sizeof(info), "%s, rides along", mac);
    else if (e.rssi)  snprintf(info, sizeof(info), "%s, %d dBm", mac, e.rssi);
    else              snprintf(info, sizeof(info), "%s, saved again", mac);
    gfxText(fontBold, 12, y + 16, ALIGN_LEFT, on ? CLR_MUTED : CLR_TEXT, e.name[0] ? e.name : "Hidden network", 138);
    gfxText(fontBody, 12, y + 37, ALIGN_LEFT, !on && e.rides ? CLR_ACCENT : CLR_MUTED, info, 138);
    button(T_ALLOW + r, 156, y + 5, 76, 40, on ? "Allow" : "Ignore");
    gfxRect(12, y + FILE_ROW_H - 2, W - 24, 1, 0, CLR_PANEL);
  }
}

// The keys are too long to type here, so the phone does it: join, then open.
static void buildLogins() {
  SetupState state = setupState();
  if (state == SETUP_OFF) return;
  header("WiFi and keys");
  if (state == SETUP_SCANNING) { centerNote("One moment…", "Looking for networks"); return; }
  if (state == SETUP_SAVED)    { centerNote("Saved"); return; }

  const int scale = 5, box = (29 + 8) * scale, x = (W - box) / 2, y = 52;
  bool joined = setupPhoneJoined();
  char code[40];
  if (joined) strcpy(code, "http://" SETUP_ADDRESS "/");
  else        snprintf(code, sizeof(code), "WIFI:T:WPA;S:" SETUP_SSID ";P:%s;;", setupPassword());
  gfxRect(x, y, box, box, 6, CLR_TEXT);
  gfxQr(x + 4 * scale, y + 4 * scale, scale, CLR_BG, code);
  gfxText(fontBold, W / 2, 256, ALIGN_CENTER, CLR_ACCENT,
          joined ? "2. Open the page" : "1. Join with your phone", W - 8);
  if (joined) {
    infoRow(289, "Address", SETUP_ADDRESS);
  } else {
    infoRow(281, "WiFi", SETUP_SSID);
    infoRow(305, "Password", setupPassword());
  }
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
  gfxText(fontBold, W / 2, 144, ALIGN_CENTER, CLR_TEXT, "Touch calibration");
  gfxText(fontBody, W / 2, 170, ALIGN_CENTER, CLR_MUTED,
          retry ? "Again, right on the cross" : "Press and hold the cross", W - 8);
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

// ── Backlight ────────────────────────────────────────────────────────────────
static const uint8_t LIGHT[] = { 8, 28, 75, 150, 255 };   // evenly spaced for the eye
#define LIGHT_DIM   20      // still readable in the dark

#define ALARM_AFTER_MS  10000   // a short gap, under a bridge for example, is no alarm
#define ALARM_BLINKS    6       // seconds
#define ALARM_IDLE_MS   30000   // do not take the screen away from someone using it

static uint32_t lastUseMs = 0;
static bool     dimmed    = false;
static int      blinks    = 0;

static void setDimmed(bool on) {
  static int last = -1;
  int full  = LIGHT[constrain(cfg.brightness, 1, 5) - 1];
  int light = on ? min(LIGHT_DIM, full / 3) : full;
  dimmed = on;
  if (light != last) ledcWrite(TFT_BACKLIGHT, last = light);
}

bool displayWake() {
  bool wasDark = dimmed && !blinks;
  blinks    = 0;
  lastUseMs = millis();
  setDimmed(false);
  return wasDark;
}

// A new alarm brings back the home screen and blinks, so it is noticed while driving.
static void watchAlarms() {
  static const char* pending = nullptr;
  static const char* told    = nullptr;
  static uint32_t    sinceMs = 0;
  static int         toldLost = 0;
  Status s    = rigStatus(nestLogStats());
  int    lost = countCells(true);
  if (s.level != LEVEL_ALARM) { pending = told = nullptr; toldLost = lost; return; }
  if (s.title == told && lost <= toldLost) return;
  if (s.title != pending) { pending = s.title; sinceMs = millis(); }
  if (millis() - sinceMs < ALARM_AFTER_MS) return;
  told     = s.title;
  toldLost = lost;
  if (uiCurrent() == SCR_LOGINS) return;
  if (millis() - lastUseMs >= ALARM_IDLE_MS) uiHome();
  displayWake();
  blinks = ALARM_BLINKS;
}

// Once a second.
void dimTick() {
  watchAlarms();
  if (uiCurrent() == SCR_LOGINS) displayWake();        // the phone reads the QR code
  if (blinks > 0) { blinks--; setDimmed(blinks % 2); return; }
  if (cfg.dimAfterMin == 0) setDimmed(false);
  else setDimmed(millis() - lastUseMs >= cfg.dimAfterMin * 60000UL);
}

// ── Screen selection ─────────────────────────────────────────────────────────
bool rigIsRecording() { return !strcmp(rigStatus(nestLogStats()).title, "Recording"); }

void refreshDisplay() {
  if (uiCurrent() == SCR_LOGINS && setupState() == SETUP_OFF) uiPop();   // saved or timed out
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
    case SCR_LOGINS:        buildLogins();  break;
    case SCR_IGNORED:       buildIgnored(); break;
    case SCR_ZONE:          buildZone();    break;
    case SCR_TRIP:          buildTrip();    break;
    case SCR_TRIPS:         buildTrips();   break;
    case SCR_DISPLAY:       buildDisplay(); break;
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

static void setDisplay(int brightness, int dimAfterMin) {
  displayUnsaved = saveDisplay(brightness, dimAfterMin) != nullptr;
  displayWake();
}

static void trigger(uint8_t id) {
  if (id >= T_DIM_AFTER) { setDisplay(cfg.brightness, DIM_AFTER[id - T_DIM_AFTER]); return; }
  if (id >= T_LEVEL)     { setDisplay(id - T_LEVEL, cfg.dimAfterMin); return; }
  if (id >= T_CHANNEL) {
    setMask((pick5g ? draft.ch5g : draft.ch2g) ^ (1UL << (id - T_CHANNEL + 1)));
    return;
  }
  if (id >= T_SPLIT_ROW) { openScan(id - T_SPLIT_ROW); return; }
  if (id >= T_ALLOW && uiCurrent() == SCR_ZONE) { zoneChoice = id - T_ALLOW; return; }
  if (id >= T_ALLOW) {
    const IgnoreEntry& e = choices[page * FILE_ROWS + id - T_ALLOW];
    ignoreFull = !ignoreSet(e.mac, e.name, !ignoreHas(e.mac));
    return;
  }
  if (id >= T_REMOVE) {
    deleteIndex = page * FILE_ROWS + id - T_REMOVE;
    fileMessage = 0;
    uiPush(SCR_FILE_DELETE);
    return;
  }
  if (id >= T_ROW && uiCurrent() == SCR_TRIPS) {
    shownTrip = page * FILE_ROWS + id - T_ROW;
    uiPush(SCR_TRIP);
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
      if (uiCurrent() != SCR_TRIP) page = 0;      // back to the same page of the list
      if (uiCurrent() == SCR_TRIPS) shownTrip = -1;
      setupStop();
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
    case T_MIX:         scanError = !scanModeSet(SCAN_MODE_MIX);    break;
    case T_SPLIT_BANDS: scanError = !scanModeSet(SCAN_MODE_SPLIT);  break;
    case T_MANUAL:      scanError = !scanModeSet(SCAN_MODE_MANUAL); break;
    case T_APPLY:
      scanError = !scanModeSet(SCAN_MODE_MANUAL) || !scanCfgSet(scanMac, draft);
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
    case T_RESEND:
      if (releaseFile(deleteIndex)) uiPop();
      else                          fileMessage = 2;
      break;
    case T_UPLOAD:    requestHomeUpload(); break;
    case T_LOGINS:
      setupStart();
      uiPush(SCR_LOGINS);
      break;
    case T_CALIBRATE: touchCalibrate();    break;
    case T_TRIP:      shownTrip = -1; uiPush(SCR_TRIP); break;
    case T_TRIPS:     page = 0; tripCount = tripsLoad(); uiPush(SCR_TRIPS); break;
    case T_DISPLAY:   displayUnsaved = false; uiPush(SCR_DISPLAY); break;
    case T_GO_UPLOAD: uiPush(SCR_SETTINGS); break;
    case T_NEW_TRIP:  tripReset(); break;
    case T_ACK:
      if (rigStatus(nestLogStats()).title == fullTitle) lowSpaceAcked = true;
      else for (Cell& c : cells) c.acked = c.state == CELL_LOST;
      break;
    case T_ZONE:
      zoneError = nullptr;
      for (int i = 0; i < 3; i++) if (ZONE_M[i] == cfg.zoneM) zoneChoice = i;
      uiPush(SCR_ZONE);
      break;
    case T_ZONE_SET: {
      GpsStatus gps = gpsStatus();
      if (zoneFixOk(gps)) zoneError = homeZoneSet((float)gps.last.lat, (float)gps.last.lon, ZONE_M[zoneChoice]);
      break;
    }
    case T_ZONE_OFF:  zoneError = homeZoneOff(); break;
    case T_IGNORED:   
      page = 0;
      ignoreFull  = false;
      choiceCount = ignoreChoices(choices);
      uiPush(SCR_IGNORED);
      break;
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
