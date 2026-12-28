#include "anim_station.h"
#include "anim_web.h"
#include "anim_disk.h"
static_assert(Anim::MapGraph::MAX_CH == Anim::CH, "mapping graph outputs and station channels must match");
#include "../config.h"
#include "../drivers/oled_ui.h"
#include "../drivers/servo_bus.h"
#include "../drivers/usb_host_engine.h"
#include "../drivers/wiimote.h"
#include "anim_pca.h"
#include <SerialPIO.h>

AnimStation animStation;

using namespace Anim;

// HID / MIDI devices by slot: 0..3 = USB-A port, WiimoteHost::SLOT = Bluetooth
static constexpr int DEV_SLOTS = WiimoteHost::SLOT + 1;
uint16_t AnimStation::devVid(int s) { return s == WiimoteHost::SLOT ? (wiimote.connected() ? WiimoteHost::VID : 0) : usbHost.vid(s); }
uint16_t AnimStation::devPid(int s) { return s == WiimoteHost::SLOT ? (wiimote.connected() ? WiimoteHost::PID : 0) : usbHost.pid(s); }

namespace {
// RC servo: animation value -> PCA9685 ticks (20 ms = 4096 ticks); 150..480 as on the Arduino-Mega station (~0.73 .. 2.34 ms).
constexpr uint16_t SERVO_MIN_TICKS = 150, SERVO_MAX_TICKS = 480;
constexpr uint32_t FRAME_MS        = 20;       // 50 Hz servo update
constexpr uint32_t FEEDBACK_MS     = 40;       // 25 Hz LED / ring refresh
constexpr uint32_t STEP_MS         = 100;      // one step forward / back
constexpr uint16_t ST_SPEED        = 2400;     // ST3215 speed while streaming positions (steps/s)
constexpr uint8_t  ST_ACC          = 30;
constexpr float    ST_SPEED_MIN    = 60;       // smoothing on: slowest streaming speed (0 would mean "as fast as possible" to the servo)
constexpr int      HOME_SPEED      = 800;      // move to the default position: animation steps/s of the joint with the longest way (0..4095), average
constexpr int      HOME_GAIN       = 500;      // servo gain (permille) at most during the move of the Home button; afterwards, and from 0 when torque is switched on, +100 every 100 ms up to the gain setting
constexpr uint32_t MAP_FADE_MS     = 800;      // after Home: time in which a panel graph takes the arm back when a stick is moved
constexpr int      HOLD_AXIS       = 4000;     // stick movement (of 32767) that does so
constexpr int      PICKUP_WINDOW   = 160;      // soft take-over: panel control must come within 4 % of the servo

Pca9685   pca(Wire1, HW::PCA_ADDR);
SerialPIO trsMidi(NOPIN, HW::MIDI_IN_PIN);     // RX only; the opto-coupler output idles high
char      panelBuf[6144];
Panel     panelTmp;                            // parse scratch, 4.4 kB: must NOT live on the stack (core stacks are 4 kB and adjacent on this chip)

uint16_t toTicks(int raw) { if (raw < 0) raw = 0; if (raw > VMAX) raw = VMAX; return SERVO_MIN_TICKS + (uint32_t)raw * (SERVO_MAX_TICKS - SERVO_MIN_TICKS) / VMAX; }

enum { I_PLAY, I_REC, I_LOOP, I_CH, I_ARM, I_MUTE, I_SOLO, I_TEACH, I_DELETE, I_BACK };
}

// ---------------------------------------------------------------------------
void AnimStation::begin(bool) {
  for (int c = 0; c < CH; ++c) { _torque[c] = -1; _pk[c] = false; _gainSent[c] = _pSent[c] = -1; _rdLo[c] = _rdHi[c] = -1; _stPrev[c] = -1; _stV[c] = ST_SPEED; _pcaLast[c] = 2048; }
  memset(_mon, 0, sizeof(_mon));
  pinMode(HW::PCA_OE_PIN, OUTPUT);
  digitalWrite(HW::PCA_OE_PIN, HIGH);                   // outputs off until the first frame is written
  _pcaOk = pca.begin(HW::PCA_SDA_PIN, HW::PCA_SCL_PIN);
  _store.begin();
  _eng.newTake("");
  loadRobotCfg();
  buildProfileList();
  mapAutoload();
  defaultMidiPanel();
  writeOutputs();                                       // RC servos live (default position)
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
  for (int c = 0; c < CH; ++c) if (hasSt(c)) _eng.live[c] = _eng.out[c] = startVal(_robot, c);   // the measured position replaces it when the arm answers
  if (_servoIo) stSetup();                              // re-read positions and joint ranges of the new preset
  invalidatePickup();
  crsfFollowPreset();
}

void AnimStation::loadRobotCfg() {
  robotPreset(0, _robot);
  static char buf[768]; size_t n = 0;
  if (_store.readText("/anim/robot.cfg", buf, sizeof buf, n) && parseRobotCfg(buf, n, _robot)) {
    _robotIdx = robotPresetByName(_robot.name) >= 0 ? robotPresetByName(_robot.name) : 0;
  }
  for (int c = 0; c < CH; ++c) _eng.live[c] = _eng.out[c] = startVal(_robot, c);
}

Anim::ChanCfg AnimStation::eff(int c) const {
  ChanCfg cc = _robot.ch[c];
  if (_rangeAuto && cc.tgt == Tgt::St && cc.lo == 0 && cc.hi == VMAX && _rdLo[c] >= 0) { cc.lo = (uint16_t)_rdLo[c]; cc.hi = (uint16_t)_rdHi[c]; }
  return cc;
}

void AnimStation::invalidatePickup() { for (int c = 0; c < CH; ++c) _pk[c] = hasSt(c) || (hasPca(c) && _pk[c]); }   // RC servos: only after Home, hold or torque on, and then until the control has reached them

bool AnimStation::teachLocked(int ch) const {           // joint released for hand-guiding: panel controls must not fight the user
  if (_torqueOff && (hasSt(ch) || hasPca(ch))) return true;
  return _teach && hasSt(ch) && _eng.arm[ch] && _eng.state() != Engine::State::Play;
}

// The servos start at 1 Mbaud, where this board cannot read their answers: move them to the running speed (not stored in the servos).
bool AnimStation::stLink() {
  auto answers = [&]() { for (int c = 0; c < CH; ++c) if (hasSt(c) && st3215Bus.readPosition(_robot.ch[c].id) >= 0) return true; return false; };
  bool any = false; for (int c = 0; c < CH; ++c) any |= hasSt(c);
  if (!any) return false;
  st3215Bus.setBaud(BAUD_TABLE[HW::SERVO_RUN_BAUD_IDX]);
  if (answers()) return true;                           // still at the running speed
  st3215Bus.linkAt(HW::SERVO_BAUD, HW::SERVO_RUN_BAUD_IDX);
  return answers();
}

int AnimStation::stRead(int c) {
  int p = st3215Bus.readPosition(_robot.ch[c].id);
  if (p >= 0) { _noReply = 0; _stErr = 0; _stOnline = true; }
  else { if (_noReply < 250) ++_noReply; if (_stErr < 250) ++_stErr; }
  return p;
}

