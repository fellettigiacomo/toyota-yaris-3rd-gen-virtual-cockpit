# Screenshot renderer

Regenerates the screenshots the top-level README shows, straight from the real
LVGL UI — no SDL, no window, no board. Every pixel comes out of the same
`build()` / `update()` the firmware calls, so these frames are the cluster,
not a mockup of it.

```sh
cd firmware/sim/screenshot
./render.sh
```

That builds, plays the scenes, and writes `screenshots/*.png` at the panel's
native 640×172.

`./build/screenshot screenshots maintenance` (after one `render.sh`) renders
only the maintenance frames, in seconds; convert them with
`python3 topng.py screenshots/*.rgb`. `./build/screenshot screenshots welcome`
renders the profile frames, also in seconds: it boots with three profiles
made, as the page would, which the main run must not (a new board has none),
so `render.sh` runs it as a second pass.

**It takes a couple of minutes**, most of it the efficiency scene. The UI
modules integrate against `millis()`, so the scenes run in real time rather
than fast-forwarded — and the efficiency screen's EV share is weighted by
distance, so the only way to reach a given split with a plausible trip behind
it is to actually drive the distance.

## What gets rendered

| File | Scene |
|---|---|
| `01_cockpit.png` | 64 km/h in D, engine running, 68% SOC, 19% PWR |
| `02_energy_flow.png` | Hybrid drive — engine and motor both driving the wheels |
| `03_efficiency.png` | ~2 km covered, 72% of it electric |
| `04_gmeter.png` | Trail-braking into a right-hander, after a drive that fills the peaks |
| `07_ambient_riviera.png` | LED screen opened with a long MODE: the default scene, WLED connected |
| `07_ambient_velvet.png` | One scene on: VELVET DRIVE |
| `08_ambient_northern_night_searching.png` | One more scene on, low beam on (moon), WLED being searched for |
| `09_ambient_white_no_response.png` | The lightest scene, WLED not answering |
| `10_ambient_off.png` | OFF: dark background, muted name |
| `11_maint_connecting.png` | Maintenance mode opened (lower phone button held): joining the hotspot |
| `12_maint_downloading.png` | A new build coming from GitHub |
| `13_maint_online_updated.png` | Back after the restart, on the hotspot: the page's QR code |
| `14_maint_online_up_to_date.png` | Same, nothing to update |
| `15_maint_hotspot.png` | Saved network missing: the cockpit's own network, its join code |
| `16_maint_check_failed.png` | On a network with no internet |
| `17_maint_syncing_leds.png` | Back from an update with other LED scenes: sending them to WLED |
| `18_welcome_boot.png` | Boot with profiles: the splash gives way to the first one's welcome over the blurred cockpit |
| `19_welcome_reveal.png` | The welcome going: the words gone, the blur clearing, the gauges sweeping |
| `20_welcome_switch.png` | Upper phone button held: the second profile, on the energy-flow screen, Latin-1 name |
| `21_welcome_long_name.png` | The third: 16 characters, the most a name can have, still on one line (a wider one puts "Welcome," above it) |
| `22_no_profiles.png` | The button held with no profiles made |
| `23_maint_updating_wled.png` | The cockpit up to date, WLED not: its new version on the way |
| `24_maint_wled_restarting.png` | WLED has it, and is restarting |
| `25_maint_wled_updated.png` | Back on the hotspot, WLED on the new version |
| `26_maint_key_setup.png` | The key's guided set-up is open: the page has the steps |

## Notes on the scenes

The scenes are scripted `VehicleState` sequences, not canned frames, so they
have to satisfy the same logic the car does:

- **The cockpit is rendered first, and never from a standstill.** `AccelTimer`
  arms itself at zero speed, so a scene that jumped from 0 to 64 km/h would
  latch a bogus 0–50 result and replace the gear letter with it.
- **The G-meter scene has to earn its axes.** `screenshot.cpp` provides its own
  `Imu::` rather than linking `src/imu.cpp`, and it deliberately does *not*
  hand the calibration pre-aligned axes: it synthesizes what a real
  accelerometer would have measured and rotates it through an arbitrary
  mounting (yaw 35°, pitch 20°, roll 10°). The scene then drives a standstill,
  a launch, braking and both corners so `g_meter.cpp` can find level, learn
  which way is forward, and fill the peak tiles — exactly as it would in the
  car.
- **Maintenance states are set, not played.** The network side
  (`src/maintenance.cpp`) needs a radio; `../maintenance_sim.cpp` stands in
  for it, and the scene sets each state on it. The screen drawing them is the
  real one, and the QR codes in the frames decode (checked with OpenCV).
- **Screens are cycled through the real BOOT-button path**, debounce included,
  rather than by reaching into `AppUi`'s internals. The LED screen is opened
  and scrolled the same way, with the steering-wheel events the sampling task
  would queue (`../steering_buttons_sim.cpp`).

This is why the renderer is worth having beyond documentation: it exercises
the parts that are otherwise only testable in a moving car. It has already
caught a real bug — the G-meter's level capture was being tilted by braking to
a halt, which showed up here long before the code reached a vehicle.

## Requirements

CMake ≥ 3.16, a C++17 compiler, and Python 3 (standard library only — the
converter uses `zlib` and `struct`). LVGL 8.3.11 is fetched automatically,
the same version `platformio.ini` pins for the firmware and `../CMakeLists.txt`
uses for the simulator.
