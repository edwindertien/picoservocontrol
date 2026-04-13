#pragma once
// =============================================================================
//  M5Servo8.h  —  Driver for M5Stack Unit 8Servos (STM32F030, 8x PWM)
//  I2C address: 0x25
//
//  Register map (from official M5_UNIT_8SERVO source):
//    0x00 + ch     pin mode (0=digital_in, 1=digital_out, 2=adc, 3=servo, 4=rgb, 5=pwm)
//    0x10 + ch     digital output
//    0x20 + ch     digital input
//    0x30 + ch     analog input 8-bit
//    0x40 + ch*2   analog input 12-bit (LE)
//    0x50 + ch     servo angle 0-180 degrees
//    0x60 + ch*2   servo pulse width µs, LITTLE-endian [7:0] then [15:8]
//    0x70 + ch*3   RGB LED 24-bit
//    0x90 + ch     PWM 8-bit
//    0xA0          servo current (float, 4 bytes)
//    0xFE          firmware version
//    0xFF          I2C address
//
//  CRITICAL: pins default to DIGITAL_INPUT_MODE (0x00) on power-up.
//  setAllPinMode(SERVO_CTL_MODE) must be called before any PWM output appears.
//
//  NOTE: readBytes uses endTransmission(false) — repeated start, no STOP.
//        writeBytes sends all data bytes in one transaction (burst write ok).
// =============================================================================

#include <Arduino.h>
#include <Wire.h>

typedef enum {
    DIGITAL_INPUT_MODE  = 0,
    DIGITAL_OUTPUT_MODE = 1,
    ADC_INPUT_MODE      = 2,
    SERVO_CTL_MODE      = 3,
    RGB_LED_MODE        = 4,
    PWM_MODE            = 5
} servo8_io_mode_t;

class M5Servo8 {
public:
    static constexpr uint8_t DEFAULT_ADDR = 0x25;
    static constexpr uint8_t NUM_CH       = 8;

    explicit M5Servo8(uint8_t addr = DEFAULT_ADDR, TwoWire* wire = &Wire)
        : _addr(addr), _wire(wire) {}

    bool begin() {
        // Do NOT call _wire->begin() here — caller must init the bus first
        delay(10);
        _wire->beginTransmission(_addr);
        if (_wire->endTransmission() != 0) return false;

        // Set all pins to servo/PWM mode — REQUIRED before any PWM output
        setAllPinMode(SERVO_CTL_MODE);
        return true;
    }

    // Set all 8 pins to the same mode (burst write — matches official library)
    bool setAllPinMode(servo8_io_mode_t mode) {
        uint8_t data[8];
        memset(data, (uint8_t)mode, 8);
        return _writeBytes(0x00, data, 8);
    }

    // Set a single pin mode
    bool setOnePinMode(uint8_t pin, servo8_io_mode_t mode) {
        if (pin >= NUM_CH) return false;
        uint8_t data = (uint8_t)mode;
        return _writeBytes(pin, &data, 1);   // reg = pin (0x00 + pin)
    }

    // Set servo angle 0-180 degrees
    bool setServoAngle(uint8_t ch, uint8_t angle) {
        if (ch >= NUM_CH) return false;
        if (angle > 180) angle = 180;
        return _writeBytes(0x50 + ch, &angle, 1);
    }

    void setAllAngles(uint8_t angle) {
        for (uint8_t ch = 0; ch < NUM_CH; ch++) setServoAngle(ch, angle);
    }

    // Set servo pulse width in microseconds (500-2500 µs), LITTLE-endian
    bool setServoPulse(uint8_t ch, uint16_t pulse) {
        if (ch >= NUM_CH) return false;
        uint8_t data[2];
        data[0] = pulse & 0xFF;         // low byte first
        data[1] = (pulse >> 8) & 0xFF;  // high byte second
        return _writeBytes(0x60 + ch * 2, data, 2);
    }

    uint8_t getFirmwareVersion() {
        uint8_t v = 0;
        _readBytes(0xFE, &v, 1);
        return v;
    }

    bool isConnected() {
        _wire->beginTransmission(_addr);
        return _wire->endTransmission() == 0;
    }

private:
    uint8_t  _addr;
    TwoWire* _wire;

    bool _writeBytes(uint8_t reg, uint8_t* buf, uint8_t len) {
        _wire->beginTransmission(_addr);
        _wire->write(reg);
        for (uint8_t i = 0; i < len; i++) _wire->write(buf[i]);
        return _wire->endTransmission() == 0;
    }

    bool _readBytes(uint8_t reg, uint8_t* buf, uint8_t len) {
        _wire->beginTransmission(_addr);
        _wire->write(reg);
        _wire->endTransmission(false);   // repeated start — no STOP
        if (_wire->requestFrom(_addr, len) != len) return false;
        for (uint8_t i = 0; i < len; i++) buf[i] = _wire->read();
        return true;
    }
};