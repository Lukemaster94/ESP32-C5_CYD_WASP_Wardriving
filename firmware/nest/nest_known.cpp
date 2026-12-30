#include "nest_known.h"
#include "nest_log.h"
#include "nest_sd.h"
#include <Arduino.h>
#include <SD.h>

#define MAGIC          "WASPknown1"
#define ZERO_STEP      4096
#define ZERO_PIECE     1024
#define LINE_STEP      128        // about one row
#define STEP_MS        10
#define RETRY_MS       30000
#define NEED_MB        20

extern bool sdOk;

enum : uint8_t { CLOSED, ZEROING, READING, READY };
static uint8_t  state   = CLOSED;
static File     file;                 // /known.bin
static uint32_t zeroAt  = 0;
static uint32_t retryAt = 0;

// Only while the file is open, the memory is needed for the upload.
#define RECENT  224
union Work {
  uint8_t zero[ZERO_PIECE];
  struct {
    uint8_t  line[LINE_STEP];
    uint32_t recent[RECENT];          // bits known to be set, most networks come several times in a row
  };
};
static Work* work = nullptr;

// Position in the recordings while reading them
static int      folderNo = 0, fileNo = 0;
static File     csv;
static char     head[18];             // start of the current line, MAC and comma
static int      headLen = 0;
static char     tail[8];              // its last characters
static uint32_t lines   = 0;

static bool usable() { return sdOk && !nestLogStats().sdFailed; }

static bool writeHeader(char stage) {
  char h[16] = MAGIC;
  h[15] = stage;
  bool ok = file.seek(0) && file.write((const uint8_t*)h, sizeof(h)) == sizeof(h);
  file.flush();
  return ok;
}

void knownClose() {
  if (csv) csv.close();
  if (file) file.close();
  free(work);
  work  = nullptr;
  state = CLOSED;
}

static void giveUp() {
  knownClose();
  retryAt = millis() + RETRY_MS;
}

void knownFlush() { if (file && state >= READING) file.flush(); }
bool knownReady() { return state == READY; }

static void startReading() {
  folderNo = fileNo = headLen = 0;
  lines = 0;
  state = READING;
}

// SD mutex held.
static void openLocked() {
  char h[16] = "";
  work = (Work*)calloc(1, sizeof(Work));
  if (!work) { giveUp(); return; }
  file = SD.open(KNOWN_PATH, "r+");
  if (file) {
    file.setBufferSize(512);
    bool good = file.size() == KNOWN_HEADER + KNOWN_BITS / 8 &&
                file.read((uint8_t*)h, sizeof(h)) == sizeof(h) && !memcmp(h, MAGIC, sizeof(MAGIC));
    if (good && h[15] == 'R') { state = READY; return; }
    if (good && h[15] == 'S') { startReading(); return; }     // switched off while reading
    file.close();
  }
  if (nestLogStats().freeMb < NEED_MB) { giveUp(); return; }
  file = SD.open(KNOWN_PATH, FILE_WRITE);
  if (!file) { giveUp(); return; }
  zeroAt = 0;
  state  = ZEROING;
  Serial.println("[KNOWN] creating the list of known networks");
}

static bool isRecent(uint32_t bit) { return work->recent[bit % RECENT] == (bit | 1UL << 31); }

static bool testAndSet(const uint8_t mac[6]) {
  uint32_t bit = knownHash(mac), pos = KNOWN_HEADER + bit / 8;
  if (isRecent(bit)) return false;
  uint8_t  v = 0, mask = 1 << (bit & 7);
  if (!file.seek(pos) || file.read(&v, 1) != 1) { giveUp(); return false; }
  if (v & mask) { work->recent[bit % RECENT] = bit | 1UL << 31; return false; }
  v |= mask;
  if (!file.seek(pos) || file.write(&v, 1) != 1) { giveUp(); return false; }
  work->recent[bit % RECENT] = bit | 1UL << 31;
  return true;
}

