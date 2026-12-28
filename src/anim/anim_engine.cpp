#include "anim_engine.h"
#include <string.h>

namespace Anim {

static constexpr uint16_t MID = 2048;

Engine::Engine() {
  _take.ev = _store;
  for (int c = 0; c < CH; ++c) { live[c] = MID; out[c] = MID; arm[c] = mute[c] = solo[c] = hold[c] = false; knob[c] = 0; _val[c] = MID; _have[c] = false; _hasData[c] = false; _drv[c] = false; _lastRec[c] = -1; }
}

void Engine::newTake(const char* name) {
  _state = State::Stop; _cursor = 0; _scrub = false;
  _take.n = 0; _take.lenMs = 0; _take.fmt = Fmt::Csv;
  strncpy(_take.name, name, NAME_LEN); _take.name[NAME_LEN] = 0;
  dirty = false; scanData(); rewind(0);
}

void Engine::scanData() {
  for (int c = 0; c < CH; ++c) _hasData[c] = false;
  for (int i = 0; i < _take.n; ++i) _hasData[_take.ev[i].ch] = true;
}

bool Engine::anySolo() const { for (int c = 0; c < CH; ++c) if (solo[c]) return true; return false; }

void Engine::rewind(uint32_t pos) {
  _ptr = 0;
  for (int c = 0; c < CH; ++c) { _have[c] = false; _val[c] = MID; }
  applyUntil(pos);
}

void Engine::applyUntil(uint32_t pos) {
  while (_ptr < _take.n && _take.ev[_ptr].t <= pos) { _val[_take.ev[_ptr].ch] = _take.ev[_ptr].v; _have[_take.ev[_ptr].ch] = true; ++_ptr; }
}

uint32_t Engine::posMs(uint32_t now) const { return _state == State::Stop ? _cursor : now - _t0; }

void Engine::holdOutputs() {                    // continue from where the servos are, not from the faders
  for (int c = 0; c < CH; ++c) {
    if (!_drv[c]) continue;                      // channels that were following the live input already are
    int v = (int)out[c] - knob[c];
    live[c] = (uint16_t)(v < 0 ? 0 : v > VMAX ? VMAX : v);
  }
}

bool Engine::play(uint32_t now) {
  if (_state == State::Rec) finishRecording(now);
  if (_take.n == 0 || _take.lenMs == 0) return false;
  if (_cursor >= _take.lenMs) _cursor = 0;
  _t0 = now - _cursor; rewind(_cursor); _state = State::Play; _scrub = false; return true;
}

bool Engine::record(uint32_t now) {
  bool any = false; for (int c = 0; c < CH; ++c) any |= arm[c];
  if (!any) return false;
  if (_state == State::Rec) return true;
  uint32_t p0 = _cursor;
  _oldLen = _take.lenMs; _hadKept = false;
  uint16_t w = 0;                                // drop the armed channels from the punch-in point onwards
  for (int i = 0; i < _take.n; ++i) {
    if (arm[_take.ev[i].ch] && _take.ev[i].t >= p0) continue;
    _take.ev[w++] = _take.ev[i]; _hadKept = true;
  }
  _take.n = w; scanData();
  _recN = 0;
  for (int c = 0; c < CH; ++c) _lastRec[c] = -1;
  _t0 = now - p0; rewind(p0); _state = State::Rec; _scrub = false;
  for (int c = 0; c < CH; ++c) if (arm[c]) setLive(c, live[c], now);   // starting position of every armed channel
  return true;
}

void Engine::finishRecording(uint32_t now) {
  uint32_t pos = now - _t0;
  if (pos > MAX_LEN_MS) pos = MAX_LEN_MS;
  static Ev merged[MAX_EV];
  uint16_t a = 0, b = 0, w = 0;
  while ((a < _take.n || b < _recN) && w < MAX_EV) {
    if (b >= _recN || (a < _take.n && _take.ev[a].t <= _rec[b].t)) merged[w++] = _take.ev[a++];
    else merged[w++] = _rec[b++];
  }
  memcpy(_take.ev, merged, w * sizeof(Ev)); _take.n = w;
  _take.lenMs = (_hadKept && _oldLen > pos) ? _oldLen : pos;
  _recN = 0; dirty = true; scanData();
  _cursor = pos > _take.lenMs ? _take.lenMs : pos;
  _state = State::Stop;
  rewind(_cursor);
}

void Engine::stop(uint32_t now) {
  if (_state == State::Rec) { finishRecording(now); }
  else if (_state == State::Play) {
    uint32_t pos = now - _t0; _cursor = pos > _take.lenMs ? _take.lenMs : pos; _state = State::Stop;
  }
  holdOutputs();
}

void Engine::home() { _state = State::Stop; _cursor = 0; _scrub = false; rewind(0); holdOutputs(); }

void Engine::seek(uint32_t pos, uint32_t now) {
  if (pos > _take.lenMs) pos = _take.lenMs;
  if (_state == State::Stop) { _cursor = pos; _scrub = true; rewind(pos); }
  else { _t0 = now - pos; rewind(pos); }
}

void Engine::step(int dir, uint32_t ms, uint32_t now) {
  int64_t cur = (int64_t)posMs(now) + (int64_t)dir * (int64_t)ms;
  if (cur < 0) cur = 0;
  seek((uint32_t)cur, now);
}

void Engine::setLive(int ch, uint16_t v, uint32_t now) {
  if (ch < 0 || ch >= CH) return;
  if (v > VMAX) v = VMAX;
  live[ch] = v;
  if (_state == State::Rec && arm[ch] && _recN < MAX_REC_EV && (int32_t)v != _lastRec[ch]) {
    _rec[_recN++] = Ev{now - _t0, (uint8_t)ch, v};
    _lastRec[ch] = v;
  }
}

void Engine::setHold(int ch, bool on) {
  if (ch < 0 || ch >= CH || hold[ch] == on) return;
  hold[ch] = on;
  if (on) { int v = (int)out[ch] - knob[ch]; live[ch] = (uint16_t)(v < 0 ? 0 : v > VMAX ? VMAX : v); }
}

void Engine::setKnob(int ch, uint8_t v7) { if (ch >= 0 && ch < CH) knob[ch] = (int16_t)(((int)(v7 > 127 ? 127 : v7) - 64) * 32); }

void Engine::tick(uint32_t now) {
  bool follow = _state != State::Stop || _scrub;     // evaluated before a take can end inside this tick
  bool ended = false;
  if (_state != State::Stop) {
    uint32_t pos = now - _t0;
    if (_state == State::Rec && pos >= MAX_LEN_MS) { finishRecording(now); }
    else {
      uint32_t len = _take.lenMs;
      if (_state == State::Play && pos >= len) {
        if (loop && len) { _t0 += len; pos = now - _t0; if (pos >= len) { _t0 = now; pos = 0; } rewind(0); }
        else { applyUntil(len); _cursor = len; _state = State::Stop; ended = true; }
      }
      if (_state != State::Stop) applyUntil(pos);
    }
  }
  bool sol = anySolo();
  for (int c = 0; c < CH; ++c) {
    if (hold[c]) { _drv[c] = false; continue; }
    int v = (int)live[c] + knob[c];
    bool armedLive = arm[c] && (_state == State::Rec || _state == State::Stop);   // armed channel follows the live input
    bool recorded = follow && _have[c] && !armedLive && !mute[c] && (!sol || solo[c]);
    if (recorded) v = _val[c];
    _drv[c] = recorded;
    out[c] = (uint16_t)(v < 0 ? 0 : v > VMAX ? VMAX : v);
  }
  if (ended) holdOutputs();
}

} // namespace Anim
