#include "anim_map_link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace Anim {
namespace {
// JSON-escape into dst (always terminated); returns dst
char* jesc(char* dst, size_t cap, const char* s) {
  size_t k = 0;
  for (; *s && k + 7 < cap; ++s) {
    unsigned char c = (unsigned char)*s;
    if (c == '"' || c == '\\') { dst[k++] = '\\'; dst[k++] = (char)c; }
    else if (c < 32) { dst[k++] = ' '; }
    else dst[k++] = (char)c;
  }
  dst[k] = 0; return dst;
}
bool okName(const char* n) {
  size_t l = strlen(n); if (!l || l > 20) return false;
  for (size_t i = 0; i < l; ++i) { char c = n[i]; if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false; }
  return true;
}
} // namespace

void MapLink::say(const char* s) { _out(s, strlen(s)); }

void MapLink::ok(const char* msg) {
  char e[96], b[160];
  if (msg) snprintf(b, sizeof b, "@{\"ok\":true,\"msg\":\"%s\"}\r\n", jesc(e, sizeof e, msg));
  else snprintf(b, sizeof b, "@{\"ok\":true}\r\n");
  say(b);
}
void MapLink::err(const char* msg) {
  char e[96], b[160];
  snprintf(b, sizeof b, "@{\"ok\":false,\"err\":\"%s\"}\r\n", jesc(e, sizeof e, msg));
  say(b);
}

void MapLink::remember(const char* json, size_t len) {
  if (len >= TXT) len = TXT - 1;
  if (json != _txt) memcpy(_txt, json, len);
  _txt[len] = 0; _txtLen = len;
}

bool MapLink::handle(int argc, char** argv) {
  if (argc < 2) return false;
  const char* s = argv[1];
  char m[96];

  if (!strcmp(s, "info")) {
    char nm[32], b[220]; jesc(nm, sizeof nm, _h.mapName());
    snprintf(b, sizeof b, "@{\"proto\":1,\"on\":%d,\"name\":\"%s\",\"nodes\":%d,\"wires\":%d,\"watch\":%d,\"hz\":%u}\r\n",
             _h.mapEnabled() ? 1 : 0, nm, _h.graph().nodeCount(), _h.graph().wireCount(), _watch ? 1 : 0, (unsigned)_hz);
    say(b); return true;
  }
  if (!strcmp(s, "put")) {
    if (argc < 3) { err("usage: map put <nbytes>"); return true; }
    long n = atol(argv[2]);
    if (n <= 0 || (size_t)n >= TXT) { err("size must be 1..8191 bytes"); return true; }
    _rawLeft = (size_t)n; _inLen = 0; _rawT = _h.nowMs(); return true;
  }
  if (!strcmp(s, "get")) {
    if (!_txtLen) { say("@{\"graph\":null}\r\n"); return true; }
    say("@{\"graph\":");
    char chunk[200]; size_t k = 0;
    for (size_t i = 0; i < _txtLen; ++i) {
      char c = _txt[i]; chunk[k++] = (c == '\n' || c == '\r' || c == '\t') ? ' ' : c;      // one line: newlines are only ever whitespace between tokens
      if (k == sizeof chunk) { _out(chunk, k); k = 0; }
    }
    if (k) _out(chunk, k);
    say("}\r\n"); return true;
  }
  if (!strcmp(s, "watch")) {
    if (argc >= 3 && !strcmp(argv[2], "off")) { _watch = false; ok(); return true; }
    if (argc >= 3 && !strcmp(argv[2], "on")) {
      long hz = argc >= 4 ? atol(argv[3]) : 20; if (hz < 1) hz = 1; if (hz > 50) hz = 50;
      _hz = (uint16_t)hz; _watch = true; _lastW = 0; ok(); return true;
    }
    err("usage: map watch on [hz] | off"); return true;
  }
  if (!strcmp(s, "param")) {
    if (argc < 5) { err("usage: map param <id> <key> <value>"); return true; }
    if (setParam(argv[2], argv[3], argv[4], m, sizeof m)) ok(); else err(m);
    return true;
  }
  if (!strcmp(s, "set")) {
    if (argc < 4) { err("usage: map set <id> <0..1>"); return true; }
    if (_h.graph().setInput(argv[2], (float)atof(argv[3]))) ok(); else err("no such knob or channel block");
    return true;
  }
  if (!strcmp(s, "robot")) {
    if (argc >= 3) { if (!_h.robotSelect(argv[2], m, sizeof m)) { err(m); return true; } }
    static char rb[700]; size_t k = _h.robotJson(rb, sizeof rb);
    char* b = _line; size_t n = snprintf(b, sizeof _line, "@{\"robot\":%.*s}\r\n", (int)k, rb); (void)n; say(b); return true;
  }
  if (!strcmp(s, "on"))  { if (!_h.graph().active()) err("no graph loaded"); else { _h.mapSetEnabled(true); ok("mapping on"); } return true; }
  if (!strcmp(s, "off")) { _h.mapSetEnabled(false); ok("mapping off"); return true; }
  if (!strcmp(s, "load")) {
    if (argc < 3) { err("usage: map load <name>"); return true; }
    if (_h.mapLoadFile(argv[2], m, sizeof m)) ok(m); else err(m);
    return true;
  }
  if (!strcmp(s, "save")) {
    if (argc < 3 || !okName(argv[2])) { err("name: letters, digits, _ and - (max 20)"); return true; }
    if (!_txtLen) { err("no graph to save"); return true; }
    if (_h.mapWriteFile(argv[2], _txt, m, sizeof m)) ok(m); else err(m);
    return true;
  }
  if (!strcmp(s, "ls")) {
    static char names[16][24]; int n = _h.mapList(names, 16);
    char b[560]; size_t k = 0; k += snprintf(b + k, sizeof b - k, "@{\"maps\":[");
    for (int i = 0; i < n && k + 40 < sizeof b; ++i) { char e[48]; k += snprintf(b + k, sizeof b - k, "%s\"%s\"", i ? "," : "", jesc(e, sizeof e, names[i])); }
    snprintf(b + k, sizeof b - k, "]}\r\n"); say(b); return true;
  }
  return false;                                   // list / show / demo / status: human-readable commands of the CLI
}

