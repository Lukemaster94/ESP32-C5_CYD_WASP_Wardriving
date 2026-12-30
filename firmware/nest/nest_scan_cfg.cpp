#include "nest_scan_cfg.h"
#include "nest_antenna_test.h"
#include "nest_espnow.h"
#include "nest_scan_auto.h"
#include "nest_types.h"
#include <Arduino.h>
#include <Preferences.h>

// The scanner reports its active settings about once a second and listens for a
// moment. The Nest answers every report with the wanted settings, so a restart
// on either side or a lost packet sorts itself out with the next report.
//
// Two sets of wanted settings exist per scanner: the stored manual one and the
// share the automatic gave it. scanMode decides which of them counts.

#define CFG_SLOTS    32
#define NVS_SPACE    "wasp-scan"
#define NVS_KEY      "cfg1"          // new name when StoredCfg changes
#define NVS_MODE     "auto"          // 0 manual, 1 mix, 2 split
#define AUTO_SETTLE_MS  3000         // wait for all scanners before sharing out again

struct __attribute__((packed)) StoredCfg {
  uint8_t  mac[6];
  uint16_t ch2g;
  uint32_t ch5g;
  uint8_t  ble;
};

struct CfgSlot {
  bool       used, hasWanted, hasActual, online;
  uint8_t    mac[6];
  scan_cfg_t wanted, share, actual;
  uint32_t   reportMs;
  uint16_t   roundMs;
};

static CfgSlot      slots[CFG_SLOTS];
static volatile ScanMode scanMode = SCAN_MODE_MIX;
static const scan_cfg_t SCAN_CFG_TEST = { 1 << 1 | 1 << 6 | 1 << 11, SCAN_5G_FAST, 0 };
static volatile bool testing = false;
static bool         shareDue   = false;   // the set of scanners changed
static uint32_t     shareAtMs  = 0;
static portMUX_TYPE cfgMux = portMUX_INITIALIZER_UNLOCKED;

// These run with cfgMux held.
static const scan_cfg_t& effective(const CfgSlot& s) {
  if (testing) return SCAN_CFG_TEST;
  return scanMode == SCAN_MODE_MANUAL ? s.wanted : s.share;
}

void scanTestSet(bool on) { testing = on; }

static void scheduleShare(uint32_t delayMs) {
  shareDue  = true;
  shareAtMs = millis() + delayMs;
}

static CfgSlot* findSlot(const uint8_t mac[6]) {
  for (CfgSlot& s : slots)
    if (s.used && memcmp(s.mac, mac, 6) == 0) return &s;
  return nullptr;
}

static CfgSlot* addSlot(const uint8_t mac[6]) {
  CfgSlot* s = findSlot(mac);
  if (s) return s;
  for (CfgSlot& c : slots) if (!c.used) { s = &c; break; }
  // Full: give up a scanner that has no stored settings, never one that has.
  if (!s) for (CfgSlot& c : slots) if (!c.hasWanted && !c.online) { s = &c; break; }
  if (!s) return nullptr;
  *s = {};
  s->used = true;
  memcpy(s->mac, mac, 6);
  s->wanted = SCAN_CFG_ALL;
  s->share  = SCAN_CFG_ALL;
  return s;
}

static size_t packStored(StoredCfg* out) {
  size_t n = 0;
  for (const CfgSlot& c : slots) {
    if (!c.hasWanted) continue;
    memcpy(out[n].mac, c.mac, 6);
    out[n].ch2g = c.wanted.ch2g;
    out[n].ch5g = c.wanted.ch5g;
    out[n].ble  = c.wanted.ble;
    n++;
  }
  return n;
}

// Without the lock: flash writes take milliseconds.
static bool store(const StoredCfg* cfgs, size_t n, ScanMode mode) {
  Preferences prefs;
  if (!prefs.begin(NVS_SPACE, false)) return false;
  size_t len = n * sizeof(StoredCfg);
  bool ok = (n == 0 || prefs.putBytes(NVS_KEY, cfgs, len) == len) &&
            prefs.putUChar(NVS_MODE, mode == SCAN_MODE_MANUAL ? 0 : mode == SCAN_MODE_MIX ? 1 : 2) > 0;
  prefs.end();
  if (!ok) Serial.println("[SCAN] settings not stored");
  return ok;
}

