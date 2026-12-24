#include "nest_touch.h"

#ifdef TOUCH_XPT2046

#include "nest_display.h"
#include "nest_touch_cal.h"
#include <Arduino.h>
#include <Preferences.h>

// XPT2046 driver over software SPI — no external library required.
// Control bytes: 12-bit, differential. PD bits stay 01 (ADC on) within a
// reading; the last conversion uses 00 to power the chip down again.
#define XPT_Z1        0xB1
#define XPT_Z2        0xC1
#define XPT_A         0xD1
#define XPT_B         0x91
#define XPT_B_PWRDOWN 0x90

#define TOUCH_PRESS_MIN      400     // pressure (z1 + 4095 - z2) that counts as a touch
#define TOUCH_POLL_MS         10
#define TOUCH_RELEASE_POLLS    3     // resistive panels drop samples; ignore short gaps
#define TOUCH_CAL_TIMEOUT_MS 20000   // carry on uncalibrated so the Nest boots unattended
#define TOUCH_CAL_VERSION      1

// Used until the first calibration. Rough values, not measured on this board.
static touch_cal_t cal = { 0, 500, 3500, 500, 3500 };

static bool        isDown   = false;
static touch_raw_t lastRaw  = { 0, 0 };
static int         lastZ    = 0;

static uint16_t xptTransfer(uint8_t cmd) {
  for (int i = 7; i >= 0; i--) {
    digitalWrite(TOUCH_MOSI, (cmd >> i) & 1);
    delayMicroseconds(1);
    digitalWrite(TOUCH_CLK, HIGH);     // chip samples DIN on the rising edge
    delayMicroseconds(1);
    digitalWrite(TOUCH_CLK, LOW);
  }
  digitalWrite(TOUCH_MOSI, LOW);

  uint16_t v = 0;
  for (int i = 0; i < 16; i++) {
    delayMicroseconds(1);
    digitalWrite(TOUCH_CLK, HIGH);
    delayMicroseconds(1);
    digitalWrite(TOUCH_CLK, LOW);      // chip shifts DOUT on the falling edge
    delayMicroseconds(1);
    v = (uint16_t)((v << 1) | digitalRead(TOUCH_MISO));
  }
  return v >> 4;                       // 12 data bits, then 4 trailing zeros
}

static int median3(int a, int b, int c) {
  return max(min(a, b), min(max(a, b), c));
}

// One pressure + position reading. Returns false when the panel is not pressed.
static bool xptSample(touch_raw_t* out) {
  digitalWrite(TOUCH_CS, LOW);
  int z1 = xptTransfer(XPT_Z1);
  int z2 = xptTransfer(XPT_Z2);
  lastZ = z1 + 4095 - z2;

  int a[3] = {}, b[3] = {};
  // z1 of all zeros or all ones means nothing is driving MISO.
  bool pressed = z1 > 0 && z1 < 4095 && lastZ >= TOUCH_PRESS_MIN;
  if (pressed) {
    xptTransfer(XPT_A);                // first conversion after Z is unsettled
    for (int i = 0; i < 3; i++) {
      a[i] = xptTransfer(XPT_A);
      b[i] = xptTransfer(XPT_B);
    }
  }
  xptTransfer(XPT_B_PWRDOWN);
  digitalWrite(TOUCH_CS, HIGH);

  if (!pressed) return false;
  out->a = median3(a[0], a[1], a[2]);
  out->b = median3(b[0], b[1], b[2]);
  return true;
}

// ── Calibration ───────────────────────────────────────────────────────────────

static bool loadCal() {
  Preferences prefs;
  if (!prefs.begin("wasp-touch", true)) return false;
  touch_cal_t c;
  bool ok = prefs.getUChar("ver", 0) == TOUCH_CAL_VERSION &&
            prefs.getBytes("cal", &c, sizeof(c)) == sizeof(c) &&
            touchCalValid(c);
  prefs.end();
  if (ok) cal = c;
  return ok;
}

static bool saveCal() {
  Preferences prefs;
  if (!prefs.begin("wasp-touch", false)) return false;
  bool ok = prefs.putBytes("cal", &cal, sizeof(cal)) == sizeof(cal) &&
            prefs.putUChar("ver", TOUCH_CAL_VERSION) == 1;
  prefs.end();
  return ok;
}

static bool waitRelease(uint32_t deadline) {
  int idle = 0;
  touch_raw_t r;
  while (idle < 10) {
    if ((int32_t)(millis() - deadline) >= 0) return false;
    idle = xptSample(&r) ? 0 : idle + 1;
    delay(10);
  }
  return true;
}

