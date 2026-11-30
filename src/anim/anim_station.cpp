#include "anim_station.h"
#include "anim_web.h"
#include "anim_disk.h"
static_assert(Anim::MapGraph::MAX_CH == Anim::CH, "mapping graph outputs and station channels must match");
#include "../config.h"
#include "../drivers/oled_ui.h"
#include "../drivers/servo_bus.h"
#include "../drivers/usb_host_engine.h"
#include "anim_pca.h"
#include <SerialPIO.h>

AnimStation animStation;

using namespace Anim;

namespace {
// RC servo: animation value -> PCA9685 ticks (20 ms = 4096 ticks); 150..480 as on the Arduino-Mega station (~0.73 .. 2.34 ms).
constexpr uint16_t SERVO_MIN_TICKS = 150, SERVO_MAX_TICKS = 480;
constexpr uint32_t FRAME_MS        = 20;       // 50 Hz servo update
constexpr uint32_t FEEDBACK_MS     = 40;       // 25 Hz LED / ring refresh
constexpr uint32_t STEP_MS         = 100;      // one step forward / back
constexpr uint16_t ST_SPEED        = 2400;     // ST3215 speed while streaming positions (steps/s)
constexpr uint8_t  ST_ACC          = 30;
constexpr int      PICKUP_WINDOW   = 160;      // soft take-over: panel control must come within 4 % of the servo

Pca9685   pca(Wire1, HW::PCA_ADDR);
SerialPIO trsMidi(NOPIN, HW::MIDI_IN_PIN);     // RX only; the opto-coupler output idles high
char      panelBuf[6144];

uint16_t toTicks(int raw) { if (raw < 0) raw = 0; if (raw > VMAX) raw = VMAX; return SERVO_MIN_TICKS + (uint32_t)raw * (SERVO_MAX_TICKS - SERVO_MIN_TICKS) / VMAX; }

enum { I_PLAY, I_REC, I_LOOP, I_CH, I_ARM, I_MUTE, I_SOLO, I_TEACH, I_DELETE, I_BACK };
}

// ---------------------------------------------------------------------------
void AnimStation::begin(bool) {
  for (int c = 0; c < CH; ++c) { _torque[c] = -1; _pk[c] = false; _gainSent[c] = -1; _rdLo[c] = _rdHi[c] = -1; }
  memset(_mon, 0, sizeof(_mon));
  pinMode(HW::PCA_OE_PIN, OUTPUT);
  digitalWrite(HW::PCA_OE_PIN, HIGH);                   // outputs off until the first frame is written
  _pcaOk = pca.begin(HW::PCA_SDA_PIN, HW::PCA_SCL_PIN);
  _store.begin();
  _eng.newTake("");
  loadRobotCfg();
  buildProfileList();
  mapAutoload();
  for (int i = 0; i < _nProf; ++i) if (!_prof[i].hid && _prof[i].builtin == 0) { loadProfile(i, false); break; }   // default: nanoKONTROL2
  writeOutputs();
  digitalWrite(HW::PCA_OE_PIN, LOW);                    // RC servos live (all at centre)
  _lastFrame = millis();
}

void AnimStation::say(const char* m, uint32_t ms) { strncpy(_msg, m, sizeof(_msg) - 1); _msg[sizeof(_msg) - 1] = 0; _msgUntil = millis() + ms; }

void AnimStation::monPush(const char* m) {
  memmove(_mon[0], _mon[1], sizeof(_mon[0])); memmove(_mon[1], _mon[2], sizeof(_mon[0]));
  strncpy(_mon[2], m, sizeof(_mon[2]) - 1); _mon[2][sizeof(_mon[2]) - 1] = 0;
  Serial.println(m);
}

// ------------------------------------------------------------------ robot --
void AnimStation::applyRobot(int idx, bool save) {
  _robotIdx = idx; robotPreset(idx, _robot);
  for (int c = 0; c < CH; ++c) { _torque[c] = -1; _rdLo[c] = _rdHi[c] = -1; }
  if (save) { char t[32]; snprintf(t, sizeof t, "preset,%s\n", robotPresetFile(idx)); _store.writeText("/anim/robot.cfg", t); }
  if (_servoIo) stSetup();                              // re-read positions and joint ranges of the new preset
  invalidatePickup();
  crsfFollowPreset();
}

void AnimStation::loadRobotCfg() {
  robotPreset(0, _robot);
  static char buf[512]; size_t n = 0;
  if (_store.readText("/anim/robot.cfg", buf, sizeof buf, n) && parseRobotCfg(buf, n, _robot)) {
    _robotIdx = robotPresetByName(_robot.name) >= 0 ? robotPresetByName(_robot.name) : 0;
  }
}

Anim::ChanCfg AnimStation::eff(int c) const {
  ChanCfg cc = _robot.ch[c];
  if (_rangeAuto && cc.tgt == Tgt::St && cc.lo == 0 && cc.hi == VMAX && _rdLo[c] >= 0) { cc.lo = (uint16_t)_rdLo[c]; cc.hi = (uint16_t)_rdHi[c]; }
  return cc;
}

void AnimStation::invalidatePickup() { for (int c = 0; c < CH; ++c) _pk[c] = hasSt(c); }

bool AnimStation::teachLocked(int ch) const {           // joint released for hand-guiding: panel controls must not fight the user
  return _teach && hasSt(ch) && _eng.arm[ch] && _eng.state() != Engine::State::Play;
}

void AnimStation::stSetup() {
  st3215Bus.setScsMode(false);
  st3215Bus.setBaud(HW::SERVO_BAUD);
  _stErr = 0;
  for (int c = 0; c < CH; ++c) {                        // start from where the arm really is: no jump
    _torque[c] = -1; _gainSent[c] = -1; _rdLo[c] = _rdHi[c] = -1;
    if (!hasSt(c)) continue;
    uint8_t id = _robot.ch[c].id, rid; int mn = 0, mx = 0, tl, co, mode, bi;
    if (st3215Bus.loadConfig(id, rid, mn, mx, tl, co, mode, bi) && mn >= 0 && mx <= 4095 && mx - mn >= 100) { _rdLo[c] = (int16_t)mn; _rdHi[c] = (int16_t)mx; }   // 0/0 = limits off -> full circle
  }
  for (int c = 0; c < CH; ++c) {
    if (!hasSt(c)) continue;
    int p = st3215Bus.readPosition(_robot.ch[c].id);
    if (p >= 0) { _eng.live[c] = rawToVal(eff(c), p); _eng.out[c] = _eng.live[c]; _stOnline = true; }
  }
  invalidatePickup();
}

void AnimStation::servoFrame(uint32_t now) {
  if (!_servoIo) return;
  for (int c = 0; c < CH; ++c) {                        // 1) hand-guided joints: read where the user moved them
    if (!hasSt(c)) continue;
    uint8_t id = _robot.ch[c].id;
    bool limp = teachLocked(c);
    if (limp) {
      if (_torque[c] != 0) { st3215Bus.torqueEnable(id, false); _torque[c] = 0; }
      int p = st3215Bus.readPosition(id);
      if (p >= 0) { _eng.setLive(c, rawToVal(eff(c), p), now); _stErr = 0; _stOnline = true; }
      else if (_stErr < 250) ++_stErr;
    } else if (_torque[c] != 1) {                       // joint becomes stiff again: hold the CURRENT pose first, then engage
      int p = st3215Bus.readPosition(id);
      if (p >= 0) { st3215Bus.setPosition(id, p, ST_SPEED, ST_ACC); _eng.live[c] = rawToVal(eff(c), p); _eng.out[c] = _eng.live[c]; _pk[c] = true; }
      st3215Bus.torqueEnable(id, true); _torque[c] = 1;
    }
  }
  // 2) master gain: independent of transport state, teach mode and soft take-over.  Re-sent after (re)connect;
  //    at most two servo writes per frame so a missing servo cannot stall the bus.
  for (int k = 0, sent = 0; k < CH && sent < 2; ++k) {
    int c = (_gainRR + k) % CH;
    if (!hasSt(c) || _gainSent[c] == _gain) continue;
    ++sent; _gainRR = (uint8_t)((c + 1) % CH);
    if (st3215Bus.setTorqueLimit(_robot.ch[c].id, _gain)) _gainSent[c] = (int16_t)_gain;
  }
}

