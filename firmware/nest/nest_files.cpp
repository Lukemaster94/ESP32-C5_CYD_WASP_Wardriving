#include "nest_files.h"
#include "nest_gps_track.h"
#include "nest_home.h"
#include "nest_sd.h"
#include "nest_upload_state.h"
#include "../common/wasp_mac.h"
#include <Arduino.h>
#include <SD.h>
#include <WiFi.h>
#include <time.h>
#include <new>

#define MAX_FOLDERS      8
#define MAX_FILES       40    // the newest ones, older files stay on the card
#define SD_WAIT_MS    1500    // an upload can hold the card for much longer

extern bool sdOk;

static FolderEntry folders[MAX_FOLDERS];
static int         folderNum = 0;
static FileEntry*  files = nullptr;      // only while a file screen is open
static int         fileNum = 0;
static char        filesMac12[13] = "";
static FilesState  state = FILES_READY;

FilesState         filesState()    { return state; }
int                folderCount()   { return folderNum; }
const FolderEntry& folderAt(int i) { return folders[i]; }
int                fileCount()     { return fileNum; }
const FileEntry&   fileAt(int i)   { return files[i]; }

static bool sdTryTake() {
  bool ok = xSemaphoreTake(sdMutex, pdMS_TO_TICKS(SD_WAIT_MS)) == pdTRUE;
  state = ok ? FILES_READY : FILES_BUSY;
  return ok;
}

void loadFolders() {
  folderNum = 0;
  if (!sdOk || !sdTryTake()) return;
  uint8_t mac[6];
  char    nestMac12[13];
  WiFi.macAddress(mac);
  formatMac12(mac, nestMac12, sizeof(nestMac12));

  File root = SD.open("/logs");
  while (root && folderNum < MAX_FOLDERS) {
    File dir = root.openNextFile();
    if (!dir) break;
    if (!dir.isDirectory() || strlen(dir.name()) != 12) { dir.close(); continue; }
    FolderEntry e = {};
    strcpy(e.mac12, dir.name());
    e.isNest = strcmp(e.mac12, nestMac12) == 0;
    while (true) {
      File f = dir.openNextFile();
      if (!f) break;
      if (!f.isDirectory()) { e.files++; e.bytes += f.size(); }
      f.close();
    }
    dir.close();
    if (e.files > 0) folders[folderNum++] = e;
  }
  if (root) root.close();
  sdGive();
}

static bool endsWith(const char* s, const char* end) {
  size_t a = strlen(s), b = strlen(end);
  return a >= b && strcmp(s + a - b, end) == 0;
}

static FileState stateOf(const char* name) {
  if (endsWith(name, ".part")) return FILE_OPEN;
  int sent = uploadSentTo(name);
  if (sent > 0 && (sent & UNSURE_ALL)) return FILE_UNSURE;
  switch (sent) {
    case 0:          return FILE_NEW;
    case SENT_WIGLE: return FILE_WIGLE_ONLY;
    case SENT_WDG:   return FILE_WDG_ONLY;
    case SENT_ALL:   return FILE_UPLOADED;
    default:         return FILE_OTHER;
  }
}

void freeFiles() {
  delete[] files;
  files   = nullptr;
  fileNum = 0;
}

// Newest first. The date follows the prefix, which was WASP_ in older versions.
static const char* dateOf(const char* name) {
  if (strncmp(name, "WASP_", 5) == 0)   return name + 5;
  if (strncmp(name, "HORNET_", 7) == 0) return name + 7;
  return name;
}

void loadFiles(const char* mac12) {
  fileNum = 0;
  strncpy(filesMac12, mac12, sizeof(filesMac12) - 1);
  if (!files) files = new (std::nothrow) FileEntry[MAX_FILES];
  if (!files) { state = FILES_BUSY; return; }
  if (!sdOk || !sdTryTake()) return;
  File dir = SD.open((String("/logs/") + filesMac12).c_str());
  while (dir) {
    File f = dir.openNextFile();
    if (!f) break;
    FileEntry e = {};
    bool usable = !f.isDirectory() && strlen(f.name()) < sizeof(e.name);
    if (usable) {
      strcpy(e.name, f.name());
      e.bytes = f.size();
      e.state = stateOf(e.name);
      e.sent  = max(0, uploadSentTo(e.name));
    }
    f.close();
    if (!usable) continue;
    int pos = fileNum;
    while (pos > 0 && strcmp(dateOf(files[pos - 1].name), dateOf(e.name)) < 0) pos--;
    if (pos >= MAX_FILES) continue;
    int last = min(fileNum, MAX_FILES - 1);
    for (int i = last; i > pos; i--) files[i] = files[i - 1];
    files[pos] = e;
    fileNum = last + 1;
  }
  if (dir) dir.close();
  sdGive();
}

// Summer time runs from the last Sunday in March to the last Sunday in October,
// 01:00 UTC.
uint32_t localTime(uint32_t utc) {
  time_t t = utc;
  struct tm tm;
  gmtime_r(&t, &tm);
  int y = tm.tm_year + 1900;
  auto lastSunday = [y](int month) {
    uint32_t day31 = gpsUnixTime(y, month, 31, 1, 0, 0);
    return day31 - (day31 / 86400 + 4) % 7 * 86400;   // 1 Jan 1970 was a Thursday
  };
  bool summer = utc >= lastSunday(3) && utc < lastSunday(10);
  return utc + (summer ? 7200 : 3600);
}

void fileTitle(const FileEntry& f, char* out, size_t len) {
  int y, mo, d, h, mi, s;
  if (sscanf(dateOf(f.name), "%4d%2d%2d_%2d%2d%2d", &y, &mo, &d, &h, &mi, &s) != 6) {
    snprintf(out, len, "%s", f.name);
    return;
  }
  time_t t = localTime(gpsUnixTime(y, mo, d, h, mi, s));    // file names are UTC
  struct tm tm;
  gmtime_r(&t, &tm);
  strftime(out, len, "%Y-%m-%d %H:%M", &tm);
}

bool deleteFile(int i) {
  if (i < 0 || i >= fileNum || files[i].state == FILE_OPEN) return false;
  if (!sdOk || !sdTryTake()) return false;
  String path = String("/logs/") + filesMac12 + "/" + files[i].name;
  bool ok = SD.remove(path.c_str());
  sdGive();
  Serial.printf("[UI] delete %s: %s\n", path.c_str(), ok ? "OK" : "FAILED");
  if (!ok) return false;
  homeFilesChanged();
  for (int k = i; k < fileNum - 1; k++) files[k] = files[k + 1];
  fileNum--;
  return true;
}

bool releaseFile(int i) {
  if (i < 0 || i >= fileNum || files[i].state != FILE_UNSURE) return false;
  if (!sdOk || isHomeUploadRunning() || !sdTryTake()) return false;
  char   next[sizeof(files[i].name)];
  uploadName(files[i].name, files[i].sent & SENT_ALL, next, sizeof(next));
  String dir = String("/logs/") + filesMac12 + "/";
  bool   ok  = SD.rename((dir + files[i].name).c_str(), (dir + next).c_str());
  sdGive();
  Serial.printf("[UI] send again %s: %s\n", next, ok ? "OK" : "FAILED");
  if (!ok) return false;
  strcpy(files[i].name, next);
  files[i].state = stateOf(next);
  files[i].sent  = files[i].sent & SENT_ALL;
  homeFilesChanged();
  return true;
}
