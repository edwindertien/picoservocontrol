#include "anim_map.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace Anim {
namespace {

constexpr float DT = 0.02f;                       // 50 Hz frame, same as the editor simulation and AnimStation::FRAME_MS
constexpr float PI_F = 3.14159265358979f;

inline float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
inline float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
inline float sm(float u) { return u * u * (3 - 2 * u); }

// ---------------------------------------------------------------- block table
const char* const O_LFO[]   = { "sine", "triangle", "saw", "square", nullptr };
const char* const O_CLAMP[] = { "off", "on", nullptr };
const char* const O_CURVE[] = { "ease-in", "ease-out", "ease-in-out", "s-curve", nullptr };
const char* const O_ELBOW[] = { "down", "up", nullptr };
const char* const O_TAKE[]  = { "wave", "reach and grab", "nod", nullptr };

struct PDef { const char* key; float def; const char* const* opts; };
struct TDef {
  const char* name; uint8_t nIn, nOut;
  const char* in[2]; const char* out[3]; float indef[2];
  uint8_t nP; PDef p[6];
};
enum T : uint8_t { KNOB, CHAN, LFO, CONST, BREATH, WANDER, SCALE, CURVE, SUM, SLEW, LOWPASS, FOLLOW, ANTIC, DELAY, FAN, SCRUB, IK2, OUTCH, SMOOTH, MORPH, SPRING, HOLD, NTYPES };

const TDef TT[NTYPES] = {
  /*KNOB*/   { "in.knob",       0, 1, {nullptr, nullptr}, {"out", nullptr, nullptr}, {0, 0}, 1, {{"value", .5f, nullptr}} },
  /*CHAN*/   { "in.chan",       0, 1, {nullptr, nullptr}, {"out", nullptr, nullptr}, {0, 0}, 2, {{"ch", 1, nullptr}, {"value", .5f, nullptr}} },
  /*LFO*/    { "in.lfo",        0, 1, {nullptr, nullptr}, {"out", nullptr, nullptr}, {0, 0}, 3, {{"hz", .4f, nullptr}, {"shape", 0, O_LFO}, {"depth", 1, nullptr}} },
  /*CONST*/  { "in.const",      0, 1, {nullptr, nullptr}, {"out", nullptr, nullptr}, {0, 0}, 1, {{"value", .5f, nullptr}} },
  /*BREATH*/ { "in.breath",     0, 1, {nullptr, nullptr}, {"out", nullptr, nullptr}, {0, 0}, 4, {{"rate", 14, nullptr}, {"depth", .5f, nullptr}, {"ratio", .4f, nullptr}, {"irregular", .15f, nullptr}} },
  /*WANDER*/ { "in.wander",     0, 1, {nullptr, nullptr}, {"out", nullptr, nullptr}, {0, 0}, 2, {{"period", 4, nullptr}, {"depth", .3f, nullptr}} },
  /*SCALE*/  { "fx.scale",      1, 1, {"in", nullptr}, {"out", nullptr, nullptr}, {0, 0}, 3, {{"gain", 1, nullptr}, {"offset", 0, nullptr}, {"clamp", 0, O_CLAMP}} },
  /*CURVE*/  { "fx.curve",      1, 1, {"in", nullptr}, {"out", nullptr, nullptr}, {0, 0}, 2, {{"shape", 2, O_CURVE}, {"amount", 1, nullptr}} },
  /*SUM*/    { "fx.sum",        2, 1, {"a", "b"}, {"out", nullptr, nullptr}, {0, 0}, 3, {{"ga", 1, nullptr}, {"gb", .5f, nullptr}, {"offset", 0, nullptr}} },
  /*SLEW*/   { "fx.slew",       1, 1, {"in", nullptr}, {"out", nullptr, nullptr}, {0, 0}, 1, {{"rate", 1.5f, nullptr}} },
  /*LOWPASS*/{ "fx.lowpass",    1, 1, {"in", nullptr}, {"out", nullptr, nullptr}, {0, 0}, 1, {{"tau", 120, nullptr}} },
  /*FOLLOW*/ { "fx.follow",     1, 1, {"in", nullptr}, {"out", nullptr, nullptr}, {0, 0}, 2, {{"freq", 2.2f, nullptr}, {"zeta", .35f, nullptr}} },
  /*ANTIC*/  { "fx.anticipate", 1, 1, {"in", nullptr}, {"out", nullptr, nullptr}, {0, 0}, 2, {{"lead", 160, nullptr}, {"amount", .35f, nullptr}} },
  /*DELAY*/  { "fx.delay",      1, 1, {"in", nullptr}, {"out", nullptr, nullptr}, {0, 0}, 1, {{"ms", 120, nullptr}} },
  /*FAN*/    { "map.fan",       1, 3, {"in", nullptr}, {"a", "b", "c"}, {0, 0}, 6, {{"ga", 1, nullptr}, {"oa", 0, nullptr}, {"gb", .6f, nullptr}, {"ob", .2f, nullptr}, {"gc", -1, nullptr}, {"oc", 1, nullptr}} },
  /*SCRUB*/  { "map.scrub",     1, 3, {"pos", nullptr}, {"a", "b", "c"}, {0, 0}, 1, {{"take", 1, O_TAKE}} },
  /*IK2*/    { "kin.ik2",       2, 2, {"x", "y"}, {"shoulder", "elbow", nullptr}, {.5f, .5f}, 3, {{"l1", 1, nullptr}, {"l2", 1, nullptr}, {"elbow", 0, O_ELBOW}} },
  /*OUTCH*/  { "out.ch",        1, 0, {"in", nullptr}, {nullptr, nullptr, nullptr}, {.5f, 0}, 3, {{"ch", 1, nullptr}, {"min", 0, nullptr}, {"max", 4095, nullptr}} },
  /*SMOOTH*/ { "fx.smooth",     2, 1, {"in", "on"}, {"out", nullptr, nullptr}, {0, 1}, 2, {{"tauon", 350, nullptr}, {"tauoff", 0, nullptr}} },
  /*MORPH*/  { "fx.morph",      2, 1, {"in", "sel"}, {"out", nullptr, nullptr}, {0, 0}, 5, {{"ga", 1, nullptr}, {"oa", 0, nullptr}, {"gb", -1, nullptr}, {"ob", 1, nullptr}, {"fade", 1, nullptr}} },
  /*SPRING*/ { "fx.spring",     2, 1, {"in", "on"}, {"out", nullptr, nullptr}, {0, 1}, 2, {{"freq", 1.2f, nullptr}, {"zeta", .3f, nullptr}} },
  /*HOLD*/   { "fx.hold",       2, 1, {"in", "on"}, {"out", nullptr, nullptr}, {0, 1}, 2, {{"start", .5f, nullptr}, {"fade", .3f, nullptr}} },
};
// in-port defaults of single-input blocks are 0 (the table leaves them 0) except out.ch (.5), as in the editor.

// ---------------------------------------------------------------- recorded take stand-ins (same maths as the editor)
struct TakeTab { float a[64], b[64], c[64]; };
TakeTab g_take[3];
bool g_takeInit = false;
void initTakes() {
  if (g_takeInit) return;
  g_takeInit = true;
  for (int i = 0; i < 64; ++i) {
    float u = i / 63.0f;
    // wave
    g_take[0].a[i] = .5f + .4f * sinf(6.283f * u);
    g_take[0].b[i] = .5f + .4f * sinf(6.283f * u + 1.2f);
    g_take[0].c[i] = .5f + .4f * sinf(6.283f * u + 2.4f);
    // reach and grab
    float r1 = sm(clamp01(u * 1.6f)), r2 = sm(clamp01((u - .75f) * 4));
    g_take[1].a[i] = .18f + .62f * r1 * (1 - r2 * .9f);
    g_take[1].b[i] = .55f - .38f * sm(clamp01(u * 1.5f)) + .3f * r2;
    g_take[1].c[i] = sm(clamp01((u - .55f) * 5)) * (1 - sm(clamp01((u - .9f) * 10)));
    // nod
    g_take[2].a[i] = .5f;
    g_take[2].b[i] = .5f - .25f * sinf(3.1416f * u * 2) * sinf(3.1416f * u);
    g_take[2].c[i] = .5f + .1f * sinf(6.283f * u * 3);
  }
}

// ---------------------------------------------------------------- tiny JSON reader (only what mapping.json needs)
struct Rd {
  const char* s; const char* e; char err[48];
  bool ok() const { return err[0] == 0; }
  void fail(const char* m) { if (!err[0]) snprintf(err, sizeof err, "%s", m); }
  void ws() { while (s < e && (*s == ' ' || *s == '\n' || *s == '\r' || *s == '\t')) ++s; }
  bool eat(char c) { ws(); if (s < e && *s == c) { ++s; return true; } return false; }
  bool peek(char c) { ws(); return s < e && *s == c; }
  bool str(char* out, size_t n) {                         // out may be null (skip); long strings are truncated
    ws(); if (s >= e || *s != '"') { fail("string expected"); return false; }
    ++s; size_t k = 0;
    while (s < e && *s != '"') {
      char c = *s++;
      if (c == '\\' && s < e) { c = *s++; if (c == 'n') c = '\n'; else if (c == 't') c = '\t'; }
      if (out && k + 1 < n) out[k++] = c;
    }
    if (s >= e) { fail("unterminated string"); return false; }
    ++s; if (out) out[k] = 0; return true;
  }
  bool num(float& v) {
    ws(); char b[24]; size_t k = 0;
    while (s < e && k < sizeof b - 1 && (*s == '-' || *s == '+' || *s == '.' || *s == 'e' || *s == 'E' || (*s >= '0' && *s <= '9'))) b[k++] = *s++;
    b[k] = 0; if (!k) { fail("number expected"); return false; }
    v = (float)atof(b); return true;
  }
  void skip() {                                           // any value
    ws(); if (s >= e) { fail("unexpected end"); return; }
    if (*s == '"') { str(nullptr, 0); return; }
    if (*s == '{' || *s == '[') {
      char open = *s, close = open == '{' ? '}' : ']'; int d = 0;
      while (s < e) { char c = *s; if (c == '"') { str(nullptr, 0); continue; } if (c == open) ++d; else if (c == close && --d == 0) { ++s; return; } ++s; }
      fail("unbalanced"); return;
    }
    while (s < e && *s != ',' && *s != '}' && *s != ']') ++s;   // number / true / false / null
  }
};

struct WireTmp { char a[28], b[28]; };
WireTmp g_wire[MapGraph::MAX_WIRES];
int8_t  g_srcNode[MapGraph::MAX_NODES][2];
int8_t  g_srcPort[MapGraph::MAX_NODES][2];

int findType(const char* name) { for (int i = 0; i < NTYPES; ++i) if (!strcmp(TT[i].name, name)) return i; return -1; }

bool parseBind(const char* t, uint8_t& kind, uint8_t& ch, uint8_t& num) {     // "cc 1", "cc 7 ch 3", "note 60", "axis 2", "btn 4"
  char w[8]; int n = 0, c = 0, k = 0;
  while (*t && *t != ' ' && k < 7) w[k++] = *t++;
  w[k] = 0;
  while (*t == ' ') ++t;
  if (!*t) return false;
  n = atoi(t);
  while (*t && *t != ' ') ++t;
  while (*t == ' ') ++t;
  if (!strncmp(t, "ch", 2)) { t += 2; while (*t == ' ') ++t; c = atoi(t); }
  if (!strcmp(w, "cc")) kind = MapGraph::CC; else if (!strcmp(w, "note")) kind = MapGraph::NOTE;
  else if (!strcmp(w, "axis")) kind = MapGraph::AXIS; else if (!strcmp(w, "btn")) kind = MapGraph::BTN; else return false;
  num = (uint8_t)n; ch = (uint8_t)c; return true;
}

} // namespace

