# Toyota Yaris (3rd Gen / XP130) — Virtual Cockpit

![Virtual Cockpit](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/sim/screenshot/screenshots/demo.gif?raw=true)

A digital instrument cluster for a 2014 Toyota Yaris Hybrid, driven by the
car's own CAN bus, reverse-engineered from scratch.

- `firmware/` — the dashboard (ESP32-S3, LVGL 8.3) and a desktop simulator
- `remote/` — the Bluetooth key of the [keyless entry](#keyless-entry) (nRF52840)
- `re/` — CAN sniffer firmware, analysis scripts, sample logs and findings
- `dbc/` — the decoded signals as a DBC file
- `3d/` — Fusion 360 and 3MF files for the enclosure, and in `3d/key/` the
  Bluetooth key's case

> **Safety.** The firmware only listens to the bus (`TWAI_MODE_LISTEN_ONLY`),
> with one exception: [keyless entry](#keyless-entry), off until you have gone
> through its set-up, locks and unlocks the doors. It transmits only then, for
> about a second, with the car off: the frames that a press of the original
> remote makes, and then back to listening. Read the bring-up procedure in
> [`re/obd-capture-fw/README.md`](re/obd-capture-fw/README.md) before
> connecting to a running car.

## Controls

| Steering wheel | |
|---|---|
| MODE | next screen (or the board's BOOT button, or a tap on the panel) |
| MODE, held | LED scenes |
| Upper phone button, held at a standstill | next [profile](#profiles) |
| Lower phone button, held at a standstill | [maintenance mode](#maintenance-and-updates), and back |

## Screens

Speed and RPM or EV stay on every screen: away from the cockpit they move
into a narrow column in the middle.

**Cockpit** — speed, gear (or 0–100 timer), RPM or EV, HV battery and
charge/power.

![Cockpit](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/sim/screenshot/screenshots/01_cockpit.png?raw=true)

**Energy flow** — engine and battery power, with particles showing where the
energy goes.

![Energy Flow](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/sim/screenshot/screenshots/02_energy_flow.png?raw=true)

**Efficiency** — the trip's power curve (green on electric, white on the
engine), consumption, range and fuel.

![Efficiency](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/sim/screenshot/screenshots/03_efficiency.png?raw=true)

**G-meter** — longitudinal and lateral acceleration from the board's IMU,
with the peaks.

![G-Meter](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/sim/screenshot/screenshots/04_gmeter.png?raw=true)

**Trip summary** — comes up by itself when the car is switched off, for 15
seconds or until a press. Then the cockpit goes into
[parking mode](#parking-mode).

![Trip summary](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/sim/screenshot/screenshots/06_trip_summary.png?raw=true)

**Ambient LEDs** — the cabin-LED scenes, scrolled with the phone buttons;
it closes by itself after a few seconds.

![Ambient LEDs](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/sim/screenshot/screenshots/07_ambient_velvet.png?raw=true)

## Parking mode

With the car off the screen goes dark and the board only listens to the CAN
bus. When the car is switched on (READY) it starts over, with the boot
animation and the welcome. While the car's bus sleeps the board sleeps too,
and any message on the bus wakes it up to listen again.

- BOOT turns the cockpit on with the car off; a tap does not. Two minutes
  after the last press it goes dark again.
- If no CAN data arrives at all, the screen goes dark after those two minutes.
- With [keyless entry](#keyless-entry) on, it parks as soon as the driver's door
  is opened with the car off, and searches for the key instead of sleeping, for
  48 hours at most.
- It needs permanent power (see [Hardware](#hardware)). On the radio's USB the
  board goes off with the car, and starts from scratch with it.

## Keyless entry

With a small Bluetooth key in a pocket the car unlocks as its owner arrives, and
locks as they walk away. The key ([`remote/`](remote/README.md), a Seeed XIAO
nRF52840 Sense) is silent while it lies still; the cockpit asks it for a fresh
cryptographic answer before every command.

- **Off until set up**: ten minutes at the car, step by step on the
  [maintenance page](#maintenance-and-updates), card *Key*. It pairs the key,
  measures its signal around, inside and away from the car, tries the locks, and
  only then offers the two switches, unlocking and locking.
- It never acts with the ignition on, never locks with a door open or because it
  no longer hears the key, and gives way to the original remote.
- The original key still works as always, and only it starts the car. **Keep it on
  you**: written and simulated, not proven on the road yet.
- The page has the settings and a diagnostics file to download, with what it did
  and why.

How it works, and what the car takes:
[`re/docs/keyless_entry.md`](re/docs/keyless_entry.md).

## Profiles

Up to three, made on the [maintenance page](#maintenance-and-updates): a
name, a start screen and an LED scene. At start-up the cockpit greets the
active one over a blurred view of its screen. With no profile it starts as
usual.

![Welcome](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/sim/screenshot/screenshots/18_welcome_boot.png?raw=true)

## Ambient lighting

A second ESP32 runs stock [WLED](https://kno.wled.ge/) on the cabin LEDs.
The cockpit drives it over ESP-NOW, posing as a WiZmote remote, with no WiFi
network in between.

- *Car on*: WLED plays its welcome, then the profile's scene.
- *Low beam on*: the LEDs dim to night brightness. The display does not.
- *Car off*: the LEDs play a farewell.

The scenes live in [`firmware/ambient/scenes.json`](firmware/ambient/scenes.json).
The cockpit sends WLED its presets after an update that changes them, or from
the maintenance page, and keeps WLED itself up to date. WLED setup:
[`firmware/ambient/README.md`](firmware/ambient/README.md).

## Maintenance and updates

Hold the lower phone button at a standstill. The cockpit joins the saved
WiFi (the phone's hotspot), installs the latest build of `main` from GitHub
if there is a newer one, then brings the LEDs' WLED to the version
[this repository names](firmware/ambient/README.md#wled-version), and shows a
QR code to its settings page. With no network around it opens its own,
`YARIS-COCKPIT`, with the password on the screen.

![Maintenance](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/sim/screenshot/screenshots/13_maint_online_updated.png?raw=true)

The [settings page](firmware/web/screenshots/) manages the profiles, the
[key](#keyless-entry), the WiFi, the LED scenes and WLED's network, and installs
a `firmware.bin` from the phone when there is no internet.

- A new build that does not start is rolled back by itself.
- iPhone hotspot: turn on *Maximize Compatibility* (the ESP32 only sees 2.4 GHz).
- A build flashed by cable is replaced by `main`'s the next time maintenance
  mode reaches the internet.

## Hardware

- Waveshare ESP32-S3-Touch-LCD-3.49 (640×172 strip, onboard QMI8658 IMU), V1
  or V2 (`Rev1.1` on the board): the firmware tells them apart
- Power, 5 V on its USB-C: from the radio's USB, which goes off with the car,
  or, for parking mode, from the permanent 12 V (the radio's yellow wire;
  tried on the car) through a fused 12 to 5 V converter, 2 A or more
- SN65HVD230 CAN transceiver — wiring in
  [`re/obd-capture-fw/README.md`](re/obd-capture-fw/README.md)
- Steering-wheel buttons: not on the CAN bus, so the radio's SW2 wire goes to
  GPIO4 and the buttons are told apart by voltage — wiring in
  [`firmware/src/steering_buttons.h`](firmware/src/steering_buttons.h), how
  it was traced in [`re/mode-button-test/`](re/mode-button-test/README.md)
- Cabin LEDs: a second ESP32 with WLED, powered from the radio's USB
- Bluetooth key: Seeed XIAO nRF52840 Sense and a 250 mAh LiPo
  ([`remote/`](remote/README.md)); it needs the cockpit on permanent power

## Build

Needs [PlatformIO](https://platformio.org/).

```sh
cd firmware
pio run -t upload            # dashboard
pio run -e demo -t upload    # same UI replaying a recorded drive, no car needed
```

The key: `cd remote && pio run`, see [`remote/README.md`](remote/README.md).

Desktop simulator (SDL2, no board): see
[`firmware/sim/README.md`](firmware/sim/README.md). Keyless entry against a
simulated car, key and radio: [`firmware/sim/keyless/`](firmware/sim/keyless/README.md).

## Capturing the bus

The dashboard can stream every CAN frame over USB while it keeps running:

```sh
pip install pyserial
python3 re/tools/usb_stream_logger.py /dev/cu.usbmodem1101 --settime
```

With the car off and the screen dark, press BOOT first; while it streams it
does not go into parking mode.

Logs land in `re/data/logs/` in `candump` format. A standalone sniffer that
logs to SD is in [`re/obd-capture-fw/`](re/obd-capture-fw/).

## Decoded signals

- [`dbc/toyota_yaris_xp130_reversed.dbc`](dbc/toyota_yaris_xp130_reversed.dbc) — the signals
- [`re/docs/decoded_signals_summary.md`](re/docs/decoded_signals_summary.md) — quick table
- [`re/docs/signal_findings.md`](re/docs/signal_findings.md) — method and evidence
- [`re/docs/capture_survey.md`](re/docs/capture_survey.md) — full sweep of all IDs, open questions
- [`re/docs/keyless_entry.md`](re/docs/keyless_entry.md) — locking and unlocking over CAN, and how the keyless entry works

## Status

A hobby project on a single car: signal mappings may not carry over to other
years or markets, and several scales are derived rather than checked against
a diagnostic tool. No license chosen yet.