void AnimStation::writeOutputs() {
  for (int c = 0; c < CH; ++c) {
    const ChanCfg cc = eff(c);
    if (cc.tgt == Tgt::Pca) { if (_pcaOk) pca.setTicks(cc.id, toTicks(valToRaw(cc, _eng.out[c]))); }
    else if (cc.tgt == Tgt::St && _servoIo && _torque[c] == 1) {
      if (!st3215Bus.setPosition(cc.id, valToRaw(cc, _eng.out[c]), ST_SPEED, ST_ACC)) { if (_stErr < 250) ++_stErr; } else _stErr = 0;
    }
  }
}

// ------------------------------------------------------------------ mapping graph
void AnimStation::mapEarly(uint32_t now) {
  _map.step(false);
  for (int c = 0; c < CH; ++c) {
    if (!_map.used(c) || _map.isLate(c) || _robot.ch[c].tgt == Tgt::Off || teachLocked(c)) continue;
    int v = _map.ticks(c); if (v < 0) v = 0; if (v > VMAX) v = VMAX;
    _eng.setLive(c, (uint16_t)v, now);
  }
}

void AnimStation::mapLate() {
  for (int c = 0; c < CH; ++c) _map.setChan(c, (float)_eng.out[c] / (float)VMAX);
  _map.step(true);
  for (int c = 0; c < CH; ++c) {
    if (!_map.isLate(c) || _robot.ch[c].tgt == Tgt::Off || teachLocked(c)) continue;
    int v = _map.ticks(c); if (v < 0) v = 0; if (v > VMAX) v = VMAX;
    _eng.out[c] = (uint16_t)v;                             // overlay: replaces the mixed output, the recording is untouched
  }
}

size_t AnimStation::robotJson(char* buf, size_t cap) {
  size_t k = 0;
  k += snprintf(buf + k, cap - k, "{\"idx\":%d,\"name\":\"%s\",\"presets\":[", _robotIdx, robotPresetName(_robotIdx));
  for (int i = 0; i < ROBOT_PRESETS; ++i) k += snprintf(buf + k, cap - k, "%s\"%s\"", i ? "," : "", robotPresetName(i));
  k += snprintf(buf + k, cap - k, "],\"ch\":[");
  for (int c = 0; c < CH && k + 24 < cap; ++c) {
    ChanCfg e = eff(c); int t = e.tgt == Tgt::Pca ? 1 : e.tgt == Tgt::St ? 2 : e.tgt == Tgt::Crsf ? 3 : 0;
    k += snprintf(buf + k, cap - k, "%s[%d,%d,%d]", c ? "," : "", t, (int)e.lo, (int)e.hi);
  }
  k += snprintf(buf + k, cap - k, "]}");
  return k >= cap ? 0 : k;
}

bool AnimStation::robotSelect(const char* name, char* msg, size_t n) {
  int idx = robotPresetByName(name);
  if (idx < 0) { for (int i = 0; i < ROBOT_PRESETS; ++i) if (!strcasecmp(name, robotPresetName(i))) idx = i; }
  if (idx < 0) { snprintf(msg, n, "unknown robot '%s'", name); return false; }
  applyRobot(idx, true);
  snprintf(msg, n, "robot: %s", robotPresetName(idx));
  return true;
}

bool AnimStation::mapLoadText(const char* json, size_t len, const char* name, char* msg, size_t n) {
  char err[64] = "";
  if (!_map.load(json, len, err, sizeof err)) { snprintf(msg, n, "%s", err); return false; }   // a bad graph is rejected; the running one keeps running
  _mapOn = true; _mapSrc = MapSrc::Other;                  // callers refine this: disk / wifi / serial
  _link.remember(json, len);
  strncpy(_mapName, name, sizeof _mapName - 1); _mapName[sizeof _mapName - 1] = 0;
  snprintf(msg, n, "%d blocks, %d wires", _map.nodeCount(), _map.wireCount());
  return true;
}

bool AnimStation::mapLoad(const char* name, char* msg, size_t n) {
  static char buf[8192];                                   // static: core-0 stack is only 4 kB
  char path[40]; size_t len = 0;
  size_t nl = strlen(name);
  bool hasExt = nl > 5 && !strcasecmp(name + nl - 5, ".json");
  snprintf(path, sizeof path, "/maps/%s%s", name, hasExt ? "" : ".json");
  if (!_store.readText(path, buf, sizeof buf, len)) {
    for (int i = 0; i < BUILTIN_MAP_COUNT; ++i) if (!strcasecmp(BUILTIN_MAPS[i].name, name)) {      // not on the card: use the copy in the firmware
      bool ok = mapLoadText(BUILTIN_MAPS[i].text, strlen(BUILTIN_MAPS[i].text), name, msg, n);
      if (ok) _mapSrc = MapSrc::Disk;
      return ok;
    }
    snprintf(msg, n, "cannot read %s", path); return false;
  }
  if (len >= sizeof buf - 1) { snprintf(msg, n, "file too big (8 kB max)"); return false; }
  bool ok = mapLoadText(buf, len, name, msg, n);
  if (ok) _mapSrc = MapSrc::Disk;
  return ok;
}

bool AnimStation::mapWriteFile(const char* name, const char* text, char* msg, size_t n) {
  char path[40]; snprintf(path, sizeof path, "/maps/%s.json", name);
  if (!_store.writeText(path, text)) { snprintf(msg, n, "cannot write %s (SD card?)", path); return false; }
  snprintf(msg, n, "saved %s", path); return true;
}

int AnimStation::mapList(char names[][24], int max) {
  int k = _store.listMaps(names, max);
  for (int i = 0; i < k; ++i) { size_t l = strlen(names[i]); if (l > 5) names[i][l - 5] = 0; }   // strip ".json"
  return k;
}

void AnimStation::mapAutoload() {                           // /maps/default.json is loaded at boot when present
  char m[48];
  if (mapLoad("default", m, sizeof m)) Serial.printf("[map] default.json loaded: %s\n", m);
}

// ------------------------------------------------------------------ panels -
void AnimStation::buildProfileList() {
  _nProf = 0;
  static Panel tmp;                // 4.4 kB: must NOT live on the stack (core stacks are 4 kB and adjacent on this chip)
  auto add = [&](const char* file, int builtin, const char* text, size_t len) {
    if (_nProf >= 16) return;
    tmp.parse(text, len);
    ProfileRef& r = _prof[_nProf++];
    strncpy(r.name, tmp.name(), sizeof r.name - 1); r.name[sizeof r.name - 1] = 0;
    r.builtin = (int8_t)builtin; strncpy(r.file, file, sizeof r.file - 1); r.file[sizeof r.file - 1] = 0; r.hid = tmp.isHid();
    strncpy(r.map, tmp.mapName(), sizeof r.map - 1); r.map[sizeof r.map - 1] = 0;
    r.nUsb = (uint8_t)(tmp.usbCount() > 4 ? 4 : tmp.usbCount());
    for (int k = 0; k < r.nUsb; ++k) { r.vid[k] = tmp.usbVid(k); r.pid[k] = tmp.usbPid(k); }
  };
  for (int i = 0; i < BUILTIN_PROFILE_COUNT; ++i) add("", i, BUILTIN_PROFILES[i].text, strlen(BUILTIN_PROFILES[i].text));
  static char names[8][24];
  int n = _store.listPanels(names, 8);
  for (int i = 0; i < n; ++i) {
    char path[40]; snprintf(path, sizeof path, "/panels/%s", names[i]);
    size_t len;
    if (_store.readText(path, panelBuf, sizeof panelBuf, len)) add(names[i], -1, panelBuf, len);
  }
}