static const char* modeName(ScanMode m) {
  return m == SCAN_MODE_MANUAL ? "manual" : m == SCAN_MODE_MIX ? "auto mix" : "auto split";
}

void scanCfgBegin() {
  StoredCfg   stored[CFG_SLOTS];
  Preferences prefs;
  if (!prefs.begin(NVS_SPACE, true)) return;   // nothing stored yet
  uint8_t mode = prefs.getUChar(NVS_MODE, 1);
  scanMode = mode == 0 ? SCAN_MODE_MANUAL : mode == 2 ? SCAN_MODE_SPLIT : SCAN_MODE_MIX;
  size_t n = prefs.getBytes(NVS_KEY, stored, sizeof(stored)) / sizeof(StoredCfg);
  prefs.end();
  for (size_t i = 0; i < n; i++) {
    scan_cfg_t c = { stored[i].ch2g, stored[i].ch5g, stored[i].ble };
    if (!scanCfgValid(c)) continue;
    CfgSlot* s = addSlot(stored[i].mac);
    if (!s) break;
    s->wanted    = c;
    s->hasWanted = true;
  }
  Serial.printf("[SCAN] %s, settings for %u scanner(s) loaded\n", modeName(scanMode), (unsigned)n);
}

ScanCfgState scanCfgGet(const uint8_t mac[6], scan_cfg_t& out) {
  taskENTER_CRITICAL(&cfgMux);
  const CfgSlot* s = findSlot(mac);
  ScanCfgState state = SCAN_CFG_UNKNOWN;
  out = s ? effective(*s) : SCAN_CFG_ALL;
  if (s && s->hasActual)
    state = scanCfgSame(out, s->actual) ? SCAN_CFG_APPLIED : SCAN_CFG_PENDING;
  taskEXIT_CRITICAL(&cfgMux);
  return state;
}

bool scanCfgSet(const uint8_t mac[6], const scan_cfg_t& cfg) {
  if (!scanCfgValid(cfg)) return false;
  if (!scanModeSet(SCAN_MODE_MANUAL)) return false;
  StoredCfg stored[CFG_SLOTS];
  size_t    n = 0;
  scan_cfg_t before = SCAN_CFG_ALL;
  bool       had = false;

  taskENTER_CRITICAL(&cfgMux);
  CfgSlot* s = addSlot(mac);
  if (s) {
    before = s->wanted;
    had    = s->hasWanted;
    s->wanted    = cfg;
    s->hasWanted = true;
    n = packStored(stored);
  }
  taskEXIT_CRITICAL(&cfgMux);
  if (!s) return false;

  bool ok = store(stored, n, SCAN_MODE_MANUAL);
  if (!ok) {
    taskENTER_CRITICAL(&cfgMux);
    s->wanted    = before;
    s->hasWanted = had;
    taskEXIT_CRITICAL(&cfgMux);
  }
  return ok;
}

ScanMode scanModeGet() {
  return scanMode;
}

bool scanModeSet(ScanMode mode) {
  const ScanMode before = scanMode;
  if (mode == before) return true;
  static CfgSlot backup[CFG_SLOTS];   // loop task only
  StoredCfg stored[CFG_SLOTS];

  taskENTER_CRITICAL(&cfgMux);
  memcpy(backup, slots, sizeof(backup));
  if (mode != SCAN_MODE_MANUAL) {
    scheduleShare(0);
  } else {
    for (CfgSlot& s : slots) {
      if (!s.online) continue;        // keeps its old manual settings
      s.wanted    = s.share;
      s.hasWanted = true;
    }
  }
  scanMode = mode;
  size_t n = packStored(stored);
  taskEXIT_CRITICAL(&cfgMux);

  if (store(stored, n, mode)) return true;
  taskENTER_CRITICAL(&cfgMux);
  for (int i = 0; i < CFG_SLOTS; i++) {
    if (!slots[i].used || memcmp(slots[i].mac, backup[i].mac, 6) != 0) continue;
    slots[i].wanted    = backup[i].wanted;
    slots[i].hasWanted = backup[i].hasWanted;
  }
  scanMode = before;
  if (before != SCAN_MODE_MANUAL) scheduleShare(0);   // a tick may have used the new mode
  taskEXIT_CRITICAL(&cfgMux);
  return false;
}

