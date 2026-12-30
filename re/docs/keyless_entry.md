# Keyless entry

The car unlocks when its owner walks up with a Bluetooth key in their pocket, and
locks when they walk away. This page is how it works and why it is built so: what the
car takes on its CAN bus (tried on the car on 2026-12-27 and 28), and
[the firmware on both sides](#how-it-works), written and simulated on 2026-12-30 and
**not tried on the boards or on the car yet**: see [what is left to see](#still-to-be-seen).

- The key: [`remote/`](../../remote/README.md), how to load it and what its light says.
- The cockpit's side: `firmware/lib/keyless/` (decisions and protocol, shared with the
  key) and `firmware/src/keyless_*` (Bluetooth, CAN, storage, page).
- Setting it up: the *Key* card of the
  [maintenance page](../../README.md#maintenance-and-updates).
- Without the car: [`firmware/sim/keyless/`](../../firmware/sim/keyless/README.md).

## Locking and unlocking

Standard 11-bit IDs, 500 kbps, 8 bytes.

| | ID | Data |
|---|---|---|
| Wake up | `0x750` | `40 02 30 00 00 00 00 00`, answered on `0x758` with `40 06 70 00 …` |
| Lock pressed | `0x631` | `18 80 53 02 00 NN 00 00` |
| Unlock pressed | `0x631` | `18 80 53 04 00 NN 00 00` |
| Released | `0x631` | `18 80 53 00 00 NN 00 00`, same `NN` as the press |

`NN` is `02 + 8 × count`, where the count of presses goes 0, 1, 2, 3 and round
again, locks and unlocks alike: `02`, `0a`, `12`, `1a`. There is no other code in
the frame. Listen for the real remote too, and go on from its count.

1. Send the wake-up until `0x758` answers. The car is woken by the first one,
   which is acknowledged but not answered; the second, 0.75 s later, always was.
   Awake, the first is answered in about 10 ms.
2. Send the press once, and the release 0.4 s later. The release must always go
   out, whatever happens in between.
3. Read `0x638`: byte 2, low 5 bits, `1f` all unlocked, `00` all locked. **Only this
   says what the doors did**; an acknowledge or an answer does not.
4. If it has not changed in 1.5 s, press again with the next count, four times at
   most. It has never been needed.

From asleep, after 32 min 51 s of silence, the doors were all unlocked 1.04 s after
the first frame. Most of that is waiting before the second wake-up. The body's own
frames are back after 0.14 s, so there is room to go faster, not tried.

The car does the rest as for the remote, hazards included: one flash for locked,
two for unlocked. It goes back to sleep by itself, with the last frame 4.7 and
4.9 s after the command (seen twice, both after a lock).

### What the remote does

Six presses of the real one with the car off, and four of ours, in
[`remote_20261228.log`](../data/logs/remote_20261228.log) and
[`remote_asleep_20261228.log`](../data/logs/remote_asleep_20261228.log). `0x631` is
in none of the other logs.

| After | Frame | |
|---|---|---|
| 0 | `631` `18 80 53 02 …` | pressed; the real one repeats it every 50 ms |
| 3 to 13 ms | `621` `11 80 21 …` | `a1` for unlock; `78` and `f8` when it is the diagnostics |
| 14 to 38 ms | `638` `13 80 1e …` | the first door; `01` for unlock |
| 0.02 s unlock, 0.13 s lock | `623` `19 80 … 40` or `20` | the hazards |
| 0.2 s | `638` `13 80 00 …` | all the doors; `1f` for unlock |
| 0.2 to 0.5 s | `631` `18 80 53 00 …` | released, once |

Byte 1 of `621`, `623` and `638` stays `80` for about a second after a change, then
goes back to `00`.

### By diagnostics: second best

The body ECU also takes an input/output control on `0x750`, answered on `0x758`:

| | Data |
|---|---|
| Lock | `40 05 30 11 00 80 00 00` |
| Unlock | `40 05 30 11 00 40 00 00` |

It works with the car on and off. But **after a lock by the remote its unlock does
nothing**: the answer is `40 03 70 11 00` instead of `40 02 70 11`, and only the
remote's unlock ends it. It is probably the protection that, on many cars, keeps
the inside button from opening a car locked from outside. So a module with only
this could not open a car its owner has locked with the remote.

It does not flash the hazards either. These do, with the car off: `0x623`,
`19 80 00 00 00 00 00 20` for one flash, `… 40` for two.

The first two were [reported to work](https://priuschat.com/goto/post?id=1756198)
on a Prius Plug-in and a Prius+; [another project](https://github.com/cydia2020/toyota-can-bus-multitool)
has `80` and `40` the other way round, wrong for this car.

What else the ECU says it can control, asked with `40 02 30 00`, and
`40 03 a8 12 <id>` for the bits. The names are those of the
[previous Yaris](http://www.hit-karlsruhe.de/aol2mime/toyota_yaris_xp9.htm); only
the locks and the turn signals have been tried.

| ID | Bits | |
|---|---|---|
| `11` | `c0 80` | `80` lock, `40` unlock; second byte `80` tailgate |
| `12` | `80` | interior light |
| `13` | `80` | power windows allowed with the ignition off |
| `14` | `80` | buzzer. No `40`, the older car's hazards: refused, code `12` |
| `15` | `e8 c0` | tail lights, headlights, high beam, `08` daytime lights; fog lights, front and rear |

`40 05 30 15 00 00 30 00` turns on both turn signals, not in that list, and
`… 00 00` turns them off: answered every time, but they light only with the car on.
The length byte is `05`: `06` is refused for `14` and `15`.

## How it works

| | |
|---|---|
| Unlocks | the car is off and locked, the key comes from afar, is close enough, and has just answered right |
| Locks | the car is off and unlocked, the doors are closed, and the key, which has been close since the last one was shut, is heard going away while it moves |
| Never | with the ignition on, with a door open (to lock), more than 6 times in 10 minutes, or because the key is not heard any more |

**Until the guided procedure is done and one of its two switches is on, none of this
runs**: no Bluetooth, and nothing is ever sent on the bus.

### The key proves itself, each time

- The cockpit connects and sends 16 random bytes and what they are for; the key
  answers with their AES-CMAC (RFC 4493), its movements and battery included. It is
  asked about three times a second while connected, and once more, with "to
  unlock" or "to lock" in the question, right before each command. An answer is good
  for that question only: a recorded one is worth nothing. The first plan, a counter in
  the advertisement, could be recorded far from the car and used later.
- **Bluetooth's own bonding is not trusted, or used**: Arduino's BLE client, told by
  the other side that it has lost its key, drops the bond and pairs again by
  itself, with whoever that is. The secret is the project's own.
- At pairing the cockpit makes the secret and hands it over on a connection
  encrypted with LE Secure Connections, which the key checks. The key takes one only in
  the first 60 s after its reset button, and the cockpit gives one only to a key right
  next to it. It stays in the flash of the two: not in the log, not on the page, not in
  this repository. Whoever has either board in their hands can read it out over USB: a key
  that was lost, or a cockpit that was sold, is one to forget on the page or pair anew.
- What is left: **a relay** (two radios that carry the signal from a pocket to the car)
  works, as with every keyless car, though only while the key moves; and somebody
  active on the radio in the very minute of the pairing could get in between. Either
  opens the doors. It does not start the car: only the original key does.
- **Somebody can keep the car from locking by itself**, by drowning the radio or by
  staying connected to the key, which takes one connection at a time. Nothing opens for
  them, but the car stays as it was: hear it lock, or lock it with the original key.
- The diagnostics hold no secret, but they do tell when the car was parked and when the
  key came and went. Send them to whoever helps, not to a public page.

### Near and far

The signal's strength, smoothed, against two limits that the guided procedure
measures: *near* (at the car) and *far*, always at least 6 dB below the weakest the key
gets in the car or right next to it. If inside and 15 m away look too much alike, less
than 10 dB apart, locking stays off.

- "From afar" is: heard moving below *far* for two seconds (four after the original remote,
  or after lying still), or as the last thing before
  it was not heard for 30 s. Silence alone is not: a key asleep on the back seat is silent
  too, and the next bump would open the car. So the car may stay shut to somebody who
  left its range from one moment to the next, locked it by hand, and is heard again
  only when close to it: that takes the original key, or going 20 m away in the open.
- **A key that gets covered up sounds like one that goes away**: in a jacket in the boot,
  with the shopping on top, it loses 10 to 20 dB. So the key has to be at the car *after*
  the last door was shut before it can leave it, the boot included. That only works if the
  car reports its boot: which bit of `0x620` it is, if any, is not known, and the guided
  procedure does not allow automatic locking until it has seen one that is none of the
  four doors', and with the car asleep until then, as it will be on any day. The price: if
  somebody else shuts the last door when the key is already some metres away, the car
  does not lock.
- A key that has been lying still needs twice the time below *far*, and so does any once
  the boot has been open: they are more likely to be in the car, with somebody
  leaning on it. Whoever has stood at the car without a movement for minutes may find
  that it does not lock behind them.
- **Somebody who stays in the car with the key**, sits on it or plays with it, can make
  the car lock and unlock by itself. So can children bouncing in the back for minutes, with
  the key covered up in the boot. The inside handle opens the car all the same, and
  the same shaking usually unlocks it again.
- At home, with the car 5 to 10 m from where the key is carried about, it may unlock now
  and then. If the log shows it, raise *near* on the page.
- If the car locks itself again, 20 to 90 s later, because nobody has opened a door, a key
  next to it unlocks it again within two minutes, twice at most.
- Passing right by the parked car with the key in a pocket opens it, and it closes
  again behind you.
- **A lock or unlock with the original remote rules** until the key has gone away and
  come back, or the car has been driven.

### In the cockpit

- The search runs in [parking mode](../../README.md#parking-mode), `listen()` in
  `firmware/src/parking.cpp`, once a second or so (270 ms every 1.3 s; all the time in
  the first three minutes). The board does not deep sleep meanwhile. After 48 hours
  parked it stops searching until the next drive, and sleeps as before.
- Running, Bluetooth takes tens of KB of the internal RAM that the cockpit's display,
  Wi-Fi and updates need. So a start of the board is either with it (parked and
  searching, or the guided procedure) or without (the cockpit), and the board restarts
  between the two. Linked in, it costs every start 25 KB, most of it code: the USB dump's
  32 KB queue went to PSRAM for that.
- **Listen-only except while sending.** The driver is installed anew to transmit, and
  again to go back. The release of a press is noted down in RTC memory before the press
  goes out: a board that crashes in between sends it as the first thing at the next
  start.
- A release that nobody acknowledges is sent up to six times, half a second apart, and
  again when the car is next heard, or after ten seconds: three rounds at most.
- Two starts in a row that Bluetooth does not survive, or in which it or the CAN driver
  fails, switch the search off, until it is switched back on on the page. The rest goes on.
- Limits, times, search and the 48 hours are settings on the page. The log (what it did
  and why, signals, faults) is always on, in the flash partition called `spiffs`; the page
  downloads it with everything else worth knowing, and no secret.

### Consumption

From the data sheets, not measured: Bluetooth reception takes 93 mA on the ESP32-S3. At
one fifth of the time that is some 20 mA more, on top of an ESP32 that stays awake
(about 30 mA at 80 MHz): around 50 mA at 5 V, 25 mA at 12 V, a little over 1 Ah for 48
hours. **Measure it**, on a small hybrid's 12 V battery, before leaving the car for a week
with the limit raised.

## The key's hardware

Separate from the original key, on the same key ring. The original stays as it is,
because **it is what starts the car**.

| Part | |
|---|---|
| Board | [Seeed XIAO nRF52840 Sense](https://wiki.seeedstudio.com/XIAO_BLE/), USB-C, 21 × 17.8 mm |
| Battery | EEMB LP502030, 3.7 V 250 mAh LiPo with protection, 32 × 20.5 × 5.3 mm, 250 mA charge at most; red +, black − |
| Case | [`3d/key/`](../../3d/key): two printed shells that snap together, 36.7 × 26.2 × 13.9 mm, PETG; [printing and assembly](../../remote/README.md#the-case) |

The **Sense** is the one with the motion sensor. It is an nRF52840, not the newer
nRF54L15: examples for the XIAO nRF54L15 have other pins. Not an ESP32, which
[takes](https://forum.seeedstudio.com/t/ble-advertising-current-comparison-esp32c3-c6-s3-mg24-nrf52840/287847)
1.3 to 1.7 mA on average for one second of advertising a minute, against 7.2 µA.

### Pins

From Seeed's page and Zephyr's
[board files](https://github.com/zephyrproject-rtos/zephyr/tree/main/boards/seeed/xiao_ble),
not tried yet.

| | Pin | |
|---|---|---|
| Motion sensor, LSM6DS3TR-C | SDA `P0.07`, SCL `P0.27` | I2C, address `0x6A` |
| ... its power | `P1.08` | high = on, high drive; must stay on to wake the chip |
| ... its interrupt, INT1 | `P0.11` | active high |
| Microphone's power | `P1.10` | not needed: leave off |
| LED | red `P0.26`, green `P0.30`, blue `P0.06` | low = on |
| Charge current | `P0.13` | not driven 50 mA, low 100 mA; both fine for this battery |
| Battery voltage | `P0.31` (AIN7), enabled by `P0.14` low | **never `P0.14` high while charging**: `P0.31` may go over its limit |

There is a reset button and no other: any button has to be added.

### Working on it

- **Battery**: soldered to the BAT + and − pads on the back. Cut its connector off one
  wire at a time, or the two short. No converter needed. Get the firmware going
  on USB first.
- **Flashing**: over USB-C, no probe: two quick presses of reset bring up a USB drive
  that takes the `.uf2`.
- **Framework**: PlatformIO with Adafruit's nRF52 core, whose platform does not know this
  board: its definition, variant and linker script are in `remote/`.

## The cockpit's wiring

An SN65HVD230 on the wires the cockpit uses. **RS to GND, or it cannot transmit**; 120 Ω
jumper open. If the page says that nobody on the CAN bus acknowledged, check RS and the
TX wire first. Any node acknowledges a frame, the Simplesoft box included, so an
acknowledge proves little.

## Still to be seen

On the boards, for the first time:

- The key at all: pins, motion sensor, consumption, how long a charge lasts.
- How strong its signal is around, inside and away from this car: the guided procedure
  measures it, and it may turn out that it cannot tell a key in the boot from one 15 m
  away. Then it only unlocks.
- Bluetooth next to the phone's hotspot on the ESP32-S3, and the board's consumption
  while searching.

On the car:

- After a night or more: some ECUs may sleep deeper than after half an hour.
- Whether the real remote still works at the first press after ours: its own
  count may be one that we have just sent. The page says to press again.
- Whether the car goes back to sleep as quickly after an unlock, and whether it
  locks itself again if no door is opened; and if it does, whether opening only the
  boot keeps it from doing so, with the key put down in there.
- Which bit of `0x620` byte 5 the boot is. During the guided procedure the log has every
  change of that frame, whole: if it is not where it is looked for, it can be found there.
- Whether a car locked by us opens from the inside. The guided procedure has it tried,
  and does not allow automatic locking otherwise.

## The tests' code

In the history:

```bash
git show 6abee14:firmware/src/door_test.cpp
```

The last version, which did all of the above from the maintenance page: the
sequence, the wake-up, the count, the log. Its header and `can_decoder.cpp` of the
same commit have the switch between listen-only and transmitting.

```bash
git show 157b082:re/door-lock-test/src/main.cpp
```

A firmware on its own for any ESP32 with a transceiver, closer to what the module
will be, but written before `0x631` was known: diagnostics only.