bool AnimStation::loadProfile(int i, bool manual) {
  if (i < 0 || i >= _nProf) return false;
  static Panel tmp;
  bool ok;
  if (_prof[i].builtin >= 0) ok = tmp.parse(BUILTIN_PROFILES[_prof[i].builtin].text, strlen(BUILTIN_PROFILES[_prof[i].builtin].text));
  else {
    char path[40]; snprintf(path, sizeof path, "/panels/%s", _prof[i].file); size_t len;
    if (!_store.readText(path, panelBuf, sizeof panelBuf, len)) return false;
    ok = tmp.parse(panelBuf, len);
  }
  if (!ok) return false;
  if (tmp.isHid()) { _ph = tmp; _hidProf = i; } else { _pm = tmp; _midiProf = i; _forceFb = true; if (usbHost.midiMounted()) _pm.sendInit(sendTrampoline, this); }
  _selProf = i;
  if (manual) { if (_prof[i].hid) _pinHid = i; else _pinMidi = i; }
  applyPanelMap(i);
  invalidatePickup();
  return true;
}

void AnimStation::applyPanelMap(int i) {                 // a panel can bring its own graph ("map,<name>"); a panel without one gives the channels back
  const char* nm = _prof[i].map;
  if (nm[0]) {
    if (_mapOn && _mapSrc == MapSrc::Panel && !strcmp(_mapName, nm)) return;      // already running (device re-plugged): keep the graph state
    char m[48];
    if (mapLoad(nm, m, sizeof m)) { _mapSrc = MapSrc::Panel; _mapPanelHid = _prof[i].hid; Serial.printf("[panel] %s -> graph '%s' (%s)\n", _prof[i].name, nm, m); }
    else Serial.printf("[panel] %s: graph '%s' not loaded: %s\n", _prof[i].name, nm, m);
  } else if (_mapOn && _mapSrc == MapSrc::Panel && _mapPanelHid == _prof[i].hid) { mapEnable(false); Serial.printf("[panel] %s: panel graph off (1:1)\n", _prof[i].name); }
}

void AnimStation::autoSelect(int slot) {
  uint16_t v = usbHost.vid(slot), p = usbHost.pid(slot);
  char m[22]; snprintf(m, sizeof m, "USB %04X:%04X", v, p); monPush(m);
  for (int i = 0; i < _nProf; ++i)
    for (int k = 0; k < _prof[i].nUsb; ++k)
      if (_prof[i].vid[k] == v && _prof[i].pid[k] == p) {
        int pin = _prof[i].hid ? _pinHid : _pinMidi;
        if (pin >= 0 && pin != i) { snprintf(m, sizeof m, "kept %.15s", _prof[pin].name); monPush(m); if (_monSerial) Serial.printf("[panel] %s plugged in, keeping the panel you chose: %s\n", _prof[i].name, _prof[pin].name); return; }
        if (loadProfile(i, false)) { snprintf(m, sizeof m, "-> %.17s", _prof[i].name); monPush(m); say(_prof[i].name, 2000); } return; }
}

uint32_t AnimStation::frameMs() { return FRAME_MS; }
uint32_t AnimStation::feedbackMs() { return FEEDBACK_MS; }
bool AnimStation::sendTrampoline(void* ctx, const uint8_t* m, uint8_t n) {
  bool ok = usbHost.sendMidi(m, n);
  AnimStation* a = (AnimStation*)ctx;
  if (a) { if (ok) { ++a->_fbSent; for (uint8_t i = 0; i < 3; ++i) a->_fbLast[i] = i < n ? m[i] : 0; } else ++a->_fbRefused; }
  return ok;
}

void AnimStation::panelFeedback(uint32_t now) {
  bool mounted = usbHost.midiMounted();
  if (mounted && !_midiWasMounted) { _forceFb = true; if (_midiProf >= 0) _pm.sendInit(sendTrampoline, this); }
  _midiWasMounted = mounted;
  if (!_fbOn || !mounted || _midiProf < 0 || now - _lastFb < FEEDBACK_MS) return;
  _lastFb = now; ++_fbRuns;
  if (now - _fbRefresh >= 1000) { _fbRefresh = now; _forceFb = true; }   // resend everything once a second: a message the panel missed can't leave a ring stale
  PanelState s;
  for (int c = 0; c < CH; ++c) { s.val[c] = _eng.out[c]; s.arm[c] = _eng.arm[c]; s.mute[c] = _eng.mute[c]; s.solo[c] = _eng.solo[c]; }
  if (_mapOn) for (int c = 0; c < CH; ++c) {            // channel without a servo: its ring shows the graph knob "cc c+1" (e.g. X-Touch 7 / 8 = IK reach / height)
    float k; if (_robot.ch[c].tgt == Tgt::Off && _map.knobValue(Anim::MapGraph::CC, (uint8_t)(c + 1), k)) s.val[c] = (uint16_t)(k * (float)VMAX + 0.5f);
  }
  s.playing = _eng.state() == Engine::State::Play; s.recording = _eng.state() == Engine::State::Rec; s.loop = _eng.loop; s.teach = _teach;
  _pm.feedback(s, sendTrampoline, this, _forceFb);
  _forceFb = false;
}

void AnimStation::pollTrsMidi() {
  static uint8_t status = 0, d1 = 0; static int need = 0, got = 0;
  while (trsMidi.available()) {
    uint8_t b = (uint8_t)trsMidi.read();
    if (b >= 0xF8) continue;                            // real-time: ignore
    if (b & 0x80) { status = b; got = 0; need = ((b & 0xF0) == 0xC0 || (b & 0xF0) == 0xD0) ? 1 : (b >= 0xF0 ? 0 : 2); continue; }
    if (!status || !need) continue;
    if (got == 0) { d1 = b; got = 1; if (need == 1) { got = 0; onMidi(status, d1, 0); } }
    else { got = 0; onMidi(status, d1, b); }
  }
}

void AnimStation::latMark(uint32_t evtUs) {
  if (!_latOn || _latPending) return;                    // oldest unserved event of the frame = worst case
  _latPending = true; _latEvtUs = evtUs; _latPickUs = micros();
}

void AnimStation::latReset() {
  _latUsb = _latWait = _latWrite = _latTotal = _latLoop = _latPeriod = _latFbMsg = LatStat();
  for (int i = 0; i < 6; ++i) _latBin[i] = 0;
  _latPending = false; _latLastTick = _latLastFrame = 0;
}

