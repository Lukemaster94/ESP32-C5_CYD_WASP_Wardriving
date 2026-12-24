#pragma once

#include "nest_types.h"
#include "../common/wasp_scan_cfg.h"
#include <esp_now.h>

void onDataRecv(const esp_now_recv_info_t* info, const uint8_t* data, int len);
void processEspNowLogs();
// (Re)starts ESP-NOW with callback and broadcast peer.
esp_err_t espNowStart();
// Tells all workers in range the address of this Nest.
void sendHello();
void sendScanCfg(const uint8_t workerMac[6], const scan_cfg_t& cfg);
