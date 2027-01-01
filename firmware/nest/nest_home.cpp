#include "nest_update.h"
#include "nest_home.h"
#include "nest_config.h"
#include "nest_led.h"
#include "nest_espnow.h"
#include "nest_log.h"
#include "nest_memory.h"
#include "nest_registry.h"
#include "nest_rows.h"
#include "nest_zone.h"
#include "nest_sd.h"
#include "nest_ca.h"
#include "nest_ignore.h"
#include "nest_setup.h"
#include "nest_tls.h"
#include "nest_upload_state.h"
#include <WiFi.h>
#include <SD.h>
#include <esp_heap_caps.h>
#include <esp_wifi.h>
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

char     lastWigleStr[32]    = "never";
char     lastWdgStr[32]      = "never";
uint8_t  homeStatus          = HOME_IDLE;
volatile bool nestRadioFailed = false;

extern bool sdOk;
static volatile bool        uploadRunning = false;
static const char* volatile uploadService = nullptr;   // while sending
static volatile uint8_t     uploadPercent = 0;
static volatile bool homeUploadRequested = false;

void requestHomeUpload() {
  if (updateRunning()) return;            // both need the radio
  homeUploadRequested = true;
}

bool isHomeUploadRunning() {
  return uploadRunning || homeUploadRequested;
}

void homeUploadStage(char* out, size_t len) {
  const char* service = uploadService;
  if (service) snprintf(out, len, "%s, %u %%", service, uploadPercent);
  else         snprintf(out, len, "Scanning is paused");
}

// ── Is there something to upload, and is home near? ─────────────────────────
#define HOME_NEAR_MS    60000
#define HOME_NEAR_DBM   -80

static volatile uint32_t homeHeardMs  = 0;       // 0 = never
static volatile bool     checkDue     = true;
static volatile bool     filesWaiting = false;   // finished files, the open one counts by its rows
static volatile uint32_t rowsAtUpload = 0;
static volatile bool     allFiltered  = false;   // the finished files hold only finds from home
static int               checkedFor   = 0;       // services

static int configuredServices();
static int servicesWithWork(int configured);
static bool settleUpload(bool sure);

void homeWifiHeard(int8_t rssi, uint32_t ms) {
  if (rssi >= HOME_NEAR_DBM) homeHeardMs = ms ? ms : 1;
}

void homeFilesChanged() { allFiltered = false; checkDue = true; }

bool homeUploadReady() {
  if (!sdOk || !cfg.homeSsid[0] || !configuredServices() || isHomeUploadRunning()) return false;
  if (!homeHeardMs || millis() - homeHeardMs > HOME_NEAR_MS) return false;
  return filesWaiting || nestLogStats().rows != rowsAtUpload;
}

// Reads the folders only after something changed, not over and over.
static void checkFiles() {
  int configured = configuredServices();
  if (!sdOk || (!checkDue && configured == checkedFor)) return;
  checkDue     = false;
  checkedFor   = configured;
  if (!settleUpload(false)) { filesWaiting = false; return; }   // left over from a power cut
  filesWaiting = configured && !allFiltered && servicesWithWork(configured) != 0;
}

void homeUploadTick() {
  checkFiles();
  if (!homeUploadRequested) return;
  runHomeUploads();
  homeUploadRequested = false;
}

static void restoreNestRadio() {
  WiFi.mode(WIFI_STA);
  delay(100);
  nestWifiBegin();
  delay(100);

  esp_err_t err = ESP_FAIL;
  constexpr int kMaxAttempts = 5;
  for (int attempt = 0; attempt < kMaxAttempts; attempt++) {
    if (attempt > 0) {
      esp_now_deinit();
      uint32_t backoffMs = 100U << (attempt - 1);
      Serial.printf("[HOME] esp_now_init retry in %lu ms (attempt %d/%d)\n",
                    (unsigned long)backoffMs, attempt + 1, kMaxAttempts);
      delay(backoffMs);
    }
    err = espNowStart();
    if (err == ESP_OK) break;
    Serial.printf("[HOME] ESP-NOW start failed: %s (attempt %d/%d)\n",
                  esp_err_to_name(err), attempt + 1, kMaxAttempts);
  }

  nestRadioFailed = err != ESP_OK;
  if (err != ESP_OK) {
    Serial.println("[HOME] ESP-NOW restore FAILED — workers need reboot");
  } else {
    delay(50);
    Serial.println("[HOME] ESP-NOW restored");
  }
}

