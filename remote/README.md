# The key

Firmware for the Bluetooth key of the [keyless entry](../re/docs/keyless_entry.md):
a [Seeed XIAO nRF52840 Sense](https://wiki.seeedstudio.com/XIAO_BLE/) with a small
LiPo, on the key ring next to the original key. It says that it is there while it is
being carried, and answers what the cockpit asks it. What is near, what is far and what
to do about it is the cockpit's business
([`firmware/lib/keyless`](../firmware/lib/keyless)).

## Putting it on the board

1. Download `remote.uf2` from the
   [firmware-latest release](https://github.com/fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit/releases/tag/firmware-latest).
2. Connect the board to a computer over USB-C and press its reset button twice, quickly.
   A drive called `XIAO-SENSE` appears.
3. Copy the file onto it. The drive goes away by itself, which some computers complain
   about, and the light goes green for three seconds. To pair it, press the reset button
   once more.

The same again for an update: the pairing stays. The rest, pairing included, is on the
cockpit's [maintenance page](../README.md#maintenance-and-updates), card *Key*.

## The light

Only after a reset.

| | |
|---|---|
| Green for 3 s | all well |
| Red, 1 flash | the motion sensor does not answer |
| 2 | the motion sensor cannot wake the chip up |
| 3 | the secret cannot be stored |
| 4 | Bluetooth does not start |
| 5 | battery nearly empty: charge it |
| 6 | the encryption self-test fails |

The flashes come three times over, one fault after the other. With the motion sensor
out of order the key does not know when it is being carried: it works for half an hour
after a reset, then goes silent.

## What it does

- **Lying still it is silent**: no Bluetooth at all. Moved, it advertises four times a
  second at +8 dBm, until 60 s after the last movement. Before it goes silent it
  tells the cockpit, if connected, that it is lying still.
- After a reset it goes on for 30 minutes, moving or not: for the guided set-up.
- **It pairs only in the first 60 s after its reset button was pressed** (or power came
  on), once, and only over an encrypted connection (LE Secure Connections). A new pairing replaces
  the old one.
- It answers a challenge of 16 random bytes with an AES-CMAC of it, made with the
  secret only it and the cockpit have, and its movements and battery in the same
  answer. Nothing it has said once is of any use later.
- Its Bluetooth name is `Tag`, which says nothing. Its address and service do not
  change, so whoever has a receiver can recognise it while it is being carried.
- A watchdog restarts it if it hangs. Every five minutes it checks its motion sensor,
  and starts it again if it has stopped answering or lost its settings.

## The case

![What goes where, the board in the top shell, the closed case](../3d/key/key_case.png)

Two shells that snap together, without screws or metal, a separator between battery
and board, and a small lever for the reset button: 36.7 × 26.2 × 13.9 mm. The antenna is
1 mm past the battery's edge, with nothing under it. Drawn around Seeed's 3D model of
the board and the largest battery in the data sheet; not printed yet.

> **The battery is a LiPo pouch in a thin plastic case.** Do not sit on the key or carry
> it in a back pocket, and do not leave it in a hot car. If the battery is swollen,
> dented, punctured or hot, stop using and charging it.

| In [`3d/key/`](../3d/key) | |
|---|---|
| `key_case_test.3mf` | the corner with the USB-C, the lights and the reset, and four levers: print this first |
| `key_case.3mf` | both shells, the separator and the four levers, lying as they are printed |
| `key_case.step` | both shells, the separator and lever 2, for Fusion 360 |
| `key_case.py` | the source: every size is at the top, `python key_case.py` writes the rest |

### Printing it

ABS, 0.4 mm nozzle, 0.2 mm layers, 3 walls, 5 layers top and bottom, 30 % infill, no
supports, as the parts lie in the file. PrusaSlicer may warn of floating bridge anchors in
the top shell: leave supports off. About 5 g and 47 minutes, and 1 g and 9 minutes for the
test piece. No filament with carbon or metal in it: it shields the antenna. Black is fine,
the lights have holes of their own.

| | ABS |
|---|---|
| Nozzle | 245 to 255 °C, as the spool says |
| Bed | 100 to 110 °C |
| Fan | 0 to 20 %, more only on bridges |
| Printer | closed, away from draughts; air the room |
| Scale | 100.5 % on every part, or the slicer's shrinkage compensation, not both |
| Brim | only if the corners lift, 2 to 3 mm |

ABS shrinks as it cools. Measure the test piece's long side: 20.4 mm. If it is shorter,
raise the scale a little, and use the same scale for everything. The finished case is
36.65 mm long. Do not smooth it with acetone: it rounds off the snaps, the lever and the
slots.

The snaps are what ABS likes least, the back one most of all: its layers must be well
fused. Close and open the empty case once, before the battery goes in. If it cracks or its
layers part, print it again with a hotter nozzle and less fan. PETG does as well: 240 °C,
bed at 80 °C, fan at 30 to 50 %, no scaling.

Before printing, measure these, and change them in `key_case.py` if they are larger:

| | At most |
|---|---|
| Battery, without its wires | 32.0 × 20.5 × 5.3 mm |
| Board | 20.95 × 17.8 mm |
| Board and USB-C together, in height | 4.46 mm |
| Cable's plug, the plastic part | 12.3 × 6.5 mm |
| Cord for the key ring | 2 to 2.5 mm thick |

**The lever.** Seeed gives two heights for the reset button, 0.73 and 0.53 mm, so there
are four levers, with one to four notches underneath; each presses 0.1 mm further than
the one before. Put the board in the test piece with each: the right one is the lowest
number that clicks every time. It should be 1 or 2, or 3 or 4 with the lower button.
One that is too long keeps the button pressed.

### Putting it together

Everything goes into the top shell, lying upside down. The bottom shell closes it.

1. Put the program on the board and try it, over USB-C: it is easier now. Then unplug it.
2. Check with a multimeter which wire of the battery is the plus: do not trust the
   colours alone. Shorten the wires to 14 or 15 mm, **one at a time**: the two bare ends
   must never touch each other. Solder plus to the pad marked `BAT+` and minus to `BAT-`,
   on the board's back. Less than 1 mm of solder, no spikes and no loose strands.
3. Cover the pads and the rest of the board's back with one layer of Kapton tape, not past
   its edges.
4. Put the lever in its slot, front end first and tilted. It must move freely.
5. Lay the board in, components down, 2 mm away from the USB-C opening, and push it
   forward until the USB-C is in it.
6. Lay the separator on the board, raised side towards it, against the USB-C's wall and
   the cord's corner. The wires go through its notch.
7. Fold the battery over it. The wires stay at that end, in the middle, not under the
   antenna, and not between separator and battery.
8. Press the bottom shell on, the back first, then the ends and the front, until each
   side snaps. If it does not go down, a wire is in the way: do not force it.
9. Cut 12 cm of strong nylon or polyester cord, 2 to 2.5 mm, and melt its ends **away from
   the case**: no flame near the battery. Pass it in through one window, around the corner
   post and out of the other, knot it well, and hang the key ring on it.
   The cord also keeps the shells together. **Never put the metal ring itself through the
   windows:** it is a lever, and the battery is under it. Change the cord when it frays.

The hole with the lightning bolt next to it is the charging light, the other one the
status light. Close each with a 3.3 mm piece of clear 1.75 mm filament and a trace of
glue: the light still shows, and nothing gets in to the board.

The reset is the long slot on the other side of the USB-C: press it with a nail or a paper clip. Never
push anything into the round holes.

**To open it**, take the cord off, and turn a small flat screwdriver in the notch at
the end opposite the cord, then in the one at the back. Do not push it in further than
the wall: the board is right behind.

## Battery

Estimates from the data sheets, for 250 mAh; not measured yet.

| | Average | |
|---|---|---|
| Silent | about 15 µA | over a year |
| Advertising, being carried | about 0.15 mA | |
| Connected | about 0.3 mA | |

Carried two hours a day, a charge should last 9 to 12 months on paper; expect less.
Charge it over USB-C, and press its reset button once after pulling the plug: whether
the chip goes back to its lowest consumption by itself after USB has not been measured. The page shows how much is left.

## Building it

```sh
cd remote
pio run        # .pio/build/xiao/remote.uf2
```

PlatformIO's platform does not know the board: its definition (`boards/`), variant
(`variants/`) and linker script (`linker/`, for SoftDevice S140 7.3.0, the program
from `0x27000`) are here. `scripts/uf2.py` checks the file it makes: family
`0xADA52840`, nothing outside the program's own space.
