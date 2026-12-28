#include "anim_web.h"
#include <WiFi.h>
#include <WebServer.h>
#include "anim_station.h"
#include "../app/web_page.h"
#include "../drivers/usb_host_engine.h"
#include "../drivers/wiimote.h"

#if defined(BOARD_ANIM_PICO2W)
void bootStage(const char* what, int pct);            // main.cpp: full-screen status line (the join below blocks for up to 15 s)
#endif

namespace {
// WiFi.disconnect() switches the whole radio chip off, Bluetooth included: that has to stop first.
void radioOff() { wiimote.radioDown(); WiFi.disconnect(); }
WebServer srv(80);
char jbuf[2600];                                   // one live frame

// tiny JSON helpers for the flat request bodies the page sends: {"id":"k1","v":0.5}
bool jget(const String& body, const char* key, char* out, size_t n) {
  String k = String("\"") + key + "\"";
  int i = body.indexOf(k); if (i < 0) return false;
  i += k.length();
  while (i < (int)body.length() && (body[i] == ' ' || body[i] == ':' || body[i] == '\t' || body[i] == '\n')) ++i;
  size_t o = 0;
  if (i < (int)body.length() && body[i] == '"') { ++i; while (i < (int)body.length() && body[i] != '"' && o + 1 < n) out[o++] = body[i++]; }
  else while (i < (int)body.length() && body[i] != ',' && body[i] != '}' && body[i] != ' ' && body[i] != '\n' && o + 1 < n) out[o++] = body[i++];
  out[o] = 0; return o > 0;
}
bool nameOk(const char* s) {
  size_t l = strlen(s); if (!l || l > 20) return false;
  for (size_t i = 0; i < l; ++i) { char c = s[i]; if (!isalnum((unsigned char)c) && c != '_' && c != '-') return false; }
  return true;
}
void json(int code, const char* s) { srv.sendHeader("Cache-Control", "no-store"); srv.send(code, "application/json", s); }
void jerr(const char* msg) {
  char e[100], b[140]; size_t k = 0;
  for (const char* p = msg; *p && k + 2 < sizeof e; ++p) { if (*p == '"' || *p == '\\') e[k++] = ' '; else e[k++] = *p; }
  e[k] = 0; snprintf(b, sizeof b, "{\"ok\":false,\"err\":\"%s\"}", e); json(400, b);
}
void jok(const char* msg = nullptr) {
  if (!msg) { json(200, "{\"ok\":true}"); return; }
  char e[100], b[140]; size_t k = 0;
  for (const char* p = msg; *p && k + 2 < sizeof e; ++p) { if (*p == '"' || *p == '\\') e[k++] = ' '; else e[k++] = *p; }
  e[k] = 0; snprintf(b, sizeof b, "{\"ok\":true,\"msg\":\"%s\"}", e); json(200, b);
}
} // namespace

AnimWeb& animWeb() { static AnimWeb w(animStation); return w; }

static bool hasWord(const char* s, const char* w) {      // case-insensitive substring (strcasestr is not in every libc)
  size_t lw = strlen(w);
  for (; *s; ++s) if (!strncasecmp(s, w, lw)) return true;
  return false;
}

void AnimWeb::reloadConfig() {
  strcpy(_ssid, "AnimStation"); strcpy(_pass, "animation"); _join = _auto = false;   // defaults = no /wifi.txt
  _cfgLoaded = true;
  static char buf[256]; size_t len = 0;
  if (!_st._store.readText("/wifi.txt", buf, sizeof buf, len)) return;
  char line[4][70]; int n = 0; size_t k = 0;
  for (size_t i = 0; i < len && n < 4; ++i) {
    char c = buf[i];
    if (c == '\n' || c == '\r') { if (k) { line[n][k] = 0; ++n; k = 0; } continue; }
    if (k + 1 < sizeof line[0]) line[n][k++] = c;
  }
  if (k && n < 4) { line[n][k] = 0; ++n; }
  if (n >= 1) setSsid(line[0]);
  if (n >= 2) setPass(line[1]);
  for (int i = 2; i < n; ++i) {                          // line 3 / 4 are flags; either order, "auto join" on one line works too
    if (hasWord(line[i], "auto")) _auto = true;
    if (hasWord(line[i], "join") || hasWord(line[i], "client")) _join = true;
  }
}

