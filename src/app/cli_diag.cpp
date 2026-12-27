// Raw bus / hardware diagnostics, moved unchanged from the former single-letter serial commands.
// Reached through the CLI:  diag <name>.   Output goes to Serial.
#include <Arduino.h>
#include <Wire.h>
#include <hardware/uart.h>
#include <hardware/gpio.h>
#include <hardware/timer.h>
#include <hardware/structs/sio.h>
#include "../config.h"
#include "../app_state.h"
#include "../drivers/servo_bus.h"
#include "../drivers/dxl1_bus.h"
#include "../drivers/dxl2_bus.h"
#include "../drivers/iencoder.h"
#include "cli.h"

extern AppState appState;

void Cli::diag_dxl2Ping() {
    dxl2Bus.setBaud(57600);
    Serial.println(F("\n--- DXL2 raw ping ID=1 @ 57600 ---"));
    dxl2Bus.rawPingDump(1, Serial);
}

void Cli::diag_dxl2Broadcast() {
    dxl2Bus.setBaud(57600);
    Serial.println(F("\n--- DXL2 broadcast ping @ 57600 ---"));
    dxl2Bus.rawBroadcastDump(Serial);
}

void Cli::diag_dxl1Ping() {
    // DXL1 ping via the actual dxl1Bus driver — tests the full code path
    dxl1Bus.setBaud(57142);
    bool ok = dxl1Bus.ping(1);
    int mv = -1, tc = -1;
    if (ok) { dxl1Bus.readVoltage(1, mv); dxl1Bus.readTemperature(1, tc); }
    // All Serial prints AFTER servo comms
    Serial.println(F("\n--- DXL1Bus ping ID=1 @ 57142 ---"));
    Serial.print(F("ping(1) = "));
    Serial.println(ok ? F("OK") : F("FAIL (timeout or bad checksum)"));
    if (!ok) {
      Serial.println(F("  Tips:"));
      Serial.println(F("  - Check RS-485 wiring (A/B not swapped)"));
      Serial.println(F("  - Servo may be at a different baud -> use 'a' to scan all"));
      Serial.println(F("  - Use 'e' to test raw loopback (adapter RX path)"));
    } else {
      Serial.print(F("  Voltage: ")); Serial.print(mv); Serial.println(F(" mV"));
      Serial.print(F("  Temp:    ")); Serial.print(tc); Serial.println(F(" degC"));
    }
}

void Cli::diag_dxl1Raw() {
    // Raw byte loopback — bypasses dxl1Bus, confirms RS485 TX and RX path.
    // Manually asserts DE pin if wired (SERVO_DE_PIN >= 0).
    DXL_SERIAL.end();
    DXL_SERIAL.begin(57142);
    while (DXL_SERIAL.available()) DXL_SERIAL.read();

    constexpr int8_t dePin = HW::DXL_DE_PIN;
    if (dePin >= 0) { pinMode(dePin, OUTPUT); digitalWrite(dePin, HIGH); }

    uint8_t dxl1ping[] = {0xFF,0xFF,0x01,0x02,0x01,0xFB};
    for (uint8_t b : dxl1ping) DXL_SERIAL.write(b);
    DXL_SERIAL.flush();

    if (dePin >= 0) {
      // baud-derived guard before releasing DE
      uint32_t guardUs = (3UL * 10UL * 1000000UL) / 57142UL + 200UL;
      delayMicroseconds(guardUs);
      digitalWrite(dePin, LOW);
    }

    // Buffer capture with microsecond timestamps
    static const int EBUF = 32;
    uint8_t  eb[EBUF]; uint32_t et[EBUF]; int en = 0;
    unsigned long et0 = micros();
    while (micros() - et0 < 100000UL && en < EBUF) { // 100ms window
      if (DXL_SERIAL.available()) {
        eb[en] = DXL_SERIAL.read(); et[en] = micros() - et0; ++en;
      }
    }
    dxl1Bus.setBaud(57142); // restore driver ownership

    // All prints after capture
    Serial.println(F("\n--- Raw DXL1 ping ID=1 @ 57142 (adapter RX test) ---"));
    Serial.print(F("TX: "));
    for (uint8_t b : dxl1ping) { if (b < 0x10) Serial.print('0'); Serial.print(b, HEX); Serial.print(' '); }
    Serial.println();
    Serial.print(F("RX: "));
    for (int i = 0; i < en; ++i) {
      Serial.print('['); Serial.print(et[i]); Serial.print(F("us] "));
      if (eb[i] < 0x10) Serial.print('0'); Serial.print(eb[i], HEX); Serial.print(' ');
    }
    if (!en) Serial.println(F("(nothing)"));
    else { Serial.println(); Serial.print(F("Total: ")); Serial.println(en); }
    Serial.println(F("Expected (no echo adapter): FF FF 01 02 00 FC"));
    Serial.println(F("Expected (echo adapter):    FF FF 01 02 01 FB  FF FF 01 02 00 FC"));
}

