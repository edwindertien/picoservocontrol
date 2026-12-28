#include "cli.h"
#include <Wire.h>
#include <SD.h>
#include "../config.h"
#include "../app_state.h"
#include "../drivers/iencoder.h"
#include "../drivers/servo_bus.h"
#include "../drivers/midi_engine.h"
#include "../drivers/usb_host_engine.h"
#include "../drivers/wiimote.h"
#include "../drivers/oled_ui.h"
#if defined(BOARD_ANIM_PICO2W)
  #include "../anim/anim_station.h"
  #include "../anim/anim_panel.h"
  #include "../anim/anim_robot.h"
  #include "../anim/anim_web.h"
  using namespace Anim;
#endif

extern AppState appState;
Cli cli;

// ------------------------------------------------------------------ helpers --
static bool parseNum(const char* s, long& v) {              // decimal, 0x.. hex
  if (!s || !*s) return false;
  char* e; v = strtol(s, &e, 0); return *e == 0;
}
static bool parseHex(const char* s, long& v) {               // MIDI bytes: plain hex ("B0", "7f", "0x1F")
  if (!s || !*s) return false;
  char* e; v = strtol(s, &e, 16); return *e == 0;
}
static bool isOn(const char* s)  { return !strcasecmp(s, "on")  || !strcmp(s, "1") || !strcasecmp(s, "yes"); }
static bool isOff(const char* s) { return !strcasecmp(s, "off") || !strcmp(s, "0") || !strcasecmp(s, "no"); }
static void usage(const char* u) { Serial.print(F("usage: ")); Serial.println(u); }

#define NEED(n, u) do { if (argc < (n)) { usage(u); return; } } while (0)

// ------------------------------------------------------------------ command table
const Cli::Cmd Cli::CMDS[] = {
  { "help",    &Cli::cmdHelp,      "help [command]",                     "list commands, or show details of one" },
  { "status",  &Cli::cmdStatus,    "status",                             "one-screen overview: USB, SD, robot, panel, transport" },
  { "info",    &Cli::cmdInfo,      "info",                               "build and pin map" },
  { "midi",    &Cli::cmdMidi,      "midi mon [on|off] | in <st> <d1> [d2] | out <st> <d1> [d2]",
                                   "live monitor of every MIDI / HID event; inject a message as if it came from the panel; send one to the panel (LED test)" },
  { "usb",     &Cli::cmdUsb,       "usb",                                "USB host devices and MIDI ports" },
  { "wii",     &Cli::cmdWii,       "wii [connect|off]",                  "Wiimote over Bluetooth: 'connect' searches for 30 s, hold 1 + 2 on the Wiimote meanwhile; no argument = state, battery, stick and tilt" },
  { "panel",   &Cli::cmdPanel,     "panel list | use <n|name> | show | check <n|name> | init | reload",
                                   "controller profiles (built-in and /panels/*.map on the disk)" },
  { "robot",   &Cli::cmdRobot,     "robot | preset <n|name> | range [auto|full] | set <ch> <st|pca|off> [id [lo hi [inv]]] | save | cfg",
                                   "which servo each animation channel drives" },
  { "anim",    &Cli::cmdAnim,      "anim on|off",                        "start / stop servo output of the station (same as opening the Animation screen)" },
  { "play",    &Cli::cmdTransport, "play",                               "start playback from the playhead" },
  { "rec",     &Cli::cmdTransport, "rec",                                "record (arms all joints first when the robot preset says so)" },
  { "stop",    &Cli::cmdTransport, "stop",                               "stop; on a stopped station: rewind" },
  { "home",    &Cli::cmdTransport, "home",                               "stop, rewind and move the servos slowly to the default position" },
  { "loop",    &Cli::cmdTransport, "loop [on|off]",                      "loop playback" },
  { "teach",   &Cli::cmdTransport, "teach [on|off]",                     "hand-guiding (off at start): ON arms the ST3215 joints and releases them (limp) so you can move them by hand and the panel follows; recording keeps them limp. Disarm a joint to keep it stiff" },
  { "torque",  &Cli::cmdTransport, "torque [on|off]",                    "all servos: OFF releases every joint (the arm drops!) and stops playback; ON: ST3215 hold the pose they are in, RC servos jump back to their last position" },
  { "step",    &Cli::cmdTransport, "step f|b [ms]",                      "move the playhead (default 100 ms)" },
  { "seek",    &Cli::cmdTransport, "seek <ms>",                          "playhead to an absolute time" },
  { "arm",     &Cli::cmdChannel,   "arm <ch|all> [on|off]",              "arm channel(s) for recording" },
  { "mute",    &Cli::cmdChannel,   "mute <ch|all> [on|off]",             "mute channel(s)" },
  { "solo",    &Cli::cmdChannel,   "solo <ch|all> [on|off]",             "solo channel(s)" },
  { "set",     &Cli::cmdSet,       "set <ch> <0..4095>",                 "set a live value (ignores the panel take-over window)" },
  { "gain",    &Cli::cmdGain,      "gain [0..100]",                      "master gain = P gain of the servos in percent of each joint's maximum (ST3215)" },
  { "smooth",  &Cli::cmdSmooth,    "smooth [on|off] | match <50..400>|off | acc <0..254>", "smoothing switch: servo speed = speed of the movement x match %, servo acceleration (not stored)" },
  { "map",     &Cli::cmdMap,       "map | list | ls | load <name> | save <name> | demo | on | off | show | set <id> <0..1> | param <id> <key> <v> | info | put <n> | get | watch on [hz]|off",
                                   "mapping graph from the editor (/maps/*.json on the disk: SD card or flash; /maps/default.json loads at boot)" },
  { "wifi",    &Cli::cmdWifi,      "wifi [on|off|status] | config | ssid <name> | pass <password> | mode ap|join | auto on|off | scan | reload",
                                   "mapping editor over Wi-Fi (own access point, or join a network). Settings live in /wifi.txt on the disk; ssid/pass/mode/auto save it at once, reconnect ('wifi off', 'wifi on') to apply. Quote names with spaces: wifi ssid \"My Net\"" },
  { "crsf",    &Cli::cmdCrsf,      "crsf [on|off|rate <hz>]",            "ELRS handset output: channels of robot preset 'crsf' go to the BetaFPV module (TTL / AX12 port J6/J21, GP16/GP17, EN GP22); no argument = status" },
  { "disk",    &Cli::cmdDisk,      "disk | use sd|flash | format | force on|off | on | off",
                                   "storage: SD card (preferred) or the Pico's flash (fallback without a card). 'use' switches, 'format' erases the flash. Flash writes are refused while a USB device is on the USB-A port (they pause the USB host); 'force on' allows them anyway (test). 'on' = SD card as a USB drive on the PC (MSC); 'off' = reboot" },
  { "fb",      &Cli::cmdFb,        "fb [on|off]",                        "MIDI feedback to the panel (LED rings / buttons / faders follow the robot); no argument = show state" },
  { "lat",     &Cli::cmdLat,       "lat on|off|reset|show",              "timing probe: panel event -> servo write (USB, loop wait, frame wait, bus time), loop stalls, frame jitter" },
  { "take",    &Cli::cmdTake,      "take list | load <n|name> | save | new | rm <n|name> | info", "takes on the disk (SD card or flash)" },
  { "st",      &Cli::cmdSt,        "st ping <id> | scan [lo hi] | autobaud [lo hi] | raw [id] | tx [id] | rx | scope [id] | speed | read <id> | torque <id> on|off | pos <id> <0..4095> [spd [acc]] | baud [n] | reg <id> <addr> | tune <id> [p|d|i|min|dead <n>]... | factory | save",
                                   "ST3215 bus tools; 'raw' is the wiring probe (tests both EN polarities and shows the bytes on the wire)" },
  { "sd",      &Cli::cmdSd,        "sd info | ls [path] | cat <path>",   "files on the selected disk (SD card or flash, see 'disk')" },
  { "diag",    &Cli::cmdDiag,      "diag i2c|enc|de|dxl2 ping|dxl2 bcast|dxl2 bauds|dxl2 wiz|dxl1 ping|dxl1 raw|sc09",
                                   "raw bus / hardware diagnostics" },
  { "enc",     &Cli::cmdEnc,       "enc | enc edges <1..8>",             "encoder: show / set quadrature edges per click (menu steps per detent), live" },
  { "reboot",  &Cli::cmdReboot,    "reboot",                             "restart the firmware" },
  { "bootsel", &Cli::cmdBootsel,   "bootsel",                            "restart into the USB bootloader (UF2)" },
};
const int Cli::NCMDS = sizeof(Cli::CMDS) / sizeof(Cli::CMDS[0]);

// ------------------------------------------------------------------ line editor --
void Cli::begin(IEncoder* enc) {
  _enc = enc; _len = 0; _nHist = _histPos = 0; _esc = 0; _lastCR = false;
  Serial.println(F("\r\n[CLI] type 'help' for commands"));
  prompt();
}

void Cli::prompt() { Serial.print(F("> ")); }