// SD transfers keep the core busy. After 5 s without a pause the watchdog restarts
// the Nest, so every loop over files or their content has to call this.
static void breathe() {
  static uint32_t last = 0;
  if (millis() - last < 50) return;
  vTaskDelay(2);
  last = millis();
}

// Calls fn(folder, name, sent) for every finished log file, SD mutex held.
// fn returns false to stop.
template <class Fn>
static void eachLogFile(Fn fn) {
  File root = SD.open("/logs");
  if (!root) return;
  bool more = true;
  while (more) {
    File entry = root.openNextFile();
    if (!entry) break;
    String folder = "/logs/" + String(entry.name());
    bool isDir = entry.isDirectory();
    entry.close();
    if (!isDir) continue;
    File dir = SD.open(folder.c_str());
    while (more && dir) {
      breathe();
      File f = dir.openNextFile();
      if (!f) break;
      String name = f.name();
      bool usable = !f.isDirectory() && f.size() > 0;
      f.close();
      int sent = usable ? uploadSentTo(name.c_str()) : -1;
      if (sent >= 0) more = fn(folder, name, sent);
    }
    if (dir) dir.close();
  }
  root.close();
}

static int configuredServices() {
  return (cfg.wigleBasicToken[0] ? SENT_WIGLE : 0) | (cfg.wdgwarsApiKey[0] ? SENT_WDG : 0);
}

// Services that miss at least one file.
static int servicesWithWork(int configured) {
  int todo = 0;
  sdTake();
  eachLogFile([&](const String&, const String&, int sent) {
    todo |= configured & ~uploadBlocked(sent);
    return todo != configured;
  });
  sdGive();
  return todo;
}

// ── Never send a file twice ─────────────────────────────────────────────────
// SENDING lists the files of the running upload. ARMED is the same file, renamed
// just before the last bytes go out: from then on the service may have the files,
// whatever happens to the answer, the power or the card. It stays until every file
// carries its new name, and while it is there nothing else is sent.
#define SENDING  "/upload.list"
#define ARMED    "/upload.sent"

static bool mayHaveArrived = false;      // the running upload passed that point

static bool armUpload() {
  sdTake();
  bool ok = !SD.exists(ARMED) && SD.rename(SENDING, ARMED);
  sdGive();
  mayHaveArrived = ok;
  return ok;
}

// The service has clearly not taken the files, they can be sent again.
static void disarmUpload() {
  sdTake();
  SD.remove(SENDING);
  // Only the list of this upload. An older one still protects its own files.
  if (mayHaveArrived && !SD.remove(ARMED)) Serial.println("[HOME] upload.sent stays, files count as unsure");
  sdGive();
}

// Gives all files in ARMED their new names. False = not all of them, ARMED stays.
static bool settleUpload(bool sure) {
  sdTake();
  if (!SD.exists(ARMED)) { sdGive(); return true; }
  File list = SD.open(ARMED);
  bool ok      = (bool)list;
  int  service = ok ? list.readStringUntil('\n').toInt() : 0;
  if (ok && service != SENT_WIGLE && service != SENT_WDG) ok = false;
  const int configured = configuredServices();
  while (ok) {
    breathe();
    String path = list.readStringUntil('\n');
    if (path.length() == 0) { ok = false; break; }       // cut short, the end mark is missing
    if (path == "end") break;
    if (!SD.exists(path.c_str())) continue;              // renamed before the power went, or deleted
    int now = uploadSentTo(path.c_str());
    if (now < 0) continue;
    if (sure) now = (now | service) & ~UNSURE(service);
    else if (!(now & service)) now |= UNSURE(service);
    // A service without a key does not keep a file waiting.
    if (!(now & UNSURE_ALL) && (now & configured) == configured) now = SENT_ALL;
    char next[100];
    uploadName(path.c_str(), now, next, sizeof(next));
    if (path != next && !SD.rename(path.c_str(), next)) {
      Serial.printf("[HOME] rename failed: %s\n", path.c_str());
      ok = false;
    }
  }
  if (list) list.close();
  if (ok) ok = SD.remove(ARMED);
  sdGive();
  return ok;
}