void Cli::diag_dxl2AllBauds() {
    // Scan all DXL2 baud rates — setBaud() and capture BEFORE any header print
    Serial.println(F("\n--- DXL2 raw ping ID=1 on ALL baud rates ---"));
    uint32_t bauds[] = {9600, 57142, 57600, 100000, 115200, 117647, 1000000};
    for (uint32_t baud : bauds) {
      dxl2Bus.setBaud(baud);
      // Print baud label then immediately capture — rawPingDump() buffers
      // internally so no USB print happens inside the receive window.
      Serial.print(F("  @ ")); Serial.print(baud); Serial.print(F(": "));
      Serial.flush(); // drain CDC TX so print arrives before capture starts
      dxl2Bus.rawPingDump(1, Serial);
    }
    dxl2Bus.setBaud(57600);
}

void Cli::diag_dxl2Wizard() {
    // Send the EXACT Wizard ping packet at 1Mbaud — hardcoded, no CRC computation.
    // FF FF FD 00 01 03 00 01 19 4E  (Wizard-verified CRC)
    dxl2Bus.setBaud(1000000);
    delay(10);
    while (DXL_SERIAL.available()) DXL_SERIAL.read(); // drain

    const uint8_t wizPing[] = {0xFF,0xFF,0xFD,0x00,0x01,0x03,0x00,0x01,0x19,0x4E};
    {
      constexpr int8_t dePin = HW::DXL_DE_PIN;
      if (dePin >= 0) { pinMode(dePin, OUTPUT); digitalWrite(dePin, HIGH); }
      for (uint8_t b : wizPing) DXL_SERIAL.write(b);
      DXL_SERIAL.flush();
      if (dePin >= 0) {
        uint32_t guardUs = (3UL * 10UL * 1000000UL) / 1000000UL + 200UL;
        delayMicroseconds(guardUs);
        digitalWrite(dePin, LOW);
      }
      delayMicroseconds(500);
    }

    // Buffer capture — all Serial.print AFTER
    static const int WBUF = 64;
    uint8_t  wb[WBUF]; uint32_t wt[WBUF]; int wn = 0;
    unsigned long wt0 = micros();
    while (micros() - wt0 < 5000 && wn < WBUF) {
      if (DXL_SERIAL.available()) { wb[wn] = DXL_SERIAL.read(); wt[wn] = micros() - wt0; ++wn; }
    }

    Serial.println(F("\n--- Wizard-exact ping @ 1Mbaud: FF FF FD 00 01 03 00 01 19 4E ---"));
    Serial.print(F("TX: "));
    for (uint8_t b : wizPing) { if (b < 0x10) Serial.print('0'); Serial.print(b, HEX); Serial.print(' '); }
    Serial.println();
    Serial.print(F("RX: "));
    for (int i = 0; i < wn; ++i) {
      Serial.print('['); Serial.print(wt[i]); Serial.print(F("us] "));
      if (wb[i] < 0x10) Serial.print('0'); Serial.print(wb[i], HEX); Serial.print(' ');
    }
    if (wn == 0) Serial.print(F("(nothing)"));
    Serial.println();
    Serial.print(F("Total: ")); Serial.print(wn); Serial.println(F(" bytes"));
    Serial.println(F("Expected: 14 bytes starting FF FF FD 00 01 07 00 55 ..."));
}

