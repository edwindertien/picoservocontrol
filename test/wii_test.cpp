// g++ -std=c++17 -Isrc/drivers test/wii_test.cpp -o wii_test && ./wii_test
#include "wii_decode.h"
#include <cstdio>
using namespace Wii;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

// report 0x35 with 10-bit acceleration values (512 = none) and Nunchuk bytes
static Raw rep(int x, int y, int z, uint8_t jx = 128, uint8_t jy = 128, uint8_t last = 0x03, uint8_t b0 = 0, uint8_t b1 = 0) {
  uint8_t r[23] = {0xA1, 0x35, (uint8_t)(b0 | (x & 3) << 5), (uint8_t)(b1 | ((y >> 1) & 1) << 5 | ((z >> 1) & 1) << 6), (uint8_t)(x >> 2), (uint8_t)(y >> 2), (uint8_t)(z >> 2), jx, jy, 128, 128, 154, last};
  Raw o; CHECK(parse(r, sizeof r, o) && o.accel && o.ext); return o;
}
static bool near(int a, int b, int tol) { return a - b <= tol && b - a <= tol; }

int main() {
  // buttons: every bit has its own number; the acceleration bits in the same bytes do not show up
  { const struct { uint8_t b0, b1; int n; } B[] = {{0, 1, 0}, {0, 2, 1}, {0, 4, 2}, {0, 8, 3}, {0, 0x10, 4}, {0, 0x80, 7}, {1, 0, 8}, {2, 0, 9}, {4, 0, 10}, {8, 0, 11}, {0x10, 0, 12}};
    for (auto& b : B) CHECK(buttons(b.b0, b.b1) == 1u << b.n);
    CHECK(buttons(0x60, 0x60) == 0); }
  // acceleration: 10 bits for X, 9 for Y and Z
  { Raw r = rep(515, 514, 614); CHECK(r.a[0] == 3 && r.a[1] == 2 && r.a[2] == 102 && r.btn == 0); }
  // not data, too short, core buttons only
  { Raw o; const uint8_t st[8] = {0xA1, 0x20, 0, 0, 2, 0, 0, 200}; CHECK(!parse(st, 8, o)); const uint8_t s[3] = {0xA1, 0x31, 0}; CHECK(!parse(s, 3, o));
    const uint8_t b[4] = {0xA1, 0x30, 0, 8}; CHECK(parse(b, 4, o) && o.btn == 8 && !o.accel && !o.ext);
    const uint8_t cut[10] = {0xA1, 0x35, 0, 0, 128, 128, 154, 0, 0, 0}; CHECK(parse(cut, 10, o) && o.accel && !o.ext); }
  { const uint8_t n[6] = {0, 0, 0xA4, 0x20, 0, 0}, g[6] = {0, 0, 0xA4, 0x20, 1, 3}, f[6] = {0xFF, 0, 0xA4, 0x20, 0, 0}; CHECK(isNunchuk(n) && !isNunchuk(g) && isNunchuk(f)); }

  // tilt: level = 0, right side down = +, nose up = - (like a stick pushed up), 60 degrees = full
  auto settle = [](Decoder& d, const Raw& r, bool nc = true) { for (int i = 0; i < 80; ++i) d.step(r, nc); };
  { Decoder d; settle(d, rep(512, 512, 616)); CHECK(d.axis[2] == 0 && d.axis[3] == 0);
    settle(d, rep(512 + 52, 512, 512 + 90)); CHECK(near(d.axis[2], 16383, 400) && near(d.axis[3], 0, 50));          // 30 degrees right
    settle(d, rep(512, 512 + 52, 512 + 90)); CHECK(near(d.axis[3], -16383, 400) && near(d.axis[2], 0, 50));         // 30 degrees nose up
    settle(d, rep(512 + 104, 512, 512)); CHECK(d.axis[2] == 32767);                                                 // on its side
    settle(d, rep(512 + 20, 512, 512 - 100)); CHECK(d.axis[2] > 0 && d.axis[2] < 8000);                             // upside down: no wrap-around
    int16_t was = d.axis[2]; settle(d, rep(514, 512, 520)); CHECK(d.axis[2] >= 0 && d.axis[2] <= 32767); (void)was; }
  { Decoder d; settle(d, rep(512, 512, 616)); d.step(rep(700, 512, 616), true); CHECK(d.axis[2] < 14000); d.step(rep(512, 512, 616), true); }   // one shock is damped

  // stick: centre is learned, ends reach full scale, up is negative
  { Decoder d; d.step(rep(512, 512, 616, 133, 122), true); CHECK(d.axis[0] == 0 && d.axis[1] == 0);
    d.step(rep(512, 512, 616, 135, 121), true); CHECK(d.axis[0] == 0 && d.axis[1] == 0);                            // jitter
    d.step(rep(512, 512, 616, 230, 122), true); CHECK(d.axis[0] == 32767);
    d.step(rep(512, 512, 616, 133, 220), true); CHECK(d.axis[1] == -32767);
    d.step(rep(512, 512, 616, 133, 25), true); CHECK(d.axis[1] == 32767 && d.axis[0] == 0);
    d.step(rep(512, 512, 616, 230, 122, 0x03), false); CHECK(d.axis[0] == 0 && d.axis[1] == 0 && d.axis[4] == 0); }  // Nunchuk pulled out: released
  { Decoder d; d.step(rep(512, 512, 616, 230, 128), true); CHECK(d.axis[0] == 32767); }                             // plugged in with the stick held: not taken for the centre
  // C and Z are active low
  { Decoder d; d.step(rep(512, 512, 616, 128, 128, 0x03), true); CHECK(d.btn == 0); d.step(rep(512, 512, 616, 128, 128, 0x01), true); CHECK(d.btn == 1u << 13);
    d.step(rep(512, 512, 616, 128, 128, 0x02, 0, 4), true); CHECK(d.btn == ((1u << 14) | (1u << 2))); d.step(rep(512, 512, 616, 128, 128, 0x00), false); CHECK(d.btn == 0); }
  printf(fails ? "\n%d FAILURES\n" : "\nWII OK\n", fails);
  return fails != 0;
}