bool AnimWeb::setSsid(const char* s) { size_t l = strlen(s); if (!l || l > 32) return false; strcpy(_ssid, s); return true; }
bool AnimWeb::setPass(const char* p) { size_t l = strlen(p); if (l < 8 || l > 63) return false; strcpy(_pass, p); return true; }

bool AnimWeb::saveConfig(char* msg, size_t n) {
  char t[160];
  snprintf(t, sizeof t, "%s\n%s\n%s\n%s\n", _ssid, _pass, _auto ? "auto" : "manual", _join ? "join" : "ap");
  if (!_st._store.writeText("/wifi.txt", t)) { snprintf(msg, n, "%s", _st._store.lastError()); return false; }
  snprintf(msg, n, "saved /wifi.txt (%s)", _st._store.diskName());
  return true;
}

void AnimWeb::autostart() {
  reloadConfig();
  if (_auto) { char m[96]; begin(m, sizeof m); Serial.printf("[wifi] %s\n", m); }
}

bool AnimWeb::startScan(char* msg, size_t n) {
  if (_scan == SCAN_BUSY) { snprintf(msg, n, "scanning"); return true; }
  if (_on && _mode != JOINED) { snprintf(msg, n, "stop Wi-Fi first"); return false; }   // the radio is busy being the access point
  _scanRadioWasOff = !_on;
  _nScan = 0;
  if (WiFi.scanNetworks(true) != -1) { _scan = SCAN_FAIL; snprintf(msg, n, "scan failed"); if (_scanRadioWasOff) radioOff(); return false; }
  _scan = SCAN_BUSY; _scanT0 = millis();
  snprintf(msg, n, "scanning");
  return true;
}

void AnimWeb::pollScan() {
  int r = WiFi.scanComplete();
  if (r < 0 && millis() - _scanT0 < 12000) return;      // still busy (the driver gives up after ~10 s)
  _nScan = 0;
  for (int i = 0; i < r; ++i) {                           // one line per network name (strongest access point), hidden networks left out
    const char* s = WiFi.SSID(i); int rs = (int)WiFi.RSSI(i);
    if (!s || !*s || strlen(s) > 32) continue;
    int k = 0; while (k < _nScan && strcmp(_scanSsid[k], s)) ++k;
    if (k < _nScan) { if (rs > _scanRssi[k]) _scanRssi[k] = (int8_t)rs; continue; }
    if (_nScan < SCAN_MAX) { strcpy(_scanSsid[_nScan], s); _scanRssi[_nScan] = (int8_t)(rs < -127 ? -127 : rs); ++_nScan; }
    else {                                                // list full: replace the weakest if this one is stronger
      int w = 0; for (int j = 1; j < _nScan; ++j) if (_scanRssi[j] < _scanRssi[w]) w = j;
      if (rs > _scanRssi[w]) { strcpy(_scanSsid[w], s); _scanRssi[w] = (int8_t)rs; }
    }
  }
  for (int i = 1; i < _nScan; ++i) {                      // strongest first
    char s[33]; strcpy(s, _scanSsid[i]); int8_t v = _scanRssi[i]; int j = i - 1;
    while (j >= 0 && _scanRssi[j] < v) { strcpy(_scanSsid[j + 1], _scanSsid[j]); _scanRssi[j + 1] = _scanRssi[j]; --j; }
    strcpy(_scanSsid[j + 1], s); _scanRssi[j + 1] = v;
  }
  WiFi.scanDelete();
  if (_scanRadioWasOff && !_on) radioOff();      // radio back off, so begin() starts from scratch
  _scan = r < 0 ? SCAN_FAIL : SCAN_DONE;
}

