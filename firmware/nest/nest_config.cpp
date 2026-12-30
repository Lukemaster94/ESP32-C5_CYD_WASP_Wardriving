#include "nest_config.h"
#include "nest_led.h"
#include "nest_sd.h"
#include <SD.h>
#include <Arduino.h>

#define CFG_PATH "/wasp.cfg"
#define CFG_TEMP "/wasp.new"

wasp_config_t cfg = {};
extern bool sdOk;

bool parseNestLedEvent(const String& val, LedEvent& ev) {
  int c1 = val.indexOf(',');
  int c2 = val.indexOf(',', c1 + 1);
  int c3 = val.indexOf(',', c2 + 1);
  if (c1 < 0 || c2 < 0 || c3 < 0) return false;
  ev.colour  = (uint32_t)strtoul(val.substring(0, c1).c_str(), nullptr, 16);
  ev.flashes = constrain(val.substring(c1 + 1, c2).toInt(), 0, 100);
  ev.onMs    = constrain(val.substring(c2 + 1, c3).toInt(), 0, 10000);
  ev.offMs   = constrain(val.substring(c3 + 1).toInt(), 0, 10000);
  return true;
}

bool loadConfig() {
  cfg.apSsid[0]   = '\0';   // no WiFi of its own, see nestWifiBegin()
  cfg.dimAfterMin = 2;
  cfg.brightness  = 5;
  cfg.scanners    = 6;
  cfg.gpsMode     = 0;
  strlcpy(cfg.apPsk,       "waspswarm",              sizeof(cfg.apPsk));
  strlcpy(cfg.uploadToken, WASP_DEFAULT_UPLOAD_TOKEN, sizeof(cfg.uploadToken));

  if (SD.exists("/reset.cfg")) {
    Serial.println("[CFG] /reset.cfg found — using compiled defaults, wasp.cfg ignored");
    return false;
  }

  // The power went away between the two steps at the end of saveLogins().
  if (!SD.exists(CFG_PATH) && SD.exists(CFG_TEMP)) SD.rename(CFG_TEMP, CFG_PATH);

  File f = SD.open(CFG_PATH);
  if (!f) {
    Serial.println("[CFG] /wasp.cfg not found — using defaults");
    return false;
  }

  int loaded = 0;
  while (f.available()) {
    String line = f.readStringUntil('\n');
    line.trim();
    if (line.isEmpty() || line.startsWith("#")) continue;

    int eq = line.indexOf('=');
    if (eq < 1) continue;

    String key = line.substring(0, eq);
    String val = line.substring(eq + 1);
    key.trim();
    val.trim();

    if      (key == "homeSsid")        { val.toCharArray(cfg.homeSsid,        sizeof(cfg.homeSsid));        loaded++; }
    else if (key == "homePsk")         { val.toCharArray(cfg.homePsk,         sizeof(cfg.homePsk));         loaded++; }
    else if (key == "apSsid")          { val.toCharArray(cfg.apSsid,          sizeof(cfg.apSsid));          loaded++; }
    else if (key == "apPsk")           { val.toCharArray(cfg.apPsk,           sizeof(cfg.apPsk));           loaded++; }
    else if (key == "uploadToken")     { val.toCharArray(cfg.uploadToken,     sizeof(cfg.uploadToken));     loaded++; }
    else if (key == "wigleBasicToken") { val.toCharArray(cfg.wigleBasicToken, sizeof(cfg.wigleBasicToken)); loaded++; }
    else if (key == "wdgwarsApiKey")   { val.toCharArray(cfg.wdgwarsApiKey,   sizeof(cfg.wdgwarsApiKey));   loaded++; }
    else if (key == "homeZone") {
      float lat, lon;
      int   radius;
      if (sscanf(val.c_str(), "%f,%f,%d", &lat, &lon, &radius) == 3) {
        cfg.zoneLat = lat;
        cfg.zoneLon = lon;
        cfg.zoneM   = constrain(radius, 0, 20000);
        loaded++;
      } else {
        Serial.println("[CFG] homeZone needs lat,lon,metres");
      }
    }
    else if (key == "brightness")      { cfg.brightness  = constrain(val.toInt(), 1, 5);                    loaded++; }
    else if (key == "dimAfterMin")     { cfg.dimAfterMin = constrain(val.toInt(), 0, 1440);                 loaded++; }
    else if (key == "scanners")        { cfg.scanners    = constrain(val.toInt(), 1, MAX_WORKERS);          loaded++; }
    else if (key == "gpsMode")         { cfg.gpsMode     = constrain(val.toInt(), 0, 7);                    loaded++; }
    else if (key == "nestLedBoot")        parseNestLedEvent(val, evNestBoot);
    else if (key == "nestLedHeartbeat")   parseNestLedEvent(val, evNestHeartbeat);
    else if (key == "nestLedChunk")       parseNestLedEvent(val, evNestChunk);
    else if (key == "nestLedUploadAct")   parseNestLedEvent(val, evNestUploadAct);
    else if (key == "nestLedUploadOK")    parseNestLedEvent(val, evNestUploadOK);
    else if (key == "nestLedUploadFail")  parseNestLedEvent(val, evNestUploadFail);
    else if (key == "nestLedNormal")      parseNestLedEvent(val, evNestNormal);
    else {
      Serial.printf("[CFG] Unknown key ignored: %s\n", key.c_str());
    }
  }

  f.close();
  Serial.printf("[CFG] Loaded %d key(s) from /wasp.cfg\n", loaded);
  Serial.printf("[CFG]   AP      : %s\n", cfg.apSsid[0] ? cfg.apSsid : "(off)");
  Serial.printf("[CFG]   Upload  : %s\n", cfg.uploadToken[0] ? "token set" : "(not set)");
  Serial.printf("[CFG]   Home    : %s\n", cfg.homeSsid[0] ? cfg.homeSsid : "(not set)");
  Serial.printf("[CFG]   WiGLE   : %s\n", cfg.wigleBasicToken[0] ? "token set" : "(not set)");
  Serial.printf("[CFG]   WDGWars : %s\n", cfg.wdgwarsApiKey[0]   ? "key set"   : "(not set)");
  return loaded > 0;
}

