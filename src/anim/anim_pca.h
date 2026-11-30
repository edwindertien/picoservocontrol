#pragma once
#include <Arduino.h>
#include <Wire.h>

// Minimal PCA9685 driver (16 x 12-bit PWM, 50 Hz) — no library needed.
class Pca9685 {
public:
  Pca9685(TwoWire& w, uint8_t addr) : _w(w), _addr(addr) {}

  bool begin(uint8_t sda, uint8_t scl, uint32_t hz = 400000UL) {
    _w.setSDA(sda); _w.setSCL(scl);
    _w.begin(); _w.setClock(hz);
    _w.beginTransmission(_addr);
    if (_w.endTransmission() != 0) return false;          // no ACK: driver not present
    wr8(0x00, 0x10);                                      // MODE1: sleep (needed to change the prescaler)
    wr8(0xFE, 121);                                       // PRE_SCALE: 25 MHz / (4096 * 50 Hz) - 1  => 50 Hz
    wr8(0x01, 0x04);                                      // MODE2: totem-pole outputs
    wr8(0x00, 0x20);                                      // MODE1: wake, auto-increment
    delay(2);
    wr8(0x00, 0xA0);                                      // MODE1: restart + auto-increment
    _ok = true;
    return true;
  }
  bool ok() const { return _ok; }

  // off = 0..4095 ticks of the 20 ms period (pulse width = off * 20000/4096 us)
  void setTicks(uint8_t ch, uint16_t off) {
    if (!_ok || ch > 15) return;
    _w.beginTransmission(_addr);
    _w.write((uint8_t)(0x06 + 4 * ch));
    _w.write((uint8_t)0); _w.write((uint8_t)0);          // ON  = 0
    _w.write((uint8_t)(off & 0xFF)); _w.write((uint8_t)(off >> 8));
    _w.endTransmission();
  }
private:
  void wr8(uint8_t reg, uint8_t v) { _w.beginTransmission(_addr); _w.write(reg); _w.write(v); _w.endTransmission(); }
  TwoWire& _w; uint8_t _addr; bool _ok = false;
};
