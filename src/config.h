#pragma once
#include <Arduino.h>

// =============================================================================
// HARDWARE CONFIGURATION
// Board, encoder and display are selected via platformio.ini build_flags:
//   -D BOARD_PICO_GROVE       or  -D BOARD_XIAO_EXPANSION
//   -D ENCODER_M5_SINGLE      or  -D ENCODER_M5_8UNIT
//   -D DISPLAY_SH1107         or  -D DISPLAY_SSD1306
//
// Do NOT define them here — use the [env:xxx] sections in platformio.ini.
// That way switching target is just a one-click environment change in VS Code.
// =============================================================================
#if !defined(BOARD_PICO_GROVE) && !defined(BOARD_XIAO_EXPANSION) && !defined(BOARD_CUSTOM_RS485) && !defined(BOARD_ANIM_PICO2W)
  #error "No board selected. Set BOARD_PICO_GROVE, BOARD_XIAO_EXPANSION, BOARD_CUSTOM_RS485 or BOARD_ANIM_PICO2W in platformio.ini build_flags."
#endif

#if defined(BOARD_PICO_GROVE)
// ---- Pico + Grove Shield ----
// Servo bus: UART0 on GP0/GP1
// OLED:      I2C0  on GP4/GP5  (Wire)
// Encoder:   I2C1  on GP6/GP7  (Wire1)
// USB Host:  GP16/GP17
namespace HW {
  static constexpr uint8_t  SERVO_TX_PIN   = 0;
  static constexpr uint8_t  SERVO_RX_PIN   = 1;
  static constexpr int8_t   SERVO_DE_PIN   = -1;      // auto-direction adapter, no DE pin
  static constexpr uint32_t SERVO_BAUD     = 1000000UL;

  static constexpr uint8_t  OLED_SDA_PIN   = 4;
  static constexpr uint8_t  OLED_SCL_PIN   = 5;
  static constexpr uint8_t  OLED_ADDR      = 0x3C;
  static constexpr uint16_t OLED_W         = 64;
  static constexpr uint16_t OLED_H         = 128;
  static constexpr int      OLED_ROTATION  = 1;       // SH1107: 1=portrait

  static constexpr uint8_t  ENC_SDA_PIN    = 6;
  static constexpr uint8_t  ENC_SCL_PIN    = 7;
  static constexpr uint8_t  ENC_ADDR       = 0x40;    // single encoder
  static constexpr uint8_t  ENC_8_ADDR     = 0x41;    // 8-encoder unit
  static constexpr uint32_t ENC_I2C_HZ     = 400000UL;  // 400 kHz — both buses

  static constexpr uint8_t  USB_HOST_DP_PIN = 16;
  static constexpr uint8_t  USB_HOST_DM_PIN = 17;

  // RC PWM servo outputs — 6 free GPIO pins, away from UART/I2C/USB host
  static constexpr uint8_t  RCPWM_PINS[6]  = {10, 11, 12, 13, 18, 19};

  // Buzzer / RGB LED — not present on Pico Grove config
  static constexpr int8_t   BUZZER_PIN      = -1;     // -1 = not present
  static constexpr int8_t   LED_R_PIN       = -1;
  static constexpr int8_t   LED_G_PIN       = -1;
  static constexpr int8_t   LED_B_PIN       = -1;
  static constexpr bool     LED_ACTIVE_LOW  = false;
}

