#include "nest_zone.h"
#include "nest_config.h"
#include "nest_seen.h"
#include <Arduino.h>
#include <math.h>

bool inHomeZone(float lat, float lon) {
  int r = cfg.zoneM;
  return r > 0 && SeenTable::distanceM(cfg.zoneLat, cfg.zoneLon, lat, lon) < r;
}

const char* homeZoneSet(float lat, float lon, int radiusM) {
  // Up to half the radius away, so home stays well inside.
  float angle = (esp_random() % 36000) / 100.0f * 0.0174533f;
  float dist  = radiusM * 0.5f * sqrtf((esp_random() % 10001) / 10000.0f);
  lat += dist * cosf(angle) / 111320.0f;
  lon += dist * sinf(angle) / (111320.0f * cosf(lat * 0.0174533f));
  return saveHomeZone(lat, lon, radiusM);
}

const char* homeZoneOff() { return saveHomeZone(0, 0, 0); }