void AnimStation::onMidi(uint8_t status, uint8_t d1, uint8_t d2) {
  latMark(_latCurEvt);
  if (_mapOn) {
    uint8_t t = status & 0xF0, ch = (uint8_t)((status & 0x0F) + 1);
    if (t == 0xB0)      _map.feedControl(Anim::MapGraph::CC, ch, d1, d2 / 127.0f);
    else if (t == 0x90) _map.feedControl(Anim::MapGraph::NOTE, ch, d1, d2 / 127.0f);
    else if (t == 0x80) _map.feedControl(Anim::MapGraph::NOTE, ch, d1, 0.0f);
  }
  if (_screen == Screen::Monitor) { char m[22]; snprintf(m, sizeof m, "M %02X %02X %02X", status, d1, d2); monPush(m); }
  if (_monSerial) {
    const char* nm = "?"; switch (status & 0xF0) { case 0x80: nm = "NoteOff"; break; case 0x90: nm = "NoteOn"; break; case 0xA0: nm = "PolyAT"; break;
      case 0xB0: nm = "CC"; break; case 0xC0: nm = "PC"; break; case 0xD0: nm = "ChanAT"; break; case 0xE0: nm = "PitchBend"; break; }
    Serial.printf("[%lu] MIDI %02X %02X %02X  ch%u %s %u %u\n", (unsigned long)millis(), status, d1, d2, (status & 0x0F) + 1, nm, d1, d2);
  }
  if (_midiProf >= 0) _pm.onMidi(status, d1, d2, *this);
}

void AnimStation::onHostEvent(const HostInputEvent& e) {
  char m[22];
  switch (e.type) {
    case HostEvtType::Connected:    autoSelect(e.devIndex); break;
    case HostEvtType::Disconnected: snprintf(m, sizeof m, "USB unplugged"); monPush(m); break;
    case HostEvtType::MidiCC: case HostEvtType::MidiNoteOn: case HostEvtType::MidiNoteOff: case HostEvtType::MidiOther:
      _latCurEvt = e.tUs; onMidi(e.status, e.index, (uint8_t)e.value); _latCurEvt = 0; break;
    case HostEvtType::HidAxis:
      if (_monSerial) Serial.printf("[%lu] HID axis %u = %d\n", (unsigned long)millis(), e.index, e.value);
      if (_screen == Screen::Monitor) { snprintf(m, sizeof m, "AX%u %d", e.index, e.value); monPush(m); }
      latMark(0);
      if (_mapOn) _map.feedControl(Anim::MapGraph::AXIS, 0, e.index, (e.value + 32767) / 65534.0f);
      if (_hidProf >= 0) _ph.onAxis(e.index, e.value);
      break;
    case HostEvtType::HidButton:
      if (_monSerial) Serial.printf("[%lu] HID button %u = %d\n", (unsigned long)millis(), e.index, e.value);
      if (_screen == Screen::Monitor) { snprintf(m, sizeof m, "BTN%u %d", e.index, e.value); monPush(m); }
      latMark(0);
      if (_mapOn) _map.feedControl(Anim::MapGraph::BTN, 0, e.index, e.value ? 1.0f : 0.0f);
      if (_hidProf >= 0) _ph.onButton(e.index, e.value != 0, *this);
      break;
  }
}

// ------------------------------------------------------------------ PanelHost
void AnimStation::setValue(int ch, int v) {
  if (ch < 0 || ch >= CH || _robot.ch[ch].tgt == Tgt::Off || teachLocked(ch) || mapOwns(ch)) return;
  if (_pk[ch]) {                                         // soft take-over: ignore the control until it is near the servo
    int cur = _eng.out[ch];
    if (abs(v - cur) > PICKUP_WINDOW) return;
    _pk[ch] = false;
  }
  _eng.setLive(ch, (uint16_t)v, millis());
}

void AnimStation::nudge(int ch, int d) {
  if (ch < 0 || ch >= CH || _robot.ch[ch].tgt == Tgt::Off || teachLocked(ch) || mapOwns(ch)) return;
  int v = (int)_eng.live[ch] + d; if (v < 0) v = 0; if (v > VMAX) v = VMAX;
  _eng.setLive(ch, (uint16_t)v, millis());
}

void AnimStation::setKnob(int ch, int v7) { _eng.setKnob(ch, (uint8_t)v7); }

void AnimStation::toggle(Act w, int ch) {
  if (ch < 0 || ch >= CH) return;
  if (w == Act::Arm)  { if (_eng.state() != Engine::State::Rec && _robot.ch[ch].tgt != Tgt::Off) { _eng.arm[ch] = !_eng.arm[ch]; invalidatePickup(); } }
  if (w == Act::Mute) _eng.mute[ch] = !_eng.mute[ch];
  if (w == Act::Solo) _eng.solo[ch] = !_eng.solo[ch];
}

void AnimStation::armAll() {
  if (_eng.state() == Engine::State::Rec) return;
  bool any = false; for (int c = 0; c < CH; ++c) any |= _eng.arm[c];
  for (int c = 0; c < CH; ++c) _eng.arm[c] = !any && _robot.ch[c].tgt != Tgt::Off;
  invalidatePickup();
}

void AnimStation::transport(Act a) {
  switch (a) {
    case Act::Play:       doPlay(); break;
    case Act::PlayToggle: if (_eng.state() == Engine::State::Play) doStop(); else doPlay(); break;
    case Act::Stop:       doStop(); break;
    case Act::Rec:        doRec(); break;
    case Act::RecToggle:  if (_eng.state() == Engine::State::Rec) doStop(); else doRec(); break;
    case Act::Loop:       _eng.loop = !_eng.loop; break;
    case Act::Home:       _eng.stop(millis()); autoSave(); _eng.home(); invalidatePickup(); break;
    case Act::Teach: {
      _teach = !_teach; for (int c = 0; c < CH; ++c) _torque[c] = -1;
      if (_teach) {                                      // joints are only released when armed: arm every servo joint if nothing is armed yet
        bool any = _eng.state() == Engine::State::Rec; for (int c = 0; c < CH; ++c) any |= _eng.arm[c];
        _teachArmed = false;
        if (!any) { for (int c = 0; c < CH; ++c) if (hasSt(c)) { _eng.arm[c] = true; _teachArmed = true; } invalidatePickup(); }
        say(!_servoIo ? "Teach ON (servo IO off!)" : _teachArmed ? "Teach: joints limp" : "Teach ON (armed joints)");
      } else {
        if (_teachArmed && _eng.state() != Engine::State::Rec) { for (int c = 0; c < CH; ++c) if (hasSt(c)) _eng.arm[c] = false; invalidatePickup(); }
        _teachArmed = false;
        say("Teach OFF");
      }
      break; }
    default: break;
  }
}

void AnimStation::step(int dir) { _eng.step(dir, STEP_MS, millis()); invalidatePickup(); }
void AnimStation::jog(int ms)   { if (ms) { _eng.step(ms > 0 ? +1 : -1, (uint32_t)abs(ms), millis()); invalidatePickup(); } }
void AnimStation::gain(int g) {
  g = constrain(g, 0, 1000);
  if (g == _gain) return;
  _gain = g;
  char m[22]; snprintf(m, sizeof m, "Gain %d%%", (g + 5) / 10); say(m, 700);
}

void AnimStation::scrub(int v12) { _eng.seek((uint32_t)((uint64_t)_eng.take().lenMs * (uint32_t)v12 / VMAX), millis()); invalidatePickup(); }

// ------------------------------------------------------------------ transport
void AnimStation::doPlay() { if (!_eng.play(millis())) say("Nothing to play"); else invalidatePickup(); }

void AnimStation::doRec() {
  bool any = false; for (int c = 0; c < CH; ++c) any |= _eng.arm[c];
  if (!any && _robot.autoArm) { for (int c = 0; c < CH; ++c) _eng.arm[c] = _robot.ch[c].tgt != Tgt::Off; any = true; say("All joints armed"); }
  if (!_eng.record(millis())) say("Arm a channel first");
}

void AnimStation::doStop() {
  Engine::State st = _eng.state();
  _eng.stop(millis());
  if (st == Engine::State::Stop) { _eng.home(); invalidatePickup(); }    // stop on a stopped station = rewind
  autoSave();
}

