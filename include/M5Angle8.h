#pragma once
// =============================================================================
//  M5Angle8.h  —  Driver for M5Stack Unit 8Angle (8x potentiometer)
//  I2C address: 0x43 (default)
//
//  Register map:
//    0x00 + ch*2   (2 bytes LE)  -> 12-bit ADC value 0-4095
//    0x10 + ch     (1 byte)      ->  8-bit ADC value 0-255
//    0x20          (1 byte)      ->  toggle switch (bit 0)
//    0x30 + ch*4   (4 bytes)     ->  LED: R, G, B, brightness(0-100)
//    0x58          (4 bytes)     ->  toggle switch LED
//    0xFE          (1 byte R)    ->  firmware version
//    0xFF          (1 byte W)    ->  set new I2C address
//
//  IMPORTANT: always send a STOP (endTransmission) between write and read.
//             Write bytes one at a time — burst write can hang the STM32.
//
//  FIX (2026-04): The STM32 firmware occasionally NAKs a read, especially
//  when a pot is near its end-stops (value close to 0 or 4095). readAll12()
//  now retries each channel up to READ_RETRIES times with a short delay
//  before giving up, eliminating spurious "WARN: read failed" messages.
// =============================================================================

#include <Arduino.h>
#include <Wire.h>

class M5Angle8 {
public:
    static constexpr uint8_t DEFAULT_ADDR = 0x43;
    static constexpr uint8_t READ_RETRIES = 3;    // per-channel retry count
    static constexpr uint8_t RETRY_DELAY_US = 200; // µs between retries

    explicit M5Angle8(uint8_t addr = DEFAULT_ADDR, TwoWire* wire = &Wire)
        : _addr(addr), _wire(wire) {}

    bool begin() {
        // Do NOT call _wire->begin() here — caller must init the bus first
        delay(50);
        return _ping();
    }

    // 12-bit read for one channel (0-7), returns 0-4095
    // Retries up to READ_RETRIES times on transient I2C failure.
    bool read12(uint8_t ch, uint16_t& out) {
        if (ch > 7) return false;
        uint8_t buf[2];
        for (uint8_t attempt = 0; attempt <= READ_RETRIES; attempt++) {
            if (attempt > 0) delayMicroseconds(RETRY_DELAY_US);
            if (_readBytes(ch * 2, buf, 2)) {
                out = (static_cast<uint16_t>(buf[1]) << 8) | buf[0];
                return true;
            }
        }
        return false;
    }

    // Read all 8 channels as 12-bit in one sweep.
    // On a transient per-channel failure, retries that channel before
    // aborting — avoids spurious WARN messages from brief I2C hiccups.
    // Returns false only if a channel truly cannot be read after all retries.
    bool readAll12(uint16_t values[8]) {
        for (uint8_t ch = 0; ch < 8; ch++) {
            if (!read12(ch, values[ch])) return false;
        }
        return true;
    }

    // Read toggle switch: 0=off, 1=on
    bool readSwitch(uint8_t& out) {
        uint8_t b;
        if (!_readBytes(0x20, &b, 1)) return false;
        out = b & 0x01;
        return true;
    }

    // Set RGB LED for channel 0-7 (ch=8 = toggle switch LED)
    // brightness: 0-100
    bool setLED(uint8_t ch, uint8_t r, uint8_t g, uint8_t b, uint8_t brightness = 50) {
        uint8_t reg = (ch < 8) ? (0x30 + ch * 4) : 0x58;
        uint8_t data[4] = { r, g, b, brightness };
        return _writeBytes(reg, data, 4);
    }

    bool setAllLEDs(uint8_t r, uint8_t g, uint8_t b, uint8_t brightness = 50) {
        for (uint8_t ch = 0; ch < 8; ch++) {
            if (!setLED(ch, r, g, b, brightness)) return false;
        }
        return true;
    }

    // LED colour tracks pot position: green (low) -> red (high)
    bool setLEDfromValue(uint8_t ch, uint16_t val12, uint8_t maxBright = 60) {
        uint8_t bright = static_cast<uint8_t>((static_cast<uint32_t>(val12) * maxBright) / 4095);
        if (bright < 5) bright = 5;
        uint8_t r = static_cast<uint8_t>(val12 >> 4);
        uint8_t g = 255 - r;
        return setLED(ch, r, g, 0, bright);
    }

    uint8_t firmwareVersion() {
        uint8_t b = 0;
        _readBytes(0xFE, &b, 1);
        return b;
    }

private:
    uint8_t  _addr;
    TwoWire* _wire;

    bool _ping() {
        _wire->beginTransmission(_addr);
        return _wire->endTransmission() == 0;
    }

    // STOP between write and read required by STM32 firmware
    bool _readBytes(uint8_t reg, uint8_t* buf, uint8_t len) {
        _wire->beginTransmission(_addr);
        _wire->write(reg);
        if (_wire->endTransmission() != 0) return false;
        if (_wire->requestFrom(_addr, len) != len) return false;
        for (uint8_t i = 0; i < len; i++) buf[i] = _wire->read();
        return true;
    }

    // Write bytes one at a time — burst write can hang the STM32
    bool _writeBytes(uint8_t reg, const uint8_t* buf, uint8_t len) {
        _wire->beginTransmission(_addr);
        _wire->write(reg);
        for (uint8_t i = 0; i < len; i++) _wire->write(buf[i]);
        return _wire->endTransmission() == 0;
    }
};