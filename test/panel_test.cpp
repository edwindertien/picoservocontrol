// g++ -std=c++17 -I../src/anim panel_test.cpp ../src/anim/anim_panel.cpp ../src/anim/anim_profiles.cpp -o panel_test && ./panel_test
#include "anim_panel.h"
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
using namespace Anim;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

struct Mock : PanelHost {
  std::vector<std::string> log;
  void add(const char* f, int a = 0, int b = 0) { char s[64]; snprintf(s, sizeof s, "%s %d %d", f, a, b); log.push_back(s); }
  void setValue(int ch, int v) override { add("val", ch, v); }
  void nudge(int ch, int d) override { add("nudge", ch, d); }
  void setKnob(int ch, int v) override { add("knob", ch, v); }
  void toggle(Act w, int ch) override { add("toggle", (int)w, ch); }
  void armAll() override { add("armall"); }
  void transport(Act a) override { add("tr", (int)a); }
  void step(int d) override { add("step", d); }
  void jog(int ms) override { add("jog", ms); }
  void scrub(int v) override { add("scrub", v); }
  void gain(int v) override { add("gain", v); }
  void limp(bool on) override { add("limp", on); }
  bool is(size_t i, const char* s) { return i < log.size() && log[i] == s; }
};
struct Tx { std::vector<std::vector<uint8_t>> m; };
static bool sendFn(void* c, const uint8_t* m, uint8_t n) { ((Tx*)c)->m.push_back(std::vector<uint8_t>(m, m + n)); return true; }

static Panel& load(Panel& p, const char* name) {
  for (int i = 0; i < BUILTIN_PROFILE_COUNT; ++i) if (!strcmp(BUILTIN_PROFILES[i].name, name)) { p.parse(BUILTIN_PROFILES[i].text, strlen(BUILTIN_PROFILES[i].text)); return p; }
  printf("profile %s missing\n", name); ++fails; return p;
}