void AnimStation::stSetup() {
  st3215Bus.setScsMode(false);
  _stErr = 0; _noReply = 0; _linkAt = millis(); _homeMask = 0; patternPause();
  st3215Bus.waitAck(true);
  if (!stLink()) {                                      // no arm (yet): servoFrame() tries again
    for (int c = 0; c < CH; ++c) { _torque[c] = -1; _gainSent[c] = _pSent[c] = -1; if (hasSt(c)) _noReply = _stErr = 6; }
    invalidatePickup(); return;
  }
  for (int c = 0; c < CH; ++c) {                        // start from where the arm really is: no jump
    _torque[c] = -1; _gainSent[c] = _pSent[c] = -1; _rdLo[c] = _rdHi[c] = -1;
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
  if (now - _pollAt >= 300) {                           // is the arm still there?  One servo per turn
    _pollAt = now;
    for (int k = 0; k < CH; ++k) { _pollCh = (uint8_t)((_pollCh + 1) % CH); if (hasSt(_pollCh)) {
      if (stSilent() || !teachLocked(_pollCh)) stRead(_pollCh);
      if (stSilent()) break;
      int p = st3215Bus.rawReadByte(_robot.ch[_pollCh].id, 21); if (p > 0 && p != _pSent[_pollCh]) _pSent[_pollCh] = -1;     // lost write, or a servo that lost its power: send P again
      break; } }
  }
  if (stSilent() && now - _linkAt >= 2000) { stSetup(); if (_stOnline && !_noReply) Serial.println(F("[servo] arm (re)connected")); }   // powered up later, or power-cycled: back at 1 Mbaud
  // Without an arm every reply that is waited for costs 6 ms: six joints would take longer than a frame, and the display would never get a turn.
  const bool silent = stSilent(); st3215Bus.waitAck(!silent);
  if (_homeCap < 1000 && !_homeMask && !_torqueOff && now - _homeCapAt >= 100) { _homeCap += 100; _homeCapAt = now; }
  if (_homeCap > 1000) _homeCap = 1000;
  const int lim = gainToLimit(_gain), g = lim < _homeCap ? lim : _homeCap;      // torque limit: only for soft start, Home and the last 10 % towards limp
  for (int c = 0; c < CH; ++c) {                        // 1) hand-guided joints: read where the user moved them
    if (!hasSt(c)) continue;
    uint8_t id = _robot.ch[c].id;
    bool limp = teachLocked(c);
    if (limp) {
      if (_torque[c] != 0) { st3215Bus.torqueEnable(id, false); _torque[c] = 0; }
      int p = silent ? -1 : stRead(c);
      if (p >= 0) _eng.setLive(c, rawToVal(eff(c), p), now);
    } else if (_torque[c] != 1) {                       // joint becomes stiff again: hold the CURRENT pose first, then engage
      int p = silent ? -1 : stRead(c);
      if (p >= 0) { st3215Bus.setPosition(id, p, ST_SPEED, ST_ACC); _eng.live[c] = rawToVal(eff(c), p); _eng.out[c] = _eng.live[c]; _pk[c] = true; }
      if (_homeCap < 1000 && st3215Bus.setTorqueLimit(id, g)) _gainSent[c] = (int16_t)g;      // soft start: the limit must be low before the torque comes
      st3215Bus.torqueEnable(id, true); _torque[c] = 1;    // also without an answer: the arm must stay usable when only the replies are missing (it then goes to the commanded value)
    }
  }
  // 2) master gain: independent of transport state, teach mode and soft take-over.  Re-sent after (re)connect;
  //    at most two servo writes per frame so a missing servo cannot stall the bus.
  for (int k = 0, sent = 0; k < CH && sent < 2; ++k) {
    int c = (_gainRR + k) % CH; if (!hasSt(c)) continue;
    const int p = gainToP(_robot, c, _gain); const bool wantG = _gainSent[c] != g, wantP = _pSent[c] != p;
    if (!wantG && !wantP) continue;
    ++sent; _gainRR = (uint8_t)((c + 1) % CH);
    if (wantG) { if (st3215Bus.setTorqueLimit(_robot.ch[c].id, g)) _gainSent[c] = (int16_t)g; }
    else if (st3215Bus.setP(_robot.ch[c].id, (uint8_t)p)) _pSent[c] = (int16_t)p;
  }
}

// Home button: all joints go to the default position and arrive together.
void AnimStation::startHome() {
  _homeMask = 0; _homeBegun = false;
  mapHoldStart(); patternPause();
  for (int c = 0; c < CH; ++c) _eng.setHold(c, false);
  for (int c = 0; c < CH; ++c) if ((hasSt(c) || hasPca(c)) && !mapOwns(c)) { _homeMask |= (uint16_t)(1u << c); _pk[c] = true; }
  if (_homeMask) { _homeCap = HOME_GAIN; invalidatePickup(); }
}

void AnimStation::homeStep(uint32_t now) {
  if (!_homeMask) return;
  if (_eng.state() != Engine::State::Stop) { _homeMask = 0; return; }        // a take or a recording takes over
  if (!_homeBegun) {                                    // servoFrame() has just read the real pose
    int far = 0;
    for (int c = 0; c < CH; ++c) if (_homeMask & (1u << c)) { _homeFrom[c] = _eng.live[c]; int d = abs((int)startVal(_robot, c) - (int)_eng.live[c]); if (d > far) far = d; }
    _homeT0 = now; _homeMs = (uint32_t)far * 1000 / HOME_SPEED + 300; _homeBegun = true;
  }
  float t = (float)(now - _homeT0) / (float)_homeMs; if (t > 1) t = 1;
  float s = t * t * (3 - 2 * t);                        // soft start and stop
  for (int c = 0; c < CH; ++c) {
    if (!(_homeMask & (1u << c))) continue;
    if (teachLocked(c) || mapOwns(c)) { _homeMask &= (uint16_t)~(1u << c); continue; }
    int from = _homeFrom[c], to = startVal(_robot, c);
    _eng.setLive(c, (uint16_t)(from + (int)((float)(to - from) * s + (to >= from ? .5f : -.5f))), now);
  }
  if (t >= 1) _homeMask = 0;
}

void AnimStation::writeOutputs() {
  for (int c = 0; c < CH; ++c) {
    const ChanCfg cc = eff(c);
    if (cc.tgt == Tgt::Pca) {
      if (_torqueOff) continue;
      _pcaLast[c] = _eng.out[c];
      if (_pcaOk) pca.setTicks(cc.id, toTicks(valToRaw(cc, _eng.out[c])));
    }
    else if (cc.tgt == Tgt::St && _servoIo && _torque[c] == 1) {
      // At full speed a servo finishes a small step long before the next one comes: slow moves become 50 starts and stops per second.
      // Smoothing on: just fast enough to be still moving when the next goal arrives; the speed falls off slowly so it always gets there.
      const int raw = valToRaw(cc, _eng.out[c]); uint16_t sp = ST_SPEED; uint8_t ac = ST_ACC;
      if (_smooth && _smMatch && _stPrev[c] >= 0) {
        float v = (float)abs(raw - _stPrev[c]) * (1000.0f / FRAME_MS) * (float)_smPct / 100.0f, keep = _stV[c] * 0.9f;
        if (v < keep) v = keep;
        _stV[c] = v < ST_SPEED_MIN ? ST_SPEED_MIN : v > ST_SPEED ? (float)ST_SPEED : v; sp = (uint16_t)_stV[c]; ac = _smAcc;
      } else _stV[c] = ST_SPEED;
      _stPrev[c] = (int16_t)raw;
      st3215Bus.setPosition(cc.id, raw, sp, ac);      // errors are counted by stRead(): a write reports success without an answer
    }
  }
  digitalWrite(HW::PCA_OE_PIN, _torqueOff ? HIGH : LOW);  // torque off = no pulses on any RC output; on only after the new positions are written
}

// ------------------------------------------------------------------ pattern generators
void AnimStation::patternStep(uint32_t dtMs) {
  _pat.step(dtMs);
  for (int c = 0; c < CH; ++c) {
    if (_eng.hold[c]) continue;
    if (_robot.ch[c].tgt == Tgt::Off || teachLocked(c) || mapOwns(c)) { _pat.stop(c); continue; }
    if ((_homeMask >> c) & 1) continue;
    int v = _pat.value(c, _eng.live[c]);
    if (v >= 0) _eng.setLive(c, (uint16_t)v, millis());
  }
}

void AnimStation::patternPause() { for (int c = 0; c < CH; ++c) _pat.pause(c); }

void AnimStation::patternClear() { _pat.clear(); for (int c = 0; c < CH; ++c) _eng.setHold(c, false); }

void AnimStation::pattern(Act what, int ch, int v7) {
  if (ch < 0 || ch >= CH) return;
  if (what == Act::Amp) _pat.setAmp(ch, v7); else if (what == Act::Freq) _pat.setFreq(ch, v7); else if (what == Act::Phase) _pat.setPhase(ch, v7);
}

// ------------------------------------------------------------------ mapping graph
void AnimStation::mapHoldStart() {
  if (!_mapOn || _mapSrc != MapSrc::Panel || !_mapPanelHid) return;
  _mapHold = true; _mapFade = false;
  _map.resetHolds();                                       // otherwise a held joint would leave the home position again for its old value
  for (int i = 0; i < 8; ++i) _holdAx[i] = _hidAx[i];
}

void AnimStation::mapHoldEnd() {
  if (!_mapHold) return;
  _mapHold = false; _homeMask = 0;
  _mapFade = true; _mapFadeT0 = millis();
  for (int c = 0; c < CH; ++c) _mapFrom[c] = _eng.live[c];
}

void AnimStation::mapEarly(uint32_t now) {
  _map.step(false);
  if (_mapHold) return;
  float s = 1;                                             // after Home: from the start position to where the sticks point, in MAP_FADE_MS
  if (_mapFade) { float t = (float)(now - _mapFadeT0) / (float)MAP_FADE_MS; if (t >= 1) _mapFade = false; else s = t * t * (3 - 2 * t); }
  for (int c = 0; c < CH; ++c) {
    if (!_map.used(c) || _map.isLate(c) || _robot.ch[c].tgt == Tgt::Off || teachLocked(c)) continue;
    int v = _map.ticks(c); if (v < 0) v = 0; if (v > VMAX) v = VMAX;
    if (s < 1) v = _mapFrom[c] + (int)((float)(v - (int)_mapFrom[c]) * s);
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
  _mapHold = _mapFade = false;
  _mapOn = true; _mapSrc = MapSrc::Other;                  // callers refine this: disk / wifi / serial
  for (uint8_t i = 0; i < 8; ++i) if ((_hidAxSeen >> i) & 1) _map.feedControl(Anim::MapGraph::AXIS, 0, i, (_hidAx[i] + 32767) / 65534.0f);   // a radio only reports changes: start from where its sticks are now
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
  if (!_store.writeText(path, text)) { snprintf(msg, n, "cannot write %s: %s", path, _store.lastError()); return false; }
  snprintf(msg, n, "saved %s (%s)", path, _store.diskName()); return true;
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
  struct Key { int8_t b; char f[24]; };                  // a profile is "built-in #b" or "disk file f": indices change when the list is rebuilt
  int* const idx[5] = {&_selProf, &_midiProf, &_hidProf, &_pinMidi, &_pinHid};
  static Key keys[5];
  for (int j = 0; j < 5; ++j) {
    int i = *idx[j];
    if (i >= 0 && i < _nProf) { keys[j].b = _prof[i].builtin; strcpy(keys[j].f, _prof[i].file); } else keys[j].b = -2;
  }
  _nProf = 0;
  Panel& tmp = panelTmp;
  auto add = [&](const char* file, int builtin, const char* text, size_t len) {
    if (_nProf >= MAX_PROF) return;
    tmp.parse(text, len);
    ProfileRef& r = _prof[_nProf++];
    strncpy(r.name, tmp.name(), sizeof r.name - 1); r.name[sizeof r.name - 1] = 0;
    r.builtin = (int8_t)builtin; strncpy(r.file, file, sizeof r.file - 1); r.file[sizeof r.file - 1] = 0; r.hid = tmp.isHid();
    strncpy(r.map, tmp.mapName(), sizeof r.map - 1); r.map[sizeof r.map - 1] = 0;
    r.nUsb = (uint8_t)(tmp.usbCount() > 4 ? 4 : tmp.usbCount());
    for (int k = 0; k < r.nUsb; ++k) { r.vid[k] = tmp.usbVid(k); r.pid[k] = tmp.usbPid(k); }
  };
  static char names[MAX_PANEL_FILES][24];                // files first: auto-detection and 'panel use <name>' take the first match
  int n = _store.listPanels(names, MAX_PANEL_FILES);
  for (int i = 0; i < n; ++i) {
    char path[40]; snprintf(path, sizeof path, "/panels/%s", names[i]);
    size_t len;
    if (_store.readText(path, panelBuf, sizeof panelBuf, len)) add(names[i], -1, panelBuf, len);
  }
  for (int i = 0; i < BUILTIN_PROFILE_COUNT; ++i) add("", i, BUILTIN_PROFILES[i].text, strlen(BUILTIN_PROFILES[i].text));
  for (int j = 0; j < 5; ++j) {
    int f = -1;
    if (keys[j].b != -2) for (int i = 0; i < _nProf && f < 0; ++i)
      if (_prof[i].builtin == keys[j].b && (keys[j].b >= 0 || !strcmp(_prof[i].file, keys[j].f))) f = i;
    *idx[j] = f;                                          // gone (file was on the other disk) = -1
  }
  if (_selProf < 0) _selProf = 0;
}

void AnimStation::diskChanged() {
  _currentFile = -1;                                     // the take in memory stays; "save" writes it to the new disk
  buildProfileList();
  defaultMidiPanel();                                    // its panel file was on the other disk
  if (_hidProf < 0) for (int s = 0; s < DEV_SLOTS; ++s) if (devVid(s)) autoSelect(s);
  animWeb().reloadConfig();                              // a running Wi-Fi keeps its connection until "Reconnect"
}

void AnimStation::defaultMidiPanel() {
  if (_midiProf < 0) for (int i = 0; i < _nProf; ++i) if (_prof[i].builtin == 0) { loadProfile(i, false); return; }
}

void AnimStation::panelId(int i, char* out, size_t n) const {
  if (_prof[i].builtin >= 0) snprintf(out, n, "b%d", _prof[i].builtin); else snprintf(out, n, "%s", _prof[i].file);
}

int AnimStation::panelIndex(const char* id) const {
  char s[24];
  for (int i = 0; i < _nProf; ++i) { panelId(i, s, sizeof s); if (!strcmp(s, id)) return i; }
  return -1;
}

const char* AnimStation::panelText(int i, size_t& len) {
  if (i < 0 || i >= _nProf) return nullptr;
  if (_prof[i].builtin >= 0) { const char* t = BUILTIN_PROFILES[_prof[i].builtin].text; len = strlen(t); return t; }
  char path[40]; snprintf(path, sizeof path, "/panels/%s", _prof[i].file);
  return _store.readText(path, panelBuf, sizeof panelBuf, len) ? panelBuf : nullptr;
}

bool AnimStation::panelSave(const char* name, const char* text, size_t len, char* msg, size_t n) {
  if (!len || len >= sizeof panelBuf) { snprintf(msg, n, "profile is empty or larger than 6 kB"); return false; }
  bool ok = panelTmp.parse(text, len);
  int nIn = panelTmp.inCount(), nOut = panelTmp.outCount(), bad = panelTmp.errors(), badLine = panelTmp.errLine();
  if (!ok) { snprintf(msg, n, "not saved: no valid 'in' rule%s", bad ? " (check the syntax)" : ""); return false; }
  char file[24], path[40]; snprintf(file, sizeof file, "%s.map", name); snprintf(path, sizeof path, "/panels/%s", file);
  static char names[MAX_PANEL_FILES][24];
  int k = _store.listPanels(names, MAX_PANEL_FILES); bool exists = false;
  for (int i = 0; i < k; ++i) exists |= !strcasecmp(names[i], file);
  if (!exists && k >= MAX_PANEL_FILES) { snprintf(msg, n, "not saved: %d panel files is the maximum", MAX_PANEL_FILES); return false; }
  if (!_store.writeText(path, text)) { snprintf(msg, n, "not saved: %s", _store.lastError()); return false; }
  buildProfileList();
  int i = -1; for (int j = 0; j < _nProf; ++j) if (_prof[j].builtin < 0 && !strcasecmp(_prof[j].file, file)) i = j;
  if (i >= 0 && (i == _midiProf || i == _hidProf)) loadProfile(i, false);                // in use: apply the edit now
  else if (i >= 0) for (int s = 0; s < DEV_SLOTS; ++s) {                                         // made for a device that is plugged in: switch to it
    bool hit = false; for (int u = 0; u < _prof[i].nUsb; ++u) hit |= devVid(s) && _prof[i].vid[u] == devVid(s) && _prof[i].pid[u] == devPid(s);
    if (hit) autoSelect(s);
  }
  if (bad) snprintf(msg, n, "saved %s (%s), but %d line(s) ignored, first: line %d", file, _store.diskName(), bad, badLine);
  else snprintf(msg, n, "saved %s (%s): %d in, %d out", file, _store.diskName(), nIn, nOut);
  return true;
}

bool AnimStation::panelDelete(int i, char* msg, size_t n) {
  if (i < 0 || i >= _nProf || _prof[i].builtin >= 0) { snprintf(msg, n, "only files can be deleted"); return false; }
  char file[24], path[40]; strcpy(file, _prof[i].file); snprintf(path, sizeof path, "/panels/%s", file);
  bool active = i == _midiProf || i == _hidProf;
  if (!_store.removeText(path)) { snprintf(msg, n, "not deleted: %s", _store.lastError()); return false; }
  buildProfileList();
  if (active) { for (int s = 0; s < DEV_SLOTS; ++s) if (devVid(s)) autoSelect(s); defaultMidiPanel(); }   // back to the built-in one, if there is one
  snprintf(msg, n, "deleted %s (%s)", file, _store.diskName());
  return true;
}

bool AnimStation::loadProfile(int i, bool manual) {
  if (i < 0 || i >= _nProf) return false;
  Panel& tmp = panelTmp;
  bool ok;
  if (_prof[i].builtin >= 0) ok = tmp.parse(BUILTIN_PROFILES[_prof[i].builtin].text, strlen(BUILTIN_PROFILES[_prof[i].builtin].text));
  else {
    char path[40]; snprintf(path, sizeof path, "/panels/%s", _prof[i].file); size_t len;
    if (!_store.readText(path, panelBuf, sizeof panelBuf, len)) return false;
    ok = tmp.parse(panelBuf, len);
  }
  if (!ok) return false;
  if (tmp.isHid()) { _ph = tmp; _hidProf = i; } else { _pm = tmp; _midiProf = i; patternClear(); startInit(); }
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

// The Wiimote is connected on purpose (menu / console), so it takes over from the HID panel in use, also from one picked by hand
// - unless that one has no USB id: a profile without 'usb' line may well be meant for the Wiimote.
void AnimStation::wiimoteOn() {
  if (_pinHid >= 0) {
    const ProfileRef& r = _prof[_pinHid]; bool own = r.nUsb == 0;
    for (int u = 0; u < r.nUsb; ++u) own |= r.vid[u] == WiimoteHost::VID && r.pid[u] == WiimoteHost::PID;
    if (!own) _pinHid = -1;
  }
  _ph.release(); _hidAxSeen = 0; _hidBtn = 0; for (int i = 0; i < 8; ++i) _hidAx[i] = 0;
  autoSelect(WiimoteHost::SLOT);
  mapHoldStart();                                        // the arm stays where it is until the stick or a button of the graph is used
}

void AnimStation::autoSelect(int slot) {
  uint16_t v = devVid(slot), p = devPid(slot);
  char m[22]; snprintf(m, sizeof m, "%s %04X:%04X", slot == WiimoteHost::SLOT ? "BT" : "USB", v, p); monPush(m);
  if (v == 0x046d && p == 0xc21d) { say("F310: switch to D", 5000); Serial.println(F("[panel] F310 in XInput mode is not a HID joystick: set the switch on its back to D")); return; }
  for (int i = 0; i < _nProf; ++i)
    for (int k = 0; k < _prof[i].nUsb; ++k)
      if (_prof[i].vid[k] == v && _prof[i].pid[k] == p) {
        int pin = _prof[i].hid ? _pinHid : _pinMidi;
        if (pin >= 0 && pin != i) { snprintf(m, sizeof m, "kept %.15s", _prof[pin].name); monPush(m); if (_monSerial) Serial.printf("[panel] %s plugged in, keeping the panel you chose: %s\n", _prof[i].name, _prof[pin].name); return; }
        if (loadProfile(i, false)) { snprintf(m, sizeof m, "-> %.17s", _prof[i].name); monPush(m); say(_prof[i].name, 2000); return; } }   // unusable file: try the next match (the built-in)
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
  if (mounted && !_midiWasMounted) startInit();
  if (!mounted && _midiWasMounted) patternClear();        // unplugged: nobody could stop the motion any more
  _midiWasMounted = mounted;
  if (!mounted || _midiProf < 0) return;
  if (_initIdx < _pm.initCount()) {                      // init messages first, 250 ms apart; LEDs and rings follow when they are done
    if ((int32_t)(now - _initNext) >= 0 && _pm.sendInit(_initIdx, sendTrampoline, this)) { ++_initIdx; _initNext = now + 250; }
    return;
  }
  if (_pm.initCount() && (int32_t)(now - _initNext) < 0) return;
  if (!_fbOn || now - _lastFb < FEEDBACK_MS) return;
  _lastFb = now; ++_fbRuns;
  if (now - _fbRefresh >= 1000) { _fbRefresh = now; _forceFb = true; }   // resend everything once a second: a message the panel missed can't leave a ring stale
  PanelState s;
  for (int c = 0; c < CH; ++c) { s.val[c] = teachLocked(c) ? _eng.live[c] : _eng.out[c]; s.arm[c] = _eng.arm[c]; s.mute[c] = _eng.mute[c]; s.solo[c] = _eng.solo[c]; s.hold[c] = _eng.hold[c] || _pat.paused(c); }
  if (_mapOn) for (int c = 0; c < CH; ++c) {            // channel without a servo: its ring shows the graph knob "cc c+1" (e.g. X-Touch 7 / 8 = IK reach / height)
    float k; if (_robot.ch[c].tgt == Tgt::Off && _map.knobValue(Anim::MapGraph::CC, (uint8_t)(c + 1), k)) s.val[c] = (uint16_t)(k * (float)VMAX + 0.5f);
  }
  s.playing = _eng.state() == Engine::State::Play; s.recording = _eng.state() == Engine::State::Rec; s.loop = _eng.loop; s.teach = _teach; s.torque = !_torqueOff; s.homing = _homeMask != 0; s.gain = (uint16_t)_gain;
  if (_mapOn) for (int i = 0; i < _pm.motorCount(); ++i) {   // fader used as a knob by the graph: it stays where the hand left it
    int mc = _pm.motorCh(i) - 1;
    if (mc >= 0 && teachLocked(mc)) continue;             // limp joint: the fader shows where the hand puts the arm
    float k; if (_map.knobValue(Anim::MapGraph::CC, _pm.motorCc(i), k)) s.motor[i] = (int16_t)(k * (float)VMAX + 0.5f);
  }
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
  for (LatStat& s : _latPart) s = LatStat();
  _latPending = false; _latLastTick = _latLastFrame = 0;
}

void AnimStation::monMidi(uint8_t status, uint8_t d1, uint8_t d2) {
  uint8_t t = status & 0xF0; uint32_t bit = 1u << (d1 & 31); int w = (d1 >> 5) & 3;
  if (t == 0xB0)      { _ccVal[d1 & 127] = d2; _ccSeen[w] |= bit; snprintf(_monLast, sizeof _monLast, "CC%u %u", d1, d2); }
  else if (t == 0x90 || t == 0x80) {
    _noteSeen[w] |= bit; if (t == 0x90 && d2) _noteOn[w] |= bit; else _noteOn[w] &= ~bit;
    snprintf(_monLast, sizeof _monLast, "N%u %s", d1, (t == 0x90 && d2) ? "on" : "off");
  }
  else if (t == 0xE0) { _pbVal = d2; _pbSeen = true; snprintf(_monLast, sizeof _monLast, "PB %u", d2); }
}

void AnimStation::onMidi(uint8_t status, uint8_t d1, uint8_t d2) {
  latMark(_latCurEvt);
  monMidi(status, d1, d2);
  if (_screen == Screen::Monitor) { char m[22]; snprintf(m, sizeof m, "M %02X %02X %02X", status, d1, d2); monPush(m); }
  if (_monSerial) {
    const char* nm = "?"; switch (status & 0xF0) { case 0x80: nm = "NoteOff"; break; case 0x90: nm = "NoteOn"; break; case 0xA0: nm = "PolyAT"; break;
      case 0xB0: nm = "CC"; break; case 0xC0: nm = "PC"; break; case 0xD0: nm = "ChanAT"; break; case 0xE0: nm = "PitchBend"; break; }
    Serial.printf("[%lu] MIDI %02X %02X %02X  ch%u %s %u %u\n", (unsigned long)millis(), status, d1, d2, (status & 0x0F) + 1, nm, d1, d2);
  }
  if (_midiProf >= 0 && !_pm.passes(status, d1, d2)) return;      // a motor fader moving by itself: neither the graph nor the servos may follow it
  if (_mapOn) {
    uint8_t t = status & 0xF0, ch = (uint8_t)((status & 0x0F) + 1);
    if (t == 0xB0)      _map.feedControl(Anim::MapGraph::CC, ch, d1, d2 / 127.0f);
    else if (t == 0x90) _map.feedControl(Anim::MapGraph::NOTE, ch, d1, d2 / 127.0f);
    else if (t == 0x80) _map.feedControl(Anim::MapGraph::NOTE, ch, d1, 0.0f);
  }
  if (_midiProf >= 0) _pm.onMidi(status, d1, d2, *this);
  if ((status & 0xE0) == 0x80) _forceFb = true;            // button pressed / released: panels redraw their own LEDs then, so send ours again
}

void AnimStation::onHostEvent(const HostInputEvent& e) {
  char m[22];
  switch (e.type) {
    case HostEvtType::Connected:    if (e.devIndex == WiimoteHost::SLOT) wiimoteOn(); else autoSelect(e.devIndex); break;
    case HostEvtType::Disconnected:
      snprintf(m, sizeof m, e.devIndex == WiimoteHost::SLOT ? "Wiimote gone" : "USB unplugged"); monPush(m);
      if (e.devIndex == WiimoteHost::SLOT) say(m, 3000);
      if (e.devIndex == _hidSlot) { _ph.release(); _hidSlot = -1; _hidAxSeen = 0; _hidBtn = 0; }
      break;
    case HostEvtType::MidiCC: case HostEvtType::MidiNoteOn: case HostEvtType::MidiNoteOff: case HostEvtType::MidiOther:
      _latCurEvt = e.tUs; onMidi(e.status, e.index, (uint8_t)e.value); _latCurEvt = 0; break;
    case HostEvtType::HidAxis:
      if (_monSerial) Serial.printf("[%lu] HID axis %u = %d\n", (unsigned long)millis(), e.index, e.value);
      if (_screen == Screen::Monitor) { snprintf(m, sizeof m, "AX%u %d", e.index, e.value); monPush(m); }
      if (e.index < 8) { _hidAx[e.index] = e.value; _hidAxSeen |= (uint8_t)(1u << e.index); _hidSlot = (int8_t)e.devIndex; snprintf(_monLast, sizeof _monLast, "A%u %d", e.index, e.value); }
      latMark(0);
      if (_mapHold && e.index < 8 && !(e.devIndex == WiimoteHost::SLOT && e.index >= 2) && abs((int)e.value - (int)_holdAx[e.index]) > HOLD_AXIS) { float k; if (_map.knobValue(Anim::MapGraph::AXIS, e.index, k)) mapHoldEnd(); }
      if (_mapOn) _map.feedControl(Anim::MapGraph::AXIS, 0, e.index, (e.value + 32767) / 65534.0f);
      if (_hidProf >= 0) _ph.onAxis(e.index, e.value);
      break;
    case HostEvtType::HidButton:
      if (_monSerial) Serial.printf("[%lu] HID button %u = %d\n", (unsigned long)millis(), e.index, e.value);
      if (_screen == Screen::Monitor) { snprintf(m, sizeof m, "BTN%u %d", e.index, e.value); monPush(m); }
      if (e.index < 32) { if (e.value) _hidBtn |= 1u << e.index; else _hidBtn &= ~(1u << e.index); _hidSlot = (int8_t)e.devIndex; snprintf(_monLast, sizeof _monLast, "B%u %s", e.index, e.value ? "on" : "off"); }
      latMark(0);
      if (_mapHold && e.value) { float k; if (_map.knobValue(Anim::MapGraph::BTN, e.index, k)) mapHoldEnd(); }
      if (_mapOn) _map.feedControl(Anim::MapGraph::BTN, 0, e.index, e.value ? 1.0f : 0.0f);
      if (_hidProf >= 0) _ph.onButton(e.index, e.value != 0, *this);
      break;
  }
}

// ------------------------------------------------------------------ PanelHost
void AnimStation::setValue(int ch, int v) {
  if (ch < 0 || ch >= CH || _robot.ch[ch].tgt == Tgt::Off || teachLocked(ch) || mapOwns(ch) || _eng.hold[ch]) return;
  const bool pat = _pat.running(ch);
  if (_pk[ch]) {                                         // soft take-over: ignore the control until it is near the servo
    int cur = pat ? _pat.base(ch) : _eng.out[ch];
    if (abs(v - cur) > PICKUP_WINDOW) return;
    _pk[ch] = false;
  }
  _homeMask &= (uint16_t)~(1u << ch);                    // the hand takes this joint over
  if (pat) { _pat.setBase(ch, v); return; }              // the generator swings around the fader
  _eng.setLive(ch, (uint16_t)v, millis());
}

void AnimStation::nudge(int ch, int d, int max) {
  if (ch < 0 || ch >= CH || _robot.ch[ch].tgt == Tgt::Off || teachLocked(ch) || mapOwns(ch) || _eng.hold[ch]) return;
  _homeMask &= (uint16_t)~(1u << ch);
  int v = (int)_eng.live[ch]; if (d > 0 && v >= max) return;
  v += d; if (v < 0) v = 0; if (d > 0 && v > max) v = max;
  _eng.setLive(ch, (uint16_t)v, millis());
}

void AnimStation::smooth(bool on) { if (on == _smooth) return; _smooth = on; say(on ? "Smooth ON" : "Smooth OFF"); }

void AnimStation::setKnob(int ch, int v7) { _eng.setKnob(ch, (uint8_t)v7); }

void AnimStation::toggle(Act w, int ch) {
  if (ch < 0 || ch >= CH) return;
  if (w == Act::Arm)  { if (_eng.state() != Engine::State::Rec && _robot.ch[ch].tgt != Tgt::Off) { _eng.arm[ch] = !_eng.arm[ch]; invalidatePickup(); } }
  if (w == Act::Mute) _eng.mute[ch] = !_eng.mute[ch];
  if (w == Act::Solo) _eng.solo[ch] = !_eng.solo[ch];
  if (w == Act::Hold) {
    if (!_eng.hold[ch] && !_pat.paused(ch)) { _homeMask &= (uint16_t)~(1u << ch); _eng.setHold(ch, true); }
    else { _pat.resume(ch); _pat.glideFrom(ch, _eng.live[ch]); _eng.setHold(ch, false); _pk[ch] = true; }      // the fader may be somewhere else by now
  }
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
    case Act::StopHome:                                  // while playing, recording or moving home: stop.  Otherwise: home
      if (_eng.state() != Engine::State::Stop || _homeMask) doStop(); else transport(Act::Home);
      break;
    case Act::Home:                                      // stop, rewind and retreat to the default position
      _eng.stop(millis()); autoSave(); _eng.home(); invalidatePickup();
      if (_torqueOff) { say("Torque is OFF"); break; }
      if (_teach) { say("Teach is ON"); break; }
      startHome();
      if (_homeMask) say("Home > start pos", 2000);
      break;
    case Act::Rewind:                                    // start of the take: the arm goes to its first pose; a playing take starts again
      if (_eng.state() == Engine::State::Rec) { say("Stop first"); break; }
      _homeMask = 0; _eng.seek(0, millis()); invalidatePickup();
      break;
    case Act::TakePrev: takeStep(-1); break;
    case Act::TakeNext: takeStep(+1); break;
    case Act::Teach: {
      patternPause();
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
    case Act::Torque: {                                  // all servos, armed or not.  RC servos: pulses off / on, back to the last position sent.  Bus servos:  servoFrame() releases them, and on the way back holds the pose they are in
      bool any = false; for (int c = 0; c < CH; ++c) any |= hasSt(c) || hasPca(c);
      if (!any && !_torqueOff) { say("No torque switch"); break; }      // CRSF; but always allow on: the robot may have been changed while it was off
      if (_eng.state() == Engine::State::Play) { _eng.stop(millis()); }   // never jump to a playing take when torque returns
      patternPause();
      _torqueOff = !_torqueOff; for (int c = 0; c < CH; ++c) _torque[c] = -1;
      invalidatePickup();
      _homeMask = 0;                                     // off: released at once, wherever the arm is
      if (!_torqueOff) { _homeCap = 0; _homeCapAt = millis(); }                 // on: holds the pose it is in, strength from 0 up to the gain setting in at most 1 s
      if (!_torqueOff && _eng.state() == Engine::State::Stop) _eng.home();      // playhead to the start: a scrubbed take must not pull the joints away
      if (!_torqueOff) for (int c = 0; c < CH; ++c) if (hasPca(c)) {             // scrubbing or loading a take while they were off must not move them either
        _eng.out[c] = _pcaLast[c]; _eng.live[c] = (uint16_t)constrain((int)_pcaLast[c] - _eng.knob[c], 0, VMAX); _pk[c] = true;
      }
      say(_torqueOff ? "Torque OFF" : "Torque ON", 2000);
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

void AnimStation::gainStep(int d, int floor) {
  int g = _gain + d;
  if (d < 0 && g < floor) g = _gain < floor ? _gain : floor;   // never raises a gain that is already lower
  gain(g);
}

void AnimStation::scrub(int v12) { _eng.seek((uint32_t)((uint64_t)_eng.take().lenMs * (uint32_t)v12 / VMAX), millis()); invalidatePickup(); }

// ------------------------------------------------------------------ transport
void AnimStation::doPlay() { if (_torqueOff) { say("Torque is OFF"); return; } if (!_eng.play(millis())) say("Nothing to play"); else invalidatePickup(); }

void AnimStation::doRec() {
  bool any = false; for (int c = 0; c < CH; ++c) any |= _eng.arm[c];
  if (!any && _robot.autoArm) { for (int c = 0; c < CH; ++c) _eng.arm[c] = _robot.ch[c].tgt != Tgt::Off; any = true; _recArmed = true; say("All joints armed"); }
  if (!_eng.record(millis())) say("Arm a channel first");
}

void AnimStation::takeStep(int dir) {                    // panel buttons: previous / next take on the disk, around the ends
  if (_eng.state() == Engine::State::Rec) { say("Stop first"); return; }
  if (_eng.state() == Engine::State::Play) doStop();
  autoSave();
  if (_eng.dirty) return;                                // could not be saved (autoSave shows why): do not throw it away
  _store.scan();
  int n = _store.count(), cur = -1;
  if (!n) { say("No takes on disk"); return; }
  const char* nm = _eng.take().name; size_t l = strlen(nm);
  if (l) for (int i = 0; i < n && cur < 0; ++i) { const char* f = _store.entry(i).file; if (!strncasecmp(f, nm, l) && (f[l] == 0 || f[l] == '.')) cur = i; }
  int i = cur < 0 ? (dir > 0 ? 0 : n - 1) : (cur + dir + n) % n;
  if (i == cur) { say("Only one take"); return; }
  openFile(i);
  if (_currentFile == i) say(_store.entry(i).file, 2000);
}

void AnimStation::doStop() {
  Engine::State st = _eng.state();
  _homeMask = 0;                                         // Stop also ends a move to the default position
  _eng.stop(millis());
  if (st == Engine::State::Stop) { _eng.home(); invalidatePickup(); }    // stop on a stopped station = rewind
  autoSave();
}

void AnimStation::autoSave() {
  if (!_eng.dirty) return;
  if (!_eng.take().name[0]) { char n[NAME_LEN + 1]; _store.uniqueName(n, sizeof n); strcpy(_eng.take().name, n); }
  if (_store.save(_eng.take())) { _eng.dirty = false; say(_store.disk() == Disk::Flash ? "Saved to flash" : "Saved"); }
  else say(_store.lastError(), 2500);                    // e.g. "flash: unplug USB dev": the take stays in memory (take save / Stop again)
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
  static uint32_t ran = 0; uint32_t dt = now - ran; ran = now;
  _lastFrame += FRAME_MS; if (now - _lastFrame >= FRAME_MS) _lastFrame = now;    // fixed 50 Hz: a late frame is caught up, a missed one is not
  if (_hidProf >= 0) _ph.tick(dt, *this);
  servoFrame(now);
  homeStep(now);
  if (_mapOn) mapEarly(now);
  patternStep(dt);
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
  if (_recArmed && !_teach && _eng.state() != Engine::State::Rec) { _recArmed = false; for (int c = 0; c < CH; ++c) _eng.arm[c] = false; invalidatePickup(); }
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
  _homeMask = 0;
  _eng.stop(millis()); autoSave();
  for (int c = 0; c < CH; ++c) if (hasSt(c) && _servoIo) st3215Bus.setTorqueLimit(_robot.ch[c].id, 1000);   // other screens expect full torque
  for (int c = 0; c < CH; ++c) _gainSent[c] = _pSent[c] = -1;
  _servoIo = false; st3215Bus.waitAck(true);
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
  if (_screen == Screen::Monitor && delta) { _monView = (uint8_t)((_monView + (delta > 0 ? 1 : 2)) % 3); return false; }   // MIDI -> HID -> log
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
      if (_currentFile >= 0 && !_store.remove(_store.entry(_currentFile))) { _confirmDelete = false; say(_store.lastError(), 2500); return false; }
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
  ui.holdDisplay = true;                                    // a full transfer here would hold up the servos for 16 ms
  if (_screen == Screen::Files) renderFiles(ui); else if (_screen == Screen::Take) renderTake(ui); else if (_screen == Screen::Link) renderLink(ui); else if (_screen == Screen::Disk) renderDisk(ui); else if (_screen == Screen::Menu) renderMenu(ui); else renderMonitor(ui);
  ui.holdDisplay = false;
  uint32_t now = millis(); if (now - _oledDrawn > 200) _oledFull = true; _oledDrawn = now;      // coming from another screen: its picture is on the panel
  const uint8_t* b = g.getBuffer();
  for (int t = 0; t < 16; ++t) if (_oledFull || memcmp(b + t * 32, _oledShown + t * 32, 32)) _oledTodo |= (uint16_t)(1u << t);
  _oledFull = false;
}

void AnimStation::oledPush(OledUi& ui) {
  const uint32_t now = millis();
  if (!_oledTodo || (now - _lastFrame >= FRAME_MS - 2 && now - _oledSent < 40)) return;      // only in the time left in a frame, but never shut out for good
  _oledSent = now;
  while (!(_oledTodo & (1u << _oledTile))) _oledTile = (uint8_t)((_oledTile + 1) & 15);
  const uint8_t t = _oledTile, page = t / 4, col = (uint8_t)((t & 3) * 32);
  _oledTodo &= (uint16_t)~(1u << t); _oledTile = (uint8_t)((t + 1) & 15);
  uint8_t* shown = _oledShown + t * 32; memcpy(shown, ui.gfx().getBuffer() + t * 32, 32);
  const uint8_t win[7] = { 0x00, 0x21, col, (uint8_t)(col + 31), 0x22, page, page };          // column and page window of this tile
  Wire.setClock(HW::ENC_I2C_HZ);                            // the display library leaves the bus at 100 kHz
  Wire.beginTransmission(HW::OLED_ADDR); Wire.write(win, sizeof win); Wire.endTransmission();
  Wire.beginTransmission(HW::OLED_ADDR); Wire.write((uint8_t)0x40); Wire.write(shown, 32); Wire.endTransmission();
}

void AnimStation::renderFiles(OledUi& ui) {
  if (millis() < _msgUntil) { ui.compactStatus("Takes", _msg, -1, nullptr, -1, nullptr); return; }
  ui.compactList("Takes", _store.count() + 1, _cursor, false,
    [](const void* c, int i, char* o, size_t n) {
      const AnimStation* a = (const AnimStation*)c;
      if (i == 0) snprintf(o, n, a->_store.mounted() ? "<new take>" : "<new> NO DISK!");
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
  switch (_menu) { case Menu::Main: return 7; case Menu::Input: return WiimoteHost::BUILT ? 4 : 3; case Menu::Mapping: return 4; case Menu::Output: return 3; case Menu::System: return 5;
    case Menu::Panels: return _nProf + 1; case Menu::Robots: return ROBOT_PRESETS + 1; case Menu::Network: return 10;
    case Menu::Scan: { AnimWeb& w = animWeb(); return (w.scanState() == AnimWeb::SCAN_DONE ? (w.scanCount() ? w.scanCount() : 1) : 1) + 1; }
    default: return _nMaps + 1; }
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
        default: snprintf(b, n, "System (%s)", _store.diskName()); break;
      }
      break; }
    case Menu::Input:
      if (i == 0) snprintf(b, n, "Panel %s >", _nProf ? _prof[_selProf].name : "-");
      else if (i == 1) snprintf(b, n, "MIDI/HID monitor");
      else if (WiimoteHost::BUILT && i == 2) wiimote.text(b, n);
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
      switch (i) {
        case 0: snprintf(b, n, "Disk: %s%s", _store.diskName(), _store.sdPresent() && _store.disk() == Disk::Flash ? " (SD too)" : ""); break;
        case 1: { size_t u, t; if (_store.flashInfo(u, t)) snprintf(b, n, "Flash %u/%uk used", (unsigned)(u / 1024), (unsigned)(t / 1024)); else snprintf(b, n, "Flash: no file sys"); break; }
        case 2: snprintf(b, n, "%s", millis() - _fmtArm < 3000 ? "Click again: ERASE" : "Format flash"); break;
        case 3: snprintf(b, n, "USB disk mode (SD)"); break;
        default: snprintf(b, n, "Back");
      }
      break;
    case Menu::Panels:
      if (i < _nProf) snprintf(b, n, "%c%s", (i == _selProf) ? '*' : ' ', _prof[i].name); else snprintf(b, n, "Back");
      break;
    case Menu::Robots:
      if (i < ROBOT_PRESETS) snprintf(b, n, "%c%s", (i == _robotIdx) ? '*' : ' ', robotPresetName(i)); else snprintf(b, n, "Back");
      break;
    case Menu::Network: {
      AnimWeb& w = animWeb(); char ip[20]; w.ip(ip, sizeof ip);
      bool off = w.mode() == AnimWeb::OFF;
      switch (i) {
        case 0: snprintf(b, n, "%s", off ? "Wi-Fi off: start" : "Wi-Fi on: stop"); break;
        case 1: snprintf(b, n, "%s", w.mode() == AnimWeb::AP ? "Access point" : w.mode() == AnimWeb::JOINED ? (w.linkUp() ? "Joined" : "Joined: LOST") : w.mode() == AnimWeb::AP_FALLBACK ? "AP (join failed)" : "Off"); break;
        case 2: snprintf(b, n, "%s", off ? w.cfgSsid() : w.ssid()); break;   // off: the configured network
        case 3: snprintf(b, n, "IP %s", ip); break;
        case 4: if (w.mode() == AnimWeb::JOINED) snprintf(b, n, "%d dBm", w.rssi()); else snprintf(b, n, "pw %s", off ? w.cfgPass() : w.password()); break;
        case 5: snprintf(b, n, "Mode: %s", w.cfgJoin() ? "join network" : "access point"); break;
        case 6: snprintf(b, n, "Autostart: %s", w.cfgAuto() ? "on" : "off"); break;
        case 7: snprintf(b, n, "Scan networks >"); break;
        case 8: snprintf(b, n, "Reconnect"); break;
        default: snprintf(b, n, "Back");
      }
      break; }
    case Menu::Scan: {
      AnimWeb& w = animWeb(); int k = menuCount() - 1;
      if (i >= k) snprintf(b, n, "Back");
      else if (w.scanState() == AnimWeb::SCAN_BUSY) snprintf(b, n, "Scanning...");
      else if (w.scanState() != AnimWeb::SCAN_DONE) snprintf(b, n, "Scan failed");
      else if (!w.scanCount()) snprintf(b, n, "No networks found");
      else snprintf(b, n, "%c%-4d%s", strcmp(w.scanSsid(i), w.cfgSsid()) ? ' ' : '*', w.scanRssi(i), w.scanSsid(i));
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
      else if (i == 1) { _monView = (_hidSlot >= 0 && !usbHost.midiMounted()) ? 1 : 0; _screen = Screen::Monitor; }   // start on the device that is plugged in
      else if (WiimoteHost::BUILT && i == 2) {                       // the row shows how it goes
        if (wiimote.state() != WiimoteHost::St::Idle) wiimote.stop();
        else if (_eng.state() != Engine::State::Stop) say("Stop the take first");         // loading the Bluetooth firmware holds up the servo frame
        else wiimote.connect();
      }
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
      if (i == 0) {                                      // SD <-> flash; without a card: look for one again (inserted after boot)
        if (_eng.state() != Engine::State::Stop) { say("Stop the take first"); break; }
        if (_store.disk() == Disk::Sd) _store.use(Disk::Flash);
        else if (!_store.retrySd()) { say("No SD card", 2000); break; }
        diskChanged(); say(_store.disk() == Disk::Sd ? "Using SD card" : "Using flash", 2000);
      }
      else if (i == 2) {
        if (millis() - _fmtArm >= 3000) { _fmtArm = millis(); break; }
        _fmtArm = 0; char m[48]; bool ok = _store.formatFlash(m, sizeof m); say(ok ? "Flash erased" : m, 2500);
        if (ok && _store.disk() == Disk::Flash) diskChanged();
      }
      else if (i == 3) { if (_eng.state() == Engine::State::Stop) { char m[48]; if (!diskMode(m, sizeof m)) say(m, 3000); } }
      else if (i == 4) _menu = Menu::Main;
      break;
    case Menu::Panels:
      if (i < _nProf) { if (loadProfile(i)) say(_prof[i].name); else { _selProf = i; say("Profile error"); } }
      _menu = Menu::Input;
      break;
    case Menu::Robots:
      if (i < ROBOT_PRESETS) { if (_eng.state() == Engine::State::Stop) { applyRobot(i, true); say(robotPresetName(i)); } else say("Stop the take first"); }
      _menu = Menu::Output;
      break;
    case Menu::Network: {
      AnimWeb& w = animWeb(); char m[96];
      if (i == 0) { if (w.running()) w.end(); else if (!w.begin(m, sizeof m)) say(m, 2500); }   // joining a network blocks up to ~15 s
      else if (i == 5 || i == 6) {                              // settings are saved to /wifi.txt at once; a running Wi-Fi changes on "Reconnect"
        if (i == 5) w.setJoin(!w.cfgJoin()); else w.setAuto(!w.cfgAuto());
        if (!w.saveConfig(m, sizeof m)) say(m, 2500); else if (w.running() && i == 5) say("Reconnect to apply", 2000);
      }
      else if (i == 7) { if (w.startScan(m, sizeof m)) { _mcur[(int)Menu::Scan] = 0; _menu = Menu::Scan; } else say(m, 2000); }
      else if (i == 8) {                                        // try again with the current settings (joins, or falls back to the AP); the progress bar shows on the OLED
        if (w.running()) w.end();
        w.begin(m, sizeof m);
        say(w.mode() == AnimWeb::JOINED ? "Joined" : w.mode() == AnimWeb::AP_FALLBACK ? "Join failed: AP" : w.mode() == AnimWeb::OFF ? "Wi-Fi failed" : "Wi-Fi on", 2000);
      }
      else if (i == 9) _menu = Menu::Main;
      break; }
    case Menu::Scan: {
      AnimWeb& w = animWeb(); int k = menuCount() - 1;
      if (i >= k) { _menu = Menu::Network; break; }
      if (w.scanState() == AnimWeb::SCAN_DONE && w.scanCount()) {   // pick = join this network (the password stays: set it with CLI "wifi pass" or in /wifi.txt)
        char m[48]; w.setSsid(w.scanSsid(i)); w.setJoin(true);
        say(w.saveConfig(m, sizeof m) ? "Saved; pw via CLI" : m, 2500);
        _menu = Menu::Network;
      } else if (w.scanState() != AnimWeb::SCAN_BUSY) { char m[32]; w.startScan(m, sizeof m); }   // failed / nothing found: click = scan again
      break; }
    default:
      if (i < _nMaps) { char m[48]; bool ok = mapLoad(_maps[i], m, sizeof m); say(ok ? "Graph loaded" : m, 2000); if (ok) _menu = Menu::Mapping; }
      else _menu = Menu::Mapping;
  }
  return false;
}

void AnimStation::renderMenu(OledUi& ui) {
  if (millis() < _msgUntil) { ui.compactStatus("Menu", _msg, -1, nullptr, -1, nullptr); return; }
  static const char* const T[] = {"Menu", "Input", "Map", "Out", "Sys", "Maps", "Panel", "Robot", "Wifi", "Scan"};
  ui.compactList(T[(int)_menu], menuCount(), _mcur[(int)_menu], false,
    [](const void* c, int i, char* o, size_t n) { ((const AnimStation*)c)->menuText(i, o, n); }, this);
}

void AnimStation::renderMonitor(OledUi& ui) {
  if (_monView == 0) renderMonMidi(ui); else if (_monView == 1) renderMonHid(ui); else renderMonLog(ui);
}

void AnimStation::renderMonLog(OledUi& ui) {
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

// ---- input monitor, graphic views ------------------------------------------------------------------------------
// MIDI: one bar per continuous control and one box per button, in the order of the active profile's 'in' rules
// (nanoKONTROL2: 8 faders, 8 knobs, then the buttons). Without a profile: every CC / note that came in, by number.
// Relative encoders show the channel they move. A control that has not sent anything yet is a flat line / empty box.
void AnimStation::renderMonMidi(OledUi& ui) {
  auto& g = ui.gfx();
  auto seen = [](const uint32_t* m, int n) { return (m[(n >> 5) & 3] >> (n & 31)) & 1u; };
  struct Item { uint8_t kind; uint8_t num; uint8_t ch; };      // kind: 0 CC bar, 1 pitch-bend bar, 2 channel bar (rel), 3 CC box, 4 note box
  static Item bars[48], boxes[64]; int nb = 0, nx = 0;
  auto addBar = [&](uint8_t k, uint8_t num, uint8_t ch) { for (int i = 0; i < nb; ++i) if (bars[i].kind == k && bars[i].num == num) return; if (nb < 48) bars[nb++] = {k, num, ch}; };
  auto addBox = [&](uint8_t k, uint8_t num) { for (int i = 0; i < nx; ++i) if (boxes[i].kind == k && boxes[i].num == num) return; if (nx < 64) boxes[nx++] = {k, num, 0}; };
  bool prof = _midiProf >= 0 && _pm.inCount() > 0;
  if (prof) {
    Src src; uint16_t num; Act act; uint8_t ch;
    for (int i = 0; _pm.inRule(i, src, num, act, ch); ++i) {
      if (src == Src::Pb) { addBar(1, 0, 0); continue; }
      if (src != Src::Cc && src != Src::Note) continue;
      bool cont = act == Act::Val || act == Act::Knob || act == Act::Scrub || act == Act::Gain || act == Act::Rel || act == Act::Jog || act == Act::Amp || act == Act::Freq || act == Act::Phase;
      if (src == Src::Cc && cont) { if (act == Act::Rel && ch >= 1 && ch <= CH) addBar(2, (uint8_t)num, ch); else addBar(0, (uint8_t)num, 0); }
      else addBox(src == Src::Cc ? 3 : 4, (uint8_t)num);
    }
  } else {
    for (int n = 0; n < 128; ++n) if (seen(_ccSeen, n)) addBar(0, (uint8_t)n, 0);
    if (_pbSeen) addBar(1, 0, 0);
    for (int n = 0; n < 128; ++n) if (seen(_noteSeen, n)) addBox(4, (uint8_t)n);
  }
  g.setCursor(0, 0); g.printf("%-10.10s", prof ? _pm.name() : "MIDI in"); g.setCursor(66, 0); g.print(_monLast);
  if (!nb && !nx) { g.setCursor(0, 16); g.print("no MIDI input yet"); return; }
  if (nb) {                                                     // bars: y 9..22
    int pitch = 128 / nb; if (pitch > 8) pitch = 8; if (pitch < 2) pitch = 2;
    int w = pitch > 3 ? pitch - 1 : pitch - 1 > 0 ? pitch - 1 : 1;
    for (int i = 0; i < nb && (i + 1) * pitch <= 128; ++i) {
      const Item& it = bars[i]; int x = i * pitch; bool have; int v;   // v 0..127
      if (it.kind == 1) { have = _pbSeen; v = _pbVal; }
      else if (it.kind == 2) { have = true; v = _eng.out[it.ch - 1] * 127 / VMAX; }
      else { have = seen(_ccSeen, it.num); v = _ccVal[it.num]; }
      if (!have) { g.drawFastHLine(x, 22, w, SSD1306_WHITE); continue; }
      int h = 1 + v * 13 / 127;
      if (w >= 3) g.drawRect(x, 9, w, 14, SSD1306_WHITE);
      g.fillRect(x, 23 - h, w, h, SSD1306_WHITE);
    }
  }
  int y0 = nb ? 24 : 10;                                        // boxes: 4x3 on a 5 px grid, rows until the screen ends
  for (int i = 0; i < nx; ++i) {
    int x = (i % 25) * 5, y = y0 + (i / 25) * 4; if (y + 3 > 32) break;
    const Item& it = boxes[i];
    bool on = it.kind == 3 ? (seen(_ccSeen, it.num) && _ccVal[it.num] >= 64) : seen(_noteOn, it.num);
    if (on) g.fillRect(x, y, 4, 3, SSD1306_WHITE); else g.drawRect(x, y, 4, 3, SSD1306_WHITE);
  }
}

// HID: the BetaFPV radio as two sticks + its switches / knobs, other devices as centred bars; buttons as a grid.
void AnimStation::renderMonHid(OledUi& ui) {
  auto& g = ui.gfx();
  g.setCursor(0, 0); g.printf("%-10.10s", _hidProf >= 0 ? _prof[_hidProf].name : "HID in"); g.setCursor(66, 0); g.print(_monLast);
  if (_hidSlot < 0 || !_hidAxSeen) { g.setCursor(0, 16); g.print(_hidSlot < 0 ? "no HID device" : "waiting for data"); return; }
  auto u8 = [this](int a) { return (_hidAxSeen >> a) & 1 ? (int)((_hidAx[a] + 32768) >> 8) : 128; };   // 0..255, 128 = centre / unknown
  bool betafpv = usbHost.vid(_hidSlot) == 0x0483 && usbHost.pid(_hidSlot) == 0x572B;
  int first = 0, x0 = 0;
  if (betafpv) {                                                // axes (anim_profiles.cpp): 0 right-H, 1 right-V, 2 left-V, 3 left-H, 4 SC, 5 SB, 6 SA, 7 aux
    joy(g, 11, 20, 11, u8(3), u8(2)); joy(g, 37, 20, 11, u8(0), u8(1));
    first = 4; x0 = 52;
  }
  for (int a = first, k = 0; a < 8; ++a) {                      // remaining axes: bar from the centre (sticks, SpaceMouse) - a 3-way switch shows as empty / half / full
    if (!((_hidAxSeen >> a) & 1)) continue;
    int x = x0 + k * (betafpv ? 6 : 9), w = betafpv ? 4 : 7; ++k;
    g.drawRect(x, 9, w, 23, SSD1306_WHITE);
    int v = _hidAx[a] * 10 / 32768;                             // -10..10 px around y 20
    if (v > 0) g.fillRect(x, 20 - v, w, v + 1, SSD1306_WHITE); else if (v < 0) g.fillRect(x, 20, w, 1 - v, SSD1306_WHITE); else g.drawFastHLine(x, 20, w, SSD1306_WHITE);
  }
  for (int b = 0; b < 32; ++b) {                                // buttons: 8 x 4 grid at the right edge
    int x = 88 + (b % 8) * 5, y = 11 + (b / 8) * 5;
    if ((_hidBtn >> b) & 1) g.fillRect(x, y, 4, 4, SSD1306_WHITE); else g.drawPixel(x + 1, y + 1, SSD1306_WHITE);
  }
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
  bool stRobot = false, rc = false; for (int c = 0; c < CH; ++c) { stRobot |= hasSt(c); rc |= hasPca(c); }
  if (_servoIo && (stRobot || rc)) { g.setCursor(122, 0); g.print(stRobot && _stErr > 5 ? "!" : (_torqueOff ? "L" : _teach ? "T" : " ")); }
  for (int c = 0; c < CH; ++c) {                          // flags: R arm / S solo / M mute / . has data / - empty / x unused
    char f = _robot.ch[c].tgt == Tgt::Off ? 'x' : _eng.arm[c] ? 'R' : _eng.solo[c] ? 'S' : _eng.mute[c] ? 'M' : _eng.hold[c] || _pat.paused(c) ? 'H' : _eng.hasData(c) ? '.' : '-';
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
