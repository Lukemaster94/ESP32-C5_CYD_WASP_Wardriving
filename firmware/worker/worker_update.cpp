#include "worker_update.h"
#include "worker_espnow.h"
#include "../common/wasp_update.h"
#include <Arduino.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <Update.h>
#include <WiFi.h>
#include <esp_app_desc.h>
#include <esp_ota_ops.h>
#include <mbedtls/sha256.h>

#define INFO_EVERY_MS   5000
#define ANSWER_MS       60       // how long to listen after reporting
#define JOIN_MS         15000
#define STALL_MS        8000
#define TRIAL_MS        300000   // a new build has to reach the Nest within this time

static uint8_t      myMac[6];
static uint8_t      key[UPDATE_KEY_LEN];
static bool         hasKey    = false;
static bool         canUpdate = false;     // flashed with room for two builds
static bool         trial     = false;     // first start of a new build
static uint32_t     nonce     = 0;
static uint8_t      lastError = UPDATE_OK;
static uint32_t     lastInfoMs = 0;

static portMUX_TYPE  mux = portMUX_INITIALIZER_UNLOCKED;
static uint8_t       inbox[sizeof(update_pkt_t)];
static volatile int  inboxLen = 0;

#ifdef CONFIG_APP_ROLLBACK_ENABLE
// Arduino would approve a new build before it has done anything.
extern "C" bool verifyRollbackLater() { return true; }
#endif

void updateBegin(bool drone) {
  WiFi.macAddress(myMac);
  nonce = esp_random();
  Preferences prefs;
  if (prefs.begin(UPDATE_NVS, true)) {
    hasKey    = prefs.getBytes("key", key, sizeof(key)) == sizeof(key);
    lastError = prefs.getUChar("error", UPDATE_OK);
    prefs.end();
  }
  const esp_partition_t* run = esp_ota_get_running_partition();
  const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
  canUpdate = drone && next && next != run;
  esp_ota_img_states_t state;
  trial = esp_ota_get_state_partition(run, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY;
  if (trial && !drone) { esp_ota_mark_app_valid_cancel_rollback(); trial = false; }
  Serial.printf("[UPDATE] build %02x%02x%02x%02x%s%s\n", esp_app_get_description()->app_elf_sha256[0],
                esp_app_get_description()->app_elf_sha256[1], esp_app_get_description()->app_elf_sha256[2],
                esp_app_get_description()->app_elf_sha256[3], trial ? ", on trial" : "",
                canUpdate ? "" : ", no room for updates by radio");
}

void updateOnPacket(const uint8_t* data, int len) {
  if ((data[0] == WASP_PKT_KEY ? len != (int)sizeof(key_pkt_t) : len != (int)sizeof(update_pkt_t)) || !waspVerify(data, len)) return;
  if (memcmp(data + 1, myMac, 6) != 0) return;
  taskENTER_CRITICAL(&mux);
  memcpy(inbox, data, len);
  inboxLen = len;
  taskEXIT_CRITICAL(&mux);
}

static void rememberError(uint8_t e) {
  lastError = e;
  Preferences prefs;
  if (!prefs.begin(UPDATE_NVS, false)) return;
  prefs.putUChar("error", e);
  prefs.end();
}

static uint8_t loadAndInstall(const update_pkt_t& u) {
  char password[17];
  updatePassword(key, password);
  WiFi.persistent(false);
  WiFi.setAutoReconnect(false);      // it would disturb the scans afterwards
  WiFi.begin(UPDATE_SSID, password, ESPNOW_CHANNEL);
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < JOIN_MS) delay(50);
  if (WiFi.status() != WL_CONNECTED) return UPDATE_NO_WIFI;

  HTTPClient http;
  http.setConnectTimeout(5000);
  http.setTimeout(5000);
  if (!http.begin("http://" + WiFi.gatewayIP().toString() + UPDATE_PATH)) return UPDATE_NO_FILE;
  if (http.GET() != HTTP_CODE_OK || http.getSize() != (int)u.size) { http.end(); return UPDATE_NO_FILE; }
  if (!Update.begin(u.size)) { http.end(); return UPDATE_FLASH; }

  static uint8_t buf[2048];
  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts(&sha, 0);
  auto* in = http.getStreamPtr();
  uint32_t left = u.size, lastMs = millis();
  uint8_t  error = UPDATE_OK;
  while (left && error == UPDATE_OK) {
    int n = in->available();
    if (n <= 0) {
      if (millis() - lastMs > STALL_MS || !in->connected()) error = UPDATE_NO_FILE;
      delay(1);
      continue;
    }
    n = in->read(buf, min((uint32_t)sizeof(buf), min(left, (uint32_t)n)));
    if (n <= 0) continue;
    lastMs = millis();
    mbedtls_sha256_update(&sha, buf, n);
    if (Update.write(buf, n) != (size_t)n) error = UPDATE_FLASH;
    left -= n;
  }
  uint8_t sum[32];
  mbedtls_sha256_finish(&sha, sum);
  mbedtls_sha256_free(&sha);
  http.end();
  if (error == UPDATE_OK && memcmp(sum, u.sha, 32) != 0) error = UPDATE_BROKEN;
  if (error != UPDATE_OK) { Update.abort(); return error; }
  return Update.end() ? UPDATE_OK : UPDATE_FLASH;     // the next start uses the new build
}

