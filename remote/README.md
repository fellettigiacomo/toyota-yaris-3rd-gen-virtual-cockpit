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
   once more: a start after a copy takes no pairing.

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
