# Toyota Yaris (3rd Gen / XP130) — Virtual Cockpit

![Virtual Cockpit](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/sim/screenshot/screenshots/demo.gif?raw=true)

A digital instrument cluster for a 2014 Toyota Yaris Hybrid, driven by the
car's own CAN bus, reverse-engineered from scratch.

- `firmware/` — the dashboard (ESP32-S3, LVGL 8.3) and a desktop simulator
- `re/` — CAN sniffer firmware, analysis scripts, sample logs and findings
- `dbc/` — the decoded signals as a DBC file
- `3d/` — Fusion 360 and 3MF files for the enclosure

> **Safety.** The firmware only listens to the bus (`TWAI_MODE_LISTEN_ONLY`):
> it cannot send anything to the car. Still, read the bring-up procedure in
> [`re/obd-capture-fw/README.md`](re/obd-capture-fw/README.md) before
> connecting to a running car.

## Screens

Press MODE on the steering wheel, the board's BOOT button, or tap the panel
to switch screen. Holding the upper phone button switches
[profile](#profiles); holding the lower one opens
[maintenance mode](#maintenance-mode-and-updates-over-the-air). Speed and RPM or EV stay on every screen: leaving the
cockpit, they slide into a narrow column in the middle (gear and KM/H fade
out, to leave the speed as large as the column allows) and the side gauges
shrink to thin rails on the screen edges.

**Cockpit** — speed, gear (or 0–50 / 0–100 timer), RPM or EV, HV battery
charge on the left, CHG/PWR on the right. With the engine off the PWR readout
shows battery amps.

![Cockpit](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/sim/screenshot/screenshots/01_cockpit.png?raw=true)

**Energy flow** — engine consumption on the left, HV battery current on the
right, and particles funnelling from each source into the speed, or out of it
in green while the battery charges. The directions come from the car's own
energy-monitor flags.

![Energy Flow](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/sim/screenshot/screenshots/02_energy_flow.png?raw=true)

**Efficiency** — trip distance and the whole drive's power demand as one
curve, green on electric and white on the engine, left of the speed; average
and instantaneous consumption, range and fuel level right of it.

![Efficiency](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/sim/screenshot/screenshots/03_efficiency.png?raw=true)

**G-meter** — longitudinal and lateral acceleration from the board's IMU,
with the session's peaks.

![G-Meter](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/sim/screenshot/screenshots/04_gmeter.png?raw=true)

**Trip summary** — comes up by itself when the car is switched off, for the
seconds the board stays powered.

![Trip summary](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/sim/screenshot/screenshots/06_trip_summary.png?raw=true)

**Ambient LEDs** — hold MODE to open it over any screen. The phone buttons
on the wheel scroll the cabin-LED scenes (up = previous, down = next, a tap
works too), and each one reaches the LEDs a moment after the last press.
Short MODE, or five seconds without a press, closes it. Top right: the link
to the LED controller and, with the low beam on, a moon for the night
brightness; the LEDs and the display both dim at night. When the car is
switched off the LEDs play their goodbye.

![Ambient LEDs](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/sim/screenshot/screenshots/07_ambient_velvet.png?raw=true)
![Ambient LEDs at night](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/sim/screenshot/screenshots/08_ambient_northern_night_searching.png?raw=true)

## Profiles

Up to three, each a name, the screen the cockpit starts on and the LED
effect it starts with. There are none until one is made on the
[maintenance page](#maintenance-mode-and-updates-over-the-air), and with none
the cockpit starts as it always did.

With a profile, the boot splash gives way to **Welcome, <name>** over a
blurred picture of the screen it starts on, with the blue of the cockpit's
glow as a halo behind the words; then the blur clears onto the live screen
and the gauges sweep. The LEDs take the profile's effect once WLED's own
welcome has played out.

Hold the upper phone button (Off Hook) for a second and a half, at a
standstill, to switch to the next profile: same welcome, its screen and its
LEDs. Any other button puts the welcome away early. Changing screen or LED
scene afterwards does not change the profile.

![Welcome](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/sim/screenshot/screenshots/18_welcome_boot.png?raw=true)
![Switching profile](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/sim/screenshot/screenshots/20_welcome_switch.png?raw=true)

## Hardware

- Waveshare ESP32-S3-Touch-LCD-3.49 (640×172 strip, onboard QMI8658 IMU)
- SN65HVD230 CAN transceiver — wiring in
  [`re/obd-capture-fw/README.md`](re/obd-capture-fw/README.md)
- Steering-wheel MODE and phone buttons: not on the CAN bus, so the radio's
  SW2 wire is moved to GPIO4 with a 10 kΩ pull-up and a 1 kΩ series
  resistor, and the three buttons are told apart by voltage — wiring and
  levels in [`firmware/src/steering_buttons.h`](firmware/src/steering_buttons.h),
  how it was traced in [`re/mode-button-test/`](re/mode-button-test/README.md)
- Cabin LEDs: 40 LEDs on a second ESP32 running stock WLED, powered from
  the radio's USB — see [Ambient lighting](#ambient-lighting)

## Ambient lighting

The cabin LED strip has its own controller: a small ESP32 running stock
[WLED](https://kno.wled.ge/), no custom firmware. The cockpit drives it from
the steering wheel through the LED screen above.

**How they talk.** Over ESP-NOW, straight radio to radio: no WiFi network,
no router, nothing to join. The cockpit poses as a WiZmote, the small remote
WLED already understands, and each command is one "button" code. WLED looks
the code up in its `remote.json` and applies the matching preset: code 30 is
the first scene, 31 the second, and so on, plus day/night brightness and the
farewell. The cockpit finds WLED by scanning for its access point (`YARIS`,
or the name set on the maintenance page), which gives the channel and the address to send to, then checks every few
seconds that it is still answering; that is the dot top right on the LED
screen.

**What it does on its own.**

- *Car on*: WLED boots into a welcome animation and ends on the default
  scene; the cockpit waits for it to finish before sending anything.
- *Headlights*: with the low beam on for a couple of seconds the LEDs drop
  to night brightness, and the display dims with them.
- *Car off*: the LEDs play a farewell and fade out.

**The presets live in the cockpit.** The scenes, with WLED's presets
themselves, the welcome and farewell playlists and the code map, are all in
[`firmware/ambient/scenes.json`](firmware/ambient/scenes.json);
`python3 firmware/scripts/gen_ambient.py` turns it into the firmware's scene
table and WLED's `presets.json` and `remote.json`, which are built into the
firmware. When an update brings other ones, the cockpit sends them as it comes
back up into maintenance mode: it joins WLED's access point for a few seconds
and uploads both, as WLED's own file editor would. Change a scene, push,
update over the air: WLED follows without being touched. Any other time (a
build flashed by cable, a new WLED), the settings page's *Send scenes to
WLED* does the same.

**Setting it up.**

1. Flash WLED on the controller.
2. In WLED: enable ESP-NOW, add the MAC the cockpit prints at boot
   (`[ambient] this board: ...`) to *Linked MACs*, keep its access point
   always on, set preset 20 (the welcome) as *Apply preset at boot*, and
   leave the settings PIN off (WLED would refuse the upload).
3. Open maintenance mode and press *Send scenes to WLED* on the page, under
   *Ambient LEDs*. If WLED's access point is not called `YARIS`, or its
   password is not WLED's default (`wled1234`), enter them there first.

Step-by-step WLED settings and the full code table are in
[`firmware/ambient/README.md`](firmware/ambient/README.md).

> **Tip.** If WLED also knows your home WiFi, in the car it keeps looking for
> it and goes deaf for a second or two at a time. The cockpit rides that out,
> but removing the home network (WLED then lives on its own AP) makes the
> link steadier.

## Maintenance mode and updates over the air

Hold the lower phone button (On Hook) for a second and a half with the car
standing still. The cockpit then:

1. **Joins the saved network**, normally the phone's hotspot.
2. **If it gets there, checks GitHub** for the latest build of `main` (the
   rolling [`firmware-latest`](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/releases/tag/firmware-latest)
   release, which the build workflow refreshes on every push). A different
   build is downloaded and installed, and the board restarts into it, straight
   back into maintenance mode. If the new build brings other LED scenes, it
   sends them to WLED first (see [Ambient lighting](#ambient-lighting)): a few
   seconds.
3. **Shows a QR code** with the address of its settings page: scan it with
   the phone's camera.
4. **If the saved network is not there** (or none is saved yet), it opens a
   network of its own, `YARIS-COCKPIT`. The QR code then joins it, and the
   page opens by itself at `http://192.168.4.1`. The password is made up at
   first boot and shown on the screen.

Hold the button again to close it; driving off, the page's *Close* button
and ten idle minutes close it too.

![Maintenance: on the hotspot](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/sim/screenshot/screenshots/13_maint_online_updated.png?raw=true)
![Maintenance: downloading](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/sim/screenshot/screenshots/12_maint_downloading.png?raw=true)
![Maintenance: own network](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/sim/screenshot/screenshots/15_maint_hotspot.png?raw=true)

**The settings page** ([`firmware/web/index.html`](firmware/web/index.html))
makes and edits the [profiles](#profiles) (a profile made or changed there
comes on, with its welcome, when maintenance closes), saves the network to
join (with a list of the ones nearby), changes the cockpit network's
password, checks for updates again, sends the LED scenes to WLED (and sets
the name and password of WLED's network), and installs a `firmware.bin` picked on the phone: download it from the release
beforehand, for when there is no internet. Not `merged-flash.bin`: that one
is for the cable, and the cockpit refuses it.

<img src="https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/web/screenshots/online.png?raw=true" width="260"> <img src="https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/web/screenshots/profile_edit.png?raw=true" width="260"> <img src="https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/blob/main/firmware/web/screenshots/hotspot.png?raw=true" width="260">

**Safety nets.**

- *Rollback*: a new build is only kept once it has started and brought the
  network up again (or, if it could not reopen maintenance, run for two
  minutes). If it dies before that, the board goes back to the previous
  build by itself, and won't install that same build again on its own.
- The download goes into the other half of the flash: switching the car off
  halfway leaves the running build untouched.
- The CAN side stays listen-only throughout.

**Good to know.**

- iPhone hotspot: turn on *Maximize Compatibility*. The ESP32 only sees
  2.4 GHz networks, and recent iPhones otherwise run the hotspot at 5 GHz.
- The build's name is its commit, plus the workflow run (`#57 a1b2c3d`).
  A build flashed by cable from a laptop is `a1b2c3d-dev`: it never matches
  a release, so maintenance mode with internet replaces it with `main`'s.
- The very first build with maintenance mode goes in by cable, like any
  other; from then on, over the air.
- While maintenance mode is open the LEDs keep their scene. On the
  cockpit's own network they still take commands (it opens on WLED's
  channel); on the hotspot they wait until it closes. Sending the scenes
  again from the page takes the cockpit off the hotspot for a few seconds
  (the page waits for it); on its own network the page stays.

## Build

Needs [PlatformIO](https://platformio.org/).

```sh
cd firmware
pio run -t upload            # dashboard
pio run -e demo -t upload    # same UI replaying a recorded drive, no car needed
```

The ESP32 platform is pinned (`platformio.ini`): the floating `stable`
one moved to Arduino core 4.0, which this display driver does not build on.

Desktop simulator (SDL2, no board): see
[`firmware/sim/README.md`](firmware/sim/README.md).

## Capturing the bus

The dashboard can stream every CAN frame over USB while it keeps running:

```sh
pip install pyserial
python3 re/tools/usb_stream_logger.py /dev/cu.usbmodem1101 --settime
```

Logs land in `re/data/logs/` in `candump` format. A standalone sniffer that
logs to SD is in [`re/obd-capture-fw/`](re/obd-capture-fw/).

## Decoded signals

- [`dbc/toyota_yaris_xp130_reversed.dbc`](dbc/toyota_yaris_xp130_reversed.dbc) — the signals
- [`re/docs/decoded_signals_summary.md`](re/docs/decoded_signals_summary.md) — quick table
- [`re/docs/signal_findings.md`](re/docs/signal_findings.md) — method and evidence
- [`re/docs/capture_survey.md`](re/docs/capture_survey.md) — full sweep of all IDs, open questions

## Status

A hobby project on a single car: signal mappings may not carry over to other
years or markets, and several scales are derived rather than checked against
a diagnostic tool. No license chosen yet.