#elif defined(BOARD_XIAO_EXPANSION)
// ---- XIAO RP2040 + Seeed Expansion Board ----
//
// XIAO RP2040 GPIO map (Earle Philhower Arduino core):
//   D0=GP26, D1=GP27, D2=GP28, D3=GP29
//   D4=GP6 (I2C SDA), D5=GP7 (I2C SCL)
//   D6=GP0 (UART0 TX), D7=GP1 (UART0 RX)
//   D8=GP2 (SPI SCK),  D9=GP4 (SPI MISO), D10=GP3 (SPI MOSI)
//
// Expansion board UART port labelled RX2/TX2 → UART0 (GP0/GP1)
// Expansion board I2C → GP6/GP7 (same bus for OLED + Encoder, Wire)
// Built-in OLED SSD1306 128x64 on I2C (0x3C)
// Buzzer: expansion board passive buzzer on GP? — confirmed pin 7 in Seeed examples
// RGB LED on XIAO RP2040: GP17=RED, GP16=GREEN, GP25=BLUE, active LOW
// USB host: GP26/GP27 (D0/D1) — GP16/GP17 occupied by RGB LED
namespace HW {
  static constexpr uint8_t  SERVO_TX_PIN   = 0;       // GP0  = D6
  static constexpr uint8_t  SERVO_RX_PIN   = 1;       // GP1  = D7
  static constexpr int8_t   SERVO_DE_PIN   = -1;      // auto-direction adapter, no DE pin
  static constexpr uint32_t SERVO_BAUD     = 1000000UL;

  // OLED and Encoder share the single exposed I2C bus (Wire = GP6/GP7)
  static constexpr uint8_t  OLED_SDA_PIN   = 6;       // GP6  = D4
  static constexpr uint8_t  OLED_SCL_PIN   = 7;       // GP7  = D5
  static constexpr uint8_t  OLED_ADDR      = 0x3C;
  static constexpr uint16_t OLED_W         = 128;
  static constexpr uint16_t OLED_H         = 64;
  static constexpr int      OLED_ROTATION  = 0;       // SSD1306: 0=normal

  // Encoder is on the same I2C bus as the OLED
  static constexpr uint8_t  ENC_SDA_PIN    = 6;       // same as OLED
  static constexpr uint8_t  ENC_SCL_PIN    = 7;
  static constexpr uint8_t  ENC_ADDR       = 0x40;    // single encoder
  static constexpr uint8_t  ENC_8_ADDR     = 0x41;    // 8-encoder unit
  static constexpr uint32_t ENC_I2C_HZ     = 400000UL;

  // USB host: use D0/D1 = GP26/GP27 (GP16/GP17 are RGB LED)
  static constexpr uint8_t  USB_HOST_DP_PIN = 26;
  static constexpr uint8_t  USB_HOST_DM_PIN = 27;

  // RC PWM servo outputs — XIAO RP2040 only exposes GP0-3,6-10,26-29.
  // GP2,8,9,10,28,29 are the 6 free pins not used by UART/I2C/USB host/buzzer/LED.
  static constexpr uint8_t  RCPWM_PINS[6]  = {2, 8, 9, 10, 28, 29};

  // Expansion board passive buzzer pin
  // Seeed expansion board schematic: buzzer on D6 of the expansion headers
  // which maps to GP3 on XIAO RP2040
  static constexpr int8_t   BUZZER_PIN      = 3;      // GP3 = D10

  // XIAO RP2040 built-in RGB LED, active LOW
  static constexpr int8_t   LED_R_PIN       = 17;     // GP17
  static constexpr int8_t   LED_G_PIN       = 16;     // GP16
  static constexpr int8_t   LED_B_PIN       = 25;     // GP25
  static constexpr bool     LED_ACTIVE_LOW  = true;
}

#elif defined(BOARD_CUSTOM_RS485)
// ---- Custom board — Pico RP2040, wired RS485 with direction pin ----
// Servo bus: UART0  on GP0 (TX) / GP1 (RX)
// RS485 DE:  GP2                         ← direction control (HIGH=TX, LOW=RX)
// OLED:      I2C0   on GP4 (SDA) / GP5 (SCL)  (Wire, shared with encoder)
// Encoder:   same I2C bus as OLED        (Wire, GP4/GP5)
// Display:   SH1107 64×128 (same as Pico Grove build)
namespace HW {
  static constexpr uint8_t  SERVO_TX_PIN   = 0;
  static constexpr uint8_t  SERVO_RX_PIN   = 1;
  static constexpr uint8_t  SERVO_DE_PIN   = 2;       // RS485 DE/RE direction pin
  static constexpr uint32_t SERVO_BAUD     = 1000000UL;

