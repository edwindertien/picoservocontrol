// Sine generators of the MIDImix profile (run from the project folder):
//   g++ -std=c++17 -Isrc/anim test/pattern_test.cpp src/anim/anim_engine.cpp src/anim/anim_take.cpp src/anim/anim_panel.cpp src/anim/anim_profiles.cpp -o pattern_test && ./pattern_test
#include "anim_engine.h"
#include "anim_panel.h"
#include "anim_pattern.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
using namespace Anim;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

struct Rig {                                               // the same order as AnimStation::tick()
  Engine e; Pattern p; uint32_t t = 0; int jump = 0;
  void frame() { t += 20; p.step(20); for (int c = 0; c < CH; ++c) { if (e.hold[c]) continue; int v = p.value(c, e.live[c]); if (v >= 0) e.setLive(c, (uint16_t)v, t); }
    int was = e.out[0]; e.tick(t); int d = abs((int)e.out[0] - was); if (d > jump) jump = d; }
  void run(int ms) { for (int i = 0; i < ms / 20; ++i) frame(); }
  void range(int c, int ms, int& lo, int& hi) { lo = 9999; hi = -1; for (int i = 0; i < ms / 20; ++i) { frame(); if (e.out[c] < lo) lo = e.out[c]; if (e.out[c] > hi) hi = e.out[c]; } }
};
struct Mock : PanelHost {
  std::vector<std::string> log;
  void add(const char* f, int a = 0, int b = 0, int c = 0) { char s[64]; snprintf(s, sizeof s, "%s %d %d %d", f, a, b, c); log.push_back(s); }
  void setValue(int ch, int v) override { add("val", ch, v); }
  void nudge(int, int, int) override { add("nudge"); }
  void setKnob(int, int) override { add("knob"); }
  void toggle(Act w, int ch) override { add("toggle", (int)w, ch); }
  void armAll() override { add("armall"); }
  void transport(Act a) override { add("tr", (int)a); }
  void step(int) override { add("step"); }
  void jog(int) override { add("jog"); }
  void scrub(int) override { add("scrub"); }
  void gain(int v) override { add("gain", v); }
  void pattern(Act w, int ch, int v) override { add("pat", (int)w, ch, v); }
};
struct Tx { std::vector<std::vector<uint8_t>> m; };
static bool sendFn(void* c, const uint8_t* m, uint8_t n) { ((Tx*)c)->m.push_back(std::vector<uint8_t>(m, m + n)); return true; }

