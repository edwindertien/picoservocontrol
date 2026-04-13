// =============================================================================
//  main.cpp  —  Step 2: 8Angle pots -> 8Servo  (1:1 direct mapping)
//
//  Wiring:
//    GP6  SDA  ->  8Angle  (I2C1, addr 0x43)
//    GP7  SCL  ->  8Angle
//    GP8  SDA  ->  8Servo  (I2C0, addr 0x25)
//    GP9  SCL  ->  8Servo
//
//  Comment out #define DEBUG to disable all serial output.
//  Without DEBUG the device runs standalone with no USB connection needed.
// =============================================================================

#include <Arduino.h>
#include <Wire.h>
#include "M5Angle8.h"
#include "M5Servo8.h"

//#define DEBUG

#ifdef DEBUG
  #define DBG_BEGIN(baud)   Serial.begin(baud); while (!Serial) delay(10)
  #define DBG_PRINT(...)    Serial.print(__VA_ARGS__)
  #define DBG_PRINTLN(...)  Serial.println(__VA_ARGS__)
  #define DBG_PRINTF(...)   Serial.printf(__VA_ARGS__)
#else
  #define DBG_BEGIN(baud)
  #define DBG_PRINT(...)
  #define DBG_PRINTLN(...)
  #define DBG_PRINTF(...)
#endif

// ---- Pins ------------------------------------------------------------------
constexpr uint8_t  ANGLE_SDA = 6;
constexpr uint8_t  ANGLE_SCL = 7;
constexpr uint8_t  SERVO_SDA = 8;
constexpr uint8_t  SERVO_SCL = 9;
constexpr uint32_t I2C_FREQ  = 400000;

// ---- Devices ---------------------------------------------------------------
M5Angle8  pots(M5Angle8::DEFAULT_ADDR, &Wire1);
M5Servo8  servos(M5Servo8::DEFAULT_ADDR, &Wire);

// ---- State -----------------------------------------------------------------
uint16_t lastPot[8]   = { 9999, 9999, 9999, 9999, 9999, 9999, 9999, 9999 };
uint8_t  lastAngle[8] = {  255,  255,  255,  255,  255,  255,  255,  255 };

constexpr uint16_t DEADBAND = 20;
constexpr uint32_t LOOP_MS  = 20;

static inline uint8_t potToAngle(uint16_t pot12) {
    return (uint8_t)((uint32_t)pot12 * 180UL / 4095UL);
}

// ---- setup -----------------------------------------------------------------
void setup() {
    DBG_BEGIN(115200);
    DBG_PRINTLN("\n=== 8Angle -> 8Servo (1:1) ===");
    delay(500); // wait for powerup
    // I2C1 — 8Angle
    Wire1.setSDA(ANGLE_SDA);
    Wire1.setSCL(ANGLE_SCL);
    Wire1.begin();
    Wire1.setClock(I2C_FREQ);

    if (!pots.begin()) {
        DBG_PRINTLN("ERROR: 8Angle not found on Wire1.");
        while (true) delay(1000);
    }
    DBG_PRINTF("8Angle OK  (fw v%u)\n", pots.firmwareVersion());
    pots.setAllLEDs(0, 0, 80, 20);

    // I2C0 — 8Servo
    Wire.setSDA(SERVO_SDA);
    Wire.setSCL(SERVO_SCL);
    Wire.begin();
    Wire.setClock(I2C_FREQ);

    if (!servos.begin()) {
        DBG_PRINTLN("ERROR: 8Servo not found on Wire.");
        while (true) delay(1000);
    }
    DBG_PRINTF("8Servo OK  (fw v%u)\n", servos.getFirmwareVersion());
    servos.setAllAngles(90);

    DBG_PRINTLN("Running:");
}

// ---- loop ------------------------------------------------------------------
void loop() {
    static uint32_t nextTick = 0;
    uint32_t now = millis();
    if (now < nextTick) return;
    nextTick = now + LOOP_MS;

    uint16_t potVal[8];
    if (!pots.readAll12(potVal)) {
        DBG_PRINTLN("WARN: angle read failed");
        return;
    }

    bool anyChange = false;
    for (uint8_t ch = 0; ch < 8; ch++) {
        uint16_t diff = (potVal[ch] > lastPot[ch])
                        ? potVal[ch] - lastPot[ch]
                        : lastPot[ch] - potVal[ch];
        if (diff < DEADBAND) continue;

        lastPot[ch] = potVal[ch];
        pots.setLEDfromValue(ch, potVal[ch]);

        uint8_t angle = potToAngle(potVal[ch]);
        if (angle != lastAngle[ch]) {
            lastAngle[ch] = angle;
            servos.setServoAngle(ch, angle);
        }
        anyChange = true;
    }

    if (anyChange) {
        DBG_PRINTF("P: %4u %4u %4u %4u %4u %4u %4u %4u  "
                   "A: %3u %3u %3u %3u %3u %3u %3u %3u\n",
            potVal[0],    potVal[1],    potVal[2],    potVal[3],
            potVal[4],    potVal[5],    potVal[6],    potVal[7],
            lastAngle[0], lastAngle[1], lastAngle[2], lastAngle[3],
            lastAngle[4], lastAngle[5], lastAngle[6], lastAngle[7]);
    }
}