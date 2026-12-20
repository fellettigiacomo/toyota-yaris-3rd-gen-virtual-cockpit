#!/usr/bin/env python3
"""Generate the ambient-LED scene table for the firmware and WLED's files.

    python3 firmware/scripts/gen_ambient.py

Reads   firmware/ambient/scenes.json
Writes  firmware/lib/ambient/ambient_scenes.h      (the cockpit's scene table)
        firmware/lib/ambient/ambient_wled_files.h  (the two files below, for
                                                    maintenance mode to send)
        firmware/ambient/wled/presets.json          (WLED's presets)
        firmware/ambient/wled/remote.json           (WLED's WiZmote map)

Everything comes from one file so the codes and presets can never drift
apart. The cockpit uploads presets.json and remote.json to WLED by itself
(maintenance mode, src/maintenance.cpp) whenever they differ from the last
ones it sent; uploading them by hand (http://<wled>/edit) works too.

Code map (WiZmote 'button' byte, looked up in remote.json before WLED's own
WiZmote defaults, which use 1-3, 8-9, 16-22 and 100-103 -- kept clear of, so a
missing entry never falls through to e.g. code 2 = lights off):
    30 + i   scene i
    200      day brightness
    201      night brightness
    210      welcome event (preset)
    211      farewell event (preset)
"""

import hashlib
import json
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SRC = ROOT / "ambient" / "scenes.json"
OUT_H = ROOT / "lib" / "ambient" / "ambient_scenes.h"
OUT_FILES_H = ROOT / "lib" / "ambient" / "ambient_wled_files.h"
OUT_REMOTE = ROOT / "ambient" / "wled" / "remote.json"
OUT_PRESETS = ROOT / "ambient" / "wled" / "presets.json"

SCENE_CODE_BASE = 30
CODE_DAY = 200
CODE_NIGHT = 201
EVENT_CODES = {"welcome": 210, "farewell": 211}
MAX_SCENES = 100 - SCENE_CODE_BASE  # stay below WiZ smart-button codes (100+)
# The cockpit's LED screen (src/ui/ambient_ui.cpp): its position column fits
# a dozen scenes, its name line 16 capitals, and its fonts carry only these
# glyphs (scripts/gen_fonts.sh, spacegrotesk_52_scene / _20_scene).
MAX_SCREEN_SCENES = 12
MAX_NAME_LEN = 16
NAME_GLYPHS = set("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 -&'.")
# Profiles store a scene by its id (src/profiles.h): short, plain.
MAX_ID_LEN = 15
ID_GLYPHS = set("abcdefghijklmnopqrstuvwxyz0123456789_-")


def fail(msg):
    sys.exit(f"scenes.json: {msg}")


def pct_to_bri(pct):
    return max(1, min(255, round(pct * 255 / 100)))


def color(hexstr):
    h = hexstr.lstrip("#")
    if len(h) != 6:
        fail(f"bad colour {hexstr!r}: use #RRGGBB")
    return int(h, 16)


def preset_id(value, what):
    try:
        pid = int(value)
    except (TypeError, ValueError):
        fail(f"{what}: preset ID {value!r} is not a number")
    if not 1 <= pid <= 250:
        fail(f"{what}: preset ID {pid} is outside WLED's 1..250")
    return pid


def compact(obj):
    return json.dumps(obj, ensure_ascii=False, separators=(",", ":"))


def check_scenes(cfg):
    scenes = cfg["scenes"]
    if not 1 <= len(scenes) <= MAX_SCENES:
        fail(f"need 1..{MAX_SCENES} scenes")
    if len(scenes) > MAX_SCREEN_SCENES:
        fail(f"the LED screen shows at most {MAX_SCREEN_SCENES} scenes")
    for sc in scenes:
        name = sc["name"]
        if not 1 <= len(name) <= MAX_NAME_LEN:
            fail(f"scene name {name!r}: 1..{MAX_NAME_LEN} characters")
        bad = set(name) - NAME_GLYPHS
        if bad:
            fail(f"scene name {name!r}: the screen's fonts have no {''.join(sorted(bad))!r}")
        sid = sc["id"]
        if not 1 <= len(sid) <= MAX_ID_LEN or set(sid) - ID_GLYPHS:
            fail(f"scene id {sid!r}: 1..{MAX_ID_LEN} of a-z, 0-9, _ and -")
        if sc.get("off"):
            continue
        if "wled" not in sc or "n" not in sc["wled"]:
            fail(f"scene {sid!r}: needs 'wled', the preset as WLED stores it (with its name, 'n')")
        if "bri" in sc["wled"]:
            fail(f"scene {sid!r}: drop 'bri' from its preset, or it overrides the day/night level")
    ids = [s["id"] for s in scenes]
    if len(set(ids)) != len(ids):
        fail("duplicate scene id")
    if cfg["default"] not in ids:
        fail(f"default {cfg['default']!r} is not a scene id")
    default = scenes[ids.index(cfg["default"])]
    if default.get("off"):
        fail("the default scene cannot be 'off'")
    return ids