// ---------------------------------------------------------------- public
void MapGraph::clearBank(Bank& b) {
  b.n = 0; b.nw = 0;
  for (int c = 0; c < MAX_CH; ++c) b.out[c] = OutCh();
}

void MapGraph::clear() {
  clearBank(_b[0]); clearBank(_b[1]); _cur = 0;
  for (int c = 0; c < MAX_CH; ++c) _chan[c] = .5f;
}

void MapGraph::resetBank(Bank& b) {
  for (int i = 0; i < b.n; ++i) {
    Node& n = b.nd[i];
    n.init = false; n.head = 0; n.cnt = 0; for (int k = 0; k < 4; ++k) n.s[k] = 0;
    n.rng = (uint32_t)(i + 1) * 0x9E3779B9u; if (!n.rng) n.rng = 1;
    if (n.type == KNOB || n.type == CHAN) n.inVal = n.p[TT[n.type].nP - 1];
  }
  for (int c = 0; c < MAX_CH; ++c) b.out[c].v = .5f;
}

void MapGraph::reset() { resetBank(_b[_cur]); }
void MapGraph::resetHolds() { Bank& b = _b[_cur]; for (int i = 0; i < b.n; ++i) if (b.nd[i].type == HOLD) b.nd[i].init = false; }

bool MapGraph::load(const char* json, size_t len, char* err, size_t errN) {
  initTakes();
  Bank& bk = _b[1 - _cur];
  clearBank(bk);
  Rd r{json, json + len, {0}};
  auto bad = [&](const char* m) { snprintf(err, errN, "%s", m); clearBank(bk); return false; };
  if (!r.eat('{')) return bad("not a JSON object");
  int nw = 0;
  while (r.ok() && !r.peek('}')) {
    char key[16]; if (!r.str(key, sizeof key)) break;
    if (!r.eat(':')) { r.fail("':' expected"); break; }
    if (!strcmp(key, "format")) { char f[20]; r.str(f, sizeof f); if (r.ok() && strcmp(f, "anim-mapping")) return bad("format must be anim-mapping"); }
    else if (!strcmp(key, "nodes")) {
      if (!r.eat('[')) { r.fail("nodes must be an array"); break; }
      while (r.ok() && !r.peek(']')) {
        if (bk.n >= MAX_NODES) return bad("too many blocks");
        Node& n = bk.nd[bk.n]; n = Node(); int type = -1;
        if (!r.eat('{')) { r.fail("block must be an object"); break; }
        while (r.ok() && !r.peek('}')) {
          char k2[8]; if (!r.str(k2, sizeof k2)) break; if (!r.eat(':')) { r.fail("':' expected"); break; }
          if (!strcmp(k2, "id")) r.str(n.id, sizeof n.id);
          else if (!strcmp(k2, "type")) {
            char t[16]; r.str(t, sizeof t); type = findType(t);
            if (r.ok() && type < 0) { snprintf(err, errN, "unknown block type %s", t); clearBank(bk); return false; }
            n.type = (uint8_t)type;
            for (int q = 0; q < TT[type].nP; ++q) n.p[q] = TT[type].p[q].def;
            for (int q = 0; q < TT[type].nIn; ++q) n.dflt[q] = TT[type].indef[q];
          } else if (!strcmp(k2, "p")) {
            if (type < 0) { r.fail("type must come before p"); break; }
            if (!r.eat('{')) { r.fail("p must be an object"); break; }
            while (r.ok() && !r.peek('}')) {
              char pk[12]; if (!r.str(pk, sizeof pk)) break; if (!r.eat(':')) { r.fail("':' expected"); break; }
              int pi = -1; for (int q = 0; q < TT[type].nP; ++q) if (!strcmp(TT[type].p[q].key, pk)) pi = q;
              if (type == KNOB && !strcmp(pk, "bind")) { char b[20]; r.str(b, sizeof b); parseBind(b, n.bindKind, n.bindCh, n.bindNum); }
              else if (pi < 0) r.skip();
              else if (TT[type].p[pi].opts) {
                char v[20]; if (r.str(v, sizeof v)) { int o = -1; for (int q = 0; TT[type].p[pi].opts[q]; ++q) if (!strcmp(TT[type].p[pi].opts[q], v)) o = q;
                  if (o < 0) { snprintf(err, errN, "bad option %s for %s", v, pk); clearBank(bk); return false; } n.p[pi] = (float)o; }
              } else r.num(n.p[pi]);
              if (!r.eat(',')) break;
            }
            if (!r.eat('}')) r.fail("'}' expected in p");
          } else r.skip();
          if (!r.eat(',')) break;
        }
        if (!r.eat('}')) r.fail("'}' expected");
        if (!r.ok()) break;
        if (type < 0) { r.fail("block without type"); break; }
        if (!n.id[0]) { r.fail("block without id"); break; }
        if (type == KNOB || type == CHAN) n.inVal = n.p[TT[type].nP - 1];
        for (int q = 0; q < bk.n; ++q) if (!strcmp(bk.nd[q].id, n.id)) { snprintf(err, errN, "duplicate id %s", n.id); clearBank(bk); return false; }
        n.rng = (uint32_t)(bk.n + 1) * 0x9E3779B9u; if (!n.rng) n.rng = 1;
        ++bk.n;
        if (!r.eat(',')) break;
      }
      if (!r.eat(']')) r.fail("']' expected");
    } else if (!strcmp(key, "wires")) {
      if (!r.eat('[')) { r.fail("wires must be an array"); break; }
      while (r.ok() && !r.peek(']')) {
        if (nw >= MAX_WIRES) return bad("too many wires");
        if (!r.eat('[')) { r.fail("wire must be [from,to]"); break; }
        r.str(g_wire[nw].a, sizeof g_wire[nw].a); if (!r.eat(',')) r.fail("',' expected"); r.str(g_wire[nw].b, sizeof g_wire[nw].b); if (!r.eat(']')) r.fail("']' expected");
        ++nw; if (!r.eat(',')) break;
      }
      if (!r.eat(']')) r.fail("']' expected");
    } else r.skip();
    if (!r.eat(',')) break;
  }
  if (r.ok() && !r.eat('}')) r.fail("'}' expected");
  if (!r.ok()) return bad(r.err);

  // ---- resolve wires
  for (int i = 0; i < bk.n; ++i) { g_srcNode[i][0] = g_srcNode[i][1] = -1; g_srcPort[i][0] = g_srcPort[i][1] = 0; }
  for (int w = 0; w < nw; ++w) {
    char* da = strchr(g_wire[w].a, '.'); char* db = strchr(g_wire[w].b, '.');
    if (!da || !db) return bad("wire needs id.port");
    *da++ = 0; *db++ = 0;
    int a = -1, b = -1; for (int i = 0; i < bk.n; ++i) { if (!strcmp(bk.nd[i].id, g_wire[w].a)) a = i; if (!strcmp(bk.nd[i].id, g_wire[w].b)) b = i; }
    if (a < 0 || b < 0) { snprintf(err, errN, "wire points at missing block"); clearBank(bk); return false; }
    int pa = -1, pb = -1;
    for (int k = 0; k < TT[bk.nd[a].type].nOut; ++k) if (!strcmp(TT[bk.nd[a].type].out[k], da)) pa = k;
    for (int k = 0; k < TT[bk.nd[b].type].nIn; ++k) if (!strcmp(TT[bk.nd[b].type].in[k], db)) pb = k;
    if (pa < 0 || pb < 0) { snprintf(err, errN, "bad port in wire %s.%s", g_wire[w].a, da); clearBank(bk); return false; }
    g_srcNode[b][pb] = (int8_t)a; g_srcPort[b][pb] = (int8_t)pa;            // a later wire to the same input replaces an earlier one
  }
  bk.nw = 0;
  for (int i = 0; i < bk.n; ++i) for (int k = 0; k < TT[bk.nd[i].type].nIn; ++k) if (g_srcNode[i][k] >= 0) {
    bk.nd[i].src[k] = &bk.nd[(int)g_srcNode[i][k]].out[(int)g_srcPort[i][k]]; ++bk.nw; }

  // ---- topological order (Kahn)
  int indeg[MAX_NODES]; uint8_t q[MAX_NODES]; int qh = 0, qt = 0, no = 0;
  for (int i = 0; i < bk.n; ++i) { indeg[i] = 0; for (int k = 0; k < 2; ++k) if (g_srcNode[i][k] >= 0) ++indeg[i]; }
  for (int i = 0; i < bk.n; ++i) if (!indeg[i]) q[qt++] = (uint8_t)i;
  while (qh < qt) {
    int a = q[qh++]; bk.ord[no++] = (uint8_t)a;
    for (int i = 0; i < bk.n; ++i) for (int k = 0; k < 2; ++k) if (g_srcNode[i][k] == a && --indeg[i] == 0) q[qt++] = (uint8_t)i;
  }
  if (no != bk.n) return bad("loop in graph");

  // ---- stage: blocks downstream of in.chan run after the engine mix
  for (int o = 0; o < bk.n; ++o) {
    int i = bk.ord[o]; Node& n = bk.nd[i]; n.late = (n.type == CHAN);
    for (int k = 0; k < 2; ++k) if (g_srcNode[i][k] >= 0 && bk.nd[(int)g_srcNode[i][k]].late) n.late = true;
  }

  // ---- delay memory + output table
  uint16_t off = 0;
  for (int o = 0; o < bk.n; ++o) {
    Node& n = bk.nd[bk.ord[o]];
    if (n.type == ANTIC || n.type == DELAY) {
      float ms = n.type == ANTIC ? n.p[0] : n.p[0];
      int k = (int)floorf(ms / 20.0f + .5f); if (n.type == ANTIC && k < 1) k = 1; if (k < 0) k = 0;
      if (off + k + 1 > POOL) return bad("delay memory exhausted");
      n.off = off; n.size = (uint16_t)(k + 1); off = (uint16_t)(off + n.size);
    }
    if (n.type == OUTCH) {
      int c = (int)n.p[0] - 1;
      if (c >= 0 && c < MAX_CH) { bk.out[c].used = true; bk.out[c].late = n.late; bk.out[c].mn = (int16_t)n.p[1]; bk.out[c].mx = (int16_t)n.p[2]; }
    }
  }
  resetBank(bk);
  const Bank& old = _b[_cur];                       // carry the input values over so a reload does not make knobs jump
  for (int i = 0; i < bk.n; ++i) if (bk.nd[i].type == KNOB || bk.nd[i].type == CHAN)
    for (int j = 0; j < old.n; ++j) if (old.nd[j].type == bk.nd[i].type && !strcmp(old.nd[j].id, bk.nd[i].id)) { bk.nd[i].inVal = old.nd[j].inVal; break; }
  _cur = (uint8_t)(1 - _cur);
  err[0] = 0;
  return true;
}

