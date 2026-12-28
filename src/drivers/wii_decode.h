#pragma once
// ---------------------------------------------------------------------------
// Wiimote / Nunchuk input reports -> buttons, sticks and tilt.  Pure logic (no Arduino, no BTstack), tested by test/wii_test.cpp.
// Report bytes as they arrive over Bluetooth: r[0] = A1, r[1] = report id, r[2..3] = buttons, then the data.
//
// Button numbers (also in the monitor and in profiles / graphs, "btn n"):
//   0 = 2   1 = 1   2 = B   3 = A   4 = minus   7 = HOME   8 left   9 right   10 down   11 up   12 = plus   13 = Nunchuk C   14 = Nunchuk Z
// Axes ("axis n", -32767..32767, vertical ones like a gamepad: up is negative):
//   0 Nunchuk stick X   1 Nunchuk stick Y   2 Wiimote roll (right side down = +)   3 Wiimote pitch (nose up = -)   4 / 5 the same two of the Nunchuk
// ---------------------------------------------------------------------------
#include <math.h>
#include <stdint.h>

namespace Wii {

constexpr int AXES = 6;
constexpr float TILT_FULL = 60.0f;                 // degrees of tilt for full scale
constexpr float STICK_FULL = 92.0f;                // stick counts from the centre for full scale (the gate allows about 95..100)

struct Raw {                                       // copied from the Bluetooth callback to the main loop
  uint16_t btn = 0;                                // Wiimote buttons only
  int16_t  a[3] = {0, 0, 0};                       // accelerometer, 0 = no acceleration, about +-104 = 1 g
  bool     accel = false, ext = false;             // a[] valid / e[] valid
  uint8_t  e[6] = {0, 0, 0, 0, 0, 0};              // first six extension bytes
};

inline uint16_t buttons(uint8_t b0, uint8_t b1) {
  uint16_t b = (uint16_t)((b0 & 0x1F) << 8);       // left, right, down, up, plus = 8..12
  b |= b1 & 0x1F;                                  // 2, 1, B, A, minus = 0..4
  if (b1 & 0x80) b |= 1u << 7;
  return b;
}

// Data report 0x30..0x37 -> Raw.  false = not a data report we use.
inline bool parse(const uint8_t* r, uint16_t len, Raw& o) {
  if (len < 4 || r[0] != 0xA1 || r[1] < 0x30 || r[1] > 0x37) return false;
  o.btn = buttons(r[2], r[3]);
  o.accel = (r[1] == 0x31 || r[1] == 0x35) && len >= 7;
  if (o.accel) {
    o.a[0] = (int16_t)(((r[4] << 2) | ((r[2] >> 5) & 3)) - 512);
    o.a[1] = (int16_t)(((r[5] << 2) | ((r[3] >> 4) & 2)) - 512);
    o.a[2] = (int16_t)(((r[6] << 2) | ((r[3] >> 5) & 2)) - 512);
  }
  o.ext = r[1] == 0x35 && len >= 13;
  if (o.ext) for (int i = 0; i < 6; ++i) o.e[i] = r[7 + i];
  return true;
}

inline bool isNunchuk(const uint8_t* id) { return id[2] == 0xA4 && id[3] == 0x20 && id[4] == 0 && id[5] == 0; }

inline int16_t full(float v) { v *= 32767.0f; return (int16_t)(v > 32767 ? 32767 : v < -32767 ? -32767 : v); }

// Turns Raw into smoothed axis values and buttons.  Keeps the stick centre and the filters.
class Decoder {
public:
  int16_t  axis[AXES] = {0, 0, 0, 0, 0, 0};
  uint16_t btn = 0;                                // including C and Z
  void reset() { *this = Decoder(); }
  void step(const Raw& r, bool nunchuk) {
    btn = r.btn;
    if (r.accel) tilt(r.a, 2);
    if (!nunchuk) { if (_nc) { axis[0] = axis[1] = axis[4] = axis[5] = 0; _init[1] = false; } _nc = false; return; }   // pulled out = stick released
    if (!r.ext) return;
    if (!_nc) {                                    // first report after plugging in: the stick is at rest, unless it is clearly not
      for (int i = 0; i < 2; ++i) { int d = (int)r.e[i] - 128; _c[i] = (uint8_t)(d >= -20 && d <= 20 ? r.e[i] : 128); }
      _nc = true;
    }
    axis[0] = stick((int)r.e[0] - _c[0]);
    axis[1] = (int16_t)-stick((int)r.e[1] - _c[1]);
    const int16_t a[3] = {(int16_t)(((r.e[2] << 2) | ((r.e[5] >> 2) & 3)) - 512), (int16_t)(((r.e[3] << 2) | ((r.e[5] >> 4) & 3)) - 512), (int16_t)(((r.e[4] << 2) | ((r.e[5] >> 6) & 3)) - 512)};
    tilt(a, 4);
    if (!(r.e[5] & 2)) btn |= 1u << 13;
    if (!(r.e[5] & 1)) btn |= 1u << 14;
  }
private:
  bool _nc = false, _init[2] = {false, false};
  uint8_t _c[2] = {128, 128};
  float _f[2][3] = {{0, 0, 0}, {0, 0, 0}};
  static int16_t stick(int d) {
    constexpr int DEAD = 3;
    if (d >= -DEAD && d <= DEAD) return 0;
    return full((float)(d > 0 ? d - DEAD : d + DEAD) / (STICK_FULL - DEAD));
  }
  void tilt(const int16_t a[3], int first) {       // angle of gravity: independent of the sensor's exact scale, no jump when upside down
    int s = first == 4; float* f = _f[s];
    for (int i = 0; i < 3; ++i) f[i] = _init[s] ? f[i] + 0.2f * ((float)a[i] - f[i]) : (float)a[i];   // reports come at about 100 Hz: some 45 ms
    _init[s] = true;
    if (f[0] * f[0] + f[1] * f[1] + f[2] * f[2] < 40.0f * 40.0f) return;                              // (nearly) falling: no direction
    constexpr float K = 57.29578f / TILT_FULL;
    axis[first]     = full(K * atan2f(f[0], sqrtf(f[1] * f[1] + f[2] * f[2])));
    axis[first + 1] = full(-K * atan2f(f[1], sqrtf(f[0] * f[0] + f[2] * f[2])));
  }
};

} // namespace Wii
