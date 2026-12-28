# Toyota Yaris Hybrid XP130 (2014, THS-II NoDSU) — Decoded CAN Signals

Quick reference for what has been reverse-engineered on this vehicle's CAN
bus. Full methodology and validation evidence: [`signal_findings.md`](signal_findings.md).
Machine-readable definitions: [`../../dbc/toyota_yaris_xp130_reversed.dbc`](../../dbc/toyota_yaris_xp130_reversed.dbc).

Capture point: factory head-unit connector (28-pin, CAN-H/CAN-L), 500 kbps.
Validated on two independent real-drive logs (~430s and ~440s).

## What we found

- Every gauge-relevant signal on the dash is decoded: speed, RPM, gear, turn
  signals, accelerator, brake, ambient temperature, and the CHG/ECO/PWR
  power-flow needle.
- The HV battery **SOC** and an explicit **EV-drive bit** are plain passive
  broadcasts — no active diagnostic polling needed.
- A high-resolution **fuel-consumption counter** exists, but it is not a fuel
  level gauge — no absolute tank level is available on this bus.
- HV battery **current** is broadcast next to the SOC. Remaining driving
  range is confirmed absent from this bus.

See [`capture_survey.md`](capture_survey.md) for the signals added by the sweep of all IDs: steering angle, yaw rate, accelerations, MG1/MG2 speed, wheel speeds, engine power, energy-monitor flags.

## Confirmed signals (validated on 2 independent logs)

| Signal | CAN ID | Field | Formula / meaning |
|---|---|---|---|
| Vehicle speed | `0x0B4` | `SPEED` | `(byte5<<8\|byte6) * 0.01` km/h |
| Engine RPM | `0x1C4` | `RPM` | signed 16-bit `* 0.78125` rpm |
| Gear (P/R/N/D/B) | `0x127` | `GEAR` | 4-bit enum, all 5 states observed |
| Accelerator pedal | `0x245` | `GAS_PEDAL` | `byte2 * 0.005` (0–1 = 0–100%) |
| ICE running (bit) | `0x245` | `ICE_RUNNING` | byte3 bit4, 98–99% agreement with RPM>50 |
| Brake pressed (bit) | `0x230` | `BRAKE_PRESSED` | single bit |
| EV drive (bit) | `0x498` | `EV_DRIVE` | byte5 bit7, on only while moving with ICE off |
| HV battery SOC | `0x49D` | `BATTERY_SOC` | 6 bits (`byte5` bits 1–0, `byte6` bits 7–4) `* 2` = % (observed 58–80%; coulomb-counts the current below; scale derived) |
| HV battery current | `0x49D` | `BATTERY_CURRENT` | `byte2` signed `* 2` = A, positive = discharge (scale derived from energy balance) |
| CHG/ECO/PWR indicator | `0x247` | `HSI_VALUE` / `HSI_ZONE` | % of gauge scale; **the sign comes from `HSI_ZONE`, not from byte[1]** — zone 12 = PWR side, byte[1] unsigned (sweeps past 155 at full throttle), zone 15 = CHG side, byte[1] two's complement clamped at -100 (raw 156), zones 4/6 = zero. The two sides' raw ranges overlap, so inferring the sign from byte[1] alone flips full PWR into full CHG. Display halves the raw value on the PWR side (PWR% = raw/2, CHG unchanged) — the ECO/PWR boundary is only the midpoint of the real gauge's PWR sweep, not its top. See `signal_findings.md` |
| Turn signals | `0x614` | `TURN_SIGNALS` | 2-bit enum (+ hazard bit) |
| Door locks | `0x638` | `UNLOCKED` | byte 2, low 5 bits: `1f` unlocked, `00` locked; see [`keyless_entry.md`](keyless_entry.md) |
| Remote | `0x631` | `PRESSED` / `PRESS_COUNT` | only when it is pressed, car off: 1 lock, 2 unlock; the count goes 0 to 3 |
| Hazards for the remote | `0x623` | `LOCKED_LIGHT` / `UNLOCKED_LIGHT` | byte 7, `20` and `40` |
| Odometer (total) | `0x611` | `ODOMETER` | 20-bit, km/miles unit flag — NOT remaining range |
| Parking / low / high beam | `0x622` | `PARKING_LIGHT` / `LOW_BEAM` / `HIGH_BEAM` | bits 28/29/30 (byte3 bits 4/5/6). Confirmed on the car 2026-12-04 by sweeping the stalk off → parking → low → high → flash, payload logged on every change (`signal_findings.md`): parking sets 28, low 28+29, high 28+29+30; flash-to-pass sets 30 like high beam; fog/AHB not exercised. The cockpit reads `LOW_BEAM` as "dark" (ambient-LED night level, dimmed backlight) |
| ~~Ambient/outside temperature~~ (wrong: read 27 °C at a real 7 °C, see `capture_survey.md`) | `0x442` | `AMBIENT_TEMP` | `byte0 - 40` = °C, scale confirmed against real readings; not shown on the cluster (outside air temp, not engine/coolant temp) |