void MapGraph::feedControl(uint8_t kind, uint8_t ch, uint8_t num, float v) {
  Bank& b = _b[_cur];
  for (int i = 0; i < b.n; ++i) {
    Node& n = b.nd[i];
    if (n.type == KNOB && n.bindKind == kind && n.bindNum == num && (n.bindCh == 0 || ch == 0 || n.bindCh == ch)) n.inVal = clamp01(v);
  }
}
bool MapGraph::knobValue(uint8_t kind, uint8_t num, float& v) const {
  const Bank& b = _b[_cur];
  for (int i = 0; i < b.n; ++i) { const Node& n = b.nd[i]; if (n.type == KNOB && n.bindKind == kind && n.bindNum == num) { v = n.inVal; return true; } }
  return false;
}
bool MapGraph::setInput(const char* id, float v) {
  Bank& b = _b[_cur];
  for (int i = 0; i < b.n; ++i) if (!strcmp(b.nd[i].id, id) && (b.nd[i].type == KNOB || b.nd[i].type == CHAN)) {
    b.nd[i].inVal = v;
    if (b.nd[i].type == CHAN) setChan((int)b.nd[i].p[0] - 1, v);        // tests / CLI: stands in for the engine output
    return true;
  }
  return false;
}
bool MapGraph::setParam(const char* id, const char* key, const char* value, char* err, size_t errN) {
  Bank& b = _b[_cur];
  for (int i = 0; i < b.n; ++i) {
    Node& n = b.nd[i];
    if (strcmp(n.id, id)) continue;
    const TDef& d = TT[n.type];
    int pi = -1; for (int q = 0; q < d.nP; ++q) if (!strcmp(d.p[q].key, key)) pi = q;
    if (pi < 0) { snprintf(err, errN, "%s has no parameter %s", d.name, key); return false; }
    if ((n.type == ANTIC && pi == 0) || (n.type == DELAY && pi == 0) || n.type == OUTCH) { snprintf(err, errN, "%s.%s needs a full upload", d.name, key); return false; }
    if (d.p[pi].opts) {
      int o = -1; for (int q = 0; d.p[pi].opts[q]; ++q) if (!strcmp(d.p[pi].opts[q], value)) o = q;
      if (o < 0) { snprintf(err, errN, "bad option %s", value); return false; }
      n.p[pi] = (float)o;
    } else n.p[pi] = (float)atof(value);
    return true;
  }
  snprintf(err, errN, "no block %s", id); return false;
}

