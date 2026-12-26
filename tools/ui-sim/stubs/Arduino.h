#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "WString.h"
using std::max;
using std::min;
struct SerialStub {
  template <class... A> void printf(const char* f, A... a) { fprintf(stderr, f, a...); }
  void println(const char* s) { fprintf(stderr, "%s\n", s); }
};
extern SerialStub Serial;
extern uint32_t   simMillis;
extern int        simLight;
inline void ledcWrite(int, int level) { simLight = level; }
inline uint32_t esp_random() { return rand(); }
inline int constrain(long v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
inline size_t strlcpy(char* d, const char* s, size_t n) { snprintf(d, n, "%s", s); return strlen(s); }
inline uint32_t millis() { return simMillis; }