void Cli::diag_deLoopback() {
    // DE-pin loopback diagnostic for wired RS485 boards.
    // Step 1: confirm DE pin value can be read back (GPIO sanity)
    // Step 2: send one byte WITH DE asserted, check RX path
    // Step 3: send one byte WITHOUT DE, check nothing arrives (loopback absent)
    Serial.println(F("\n--- DE-pin / RS485 loopback diagnostic ---"));
    constexpr int8_t dePin = HW::DXL_DE_PIN;
    if (dePin < 0) {
      Serial.println(F("SERVO_DE_PIN = -1 (auto-direction build) — DE test not applicable"));
    } else {
    Serial.print(F("SERVO_DE_PIN = ")); Serial.println((int)dePin);

    // Configure
    pinMode(dePin, OUTPUT);
    DXL_SERIAL.end();
    DXL_SERIAL.begin(57600);
    while (DXL_SERIAL.available()) DXL_SERIAL.read();

    // --- Test A: DE HIGH (TX mode) — send 0xAA, expect echo on RX ---
    digitalWrite(dePin, HIGH);
    delayMicroseconds(50);
    DXL_SERIAL.write((uint8_t)0xAA);
    DXL_SERIAL.flush();
    delayMicroseconds(500);
    digitalWrite(dePin, LOW);

    // Buffer capture
    uint8_t rxA[8]; uint32_t tA[8]; int nA = 0;
    unsigned long t0A = micros();
    while (micros() - t0A < 3000 && nA < 8) {
      if (DXL_SERIAL.available()) { rxA[nA] = DXL_SERIAL.read(); tA[nA] = micros()-t0A; ++nA; }
    }
    Serial.print(F("A) DE=HIGH, TX 0xAA: RX bytes: "));
    if (!nA) { Serial.println(F("(none) <- DE not enabling TX, or RX wiring broken")); }
    else { for(int i=0;i<nA;i++){Serial.print(rxA[i],HEX);Serial.print(' ');} Serial.println(); }

    // --- Test B: DE LOW (RX mode) — send 0x55, expect nothing ---
    while (DXL_SERIAL.available()) DXL_SERIAL.read();
    digitalWrite(dePin, LOW);
    DXL_SERIAL.write((uint8_t)0x55);
    DXL_SERIAL.flush();
    delayMicroseconds(500);

    uint8_t rxB[8]; int nB = 0;
    unsigned long t0B = micros();
    while (micros() - t0B < 3000 && nB < 8) {
      if (DXL_SERIAL.available()) { rxB[nB++] = DXL_SERIAL.read(); }
    }
    Serial.print(F("B) DE=LOW,  TX 0x55: RX bytes: "));
    if (!nB) { Serial.println(F("(none) <- correct: DE low blocks TX")); }
    else { for(int i=0;i<nB;i++){Serial.print(rxB[i],HEX);Serial.print(' ');} Serial.println(F("<- unexpected echo?")); }

    Serial.println(F("Expected: A=AA (echo), B=none. If A=none: check GP2->DE wiring or DE polarity."));
      dxl1Bus.setBaud(57142); // restore
    } // end dePin >= 0
}

void Cli::diag_i2cScan() {
    // I2C bus scan — shows every address that acknowledges on Wire (GP4/GP5)
    // Use this to find the actual OLED address when oledOk=NO
    Serial.println(F("\n--- I2C scan on Wire ---"));
    int found = 0;
    for (uint8_t addr = 1; addr < 127; ++addr) {
      Wire.beginTransmission(addr);
      if (Wire.endTransmission() == 0) {
        Serial.print(F("  0x"));
        if (addr < 0x10) Serial.print('0');
        Serial.println(addr, HEX);
        ++found;
      }
    }
    if (!found) Serial.println(F("  (nothing found)"));
    Serial.print(F("Total: ")); Serial.print(found); Serial.println(F(" device(s)"));
    Serial.println(F("Expected: 0x3C=OLED, 0x40=encoder"));
}

