#pragma once
// ---------------------------------------------------------------------------
// Anim::Pattern — one sine generator per channel (panel actions amp / freq / phase, the channel's own fader is the offset).
// Pure logic, no Arduino calls; unit-tested in test/pattern_test.cpp.
//
//   value = offset + amplitude * half the range * sin(2 pi (n * T / 20 s + phase))
//
//  * All channels run on one 20 s clock T, and a frequency is a whole number n of turns per 20 s (0.05 Hz steps, up to 2 Hz).
//    So channels with the same frequency stay in step, and the phase knob always means the same thing.
//  * Amplitude 0 = generator off: the fader moves the channel directly.  Frequency 0 = standing still at sin(phase).
//  * If anything else moves the channel (Home, end of a take, an arm that was limp), the generator starts again around the new position.
// ---------------------------------------------------------------------------
#include "anim_take.h"
#include <math.h>

namespace Anim {

class Pattern {
public:
  static constexpr int   MAX_N = 40;                      // 40 turns per 20 s = 2 Hz
  static constexpr float PERIOD = 20.0f;

  void clear() { for (int c = 0; c < CH; ++c) _c[c] = Chan(); }

  // knob positions, 0..127
  void setAmp(int c, int v7)   { _c[c].amp = (float)v7 / 127.0f; if (v7 <= 0) _c[c].paused = false; }
  void setPhase(int c, int v7) { _c[c].ph = (float)v7 / 128.0f; }                 // 64 = half a turn
  void setFreq(int c, int v7)  {                                                  // fine at the slow end; only 0 stands still
    int n = v7 <= 0 ? 0 : (int)ceilf((float)MAX_N * (float)(v7 * v7) / (127.0f * 127.0f) - 1e-4f);
    if (n > MAX_N) n = MAX_N;
    Chan& k = _c[c];
    if (k.run) k.err = wrap(k.err + (float)(k.n - n) * _t);                       // the wave goes on from where it is and slides into step
    k.n = (uint8_t)n;
  }
  float hz(int c) const { return (float)_c[c].n / PERIOD; }

  bool wanted(int c) const  { return _c[c].amp > 0; }                             // amplitude knob is not at zero
  bool running(int c) const { return _c[c].run; }                                 // the fader now sets the offset
  bool paused(int c) const  { return _c[c].paused; }
  int  base(int c) const    { return _c[c].base; }
  void setBase(int c, int v) { _c[c].base = (int16_t)v; }

  void pause(int c)  { if (wanted(c) || _c[c].run) { _c[c].paused = true; _c[c].run = false; } }   // stays where it is until resume()
  void resume(int c) { _c[c].paused = false; }
  void stop(int c)   { _c[c].run = false; }
  void glideFrom(int c, int v) {                          // after a hold: from there back into the wave in 1 s
    Chan& k = _c[c]; if (!k.run) return;
    k.last = (int16_t)v; k.from = (float)v - raw(k); k.glide = 1;
  }

  void step(uint32_t dtMs) {                              // once per frame, before value()
    float dt = (float)(dtMs > 100 ? 100 : dtMs) / 1000.0f;
    _t += dt / PERIOD; if (_t >= 1) _t -= 1;
    for (int c = 0; c < CH; ++c) {
      Chan& k = _c[c]; if (!k.run) continue;
      float a = dt / (0.15f + dt);
      k.ampS += dt / (0.3f + dt) * (k.amp - k.ampS); k.phS += a * (k.ph - k.phS);
      k.err -= dt / (1.0f + dt) * k.err;
      k.glide -= dt; if (k.glide < 0) k.glide = 0;
    }
  }
  // Position for this frame, or -1 = the generator has nothing to say.  live = where the channel is now.
  int value(int c, int live) {
    Chan& k = _c[c];
    if (!k.run) {
      if (k.amp <= 0 || k.paused) return -1;
      k.run = true; k.phS = k.ph; k.err = 0; k.base = k.last = (int16_t)live; k.ampS = k.glide = 0;
    } else if (live != k.last) { k.base = (int16_t)live; k.ampS = k.glide = 0; }  // moved by something else
    float v = raw(k);
    if (k.glide > 0) v += k.from * k.glide * k.glide * (3 - 2 * k.glide);
    if (k.amp <= 0 && k.ampS < 0.0005f && k.glide <= 0) { k.run = false; v = k.base; }
    int r = (int)floorf(v + 0.5f); r = r < 0 ? 0 : r > VMAX ? VMAX : r;
    k.last = (int16_t)r; return r;
  }

private:
  struct Chan {
    float amp = 0, ph = 0, ampS = 0, phS = 0, err = 0, from = 0, glide = 0;       // ..S = smoothed
    int16_t base = 2048, last = 2048; uint8_t n = 0; bool run = false, paused = false;
  };
  Chan  _c[CH];
  float _t = 0;                                           // clock, 0..1 = 20 s
  static float wrap(float x) { return x - floorf(x + 0.5f); }
  float raw(const Chan& k) const {
    float p = (float)k.n * _t + k.phS + k.err;
    return (float)k.base + k.ampS * (VMAX / 2.0f) * sinf(6.2831853f * (p - floorf(p)));
  }
};

} // namespace Anim