bool AnimWeb::begin(char* msg, size_t n) {
  if (_on) { status(msg, n); return true; }
  if (_scan == SCAN_BUSY) { snprintf(msg, n, "scan still running"); return false; }
  if (!_cfgLoaded) reloadConfig();
  _mode = OFF;
  if (_join) {                                           // client of an existing network
    WiFi.mode(WIFI_STA);
    WiFi.setHostname("animstation");
#if defined(BOARD_ANIM_PICO2W)
    { char w[24]; snprintf(w, sizeof w, "join %.7s", _ssid); bootStage(w, 0); }
#endif
    WiFi.begin(_ssid, _pass);
    const int STEPS = JOIN_MS / 100;
    for (int i = 0; i < STEPS && WiFi.status() != WL_CONNECTED; ++i) {                // gives up after JOIN_MS, then falls back to the access point
      delay(100);
#if defined(BOARD_ANIM_PICO2W)
      if (i % 3 == 0) { char w[24]; snprintf(w, sizeof w, "join %.7s", _ssid); bootStage(w, i * 100 / STEPS); }   // progress bar on the OLED
#endif
    }
    if (WiFi.status() == WL_CONNECTED) _mode = JOINED;
    else { radioOff(); Serial.printf("[wifi] could not join '%s', starting the access point instead\n", _ssid); }
  }
  if (_mode == OFF) {
    const char* as = _join ? "AnimStation" : _ssid; const char* ap = _join ? "animation" : _pass;
    WiFi.mode(WIFI_AP);
    WiFi.softAPConfig(IPAddress(192, 168, 42, 1), IPAddress(192, 168, 42, 1), IPAddress(255, 255, 255, 0));
    if (!WiFi.softAP(as, ap)) { snprintf(msg, n, "could not start the access point"); return false; }
    _mode = _join ? AP_FALLBACK : AP;
  }
  routes();
  srv.begin();
  _on = true;
  status(msg, n);
  return true;
}

void AnimWeb::end() {
  if (!_on) return;
  srv.stop();
  if (_mode == JOINED) radioOff(); else { wiimote.radioDown(); WiFi.softAPdisconnect(true); }
  _on = false; _mode = OFF;
}

void AnimWeb::ip(char* out, size_t n) const {
  if (_mode == AP || _mode == AP_FALLBACK) snprintf(out, n, "%s", WiFi.softAPIP().toString().c_str());
  else if (_mode == JOINED && WiFi.status() == WL_CONNECTED) snprintf(out, n, "%s", WiFi.localIP().toString().c_str());
  else snprintf(out, n, "-");
}
int  AnimWeb::rssi() const { return _mode == JOINED && WiFi.status() == WL_CONNECTED ? (int)WiFi.RSSI() : 0; }
bool AnimWeb::linkUp() const { return _mode == AP || _mode == AP_FALLBACK || (_mode == JOINED && WiFi.status() == WL_CONNECTED); }

void AnimWeb::status(char* out, size_t n) const {
  char a[20]; ip(a, sizeof a);
  switch (_mode) {
    case AP:          snprintf(out, n, "access point '%s' (password '%s'), open http://%s/", _ssid, _pass, a); break;
    case AP_FALLBACK: snprintf(out, n, "could not join '%s': access point 'AnimStation' (password 'animation'), open http://%s/", _ssid, a); break;
    case JOINED:      snprintf(out, n, "joined '%s' (%s, %d dBm), open http://%s/ or http://animstation.local/", _ssid, linkUp() ? "up" : "connection lost", rssi(), a); break;
    default:          snprintf(out, n, "off; settings: %s '%s', autostart %s", _join ? "join" : "access point", _ssid, _auto ? "on" : "off");
  }
}

void AnimWeb::tick() {
  if (_scan == SCAN_BUSY) pollScan();
  if (_on) srv.handleClient();
}

