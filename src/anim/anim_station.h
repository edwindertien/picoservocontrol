#pragma once
#include <Arduino.h>
#include "anim_engine.h"
#include "anim_store.h"
#include "anim_panel.h"
#include "anim_pattern.h"
#include "anim_robot.h"
#include "anim_map.h"
#include "anim_map_link.h"
#include "anim_crsf.h"

class OledUi;
struct HostInputEvent;

// ---------------------------------------------------------------------------
// AnimStation — animation station on the Pico 2 W board.
//
//   panels   : any MIDI controller (USB host / USB device / TRS jack) or HID device, described by a profile
//              (anim_panel.h); the profile also drives LEDs / encoder rings (bidirectional)
//   outputs  : 16 channels -> PCA9685 RC servos and/or ST3215 bus servos (robot preset, anim_robot.h)
//   teach    : on ST3215 channels an ARMED channel is released (torque off); REC then records the position you
//              move the joint to by hand, and the panel's rings follow the arm
//   storage  : takes on the micro-SD (/anim/*.csv, *.mid), or in the Pico's flash when there is no card (System menu: Disk)
// ---------------------------------------------------------------------------
class Cli;
class AnimStation : private Anim::PanelHost, private Anim::MapHost {
  friend class Cli;
  friend class AnimWeb;                                    // Wi-Fi page (anim_web.cpp)                                         // serial command line (app/cli.cpp)
public:
  struct LatStat {
    uint32_t n = 0, mn = 0xFFFFFFFFu, mx = 0; uint64_t sum = 0;
    void add(uint32_t v) { ++n; sum += v; if (v < mn) mn = v; if (v > mx) mx = v; }
  };
  enum LatPart : uint8_t { LP_STATION, LP_INPUT, LP_SERVOTOOLS, LP_USB, LP_DRAW, LP_OLED, LP_MIDI, LP_CLI, LP_N };   // who holds up the main loop
  LatStat  _latPart[LP_N];
  void latPart(LatPart p, uint32_t t0) { if (_latOn) _latPart[p].add(micros() - t0); }
  void oledPush(OledUi& ui);                                // one 32x8 tile per call
  void begin(bool oledOk);
  void tick();                                              // every loop()
  void onMidi(uint8_t status, uint8_t d1, uint8_t d2);      // any MIDI source (device port, TRS jack)
  void onHostEvent(const HostInputEvent& e);                // USB-host MIDI / HID

  void enterUi();
  void leaveUi();
  bool usesServoBus() const { for (int c = 0; c < Anim::CH; ++c) if (_robot.ch[c].tgt == Anim::Tgt::St) return true; return false; }
  bool handleInput(int delta, bool shortPress, bool longPress);   // true => back to Home
  void render(OledUi& ui);

  void setMonitor(bool on) { _monSerial = on; }
  void setFeedback(bool on) { _fbOn = on; if (on) _forceFb = true; }   // MIDI feedback to the panel (LED rings, buttons, faders)
  bool feedback() const { return _fbOn; }
  static uint32_t frameMs();  static uint32_t feedbackMs();
  bool monitor() const { return _monSerial; }
  bool pcaOk() const { return _pcaOk; }
  bool diskMode(char* msg, size_t n);                       // SD card as USB drive on the PC (leave = reboot)
  bool inDiskMode() const { return _disk; }
  // ELRS / CRSF handset output (robot preset 'crsf'): station channels -> CRSF channels over the TTL / AX12 port (UART0 on GP16/GP17, direction buffer EN = GP22)
  bool crsfOn() const { return _crsfOn; }
  bool crsfSet(bool on, char* msg, size_t n);
  void crsfSetRate(int hz) { _crsfHz = (uint16_t)(hz < 20 ? 20 : hz > 250 ? 250 : hz); }

  // mapping graph (mapping.json from the editor): control inputs -> channels, with filters / IK / overlays
  bool mapLoad(const char* name, char* msg, size_t n);      // /maps/<name>[.json] on the SD card
  bool mapLoadText(const char* json, size_t len, const char* name, char* msg, size_t n);
  void mapEnable(bool on) { if (on && !_map.active()) return; _mapOn = on; _mapHold = _mapFade = false; if (on) _map.reset(); }
  bool mapOn() const { return _mapOn; }
  void setRangeAuto(bool on) { _rangeAuto = on; }
  bool rangeAuto() const { return _rangeAuto; }
  Anim::MapLink& link() { return _link; }                   // machine-readable "map" protocol used by MapStudio (PC tool)
  bool sdOk()  const { return _store.mounted(); }           // a disk (SD card or flash) is selected

private:
  enum class Screen : uint8_t { Files, Take, Monitor, Link, Disk, Net, Menu };
  enum class Menu : uint8_t { Main, Input, Mapping, Output, System, Maps, Panels, Robots, Network, Scan };       // OLED setup menus (the take menu is only record / playback)
  enum class MapSrc : uint8_t { None, Disk, Wifi, Serial, Other, Panel };               // where the running graph came from

