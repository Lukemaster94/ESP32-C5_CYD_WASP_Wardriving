#include "nest_ignore.h"
#include "nest_sd.h"
#include "../common/wasp_mac.h"
#include <Arduino.h>
#include <SD.h>

#define IGNORE_PATH   "/ignore.csv"
#define IGNORE_TEMP   "/ignore.new"
#define SAVE_RETRY_MS 10000
#define NEARBY_MS     60000     // forgotten when not heard for this long

extern bool sdOk;

struct Nearby {
  IgnoreEntry e;
  uint32_t    seenMs;
  bool        used;
};

static portMUX_TYPE  mux = portMUX_INITIALIZER_UNLOCKED;   // guards list and nearby
static IgnoreEntry   list[IGNORE_MAX];                     // oldest first
static int           listLen = 0;
static Nearby        nearby[NEARBY_MAX];
static volatile bool dirty   = false;
static uint32_t      retryAt = 0;

static int findIgnored(const uint8_t mac[6]) {
  for (int i = 0; i < listLen; i++) if (memcmp(list[i].mac, mac, 6) == 0) return i;
  return -1;
}

static void fill(IgnoreEntry& e, const uint8_t mac[6], const char* name) {
  e = {};
  memcpy(e.mac, mac, 6);
  for (size_t n = 0; name[n] && n < sizeof(e.name) - 1; n++)
    e.name[n] = (uint8_t)name[n] < 32 ? ' ' : name[n];
}

bool ignoreHas(const uint8_t mac[6]) {
  taskENTER_CRITICAL(&mux);
  bool has = findIgnored(mac) >= 0;
  taskEXIT_CRITICAL(&mux);
  return has;
}

bool ignoreSet(const uint8_t mac[6], const char* name, bool on) {
  bool ok = true;
  taskENTER_CRITICAL(&mux);
  int i = findIgnored(mac);
  if (on && i < 0) {
    ok = listLen < IGNORE_MAX;
    if (ok) { fill(list[listLen++], mac, name); dirty = true; }
  } else if (!on && i >= 0) {
    memmove(&list[i], &list[i + 1], (--listLen - i) * sizeof(list[0]));
    dirty = true;
  }
  taskEXIT_CRITICAL(&mux);
  return ok;
}

void nearbySeen(const uint8_t mac[6], const char* name, int8_t rssi, bool rides, uint32_t now) {
  taskENTER_CRITICAL(&mux);
  Nearby* slot = nullptr;
  for (Nearby& n : nearby)
    if (n.used && memcmp(n.e.mac, mac, 6) == 0) { slot = &n; break; }
  if (slot) {
    if (name[0]) { bool r = slot->e.rides; fill(slot->e, mac, name); slot->e.rides = r; }
  } else {
    Nearby* weakest = nullptr;
    for (Nearby& n : nearby) {
      if (!n.used || (int32_t)(now - n.seenMs) > NEARBY_MS) { slot = &n; break; }
      if (!n.e.rides && (!weakest || n.e.rssi < weakest->e.rssi)) weakest = &n;
    }
    if (!slot && weakest && (rides || rssi > weakest->e.rssi)) slot = weakest;
    if (slot) { fill(slot->e, mac, name); slot->used = true; }
  }
  if (slot) {
    slot->e.rssi   = rssi;
    slot->e.rides |= rides;
    slot->seenMs   = now;
  }
  taskEXIT_CRITICAL(&mux);
}

int ignoreChoices(IgnoreEntry out[IGNORE_MAX + NEARBY_MAX]) {
  int n = 0;
  taskENTER_CRITICAL(&mux);
  for (int i = listLen - 1; i >= 0; i--) out[n++] = list[i];
  const int first = n;
  uint32_t now = millis();
  for (const Nearby& c : nearby) {
    if (!c.used || (int32_t)(now - c.seenMs) > NEARBY_MS || findIgnored(c.e.mac) >= 0) continue;
    int i = n++;
    auto before = [&c](const IgnoreEntry& o) {
      return c.e.rides != o.rides ? c.e.rides : c.e.rssi > o.rssi;
    };
    for (; i > first && before(out[i - 1]); i--) out[i] = out[i - 1];
    out[i] = c.e;
  }
  taskEXIT_CRITICAL(&mux);
  return n;
}

void ignoreLoad() {
  // The power went away between the two steps at the end of ignoreSaveTick().
  if (!SD.exists(IGNORE_PATH) && SD.exists(IGNORE_TEMP)) SD.rename(IGNORE_TEMP, IGNORE_PATH);
  if (!SD.exists(IGNORE_PATH)) return;
  File f = SD.open(IGNORE_PATH);
  while (f && f.available()) {
    String line = f.readStringUntil('\n');
    if (line.length() && line[line.length() - 1] == '\r') line = line.substring(0, line.length() - 1);
    uint8_t m[6];
    if (line.length() < 17 ||
        sscanf(line.c_str(), "%hhx:%hhx:%hhx:%hhx:%hhx:%hhx", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) != 6)
      continue;
    bool wasDirty = dirty;
    ignoreSet(m, line.length() > 18 ? line.c_str() + 18 : "", true);
    dirty = wasDirty;
  }
  if (f) f.close();
  Serial.printf("[IGNORE] %d network(s) on the list\n", listLen);
}

void ignoreSaveTick() {
  if (!dirty || !sdOk || (int32_t)(millis() - retryAt) < 0) return;
  dirty = false;             // a change from here on sets it again
  String text;
  for (int i = 0; ; i++) {
    IgnoreEntry e;
    taskENTER_CRITICAL(&mux);
    bool more = i < listLen;
    if (more) e = list[i];
    taskEXIT_CRITICAL(&mux);
    if (!more) break;
    char line[56], mac[18];
    formatMacColon(e.mac, mac, sizeof(mac));
    snprintf(line, sizeof(line), "%s,%s\n", mac, e.name);
    text += line;
  }
  sdTake();
  File out = SD.open(IGNORE_TEMP, FILE_WRITE);
  bool ok = out && out.print(text) == text.length();
  if (out) out.close();
  if (ok) {
    SD.remove(IGNORE_PATH);
    ok = SD.rename(IGNORE_TEMP, IGNORE_PATH);
  }
  sdGive();
  if (ok) return;
  dirty   = true;
  retryAt = millis() + SAVE_RETRY_MS;
  Serial.println("[IGNORE] saving failed");
}
