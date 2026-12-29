# Keyless entry: what is known, and how to build it

The idea: the car unlocks when its owner walks up with a Bluetooth remote, and
locks when they walk away. The car's side is solved: **a module on the CAN bus can
lock and unlock this car, asleep too**, with the frame that a press of the remote
makes. Tried on the car on 2026-12-27 and 28. The Bluetooth side has its hardware,
ordered on 2026-12-29, and no code yet: start from [The remote](#the-remote) and
[What to write](#what-to-write).

Nothing in the repository transmits on the car's bus any more. The code of the
tests is in the history: see [Code to start from](#code-to-start-from).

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

## The module in the car

- **The cockpit itself.** It runs on permanent 12 V, tried on the car on 2026-12-29:
  it stays powered and the screen goes dark with the car off. Its
  [parking mode](../../README.md#parking-mode) already listens to the bus then, so
  looking for the remote goes there (`listen()` in `firmware/src/parking.cpp`).
- **Deep sleep is in the way**: 10 s after the bus goes quiet the ESP32 deep sleeps,
  and only the bus or BOOT wakes it. With its radio off it cannot hear the remote,
  so with a remote paired it has to scan, all the time or in short windows. That
  costs battery: measure both the present consumption and the new one.
- If it proves too much for the cockpit, a small ESP32 of its own, always powered from
  the 12 V, with a 3.3 V CAN transceiver on the same two wires.
- **Listen-only except while sending**, as the tests did: a node that does not
  transmit cannot disturb the car. The legacy TWAI driver has to be uninstalled and
  installed again to change mode. Any node acknowledges a frame, the Simplesoft
  box included, so an acknowledge proves little.
- **When not to send**: with the car on (`0x0B4` on the bus), moving, out of P
  (`0x127` byte 5, high nibble, not 0) or, to lock, with a door open (`0x620`
  byte 5: `20` FL, `10` FR, `04` RL, `08` RR). `0x631` with the car on has not
  been tried.
- **It must let the car sleep**: the bus counts as asleep after 3 s of silence, and
  every frame sent wakes it. Its own consumption on the 12 V battery, a small one
  on the hybrid, has to be measured.
- Wiring: an SN65HVD230, on the wires the cockpit uses or on OBD-II pins 6 (CANH),
  14 (CANL) and 4 or 5 (ground). RS to GND, or it does not transmit; 120 Ω jumper
  open. If nobody acknowledges, check RS and the TX wire first.

## The remote

Separate from the original key, on the same key ring. The original stays as it is,
because **it is what starts the car**.

| Part | |
|---|---|
| Board | [Seeed XIAO nRF52840 Sense](https://wiki.seeedstudio.com/XIAO_BLE/), USB-C, 21 × 17.8 mm |
| Battery | EEMB LP502030, 3.7 V 250 mAh LiPo with protection, 32 × 20.5 × 5.3 mm, 250 mA charge at most; red +, black − |
| Case | to be designed and printed |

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
- **Flashing**: over USB-C, no probe. If the port does not show up, two quick presses of
  reset bring up a USB drive that takes a `.uf2`.
- **Which framework**: Zephyr's `xiao_ble/nrf52840/sense`, or Arduino with *Seeed nRF52
  Boards*, the one Seeed recommends for Bluetooth and low consumption, not the
  *mbed-enabled* one.
- **Consumption**: the 2 MB flash chip on the board has to be put into deep power-down
  (command `0xB9`, example on Seeed's page). Measure on battery, with the USB out.

### How it should work

- **A code that changes every time**, authenticated with a key that only the two
  share (AES), with a counter so that a recorded one is refused. An advertisement
  that is always the same can be copied by anybody.
- **Two distances**: unlock above a signal strength, lock below a lower one and
  only after a few seconds, or it will go back and forth at the edge. The
  strengths are to be measured in a pocket, around the car and at 5 and 10 m.
- **Silent when still**, with a motion sensor: it saves the battery, and at home
  nobody can relay the signal to the car. While it is being carried that remains
  possible, as with every keyless car. It opens the doors, but does not start the
  car.
- **A remote gone silent may only be lying still in the car or near it.** Silence alone
  is not walking away: decide what locks the car, and never lock with the car on.
- **The original key is the way in if this fails**: battery flat, lost pairing, a
  crash. Keep it on you during the tests.

## What to write

1. **The remote's firmware**, in a folder of its own (`remote/`, say): asleep until
   it moves, then a Bluetooth advertisement with the counter, its authentication
   code and the battery's level.
2. **The cockpit's receiver**: scan, check, and measure the signal strength first,
   only logging it. There is no Bluetooth in the firmware yet; while driving, the
   radio is also used by ESP-NOW for the cabin LEDs.
3. **Locking and unlocking** in the cockpit, from the code at the
   [end of this page](#code-to-start-from), once 1 and 2 are reliable.
4. **Pairing**: the shared key is made on the devices and stays in their flash (NVS on
   the cockpit). **Never in this repository**, which is public, as are its releases.
   The counter must survive a flat battery and a restart, on both sides.

The README says that the firmware cannot send anything to the car: to be corrected
with step 3. A push to `main` publishes a release that the cockpit can install, so
work on a branch until it has been tried.

## Still to be seen

- After a night or more: some ECUs may sleep deeper than after half an hour.
- Whether the real remote still works at the first press after ours: its own
  count may be one that we have just sent.
- Whether the car goes back to sleep as quickly after an unlock, and whether it
  locks itself again if no door is opened.

## Code to start from

Taken out of the firmware once the tests were done, and still in the history:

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
