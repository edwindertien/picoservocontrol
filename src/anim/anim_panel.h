#pragma once
// ---------------------------------------------------------------------------
// Anim::Panel — control-panel profiles (MIDI controllers and USB-HID devices).
// Pure logic, no Arduino calls; unit-tested on the host.
//
// A profile is a small text file (built in, or /panels/NAME.map on the SD card):
//
//   panel,Korg nanoKONTROL2          name shown on the display
//   kind,midi                        midi | hid
//   usb,0944,0117                    VID,PID (hex) for auto-detect, may repeat
//   chan,0                           MIDI channel to listen on (0 = any); also used for output
//   deadzone,2500                    HID axis dead-zone for 'rate' rules (0..32767)
//   init,cc,127,0                    message sent when the panel connects: cc|pc|note,num,val
//
//   in,<src>,<num>,<action>[,<arg>[,<opts...>]]      input rule
//     src    : cc | note | pb | axis | btn
//     action : val   arg=ch          absolute control -> channel value (0..127 or axis range)
//              rel   arg=ch          endless encoder -> relative move; opts: abs|bin|sign|twos, <units per tick>
//              rate  arg=ch          axis = velocity (stick/SpaceMouse); opts: <units per second>, inv, uni
//              knob  arg=ch          value = per-channel offset
//              arm|mute|solo arg=ch  toggle on press
//              amp|freq|phase arg=ch   sine generator of the channel (anim_pattern.h); its 'val' control is then the offset
//              hold  arg=ch          toggle: the channel stands still; also starts a generator again that Home or torque off has stopped
//              opt 'tog' (any button action; use '-' as arg when it has none): the panel's button latches by itself
//                    (127 on one press, 0 on the next), so every message counts as a press
//              armall                arm / disarm every channel that has a target
//              play playtoggle stop rec rectoggle loop home teach stepf stepb
//              rewind takeprev takenext   playhead to the start of the take (the arm follows) / open the previous or next take
//              stepf / stepb take an optional length in ms: stepf,-,40 (default 100)
//              smooth                switch (level): servo speed matched to the movement while on
//              stophome              stop; pressed again on a stopped station = home (for a panel without a home button)
//              torque                servo torque on / off (toggle): off releases every bus-servo joint, armed or not, and stops playback
//              jog   (relative)      jog wheel moves the playhead; opts: abs|bin|sign|twos|speed, <ms per tick>, inv
//                                    speed = one CC per direction, value 1..63 = ticks (64 and up is a button on the same CC: ignored)
//              scrub (absolute)      fader = playhead position over the take
//              gain  (absolute)      master fader = P gain of the servos; works in every state (stop, play, rec, teach)
//              gainstep (button)     master gain up / down per press: <permille, may be negative>, <lowest value>; '-' as arg
//
//   motor,<cc>,<touch cc>,<ch|gain>  motor fader: follows the channel (or the gain) while nobody touches it.  Its CC only counts while
//                    <touch cc> is on (>= 64), so the motor's own movement can never drive a servo.
//                    '-' as touch cc = fader without touch sensing (BCF2000): it counts as held until 0.5 s after its last value.
//                    Only for a panel that does not report the motor's own movement
//
//   ochan,<1..16>[,<note ch>]   channel used for out/init/motor messages (default: chan, else 1); notes (button LEDs) can have their own
//   out,<cc|note>,<num>,<what>[,<arg>[,<lo>[,<hi>]]]  feedback (LEDs, encoder rings, motor faders)
//     what   : pos(ch) arm(ch) mute(ch) solo(ch) play stop rec loop teach torque gain home (= moving to the start position) hold(ch)   (use '-' as arg when not needed)
//     value sent = <hi> when on / <lo> when off;  for 'pos' and 'gain' lo..hi spans the whole range
//
// '#' starts a comment.  Unknown lines are counted in errors() and ignored.
// ---------------------------------------------------------------------------
#include "anim_take.h"
#include <stdint.h>
#include <stddef.h>

namespace Anim {

enum class Src : uint8_t { Cc, Note, Pb, Axis, Btn };
enum class Act : uint8_t { None, Val, Rel, Rate, Knob, Arm, Mute, Solo, ArmAll, Play, PlayToggle, Stop, Rec, RecToggle,
                           Loop, Home, Teach, StepF, StepB, Jog, Scrub, Gain, Limp, Torque, StopHome, Smooth, GainStep, Rewind, TakePrev, TakeNext,
                           Amp, Freq, Phase, Hold };
enum class RelMode : uint8_t { Abs, Bin, Sign, Twos, Speed };
enum class What : uint8_t { Pos, Arm, Mute, Solo, Play, Stop, Rec, Loop, Teach, Torque, Gain, Home, Hold };

constexpr int MAX_MOTOR = 10;
struct PanelState {
  uint16_t val[CH] = {0};
  bool arm[CH] = {false}, mute[CH] = {false}, solo[CH] = {false}, hold[CH] = {false};
  bool playing = false, recording = false, loop = false, teach = false, torque = true, homing = false;
  uint16_t gain = 1000;                             // permille
  int16_t  motor[MAX_MOTOR] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1};   // 0..4095 = position for motor fader i instead of its channel (-1 = follow the channel)
};

