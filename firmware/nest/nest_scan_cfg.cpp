#include "nest_scan_cfg.h"
#include "nest_espnow.h"
#include <Arduino.h>
#include <Preferences.h>

// The scanner reports its active settings about once a second and listens for a
// moment. The Nest answers every report with the wanted settings, so a restart
// on either side or a lost packet sorts itself out with the next report.

#define CFG_SLOTS    16
#define NVS_SPACE    "wasp-scan"
#define NVS_KEY      "cfg1"          // new name when StoredCfg changes

struct __attribute__((packed)) StoredCfg {
  uint8_t  mac[6];
  uint16_t ch2g;
  uint32_t ch5g;
  uint8_t  ble;
};

struct CfgSlot {
  bool       used, hasWanted, hasActual;
  uint8_t    mac[6];
  scan_cfg_t wanted, actual;
  uint16_t   roundMs;
};

static CfgSlot      slots[CFG_SLOTS];
static portMUX_TYPE cfgMux = portMUX_INITIALIZER_UNLOCKED;

// Both run with cfgMux held.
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
  if (!s) for (CfgSlot& c : slots) if (!c.hasWanted) { s = &c; break; }
  if (!s) return nullptr;
  *s = {};
  s->used = true;
  memcpy(s->mac, mac, 6);
  s->wanted = SCAN_CFG_ALL;
  return s;
}

void scanCfgBegin() {
  StoredCfg   stored[CFG_SLOTS];
  Preferences prefs;
  if (!prefs.begin(NVS_SPACE, true)) return;   // nothing stored yet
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
  Serial.printf("[SCAN] settings for %u scanner(s) loaded\n", (unsigned)n);
}

ScanCfgState scanCfgGet(const uint8_t mac[6], scan_cfg_t& out) {
  taskENTER_CRITICAL(&cfgMux);
  const CfgSlot* s = findSlot(mac);
  ScanCfgState state = SCAN_CFG_UNKNOWN;
  out = s ? s->wanted : SCAN_CFG_ALL;
  if (s && s->hasActual)
    state = scanCfgSame(s->wanted, s->actual) ? SCAN_CFG_APPLIED : SCAN_CFG_PENDING;
  taskEXIT_CRITICAL(&cfgMux);
  return state;
}

bool scanCfgSet(const uint8_t mac[6], const scan_cfg_t& cfg) {
  if (!scanCfgValid(cfg)) return false;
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
    for (const CfgSlot& c : slots) {
      if (!c.hasWanted) continue;
      memcpy(stored[n].mac, c.mac, 6);
      stored[n].ch2g = c.wanted.ch2g;
      stored[n].ch5g = c.wanted.ch5g;
      stored[n].ble  = c.wanted.ble;
      n++;
    }
  }
  taskEXIT_CRITICAL(&cfgMux);
  if (!s) return false;

  Preferences prefs;
  size_t want = n * sizeof(StoredCfg);
  bool ok = prefs.begin(NVS_SPACE, false) && prefs.putBytes(NVS_KEY, stored, want) == want;
  prefs.end();
  if (!ok) {
    Serial.println("[SCAN] settings not stored");
    taskENTER_CRITICAL(&cfgMux);
    s->wanted    = before;
    s->hasWanted = had;
    taskEXIT_CRITICAL(&cfgMux);
  }
  return ok;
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
    s->roundMs   = st.roundMs;
    wanted       = s->wanted;
  }
  taskEXIT_CRITICAL(&cfgMux);

  sendScanCfg(st.workerMac, wanted);
  if (changed)
    Serial.printf("[SCAN] %02X:%02X:%02X:%02X:%02X:%02X runs 2.4G=%04X 5G=%07lX BLE=%u\n",
                  st.workerMac[0], st.workerMac[1], st.workerMac[2],
                  st.workerMac[3], st.workerMac[4], st.workerMac[5],
                  actual.ch2g, (unsigned long)actual.ch5g, actual.ble);
}
