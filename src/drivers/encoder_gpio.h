#pragma once
#include <Arduino.h>
#include "iencoder.h"

// ---------------------------------------------------------------------------
// GpioEncoder — IEncoder for a plain mechanical quadrature encoder with push
// button wired straight to GPIO (Alps EC11E on the animation-station board:
// A = GP26, B = GP27, switch = GP28, common to GND, internal pull-ups used).
//
// The A/B decoding runs in a pin-change interrupt (state-table decoder), so no
// steps are lost while the main loop is busy writing to the SD card or
// redrawing the OLED.  The button is debounced and classified in update().
// ---------------------------------------------------------------------------
class GpioEncoder : public IEncoder {
public:
  GpioEncoder(uint8_t pinA, uint8_t pinB, uint8_t pinSw, uint8_t edgesPerStep = 2)
      : _a(pinA), _b(pinB), _sw(pinSw), _edges(edgesPerStep ? edgesPerStep : 1) {}

  bool begin();

  void update() override;
  int  readSteps() override;
  bool wasShortPressed() override { bool r = _short; _short = false; return r; }
  bool wasLongPressed()  override { bool r = _long;  _long  = false; return r; }
  bool isPressed() const override { return _down && !_awaitRelease; }
  void clearEvents() override;
  void setLedColor(uint8_t, uint32_t) override {}   // no LED on this board
  void    setEdgesPerStep(uint8_t e) override { noInterrupts(); _edges = e ? e : 1; _residual = 0; interrupts(); }
  uint8_t edgesPerStep() const override { return _edges; }

  static constexpr uint16_t LONG_PRESS_MS = 600;
  static constexpr uint16_t DEBOUNCE_MS   = 20;
  static constexpr uint16_t RELEASE_GUARD_MS = 80;   // button must stay released this long before a new press counts

private:
  static void isrTrampoline();
  void isr();

  uint8_t _a, _b, _sw, _edges;
  volatile int32_t _count = 0;    // raw quadrature edges, +CW
  volatile uint8_t _state = 0;    // previous AB
  int32_t _residual = 0;          // edges not yet converted into a step

  bool     _down = false, _short = false, _long = false, _longFired = false;
  bool     _awaitRelease = false;   // a long press was consumed (or screen changed while held): ignore the button until released
  bool     _rawLast = false;
  uint32_t _rawSince = 0, _downSince = 0;

  static GpioEncoder* _self;
};