struct PanelHost {
  virtual ~PanelHost() {}
  virtual void setValue(int ch, int v12) = 0;
  virtual void nudge(int ch, int delta12, int max12 = VMAX) = 0;   // max12: an upward move ends there
  virtual void setKnob(int ch, int v7) = 0;
  virtual void toggle(Act what, int ch) = 0;        // Arm | Mute | Solo | Hold
  virtual void armAll() = 0;
  virtual void transport(Act a) = 0;                // Play PlayToggle Stop Rec RecToggle Loop Home Teach Torque StopHome Rewind TakePrev TakeNext
  virtual void step(int dir) = 0;
  virtual void jog(int ms) = 0;
  virtual void scrub(int v12) = 0;
  virtual void gain(int permille) = 0;              // master gain 0..1000 (P gain of the servos), always live
  virtual void gainStep(int d, int floor) {}        // change the master gain by d permille; a step down ends at 'floor'
  virtual void pattern(Act what, int ch, int v7) {}   // Amp | Freq | Phase of the channel's generator, 0..127
  virtual void smooth(bool on) {}                   // smoothing switch
  virtual void limp(bool on) {}                     // power-off switch: all servo joints limp while on (same state as Teach)
};

typedef bool (*SendFn)(void* ctx, const uint8_t* msg, uint8_t len);      // false = queue full, try again later

class Panel {
public:
  static constexpr int MAX_IN = 200, MAX_OUT = 100, MAX_INIT = 12, MAX_USB = 6, NAME_N = 28;

  bool parse(const char* text, size_t len);           // replaces the current profile; true if it has at least one rule
  void clear();

  const char* name() const { return _name; }
  bool isHid() const { return _hid; }
  const char* mapName() const { return _map; }          // "map,<name>" line: graph (SD /maps or built-in) that goes with this panel; "" = plain 1:1 panel
  bool matches(uint16_t vid, uint16_t pid) const;
  int  usbCount() const { return _nUsb; }
  uint16_t usbVid(int i) const { return _usb[i].vid; }
  uint16_t usbPid(int i) const { return _usb[i].pid; }
  int  inCount() const { return _nIn; }
  bool inRule(int i, Src& src, uint16_t& num, Act& act, uint8_t& ch) const {   // input rule i (ch = 1-based channel argument): the OLED input monitor lays out its bars from these
    if (i < 0 || i >= _nIn) return false;
    src = _in[i].src; num = _in[i].num; act = (Act)_in[i].act; ch = _in[i].arg; return true;
  }
  int  outCount() const { return _nOut; }
  int  errors() const { return _errors; }
  int  errLine() const { return _errLine; }            // 1-based line number of the first rejected line (0 = none)
  const char* errText() const { return _errText; }

  // --- input ---
  void onMidi(uint8_t status, uint8_t d1, uint8_t d2, PanelHost& h);
  bool passes(uint8_t status, uint8_t d1, uint8_t d2);   // tracks fader touch; false = value of an untouched motor fader: ignore it
  void onAxis(int idx, int16_t v);
  void onButton(int idx, bool pressed, PanelHost& h);
  void release();                                     // device unplugged: a held stick or button must not keep a joint moving
  void tick(uint32_t dtMs, PanelHost& h);             // integrates 'rate' axes and buttons

  // --- output ---
  int  initCount() const { return _nInit; }
  bool sendInit(int i, SendFn send, void* ctx) const; // message i; the host spaces them out (a panel needs time for a layer or mode change)
  void feedback(const PanelState& s, SendFn send, void* ctx, bool force);
  void resync() { for (int i = 0; i < _nMotor; ++i) { _motor[i].touched = false; _motor[i].hold = _motor[i].echo = 0; _motor[i].sent = -1; } }   // panel (re)connected: send every fader position again
  int  motorCount() const { return _nMotor; }
  uint8_t motorCc(int i) const { return _motor[i].cc; }
  uint8_t motorCh(int i) const { return _motor[i].ch; }  // 1-based channel, 0 = gain

private:
  struct InRule { Src src; uint8_t act; uint8_t arg; uint8_t rm; bool inv, uni, tog, expo; uint16_t num; int16_t p1, hi; int16_t last; float acc, vel; };
  struct OutRule { bool isNote; uint8_t what; uint8_t arg; uint8_t lo, hi; uint16_t num; int16_t sent; };
  struct Init { uint8_t type; uint8_t num, val; };
  struct Motor { uint8_t cc, touchCc, ch; bool touched; int16_t sent; bool noTouch; uint8_t hold, echo; };   // ch 0 = gain; hold / echo count feedback periods (40 ms)
  static constexpr uint8_t HOLD_N = 13, ECHO_N = 5;
  struct Usb { uint16_t vid, pid; };

  char    _name[NAME_N] = "";
  bool    _hid = false;
  char    _map[24] = "";
  uint8_t _chan = 0, _ochan = 0, _nchan = 0;
  int16_t _deadzone = 2500;
  InRule  _in[MAX_IN];  int _nIn = 0;
  OutRule _out[MAX_OUT]; int _nOut = 0;
  Init    _init[MAX_INIT]; int _nInit = 0;
  Motor   _motor[MAX_MOTOR]; int _nMotor = 0;
  Usb     _usb[MAX_USB]; int _nUsb = 0;
  int16_t _axis[8] = {0};
  uint8_t _seen = 0;                                  // axes that have reported at least once
  int     _errors = 0, _errLine = 0;
  char    _errText[40] = "";

  void apply(InRule& r, int val, bool isPress, PanelHost& h);
  int  decodeRel(InRule& r, int val);
  bool parseLine(char* line);
};

struct BuiltinProfile { const char* name; const char* text; };
extern const BuiltinProfile BUILTIN_PROFILES[];
extern const int BUILTIN_PROFILE_COUNT;
struct BuiltinMap { const char* name; const char* text; };   // mapping graphs shipped in the firmware (used when /maps/<name>.json is not on the card)
extern const BuiltinMap BUILTIN_MAPS[];
extern const int BUILTIN_MAP_COUNT;

} // namespace Anim
