// Tests firmware/nest/nest_known.cpp with real files. See run.sh.
#include "nest_known.h"
#include "nest_log.h"
#include "nest_sd.h"
#include <Arduino.h>
#include <SD.h>

SerialStub Serial;
SDStub     SD;
uint32_t   simMillis = 100000;
int        simLight = 0;
long       sdWrites = 0;
bool       sdOk = true;
SemaphoreHandle_t sdMutex = nullptr;
static NestLogStats stats = { 0, 0, 0, 0, 0, false, 9000 };
NestLogStats nestLogStats() { return stats; }

static int failures = 0;
static void check(bool ok, const char* what) { if (!ok) { failures++; printf("FAILED: %s\n", what); } }
static void put(const char* path, const std::string& text) { FILE* f = fopen(path, "w"); fputs(text.c_str(), f); fclose(f); }
static bool add(int n) { uint8_t m[6] = { 0xAA, 0xBB, (uint8_t)(n >> 24), (uint8_t)(n >> 16), (uint8_t)(n >> 8), (uint8_t)n }; return knownAdd(m); }
static std::string row(int n, const char* name, const char* end) {
  char l[200];
  snprintf(l, sizeof(l), "AA:BB:00:%02X:%02X:%02X,%s,[WPA2][ESS],2026-12-26 10:00:00,1,2412,-50,50.1,8.0,100,5.0,,,%s\n", n >> 16 & 255, n >> 8 & 255, n & 255, name, end);
  return l;
}

int main() {
  if (system("rm -rf card && mkdir -p card/logs/A card/logs/B card/logs/C")) return 1;
  std::string big = "WigleWifi-1.6,x\nMAC,SSID,Type\n";
  for (int i = 0; i < 3000; i++) big += row(i, i % 9 ? "home" : "\"a,BLE, b\"", "WIFI");
  put("card/logs/A/1.csv.done", big);
  put("card/logs/A/2.csv", row(5000, "", "WIFI") + row(5001, "", "BLE"));
  put("card/logs/A/3.csv.part", row(5002, "", "WIFI"));
  put("card/logs/C/4.csv.wigle", "AA:BB:00:00:14:00,\"x\",[WPA2],1,1,1,1,1,1,1,1,WIFI,,\r\nAA:BB:00:00:14:01,x,y,BLE,,\r\n" + row(5003, "last", "WIFI").substr(0, 60));
  check(!add(7) && !knownReady(), "nothing is new before the file is there");
  int steps = 0;
  while (knownTick()) if (++steps == 700) { sdTake(); knownClose(); sdGive(); }     // switched off in the middle
  check(knownReady(), "ready");
  int again = 0;
  for (int i = 0; i < 3000; i++) again += add(i);
  check(again == 0, "networks of old recordings are known");
  check(!add(5000) && add(5001) && add(5002), "Bluetooth and the open file do not count");
  check(!add(0x1400), "old column order");
  check(!add(5001), "known from now on");
  knownClose(); knownTick();
  check(knownReady() && !add(5001) && add(5004), "kept after a restart");
  int fresh = 0;
  for (int i = 100000; i < 200000; i++) fresh += add(i);
  printf("known: %d of 100000 new ones recognised\n", fresh);
  check(fresh > 99500, "few mistaken for known");
  sdOk = false;
  check(!add(900001) && !knownTick(), "no card");
  sdOk = true;
  knownClose(); put("card/known.bin", "broken"); while (knownTick()) {}
  check(knownReady() && !add(3) && add(900001), "a damaged file is built again");
  // A card that has been in use for long
  knownClose(); remove("card/known.bin");
  for (int i = 0; i < 400; i++) put(("card/logs/B/" + std::to_string(i) + ".csv.done").c_str(), row(1000000 + i, "n", "WIFI") + row(1000000 + i, "n", "WIFI"));
  SD.opened = 0; long before = sdWrites;
  while (knownTick()) {}
  check(knownReady() && !add(1000000) && !add(1000399), "many files");
  check(SD.opened < 1300, "files are opened once only");
  printf("known: %ld files opened, %ld writes\n", SD.opened, sdWrites - before);
  stats.freeMb = 5; knownClose(); remove("card/known.bin");
  check(!knownTick() && !knownReady(), "not on a full card");
  if (system("rm -rf card")) return 1;
  printf("%s\n", failures ? "known FAILED" : "known OK");
  return failures != 0;
}