void AnimStation::autoSave() {
  if (!_eng.dirty) return;
  if (!_eng.take().name[0]) { char n[NAME_LEN + 1]; _store.uniqueName(n, sizeof n); strcpy(_eng.take().name, n); }
  if (_store.save(_eng.take())) { _eng.dirty = false; say("Saved"); }
  else say(_store.mounted() ? "SD write failed!" : "No SD - not saved", 2500);
}

// ------------------------------------------------------------------ CRSF ---
bool AnimStation::crsfSet(bool on, char* msg, size_t n) {
  if (on == _crsfOn) { snprintf(msg, n, "CRSF already %s", on ? "on" : "off"); return true; }
  if (!on) {
    digitalWrite(HW::AX_EN_PIN, LOW); Serial1.end(); _crsfOn = false;
    snprintf(msg, n, "CRSF off - no more frames (the receiver will go into failsafe)");
    return true;
  }
  bool crs = false;
  for (int c = 0; c < CH; ++c) if (_robot.ch[c].tgt == Tgt::Crsf) crs = true;
  if (!crs) { snprintf(msg, n, "no channel targets CRSF: 'robot preset crsf' or 'robot set <ch> crsf <id>'"); return false; }
  pinMode(HW::AX_EN_PIN, OUTPUT); digitalWrite(HW::AX_EN_PIN, LOW);      // listen
  Serial1.end();                                                          // UART0 is shared with the RS485 port (GP0/GP1): take it over for the TTL port
  Serial1.setTX(HW::AX_TX_PIN); Serial1.setRX(HW::AX_RX_PIN);
  Serial1.begin(420000);
  _crsfOn = true; _crsfNext = micros(); _crsfFrames = 0; _crsfTxEnd = 0; _crsfRx = CrsfRx();
  snprintf(msg, n, "CRSF on: %u Hz on the TTL port (GP%u TX / GP%u RX, EN GP%u)", (unsigned)_crsfHz, (unsigned)HW::AX_TX_PIN, (unsigned)HW::AX_RX_PIN, (unsigned)HW::AX_EN_PIN);
  return true;
}

void AnimStation::crsfFollowPreset() {           // the robot setting acts as the protocol selector: CRSF robot = ELRS output on, anything else = off
  if (!_trsStarted) return;                       // before start-up has finished: tick() calls this again
  bool want = false;
  for (int c = 0; c < CH; ++c) if (_robot.ch[c].tgt == Tgt::Crsf) want = true;
  if (want == _crsfOn) return;
  char m[100]; crsfSet(want, m, sizeof m); say(want ? "CRSF output on" : "CRSF output off", 2000);
}

void AnimStation::crsfService() {
  if (!_crsfOn) return;
  uint32_t us = micros();
  if (_crsfTxEnd && (int32_t)(us - _crsfTxEnd) >= 0) { digitalWrite(HW::AX_EN_PIN, LOW); _crsfTxEnd = 0; }   // last bit is out: back to listening
  if (!_crsfTxEnd) while (Serial1.available()) _crsfRx.feed((uint8_t)Serial1.read());       // telemetry from the module (nothing arrives while the buffer drives the line)
  if ((int32_t)(us - _crsfNext) < 0 || _crsfTxEnd) return;
  _crsfNext = us + 1000000UL / _crsfHz;
  for (int i = 0; i < CRSF_NCH; ++i) _crsfCh[i] = i == 4 ? CRSF_MIN : CRSF_MID;   // not driven: centre; channel 5 (index 4) = ARM in picoremote's layout stays DISARMED (min)
  for (int c = 0; c < CH; ++c) {
    const ChanCfg& cc = _robot.ch[c];
    if (cc.tgt != Tgt::Crsf || cc.id >= CRSF_NCH) continue;
    int r = valToRaw(cc, _eng.out[c]); _crsfCh[cc.id] = (uint16_t)(r < 0 ? 0 : r > 2047 ? 2047 : r);
  }
  uint8_t f[CRSF_FRAME]; crsfPack(_crsfCh, f);
  while (Serial1.available()) Serial1.read();                       // stale bytes
  digitalWrite(HW::AX_EN_PIN, HIGH);                                // buffer drives the line
  Serial1.write(f, CRSF_FRAME);                                     // 26 bytes fit the 32-byte FIFO: does not block
  _crsfTxEnd = micros() + (uint32_t)CRSF_FRAME * 24 + 130;          // 26 bytes x 23.8 us + margin, then release the line (no blocking flush)
  if (!_crsfTxEnd) _crsfTxEnd = 1;
  _crsfRx.reset(); ++_crsfFrames;
}

// ------------------------------------------------------------------ loop ---
void AnimStation::tick() {
  uint32_t now = millis();
  if (!_trsStarted && (usbHost.ready() || now > 3000)) { trsMidi.begin(31250); _trsStarted = true; }   // after PIO-USB has claimed its state machines
  if (_trsStarted) pollTrsMidi();
  if (_trsStarted && !_webChecked) { _webChecked = true; animWeb().autostart(); crsfFollowPreset(); }   // only with /wifi.txt line 3 = auto
  animWeb().tick();
  crsfService();
  uint32_t t0 = 0;
  if (_latOn) { t0 = micros(); if (_latLastTick) _latLoop.add(t0 - _latLastTick); _latLastTick = t0; }   // gap between passes = loop stalls (OLED, SD, CLI ...)
  if (now - _lastFrame < FRAME_MS) return;
  uint32_t dt = now - _lastFrame; _lastFrame = now;
  if (_hidProf >= 0) _ph.tick(dt, *this);
  servoFrame(now);
  if (_mapOn) mapEarly(now);
  Engine::State before = _eng.state();
  _eng.tick(now);
  if (_mapOn) mapLate();
  uint32_t tw = _latOn ? micros() : 0;
  writeOutputs();
  if (_latOn) {
    uint32_t te = micros();
    _latWrite.add(te - tw);
    if (_latLastFrame) _latPeriod.add(t0 - _latLastFrame);
    _latLastFrame = t0;
    if (_latPending) {
      _latPending = false;
      if (_latEvtUs) _latUsb.add(_latPickUs - _latEvtUs);
      _latWait.add(t0 - _latPickUs);
      uint32_t tot = te - (_latEvtUs ? _latEvtUs : _latPickUs);       // end of the last servo write (servo has the new target)
      _latTotal.add(tot);
      int b = tot < 5000 ? 0 : tot < 10000 ? 1 : tot < 20000 ? 2 : tot < 30000 ? 3 : tot < 50000 ? 4 : 5; ++_latBin[b];
    }
  }
  panelFeedback(now);
  if (before == Engine::State::Rec && _eng.state() == Engine::State::Stop) autoSave();      // take full (10 min)
  if (before == Engine::State::Play && _eng.state() == Engine::State::Stop) invalidatePickup();
}

// ------------------------------------------------------------------ UI -----
void AnimStation::enterUi() {
  _store.scan(); _screen = Screen::Menu; _menu = Menu::Main; _cursor = 0; _top = 0; _confirmDelete = false;   // the setup menu is the home screen
  _servoIo = true; stSetup();
}

void AnimStation::leaveUi() {
  _eng.stop(millis()); autoSave();
  for (int c = 0; c < CH; ++c) if (hasSt(c) && _servoIo) st3215Bus.setTorqueLimit(_robot.ch[c].id, 1000);   // other screens expect full torque
  for (int c = 0; c < CH; ++c) _gainSent[c] = -1;
  _servoIo = false;
}

