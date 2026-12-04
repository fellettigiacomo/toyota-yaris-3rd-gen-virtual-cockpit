# Ambient LEDs

A second ESP32 runs stock [WLED](https://kno.wled.ge/) on the cabin LED strip.
The cockpit controls it over ESP-NOW, posing as a WiZmote remote: each command
is one "button" code that WLED looks up in its `/remote.json`.

- `scenes.json` — the scene list: name, WLED preset, screen colours. The one
  file to edit.
- `../scripts/gen_ambient.py` — turns it into `../lib/ambient/ambient_scenes.h`
  (firmware) and `wled/remote.json` (WLED). Re-run after every change.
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

## WLED setup

1. **Presets**: one per scene, saved with **Include brightness unchecked**, so
   applying a scene never overrides the day/night level. Put their IDs in
   `scenes.json`.
2. **Welcome**: a welcome preset, and a playlist that plays it for a few
   seconds and ends on the default scene's preset. Set the playlist as
   *Apply preset at boot* (Config → LED Preferences). The cockpit sends
   nothing for the first 6 s, so the welcome plays out.
3. **LED Preferences**: *Default brightness* = the day level (85 %), and the
   current limiter (ABL) set below what the radio's USB port gives.
4. **WiFi Setup → ESP-NOW Wireless**: enable ESP-NOW, add the cockpit's MAC
   to *Linked MACs*. The cockpit prints its MAC on boot; WLED also shows
   the last sender under *Last device seen*. Keep the AP (SSID `YARIS`)
   always on: the cockpit finds WLED by scanning for it.
   In the car, leave the home network out of WiFi Setup: while WLED looks
   for it, it stops answering for a second or two at a time.
5. **remote.json**: upload `wled/remote.json` with WLED's file editor,
   `http://<wled>/edit`.
6. **Backup**: export `presets.json` (Config → Security & Updates) into
   `wled/`. Not `cfg.json`: it holds the WiFi password.
