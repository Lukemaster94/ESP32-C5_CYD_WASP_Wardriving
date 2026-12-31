#pragma once

#include <stdint.h>
#include <string.h>

// Compares the antennas: for half a minute all scanners listen to the same
// channels at the same place, so they should hear the same networks equally loud.
// One that is clearly quieter than the others has a bad cable, plug or antenna.
// No Arduino dependencies.

#define ANTENNA_NETS_2G   24
#define ANTENNA_NETS_5G   16
#define ANTENNA_NETS      (ANTENNA_NETS_2G + ANTENNA_NETS_5G)
#define ANTENNA_SCANNERS  24
#define ANTENNA_MISSED    -95    // dBm, counts for a network this scanner did not hear
#define ANTENNA_MIN_NETS  3      // fewer say nothing
#define ANTENNA_WEAK_DB   -6

struct AntennaBand {
  bool valid;      // enough networks to compare
  int  db;         // compared with the middle of all scanners, 0 = like the others
};
struct AntennaResult { AntennaBand g2, g5; };

struct AntennaTable {
  struct Cell { int16_t sum; uint8_t n; };
  uint8_t net[ANTENNA_NETS][6];
  uint8_t scanner[ANTENNA_SCANNERS][6];
  Cell    cell[ANTENNA_NETS][ANTENNA_SCANNERS];
  int     nets2 = 0, nets5 = 0, scanners = 0;

  AntennaTable() { memset(cell, 0, sizeof(cell)); }

  int scannerIndex(const uint8_t mac[6]) const {
    for (int i = 0; i < scanners; i++) if (!memcmp(scanner[i], mac, 6)) return i;
    return -1;
  }

  // Call for every scanner that takes part, also when it hears nothing at all.
  int join(const uint8_t mac[6]) {
    int i = scannerIndex(mac);
    if (i >= 0 || scanners >= ANTENNA_SCANNERS) return i;
    memcpy(scanner[scanners], mac, 6);
    return scanners++;
  }

  void heard(const uint8_t from[6], const uint8_t mac[6], bool is5g, int8_t rssi) {
    int s = join(from);
    if (s < 0) return;
    int  first = is5g ? ANTENNA_NETS_2G : 0;
    int& count = is5g ? nets5 : nets2;
    int  k = 0;
    while (k < count && memcmp(net[first + k], mac, 6)) k++;
    if (k == count) {
      if (count >= (is5g ? ANTENNA_NETS_5G : ANTENNA_NETS_2G)) return;
      memcpy(net[first + count++], mac, 6);
    }
    Cell& c = cell[first + k][s];
    if (c.n == 255) return;
    c.sum += rssi;
    c.n++;
  }

  int level(int k, int s) const { return cell[k][s].n ? cell[k][s].sum / cell[k][s].n : ANTENNA_MISSED; }

  AntennaBand band(int s, bool is5g) const {
    int first = is5g ? ANTENNA_NETS_2G : 0, count = is5g ? nets5 : nets2;
    int sum = 0, used = 0;
    for (int k = first; k < first + count; k++) {
      int sorted[ANTENNA_SCANNERS], heardBy = 0;
      for (int i = 0; i < scanners; i++) {
        heardBy += cell[k][i].n > 0;
        int v = level(k, i), j = i;
        for (; j > 0 && sorted[j - 1] > v; j--) sorted[j] = sorted[j - 1];
        sorted[j] = v;
      }
      if (heardBy < 2 || heardBy * 2 < scanners) continue;   // too far away for a comparison
      sum += level(k, s) - (sorted[(scanners - 1) / 2] + sorted[scanners / 2]) / 2;
      used++;
    }
    AntennaBand b = { used >= ANTENNA_MIN_NETS, 0 };
    if (b.valid) b.db = (sum + (sum < 0 ? -used / 2 : used / 2)) / used;
    return b;
  }

  AntennaResult result(int s) const { return { band(s, false), band(s, true) }; }
};
