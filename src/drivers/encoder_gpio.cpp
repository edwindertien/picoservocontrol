#include "encoder_gpio.h"
#include "../config.h"

GpioEncoder* GpioEncoder::_self = nullptr;

// Gray-code transition table, index = (prevAB << 2) | newAB.  +1 CW, -1 CCW,
// 0 = no move or an impossible jump (contact bounce).
static const int8_t QTAB[16] = { 0,-1,+1, 0,  +1, 0, 0,-1,  -1, 0, 0,+1,  0,+1,-1, 0 };

bool GpioEncoder::begin() {
  pinMode(_a,  INPUT_PULLUP);
  pinMode(_b,  INPUT_PULLUP);
  pinMode(_sw, INPUT_PULLUP);
  _state = (digitalRead(_a) ? 2 : 0) | (digitalRead(_b) ? 1 : 0);
  _self = this;
  attachInterrupt(digitalPinToInterrupt(_a), isrTrampoline, CHANGE);
  attachInterrupt(digitalPinToInterrupt(_b), isrTrampoline, CHANGE);
  return true;
}

void GpioEncoder::isrTrampoline() { if (_self) _self->isr(); }

void GpioEncoder::isr() {
  uint8_t ns = (digitalRead(_a) ? 2 : 0) | (digitalRead(_b) ? 1 : 0);
#if defined(BOARD_ANIM_PICO2W)
  _count += HW::ENC_REVERSE ? -QTAB[(_state << 2) | ns] : QTAB[(_state << 2) | ns];
#else
  _count += QTAB[(_state << 2) | ns];
#endif
  _state = ns;
}

int GpioEncoder::readSteps() {
  noInterrupts();
  int32_t c = _count; _count = 0;
  interrupts();
  _residual += c;
  int steps = (int)(_residual / _edges);   // truncates toward zero: keeps remainder for next call
  _residual -= (int32_t)steps * _edges;
  return steps;
}

void GpioEncoder::update() {
  uint32_t now = millis();
  bool raw = (digitalRead(_sw) == LOW);
  if (raw != _rawLast) { _rawLast = raw; _rawSince = now; }
  if (_awaitRelease) {                            // one long press = one event, however long it is held
    if (!raw && (now - _rawSince) >= RELEASE_GUARD_MS) { _awaitRelease = false; _down = false; _longFired = false; }
    return;
  }
  if ((now - _rawSince) >= DEBOUNCE_MS && raw != _down) {
    _down = raw;
    if (_down) { _downSince = now; _longFired = false; }
    else if (!_longFired) _short = true;          // released before the long threshold
  }
  if (_down && !_longFired && (now - _downSince) >= LONG_PRESS_MS) {
    _longFired = true;
    _long = true;
    _awaitRelease = true;
  }
}

void GpioEncoder::clearEvents() {
  noInterrupts(); _count = 0; interrupts();
  _residual = 0; _short = _long = false;
  if (_down) _awaitRelease = true;                // screen changed while the knob is held: wait for release
}
