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
- `../src/maintenance.cpp` — sends both files to WLED after an update that
  changes them, or when asked on its page (see below).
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
4. **Security**: no settings PIN. With one, WLED refuses the cockpit's upload.
5. **Presets**: open maintenance mode and press *Send scenes to WLED* on the
   page (by hand instead: upload `wled/presets.json` and `wled/remote.json` with WLED's
   file editor, `http://<wled>/edit`). Do not back up `cfg.json` into the
   repository: it holds the WiFi password.
