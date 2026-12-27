#include "nest_home.h"
#include "nest_config.h"
#include "nest_led.h"
#include "nest_espnow.h"
#include "nest_log.h"
#include "nest_registry.h"
#include "nest_rows.h"
#include "nest_zone.h"
#include "nest_sd.h"
#include "nest_ca.h"
#include "nest_ignore.h"
#include "nest_setup.h"
#include "nest_upload_state.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <SD.h>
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
  filesWaiting = configured && !allFiltered && servicesWithWork(configured) != 0;
}

static void homeUploadTask(void*) {
  for (;;) {
    checkFiles();
    if (homeUploadRequested) {
      runHomeUploads();
      homeUploadRequested = false;
    }
    vTaskDelay(1);
  }
}

void startHomeUploadTask() {
  // Stack matches uploadTask — TLS handshakes in streamMultipartPost need headroom.
  xTaskCreatePinnedToCore(homeUploadTask, "homeUp", 12288, NULL, 5, NULL, 0);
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
    todo |= configured & ~sent;
    return todo != configured;
  });
  sdGive();
  return todo;
}

static bool writeAll(WiFiClientSecure& wc, const uint8_t* data, size_t len, size_t& sentOut) {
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

#define ANSWER_WAIT_MS    120000UL  // the service reads the whole file first

// Public root certificates that come with the ESP32 core.
extern const uint8_t caBundleStart[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t caBundleEnd[]   asm("_binary_x509_crt_bundle_end");

#define TLS_ALLOC_FAILED  -0x7F00   // MBEDTLS_ERR_SSL_ALLOC_FAILED
#define TLS_BLOCK         17000     // the TLS receive buffer needs one piece of this size

static int streamMultipartPost(const char* host, const char* urlPath,
                                const char* authHeader, const char* authValue,
                                const char* caCert, const char* okKey,
                                const String& filePath, const String& fileName,
                                String& answer) {
  answer = "";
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
  const uint32_t largest = ESP.getMaxAllocHeap();
  Serial.printf("[UPLOAD] heap before TLS: %u, largest block %u\n",
                (unsigned)ESP.getFreeHeap(), (unsigned)largest);

  WiFiClientSecure wc;
  if (caCert) wc.setCACert(caCert);
  else        wc.setCACertBundle(caBundleStart, caBundleEnd - caBundleStart);
  wc.setTimeout(5000);     // ms, for reading a line

  uint32_t tConnect = millis();
  if (!wc.connect(host, 443)) {
    char why[80] = "";
    int  err = wc.lastError(why, sizeof(why));
    Serial.printf("[UPLOAD] TLS connect to %s failed: %d %s, heap %u, lowest %u\n", host, err, why,
                  (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMinFreeHeap());
    if (err == TLS_ALLOC_FAILED || largest < TLS_BLOCK) return UPLOAD_NO_MEMORY;
    return err < UPLOAD_NO_ANSWER ? err : UPLOAD_NO_SERVER;
  }
  Serial.printf("[UPLOAD] TLS connected in %lu ms\n", (unsigned long)(millis() - tConnect));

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
  uint8_t buf[512];
  size_t  n;
  uint32_t bodyStart = millis();
  bool bodyOk = true;
  while ((n = sf.read(buf, sizeof(buf))) > 0) {
    if (!writeAll(wc, buf, n, bodyBytes)) { bodyOk = false; break; }
    uploadPercent = (uint8_t)((uint64_t)bodyBytes * 100 / total);
  }
  sf.close();
  sdGive();
  if (!bodyOk) {
    Serial.printf("[UPLOAD] body write stalled after %u/%d B in %lu ms\n",
                  (unsigned)bodyBytes, total, (unsigned long)(millis() - bodyStart));
    wc.stop(); return UPLOAD_CUT_OFF;
  }
  if (!writeAll(wc, (const uint8_t*)post.c_str(), post.length(), bodyBytes)) {
    Serial.println("[UPLOAD] post-boundary write failed"); wc.stop(); return UPLOAD_CUT_OFF;
  }

  Serial.printf("[UPLOAD] sent header=%u B body=%u/%d B in %lu ms — waiting for response...\n",
                (unsigned)hdrBytes, (unsigned)bodyBytes, total,
                (unsigned long)(millis() - bodyStart));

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

// Uploads path to one service and leaves the result for the Setup screen.
static bool uploadTo(int service, const char* path, int files) {
  const bool wigle = service == SENT_WIGLE;
  uploadService = wigle ? "WiGLE" : "WDGWars";
  const char* okKey = wigle ? "\"success\"" : "\"ok\"";
  String answer;
  int code = 0;
  for (int attempt = 0; attempt < 2; attempt++) {
    if (attempt) { Serial.println("[UPLOAD] trying again"); delay(2000); }
    code = wigle
      ? streamMultipartPost("api.wigle.net", "/api/v2/file/upload", "Authorization",
                            (String("Basic ") + cfg.wigleBasicToken).c_str(), nullptr, okKey,
                            path, "WASP_merged.csv", answer)
      : streamMultipartPost("wdgwars.pl", "/api/upload-csv", "X-API-Key", cfg.wdgwarsApiKey,
                            GTS_ROOT_R4, okKey, path, "WASP_merged.csv", answer);
    if (code != UPLOAD_NO_SERVER && code != UPLOAD_CUT_OFF) break;
  }
  int  says  = uploadAnswer(answer.c_str(), okKey);
  bool taken = code == 200 || code == 201 || code == 202;   // WDGWars: 202 = read later
  // WiGLE always says so when it took the file. WDGWars counts unless it says no.
  bool ok = taken && (wigle ? says == 1 : says != 0);

  char text[sizeof(lastWigleStr)];
  if (ok)                              snprintf(text, sizeof(text), "%d %s OK", files, files == 1 ? "file" : "files");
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
  return ok;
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
static int buildMergedCsv(const char* outPath, int service, uint32_t& kept) {
  int  count = 0;
  kept = 0;
  bool ok    = true;
  sdTake();
  SD.remove(outPath);
  File out = SD.open(outPath, FILE_WRITE);
  if (!out) { sdGive(); return 0; }
  eachLogFile([&](const String& folder, const String& name, int sent) {
    if (sent & service) return true;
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
    auto put  = [&out](const char* line, size_t n) { return out.write((const uint8_t*)line, n) == n; };
    RowFilter rows;
    size_t n;
    while (ok && (n = src.read(buf, sizeof(buf))) > 0) ok = rows.run(buf, n, drop, put);
    ok = ok && rows.flush(drop, put);
    src.close();
    count++;
    return ok;
  });
  out.close();
  if (!ok) SD.remove(outPath);
  sdGive();
  return ok ? count : 0;
}

// sent = services that took all their files just now. One without a key does not
// keep a file waiting.
static void markSent(int sent, int configured) {
  sdTake();
  eachLogFile([&](const String& folder, const String& name, int before) {
    int now = before | sent;
    if ((now & configured) == configured) now = SENT_ALL;
    if (now == before) return true;
    char next[80];
    uploadName(name.c_str(), now, next, sizeof(next));
    if (!SD.rename((folder + "/" + name).c_str(), (folder + "/" + next).c_str()))
      Serial.printf("[HOME] rename failed: %s\n", name.c_str());
    return true;
  });
  sdGive();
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

void runHomeUploads() {
  const int configured = configuredServices();
  if (uploadRunning || !sdOk || !cfg.homeSsid[0] || !configured) return;
  nestLogClose();
  rowsAtUpload = nestLogStats().rows;     // from here on the files count
  checkDue     = true;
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
  bool online = connectHome();
  if (online) {
    Serial.printf("[HOME] Connected  IP: %s\n", WiFi.localIP().toString().c_str());
    static const char* const mergePath = "/merge_tmp.csv";
    for (int service : { SENT_WIGLE, SENT_WDG }) {
      if (!(todo & service)) continue;
      uint32_t kept;
      int files = buildMergedCsv(mergePath, service, kept);
      if (files == 0) {
        Serial.println("[HOME] Merge failed");
        taskENTER_CRITICAL(&gLock);
        strcpy(service == SENT_WIGLE ? lastWigleStr : lastWdgStr, "SD card error");
        taskEXIT_CRITICAL(&gLock);
      } else if (!kept) {
        // The files stay as they are. If the zone gets smaller, their finds still go out.
        Serial.printf("[HOME] %d file(s), all finds are from home or ignored\n", files);
        empty |= service;
        taskENTER_CRITICAL(&gLock);
        strcpy(service == SENT_WIGLE ? lastWigleStr : lastWdgStr, "nothing to send");
        taskEXIT_CRITICAL(&gLock);
      } else if (uploadTo(service, mergePath, files)) {
        sent |= service;
        markSent(service, configured);   // at once, power may go away during the next one
      }
    }
    sdTake();
    SD.remove(mergePath);
    sdGive();
  } else {
    Serial.println("[HOME] Connect failed");
  }

  nestLedOff();
  const int due = todo & ~empty;
  allFiltered = due == 0;
  nestLedFlashEvent(sent == due ? evNestUploadOK : evNestUploadFail);
  homeStatus = !online ? HOME_NO_WIFI : !due ? HOME_ONLY_HOME : sent == due ? HOME_OK : sent ? HOME_PARTIAL : HOME_FAILED;
  WiFi.disconnect(true); delay(200);
  restoreNestRadio();
  nestLogSleep(false);
  uploadRunning = false;
}
