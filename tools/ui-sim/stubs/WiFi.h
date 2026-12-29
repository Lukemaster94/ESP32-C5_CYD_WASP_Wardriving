#pragma once
#include <cstdint>
#include <cstring>
#include <vector>
#include "WString.h"
#define WIFI_SCAN_RUNNING (-1)
#define WIFI_MODE_AP 2
struct WiFiStub {
  std::vector<const char*> found;
  int    scan = -2, stations = 0;
  String apSsid, apPsk;
  int    getMode() { return apSsid.empty() ? 1 : 3; }
  void   softAPdisconnect(bool) { apSsid = ""; apPsk = ""; }
  void   setSleep(bool) {}
  void   macAddress(uint8_t* m) { const uint8_t n[6] = {0xA4, 0xCF, 0x12, 0x05, 0x7B, 0x90}; memcpy(m, n, 6); }
  void   scanNetworks(bool, bool, bool, int) { scan = WIFI_SCAN_RUNNING; }
  int    scanComplete() { return scan; }
  void   scanDelete() { scan = -2; }
  String SSID(int i) { return found[i]; }
  void   softAP(const char* s, const char* p, int) { apSsid = s; apPsk = p; }
  int    softAPgetStationNum() { return stations; }
};
extern WiFiStub WiFi;
