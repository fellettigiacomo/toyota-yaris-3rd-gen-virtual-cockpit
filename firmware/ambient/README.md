# Ambient LEDs

A second ESP32 runs stock [WLED](https://kno.wled.ge/) on the cabin LED strip.
The cockpit controls it over ESP-NOW, posing as a WiZmote remote: each command
is one "button" code that WLED looks up in its `/remote.json`.

- `scenes.json` — the scene list: name, WLED preset (its ID and the preset
  itself, as WLED stores it), screen colours; the presets the events play;
  the welcome and farewell playlists. The one file to edit.
- `../scripts/gen_ambient.py` — turns it into `../lib/ambient/ambient_scenes.h`
  (the firmware's scene table), `wled/presets.json` and `wled/remote.json`
  (WLED's), and `../lib/ambient/ambient_wled_files.h` (those two, built into
  the firmware). Re-run after every change.
- `wled_firmware.json` — the WLED version the LEDs run, and
  `../scripts/pin_wled.py`, which turns it into
  `../lib/ambient/ambient_wled_firmware.h`.
- `../src/maintenance.cpp` — sends both files to WLED after an update that
  changes them, or when asked on its page, and updates WLED (see below).
- `../lib/ambient/` — ESP-NOW link and scene/brightness logic.
- `../src/ui/ambient_ui.cpp` — the LED screen; its design is in `design/`.

## Codes

| Code | Meaning |
|---|---|
| 30 + i | scene i of `scenes.json` (WLED preset, or off) |
| 200 | day brightness |
| 201 | night brightness (headlights on for 2.5 s) |
| 210 | welcome event (`events.welcome` preset) |
| 211 | farewell event (`events.farewell` preset), on car off |

WLED's own WiZmote buttons (1–3, 8–9, 16–22, 100–103) are kept clear of, so a
code missing from `remote.json` never falls through to one of them.

## Presets: sent by the cockpit

WLED's `presets.json` and `remote.json` are generated from `scenes.json` and
built into the firmware with a short hash of both. When an update (over the
air, or a file from the page) restarts the board into a build whose files
differ from the last ones WLED was given, maintenance mode, reopening, first
joins WLED's access point, uploads both through WLED's `/upload` as its file
editor does, and leaves. WLED reads presets and the remote map from its files
each time, so they apply at once, no restart. Any other time it is the
page's *Send scenes to WLED*, which also says what went wrong.

WLED's access point is `YARIS` with WLED's default AP password (`wled1234`)
until another name or password is saved on the page, under *Ambient LEDs*.
The name is also what the ESP-NOW link scans for.

So: a scene edited here, pushed and installed over the air reaches the LEDs
too. Edits made in WLED's own interface are overwritten the next time the
cockpit sends its files: make them here. To bring a preset tuned in WLED over,
copy its line from WLED's `presets.json` (Config → Security & Updates →
Backup presets) into the scene's `wled` in `scenes.json`.

Every scene's preset leaves brightness out (no `bri`), so applying a scene
never overrides the day/night level; `gen_ambient.py` refuses one that has it.

## WLED version

WLED is updated by the cockpit, together with the cockpit: whenever
maintenance mode checks for updates and WLED was last seen on an older version
than `wled_firmware.json` names. It asks WLED for its version on WLED's
network, downloads the new one from WLED's GitHub release over the phone's
hotspot, checks its SHA-256, sends it through WLED's `/update` and waits for
WLED to come back on it: a couple of minutes, shown on the screen. Settings and
presets stay. A newer version than the one named is left alone.

It follows a named version, not WLED's latest, because the scenes depend on
it (effect and palette numbers). To move to another:

1. Change `version` in `wled_firmware.json` and run
   `python3 firmware/scripts/pin_wled.py`.
2. Try the scenes on it, then push: the cockpit installs its own update, and
   WLED's right after.

**WLED 0.x on a plain ESP32 has to be updated by cable, once.** Its bootloader
stays as it is in an update over the air and may not start WLED 16. The
cockpit refuses, and says so on its page. Back up configuration and presets in
WLED (Config → Security & Updates), install 16 from
[install.wled.me](https://install.wled.me) with a computer, and put them back.

`builds` lists the boards, by the *Release* name on WLED's Info page, with the
oldest version each may be updated from. WLED on any other board is left alone
until it is added there.

If something goes wrong: cut off half way, WLED stays on the version it had.
One that took the new version and went back to the old one by itself is not
updated again to that version. One that does not come back needs the cable.

## WLED setup

1. **Welcome**: the welcome playlist (preset 20: the launch animation, then
   the default scene) as *Apply preset at boot* (Config → LED Preferences).
   The cockpit sends nothing for the first 6 s, so it plays out; a profile's
   scene comes after it.
2. **LED Preferences**: *Default brightness* = the day level (85 %), and the
   current limiter (ABL) set below what the radio's USB port gives.
3. **WiFi Setup → ESP-NOW Wireless**: enable ESP-NOW, add the cockpit's MAC
   to *Linked MACs*. The cockpit prints its MAC on boot; WLED also shows
   the last sender under *Last device seen*. Keep the AP always on (SSID
   `YARIS`, or tell the maintenance page its name): the cockpit finds WLED by
   scanning for it, and sends it the presets through it.
   In the car, leave the home network out of WiFi Setup: while WLED looks
   for it, it stops answering for a second or two at a time.
4. **Security**: no settings PIN, and *Lock wireless (OTA) software update*
   off. With either, WLED refuses the cockpit's uploads.
5. **Presets**: open maintenance mode and press *Send scenes to WLED* on the
   page (by hand instead: upload `wled/presets.json` and `wled/remote.json` with WLED's
   file editor, `http://<wled>/edit`). Do not back up `cfg.json` into the
   repository: it holds the WiFi password.