void Cli::recall(int dir) {
  if (_nHist == 0) return;
  int p = _histPos + dir;
  if (p < 0) p = 0;
  if (p > _nHist) p = _nHist;
  _histPos = p;
  while (_len) { Serial.print(F("\b \b")); --_len; }
  if (_histPos < _nHist) { strcpy(_line, _hist[_histPos]); _len = (int)strlen(_line); Serial.print(_line); }
}

void Cli::poll() {
#if defined(BOARD_ANIM_PICO2W)
  animStation.link().poll();                        // map watch stream, upload timeout
#endif
  while (Serial.available()) {
    int c = Serial.read();
#if defined(BOARD_ANIM_PICO2W)
    if (animStation.link().rawActive()) { animStation.link().rawByte((uint8_t)c); continue; }   // payload of "map put <n>"
#endif
    if (_esc == 1) { _esc = (c == '[' || c == 'O') ? 2 : 0; continue; }
    if (_esc == 2) {
      if (c == 'A') { _esc = 0; recall(-1); }
      else if (c == 'B') { _esc = 0; recall(+1); }
      else if ((c >= '0' && c <= '9') || c == ';') { /* stay in the sequence */ }
      else _esc = 0;
      continue;
    }
    if (c == 27) { _esc = 1; continue; }
    if (c == '\r' || c == '\n') {
      if (c == '\n' && _lastCR) { _lastCR = false; continue; }
      _lastCR = (c == '\r');
      Serial.print(F("\r\n"));
      exec();
      prompt();
      continue;
    }
    _lastCR = false;
    if (c == 8 || c == 127) { if (_len) { --_len; Serial.print(F("\b \b")); } continue; }
    if (c == 3) {                                   // ^C: drop the line, stop the monitor
      _len = 0; Serial.print(F("^C\r\n"));
#if defined(BOARD_ANIM_PICO2W)
      animStation.setMonitor(false);
#endif
      prompt(); continue;
    }
    if (c >= 32 && c < 127 && _len < LINE - 1) { _line[_len++] = (char)c; Serial.write((uint8_t)c); }
  }
}

void Cli::exec() {
  _line[_len] = 0;
  if (_len > 0 && (_nHist == 0 || strcmp(_hist[_nHist - 1], _line))) {
    if (_nHist == HIST) { memmove(_hist[0], _hist[1], (HIST - 1) * LINE); --_nHist; }
    strcpy(_hist[_nHist++], _line);
  }
  _histPos = _nHist;
  char buf[LINE]; strcpy(buf, _line); _len = 0;
  char* argv[MAXARG]; int argc = 0;
  for (char* p = buf; *p && argc < MAXARG; ) {
    while (*p == ' ' || *p == '\t') ++p;
    if (!*p) break;
    if (*p == '"') { argv[argc++] = ++p; while (*p && *p != '"') ++p; if (*p) *p++ = 0; }
    else { argv[argc++] = p; while (*p && *p != ' ' && *p != '\t') ++p; if (*p) *p++ = 0; }
  }
  if (argc) dispatch(argc, argv);
}

void Cli::dispatch(int argc, char** argv) {
  if (!strcmp(argv[0], "?")) argv[0] = (char*)"help";
  for (int i = 0; i < NCMDS; ++i)
    if (!strcasecmp(argv[0], CMDS[i].name)) { (this->*CMDS[i].fn)(argc, argv); return; }
  Serial.print(F("unknown command '")); Serial.print(argv[0]); Serial.println(F("' - try 'help'"));
}

// ------------------------------------------------------------------ system --
void Cli::cmdHelp(int argc, char** argv) {
  if (argc >= 2) {
    for (int i = 0; i < NCMDS; ++i) if (!strcasecmp(argv[1], CMDS[i].name)) {
      Serial.print(F("usage: ")); Serial.println(CMDS[i].usage); Serial.print(F("  ")); Serial.println(CMDS[i].help); return;
    }
    Serial.println(F("no such command")); return;
  }
  Serial.println(F("commands ('help <command>' for details):"));
  for (int i = 0; i < NCMDS; ++i) { Serial.print(F("  ")); Serial.print(CMDS[i].name); for (int k = strlen(CMDS[i].name); k < 9; ++k) Serial.print(' '); Serial.println(CMDS[i].help); }
  Serial.println(F("keys: up/down = history, ^C = stop monitor"));
}

void Cli::cmdReboot(int, char**) { Serial.println(F("rebooting...")); Serial.flush(); delay(100); rp2040.reboot(); }
void Cli::cmdBootsel(int, char**) { Serial.println(F("entering USB bootloader...")); Serial.flush(); delay(100); rp2040.rebootToBootloader(); }

void Cli::cmdInfo(int, char**) {
  Serial.print(F("cpu ")); Serial.print(rp2040.f_cpu() / 1000000UL); Serial.println(F(" MHz"));
#if defined(BOARD_ANIM_PICO2W)
  Serial.println(F("board  animation-station Pico 2 W"));
  Serial.printf("ST3215   UART1 GP%u TX / GP%u RX, EN GP%d, %lu baud\n", HW::SERVO_TX_PIN, HW::SERVO_RX_PIN, (int)HW::SERVO_DE_PIN, (unsigned long)HW::SERVO_BAUD);
  Serial.printf("RS485    UART0 GP%u TX / GP%u RX, DE GP%d\n", HW::DXL_TX_PIN, HW::DXL_RX_PIN, (int)HW::DXL_DE_PIN);
  Serial.printf("OLED     I2C0 GP%u/GP%u addr 0x%02X  %ux%u\n", HW::OLED_SDA_PIN, HW::OLED_SCL_PIN, HW::OLED_ADDR, HW::OLED_W, HW::OLED_H);
  Serial.printf("PCA9685  I2C1 GP%u/GP%u addr 0x%02X, /OE GP%u\n", HW::PCA_SDA_PIN, HW::PCA_SCL_PIN, HW::PCA_ADDR, HW::PCA_OE_PIN);
  Serial.printf("MIDI in  GP%u (TRS)\n", HW::MIDI_IN_PIN);
  Serial.printf("USB host D+ GP%u / D- GP%u\n", HW::USB_HOST_DP_PIN, HW::USB_HOST_DP_PIN + 1);
  Serial.printf("encoder  A GP%u B GP%u SW GP%u\n", HW::ENC_A_PIN, HW::ENC_B_PIN, HW::ENC_SW_PIN);
#endif
#if defined(ANIM_USB_HOST)
  Serial.println(F("USB host support: built in (ANIM_USB_HOST)"));
#else
  Serial.println(F("USB host support: NOT built in (env anim_pico2w)"));
#endif
}

void Cli::cmdStatus(int, char**) {
  uint32_t up = millis() / 1000;
  Serial.printf("uptime %lu:%02lu:%02lu   cpu %lu MHz   free heap %u B\n", (unsigned long)(up / 3600), (unsigned long)((up / 60) % 60), (unsigned long)(up % 60),
                (unsigned long)(rp2040.f_cpu() / 1000000UL), (unsigned)rp2040.getFreeHeap());
  Serial.printf("OLED %s   encoder %s   USB-MIDI to PC %s\n", appState.oledOk ? "ok" : "MISSING", appState.encoderOk ? "ok" : "?", midiEngine.isMounted() ? "mounted" : "not mounted");
  Serial.printf("USB host: %s, devices %d, MIDI port %s\n", usbHost.ready() ? "running" : "off", usbHost.connectedCount(), usbHost.midiMounted() ? "open" : "closed");
#if defined(BOARD_ANIM_PICO2W)
  AnimStation& a = animStation;
  Serial.printf("disk %s (%d takes)   PCA9685 %s   servo output %s\n", a._store.mounted() ? a._store.diskName() : "NONE", a._store.count(), a._pcaOk ? "ok" : "MISSING", a._servoIo ? "ON" : "off (open Animation or 'anim on')");
  Serial.printf("robot: %s   torque %s   teach %s   gain %d%%   ST errors %u\n", a._robot.name, a._torqueOff ? "OFF" : "on", a._teach ? "on" : "off", (a._gain + 5) / 10, a._stErr);
  Serial.printf("panel: MIDI '%s'", a._midiProf >= 0 ? a._prof[a._midiProf].name : "-");
  Serial.printf("   HID '%s'\n", a._hidProf >= 0 ? a._prof[a._hidProf].name : "-");
  const char* st = a._eng.state() == Engine::State::Rec ? "REC" : a._eng.state() == Engine::State::Play ? "PLAY" : "stop";
  Serial.printf("take '%s' %s  %lu / %lu ms  %u events%s  loop %s\n", a._eng.take().name, st, (unsigned long)a._eng.posMs(millis()),
                (unsigned long)a._eng.take().lenMs, a._eng.take().n, a._eng.dirty ? " (unsaved)" : "", a._eng.loop ? "on" : "off");
  Serial.println(F("ch  target  value  live  flags"));
  for (int c = 0; c < CH; ++c) {
    const ChanCfg& k = a._robot.ch[c];
    Serial.printf("%2d  %-3s %3u  %5u  %5u  %s%s%s%s\n", c + 1, k.tgt == Tgt::St ? "ST" : k.tgt == Tgt::Pca ? "PCA" : k.tgt == Tgt::Crsf ? "CRSF" : "off", k.id, a._eng.out[c], a._eng.live[c],
                  a._eng.arm[c] ? "arm " : "", a._eng.mute[c] ? "mute " : "", a._eng.solo[c] ? "solo " : "", a._pk[c] ? "(wait pickup)" : "");
  }
#endif
}

