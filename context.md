# Design handover: Animation Station

Audience: whoever continues this firmware (including future you). It records **why** things are the way they are, what bit us, what is verified and what is only assumed. The user manual and the technical reference are in [README.md](README.md); the notes of the original Servo Tester (buses, protocols, MIDI timing) are in [docs/context_servotester.md](docs/context_servotester.md).

Status date: 2026-11-29. "Verified" means seen working on the hardware by the owner; "PC-tested" means unit/emulator tests only; everything else is an assumption and is marked as such.

---

## 1. What this is

A children's workshop instrument for animating puppets (cardboard creatures, animatronics). Kids move a hand controller, the servos follow, a take is recorded, played back and layered. The grown-up can reshape the response (smoothing, follow-through, inverse kinematics) with a block-graph editor that runs in a phone or laptop browser, served by the board itself.

Lineage: Arduino Mega + servo shield + nanoKONTROL2 (the original *animation station*) → *Servo Tester* on a Pico (ST3215 · SC09 · Dynamixel · RC PWM) → this firmware on the custom *picoservocontrol* board with a Pico 2 W. The tester menus are intact and share the buses; the animation code is additive under `src/anim/`.

Test rig used throughout: SO-ARM100 (6 × ST3215), Behringer X-Touch Mini, X-Touch Compact or BCF2000 on the USB-A host, a phone/laptop on the Pico's access point.

## 2. Design principles (they explain most decisions)

1. **Logic is pure, I/O is thin.** Take codecs, engine, panel profiles, robot presets, mapping runtime, CRSF and the map link have no Arduino calls. They are compiled by the host tests and by the PC emulator, so most bugs are found before flashing. `anim_station.cpp` is the only large file that cannot be tested on a PC.
2. **Data, not code, for anything a person might change.** Panel profiles are text (`.map`), robots are text (`robot.cfg`), mappings are JSON, takes are CSV. The SD card is the only persistent store.
3. **One source of truth per behaviour.** The mapping graph is evaluated by the same C++ in the firmware and in the PC emulator; the editor's JavaScript simulation must match it (checked by a parity test). The page served by the Pico is the same page that MapStudio serves.
4. **No heap in the real-time path, no flash writes at run time, static for anything big.** The RP2350 cores have 4 kB stacks, and the USB host lives on core 1.
5. **Say plainly what is unverified.** The README status table and test plan are the contract; update them when something is verified, not before.

## 3. Architecture in one page

```
inputs ──► Panel (profile) ─► actions / values ┐
 USB host (PIO-USB), TRS MIDI, USB-MIDI,       ├─► Engine (16 ch × 12 bit, take, arm/mute/solo)
 encoder, gamepad HID                          │        ▲
                    └─► MapGraph (optional) ───┘        │ early: live values (recordable)
                         knobs → filters → IK → out.ch  │ late : overlay on the engine output
                                                        ▼
                                      Robot layer (preset: RC8 | SO-ARM | RC16 | CRSF)
                                      ST3215 bus · PCA9685 · CRSF/ELRS (TTL)
                                                        │
                                  panelFeedback ◄───────┘  (LED rings, button LEDs)
```

Frame: 20 ms. Order: events → `servoFrame` → `mapEarly` → `engine.tick` → `mapLate` → `writeOutputs` → `panelFeedback`. See README section 13 for the module table.

Interfaces worth knowing:

* `PanelHost` (in `anim_panel.h`): what a profile can ask the station to do (`setValue`, `nudge`, `toggle`, `transport`, `gain`, …). The station implements it privately.
* `MapHost` (in `anim_map_link.h`): what the map link needs from its host: graph access, load/save/list, `mapOut(c)` (engine output for the 3D view), `robotJson()`, `robotSelect()`. The station and the PC emulator both implement it. **Adding a capability to the link means touching: `MapHost`, `anim_map_link.cpp` (command), `anim_station.*` (implementation), `anim_web.cpp` (route), `mapstudio.py` + `serial_link.py` (HTTP + serial), `emulator/mapdev.cpp`, `live.js`.**

## 4. Decisions and their reasons

### 4.1 Values are 12 bit, 16 channels

ST3215 and PCA9685 are natively 12 bit, CRSF is 11 bit; 7-bit MIDI made visible stair-steps. Takes store `0..4095` with an explicit `range` line; v1 files (0…127) are scaled on load. 16 channels = the 16 PCA9685 outputs = the 16 CRSF channels; the X-Touch Mini covers 8 per layer (A: 1–8, B: 9–16). The take carries an **explicit length** (the old format had no end marker, so a shorter re-record left an old tail).

### 4.2 Record replaces only armed channels

Overdub is the workshop's core gesture. Recording replaces armed channels, the rest keep playing. Robots flagged `autoArm` (SO-ARM) arm everything when nothing is armed, because hand-teaching moves all joints.

### 4.3 Hand-teach = limp servos + measured positions

