#pragma once
enum { WIFI_SECOND_CHAN_NONE };
inline int esp_wifi_set_channel(int, int) { return 0; }
inline int esp_wifi_scan_stop() { return 0; }