// ------------------------------------------------------------------ midi / usb --
void Cli::cmdMidi(int argc, char** argv) {
  NEED(2, "midi mon [on|off] | in <st> <d1> [d2] | out <st> <d1> [d2]");
#if defined(BOARD_ANIM_PICO2W)
  if (!strcasecmp(argv[1], "mon")) {
    bool on = argc >= 3 ? isOn(argv[2]) : !animStation.monitor();
    animStation.setMonitor(on);
    Serial.println(on ? F("monitor ON (^C or 'midi mon off' to stop)") : F("monitor off"));
    return;
  }
  if (!strcasecmp(argv[1], "in") || !strcasecmp(argv[1], "out")) {
    bool out = !strcasecmp(argv[1], "out");
    long st, d1, d2 = 0;
    if (argc < 4 || !parseHex(argv[2], st) || !parseHex(argv[3], d1) || (argc >= 5 && !parseHex(argv[4], d2))) { usage("midi in|out <status hex> <d1 hex> [d2 hex]   e.g. midi in B0 01 40"); return; }
    uint8_t m[3] = { (uint8_t)st, (uint8_t)d1, (uint8_t)d2 };
    if (out) {
      uint8_t n = ((st & 0xF0) == 0xC0 || (st & 0xF0) == 0xD0) ? 2 : 3;
      Serial.println(usbHost.sendMidi(m, n) ? F("sent to the USB-host MIDI device") : F("not sent (no device / queue full)"));
    } else {
      animStation.onMidi(m[0], m[1], m[2]);
      Serial.println(F("injected into the panel mapper"));
    }
    return;
  }
#endif
  usage("midi mon [on|off] | in <st> <d1> [d2] | out <st> <d1> [d2]");
}

void Cli::cmdUsb(int, char**) {
  Serial.printf("host stack: %s   MIDI port: %s   devices: %d\n", usbHost.ready() ? "running" : "NOT running", usbHost.midiMounted() ? "open" : "closed", usbHost.connectedCount());
  static const char* const STAGE[] = { "not started", "not started", "not started", "configuring PIO-USB (stuck here?)", "USBHost.begin() (stuck here?)", "running" };
  uint8_t sg = usbHost.stage; if (sg > 5) sg = 5;
  uint32_t b0 = usbHost.beat; delay(20); uint32_t b1 = usbHost.beat;
  Serial.printf("core 1: %s, loop %s\n", STAGE[sg], b1 != b0 ? "alive" : "NOT iterating");
  for (int i = 0; i < 4; ++i) if (usbHost.vid(i) || usbHost.pid(i)) Serial.printf("  slot %d  %04X:%04X  %s\n", i, usbHost.vid(i), usbHost.pid(i), usbHost.deviceName(i));
  Serial.printf("device side (to PC): USB-MIDI %s\n", midiEngine.isMounted() ? "mounted" : "not mounted");
}

void Cli::cmdWii(int argc, char** argv) {
  if (argc < 2) { wiimote.print(); return; }
  if (!WiimoteHost::BUILT) { wiimote.print(); return; }
  if (!strcasecmp(argv[1], "connect")) Serial.println(wiimote.connect() ? F("searching for 30 s: hold 1 + 2 on the Wiimote") : F("already busy or connected ('wii')"));
  else if (!strcasecmp(argv[1], "off")) { wiimote.stop(); Serial.println(F("off")); }
  else usage("wii [connect|off]");
}

// ------------------------------------------------------------------ panel --
#if defined(BOARD_ANIM_PICO2W)
int Cli::findProfile(AnimStation& a, const char* key) {
  long v;
  if (parseNum(key, v) && v >= 1 && v <= a._nProf) return (int)v - 1;
  for (int i = 0; i < a._nProf; ++i) if (!strcasecmp(a._prof[i].name, key)) return i;
  for (int i = 0; i < a._nProf; ++i) {                      // case-insensitive substring
    char hay[40], nd[40]; int k = 0;
    for (; a._prof[i].name[k] && k < 39; ++k) hay[k] = tolower(a._prof[i].name[k]); hay[k] = 0;
    for (k = 0; key[k] && k < 39; ++k) nd[k] = tolower(key[k]); nd[k] = 0;
    if (strstr(hay, nd)) return i;
  }
  return -1;
}
static char g_panelText[6144];
bool Cli::profileText(AnimStation& a, int i, size_t& len) {
  if (a._prof[i].builtin >= 0) { strncpy(g_panelText, BUILTIN_PROFILES[a._prof[i].builtin].text, sizeof g_panelText - 1); g_panelText[sizeof g_panelText - 1] = 0; len = strlen(g_panelText); return true; }
  char path[40]; snprintf(path, sizeof path, "/panels/%s", a._prof[i].file);
  return a._store.readText(path, g_panelText, sizeof g_panelText, len);
}
#endif

void Cli::cmdPanel(int argc, char** argv) {
#if defined(BOARD_ANIM_PICO2W)
  AnimStation& a = animStation;
  NEED(2, "panel list | use <n|name> | show | check <n|name> | init | reload");
  if (!strcasecmp(argv[1], "list")) {
    for (int i = 0; i < a._nProf; ++i) {
      Serial.printf("%c%c %2d  %-26s %-4s %s", i == a._midiProf ? '*' : ' ', i == a._hidProf ? 'H' : ' ', i + 1, a._prof[i].name, a._prof[i].hid ? "HID" : "MIDI", a._prof[i].builtin >= 0 ? "built-in" : a._prof[i].file);
      for (int k = 0; k < a._prof[i].nUsb; ++k) Serial.printf("  %04X:%04X", a._prof[i].vid[k], a._prof[i].pid[k]);
      Serial.println();
    }
    Serial.println(F("(* active MIDI panel, H active HID panel)"));
  }
  else if (!strcasecmp(argv[1], "use")) {
    NEED(3, "panel use <n|name>");
    int i = findProfile(a, argv[2]);
    if (i < 0) { Serial.println(F("no such profile")); return; }
    Serial.println(a.loadProfile(i) ? F("loaded") : F("load failed (no rules / unreadable)"));
  }
  else if (!strcasecmp(argv[1], "show")) {
    int i = (argc >= 3) ? findProfile(a, argv[2]) : (a._midiProf >= 0 ? a._midiProf : a._hidProf);
    size_t len;
    if (i < 0 || !profileText(a, i, len)) { Serial.println(F("no profile / unreadable")); return; }
    Serial.write((const uint8_t*)g_panelText, len); Serial.println();
  }
  else if (!strcasecmp(argv[1], "check")) {
    NEED(3, "panel check <n|name>");
    int i = findProfile(a, argv[2]); size_t len;
    if (i < 0 || !profileText(a, i, len)) { Serial.println(F("no profile / unreadable")); return; }
    static Panel tmp; tmp.parse(g_panelText, len);
    Serial.printf("'%s': %s, %d input rules, %d output rules, %d usb ids, %d rejected line(s)\n", tmp.name(), tmp.isHid() ? "HID" : "MIDI", tmp.inCount(), tmp.outCount(), tmp.usbCount(), tmp.errors());
    if (tmp.errLine()) Serial.printf("  first error: line %d: %s\n", tmp.errLine(), tmp.errText());
  }
  else if (!strcasecmp(argv[1], "init")) { if (a._midiProf >= 0) { a.startInit(); Serial.println(F("init messages + full LED refresh queued")); } else Serial.println(F("no MIDI panel active")); }
  else if (!strcasecmp(argv[1], "reload")) { a.buildProfileList(); Serial.printf("%d profiles\n", a._nProf); }
  else usage("panel list | use <n|name> | show | check <n|name> | init | reload");
#else
  Serial.println(F("not available in this build"));
#endif
}