static bool writeAll(NestTlsClient& wc, const uint8_t* data, size_t len, size_t& sentOut) {
  size_t offset = 0;
  uint32_t lastProgress = millis();
  while (offset < len) {
    if (!wc.connected()) return false;
    int w = wc.write(data + offset, len - offset);
    if (w > 0) {
      offset += w;
      sentOut += w;
      lastProgress = millis();
    } else if (w == 0) {
      if (millis() - lastProgress > 30000) return false;
      delay(10);
    } else {
      return false;
    }
  }
  return true;
}

// What streamMultipartPost() returns when there is no HTTP code.
#define UPLOAD_SD_ERROR   -1
#define UPLOAD_NO_MEMORY  -2
#define UPLOAD_NO_SERVER  -3        // name not found or no TCP connection
#define UPLOAD_CUT_OFF    -4        // connection lost while sending
#define UPLOAD_NO_ANSWER  -5        // everything sent, then silence
// Below that it is an error of the TLS library, -0x2700 = certificate not trusted.
#define TLS_BAD_CERT      -0x2700

#define ANSWER_WAIT_MS    240000UL  // the service reads the whole file first

#define SEND_PIECE        4096      // what the TLS client sends in one go

#define TLS_ALLOC_FAILED  -0x7F00   // MBEDTLS_ERR_SSL_ALLOC_FAILED
#define TLS_BLOCK         17000     // the TLS receive buffer needs one piece of this size