// ---------------------------------------------------------------------------------------------------------------
// ST3215 wiring probe.  Sends a PING with the buffer's EN pin driven in BOTH polarities and prints every byte
// that comes back with its delay after the end of the request.  A healthy bus shows  FF FF <id> 02 00 <chk>
// (about 6 bytes, starting 10-300 us after the request).
//   normal polarity answers  -> EN high = TX is right, the fault is elsewhere (id / baud / power)
//   only inverted answers    -> the EN polarity in config.h (SERVO_DE_PIN logic) is the wrong way round
//   nothing at all           -> check servo power (6-12 V), the data wire, ID and baud ('st autobaud')
//   garbage / partial bytes  -> timing or level problem
// ---------------------------------------------------------------------------------------------------------------
void Cli::diag_stRaw(uint8_t id) {
#if defined(BOARD_ANIM_PICO2W)
  const int en = HW::SERVO_DE_PIN;
  const uint32_t baud = st3215Bus.currentBaud();
  Serial.printf("\n--- ST3215 raw probe: id %u, %lu baud, UART1 TX GP%u / RX GP%u, EN GP%d ---\n", id, (unsigned long)baud, HW::SERVO_TX_PIN, HW::SERVO_RX_PIN, en);
  digitalWrite(en, LOW); delay(2);
  Serial.printf("idle level of RX (EN low, RX buffer on): %s\n", digitalRead(HW::SERVO_RX_PIN) ? "HIGH (bus pulled up / servo present)" : "LOW  (bus held low or floating: check servo power, data wire, ground)");
  uint8_t pk[6] = { 0xFF, 0xFF, id, 0x02, 0x01, 0 };
  pk[5] = (uint8_t)~(id + 0x02 + 0x01);
  for (int pol = 0; pol < 2; ++pol) {
    const int txLevel = pol == 0 ? HIGH : LOW;
    while (SERVO_SERIAL.read() != -1) {}
    digitalWrite(en, !txLevel); delay(1);
    uint8_t buf[40]; uint32_t at[40]; int n = 0;
    digitalWrite(en, txLevel);
    SERVO_SERIAL.write(pk, sizeof pk);
    noInterrupts();
    SERVO_SERIAL.flush();
    digitalWrite(en, !txLevel);
    uint32_t t0 = micros();
    interrupts();
    while (micros() - t0 < 4000 && n < 40) {
      int c = SERVO_SERIAL.read();
      if (c >= 0) { buf[n] = (uint8_t)c; at[n++] = micros() - t0; }
    }
    Serial.printf("EN %s = TX: %d byte(s)", pol == 0 ? "HIGH (as built)" : "LOW  (inverted)", n);
    for (int i = 0; i < n; ++i) Serial.printf(" %02X", buf[i]);
    if (n) Serial.printf("   first at +%lu us", (unsigned long)at[0]);
    Serial.println();
  }
  digitalWrite(en, LOW);
  Serial.println(F("(a valid reply is FF FF id 02 00 chk. See 'help st' for how to read this.)"));
#else
  (void)id; Serial.println(F("(animation board only)"));
#endif
}

// Receive side only, nothing is sent on the bus: 1) UART in internal loopback, 2) watch the RX pin while someone pulls the signal wire low.
void Cli::diag_stRx() {
#if defined(BOARD_ANIM_PICO2W)
  while (SERVO_SERIAL.read() != -1) {}
  digitalWrite(HW::SERVO_DE_PIN, HIGH); delayMicroseconds(50); int enH = gpio_get(HW::SERVO_DE_PIN);   // real level on the pin, not the value we wrote
  digitalWrite(HW::SERVO_DE_PIN, LOW);  delayMicroseconds(50); int enL = gpio_get(HW::SERVO_DE_PIN);   // stays low: buffer in receive; what the UART sends below stays off the bus
  Serial.printf("0) direction pin GP%d: send -> %s, receive -> %s: %s\n", (int)HW::SERVO_DE_PIN, enH ? "HIGH" : "LOW", enL ? "HIGH" : "LOW", enH && !enL ? "OK" : "FAILED (stuck)");
  hw_set_bits(&uart_get_hw(uart1)->cr, UART_UARTCR_LBE_BITS);
  const uint8_t t[4] = {0x55, 0xA3, 0x00, 0xFF}; uint8_t r[4] = {0}; int n = 0;
  SERVO_SERIAL.write(t, 4); SERVO_SERIAL.flush();
  uint32_t t0 = millis(); while (millis() - t0 < 10) { int c = SERVO_SERIAL.read(); if (c >= 0 && n < 4) r[n++] = (uint8_t)c; }
  hw_clear_bits(&uart_get_hw(uart1)->cr, UART_UARTCR_LBE_BITS);
  Serial.printf("1) UART receiver (internal loopback): %s\n", n == 4 && !memcmp(t, r, 4) ? "OK" : "FAILED");
  Serial.printf("   GP%u function %d (UART = %d)\n", HW::SERVO_RX_PIN, (int)gpio_get_function(HW::SERVO_RX_PIN), (int)GPIO_FUNC_UART);
  Serial.printf("2) 15 s: connect the signal pin of the ST port to GND through 1k and HOLD it about 5 s (servos unplugged) ...\n");
  uint32_t low = 0, edges = 0, all = 0, since = 0, longest = 0; bool last = gpio_get(HW::SERVO_RX_PIN);
  for (t0 = millis(); millis() - t0 < 15000;) { bool v = gpio_get(HW::SERVO_RX_PIN); ++all; if (!v) ++low; if (v != last) { ++edges; last = v; since = micros(); } if (!v && edges && micros() - since > longest) longest = micros() - since; if ((all & 1023) == 0 && keyPressed()) break; }
  while (SERVO_SERIAL.read() != -1) {}
  Serial.printf("   RX pin: %lu change(s), longest low %lu ms, low %lu%% of the time -> %s\n", (unsigned long)edges, (unsigned long)(longest / 1000), (unsigned long)(all ? (uint64_t)low * 100 / all : 0), edges ? "the signal reaches the Pico" : "nothing reaches the Pico");
#else
  Serial.println(F("(animation board only)"));
#endif
}