void MapGraph::setChan(int c, float v) { if (c >= 0 && c < MAX_CH) _chan[c] = v; }
int MapGraph::ticks(int c) const {
  const OutCh& o = _b[_cur].out[c]; float v = o.mn + clamp01(o.v) * (o.mx - o.mn);
  return (int)floorf(v + .5f);
}
const char* MapGraph::nodeId(int i) const {
  const Bank& b = _b[_cur]; return i >= 0 && i < b.n ? b.nd[i].id : ""; }
const char* MapGraph::nodeType(int i) const {
  const Bank& b = _b[_cur]; return i >= 0 && i < b.n ? TT[b.nd[i].type].name : ""; }
bool MapGraph::nodeLate(int i) const {
  const Bank& b = _b[_cur]; return i >= 0 && i < b.n && b.nd[i].late; }
int MapGraph::nodeOuts(int i, float* v, int max) const {
  const Bank& b = _b[_cur];
  if (i < 0 || i >= b.n) return 0;
  int k = TT[b.nd[i].type].nOut; if (k > max) k = max;
  for (int j = 0; j < k; ++j) v[j] = b.nd[i].out[j];
  return k;
}

// ---------------------------------------------------------------- evaluation
float MapGraph::rnd(Node& n) {
  uint32_t x = n.rng; x ^= x << 13; x ^= x >> 17; x ^= x << 5; n.rng = x;
  return (float)((double)x / 4294967296.0);
}