static void install(const update_pkt_t& u) {
  Serial.printf("[UPDATE] loading %lu bytes\n", (unsigned long)u.size);
  // Stays set when the new build never gets far enough to clear it.
  rememberError(UPDATE_ROLLED_BACK);
  uint8_t error = loadAndInstall(u);
  if (error == UPDATE_OK) {
    Serial.println("[UPDATE] done, restarting");
    delay(200);
    ESP.restart();
  }
  Serial.printf("[UPDATE] failed: %u\n", error);
  rememberError(error);
  WiFi.disconnect();
  delay(100);
}

static void sendInfo() {
  info_pkt_t p = {};
  p.type  = WASP_PKT_INFO;
  memcpy(p.workerMac, myMac, 6);
  p.nonce = nonce;
  memcpy(p.build, esp_app_get_description()->app_elf_sha256, UPDATE_BUILD_LEN);
  p.flags = (hasKey ? INFO_HAS_KEY : 0) | (canUpdate ? INFO_CAN_UPDATE : 0);
  p.error = lastError;
  if (hasKey) updateKeyCheck(key, myMac, nonce, p.keyCheck);
  waspSeal(&p, sizeof(p));
  inboxLen = 0;
  if (!sendToNest(&p, sizeof(p))) return;
  if (trial) {                       // scanning and radio work
    trial = false;
    esp_ota_mark_app_valid_cancel_rollback();
    rememberError(UPDATE_OK);
    Serial.println("[UPDATE] new build works, keeping it");
  }
  for (uint32_t t0 = millis(); !inboxLen && millis() - t0 < ANSWER_MS;) delay(1);
}

void updateTrialTick() {
  if (trial && millis() > TRIAL_MS) {
    Serial.println("[UPDATE] no contact with the new build, going back");
    esp_ota_mark_app_invalid_rollback_and_reboot();
    trial = false;                   // there was nothing to go back to
  }
}

void updateTick() {
  if (lastInfoMs && millis() - lastInfoMs < INFO_EVERY_MS) return;
  lastInfoMs = millis();
  sendInfo();

  uint8_t got[sizeof(inbox)];
  taskENTER_CRITICAL(&mux);
  int len = inboxLen;
  memcpy(got, inbox, sizeof(got));
  inboxLen = 0;
  taskEXIT_CRITICAL(&mux);
  if (!len) return;

  if (got[0] == WASP_PKT_KEY) {
    key_pkt_t k;
    memcpy(&k, got, sizeof(k));
    if (hasKey || k.nonce != nonce) return;       // the first Nest stays the only one
    Preferences prefs;
    if (!prefs.begin(UPDATE_NVS, false)) return;
    hasKey = prefs.putBytes("key", k.key, sizeof(k.key)) == sizeof(k.key);
    prefs.end();
    if (hasKey) { memcpy(key, k.key, sizeof(key)); Serial.println("[UPDATE] paired with this Nest"); }
    return;
  }
  update_pkt_t u;
  memcpy(&u, got, sizeof(u));
  uint8_t want[16], diff = 0;
  if (!hasKey || !canUpdate || trial || u.nonce != nonce) return;
  updateSign(key, u, want);
  for (int i = 0; i < 16; i++) diff |= want[i] ^ u.sign[i];
  if (diff) { Serial.println("[UPDATE] refused, not from our Nest"); return; }
  install(u);
}
