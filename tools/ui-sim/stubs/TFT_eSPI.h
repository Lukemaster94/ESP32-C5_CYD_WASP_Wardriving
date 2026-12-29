#pragma once
#include <cstdint>
// Stand-in for the display: collects the pixels in a frame buffer.
struct TFT_eSPI {
  uint16_t fb[320][240] = {};
  int wx = 0, wy = 0, ww = 0, pos = 0;
  long pushed = 0;
  void init() {}
  void setRotation(int) {}
  void startWrite() {}
  void endWrite() {}
  void setAddrWindow(int x, int y, int w, int) { wx = x; wy = y; ww = w; pos = 0; }
  void pushColors(uint16_t* d, uint32_t n, bool) {
    pushed += n;
    while (n--) { fb[wy + pos / ww][wx + pos % ww] = *d++; pos++; }
  }
};