void AnimStation::newTake() {
  char n[NAME_LEN + 1]; _store.uniqueName(n, sizeof n);
  _eng.stop(millis());
  _eng.newTake(n);
  for (int c = 0; c < CH; ++c) { _eng.arm[c] = false; _eng.mute[c] = false; _eng.solo[c] = false; }
  _currentFile = -1; _screen = Screen::Take; _item = I_REC; _sel = 0;
  invalidatePickup();
}

void AnimStation::openFile(int idx) {
  _eng.stop(millis());
  if (!_store.load(_store.entry(idx), _eng.take())) { say("Cannot read file", 2000); return; }
  _eng.rescan();
  _eng.dirty = false;
  for (int c = 0; c < CH; ++c) { _eng.arm[c] = false; _eng.mute[c] = false; _eng.solo[c] = false; }
  _currentFile = idx; _screen = Screen::Take; _item = I_PLAY; _sel = 0;
  invalidatePickup();
}

void AnimStation::itemText(int i, char* b, size_t n) const {
  switch (i) {
    case I_PLAY:   snprintf(b, n, "%s", _eng.state() == Engine::State::Play ? "Stop" : "Play"); break;
    case I_REC:    snprintf(b, n, "%s", _eng.state() == Engine::State::Rec  ? "Stop" : "Rec"); break;
    case I_LOOP:   snprintf(b, n, "Loop %s", _eng.loop ? "on" : "off"); break;
    case I_CH:     snprintf(b, n, "Channel %d", _sel + 1); break;
    case I_ARM:    snprintf(b, n, "Ch%d arm %s", _sel + 1, _eng.arm[_sel] ? "on" : "off"); break;
    case I_MUTE:   snprintf(b, n, "Ch%d mute %s", _sel + 1, _eng.mute[_sel] ? "on" : "off"); break;
    case I_SOLO:   snprintf(b, n, "Ch%d solo %s", _sel + 1, _eng.solo[_sel] ? "on" : "off"); break;
    case I_TEACH:  snprintf(b, n, "Hand-teach %s", _teach ? "on" : "off"); break;
    case I_DELETE: snprintf(b, n, "Delete take"); break;
    default:       snprintf(b, n, "Back to files"); break;
  }
}

void AnimStation::takeMenuClick() {
  switch (_item) {
    case I_PLAY:   transport(Act::PlayToggle); break;
    case I_REC:    transport(Act::RecToggle); break;
    case I_LOOP:   _eng.loop = !_eng.loop; break;
    case I_CH:     _sel = (_sel + 1) % CH; break;
    case I_ARM:    toggle(Act::Arm, _sel); break;
    case I_MUTE:   toggle(Act::Mute, _sel); break;
    case I_SOLO:   toggle(Act::Solo, _sel); break;
    case I_TEACH:  transport(Act::Teach); break;
    case I_DELETE: _confirmDelete = true; break;
    default:       doStop(); _screen = Screen::Files; _store.scan(); break;
  }
}

bool AnimStation::handleInput(int delta, bool sp, bool lp) {
  if (_screen == Screen::Disk) { if (sp || lp) { delay(100); rp2040.reboot(); } return false; }     // leave USB disk mode = reboot (eject the drive on the PC first)
  if (_screen == Screen::Monitor || _screen == Screen::Link) { if (sp || lp) _screen = Screen::Menu; return false; }
  if (_screen == Screen::Menu) {
    int& cur = _mcur[(int)_menu]; int total = menuCount();
    if (delta) cur = constrain(cur + delta, 0, total - 1);
    if (lp) {                                            // back one level
      if (_menu == Menu::Main) return false;             // root of the menu tree
      _menu = menuParent(_menu);
    } else if (sp) return menuClick(cur);
    return false;
  }
  if (_screen == Screen::Files) {
    int total = _store.count() + 1;                      // +1: "<new take>"
    if (delta) { _cursor = constrain(_cursor + delta, 0, total - 1); }
    if (_cursor < _top) _top = _cursor;
    if (_cursor > _top + 2) _top = _cursor - 2;
    if (lp) { openMenu(Menu::Main); return false; }      // setup menu: input, mapping, output, network, system
    if (sp) { if (_cursor == 0) newTake(); else openFile(_cursor - 1); }
    return false;
  }
  if (_confirmDelete) {
    if (sp) {
      if (_currentFile >= 0) _store.remove(_store.entry(_currentFile));
      _eng.stop(millis()); _eng.dirty = false; _confirmDelete = false; _screen = Screen::Files; _store.scan(); _cursor = 0; _top = 0;
      say("Deleted");
    } else if (lp || delta) _confirmDelete = false;
    return false;
  }
  if (delta) _item = ((_item + delta) % itemCount() + itemCount()) % itemCount();
  if (lp) {
    if (_eng.state() != Engine::State::Stop) doStop();
    else { _screen = Screen::Files; _store.scan(); }
  } else if (sp) takeMenuClick();
  return false;
}

// ------------------------------------------------------------------ draw ---
void AnimStation::render(OledUi& ui) {
  auto& g = ui.gfx();
  g.clearDisplay();
  g.setTextSize(1);
  g.setTextColor(SSD1306_WHITE);
  if (_screen == Screen::Files) renderFiles(ui); else if (_screen == Screen::Take) renderTake(ui); else if (_screen == Screen::Link) renderLink(ui); else if (_screen == Screen::Disk) renderDisk(ui); else if (_screen == Screen::Menu) renderMenu(ui); else renderMonitor(ui);
  g.display();
}

void AnimStation::renderFiles(OledUi& ui) {
  if (millis() < _msgUntil) { ui.compactStatus("Takes", _msg, -1, nullptr, -1, nullptr); return; }
  ui.compactList("Takes", _store.count() + 1, _cursor, false,
    [](const void* c, int i, char* o, size_t n) {
      const AnimStation* a = (const AnimStation*)c;
      if (i == 0) snprintf(o, n, a->_store.mounted() ? "<new take>" : "<new> NO SD!");
      else snprintf(o, n, "%s", a->_store.entry(i - 1).file);
    }, this);
}

bool AnimStation::diskMode(char* msg, size_t n) {
  if (_disk) { snprintf(msg, n, "USB disk already active"); return true; }
  _eng.stop(millis());
  if (_eng.dirty) { snprintf(msg, n, "unsaved take: save or discard it first"); return false; }
  animWeb().end();                                          // Wi-Fi page may read /www from the card
  _store.unmount();
  if (!AnimDisk::enter(msg, n)) { _store.begin(); return false; }
  _disk = true; _screen = Screen::Disk;
  return true;
}

void AnimStation::renderDisk(OledUi& ui) {
  auto& g = ui.gfx();
  g.setCursor(0, 0);  g.print("USB DISK");
  g.setCursor(0, 8);  g.print("SD card is a drive on");
  g.setCursor(0, 16); g.print("the PC. Eject it there,");
  g.setCursor(0, 24); g.print("click here = reboot");
}

const char* AnimStation::mapSrcName() const {
  if (!_mapOn) return "1:1";
  switch (_mapSrc) { case MapSrc::Disk: return "disk"; case MapSrc::Wifi: return "wifi"; case MapSrc::Serial: return "serial"; case MapSrc::Panel: return "panel"; default: return "other"; }
}

