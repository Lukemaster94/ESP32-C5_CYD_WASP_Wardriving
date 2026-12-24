#pragma once
#include <cstdint>
#include <cstring>
struct WiFiStub {
  void macAddress(uint8_t* m) { const uint8_t n[6] = {0xA4, 0xCF, 0x12, 0x05, 0x7B, 0x90}; memcpy(m, n, 6); }
};
extern WiFiStub WiFi;