Teach arms the ST3215s, releases torque, reads positions back every frame and feeds them in as live values; the panel rings follow. Channels locked by teach (`teachLocked`) are skipped by the mapping layer. Verified on hardware.

### 4.4 Panel profiles as text, autodetected by USB id

A profile has `in` rules (what a control does) and `out` rules (feedback). Twelve are built in (`anim_profiles.cpp`), `/panels/*.map` on the disk (SD or flash) can add more and comes first in the list, so a file wins over a built-in with the same name or USB id; a manual choice is pinned per kind (MIDI / HID), so hot-plugging another device does not take over. Detection is by VID/PID; the default at boot is the nanoKONTROL2 until a device connects. A text file means a new controller costs minutes, not a firmware build; the MIDI/HID monitor screen (and `midi mon`) exists to write them.

**The lesson from the X-Touch** (verified 2026-11-28): the profile was written from Behringer's MIDI-implementation document (CC 127 mode switch, rings on CC 9–16, button LEDs on notes 0–15, channel 1). None of that matched the unit: it listens on **MIDI channel 11**, ring *n* is **CC n (0…127)**, a button LED is the **button's own note** (0 off, 1…127 on), and no mode switch is needed. The owner found it by sending bytes by hand (`midi out BA 1 7F`). Hence the `ochan` keyword (output channel separate from input channel), the `midi out` command, and the comment block at the top of the profile marking what is VERIFIED and what is ASSUMED. **Do not trust vendor documents for LED protocols; test with `midi out`.** Layer B numbers are still assumed.

### 4.4a BCF2000: configuration and lessons (working since 2026-12-27)

Works with the SO-ARM: faders, recording, playback. Unlike the X-Touch panels the BCF2000 has no usable standard layout to rely on (ours had a custom preset in every slot), so the repository carries its own: `tools/bcf2000_preset.bcl` belongs to `sample/panels/bcf2000.map` (= built-in profile `P8`). Change them together. Drawing: `docs/images/panel-bcf2000.svg`.

**Set up a BCF2000 from scratch**

1. Standard B-Control mode, firmware 1.10. The display shows the version at power-up, then the preset (`P- 1`).
2. An Apple Silicon Mac cannot send to it over USB (see below), so load the preset through a USB-MIDI interface: interface OUT → BCF **MIDI IN**, BCF **OUT A** → interface IN. EDIT + STORE = global setup, encoder 1 to **`S-1`**, EXIT. Used here: M-Audio Fast Track Pro.
3. `swift tools/bcf2000.swift list`, then `swift tools/bcf2000.swift load tools/bcf2000_preset.bcl 1 "FastTrack"` (last argument = part of the port name; leave it out for USB). The loader saves the old preset to `bcf2000-preset1-backup-<date>.bcl`, stops at the first line that is refused (nothing is stored before `$store`), reads the preset back and compares. Loading a backup file restores it.
4. Global setup again: encoder 1 to **`U-1`**, EXIT. Connect it to the station's USB host port; the profile is picked by USB id 1397:00bc. Stay on preset 1 and encoder group 1.
5. Quick check with the 12 V off: `midi out B0 51 7F` / `midi out B0 51 00` must move fader 1, `midi out B0 41 7F` lights the first button.

**Preset** (all CC, channel 1): faders 81–88, encoders 1–32 (4 groups), encoder pushes 33–64, upper row 65–72, lower row 73–80, four keys lower right 89–92, pedals unassigned. **Profile**: faders = channels 1–8 with motors, encoders 1–7 = channels 9–15, encoder 8 = gain, upper row = arm 1–7 and torque on / off (72), lower row = arm 9–16, keys = Home, Loop, Play, Rec. Gain and torque sit in column 8 because the arm uses channels 1–6; column 1 would have cost the arm button of joint 1.

**Decisions**

* Buttons are `toggleon` (one message per press, 127 then 0) with `,tog` in the profile: every message is a press. The station keeps the real state and sends it to the LED, so the button's own latch can never get out of step; after every press the LED value is sent again, also when the state did not change. The Home LED is on while the arm moves (`out,cc,89,home`). `toggleoff` sends two messages per press and would switch on and straight off again.
* The faders have no touch sensing: `motor,<cc>,-,<ch>`. A fader counts as held until 0.5 s after its last value (`HOLD_N`, in feedback periods of 40 ms), then the motor follows the channel again. A message equal to the one just sent is dropped as an echo (`ECHO_N`). Holding a fader still during playback means fighting the motor; the hardware offers nothing better.
* The gain encoder needs `out,cc,8,gain,-,0,127`: without it the encoder starts at 0 while the gain is 100 %, and the first turn drops the gain to almost nothing.