#if defined(BOARD_ANIM_PICO2W)
// Runs from RAM with interrupts off: releases the bus after the last bit and samples the RX pin as fast as the loop goes.  Returns the time taken in us.
static uint8_t s_cap[2400];
static uint32_t __not_in_flash_func(captureRx)(uint32_t enMask, uint32_t rxPin, uint32_t samples) {
  while (uart_get_hw(uart1)->fr & UART_UARTFR_BUSY_BITS) {}
  sio_hw->gpio_clr = enMask;
  uint32_t t0 = timer_hw->timerawl;
  for (uint32_t i = 0; i < samples; ++i) s_cap[i] = (uint8_t)((sio_hw->gpio_in >> rxPin) & 1u);
  return timer_hw->timerawl - t0;
}
#endif

// One ping (or a position read) per call: the answer as a list of levels with their length in us, and what a software UART makes of it.
void Cli::diag_stCapture(uint8_t id, bool readPos) {
#if defined(BOARD_ANIM_PICO2W)
  uint8_t pk[8] = { 0xFF, 0xFF, id, 0x02, 0x01, 0, 0, 0 }; int len = 6;
  if (readPos) { pk[3] = 4; pk[4] = 2; pk[5] = 56; pk[6] = 2; len = 8; }
  uint8_t sum = 0; for (int i = 2; i < len - 1; ++i) sum += pk[i];
  pk[len - 1] = (uint8_t)~sum;
  while (SERVO_SERIAL.read() != -1) {}
  digitalWrite(HW::SERVO_DE_PIN, HIGH);
  SERVO_SERIAL.write(pk, len);
  noInterrupts(); uint32_t us = captureRx(1u << HW::SERVO_DE_PIN, HW::SERVO_RX_PIN, sizeof s_cap); interrupts();
  uint8_t b[16]; int nb = 0, c; delay(2); while ((c = SERVO_SERIAL.read()) >= 0 && nb < 16) b[nb++] = (uint8_t)c;
  const float dt = (float)us / sizeof s_cap;
  Serial.printf("id %u %s, %.2f us/sample, %lu us:", id, readPos ? "read" : "ping", dt, (unsigned long)us);
  uint32_t from = 0; int runs = 0;
  for (uint32_t i = 1; i <= sizeof s_cap; ++i) if (i == sizeof s_cap || s_cap[i] != s_cap[from]) { if (runs++ < 60) Serial.printf(" %c%.1f", s_cap[from] ? 'H' : 'L', (i - from) * dt); from = i; }
  Serial.print("\n   from the samples:");
  const float bit = 1e6f / st3215Bus.currentBaud() / dt;
  for (uint32_t i = 1; i < sizeof s_cap; ++i) if (s_cap[i - 1] && !s_cap[i]) {
    if (i + 9.5f * bit >= sizeof s_cap) break;
    uint8_t v = 0; for (int k = 0; k < 8; ++k) v |= s_cap[(uint32_t)(i + (1.5f + k) * bit)] << k;
    bool stop = s_cap[(uint32_t)(i + 9.5f * bit)];
    Serial.printf(" %02X%s", v, stop ? "" : "(no stop bit)"); i += (uint32_t)(9.4f * bit);
  }
  Serial.print("   UART:"); for (int i = 0; i < nb; ++i) Serial.printf(" %02X", b[i]);
  Serial.println(nb ? "" : " nothing");
#else
  (void)id; (void)readPos;
#endif
}