// ------------------------------------------------------------------ robot --
void Cli::cmdRobot(int argc, char** argv) {
#if defined(BOARD_ANIM_PICO2W)
  AnimStation& a = animStation;
  if (argc == 1) {
    Serial.printf("robot '%s'  (auto-arm on REC: %s)\n", a._robot.name, a._robot.autoArm ? "yes" : "no");
    Serial.printf("joint range: %s   ('robot range auto|full')\n", a.rangeAuto() ? "read back from the servos where the config has no lo/hi" : "full 0..4095 unless the config says otherwise");
    Serial.println(F("ch  target  id   lo    hi   inv"));
    for (int c = 0; c < CH; ++c) { ChanCfg k = a.eff(c); Serial.printf("%2d  %-6s %3u %5u %5u  %s%s\n", c + 1, k.tgt == Tgt::St ? "st" : k.tgt == Tgt::Pca ? "pca" : k.tgt == Tgt::Crsf ? "crsf" : "off", k.id, k.lo, k.hi, k.inv ? "yes" : "", (k.lo != a._robot.ch[c].lo || k.hi != a._robot.ch[c].hi) ? "  (read back)" : ""); }
    return;
  }
  if (!strcasecmp(argv[1], "range")) {
    if (argc >= 3) { a.setRangeAuto(strcasecmp(argv[2], "full") != 0); a.invalidatePickup(); }
    Serial.printf("joint range: %s\n", a.rangeAuto() ? "auto (read back from the servos)" : "full");
    return;
  }
  if (!strcasecmp(argv[1], "preset")) {
    NEED(3, "robot preset <n|name>   (0 = RC8, 1 = SOARM, 2 = RC16, 3 = CRSF)");
    long v; int idx = parseNum(argv[2], v) ? (int)v : robotPresetByName(argv[2]);
    if (idx < 0 || idx >= ROBOT_PRESETS) { Serial.println(F("unknown preset")); return; }
    a._eng.stop(millis()); a.applyRobot(idx, true); Serial.printf("preset '%s' active and saved\n", robotPresetName(idx));
  }
  else if (!strcasecmp(argv[1], "set")) {
    NEED(4, "robot set <ch> <st|pca|crsf|off> [id [lo hi [inv]]]");
    long ch, id = 0, lo = 0, hi = VMAX;
    if (!parseNum(argv[2], ch) || ch < 1 || ch > CH) { Serial.printf("channel 1..%d\n", CH); return; }
    ChanCfg& k = a._robot.ch[ch - 1];
    if (!strcasecmp(argv[3], "st")) k.tgt = Tgt::St; else if (!strcasecmp(argv[3], "pca")) k.tgt = Tgt::Pca; else if (!strcasecmp(argv[3], "crsf")) { k.tgt = Tgt::Crsf; k.lo = 172; k.hi = 1811; } else if (!strcasecmp(argv[3], "off")) k.tgt = Tgt::Off; else { Serial.println(F("target: st|pca|crsf|off")); return; }
    if (argc >= 5 && parseNum(argv[4], id)) k.id = (uint8_t)id;
    if (argc >= 7 && parseNum(argv[5], lo) && parseNum(argv[6], hi)) { k.lo = (uint16_t)lo; k.hi = (uint16_t)hi; }
    if (argc >= 8) k.inv = isOn(argv[7]) || !strcasecmp(argv[7], "inv");
    a._torque[ch - 1] = -1; a._gainSent[ch - 1] = a._pSent[ch - 1] = -1; a._pk[ch - 1] = k.tgt == Tgt::St;
    Serial.println(F("set (not saved yet: 'robot save')"));
  }
  else if (!strcasecmp(argv[1], "save")) {
    static char buf[768]; int n = snprintf(buf, sizeof buf, "preset,%s\nstart", robotPresetFile(a._robotIdx));
    for (int c = 0; c < CH; ++c) n += snprintf(buf + n, sizeof buf - n, ",%u", a._robot.start[c]);
    n += snprintf(buf + n, sizeof buf - n, "\npmax");
    for (int c = 0; c < CH; ++c) n += snprintf(buf + n, sizeof buf - n, ",%u", a._robot.pmax[c]);
    n += snprintf(buf + n, sizeof buf - n, "\n");
    for (int c = 0; c < CH && n < (int)sizeof buf - 48; ++c) { const ChanCfg& k = a._robot.ch[c]; n += snprintf(buf + n, sizeof buf - n, "ch,%d,%s,%u,%u,%u,%d\n", c + 1, k.tgt == Tgt::St ? "st" : k.tgt == Tgt::Pca ? "pca" : k.tgt == Tgt::Crsf ? "crsf" : "off", k.id, k.lo, k.hi, k.inv ? 1 : 0); }
    if (a._store.writeText("/anim/robot.cfg", buf)) Serial.printf("saved /anim/robot.cfg (%s)\n", a._store.diskName()); else Serial.printf("write failed: %s\n", a._store.lastError());
  }
  else if (!strcasecmp(argv[1], "cfg")) {
    static char buf[768]; size_t n;
    if (a._store.readText("/anim/robot.cfg", buf, sizeof buf, n)) { Serial.write((const uint8_t*)buf, n); Serial.println(); } else Serial.println(F("(no /anim/robot.cfg)"));
  }
  else usage("robot | preset <n|name> | range [auto|full] | set <ch> <st|pca|off> [id [lo hi [inv]]] | save | cfg");
#else
  Serial.println(F("not available in this build"));
#endif
}

// ------------------------------------------------------------------ station --
void Cli::cmdAnim(int argc, char** argv) {
#if defined(BOARD_ANIM_PICO2W)
  NEED(2, "anim on|off");
  if (isOn(argv[1])) { animStation.enterUi(); Serial.println(F("servo output on (torque follows arm/teach rules)")); }
  else if (isOff(argv[1])) { animStation.leaveUi(); Serial.println(F("servo output off")); }
  else usage("anim on|off");
#else
  Serial.println(F("not available in this build"));
#endif
}

void Cli::cmdTransport(int argc, char** argv) {
#if defined(BOARD_ANIM_PICO2W)
  AnimStation& a = animStation; const char* c = argv[0]; uint32_t now = millis();
  if (!a._servoIo && (!strcasecmp(c, "play") || !strcasecmp(c, "rec")))
    Serial.println(F("note: ST3215 output is off - run 'anim on' (PCA outputs work anyway)"));
  if (!strcasecmp(c, "play")) a.transport(Act::Play);
  else if (!strcasecmp(c, "rec")) a.transport(Act::Rec);
  else if (!strcasecmp(c, "stop")) a.transport(Act::Stop);
  else if (!strcasecmp(c, "home")) a.transport(Act::Home);
  else if (!strcasecmp(c, "loop")) { if (argc >= 2) a._eng.loop = isOn(argv[1]); else a._eng.loop = !a._eng.loop; Serial.printf("loop %s\n", a._eng.loop ? "on" : "off"); return; }
  else if (!strcasecmp(c, "teach")) { bool want = argc >= 2 ? isOn(argv[1]) : !a._teach; if (want != a._teach) a.transport(Act::Teach); Serial.printf("teach %s\n", a._teach ? "on" : "off"); return; }
  else if (!strcasecmp(c, "torque")) { bool on = !a._torqueOff, want = argc >= 2 ? isOn(argv[1]) : !on; if (want != on) a.transport(Act::Torque); Serial.printf("torque %s\n", a._torqueOff ? "OFF" : "on"); return; }
  else if (!strcasecmp(c, "step")) { NEED(2, "step f|b [ms]"); long ms = 100; if (argc >= 3) parseNum(argv[2], ms); a._eng.step(argv[1][0] == 'b' ? -1 : +1, (uint32_t)ms, now); a.invalidatePickup(); }
  else if (!strcasecmp(c, "seek")) { NEED(2, "seek <ms>"); long ms; if (!parseNum(argv[1], ms) || ms < 0) { usage("seek <ms>"); return; } a._eng.seek((uint32_t)ms, now); a.invalidatePickup(); }
  const char* st = a._eng.state() == Engine::State::Rec ? "REC" : a._eng.state() == Engine::State::Play ? "PLAY" : "stop";
  Serial.printf("%s  %lu / %lu ms\n", st, (unsigned long)a._eng.posMs(millis()), (unsigned long)a._eng.take().lenMs);
  if (a._msg[0] && millis() < a._msgUntil) Serial.println(a._msg);
#else
  Serial.println(F("not available in this build"));
#endif
}

void Cli::cmdChannel(int argc, char** argv) {
#if defined(BOARD_ANIM_PICO2W)
  AnimStation& a = animStation;
  NEED(2, "arm|mute|solo <ch|all> [on|off]");
  bool* arr = !strcasecmp(argv[0], "arm") ? a._eng.arm : !strcasecmp(argv[0], "mute") ? a._eng.mute : a._eng.solo;
  if (!strcasecmp(argv[0], "arm") && a._eng.state() == Engine::State::Rec) { Serial.println(F("cannot change arming while recording")); return; }
  int lo = 0, hi = CH - 1; long ch;
  if (strcasecmp(argv[1], "all")) { if (!parseNum(argv[1], ch) || ch < 1 || ch > CH) { Serial.printf("channel 1..%d or all\n", CH); return; } lo = hi = (int)ch - 1; }
  for (int i = lo; i <= hi; ++i) {
    bool v = argc >= 3 ? isOn(argv[2]) : !arr[i];
    if (!strcasecmp(argv[0], "arm") && a._robot.ch[i].tgt == Tgt::Off) v = false;
    arr[i] = v;
  }
  a.invalidatePickup();
  Serial.printf("%s:", argv[0]); for (int i = 0; i < CH; ++i) Serial.printf(" %d=%c", i + 1, arr[i] ? 'Y' : '-'); Serial.println();
#else
  Serial.println(F("not available in this build"));
#endif
}

void Cli::cmdSet(int argc, char** argv) {
#if defined(BOARD_ANIM_PICO2W)
  NEED(3, "set <ch> <0..4095>");
  long ch, v;
  if (!parseNum(argv[1], ch) || ch < 1 || ch > CH || !parseNum(argv[2], v) || v < 0 || v > VMAX) { usage("set <ch 1..16> <0..4095>"); return; }
  animStation._eng.setLive((int)ch - 1, (uint16_t)v, millis());
  Serial.printf("ch%ld live = %ld\n", ch, v);
#else
  Serial.println(F("not available in this build"));
#endif
}

