#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_TinyUSB.h>

#include "config.h"
#include "app_state.h"
#include "model/servo_model.h"

#include "drivers/iservo_bus.h"
#include "drivers/servo_bus.h"
#include "drivers/dxl1_bus.h"
#include "drivers/dxl2_bus.h"
#include "drivers/rcpwm_bus.h"
#include "drivers/oled_ui.h"
#include "drivers/midi_engine.h"
#include "drivers/persist.h"
#include "drivers/usb_host_engine.h"
#include "app/app.h"
#include "app/cli.h"
#if defined(BOARD_ANIM_PICO2W)
  #include "anim/anim_disk.h"
#include "anim/anim_station.h"
#endif

// ---------------------------------------------------------------------------
// Encoder: select type based on config.h
// ---------------------------------------------------------------------------
#if defined(ENCODER_GPIO)
  #include "drivers/encoder_gpio.h"
  using ActiveEncoder = GpioEncoder;
  static GpioEncoder encoder(HW::ENC_A_PIN, HW::ENC_B_PIN, HW::ENC_SW_PIN, HW::ENC_EDGES_PER_STEP);
#elif defined(ENCODER_M5_8UNIT)
  #include "drivers/encoder_8unit.h"
  using ActiveEncoder = Encoder8Unit;
  static Encoder8Unit encoder(Wire, HW::ENC_8_ADDR);
#else
  #include "drivers/encoder_unit.h"
  using ActiveEncoder = UnitEncoder;
  // On BOARD_PICO_GROVE the OLED lives on Wire (I2C0, GP4/GP5) and the
  // encoder lives on Wire1 (I2C1, GP6/GP7).  Passing Wire here would cause
  // encoder.begin() to call setSDA/setSCL/begin on Wire, overwriting the OLED
  // bus configuration and breaking display communication.
  #if defined(BOARD_PICO_GROVE)
    static UnitEncoder encoder(Wire1, HW::ENC_ADDR);
  #else
    static UnitEncoder encoder(Wire, HW::ENC_ADDR);
  #endif
#endif

// ---------------------------------------------------------------------------
// App state and peripherals
// ---------------------------------------------------------------------------
AppState appState;
OledUi   ui(HW::OLED_W, HW::OLED_H, &Wire, HW::OLED_ADDR);
App      app(appState, (IEncoder&)encoder, ui, &st3215Bus, midiEngine);

IServoBus* busForProtocol(BusProtocol p) {
  switch (p) {
    case BusProtocol::DXL1:  return &dxl1Bus;
    case BusProtocol::DXL2:  return &dxl2Bus;
    case BusProtocol::RCPWM: return &rcpwmBus;
    case BusProtocol::SC09:
      st3215Bus.setScsMode(true);   // lock reg 48, posMax 1023
      return &st3215Bus;
    default:
      st3215Bus.setScsMode(false);  // lock reg 55, posMax 4095
      return &st3215Bus;
  }
}

// ---------------------------------------------------------------------------
// rescueDxl1Baud() — one-shot baud recovery for a bricked DXL1 servo.
//
// Call from setup() when a servo is stuck at an unexpected baud (e.g. after
// using Dynamixel Wizard set it to 9600).  Tries every baud in DXL1_BAUD_TABLE,
// sends a WRITE to reg 4 (BAUD_RATE) with the target register value, then
// switches to the target baud and verifies with a ping.
//
// Parameters:
//   servoId     — the servo's current ID (2 in your case)
//   targetBaud  — the baud you want to restore (1000000)
//
// Set RESCUE_ENABLED to 1 to activate, 0 to skip (normal operation).
// After a successful recovery: set back to 0, rebuild, and re-flash.
// ---------------------------------------------------------------------------
#define RESCUE_ENABLED      0   // ← set to 1 to run recovery, then back to 0
#define PASSTHROUGH_ENABLED 0   // ← set to 1 to use Pico as transparent RS485↔USB bridge
                                 //   Dynamixel Wizard connects to the USB CDC port and
                                 //   talks directly to the servo at whatever baud it sets.

