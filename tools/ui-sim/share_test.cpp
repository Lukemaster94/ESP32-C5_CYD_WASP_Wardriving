// Tests firmware/nest/nest_scan_auto.h for every number of scanners. See run.sh.
#include "nest_scan_auto.h"
#include <chrono>
#include <cstdio>

int main() {
  int bad = 0;
  for (int split = 0; split < 2; split++)
    for (int n = 1; n <= SHARE_MAX; n++) {
      scan_cfg_t c[SHARE_MAX];
      auto t0 = std::chrono::steady_clock::now();
      scanShareOut(c, n, split);
      double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      uint32_t all2 = 0, all5 = 0;
      int ble = 0;
      for (int i = 0; i < n; i++) {
        all2 |= c[i].ch2g; all5 |= c[i].ch5g; ble += c[i].ble;
        bool ok = scanCfgValid(c[i]) && (c[i].ch2g || c[i].ch5g) && !(split && n > 1 && c[i].ch2g && c[i].ch5g);
        if (!ok) { bad++; printf("FAILED: n=%d split=%d scanner %d: %04X %07X\n", n, split, i, c[i].ch2g, (unsigned)c[i].ch5g); }
      }
      if (all2 != SCAN_2G_ALL || all5 != SCAN_5G_ALL || ble != 1) { bad++; printf("FAILED: n=%d split=%d leaves channels out\n", n, split); }
      if (n == 6 || n == 20 || n == 24) printf("share: n=%d split=%d %.2f ms here\n", n, split, ms);
    }
  printf("%s\n", bad ? "share FAILED" : "share OK");
  return bad != 0;
}