* Home moves the arm to `Robot.start` with the `homeStep()` ramp, with the servo torque limit capped (`HOME_GAIN` 500) and released in steps of 100 per 100 ms, so a joint that lagged at half strength does not snap. Torque on uses the same limit (`_homeCap`) from 0 and stays where the arm is; it no longer moves it. A panel without a Home button (X-Touch Compact) uses the action `stophome`: Stop on a stopped station is Home; during the move it stops the move.

**Measured**: a motor that moves a fader sends no MIDI of its own. In the standalone mode used for loading, the BCF2000 passes everything it receives on to its output (47 of 47 messages, within 10 ms), SysEx included. Do not run the station's feedback in such a mode: a returned LED message would count as a button press.

**SysEx in short** (B-Control MIDI implementation by M. van den Berg): `F0 00 20 32 <dev|7F> 14 <cmd> … F7`; `01` identity, `20 <idx msb> <idx lsb> <text>` one line of BCL, answered by `21 <idx> <error>`, `22 <n>` select preset, `40 <n>` dump preset (*n* = 0–31).

### 4.4b Panels can bring their own graph

A profile line `map,<name>` makes selection load the mapping graph `<name>` (SD `/maps/<name>.json` first, built-in `BUILTIN_MAPS` second), source `Panel`. A panel of the same kind without a map switches that graph off (1:1). Reason: SpaceMouse (IK position) and LiteRadio 4 (position like the desk-light robot) need more than `in` rules, and graphs are already editable, savable and live-tunable. The panel keeps what graphs cannot do well (limp switch, gain levels, transport). Graphs own the channels they write; panel `val`/`nudge` on those channels are ignored. The built-in graph text is remembered like any loaded graph, so the editor can read, change and save it; embed the editor's x/y so a built-in graph opens laid out.

**LiteRadio 4 graph and joint ranges (2026-12-27):** the graph (then `betafpv-arm`) was tuned while the servo replies were unreadable, so 0…4095 was the full circle and `min`/`max` were raw servo counts. Since the 250 kbaud fix the station maps 0…4095 onto each servo's own limits (`robot` shows them), and the graph cut the range a second time: the gripper moved over a third. `literadio4-arm` now uses the whole 0…4095, except the gripper (0…2048: wider was too much on the real arm); lift and elbow run 0→1 and 1→0 with 10 % extra gain, so a stick that does not quite reach its ends still gives the full range. **Never put raw servo counts in a graph.** `spacemouse-ik` still has such numbers for pan and gripper, and its IK assumes the full circle.

**Frame timing (2026-12-27, measured with `lat`):** the servo frame was 38 ms on average (19…50) instead of 20: the station screens sent the full OLED picture twice per redraw, 16 ms each, from the servo loop. Now `render()` only draws, `oledPush()` sends changed 32x8 tiles between frames, and the frame has a fixed schedule: 19.86…20.12 ms. Do not call `display()` in a station screen (`OledUi::holdDisplay`). `lat show` lists the time per part of the loop.