  Anim::Engine _eng;
  Anim::Store  _store;
  Anim::Robot  _robot;
  int          _robotIdx = 0;
  bool    _pcaOk = false, _servoIo = false, _teach = false, _torqueOff = false, _stOnline = false, _trsStarted = false;
  uint8_t _stErr = 0;
  // joint range read back from the servos (ST3215 min / max angle limit registers): the channel's 0..4095 spans exactly this range,
  // so a panel control's full travel = the joint's real range.  Only used where the robot config has no explicit lo/hi for the channel.
  int16_t _rdLo[Anim::CH], _rdHi[Anim::CH];                 // -1 = not read / not usable
  bool    _rangeAuto = true;
  bool    _teachArmed = false;                              // teach mode armed the joints itself (and disarms them again when it ends)
  Anim::ChanCfg eff(int c) const;                           // channel config with the read-back range applied
  bool    _recArmed = false;                                // REC armed the joints itself: disarm them afterwards, armed joints do not follow the playhead
  void takeStep(int dir);
  uint8_t  _noReply = 0, _pollCh = 0; uint32_t _pollAt = 0, _linkAt = 0;   // servo reads without an answer in a row; presence check
  bool stLink(); int stRead(int c);
  uint16_t _homeMask = 0; bool _homeBegun = false; uint32_t _homeT0 = 0, _homeMs = 0; uint16_t _homeFrom[Anim::CH] = {0};   // slow move to the default position (bit per joint still moving)
  int  _homeCap = 1000; uint32_t _homeCapAt = 0;            // gain limit: during and just after the move of the Home button, and while torque comes back
  Anim::Pattern _pat;                                       // sine generators (panel actions amp / freq / phase)
  void patternStep(uint32_t dtMs);
  void patternPause();                                      // Home, torque off, teach: nothing may start moving by itself afterwards; "hold" of a channel starts it again
  void patternClear();                                      // panel gone or replaced: every generator off, every hold released
  void startHome();
  void homeStep(uint32_t now);
  bool _smooth = false, _smMatch = true; int _smPct = 150; uint8_t _smAcc = 150;      // smoothing switch: servo speed = speed of the movement x _smPct %, servo acceleration (CLI "smooth"; not stored)
  int16_t _stPrev[Anim::CH]; float _stV[Anim::CH];          // last goal and streaming speed per ST channel
  int8_t  _torque[Anim::CH];                                // -1 unknown, 0 off, 1 on
  int     _gain = 1000;                                     // master gain 0..1000 permille -> P gain of the servos (Robot::pmax = 100 %)
  int16_t _gainSent[Anim::CH];                              // last torque limit written per ST channel (-1 = must (re)send)
  int16_t _pSent[Anim::CH];                                 // same for the P gain
  uint8_t _gainRR = 0;
  bool    _monSerial = false;                               // CLI "midi mon": print every incoming message
  uint16_t _pcaLast[Anim::CH];                              // RC servos: last position sent while the outputs were on (they cannot be read back)
  bool    _pk[Anim::CH];                                    // waiting for the panel control to reach the servo (soft take-over)
  uint32_t _lastFrame = 0, _lastFb = 0;
  bool    _forceFb = true, _midiWasMounted = false, _fbOn = true;
  uint32_t _fbRuns = 0, _fbRefresh = 0;                 // diagnostics: feedback periods run / last full refresh
  uint32_t _fbSent = 0, _fbRefused = 0; uint8_t _fbLast[3] = {0,0,0};   // MIDI messages queued to the panel / refused (TX ring full) / last one
  // CRSF output
  bool     _crsfOn = false;
  uint16_t _crsfHz = 100;
  uint32_t _crsfNext = 0, _crsfFrames = 0, _crsfTxEnd = 0;
  uint16_t _crsfCh[Anim::CRSF_NCH];                         // last frame sent (CRSF units)
  Anim::CrsfRx _crsfRx;
  void crsfService();
  Anim::MapGraph _map;
  static void   linkOut(const char* s, size_t n) { Serial.write((const uint8_t*)s, n); }
  static size_t linkSpace() { return (size_t)Serial.availableForWrite(); }
  Anim::MapLink _link{*this, &AnimStation::linkOut, &AnimStation::linkSpace};
  // Anim::MapHost
  Anim::MapGraph& graph() override { return _map; }
  bool mapApply(const char* json, size_t len, const char* name, char* msg, size_t n) override { bool ok = mapLoadText(json, len, name, msg, n); if (ok) _mapSrc = MapSrc::Serial; return ok; }
  bool mapEnabled() const override { return _mapOn; }
  void mapSetEnabled(bool on) override { mapEnable(on); }
  const char* mapName() const override { return _mapName; }
  bool mapLoadFile(const char* name, char* msg, size_t n) override { return mapLoad(name, msg, n); }
  bool mapWriteFile(const char* name, const char* text, char* msg, size_t n) override;
  int  mapList(char names[][24], int max) override;
  uint32_t nowMs() const override { return millis(); }
  float mapOut(int c) const override { return (c >= 0 && c < Anim::CH) ? (float)_eng.out[c] / (float)Anim::VMAX : 0.0f; }
  size_t robotJson(char* buf, size_t cap) override;
  bool robotSelect(const char* name, char* msg, size_t n) override;
  bool    _mapOn = false;
  bool    _webChecked = false;                              // Wi-Fi auto-start is decided once, after USB host and TRS MIDI own their PIO state machines
  char    _mapName[24] = "";
  void mapEarly(uint32_t now);                              // graph blocks that do not depend on playback -> live input of the engine
  void mapLate();                                           // blocks downstream of in.chan -> overlay on the engine output
  void mapAutoload();
  bool mapDrives(int ch) const { return _mapOn && _map.used(ch) && !_map.isLate(ch); }   // a live-stage graph output belongs to this channel
  bool mapOwns(int ch) const { return mapDrives(ch) && !_mapHold; }                        // ... and drives it now
  // Home with the graph of a HID panel: its sticks would pull the arm straight back, so the graph waits until one of its controls is moved, then fades in.
  bool     _mapHold = false, _mapFade = false; uint32_t _mapFadeT0 = 0;
  uint16_t _mapFrom[Anim::CH] = {0}; int16_t _holdAx[8] = {0};
  void mapHoldStart();
  void mapHoldEnd();