// Edit the number / string of one parameter inside the remembered graph text, so 'map get' and 'map save' return what is running.
// Works on the compact or pretty-printed JSON the editor produces; a text it cannot parse is left as it was.
void MapLink::patchText(const char* id, const char* key, const char* value) {
  auto ws = [&](size_t& i) { while (i < _txtLen && (_txt[i] == ' ' || _txt[i] == '\n' || _txt[i] == '\r' || _txt[i] == '\t')) ++i; };
  auto keyAt = [&](size_t i, const char* k) {              // "k" at i ?  -> index after the closing quote, else 0
    size_t l = strlen(k); if (i + l + 2 > _txtLen || _txt[i] != '"' || strncmp(_txt + i + 1, k, l) || _txt[i + l + 1] != '"') return (size_t)0;
    return i + l + 2; };
  size_t at = 0;
  for (size_t i = 0; i < _txtLen && !at; ++i) {              // node: "id" : "<id>"
    size_t j = keyAt(i, "id"); if (!j) continue;
    ws(j); if (j >= _txtLen || _txt[j] != ':') continue; ++j; ws(j);
    size_t l = strlen(id); if (j + l + 2 <= _txtLen && _txt[j] == '"' && !strncmp(_txt + j + 1, id, l) && _txt[j + l + 1] == '"') at = j + l + 2;
  }
  if (!at) return;
  size_t pp = 0;                                             // its "p" : {
  for (size_t i = at; i < _txtLen && !pp; ++i) {
    if (keyAt(i, "id")) return;                              // ran into the next node without finding "p"
    size_t j = keyAt(i, "p"); if (!j) continue;
    ws(j); if (j >= _txtLen || _txt[j] != ':') continue; ++j; ws(j);
    if (j < _txtLen && _txt[j] == '{') pp = j + 1;
  }
  if (!pp) return;
  size_t vs = 0, ve = 0; bool quoted = false;
  for (size_t i = pp; i < _txtLen && _txt[i] != '}'; ++i) {
    size_t j = keyAt(i, key); if (!j) continue;
    ws(j); if (j >= _txtLen || _txt[j] != ':') continue; ++j; ws(j);
    vs = j; quoted = _txt[j] == '"';
    ve = j + (quoted ? 1 : 0); while (ve < _txtLen && (quoted ? _txt[ve] != '"' : (_txt[ve] != ',' && _txt[ve] != '}' && _txt[ve] != ' ' && _txt[ve] != '\n'))) ++ve;
    if (quoted) ++ve;
    break;
  }
  char nv[48]; char* num_end = nullptr; strtod(value, &num_end);
  bool isNum = num_end && *num_end == 0 && *value;
  if (!vs) {                                                 // key not present yet: insert it first in "p"
    snprintf(nv, sizeof nv, isNum ? "\"%s\":%s" : "\"%s\":\"%s\"", key, value);
    size_t ins = pp; ws(ins); bool empty = ins < _txtLen && _txt[ins] == '}';
    char tmp[64]; size_t k = snprintf(tmp, sizeof tmp, "%s%s", nv, empty ? "" : ",");
    if (_txtLen + k >= TXT) return;
    memmove(_txt + pp + k, _txt + pp, _txtLen - pp + 1); memcpy(_txt + pp, tmp, k); _txtLen += k; return;
  }
  if (quoted || !isNum) snprintf(nv, sizeof nv, "\"%s\"", value); else snprintf(nv, sizeof nv, "%s", value);
  size_t nl = strlen(nv), ol = ve - vs;
  if (_txtLen + nl - ol >= TXT) return;
  memmove(_txt + vs + nl, _txt + ve, _txtLen - ve + 1); memcpy(_txt + vs, nv, nl); _txtLen = _txtLen + nl - ol;
}

