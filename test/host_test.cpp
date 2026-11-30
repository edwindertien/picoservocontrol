// Host-side unit tests for the animation engine and file codecs.
//   g++ -std=c++17 -I../src/anim host_test.cpp ../src/anim/anim_take.cpp ../src/anim/anim_engine.cpp -o host_test && ./host_test
#include "anim_engine.h"
#include <cstdio>
#include <cstring>
#include <vector>
#include <string>
using namespace Anim;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

struct MemSrc : ByteSource { std::vector<uint8_t> d; size_t i = 0; int read() override { return i < d.size() ? d[i++] : -1; } };
struct MemSink : ByteSink { std::vector<uint8_t> d; void write(const uint8_t* p, size_t n) override { d.insert(d.end(), p, p + n); } };

int main() {
  static Engine e;
  e.newTake("T1");
  // ---- record channel 0 (12-bit values) ----
  e.arm[0] = true;
  e.setLive(0, 100, 0);
  CHECK(e.record(1000));
  e.tick(1000); e.setLive(0, 2000, 1100); e.setLive(0, 2000, 1150) /*dup ignored*/; e.setLive(0, 4000, 1200);
  e.setLive(1, 77, 1250);                                   // not armed -> not recorded
  e.stop(2000);
  CHECK(e.take().n == 3); CHECK(e.take().lenMs == 1000); CHECK(e.dirty);
  CHECK(e.take().ev[0].t == 0 && e.take().ev[0].v == 100);
  CHECK(e.take().ev[2].t == 200 && e.take().ev[2].v == 4000);
  CHECK(e.cursor() == 1000);                                // playhead stays at the stop position
  // ---- playback ----
  e.arm[0] = false; e.home();
  CHECK(e.play(5000));
  e.tick(5050);  CHECK(e.out[0] == 100);
  e.tick(5150);  CHECK(e.out[0] == 2000);
  e.tick(5300);  CHECK(e.out[0] == 4000);
  CHECK(e.out[1] == 77);                                    // channel 1 has no data -> follows live
  e.mute[0] = true; e.live[0] = 20; e.tick(5310); CHECK(e.out[0] == 20); e.mute[0] = false;
  e.solo[3] = true; e.tick(5320); CHECK(e.out[0] == 20 /*solo on 3 silences the recording of 0*/);
  e.solo[3] = false;
  e.tick(6100);  CHECK(e.state() == Engine::State::Stop);   // take ended
  CHECK(e.live[0] == 4000);                                 // holds its last position, no jump back
  // loop
  e.home(); e.loop = true; e.play(10000); e.tick(11050); CHECK(e.state() == Engine::State::Play); CHECK(e.out[0] == 100);
  e.stop(11100); e.loop = false;
  // ---- step / scrub ----
  e.home();
  e.step(+1, 150, 20000); CHECK(e.cursor() == 150); e.tick(20000); CHECK(e.out[0] == 2000 /*event at 100*/);
  e.step(+1, 100, 20000); CHECK(e.cursor() == 250); e.tick(20000); CHECK(e.out[0] == 4000);
  e.step(-1, 100, 20000); CHECK(e.cursor() == 150);
  e.step(-1, 5000, 20000); CHECK(e.cursor() == 0);
  e.step(+1, 99999, 20000); CHECK(e.cursor() == 1000);      // clamped to the take length
  // ---- punch-in at cursor 500: channel 0 keeps what is before, loses what is after ----
  e.home(); e.step(+1, 500, 30000);
  e.arm[0] = true; e.live[0] = 3000;
  CHECK(e.record(30000)); e.setLive(0, 1234, 30100); e.stop(30300);
  bool before = false, after = false;
  for (int i = 0; i < e.take().n; ++i) { if (e.take().ev[i].t < 500) before = true; if (e.take().ev[i].t >= 500 && e.take().ev[i].t < 800) after |= e.take().ev[i].v == 1234; }
  CHECK(before && after);
  CHECK(e.take().lenMs == 1000);                            // old end kept: the channels before the punch-in are still there
  e.arm[0] = false;
  // ---- overdub ch1 on a shorter pass: other channel keeps old length ----
  e.home();
  e.arm[1] = true; e.setLive(1, 5, 40000); CHECK(e.record(40000));
  e.setLive(1, 90, 40100); e.stop(40400);
  CHECK(e.take().lenMs == 1000);
  CHECK(e.hasData(0) && e.hasData(1));
  for (int i = 1; i < e.take().n; ++i) CHECK(e.take().ev[i - 1].t <= e.take().ev[i].t);
  // ---- re-record ALL data shorter: tail must go ----
  e.home(); e.arm[0] = true;
  CHECK(e.record(50000)); e.stop(50300);
  CHECK(e.take().lenMs == 300);
  for (int c = 0; c < CH; ++c) e.arm[c] = false;
  CHECK(!e.record(60000));
  // ---- CSV v2 roundtrip ----
  e.newTake("Dragon");
  e.arm[2] = true; e.live[2] = 3; e.record(0); e.setLive(2, 3, 100); e.setLive(2, 4095, 900); e.stop(1500);
  MemSink s; writeCsv(s, e.take());
  std::string txt(s.d.begin(), s.d.end()); printf("%s", txt.c_str());
  static Ev buf[MAX_EV]; Take t2; t2.ev = buf;
  MemSrc src; src.d = s.d; CHECK(parseCsv(src, t2));
  CHECK(t2.n == e.take().n && t2.lenMs == 1500 && !strcmp(t2.name, "Dragon"));
  for (int i = 0; i < t2.n; ++i) CHECK(t2.ev[i].v == e.take().ev[i].v);
  // ---- channel 16 survives CSV and MIDI ----
  { static Ev b16[MAX_EV], r16[MAX_EV], m16[MAX_EV]; Take a; a.ev = b16; strcpy(a.name, "SIXTEEN");
    a.ev[a.n++] = Ev{0, 15, 4095}; a.ev[a.n++] = Ev{100, 8, 1234}; a.lenMs = 500;
    MemSink cs; writeCsv(cs, a); MemSrc csrc; csrc.d = cs.d; Take c; c.ev = r16; CHECK(parseCsv(csrc, c));
    CHECK(c.n == 2 && c.ev[0].ch == 15 && c.ev[0].v == 4095 && c.ev[1].ch == 8 && c.ev[1].v == 1234);
    MemSink ms2; writeMid(ms2, a); MemSrc msrc; msrc.d = ms2.d; Take m; m.ev = m16; CHECK(parseMid(msrc, m));
    CHECK(m.n == 2 && m.ev[0].ch == 15 && m.ev[0].v == 4095 && m.ev[1].ch == 8 && m.ev[1].v == 1234); }
  // ---- legacy CSV v1 (0..127) is scaled up ----
  { const char* v1 = "# animation-station v1\nname,Old\nchannels,8\nlength_ms,1000\nt_ms,ch,value\n0,1,0\n500,1,127\n600,2,64\n";
    MemSrc o; o.d.assign(v1, v1 + strlen(v1)); Take t; static Ev b5[MAX_EV]; t.ev = b5;
    CHECK(parseCsv(o, t)); CHECK(t.n == 3 && t.ev[0].v == 0 && t.ev[1].v == 4095 && t.ev[2].v == (64 * 4095 + 63) / 127); }
  // ---- MIDI roundtrip, every 12-bit value ----
  { static Ev bigbuf[MAX_EV], rb[MAX_EV]; Take big; big.ev = bigbuf; strcpy(big.name, "ALL");
    for (int v = 0; v <= 4095; ++v) { big.ev[big.n++] = Ev{(uint32_t)v * 2, (uint8_t)(v % CH), (uint16_t)v}; }
    big.lenMs = 9000;
    MemSink m; writeMid(m, big);
    MemSrc ms; ms.d = m.d; Take back; back.ev = rb;
    CHECK(parseMid(ms, back)); CHECK(back.n == big.n && back.lenMs == 9000);
    int bad = 0; for (int i = 0; i < back.n; ++i) if (back.ev[i].v != big.ev[i].v || back.ev[i].t != big.ev[i].t || back.ev[i].ch != big.ev[i].ch) ++bad;
    CHECK(bad == 0); }
  // ---- foreign 7-bit MIDI: running status, tempo 100 bpm, 480 ppq, format 1 with tempo track, other channel CC, notes ----
  std::vector<uint8_t> t1 = {0,0xFF,0x51,3,0x09,0x27,0xC0, 0x83,0x60,0xFF,0x2F,0};
  std::vector<uint8_t> t2b = {0,0xB3,1,64, 0x78,2,100, 0x00,0x93,60,100, 0x78,1,127, 0x00,0xC3,5, 0x00,0xFF,0x2F,0};
  std::vector<uint8_t> x = {'M','T','h','d',0,0,0,6, 0,1, 0,2, 0x01,0xE0};
  for (auto* tr : {&t1, &t2b}) { x.insert(x.end(), {'M','T','r','k',0,0,0,(uint8_t)tr->size()}); x.insert(x.end(), tr->begin(), tr->end()); }
  MemSrc fs; fs.d = x; Take t4; static Ev buf4[MAX_EV]; t4.ev = buf4;
  CHECK(parseMid(fs, t4));
  CHECK(t4.n == 2 && t4.lenMs == 600 && t4.ev[0].ch == 1 && t4.ev[0].v == 64 * 4095 / 127 && t4.ev[1].t == 150 && t4.ev[1].ch == 2 && t4.ev[1].v == 100 * 4095 / 127);
  printf(fails ? "\n%d FAILURES\n" : "\nALL OK\n", fails);
  return fails != 0;
}
