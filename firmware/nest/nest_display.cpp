#include "nest_display.h"
#include "nest_antenna_test.h"
#include "nest_config.h"
#include "nest_drones.h"
#include "nest_files.h"
#include "nest_gfx.h"
#include "nest_gps.h"
#include "nest_home.h"
#include "nest_ignore.h"
#include "nest_qr.h"
#include "nest_known.h"
#include "nest_log.h"
#include "nest_memory.h"
#include "nest_registry.h"
#include "nest_scan_cfg.h"
#include "nest_seen.h"
#include "nest_setup.h"
#include "nest_touch.h"
#include "nest_trip.h"
#include "nest_ui.h"
#include "nest_update.h"
#include "nest_upload_state.h"
#include "nest_zone.h"
#include "../common/wasp_mac.h"
#include <Arduino.h>
#include <time.h>
#include <new>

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
  T_DISPLAY, T_MORE, T_GPS, T_ANTENNAS, T_ANTENNA_START, T_FEWER, T_MORE_SCANNERS, T_TRIP_MORE,
  T_UPDATE, T_UPDATE_START, T_DRONES, T_PAUSE, T_RESUME,
  T_POPUP_CLOSE, T_POPUP_SHOW, T_LAST,
  // The rest are ranges, trigger() checks them from the highest down.
  T_ROW       = 52,  // + row on this page
  T_REMOVE    = 58,  // + row on this page
  T_ALLOW     = 64,  // + row on this page
  T_CELL      = 72,  // + cell index
  T_SPLIT_ROW = 100, // + cell index
  T_CHANNEL   = 130, // + channel index
  T_LEVEL     = 160, // + brightness step
  T_DIM_AFTER = 168, // + choice
  T_GPS_MODE  = 176, // + choice
};

struct Target { uint8_t id; int16_t x, y, w, h; };
static Target  targets[40];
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

static int page = 0;          // of whichever list is open