// Do the servos become readable at a lower speed?  Nothing is stored; the bus ends at the station's running speed.
void Cli::diag_stSpeed() {
#if defined(BOARD_ANIM_PICO2W)
  const int idx[4] = {0, 1, 2, 4};                          // 1M, 500k, 250k, 115200
  for (int k = 0; k < 4; ++k) {
    st3215Bus.switchAllBaudTemp(idx[k]);
    Serial.printf("%7lu baud:", (unsigned long)st3215Bus.currentBaud());
    for (int id = 1; id <= 6; ++id) {
      int ok = 0, pos = -1; for (int i = 0; i < 20; ++i) { int p = st3215Bus.readPosition((uint8_t)id); if (p >= 0) { ++ok; pos = p; } }
      Serial.printf("  id%d %d/20", id, ok); if (ok) Serial.printf(" pos %d", pos);
    }
    Serial.println();
  }
  st3215Bus.switchAllBaudTemp(HW::SERVO_RUN_BAUD_IDX);
  Serial.printf("bus back at %lu baud\n", (unsigned long)st3215Bus.currentBaud());
#endif
}

// What the RX pin does right after a ping: level changes with their times, next to the bytes the UART made of them.  No servo is moved.
void Cli::diag_stScope(uint8_t id) {
#if defined(BOARD_ANIM_PICO2W)
  const int en = HW::SERVO_DE_PIN, rx = HW::SERVO_RX_PIN; constexpr int ME = 64;
  static uint16_t at[ME]; int withEdges = 0, withBytes = 0, shown = 0;
  uint8_t pk[6] = { 0xFF, 0xFF, id, 0x02, 0x01, (uint8_t)~(id + 0x02 + 0x01) };
  for (int k = 0; k < 50; ++k) {
    while (SERVO_SERIAL.read() != -1) {}
    digitalWrite(en, HIGH);
    SERVO_SERIAL.write(pk, sizeof pk);
    noInterrupts();
    SERVO_SERIAL.flush(); digitalWrite(en, LOW);
    uint32_t t0 = micros(), t; int n = 0; bool first = gpio_get(rx), last = first;
    while ((t = micros() - t0) < 2000) { bool v = gpio_get(rx); if (v != last) { last = v; if (n < ME) at[n++] = (uint16_t)t; } }
    interrupts();
    uint8_t b[16]; int nb = 0, c; while ((c = SERVO_SERIAL.read()) >= 0 && nb < 16) b[nb++] = (uint8_t)c;
    if (n) ++withEdges; if (nb) ++withBytes;
    if (k == 0 || (n && shown < 3)) {
      if (n) ++shown;
      Serial.printf("ping %d: starts %s, %d change(s) at us:", k + 1, first ? "HIGH" : "LOW", n);
      for (int i = 0; i < n && i < 24; ++i) Serial.printf(" %u", at[i]);
      Serial.printf("  | %d byte(s):", nb); for (int i = 0; i < nb; ++i) Serial.printf(" %02X", b[i]);
      Serial.println();
    }
    delay(5);
  }
  Serial.printf("id %u, %lu baud, 50 pings: activity on the RX pin after %d, bytes received after %d\n", id, (unsigned long)st3215Bus.currentBaud(), withEdges, withBytes);
#else
  (void)id; Serial.println(F("(animation board only)"));
#endif
}

// 500 pings, 10 ms apart, for a scope or logic analyser on the bus / EN pin.
void Cli::diag_stTx(uint8_t id) {
  Serial.printf("sending 500 pings to id %u (5 s) - probe the bus and EN (GP%d)\n", id, (int)HW::SERVO_DE_PIN);
  int ok = 0;
  for (int i = 0; i < 500; ++i) { if (st3215Bus.ping(id)) ++ok; delay(10); if (keyPressed()) break; }
  Serial.printf("%d answered\n", ok);
}