static int streamMultipartPost(const char* host, const char* urlPath,
                                const char* authHeader, const char* authValue,
                                const char* caCert, const char* okKey,
                                const String& filePath, const String& fileName,
                                String& answer) {
  answer = "";
  mayHaveArrived = false;
  uploadPercent = 0;
  sdTake();
  File f = SD.open(filePath.c_str());
  if (!f) {
    sdGive();
    Serial.println("[UPLOAD] SD open failed");
    return UPLOAD_SD_ERROR;
  }
  int sz = (int)f.size();
  if (sz <= 0) {
    f.close();
    sdGive();
    Serial.println("[UPLOAD] empty file");
    return UPLOAD_SD_ERROR;
  }
  f.close();
  sdGive();

  const char* boundary = "WASPupload0123456789";
  String pre  = String("--") + boundary + "\r\n"
                "Content-Disposition: form-data; name=\"file\"; filename=\"" + fileName + "\"\r\n"
                "Content-Type: text/csv\r\n\r\n";
  String post = String("\r\n--") + boundary + "--\r\n";
  int total   = (int)pre.length() + sz + (int)post.length();

  Serial.printf("[UPLOAD] %s%s  body=%d B (pre=%d + file=%d + post=%d)\n",
                host, urlPath, total, (int)pre.length(), sz, (int)post.length());
  // Not ESP.getFreeHeap(): it also counts about 35 kB that TLS cannot use.
  const uint32_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  Serial.printf("[UPLOAD] heap before TLS: %u, largest block %u\n",
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT), (unsigned)largest);

  memoryStep("connecting");
  NestTlsClient wc;
  wc.setTimeout(5000);     // ms, for reading a line

  uint32_t tConnect = millis();
  if (!wc.connectTrusted(host, 443, caCert)) {
    char why[80] = "";
    int  err = wc.lastError(why, sizeof(why));
    Serial.printf("[UPLOAD] TLS connect to %s failed: %d %s\n", host, err, why);
    if (err == TLS_ALLOC_FAILED || largest < TLS_BLOCK || wc.ranOutOfMemory()) return UPLOAD_NO_MEMORY;
    return err < UPLOAD_NO_ANSWER ? err : UPLOAD_NO_SERVER;
  }
  Serial.printf("[UPLOAD] TLS connected in %lu ms\n", (unsigned long)(millis() - tConnect));

  memoryStep("sending");
  String hdr;
  hdr.reserve(256);
  hdr  = String("POST ") + urlPath + " HTTP/1.1\r\n";
  hdr += String("Host: ") + host + "\r\n";
  hdr += String(authHeader) + ": " + authValue + "\r\n";
  hdr += String("Content-Type: multipart/form-data; boundary=") + boundary + "\r\n";
  hdr += String("Content-Length: ") + total + "\r\n";
  hdr += "Accept: application/json\r\n";
  hdr += "Connection: close\r\n\r\n";

  size_t hdrBytes = 0, bodyBytes = 0;
  if (!writeAll(wc, (const uint8_t*)hdr.c_str(), hdr.length(), hdrBytes)) {
    Serial.println("[UPLOAD] header write failed"); wc.stop(); return UPLOAD_CUT_OFF;
  }
  if (!writeAll(wc, (const uint8_t*)pre.c_str(), pre.length(), bodyBytes)) {
    Serial.println("[UPLOAD] pre-boundary write failed"); wc.stop(); return UPLOAD_CUT_OFF;
  }

  sdTake();
  File sf = SD.open(filePath.c_str());
  if (!sf) {
    sdGive();
    wc.stop();
    Serial.println("[UPLOAD] re-open failed");
    return UPLOAD_SD_ERROR;
  }
  // Small pieces make the whole upload slow, each one is a packet of its own.
  uint8_t  small[512];
  uint8_t* big  = (uint8_t*)malloc(SEND_PIECE);
  uint8_t* buf  = big ? big : small;
  size_t   room = big ? SEND_PIECE : sizeof(small);
  size_t  n;
  uint32_t bodyStart = millis();
  bool bodyOk = true;
  while ((n = sf.read(buf, room)) > 0) {
    breathe();
    if (!writeAll(wc, buf, n, bodyBytes)) { bodyOk = false; break; }
    uploadPercent = (uint8_t)((uint64_t)bodyBytes * 100 / total);
  }
  sf.close();
  sdGive();
  free(big);
  if (!bodyOk) {
    Serial.printf("[UPLOAD] body write stalled after %u/%d B in %lu ms\n",
                  (unsigned)bodyBytes, total, (unsigned long)(millis() - bodyStart));
    wc.stop(); return UPLOAD_CUT_OFF;
  }
  // Without the last line the service cannot take the file, so up to here a retry is safe.
  if ((int)(bodyBytes + post.length()) != total || !armUpload()) {
    Serial.println("[UPLOAD] SD error before the end, not sent");
    wc.stop(); return UPLOAD_SD_ERROR;
  }
  if (!writeAll(wc, (const uint8_t*)post.c_str(), post.length(), bodyBytes)) {
    Serial.println("[UPLOAD] post-boundary write failed"); wc.stop(); return UPLOAD_NO_ANSWER;
  }

  Serial.printf("[UPLOAD] sent header=%u B body=%u/%d B in %lu ms — waiting for response...\n",
                (unsigned)hdrBytes, (unsigned)bodyBytes, total,
                (unsigned long)(millis() - bodyStart));

  memoryStep("waiting");
  uint32_t respStart    = millis();
  uint32_t respDeadline = respStart + ANSWER_WAIT_MS;
  String   statusLine;
  enum { EXIT_GOT_LINE, EXIT_DISCONNECT, EXIT_TIMEOUT } exitReason = EXIT_TIMEOUT;
  while (millis() < respDeadline) {
    if (wc.available()) { statusLine = wc.readStringUntil('\n'); exitReason = EXIT_GOT_LINE; break; }
    if (!wc.connected()) { exitReason = EXIT_DISCONNECT; break; }
    delay(10);
  }
  statusLine.trim();
  unsigned long respMs = millis() - respStart;

  int code = UPLOAD_NO_ANSWER;
  if (statusLine.startsWith("HTTP/")) {
    int sp = statusLine.indexOf(' ');
    if (sp > 0) code = statusLine.substring(sp + 1, sp + 4).toInt();
  } else {
    const char* why = (exitReason == EXIT_DISCONNECT) ? "server closed connection"
                    : (exitReason == EXIT_TIMEOUT)    ? "timeout, no response"
                    :                                   "got data but not HTTP/";
    Serial.printf("[UPLOAD] no HTTP status line — %s (waited %lu ms, got: '%s')\n",
                  why, respMs, statusLine.c_str());
  }

  // The body matters even after a 200: WiGLE reports a refused file that way.
  uint32_t bodyDeadline = millis() + 10000;
  while (code > 0 && millis() < bodyDeadline && (wc.connected() || wc.available())) {
    if (!wc.available()) { delay(5); continue; }
    String line = wc.readStringUntil('\n');
    line.trim();
    if (line.isEmpty()) break;
  }
  while (code > 0 && millis() < bodyDeadline && answer.length() < 1024 && (wc.connected() || wc.available())) {
    int c = wc.available() ? wc.read() : -1;
    if (c > 0) answer += (char)c;
    else       delay(5);
    if (c == '}' && uploadAnswer(answer.c_str(), okKey) >= 0) break;
  }
  Serial.printf("[UPLOAD] answer: %s\n", answer.c_str());

  wc.stop();
  return code;
}

