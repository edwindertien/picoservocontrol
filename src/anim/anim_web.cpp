#include "anim_web.h"
#include <WiFi.h>
#include <WebServer.h>
#include <SD.h>
#include "anim_station.h"
#include "../app/web_page.h"

#if defined(BOARD_ANIM_PICO2W)
void bootStage(const char* what, int pct);            // main.cpp: full-screen status line (the join below blocks for up to 15 s)
#endif

namespace {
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

void AnimWeb::loadConfig(bool& autoFlag) {
  autoFlag = false; _join = false;
  if (!_st._store.mounted()) return;
  File f = SD.open("/wifi.txt", FILE_READ);
  if (!f) return;
  char line[4][70]; int n = 0; size_t k = 0; int c;
  while (n < 4 && (c = f.read()) >= 0) {
    if (c == '\n' || c == '\r') { if (k) { line[n][k] = 0; ++n; k = 0; } continue; }
    if (k + 1 < sizeof line[0]) line[n][k++] = (char)c;
  }
  if (k && n < 4) { line[n][k] = 0; ++n; }
  f.close();
  if (n >= 1 && strlen(line[0]) > 0 && strlen(line[0]) <= 32) strcpy(_ssid, line[0]);
  if (n >= 2 && strlen(line[1]) >= 8 && strlen(line[1]) <= 63) strcpy(_pass, line[1]);
  for (int i = 2; i < n; ++i) {                          // line 3 / 4 are flags; either order, "auto join" on one line works too
    if (hasWord(line[i], "auto")) autoFlag = true;
    if (hasWord(line[i], "join") || hasWord(line[i], "client")) _join = true;
  }
}

void AnimWeb::autostart() {
  bool a = false; loadConfig(a);
  if (a) { char m[96]; begin(m, sizeof m); Serial.printf("[wifi] %s\n", m); }
}

bool AnimWeb::begin(char* msg, size_t n) {
  if (_on) { status(msg, n); return true; }
  bool a; loadConfig(a);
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
    else { WiFi.disconnect(); Serial.printf("[wifi] could not join '%s', starting the access point instead\n", _ssid); }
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
  if (_mode == JOINED) WiFi.disconnect(); else WiFi.softAPdisconnect(true);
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
    default:          snprintf(out, n, "off");
  }
}

void AnimWeb::tick() { if (_on) srv.handleClient(); }

void AnimWeb::routes() {
  static bool done = false; if (done) return; done = true;
  AnimStation& st = _st;

  srv.on("/", HTTP_GET, [&st]() {
    if (st._store.mounted() && SD.exists("/www/index.html")) {
      File f = SD.open("/www/index.html", FILE_READ);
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

  srv.onNotFound([]() { srv.send(404, "text/plain", "not found"); });
}