// Pings ids lo..hi at every baud rate in the table.
void Cli::diag_stAutobaud(int lo, int hi) {
  if (lo < 0) lo = 0; if (hi > 253) hi = 253;
  uint32_t keep = st3215Bus.currentBaud(); int found = 0;
  for (int b = 0; b < BAUD_TABLE_COUNT; ++b) {
    st3215Bus.setBaud(BAUD_TABLE[b]);
    Serial.printf("%8lu baud:", (unsigned long)BAUD_TABLE[b]);
    int here = 0;
    for (int id = lo; id <= hi; ++id) { if (st3215Bus.ping((uint8_t)id)) { Serial.printf(" %d", id); ++here; ++found; } }
    Serial.println(here ? "" : " -");
    if (keyPressed()) { Serial.println(F("(aborted)")); break; }
  }
  st3215Bus.setBaud(keep);
  Serial.printf("%d answer(s); bus restored to %lu baud\n", found, (unsigned long)keep);
}

void Cli::diag_encoder(IEncoder* encoder) {
  (void)encoder;
    // Encoder / input diagnostic: prints the raw pin levels whenever they change, for 10 s.
    // Turn the knob and press it; A/B should toggle, SW should read 0 while pressed.
    Serial.println(F("\n--- input diagnostic, 10 s: turn and press the encoder ---"));
#if defined(ENCODER_GPIO)
    Serial.print(F("pins A=GP")); Serial.print(HW::ENC_A_PIN);
    Serial.print(F(" B=GP"));     Serial.print(HW::ENC_B_PIN);
    Serial.print(F(" SW=GP"));    Serial.println(HW::ENC_SW_PIN);
    int last = -1; long steps = 0; unsigned long t0 = millis();
    while (millis() - t0 < 10000UL) {
      int v = (digitalRead(HW::ENC_A_PIN) << 2) | (digitalRead(HW::ENC_B_PIN) << 1) | digitalRead(HW::ENC_SW_PIN);
      encoder->update();
      steps += encoder->readSteps();
      if (v != last || encoder->wasShortPressed() || encoder->wasLongPressed()) {
        last = v;
        Serial.print(F("A=")); Serial.print((v >> 2) & 1);
        Serial.print(F(" B=")); Serial.print((v >> 1) & 1);
        Serial.print(F(" SW=")); Serial.print(v & 1);
        Serial.print(F("  steps=")); Serial.println(steps);
      }
      delay(2);
    }
    encoder->clearEvents();
    Serial.println(F("--- done ---"));
#else
    Serial.println(F("(GPIO encoder not built in)"));
#endif
}

