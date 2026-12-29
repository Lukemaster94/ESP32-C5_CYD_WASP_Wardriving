#pragma once

#include "worker_types.h"
#include "../common/wasp_scan_cfg.h"
#include <esp_now.h>

extern uint32_t lastHeartbeatMs;
extern bool     espNowOk;

// True once the Nest's address is known, from the config or from its answer.
bool nestKnown();
// Drops a learned address. A configured one stays.
void forgetNest();
// Sends one packet and waits for the acknowledgement. Not for ESP-NOW callbacks.
bool sendToNest(const void* data, size_t len);
// True once for every scan setting the Nest sent to this worker.
bool takeScanCfg(scan_cfg_t& out);

void onSendResult(const wifi_tx_info_t*, esp_now_send_status_t status);
void initEspNow();
void deinitEspNow();
void sendHeartbeat();
void maybeHeartbeat();
void sendSummary(int wifiTotal, int wifi2g, int wifi5g, int bleCount, int8_t bestRssi);
