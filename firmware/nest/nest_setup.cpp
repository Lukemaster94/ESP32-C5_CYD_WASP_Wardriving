#include "nest_setup.h"
#include "nest_config.h"
#include "nest_home.h"
#include "nest_upload.h"
#include "nest_update.h"
#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>

extern bool sdOk;

#define SCAN_LIMIT_MS    8000
#define OPEN_LIMIT_MS  600000     // nobody finished the form: back to normal
#define SAVED_MS         4000     // time to deliver the last page
#define MAX_NETWORKS       12

// The form handlers run in the upload task and only move OPEN to SAVED.
// Everything that touches the radio happens in the loop task.
static volatile SetupState state = SETUP_OFF;
static volatile uint32_t   stateMs = 0;
static char password[11];
static char formKey[17];                    // a foreign page cannot know this
static char networks[MAX_NETWORKS][33];
static int  networkCount = 0;

static void enter(SetupState s) {
  stateMs = millis();
  state   = s;
}

SetupState  setupState()       { return state; }
const char* setupPassword()    { return password; }
bool        setupPhoneJoined() { return WiFi.softAPgetStationNum() > 0; }

// ── Radio ────────────────────────────────────────────────────────────────────
static void randomText(char* out, size_t size) {
  static const char letters[] = "abcdefghjkmnpqrstuvwxyz23456789";   // no look-alikes
  for (size_t i = 0; i + 1 < size; i++) out[i] = letters[esp_random() % (sizeof(letters) - 1)];
  out[size - 1] = '\0';
}

void nestWifiBegin() {
  if (cfg.apSsid[0])                      WiFi.softAP(cfg.apSsid, cfg.apPsk, ESPNOW_CHANNEL);
  else if (WiFi.getMode() & WIFI_MODE_AP) WiFi.softAPdisconnect(true);
  WiFi.setSleep(false);                   // an idle station must not miss ESP-NOW packets
  esp_wifi_set_channel(ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE);
}

void setupStart() {
  if (state != SETUP_OFF || !sdOk || isHomeUploadRunning() || updateRunning()) return;
  networkCount = 0;
  randomText(password, sizeof(password));
  randomText(formKey, sizeof(formKey));
  WiFi.scanDelete();
  WiFi.scanNetworks(true, false, false, 120);
  enter(SETUP_SCANNING);
  Serial.println("[SETUP] started");
}

void setupStop() {
  if (state == SETUP_OFF) return;
  if (state == SETUP_SCANNING) esp_wifi_scan_stop();
  enter(SETUP_OFF);
  WiFi.scanDelete();
  nestWifiBegin();
  Serial.println("[SETUP] closed");
}

static void takeNetworks(int found) {
  for (int i = 0; i < found && networkCount < MAX_NETWORKS; i++) {   // strongest first
    String name = WiFi.SSID(i);
    bool known = name.length() == 0 || name.length() > 32;
    for (int k = 0; k < networkCount; k++) known |= strcmp(networks[k], name.c_str()) == 0;
    if (!known) strcpy(networks[networkCount++], name.c_str());
  }
  WiFi.scanDelete();
}

void setupTick() {
  uint32_t age = millis() - stateMs;
  if (state == SETUP_SCANNING) {
    int found = WiFi.scanComplete();
    if (found == WIFI_SCAN_RUNNING && age < SCAN_LIMIT_MS) return;
    if (found == WIFI_SCAN_RUNNING) esp_wifi_scan_stop();
    takeNetworks(found);
    WiFi.softAP(SETUP_SSID, password, ESPNOW_CHANNEL);
    esp_wifi_set_channel(ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE);
    enter(SETUP_OPEN);
  } else if ((state == SETUP_OPEN && age > OPEN_LIMIT_MS) ||
             (state == SETUP_SAVED && age > SAVED_MS)) {
    setupStop();
  }
}

