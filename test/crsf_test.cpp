// g++ -std=c++17 -I../src/anim crsf_test.cpp ../src/anim/anim_robot.cpp -o crsf_test && ./crsf_test
#include "anim_crsf.h"
#include "anim_robot.h"
#include <cstdio>
#include <cstring>
using namespace Anim;
static int fails = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); ++fails; } } while (0)
int main() {
  uint16_t ch[16], back[16]; uint8_t f[26];
  for (int i = 0; i < 16; ++i) ch[i] = (uint16_t)(172 + i * 97);
  crsfPack(ch, f); crsfUnpack(f, back);
  for (int i = 0; i < 16; ++i) CHECK(back[i] == ch[i]);
  CHECK(f[0] == 0xEE && f[1] == 24 && f[2] == 0x16 && f[25] == crsfCrc8(&f[2], 23));
  // reference vector: the exact byte layout of picoremote's hand-unrolled packer (channel 0 = 0x7FF, others 0 -> 0xFF 0x07 ...)
  uint16_t z[16] = {2047}; crsfPack(z, f); CHECK(f[3] == 0xFF && f[4] == 0x07 && f[5] == 0);
  uint16_t m[16]; for (auto& v : m) v = 992; crsfPack(m, f);
  CHECK(f[3] == 0xE0 && f[4] == 0x03 && f[5] == 0x1F);                    // 992 = 0x3E0 repeating: well-known "all channels centred" frame
  // value mapping of the preset: 0..4095 -> 172..1811, i.e. robot-side 0..255
  Robot r; robotPreset(3, r); CHECK(r.ch[0].tgt == Tgt::Crsf && r.ch[15].id == 15);
  CHECK(valToRaw(r.ch[0], 0) == 172 && valToRaw(r.ch[0], VMAX) == 1811 && valToRaw(r.ch[0], 2048) >= 990 && valToRaw(r.ch[0], 2048) <= 993);
  CHECK(robotPresetByName("elrs") == 3 && robotPresetByName("crsf") == 3);
  Robot q; CHECK(parseRobotCfg("preset,crsf\nch,5,off\nch,2,crsf,7\n", 36, q)); CHECK(q.ch[4].tgt == Tgt::Off && q.ch[1].tgt == Tgt::Crsf && q.ch[1].id == 7 && q.ch[1].lo == 172 && q.ch[1].hi == 1811);
  // telemetry: link statistics frame from the module
  uint8_t t[14] = {0xC8, 12, 0x14, 0xC4 /*-60*/, 0xC4, 99, 10, 1, 3, 4, 0xC6, 100, 8, 0};
  t[13] = crsfCrc8(&t[2], 11); CrsfRx rx; for (int i = 0; i < 14; ++i) rx.feed(t[i]);
  CHECK(rx.link.seen && rx.link.lq == 99 && rx.link.rssi1 == -60 && rx.link.okFrames == 1);
  t[13] ^= 1; for (int i = 0; i < 14; ++i) rx.feed(t[i]); CHECK(rx.link.badCrc == 1);
  // battery sensor frame: 12.4 V, 1.0 A, 150 mAh, 76 %
  uint8_t b[12] = {0xC8, 10, 0x08, 0, 124, 0, 10, 0, 0, 150, 76, 0}; b[11] = crsfCrc8(&b[2], 9); CrsfRx rb; for (int i = 0; i < 12; ++i) rb.feed(b[i]);
  CHECK(rb.link.battSeen && rb.link.battDv == 124 && rb.link.battPct == 76);
  printf(fails ? "%d FAILURES\n" : "ALL OK\n", fails); return fails != 0;
}