void scanCfgTick() {
  uint8_t macs[CFG_SLOTS][6];
  int     n     = 0;
  bool    split = false;
  taskENTER_CRITICAL(&cfgMux);
  uint32_t now = millis();
  for (CfgSlot& s : slots) {
    if (!s.online || now - s.reportMs < WORKER_TIMEOUT_MS) continue;
    s.online = false;
    scheduleShare(AUTO_SETTLE_MS);
  }
  if (scanMode != SCAN_MODE_MANUAL && shareDue && (int32_t)(now - shareAtMs) >= 0) {
    shareDue = false;
    // Sorted by MAC, so the same scanners always get the same shares.
    CfgSlot* list[CFG_SLOTS];
    for (CfgSlot& s : slots) {
      if (!s.online) continue;
      int i = n++;
      for (; i > 0 && memcmp(list[i - 1]->mac, s.mac, 6) > 0; i--) list[i] = list[i - 1];
      list[i] = &s;
    }
    for (int i = 0; i < n; i++) memcpy(macs[i], list[i]->mac, 6);
    split = scanMode == SCAN_MODE_SPLIT;
  }
  taskEXIT_CRITICAL(&cfgMux);
  if (!n) return;

  // Takes some milliseconds, too long with interrupts off.
  static scan_cfg_t share[CFG_SLOTS];
  scanShareOut(share, n, split);
  taskENTER_CRITICAL(&cfgMux);
  for (int i = 0; i < n; i++) {
    CfgSlot* s = findSlot(macs[i]);
    if (s) s->share = share[i];
  }
  taskEXIT_CRITICAL(&cfgMux);
  Serial.printf("[SCAN] channels shared out among %d scanner(s)\n", n);
}

uint16_t scanRoundMs(const uint8_t mac[6]) {
  taskENTER_CRITICAL(&cfgMux);
  const CfgSlot* s = findSlot(mac);
  uint16_t ms = s ? s->roundMs : 0;
  taskEXIT_CRITICAL(&cfgMux);
  return ms;
}

void scanCfgOnState(const uint8_t* data, size_t len) {
  scan_state_t st;
  if (len != sizeof(st)) return;
  memcpy(&st, data, sizeof(st));
  scan_cfg_t actual = { st.ch2g, st.ch5g, st.ble };
  scan_cfg_t wanted = SCAN_CFG_ALL;
  bool changed = false;

  taskENTER_CRITICAL(&cfgMux);
  CfgSlot* s = addSlot(st.workerMac);
  if (s) {
    changed      = !s->hasActual || !scanCfgSame(s->actual, actual);
    s->actual    = actual;
    s->hasActual = true;
    s->reportMs  = millis();
    if (!s->online) { s->online = true; scheduleShare(AUTO_SETTLE_MS); }
    s->roundMs   = st.roundMs;
    wanted       = effective(*s);
  }
  taskEXIT_CRITICAL(&cfgMux);

  sendScanCfg(st.workerMac, wanted);
  if (testing && scanCfgSame(actual, SCAN_CFG_TEST)) antennaJoin(st.workerMac);
  if (changed)
    Serial.printf("[SCAN] %02X:%02X:%02X:%02X:%02X:%02X runs 2.4G=%04X 5G=%07lX BLE=%u\n",
                  st.workerMac[0], st.workerMac[1], st.workerMac[2],
                  st.workerMac[3], st.workerMac[4], st.workerMac[5],
                  actual.ch2g, (unsigned long)actual.ch5g, actual.ble);
}