void Cli::cmdSmooth(int argc, char** argv) {
#if defined(BOARD_ANIM_PICO2W)
  AnimStation& a = animStation; long v = 0; bool bad = false;
  if (argc == 2) { if (!strcasecmp(argv[1], "on")) a.smooth(true); else if (!strcasecmp(argv[1], "off")) a.smooth(false); else bad = true; }
  else if (argc >= 3 && !strcasecmp(argv[1], "match")) {
    if (!strcasecmp(argv[2], "off")) a._smMatch = false; else if (parseNum(argv[2], v) && v >= 50 && v <= 400) { a._smMatch = true; a._smPct = (int)v; } else bad = true; }
  else if (argc >= 3 && !strcasecmp(argv[1], "acc")) { if (parseNum(argv[2], v) && v >= 0 && v <= 254) a._smAcc = (uint8_t)v; else bad = true; }
  else if (argc > 1) bad = true;
  if (bad) { usage("smooth [on|off] | match <50..400>|off | acc <0..254>"); return; }
  Serial.printf("smooth %s   match ", a._smooth ? "on" : "off");
  if (a._smMatch) Serial.printf("%d%%", a._smPct); else Serial.print(F("off"));
  Serial.printf("   acc %u\n", a._smAcc);
#else
  Serial.println(F("not available in this build"));
#endif
}

void Cli::cmdGain(int argc, char** argv) {
#if defined(BOARD_ANIM_PICO2W)
  if (argc >= 2) { long p; if (!parseNum(argv[1], p) || p < 0 || p > 100) { usage("gain [0..100]"); return; } animStation.gain((int)p * 10); }
  { AnimStation& a = animStation; Serial.printf("gain %d%%   P per joint (running/max):", (a._gain + 5) / 10);
    for (int c = 0; c < CH; ++c) if (a._robot.ch[c].tgt == Tgt::St) Serial.printf("  %d/%d", gainToP(a._robot, c, a._gain), a._robot.pmax[c]);
    Serial.printf("   torque limit %d%%\n", gainToLimit(a._gain) / 10); }
#else
  Serial.println(F("not available in this build"));
#endif
}

#if defined(BOARD_ANIM_PICO2W)
static const char MAP_DEMO[] =
  "{\"format\":\"anim-mapping\",\"version\":1,\"nodes\":["
  "{\"id\":\"k1\",\"type\":\"in.knob\",\"p\":{\"bind\":\"cc 1\",\"value\":0.5}},"
  "{\"id\":\"fo\",\"type\":\"fx.follow\",\"p\":{\"freq\":2.5,\"zeta\":0.5}},"
  "{\"id\":\"o1\",\"type\":\"out.ch\",\"p\":{\"ch\":1}},"
  "{\"id\":\"k2\",\"type\":\"in.knob\",\"p\":{\"bind\":\"cc 2\",\"value\":0.5}},"
  "{\"id\":\"o2\",\"type\":\"out.ch\",\"p\":{\"ch\":2}},"
  "{\"id\":\"c3\",\"type\":\"in.chan\",\"p\":{\"ch\":3}},"
  "{\"id\":\"br\",\"type\":\"in.breath\",\"p\":{\"rate\":14,\"depth\":0.6,\"irregular\":0.2}},"
  "{\"id\":\"bl\",\"type\":\"fx.sum\",\"p\":{\"ga\":1,\"gb\":0.14,\"offset\":-0.07}},"
  "{\"id\":\"o3\",\"type\":\"out.ch\",\"p\":{\"ch\":3}}],"
  "\"wires\":[[\"k1.out\",\"fo.in\"],[\"fo.out\",\"o1.in\"],[\"k2.out\",\"o2.in\"],[\"c3.out\",\"bl.a\"],[\"br.out\",\"bl.b\"],[\"bl.out\",\"o3.in\"]]}";
#endif

void Cli::cmdMap(int argc, char** argv) {
#if defined(BOARD_ANIM_PICO2W)
  AnimStation& a = animStation; char m[64];
  const char* sub = argc >= 2 ? argv[1] : "status";
  if (a.link().handle(argc, argv)) return;          // info put get watch param set on off load save ls -> one '@{json}' line each (MapStudio)
  if (!strcasecmp(sub, "list")) {
    static char names[16][24]; int n = a._store.listMaps(names, 16);
    if (!n) Serial.println(F("no mapping files in /maps (copy mapping.json files there, or use 'map demo')"));
    for (int i = 0; i < n; ++i) Serial.printf("  %s\n", names[i]);
    return;
  }
  if (!strcasecmp(sub, "load")) {
    if (argc < 3) { usage("map load <name>"); return; }
    bool ok = a.mapLoad(argv[2], m, sizeof m); Serial.printf("%s: %s\n", ok ? "loaded" : "NOT loaded", m); return;
  }
  if (!strcasecmp(sub, "demo")) { bool ok = a.mapLoadText(MAP_DEMO, strlen(MAP_DEMO), "demo", m, sizeof m); Serial.printf("%s: %s\n", ok ? "demo graph loaded" : "NOT loaded", m); return; }
  if (!strcasecmp(sub, "on"))  { if (!a._map.active()) Serial.println(F("no graph loaded")); else { a.mapEnable(true); Serial.println(F("mapping ON")); } return; }
  if (!strcasecmp(sub, "off")) { a.mapEnable(false); Serial.println(F("mapping OFF (panel profile drives the channels again)")); return; }
  if (!strcasecmp(sub, "set")) {
    if (argc < 4) { usage("map set <id> <0..1>"); return; }
    float v = (float)atof(argv[3]);
    Serial.println(a._map.setInput(argv[2], v) ? F("ok") : F("no such knob / channel block")); return;
  }
  // status / show
  Serial.printf("mapping %s  graph '%s'  %d blocks, %d wires\n", a.mapOn() ? "ON" : "off", a._mapName[0] ? a._mapName : "-", a._map.nodeCount(), a._map.wireCount());
  for (int c = 0; c < Anim::CH; ++c) if (a._map.used(c))
    Serial.printf("  ch%d  %-5s  %4d  (%.2f)%s\n", c + 1, a._map.isLate(c) ? "late" : "live", a._map.ticks(c), a._map.value01(c), a._robot.ch[c].tgt == Anim::Tgt::Off ? "   (channel has no target in the robot preset)" : "");
  if (!strcasecmp(sub, "show")) {
    for (int i = 0; i < a._map.nodeCount(); ++i) {
      float v[3]; int k = a._map.nodeOuts(i, v, 3);
      Serial.printf("  %-6s %-14s %-5s", a._map.nodeId(i), a._map.nodeType(i), a._map.nodeLate(i) ? "late" : "");
      for (int j = 0; j < k; ++j) Serial.printf(" %.3f", v[j]);
      Serial.println();
    }
  }
#else
  Serial.println(F("not available in this build"));
#endif
}

void Cli::cmdWifi(int argc, char** argv) {
#if defined(BOARD_ANIM_PICO2W)
  AnimWeb& w = animWeb(); char m[120];
  const char* sub = argc >= 2 ? argv[1] : "status";
  auto save = [&]() { bool ok = w.saveConfig(m, sizeof m); Serial.printf("%s%s%s\n", ok ? "" : "NOT saved: ", m, ok && w.running() ? "  (reconnect to apply: wifi off, wifi on)" : ""); };
  if (!strcasecmp(sub, "on")) { bool ok = w.begin(m, sizeof m); Serial.printf("%s%s\n", ok ? "wifi: " : "wifi FAILED: ", m); return; }
  if (!strcasecmp(sub, "off")) { w.end(); Serial.println(F("wifi: off")); return; }
  if (!strcasecmp(sub, "config")) {
    Serial.printf("ssid '%s'  password '%s'  mode %s  autostart %s   (/wifi.txt on %s)\n", w.cfgSsid(), w.cfgPass(),
                  w.cfgJoin() ? "join (falls back to access point AnimStation / animation)" : "access point", w.cfgAuto() ? "on" : "off", animStation._store.diskName());
    return;
  }
  if (!strcasecmp(sub, "ssid")) { NEED(3, "wifi ssid <name>   (quote names with spaces)"); if (!w.setSsid(argv[2])) { Serial.println(F("SSID: 1..32 characters")); return; } save(); return; }
  if (!strcasecmp(sub, "pass")) { NEED(3, "wifi pass <password>"); if (!w.setPass(argv[2])) { Serial.println(F("password: 8..63 characters")); return; } save(); return; }
  if (!strcasecmp(sub, "mode")) {
    NEED(3, "wifi mode ap|join");
    if (!strcasecmp(argv[2], "ap")) w.setJoin(false); else if (!strcasecmp(argv[2], "join")) w.setJoin(true); else { usage("wifi mode ap|join"); return; }
    save(); return;
  }
  if (!strcasecmp(sub, "auto")) { NEED(3, "wifi auto on|off"); if (isOn(argv[2])) w.setAuto(true); else if (isOff(argv[2])) w.setAuto(false); else { usage("wifi auto on|off"); return; } save(); return; }
  if (!strcasecmp(sub, "reload")) { w.reloadConfig(); Serial.printf("reloaded /wifi.txt from %s\n", animStation._store.diskName()); return; }
  if (!strcasecmp(sub, "scan")) {
    if (!w.startScan(m, sizeof m)) { Serial.printf("scan: %s\n", m); return; }
    Serial.print(F("scanning"));
    for (uint32_t t0 = millis(); w.scanState() == AnimWeb::SCAN_BUSY && millis() - t0 < 15000; ) { w.tick(); delay(100); Serial.print('.'); }
    Serial.println();
    if (w.scanState() != AnimWeb::SCAN_DONE) { Serial.println(F("scan failed")); return; }
    for (int i = 0; i < w.scanCount(); ++i) Serial.printf("  %4d dBm  %s%s\n", w.scanRssi(i), w.scanSsid(i), strcmp(w.scanSsid(i), w.cfgSsid()) ? "" : "   <- configured");
    Serial.printf("%d networks; pick one with: wifi ssid \"name\", wifi pass <password>, wifi mode join\n", w.scanCount());
    return;
  }
  w.status(m, sizeof m); Serial.printf("wifi: %s\n", m);
#else
  Serial.println(F("not available in this build"));
#endif
}