// Shows a target and averages 16 samples in a row while it is pressed.
static bool sampleTarget(int x, int y, touch_raw_t* out) {
  uint32_t deadline = millis() + TOUCH_CAL_TIMEOUT_MS;
  tft.drawFastHLine(x - 10, y, 21, CLR_HIGHLIGHT);
  tft.drawFastVLine(x, y - 10, 21, CLR_HIGHLIGHT);

  long sumA = 0, sumB = 0;
  int  n = 0;
  while (n < 16) {
    if ((int32_t)(millis() - deadline) >= 0) return false;
    touch_raw_t r;
    if (xptSample(&r)) { sumA += r.a; sumB += r.b; n++; }
    else               { sumA = sumB = 0; n = 0; }
    delay(10);
  }
  out->a = (int)(sumA / n);
  out->b = (int)(sumB / n);

  tft.fillRect(x - 10, y - 10, 21, 21, CLR_BG);
  return waitRelease(deadline);
}

static void calibrate() {
  const int l = TOUCH_CAL_INSET, r = TOUCH_SCREEN_W - 1 - TOUCH_CAL_INSET;
  const int t = TOUCH_CAL_INSET, b = TOUCH_SCREEN_H - 1 - TOUCH_CAL_INSET;

  for (int attempt = 0; attempt < 3; attempt++) {
    tft.fillScreen(CLR_BG);
    tft.setTextDatum(MC_DATUM);
    tft.setTextFont(2);
    tft.setTextColor(CLR_HDR_FG, CLR_BG);
    tft.drawString("Touch calibration", 120, 145);
    tft.setTextColor(CLR_LABEL, CLR_BG);
    tft.drawString(attempt ? "Try again: press each cross" : "Press each cross with a stylus", 120, 168);

    touch_raw_t tl, tr, bl;
    if (!sampleTarget(l, t, &tl) || !sampleTarget(r, t, &tr) || !sampleTarget(l, b, &bl)) {
      Serial.println("[TOUCH] Calibration timed out — will ask again on next boot");
      return;
    }
    if (touchCalCompute(tl, tr, bl, &cal)) {
      bool saved = saveCal();
      Serial.printf("[TOUCH] Calibrated: swap=%d x=%d..%d y=%d..%d  %s\n",
                    cal.swapAxes, cal.x0, cal.x1, cal.y0, cal.y1,
                    saved ? "saved" : "SAVE FAILED");
      return;
    }
    Serial.println("[TOUCH] Calibration samples implausible — retrying");
  }
}

// ── Public interface ──────────────────────────────────────────────────────────

void touchBegin() {
  pinMode(TOUCH_CLK,  OUTPUT);
  pinMode(TOUCH_MOSI, OUTPUT);
  pinMode(TOUCH_CS,   OUTPUT);
  pinMode(TOUCH_MISO, INPUT);
  digitalWrite(TOUCH_CS,  HIGH);
  digitalWrite(TOUCH_CLK, LOW);

  bool haveCal = loadCal();

  // Holding the screen for a second during boot starts a new calibration.
  bool held = true;
  touch_raw_t r;
  for (int i = 0; i < 20 && held; i++) {
    held = xptSample(&r);
    if (held) delay(50);
  }
  if (held) {
    drawBootMsg("Release to calibrate");
    // Still pressed after the timeout: stuck panel or pressure from the case.
    if (!waitRelease(millis() + TOUCH_CAL_TIMEOUT_MS)) return;
  }
  if (held || !haveCal) calibrate();
}

bool touchRead(int* px, int* py) {
  static uint32_t lastPoll = 0;
  static int      misses   = 0;

  uint32_t now = millis();
  if (now - lastPoll >= TOUCH_POLL_MS) {
    lastPoll = now;
    touch_raw_t r;
    if (xptSample(&r)) {
      lastRaw = r;
      misses  = 0;
      isDown  = true;
    } else if (isDown && ++misses >= TOUCH_RELEASE_POLLS) {
      isDown = false;
    }
  }
  if (!isDown) return false;
  touchCalApply(cal, lastRaw, px, py);
  return true;
}

void touchDiag() {
  static uint32_t lastMs = 0;
  uint32_t now = millis();
  if (!isDown || now - lastMs < 1000) return;
  lastMs = now;
  Serial.printf("[TDIAG] raw a=%d b=%d z=%d\n", lastRaw.a, lastRaw.b, lastZ);
}

#endif  // TOUCH_XPT2046
