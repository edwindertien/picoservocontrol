#include "anim_take.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

namespace Anim {

const char* fmtExt(Fmt f) { return f == Fmt::Mid ? ".mid" : ".csv"; }

void sortEvents(Take& t) {                       // insertion sort: data is nearly sorted already
  for (int i = 1; i < t.n; ++i) {
    Ev x = t.ev[i]; int j = i - 1;
    while (j >= 0 && t.ev[j].t > x.t) { t.ev[j + 1] = t.ev[j]; --j; }
    t.ev[j + 1] = x;
  }
}

static bool addEv(Take& t, uint32_t ms, int ch, int v) {
  if (ch < 0 || ch >= CH || ms > MAX_LEN_MS) return false;
  if (t.n >= MAX_EV) return false;
  if (v < 0) v = 0;
  if (v > VMAX) v = VMAX;
  t.ev[t.n++] = Ev{ms, (uint8_t)ch, (uint16_t)v};
  return true;
}

// ------------------------------------------------------------------ CSV ----
bool parseCsv(ByteSource& in, Take& t) {
  t.n = 0; t.lenMs = 0; t.fmt = Fmt::Csv;
  bool lenSeen = false, any = false;
  uint32_t range = 127;                          // legacy v1 files have no "range," line
  char line[96];
  for (;;) {
    int n = 0, c;
    while ((c = in.read()) >= 0 && c != '\n') { if (c != '\r' && n < (int)sizeof(line) - 1) line[n++] = (char)c; }
    line[n] = 0;
    if (n > 0 && line[0] != '#') {
      if (line[0] >= '0' && line[0] <= '9') {
        unsigned long ms; int ch, v;
        if (sscanf(line, "%lu,%d,%d", &ms, &ch, &v) == 3) {
          if (t.n < MAX_EV && ch >= 1 && ch <= CH && ms <= MAX_LEN_MS)        // keep the raw value, scale after the loop
            { t.ev[t.n++] = Ev{(uint32_t)ms, (uint8_t)(ch - 1), (uint16_t)(v < 0 ? 0 : v > 65535 ? 65535 : v)}; any = true; }
        }
      } else if (!strncmp(line, "length_ms,", 10)) { t.lenMs = (uint32_t)strtoul(line + 10, nullptr, 10); lenSeen = true; }
      else if (!strncmp(line, "range,", 6))   { range = (uint32_t)strtoul(line + 6, nullptr, 10); if (range < 1) range = 127; }
      else if (!strncmp(line, "name,", 5) && t.name[0] == 0) { strncpy(t.name, line + 5, NAME_LEN); t.name[NAME_LEN] = 0; }
    }
    if (c < 0) break;
  }
  if (range != VMAX)
    for (int i = 0; i < t.n; ++i) { uint32_t v = ((uint32_t)t.ev[i].v * VMAX + range / 2) / range; t.ev[i].v = (uint16_t)(v > VMAX ? VMAX : v); }
  sortEvents(t);
  if (t.n && (!lenSeen || t.ev[t.n - 1].t > t.lenMs)) t.lenMs = t.ev[t.n - 1].t;
  if (t.lenMs > MAX_LEN_MS) t.lenMs = MAX_LEN_MS;
  return any || lenSeen;
}

void writeCsv(ByteSink& out, const Take& t) {
  char b[96]; int n;
  auto put = [&](const char* s, int len) { out.write((const uint8_t*)s, (size_t)len); };
  n = snprintf(b, sizeof b, "# animation-station v2\nname,%s\nchannels,%d\nrange,%d\nlength_ms,%lu\nt_ms,ch,value\n",
               t.name, CH, (int)VMAX, (unsigned long)t.lenMs);
  put(b, n);
  for (int i = 0; i < t.n; ++i) {
    n = snprintf(b, sizeof b, "%lu,%d,%d\n", (unsigned long)t.ev[i].t, t.ev[i].ch + 1, (int)t.ev[i].v);
    put(b, n);
  }
}

// ------------------------------------------------------------------ MIDI ---
namespace {
struct Rd {                       // bounded reader
  ByteSource& s; uint32_t left; bool eof = false;
  Rd(ByteSource& src, uint32_t n) : s(src), left(n) {}
  int u8() { if (!left) { eof = true; return 0; } int c = s.read(); if (c < 0) { eof = true; left = 0; return 0; } --left; return c; }
  uint32_t vlq() { uint32_t v = 0; for (int i = 0; i < 4; ++i) { int b = u8(); v = (v << 7) | (b & 0x7F); if (!(b & 0x80) || eof) break; } return v; }
  void skip(uint32_t n) { while (n-- && !eof) u8(); }
};
uint32_t be32(ByteSource& s) { uint32_t v = 0; for (int i = 0; i < 4; ++i) { int c = s.read(); v = (v << 8) | (c < 0 ? 0 : c); } return v; }
uint32_t be16(ByteSource& s) { uint32_t v = 0; for (int i = 0; i < 2; ++i) { int c = s.read(); v = (v << 8) | (c < 0 ? 0 : c); } return v; }
}

bool parseMid(ByteSource& in, Take& t) {
  t.n = 0; t.lenMs = 0; t.fmt = Fmt::Mid;
  if (be32(in) != 0x4D546864UL) return false;          // "MThd"
  uint32_t hlen = be32(in); be16(in); uint32_t ntrk = be16(in); uint32_t div = be16(in);
  for (uint32_t i = 6; i < hlen; ++i) in.read();
  if (div == 0 || (div & 0x8000)) return false;        // SMPTE time base not supported
  uint32_t tempo = 500000;                             // us per quarter note (default 120 bpm);
                                                       // the first tempo event found stays valid from then on
  bool any = false;
  uint32_t endMs = 0;
  int msb[CH], lsb[CH]; bool lsbSeen[CH];
  for (int i = 0; i < CH; ++i) { msb[i] = 0; lsb[i] = 0; lsbSeen[i] = false; }

  for (uint32_t tr = 0; tr < ntrk; ++tr) {
    uint32_t id = be32(in), len = be32(in);
    if (id != 0x4D54726BUL) { for (uint32_t i = 0; i < len; ++i) in.read(); continue; }   // skip unknown chunk
    Rd r(in, len);
    double ms = 0; int running = 0;
    while (r.left && !r.eof) {
      uint32_t d = r.vlq();
      ms += (double)d * (double)tempo / (double)div / 1000.0;
      int st = r.u8(), d1 = -1;
      if (st < 0x80) { if (!running) break; d1 = st; st = running; }     // running status
      else if (st < 0xF0) running = st;
      if (st == 0xFF) {                                                  // meta event
        running = 0;
        int type = r.u8(); uint32_t l = r.vlq();
        if (type == 0x51 && l == 3) { uint32_t a = r.u8(); uint32_t b = r.u8(); uint32_t c = r.u8(); tempo = (a << 16) | (b << 8) | c; if (!tempo) tempo = 500000; }
        else r.skip(l);
      } else if (st == 0xF0 || st == 0xF7) { running = 0; uint32_t l = r.vlq(); r.skip(l); }
      else if (st >= 0xF0) { break; }                                    // unexpected system message
      else {
        int hi = st & 0xF0;
        int a = (d1 >= 0) ? d1 : r.u8();
        int b = (hi == 0xC0 || hi == 0xD0) ? 0 : r.u8();
        if (hi == 0xB0) {
          uint32_t at = (uint32_t)(ms + 0.5);
          if (a < CH) {                                   // MSB
            msb[a] = b;
            int v = lsbSeen[a] ? (int)((((uint32_t)msb[a] << 7 | (uint32_t)lsb[a]) * VMAX + 8191) / 16383) : (int)((uint32_t)b * VMAX / 127);
            if (addEv(t, at, a, v)) any = true;
          } else if (a >= 32 && a < 32 + CH) {            // LSB: refine the event just written for this channel
            int ch = a - 32; lsb[ch] = b; lsbSeen[ch] = true;
            int v = (int)((((uint32_t)msb[ch] << 7 | (uint32_t)b) * VMAX + 8191) / 16383);
            if (t.n && t.ev[t.n - 1].ch == ch && t.ev[t.n - 1].t == at) t.ev[t.n - 1].v = (uint16_t)v;
            else if (addEv(t, at, ch, v)) any = true;
          }
        }
      }
    }
    if ((uint32_t)(ms + 0.5) > endMs) endMs = (uint32_t)(ms + 0.5);
  }
  sortEvents(t);
  t.lenMs = endMs > MAX_LEN_MS ? MAX_LEN_MS : endMs;
  if (t.n && t.ev[t.n - 1].t > t.lenMs) t.lenMs = t.ev[t.n - 1].t;
  return any || t.lenMs > 0;
}

namespace {
struct Emit {                                          // two-pass byte emitter (count, then write)
  ByteSink* s; uint32_t count = 0;
  void put(uint8_t b)            { if (s) s->write(&b, 1); ++count; }
  void vlq(uint32_t v)           { uint8_t tmp[5]; int n = 0; tmp[n++] = v & 0x7F; while (v >>= 7) tmp[n++] = (v & 0x7F) | 0x80; while (n) put(tmp[--n]); }
  void be32(uint32_t v)          { put(v >> 24); put(v >> 16); put(v >> 8); put(v); }
  void be16(uint16_t v)          { put(v >> 8); put(v); }
};
void midTrack(Emit& e, const Take& t) {
  e.vlq(0); e.put(0xFF); e.put(0x51); e.put(3); e.put(0x07); e.put(0xA1); e.put(0x20);   // 500000 us/qn
  uint32_t last = 0;
  for (int i = 0; i < t.n; ++i) {
    e.vlq(t.ev[i].t - last); last = t.ev[i].t;
    uint32_t v14 = ((uint32_t)t.ev[i].v * 16383 + VMAX / 2) / VMAX;
    e.put(0xB0); e.put(t.ev[i].ch); e.put(v14 >> 7);
    e.vlq(0); e.put(0xB0); e.put(32 + t.ev[i].ch); e.put(v14 & 0x7F);
  }
  e.vlq(t.lenMs > last ? t.lenMs - last : 0); e.put(0xFF); e.put(0x2F); e.put(0);
}
}

void writeMid(ByteSink& out, const Take& t) {
  Emit cnt{nullptr}; midTrack(cnt, t);
  Emit e{&out};
  e.be32(0x4D546864UL); e.be32(6); e.be16(0); e.be16(1); e.be16(500);   // MThd, fmt 0, 1 track, 500 ticks/qn
  e.be32(0x4D54726BUL); e.be32(cnt.count);
  midTrack(e, t);
}

} // namespace Anim
