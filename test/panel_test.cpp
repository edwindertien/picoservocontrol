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
  { Tx tx; CHECK(p.initCount() == 0); CHECK(tx.m.empty());   // no CC127 mode switch: the panel stays as it is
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
  // ---- X-Touch Compact ----
  h.log.clear(); load(p, "X-Touch Compact"); CHECK(p.matches(0x1397, 0x00b2));
  p.onMidi(0xB0, 3, 127, h);      CHECK(h.log.empty());                    // fader moved by its motor: ignored
  p.onMidi(0xB0, 103, 127, h); p.onMidi(0xB0, 109, 127, h); CHECK(h.log.empty());   // hand on faders 3 and 9
  p.onMidi(0xB0, 3, 127, h);      CHECK(h.is(0, "val 2 4095"));            // fader 3
  p.onMidi(0xB0, 9, 0, h);        CHECK(h.is(1, "gain 0 0"));              // master fader
  p.onMidi(0xB0, 10, 5, h); p.onMidi(0xB0, 10, 90, h); CHECK(h.log.size() == 2);   // encoder 1 must never touch the gain (it would with the Mini profile)
  p.onMidi(0xB0, 25, 10, h); p.onMidi(0xB0, 25, 11, h); CHECK(h.is(2, "nudge 15 32"));   // encoder 16
  p.onMidi(0xB0, 101, 127, h);    CHECK(h.log.size() == 3);                // fader touch: ignored
  p.onMidi(0x90, 47, 127, h);     CHECK(h.is(3, "toggle 5 7"));            // button under fader 8 = arm 8
  p.onMidi(0x90, 47, 0, h);       CHECK(h.log.size() == 4);
  p.onMidi(0x90, 54, 127, h);     CHECK(h.is(4, "tr 10 0"));
  { Mock m; p.onMidi(0x90, 53, 127, m); p.onMidi(0x80, 53, 0, m); CHECK(m.log.size() == 1 && m.is(0, ("tr " + std::to_string((int)Act::StopHome) + " 0").c_str())); }   // Stop / Home
  p.onMidi(0x90, 48, 127, h); p.onMidi(0x80, 48, 0, h); CHECK(h.log.size() == 6 && h.is(5, ("tr " + std::to_string((int)Act::Torque) + " 0").c_str()));   // one press = one toggle
  { Src src; uint16_t num; Act act; uint8_t ch;                             // channel buttons only do channel things, and for their own column
    for (int i = 0; p.inRule(i, src, num, act, ch); ++i) if (src == Src::Note && num < 48) { CHECK(act == Act::Arm || act == Act::Mute || act == Act::Solo); if (num >= 16) CHECK(ch == num % 8 + 1); } }
  { Tx tx; CHECK(p.initCount() == 2); for (int i = 0; i < 2; ++i) CHECK(p.sendInit(i, sendFn, &tx));        // layer B, then A, on the global channel
    CHECK(tx.m.size() == 2 && tx.m[0][0] == 0xC1 && tx.m[0][1] == 1 && tx.m[1][0] == 0xC1 && tx.m[1][1] == 0); }
  { Tx tx; PanelState s; s.torque = false; p.feedback(s, sendFn, &tx, true); bool off = false; for (auto& m : tx.m) off |= m[0] == 0x90 && m[1] == 48 && m[2] == 0; CHECK(off); }
  { Tx tx; PanelState s; for (int c = 0; c < CH; ++c) s.val[c] = VMAX; s.arm[0] = s.solo[0] = s.mute[0] = s.playing = true;
    p.feedback(s, sendFn, &tx, true); int hit = 0;
    for (auto& m : tx.m) {
      if ((m[0] & 0xF0) == 0xB0) { if (m[1] <= 9) { CHECK(m[1] != 1 && m[1] != 3 && m[1] != 9); CHECK(m[2] == 127); continue; }   // motor faders, except the touched 1, 3 and 9
        CHECK(m[1] >= 26 && m[1] <= 41); CHECK(m[2] == 13); }   // rings, never the ring mode (10-25)
      else { CHECK(m[0] == 0x90 && m[1] >= 16 && m[1] <= 54 && m[2] <= 1); if (m[2] && (m[1] == 40 || m[1] == 24 || m[1] == 16 || m[1] == 54)) ++hit; }
    }
    CHECK(hit == 4); }
  { // motor faders: follow, let go on touch, return on release, no buzz, graph override
    auto cc = [](Tx& t, int n) { int v = -1; for (auto& m : t.m) if ((m[0] & 0xF0) == 0xB0 && m[1] == n) v = m[2]; return v; };
    Panel q; load(q, "X-Touch Compact"); CHECK(q.motorCount() == 9); PanelState s; s.val[1] = 2048; s.gain = 500;
    { Tx t; q.feedback(s, sendFn, &t, true); CHECK(cc(t, 2) == 64 && cc(t, 9) == 63); }
    for (int v = 0; v < 128; ++v) { Panel r; load(r, "X-Touch Compact"); PanelState u; u.val[1] = (uint16_t)(v * VMAX / 127); u.gain = (uint16_t)(v * 1000 / 127);
      Tx t; r.feedback(u, sendFn, &t, true); CHECK(cc(t, 2) == v && cc(t, 9) == v); }     // a position set by hand comes back as the same position
    { Tx t; q.feedback(s, sendFn, &t, true); CHECK(cc(t, 2) == -1); }                    // refresh does not repeat motors
    s.val[1] = 2063; { Tx t; q.feedback(s, sendFn, &t, false); CHECK(cc(t, 2) == -1); }
    s.val[1] = 2080; { Tx t; q.feedback(s, sendFn, &t, false); CHECK(cc(t, 2) == -1); }  // just over the edge: hold
    s.val[1] = 2100; { Tx t; q.feedback(s, sendFn, &t, false); CHECK(cc(t, 2) == 65); }
    CHECK(q.passes(0xB0, 102, 127) && q.passes(0xB0, 2, 9)); s.val[1] = 4095;
    { Tx t; q.feedback(s, sendFn, &t, true); CHECK(cc(t, 2) == -1); }                    // hand on it
    q.passes(0xB0, 102, 0); CHECK(!q.passes(0xB0, 2, 9)); { Tx t; q.feedback(s, sendFn, &t, false); CHECK(cc(t, 2) == 127); }
    s.motor[1] = 0; { Tx t; q.feedback(s, sendFn, &t, false); CHECK(cc(t, 2) == 0); }
    q.resync(); { Tx t; q.feedback(s, sendFn, &t, false); CHECK(cc(t, 2) == 0 && cc(t, 1) >= 0); } }
  // ---- BCF2000: latching buttons ('tog') ----
  h.log.clear(); load(p, "BCF2000"); CHECK(p.matches(0x1397, 0x00bc));
  p.onMidi(0xB0, 81, 127, h);     CHECK(h.is(0, "val 0 4095"));
  p.onMidi(0xB0, 1, 0, h);        CHECK(h.is(1, "val 8 0"));
  p.onMidi(0xB0, 65, 127, h);     CHECK(h.is(2, "toggle 5 0"));
  p.onMidi(0xB0, 65, 0, h);       CHECK(h.is(3, "toggle 5 0"));            // second press sends 0 and must count too
  p.onMidi(0xB0, 91, 127, h); p.onMidi(0xB0, 91, 0, h); CHECK(h.is(4, "tr 10 0") && h.is(5, "tr 10 0"));
  { Tx tx; PanelState s; p.feedback(s, sendFn, &tx, true); int mot = 0; for (auto& m : tx.m) { CHECK(m[0] == 0xB0); mot += m[1] >= 81 && m[1] <= 88; if (m[1] == 8 || m[1] == 72) CHECK(m[2] == 127); } CHECK(mot == 7); }   // fader 1 is held; gain 100 % and torque on
  h.log.clear(); p.onMidi(0xB0, 72, 127, h); p.onMidi(0xB0, 72, 0, h); p.onMidi(0xB0, 8, 0, h);
  { std::string tq = "tr " + std::to_string((int)Act::Torque) + " 0"; CHECK(h.is(0, tq.c_str()) && h.is(1, tq.c_str()) && h.is(2, "gain 0 0")); }
  { // Home LED = arm is moving; a latching button gets its LED value again after every press, changed or not
    auto cc = [](Tx& t, int n) { int v = -1; for (auto& m : t.m) if ((m[0] & 0xF0) == 0xB0 && m[1] == n) v = m[2]; return v; };
    Panel q; load(q, "BCF2000"); PanelState s; Mock m; { Tx t; q.feedback(s, sendFn, &t, true); CHECK(cc(t, 89) == 0); }
    q.onMidi(0xB0, 89, 127, m); CHECK(m.is(0, ("tr " + std::to_string((int)Act::Home) + " 0").c_str())); s.homing = true; { Tx t; q.feedback(s, sendFn, &t, false); CHECK(cc(t, 89) == 127 && cc(t, 90) == -1); }
    s.homing = false; { Tx t; q.feedback(s, sendFn, &t, false); CHECK(cc(t, 89) == 0); }
    q.onMidi(0xB0, 89, 127, m); { Tx t; q.feedback(s, sendFn, &t, false); CHECK(cc(t, 89) == 0); }     // nothing moved (torque off): LED off again
    { Tx t; q.feedback(s, sendFn, &t, false); CHECK(cc(t, 89) == -1); } }
  { // motor faders without touch sensing
    auto cc = [](Tx& t, int n) { int v = -1; for (auto& m : t.m) if ((m[0] & 0xF0) == 0xB0 && m[1] == n) v = m[2]; return v; };
    Panel q; load(q, "BCF2000"); CHECK(q.errors() == 0 && q.motorCount() == 8); PanelState s; s.val[0] = 2048; Mock m;
    { Tx t; q.feedback(s, sendFn, &t, true); CHECK(cc(t, 81) == 64); }
    q.onMidi(0xB0, 81, 64, m); CHECK(m.log.empty());                       // the message coming back is not a hand
    for (int v = 65; v <= 80; ++v) {                                       // the hand moves it (the station asks passes() first, then onMidi() asks again): every value counts, the motor stays off
      CHECK(q.passes(0xB0, 81, v)); q.onMidi(0xB0, 81, v, m); CHECK(m.log.size() == (size_t)(v - 64));
      Tx t; q.feedback(s, sendFn, &t, false); CHECK(cc(t, 81) == -1); }
    s.val[0] = (uint16_t)(80 * VMAX / 127); for (int i = 0; i < 40; ++i) { Tx t; q.feedback(s, sendFn, &t, i % 25 == 0); CHECK(cc(t, 81) == -1); }   // the servo followed: the motor has nothing to do after letting go
    s.val[0] = 0; { Tx t; q.feedback(s, sendFn, &t, false); CHECK(cc(t, 81) == 0); }                                                          // playback moves it
    q.passes(0xB0, 81, 30); int n = 0; for (;;) { Tx t; q.feedback(s, sendFn, &t, false); ++n; if (cc(t, 81) >= 0 || n > 50) { CHECK(cc(t, 81) == 0); break; } }
    CHECK(n >= 12 && n <= 14);                                             // servo elsewhere: back about 0.5 s after the last value
    q.passes(0xB0, 81, 30); q.resync(); { Tx t; q.feedback(s, sendFn, &t, false); CHECK(cc(t, 81) == 0); }
    for (int v = 0; v < 128; ++v) { PanelState u; u.gain = (uint16_t)(v * 1000 / 127); Tx t; q.feedback(u, sendFn, &t, true); CHECK(cc(t, 8) == v); } }   // the gain ring stays where the encoder was turned
  // ---- sample/panels/*.map of the new panels = the built-in text (run from the project folder) ----
  { const char* f[][2] = {{"sample/panels/xtouch_compact.map", "X-Touch Compact"}, {"sample/panels/bcf2000.map", "BCF2000"}};
    for (auto& x : f) { FILE* fp = fopen(x[0], "rb"); if (!fp) { printf("skipped %s\n", x[0]); continue; }
      std::string t; int c; while ((c = fgetc(fp)) != EOF) t += (char)c; fclose(fp);
      bool same = false; for (int i = 0; i < BUILTIN_PROFILE_COUNT; ++i) if (!strcmp(BUILTIN_PROFILES[i].name, x[1])) same = t == BUILTIN_PROFILES[i].text;
      CHECK(same); CHECK(t.size() < 6144); } }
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
