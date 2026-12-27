#pragma once

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The file name remembers which service already has a log file, so nothing is sent
// twice:
//
//   x.csv         nobody        x.csv.wigle     only WiGLE
//   x.csv.done    everyone      x.csv.wdg       only WDGWars
//   x.csv.unsureN sent completely, but no clear answer came back. N holds the bits
//                 below. Only the user can release such a file for another try.
//
// No Arduino dependencies.

#define SENT_WIGLE  1
#define SENT_WDG    2
#define SENT_ALL    (SENT_WIGLE | SENT_WDG)
#define UNSURE(service)  ((service) << 2)
#define UNSURE_ALL  UNSURE(SENT_ALL)

// Who has the file and who may have it, or -1 when it is no finished log file.
static inline int uploadSentTo(const char* name) {
  const char* dot = strstr(name, ".csv");
  if (!dot) return -1;
  const char* end = dot + 4;
  if (!*end)                  return 0;
  if (!strcmp(end, ".wigle")) return SENT_WIGLE;
  if (!strcmp(end, ".wdg"))   return SENT_WDG;
  if (!strcmp(end, ".done"))  return SENT_ALL;
  if (!strncmp(end, ".unsure", 7)) {
    int n = atoi(end + 7);
    if ((n & UNSURE_ALL) && n <= (SENT_ALL | UNSURE_ALL)) return n;
  }
  return -1;
}

// The services that must not get the file (again).
static inline int uploadBlocked(int sent) { return (sent | sent >> 2) & SENT_ALL; }

// Name of a file that sent have. Must be a name uploadSentTo() knows.
static inline void uploadName(const char* name, int sent, char* out, size_t len) {
  static const char* const ends[] = { "", ".wigle", ".wdg", ".done" };
  int base = (int)(strstr(name, ".csv") + 4 - name);
  if (sent & UNSURE_ALL) snprintf(out, len, "%.*s.unsure%d", base, name, sent);
  else                   snprintf(out, len, "%.*s%s", base, name, ends[sent & SENT_ALL]);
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
