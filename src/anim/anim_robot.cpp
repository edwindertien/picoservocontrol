#include "anim_robot.h"
#include <string.h>
#include <stdlib.h>
#include <strings.h>

namespace Anim {

const char* robotPresetName(int idx) { return idx == 1 ? "SO-ARM" : idx == 2 ? "RC16" : idx == 3 ? "CRSF" : "RC8"; }
const char* robotPresetFile(int idx) { return idx == 1 ? "soarm" : idx == 2 ? "rc16" : idx == 3 ? "crsf" : "rc8"; }
int robotPresetByName(const char* n) {
  if (!strcasecmp(n, "rc8")) return 0;
  if (!strcasecmp(n, "rc16")) return 2;
  if (!strcasecmp(n, "crsf") || !strcasecmp(n, "elrs")) return 3;
  if (!strcasecmp(n, "soarm") || !strcasecmp(n, "so-arm")) return 1;
  return -1;
}

void robotPreset(int idx, Robot& r) {
  r = Robot();
  strncpy(r.name, robotPresetName(idx), sizeof(r.name) - 1);
  if (idx == 1) {                                  // SO-ARM100/101: six ST3215, ids 1..6, raw 0..4095 maps 1:1
    for (int c = 0; c < 6; ++c) { r.ch[c].tgt = Tgt::St; r.ch[c].id = (uint8_t)(c + 1); }
    r.autoArm = true;
    static const uint8_t rest[6] = {64, 0, 127, 64, 64, 0};      // folded: base and wrist in the middle, gripper closed
    for (int c = 0; c < 6; ++c) r.start[c] = rest[c];
    r.pmax[0] = 16;                                // pan carries the whole arm: sticks and resonates at more
  } else if (idx == 3) {                           // ELRS handset: station channel n -> CRSF channel n, 0..VMAX -> 172..1811 (receiver side: 0..255)
    for (int c = 0; c < CH; ++c) { r.ch[c].tgt = Tgt::Crsf; r.ch[c].id = (uint8_t)c; r.ch[c].lo = 172; r.ch[c].hi = 1811; }
  } else {                                         // RC8: Arduino-Mega-style station, 8 RC servos on PCA9685 outputs 0..7; RC16: all 16 outputs
    int n = idx == 2 ? CH : 8;
    for (int c = 0; c < n && c < CH; ++c) { r.ch[c].tgt = Tgt::Pca; r.ch[c].id = (uint8_t)c; }
  }
}

bool parseRobotCfg(const char* text, size_t len, Robot& r) {
  bool any = false; char line[96]; size_t i = 0;
  while (i < len) {
    size_t k = 0;
    while (i < len && text[i] != '\n') { if (k < sizeof(line) - 1) line[k++] = text[i]; ++i; }
    ++i; line[k] = 0;
    char* h = strchr(line, '#'); if (h) *h = 0;
    char* t[CH + 1]; int n = 0; char* p = line;
    while (n < CH + 1) { while (*p == ' ' || *p == '\t' || *p == '\r') ++p; if (!*p) break; t[n++] = p; while (*p && *p != ',') ++p; if (*p) *p++ = 0; else break; }
    if (n >= 2 && !strcasecmp(t[0], "preset")) { int pi = robotPresetByName(t[1]); if (pi >= 0) { robotPreset(pi, r); any = true; } }
    else if (n >= 2 && !strcasecmp(t[0], "start")) {
      for (int c = 0; c < n - 1; ++c) { int v = atoi(t[c + 1]); r.start[c] = (uint8_t)(v < 0 ? 0 : v > 127 ? 127 : v); }
      any = true;
    }
    else if (n >= 2 && !strcasecmp(t[0], "pmax")) {
      for (int c = 0; c < n - 1; ++c) { int v = atoi(t[c + 1]); r.pmax[c] = (uint8_t)(v < ST_P_MIN ? ST_P_MIN : v > 50 ? 50 : v); }
      any = true;
    }
    else if (n >= 3 && !strcasecmp(t[0], "ch")) {
      int c = atoi(t[1]) - 1; if (c < 0 || c >= CH) continue;
      ChanCfg& cc = r.ch[c];
      if (!strcasecmp(t[2], "off")) { cc = ChanCfg(); any = true; continue; }
      if (n < 4) continue;
      cc.tgt = !strcasecmp(t[2], "st") ? Tgt::St : !strcasecmp(t[2], "pca") ? Tgt::Pca : !strcasecmp(t[2], "crsf") ? Tgt::Crsf : Tgt::Off;
      cc.id = (uint8_t)atoi(t[3]);
      cc.lo = (n >= 5) ? (uint16_t)atoi(t[4]) : (cc.tgt == Tgt::Crsf ? 172 : 0); cc.hi = (n >= 6) ? (uint16_t)atoi(t[5]) : (cc.tgt == Tgt::Crsf ? 1811 : VMAX); cc.inv = (n >= 7) && atoi(t[6]) != 0;
      any = true;
    }
  }
  return any;
}

int gainToP(const Robot& r, int c, int g) { int p = (r.pmax[c] * g + 500) / 1000; return p < ST_P_MIN ? ST_P_MIN : p; }
int gainToLimit(int g) { return g >= 100 ? 1000 : g < 0 ? 0 : g * 10; }
uint16_t startVal(const Robot& r, int c) { return r.start[c] == 64 ? 2048 : (uint16_t)((int32_t)r.start[c] * VMAX / 127); }

int valToRaw(const ChanCfg& c, uint16_t v) {
  if (v > VMAX) v = VMAX;
  if (c.inv) v = (uint16_t)(VMAX - v);
  return (int)c.lo + (int)(((int32_t)(c.hi - c.lo) * v + VMAX / 2) / VMAX);
}

uint16_t rawToVal(const ChanCfg& c, int raw) {
  int span = (int)c.hi - (int)c.lo; if (span <= 0) return 0;
  int32_t v = ((int32_t)(raw - (int)c.lo) * VMAX + span / 2) / span;
  if (v < 0) v = 0;
  if (v > VMAX) v = VMAX;
  return (uint16_t)(c.inv ? VMAX - v : v);
}

} // namespace Anim
