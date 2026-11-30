#pragma once
// ---------------------------------------------------------------------------
// CRSF (ExpressLRS handset protocol) — portable frame code, no Arduino calls (host-tested in test/crsf_test.cpp).
// Same wire format as picoremote/src/crsf.cpp: RC_CHANNELS_PACKED (0x16), 16 x 11 bit, 26 bytes, 420000 baud.
// Robot side (receiver): picoremote/include/crsf_channels.h  -  value 0..255 maps linearly onto 172..1811.
// ---------------------------------------------------------------------------
#include <stdint.h>

namespace Anim {

constexpr uint16_t CRSF_MIN = 172, CRSF_MID = 991, CRSF_MAX = 1811;
constexpr int      CRSF_NCH = 16, CRSF_FRAME = 26;

inline uint8_t crsfCrc8(const uint8_t* p, uint8_t n) {            // CRC-8 DVB-S2, poly 0xD5
  uint8_t crc = 0;
  while (n--) { crc ^= *p++; for (int i = 0; i < 8; ++i) crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0xD5) : (uint8_t)(crc << 1); }
  return crc;
}

inline void crsfPack(const uint16_t ch[CRSF_NCH], uint8_t out[CRSF_FRAME]) {
  out[0] = 0xEE; out[1] = 24; out[2] = 0x16;                        // TX module address, len = type + 22 + crc, RC channels
  uint32_t acc = 0; int bits = 0, o = 3;
  for (int i = 0; i < CRSF_NCH; ++i) {
    uint16_t v = ch[i] > 2047 ? 2047 : ch[i];
    acc |= (uint32_t)v << bits; bits += 11;
    while (bits >= 8) { out[o++] = (uint8_t)acc; acc >>= 8; bits -= 8; }
  }
  out[25] = crsfCrc8(&out[2], 23);
}

inline void crsfUnpack(const uint8_t in[CRSF_FRAME], uint16_t ch[CRSF_NCH]) {   // for tests / diagnostics
  uint32_t acc = 0; int bits = 0, p = 3;
  for (int i = 0; i < CRSF_NCH; ++i) {
    while (bits < 11) { acc |= (uint32_t)in[p++] << bits; bits += 8; }
    ch[i] = (uint16_t)(acc & 0x7FF); acc >>= 11; bits -= 11;
  }
}

// Telemetry coming back from the module on the same wire (link statistics 0x14).
struct CrsfLink { int8_t rssi1 = 0, rssi2 = 0; uint8_t lq = 0; int8_t snr = 0; uint8_t rfMode = 0, txPower = 0; uint32_t okFrames = 0, badCrc = 0; bool seen = false;
                  uint16_t battDv = 0; uint8_t battPct = 0; bool battSeen = false; };   // battery sensor frame (0x08) from the robot, if it sends one: volts x10, percent

class CrsfRx {
public:
  CrsfLink link;
  void feed(uint8_t b) {
    if (_pos == 0) { if (b != 0xC8 && b != 0xEA && b != 0x00) return; _buf[0] = b; _pos = 1; }
    else if (_pos == 1) { if (b < 2 || b > 62) { _pos = 0; return; } _buf[1] = b; _need = (uint8_t)(b + 2); _pos = 2; }
    else { _buf[_pos++] = b; if (_pos >= _need) { frame(); _pos = 0; } }
  }
  void reset() { _pos = 0; }
private:
  uint8_t _buf[64]; uint8_t _pos = 0, _need = 0;
  void frame() {
    uint8_t len = _buf[1];
    if (crsfCrc8(&_buf[2], len - 1) != _buf[1 + len]) { ++link.badCrc; return; }
    ++link.okFrames;
    if (_buf[2] == 0x14 && len >= 11) {
      const uint8_t* p = &_buf[3];
      link.rssi1 = (int8_t)p[0]; link.rssi2 = (int8_t)p[1]; link.lq = p[2]; link.snr = (int8_t)p[3]; link.rfMode = p[5]; link.txPower = p[6]; link.seen = true;
    } else if (_buf[2] == 0x08 && len >= 9) {                           // voltage (0.1 V, big endian), current, capacity, remaining %
      const uint8_t* p = &_buf[3];
      link.battDv = (uint16_t)((p[0] << 8) | p[1]); link.battPct = p[7]; link.battSeen = true;
    }
  }
};

} // namespace Anim