  static constexpr uint8_t  OLED_SDA_PIN   = 4;
  static constexpr uint8_t  OLED_SCL_PIN   = 5;
  static constexpr uint8_t  OLED_ADDR      = 0x3C;
  static constexpr uint16_t OLED_W         = 64;
  static constexpr uint16_t OLED_H         = 128;
  static constexpr int      OLED_ROTATION  = 1;       // SH1107: 1=portrait

  // Encoder shares the single I2C bus with the OLED
  static constexpr uint8_t  ENC_SDA_PIN    = 4;       // same as OLED
  static constexpr uint8_t  ENC_SCL_PIN    = 5;
  static constexpr uint8_t  ENC_ADDR       = 0x40;
  static constexpr uint8_t  ENC_8_ADDR     = 0x41;
  static constexpr uint32_t ENC_I2C_HZ     = 400000UL;

  static constexpr uint8_t  USB_HOST_DP_PIN = 16;
  static constexpr uint8_t  USB_HOST_DM_PIN = 17;

  // RC PWM servo outputs — GP0/1/2/4/5/16/17 are taken on this board.
  // GP6,7,8 and GP26,27,28 are free — matches the silkscreen on the
  // custom RS485 board's 6-channel RC servo header.
  static constexpr uint8_t  RCPWM_PINS[6]  = {6, 7, 8, 26, 27, 28};

  static constexpr int8_t   BUZZER_PIN      = -1;
  static constexpr int8_t   LED_R_PIN       = -1;
  static constexpr int8_t   LED_G_PIN       = -1;
  static constexpr int8_t   LED_B_PIN       = -1;
  static constexpr bool     LED_ACTIVE_LOW  = false;
}

#elif defined(BOARD_ANIM_PICO2W)
// ---- Animation-station board — Pico 2 W, picoservocontrol PCB -------------------
// Pin numbers are taken from the KiCad netlist (picoservocontrol.kicad_pcb).
//
//  RS485 (MAX14783, Dynamixel)  UART0  GP0 TX / GP1 RX, DE+RE = GP2     -> Serial1
//  ST3215 buffer (74LVC2G241)   UART1  GP8 TX / GP9 RX, EN     = GP20   -> Serial2
//  AX / DXL-TTL buffer          GP16 TX / GP17 RX, EN = GP22   (hardware present, firmware: TODO)
//  MIDI IN (TRS, HCPL-0631)     GP3  (RX only, PIO UART @ 31250)
//  OLED 128x32 + Grove          I2C0   GP4 SDA / GP5 SCL                -> Wire
//  PCA9685 16-ch servo driver   I2C1   GP18 SDA / GP19 SCL, /OE = GP21  -> Wire1
//  USB host (USB-A)             GP6 D+ / GP7 D-   (PIO-USB, D- = D+ + 1)
//  micro-SD                     GP10 CLK, GP11 CMD(MOSI), GP12 DAT0(MISO), GP15 DAT3(CS) -> SPI1
//  Encoder (EC11E)              GP26 A, GP27 B, GP28 push (to GND)
// -----------------------------------------------------------------------------------
namespace HW {
  // "SERVO_*" = the bus the existing tester treats as its main bus = ST3215 port.
  static constexpr uint8_t  SERVO_TX_PIN   = 8;
  static constexpr uint8_t  SERVO_RX_PIN   = 9;
  static constexpr int8_t   SERVO_DE_PIN   = 20;      // /EN_ST (assumed active high = TX)
  static constexpr uint32_t SERVO_BAUD     = 1000000UL;   // speed stored in the servos (after power-up)
  static constexpr int      SERVO_RUN_BAUD_IDX = 2;       // BAUD_TABLE index the station runs them at: 250k.  At 1M and 500k the answers reach the Pico smeared (measured 2026-12-27: 0/20 read, 250k 20/20)

  // RS485 / Dynamixel port (used by dxl1Bus / dxl2Bus)
  static constexpr uint8_t  DXL_TX_PIN     = 0;
  static constexpr uint8_t  DXL_RX_PIN     = 1;
  static constexpr int8_t   DXL_DE_PIN     = 2;