static void rescueDxl1Baud(uint8_t servoId, uint32_t targetBaud) {
#if RESCUE_ENABLED
  // Register value for target baud: reg = (2000000 / baud) - 1
  uint8_t targetReg = (uint8_t)((2000000UL / targetBaud) - 1);

  // All DXL1 baud rates to try — includes 9615 (~9600) which Wizard calls "9600"
  static const uint32_t tryBauds[] = {
    9615, 19230, 57142, 100000, 117647, 200000, 250000, 1000000
  };

  Serial.println(F("[RESCUE] DXL1 baud recovery starting..."));
  Serial.print(F("[RESCUE] Target: ")); Serial.print(targetBaud);
  Serial.print(F(" bd (reg=")); Serial.print(targetReg); Serial.println(')');

  for (uint32_t baud : tryBauds) {
    Serial.print(F("[RESCUE] Trying ")); Serial.print(baud); Serial.print(F(" bd... "));
    dxl1Bus.setBaud(baud);
    delay(10);

    if (!dxl1Bus.ping(servoId)) {
      Serial.println(F("no response"));
      continue;
    }

    Serial.print(F("FOUND! Writing reg 4 = "));
    Serial.print(targetReg);
    Serial.print(F(" ... "));

    // Torque off before EEPROM write
    dxl1Bus.torqueEnable(servoId, false);
    delay(10);

    // Raw WRITE: reg 4, value = targetReg
    // Uses the existing writeByte path which handles STATUS_RETURN_LEVEL=1
    uint8_t params[2] = { 4, targetReg };
    // sendInstruction is private — use saveBaud which does the same thing
    // saveBaud index 7 = 1000000 in DXL1_BAUD_TABLE
    int idx = -1;
    for (int i = 0; i < DXL1_BAUD_COUNT; ++i)
      if (DXL1_BAUD_TABLE[i] == targetBaud) { idx = i; break; }

    if (idx < 0) {
      Serial.println(F("ERROR: targetBaud not in table!"));
      return;
    }

    bool wrote = dxl1Bus.saveBaud(servoId, idx);
    delay(100); // EEPROM settle — generous

    // Switch to target baud and verify
    dxl1Bus.setBaud(targetBaud);
    delay(20);
    bool verified = dxl1Bus.ping(servoId);

    if (verified) {
      Serial.println(F("OK"));
      Serial.println(F("[RESCUE] SUCCESS — servo responding at target baud."));
      Serial.println(F("[RESCUE] Set RESCUE_ENABLED 0, rebuild, and re-flash."));
      StatusLed::green();
      // Blink green rapidly to signal success
      for (int i = 0; i < 10; ++i) {
        StatusLed::green(); delay(150);
        StatusLed::off();   delay(150);
      }
    } else {
      Serial.println(F("wrote but ping at target baud failed — check wiring"));
      StatusLed::red();
    }
    return; // found the servo — don't try other bauds
  }

  Serial.println(F("[RESCUE] FAILED — servo not found at any baud."));
  Serial.println(F("  Check: ID correct? RS-485 wiring? Power?"));
  // Blink red slowly to signal failure
  StatusLed::red();
  for (int i = 0; i < 6; ++i) {
    StatusLed::red(); delay(500);
    StatusLed::off(); delay(500);
  }
#endif // RESCUE_ENABLED
}

static void onCCReceived(uint8_t channel, uint8_t cc, uint8_t value) {
  app.onMidiCC(channel, cc, value);
}
static void onAnyReceived(MidiMsgType type, uint8_t channel,
                           uint8_t byte1, uint8_t byte2, int16_t int14) {
  app.onMidiAny(type, channel, byte1, byte2, int14);
}

// ---------------------------------------------------------------------------
// Core 0 setup / loop
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Passthrough mode — Pico acts as transparent USB-CDC ↔ RS485 bridge.
//
// Dynamixel Wizard (or any tool) connects to the USB CDC COM port.
// The Pico mirrors whatever baud the host sets on the CDC port to Serial1,
// and forwards bytes in both directions with no parsing or timing overhead.
// The auto-direction RS485 adapter handles TX/RX switching automatically.
//
// Usage:
//   1. Set PASSTHROUGH_ENABLED 1 above, rebuild and flash.
//   2. Open Dynamixel Wizard, select the Pico's CDC COM port.
//   3. Wizard will find and communicate with servos directly.
//   4. When done, set PASSTHROUGH_ENABLED 0 and reflash normally.
// ---------------------------------------------------------------------------

#if PASSTHROUGH_ENABLED

static uint32_t _ptBaud = 0;

static void passthroughSetup() {
  // Minimal USB init — just bring up CDC, skip MIDI and the whole app stack
  Serial.begin(57600);          // initial CDC baud (Wizard will change it)
  unsigned long t = millis();
  while (!Serial && millis() - t < 2000) delay(10); // wait for CDC enumeration

  DXL_SERIAL.setTX(HW::DXL_TX_PIN);
  DXL_SERIAL.setRX(HW::DXL_RX_PIN);
  _ptBaud = 57600;
  DXL_SERIAL.begin(_ptBaud);

  StatusLed::begin();
  StatusLed::blue(); // blue = passthrough mode active
}