// ── Page ─────────────────────────────────────────────────────────────────────
static const char PAGE_HEAD[] =
  "<!DOCTYPE html><html lang=en><meta charset=utf-8>"
  "<meta name=viewport content='width=device-width,initial-scale=1'><title>H.O.R.N.E.T. setup</title><style>"
  "body{margin:0 auto;max-width:26em;padding:20px;background:#12110d;color:#f6f1e3;font:17px/1.45 system-ui,sans-serif}"
  "h1{color:#ffc61a;font-size:26px;margin:0 0 4px}h2{font-size:19px;margin:28px 0 0}"
  "label{display:block;margin-top:12px}small{color:#a79f8a;font-size:15px}"
  "input:not([type=checkbox]){box-sizing:border-box;width:100%;margin-top:4px;padding:12px;font-size:17px;"
  "color:inherit;background:#2a271e;border:1px solid #7d755f;border-radius:6px}"
  "input[type=checkbox]{width:22px;height:22px;margin:0 8px 0 0;vertical-align:-5px;accent-color:#ffc61a}"
  "button{width:100%;margin-top:28px;padding:15px;font:bold 18px system-ui,sans-serif;background:#ffc61a;"
  "color:#12110d;border:0;border-radius:6px}"
  "::placeholder{color:#a79f8a;opacity:1}"
  ":focus-visible{outline:3px solid #ffc61a;outline-offset:2px}"
  "#e{background:#d93a1a;color:#fff;padding:12px;border-radius:6px}</style><h1>H.O.R.N.E.T. setup</h1>";

static String escaped(const char* s) {
  String out;
  for (; *s; s++) {
    if      (*s == '&')  out += "&amp;";
    else if (*s == '<')  out += "&lt;";
    else if (*s == '"')  out += "&quot;";
    else if (*s == '\'') out += "&#39;";
    else                 out += *s;
  }
  return out;
}

// Saved secrets never leave the Nest, the page only says that there is one.
static void secretField(String& p, const char* name, const char* label, const char* hint,
                        bool saved, int maxLen, const char* clearText) {
  p += "<label>"; p += label;
  p += "<input type=password autocomplete=off name="; p += name;
  p += " maxlength="; p += String(maxLen);
  if (saved) p += " placeholder='saved, leave empty to keep'";
  p += "></label><small>"; p += hint; p += "</small>";
  if (saved || !strcmp(name, "psk")) {
    p += "<label><input type=checkbox name=no_"; p += name; p += ">"; p += clearText; p += "</label>";
  }
}

static void sendPage(int code, const String& body) {
  server.sendHeader("Cache-Control", "no-store");
  server.send(code, "text/html", String(PAGE_HEAD) + body);
}

static void sendForm(const char* ssid, const char* error) {
  String p;
  p.reserve(3000);
  if (error) { p += "<p id=e role=alert>"; p += error; p += "</p>"; }
  p += "<form method=post action=/save><input type=hidden name=k value="; p += formKey;
  p += "><h2>Home WiFi</h2><label>Network name<input name=ssid list=n maxlength=32 autocomplete=off "
       "autocapitalize=off spellcheck=false value='";
  p += escaped(ssid);
  p += "'></label><small>Needs 2.4 GHz</small><datalist id=n>";
  for (int i = 0; i < networkCount; i++) { p += "<option value='"; p += escaped(networks[i]); p += "'>"; }
  p += "</datalist>";
  secretField(p, "psk", "Password", "8 to 63 characters", cfg.homePsk[0], 63, "Network has no password");
  p += "<h2>WiGLE</h2>";
  secretField(p, "wigle", "Token", "wigle.net, Account, copy &ldquo;Encoded for use&rdquo;",
              cfg.wigleBasicToken[0], 140, "Remove saved token");
  p += "<h2>WDGWars</h2>";
  secretField(p, "wdg", "API key", "wdgwars.pl, Profile, API Keys, 64 characters",
              cfg.wdgwarsApiKey[0], 80, "Remove saved key");
  p += "<label><input type=checkbox onchange=\"for(i of document.querySelectorAll('[maxlength]:not([list])'))"
       "i.type=this.checked?'text':'password'\">Show what I type</label>"
       "<button>Save</button></form>";
  sendPage(error ? 400 : 200, p);
}

// ── Checks ───────────────────────────────────────────────────────────────────
static bool printable(const String& s) {
  for (size_t i = 0; i < s.length(); i++)
    if ((uint8_t)s[i] < 32 || s[i] == 127) return false;
  return true;
}