void Cli::cmdFb(int argc, char** argv) {
#if defined(BOARD_ANIM_PICO2W)
  AnimStation& a = animStation;
  if (argc >= 2) {
    if (!strcasecmp(argv[1], "on")) a.setFeedback(true);
    else if (!strcasecmp(argv[1], "off")) a.setFeedback(false);
    else { usage("fb [on|off]"); return; }
  }
  Serial.printf("MIDI feedback %s  (panel %s, MIDI %s, %d out rules; sends the commanded position, every %d ms when changed)\n",
                a.feedback() ? "ON" : "OFF", a._midiProf >= 0 ? a._pm.name() : "none",
                usbHost.midiMounted() ? "mounted" : "not mounted", a._midiProf >= 0 ? a._pm.outCount() : 0, (int)AnimStation::feedbackMs());
  Serial.printf("  periods %lu, queued %lu, refused %lu, last %02X %02X %02X; channel 1 value %u (ring %d)\n", (unsigned long)a._fbRuns, (unsigned long)a._fbSent,
                (unsigned long)a._fbRefused, a._fbLast[0], a._fbLast[1], a._fbLast[2], (unsigned)a._eng.out[0], 1 + (int)(((int32_t)a._eng.out[0] * 12 + 2047) / 4095));
  Serial.printf("  USB core 1: popped %lu, written %lu, rejected %lu, no-device %lu, waits %lu\n", (unsigned long)usbHost.txPopped, (unsigned long)usbHost.txWritten,
                (unsigned long)usbHost.txShort, (unsigned long)usbHost.txNoDev, (unsigned long)usbHost.txWait);
#else
  Serial.println(F("not available in this build"));
#endif
}

void Cli::cmdDisk(int argc, char** argv) {
#if defined(BOARD_ANIM_PICO2W)
  AnimStation& a = animStation; char msg[64];
  Store& s = a._store;
  if (argc >= 2 && !strcasecmp(argv[1], "use")) {
    NEED(3, "disk use sd|flash");
    if (a._eng.state() != Engine::State::Stop) { Serial.println(F("stop the take first")); return; }
    bool ok;
    if (!strcasecmp(argv[2], "sd")) ok = s.retrySd();
    else if (!strcasecmp(argv[2], "flash")) ok = s.use(Disk::Flash);
    else { usage("disk use sd|flash"); return; }
    if (!ok) { Serial.println(F("no SD card found")); return; }
    a.diskChanged();
    Serial.printf("using %s: %d takes, %d panel profiles\n", s.diskName(), s.count(), a._nProf);
    return;
  }
  if (argc >= 2 && !strcasecmp(argv[1], "format")) { bool ok = s.formatFlash(msg, sizeof msg); Serial.println(msg); if (ok && s.disk() == Disk::Flash) a.diskChanged(); return; }
  if (argc >= 2 && !strcasecmp(argv[1], "force")) {
    if (argc >= 3) Store::forceFlashWrites = isOn(argv[2]);
    Serial.printf("flash writes with a USB device attached: %s\n", Store::forceFlashWrites ? "ALLOWED (test: watch the USB device during a save)" : "refused (default)");
    return;
  }
  if (argc >= 2 && !strcasecmp(argv[1], "on")) { bool ok = a.diskMode(msg, sizeof msg); Serial.println(msg); if (ok) Serial.println(F("eject the drive on the PC when done, then 'reboot' (or click the knob)")); return; }
  if (argc >= 2 && !strcasecmp(argv[1], "off")) { Serial.println(F("rebooting ...")); Serial.flush(); delay(100); rp2040.reboot(); return; }
  size_t u, t; bool fi = s.flashInfo(u, t);
  Serial.printf("using %s   SD card %s   flash %s", s.diskName(), s.sdPresent() ? "present" : "none", fi ? "" : "not formatted (formats on the first save)");
  if (fi) Serial.printf("%u of %u kB used", (unsigned)(u / 1024), (unsigned)(t / 1024));
  Serial.println();
  char why[40];
  if (!s.canWrite(why, sizeof why)) Serial.printf("writes: refused now (%s)\n", why); else Serial.println(F("writes: ok"));
  Serial.printf("USB disk mode: %s   ('disk on' / 'disk off' = reboot)\n", a.inDiskMode() ? "ACTIVE (SD card belongs to the PC)" : "off");
#else
  Serial.println(F("not available in this build"));
#endif
}

void Cli::cmdCrsf(int argc, char** argv) {
#if defined(BOARD_ANIM_PICO2W)
  AnimStation& a = animStation; char msg[120];
  if (argc >= 2 && !strcasecmp(argv[1], "rate")) { long v; if (argc < 3 || !parseNum(argv[2], v)) { usage("crsf rate <20..250 Hz>"); return; } a.crsfSetRate((int)v); }
  else if (argc >= 2) {
    if (!strcasecmp(argv[1], "on") || !strcasecmp(argv[1], "off")) { bool ok = a.crsfSet(!strcasecmp(argv[1], "on"), msg, sizeof msg); Serial.println(msg); if (!ok) return; }
    else { usage("crsf [on|off|rate <hz>]"); return; }
  }
  Serial.printf("CRSF output %s, %u Hz, %lu frames sent   (robot '%s')\n", a._crsfOn ? "ON" : "off", (unsigned)a._crsfHz, (unsigned long)a._crsfFrames, a._robot.name);
  if (a._crsfOn) {
    const CrsfLink& l = a._crsfRx.link;
    if (l.seen) Serial.printf("link: LQ %u %%  RSSI %d/%d dBm  SNR %d  rf mode %u  power idx %u   (telemetry frames ok %lu, bad CRC %lu)\n", l.lq, l.rssi1, l.rssi2, l.snr, l.rfMode, l.txPower, (unsigned long)l.okFrames, (unsigned long)l.badCrc);
    else Serial.println(F("link: no telemetry yet (module not bound / telemetry off / JP2 not on 3.3 V?)"));
    Serial.print(F("sent (0..255 as the robot sees it):"));
    for (int i = 0; i < CRSF_NCH; ++i) Serial.printf(" %d", ((int)a._crsfCh[i] - 172) * 255 / (1811 - 172));
    Serial.println();
  }
#else
  Serial.println(F("not available in this build"));
#endif
}

static void latLine(const char* name, const uint32_t n, const uint32_t mn, const uint32_t mx, const uint64_t sum) {
  if (!n) { Serial.printf("  %-26s -\n", name); return; }
  Serial.printf("  %-26s n=%-6lu min %6.2f  avg %6.2f  max %6.2f ms\n", name, (unsigned long)n, mn / 1000.0f, (float)(sum / (double)n) / 1000.0f, mx / 1000.0f);
}