static void passthroughLoop() {
  // Track CDC baud changes — Wizard sets a new baud when scanning
  uint32_t hostBaud = Serial.baud();
  if (hostBaud > 0 && hostBaud != _ptBaud) {
    _ptBaud = hostBaud;
    DXL_SERIAL.begin(_ptBaud);
  }

  // USB CDC → RS485 (host/Wizard → servo)
  while (Serial.available()) {
    DXL_SERIAL.write((uint8_t)Serial.read());
  }

  // RS485 → USB CDC (servo → host/Wizard)
  while (DXL_SERIAL.available()) {
    Serial.write((uint8_t)DXL_SERIAL.read());
  }
}

#endif // PASSTHROUGH_ENABLED

// ---------------------------------------------------------------------------


#if defined(BOARD_ANIM_PICO2W)
// Boot splash: drawn straight on the 128x32 panel (the Servo-Tester splash goes through the 64-row pan canvas, which shows
// its dark lower half every other 1.5 s).  pct < 0 = no progress bar.  Also used by AnimWeb while it joins a network.
void bootStage(const char* what, int pct) {
  if (!appState.oledOk) return;
  auto& g = ui.gfx();
  g.clearDisplay(); g.setTextWrap(false); g.setTextColor(SSD1306_WHITE);
  g.setTextSize(2); g.setCursor(0, 0); g.print("Animation");
  g.setTextSize(1); g.setCursor(0, 17); g.printf("station  %.11s", what);
  if (pct >= 0) { g.drawRect(0, 27, 128, 5, SSD1306_WHITE); g.fillRect(0, 27, 128 * (pct > 100 ? 100 : pct) / 100, 5, SSD1306_WHITE); }
  g.display();
}
#endif