enum UploadResult { UPLOAD_REFUSED, UPLOAD_TAKEN, UPLOAD_UNSURE };

// Uploads path to one service and leaves the result for the Setup screen.
// before = files it has already taken in this run.
static UploadResult uploadTo(int service, const char* path, const String& fileName, int files, int before) {
  const bool wigle = service == SENT_WIGLE;
  uploadService = wigle ? "WiGLE" : "WDGWars";
  const char* okKey = wigle ? "\"success\"" : "\"ok\"";
  String answer;
  int code = 0;
  for (int attempt = 0; attempt < 2; attempt++) {
    if (attempt) { Serial.println("[UPLOAD] trying again"); delay(2000); }
    code = wigle
      ? streamMultipartPost("api.wigle.net", "/api/v2/file/upload", "Authorization",
                            (String("Basic ") + cfg.wigleBasicToken).c_str(), LETS_ENCRYPT_ROOTS, okKey,
                            path, fileName, answer)
      : streamMultipartPost("wdgwars.pl", "/api/upload-csv", "X-API-Key", cfg.wdgwarsApiKey,
                            GTS_ROOT_R4, okKey, path, fileName, answer);
    if (mayHaveArrived) break;
    if (code != UPLOAD_NO_SERVER && code != UPLOAD_CUT_OFF && code != TLS_BAD_CERT) break;
  }
  int  says  = uploadAnswer(answer.c_str(), okKey);
  bool taken = code == 200 || code == 201 || code == 202;   // WDGWars: 202 = read later
  // WiGLE always says so when it took the file. WDGWars counts unless it says no.
  bool ok = taken && (wigle ? says == 1 : says != 0);
  // A server error can come after the file was stored, so only a clear no counts as no.
  bool refused = says == 0 || (code >= 300 && code < 500);

  char text[sizeof(lastWigleStr)];
  if (ok)                              snprintf(text, sizeof(text), "%d %s OK", before + files, before + files == 1 ? "file" : "files");
  else if (code == UPLOAD_SD_ERROR)    strcpy(text, "SD card error");
  else if (code == UPLOAD_NO_MEMORY)   strcpy(text, "out of memory");
  else if (code == UPLOAD_NO_SERVER)   strcpy(text, "not reachable");
  else if (code == UPLOAD_CUT_OFF)     snprintf(text, sizeof(text), "cut off at %u %%", uploadPercent);
  else if (code == UPLOAD_NO_ANSWER)   strcpy(text, "no answer");
  else if (code == TLS_BAD_CERT)       strcpy(text, "bad certificate");
  else if (code < 0)                   snprintf(text, sizeof(text), "TLS error %x", -code);
  else if (code == 401 || code == 403) strcpy(text, "key refused");
  else if (taken)                      strcpy(text, says == 0 ? "file refused" : "not confirmed");
  else                                 snprintf(text, sizeof(text), "error %d", code);
  taskENTER_CRITICAL(&gLock);
  strcpy(wigle ? lastWigleStr : lastWdgStr, text);
  taskEXIT_CRITICAL(&gLock);
  Serial.printf("[HOME] %s: %s (HTTP %d)\n", uploadService, text, code);
  uploadService = nullptr;
  return ok ? UPLOAD_TAKEN : mayHaveArrived && !refused ? UPLOAD_UNSURE : UPLOAD_REFUSED;
}