void MapGraph::step(bool late) {
  Bank& b = _b[_cur];
  for (int o = 0; o < b.n; ++o) { Node& n = b.nd[b.ord[o]]; if (n.late == late) evalNode(b, n); }
}

void MapGraph::evalNode(Bank& b, Node& n) {
  const TDef& d = TT[n.type];
  float x0 = n.src[0] ? *n.src[0] : n.dflt[0];
  float x1 = n.src[1] ? *n.src[1] : n.dflt[1];
  const float* p = n.p;
  switch ((T)n.type) {
    case KNOB:  n.out[0] = n.inVal; break;
    case CHAN: { int c = (int)p[0] - 1; n.out[0] = (c >= 0 && c < MAX_CH) ? _chan[c] : .5f; break; }
    case CONST: n.out[0] = p[0]; break;
    case LFO: {
      n.s[0] = fmodf(n.s[0] + p[0] * DT, 1.0f); float u = n.s[0], w;
      int sh = (int)p[1];
      w = sh == 0 ? .5f + .5f * sinf(6.2832f * u) : sh == 1 ? 1 - fabsf(2 * u - 1) : sh == 2 ? u : (u < .5f ? 1.0f : 0.0f);
      n.out[0] = .5f + (w - .5f) * p[2]; break;
    }
    case BREATH: {
      float irr = p[3];
      auto cyc = [&]() { return (60.0f / p[0]) * (1 + irr * (2 * rnd(n) - 1) * .5f); };
      auto amp = [&]() { return 1 - irr * .6f * rnd(n); };
      if (!n.init) { n.init = true; n.s[0] = 0; n.s[1] = cyc(); n.s[2] = amp(); }
      n.s[0] += DT / n.s[1];
      if (n.s[0] >= 1) { n.s[0] -= 1; n.s[1] = cyc(); n.s[2] = amp(); }
      float u = n.s[0], r = clampf(p[2], .1f, .9f);
      float v = u < r ? sm(u / r) : 1 - sm((u - r) / (1 - r));
      n.out[0] = .5f + (v - .5f) * p[1] * n.s[2]; break;
    }
    case WANDER: {
      float per = p[0];
      if (!n.init) { n.init = true; n.s[0] = 0; n.s[1] = .5f; n.s[2] = rnd(n); n.s[3] = per * (.6f + .8f * rnd(n)); }
      n.s[0] += DT; if (n.s[0] >= n.s[3]) { n.s[0] = 0; n.s[2] = rnd(n); n.s[3] = per * (.6f + .8f * rnd(n)); }
      float a = DT / (.35f * per + DT); n.s[1] += a * (n.s[2] - n.s[1]);
      n.out[0] = .5f + (n.s[1] - .5f) * p[1]; break;
    }
    case SCALE: { float v = x0 * p[0] + p[1]; n.out[0] = (int)p[2] == 1 ? clamp01(v) : v; break; }
    case CURVE: {
      float u = clamp01(x0), c; int sh = (int)p[0];
      c = sh == 0 ? u * u : sh == 1 ? 1 - (1 - u) * (1 - u) : sh == 2 ? (u < .5f ? 2 * u * u : 1 - 2 * (1 - u) * (1 - u)) : sm(u);
      n.out[0] = u + (c - u) * p[1]; break;
    }
    case SUM:   n.out[0] = x0 * p[0] + x1 * p[1] + p[2]; break;
    case SLEW:  { if (!n.init) { n.init = true; n.s[0] = x0; } float dd = p[0] * DT; n.s[0] += clampf(x0 - n.s[0], -dd, dd); n.out[0] = n.s[0]; break; }
    case LOWPASS: { if (!n.init) { n.init = true; n.s[0] = x0; } float a = DT / (p[0] / 1000.0f + DT); n.s[0] += a * (x0 - n.s[0]); n.out[0] = n.s[0]; break; }
    case SMOOTH: {                                        // two low-passes in a row; the time constant glides, so switching never jumps
      float want = p[x1 > .5f ? 0 : 1] / 1000.0f;
      if (!n.init) { n.init = true; n.s[0] = n.s[1] = x0; n.s[2] = want; }
      n.s[2] += DT / (.3f + DT) * (want - n.s[2]); if (fabsf(want - n.s[2]) < .002f) n.s[2] = want;
      float a = DT / (n.s[2] / 2 + DT); n.s[0] += a * (x0 - n.s[0]); n.s[1] += a * (n.s[0] - n.s[1]); n.out[0] = n.s[1]; break;
    }
    case MORPH: {                                         // scale A or scale B, faded over 'fade' seconds
      float want = x1 > .5f ? 1.0f : 0.0f;
      if (!n.init) { n.init = true; n.s[0] = want; }
      float dd = DT / (p[4] > DT ? p[4] : DT); n.s[0] += clampf(want - n.s[0], -dd, dd);
      float va = clamp01(x0 * p[0] + p[1]), vb = clamp01(x0 * p[2] + p[3]); n.out[0] = va + (vb - va) * sm(n.s[0]); break;
    }
    case SPRING: {                                        // off: straight through; on: the spring of FOLLOW.  The spring always runs, so fading over does not jump
      float want = x1 > .5f ? 1.0f : 0.0f;
      if (!n.init) { n.init = true; n.s[0] = x0; n.s[1] = 0; n.s[2] = want; }
      float w = 6.2832f * p[0], h = DT / 4;
      for (int k = 0; k < 4; ++k) { float a = w * w * (x0 - n.s[0]) - 2 * p[1] * w * n.s[1]; n.s[1] += a * h; n.s[0] += n.s[1] * h; }
      n.s[2] += clampf(want - n.s[2], -DT / .3f, DT / .3f); n.out[0] = x0 + (n.s[0] - x0) * n.s[2]; break;
    }
    case HOLD: {                                          // on: follow the input (glides there in 'fade' seconds); off: stand still
      const bool on = x1 > .5f;
      if (!n.init) { n.init = true; n.s[0] = p[0]; n.s[3] = 0; }
      if (on) {
        if (n.s[3] < .5f) { n.s[1] = 0; n.s[2] = n.s[0]; }   // just switched on: s2 = where the glide starts, s1 = progress
        n.s[1] = clamp01(n.s[1] + DT / (p[1] > DT ? p[1] : DT)); n.s[0] = n.s[2] + (x0 - n.s[2]) * sm(n.s[1]);
      }
      n.s[3] = on ? 1.0f : 0.0f; n.out[0] = n.s[0]; break;
    }
    case FOLLOW: {
      if (!n.init) { n.init = true; n.s[0] = x0; n.s[1] = 0; }
      float w = 6.2832f * p[0], h = DT / 4;
      for (int k = 0; k < 4; ++k) { float a = w * w * (x0 - n.s[0]) - 2 * p[1] * w * n.s[1]; n.s[1] += a * h; n.s[0] += n.s[1] * h; }
      n.out[0] = n.s[0]; break;
    }
    case ANTIC: case DELAY: {
      float* buf = b.pool + n.off;
      buf[n.head] = x0; n.head = (uint16_t)((n.head + 1) % n.size); if (n.cnt < n.size) ++n.cnt;
      float dl = buf[(n.head + n.size - n.cnt) % n.size];                     // oldest of the last `size` samples
      n.out[0] = n.type == DELAY ? dl : dl - p[1] * (x0 - dl); break;
    }
    case FAN: n.out[0] = x0 * p[0] + p[1]; n.out[1] = x0 * p[2] + p[3]; n.out[2] = x0 * p[4] + p[5]; break;
    case SCRUB: {
      const TakeTab& t = g_take[(int)p[0] < 3 ? (int)p[0] : 0];
      float x = clamp01(x0) * 63; int k = (int)x; if (k > 62) k = 62; float u = x - k;
      n.out[0] = t.a[k] + (t.a[k + 1] - t.a[k]) * u; n.out[1] = t.b[k] + (t.b[k + 1] - t.b[k]) * u; n.out[2] = t.c[k] + (t.c[k + 1] - t.c[k]) * u; break;
    }
    case IK2: {
      float a = p[0], b = p[1], R = a + b;
      float px = (x0 * 2 - 1) * R, py = x1 * R, r = hypotf(px, py); if (r < 1e-6f) r = 1e-6f;
      float rc = clampf(r, fabsf(a - b) + .01f, R - .01f); px *= rc / r; py *= rc / r; r = rc;
      float c2 = clampf((r * r - a * a - b * b) / (2 * a * b), -1, 1);
      float t2 = acosf(c2) * ((int)p[2] == 0 ? -1.0f : 1.0f);
      float t1 = atan2f(py, px) - atan2f(b * sinf(t2), a + b * cosf(t2));
      n.out[0] = clamp01((t1 + PI_F / 2) / (2 * PI_F)); n.out[1] = clamp01((t2 + PI_F) / (2 * PI_F)); break;
    }
    case OUTCH: { int c = (int)p[0] - 1; if (c >= 0 && c < MAX_CH) b.out[c].v = clamp01(x0); break; }
    default: break;
  }
  (void)d;
}

} // namespace Anim
