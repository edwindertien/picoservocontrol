#pragma once
#include <Arduino.h>
#include <Adafruit_GFX.h>
#include "../config.h"          // must come before display includes for DISPLAY_xxx
#include "../model/servo_model.h"

// Compile-time display backend selection driven by config.h
#if defined(DISPLAY_SSD1306)
  #include <Adafruit_SSD1306.h>
  // SSD1306: constructor is (width, height, wire*, reset_pin)
  #define _OLED_CLASS       Adafruit_SSD1306
  #define _OLED_COLOR_ON    SSD1306_WHITE
  #define _OLED_COLOR_OFF   SSD1306_BLACK
  #define _OLED_CTOR(w,h,wire)  Adafruit_SSD1306((w), (h), (wire), -1)
#else
  // Default: SH1107 (M5Stack 1.3" OLED, Pico Grove config)
  #include <Adafruit_SH110X.h>
  #define _OLED_CLASS       Adafruit_SH1107
  #define _OLED_COLOR_ON    SH110X_WHITE
  #define _OLED_COLOR_OFF   SH110X_BLACK
  #define _OLED_CTOR(w,h,wire)  Adafruit_SH1107((w), (h), (wire))
#endif

struct PersistDiag;

#if defined(BOARD_ANIM_PICO2W) && defined(DISPLAY_SSD1306)
// ---------------------------------------------------------------------------
// The servo-tester screens are laid out for a 128x64 display; this board has a 128x32 OLED.  PanDisplay lets
// those screens draw into a 128x64 off-screen canvas and shows a 32-pixel window of it:
//   * menus (a selection marker was drawn):  the window follows the marker, so every row is reachable
//   * other screens: the window flips between the top and bottom half every 1.5 s
// ---------------------------------------------------------------------------
class PanDisplay : public GFXcanvas1 {
public:
  explicit PanDisplay(Adafruit_SSD1306* real) : GFXcanvas1(128, 64), _r(real) {}
  bool begin(uint8_t vcc, uint8_t addr) { return _r->begin(vcc, addr); }
  void setRotation(uint8_t r) { _r->setRotation(r); }          // rotate the real panel, never the canvas
  void clearDisplay() { fillScreen(0); _marker = false; }
  void markFocus(int y) { _marker = true; _pan = y - 10; if (_pan < 0) _pan = 0; if (_pan > 32) _pan = 32; }
  void display() {
    int pan = _marker ? _pan : (((millis() / 1500UL) & 1) ? 32 : 0);
    _r->drawBitmap(0, 0, getBuffer() + pan * 16, 128, 32, SSD1306_WHITE, SSD1306_BLACK);
    _r->display();
  }
private:
  Adafruit_SSD1306* _r;
  bool _marker = false;
  int  _pan = 0;
};
#define OLED_PAN 1
#endif

class OledUi {
public:
  OledUi(uint16_t w, uint16_t h, TwoWire* wire, uint8_t addr);

  bool begin();
  bool holdDisplay = false;   // true: the compact screens only draw; the animation station sends the picture itself, in pieces

  // Compact list screen for the 128x32 panel: 4 rows of text, a 9-px tab on the left carrying the screen name
  // (stacked letters), a scroll bar on the right.  The selected row is inverted; 'activeIdx' gets a > marker.
  // Real implementation on the animation board; on other boards it falls back to drawMenu-style layout.
  using ListRowFn = void (*)(const void* ctx, int idx, char* out, size_t n);
  void compactList(const char* tab, int total, int selected, bool editing,
                   ListRowFn row, const void* ctx, int activeIdx = -1);
  // Compact status screen (same tab): up to 4 text lines, optional progress bars (0..1000 permille, <0 = none).
  void compactStatus(const char* tab, const char* l0, int bar0, const char* l1, int bar1, const char* l2);
#if defined(OLED_PAN)
  _OLED_CLASS& gfx() { return _real; }      // animation-station screens draw directly on the 128x32 panel
#else
  _OLED_CLASS& gfx() { return _display; }   // raw access for the animation-station screens
#endif
  void clear();
  void splash(const String& l1, const String& l2 = "", const String& l3 = "");