## Strong hypotheses (semantics solid, exact scale/units not fully confirmed)

| Signal | CAN ID | Field | Notes |
|---|---|---|---|
| Brake pedal (analog pressure/position) | `0x224` | `BRAKE_VALUE` | 16-bit, strongly correlated with brake bit |
| ~~Coolant temperature~~ | `0x618` | `TEMP_RAW` | in doubt: falls again after the car stops in `session_0047`; see `capture_survey.md` |
| Second temperature (oil/CVT/HV pack?) | `0x3B9` | `TEMP2_RAW` | correlates with elapsed time and coolant temp |
| Longitudinal accel/torque demand | `0x320` | `ACCEL_DEMAND` | signed, positive on acceleration, negative on braking/coast |
| Fuel consumption counter | `0x3A0` | `FUEL_COUNTER_RAW` | decrements with ICE-on runtime, NOT a tank-level gauge; likely low byte of a wider register |

## Present but not independently validated (inherited from opendbc, message exists at expected layout)

- `0x620 SEATS_DOORS` — door open / seatbelt bits
- `0x399 PCM_CRUISE_SM` — cruise control state
- `0x3B7 ESP_CONTROL` — traction/VSC disable, brake lights

## Ruled out / excluded (documented so they aren't re-investigated)

- `0x4A7` byte2 — was decoded as the SOC (`* 0.5`): rises with the engine running, falls with it stopped even under regen, and reads 108 at every start. Engine-side, probably a modelled exhaust/catalyst temperature
- `0x4A8` byte2 top-3-bits — looked like a battery bar level: cyclic counter (wraps every 60–100s)
- `0x4A2` `CHASSIS_BRAKE2` — looked like battery power: actually a second brake/ABS-VSC signal
- `0x612` byte5, `0x619` byte6, `0x63B` byte6 — unstable or heartbeat-like, not physical signals
- `0x4AC` byte6 — free-running 4.5s-on/4.5s-off oscillator (9s period), not an event/status signal

## Confirmed absent from this bus (not obtainable by passive listening)

- **Remaining driving range (km)** — only the total odometer exists; likely computed inside the instrument cluster only
- **HV battery voltage / temperature** — not identified (`0x49D` byte0/byte1 look like pack voltage but have no scale); Prius-style diagnostic IDs (0x03B/0x3CB/0x529) are absent on this platform

## Architecture note

Signals `0x498`–`0x4AF` are an undocumented Toyota hybrid-powertrain telemetry
family (matches opendbc's opaque `ENG1D5x`/`CGW` gateway frames, absent on
non-hybrid Toyota models) — this is where SOC and hybrid status live. With
SOC, EV-drive, ICE-running and the power-demand signal above, the aftermarket
Simplesoft CAN-bus box's energy-flow display can be fully reconstructed from
passive listening alone, no active diagnostics needed.
