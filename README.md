# Animation Station

**Record, play back and *map* servo motion with a hand controller. Made for animating puppets and cardboard creatures in workshops.**

![The picoservocontrol board: Pico 2 W, OLED, encoder, SD card and servo bus connectors](images/animation-station.jpg)
*The picoservocontrol board with a Pico 2 W, OLED and encoder, in a DIN-rail housing.*

A Raspberry Pi **Pico 2 W** on the *picoservocontrol* board turns a MIDI/USB control panel (Behringer X-Touch Mini, Korg nanoKONTROL2, gamepads, …) into movement of up to 16 channels of servos: SO-ARM100 (ST3215 bus servos), RC servos on a PCA9685, or a radio link (CRSF / ELRS). Movement is recorded as *takes* on a micro-SD card and can be played back, looped, muted, soloed and overdubbed channel by channel. An optional **mapping layer** (a small graph of blocks, edited in a browser) sits between panel and robot: reach points with inverse kinematics, smoothing, follow-through, breathing, and so on. The mapping editor is served by the Pico itself over its own Wi-Fi access point, so a phone or laptop is all you need.

The firmware grew out of the *Servo Tester* (ST3215 · SC09 · Dynamixel · RC PWM); those tester menus are still in the build, see [docs/SERVO_TESTER.md](docs/SERVO_TESTER.md).

