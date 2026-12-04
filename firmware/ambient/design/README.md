# LED screen design

Design handoff for the ambient-LED overlay (`src/ui/ambient_ui.cpp`), exported
from the Claude Design canvas "Ambient LED Screen".

| File | What it is |
|---|---|
| `Screen.dc.html` | The screen itself, 640×172 px exact. Props: scene, link state, night, timer, depth |
| `Spec.dc.html` | Positions, sizes, fonts, colours, opacities (LVGL 0–255), transition timeline, close timer |
| `Scenes.dc.html` | All seven scenes plus the link/night states, 1:1 |
| `Main.dc.html` | Clickable prototype (hook up / hook down / MODE, link and night toggles) |

They are Design Component pages (`.dc.html`): they render inside the Claude
Design canvas, which supplies `support.js` and resolves `<dc-import>`. Opened
straight in a browser they show the markup only.

## Decisions taken in the design pass

- No overlay layer: the background is a 2-stop horizontal gradient of the
  scene's two colours, each mixed 35% colour / 65% `#0A0B0D` (the cockpit's
  background). White text stays above 6:1 on every scene.
- Indicators anchored to the sides with a 20 px margin: `AMBIENT` top left,
  link dot (+ `SEARCHING` / `NO RESPONSE`, + moon at night) top right,
  position column on the right edge.
- Close timer: 3 px bar across the full width on the bottom edge, shrinking
  towards the centre over 5 s, restarted on every press.
- Three fonts: Space Grotesk SemiBold 16 (status), Medium 20 (previous /
  next), Bold 52 (scene name).
- Scene change: the outgoing name slides up 16 px and fades in 120 ms
  (ease-in); the incoming one comes from 16 px below in 140 ms, starting at
  60 ms (ease-out). Background, position and timer change instantly.