void Cli::diag_sc09MaxLimit() {
    // SC09 max-angle-limit write diagnostic.
    // Uses the app's currently active servo ID and baud — NOT a hardcoded
    // ID=1, since the bus may not be at the right baud or the active servo
    // may have a different ID. This avoids talking into the void.
    Serial.println(F("\n--- SC09 max-limit write diagnostic ---"));

    if (appState.servoCount == 0 || appState.activeIndex < 0 ||
        appState.activeIndex >= appState.servoCount) {
      Serial.println(F("No active servo selected in the app — select one first."));
    } else {
      uint8_t id = appState.ids[appState.activeIndex];
      Serial.print(F("Using active servo ID=")); Serial.println(id);
      Serial.print(F("Current scanBaudIndex=")); Serial.println(appState.scanBaudIndex);

      bool wasScs = st3215Bus.getScsMode();
      st3215Bus.setScsMode(true);
      // Ensure the bus is actually at the servo's current baud —
      // setScsMode() only changes byte order, NOT the UART baud rate.
      st3215Bus.setBaud(BAUD_TABLE[appState.scanBaudIndex]);
      delay(20);

      uint8_t dId; int dMin, dMax, dTorq, dOfs, dMode, dBaud;

      Serial.println(F("Step 0: ping to confirm servo responds at this baud"));
      bool pingOk = st3215Bus.ping(id);
      Serial.print(F("  ping=")); Serial.println(pingOk ? "OK" : "FAILED");

      if (!pingOk) {
        Serial.println(F("Ping failed — servo not responding at current baud."));
        Serial.println(F("Check Flash Diag / Select Servo screen to confirm baud."));
      } else {
        Serial.println(F("Step 0b: check lock register BEFORE unlock"));
        int lockBefore = st3215Bus.rawReadByte(id, 48);
        Serial.print(F("  reg48 (lock) before unlock = ")); Serial.println(lockBefore);

        Serial.println(F("Step 0c: manually unlock and verify"));
        int unlockResult = st3215Bus.rawWriteByte(id, 48, 0);
        Serial.print(F("  writeByte(48,0) returned: ")); Serial.println(unlockResult);
        delay(20);
        int lockAfterUnlock = st3215Bus.rawReadByte(id, 48);
        Serial.print(F("  reg48 (lock) after unlock = ")); Serial.println(lockAfterUnlock);

        Serial.println(F("Step 1: read current min/max"));
        bool ok1 = st3215Bus.loadConfig(id, dId, dMin, dMax, dTorq, dOfs, dMode, dBaud);
        Serial.print(F("  ok=")); Serial.print(ok1);
        Serial.print(F("  min=")); Serial.print(dMin);
        Serial.print(F("  max=")); Serial.println(dMax);

        Serial.println(F("Step 2: read current actual position"));
        int curPos = st3215Bus.readPosition(id);
        Serial.print(F("  position=")); Serial.println(curPos);

        Serial.println(F("Step 3: write min=100, max=900 (via saveMinMax/writeWord)"));
        bool okWrite = st3215Bus.saveMinMax(id, 100, 900);
        Serial.print(F("  saveMinMax() returned: ")); Serial.println(okWrite ? "true" : "false");

        delay(50);

        Serial.println(F("Step 3b: re-unlock and write max via RAW byte writes (bypass writeWord)"));
        st3215Bus.rawWriteByte(id, 48, 0); // unlock
        delay(20);
        // End=1 (SCS big-endian): DataL=900>>8=3 goes to reg11, DataH=900&0xFF=132 goes to reg12
        int w11 = st3215Bus.rawWriteByte(id, 11, 3);
        delay(10);
        int verify11early = st3215Bus.rawReadByte(id, 11);
        Serial.print(F("  reg11 immediately after writing it = ")); Serial.println(verify11early);
        int w12 = st3215Bus.rawWriteByte(id, 12, 132);
        delay(10);
        st3215Bus.rawWriteByte(id, 48, 1); // relock
        delay(20);
        Serial.print(F("  write reg11=3 returned: ")); Serial.println(w11);
        Serial.print(F("  write reg12=132 returned: ")); Serial.println(w12);
        int verify11 = st3215Bus.rawReadByte(id, 11);
        int verify12 = st3215Bus.rawReadByte(id, 12);
        Serial.print(F("  readback reg11=")); Serial.print(verify11);
        Serial.print(F("  reg12=")); Serial.println(verify12);

        Serial.println(F("Step 4: read back min/max immediately after write"));
        bool ok2 = st3215Bus.loadConfig(id, dId, dMin, dMax, dTorq, dOfs, dMode, dBaud);
        Serial.print(F("  ok=")); Serial.print(ok2);
        Serial.print(F("  min=")); Serial.print(dMin);
        Serial.print(F("  max=")); Serial.println(dMax);

        Serial.println(F("Step 5: raw register read (bypass readWord helper)"));
        int rawMinL = st3215Bus.rawReadByte(id, 9);
        int rawMinH = st3215Bus.rawReadByte(id, 10);
        int rawMaxL = st3215Bus.rawReadByte(id, 11);
        int rawMaxH = st3215Bus.rawReadByte(id, 12);
        Serial.print(F("  reg9 (minL)=")); Serial.print(rawMinL);
        Serial.print(F("  reg10(minH)=")); Serial.print(rawMinH);
        Serial.print(F("  reg11(maxL)=")); Serial.print(rawMaxL);
        Serial.print(F("  reg12(maxH)=")); Serial.println(rawMaxH);

        Serial.println(F("Step 6: read lock register (should be 1=locked after save)"));
        int lockVal = st3215Bus.rawReadByte(id, 48);
        Serial.print(F("  reg48 (lock)=")); Serial.println(lockVal);
      }

      st3215Bus.setScsMode(wasScs);
    }
    Serial.println(F("--- diagnostic complete ---"));
}