  static constexpr uint8_t  OLED_SDA_PIN   = 4;
  static constexpr uint8_t  OLED_SCL_PIN   = 5;
  static constexpr uint8_t  OLED_ADDR      = 0x3C;
  static constexpr uint16_t OLED_W         = 128;
  static constexpr uint16_t OLED_H         = 32;
  static constexpr int      OLED_ROTATION  = 0;

  // The tester code configures the "encoder bus" pins even for a native encoder.
  // Keep them pointing at the OLED bus so nothing else is touched.
  static constexpr uint8_t  ENC_SDA_PIN    = 4;
  static constexpr uint8_t  ENC_SCL_PIN    = 5;
  static constexpr uint8_t  ENC_ADDR       = 0x40;
  static constexpr uint8_t  ENC_8_ADDR     = 0x41;
  static constexpr uint32_t ENC_I2C_HZ     = 400000UL;

  // Native quadrature encoder + push button
  static constexpr uint8_t  ENC_A_PIN      = 26;
  static constexpr uint8_t  ENC_B_PIN      = 27;
  static constexpr uint8_t  ENC_SW_PIN     = 28;
  static constexpr uint8_t  ENC_EDGES_PER_STEP = 4;   // quadrature edges per click (detent). Measured on this board: 2 gave two steps per click. CLI: 'enc edges <n>' to try 1/2/4 live

  static constexpr bool     ENC_REVERSE    = true;   // clockwise = menu down. Set false if your encoder turns the other way

  static constexpr uint8_t  USB_HOST_DP_PIN = 6;
  static constexpr uint8_t  USB_HOST_DM_PIN = 7;

  // RC outputs of the tester's RC-PWM bus: not used on this board
  static constexpr uint8_t  RCPWM_PINS[6]  = {255, 255, 255, 255, 255, 255};

  // ---- Animation station hardware ----
  static constexpr uint8_t  MIDI_IN_PIN    = 3;
  // Dynamixel-TTL / AX12 port (J6, J21: signal, +12V, GND) through buffer U4 (74LVC2G241): EN high = transmit, low = receive (R9 pulls it low).
  // Hardware UART0 (Serial1) on GP16/GP17.  Used for the ELRS/CRSF handset output (420000 baud, one wire, no 1k resistor needed).
  // Jumper JP2 selects the pull-up on the signal line: use 3.3 V for a JR-bay / ELRS module.
  static constexpr uint8_t  AX_TX_PIN      = 16;
  static constexpr uint8_t  AX_RX_PIN      = 17;
  static constexpr uint8_t  AX_EN_PIN      = 22;
  static constexpr uint8_t  PCA_SDA_PIN    = 18;
  static constexpr uint8_t  PCA_SCL_PIN    = 19;
  static constexpr uint8_t  PCA_OE_PIN     = 21;      // active low
  static constexpr uint8_t  PCA_ADDR       = 0x40;
  static constexpr uint8_t  SD_SCK_PIN     = 10;
  static constexpr uint8_t  SD_MOSI_PIN    = 11;
  static constexpr uint8_t  SD_MISO_PIN    = 12;
  static constexpr uint8_t  SD_CS_PIN      = 15;

  static constexpr int8_t   BUZZER_PIN      = -1;
  static constexpr int8_t   LED_R_PIN       = -1;
  static constexpr int8_t   LED_G_PIN       = -1;
  static constexpr int8_t   LED_B_PIN       = -1;
  static constexpr bool     LED_ACTIVE_LOW  = false;
}
#define SERVO_SERIAL Serial2   // ST3215 port (UART1 on GP8/GP9)
#define DXL_SERIAL   Serial1   // RS485 port  (UART0 on GP0/GP1)

#endif // board selection

// Boards with a single shared servo UART: DXL uses the same port and DE pin.
#if !defined(BOARD_ANIM_PICO2W)
  #define SERVO_SERIAL Serial1
  #define DXL_SERIAL   Serial1
  namespace HW { static constexpr int8_t DXL_DE_PIN = (int8_t)SERVO_DE_PIN;
                 static constexpr uint8_t DXL_TX_PIN = SERVO_TX_PIN;
                 static constexpr uint8_t DXL_RX_PIN = SERVO_RX_PIN; }
