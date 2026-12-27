#pragma once
// ---------------------------------------------------------------------------
// AnimWeb — the mapping editor served by the Pico itself over its own Wi-Fi access point.
//
//   CLI:  wifi on | off | status          (off at boot unless /wifi.txt says "auto", see below)
//   Join the network (default SSID "AnimStation", password "animation"), open http://192.168.42.1/
//
// The page is compiled into the firmware (web_page.h, gzip; regenerate with tools/mkweb.py after changing the editor).
// If /www/index.html exists on the disk (SD card or flash) it is served instead (handy for trying page changes without re-flashing).
//
// /wifi.txt on the disk (optional), one setting per line. The OLED Wi-Fi menu and the CLI (wifi ssid|pass|mode|auto) write it too:
//   line 1  SSID        line 2  password (8..63 characters)
//   line 3  "auto"      start Wi-Fi at boot (leave the line out, or write anything else, to start it by hand: CLI "wifi on" / OLED Wi-Fi screen)
//   line 4  "join"      JOIN that network (router / phone hotspot) instead of making one; the page is then at the IP shown on the OLED / "wifi status".
//                       If the network cannot be joined within ~15 s the station falls back to its own access point (AnimStation / animation).
//   Without line 4 the station is the access point (SSID / password = lines 1 and 2), page at http://192.168.42.1/
//
// The page talks to the same endpoints as the PC tool (tools/mapstudio), so the editor code is the same:
//   GET /api/status, GET|PUT /api/graph, POST /api/set | param | enable, GET /api/maps, POST /api/maps/save | load,
//   GET /api/panels, GET|PUT /api/panel, POST /api/panels/use | delete  (control-panel profiles; only here, not in the PC tool)
//   GET /api/frame  (latest live values; the page polls it ~15x per second)
// Everything runs in the main loop on core 0, like the 50 Hz station frame and the serial CLI: no extra threads.
// ---------------------------------------------------------------------------
#include <Arduino.h>

class AnimStation;

class AnimWeb {
public:
  explicit AnimWeb(AnimStation& st) : _st(st) {}
  bool begin(char* msg, size_t n);       // start the access point + web server (blocks for about a second)
  void end();
  void tick();                           // every loop(): serves at most one pending request
  bool running() const { return _on; }
  void autostart();                      // /wifi.txt with a third line "auto"
  void reloadConfig();                   // (re)read /wifi.txt from the selected disk; defaults when it is missing
  bool saveConfig(char* msg, size_t n);  // write the settings below to /wifi.txt
  // settings (what begin() uses; changing them does not touch a running connection: reconnect to apply)
  const char* cfgSsid() const { return _ssid; }
  const char* cfgPass() const { return _pass; }
  bool cfgJoin() const { return _join; }
  bool cfgAuto() const { return _auto; }
  bool setSsid(const char* s);           // 1..32 characters
  bool setPass(const char* p);           // 8..63 characters (WPA2)
  void setJoin(bool j) { _join = j; }
  void setAuto(bool a) { _auto = a; }
  // network scan (runs in the background; tick() collects the result). Not while this station is the access point.
  enum ScanState : uint8_t { SCAN_IDLE, SCAN_BUSY, SCAN_DONE, SCAN_FAIL };
  bool startScan(char* msg, size_t n);
  ScanState scanState() const { return _scan; }
  int  scanCount() const { return _nScan; }
  const char* scanSsid(int i) const { return _scanSsid[i]; }
  int  scanRssi(int i) const { return _scanRssi[i]; }
  static constexpr int SCAN_MAX = 12;
  void status(char* out, size_t n) const;
  static constexpr int JOIN_MS = 15000;  // how long a join attempt may take before the access point is started instead
  enum Mode : uint8_t { OFF, AP, JOINED, AP_FALLBACK };
  Mode mode() const { return _mode; }
  const char* ssid() const { return _mode == AP_FALLBACK ? "AnimStation" : _ssid; }
  const char* password() const { return _mode == AP_FALLBACK ? "animation" : _pass; }
  void ip(char* out, size_t n) const;    // dotted address of the page ("-" when off / not connected)
  int  rssi() const;                     // dBm while joined to a network, 0 otherwise
  bool linkUp() const;                   // AP running, or joined and still connected

private:
  AnimStation& _st;
  bool _on = false;
  Mode _mode = OFF;
  bool _join = false, _auto = false, _cfgLoaded = false;
  char _ssid[34] = "AnimStation", _pass[66] = "animation";
  ScanState _scan = SCAN_IDLE;
  bool _scanRadioWasOff = false;
  uint32_t _scanT0 = 0;
  int  _nScan = 0;
  char _scanSsid[SCAN_MAX][33];
  int8_t _scanRssi[SCAN_MAX];
  void pollScan();
  void routes();
};

AnimWeb& animWeb();