static void pager(int entries, int rows = 4) {
  int pages = (entries + rows - 1) / rows;
  if (page >= pages) page = max(0, pages - 1);
  if (pages < 2) return;
  char buf[32];
  snprintf(buf, sizeof(buf), "%d of %d", page + 1, pages);
  gfxText(fontBody, W / 2, 292, ALIGN_CENTER, CLR_MUTED, buf);
  if (page > 0)         button(T_PREV,   8, 270, 64, 44, "‹");
  if (page < pages - 1) button(T_NEXT, 168, 270, 64, 44, "›");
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
// dropped it. That way a failed board stays visible. There are as many cells as
// scanners are expected (Setup > More), and more when more are heard.
#define CELLS MAX_WORKERS

enum CellState : uint8_t { CELL_EMPTY, CELL_LIVE, CELL_STALE, CELL_LOST };
struct Cell {
  CellState      state;
  worker_entry_t w;         // last known values
  bool           acked;     // the user knows it is lost
};
static Cell cells[CELLS];
static_assert(T_LAST <= T_ROW, "ids overlap");
static_assert(T_SPLIT_ROW - T_CELL >= CELLS && T_CHANNEL - T_SPLIT_ROW >= CELLS, "ids overlap");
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
    // Newcomer: an expected free cell, then the one of a lost scanner, then one more.
    for (int i = 0; i < cfg.scanners && i < CELLS; i++)
      if (!slot && active && cells[i].state == CELL_EMPTY) slot = &cells[i];
    for (Cell& c : cells) if (!slot && active && c.state == CELL_LOST)  slot = &c;
    for (Cell& c : cells) if (!slot && active && c.state == CELL_EMPTY) slot = &c;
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

static int cellsShown() {
  int n = constrain(cfg.scanners, 1, CELLS);
  for (int i = n; i < CELLS; i++) if (cells[i].state != CELL_EMPTY) n = i + 1;
  return n;
}

// Fewer are expected now: lost ones make room, the others move up.
static void setScanners(int n) {
  cfg.scanners = n;
  int kept = 0, used = countCells(false) + countCells(true);
  for (int i = 0; i < CELLS; i++) {
    if (cells[i].state == CELL_EMPTY) continue;
    if (cells[i].state == CELL_LOST && used > n) { used--; continue; }
    if (kept != i) cells[kept] = cells[i];
    kept++;
  }
  for (int i = kept; i < CELLS; i++) cells[i] = {};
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
  if (updateRunning()) {
    s.level = LEVEL_WAIT; s.title = "Updating scanners"; detail("Leave everything switched on");
    return s;
  }
  if (nestRadioFailed) { s.title = "Radio failed"; detail("Restart the Nest"); return s; }
  if (!sdOk)           { s.title = "No SD card"; detail("Insert one, it starts by itself"); return s; }
  if (log.freeMb == 0) { s.title = "SD card full"; detail("Finds are not being saved"); return s; }
  if (log.sdFailed)    { s.title = "SD card error"; detail("Finds are not being saved"); return s; }
  if (tripPaused())    { s.level = LEVEL_WAIT; s.title = "Paused"; detail("Nothing is saved, tap to continue"); return s; }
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
  int expected = cellsShown();
  if (live < expected) snprintf(s.detail, sizeof(s.detail), "%d of %d scanners", live, expected);
  else                 snprintf(s.detail, sizeof(s.detail), "%d scanner%s", live, live == 1 ? "" : "s");
  return s;
}

// The cells share the space between the numbers and the buttons.
struct CellLayout { int inner, perRow, stepX, stepY, x0, y0; };

static CellLayout cellLayout(int n) {
  CellLayout l;
  if (n <= 6)       l = { 32, 3, 67, 57, 0, 0 };
  else if (n <= 12) l = { 23, 4, 49, 42, 0, 0 };
  else              l = { 17, 6, 36, 31, 0, 0 };
  int rows = (n + l.perRow - 1) / l.perRow, cols = min(n, l.perRow);
  int width = cols * l.stepX + (rows > 1 ? l.stepX / 2 : 0);
  l.x0 = (W - width) / 2 + l.stepX / 2;
  l.y0 = 193 - (rows - 1) * l.stepY / 2;
  return l;
}

static void drawCell(int i, const CellLayout& l) {
  const Cell& c = cells[i];
  const int R = l.inner;
  int row = i / l.perRow;
  int cx = l.x0 + i % l.perRow * l.stepX + (row & 1) * (l.stepX / 2), cy = l.y0 + row * l.stepY;
  if (c.state == CELL_EMPTY) {
    gfxHex(cx, cy, R, CLR_OUTLINE);
    gfxHex(cx, cy, R - 2, CLR_BG);
    return;
  }
  bool down = target(T_CELL + i, cx - l.stepX / 2, cy - l.stepY / 2, l.stepX, l.stepY);
  bool live = c.state == CELL_LIVE;
  uint16_t edge = down ? CLR_TEXT : c.state == CELL_LOST ? CLR_ALARM : CLR_ACCENT;
  gfxHex(cx, cy, R, edge);
  if (!live && !down) gfxHex(cx, cy, R - 2, CLR_BG);
  uint16_t ink = live || down ? CLR_BG : CLR_TEXT;

  // Small cells have room for the number only. The Channels list has all addresses.
  const bool large = R >= 30, small = R < 20;
  char num[12], mac[8];
  shortMac(c.w.mac, mac, sizeof(mac));
  int  y = small ? cy : cy - (large ? 7 : 10);
  if (c.state == CELL_LOST) {
    gfxText(small ? fontBody : fontBold, cx, y, ALIGN_CENTER, ink, "lost", 2 * R - 2);
  } else {
    uint32_t n = c.w.wifiTotal + c.w.bleCount;
    if (!c.w.lastSummaryMs)      strcpy(num, "…");
    else if (small && n > 999)   snprintf(num, sizeof(num), "%luk", (unsigned long)(n / 1000));
    else                         snprintf(num, sizeof(num), "%lu", (unsigned long)n);
    bool fits = large && gfxTextWidth(fontCount, num) <= 56;
    gfxText(fits ? fontCount : fontBold, cx, y, ALIGN_CENTER, ink, num, 2 * R - 4);
  }
  if (!small) gfxText(fontBody, cx, cy + (large ? 14 : 7), ALIGN_CENTER, ink, mac, 2 * R - 2);
}

// ── Drones ───────────────────────────────────────────────────────────────────
static void distanceText(float m, char* out, size_t len) {
  if (m < 995) snprintf(out, len, "%d m", (int)lroundf(m / 10) * 10);
  else         snprintf(out, len, "%.1f km", m / 1000);
}

// "1.2 km NE", seen from here. "" = one of the positions is missing.
static void placeText(bool has, float lat, float lon, char* out, size_t len) {
  GpsStatus gps = gpsStatus();
  out[0] = '\0';
  if (!has || gps.state != GPS_FIX) return;
  float la = (float)gps.last.lat, lo = (float)gps.last.lon;
  char far[16];
  distanceText(SeenTable::distanceM(la, lo, lat, lon), far, sizeof(far));
  snprintf(out, len, "%s %s", far, compass(la, lo, lat, lon));
}

static void droneWhere(const Drone& d, char* out, size_t len) { placeText(d.hasPos, d.lat, d.lon, out, len); }

static bool droneNear(Drone& d) {
  Drone all[DRONES_MAX];
  if (!dronesList(all) || millis() - all[0].seenMs > DRONE_NEAR_MS) return false;
  d = all[0];
  return true;
}

static void buildHome() {
  NestLogStats log = nestLogStats();
  Status s = rigStatus(log);
  if (s.level == LEVEL_ALARM) gfxRect(0, 0, W, 52, 0, CLR_ALARM);
  if (s.canAck) target(T_ACK, 0, 0, W, 52);
  uint16_t titleColor  = s.level == LEVEL_OK ? CLR_ACCENT : CLR_TEXT;
  uint16_t detailColor = CLR_TEXT;
  if (s.level == LEVEL_WAIT) detailColor = CLR_ACCENT;
  Drone drone;
  if (s.level == LEVEL_WAIT && !strcmp(s.title, "Paused")) {
    target(T_PAUSE, 0, 0, W, 52);
  } else if (s.level != LEVEL_ALARM && !updateRunning() && droneNear(drone)) {
    target(T_DRONES, 0, 0, W, 52);
    char where[24];
    droneWhere(drone, where, sizeof(where));
    snprintf(s.detail, sizeof(s.detail), "Drone %s ›", where[0] ? where : "nearby");
    detailColor = CLR_ACCENT;
  } else if (s.level != LEVEL_ALARM && homeUploadReady()) {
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

  const int shown = cellsShown();
  const CellLayout layout = cellLayout(shown);
  for (int i = 0; i < shown; i++) drawCell(i, layout);

  button(T_SPLIT,     4, 270, 94, 44, "Channels");
  button(T_FILES,   102, 270, 65, 44, "Files");
  button(T_OPTIONS, 171, 270, 65, 44, "Setup");
}

// ── TRIPS ───────────────────────────────────────────────────────────────────
static int  shownTrip = -1;       // -1 = the running one
static int  tripCount = 0;        // -1 = card was busy
static bool canResume = false;    // the earlier trip on show

static void tripDate(const TripStats& t, char* out, size_t len) {
  time_t local = localTime(t.startUtc);
  struct tm tm;
  gmtime_r(&local, &tm);
  strftime(out, len, "%Y-%m-%d %H:%M", &tm);
}

static void buildTrip() {
  TripStats t = shownTrip < 0 ? tripStats() : tripAt(shownTrip);
  const bool now = shownTrip < 0, paused = now && tripPaused(), busy = isHomeUploadRunning();
  char title[24];
  strcpy(title, paused ? "This trip, paused" : "This trip");
  if (shownTrip >= 0) tripDate(t, title, sizeof(title));
  header(title);
  char buf[32];
  uint32_t min = t.seconds / 60;
  if (min < 60) snprintf(buf, sizeof(buf), "%lu min", (unsigned long)min);
  else          snprintf(buf, sizeof(buf), "%lu h %02lu min", (unsigned long)(min / 60), (unsigned long)(min % 60));
  const int dy = now ? 26 : 31;
  int y = now ? 66 : 72;
  infoRow(y, "Time", buf);
  snprintf(buf, sizeof(buf), "%lu.%lu km", (unsigned long)(t.metres / 1000), (unsigned long)(t.metres % 1000 / 100));
  infoRow(y += dy, "Distance", buf);
  infoRow(y += dy, "WiFi networks", fmtCount(t.wifi, buf, sizeof(buf)), CLR_ACCENT);
  // The card is still being read for networks of earlier trips.
  bool counting = shownTrip < 0 && !knownReady();
  infoRow(y += dy, "Never seen before", !t.detailed ? "–" : counting ? "…" : fmtCount(t.fresh, buf, sizeof(buf)), CLR_ACCENT);
  infoRow(y += dy, "Bluetooth", fmtCount(t.ble, buf, sizeof(buf)));
  infoRow(y += dy, "Finds saved", fmtCount(t.rows, buf, sizeof(buf)));
  if (shownTrip >= 0) {
    const bool resume = canResume && !busy;
    if (t.detailed) button(T_TRIP_MORE, 8, 270, resume ? 110 : W - 16, 44, resume ? "Details" : "WiFi details");
    if (resume)     button(T_RESUME, 122, 270, 110, 44, "Continue", CLR_ACCENT, CLR_BG);
    return;
  }
  if (!busy) {
    button(T_PAUSE,    8, 218, 110, 44, paused ? "Continue" : "Pause", paused ? CLR_ACCENT : CLR_PANEL, paused ? CLR_BG : CLR_TEXT);
    button(T_NEW_TRIP, 122, 218, 110, 44, "New trip");
  }
  button(T_TRIP_MORE,  8, 270, 110, 44, "Details");
  button(T_TRIPS,    122, 270, 110, 44, "All trips");
}

static void shareRow(int y, const char* label, uint32_t part, uint32_t all) {
  char buf[32], num[16];
  unsigned percent = all ? (unsigned)(((uint64_t)part * 100 + all / 2) / all) : 0;
  snprintf(buf, sizeof(buf), "%s  %u %%", fmtCount(part, num, sizeof(num)), percent);
  infoRow(y, label, buf);
  gfxRect(12, y + 14, W - 24, 4, 0, CLR_PANEL);
  if (percent) gfxRect(12, y + 14, max(2, (int)((W - 24) * percent / 100)), 4, 0, CLR_ACCENT);
}

static void buildTripMore() {
  TripStats t = shownTrip < 0 ? tripStats() : tripAt(shownTrip);
  header("WiFi details");
  shareRow( 70, "2.4 GHz", t.wifi - t.wifi5, t.wifi);
  shareRow(106, "5 GHz", t.wifi5, t.wifi);
  gfxRect(12, 134, W - 24, 1, 0, CLR_OUTLINE);
  shareRow(154, "WPA3", t.wpa3, t.wifi);
  shareRow(190, "WPA2 and older", t.wifi - t.open - t.wpa3, t.wifi);
  shareRow(226, "Open", t.open, t.wifi);
  char buf[16];
  if (t.metres >= 1000) infoRow(268, "WiFi per km", fmtCount((uint32_t)((uint64_t)t.wifi * 1000 / t.metres), buf, sizeof(buf)));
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

  int y = 104, count = 0;
  auto listed = [](const Cell& c) { return c.state != CELL_EMPTY && c.w.nodeType == 1; };   // workers with SD scan everything
  for (const Cell& c : cells) count += listed(c);
  const int rows = count > 6 ? 4 : 6;      // the page buttons need room
  pager(count, rows);
  int nr = 0;
  for (int i = 0; i < CELLS; i++) {
    const Cell& c = cells[i];
    if (!listed(c)) continue;
    if (nr / rows != page) { nr++; continue; }
    nr++;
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
  if (!count) centerNote("No scanners yet");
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
  button(T_MORE,    160, 270, 72, 44, "More");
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

// ── MORE ─────────────────────────────────────────────────────────────────────
static bool numberUnsaved = false;

static void buildMore() {
  header("More");
  button(T_DISPLAY,    8, 54, 110, 44, "Display");
#ifdef NEST_GPS_RX
  button(T_GPS,      122, 54, 110, 44, "GPS");
#endif
  if (!isHomeUploadRunning()) button(T_ANTENNAS, 8, 104, 110, 44, "Antennas");
  button(T_DRONES,   122, 104, 110, 44, "Drones");
  if (!isHomeUploadRunning()) button(T_UPDATE, 8, 154, W - 16, 44, "Update scanners");
  gfxText(fontBody, W / 2, 224, ALIGN_CENTER, numberUnsaved ? CLR_ALARM_TEXT : CLR_MUTED,
          numberUnsaved ? "Lasts until the next restart" : "Scanners you use", W - 16);
  char num[8];
  snprintf(num, sizeof(num), "%d", cfg.scanners);
  gfxText(fontHero, W / 2, 268, ALIGN_CENTER, CLR_TEXT, num, 90);
  if (cfg.scanners > 1)     button(T_FEWER,         8, 244, 64, 48, "–");
  if (cfg.scanners < CELLS) button(T_MORE_SCANNERS, 168, 244, 64, 48, "+");
  char memory[48];
  MemoryLow low = memoryLowest();
  snprintf(memory, sizeof(memory), low.step ? "Lowest memory: %u kB, %s" : "Lowest free memory: %u kB",
           (unsigned)(low.bytes / 1000), low.step);
  gfxText(fontBody, W / 2, 307, ALIGN_CENTER, CLR_MUTED, memory);
}

static void buildUpdate() {
  header("Update scanners");
  UpdateStage stage = updateStage();
  char buf[40];
  if (stage == UPD_NO_FILE)  { centerNote("No worker.bin", "Copy it to the SD card"); return; }
  if (stage == UPD_BAD_FILE) { centerNote("Wrong file", "It needs worker.ino.bin"); return; }
  if (stage == UPD_CHECKING) {
    snprintf(buf, sizeof(buf), "%d %%", updatePercent());
    centerNote("Checking worker.bin…", buf);
    return;
  }
  const int rows = 5;
  int count = 0, old = 0;
  for (const Cell& c : cells) count += c.state != CELL_EMPTY;
  if (!count) { centerNote("No scanners yet"); return; }
  const bool running = stage == UPD_RUNNING;
  int pages = (count + rows - 1) / rows;
  page = min(page, pages - 1);
  int n = 0;
  for (const Cell& c : cells) {
    if (c.state == CELL_EMPTY) continue;
    UpdateScanner u = updateScanner(c.w.mac);
    old += (u == UPS_OLD || u == UPS_FAILED) && c.state != CELL_LOST;
    int i = n++;
    if (i / rows != page) continue;
    int  y = 68 + i % rows * 32;
    char mac[8];
    shortMac(c.w.mac, mac, sizeof(mac));
    const char* text = "";
    uint16_t color = CLR_MUTED;
    switch (u) {
      case UPS_UNKNOWN:    text = c.state == CELL_LOST ? "lost" : "needs USB once"; break;
      case UPS_NO_ROOM:    text = "needs USB once"; break;
      case UPS_FOREIGN:    text = "other Nest"; color = CLR_ALARM_TEXT; break;
      case UPS_CURRENT:    text = "up to date"; color = CLR_TEXT; break;
      case UPS_OLD:        text = "other version"; color = CLR_ACCENT; break;
      case UPS_WAITING:    text = "waiting"; break;
      case UPS_LOADING:    snprintf(buf, sizeof(buf), "%d %%", updatePercent()); text = buf; color = CLR_ACCENT; break;
      case UPS_RESTARTING: text = "restarting"; color = CLR_ACCENT; break;
      case UPS_FAILED:     text = "failed, try again"; color = CLR_ALARM_TEXT; break;
    }
    gfxText(fontBold, 12, y, ALIGN_LEFT, CLR_TEXT, mac);
    gfxText(fontBody, W - 12, y, ALIGN_RIGHT, color, text, 150);
  }
  if (pages > 1) {
    snprintf(buf, sizeof(buf), "%d of %d", page + 1, pages);
    gfxText(fontBody, W / 2, 236, ALIGN_CENTER, CLR_MUTED, buf);
    if (page > 0)         button(T_PREV,   8, 218, 64, 38, "‹");
    if (page < pages - 1) button(T_NEXT, 168, 218, 64, 38, "›");
  }
  if (running)  gfxText(fontBody, W / 2, 292, ALIGN_CENTER, CLR_ACCENT, "Leave everything switched on", W - 8);
  else if (old) { snprintf(buf, sizeof(buf), "Update %d", old); button(T_UPDATE_START, 8, 264, W - 16, 50, buf, CLR_ACCENT, CLR_BG); }
}

static void buildDrones() {
  header("Drones");
  Drone all[DRONES_MAX];
  int n = dronesList(all);
  if (!n) { centerNote("No drones heard", "Only ones that send a Remote ID"); return; }
  const int rows = 2;
  pager((n + rows - 1) / rows * 4);
  for (int i = page * rows; i < n && i < (page + 1) * rows; i++) {
    const Drone& d = all[i];
    int  y = 66 + i % rows * 104;
    char buf[64], a[24], b[24];
    droneWhere(d, a, sizeof(a));
    gfxText(fontBold, 12, y, ALIGN_LEFT, CLR_ACCENT, a[0] ? a : d.hasPos ? "Needs GPS here" : "No position yet", 150);
    gfxText(fontBody, W - 12, y, ALIGN_RIGHT, CLR_MUTED, fmtAge(millis() - d.seenMs, buf, sizeof(buf)));
    gfxText(fontBody, 12, y + 23, ALIGN_LEFT, CLR_TEXT, d.id[0] ? d.id : "No ID yet", W - 24);
    strcpy(a, "–"); strcpy(b, "–");
    if (!isnan(d.heightM))  snprintf(a, sizeof(a), "%d m", (int)lroundf(d.heightM));
    if (!isnan(d.speedMps)) snprintf(b, sizeof(b), "%d km/h", (int)lroundf(d.speedMps * 3.6f));
    snprintf(buf, sizeof(buf), "Height %s, %s", a, b);
    gfxText(fontBody, 12, y + 45, ALIGN_LEFT, CLR_TEXT, buf, W - 24);
    placeText(d.hasPilot, d.pilotLat, d.pilotLon, a, sizeof(a));
    snprintf(buf, sizeof(buf), "Pilot %s", a[0] ? a : "unknown");
    gfxText(fontBody, 12, y + 67, ALIGN_LEFT, CLR_MUTED, buf, W - 24);
    gfxRect(12, y + 84, W - 24, 1, 0, CLR_PANEL);
  }
}

// A drone that turns up covers whatever screen is open, for a while or until it is
// tapped away. The screen below stays as it was.
#define POPUP_MS  20000
static bool     popup = false;
static uint8_t  popupMac[6];
static uint32_t popupMs = 0;

static bool popupOpen() {
  if (popup && millis() - popupMs >= POPUP_MS) popup = false;
  return popup;
}

static void buildPopup() {
  Drone all[DRONES_MAX], d = {};
  d.heightM = d.speedMps = NAN;
  int n = dronesList(all);
  for (int i = 0; i < n; i++) if (!memcmp(all[i].mac, popupMac, 6)) d = all[i];
  gfxRect(0, 0, W, 60, 0, CLR_ACCENT);
  gfxText(fontBold, W / 2, 30, ALIGN_CENTER, CLR_BG, "Drone nearby", W - 16);
  char buf[32];
  droneWhere(d, buf, sizeof(buf));
  gfxText(fontBold, W / 2, 90, ALIGN_CENTER, CLR_ACCENT, buf[0] ? buf : "No position yet", W - 16);
  strcpy(buf, "–");
  if (!isnan(d.heightM)) snprintf(buf, sizeof(buf), "%d m", (int)lroundf(d.heightM));
  infoRow(126, "Height", buf);
  strcpy(buf, "–");
  if (!isnan(d.speedMps)) snprintf(buf, sizeof(buf), "%d km/h", (int)lroundf(d.speedMps * 3.6f));
  infoRow(154, "Speed", buf);
  placeText(d.hasPilot, d.pilotLat, d.pilotLon, buf, sizeof(buf));
  infoRow(182, "Pilot", buf[0] ? buf : "unknown");
  gfxText(fontBody, W / 2, 214, ALIGN_CENTER, CLR_MUTED, d.id[0] ? d.id : "No ID yet", W - 16);
  button(T_POPUP_CLOSE, 8, 246, 110, 60, "Close");
  button(T_POPUP_SHOW, 122, 246, 110, 60, "All drones", CLR_ACCENT, CLR_BG);
}

static const int         GPS_MODES[]      = { GPS_MODE_BEIDOU, GPS_MODE_GLONASS, GPS_MODE_ALL };
static const char* const GPS_MODE_NAMES[] = { "GPS + BeiDou", "GPS + GLONASS", "All three" };

static void buildGps() {
  header("GPS satellites");
  GpsStatus gps = gpsStatus();
  char buf[40];
  if (gps.state == GPS_FIX) snprintf(buf, sizeof(buf), "%u used", gps.last.sats);
  infoRow(68, "Satellites", gps.state == GPS_ABSENT ? "no module" : gps.state == GPS_SEARCHING ? "searching" : buf);
  for (int i = 0; i < 3; i++) {
    int  y    = 88 + i * 50;
    bool on   = cfg.gpsMode == GPS_MODES[i];
    bool down = target(T_GPS_MODE + i, 8, y, W - 16, 48);
    gfxRect(8, y, W - 16, 44, 6, down ? CLR_TEXT : on ? CLR_ACCENT : CLR_PANEL);
    gfxText(fontBold, W / 2, y + 22, ALIGN_CENTER, down || on ? CLR_BG : CLR_TEXT, GPS_MODE_NAMES[i]);
  }
  const char *a = "", *b = "";
  uint16_t color = CLR_MUTED;
  int pin = gpsTxPin();
  char wire[32], sys[8];
  snprintf(wire, sizeof(wire), "Module RX belongs on IO%d", pin);
  switch (gpsReply()) {
    case GPS_REPLY_NONE:    a = "As set in the module"; b = pin < 0 ? "" : wire; break;
    case GPS_REPLY_WAITING: a = "Asking the module…"; color = CLR_ACCENT; break;
    case GPS_REPLY_OK:      a = "Confirmed by the module"; break;
    case GPS_REPLY_SILENT:  a = "No answer"; b = pin < 0 ? "" : wire; color = CLR_ALARM_TEXT; break;
    case GPS_REPLY_OTHER:
      gpsSystems(sys, sizeof(sys));
      snprintf(buf, sizeof(buf), "It stays with %s%s%s", strchr(sys, 'G') ? "GPS " : "",
               strchr(sys, 'B') ? "BeiDou " : "", strchr(sys, 'R') ? "GLONASS" : "");
      a = "The module cannot do that"; b = buf; color = CLR_ALARM_TEXT;
      break;
  }
  gfxText(fontBody, W / 2, 260, ALIGN_CENTER, color, a, W - 16);
  gfxText(fontBody, W / 2, 284, ALIGN_CENTER, CLR_MUTED, numberUnsaved ? "Not saved on the SD card" : b, W - 16);
}

#define ANTENNA_ROWS 5
static bool antennaFailed = false;

static void buildAntennas() {
  header("Compare antennas");
  char buf[40];
  AntennaState state = antennaState();
  if (state == ANTENNA_OFF) {
    gfxText(fontBody, W / 2, 84, ALIGN_CENTER, CLR_TEXT, "All scanners listen to the", W - 16);
    gfxText(fontBody, W / 2, 106, ALIGN_CENTER, CLR_TEXT, "same channels for 30 s.", W - 16);
    gfxText(fontBody, W / 2, 142, ALIGN_CENTER, CLR_MUTED, "Stay in one place, with", W - 16);
    gfxText(fontBody, W / 2, 164, ALIGN_CENTER, CLR_MUTED, "some WiFi around.", W - 16);
    if (antennaFailed) gfxText(fontBody, W / 2, 210, ALIGN_CENTER, CLR_ALARM_TEXT, "Not enough memory", W - 16);
    if (countCells(false) >= 2) button(T_ANTENNA_START, 8, 254, W - 16, 56, "Start", CLR_ACCENT, CLR_BG);
    else gfxText(fontBody, W / 2, 282, ALIGN_CENTER, CLR_ACCENT, "Needs two scanners or more", W - 16);
    return;
  }
  if (state == ANTENNA_RUNNING) {
    snprintf(buf, sizeof(buf), "%d", antennaSecondsLeft());
    gfxText(fontHero, W / 2, 150, ALIGN_CENTER, CLR_ACCENT, buf);
    gfxText(fontBody, W / 2, 196, ALIGN_CENTER, CLR_MUTED, "Listening, do not move", W - 16);
    return;
  }
  const int n = antennaScanners();
  if (n < 2) { centerNote("Nothing to compare", "Fewer than two scanners"); }
  else {
    gfxText(fontBody,  12, 62, ALIGN_LEFT,  CLR_MUTED, "Scanner");
    gfxText(fontBody, 154, 62, ALIGN_RIGHT, CLR_MUTED, "2.4 GHz");
    gfxText(fontBody, W - 12, 62, ALIGN_RIGHT, CLR_MUTED, "5 GHz");
  }
  pager(n, ANTENNA_ROWS);
  bool compared = false, weakest = false;
  for (int i = 0; i < n; i++) {
    AntennaResult r;
    const uint8_t* m = antennaScanner(i, r);
    bool weak = false;
    for (const AntennaBand& b : { r.g2, r.g5 }) { compared |= b.valid; weak |= b.valid && b.db <= ANTENNA_WEAK_DB; }
    weakest |= weak;
    if (n < 2 || i / ANTENNA_ROWS != page) continue;
    int  y = 90 + i % ANTENNA_ROWS * 30;
    char mac[8];
    shortMac(m, mac, sizeof(mac));
    gfxText(fontBold, 12, y, ALIGN_LEFT, weak ? CLR_ALARM_TEXT : CLR_TEXT, mac);
    int x = 154;
    for (const AntennaBand& b : { r.g2, r.g5 }) {
      if (b.valid) snprintf(buf, sizeof(buf), b.db ? "%+d dB" : "%d dB", b.db);
      else         strcpy(buf, "–");
      gfxText(fontBold, x, y, ALIGN_RIGHT, b.valid && b.db <= ANTENNA_WEAK_DB ? CLR_ALARM_TEXT : CLR_TEXT, buf);
      x = W - 12;
    }
  }
  if (n < 2) return;
  gfxText(fontBody, W / 2, 248, ALIGN_CENTER, weakest ? CLR_ALARM_TEXT : CLR_MUTED,
          !compared ? "Too little WiFi here" : weakest ? "Check plug and cable of the red one" : "All about the same", W - 8);
  if (n <= ANTENNA_ROWS) button(T_ANTENNA_START, 8, 270, W - 16, 44, "Again");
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
static IgnoreEntry* choices = nullptr;      // only while the screen is open
static int          choiceCount = 0;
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
  char code[QR_MAX_TEXT + 1];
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
  gfxText(fontCount, W / 2, 124, ALIGN_CENTER, CLR_BG, "H.O.R.N.E.T.");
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
  popup = false;                       // the alarm is more important
  if (millis() - lastUseMs >= ALARM_IDLE_MS) uiHome();
  displayWake();
  blinks = ALARM_BLINKS;
}

static void watchDrones() {
  if (uiCurrent() == SCR_LOGINS || blinks > 0) return;   // a phone reads the QR code, or there is an alarm
  Drone d;
  if (popupOpen() || !dronesNews(d) || uiCurrent() == SCR_DRONES) return;
  memcpy(popupMac, d.mac, 6);
  popupMs = millis();
  popup   = true;
  displayWake();
}

// Once a second.
void dimTick() {
  watchAlarms();
  watchDrones();
  if (uiCurrent() == SCR_LOGINS) displayWake();        // the phone reads the QR code
  if (blinks > 0) { blinks--; setDimmed(blinks % 2); return; }
  if (cfg.dimAfterMin == 0) setDimmed(false);
  else setDimmed(millis() - lastUseMs >= cfg.dimAfterMin * 60000UL);
}

// ── Screen selection ─────────────────────────────────────────────────────────
bool rigIsRecording() { return !strcmp(rigStatus(nestLogStats()).title, "Recording"); }

// The upload needs the memory, so lists exist only while a screen shows them.
static void freeLists() {
  ScreenId s = uiCurrent();
  if (s != SCR_FILE_LIST && s != SCR_FILE_DELETE) freeFiles();
  if (s != SCR_TRIPS && s != SCR_TRIP && s != SCR_TRIP_MORE) tripsFree();
  if (s != SCR_IGNORED) { delete[] choices; choices = nullptr; choiceCount = 0; }
}

void refreshDisplay() {
  if (uiCurrent() == SCR_LOGINS && setupState() == SETUP_OFF) uiPop();   // saved or timed out
  updateCells();
  updateRate();
  if (uiCurrent() != SCR_ANTENNAS && antennaState() != ANTENNA_OFF) antennaStop();   // an alarm may leave the screen
  freeLists();
  targetCount = 0;
  gfxBegin();
  if (popupOpen()) buildPopup();
  else switch (uiCurrent()) {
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
    case SCR_MORE:          buildMore();    break;
    case SCR_GPS:           buildGps();     break;
    case SCR_UPDATE:        buildUpdate();  break;
    case SCR_DRONES:        buildDrones();  break;
    case SCR_ANTENNAS:      buildAntennas(); break;
    case SCR_TRIP_MORE:     buildTripMore(); break;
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
  if (id >= T_GPS_MODE) {
    cfg.gpsMode   = GPS_MODES[id - T_GPS_MODE];
    numberUnsaved = saveNumber("gpsMode", cfg.gpsMode) != nullptr;
    gpsSetMode(cfg.gpsMode);
    return;
  }
  if (id >= T_DIM_AFTER) { setDisplay(cfg.brightness, DIM_AFTER[id - T_DIM_AFTER]); return; }
  if (id >= T_LEVEL)     { setDisplay(id - T_LEVEL, cfg.dimAfterMin); return; }
  if (id >= T_CHANNEL) {
    setMask((pick5g ? draft.ch5g : draft.ch2g) ^ (1UL << (id - T_CHANNEL + 1)));
    return;
  }
  if (id >= T_SPLIT_ROW) { openScan(id - T_SPLIT_ROW); return; }
  if (id >= T_CELL) {
    selectedCell = id - T_CELL;
    uiPush(SCR_WORKER_DETAIL);
    return;
  }
  if (id >= T_ALLOW && uiCurrent() == SCR_ZONE) { zoneChoice = id - T_ALLOW; return; }
  if (id >= T_ALLOW) {
    if (!choices) return;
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
    canResume = tripCanResume(tripAt(shownTrip).startUtc);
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
  switch (id) {
    case T_BACK:
      // Leaving a screen on top of a list goes back to the same page.
      if (uiCurrent() != SCR_TRIP && uiCurrent() != SCR_TRIP_MORE && uiCurrent() != SCR_SCAN && uiCurrent() != SCR_CHANNELS) page = 0;
      if (uiCurrent() == SCR_ANTENNAS) antennaStop();
      if (uiCurrent() == SCR_UPDATE) updateClose();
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
    case T_SPLIT:      page = 0; scanError = false; uiPush(SCR_SPLIT); break;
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
    case T_TRIP_MORE: uiPush(SCR_TRIP_MORE); break;
    case T_MORE:      numberUnsaved = false; uiPush(SCR_MORE); break;
    case T_GPS:       numberUnsaved = false; uiPush(SCR_GPS);  break;
    case T_DRONES:    page = 0; uiPush(SCR_DRONES); break;
    case T_UPDATE:    page = 0; updateOpen(); uiPush(SCR_UPDATE); break;
    case T_UPDATE_START: updateStart(); break;
    case T_ANTENNAS:  page = 0; antennaFailed = false; uiPush(SCR_ANTENNAS); break;
    case T_ANTENNA_START: page = 0; antennaFailed = !antennaStart(); break;
    case T_FEWER:
    case T_MORE_SCANNERS:
      setScanners(constrain(cfg.scanners + (id == T_FEWER ? -1 : 1), 1, CELLS));
      numberUnsaved = saveNumber("scanners", cfg.scanners) != nullptr;
      break;
    case T_GO_UPLOAD: uiPush(SCR_SETTINGS); break;
    case T_NEW_TRIP:  tripReset(); break;
    case T_POPUP_CLOSE: popup = false; break;
    case T_POPUP_SHOW:
      popup = false;
      page  = 0;
      uiHome();
      uiPush(SCR_DRONES);
      break;
    case T_PAUSE:     tripPause(!tripPaused()); break;
    case T_RESUME:
      tripResume(tripAt(shownTrip).startUtc);
      shownTrip = -1;
      uiHome();
      uiPush(SCR_TRIP);
      break;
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
      if (!choices) choices = new (std::nothrow) IgnoreEntry[IGNORE_MAX + NEARBY_MAX];
      choiceCount = choices ? ignoreChoices(choices) : 0;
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
