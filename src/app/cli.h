#pragma once
#include <Arduino.h>

class IEncoder;
class AnimStation;

// ---------------------------------------------------------------------------
// Cli — serial command line on the USB-CDC port (115200 8N1, any terminal; line editing, history with the
// up/down arrows, ^C leaves the MIDI monitor).  Type "help".
//
//   system   status, info, uptime, reboot, bootsel
//   midi     midi mon on|off, midi in <st> <d1> <d2>, midi out ...
//   usb      host devices
//   panel    list / use / show / check / init  (controller profiles)
//   robot    presets and per-channel mapping
//   anim     play, rec, stop, home, loop, teach, arm, mute, solo, gain, set, take ...
//   st       ST3215 bus: ping, scan, read, torque, pos, baud, reg
//   sd       ls, cat
//   diag     raw bus / hardware diagnostics (the former single-letter commands)
// ---------------------------------------------------------------------------
class Cli {
public:
  void begin(IEncoder* enc);        // call once from setup() after Serial.begin()
  void poll();                      // call every loop()

private:
  static constexpr int LINE = 120, HIST = 8, MAXARG = 12;
  IEncoder* _enc = nullptr;
  char _line[LINE]; int _len = 0;
  char _hist[HIST][LINE]; int _nHist = 0, _histPos = 0;
  uint8_t _esc = 0; bool _lastCR = false;

  void prompt();
  void exec();
  void recall(int dir);
  void dispatch(int argc, char** argv);

  // commands (cli.cpp)
  void cmdHelp(int, char**);   void cmdStatus(int, char**); void cmdInfo(int, char**);
  void cmdReboot(int, char**); void cmdBootsel(int, char**);
  void cmdMidi(int, char**);   void cmdUsb(int, char**);    void cmdWii(int, char**);    void cmdPanel(int, char**);
  void cmdRobot(int, char**);  void cmdAnim(int, char**);   void cmdTake(int, char**);
  void cmdSt(int, char**);     void cmdSd(int, char**);     void cmdDiag(int, char**);
  void cmdEnc(int, char**);
  void cmdTransport(int, char**);  void cmdChannel(int, char**);  void cmdGain(int, char**);  void cmdSmooth(int, char**);  void cmdFb(int, char**);  void cmdCrsf(int, char**);  void cmdDisk(int, char**);  void cmdMap(int, char**);  void cmdWifi(int, char**);  void cmdLat(int, char**);  void cmdSet(int, char**);

  // raw hardware diagnostics (cli_diag.cpp)
  void diag_dxl2Ping();  void diag_dxl2Broadcast(); void diag_dxl1Ping();  void diag_dxl1Raw();
  void diag_dxl2AllBauds(); void diag_dxl2Wizard(); void diag_deLoopback(); void diag_i2cScan();
  static bool keyPressed() { while (Serial.peek() == '\n' || Serial.peek() == '\r') Serial.read(); return Serial.available() > 0; }   // stop a long test; the rest of the CR LF that started it does not count
  void diag_stRaw(uint8_t id); void diag_stTx(uint8_t id); void diag_stRx(); void diag_stScope(uint8_t id); void diag_stCapture(uint8_t id, bool readPos); void diag_stSpeed(); void diag_stAutobaud(int lo, int hi);
  void diag_encoder(IEncoder* encoder); void diag_sc09MaxLimit();

  static int  findProfile(AnimStation& a, const char* key);
  static bool profileText(AnimStation& a, int i, size_t& len);

  struct Cmd { const char* name; void (Cli::*fn)(int, char**); const char* usage; const char* help; };
  static const Cmd CMDS[];
  static const int NCMDS;
};

extern Cli cli;