static bool isWigleMetaLine(const String& line) {
  return line.startsWith("WigleWifi-");
}

static void skipWigleCsvPreamble(File& src, File& out) {
  String first = src.readStringUntil('\n');
  if (isWigleMetaLine(first)) {
    src.readStringUntil('\n');  // column header row
  } else if (first.length() > 0) {
    out.print(first);
    out.print('\n');
  }
}

// Joins all files the service does not have yet. Returns how many, 0 = failed.
// kept = finds left after taking out the home zone and ignored networks.
// title = name the service shows, from the first file.
// more = files are left for another upload. Smaller ones lose less when the
// connection breaks. A single file is never split.
#define BATCH_BYTES  (3UL * 1024 * 1024)

static int buildMergedCsv(const char* outPath, int service, uint32_t& kept, String& title, bool& more) {
  int  count = 0;
  kept = 0;
  more = false;
  bool ok    = true;
  uint32_t size = 0;
  sdTake();
  SD.remove(outPath);
  File out = SD.open(outPath, FILE_WRITE);
  SD.remove(SENDING);
  File list = SD.open(SENDING, FILE_WRITE);
  if (!out || !list) {
    if (out)  out.close();
    if (list) list.close();
    sdGive();
    return 0;
  }
  auto note = [&list](const String& line) {
    return list.write((const uint8_t*)line.c_str(), line.length()) == line.length();
  };
  ok = note(String(service) + "\n");
  eachLogFile([&](const String& folder, const String& name, int sent) {
    if (uploadBlocked(sent) & service) return true;
    if (kept && size >= BATCH_BYTES) { more = true; return false; }
    if (!ok || !note(folder + "/" + name + "\n")) { ok = false; return false; }
    if (!count) title = name.substring(0, name.indexOf(".csv"));
    File src = SD.open((folder + "/" + name).c_str());
    if (!src) { ok = false; return false; }
    if (count) skipWigleCsvPreamble(src, out);
    // Rows from before a network was ignored or the home zone was set are still
    // in the file.
    static uint8_t buf[512];
    auto drop = [&kept](const RowInfo& r) {
      if (ignoreHas(r.mac) || inHomeZone(r.lat, r.lon)) return true;
      kept++;
      return false;
    };
    auto put  = [&out, &size](const char* line, size_t n) { size += n; return out.write((const uint8_t*)line, n) == n; };
    RowFilter rows;
    size_t n;
    while (ok && (n = src.read(buf, sizeof(buf))) > 0) { breathe(); ok = rows.run(buf, n, drop, put); }
    ok = ok && rows.flush(drop, put);
    src.close();
    count++;
    return ok;
  });
  out.close();
  ok = ok && note("end\n");
  list.close();
  if (!ok) { SD.remove(outPath); SD.remove(SENDING); }
  sdGive();
  if (count > 1) title += "_" + String(count) + "files";
  title += ".csv";
  return ok ? count : 0;
}

