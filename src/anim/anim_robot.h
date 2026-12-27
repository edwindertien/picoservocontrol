#pragma once
// Robot presets: which servo/output each animation channel drives.  Pure logic (host-tested).
#include "anim_take.h"
#include <stddef.h>

namespace Anim {

enum class Tgt : uint8_t { Off, Pca, St, Crsf };  // unused | PCA9685 output (RC servo) | ST3215 bus servo | ELRS/CRSF channel (id = CRSF channel 0..15, raw 172..1811)

struct ChanCfg {
  Tgt      tgt = Tgt::Off;
  uint8_t  id  = 0;                                // PCA output 0..15  or  ST3215 servo id
  uint16_t lo  = 0, hi = VMAX;                     // raw target range that 0..VMAX is mapped onto
  bool     inv = false;
};

struct Robot {
  char    name[14] = "RC servos";
  ChanCfg ch[CH];
  uint8_t start[CH];                               // default position, MIDI scale 0..127 (64 = middle): used until a measured position, a panel or a take says otherwise
  Robot() { for (int c = 0; c < CH; ++c) start[c] = 64; }
  bool    autoArm = false;                         // REC with nothing armed arms every channel (hand-teaching robots)
};

constexpr int ROBOT_PRESETS = 4;                   // 0 = RC8 (8 servos on the PCA9685), 1 = SOARM (6 x ST3215), 2 = RC16 (all 16 PCA9685 outputs), 3 = CRSF (16 ELRS channels)
const char* robotPresetFile(int idx);              // name used in /anim/robot.cfg
void robotPreset(int idx, Robot& r);
int  robotPresetByName(const char* name);          // -1 if unknown
const char* robotPresetName(int idx);

// /anim/robot.cfg:   preset,soarm
//                    ch,3,st,3,1024,3072,0        channel,target,id[,lo,hi,invert]   (target: st | pca | crsf | off)
//                    start,64,0,127,64,64,0       default position per channel, 0..127 (missing = unchanged)
bool parseRobotCfg(const char* text, size_t len, Robot& r);

uint16_t startVal(const Robot& r, int c);           // default position as an animation value
int      valToRaw(const ChanCfg& c, uint16_t v);   // animation value -> raw target (ticks / servo counts)
uint16_t rawToVal(const ChanCfg& c, int raw);      // inverse, for measured positions

} // namespace Anim