static bool isWdgKey(const String& s) {
  if (s.length() != 64) return false;
  for (size_t i = 0; i < 64; i++) if (!isxdigit((uint8_t)s[i])) return false;
  return true;
}

// "Encoded for use" is base64 of "name:token". The other two strings on the
// WiGLE page have no colon inside, so a mix-up is caught here.
static bool isWigleToken(const String& s) {
  if (s.length() < 8 || s.length() >= sizeof(cfg.wigleBasicToken)) return false;
  uint32_t bits = 0;
  int  have  = 0;
  bool colon = false, end = false;
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '=') { end = true; continue; }
    int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26
          : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
    if (v < 0 || end) return false;
    bits = bits << 6 | v;
    have += 6;
    if (have >= 8) {
      have -= 8;
      uint8_t b = bits >> have;
      if (b < 32 || b > 126) return false;
      colon |= b == ':';
    }
  }
  return colon;
}

// Fills next from the form. Returns what is wrong, or nullptr.
static const char* readForm(wasp_config_t& next) {
  String ssid = server.arg("ssid"), psk = server.arg("psk");
  String wigle = server.arg("wigle"), wdg = server.arg("wdg");
  wigle.trim();
  wdg.trim();
  if (wigle.startsWith("Basic ")) { wigle = wigle.substring(6); wigle.trim(); }

  // wasp.cfg is read line by line and trimmed, so these cannot be stored.
  String edge = ssid;
  edge.trim();
  if (ssid.length() > 32 || !printable(ssid) || edge.length() != ssid.length())
    return "This network name cannot be used.";
  edge = psk;
  edge.trim();
  if (psk.length() && (psk.length() < 8 || psk.length() > 63 || !printable(psk) || edge.length() != psk.length()))
    return "The WiFi password needs 8 to 63 characters and no space at either end.";
  bool sameNetwork = strcmp(ssid.c_str(), cfg.homeSsid) == 0;
  if (server.hasArg("no_psk") || !ssid.length()) psk = "";
  else if (!psk.length()) {
    if (!sameNetwork) return "Enter the password of this network.";
    psk = cfg.homePsk;
  }
  if (server.hasArg("no_wigle"))  wigle = "";
  else if (!wigle.length())       wigle = cfg.wigleBasicToken;
  else if (!isWigleToken(wigle))  return "This is not the WiGLE token &ldquo;Encoded for use&rdquo;.";
  if (server.hasArg("no_wdg"))    wdg = "";
  else if (!wdg.length())         wdg = cfg.wdgwarsApiKey;
  else if (!isWdgKey(wdg))        return "The WDGWars key has 64 characters, 0-9 and a-f.";

  strlcpy(next.homeSsid,        ssid.c_str(),  sizeof(next.homeSsid));
  strlcpy(next.homePsk,         psk.c_str(),   sizeof(next.homePsk));
  strlcpy(next.wigleBasicToken, wigle.c_str(), sizeof(next.wigleBasicToken));
  strlcpy(next.wdgwarsApiKey,   wdg.c_str(),   sizeof(next.wdgwarsApiKey));
  return nullptr;
}

static void handleForm() {
  if (state != SETUP_OPEN) { server.send(404, "text/plain", "Not found"); return; }
  sendForm(cfg.homeSsid, nullptr);
}

static void handleSave() {
  if (state != SETUP_OPEN || server.arg("k") != formKey) {
    server.send(403, "text/plain", "Setup is closed");
    return;
  }
  wasp_config_t next = cfg;
  const char* error = readForm(next);
  if (!error) error = saveLogins(next);
  if (error) {
    String ssid = server.arg("ssid");
    sendForm(ssid.c_str(), error);
    return;
  }
  homeStatus = HOME_IDLE;
  sendPage(200, "<h2>Saved</h2><p>The Nest closes this WiFi now. You can close this page.</p>");
  enter(SETUP_SAVED);
}

void setupRoutes() {
  server.on("/",     HTTP_GET,  handleForm);
  server.on("/save", HTTP_POST, handleSave);
}
