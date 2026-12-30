/*
 * W.A.S.P. — Nest Firmware — Stage 15
 * Board: CYD ESP32-2432S028R (default) or JC2432W328C — see nest_board.h
 *
 * ── TFT_eSPI setup (required before first flash) ─────────────────────────────
 * Install "TFT_eSPI" by Bodmer via Library Manager, then replace
 * Arduino/libraries/TFT_eSPI/User_Setup.h with the file for your board:
 *
 *   ESP32-2432S028R, one USB port    ci/tft_eSPI_2432S028R_ILI9341.h
 *   ESP32-2432S028R, two USB ports   ci/tft_eSPI_2432S028R_ST7789.h
 *   JC2432W328C                      ci/tft_eSPI_User_Setup.h
 *
 * ── CYD wiring ───────────────────────────────────────────────────────────────
 *   Display backlight : GPIO21  (PWM via LEDC)
 *   Display SPI       : pins and SPI host come from User_Setup.h above
 *   SD card SPI       : VSPI — CS=5  SCK=18  MISO=19  MOSI=23
 *   Touch             : pins in nest_board.h
 *   GPS (2432S028R)   : module TX -> IO22 or IO27 on CN1, 3.3 V, GND
 *
 * ── wasp.cfg keys ────────────────────────────────────────────────────────────
 *   homeSsid / homePsk         Home WiFi credentials
 *   apSsid / apPsk             Nest AP credentials (no apSsid = no AP, drones need none)
 *   dimAfterMin                Display dims after this many minutes, 0 = never
 *   wigleBasicToken            WiGLE Basic auth token
 *   wdgwarsApiKey              WDGWars API key (64 hex chars)
 *   nestLedBoot=FFFFFF,3,50,50 LED events: colour,flashes,onMs,offMs
 *   nestLedHeartbeat / nestLedChunk / nestLedUploadAct / nestLedUploadOK / nestLedUploadFail / nestLedNormal
 */

#include <WiFi.h>
#include <WebServer.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <SD.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>

#include "nest_types.h"
#include "nest_config.h"
#include "nest_led.h"
#include "nest_registry.h"
#include "nest_espnow.h"
#include "nest_upload.h"
#include "nest_home.h"
#include "nest_display.h"
#include "nest_touch.h"
#include "nest_gps.h"
#include "nest_log.h"
#include "nest_scan_cfg.h"
#include "nest_setup.h"
#include "nest_ui.h"
#include "nest_update.h"
#include "nest_sd.h"
#include "../common/wasp_mac.h"

bool                sdOk = false;
SemaphoreHandle_t   sdMutex = nullptr;
SPIClass sdSpi(VSPI);

static void onWiFiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
  if (event == ARDUINO_EVENT_WIFI_AP_STACONNECTED) {
    char mac[18];
    formatMacColon(info.wifi_ap_staconnected.mac, mac, sizeof(mac));
    Serial.printf("[NEST] Worker connected: %s\n", mac);
    taskENTER_CRITICAL(&gLock);
    int idx = findWorker(info.wifi_ap_staconnected.mac);
    if (idx >= 0) workers[idx].lastSeenMs = millis();
    taskEXIT_CRITICAL(&gLock);
  } else if (event == ARDUINO_EVENT_WIFI_AP_STADISCONNECTED) {
    Serial.println("[NEST] Worker disconnected");
  }
}