  // ---- timing probe (CLI "lat"): panel event -> servo write, in microseconds
  bool     _latOn = false, _latPending = false;
  uint32_t _latEvtUs = 0, _latPickUs = 0, _latLastTick = 0, _latLastFrame = 0, _latCurEvt = 0;
  LatStat  _latUsb, _latWait, _latWrite, _latTotal, _latLoop, _latPeriod, _latFbMsg;
  uint32_t _latBin[6] = {0, 0, 0, 0, 0, 0};                 // total latency: <5, <10, <20, <30, <50, >=50 ms
  // The picture goes to the OLED in small pieces, only what changed and only when the next servo frame is not due yet:
  // a full transfer takes longer than half a frame and made the servo updates irregular.
  bool     _oledFull = true;                                // next push sends everything (another screen has drawn meanwhile)
  uint32_t _oledDrawn = 0, _oledSent = 0;
  uint8_t  _oledShown[512] = {}, _oledTile = 0; uint16_t _oledTodo = 0;
  void latMark(uint32_t evtUs);
  void latReset();

  // panels
  struct ProfileRef { char name[Anim::Panel::NAME_N]; int8_t builtin; char file[24]; char map[24]; bool hid; uint8_t nUsb; uint16_t vid[4], pid[4]; };
  static constexpr int MAX_PANEL_FILES = 12, MAX_PROF = 28;  // files listed from /panels; files + built-ins
  ProfileRef   _prof[MAX_PROF];                              // disk files first: they win over a built-in with the same name or USB id
  int          _nProf = 0, _selProf = 0, _midiProf = -1, _hidProf = -1;
  bool         _mapPanelHid = false;                         // the panel graph belongs to a HID panel (it only goes away when that kind of panel is replaced)
  int          _pinMidi = -1, _pinHid = -1;                  // profile picked by hand, per kind
  void applyPanelMap(int i);
  Anim::Panel  _pm, _ph;                                    // active MIDI / HID panel
  char         _mon[3][22];

  // input monitor (OLED): last value of every control that came in, drawn per device (turn the knob: MIDI / HID / event log)
  uint8_t  _ccVal[128] = {0};
  uint32_t _ccSeen[4] = {0, 0, 0, 0}, _noteOn[4] = {0, 0, 0, 0}, _noteSeen[4] = {0, 0, 0, 0};
  uint8_t  _pbVal = 64; bool _pbSeen = false;
  int16_t  _hidAx[8] = {0}; uint8_t _hidAxSeen = 0; uint32_t _hidBtn = 0; int8_t _hidSlot = -1;
  char     _monLast[12] = "";
  uint8_t  _monView = 0;                                     // 0 MIDI controls, 1 HID device, 2 event log
  void     monMidi(uint8_t status, uint8_t d1, uint8_t d2);
  void     renderMonMidi(OledUi& ui);
  void     renderMonHid(OledUi& ui);
  void     renderMonLog(OledUi& ui);