def build_presets(cfg):
    """WLED's presets.json: {preset ID: preset}, scenes, extra presets, events."""
    presets = {}

    def add(pid, body, what):
        if pid in presets:
            fail(f"{what}: preset ID {pid} is used twice")
        presets[pid] = body

    scenes = cfg["scenes"]
    default_pid = None
    for s in scenes:
        if s.get("off"):
            continue
        pid = preset_id(s.get("preset"), f"scene {s['id']!r}")
        add(pid, s["wled"], f"scene {s['id']!r}")
        if s["id"] == cfg["default"]:
            default_pid = pid
    for key, body in cfg.get("presets", {}).items():
        if "n" not in body:
            fail(f"preset {key}: needs a name, 'n'")
        add(preset_id(key, f"preset {key}"), body, f"preset {key}")

    events = cfg.get("events", {})
    for name, ev in events.items():
        if name not in EVENT_CODES:
            fail(f"unknown event {name!r}: known are {', '.join(EVENT_CODES)}")
        body = json.loads(json.dumps(ev["wled"]))  # a copy, to resolve "default" in
        playlist = body.get("playlist")
        if playlist:
            playlist["ps"] = [default_pid if p == "default" else p for p in playlist["ps"]]
        add(preset_id(ev.get("preset"), f"event {name!r}"), body, f"event {name!r}")

    for pid, body in presets.items():
        for p in body.get("playlist", {}).get("ps", []):
            if not isinstance(p, int) or p not in presets:
                fail(f"preset {pid} ({body['n']}): its playlist plays preset {p!r}, which is not defined")

    # WLED's own layout: "0" first (it marks the file as presets), then one
    # preset per line. WLED finds a preset by searching the file for its key,
    # so this is kept exactly as WLED writes it.
    lines = ['{"0":{}']
    for pid in sorted(presets):
        lines.append(f'"{pid}":{compact(presets[pid])}')
    return ",\n".join(lines) + "}\n"


def build_remote(cfg):
    tt = round(cfg["brightness"]["transition_s"] * 10)  # WLED 'tt' is in 100 ms units
    remote = {}
    for i, s in enumerate(cfg["scenes"]):
        if s.get("off"):
            cmd = {"on": False, "tt": tt}
        else:
            cmd = {"on": True, "ps": int(s["preset"])}
        remote[str(SCENE_CODE_BASE + i)] = {"cmd": cmd}
    remote[str(CODE_DAY)] = {"cmd": {"bri": pct_to_bri(cfg["brightness"]["day_pct"]), "tt": tt}}
    remote[str(CODE_NIGHT)] = {"cmd": {"bri": pct_to_bri(cfg["brightness"]["night_pct"]), "tt": tt}}
    events = cfg.get("events", {})
    for name, code in EVENT_CODES.items():
        if name in events:
            remote[str(code)] = {"cmd": {"on": True, "ps": int(events[name]["preset"])}}
    return json.dumps(remote, indent=2) + "\n"


def c_raw(text):
    delim = "wled"
    if f"){delim}\"" in text:
        fail("a preset contains the C++ raw-string delimiter )wled\"")
    return f'R"{delim}({text}){delim}"'


def main():
    cfg = json.loads(SRC.read_text(encoding="utf-8"))
    ids = check_scenes(cfg)
    scenes = cfg["scenes"]

    presets = build_presets(cfg)
    remote = build_remote(cfg)
    OUT_REMOTE.parent.mkdir(parents=True, exist_ok=True)
    OUT_REMOTE.write_text(remote, encoding="utf-8")
    OUT_PRESETS.write_text(presets, encoding="utf-8")

    digest = hashlib.sha1(presets.encode() + b"\0" + remote.encode()).hexdigest()[:8]
    OUT_FILES_H.write_text(f"""#pragma once
// GENERATED by firmware/scripts/gen_ambient.py from firmware/ambient/scenes.json.
// Do not edit by hand: change scenes.json and re-run the script.
//
// WLED's presets.json and remote.json, as ambient/wled/ holds them. Maintenance
// mode uploads both to WLED when kHash differs from the last one it sent.

namespace AmbientWledFiles {{

constexpr const char kHash[] = "{digest}";

constexpr const char kPresets[] = {c_raw(presets)};

constexpr const char kRemote[] = {c_raw(remote)};

}} // namespace AmbientWledFiles
""", encoding="utf-8")

    rows = []
    for i, s in enumerate(scenes):
        c1, c2 = (color(c) for c in s["colors"])
        rows.append(f'    {{"{s["id"]}", "{s["name"]}", {SCENE_CODE_BASE + i}, 0x{c1:06X}, 0x{c2:06X}}},')
    default_idx = ids.index(cfg["default"])

    OUT_H.parent.mkdir(parents=True, exist_ok=True)
    OUT_H.write_text(f"""#pragma once
// GENERATED by firmware/scripts/gen_ambient.py from firmware/ambient/scenes.json.
// Do not edit by hand: change scenes.json and re-run the script.

#include <cstdint>

namespace AmbientScenes {{

struct Scene {{
    const char *id;   // stable: profiles store a scene by it
    const char *name;
    uint8_t code;     // WiZmote button code, mapped to a WLED preset in remote.json
    uint32_t color1;  // screen background, 0xRRGGBB
    uint32_t color2;
}};

constexpr Scene kScenes[] = {{
{chr(10).join(rows)}
}};
constexpr int kCount = sizeof(kScenes) / sizeof(kScenes[0]);
constexpr int kDefault = {default_idx}; // what WLED's boot playlist ends on

constexpr uint8_t kCodeDay = {CODE_DAY};
constexpr uint8_t kCodeNight = {CODE_NIGHT};
constexpr uint8_t kCodeWelcome = {EVENT_CODES["welcome"]};   // only if scenes.json defines the event
constexpr uint8_t kCodeFarewell = {EVENT_CODES["farewell"]};

}} // namespace AmbientScenes
""", encoding="utf-8")
    written = (OUT_H, OUT_FILES_H, OUT_PRESETS, OUT_REMOTE)
    print("wrote " + ", ".join(str(p.relative_to(ROOT.parent)) for p in written) + f" (WLED files {digest})")


if __name__ == "__main__":
    main()