static void uploadTask(void*) {
  for (;;) {
    server.handleClient();
    handleRawUpload();
    homeUploadTick();
    vTaskDelay(1);
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);

  Serial.println("\n========================================");
  Serial.println(" W.A.S.P. Nest — Stage 15  Modular Refactor");
  Serial.println("========================================");
  Serial.println("[BOOT] board: " WASP_BOARD_NAME);
  Serial.printf("[BOOT] reset reason: %d\n", (int)esp_reset_reason());   // 4 = crash, 5-7 = watchdog, 9 = low voltage
  Serial.printf("[BOOT] heap=%u\n", ESP.getFreeHeap());

  Serial.println("[BOOT] 1/10 backlight");
  ledcAttach(TFT_BACKLIGHT, 5000, 8);
  ledcWrite(TFT_BACKLIGHT, 255);

  Serial.println("[BOOT] 2/10 tft.init()");
  displayBegin();
  // GPIO 4 (NEST_LED_R) doubles as TFT_RST on the JC2432W328C — only use it after tft.init()
  pinMode(NEST_LED_R, OUTPUT);
  pinMode(NEST_LED_G, OUTPUT);
  pinMode(NEST_LED_B, OUTPUT);
  nestLedOff();
  nestLedFlashEvent(evNestBoot);

  drawBootMsg("Starting…");

  Serial.println("[BOOT] 3/10 SD init");
  sdMutex = xSemaphoreCreateMutex();
  sdSpi.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);
  drawBootMsg("Reading SD card…");
  if (SD.begin(SD_CS, sdSpi)) {
    sdOk = true;
    if (!SD.exists("/logs")) SD.mkdir("/logs");
    Serial.println(" SD OK");
  } else {
    Serial.println(" SD FAIL — uploads will be rejected");
  }

  Serial.println("[BOOT] 4/10 loadConfig()");
  drawBootMsg("Reading wasp.cfg…");
  loadConfig();
  if (cfg.homeSsid[0]) {
    homeStatus = 0;
    Serial.printf(" Home WiFi  : %s (credentials set)\n", cfg.homeSsid);
    Serial.printf(" WiGLE      : %s\n", cfg.wigleBasicToken[0] ? "token set" : "not set");
    Serial.printf(" WDGWars    : %s\n", cfg.wdgwarsApiKey[0]   ? "key set"   : "not set");
  } else {
    Serial.println(" Home WiFi  : not configured");
  }

  Serial.println("[BOOT] 5/10 WiFi");
  drawBootMsg("Starting radio…");
  WiFi.onEvent(onWiFiEvent);
  WiFi.mode(WIFI_STA);
  delay(100);
  String staMac = WiFi.macAddress();
  nestWifiBegin();
  delay(100);

  Serial.printf(" STA MAC: %s\n", staMac.c_str());
  Serial.printf(" AP: %s  ch: %d\n", cfg.apSsid[0] ? cfg.apSsid : "off", ESPNOW_CHANNEL);

  Serial.println("[BOOT] 6/10 esp_now_init");
  if (espNowStart() != ESP_OK) {
    Serial.println(" ERROR: ESP-NOW start failed");
  } else {
    Serial.printf(" ESP-NOW ready on channel %d\n", ESPNOW_CHANNEL);
  }

  Serial.println("[BOOT] 7/10 HTTP servers");
  static const char* uploadHdrKeys[] = {"X-Worker", "X-File", "X-Upload-Token"};
  server.collectHeaders(uploadHdrKeys, 3);
  server.on("/upload", HTTP_POST, handleUpload, handleUploadBody);
  setupRoutes();
  updateBegin();
  updateRoutes();
  server.begin();
  rawServer.begin();
  Serial.println(" HTTP server started (port 80)");
  Serial.println(" Raw upload server started (port 8080)");

  Serial.println("[BOOT] 8/10 uploadTask spawn");
  // One task for both directions: a second stack of this size is missing during TLS.
  xTaskCreatePinnedToCore(uploadTask, "upload", 12288, NULL, 5, NULL, 0);
  gpsBegin();
  if (cfg.gpsMode) gpsSetMode(cfg.gpsMode);
  scanCfgBegin();
  nestLogBegin();

  Serial.println("[BOOT] 9/10 touch init");
  touchBegin();
  Serial.println(" Touch ready");

  Serial.println("[BOOT] 10/10 setup() complete");
  Serial.printf("[BOOT] heap=%u\n", ESP.getFreeHeap());
  refreshDisplay();
}

void loop() {
  static uint32_t lastRefresh = 0;
  static uint32_t lastClean   = 0;
  uint32_t now = millis();

  handleTouch();
  touchDiag();
  static bool recording = false;
  nestLedNormal(recording && !isHomeUploadRunning());
  nestLedTick();

  if (ledHeartbeatFlag) { ledHeartbeatFlag = false; if (!recording) nestLedFlashEvent(evNestHeartbeat); }
  processEspNowLogs();
  setupTick();
  updateTick();
  // The card came in after the start, so its wasp.cfg has not been read yet.
  if (nestLogNewCard()) { sdTake(); loadConfig(); sdGive(); homeFilesChanged(); }

  if (now - lastRefresh >= 1000) { refreshDisplay(); recording = rigIsRecording(); dimTick(); lastRefresh = now; }
  if (now - lastClean >= 30000) { cleanRegistry(); lastClean = now; }
}