void AnimStation::mapsScan() {                           // names that start like the active panel (first 6 letters / digits) come first
  char all[12][24]; int k = _store.mounted() ? mapList(all, 12) : 0;
  char key[8] = ""; int kl = 0;
  if (_midiProf >= 0) for (const char* p = _prof[_midiProf].name; *p && kl < 6; ++p) if (isalnum((unsigned char)*p)) key[kl++] = (char)tolower((unsigned char)*p);
  key[kl] = 0;
  auto match = [&](const char* nm) { if (kl < 3) return false; int j = 0; for (const char* p = nm; *p && j < kl; ++p) { if (!isalnum((unsigned char)*p)) continue; if (tolower((unsigned char)*p) != key[j]) return false; ++j; } return j == kl; };
  _nMaps = 0;
  for (int pass = 0; pass < 2; ++pass) for (int i = 0; i < k; ++i) if (match(all[i]) == (pass == 0)) strcpy(_maps[_nMaps++], all[i]);
}

int AnimStation::menuCount() const {
  switch (_menu) { case Menu::Main: return 7; case Menu::Input: return 3; case Menu::Mapping: return 4; case Menu::Output: return 3; case Menu::System: return 2;
    case Menu::Panels: return _nProf + 1; case Menu::Robots: return ROBOT_PRESETS + 1; case Menu::Network: return 7; default: return _nMaps + 1; }
}

void AnimStation::menuText(int i, char* b, size_t n) const {
  switch (_menu) {
    case Menu::Main: {                                   // the main menu doubles as the status overview
      AnimWeb& w = animWeb(); char ip[20]; w.ip(ip, sizeof ip);
      switch (i) {
        case 0: snprintf(b, n, "Takes (%d)", _store.count()); break;
        case 1: snprintf(b, n, "Input %s", _nProf ? _prof[_selProf].name : "-"); break;
        case 2: snprintf(b, n, "Map %s", mapSrcName()); break;
        case 3: snprintf(b, n, "Out %s", _robot.name); break;
        case 4: if (w.mode() == AnimWeb::OFF) snprintf(b, n, "Wi-Fi off"); else snprintf(b, n, "WiFi %s", ip); break;
        case 5: snprintf(b, n, "Servo tools"); break;
        default: snprintf(b, n, "System"); break;
      }
      break; }
    case Menu::Input:
      if (i == 0) snprintf(b, n, "Panel %s >", _nProf ? _prof[_selProf].name : "-");
      else if (i == 1) snprintf(b, n, "MIDI/HID monitor");
      else snprintf(b, n, "Back");
      break;
    case Menu::Mapping:
      if (i == 0) snprintf(b, n, "%s", _mapOn ? "Graph on (click=off)" : (_map.active() ? "1:1 (click=graph)" : "1:1 no graph"));
      else if (i == 1) snprintf(b, n, "Src %s %s", mapSrcName(), _mapOn ? _mapName : "");
      else if (i == 2) snprintf(b, n, "Load from disk >");
      else snprintf(b, n, "Back");
      break;
    case Menu::Output:
      if (i == 0) snprintf(b, n, "Robot %s >", robotPresetName(_robotIdx));
      else if (i == 1) snprintf(b, n, "%s", _crsfOn ? "Link view" : "Link (no CRSF)");
      else snprintf(b, n, "Back");
      break;
    case Menu::System:
      if (i == 0) snprintf(b, n, "USB disk mode"); else snprintf(b, n, "Back");
      break;
    case Menu::Panels:
      if (i < _nProf) snprintf(b, n, "%c%s", (i == _selProf) ? '*' : ' ', _prof[i].name); else snprintf(b, n, "Back");
      break;
    case Menu::Robots:
      if (i < ROBOT_PRESETS) snprintf(b, n, "%c%s", (i == _robotIdx) ? '*' : ' ', robotPresetName(i)); else snprintf(b, n, "Back");
      break;
    case Menu::Network: {
      AnimWeb& w = animWeb(); char ip[20]; w.ip(ip, sizeof ip);
      switch (i) {
        case 0: snprintf(b, n, "%s", w.mode() == AnimWeb::OFF ? "Wi-Fi off: start" : "Wi-Fi on: stop"); break;
        case 1: snprintf(b, n, "%s", w.mode() == AnimWeb::AP ? "Access point" : w.mode() == AnimWeb::JOINED ? (w.linkUp() ? "Joined" : "Joined: LOST") : w.mode() == AnimWeb::AP_FALLBACK ? "AP (join failed)" : "-"); break;
        case 2: snprintf(b, n, "%s", w.mode() == AnimWeb::OFF ? "-" : w.ssid()); break;
        case 3: snprintf(b, n, "IP %s", ip); break;
        case 4: if (w.mode() == AnimWeb::JOINED) snprintf(b, n, "%d dBm", w.rssi()); else if (w.mode() == AnimWeb::OFF) snprintf(b, n, "-"); else snprintf(b, n, "pw %s", w.password()); break;
        case 5: snprintf(b, n, "Reconnect"); break;
        default: snprintf(b, n, "Back");
      }
      break; }
    default:
      if (i < _nMaps) snprintf(b, n, "%c%s", (_mapOn && _mapSrc == MapSrc::Disk && !strcmp(_mapName, _maps[i])) ? '*' : ' ', _maps[i]);
      else snprintf(b, n, "Back");
  }
}

bool AnimStation::menuClick(int i) {
  switch (_menu) {
    case Menu::Main:
      switch (i) {
        case 0: _store.scan(); _screen = Screen::Files; break;
        case 1: openMenu(Menu::Input); break;
        case 2: openMenu(Menu::Mapping); break;
        case 3: openMenu(Menu::Output); break;
        case 4: openMenu(Menu::Network); break;
        case 5: leaveUi(); return true;                  // servo-tester screens (scan bus, configure, ...) take over the bus
        default: openMenu(Menu::System); break;
      }
      break;
    case Menu::Input:
      if (i == 0) { _mcur[(int)Menu::Panels] = _selProf; _menu = Menu::Panels; }
      else if (i == 1) _screen = Screen::Monitor;
      else _menu = Menu::Main;
      break;
    case Menu::Mapping:
      if (i == 0) { if (_mapOn) mapEnable(false); else if (_map.active()) mapEnable(true); else say("No graph yet"); }
      else if (i == 2) { mapsScan(); _mcur[(int)Menu::Maps] = 0; _menu = Menu::Maps; }
      else if (i == 3) _menu = Menu::Main;
      break;
    case Menu::Output:
      if (i == 0) { _mcur[(int)Menu::Robots] = _robotIdx; _menu = Menu::Robots; }
      else if (i == 1) { if (_crsfOn) _screen = Screen::Link; else say("Robot: CRSF first"); }
      else _menu = Menu::Main;
      break;
    case Menu::System:
      if (i == 0) { if (_eng.state() == Engine::State::Stop) { char m[48]; if (!diskMode(m, sizeof m)) say(m, 3000); } }
      else _menu = Menu::Main;
      break;
    case Menu::Panels:
      if (i < _nProf) { if (loadProfile(i)) say(_prof[i].name); else { _selProf = i; say("Profile error"); } }
      _menu = Menu::Input;
      break;
    case Menu::Robots:
      if (i < ROBOT_PRESETS) { if (_eng.state() == Engine::State::Stop) { applyRobot(i, true); say(robotPresetName(i)); } else say("Stop the take first"); }
      _menu = Menu::Output;
      break;
    case Menu::Network:
      if (i == 0) { if (animWeb().running()) animWeb().end(); else { char m[96]; animWeb().begin(m, sizeof m); } }   // joining a network blocks up to ~15 s
      else if (i == 5) {                                        // re-read /wifi.txt and try again (joins, or falls back to the AP); the progress bar shows on the OLED
        char m[96]; if (animWeb().running()) animWeb().end(); animWeb().begin(m, sizeof m);
        say(animWeb().mode() == AnimWeb::JOINED ? "Joined" : animWeb().mode() == AnimWeb::AP_FALLBACK ? "Join failed: AP" : "Wi-Fi on", 2000);
      }
      else if (i == 6) _menu = Menu::Main;
      break;
    default:
      if (i < _nMaps) { char m[48]; bool ok = mapLoad(_maps[i], m, sizeof m); say(ok ? "Graph loaded" : m, 2000); if (ok) _menu = Menu::Mapping; }
      else _menu = Menu::Mapping;
  }
  return false;
}

