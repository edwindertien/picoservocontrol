#pragma once
#include <Arduino.h>
#include "usb_host_engine.h"

// ---------------------------------------------------------------------------
// WiimoteHost - Wiimote (with or without Nunchuk) over the Bluetooth radio of the Pico 2 W.
//
// To the station it looks like one more HID device: poll() returns the same events as the USB host, with device slot SLOT.
// Bluetooth stays off until connect() is called.  connect() searches for WINDOW_MS; hold 1 + 2 on the Wiimote meanwhile.
// There is no search in the background, because Bluetooth and Wi-Fi share one radio.
//
// Everything runs on core 0: BTstack in the background interrupt of the radio driver, the rest in poll() from the main loop.
// Built only with -D PIO_FRAMEWORK_ARDUINO_ENABLE_BLUETOOTH; without it this is an empty shell (BUILT = false).
// ---------------------------------------------------------------------------
class WiimoteHost {
public:
#if defined(PIO_FRAMEWORK_ARDUINO_ENABLE_BLUETOOTH)
  static constexpr bool BUILT = true;
#else
  static constexpr bool BUILT = false;
#endif
  static constexpr uint8_t  SLOT = 4;                 // the USB host uses 0..3
  static constexpr uint16_t VID = 0x057e, PID = 0x0306;
  static constexpr int      MAX_EV = 56;              // most events of one poll()
  enum class St : uint8_t { Idle, Starting, Scanning, Connecting, Connected };

  bool connect();                                     // start searching; false = not built in, or already busy / connected
  void stop();                                        // stop searching / disconnect
  void radioDown();                                   // call before Wi-Fi switches the radio chip off: shuts Bluetooth down first (waits up to 1 s)
  int  poll(HostInputEvent* out, int max);            // every main loop pass; max >= MAX_EV

  St   state() const;
  bool connected() const { return _online; }          // as far as the station has been told
  bool busy() const { St s = state(); return s != St::Idle && s != St::Connected; }
  bool nunchuk() const;
  int  battery() const;                               // percent, -1 = unknown
  void text(char* b, size_t n) const;                 // one OLED line (21 characters)
  void print() const;                                 // CLI status

private:
  bool _online = false;
};

extern WiimoteHost wiimote;