void Cli::cmdLat(int argc, char** argv) {
#if defined(BOARD_ANIM_PICO2W)
  AnimStation& a = animStation;
  NEED(2, "lat on|off|reset|show");
  if (!strcasecmp(argv[1], "on"))  { a.latReset(); a._latOn = true;  Serial.println(F("timing probe ON (needs the Animation screen open; move a control, then 'lat show')")); return; }
  if (!strcasecmp(argv[1], "off")) { a._latOn = false; Serial.println(F("timing probe off")); return; }
  if (!strcasecmp(argv[1], "reset")) { a.latReset(); Serial.println(F("cleared")); return; }
  if (strcasecmp(argv[1], "show")) { usage("lat on|off|reset|show"); return; }
  Serial.printf("timing probe %s   (FRAME_MS %d, FEEDBACK_MS %d)\n", a._latOn ? "ON" : "off", (int)AnimStation::frameMs(), (int)AnimStation::feedbackMs());
  Serial.println(F("panel event -> servo target written:"));
  latLine("USB rx -> core-0 pickup", a._latUsb.n, a._latUsb.mn, a._latUsb.mx, a._latUsb.sum);
  latLine("pickup -> frame start", a._latWait.n, a._latWait.mn, a._latWait.mx, a._latWait.sum);
  latLine("servo writes (all ch)", a._latWrite.n, a._latWrite.mn, a._latWrite.mx, a._latWrite.sum);
  latLine("TOTAL event -> written", a._latTotal.n, a._latTotal.mn, a._latTotal.mx, a._latTotal.sum);
  Serial.println(F("loop health:"));
  latLine("station tick() interval", a._latLoop.n, a._latLoop.mn, a._latLoop.mx, a._latLoop.sum);
  latLine("frame period", a._latPeriod.n, a._latPeriod.mn, a._latPeriod.mx, a._latPeriod.sum);
  static const char* partName[AnimStation::LP_N] = { "  station + servos", "  encoder / buttons", "  servo tools", "  USB input", "  draw screen", "  send to OLED", "  MIDI out", "  command line" };
  for (int i = 0; i < AnimStation::LP_N; ++i) latLine(partName[i], a._latPart[i].n, a._latPart[i].mn, a._latPart[i].mx, a._latPart[i].sum);
  static const char* binName[6] = { "<5", "<10", "<20", "<30", "<50", ">=50" };
  Serial.print(F("total latency distribution (ms):"));
  for (int i = 0; i < 6; ++i) Serial.printf("  %s:%lu", binName[i], (unsigned long)a._latBin[i]);
  Serial.println();
  Serial.println(F("note: this ends when the servo has the new target; servo motion (speed / acceleration) comes on top."));
#else
  Serial.println(F("not available in this build"));
#endif
}

void Cli::cmdTake(int argc, char** argv) {
#if defined(BOARD_ANIM_PICO2W)
  AnimStation& a = animStation;
  NEED(2, "take list | load <n|name> | save | new | rm <n|name> | info");
  auto find = [&](const char* key) -> int {
    long v; if (parseNum(key, v) && v >= 1 && v <= a._store.count()) return (int)v - 1;
    for (int i = 0; i < a._store.count(); ++i) { const char* f = a._store.entry(i).file; size_t l = strlen(key); if (!strncasecmp(f, key, l) && (f[l] == 0 || f[l] == '.')) return i; }
    return -1;
  };
  if (!strcasecmp(argv[1], "list")) {
    a._store.scan();
    if (!a._store.mounted()) { Serial.println(F("no SD card")); return; }
    for (int i = 0; i < a._store.count(); ++i) Serial.printf("%2d  %s\n", i + 1, a._store.entry(i).file);
    Serial.printf("%d takes\n", a._store.count());
  }
  else if (!strcasecmp(argv[1], "load")) { NEED(3, "take load <n|name>"); a._store.scan(); int i = find(argv[2]); if (i < 0) { Serial.println(F("no such take")); return; } a.openFile(i); Serial.printf("loaded '%s'  %lu ms, %u events\n", a._eng.take().name, (unsigned long)a._eng.take().lenMs, a._eng.take().n); }
  else if (!strcasecmp(argv[1], "save")) { a.autoSave(); Serial.println(a._msg); }
  else if (!strcasecmp(argv[1], "new")) { a.newTake(); Serial.printf("new take '%s'\n", a._eng.take().name); }
  else if (!strcasecmp(argv[1], "rm")) { NEED(3, "take rm <n|name>"); a._store.scan(); int i = find(argv[2]); if (i < 0) { Serial.println(F("no such take")); return; } char nm[32]; strncpy(nm, a._store.entry(i).file, 31); nm[31] = 0; Serial.println(a._store.remove(a._store.entry(i)) ? F("deleted") : F("delete failed")); a._store.scan(); }
  else if (!strcasecmp(argv[1], "info")) { Serial.printf("'%s'  %s  %lu ms  %u events%s\n", a._eng.take().name, a._eng.take().fmt == Fmt::Mid ? "mid" : "csv", (unsigned long)a._eng.take().lenMs, a._eng.take().n, a._eng.dirty ? "  UNSAVED" : ""); }
  else usage("take list | load <n|name> | save | new | rm <n|name> | info");
#else
  Serial.println(F("not available in this build"));
#endif
}

