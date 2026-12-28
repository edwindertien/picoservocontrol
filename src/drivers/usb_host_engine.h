#pragma once
#include <Arduino.h>
#include "../model/servo_model.h"

// ---------------------------------------------------------------------------
// UsbHostEngine — USB host on the USB-A port (PIO-USB, runs on core 1).
//
//   • USB-MIDI controllers (nanoKONTROL, X-Touch Mini, MIDImix …)  — input AND output (LEDs, rings)
//   • HID devices (gamepads, RC-transmitter joysticks, SpaceMouse) — parsed with the report
//     parsers of the "universal midi mapper" project (src/anim/hid)
//
// Core 1 pushes events into a lock-free ring, core 0 drains it in drainEvents().
// Core 0 queues MIDI output (sendMidi) in a second ring that core 1 sends.
//
// Needs Adafruit TinyUSB >= 3.7 (USB-MIDI host class) + Pico-PIO-USB, CPU clock 120 or 240 MHz,
// build flag ANIM_USB_HOST.  Without it everything here compiles to an empty shell.
// Hardware: D+ = HW::USB_HOST_DP_PIN, D- = D+ + 1, 5 V on VBUS, 22 ohm series resistors recommended.
// ---------------------------------------------------------------------------

struct KnownUsbDevice { uint16_t vid, pid; const char* name; };

enum class HostEvtType : uint8_t {
  Connected, Disconnected,
  MidiCC, MidiNoteOn, MidiNoteOff,
  MidiOther,             // pitch bend, program change, aftertouch … (status/index/value hold the raw bytes)
  HidAxis,               // value -32767..32767
  HidButton,             // value 0/1
};

struct HostInputEvent {
  HostEvtType type = HostEvtType::Connected;
  uint8_t  devIndex = 0;
  uint8_t  channel  = 0;   // MIDI channel 1-16, 0 for HID
  uint8_t  index    = 0;   // CC#, note#, data byte 1, axis index, button index
  int16_t  value    = 0;
  uint8_t  status   = 0;   // raw MIDI status byte (0 for HID)
  uint32_t tUs      = 0;   // micros() when core 1 received it (0 = not stamped); used by the CLI "lat" probe
};

static constexpr int HOST_EVT_RING_SIZE = 64;     // power of 2
static constexpr int HOST_TX_RING_SIZE  = 128;    // power of 2

class UsbHostEngine {
public:
  void begin(uint8_t dpPin = 6, uint8_t dmPin = 7);

  // ---- core 0 ----
  int  drainEvents(HostInputEvent* out, int maxEvents);
  bool hasDevice() const { return _connectedCount > 0; }
  int  connectedCount() const { return _connectedCount; }
  const char* deviceName(int slot) const;
  uint16_t vid(int slot) const { return (slot >= 0 && slot < 4) ? _vid[slot] : 0; }
  uint16_t pid(int slot) const { return (slot >= 0 && slot < 4) ? _pid[slot] : 0; }
  bool midiMounted() const { return _midiMounted; }
  // core-1 diagnostics (shown by the CLI 'usb' command): start-up stage 3..5, and a loop counter that proves core 1 is alive
  volatile uint8_t  stage = 0;
  volatile uint32_t beat  = 0;                        // loop1() iterations: proves core 1 is alive
  volatile uint32_t txPopped = 0, txWritten = 0, txShort = 0, txNoDev = 0, txWait = 0;   // core 1: messages taken from the queue / accepted by TinyUSB / rejected (not a channel message) / dropped (no MIDI device) / passes that had to wait for buffer space
  bool ready() const { return _ready; }               // host stack is running on core 1
  bool sendMidi(const uint8_t* msg, uint8_t len);     // 1..3 bytes; false if the queue is full

  // ---- core 1 ----
  void pushEvent(const HostInputEvent& evt);
  void notifyConnected(uint8_t devAddr, uint16_t vid, uint16_t pid);
  void notifyDisconnected(uint8_t devAddr);
  void setReady()       { _ready = true; }
  void setMidiMounted(bool m) { _midiMounted = m; }
  bool popTx(uint8_t* msg, uint8_t& len);

private:
  volatile HostInputEvent _ring[HOST_EVT_RING_SIZE];
  volatile uint32_t _head = 0, _tail = 0;
  struct TxMsg { uint8_t b[3]; uint8_t n; };
  volatile TxMsg _tx[HOST_TX_RING_SIZE];
  volatile uint32_t _txHead = 0, _txTail = 0;

  volatile int  _connectedCount = 0;
  volatile bool _ready = false, _midiMounted = false;
  char     _devName[4][12];
  uint16_t _vid[4] = {0}, _pid[4] = {0};

  static constexpr KnownUsbDevice KNOWN_DEVICES[] = {
    { 0x0944, 0x0117, "nanoK2"     },
    { 0x0944, 0x0134, "nanoKStudio" },
    { 0x1397, 0x00b3, "X-TouchMi"  },
    { 0x1397, 0x00b0, "X-TouchMi"  },
    { 0x1397, 0x00b2, "X-TouchCo"  },
    { 0x1397, 0x00bc, "BCF2000"    },
    { 0x09e8, 0x0031, "MIDImix"    },
    { 0x046d, 0xc21d, "F310 X!"    },
    { 0x046d, 0xc216, "F310"       },
    { 0x0483, 0x572b, "BetaFPV"    },
    { 0x256f, 0xc635, "SpaceMse"   },
    { 0x256f, 0xc631, "SpaceMse"   },
    { 0x046d, 0xc628, "SpaceMse"   },
  };
};

extern UsbHostEngine usbHost;

// Core-1 entry points (called from setup1()/loop1() in main.cpp when ANIM_USB_HOST is defined)
void usbHostSetup1(uint8_t dpPin);
void usbHostLoop1();