void setup() {
#if PASSTHROUGH_ENABLED
  passthroughSetup();
  return;
#endif
  // Status LED + Buzzer
  StatusLed::begin();
  Buzzer::begin();
  StatusLed::amber();

  // USB MIDI device must be first — also brings up CDC if CFG_TUD_CDC=1
#if defined(BOARD_ANIM_PICO2W)
  AnimDisk::init();                       // MSC interface (no media until 'disk on') must exist before the USB device enumerates
#endif
  midiEngine.setOnCC(onCCReceived);
  midiEngine.setOnAny(onAnyReceived);
  midiEngine.begin();
  { unsigned long t = millis();
    while (!midiEngine.isMounted() && millis() - t < 1500) delay(10); }

  // CDC serial — open early so boot messages appear even if I2C hangs later.
  Serial.begin(115200);

  // I2C bus recovery — clock SCL 9 times before Wire.begin() to free any
  // slave device that is holding SDA low from a previous failed transaction.
  // Without this, Wire.begin() on RP2040 can hang indefinitely if the OLED
  // or encoder was mid-transaction when the MCU was reset.
  pinMode(HW::OLED_SDA_PIN, INPUT_PULLUP);
  pinMode(HW::OLED_SCL_PIN, OUTPUT);
  for (int i = 0; i < 9; ++i) {
    digitalWrite(HW::OLED_SCL_PIN, HIGH); delayMicroseconds(5);
    digitalWrite(HW::OLED_SCL_PIN, LOW);  delayMicroseconds(5);
  }
  // STOP condition: SDA low → SDA high while SCL high
  pinMode(HW::OLED_SDA_PIN, OUTPUT);
  digitalWrite(HW::OLED_SDA_PIN, LOW);
  digitalWrite(HW::OLED_SCL_PIN, HIGH); delayMicroseconds(5);
  digitalWrite(HW::OLED_SDA_PIN, HIGH); delayMicroseconds(5);

  Wire.setSDA(HW::OLED_SDA_PIN);
  Wire.setSCL(HW::OLED_SCL_PIN);
  Wire.begin();
  Wire.setClock(HW::ENC_I2C_HZ);
  Serial.println(F("[BOOT] Wire init OK"));

#if defined(BOARD_PICO_GROVE)
  Wire1.setSDA(HW::ENC_SDA_PIN);
  Wire1.setSCL(HW::ENC_SCL_PIN);
  Wire1.begin();
  Wire1.setClock(HW::ENC_I2C_HZ);
#endif

  // OLED
  appState.oledOk = ui.begin();
#if defined(BOARD_ANIM_PICO2W)
  bootStage("starting", 10);
#else
  if (appState.oledOk) ui.splash("Servo Tester",
#if defined(BOARD_PICO_GROVE)
    "Pico+Grove"
#elif defined(BOARD_CUSTOM_RS485)
    "Pico+RS485"
#else
    "XIAO+RS485"
#endif
  );
#endif

  // Encoder
#if defined(ENCODER_GPIO)
  appState.encoderOk = encoder.begin();
  if (appState.encoderOk) encoder.setLedColor(0, 0x002000);
#elif defined(ENCODER_M5_8UNIT)
  appState.encoderOk = encoder.begin();
  if (appState.encoderOk) encoder.setLedColor(0, 0x002000);
#else
  appState.encoderOk = encoder.begin(HW::ENC_SDA_PIN, HW::ENC_SCL_PIN, HW::ENC_I2C_HZ);
  if (appState.encoderOk) encoder.setLedColor(0, 0x002000);
#endif

#if defined(BOARD_ANIM_PICO2W)
  bootStage("encoder", 25);
#endif
  // Servo UART(s)
  SERVO_SERIAL.setTX(HW::SERVO_TX_PIN);
  SERVO_SERIAL.setRX(HW::SERVO_RX_PIN);
  st3215Bus.begin(SERVO_SERIAL, HW::SERVO_BAUD);
#if defined(BOARD_ANIM_PICO2W)
  DXL_SERIAL.setTX(HW::DXL_TX_PIN);       // separate RS485 port on this board
  DXL_SERIAL.setRX(HW::DXL_RX_PIN);
#endif
  dxl1Bus.begin(DXL_SERIAL, 57142);   // DXL1 factory default: 2000000/(34+1) = 57142, NOT 57600
  dxl2Bus.begin(DXL_SERIAL, 57600);   // DXL2 factory default: true 57600
  rcpwmBus.begin(SERVO_SERIAL, 0);    // ignores both args — configures 6 PWM GPIO instead

#if defined(BOARD_ANIM_PICO2W)
  bootStage("USB host", 40);
#endif
  usbHost.begin(HW::USB_HOST_DP_PIN, HW::USB_HOST_DM_PIN);
#if !defined(BOARD_ANIM_PICO2W)
  persist.begin();       // LittleFS mount/format = flash erase: freezes core 1 (USB host) - the anim board does not use it
#endif
#if defined(BOARD_ANIM_PICO2W)
  bootStage("SD card, MIDI", 60);
  animStation.begin(appState.oledOk);   // PCA9685 + SD + TRS-MIDI in
#endif

  // Baud recovery — only runs when RESCUE_ENABLED 1 in rescueDxl1Baud() above
  rescueDxl1Baud(/*servoId=*/2, /*targetBaud=*/1000000UL);

#if defined(BOARD_ANIM_PICO2W)
  bootStage("servos", 85);
#else
  if (appState.oledOk) ui.splash("Starting...");
#endif
  app.begin();
#if defined(BOARD_ANIM_PICO2W)
  bootStage("ready", 100);
#endif

  Serial.print(F("[BOOT] oledOk="));    Serial.print(appState.oledOk    ? "YES" : "NO");
  Serial.print(F("  encoderOk="));      Serial.println(appState.encoderOk ? "YES" : "NO");
  if (HW::SERVO_DE_PIN >= 0) {
    Serial.print(F("[BOOT] SERVO_DE_PIN=")); Serial.println((int)HW::SERVO_DE_PIN);
  }

  cli.begin((IEncoder*)&encoder);

  StatusLed::green();
  Buzzer::beep(1800, 50);
  delay(400);
}

void loop() {
#if PASSTHROUGH_ENABLED
  passthroughLoop();
  return;
#endif
  app.tick();

#if defined(BOARD_ANIM_PICO2W)
  { uint32_t t0 = micros(); cli.poll(); animStation.latPart(AnimStation::LP_CLI, t0); }
#else
  cli.poll();
#endif

  if (appState.midi.active) StatusLed::amber();
  else                       StatusLed::green();
}

// ---------------------------------------------------------------------------
// Core 1 — USB host on the USB-A port (PIO-USB).  Real work only when ANIM_USB_HOST is
// defined (env anim_pico2w); otherwise these are empty.  See drivers/usb_host_engine.cpp.
// ---------------------------------------------------------------------------
// NOTE: the real cause of the earlier core-1 freezes was a 4.4 kB Panel on core 0's 4 kB stack overflowing into core 1's
// stack - keep large objects static/global.  Flash writers (LittleFS) are still not mounted on this board.
void setup1() {
  // Host stack comes up immediately (same order as the usb2midi project) so PIO-USB claims its fixed PIO state
  // machines / DMA channel before SerialPIO (TRS MIDI) or the SD driver on core 0 can take them.
  usbHostSetup1(HW::USB_HOST_DP_PIN);
}
void loop1()  { usbHost.beat = usbHost.beat + 1; usbHostLoop1(); }