void AnimStation::renderMenu(OledUi& ui) {
  if (millis() < _msgUntil) { ui.compactStatus("Menu", _msg, -1, nullptr, -1, nullptr); return; }
  static const char* const T[] = {"Menu", "Input", "Map", "Out", "Sys", "Maps", "Panel", "Robot", "Wifi"};
  ui.compactList(T[(int)_menu], menuCount(), _mcur[(int)_menu], false,
    [](const void* c, int i, char* o, size_t n) { ((const AnimStation*)c)->menuText(i, o, n); }, this);
}

void AnimStation::renderMonitor(OledUi& ui) {
  auto& g = ui.gfx();
  g.setCursor(0, 0);
  g.printf("MON %.10s", _midiProf >= 0 ? _prof[_midiProf].name : "-");
  g.setCursor(96, 0); g.print(usbHost.midiMounted() ? "USB-M" : "     ");
  for (int i = 0; i < 3; ++i) { g.setCursor(0, 8 + 8 * i); g.print(_mon[i]); }
}

namespace {
// same drawing as picoRemote (src/main.cpp processScreen), 128x32
template <class G> void joy(G& g, int cx, int cy, int r, int x, int y) {
  g.drawCircle(cx, cy, r, SSD1306_WHITE); g.drawLine(cx, cy - r + 1, cx, cy + r - 1, SSD1306_WHITE); g.drawLine(cx - r + 1, cy, cx + r - 1, cy, SSD1306_WHITE);
  g.fillCircle(cx - r + 2 + x * (2 * r - 4) / 255, cy + r - 2 - y * (2 * r - 4) / 255, 2, SSD1306_WHITE);   // Y up = stick forward
}
template <class G> void bars(G& g, int x, int y, int rssi) {
  int s = rssi <= -100 ? 0 : rssi >= -40 ? 3 : (rssi + 100) * 3 / 60; const int h[3] = {3, 5, 7};
  for (int i = 0; i < 3; ++i) { int bx = x + i * 4; if (i < s) g.fillRect(bx, y - h[i] + 1, 3, h[i], SSD1306_WHITE); else g.drawRect(bx, y - h[i] + 1, 3, h[i], SSD1306_WHITE); }
}
}

void AnimStation::renderLink(OledUi& ui) {
  auto& g = ui.gfx();
  uint8_t v[16]; for (int i = 0; i < 16; ++i) v[i] = (uint8_t)(_crsfCh[i] <= 172 ? 0 : _crsfCh[i] >= 1811 ? 255 : ((int)_crsfCh[i] - 172) * 255 / 1639);
  const CrsfLink& l = _crsfRx.link;
  g.setCursor(0, 0); g.print(_robot.name);                                                          // model name
  if (l.battSeen) { int pct = l.battPct; g.drawRect(38, 0, 10, 5, SSD1306_WHITE); g.drawRect(48, 1, 2, 3, SSD1306_WHITE); int f = pct * 8 / 100; if (f > 0) g.fillRect(39, 1, f, 3, SSD1306_WHITE); g.setCursor(51, 0); g.printf("%d%%", pct); }
  g.setCursor(84, 0); if (l.seen) g.printf("LQ:%u%%", l.lq); else g.print("LQ:--");
  joy(g, 10, 19, 9, v[0], v[1]); joy(g, 34, 19, 9, v[2], v[3]);                                     // sticks: channels 1..4
  for (int i = 0; i < 16; ++i) {                                                                    // switch banks: channels 12..15, 2 bits per switch (crsf_channels.h)
    int st = (v[11 + i / 4] >> ((i % 4) * 2)) & 3, px = 44 + (i % 4) * 5, py = 11 + (i / 4) * 5;
    if (st == 2) g.fillRect(px, py, 4, 4, SSD1306_WHITE); else if (st == 1) g.drawRect(px, py, 4, 4, SSD1306_WHITE); else g.drawPixel(px + 2, py + 2, SSD1306_WHITE);
  }
  uint16_t keys = (uint16_t)v[9] | ((uint16_t)(v[10] & 0x0F) << 8);                                // keypad bits: channels 10, 11
  for (int i = 0; i < 12; ++i) { int px = 65 + (i / 4) * 5, py = 11 + (i % 4) * 4; if ((keys >> i) & 1) g.fillRect(px, py, 4, 3, SSD1306_WHITE); else g.drawPixel(px + 2, py + 1, SSD1306_WHITE); }
  if (l.seen) { bars(g, 84, 15, l.rssi1); g.setCursor(97, 9); g.printf("%dd", l.rssi1); } else { g.setCursor(84, 9); g.print("no link"); }
  g.setCursor(84, 24); g.print("v"); g.drawRect(91, 24, 30, 4, SSD1306_WHITE); int fl = v[5] * 28 / 255; if (fl > 0) g.fillRect(92, 25, fl, 2, SSD1306_WHITE);   // analog 1 (channel 6)
}

void AnimStation::renderTake(OledUi& ui) {
  auto& g = ui.gfx();
  uint32_t now = millis();
  const Take& t = _eng.take();
  g.setCursor(0, 0);
  if (now < _msgUntil) { g.print(_msg); }
  else {
    const char* st = _eng.state() == Engine::State::Rec ? "REC" : _eng.state() == Engine::State::Play ? (_eng.loop ? "LOOP" : "PLAY") : "STOP";
    char nm[6]; strncpy(nm, t.name, 5); nm[5] = 0;
    uint32_t pos = _eng.posMs(now);
    g.printf("%-5s %-4s %2lu.%lu/%lu.%lu", nm, st, (unsigned long)(pos / 1000), (unsigned long)((pos / 100) % 10),
             (unsigned long)(t.lenMs / 1000), (unsigned long)((t.lenMs / 100) % 10));
  }
  bool stRobot = false; for (int c = 0; c < CH; ++c) stRobot |= hasSt(c);
  if (_servoIo && stRobot) { g.setCursor(122, 0); g.print(_stErr > 5 ? "!" : (_teach ? "T" : " ")); }
  for (int c = 0; c < CH; ++c) {                          // flags: R arm / S solo / M mute / . has data / - empty / x unused
    char f = _robot.ch[c].tgt == Tgt::Off ? 'x' : _eng.arm[c] ? 'R' : _eng.solo[c] ? 'S' : _eng.mute[c] ? 'M' : _eng.hasData(c) ? '.' : '-';
    if (c == _sel) { g.fillRect(c * 8, 8, 8, 8, SSD1306_WHITE); g.setTextColor(SSD1306_BLACK); }
    g.setCursor(c * 8 + 1, 8); g.print(f);
    g.setTextColor(SSD1306_WHITE);
  }
  for (int c = 0; c < CH; ++c) {                          // level bars: where each servo is told to be (= measured position while hand-teaching)
    int h = 1 + (_eng.out[c] * 7) / VMAX;
    g.drawRect(c * 8 + 1, 16, 6, 8, SSD1306_WHITE);
    g.fillRect(c * 8 + 1, 16 + 8 - h, 6, h, SSD1306_WHITE);
  }
  g.setCursor(0, 24);
  if (_confirmDelete) { g.print("Delete? click = YES"); return; }
  char b[24]; itemText(_item, b, sizeof b);
  g.printf("< %s >", b);
}