int main() {
  int lo, hi;
  { static Rig r; r.run(1000); CHECK(r.e.out[0] == 2048 && !r.p.running(0));                       // all knobs at zero: the fader is in charge
    for (int v : {0, 1234, 4095}) { r.e.setLive(0, (uint16_t)v, r.t); r.frame(); CHECK(r.e.out[0] == v && r.p.value(0, v) == -1); }
    r.p.setFreq(0, 127); r.p.setPhase(0, 64); r.run(1000); CHECK(r.e.out[0] == 4095);               // without amplitude the other knobs do nothing
    r.p.setPhase(0, 0); r.p.setFreq(0, 0); r.p.setAmp(0, 127); r.run(3000); CHECK(abs((int)r.e.out[0] - 4095) < 3); }   // amplitude alone: sin(0) = 0
  { static Rig r; r.p.setFreq(0, 90); CHECK(fabsf(r.p.hz(0) - 1.05f) < .001f);                       // 21 turns in 20 s
    r.p.setAmp(0, 64); r.run(3000); r.range(0, 20000, lo, hi); CHECK(abs(lo - 1016) < 12 && abs(hi - 3080) < 12);
    int up = 0; for (int i = 0; i < 1000; ++i) { int a = r.e.out[0]; r.frame(); up += a < 2048 && r.e.out[0] >= 2048; } CHECK(up == 21);
    CHECK(r.jump < 160);                                                                             // started softly: nothing faster than the sine itself (136 per frame)
    r.p.setBase(0, 0); r.range(0, 4000, lo, hi); CHECK(lo == 0 && abs(hi - 1032) < 12);              // offset at the end of the range: clipped
    r.p.setBase(0, 2048); r.run(100);
    r.jump = 0; r.p.setAmp(0, 0); r.run(4000); CHECK(!r.p.running(0) && r.e.out[0] == 2048 && r.jump < 160); }   // back to the fader
  { static Rig r; r.p.setFreq(0, 127); CHECK(r.p.hz(0) == 2.0f); r.p.setFreq(0, 1); CHECK(fabsf(r.p.hz(0) - .05f) < 1e-6f); r.p.setFreq(0, 0); CHECK(r.p.hz(0) == 0);
    int last = 0; for (int v = 0; v < 128; ++v) { r.p.setFreq(0, v); int n = (int)lroundf(r.p.hz(0) * 20); CHECK(n >= last && n - last <= 1); last = n; } }     // no step is skipped
  { static Rig r; for (int c : {0, 1}) r.p.setAmp(c, 100);                                           // same frequency, set at different times and by different routes: in step again
    r.p.setFreq(0, 60); r.run(3700); for (int v = 0; v <= 60; v += 5) { r.p.setFreq(1, v); r.run(130); }
    r.run(9000); int d = 0; for (int i = 0; i < 500; ++i) { r.frame(); d = std::max(d, abs((int)r.e.out[0] - (int)r.e.out[1])); } CHECK(d < 12);
    r.p.setPhase(1, 64); r.run(3000); d = 0; for (int i = 0; i < 500; ++i) { r.frame(); d = std::max(d, abs((int)r.e.out[0] + (int)r.e.out[1] - 4096)); } CHECK(d < 12); }   // half a turn: opposite
  { static Rig r; r.p.setFreq(0, 70); r.p.setAmp(0, 80); r.run(5130); r.jump = 0;                    // hold
    int at = r.e.out[0]; r.e.setHold(0, true); r.run(3000); CHECK(r.e.out[0] == at && r.e.live[0] == at);
    r.p.glideFrom(0, r.e.live[0]); r.e.setHold(0, false); r.run(3000); CHECK(r.jump < 160);
    r.range(0, 5000, lo, hi); CHECK(abs((lo + hi) / 2 - 2048) < 20 && hi - lo > 2400);
    r.p.pause(0); r.frame(); at = r.e.out[0]; r.run(2000); CHECK(r.e.out[0] == at && r.p.paused(0));       // Home, torque off: stays off ...
    r.e.setLive(0, 500, r.t); r.run(1000); CHECK(r.e.out[0] == 500);
    r.jump = 0; r.p.resume(0); r.run(3000); CHECK(r.p.base(0) == 500 && r.jump < 160);                     // ... until resumed, around the new position
    r.e.live[0] = 3000; r.jump = 0; r.run(20); CHECK(abs((int)r.e.out[0] - 3000) < 2); r.jump = 0; r.run(3000); CHECK(r.p.base(0) == 3000 && r.jump < 160);   // moved by something else
    r.p.pause(0); r.p.setAmp(0, 0); CHECK(!r.p.paused(0)); }
  { static Rig r; r.e.newTake("T"); r.e.arm[0] = true; CHECK(r.e.record(r.t));                      // the generated motion is recorded, and a held channel ignores the recording
    r.p.setFreq(0, 80); r.p.setAmp(0, 100); r.run(4000); r.e.stop(r.t); CHECK(r.e.take().n > 100);
    r.p.setAmp(0, 0); r.run(3000); r.e.arm[0] = false; r.e.home(); CHECK(r.e.play(r.t)); r.range(0, 1500, lo, hi); CHECK(hi - lo > 1000);
    int at = r.e.out[0]; r.e.setHold(0, true); r.run(1000); CHECK(r.e.out[0] == at); r.e.stop(r.t); r.run(100); CHECK(r.e.out[0] == at); r.e.setHold(0, false); r.run(100); CHECK(r.e.out[0] == at); }
  // ---- profile ----
  { static Panel p; Mock h; const char* tx = nullptr; for (int i = 0; i < BUILTIN_PROFILE_COUNT; ++i) if (!strcmp(BUILTIN_PROFILES[i].name, "Akai MIDImix")) tx = BUILTIN_PROFILES[i].text;
    CHECK(tx && p.parse(tx, strlen(tx)) && p.errors() == 0 && p.matches(0x09e8, 0x0031));
    if (FILE* f = fopen("sample/panels/midimix.map", "rb")) { std::string s; int c; while ((c = fgetc(f)) != EOF) s += (char)c; fclose(f); CHECK(s == tx); } else printf("skipped the sample file\n");
    const int first[8] = {16, 20, 24, 28, 46, 50, 54, 58}; char s[64];
    auto is = [&](const char* w) { bool ok = h.log.size() == 1 && h.log[0] == w; if (!ok) printf("want '%s', got '%s'\n", w, h.log.empty() ? "" : h.log[0].c_str()); h.log.clear(); return ok; };
    for (int c = 0; c < 8; ++c) {
      const Act a[3] = {Act::Amp, Act::Freq, Act::Phase};
      for (int k = 0; k < 3; ++k) { p.onMidi(0xB0, first[c] + k, 99, h); snprintf(s, sizeof s, "pat %d %d 99", (int)a[k], c); CHECK(is(s)); }
      p.onMidi(0xB0, first[c] + 3, 127, h); snprintf(s, sizeof s, "val %d 4095 0", c); CHECK(is(s));
      p.onMidi(0x90, 3 * c + 1, 127, h); p.onMidi(0x80, 3 * c + 1, 127, h); snprintf(s, sizeof s, "toggle %d %d 0", (int)Act::Hold, c); CHECK(is(s));
      p.onMidi(0x90, 3 * c + 3, 127, h); snprintf(s, sizeof s, "toggle %d %d 0", (int)Act::Arm, c); CHECK(is(s)); }
    p.onMidi(0xB0, 62, 0, h); CHECK(is("gain 0 0 0")); p.onMidi(0xB0, 62, 127, h); CHECK(is("gain 1000 0 0"));
    p.onMidi(0x90, 27, 127, h); snprintf(s, sizeof s, "tr %d 0 0", (int)Act::Torque); CHECK(is(s));
    Tx t; PanelState st; st.hold[2] = true; st.torque = false; p.feedback(st, sendFn, &t, true);
    for (auto& m : t.m) CHECK(m[0] == 0x90 && (m[2] == 127) == (m[1] == 7 || m[1] == 27)); CHECK(t.m.size() == 19); }
  printf(fails ? "%d FAILED\n" : "PATTERN OK\n", fails); return fails != 0;
}