struct Setting { const char* key; const char* val; bool done; };

// Rewrites these lines of wasp.cfg and keeps all others. An empty value removes it.
template <int N>
static const char* saveSettings(Setting (&logins)[N]) {
  auto entry = [](const char* key, const char* val) {
    return val[0] ? String(key) + "=" + val + "\n" : String();
  };

  sdTake();
  if (SD.exists("/reset.cfg")) {
    sdGive();
    return "Delete reset.cfg from the SD card first.";
  }
  String text;
  File in = SD.open(CFG_PATH);
  while (in && in.available()) {
    String line = in.readStringUntil('\n');
    String key  = line.substring(0, max(0, line.indexOf('=')));
    key.trim();
    bool ours = false;
    for (auto& l : logins) {
      if (key != l.key) continue;
      ours = true;
      if (!l.done) text += entry(l.key, l.val);
      l.done = true;
    }
    if (!ours) { text += line; text += "\n"; }
  }
  if (in) in.close();
  for (auto& l : logins) if (!l.done) text += entry(l.key, l.val);

  // The old file stays until the new one is complete.
  SD.remove(CFG_TEMP);
  File out = SD.open(CFG_TEMP, FILE_WRITE);
  bool ok = out && out.print(text) == text.length();
  if (out) out.close();
  if (ok) {
    SD.remove(CFG_PATH);
    ok = SD.rename(CFG_TEMP, CFG_PATH);
  } else {
    SD.remove(CFG_TEMP);
  }
  sdGive();
  if (ok) return nullptr;
  Serial.println("[CFG] saving wasp.cfg failed");
  return "Saving to the SD card failed.";
}

const char* saveHomeZone(float lat, float lon, int radiusM) {
  char text[48] = "";
  if (radiusM > 0) snprintf(text, sizeof(text), "%.5f,%.5f,%d", lat, lon, radiusM);
  Setting zone[] = { { "homeZone", text, false } };
  if (const char* error = saveSettings(zone)) return error;
  cfg.zoneM   = 0;         // the log task must not see half a zone
  cfg.zoneLat = lat;
  cfg.zoneLon = lon;
  cfg.zoneM   = radiusM;
  return nullptr;
}

// Counts from now on, even when the card cannot keep it.
const char* saveDisplay(int brightness, int dimAfterMin) {
  cfg.brightness  = brightness;
  cfg.dimAfterMin = dimAfterMin;
  if (!sdOk) return "No SD card.";
  char light[8], dim[8];
  snprintf(light, sizeof(light), "%d", brightness);
  snprintf(dim, sizeof(dim), "%d", dimAfterMin);
  Setting display[] = { { "brightness", light, false }, { "dimAfterMin", dim, false } };
  return saveSettings(display);
}

const char* saveNumber(const char* key, int value) {
  if (!sdOk) return "No SD card.";
  char text[12];
  snprintf(text, sizeof(text), "%d", value);
  Setting one[] = { { key, text, false } };
  return saveSettings(one);
}

const char* saveLogins(const wasp_config_t& next) {
  Setting logins[] = {
    { "homeSsid",        next.homeSsid,        false },
    { "homePsk",         next.homePsk,         false },
    { "wigleBasicToken", next.wigleBasicToken, false },
    { "wdgwarsApiKey",   next.wdgwarsApiKey,   false },
  };
  if (const char* error = saveSettings(logins)) return error;
  strlcpy(cfg.homeSsid,        next.homeSsid,        sizeof(cfg.homeSsid));
  strlcpy(cfg.homePsk,         next.homePsk,         sizeof(cfg.homePsk));
  strlcpy(cfg.wigleBasicToken, next.wigleBasicToken, sizeof(cfg.wigleBasicToken));
  strlcpy(cfg.wdgwarsApiKey,   next.wdgwarsApiKey,   sizeof(cfg.wdgwarsApiKey));
  Serial.println("[CFG] logins saved");
  return nullptr;
}