void AnimWeb::routes() {
  static bool done = false; if (done) return; done = true;
  AnimStation& st = _st;

  srv.on("/", HTTP_GET, [&st]() {
    fs::FS* d = st._store.fs();
    if (d && d->exists("/www/index.html")) {
      File f = d->open("/www/index.html", "r");
      if (f) { srv.streamFile(f, "text/html"); f.close(); return; }
    }
    srv.sendHeader("Content-Encoding", "gzip");
    srv.sendHeader("Cache-Control", "no-cache");
    srv.send_P(200, "text/html", (PGM_P)WEB_PAGE_GZ, WEB_PAGE_GZ_LEN);
  });

  srv.on("/api/status", HTTP_GET, [&st]() {
    char nm[30]; size_t k = 0; for (const char* p = st._mapName; *p && k + 2 < sizeof nm; ++p) nm[k++] = (*p == '"' || *p == '\\') ? ' ' : *p; nm[k] = 0;
    char b[260];
    snprintf(b, sizeof b, "{\"connected\":true,\"port\":\"wifi\",\"info\":{\"proto\":1,\"on\":%d,\"name\":\"%s\",\"nodes\":%d,\"wires\":%d,\"watch\":1,\"hz\":15}}",
             st._mapOn ? 1 : 0, nm, st._map.nodeCount(), st._map.wireCount());
    json(200, b);
  });

  srv.on("/api/frame", HTTP_GET, [&st]() {
    size_t k = st.link().frame(jbuf, sizeof jbuf);
    if (!k) { srv.send(204); return; }
    jbuf[k] = 0; json(200, jbuf);
  });

  srv.on("/api/robot", HTTP_GET, [&st]() {
    static char rb[700]; size_t k = st.robotJson(rb, sizeof rb); rb[k] = 0; json(200, rb);
  });

  srv.on("/api/robot", HTTP_POST, [&st]() {
    char nm[24], m[60]; if (!jget(srv.arg("plain"), "name", nm, sizeof nm)) { jerr("need name"); return; }
    if (st.robotSelect(nm, m, sizeof m)) jok(m); else jerr(m);
  });

  srv.on("/api/graph", HTTP_GET, [&st]() {
    size_t len; const char* t = st.link().text(len);
    srv.sendHeader("Cache-Control", "no-store");
    if (!len) { srv.send(200, "application/json", "{\"graph\":null}"); return; }
    String body; body.reserve(len + 16);                    // one plain send(): no hand-made Content-Length / streaming
    body += "{\"graph\":"; body.concat(t, len); body += "}";
    srv.send(200, "application/json", body);
  });

  srv.on("/api/graph", HTTP_PUT, [&st]() {
    const String& b = srv.arg("plain");
    if (b.length() == 0 || b.length() >= Anim::MapLink::TXT) { jerr("graph is empty or larger than 8 kB"); return; }
    char m[96];
    if (st.mapLoadText(b.c_str(), b.length(), "upload", m, sizeof m)) { st._mapSrc = AnimStation::MapSrc::Wifi; jok(m); } else jerr(m);
  });

  srv.on("/api/set", HTTP_POST, [&st]() {
    const String& b = srv.arg("plain"); char id[16], v[16];
    if (!jget(b, "id", id, sizeof id) || !jget(b, "v", v, sizeof v)) { jerr("need id and v"); return; }
    if (st._map.setInput(id, (float)atof(v))) jok(); else jerr("no such knob or channel block");
  });

  srv.on("/api/param", HTTP_POST, [&st]() {
    const String& b = srv.arg("plain"); char id[16], key[16], v[24], m[80];
    if (!jget(b, "id", id, sizeof id) || !jget(b, "key", key, sizeof key) || !jget(b, "value", v, sizeof v)) { jerr("need id, key and value"); return; }
    if (st.link().setParam(id, key, v, m, sizeof m)) jok(); else jerr(m);
  });

  srv.on("/api/enable", HTTP_POST, [&st]() {
    const String& b = srv.arg("plain"); char v[8] = "true";
    jget(b, "on", v, sizeof v);
    bool on = strcmp(v, "false") && strcmp(v, "0");
    if (on && !st._map.active()) { jerr("no graph loaded"); return; }
    st.mapEnable(on); jok();
  });

  srv.on("/api/maps", HTTP_GET, [&st]() {
    static char names[16][24]; int n = st.mapList(names, 16);
    String s = "{\"maps\":[";
    for (int i = 0; i < n; ++i) { if (i) s += ","; s += "\""; s += names[i]; s += "\""; }
    s += "]}"; json(200, s.c_str());
  });

  srv.on("/api/maps/save", HTTP_POST, [&st]() {
    char nm[24], m[80]; if (!jget(srv.arg("plain"), "name", nm, sizeof nm) || !nameOk(nm)) { jerr("name: letters, digits, _ and - (max 20)"); return; }
    size_t len; const char* t = st.link().text(len); if (!len) { jerr("no graph to save"); return; }
    if (st.mapWriteFile(nm, t, m, sizeof m)) jok(m); else jerr(m);
  });

  srv.on("/api/maps/load", HTTP_POST, [&st]() {
    char nm[24], m[80]; if (!jget(srv.arg("plain"), "name", nm, sizeof nm) || !nameOk(nm)) { jerr("bad name"); return; }
    if (st.mapLoad(nm, m, sizeof m)) jok(m); else jerr(m);
  });

  // ---- control-panel profiles (/panels/*.map on the selected disk + the built-in ones)
  srv.on("/api/panels", HTTP_GET, [&st]() {
    auto clean = [](String& s, const char* p) { for (; *p; ++p) s += (*p == '"' || *p == '\\' || (uint8_t)*p < 32) ? ' ' : *p; };
    String s; s.reserve(2400);
    s += "{\"disk\":\""; s += st._store.diskName(); s += "\",\"locked\":";      // locked: flash cannot be written while a USB device is attached
    s += (st._store.disk() == Anim::Disk::Flash && usbHost.hasDevice() && !Anim::Store::forceFlashWrites) ? "true" : "false";
    s += ",\"usb\":["; bool first = true;
    for (int k = 0; k <= WiimoteHost::SLOT; ++k) if (st.devVid(k)) { char u[16]; snprintf(u, sizeof u, "%s\"%04x,%04x\"", first ? "" : ",", st.devVid(k), st.devPid(k)); s += u; first = false; }
    s += "],\"panels\":[";
    for (int i = 0; i < st._nProf; ++i) {
      char id[24]; st.panelId(i, id, sizeof id);
      if (i) s += ",";
      s += "{\"id\":\""; clean(s, id); s += "\",\"name\":\""; clean(s, st._prof[i].name);
      s += "\",\"builtin\":"; s += st._prof[i].builtin >= 0 ? "true" : "false";
      s += ",\"active\":"; s += (i == st._midiProf || i == st._hidProf) ? "true}" : "false}";
    }
    s += "]}"; json(200, s.c_str());
  });

  srv.on("/api/panel", HTTP_GET, [&st]() {
    size_t len = 0; const char* t = st.panelText(st.panelIndex(srv.arg("id").c_str()), len);
    if (!t) { jerr("no such profile, or it cannot be read"); return; }
    srv.sendHeader("Cache-Control", "no-store"); srv.send(200, "text/plain", t);
  });

  srv.on("/api/panel", HTTP_PUT, [&st]() {
    const String& nm = srv.arg("name"); const String& b = srv.arg("plain"); char m[96];
    if (!nameOk(nm.c_str()) || nm.length() > 19) { jerr("name: letters, digits, _ and - (max 19)"); return; }
    if (st.panelSave(nm.c_str(), b.c_str(), b.length(), m, sizeof m)) jok(m); else jerr(m);
  });

  srv.on("/api/panels/use", HTTP_POST, [&st]() {
    char id[24]; if (!jget(srv.arg("plain"), "id", id, sizeof id)) { jerr("need id"); return; }
    int i = st.panelIndex(id); if (i < 0) { jerr("no such profile"); return; }
    if (st.loadProfile(i)) jok(st._prof[i].name); else jerr("profile has no rules or cannot be read");
  });

  srv.on("/api/panels/delete", HTTP_POST, [&st]() {
    char id[24], m[96]; if (!jget(srv.arg("plain"), "id", id, sizeof id)) { jerr("need id"); return; }
    if (st.panelDelete(st.panelIndex(id), m, sizeof m)) jok(m); else jerr(m);
  });

  srv.onNotFound([]() { srv.send(404, "text/plain", "not found"); });
}
