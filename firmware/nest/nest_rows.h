#pragma once

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// What a WiGLE CSV row says about who was heard and where.
struct RowInfo {
  uint8_t mac[6];
  float   lat, lon;
};

// False = no data row (header or damaged).
static inline bool parseRow(const char* line, RowInfo& r) {
  for (int i = 0; i < 17; i++) {
    char c = line[i];
    if (i % 3 == 2) { if (c != ':') return false; continue; }
    int v = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10
          : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    if (v < 0) return false;
    r.mac[i / 3] = i % 3 ? r.mac[i / 3] << 4 | v : v;
  }
  // The position follows the 7th comma. Names are quoted and may have commas.
  int  commas = 0;
  bool quoted = false;
  for (const char* p = line + 17; *p; p++) {
    if (*p == '"') quoted = !quoted;
    if (*p != ',' || quoted || ++commas < 7) continue;
    char* end;
    r.lat = strtof(p + 1, &end);
    if (end == p + 1 || *end != ',') return false;
    r.lon = strtof(end + 1, &end);
    return *end == ',';
  }
  return false;
}

// Files from firmware before 2026-12-27 end their lines with \r\n and have the last
// columns as Type,RCOIs,MfgrId instead of RCOIs,MfgrId,Type. Puts one line right
// and returns its new length.
static inline int tidyRow(char* line, int len) {
  int end = len;
  while (end && (line[end - 1] == '\n' || line[end - 1] == '\r')) end--;
  int c[3], found = 0;               // the last three commas, from the right
  for (int i = end - 1; i >= 0 && found < 3; i--) if (line[i] == ',') c[found++] = i;
  if (found == 3) {
    int  from = c[2] + 1, typeLen = c[1] - from;
    bool old  = (typeLen == 4 && (!memcmp(line + from, "WIFI", 4) || !memcmp(line + from, "Type", 4))) ||
                (typeLen == 3 && !memcmp(line + from, "BLE", 3));
    if (old) {
      char type[4];
      memcpy(type, line + from, typeLen);
      memmove(line + from, line + c[1] + 1, end - c[1] - 1);
      line[end - typeLen - 1] = ',';
      memcpy(line + end - typeLen, type, typeLen);
    }
  }
  if (end < len) line[end++] = '\n';
  return end;
}

// Copies CSV text and leaves out the rows drop(row) wants gone. Takes the text in
// pieces of any size and hands complete lines to put(text, length).
#define ROW_MAX 300

struct RowFilter {
  char line[ROW_MAX + 1];
  int  len  = 0;
  bool tail = false;      // rest of a line too long to be a row

  template <class Drop, class Put>
  bool run(const uint8_t* in, size_t n, Drop drop, Put put) {
    for (size_t i = 0; i < n; i++) {
      line[len++] = (char)in[i];
      if (in[i] != '\n' && len < ROW_MAX) continue;
      if (!flush(drop, put)) return false;
      tail = in[i] != '\n';
    }
    return true;
  }

  // Call at the end, the last line may have no line break.
  template <class Drop, class Put>
  bool flush(Drop drop, Put put) {
    line[len] = '\0';
    RowInfo r;
    bool gone = !tail && parseRow(line, r) && drop(r);
    int  n = tail || gone ? len : tidyRow(line, len);
    len  = 0;
    return gone || n == 0 || put(line, (size_t)n);
  }
};