**Slow-motion jitter that remains, mostly servo 1 (pan):** looks like stiction plus resonance in the gear play (user's observation). Factory loop P 32, D 32, I 0, start force 16, dead zone 1. `st tune` changes it live (register 55 = 1 first: not kept after power off); first thing to try is P 16, the value LeRobot uses on this arm. P 16 worked best on servo 1 (user, 2026-12-27).

**Master gain = P gain (2026-12-27, replaces the torque limit, user's choice; not tested on the arm yet):** P = `Robot::pmax` × gain, at least 4; `pmax` is 24, pan 16 (`robot.cfg` line `pmax,…`). Written to register 21 with lock 55 = 1, so the EEPROM is not worn. The torque limit stays at 100 % except for soft start, Home (50 %) and below 10 % gain, where it fades to 0 = limp.

**F310 (2026-12-27, new layout, untested):** 046d:c216 = switch on D = 8-byte HID report (triggers are buttons 6/7). c21d = X = vendor-specific XInput, no HID driver here; the names in `hid/device_registry.h` are the wrong way round. `rate` now also works on held buttons (0.2 s ramp), with `expo` and a highest value; `Panel::release()` stops held controls when the device is unplugged.

**F310 position control (2026-12-27, user's choice, untested on the arm):** default profile `Logitech F310` + graph `f310-arm` = the joints of `literadio4-arm` (test compares pan, wrist, roll, gripper), Y axes reversed (stick up = −32767), no follow-through. RB = beak, D-pad = gain (`gainstep`), B/X/Y/A = record/stop/home/play. The rate layout moved to `Logitech F310 speed`, without a `usb` line, like the other speed profiles. Left stick vertical (user's idea): centre = collapsed, up = lift + elbow, down = elbow only, limited to half because with the lift folded back a straight elbow puts the arm out behind the base. Small dead zone (4 %) around the centre. The F310 only reports after the first touch.

**nanoKONTROL Studio (2026-12-27):** the user's unit sends nanoKONTROL2-like numbers (measured: fader 1 = 0, knob 1 = 16, play 41, stop 42, rec 45, << 43, marker keys 55-57, jog 43 / 44 with value 1 slow .. 10 fast), as in a 2016 forum capture (jog 110 there). The profile uses those. Korg's `Factory Settings/nanoKONTROL Studio Scene Set.nktrl_st_set` has other numbers (faders 2-12, knobs 13-20, play 80, jog 86): two profiles based on it failed. Mute 8 sends CC 55 like Marker Set (confirmed; left as it is). Fader 8 = gain, because the SO-ARM needs only 6 channels. PID 0134 is from driver lists. Layout = user's choice.

**Wiimote (2026-12-27, built into the firmware on the user's request; works on the user's hardware, 2026-12-28):** `drivers/wiimote.cpp`, ported from the user's own project `picowiimote` (there the connection and the Nunchuk work). Profile `Wiimote + Nunchuk`, graph `wiimote-arm` = `f310-arm` with other inputs; user's choice after the first test: both tilts inverted, roll (not head) then halved (goal: roll turns as far as the hand; exact gain = 1365 / (hi − lo) of the servo range), tilt only while B is held (`fx.hold`), A = beak. Play / stop moved to D-pad down. `mapHoldStart()` calls `resetHolds()`, so a held joint does not leave the home position for its old value. Points to keep:
* **Own event path.** The USB ring buffer has one producer (core 1). `wiimote.poll()` runs in the main loop and calls `onHostEvent()` with slot 4; `AnimStation::devVid/devPid` cover both kinds of device.
* **Callbacks never wait.** BTstack runs in an interrupt on core 0. They only copy data and set the next step (`Job`); `poll()` sends it, holding `__lockBluetooth()`. No `delay()` or `Serial` there. Reports are built in a static buffer: BTstack keeps the pointer.
* **Pairing keys in RAM only** (`KEYS`). The framework's store writes flash (`__bluetooth_tlv`, inside the firmware image, no overlap with LittleFS), and a flash write parks core 1 = the USB host.
* **Radio power.** `WiFi.disconnect()` ends in `cyw43_deinit()`, which switches the chip off under BTstack. Always use `radioOff()` in `anim_web.cpp`; it stops Bluetooth first.
* **Searching only on request**, 30 s; only device class 0x002504 / 0x000508. Not discoverable or connectable, so nothing can connect from outside.
* **Safety:** no data for 2.5 s = disconnected (continuous report mode); after connecting the graph waits in `mapHoldStart()`; tilt axes do not end that hold; buttons held while connecting (1 + 2) are not presses.
* **Memory:** RAM 87.1 -> 90.6 % static. Core 0 has a 4 kB stack that the Bluetooth interrupt shares; `wii` shows the bytes never used and the free heap. If the stack gets below about 500 bytes: `bool core1_separate_stack = true;` gives core 0 the full 8 kB and costs 8 kB of heap.
* **No results reported yet for:** `lat show` with Wi-Fi + Wiimote, USB panel at the same time, stack and heap, Wi-Fi off and on again.

**MIDImix = pattern generators (2026-12-28, user's design; compiled and host-tested, NOT run on hardware):** knobs = amplitude / frequency / phase, fader = offset, MUTE = hold, SOLO = torque. `anim_pattern.h`, driven by the panel actions `amp`, `freq`, `phase`, `hold`; not a mapping graph, because 8 strips need more than its 40 blocks and larger graphs cost RAM. `patternStep()` writes `live[]` just before the engine mix, so recording works. Frequencies are whole turns per 20 s on one shared clock: only then does the phase knob mean the same thing each time. If `live[]` is not what the generator wrote last, something else moved the joint: it starts again around that position with amplitude 0. `patternPause()` (Home, torque, teach, servo reconnect) is deliberate: nothing starts moving by itself. Hold = `Engine::hold[]`, not mute (mute lets the live input through during playback). CC / note numbers and SOLO = note 27 are from public descriptions.

**Stuck on the boot screen with SO-ARM selected and no arm (2026-12-28, fixed, works on the hardware):** each servo write waited 6 ms for a reply, six joints = 36 ms > the 20 ms frame, and `oledPush()` only ran in the time left in a frame: never. Now (1) after six unanswered reads (`stSilent()`) or a failed `stSetup()` the writes go out without waiting (`waitAck(false)`, so an arm of which only the replies are missing still moves) and limp joints are not read; (2) `oledPush()` sends a tile at least every 40 ms, whatever else is slow (e.g. a few dead servos in a live arm). The link is retried every 2 s, about 0.1 s each.

**RC servos: torque off and Home (2026-12-28, compiled only, NOT run on hardware):** torque off = /OE high, set in `writeOutputs()` after the positions are written. RC servos cannot be read back, so `_pcaLast[]` keeps the last position sent; torque on returns there, whatever was scrubbed or loaded meanwhile. `teachLocked()` is true for them while off. Home uses the same `homeStep()` ramp. Soft take-over (`_pk`) for RC servos is set only by Home, hold and torque on; `invalidatePickup()` keeps it but never sets it, so normally a fader still acts at once. `_torqueOff` survives a robot change: torque on is therefore always allowed.

**Idea, not started (2026-12-27): SysEx backup / restore of panel settings**, most useful for the Korg panels (the user has several). TinyUSB host can carry it; our TX queue and RX callback handle channel messages only. Start with raw dumps (`syx get` / `syx send`); flash cannot be written while a USB device is plugged in, so a backup needs the SD card or a download. Korg's editor files (`.nktrl_st_set`) are not raw SysEx. BCF2000: the BCL protocol is described in 4.4a.

**Home with a HID panel graph (2026-12-27):** the graph wrote its channels every frame, so Home only rewound the take. `_mapHold` now stops the graph's output until one of its axes moves more than `HOLD_AXIS` or one of its buttons is pressed; then it fades in over `MAP_FADE_MS`. Only for graphs loaded by a HID panel (`_mapSrc` Panel): graphs without a control would never be released.

**SD = follow-through (2026-12-27, user's request, replaces the stick smoothing; works on the arm, "good as demonstration"):** `fx.spring` on pan, lift, elbow, wrist, roll; lift and elbow must keep equal `freq`/`zeta`, otherwise they leave their shared path and the tip can hit the table. Head drag = −0.35 × (spring − input) of the lift, added to the wrist. Simulated servo: at acceleration 30 the overshoot comes 0.5 s late and does not swing back, from about 150 it follows, hence `_smAcc` 150 while SD is on.

**Smoothing (SD before that, 2026-12-27; visible on the real arm, does not cure the jitter):** goals were streamed every 20 ms at 2400 steps/s, so in slow moves a servo runs about 2 % of the frame and stands still for the rest (simulated). `_smooth` streams at the speed of the movement × `_smPct`, never below `ST_SPEED_MIN` (**0 means full speed to an ST3215**), and lets the speed fall 10 % per frame so a lagging joint still arrives. `fx.smooth` filters in the graph; its time constant glides, so switching does not jump. `fx.morph` (two linear mappings with a fade) drives `literadio4-body`; its B range (lift = elbow = 0.6 − 0.3·stick) is limited because further out the forearm reaches the table or the arm ends up behind its base.

**BetaFPV axis lesson:** USB axis order on Edwin's radio is 0 right-X, 1 right-Y, 2 left-Y, 3 left-X, 4 = SC, 5 = SB, 6 = SA, 7 = SD. SA/SC were mixed up once (gripper vs limp); the numbers in the profile and graph are the single place to change it. Joints 2 and 3 are driven from one stick axis with opposite-sign Scale blocks (collapsed at stick down).

### 4.4c The menu is a tree with one interaction rule

The old home screen was the Servo Tester menu; the station sat under "Animation" and generic settings ended up in the take menu. Now the station menu *is* home (`App::begin` calls `enterUi`, `ScreenId::Anim`), with Takes / Input / Map / Out / Wi-Fi / Servo tools / System, and the take menu only has transport and channel items. Rule: click = select, long press = back, a Back row = long press, every device choice is a pick-list (click, turn, click). Servo tools is reached through `leaveUi` and left through its last row `<< Station`. A boot splash is drawn directly on the panel (`bootStage` in `main.cpp`) because the pan canvas is not up yet; the time before the display starts (USB MIDI wait) is still dark.

### 4.5 Panel feedback is rate-limited and self-healing

Feedback is sent per period, queued with a counter for refused/queued messages (`fb`, `usb` show them), and the whole panel state is re-sent every second so a replugged or missed message heals itself. The USB host TX path has its own counters (`txPopped/txWritten/txShort/txNoDev`), added while chasing the "encoders do not follow" report; the real cause was the profile, but the counters stay because they answer "did it leave the board?" in one command.

### 4.6 The mapping layer is a separate, optional graph

Alternatives considered: more fields in panel profiles (too limited: no filters, no IK), or code per robot (not editable by non-programmers). A graph of small blocks gives reach-point control, smoothing, follow-through, anticipation, breathing and overlays without recompiling. Key choices:

* **Signals are floats 0…1, evaluated once per frame**, fixed memory (40 blocks, 80 wires, 640 floats of delay memory), no heap.
* **Two stages (early/late), derived from wiring** (not user-chosen): blocks upstream of an `in.chan` block write *live values* (so they can be armed and recorded); blocks downstream overlay the *engine output* and never touch the recording.
* **Atomic load**: parse and compile into an idle bank, swap on success. A refused graph leaves the running one untouched (important when editing live in front of children).
* **Parity test** against the editor's JavaScript (`tools/maptest`), worst difference ≈ 1.5e-5.
* The panel profile still runs: transport buttons and the gain fader keep working; on channels the graph writes, the graph wins (it runs after the panel in the frame).
* **Choice parameters are strings** (`"on"`, `"down"`, `"ease-in"`). See bug 5.1.

### 4.7 The editor is served by the board, and is self-contained

The access point has no internet, so there is no CDN, no web font, no Three.js. The page is one HTML file, gzipped into `web_page.h` by `tools/mkweb.py`. The same file is served by MapStudio (PC, Flask + pyserial) with a different transport (serial instead of HTTP), so there is exactly one front end. The Pico uses the arduino-pico `WebServer`; the earlier Movella-arm project used a raw `WiFiServer` because a `WebServer` class had been "assumed, unverified" there. **Our `WebServer` works so far, but a long soak has not been done** (test W1). If blank pages appear, the raw-`WiFiServer` approach in the Movella project is the fallback.

### 4.8 Persistence on the SD card, flash as fallback

Erasing flash stops the other core; with PIO-USB running on core 1 that was blamed for freezing the whole chip (the "stuck after scan" symptom, later traced to a core-0 stack overflow). On this board `PersistentConfig` writes are disabled. Without an SD card `Anim::Store` uses a 1 MB LittleFS area in flash with the same layout (System > Disk switches; `disk` on the CLI). Flash writes are refused while a USB-host device is attached (`Store::forceFlashWrites` / `disk force on` to test); reads are always safe. Robot choice goes to `/anim/robot.cfg`, mappings to `/maps`, Wi-Fi to `/wifi.txt`. Consequence: settings that live in the **browser** (3D joint zeros) are per device, not per robot.

### 4.9 CRSF is a robot *protocol* on the TTL port

Chosen with the owner: the station should drive a servo on board (Dynamixel, ST3215, SC09, RC) **or** remote through CRSF, so CRSF is a robot preset (`Tgt::Crsf`) like the others, with a Link view like the picoRemote project. Output goes on the **TTL/AX12 port** (GP16 TX/GP17 RX, buffer EN GP22). Alternatives rejected: J24 (I2C1 on GP18/19: no hardware UART there and it carries the PCA9685) and J9 (the OLED bus). Notes:

* UART0 is shared between the RS485 pins (GP0/1) and the TTL pins (GP16/17). Today CRSF takes UART0 on GP16/17; a Dynamixel output would need an owner arbitration (open).
* The J6/J21 AX12 connectors carry **+12 V**: never feed the module from them. JP2 (pull-up) must be 3.3 V. The module is the JR-bay "micro" style, one signal wire, like picoRemote.
* Failsafe and ARM: undriven CRSF channels are centred, channel 5 (index 4, ARM in the picoremote layout) is held at minimum. With the stock preset all 16 channels are driven, so ARM is animation channel 5 (see README 8.1). Both choices were assumptions (the owner did not answer the failsafe question).
* **None of this has touched hardware.** Frame packing, CRC, telemetry parsing and preset mapping are PC-tested (`crsf_test`).

### 4.10 USB disk mode (MSC) with a reboot to leave

MTP is not available on the Pico, so mass storage it is. `Adafruit_USBD_MSC` with a **separate SdFat instance** (`SdSpiConfig(cs, SHARED_SPI, 12 MHz, &SPI1)`) because `SDFS::getFs()` is protected. The station stops, the card is unmounted from the normal store, and leaving is a reboot (the same trade the owner accepted on the Teensy for the Keiken setup). **The first build failed** on the `SdSpiConfig` overload (the 4-argument form takes a `uint32_t` speed, not an `SPISettings`); fixed in `anim_disk.cpp`. Enumeration and file transfer are not yet reported (test D1).

### 4.11 The SO-ARM 3D view comes from the URDF

First version: stick figure with guessed link lengths. Replaced by the official SO-ARM100 `so100.urdf` (joint origins, axes) and its STL meshes, decimated to ≈ 4 500 triangles (`tools/mkarm.py`) and drawn with a tiny software rasteriser (no WebGL: no library to fetch, and it must run in a phone browser with no internet). The Movella arm's page used the same idea (boxes, painter's algorithm, flat shading), and its hard-won lesson applies: *draw each servo housing in the frame of the link that carries it, and apply the joint rotation afterwards*. Here the meshes are per link, so this holds by construction.

Calibration: `q = zero + sign·(raw − 2048)·360/4096`, clamped to the URDF limits. Zero angles were first guessed (middle of each limit range), then **solved from the URDF** for the pose the owner measured on the real arm (every servo at centre: upper arm vertical, forearm horizontal, gripper straight ahead and closed): lift 89°, elbow −74°, wrist −35°; the gripper zero 94° comes from the owner's closed reading (≈ 101° below centre) so it renders at about −7°. The 14° offset in the URDF's upper arm (28 mm sideways over 113 mm) is why "vertical" is *not* q = 100°. The IK example maps IK angles to servo fractions as `lift = 1 − shoulder`, `elbow = 0.75 − elbow`, derived from the same geometry (not yet driven on the real arm).

## 5. Bug history (symptom → cause → fix → what to remember)

| # | Symptom | Cause | Fix / lesson |
|---|---|---|---|
| 5.1 | A mapping example is refused by the device: "string expected"; the browser simulation looked fine | The SO-ARM reach preset set `clamp: 1`; choice parameters are strings, the firmware parser wants `"on"`. The editor's simulation silently treated the number as "off" | Preset fixed. `e2e.py` now loads **every example** through the firmware loader. Found only because a screenshot showed the error banner; keep the check. |
| 5.2 | X-Touch rings/LEDs silent | Profile followed Behringer's documentation; hardware uses channel 11, CC *n*, notes (4.4) | New profile, `ochan`, `midi out`. Verified. |
| 5.3 | USB disk build error | `SdSpiConfig` overload | Use the `uint32_t` speed form. |
| 5.4 | 3D view: arm "almost" right but elbow and wrist too high, gripper closed beyond its stop | Zero angles guessed; URDF upper-arm offset; no joint limits | Zeros solved from the URDF, angles clamped to limits (4.11). |
| 5.5 | Stack overflows / odd crashes with big locals | 4 kB stacks per core; `Panel` is ≈ 4.4 kB | `static` buffers for profiles and JSON. |
| 5.6 | Chip freezes after a bus scan | Flash erase stops core 1 (USB host) | No flash writes on this board (4.8). |
| 5.8 | Editor "Read from device": "The device has no graph yet" although the graph ran | `/api/graph` GET declared a `Content-Length` one byte too long and streamed the body with `sendContent`; the browser could not parse it and the page treats an unreadable reply as "empty" | One plain `send()` with a `String` body. **A failed reply and an empty graph look the same in `live.js`; consider distinguishing them.** |
| 5.9 | Built-in graphs opened with all nodes in one corner | Embedded graph text had no `x`/`y` | Embedded text now generated from `sample/maps/*.json` (compact JSON with positions); the device stores whatever the editor sends, so saved graphs keep layout. |
| 5.10 | Menu change "did not work": base menu unchanged | The base menu was the Servo Tester home; only the take menu had been edited | Station menu became the home screen (4.4c). Look at what the user actually sees first. |
| 5.11 | Compile error "jump to case label" | A `//` comment inside a one-line `case` block swallowed the rest of the line | Multi-line blocks in `anim_panel.cpp`. |
| 5.12 | `st scan` 0 servos, faders not following a limp arm, while the arm obeyed every command | On this board the servos' answers reach the Pico with edges too slow for 1 Mbaud (`st scope`: one 31 us pulse instead of 6 bytes). Writes report success without an answer, so `ST errors 0` hid it. Electrical cause not found; U7 pin 2 joint suspected | Station moves the servos to 250k at run time (`SERVO_RUN_BAUD_IDX`, not stored). `st speed` measures it. Verified. |
| 5.13 | X-Touch Compact button LEDs dark | Button LEDs listen on channel 1 at the button's own note, rings and motors on channel 2 | `ochan,2,1`. Verified. |
| 5.14 | BCF2000 controls arrive on the Mac, but it ignores everything sent to it (identity request, faders); no error from CoreMIDI | Known fault of the BCF2000 / BCR2000 on Apple Silicon Macs over USB: one direction only. Mode, firmware and dock were fine | Load presets through a DIN MIDI interface in mode S-1 (4.4a). The station's USB host is not affected. **Check both directions before suspecting the device.** |
| 5.7 | Stub compile checks failed on first attempts | Stubs lacked `Wire.end`, `SerialPIO` bool, `SD.end`, `SPISettings` | Stubs fixed; remember they only check syntax. |

## 6. Things that are assumed, not verified

* Verified on hardware 2026-11-29: X-Touch, LiteRadio 4 position graph (axes, SA limp, SB gain, collapsed/extended pose, gripper range), SD save/load of graphs with layout, `default.json` at start-up, editor read/write of built-in graphs.
* X-Touch Mini encoders: absolute (CC 0…127). If they are relative, change `abs` to `sign`/`twos` in the profile.
* X-Touch layer B numbers; encoder push notes (solo) numbers; no layer-B feedback.
* BCF2000: the position of the four keys (CC 89–92 taken as left to right, top to bottom); encoder groups 2–4 have no profile rules.
* Every profile except the X-Touch Mini, X-Touch Compact, BCF2000, LiteRadio 4 position mode, Wiimote + Nunchuk and nanoKONTROL2 (functions of the nanoKONTROL Studio since 2026-12-28; works on the user's panel with Control Mode CC and LED Mode External).
* ST3215 buffer enable is active-high for TX (the `st raw` probe tests both polarities); the encoder gives 2 edges per click (`enc edges` adjusts).
* PCA9685 pulse range `SERVO_MIN_TICKS/MAX_TICKS` in `anim_station.cpp` (150…480 at 50 Hz, as on the Mega) per servo type.
* CRSF on real hardware (timing, direction switching, ARM/failsafe).
* The SO-ARM IK example mapping on the real arm.
* SpaceMouse IK graph on the real arm (axis directions, scale); why a SpaceMouse once fell back to the Korg panel is not explained (mitigated by pinning; use `midi mon on`).
* Wi-Fi join, 15 s fallback and Reconnect on real networks; boot-splash visibility.
* WebServer stability over hours; multi-client behaviour.
* Page and 3D rendering on phones (tested in desktop Chromium only).

## 7. How to extend

**A new control panel.** Open the MIDI/HID monitor, write `/panels/name.map` (README 11.4), `panel check name`, `panel use name`. To make it built in: add a `static const char Pn[]` and a `BUILTIN_PROFILES` entry in `anim_profiles.cpp`, copy the text to `sample/panels/`, extend `panel_test.cpp`. The mapping drawings of the X-Touch Mini, X-Touch Compact, BCF2000, both Korg nanoKONTROL panels and the Wiimote come from `python3 tools/mkpanels.py`, which reads `sample/panels/*.map`: run it after changing a profile.

**A new block type.** Three places must agree: (1) the editor's type table in `mapping_editor.html` (title, params, `f` function), (2) the C++ table `TT[]` and evaluator in `anim_map.cpp`, (3) a scenario in `tools/maptest`. Choice parameters need `opts` in C++ and `S(...)` in JavaScript, and strings in JSON. Then `python3 tools/mkweb.py`.

**A new robot preset.** `anim_robot.cpp` (`robotPreset`, names, `ROBOT_PRESETS`), a test in `robot_test.cpp`, the emulator's `robotJson` list, and the editor's `E.setRobot` if the 3D view should react. A new output target needs a `Tgt`, `writeOutputs`, and `eff()`.

**A new link/HTTP capability.** See the interface note in section 3.

**A new example graph.** Add it to the editor's preset list; `e2e.py` will push it through the firmware loader.

**Regenerating the page.** Always `python3 tools/mkweb.py` after touching `mapping_editor.html` or `live.js`, and commit `web_page.h`. The page is currently ≈ 58 kB gzip (the mesh blob is most of the growth).

## 8. Open points and suggested next steps

1. **Run the test plan** (README part 3). Priority A items: standalone start (M2), saving/loading (M1), SO-ARM example graphs on the arm (M13), the Wi-Fi soak (W1), CRSF on a scope (C1, C2), robot range check (R1).
2. **Encoder mode** of the X-Touch (absolute vs relative); then tune the starter graphs.
3. **Background Wi-Fi join** (today it blocks the station up to 15 s). A network scan/pick exists (Wi-Fi menu); the password still comes from the CLI or `/wifi.txt`. A late-power retry for the servo position read at start-up was suggested and not done.
4. **Standalone mode**: today `default.json` loads at boot, the panel auto-detects and the robot comes from `robot.cfg`, but nothing stores *which* panel profile was chosen by hand. Consider a `/anim/station.cfg` (panel, robot, map, Wi-Fi auto, gain).
5. **Calibration on the device**: 3D zero angles live in the browser. A `/maps`-adjacent `robot3d.json`, or putting zero/reverse in `robot.cfg`, would make them follow the robot.
6. **Dynamixel (RS485) outputs** and UART0 arbitration between RS485 (GP0/1) and TTL (GP16/17), or a PIO UART for one of them.
7. **Picoremote-style packed switch bank** for CRSF robots (several two-state channels packed into one channel).
8. **Layer B feedback** for the X-Touch and a profile switch for MIDI channels.
9. **Page size**: if the Wi-Fi page ever feels slow, cut the mesh triangles (`mkarm.py` targets) or store the meshes as binary in a separate `GET /arm.bin`.
10. **Docs**: `README_ANIM.md` (the old status note) is superseded by README.md and can be deleted.

## 9. Environment and tooling notes

* PlatformIO, arduino-pico (earlephilhower), board `rpipico2w`; libraries in `platformio.ini`. The host environment needs Adafruit TinyUSB ≥ 3.7, which pulls Adafruit's SdFat fork; `platformio.ini` carries a comment on keeping it from clashing with the SdFat bundled in the core.
* Never define `USE_TINYUSB_HOST` (host-only TinyUSB); `ANIM_USB_HOST` is our switch for the PIO-USB host code.
* PC tools: g++ (C++17), Python 3 with Flask and pyserial, node + playwright for `maptest`; Chromium + Playwright for the e2e. `trimesh` and `fast-simplification` only for `mkarm.py`.
* The stub headers used for syntax-checking firmware files on a PC are not part of the repository; they only prove that a file parses, not that it works.
* Serial console: 115200 baud on the Pico's USB port. `lat`, `fb`, `usb`, `status` are the first things to run when something "does not follow".