bool knownAdd(const uint8_t mac[6]) {
  if (state < READING || !usable() || isRecent(knownHash(mac))) return false;
  sdTake();
  bool counts = state == READY, fresh = testAndSet(mac);
  sdGive();
  return counts && fresh;
}

// Opens the next recording. Entries are counted, so no folder stays open meanwhile.
// Names only: opening every file on the way takes too long in a full folder.
static bool nextCsv() {
  File logs = SD.open("/logs");
  bool isDir = false;
  for (int i = 0; logs; i++) {
    String folder = logs.getNextFileName(&isDir);
    if (folder.isEmpty()) return false;
    if (i < folderNo) continue;
    File dir;
    if (isDir) dir = SD.open(folder.c_str());
    for (int n = 0; dir; n++) {
      String path = dir.getNextFileName(&isDir);
      if (path.isEmpty()) break;
      if (n < fileNo) continue;
      fileNo = n + 1;
      const char* dot = strstr(path.c_str(), ".csv");
      if (isDir || !dot || !strcmp(dot, ".csv.part")) continue;
      csv = SD.open(path.c_str());
      if (!csv) continue;
      headLen = 0;
      tail[0] = '\0';
      return true;
    }
    folderNo = i + 1;
    fileNo   = 0;
  }
  return false;
}

// Bluetooth rows have [BLE] as their third column, and names may hold anything,
// so the end of the line decides: ...,BLE or, in old recordings, ...,BLE,,
static void takeLine() {
  uint8_t m[6];
  if (headLen < (int)sizeof(head) || strstr(tail, ",BLE")) return;
  if (sscanf(head, "%2hhx:%2hhx:%2hhx:%2hhx:%2hhx:%2hhx", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) != 6) return;
  testAndSet(m);
  lines++;
}

static void readStep() {
  if (!csv && !nextCsv()) {
    if (!writeHeader('R')) { giveUp(); return; }
    state = READY;
    Serial.printf("[KNOWN] ready, %lu rows read\n", (unsigned long)lines);
    return;
  }
  int n = csv.read(work->line, LINE_STEP);
  for (int i = 0; i < n && state == READING; i++) {
    char c = (char)work->line[i];
    if (c == '\n') { takeLine(); headLen = 0; tail[0] = '\0'; continue; }
    if (c == '\r') continue;
    if (headLen < (int)sizeof(head)) { head[headLen++] = c; continue; }
    size_t t = strlen(tail);
    if (t == sizeof(tail) - 1) memmove(tail, tail + 1, t--);
    tail[t] = c; tail[t + 1] = '\0';
  }
  if (n < LINE_STEP && csv) csv.close();
}

bool knownTick() {
  if (!usable() || state == READY) return false;
  if (state == CLOSED && (int32_t)(millis() - retryAt) < 0) return false;
  sdTake();
  if (state == CLOSED) {
    openLocked();
  } else if (state == READING) {
    uint32_t start = millis();
    do readStep(); while (state == READING && millis() - start < STEP_MS);
  } else {
    bool ok = true;
    for (int i = 0; ok && i < ZERO_STEP / ZERO_PIECE && zeroAt < KNOWN_HEADER + KNOWN_BITS / 8; i++) {
      uint32_t n = min((uint32_t)ZERO_PIECE, (uint32_t)(KNOWN_HEADER + KNOWN_BITS / 8 - zeroAt));
      ok = file.write(work->zero, n) == n;
      zeroAt += n;
    }
    if (!ok) giveUp();
    else if (zeroAt >= KNOWN_HEADER + KNOWN_BITS / 8) {
      file.close();
      file = SD.open(KNOWN_PATH, "r+");
      if (file) file.setBufferSize(512);
      if (!file || !writeHeader('S')) giveUp();
      else startReading();
    }
  }
  sdGive();
  return state == ZEROING || state == READING;
}