  void drawMenu(const char* title,
                const char* const* items,
                int itemCount,
                int selected,
                bool editing = false,
                const char* footer = nullptr);

  void drawSelectServo(const uint8_t* ids,
                       int servoCount,
                       int selectedIndex);

  void drawLiveControl(uint8_t servoId,
                       int targetPos,
                       int actualPos,
                       bool torqueEnabled,
                       int minLimit,
                       int maxLimit,
                       int posMin,
                       int posMax,
                       float angleSpan,
                       int speed,
                       int acc,
                       int selected,
                       bool editing);

  void drawServoInfo(uint8_t servoId,
                     int actualPos,
                     int voltageRaw,
                     int tempC,
                     bool online,
                     int statusByte,
                     int loadPct,
                     int currentMa,
                     int page);        // 0=main info, 1=faults

  void drawConfigMenu(uint8_t servoId,
                      uint8_t stagedId,
                      int minLimit,
                      int maxLimit,
                      int torqueLimit,
                      int centerOffset,
                      int mode,
                      int baudIndex,
                      bool dirty,
                      int selected,
                      bool editing,
                      const uint32_t* baudTable,
                      int baudCount,
                      bool scsMode,
                      bool showTypeRow);

  void drawConfirmSave(uint8_t servoId,
                       uint8_t stagedId,
                       int minLimit,
                       int maxLimit,
                       int torqueLimit,
                       int centerOffset,
                       int mode,
                       int baudIndex,
                       bool dirty,
                       int selected,
                       const uint32_t* baudTable,
                       int baudCount);

  void drawSaveResult(bool ok, const char* message);

  void drawScanProgress(uint32_t baud,
                        int lastPingId,
                        int foundCount,
                        int totalIds);

  void drawScanBaudSelect(int selected, const uint32_t* baudTable, int baudCount);

  void drawScanAllProgress(uint32_t currentBaud,
                           int baudStep,
                           int baudTotal,
                           int lastPingId,
                           int foundCount,
                           int totalIds);

  void drawModeWarn(int selected);

  // Flash / LittleFS diagnostics
  void drawPersistDiag(const struct PersistDiag& diag);

  // Protocol selection screen
  void drawSelectProtocol(int activeProtocol, int cursor);

  // MIDI Setup: list of servo bindings, editable CC and channel per row
  // editStep: 0=none, 1=CC, 2=channel, 3=invert, 4=smooth
  void drawMidiSetup(const MidiServoBinding* bindings,
                     uint8_t count,
                     int selected,
                     int editStep,
                     uint8_t jumpFilter,
                     bool usbMounted);

  // MIDI Run: live activity view with per-servo TX/RX indicators + panic row
  // When showMonitor=true, shows the MIDI monitor log instead of servo rows
  void drawMidiRun(const MidiServoBinding* bindings,
                   uint8_t count,
                   int selected,
                   bool usbMounted,
                   bool showMonitor,
                   MidiRunMode runMode,
                   const MidiLogEntry* log,
                   uint8_t logHead);

private:
#if defined(OLED_PAN)
  _OLED_CLASS _real;
  PanDisplay  _display;
#else
  _OLED_CLASS _display;
#endif
  uint8_t _addr;
  int _rotation = HW::OLED_ROTATION;

  void header(const char* title);
  void headerWithRight(const char* title, const char* rightText);
  void footer(const char* text);
  void drawSelectionMarker(int rowY, bool editing);

  float posToDeg(int pos);
  void printDegreeSymbol();
  void printAngleFromPos(int pos);
  void printVoltageFromRaw(int raw);

  void drawPositionBar(int targetPos,
                       int actualPos,
                       int minLimit,
                       int maxLimit,
                       int posMin,
                       int posMax,
                       int x,
                       int y,
                       int w,
                       int h);
};