int main() {
  static Panel p; Mock h;
  // ---- every built-in profile parses without a single rejected line ----
  for (int i = 0; i < BUILTIN_PROFILE_COUNT; ++i) {
    Panel q; bool ok = q.parse(BUILTIN_PROFILES[i].text, strlen(BUILTIN_PROFILES[i].text));
    printf("%-28s in=%3d out=%3d errors=%d %s\n", q.name(), q.inCount(), q.outCount(), q.errors(), q.isHid() ? "HID" : "MIDI");
    CHECK(ok); CHECK(q.errors() == 0);
  }
  // ---- nanoKONTROL2 ----
  load(p, "Korg nanoKONTROL2");
  CHECK(p.matches(0x0944, 0x0117));
  p.onMidi(0xB0, 0, 127, h);      CHECK(h.is(0, "val 0 4095"));
  p.onMidi(0xB0, 66, 127, h);     CHECK(h.is(1, "toggle 5 2"));          // Act::Arm == 5
  p.onMidi(0xB0, 66, 0, h);       CHECK(h.log.size() == 2);              // release ignored
  p.onMidi(0xB0, 41, 127, h);     CHECK(h.is(2, "tr 9 0"));                // Act::Play == 9
  p.onMidi(0xB0, 19, 64, h);      CHECK(h.is(3, "knob 3 64"));
  p.onMidi(0xB3, 44, 127, h);     CHECK(h.is(4, "step 1 0"));              // any MIDI channel
  // ---- X-Touch Mini ----
  h.log.clear(); load(p, "X-Touch Mini");
  p.onMidi(0xB0, 1, 64, h);       CHECK(h.log.empty());                  // first value only synchronises
  p.onMidi(0xB0, 1, 66, h);       CHECK(h.is(0, "nudge 0 64"));
  p.onMidi(0xB0, 1, 63, h);       CHECK(h.is(1, "nudge 0 -96"));
  p.onMidi(0x90, 8, 127, h);      CHECK(h.is(2, "toggle 5 0"));
  p.onMidi(0x90, 8, 0, h);        CHECK(h.log.size() == 3);
  p.onMidi(0x80, 8, 64, h);       CHECK(h.log.size() == 3);
  p.onMidi(0xB0, 9, 127, h);      CHECK(h.is(3, "gain 1000 0"));
  p.onMidi(0xB0, 9, 0, h);        CHECK(h.is(4, "gain 0 0"));  p.onMidi(0xB0, 9, 64, h);  CHECK(h.is(5, "gain 503 0"));
  p.onMidi(0x90, 22, 100, h);     CHECK(h.is(6, "tr 10 0"));               // PlayToggle
  // layer B = channels 9..16
  p.onMidi(0xB0, 18, 64, h);      CHECK(h.log.size() == 7);                // first value only synchronises
  p.onMidi(0xB0, 18, 66, h);      CHECK(h.is(7, "nudge 15 64"));           // encoder 8 of layer B -> channel 16
  p.onMidi(0x90, 32, 127, h);     CHECK(h.is(8, "toggle 5 8"));            // arm channel 9
  p.onMidi(0x90, 46, 100, h);     CHECK(h.is(9, "tr 10 0"));               // transport buttons also work on layer B
  { Tx tx; p.sendInit(sendFn, &tx); CHECK(tx.m.empty());   // no CC127 mode switch: the panel stays as it is
    PanelState s; s.val[0] = 2048; s.arm[1] = true; s.recording = true;
    p.feedback(s, sendFn, &tx, true);
    bool ring = false, led = false, rec = false;
    for (auto& m : tx.m) { if (m[0] == 0xBA && m[1] == 1 && m[2] == 64) ring = true; if (m[0] == 0x9A && m[1] == 9 && m[2] == 127) led = true; if (m[0] == 0x9A && m[1] == 23 && m[2] == 127) rec = true; }
    CHECK(ring); CHECK(led); CHECK(rec);
    size_t n = tx.m.size(); p.feedback(s, sendFn, &tx, false); CHECK(tx.m.size() == n);          // unchanged -> nothing sent
    s.val[0] = 4095; p.feedback(s, sendFn, &tx, false); CHECK(tx.m.size() == n + 1 && tx.m.back()[2] == 127); }
  // ---- relative encodings ----
  { Panel q; q.parse("kind,midi\nin,cc,1,rel,1,sign,10\nin,cc,2,rel,2,twos\nin,cc,3,rel,3,bin,1\nin,cc,4,jog,-,bin,40\n", 120); Mock m;
    q.onMidi(0xB0, 1, 3, m); q.onMidi(0xB0, 1, 65, m); q.onMidi(0xB0, 2, 126, m); q.onMidi(0xB0, 3, 70, m); q.onMidi(0xB0, 4, 62, m);
    CHECK(m.is(0, "nudge 0 30")); CHECK(m.is(1, "nudge 0 -10")); CHECK(m.is(2, "nudge 1 -64")); CHECK(m.is(3, "nudge 2 6")); CHECK(m.is(4, "jog -80 0")); }
  // ---- channel filter + broken lines ----
  { Panel q; q.parse("chan,3\nin,cc,1,val,1\nbogus line\nin,cc,2,val,99\nin,xx,1,val,1\n", 100); Mock m;
    CHECK(q.errors() == 3); q.onMidi(0xB0, 1, 127, m); CHECK(m.log.empty()); q.onMidi(0xB2, 1, 127, m); CHECK(m.log.size() == 1); }
  // ---- F310 gamepad ----
  h.log.clear(); load(p, "Logitech F310 gamepad");
  CHECK(p.matches(0x046d, 0xc21d) && p.matches(0x046d, 0xc216) && p.isHid());
  p.onAxis(4, -32767); p.onAxis(5, -32767);                              // triggers at rest
  p.onAxis(0, 32767); p.tick(100, h);                                    // full deflection for 100 ms at 1500 units/s
  CHECK(h.is(0, "nudge 0 150"));
  h.log.clear(); p.onAxis(0, 2000); p.tick(100, h); CHECK(h.log.empty());   // inside the dead-zone
  p.onAxis(1, 32767); p.tick(100, h); CHECK(h.is(0, "nudge 1 -150"));        // inverted axis
  h.log.clear(); p.onAxis(1, 0); p.onAxis(5, -32767); p.tick(100, h); CHECK(h.log.empty());   // sticks centred, trigger at rest = no motion
  p.onAxis(5, 32767); p.tick(100, h); CHECK(h.is(0, "nudge 4 120"));
  h.log.clear(); p.onButton(1, true, h); CHECK(h.is(0, "tr 10 0")); p.onButton(1, false, h); CHECK(h.log.size() == 1);
  // ---- BetaFPV, speed profile: absolute axes ----
  h.log.clear(); load(p, "BetaFPV speed");
  p.onAxis(4, 0); p.tick(20, h); CHECK(h.is(0, "val 4 2047"));
  p.tick(20, h); CHECK(h.log.size() == 1);                                // unchanged -> no repeat
  p.onAxis(4, 32767); p.tick(20, h); CHECK(h.is(1, "val 4 4095"));
  // ---- BetaFPV, position profile: the graph moves the arm, the panel only handles the switches ----
  h.log.clear(); load(p, "BetaFPV radio joystick");
  CHECK(!strcmp(p.mapName(), "betafpv-arm")); CHECK(p.matches(0x0483, 0x572b));
  p.onAxis(6, -32767); p.tick(20, h); CHECK(h.is(0, "limp 0 0"));          // SA (axis 6) down = normal
  p.onAxis(6, 0);      p.tick(20, h); CHECK(h.is(1, "limp 0 0"));          // 3-way positions below the top = still normal
  p.onAxis(6, 32767);  p.tick(20, h); CHECK(h.is(2, "limp 1 0"));          // SA up = joints limp
  p.onAxis(5, -32767); p.tick(20, h); CHECK(h.is(3, "gain 300 0"));         // SB: three levels 30 / 65 / 100 %
  p.onAxis(5, 0);      p.tick(20, h); CHECK(h.is(4, "gain 650 0"));
  p.onAxis(5, 32767);  p.tick(20, h); CHECK(h.is(5, "gain 1000 0"));
  p.onAxis(0, 32767); p.onAxis(4, 32767); p.tick(20, h); CHECK(h.log.size() == 6);   // sticks and SC (axis 4, gripper) belong to the graph, not the panel
  load(p, "SpaceMouse IK"); CHECK(!strcmp(p.mapName(), "spacemouse-ik")); load(p, "Korg nanoKONTROL2"); CHECK(p.mapName()[0] == 0);
  printf(fails ? "\n%d FAILURES\n" : "\nALL OK\n", fails);
  return fails != 0;
}
