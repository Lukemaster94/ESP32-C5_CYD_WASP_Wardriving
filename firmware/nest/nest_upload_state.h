#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>

// The file name remembers which service already has a log file, so a retry sends
// only what is missing:
//
//   x.csv         nobody        x.csv.wigle   only WiGLE
//   x.csv.done    everyone      x.csv.wdg     only WDGWars
//
// No Arduino dependencies.

#define SENT_WIGLE  1
#define SENT_WDG    2
#define SENT_ALL    (SENT_WIGLE | SENT_WDG)

// Who has the file, or -1 when it is no finished log file.
static inline int uploadSentTo(const char* name) {
  const char* dot = strstr(name, ".csv");
  if (!dot) return -1;
  const char* end = dot + 4;
  if (!*end)                  return 0;
  if (!strcmp(end, ".wigle")) return SENT_WIGLE;
  if (!strcmp(end, ".wdg"))   return SENT_WDG;
  if (!strcmp(end, ".done"))  return SENT_ALL;
  return -1;
}

// Name of a file that sent have. Must be a name uploadSentTo() knows.
static inline void uploadName(const char* name, int sent, char* out, size_t len) {
  static const char* const ends[] = { "", ".wigle", ".wdg", ".done" };
  int base = (int)(strstr(name, ".csv") + 4 - name);
  snprintf(out, len, "%.*s%s", base, name, ends[sent & SENT_ALL]);
}

// Looks for key: true or false in a JSON answer. key comes with its quotes.
// 1, 0, or -1 when absent.
static inline int uploadAnswer(const char* body, const char* key) {
  const char* p = strstr(body, key);
  if (!p) return -1;
  p += strlen(key);
  while (*p == ' ' || *p == ':') p++;
  return !strncmp(p, "true", 4) ? 1 : !strncmp(p, "false", 5) ? 0 : -1;
}
