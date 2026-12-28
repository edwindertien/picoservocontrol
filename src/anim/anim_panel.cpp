#include "anim_panel.h"
#include <string.h>
#include <stdlib.h>
#include <strings.h>

namespace Anim {

static int tokenize(char* s, char** tok, int maxTok) {
  int n = 0;
  char* hash = strchr(s, '#'); if (hash) *hash = 0;
  char* p = s;
  while (n < maxTok) {
    while (*p == ' ' || *p == '\t') ++p;
    if (!*p) break;
    tok[n++] = p;
    while (*p && *p != ',') ++p;
    char* e = p; while (e > tok[n - 1] && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) --e;
    bool more = (*p == ','); *e = 0; if (more) ++p; else { break; }
  }
  return n;
}
static bool isNum(const char* s) { if (*s == '-' || *s == '+') ++s; if (!*s) return false; while (*s) { if (*s < '0' || *s > '9') return false; ++s; } return true; }

void Panel::clear() {
  _name[0] = 0; _map[0] = 0; _hid = false; _chan = 0; _ochan = _nchan = 0; _deadzone = 2500; _nIn = _nOut = _nInit = _nUsb = _nMotor = 0; _errors = 0; _errLine = 0; _errText[0] = 0;
  for (int i = 0; i < 8; ++i) _axis[i] = 0;
  _seen = 0;
}

bool Panel::matches(uint16_t vid, uint16_t pid) const {
  for (int i = 0; i < _nUsb; ++i) if (_usb[i].vid == vid && _usb[i].pid == pid) return true;
  return false;
}

static int actFromName(const char* s) {
  struct N { const char* n; Act a; };
  static const N T[] = {{"val", Act::Val}, {"rel", Act::Rel}, {"rate", Act::Rate}, {"knob", Act::Knob}, {"arm", Act::Arm}, {"mute", Act::Mute},
    {"solo", Act::Solo}, {"armall", Act::ArmAll}, {"play", Act::Play}, {"playtoggle", Act::PlayToggle}, {"stop", Act::Stop}, {"rec", Act::Rec},
    {"rectoggle", Act::RecToggle}, {"loop", Act::Loop}, {"home", Act::Home}, {"teach", Act::Teach}, {"stepf", Act::StepF}, {"stepb", Act::StepB},
    {"jog", Act::Jog}, {"scrub", Act::Scrub}, {"gain", Act::Gain}, {"limp", Act::Limp}, {"torque", Act::Torque}, {"stophome", Act::StopHome}, {"smooth", Act::Smooth}, {"gainstep", Act::GainStep},
    {"rewind", Act::Rewind}, {"takeprev", Act::TakePrev}, {"takenext", Act::TakeNext},
    {"amp", Act::Amp}, {"freq", Act::Freq}, {"phase", Act::Phase}, {"hold", Act::Hold}};
  for (const N& x : T) if (!strcasecmp(s, x.n)) return (int)x.a;
  return -1;
}
static int whatFromName(const char* s) {
  struct N { const char* n; What w; };
  static const N T[] = {{"pos", What::Pos}, {"arm", What::Arm}, {"mute", What::Mute}, {"solo", What::Solo}, {"play", What::Play},
    {"stop", What::Stop}, {"rec", What::Rec}, {"loop", What::Loop}, {"teach", What::Teach}, {"torque", What::Torque}, {"gain", What::Gain}, {"home", What::Home}, {"hold", What::Hold}};
  for (const N& x : T) if (!strcasecmp(s, x.n)) return (int)x.w;
  return -1;
}

bool Panel::parseLine(char* line) {
  char* t[10]; int n = tokenize(line, t, 10);
  if (n == 0) return true;
  if (!strcasecmp(t[0], "panel") && n >= 2) { strncpy(_name, t[1], NAME_N - 1); _name[NAME_N - 1] = 0; return true; }
  if (!strcasecmp(t[0], "map") && n >= 2) { strncpy(_map, t[1], sizeof _map - 1); _map[sizeof _map - 1] = 0; return true; }
  if (!strcasecmp(t[0], "kind") && n >= 2) { _hid = !strcasecmp(t[1], "hid"); return true; }
  if (!strcasecmp(t[0], "chan") && n >= 2) { _chan = (uint8_t)atoi(t[1]); return true; }
  if (!strcasecmp(t[0], "ochan") && n >= 2) { _ochan = (uint8_t)atoi(t[1]); _nchan = n >= 3 && isNum(t[2]) ? (uint8_t)atoi(t[2]) : 0; return true; }   // channel for output (LEDs/rings) when it differs from the input filter
  if (!strcasecmp(t[0], "deadzone") && n >= 2) { _deadzone = (int16_t)atoi(t[1]); return true; }
  if (!strcasecmp(t[0], "usb") && n >= 3) { if (_nUsb < MAX_USB) { _usb[_nUsb].vid = (uint16_t)strtoul(t[1], nullptr, 16); _usb[_nUsb].pid = (uint16_t)strtoul(t[2], nullptr, 16); ++_nUsb; } return true; }
  if (!strcasecmp(t[0], "motor") && n >= 4) {
    bool g = !strcasecmp(t[3], "gain"); int ch = g ? 0 : atoi(t[3]);
    bool nt = !strcmp(t[2], "-");
    if (_nMotor >= MAX_MOTOR || !isNum(t[1]) || (!nt && !isNum(t[2])) || (!g && (ch < 1 || ch > CH))) return false;
    _motor[_nMotor++] = Motor{(uint8_t)atoi(t[1]), (uint8_t)(nt ? 0 : atoi(t[2])), (uint8_t)ch, false, -1, nt, 0, 0}; return true;
  }
  if (!strcasecmp(t[0], "init") && n >= 4) {
    if (_nInit >= MAX_INIT) return false;
    uint8_t ty = !strcasecmp(t[1], "cc") ? 0 : !strcasecmp(t[1], "pc") ? 1 : !strcasecmp(t[1], "note") ? 2 : 255;
    if (ty == 255) return false;
    _init[_nInit++] = Init{ty, (uint8_t)atoi(t[2]), (uint8_t)atoi(t[3])}; return true;
  }
  if (!strcasecmp(t[0], "in") && n >= 4) {
    if (_nIn >= MAX_IN) return false;
    InRule r = {}; r.last = -1; r.p1 = 0;
    if (!strcasecmp(t[1], "cc")) r.src = Src::Cc; else if (!strcasecmp(t[1], "note")) r.src = Src::Note; else if (!strcasecmp(t[1], "pb")) r.src = Src::Pb;
    else if (!strcasecmp(t[1], "axis")) r.src = Src::Axis; else if (!strcasecmp(t[1], "btn")) r.src = Src::Btn; else return false;
    r.num = (uint16_t)atoi(t[2]);
    int a = actFromName(t[3]); if (a < 0) return false; r.act = (uint8_t)a;
    r.arg = (n >= 5 && isNum(t[4])) ? (uint8_t)atoi(t[4]) : 0;
    bool needCh = (Act)a == Act::Val || (Act)a == Act::Rel || (Act)a == Act::Rate || (Act)a == Act::Knob || (Act)a == Act::Arm || (Act)a == Act::Mute || (Act)a == Act::Solo
               || (Act)a == Act::Amp || (Act)a == Act::Freq || (Act)a == Act::Phase || (Act)a == Act::Hold;
    if (needCh && (r.arg < 1 || r.arg > CH)) return false;
    for (int i = 5; i < n; ++i) {
      if (!strcasecmp(t[i], "abs")) r.rm = (uint8_t)RelMode::Abs; else if (!strcasecmp(t[i], "bin")) r.rm = (uint8_t)RelMode::Bin;
      else if (!strcasecmp(t[i], "sign")) r.rm = (uint8_t)RelMode::Sign; else if (!strcasecmp(t[i], "twos")) r.rm = (uint8_t)RelMode::Twos;
      else if (!strcasecmp(t[i], "speed")) r.rm = (uint8_t)RelMode::Speed;
      else if (!strcasecmp(t[i], "inv")) r.inv = true; else if (!strcasecmp(t[i], "uni")) r.uni = true; else if (!strcasecmp(t[i], "tog")) r.tog = true;
      else if (!strcasecmp(t[i], "expo")) r.expo = true;
      else if (isNum(t[i]) && r.p1 == 0) r.p1 = (int16_t)atoi(t[i]);
      else if (isNum(t[i]) && r.hi == 0) r.hi = (int16_t)atoi(t[i]);
    }
    if ((Act)a == Act::GainStep) { if (!r.p1) r.p1 = 100; if (r.hi < 0) r.hi = 0; _in[_nIn++] = r; return true; }   // here 'hi' is the lowest gain
    if (r.hi <= 0 || r.hi > VMAX) r.hi = VMAX;
    if (r.p1 == 0) r.p1 = ((Act)a == Act::Rel) ? 32 : ((Act)a == Act::Rate) ? 1200 : ((Act)a == Act::Jog) ? 40 : 1;
    _in[_nIn++] = r; return true;
  }
  if (!strcasecmp(t[0], "out") && n >= 4) {
    if (_nOut >= MAX_OUT) return false;
    OutRule o = {};
    if (!strcasecmp(t[1], "note")) o.isNote = true; else if (strcasecmp(t[1], "cc")) return false;
    o.num = (uint16_t)atoi(t[2]);
    int w = whatFromName(t[3]); if (w < 0) return false; o.what = (uint8_t)w;
    o.arg = (n >= 5 && isNum(t[4])) ? (uint8_t)atoi(t[4]) : 0;
    o.lo = (n >= 6) ? (uint8_t)atoi(t[5]) : 0; o.hi = (n >= 7) ? (uint8_t)atoi(t[6]) : 127;
    bool needCh = o.what <= (uint8_t)What::Solo || (What)o.what == What::Hold;
    if (needCh && (o.arg < 1 || o.arg > CH)) return false;
    o.sent = -1; _out[_nOut++] = o; return true;
  }
  return false;
}

bool Panel::parse(const char* text, size_t len) {
  clear();
  char line[120]; size_t i = 0; int lineNo = 0;
  while (i < len) {
    size_t k = 0;
    while (i < len && text[i] != '\n') { if (k < sizeof(line) - 1) line[k++] = text[i]; ++i; }
    ++i; line[k] = 0; ++lineNo;
    char keep[40]; strncpy(keep, line, sizeof keep - 1); keep[sizeof keep - 1] = 0;
    if (!parseLine(line)) { ++_errors; if (!_errLine) { _errLine = lineNo; strcpy(_errText, keep); } }
  }
  if (!_name[0]) strcpy(_name, "Unnamed");
  return _nIn > 0;
}

// ------------------------------------------------------------------ input --
int Panel::decodeRel(InRule& r, int v) {
  switch ((RelMode)r.rm) {
    case RelMode::Abs:  { if (r.last < 0) { r.last = (int16_t)v; return 0; } int d = v - r.last; r.last = (int16_t)v; return d; }
    case RelMode::Bin:  return v - 64;
    case RelMode::Sign: return v < 64 ? v : -(v - 64);
    case RelMode::Twos: return v < 64 ? v : v - 128;
    case RelMode::Speed: return v < 64 ? v : 0;
  }
  return 0;
}

void Panel::apply(InRule& r, int v, bool press, PanelHost& h) {
  Act a = (Act)r.act; int ch = (int)r.arg - 1;
  switch (a) {
    case Act::Val: {                                    // 7-bit controls and HID axes (-32767..32767) both end up as 0..4095
      int v12;
      if (r.src == Src::Axis) { v12 = (int)(((int32_t)v + 32767) * VMAX / 65534); }
      else v12 = v * VMAX / 127;
      if (v12 < 0) v12 = 0;
      if (v12 > VMAX) v12 = VMAX;
      h.setValue(ch, r.inv ? VMAX - v12 : v12); break; }
    case Act::Rel:  { int d = decodeRel(r, v); if (d) h.nudge(ch, (r.inv ? -d : d) * r.p1); break; }
    case Act::Rate: if (r.src == Src::Btn) r.last = press ? 1 : 0; break;     // moves in tick() while the button is down
    case Act::Knob: h.setKnob(ch, v); break;
    case Act::Jog:  { int d = decodeRel(r, v); if (d) h.jog((r.inv ? -d : d) * r.p1); break; }
    case Act::Scrub: h.scrub(v * VMAX / 127); break;
    case Act::Gain:  {                                  // optional floor (permille) as the last number: "in,axis,5,gain,0,300" = a 3-way switch gives 30 / 65 / 100 %
      int g = (r.src == Src::Axis) ? (int)(((int32_t)v + 32767) * 1000 / 65534) : v * 1000 / 127; if (g < 0) g = 0; if (g > 1000) g = 1000;
      if (r.inv) g = 1000 - g;
      if (r.p1 > 1) g = r.p1 + g * (1000 - r.p1) / 1000;
      h.gain(g); break; }
    case Act::Limp:  { bool on = (r.src == Src::Axis) ? v > 0 : v >= 64; h.limp(r.inv ? !on : on); break; }     // switch / level, not a toggle
    case Act::Smooth: { bool on = (r.src == Src::Axis) ? v > 0 : v >= 64; h.smooth(r.inv ? !on : on); break; }   // same threshold as the blocks of a graph
    case Act::Arm: case Act::Mute: case Act::Solo: case Act::Hold: if (press) h.toggle(a, ch); break;
    case Act::Amp: case Act::Freq: case Act::Phase: {     // only for 7-bit controls and absolute axes
      int k = r.src == Src::Axis ? (int)(((int32_t)v + 32767) * 127 / 65534) : v; h.pattern(a, ch, r.inv ? 127 - k : k); break; }
    case Act::ArmAll: if (press) h.armAll(); break;
    case Act::GainStep: if (press) h.gainStep(r.p1, r.hi); break;
    case Act::StepF: if (press) { if (r.p1 > 1) h.jog(r.p1); else h.step(+1); } break;
    case Act::StepB: if (press) { if (r.p1 > 1) h.jog(-r.p1); else h.step(-1); } break;
    case Act::Play: case Act::PlayToggle: case Act::Stop: case Act::Rec: case Act::RecToggle: case Act::Loop: case Act::Home: case Act::Teach: case Act::Torque: case Act::StopHome:
    case Act::Rewind: case Act::TakePrev: case Act::TakeNext:
      if (press) h.transport(a);
      break;
    default: break;
  }
}

bool Panel::passes(uint8_t status, uint8_t d1, uint8_t d2) {
  if (_hid || (status & 0xF0) != 0xB0 || (_chan && (status & 0x0F) + 1 != _chan)) return true;
  for (int i = 0; i < _nMotor; ++i) {
    Motor& m = _motor[i];
    if (m.noTouch) {
      if (d1 != m.cc) continue;
      if (!m.hold && m.echo && d2 == m.sent) return false;                   // our own message coming back (panel passes its input through)
      m.hold = HOLD_N; m.sent = d2; return true;                             // the fader is where the hand put it: no message needed if the servo follows
    }
    if (d1 == m.touchCc) { bool t = d2 >= 64; if (m.touched && !t) m.sent = -1; m.touched = t; return true; }   // let go: put the fader back where the servo is
    if (d1 == m.cc) return m.touched;
  }
  return true;
}

void Panel::onMidi(uint8_t status, uint8_t d1, uint8_t d2, PanelHost& h) {
  if (_hid || !passes(status, d1, d2)) return;
  uint8_t ty = status & 0xF0, ch = (status & 0x0F) + 1;
  if (_chan && ch != _chan) return;
  Src src; uint16_t num; int val; bool press;
  if (ty == 0xB0)      { src = Src::Cc;   num = d1; val = d2; press = d2 >= 64; }
  else if (ty == 0x90) { src = Src::Note; num = d1; val = d2; press = d2 > 0; }
  else if (ty == 0x80) { src = Src::Note; num = d1; val = 0;  press = false; }
  else if (ty == 0xE0) { src = Src::Pb;   num = 0;  val = (int)((((uint16_t)d2 << 7) | d1) >> 7); press = val >= 64; }
  else return;
  for (int i = 0; i < _nIn; ++i) if (_in[i].src == src && (src == Src::Pb || _in[i].num == num)) {
    if (_in[i].tog) for (int k = 0; k < _nOut; ++k) if (_out[k].num == num && _out[k].isNote == (src == Src::Note)) _out[k].sent = -1;   // a latching button has just switched its own LED: send ours again
    apply(_in[i], val, press || _in[i].tog, h);
  }
}

void Panel::onAxis(int idx, int16_t v) {
  if (idx < 0 || idx >= 8) return;
  _axis[idx] = v; _seen |= (uint8_t)(1u << idx);
}

void Panel::release() {
  _seen = 0;
  for (int i = 0; i < _nIn; ++i) if ((Act)_in[i].act == Act::Rate) { _in[i].last = 0; _in[i].acc = _in[i].vel = 0; }
}

void Panel::onButton(int idx, bool pressed, PanelHost& h) {
  if (!_hid) return;
  for (int i = 0; i < _nIn; ++i) if (_in[i].src == Src::Btn && _in[i].num == idx) apply(_in[i], pressed ? 127 : 0, pressed, h);
}

static bool isPattern(uint8_t a) { return (Act)a == Act::Amp || (Act)a == Act::Freq || (Act)a == Act::Phase; }

void Panel::tick(uint32_t dtMs, PanelHost& h) {
  if (!_hid) return;
  for (int i = 0; i < _nIn; ++i) {
    InRule& r = _in[i];
    if (r.src == Src::Btn && (Act)r.act == Act::Rate) {   // button held: full speed, reached and left in 0.2 s
      float want = r.last > 0 ? 1.0f : 0.0f, d = (float)dtMs / 200.0f;
      r.vel = want > r.vel ? (r.vel + d > want ? want : r.vel + d) : (r.vel - d < want ? want : r.vel - d);
      if (r.vel == 0) { r.acc = 0; continue; }
      r.acc += (r.inv ? -r.vel : r.vel) * (float)r.p1 * (float)dtMs / 1000.0f;
      int whole = (int)r.acc; if (whole) { r.acc -= whole; h.nudge((int)r.arg - 1, whole, r.hi); }
      continue;
    }
    if (r.src != Src::Axis) continue;
    int idx = (int)r.num; if (idx < 0 || idx >= 8 || !(_seen & (1u << idx))) continue;
    if ((Act)r.act == Act::Val || (Act)r.act == Act::Gain || (Act)r.act == Act::Limp || (Act)r.act == Act::Smooth || isPattern(r.act)) continue;   // absolute axes / switches are forwarded below on change
    if ((Act)r.act != Act::Rate) continue;
    float norm;
    int v = _axis[idx];
    if (r.uni) norm = (float)(v + 32767) / 65534.0f;    // triggers: rest = -32767, full = +32767
    else {
      if (v > -_deadzone && v < _deadzone) { r.acc = 0; continue; }
      norm = (v > 0) ? (float)(v - _deadzone) / (32767 - _deadzone) : (float)(v + _deadzone) / (32767 - _deadzone);
    }
    if (r.expo) norm *= norm < 0 ? -norm : norm;          // fine control around the middle
    if (norm == 0) continue;
    r.acc += (r.inv ? -norm : norm) * (float)r.p1 * (float)dtMs / 1000.0f;
    int whole = (int)r.acc;
    if (whole) { r.acc -= whole; h.nudge((int)r.arg - 1, whole, r.hi); }
  }
  // absolute axes (pots / switches on an RC transmitter)
  for (int i = 0; i < _nIn; ++i) {
    InRule& r = _in[i];
    if (r.src == Src::Axis && ((Act)r.act == Act::Val || (Act)r.act == Act::Gain || (Act)r.act == Act::Limp || (Act)r.act == Act::Smooth || isPattern(r.act))) {
      int idx = (int)r.num; if (idx < 0 || idx >= 8 || !(_seen & (1u << idx))) continue;
      if (r.last != _axis[idx]) { r.last = _axis[idx]; apply(r, _axis[idx], false, h); }
    }
  }
}

// ------------------------------------------------------------------ output -
bool Panel::sendInit(int i, SendFn send, void* ctx) const {
  if (i < 0 || i >= _nInit) return true;
  uint8_t c = (_ochan ? _ochan : _chan ? _chan : 1) - 1;
  uint8_t m[3] = { (uint8_t)((_init[i].type == 0 ? 0xB0 : _init[i].type == 1 ? 0xC0 : 0x90) | c), _init[i].num, _init[i].val };
  return send(ctx, m, _init[i].type == 1 ? 2 : 3);
}

void Panel::feedback(const PanelState& s, SendFn send, void* ctx, bool force) {
  uint8_t c = (_ochan ? _ochan : _chan ? _chan : 1) - 1, nc = _nchan ? _nchan - 1 : c;
  for (int i = 0; i < _nMotor; ++i) { if (_motor[i].hold) --_motor[i].hold; if (_motor[i].echo) --_motor[i].echo; }
  if (force) for (int i = 0; i < _nOut; ++i) _out[i].sent = -1;      // a message the queue refused stays "unsent" and is retried next period
  for (int i = 0; i < _nOut; ++i) {
    OutRule& o = _out[i]; int ch = (int)o.arg - 1; int v = 0; bool on = false;
    switch ((What)o.what) {
      case What::Pos:  v = (int)o.lo + (int)(((int32_t)s.val[ch] * ((int)o.hi - (int)o.lo) + VMAX / 2) / VMAX); break;
      case What::Arm:  on = s.arm[ch]; break;
      case What::Mute: on = s.mute[ch]; break;
      case What::Solo: on = s.solo[ch]; break;
      case What::Hold: on = s.hold[ch]; break;
      case What::Play: on = s.playing; break;
      case What::Rec:  on = s.recording; break;
      case What::Stop: on = !s.playing && !s.recording; break;
      case What::Loop: on = s.loop; break;
      case What::Teach: on = s.teach; break;
      case What::Torque: on = s.torque; break;
      case What::Home: on = s.homing; break;
      case What::Gain: v = (int)o.lo + ((int)s.gain * ((int)o.hi - (int)o.lo) + 500) / 1000; break;
    }
    if ((What)o.what != What::Pos && (What)o.what != What::Gain) v = on ? o.hi : o.lo;
    if (o.sent == v) continue;
    uint8_t m[3] = { (uint8_t)(o.isNote ? 0x90 | nc : 0xB0 | c), (uint8_t)o.num, (uint8_t)v };
    if (!send(ctx, m, 3)) return;
    o.sent = (int16_t)v;
  }
  for (int i = 0; i < _nMotor; ++i) {                      // not part of the 1 s refresh: a fader that is in place gets no message
    Motor& f = _motor[i]; if (f.touched || f.hold) continue;
    int v12 = s.motor[i] >= 0 ? s.motor[i] : f.ch ? s.val[f.ch - 1] : (int)((int32_t)s.gain * VMAX / 1000);
    int v = (v12 * 127 + VMAX / 2) / VMAX;
    if (f.sent == v) continue;
    int d = v12 - f.sent * VMAX / 127; if (d < 0) d = -d;
    if (f.sent >= 0 && d < 24 && v != 0 && v != 127) continue;   // a step is 32: without this a measured position on the edge of a step makes the motor buzz
    uint8_t m[3] = { (uint8_t)(0xB0 | c), f.cc, (uint8_t)v };
    if (!send(ctx, m, 3)) return;
    f.sent = (int16_t)v; f.echo = ECHO_N;
  }
}

} // namespace Anim
