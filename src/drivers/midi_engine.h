#pragma once
#include <Arduino.h>
#if defined(USE_TINYUSB_HOST)
#error "USE_TINYUSB_HOST is defined (platformio.ini build_flags or the core's USB-stack menu). That makes Adafruit TinyUSB host-ONLY and removes Adafruit_USBD_MIDI / TinyUSBDevice. Remove it; the host code is switched by -D ANIM_USB_HOST instead."
#endif
#include <Adafruit_TinyUSB.h>
#if !CFG_TUD_ENABLED || !CFG_TUD_MIDI
#error "TinyUSB device stack / MIDI class is not enabled (CFG_TUD_ENABLED / CFG_TUD_MIDI). Check the TinyUSB version and the build flags."
#endif
#include <MIDI.h>
#include "../model/servo_model.h"

using MidiCCCallback  = void (*)(uint8_t channel, uint8_t cc, uint8_t value);
using MidiAnyCallback = void (*)(MidiMsgType type,
                                  uint8_t channel,
                                  uint8_t byte1,
                                  uint8_t byte2,
                                  int16_t int14);

class MidiEngine {
public:
  void begin();
  void tick();
  void sendCC(uint8_t channel, uint8_t cc, uint8_t value);
  void panic();
  void setOnCC(MidiCCCallback cb)   { _onCC  = cb; }
  void setOnAny(MidiAnyCallback cb) { _onAny = cb; }
  bool isMounted() const;

  // Public: accessed by MIDI_CREATE_INSTANCE macro and trampolines
  Adafruit_USBD_MIDI _usbMidi;
  MidiCCCallback     _onCC  = nullptr;
  MidiAnyCallback    _onAny = nullptr;
};

extern MidiEngine midiEngine;