#endif

// =============================================================================
// STATUS LED HELPERS
// Inline helpers so the rest of the code doesn't need to know active polarity.
// =============================================================================
namespace StatusLed {
  inline void begin() {
    if (HW::LED_R_PIN >= 0) { pinMode(HW::LED_R_PIN, OUTPUT); }
    if (HW::LED_G_PIN >= 0) { pinMode(HW::LED_G_PIN, OUTPUT); }
    if (HW::LED_B_PIN >= 0) { pinMode(HW::LED_B_PIN, OUTPUT); }
    // Start with all off
    if (HW::LED_R_PIN >= 0) digitalWrite(HW::LED_R_PIN, HW::LED_ACTIVE_LOW ? HIGH : LOW);
    if (HW::LED_G_PIN >= 0) digitalWrite(HW::LED_G_PIN, HW::LED_ACTIVE_LOW ? HIGH : LOW);
    if (HW::LED_B_PIN >= 0) digitalWrite(HW::LED_B_PIN, HW::LED_ACTIVE_LOW ? HIGH : LOW);
  }

  // Set individual channels: true = ON
  inline void set(bool r, bool g, bool b) {
    auto lvl = [](bool on) {
      return (bool)(HW::LED_ACTIVE_LOW ? !on : on) ? HIGH : LOW;
    };
    if (HW::LED_R_PIN >= 0) digitalWrite(HW::LED_R_PIN, lvl(r));
    if (HW::LED_G_PIN >= 0) digitalWrite(HW::LED_G_PIN, lvl(g));
    if (HW::LED_B_PIN >= 0) digitalWrite(HW::LED_B_PIN, lvl(b));
  }

  inline void off()   { set(false, false, false); }
  inline void green() { set(false, true,  false); }
  inline void amber() { set(true,  true,  false); }
  inline void red()   { set(true,  false, false); }
  inline void blue()  { set(false, false, true ); }
  inline void white() { set(true,  true,  true ); }
}

// =============================================================================
// BUZZER HELPERS
// =============================================================================
namespace Buzzer {
  inline void begin() {
    if (HW::BUZZER_PIN >= 0) {
      pinMode(HW::BUZZER_PIN, OUTPUT);
      digitalWrite(HW::BUZZER_PIN, LOW);
    }
  }

  // Blocking beep: freq in Hz, duration in ms
  inline void beep(uint16_t freqHz = 2000, uint16_t durationMs = 80) {
    if (HW::BUZZER_PIN < 0) return;
    uint32_t period = 1000000UL / freqHz;  // microseconds
    uint32_t cycles = (uint32_t)durationMs * 1000UL / period;
    for (uint32_t i = 0; i < cycles; ++i) {
      digitalWrite(HW::BUZZER_PIN, HIGH);
      delayMicroseconds(period / 2);
      digitalWrite(HW::BUZZER_PIN, LOW);
      delayMicroseconds(period / 2);
    }
  }

  // Two-tone scan-complete chime
  inline void scanDone() {
    beep(1200, 60);
    delay(40);
    beep(2400, 80);
  }

  // Short error blip
  inline void error() {
    beep(400, 200);
  }
}

// =============================================================================
// ST3215 / servo bus constants (unchanged)
// =============================================================================
namespace ST3215 {
  static constexpr int POS_MIN = 0;
  static constexpr int POS_MAX = 4095;
  static constexpr int POS_MID = 2047;

  static constexpr uint16_t DEFAULT_SPEED = 800;
  static constexpr uint8_t  DEFAULT_ACC   = 30;

  static constexpr int MAX_SCAN_IDS = 32;
}

namespace UI {
  static constexpr uint16_t FEEDBACK_INTERVAL_MS = 100;
  static constexpr uint16_t UI_REFRESH_MS         = 50;
  static constexpr int      POSITION_STEP         = 8;
}