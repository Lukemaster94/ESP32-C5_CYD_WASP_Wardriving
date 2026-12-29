#pragma once

#include <stdio.h>
#include <string.h>
#include <time.h>
#include <esp_wifi_types.h>
#include "wasp_finds.h"
#include "wasp_mac.h"

// WiGLE CSV 1.6 pieces shared by the worker's own log and the Nest log.
// https://api.wigle.net/csvFormat.html: the column order is fixed, Type comes last.
// Lines end with a bare \n like in the WiGLE app, or Type would read "WIFI\r".

#define WIGLE_COLUMNS \
  "MAC,SSID,AuthMode,FirstSeen,Channel,Frequency,RSSI,CurrentLatitude,CurrentLongitude," \
  "AltitudeMeters,AccuracyMeters,RCOIs,MfgrId,Type"

static inline int channelToFreq(int ch) {
  if (ch >= 1 && ch <= 13) return 2412 + (ch - 1) * 5;
  if (ch == 14) return 2484;
  if (ch >= 36)  return 5000 + ch * 5;
  return 0;
}

static inline const char* wigleAuth(wifi_auth_mode_t auth) {
  switch (auth) {
    case WIFI_AUTH_OPEN:            return "[ESS]";
    case WIFI_AUTH_WEP:             return "[WEP][ESS]";
    case WIFI_AUTH_WPA_PSK:         return "[WPA][ESS]";
    case WIFI_AUTH_WPA2_PSK:        return "[WPA2][ESS]";
    case WIFI_AUTH_WPA_WPA2_PSK:    return "[WPA][WPA2][ESS]";
    case WIFI_AUTH_WPA2_ENTERPRISE: return "[WPA2-EAP][ESS]";
    case WIFI_AUTH_WPA3_PSK:        return "[WPA3][ESS]";
    case WIFI_AUTH_WPA2_WPA3_PSK:   return "[WPA2][WPA3][ESS]";
    case WIFI_AUTH_OWE:             return "[OWE][ESS]";
    case WIFI_AUTH_WPA_ENTERPRISE:  return "[WPA-EAP][ESS]";
    case WIFI_AUTH_WPA3_ENTERPRISE:
    case WIFI_AUTH_WPA3_ENT_192:    return "[WPA3-EAP][ESS]";
    case WIFI_AUTH_WPA2_WPA3_ENTERPRISE: return "[WPA2-EAP][WPA3-EAP][ESS]";
    case WIFI_AUTH_WPA3_EXT_PSK:
    case WIFI_AUTH_WPA3_EXT_PSK_MIXED_MODE: return "[WPA3][ESS]";
    default:                        return "[UNKNOWN][ESS]";   // never call it open by accident
  }
}

// Name for a CSV field, in quotes only when it has a comma or a quote, like the
// WiGLE app does it. Control characters would break the line and become spaces.
static inline void wigleQuote(const char* in, size_t inLen, char* out, size_t outLen) {
  size_t o = 0;
  bool quoted = memchr(in, ',', inLen) || memchr(in, '"', inLen);
  if (quoted) out[o++] = '"';
  for (size_t i = 0; i < inLen && o + 3 < outLen; i++) {
    char c = in[i];
    if ((uint8_t)c < 0x20 || c == 0x7F) c = ' ';
    if (c == '"') out[o++] = '"';
    out[o++] = c;
  }
  if (quoted) out[o++] = '"';
  out[o] = '\0';
}

// One CSV line without line ending. Returns its length.
static inline int wigleRow(char* out, size_t outLen, const wasp_find_t& f, uint32_t utc,
                           double lat, double lon, double altM, double accuracyM) {
  char mac[18], name[2 * FIND_NAME_MAX + 5], ts[20], mfgr[8] = "";
  formatMacColon(f.mac, mac, sizeof(mac));
  wigleQuote(f.name, f.nameLen, name, sizeof(name));
  time_t t = utc;
  struct tm tm;
  gmtime_r(&t, &tm);
  strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tm);
  if (f.ble) {
    if (f.hasMfgr) snprintf(mfgr, sizeof(mfgr), "%u", f.mfgrId);
    return snprintf(out, outLen, "%s,%s,[BLE],%s,0,,%d,%.6f,%.6f,%.0f,%.1f,,%s,BLE",
                    mac, name, ts, f.rssi, lat, lon, altM, accuracyM, mfgr);
  }
  return snprintf(out, outLen, "%s,%s,%s,%s,%d,%d,%d,%.6f,%.6f,%.0f,%.1f,,,WIFI",
                  mac, name, wigleAuth((wifi_auth_mode_t)f.auth), ts,
                  f.channel, channelToFreq(f.channel), f.rssi, lat, lon, altM, accuracyM);
}