  // ui
  Screen  _screen = Screen::Files;
  int     _cursor = 0, _top = 0, _item = 0, _sel = 0;
  bool    _confirmDelete = false;
  int     _currentFile = -1;
  char    _msg[22] = "";
  uint32_t _msgUntil = 0;

  void say(const char* m, uint32_t ms = 1500);
  void monPush(const char* m);

  // robot / outputs
  void applyRobot(int idx, bool save);
  void loadRobotCfg();
  void stSetup();
  void servoFrame(uint32_t now);
  void writeOutputs();
  bool hasSt(int ch) const { return _robot.ch[ch].tgt == Anim::Tgt::St; }
  bool hasPca(int ch) const { return _robot.ch[ch].tgt == Anim::Tgt::Pca; }
  bool stSilent() const { return _noReply >= 6; }          // no bus servo answers: not connected, or no power
  bool teachLocked(int ch) const;                          // joint is limp (torque off, or hand-teach on an armed joint)
  void invalidatePickup();

  // panels
  void buildProfileList();
  bool loadProfile(int i, bool manual = true);             // manual = chosen by a person (menu / CLI): later hot-plug auto-selection leaves that kind of panel alone
  void autoSelect(int slot);
  void wiimoteOn();
  static uint16_t devVid(int slot); static uint16_t devPid(int slot);   // USB devices and the Wiimote
  void defaultMidiPanel();                                 // nanoKONTROL2 when no MIDI profile is active
  // panel files, for the Wi-Fi page.  id = file name ("bcf2000.map") or "b<n>" for built-in n
  void panelId(int i, char* out, size_t n) const;
  int  panelIndex(const char* id) const;                   // -1 = not in the list
  const char* panelText(int i, size_t& len);               // valid until the next panel call; nullptr = unreadable
  bool panelSave(const char* name, const char* text, size_t len, char* msg, size_t n);   // /panels/<name>.map on the selected disk; takes effect at once
  bool panelDelete(int i, char* msg, size_t n);
  void panelFeedback(uint32_t now);
  void startInit() { _initIdx = 0; _initNext = millis() + 1000; _forceFb = true; _pm.resync(); }       // panel (re)connected or profile changed: run its init messages, then the LEDs
  int      _initIdx = 0;
  uint32_t _initNext = 0;
  void pollTrsMidi();
  static bool sendTrampoline(void* ctx, const uint8_t* m, uint8_t n);

  // transport
  void doPlay(); void doRec(); void doStop();
  void autoSave();
  void openFile(int idx);
  void newTake();
  void takeMenuClick();
  int  itemCount() const { return 10; }
  void itemText(int i, char* buf, size_t n) const;
  void renderFiles(OledUi& ui);
  void renderTake(OledUi& ui);
  void renderMonitor(OledUi& ui);
  void renderDisk(OledUi& ui);
  void renderMenu(OledUi& ui);
  Menu     _menu = Menu::Main;
  int      _mcur[10] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  uint32_t _fmtArm = 0;                                       // "Format flash" asks for a second click within 3 s
  MapSrc   _mapSrc = MapSrc::None;
  char     _maps[12][24]; int _nMaps = 0;                     // /maps listing for the "load from disk" screen (panel-matching names first)
  int      menuCount() const;
  void     menuText(int i, char* b, size_t n) const;
  bool     menuClick(int i);                                  // true = leave the station UI
  void     openMenu(Menu m) { _menu = m; _screen = Screen::Menu; }
  void     mapsScan();
  static Menu menuParent(Menu m) { return m == Menu::Maps ? Menu::Mapping : m == Menu::Panels ? Menu::Input : m == Menu::Robots ? Menu::Output : m == Menu::Scan ? Menu::Network : Menu::Main; }
  void     diskChanged();                                     // another disk selected: reread its panels, takes and Wi-Fi settings
  const char* mapSrcName() const;
  bool _disk = false;
  void renderLink(OledUi& ui);                              // picoRemote-style view: link quality, RSSI, sticks, switches, keypad
  void crsfFollowPreset();                                  // CRSF robot selected -> output on; another robot -> off

  // Anim::PanelHost
  void setValue(int ch, int v12) override;
  void nudge(int ch, int delta12, int max12) override;
  void setKnob(int ch, int v7) override;
  void toggle(Anim::Act what, int ch) override;
  void armAll() override;
  void transport(Anim::Act a) override;
  void step(int dir) override;
  void jog(int ms) override;
  void scrub(int v12) override;
  void gain(int permille) override;
  void gainStep(int d, int floor) override;
  void smooth(bool on) override;
  void pattern(Anim::Act what, int ch, int v7) override;
  void limp(bool on) override { if (on != _teach) transport(Anim::Act::Teach); }
};

extern AnimStation animStation;