| | |
|---|---|
| **Part 1** | [User manual](#part-1--user-manual): set it up, record, map, troubleshoot |
| **Part 2** | [Technical documentation](#part-2--technical-documentation): hardware, firmware, formats, protocols, tools |
| **Part 3** | [Test plan](#part-3--test-plan): what is verified and what still needs a test |
| Design notes | [context.md](context.md): decisions, bug history, things that bit us |

### Status at a glance

| Area | State |
|---|---|
| Behringer X-Touch Mini as panel (encoders, buttons, ring and LED feedback) | **Tested on hardware**, works well |
| SO-ARM100 (6 × ST3215): record, play back, hand-teach (limp) | **Tested on hardware** |
| Mapping editor over the Pico's Wi-Fi access point, live link to the device | **Tested**, works well |
| Mapping graphs: blocks sent to and received from the device over the live link | **Tested** |
| The new SO-ARM example graphs driving the real arm (reach/IK, alive) | Not yet reported (they load on the device loader in the PC emulator) |
| Saving / loading mappings on the SD card (positions included), `default.json` at start-up (standalone) | **Tested on hardware**, works |
| BetaFPV radio as position controller (sticks, switches, panel graph `betafpv-arm`), editing it over Wi-Fi | **Tested on hardware**, works |
| New menu structure (station menu as home screen, boot splash), Wi-Fi join / reconnect with progress bar | Delivered; only partly reported back |
| SpaceMouse as direct end-effector position (IK graph `spacemouse-ik`) | Delivered, not yet reported back |
| Other control panels (nanoKONTROL2, MIDImix, F310 gamepad) | Not tested |
| Other robots (RC8 / RC16 on the PCA9685) | Not tested |
| CRSF / ELRS output and link view | Not tested (needs the radio hardware) |
| USB disk mode (SD card as a drive on the PC) | Delivered, not yet reported back |
| 3D view of the SO-ARM in the editor | Works; zero angles still to be calibrated against the real arm |

---

# Part 1 · User manual

## 1. What is where

![System overview](docs/images/system-overview.svg)

* **Inputs** arrive through the USB-A host port (control panels, gamepads), the 3.5 mm TRS MIDI input, USB-MIDI to a computer, the on-board encoder with the OLED display, and (for the mapping editor) a browser over Wi-Fi or a serial cable.
* **The engine** holds 16 channels of 12-bit values (0…4095) and records and plays takes. A *panel profile* (a text file) says what every button and knob of a controller does.
* **The robot layer** says which servo each channel drives. Four presets exist: `RC8`, `SO-ARM`, `RC16`, `CRSF`.
* **The mapping layer** is optional. When a graph is loaded it can read panel controls and write channels, before or after the recording.
* **The SD card** keeps takes, mappings, panel profiles and settings. Without a card the Pico's own flash (1 MB) is used instead, with the same folders: enough for mappings, settings and short takes (see 3.4).

The board:

![The picoservocontrol board](docs/images/pcb.png)

## 2. Quick start

### 2.1 What you need

* The station board with a **Pico 2 W**, a **FAT32 micro-SD card**, a **12 V supply** (centre-pin and screw terminals on the board), and the **OLED + encoder** fitted.
* A control panel on the USB-A port (**needs the `anim_pico2w_host` firmware**, see 2.3). Without a panel you can still drive everything from the encoder menu, the serial console and the web page.
* A robot: SO-ARM100 on the ST3215 port, or RC servos on the PCA9685 headers (a 5 V servo supply is needed for those).

### 2.2 Prepare the SD card

Format as FAT32 and create these (all optional except `/anim`; the firmware creates `/maps` itself when you save a mapping):

```
/anim/          takes (WAVE.csv, ...) and robot.cfg (written by the station)
/maps/          mapping graphs, e.g. default.json   (loaded at start-up when present)
/panels/        extra control-panel profiles (*.map)
/wifi.txt       access-point name, password, 'auto'
```

Copy `sample/WAVE.csv` into `/anim` for a first demo take, and any profiles from `sample/panels/` that you want to edit into `/panels`.

`/wifi.txt` has up to three lines. All lines are optional:

```
AnimStation          <- network name (1-32 characters; default AnimStation)
animation            <- password (8-63 characters; default animation)
auto                 <- third line "auto": start the access point at power-up
```

### 2.3 Flash the firmware

PlatformIO (VS Code or CLI):

| Environment | Use it for |
|---|---|
| `anim_pico2w` | no USB-A host; control only from the encoder, USB-MIDI, TRS MIDI, serial and Wi-Fi |
| `anim_pico2w_host` | **recommended**: adds the USB-A host for panels and gamepads (120 MHz clock) |

```
pio run -e anim_pico2w_host -t upload
```

If the board does not reboot into the bootloader by itself, hold BOOTSEL while plugging in USB (or type `bootsel` in the serial console), then upload again. The serial console is on the Pico's USB port at 115200 baud.

### 2.4 First power-up

1. Insert the SD card, connect 12 V and USB (USB alone powers the logic; servos need the 12 V).
2. The OLED shows a boot splash ("Animation station" with a progress bar) and then the **main menu**. Servo output is on from power-up.
3. Plug in the panel. The station recognises known panels by USB id and loads the right profile (the display shows its name). If it does not, pick one under *Input > Panel*.
4. Pick the robot under *Out > Robot* (`SO-ARM` for the arm). The choice is stored in `/anim/robot.cfg`.

## 3. The display and the encoder

![OLED screens](docs/images/oled-screens.svg)

*(The picture shows the older layout; the text below is current.)*

**Encoder rules, everywhere:** turn = move, **click = select**, **long press = back**. A *Back* row at the end of a list does the same as a long press. Choosing a device or file is always: click the item, turn to the entry, click to select. Servo-output and panels stay live while you move through the menus.

### 3.1 Main menu (the home screen)

![The main menu on the OLED display](images/menu.jpg)

The main menu doubles as a status overview:

| Row | Opens |
|---|---|
| **Takes (n)** | the take list (below) |
| **Input <panel>** | *Panel* (pick-list of all profiles, built in and from the disk) and the *MIDI/HID monitor* (turn the knob: MIDI view, HID view, event log; click = back) |
| **Map <source>** | the mapping layer: graph on/off, where it came from (none / disk / Wi-Fi / serial / panel), *Load from disk* (pick-list of `/maps/*.json` plus the built-in graphs) |
| **Out <robot>** | *Robot* (pick-list of presets, only while stopped) and the CRSF *Link view* |
| **Wi-Fi <ip>** | Wi-Fi status and control (3.3) |
| **Servo tools** | the old Servo Tester (scan the bus, configure servos, protocol tools). Its last row *<< Station* or a long press brings you back |
| **System (<disk>)** | *Disk* (SD / flash, see 3.4), flash usage, *Format flash*, USB disk mode (see 8) |

*Map* shows the source: `1:1` (no graph, the panel's values go straight to the channels), a graph from disk, from Wi-Fi (the editor), from serial (MapStudio), or the graph that comes with the selected panel.

### 3.2 Takes

* **Take list**: turn to move, click to open, `<new take>` starts an empty take (TAKE01, TAKE02, …). Long press goes back to the main menu.
* **Take screen**: the top line shows name, state and position/length. The second row has one character per channel (R armed, S solo, M mute, `.` has data, `-` empty). The bottom line is the take menu: turn to choose, click to run, long press to stop (or to go back to the list when stopped).

| Item | What it does |
|---|---|
| PLAY / REC / LOOP | transport; REC replaces only the *armed* channels, the others keep playing (overdub) |
| CH, ARM, MUTE, SOLO | select a channel, then arm / mute / solo it |
| TEACH | arms the servos and releases them (limp); you move the robot by hand and the panel follows |
| DELETE | asks for a click to confirm |
| BACK | back to the list |

A recording is saved automatically when it stops. Generic settings (panel, robot, Wi-Fi, mapping) are **not** in the take menu any more: they live in the main menu.

### 3.3 Wi-Fi menu

Rows: start/stop, state (*Off*, *Access point*, *Joined*, *Joined: LOST*, *AP (join failed)*), network name, IP address, signal strength (when joined) or password, then the settings:

* **Mode** *access point* / *join network* and **Autostart** *on* / *off*: a click toggles and saves `/wifi.txt` at once. A running Wi-Fi keeps its connection until *Reconnect*.
* **Scan networks**: lists the networks in range, strongest first (`*` = the configured one). A click picks that network and sets the mode to *join*. The password cannot be typed with the knob: set it with `wifi pass <password>` on the serial console, or in `/wifi.txt`. Scanning is not possible while the station is its own access point (stop Wi-Fi first).
* **Reconnect**: switches Wi-Fi off and tries again with the current settings.

With Wi-Fi off the rows show the *configured* network and password, so you can check the settings without starting it. A join attempt shows a progress bar on the OLED and gives up after 15 s (`AnimWeb::JOIN_MS`), after which the station starts its own access point. **The station is frozen while it joins** (servo output stops); do not reconnect in the middle of a take. `/wifi.txt` is read at power-up and whenever the disk changes; after editing it on the PC, `wifi reload` (or a disk switch) picks it up.

### 3.4 Disk: SD card or flash

Everything the station stores (takes, `/maps`, `/panels`, `robot.cfg`, `wifi.txt`) lives on the *disk*. That is the SD card when one is found at power-up, otherwise a 1 MB LittleFS area in the Pico's flash (formatted automatically the first time). *System > Disk* switches between them when both are there; without a card the same click looks for one again (inserted after power-up). Built-in panel profiles and panel graphs work without any disk.

Limits of the flash disk:

* **Flash writes are refused while a device is plugged into the USB-A port** (OLED: `flash: unplug USB dev`). Writing flash pauses core 1, which runs the USB host, and that can upset the device. Reading is always fine, so a graph saved earlier loads with the panel plugged in. To save a take or a mapping to flash: unplug the panel, save, plug it back in. An unsaved take stays in memory meanwhile. `disk force on` lifts the guard for a test.
* 1 MB: mappings and settings take a few kB; takes are capped by the free space (no `.mid` copy is written next to a `.csv` in flash).
* *USB disk mode* is only for the SD card. Files reach the flash through the Wi-Fi editor (mappings, panel profiles), the console (`map save`, `robot save`, `wifi …`) or the station itself (takes).

## 4. Control panels

The station reads a *profile* for each controller. Eleven are built in; more can be dropped into `/panels/*.map` (a file on the disk wins over a built-in profile with the same name or USB id; delete the file to get the built-in back). A MIDI panel and one HID panel (gamepad, radio, SpaceMouse) can be active at the same time. A panel you pick by hand stays selected; hot-plugging another device does not take it over.

| Panel | Profile | State |
|---|---|---|
| **Behringer X-Touch Mini** | X-Touch Mini | **tested** |
| **BetaFPV radio (USB joystick)** | BetaFPV radio joystick: position control, graph `betafpv-arm` | **tested** |
| BetaFPV radio, speed mode | BetaFPV speed: sticks drive joint speed | untested |
| 3Dconnexion SpaceMouse | SpaceMouse IK: hand position, graph `spacemouse-ik` | untested |
| SpaceMouse, speed mode | SpaceMouse speed | untested |
| Korg nanoKONTROL2 | Korg nanoKONTROL2 (default at start) | untested here |
| Akai MIDImix | Akai MIDImix | untested |
| Behringer X-Touch Compact | X-Touch Compact (4.4) | tested with the SO-ARM: controls, layer switch at start, button LEDs, motor faders |
| Behringer BCF2000 | BCF2000 (own preset, USB mode U-1) (4.4) | tested with the SO-ARM: faders, recording, playback |
| Korg nanoKONTROL Studio | template | untested |
| Logitech F310 gamepad | Logitech F310 | untested |

A profile can name a **panel graph** (`map,<name>` line): selecting the panel then loads `/maps/<name>.json` from the disk, or the built-in copy if the disk has none, and runs it. A panel of the same kind (MIDI or HID) without a graph switches the panel graph off again (1:1).

### 4.1 X-Touch Mini (layer A)

![X-Touch Mini layout](docs/images/xtouch-layout.svg)

* Use **Standard mode** and **layer A**. Encoder *n* is channel *n* (CC *n*, absolute); the ring shows the robot's position.
* The top button row arms a channel for recording; its LED shows the armed state. The bottom row is the transport: Home, Teach, Step back, Step forward, Loop, Stop, Play/Pause, Rec.
* The fader is the **master gain**: the torque limit of the servos, active in every state.
* The panel listens on MIDI channel 11 for its LEDs (verified); this is already in the profile.
* **Layer B** (channels 9–16) is in the profile with assumed numbers and no LED feedback. Check it with the MIDI monitor before relying on it.

### 4.2 Writing or changing a profile

Open **MIDI/HID monitor** (or type `midi mon on` on the serial console), move the control, and read its type and number. The monitor has three views (turn the knob):

* **MIDI**: a bar per fader / knob and a box per button, in the order of the active profile (relative encoders show the channel they move); without a profile every CC and note that came in. The top line shows the last message (`CC7 64`, `N36 on`).
* **HID**: the BetaFPV radio as two sticks plus bars for SA/SB/SC; other devices (SpaceMouse, gamepad) as bars around the centre; the buttons as a grid.
* **Log**: the last three raw events.

HID axes are only passed on when they change by more than a small dead-band (`AXIS_DEADBAND` in `usb_host_engine.cpp`); the radio itself repeats all axes about 100 times a second. Then copy a profile from `sample/panels/` to `/panels/yours.map` and edit. The syntax is in [section 11.4](#114-control-panel-profile-map). Check it with `panel check <name>` and activate it with `panel use <name>`.

**From the browser:** the Wi-Fi page has a **Control panels** button: pick a profile, edit the text (or open a `.map` file from the computer), give it a file name and *Save on station*. It goes to `/panels` on the selected disk (SD card or flash) and takes effect at once if that panel is in use or plugged in. The line below the text shows the USB id of what is plugged in, ready to paste. With the flash as disk, unplug the panel before saving (3.4); the text stays in the browser meanwhile. This button is not in the PC tool (MapStudio over USB serial).

### 4.3 BetaFPV radio (position mode)

Modelled on the desk-light robot: the sticks give *positions*, not speeds.

* **Right stick**: head. Left/right = roll (channel 5), up/down = wrist tilt (channel 4).
* **Left stick**: left/right = pan (channel 1). Up/down = lift and elbow together (channels 2 and 3): fully down the arm is collapsed, fully up both joints extend (the elbow runs the opposite way).
* **SC** (3-way, USB axis 4): gripper, closed / half / open. **SA** (2-way, axis 6): up = servos off (limp). **SB** (3-way, axis 5): torque limit 30 / 65 / 100 %. SD is free.
* The USB axis numbers are those observed on one radio; if switches are mixed up on yours, swap the numbers in the profile (`in,axis,…`) or in the graph's panel-control blocks.
* To change the gripper range or the lowest arm pose, open the graph in the editor (7.3): *gripper* output block `min`/`max`, and the *lift* / *elbow* Scale blocks (`gain`, `offset`).

### 4.4 X-Touch Compact and BCF2000

![X-Touch Compact mapping](docs/images/panel-xtouch-compact.svg)

![BCF2000 mapping](docs/images/panel-bcf2000.svg)

The drawings (this one and the X-Touch Mini in 4.1) are made from the profiles in `sample/panels`: run `python3 tools/mkpanels.py` after changing one.

| | X-Touch Compact (standard mode, layer A) | BCF2000 (preset `tools/bcf2000_preset.bcl`) |
|---|---|---|
| Channels 1–8 | faders | faders |
| Channels 9–16 | the 8 encoders on the right | encoders 1–7 = channels 9–15 (group 1) |
| Master gain | master fader | encoder 8, ring shows the gain |
| Servo torque on / off | button under the master fader (LED on = torque on) | upper row, button 8 (LED on = torque on) |
| Arm | buttons under the faders (1–8), encoder push right (9–16) | upper row (1–7), lower row (9–16) |
| Solo | second button row and encoder push left (1–8) | encoder push (9–16) |
| Mute | first button row (1–8) | – |
| Other | third button row free; transport buttons as printed (Stop when already stopped = Home) | the four buttons lower right: Home, Loop, Play, Rec |

* X-Touch Compact: the **motor faders follow the arm** (hand-teach, torque off, playback) and the gain. Touch a fader and its motor lets go; only a touched fader moves a servo. A fader that a mapping graph uses as a knob stays where you left it, except while its joint is limp.
* X-Touch Compact on the **TRS MIDI input** instead of USB also controls the arm. The station has no MIDI output there, so motor faders, rings and LEDs do not follow. Without a USB panel the station starts with the first profile (nanoKONTROL2): after a restart, pick the Compact in the menu or type `panel use "X-Touch Compact"`.
* BCF2000: the **motor faders follow the arm** too, but they have no touch sensing. A fader counts as held until half a second after its last movement; then the motor takes over. During playback a fader you hold still is pulled along.
* BCF2000: load the preset once, from a Mac: `swift tools/bcf2000.swift load tools/bcf2000_preset.bcl 1`. It first saves the preset that is there to a file (load that file to put it back). **Apple Silicon Macs cannot send to a BCF2000 over USB**: set it to mode S-1 (EDIT + STORE, encoder 1), connect MIDI IN and OUT A to a USB-MIDI interface and add (part of) its port name as the last argument. Set it back to **U-1** for the station.
* X-Touch Compact: after power-up the faders of layer A send only 0 and 127 until the layer has been switched once. The profile therefore switches to layer B and back when the panel connects (`init,pc` lines). If the faders still jump, press B, then A.
* The torque button (both panels) releases every joint at once, armed or not: **hold the arm, it drops**. Torque on **holds the pose the arm is in**: the strength rises from 0 to the gain setting within a second, so keep supporting the arm until it holds itself. It also rewinds a stopped take. Joints driven by a mapping graph go to the graph's position. To go to the default position, press Home; on the X-Touch Compact, which has no Home button, press Stop when the station is already stopped.
* X-Touch Compact: rings, motors and the layer switch are sent on the panel's *Global Channel* (`ochan`), 2 in the profile; the button LEDs listen on channel 1, at the button's own note (`ochan,2,1`). If the rings do not react, find yours: `fb off`, then `midi out B0 1A 1B`, `midi out B1 1B 1B` … `midi out BF 29 1B`; the encoder ring that lights completely is the channel number.
* BCF2000: the buttons latch in this preset: 127 on one press, 0 on the next. The station counts every message as a press (`,tog`), keeps the real state itself and sends it back to the LED. The LED of the Home button is on while the arm moves to its default position.
* **Home** (BCF2000, X-Touch Mini, Stop on a stopped X-Touch Compact, or `home` on the console) stops, saves, rewinds the take and moves the SO-ARM slowly to its default position ([11.3](#113-robot-configuration-animrobotcfg)) with at most 50 % gain; the gain setting itself does not change and comes back within a second after arriving. Stop, Play, Rec or torque off ends the move; a control that takes a joint over ends it for that joint. With torque off or Teach on it only rewinds.

## 5. Making a take

1. Main menu > **Takes**: open or create a take; choose **REC**.
2. **Arm** the channels you want to record (or let the robot preset arm them for you: hand-teaching robots arm everything when nothing is armed).
3. Move the controls. Stop. The take is saved as `NAME.csv` (and a DAW-compatible `NAME.mid` next to it).
4. **Overdub**: arm other channels and record again while the first pass plays. Only armed channels are replaced; the take length stays explicit.
5. **Mute / Solo** audition single channels. **Loop** repeats. **Step** moves the playhead by 100 ms.

**Hand-teaching** (SO-ARM): switch **TEACH** on. The servos go limp while the panel follows the arm; record the movement by hand and play it back with torque on. The master-gain fader limits the torque (servo torque limit) in every state.

Takes are plain text, one line per change, so they can be edited in a text editor or imported into a DAW (see [11.1](#111-take-files)).

## 6. Choosing and calibrating a robot

| Preset | Drives |
|---|---|
| `RC8` | 8 RC servos on PCA9685 outputs 0–7 |
| `SO-ARM` | 6 ST3215 bus servos (IDs 1–6) |
| `RC16` | all 16 PCA9685 outputs |
| `CRSF` | 16 channels of an ELRS handset signal (experimental, see 8) |

Select it under *Out > Robot* in the menu, on the editor page (the **Robot** drop-down in the live bar) or with `robot preset <name>`. For the SO-ARM the station reads each joint's range from the servo's own limits. Adjust single channels with the console, e.g. `robot set 3 st 3 1024 3072` (channel 3 → ST3215 id 3, raw range 1024…3072) and `robot save`. The format of `/anim/robot.cfg` is in [11.3](#113-robot-configuration-animrobotcfg).

## 7. The mapping layer

![The mapping editor with a live device](docs/images/editor-live.png)

### 7.1 Open the editor over Wi-Fi (no PC needed)

1. Start the access point: put `auto` as the third line in `/wifi.txt` (starts at every power-up), or type `wifi on` on the serial console.
2. Join the Wi-Fi network (default **AnimStation**, password **animation**) with a phone or laptop. The network has no internet; the editor is self-contained.
3. Open **http://192.168.42.1/** in the browser.

The grey bar on top is the live link: **Send to device**, **Read from device**, **Mapping on/off**, the **Robot** drop-down, and **Save on station** / **Load from station**. With "send changes live" ticked, every edit goes to the robot at once: dragging a slider or changing a parameter does not restart the filters, and a graph the device refuses (for example a wiring loop) is rejected while the running one keeps running.

### 7.2 Or use MapStudio on a PC

```
pip install -r tools/mapstudio/requirements.txt
python tools/mapstudio/mapstudio.py --port /dev/ttyACM0       # COM5 on Windows
```

Open http://127.0.0.1:8765. It is the same editor with extras: graphs can also be saved on the PC (`tools/mapstudio/graphs/`), and no Wi-Fi is needed. Close the serial console first; only one program can own the port.

### 7.3 Working in the editor

* **Blocks** (left list): drag from a socket to a socket to wire them. Click a block to edit its settings. Delete removes a block or wire. Scroll zooms, dragging the background pans.
* **Panel control** blocks have a *binding* that says which control feeds them, for example `cc 3` (controller 3 on any MIDI channel), `cc 3 ch 11`, `note 8`, `axis 0` or `btn 2`.
* **Servo channel** blocks write a channel (1…16). Their output replaces the panel's value for that channel and can be recorded. Blocks that sit after a **Channel (playback)** block act as an *overlay* on the recording without changing it (for example breathing on top of a take).
* **Layout is saved.** Node positions travel with the graph: *Send to device* and *Save on station* store them, *Read from device* / *Load from station* bring them back. The built-in graphs come with a layout.
* The panel profile and the mapping run side by side: buttons for arm, solo, transport and the gain fader keep working; on channels the graph writes, the graph wins.

### 7.4 Examples that come with the editor

| Example | Idea |
|---|---|
| SO-ARM: six encoders to six joints | Encoders 1–6 (CC 1–6) → smoothing → channels 1–6 |
| SO-ARM: reach point (IK) + wrist + grip | Encoder 1 pans; encoders 7 and 8 move a hand *point* (reach, height) and the inverse kinematics turns it into shoulder and elbow; encoders 4–6 are wrist, roll and grip |
| SO-ARM: alive | Playback on channels 1, 2, 4 gets wander and breathing added; the recording is untouched |
| plus four generic ones | IK, scrub, wave, breathing |

The X-Touch encoders send CC 1–8 on layer A. Encoders 7 and 8 therefore drive reach and height in the IK example, while channels 7 and 8 stay unused for the SO-ARM.

### 7.5 The SO-ARM in 3D

![3D view of the SO-ARM](docs/images/view-3d.png)

The bottom panel draws the arm from the commanded positions (live from the device, or from the simulation when offline). Drag to turn, scroll to zoom. The picture uses the official SO-ARM100 joint geometry; if it does not match your arm, open *Joint zero* under the picture, adjust the angle at servo centre (2048) and tick **rev** for a reversed joint. The settings are kept in the browser. Defaults: lift 89°, elbow −74°, wrist −35°, gripper 94° (jaw closed at about −7°), which is the pose with the upper arm vertical, forearm horizontal and gripper straight ahead.

### 7.5b Graphs that come with a panel

Two graphs are built into the firmware and are loaded when their panel is selected: **`spacemouse-ik`** (SpaceMouse X/Z = hand position, the inverse kinematics gives lift and elbow; Y = pan; the rotation axes = wrist, roll; buttons = play and record) and **`betafpv-arm`** (4.3). To change one: *Read from device*, edit, *Send to device*, then *Save on station* under the **same name**. The copy on the card wins over the built-in one from then on; delete it from the card to get the built-in back. The output blocks' `min`/`max` (in servo ticks) keep a graph from driving a joint into its end stop.

### 7.6 Saving and starting standalone

* **Save on station** writes `/maps/<name>.json`. **Load from station** loads one; `map ls`, `map load <name>` do the same on the console.
* A graph called **`default`** is loaded and switched on at power-up (`/maps/default.json`). With `auto` in `wifi.txt`, a panel profile and a robot preset chosen, the station then works without any computer.
* `map off` / `map on` switch the mapping layer; `map` with no argument shows its state.

### 7.7 Block cheat-sheet

| Block | What it does |
|---|---|
| Panel control (`in.knob`) | a fader, knob or axis from the panel |
| Oscillator (`in.lfo`) | free-running time source |
| Channel (playback) (`in.chan`) | what the engine outputs for a channel; blocks after it are overlays |
| Breathing, Wander | slow, irregular life around 0.5 |
| Constant | a fixed value |
| Scale / offset | `in × gain + offset`, optional clamp |
| Response curve | ease-in / ease-out / s-curve shaping |
| Blend (a, b) | `a×ga + b×gb + offset`, to layer motions |
| Slew limit | maximum speed of change |
| Smooth (low-pass) | removes the steps of 7-bit MIDI |
| Follow-through | spring: overshoot and settle |
| Anticipation | dips the opposite way before a move |
| Delay | lets a move travel along the body |
| Fan-out (1 → 3) | one control, three outputs with own gain/offset |
| Scrub take | input is the playhead of a recorded move |
| Arm IK (2 link) | hand point → shoulder and elbow angles |
| Servo channel (`out.ch`) | writes channel 1…16, with min/max |

## 8. Optional extras

### 8.1 CRSF / ELRS output (experimental, not yet tested)

![CRSF wiring](docs/images/crsf-wiring.svg)

The `CRSF` robot sends the 16 channels as a CRSF RC frame (420 000 baud, 26 bytes) to an ELRS transmitter module, on the TTL (AX12) port: **GP16 TX / GP17 RX, direction buffer GP22**. The module's telemetry (link quality, signal strength, battery) is shown in *Link view*.

* Selecting the `CRSF` robot starts the output automatically; `crsf on|off|rate <hz>` controls it by hand.
* CRSF channel 5 is the *ARM* switch in the picoremote channel layout. A CRSF channel that no animation channel drives is sent at centre, except channel 5, which is held at minimum (disarmed). With the stock `CRSF` preset all 16 animation channels drive CRSF channels 1…16, so **animation channel 5 is the ARM channel**: keep it low unless you want the receiver armed.
* **Do not connect the +12 V pin of J6/J21 to the module.** Set jumper JP2 (pull-up) to 3.3 V. Verify against `electronics/schematic.pdf` before the first connection.

### 8.2 USB disk mode

*Take menu → USB disk mode*, or `disk on`: the SD card appears as a USB drive on the computer (copy takes, mappings, profiles). Eject it on the computer, then click on the station to **reboot**; there is no way back without a reboot. It only starts while stopped and refuses an unsaved take (`disk` on the console stops the station).

## 9. Serial console cheat-sheet

Connect at 115200 baud to the Pico's USB serial port and type `help`; `help <command>` gives details.

| Command | Purpose |
|---|---|
| `status`, `info` | overview of USB, SD, robot, panel, transport; build and pins |
| `play`, `rec`, `stop`, `home`, `loop`, `teach` | transport |
| `torque [on\|off]` | servo torque of all ST3215 joints; off releases them (the arm drops) and stops playback |
| `arm\|mute\|solo <ch\|all>`, `set <ch> <0..4095>`, `gain <0..100>` | channels and torque limit |
| `take list\|load\|save\|new\|rm\|info` | takes on the disk (SD card or flash) |
| `panel list\|use\|show\|check\|init\|reload` | control-panel profiles |
| `midi mon on\|off`, `midi in\|out …`, `usb` | monitor, inject or send MIDI; USB devices |
| `fb on\|off` | LED/ring feedback to the panel (on at start; no argument shows the state) |
| `robot`, `robot preset <n>`, `robot set …`, `robot save`, `robot cfg` | robot configuration |
| `map …`, `wifi on\|off\|status\|config\|scan\|reload`, `wifi ssid\|pass\|mode\|auto …` | mapping and Wi-Fi; the setters save `/wifi.txt` at once |
| `crsf …` | radio output |
| `disk`, `disk use sd\|flash`, `disk format`, `disk force on\|off`, `disk on\|off` | storage: which disk, erase the flash, allow flash writes with a USB device, USB disk mode |
| `st …`, `diag …`, `sd …`, `enc` | bus, hardware and card tools |
| `lat on\|off\|reset\|show` | timing probe: panel event → servo write |
| `reboot`, `bootsel` | restart / bootloader |

## 10. Troubleshooting

| Symptom | Check |
|---|---|
| Panel is silent | `usb` lists it? Plug it into the USB-A port with the **host** firmware (`anim_pico2w_host`). Use *MIDI/HID monitor* to see events. |
| Panel works, LEDs and rings do not follow | `fb` must be on. The X-Touch needs standard mode, layer A, MIDI channel 11 (in the profile). Test one LED by hand: `midi out BA 1 7F`. The nanoKONTROL2 LEDs must be in *External* mode (KORG KONTROL Editor). |
| Some control does nothing | Open the monitor, press it, compare the numbers with the profile (`panel show`). |
| Servos do not move | `robot` shows the target; `st scan` finds the ST3215s; `status` shows bus errors. A `!` at the right of the take screen means repeated bus errors. 12 V present? |
| No Wi-Fi network | `wifi status`; check `/wifi.txt` (password 8–63 characters). When joining an existing network fails (15 s) the station starts its own network "AnimStation"; fix the file and use *Wi-Fi > Reconnect*. |
| Editor says "The device has no graph yet" | Nothing is loaded on the device (Map shows `1:1`). Select a panel that has a graph, load one from disk, or *Send to device*. (Firmware before 2026-11-29 also showed this when the graph was there: a reply-length bug, fixed.) |
| Panel falls back to another one | A panel picked by hand stays pinned. Turn on `midi mon on` and read the `[panel] …` lines; the OLED monitor shows `kept <name>`. |
| Page does not load / blank | Join the network, use `http://192.168.42.1/` (not https). Reload once. Report it; the page is served by the Pico's `WebServer` and long runs have not been soaked. |
| "Device refused the graph" | The message names the cause (loop in graph, bad option, unknown type). The previous graph keeps running. |
| Mapping on but a channel does not move | The robot must have a target for that channel (not `off`), and the channel must not be locked by hand-teach. |
| SD card not found | FAT32; the station then uses the flash (*System (flash)*). Insert the card and click *System > Disk* to switch to it. `<new> NO DISK!` means neither works (`disk` on the console). |
| `flash: unplug USB dev` | Saving to flash while a panel is on the USB-A port is refused (3.4). Unplug, save, plug in again, or insert an SD card. |

---

# Part 2 · Technical documentation

## 11. Formats and files

### 11.1 Take files

`/anim/NAME.csv` is the native format; a DAW-compatible `NAME.mid` is written next to it. Any `.mid` dropped into `/anim` also appears in the list.

```
# animation-station v2
name,Dragon
channels,16
range,4095            <- full scale; files without this line are v1 (0..127) and are scaled on load
length_ms,12400       <- explicit end of take
t_ms,ch,value
0,1,2048              <- channel 1-based; only changes are stored
```

MIDI export: type 0, 500 ticks per quarter note at 500 000 µs/qn (1 tick = 1 ms); channel 1…16 is CC 0…15 (MSB) with CC 32…47 as LSB (14 bit); any MIDI channel is accepted on import, MSB-only files are read as 7 bit. Limits: 16 channels, 12 000 events per take (6 000 per recording pass), 10 minutes.

### 11.2 SD card layout

| Path | Content | Written by |
|---|---|---|
| `/anim/*.csv`, `*.mid` | takes | station |
| `/anim/robot.cfg` | selected robot / channel overrides | station, `robot save` |
| `/maps/*.json` | mapping graphs; `default.json` loads at boot | editor, `map save` |
| `/panels/*.map` | control-panel profiles (up to 12 listed, 6 kB each) | you / Wi-Fi page |
| `/wifi.txt` | access point settings | you |

### 11.3 Robot configuration (`/anim/robot.cfg`)

```
preset,soarm
ch,3,st,3,1024,3072,0        channel, target, id [, lo, hi [, invert]]    target: st | pca | crsf | off
start,64,0,127,64,64,0         default position of channels 1, 2, ... in MIDI steps (0-127, 64 = middle)
```

The default position is what the station and the motor faders show until something better is known: a measured arm position, a panel movement or a take. SO-ARM uses `64,0,127,64,64,0`. It does not move an arm that answers at start-up: the station then takes over the pose the arm is in. The Home button (or `home`) moves the arm there, slowly.

`lo`/`hi` are the raw target range that the logical 0…4095 is mapped onto (ST3215 counts, PCA9685 ticks, or CRSF 172…1811). For `crsf` the id is the CRSF channel 0…15.

### 11.4 Control-panel profile (`.map`)

```
panel,X-Touch Mini        name shown on the display
kind,midi                 midi | hid
map,betafpv-arm           optional: graph to run with this panel (SD /maps/<name>.json, else built-in)
usb,1397,00b0             VID,PID in hex for auto-detect (may repeat)
chan,0                    MIDI channel to listen on (0 = any)
ochan,11[,1]              MIDI channel for output (feedback, init); default: chan, else 1. Second number: channel for notes (button LEDs)
deadzone,2500             HID axis dead-zone for 'rate' rules
motor,1,101,1             motor fader: value CC, touch CC, channel (or `gain`); its value only counts while touched. `-` as touch CC: no touch sensing, held until 0.5 s after its last value
init,cc,127,0             message sent when the panel connects (cc, pc or note; 250 ms apart)

in,<src>,<num>,<action>[,<arg>[,<opts>]]       src: cc | note | pb | axis | btn
   val ch · rel ch (opts abs|bin|sign|twos, units/tick) · rate ch (units/s, inv, uni) · knob ch
   any button action: opt `tog` = latching button (127, then 0 on the next press); `-` as ch when it has none
   arm|mute|solo ch · armall · play playtoggle stop rec rectoggle loop home teach torque stepf stepb
   stophome = stop; pressed again when stopped: home (panel without a home button)
   jog · scrub · gain (axis ok; optional floor in permille) · limp (level: on at >= 64, axis: > 16000)
out,<cc|note>,<num>,<what>[,<arg>[,<lo>[,<hi>]]]    feedback: pos(ch) arm(ch) mute(ch) solo(ch) play stop rec loop teach torque gain home (on while moving to the default position)
```

`#` starts a comment; unknown lines are counted and ignored (`panel check <name>` reports them).

### 11.5 Mapping file (`/maps/*.json`)

```json
{ "format": "anim-mapping", "version": 1, "frameMs": 20,
  "nodes": [ { "id": "k0", "type": "in.knob", "x": 12, "y": 10, "p": { "bind": "cc 1", "value": 0.5 } },
             { "id": "l0", "type": "fx.lowpass", "p": { "tau": 80 } },
             { "id": "o0", "type": "out.ch", "p": { "ch": 1, "label": "pan" } } ],
  "wires": [ ["k0.out", "l0.in"], ["l0.out", "o0.in"] ] }
```

Signals are floats 0…1. Choice parameters (`clamp`, `elbow`, curve `shape`, …) are **strings** (`"on"`, `"down"`); a number there is rejected by the device. Limits: 40 blocks, 80 wires, 8 kB per file, 640 floats of shared delay memory.

### 11.6 `/wifi.txt`

Up to four lines: SSID (≤ 32), password (8…63), `auto` (start Wi-Fi at power-up) and `join` (or `client`). Without `join` the station makes its own access point with that name and password (defaults `AnimStation` / `animation`, address 192.168.42.1/24). With `join` it connects to the existing network of that name, waits 15 s (progress bar on the OLED) and falls back to the access point `AnimStation` / `animation` if that fails. When joined, the page is at the IP shown in the Wi-Fi menu or at `http://animstation.local/`. The IP is also in `wifi status`.

## 12. Hardware

### 12.1 Pin map (from the KiCad netlist, `BOARD_ANIM_PICO2W`)

| Function | Pins |
|---|---|
| OLED 128×32 (I2C0, address 0x3C) | GP4 SDA, GP5 SCL |
| PCA9685, 16 RC servo outputs (I2C1, 0x40) | GP18 SDA, GP19 SCL, /OE GP21 |
| micro-SD (SPI1) | GP10 SCK, GP11 MOSI, GP12 MISO, GP15 CS |
| Encoder | GP26 A, GP27 B, GP28 push |
| TRS MIDI in (PIO UART, 31250 baud) | GP3 |
| ST3215 / SC09 port (UART1) | GP8 TX, GP9 RX, buffer EN GP20 |
| RS485 / Dynamixel port (UART0) | GP0 TX, GP1 RX, DE GP2 |
| TTL / AX12 port (CRSF output) | GP16 TX, GP17 RX, buffer EN GP22 (high = transmit) |
| USB-A host (PIO-USB) | GP6 D+, GP7 D− |

The RS485 port and the TTL port share the same UART0 pins in the Pico's pin-mux (GP0/1 vs GP16/17); only one of them can be driven by a hardware UART at a time. J24 is the I2C1 expansion (shared with the PCA9685), J9 is the OLED bus; neither is a UART.

### 12.2 Build environments (`platformio.ini`)

| Env | Notes |
|---|---|
| `anim_pico2w` | 150 MHz, no USB host |
| `anim_pico2w_host` | 120 MHz (required by PIO-USB), `ANIM_USB_HOST`, `PIN_USB_HOST_DP=6`, Adafruit TinyUSB ≥ 3.7, Pico PIO USB |
| `pico`, `xiao_rp2040`, `pico_rs485` | the original Servo Tester boards |

Upload with picotool; `lib_deps` pull SCServo, Adafruit GFX/SSD1306/SH110X, TinyUSB, MIDI library, Pico PIO USB.

## 13. Firmware architecture

![One station frame](docs/images/frame-pipeline.svg)

All animation code is in `src/anim/`; the logic modules have **no Arduino dependency** and are compiled unchanged by the host tests and by the PC emulator.

| Module | Role |
|---|---|
| `anim_take.*` | take data model, CSV and MIDI codecs (host-tested) |
| `anim_engine.*` | record / play / loop / overdub, arm/mute/solo, per-channel live values (host-tested) |
| `anim_panel.*`, `anim_profiles.cpp` | control-panel profile parser and runtime; eleven built-in profiles and two built-in graphs (`BUILTIN_MAPS`) |
| `anim_robot.*` | robot presets, `robot.cfg`, value ↔ raw conversion |
| `anim_map.*` | mapping graph runtime (no heap, fixed memory) |
| `anim_map_link.*` | the `map …` serial protocol shared by the CLI and the PC emulator |
| `anim_crsf.h` | CRSF frame pack/unpack, CRC-8, telemetry parser |
| `anim_station.*` | the glue: tick loop, menu tree (Main, Input, Mapping, Output, System, Maps, Panels, Robots, Network), OLED screens, servo I/O, feedback, CRSF service, mapping host |
| `anim_store.*` | SD access: takes, maps, panels, text files |
| `anim_web.*` | Wi-Fi (access point or joined client) and HTTP API (`WebServer`) |
| `anim_disk.*` | USB mass-storage mode |
| `drivers/usb_host_engine.*` | PIO-USB host: MIDI and HID devices, TX queue |
| `app/cli.*` | serial console |
| `app/web_page.h` | the editor page, generated (see 16) |

**Frame order (20 ms):** panel/USB/MIDI events → `servoFrame` (read ST3215 positions for teach) → `mapEarly` → `engine.tick` → `mapLate` → `writeOutputs` → `panelFeedback`. After the first frame with the TRS port up, the Wi-Fi autostart and the CRSF follow-preset run once.

Notes that matter when changing code:

* The cores have **4 kB stacks**; buffers of any size (profiles, JSON, mapping text) are `static`.
* Flash is written only as the fallback disk, and only while no USB device is on the USB-A port: erasing flash parks the other core, which runs the PIO-USB host (the old "stuck after scan" freeze was later traced to a stack overflow, but the guard stays until tested; `disk force on`). `PersistentConfig` (servo tester) is still not used on this board.
* Engine values are 12 bit (`VMAX` 4095). `Stop` state output = live value + knob offset.
* **ST3215 bus speed:** the servos power up at 1 Mbaud, but on this board their answers are only readable at 250 kbaud and below (measured 2026-12-27: 0/20 at 1M and 500k, 20/20 at 250k). The station therefore switches them to 250k at start, when the arm is powered up later, and before a scan. The change is made with the servo's EEPROM lock on, so it should be gone after a power cycle. `st speed` repeats the measurement, `st scope` shows the raw answers.
* ST3215 targets are written one servo at a time (`setPosition` with a fixed speed and acceleration); the torque limit (master gain) is only re-sent when its cached value changes. In teach mode the joints are torque-released and their positions are read back to drive both engine and panel.

## 14. The mapping runtime

* Evaluated once per frame, in **two stages** derived from the wiring: *early* blocks (not depending on a `Channel (playback)` block) write live values to the engine, so they can be armed and recorded; *late* blocks (downstream of `in.chan`) replace the engine output after mixing, so the recording stays untouched.
* Channels with robot target `off`, or locked by hand-teach, are skipped.
* Loading compiles into an idle bank and swaps only on success; a bad graph returns an error and the old one keeps running.
* The same C++ file runs on the PC. `tools/maptest` renders the editor's JavaScript and the C++ runtime side by side over 600 frames per scenario and compares them (current worst difference ≈ 1.5e-5).

## 15. Protocols

### 15.1 Serial link (`map …`, used by MapStudio)

Every machine-readable reply is one line beginning with `@` and a JSON object, so a PC can pick it out of the console text.

| Command | Reply |
|---|---|
| `map info` | `@{"proto":1,"on":1,"name":"…","nodes":N,"wires":M,"watch":0,"hz":20}` |
| `map put <nbytes>` | then exactly `nbytes` raw bytes (3 s inactivity timeout) → `@{"ok":true,"msg":"9 blocks, 7 wires"}` or `@{"ok":false,"err":"…"}` |
| `map get` | `@{"graph":{…}}` |
| `map watch on [hz]` / `off` | stream `@{"w":1,"t":ms,"on":1,"n":{"id":[out…]},"c":[16 graph values\|null],"o":[16 engine outputs 0..1]}` at 1…50 Hz; frames are dropped when the USB buffer is full |
| `map param <id> <key> <v>` / `map set <id> <0..1>` | change one parameter / drive a block, state kept |
| `map robot [name]` | selected robot, presets and per-channel `[target, lo, hi]`; with a name: select it |
| `map on\|off\|load <n>\|save <n>\|ls` | mapping control |

### 15.2 HTTP API (Wi-Fi)

| Route | Purpose |
|---|---|
| `GET /` | the editor page (gzip, self-contained) |
| `GET /api/status`, `GET /api/frame` | device info, latest watch frame |
| `GET/PUT /api/graph` | read / upload the running graph |
| `POST /api/set`, `/api/param`, `/api/enable` | drive a block, change a parameter, switch mapping on/off |
| `GET /api/maps`, `POST /api/maps/save`, `/api/maps/load` | SD storage |
| `GET/POST /api/robot` | selected robot + presets / select (`{"name":"SO-ARM"}`) |

MapStudio exposes the same routes (plus `/api/library` for graphs on the PC), so the page code is identical on both.

### 15.3 CRSF

RC channels frame `0x16`: 16 × 11 bit (172…1811, centre 991), 26 bytes with CRC-8 (poly 0xD5), 420 000 baud, 50 Hz default. Robot values 0…4095 map linearly onto 172…1811 (`valToRaw`). Telemetry parsed: link statistics `0x14` (RSSI 1/2, LQ, SNR, RF mode, TX power) and battery `0x08`. A CRSF channel that no animation channel drives is centred; index 4 (channel 5, ARM in the picoremote layout) is held at minimum. In the stock preset every CRSF channel is driven, so channel 5 follows animation channel 5. The TTL buffer is switched to transmit only while sending and released by timing right after each frame so that telemetry can come back on the same wire.

## 16. The editor page and the 3D view

* `tools/mapping_editor.html` is **one self-contained file** (no CDN: the access point has no internet). `tools/mapstudio/static/live.js` adds the live bar. `python3 tools/mkweb.py` gzips both into `src/app/web_page.h` (currently ≈ 58 kB gzip, ≈ 128 kB unpacked). **Run it after every change to either file and commit the result.**
* The 3D arm is drawn on a plain 2D canvas with a small software rasteriser (painter's algorithm, flat shading). The joint chain is taken straight from TheRobotStudio's `so100.urdf` (joint origins, axes; metres, Z up); the meshes are the official STL files simplified to about 4 500 triangles by `tools/mkarm.py` (Apache-2.0 source) and stored as one base64 blob in the page.
* Joint angle `q = zero + sign × (raw − 2048) × 360/4096`, clamped to the URDF joint limits. The defaults (`lift 89, elbow −74, wrist −35, gripper 94`) were solved from the URDF for the centre pose. They are stored in the browser (`localStorage`, key `soarm3d3`).
* To regenerate the meshes: `python3 tools/mkarm.py <SO-ARM100>/Simulation/SO100/assets` (needs `trimesh`, `fast-simplification`, `numpy`), then `mkweb.py`.

## 17. Tools and tests

| What | Command |
|---|---|
| Take codecs + engine | `g++ -std=c++17 -Isrc/anim test/host_test.cpp src/anim/anim_take.cpp src/anim/anim_engine.cpp -o host_test && ./host_test` |
| Robot presets | `g++ -std=c++17 -Isrc/anim test/robot_test.cpp src/anim/anim_robot.cpp -o robot_test && ./robot_test` |
| CRSF frames, telemetry, presets | `g++ -std=c++17 -Isrc/anim test/crsf_test.cpp src/anim/anim_robot.cpp -o crsf_test && ./crsf_test` |
| Panel profiles (all built-ins) | `g++ -std=c++17 -Isrc/anim test/panel_test.cpp src/anim/anim_panel.cpp src/anim/anim_profiles.cpp -o panel_test && ./panel_test` |
| Mapping: editor JS vs firmware C++ | `cd tools/maptest && sh run.sh` (needs g++ and node with playwright) |
| Editor ↔ MapStudio ↔ emulated device | build `tools/mapstudio/emulator/mapdev.cpp` (see `ptydev.py`), start `ptydev.py` and `mapstudio.py --port <pty> [--ap-sim]`, then `python3 e2e.py http://127.0.0.1:8765 [ap]`. It also checks that **every example graph is accepted by the firmware loader**. |

None of these run on the hardware. Display, SD, PCA9685, USB host, Wi-Fi and TRS MIDI are covered only by the hardware tests in Part 3.

## 18. Known limitations

* Dynamixel (RS485) servos are not yet an output target; the TTL/RS485 UART arbitration is still to be designed.
* Panel feedback for X-Touch layer B is not sent; layer-B numbers are assumed.
* The 3D view's link geometry is the official one, but zero angles depend on your calibration.
* The page is ≈ 58 kB gzip; over the access point it loads in a moment, but it is the largest asset on the flash.
* Mapping files are limited to 8 kB and 40 blocks.
* USB disk mode leaves only by reboot.
* Joining a Wi-Fi network blocks the station for up to 15 s (no background join yet). The network scan picks a network name, but the password has to come from the console or `/wifi.txt`.
* Built-in panel graphs live in flash; editing means saving a copy on the SD card.
* BetaFPV switch/axis numbers are those of one radio; other radios may differ.
* The OLED picture in section 3 is from the older layout.

---

# Part 3 · Test plan

Legend: ✅ verified on hardware · 🧪 PC-tested only · ☐ open. "Priority": **A** do first, B soon, C when convenient.

### 3.1 Already verified

| ID | Test | Result |
|---|---|---|
| V1 | X-Touch Mini on the USB-A host: encoders move channels 1–8 | ✅ |
| V2 | X-Touch rings and button LEDs follow the robot (channel 11) | ✅ |
| V3 | X-Touch buttons map to arm/solo/transport actions | ✅ |
| V4 | SO-ARM record → play back | ✅ |
| V5 | Hand-teach (limp) and the panel following | ✅ |
| V6 | Wi-Fi access point, page served, graph blocks sent and received | ✅ |
| V7 | Mapping editor connected live: blocks sent to and received from the device | ✅ |

### 3.2 Control panels and inputs

| ID | Pri | Test | Expect |
|---|---|---|---|
| P1 | B | Unplug and re-plug the X-Touch while running | profile reloads, rings and LEDs refresh within 1 s |
| P2 | B | X-Touch encoders: confirm absolute vs relative behaviour at the 0 and 127 ends | consistent with the profile (`abs`); switch to `sign`/`twos` if endless |
| P3 | B | X-Touch layer B (channels 9–16): encoder CC 11–18, pushes 24–31, buttons 32–47 | numbers confirmed or corrected in the profile |
| P4 | B | X-Touch encoder push = solo, per channel | solo toggles; ring unaffected |
| P5 | C | Fader = master gain in stop, play, rec and teach | torque limit changes live in every state |
| P6 | C | Korg nanoKONTROL2 (LEDs in External mode) | faders/knobs/buttons act; LEDs follow |
| P7 | C | MIDImix, nanoKONTROL Studio | as profile |
| P8 | C | Gamepad F310, BetaFPV joystick, SpaceMouse | axes drive channels (`rate`) with dead-zone |
| P9 | C | TRS MIDI in (31250 baud) from a keyboard/sequencer | ✅ 2026-12-27: X-Touch Compact on the TRS input, not on USB, controls the SO-ARM |
| P10 | C | USB-MIDI device mode against a DAW (record into the DAW, play back) | CC round trip works |
| P11 | C | USB hub with panel + second device | both recognised; no event loss |

### 3.3 Robots and outputs

| ID | Pri | Test | Expect |
|---|---|---|---|
| R1 | A | SO-ARM: all six joints, range read-back, no mechanical collision at the ends | `robot` and the 3D view agree with reality |
| R2 | A | Master gain fader at low values while playing and teaching | arm is soft/holdable, no stall |
| R3 | B | Robot preset switch while stopped (RC8 ↔ SO-ARM ↔ RC16) | takes keep their values; no stale torque |
| R4 | B | RC8 / RC16 on the PCA9685: all outputs, pulse ends, /OE | servos track; no jitter; none move at boot |
| R5 | B | Bus error handling: unplug a servo, power cycle, wrong ID | `!` on the display; no crash; recovers on re-plug |
| R6 | B | 12 V sag under six ST3215s stalling | logic stays up; servo error reported |
| R7 | C | Channel range edit (`robot set …`, `robot save`) survives reboot | robot.cfg loaded |
| R8 | C | Dynamixel on RS485 | not implemented; record result only |

### 3.4 Takes, display, SD

| ID | Pri | Test | Expect |
|---|---|---|---|
| T1 | A | Overdub: record ch 1–3, then ch 4–6 | first pass keeps playing; other channels untouched |
| T2 | B | Loop seam: loop a short take for several minutes | no jump, no drift |
| T3 | B | Mute / solo combinations | audible logic as shown on the OLED row |
| T4 | B | Long take near the 10 min / 6 000-event limit | stops cleanly; message shown |
| T5 | B | Power loss during recording | file is either complete or the previous version; no corrupt list |
| T6 | B | SD card removed while idle / playing | no hang; *System > Disk* re-detects the card |
| T6b | A | Boot **without** SD card: save a graph as `default` (panel unplugged), set `wifi auto on`, power-cycle | flash formatted on first boot; graph and Wi-Fi come back from flash |
| T6c | B | Save a take / map to flash **with** a panel plugged in | refused with `flash: unplug USB dev`, take kept; with `disk force on`: does the panel survive the save? |
| T7 | C | Open a `.mid` take from a DAW; take saved from the station opens in the DAW | notes/CC round trip |
| T8 | C | 30+ takes in the list, long names | scrolling OK; names truncated safely |
| T9 | C | Encoder `edges per click` (`enc edges`) | one detent = one menu step |

### 3.5 Mapping, storage, standalone

| ID | Pri | Test | Expect |
|---|---|---|---|
| M1 | A | **Save on station** from the page, reload with **Load from station**; also `map ls` | same graph, same behaviour |
| M2 | A | **Standalone**: save a graph as `default`, set `auto` in wifi.txt, power-cycle with no computer | graph runs at boot (serial log: `[map] default.json loaded`), panel works, page reachable |
| M3 | A | Robot drop-down in the page (SO-ARM ↔ CRSF ↔ RC8) | page and `robot` agree; 3D view follows |
| M4 | B | Overlay graph ("SO-ARM: alive") on a recorded take | recording unchanged on disk; motion visible |
| M5 | B | Graph with 40 blocks / 80 wires; one more | accepted at the limit; clear error above it |
| M6 | B | Wiring loop, unknown type, bad option, truncated upload | error text; the old graph keeps running |
| M7 | B | Mapping on during teach | locked channels are not written by the graph |
| M8 | B | IK example: reach limits, elbow up/down, 3D view vs the real arm | arm reaches where the preview says; trim the Scale blocks if not |
| M9 | B | 3D view calibration: set zeros/reverse per joint for your arm | picture matches in 3 poses |
| M10 | C | Edit while a take plays; "send changes live" off/on | no glitch on structure-preserving edits |
| M11 | C | MapStudio: connect, disconnect, replug USB, second connection attempt | clean reconnect; clear message when the port is busy |
| M12 | C | Console and MapStudio at the same time | documented behaviour (only one owner) |
| M13 | A | The three SO-ARM example graphs driving the real arm (six encoders, reach/IK, alive) | arm follows; encoders 7/8 move the hand point; no jumps when the graph is switched on |

### 3.6 Wi-Fi

| ID | Pri | Test | Expect |
|---|---|---|---|
| W1 | A | Soak: page open and live for 30+ minutes while playing | no blank page, no reboot, no dropped link (the `WebServer` risk) |
| W2 | B | Two clients at once (phone + laptop) | both work, or documented limit |
| W3 | B | Range and reconnect after walking away | link resumes |
| W4 | B | Invalid `/wifi.txt` (short password, long SSID, missing file) | defaults used; message in `wifi status` |
| W5 | C | `auto` start time after power-up | AP up in seconds; no effect on servo timing (`lat show`) |
| W6 | C | Page load time on a phone (≈ 58 kB gzip) | under a couple of seconds |
| W7 | A | `wifi.txt` with `join`: right password / wrong password / network off | joins (IP in menu) / after 15 s access point `AnimStation` / same; progress bar visible |
| W8 | B | Wi-Fi menu > Reconnect after `wifi reload` (edited `wifi.txt`); and with the router switched off and on | rejoins, or AP fallback; no reboot needed |
| W8b | B | Wi-Fi menu > Scan networks (Wi-Fi off, and while joined); pick one, `wifi pass …`, Reconnect | list strongest first; joins |
| W9 | B | Editor "Read from device" for each built-in panel graph, edit, save on SD, reboot | graph and layout come back from the card |

### 3.7 CRSF / ELRS (needs the hardware)

| ID | Pri | Test | Expect |
|---|---|---|---|
| C1 | A | Scope the TTL line: frame every 20 ms, 420 kbaud, correct CRC | valid CRSF frames; EN released after each |
| C2 | A | ELRS TX module powers up from its own supply; JP2 at 3.3 V; no +12 V on the module | no damage; module accepts the link |
| C3 | B | Bind to a receiver; move channels from the panel | receiver channels follow; 172…1811 range |
| C4 | B | ARM (channel 5) behaviour and failsafe when output stops | disarmed at minimum; failsafe as configured on the receiver |
| C5 | B | Telemetry on the same wire: Link view LQ/RSSI/battery | values appear; no collision with transmit |
| C6 | C | Rate (`crsf rate 100`) and jitter | stable |

### 3.8 USB disk, system, soak

| ID | Pri | Test | Expect |
|---|---|---|---|
| D1 | B | USB disk mode: enumerates on macOS / Windows / Linux; copy a take in and out | files intact; eject; reboot via click |
| D2 | B | USB disk refused with an unsaved take; menu item only works while stopped | clear message |
| D3 | B | Station left running a whole workshop afternoon with the X-Touch, mapping and Wi-Fi on | no stalls (`lat show` loop stalls ≈ 0), no heat issue, no memory growth |
| D4 | C | `lat` probe: panel event → servo write latency | well under one frame |
| D5 | C | Hot-plug of USB host devices under load | no crash |
| D6 | C | Cold boot with and without SD card, with and without panel | menus reachable in all cases |

Record results in this table (or in the repository's issues) with the firmware commit and the date, so the status block at the top of this README can be updated.
