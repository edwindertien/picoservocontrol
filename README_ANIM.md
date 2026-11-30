# Animation station on the Pico 2 W board — firmware status

Built on the picoST3215DXL tester. New env: `pio run -e anim_pico2w -t upload`.
Home menu → **Animation**. The tester menus (scan, live control, config…) are unchanged.

**Status: written and unit-tested on a PC, NOT yet run on the board.** The file codecs and the record/play engine
pass `test/host_test.cpp` (`g++ -std=c++17 -Isrc/anim test/host_test.cpp src/anim/anim_take.cpp src/anim/anim_engine.cpp`);
the hardware parts (SD, PCA9685, OLED screens, encoder, TRS MIDI) have only been syntax-checked against stubs.

## Pin map (from the KiCad board)
| Function | Pins |
|---|---|
| OLED 128×32 (I2C0) | GP4 SDA, GP5 SCL, 0x3C |
| PCA9685 (I2C1) | GP18 SDA, GP19 SCL, /OE GP21, 0x40 |
| SD card (SPI1) | GP10 SCK, GP11 MOSI, GP12 MISO, GP15 CS |
| Encoder | GP26 A, GP27 B, GP28 push |
| TRS MIDI in | GP3 (PIO UART, 31250 baud) |
| ST3215 port | UART1 GP8 TX / GP9 RX, EN GP20 |
| RS485 / Dynamixel | UART0 GP0 TX / GP1 RX, DE GP2 |
| AX / DXL-TTL | GP16 TX / GP17 RX, EN GP22 — **not used by the firmware yet** (GP16/17 are UART0 pins too, so it needs a PIO UART) |
| USB-A host | GP6 D+, GP7 D− (env `anim_pico2w_host`, untested) |

## Using it
* **File list**: turn = move, click = open, `<new take>` = empty take (TAKE01, TAKE02…), long press = back to Home.
* **Take screen** — top line: name, state, position/length. Second row: per channel R = armed, S = solo, M = mute, `.` = has data, `-` = empty (selected channel inverted). Third row: what each servo is being told to do. Bottom line: menu — turn to choose, click to execute:
  `Play · Rec · Loop · Channel n · Ch arm · Ch mute · Ch solo · Delete take · Back`. Long press = stop (or back to the list when stopped).
* **Recording** replaces only the armed channels; other channels keep playing so you can overdub. The take length is explicit, so a shorter re-record no longer leaves an old tail. A recording is saved automatically when it stops.
* **Inputs**: MIDI CC from the Korg map of the Mega version (faders 0–7, knobs 16–23 = offset, S 32–39, M 48–55, R 64–71, Play 41, Stop 42, Rec 45, Cycle 46) via USB-device MIDI, the TRS jack or (experimental) the USB-A host. Faders never touched stay at centre.
* **Outputs**: channels 1–8 → PCA9685 outputs 0–7, 50 Hz, ticks 150…480 (as on the Mega). Edit `SERVO_MIN_TICKS/MAX_TICKS` in `anim_station.cpp` per servo type.

## Files on the SD card (`/anim`)
`NAME.csv` (human/editor friendly) is the native format; a DAW-compatible `NAME.mid` is written next to it automatically.
Any `.mid` you drop in is also listed (CC 0–7 → channels 1–8; first tempo is used for the whole file).
```
# animation-station v1
name,WAVE
channels,8
length_ms,5000
t_ms,ch,value        <- ch 1-based, value 0..127, only changes are stored
```
`sample/WAVE.csv` is a 5 s demo — copy it to `/anim` on the card.

## Known gaps / next steps
1. First power-up on the board: check the boot log (115200 baud) and the "!PCA" / "NO SD CARD" hints on the OLED.
2. Korg LEDs (External mode) are not driven yet — needs USB-host MIDI *output*.
3. Existing tester screens are laid out for 64×128 / 128×64 displays and are cramped on 128×32.
4. ST3215 / Dynamixel outputs for the animation channels (the buses exist; the mapping does not yet).
5. Web editor (Pico W landing page) — next phase; the CSV format and `Anim::Store` are meant to be served from there.
6. Assumed: ST3215 buffer EN is active-high for TX, encoder gives 2 edges per click (`ENC_EDGES_PER_STEP`).
