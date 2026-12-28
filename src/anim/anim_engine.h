#pragma once
// ---------------------------------------------------------------------------
// Anim::Engine — record / play-back / scrub / mix logic of the animation station.
// Pure logic (no Arduino calls, time is passed in) so it is unit-tested on the host.
//
//  * live[]   : what the inputs say right now (0..VMAX, 12 bit)
//  * out[]    : what the servos should do (0..VMAX), valid after tick()
//  * arm[]    : channel is armed for recording
//  * mute[]   : channel does not play back its recording (live drives it instead)
//  * solo[]   : if any solo is set, only soloed channels play back
//  * hold[]   : the output of the channel stands still, whatever the inputs or the recording do
//  * knob[]   : per-channel offset added to the live value
//
//  * cursor   : playhead while stopped. play() starts there, record() punches in there,
//               step()/seek() move it and (scrub) make the outputs follow the recording.
//
// Fixes compared with the Arduino-Mega version:
//  * explicit end-of-take (lenMs), recording replaces only the armed channels,
//  * channels never touched by an input stay at centre,
//  * outputs hold their last position when a take stops (no jump back to the faders).
// ---------------------------------------------------------------------------
#include "anim_take.h"

namespace Anim {

class Engine {
public:
  enum class State : uint8_t { Stop, Play, Rec };

  Engine();

  // --- take management ---
  void newTake(const char* name);
  Take& take() { return _take; }
  const Take& take() const { return _take; }
  bool dirty = false;
  bool hasData(int ch) const { return _hasData[ch]; }
  void rescan() { scanData(); _cursor = 0; _scrub = false; rewind(0); }   // call after the take has been filled from a file

  // --- transport ---
  bool play(uint32_t now);                      // from the cursor (wraps to 0 when the cursor is at the end)
  bool record(uint32_t now);                    // punch-in at the cursor; false if no channel armed
  void stop(uint32_t now);                      // keeps the playhead where it stopped
  void home();                                  // playhead to 0, outputs back to live control
  void step(int dir, uint32_t ms, uint32_t now);// move playhead by dir*ms (also while playing = seek)
  void seek(uint32_t pos, uint32_t now);
  State state() const { return _state; }
  uint32_t posMs(uint32_t now) const;           // current position (playing/recording) or the cursor
  uint32_t cursor() const { return _cursor; }
  bool scrubbing() const { return _scrub; }
  bool loop = false;

  // --- inputs ---
  void setLive(int ch, uint16_t v, uint32_t now);
  void setHold(int ch, bool on);                // on: stop where the output is now, live[] follows it
  void setKnob(int ch, uint8_t v7);             // 0..127, 64 = no offset

  // --- mixing, call every output frame (20..50 Hz) ---
  void tick(uint32_t now);

  uint16_t out[CH];
  uint16_t live[CH];
  bool arm[CH], mute[CH], solo[CH], hold[CH];
  int16_t knob[CH];

private:
  Take   _take;
  Ev     _store[MAX_EV];
  Ev     _rec[MAX_REC_EV];
  uint16_t _recN = 0;
  int32_t  _lastRec[CH];
  bool   _hadKept = false;
  uint32_t _oldLen = 0;
  State  _state = State::Stop;
  bool   _scrub = false;
  uint32_t _cursor = 0;
  uint32_t _t0 = 0;                             // millis() at take position 0 while playing/recording
  uint16_t _ptr = 0;
  uint16_t _val[CH];
  bool   _have[CH];
  bool   _hasData[CH];
  bool   _drv[CH];                              // out[] came from the recording on the last tick

  void scanData();
  void rewind(uint32_t pos);
  void applyUntil(uint32_t pos);
  void finishRecording(uint32_t now);
  void holdOutputs();
  bool anySolo() const;
};

} // namespace Anim