bool MapLink::setParam(const char* id, const char* key, const char* value, char* msg, size_t n) {
  if (!_h.graph().setParam(id, key, value, msg, n)) return false;
  patchText(id, key, value); return true;
}

void MapLink::rawByte(uint8_t c) {
  if (!_rawLeft) return;
  _in[_inLen++] = (char)c; --_rawLeft; _rawT = _h.nowMs();
  if (_rawLeft) return;
  _in[_inLen] = 0;
  char m[96];
  if (_h.mapApply(_in, _inLen, "upload", m, sizeof m)) ok(m); else err(m);
}

void MapLink::poll() {
  uint32_t now = _h.nowMs();
  if (_rawLeft && now - _rawT > 3000) {
    char b[96]; snprintf(b, sizeof b, "upload timeout: got %u of %u bytes", (unsigned)_inLen, (unsigned)(_inLen + _rawLeft));
    _rawLeft = 0; err(b);
  }
  if (_watch && now - _lastW >= 1000u / _hz) { _lastW = now; emitWatch(); }
}

size_t MapLink::frame(char* line, size_t lineCap) {
  MapGraph& g = _h.graph();
  size_t k = 0, cap = lineCap - 4;
  k += snprintf(line + k, cap - k, "{\"w\":1,\"t\":%lu,\"on\":%d,\"n\":{", (unsigned long)_h.nowMs(), _h.mapEnabled() ? 1 : 0);
  bool first = true;
  for (int i = 0; i < g.nodeCount(); ++i) {
    float v[3]; int n = g.nodeOuts(i, v, 3); if (!n) continue;
    char e[24];
    k += snprintf(line + k, cap - k, "%s\"%s\":[", first ? "" : ",", jesc(e, sizeof e, g.nodeId(i)));
    for (int j = 0; j < n; ++j) k += snprintf(line + k, cap - k, "%s%.4f", j ? "," : "", (double)v[j]);
    if (k < cap) line[k++] = ']';
    first = false;
    if (k + 80 > cap) return 0;                   // would not fit: skip this frame
  }
  k += snprintf(line + k, cap - k, "},\"c\":[");
  for (int c = 0; c < MapGraph::MAX_CH; ++c) {
    if (g.used(c)) k += snprintf(line + k, cap - k, "%s%.4f", c ? "," : "", (double)g.value01(c));
    else k += snprintf(line + k, cap - k, "%snull", c ? "," : "");
  }
  k += snprintf(line + k, cap - k, "],\"o\":[");
  for (int c = 0; c < MapGraph::MAX_CH; ++c) k += snprintf(line + k, cap - k, "%s%.3f", c ? "," : "", (double)_h.mapOut(c));
  k += snprintf(line + k, cap - k, "]}");
  return k >= cap ? 0 : k;
}

void MapLink::emitWatch() {
  _line[0] = '@';
  size_t k = frame(_line + 1, sizeof _line - 3);
  if (!k) return;
  k += 1; _line[k++] = '\r'; _line[k++] = '\n';
  if (_space && _space() < k) return;             // USB buffer full: drop the frame instead of blocking the main loop
  _out(_line, k);
}

} // namespace Anim