// ------------------------------------------------------------------ ST3215 --
void Cli::cmdSt(int argc, char** argv) {
  NEED(2, "st ping <id> | scan [lo hi] | autobaud [lo hi] | raw [id] | tx [id] | rx | scope [id] | speed | read <id> | torque <id> on|off | pos <id> <0..4095> [spd [acc]] | baud [n] | reg <id> <addr> | tune <id> [p|d|i|min|dead <n>]... | factory | save");
  long id = 0, v;
  if (!strcasecmp(argv[1], "ping")) {
    NEED(3, "st ping <id>"); if (!parseNum(argv[2], id)) { usage("st ping <id>"); return; }
    uint32_t t = micros(); bool ok = st3215Bus.ping((uint8_t)id); t = micros() - t;
    Serial.printf("ping %ld: %s (%lu us)  baud %lu\n", id, ok ? "OK" : "no answer", (unsigned long)t, (unsigned long)st3215Bus.currentBaud());
  }
  else if (!strcasecmp(argv[1], "scan")) {
    long lo = 1, hi = 30; if (argc >= 4) { parseNum(argv[2], lo); parseNum(argv[3], hi); }
    if (lo < 0) lo = 0; if (hi > 253) hi = 253;
    int found = 0; Serial.printf("scanning %ld..%ld @ %lu baud\n", lo, hi, (unsigned long)st3215Bus.currentBaud());
    for (long i = lo; i <= hi; ++i) { if (st3215Bus.ping((uint8_t)i)) { Serial.printf("  found id %ld\n", i); ++found; } if (keyPressed()) { Serial.println(F("(aborted)")); break; } }
#if defined(BOARD_ANIM_PICO2W)
    if (!found && !st3215Bus.getScsMode()) {              // servos still at their power-up speed?
      st3215Bus.linkAt(HW::SERVO_BAUD, HW::SERVO_RUN_BAUD_IDX); Serial.printf("nothing; again @ %lu baud\n", (unsigned long)st3215Bus.currentBaud());
      for (long i = lo; i <= hi && !keyPressed(); ++i) if (st3215Bus.ping((uint8_t)i)) { Serial.printf("  found id %ld\n", i); ++found; }
    }
#endif
    Serial.printf("%d servo(s)\n", found);
  }
  else if (!strcasecmp(argv[1], "raw")) { long r = 1; if (argc >= 3) parseNum(argv[2], r); diag_stRaw((uint8_t)r); }
  else if (!strcasecmp(argv[1], "scope")) { long r = 1; if (argc >= 3) { parseNum(argv[2], r); diag_stScope((uint8_t)r); } else { for (int i = 1; i <= 6; ++i) { diag_stCapture((uint8_t)i, false); delay(5); } diag_stCapture(1, true); } }
  else if (!strcasecmp(argv[1], "speed")) diag_stSpeed();
  else if (!strcasecmp(argv[1], "rx"))  diag_stRx();
  else if (!strcasecmp(argv[1], "tx"))  { long r = 1; if (argc >= 3) parseNum(argv[2], r); diag_stTx((uint8_t)r); }
  else if (!strcasecmp(argv[1], "autobaud")) { long lo = 1, hi = 10; if (argc >= 4) { parseNum(argv[2], lo); parseNum(argv[3], hi); } diag_stAutobaud((int)lo, (int)hi); }
  else if (!strcasecmp(argv[1], "read")) {
    NEED(3, "st read <id>"); if (!parseNum(argv[2], id)) { usage("st read <id>"); return; }
    int pos = st3215Bus.readPosition((uint8_t)id);
    if (pos < 0) { Serial.println(F("no answer")); return; }
    int mv = -1, tc = -1, ld = -1, ma = -1, sb = -1;
    st3215Bus.readVoltage((uint8_t)id, mv); st3215Bus.readTemperature((uint8_t)id, tc); st3215Bus.readLoad((uint8_t)id, ld); st3215Bus.readCurrent((uint8_t)id, ma); st3215Bus.readStatus((uint8_t)id, sb);
    Serial.printf("id %ld: pos %d  %d mV  %d C  load %d%%  %d mA  status 0x%02X\n", id, pos, mv, tc, ld, ma, sb < 0 ? 0 : sb);
  }
  else if (!strcasecmp(argv[1], "torque")) {
    NEED(4, "st torque <id> on|off"); if (!parseNum(argv[2], id)) { usage("st torque <id> on|off"); return; }
    Serial.println(st3215Bus.torqueEnable((uint8_t)id, isOn(argv[3])) ? F("ok") : F("no answer"));
  }
  else if (!strcasecmp(argv[1], "pos")) {
    NEED(4, "st pos <id> <0..4095> [speed [acc]]"); long p, spd = 1500, acc = 30;
    if (!parseNum(argv[2], id) || !parseNum(argv[3], p)) { usage("st pos <id> <0..4095> [speed [acc]]"); return; }
    if (argc >= 5) parseNum(argv[4], spd); if (argc >= 6) parseNum(argv[5], acc);
    Serial.println(st3215Bus.setPosition((uint8_t)id, (int)p, (uint16_t)spd, (uint8_t)acc) ? F("sent") : F("no answer"));
  }
  else if (!strcasecmp(argv[1], "baud")) {
    if (argc >= 3) { if (!parseNum(argv[2], v) || v < 9600) { usage("st baud <rate>"); return; } st3215Bus.setBaud((uint32_t)v); }
    Serial.printf("bus baud %lu\n", (unsigned long)st3215Bus.currentBaud());
  }
  else if (!strcasecmp(argv[1], "reg")) {
    NEED(4, "st reg <id> <addr>"); long r; if (!parseNum(argv[2], id) || !parseNum(argv[3], r)) { usage("st reg <id> <addr>"); return; }
    Serial.printf("reg %ld = %d\n", r, st3215Bus.rawReadByte((uint8_t)id, (uint8_t)r));
  }
  else if (!strcasecmp(argv[1], "tune")) {                 // position loop of the servo itself, adjustable while the arm runs
    static const char* U = "st tune <id> [p <4..50>] [d <0..64>] [i <0..10>] [min <0..60>] [dead <0..8>] | factory | save";
    struct P { const char* name; uint8_t reg, lo, hi, def; };
    static const P T[] = { {"p", 21, 4, 50, 32}, {"d", 22, 0, 64, 32}, {"i", 23, 0, 10, 0}, {"min", 24, 0, 60, 16}, {"dead", 26, 0, 8, 1} };
    constexpr int NT = 5;
    if (argc < 3 || !parseNum(argv[2], id) || id < 1 || id > 253 || st3215Bus.getScsMode()) { usage(U); return; }
    const uint8_t sid = (uint8_t)id; int want[NT]; for (int& w : want) w = -1;
    const bool save = argc == 4 && !strcasecmp(argv[3], "save"), factory = argc == 4 && !strcasecmp(argv[3], "factory");
    if (factory) for (int k = 0; k < NT; ++k) want[k] = T[k].def;
    else if (save) for (int k = 0; k < NT; ++k) {           // keep what is running now; refuse a value that could not be read
      want[k] = st3215Bus.rawReadByte(sid, T[k].reg);
      if (want[k] < T[k].lo || want[k] > T[k].hi) { Serial.printf("%s reads %d: not saved\n", T[k].name, want[k]); return; }
    }
    else for (int i = 3; i < argc; i += 2) {
      int k = 0; while (k < NT && strcasecmp(argv[i], T[k].name)) ++k;
      if (k == NT || i + 1 >= argc || !parseNum(argv[i + 1], v) || v < T[k].lo || v > T[k].hi) { usage(U); return; }
      want[k] = (int)v;
    }
#if defined(BOARD_ANIM_PICO2W)
    int own = -1; for (int c = 0; c < CH; ++c) if (animStation._robot.ch[c].tgt == Tgt::St && animStation._robot.ch[c].id == sid) own = c;
    if (own >= 0 && save) want[0] = animStation._robot.pmax[own];          // not the value the gain slider has made of it
    if (own >= 0 && want[0] >= 0) { animStation._robot.pmax[own] = (uint8_t)want[0]; animStation._pSent[own] = -1; }
#endif
    bool any = false, ok = true; for (int w : want) any |= w >= 0;
    if (any) {
      const uint8_t lock = save ? 0 : 1;                    // locked: the servo uses the value but forgets it when the power goes off
      st3215Bus.rawWriteByte(sid, 55, lock);
      if (st3215Bus.rawReadByte(sid, 55) != lock) { st3215Bus.rawWriteByte(sid, 55, 1); Serial.println(F("no answer: nothing changed")); return; }
      for (int k = 0; k < NT; ++k) if (want[k] >= 0) {
        st3215Bus.rawWriteByte(sid, T[k].reg, (uint8_t)want[k]); if (save) delay(10);
        if (T[k].reg == 26) { st3215Bus.rawWriteByte(sid, 27, (uint8_t)want[k]); if (save) delay(10); }      // same dead zone in both directions
        ok &= st3215Bus.rawReadByte(sid, T[k].reg) == want[k];
      }
      if (save) { st3215Bus.rawWriteByte(sid, 55, 1); ok &= st3215Bus.rawReadByte(sid, 55) == 1; }
    }
    Serial.printf("servo %ld:", id); for (const P& t : T) Serial.printf("  %s %d", t.name, st3215Bus.rawReadByte(sid, t.reg));
    Serial.println(!any ? "" : !ok ? "   NOT all accepted" : save ? "   saved in the servo" : "   until power off ('save' keeps it)");
#if defined(BOARD_ANIM_PICO2W)
    if (own >= 0) Serial.printf("the gain control sets p on this joint: %d%% of max %d%s\n", (animStation._gain + 5) / 10, animStation._robot.pmax[own], want[0] >= 0 ? "   ('robot save' keeps the max)" : "");
#endif
  }
  else usage("st ping|scan|autobaud|raw|tx|read|torque|pos|baud|reg|tune ...");
}

// ------------------------------------------------------------------ SD --
static void sdList(fs::FS& fs, const char* path) {
  File d = fs.open(path, "r");
  if (!d || !d.isDirectory()) { Serial.println(F("not a directory / no card")); return; }
  for (File f = d.openNextFile(); f; f = d.openNextFile()) {
    if (f.isDirectory()) Serial.printf("  %-32s <dir>\n", f.name()); else Serial.printf("  %-32s %lu\n", f.name(), (unsigned long)f.size());
    f.close();
  }
  d.close();
}

void Cli::cmdEnc(int argc, char** argv) {
  if (!_enc) return;
  if (argc >= 3 && !strcasecmp(argv[1], "edges")) {
    long n; if (!parseNum(argv[2], n) || n < 1 || n > 8) { usage("enc edges <1..8>"); return; }
    _enc->setEdgesPerStep((uint8_t)n);
  }
  Serial.printf("edges per step: %u   (a click is usually 4, or 2 on half-resolution encoders; fix permanently in config.h ENC_EDGES_PER_STEP)\n", _enc->edgesPerStep());
  Serial.println(F("check with 'diag enc': one click should add exactly 1 to steps"));
}

void Cli::cmdSd(int argc, char** argv) {
  NEED(2, "sd info | ls [path] | cat <path>");
#if defined(BOARD_ANIM_PICO2W)
  if (!animStation.sdOk()) { Serial.println(F("no disk (no SD card, flash not formatted)")); return; }
  fs::FS& fs = *animStation._store.fs();
#else
  fs::FS& fs = SDFS;
#endif
  if (!strcasecmp(argv[1], "info")) {
#if defined(BOARD_ANIM_PICO2W)
    Serial.printf("%s, %d takes in /anim\n", animStation._store.diskName(), animStation._store.count());
#endif
  }
  else if (!strcasecmp(argv[1], "ls")) sdList(fs, argc >= 3 ? argv[2] : "/");
  else if (!strcasecmp(argv[1], "cat")) {
    NEED(3, "sd cat <path>");
    File f = fs.open(argv[2], "r");
    if (!f || f.isDirectory()) { Serial.println(F("cannot open")); return; }
    uint32_t n = 0; while (f.available() && n < 8192) { Serial.write((uint8_t)f.read()); ++n; }
    if (f.available()) Serial.println(F("\n... (truncated at 8 kB)")); else Serial.println();
    f.close();
  }
  else usage("sd info | ls [path] | cat <path>");
}

// ------------------------------------------------------------------ raw diagnostics --
void Cli::cmdDiag(int argc, char** argv) {
  NEED(2, "diag i2c|enc|de|dxl2 ping|dxl2 bcast|dxl2 bauds|dxl2 wiz|dxl1 ping|dxl1 raw|sc09");
  const char* a = argv[1]; const char* b = argc >= 3 ? argv[2] : "";
  if (!strcasecmp(a, "i2c")) diag_i2cScan();
  else if (!strcasecmp(a, "enc")) diag_encoder(_enc);
  else if (!strcasecmp(a, "de")) diag_deLoopback();
  else if (!strcasecmp(a, "sc09")) diag_sc09MaxLimit();
  else if (!strcasecmp(a, "dxl2") && !strcasecmp(b, "ping")) diag_dxl2Ping();
  else if (!strcasecmp(a, "dxl2") && !strcasecmp(b, "bcast")) diag_dxl2Broadcast();
  else if (!strcasecmp(a, "dxl2") && !strcasecmp(b, "bauds")) diag_dxl2AllBauds();
  else if (!strcasecmp(a, "dxl2") && !strcasecmp(b, "wiz")) diag_dxl2Wizard();
  else if (!strcasecmp(a, "dxl1") && !strcasecmp(b, "ping")) diag_dxl1Ping();
  else if (!strcasecmp(a, "dxl1") && !strcasecmp(b, "raw")) diag_dxl1Raw();
  else usage("diag i2c|enc|de|dxl2 ping|dxl2 bcast|dxl2 bauds|dxl2 wiz|dxl1 ping|dxl1 raw|sc09");
}