static bool connectHome() {
  Serial.printf("[HOME] Connecting to %s ...", cfg.homeSsid);
  esp_now_deinit();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  WiFi.begin(cfg.homeSsid, cfg.homePsk);
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < HOME_CONNECT_TIMEOUT_MS) {
    delay(200); Serial.print(".");
  }
  Serial.println();
  return WiFi.status() == WL_CONNECTED;
}

static void result(int service, const char* text) {
  taskENTER_CRITICAL(&gLock);
  strcpy(service == SENT_WIGLE ? lastWigleStr : lastWdgStr, text);
  taskEXIT_CRITICAL(&gLock);
}

void runHomeUploads() {
  const int configured = configuredServices();
  if (uploadRunning || !sdOk || !cfg.homeSsid[0] || !configured) return;
  nestLogClose();
  rowsAtUpload = nestLogStats().rows;     // from here on the files count
  checkDue     = true;
  if (!settleUpload(false)) {
    Serial.println("[HOME] Cannot mark the files of the last upload, sending nothing");
    result(SENT_WIGLE, "SD card error");
    result(SENT_WDG,   "SD card error");
    homeStatus = HOME_FAILED;
    return;
  }
  const int todo = servicesWithWork(configured);
  if (!todo) {
    Serial.println("[HOME] No files to upload");
    homeStatus = HOME_NOTHING;
    return;
  }

  uploadRunning = true;
  nestLedFlashEvent(evNestUploadAct);
  nestLogSleep(true);
  int  sent   = 0;
  int  empty  = 0;       // services with nothing to send after filtering
  bool unsure = false, some = false, stuck = false;
  memoryStep("joining WiFi");
  bool online = connectHome();
  if (online) {
    Serial.printf("[HOME] Connected  IP: %s\n", WiFi.localIP().toString().c_str());
    static const char* const mergePath = "/merge_tmp.csv";
    for (int service : { SENT_WIGLE, SENT_WDG }) {
      if (!(todo & service)) continue;
      int  done = 0;       // files this service took
      bool more = true;
      while (more) {
        uint32_t kept;
        String   title;
        memoryStep("merging");
        int files = buildMergedCsv(mergePath, service, kept, title, more);
        if (files == 0) {
          Serial.println("[HOME] Merge failed");
          result(service, "SD card error");
          break;
        }
        if (!kept) {
          // The files stay as they are. If the zone gets smaller, their finds still go out.
          Serial.printf("[HOME] %d file(s), all finds are from home or ignored\n", files);
          if (done) { sent |= service; break; }
          empty |= service;
          result(service, "nothing to send");
          break;
        }
        UploadResult r = uploadTo(service, mergePath, title, files, done);
        if (r == UPLOAD_REFUSED) { disarmUpload(); break; }
        // At once, power may go away during the next one.
        if (!settleUpload(r == UPLOAD_TAKEN)) {
          Serial.println("[HOME] not all files marked, nothing more is sent until they are");
          stuck = true;
        }
        if (r == UPLOAD_UNSURE) { unsure = true; break; }
        done += files;
        some  = true;
        if (!more) sent |= service;
        if (stuck) break;
      }
      if (stuck) break;
    }
    sdTake();
    SD.remove(mergePath);
    SD.remove(SENDING);
    sdGive();
  } else {
    Serial.println("[HOME] Connect failed");
  }

  memoryStep("afterwards");
  nestLedOff();
  const int due = todo & ~empty;
  allFiltered = online && sent == due;   // what is left holds only finds from home
  nestLedFlashEvent(sent == due ? evNestUploadOK : evNestUploadFail);
  homeStatus = !online ? HOME_NO_WIFI : !due ? HOME_ONLY_HOME : sent == due ? HOME_OK : unsure ? HOME_UNSURE : some ? HOME_PARTIAL : HOME_FAILED;
  WiFi.disconnect(true); delay(200);
  restoreNestRadio();
  nestLogSleep(false);
  memoryStep(nullptr);
  uploadRunning = false;
}
