# Door lock test

**It works with the car on.** `80` locks and `40` unlocks, every time
(2026-12-27, three rounds): answered in about 10 ms, and `0x638` byte 2 goes
`1f` (unlocked) to `00` (locked) and back. The hazards can be flashed too, in two
ways (2026-12-28). Still open: all of it with the car off, and asleep.

Temporary. One question: does this car lock and unlock its doors on a CAN
diagnostic command, both awake and **asleep**? The answer decides how a
keyless entry module could work the locks. The code is
[`firmware/src/door_test.h`](../../firmware/src/door_test.h), the controls
are the *Door lock test* card of the maintenance page.

> **This transmits on the car's bus**, the only thing in the cockpit that
> does: only with maintenance mode open, on a button press, at a standstill
> in P, for a few seconds at a time. Whoever is on the same WiFi network as
> the page can press that button too. It comes out once the test is done.

## The command

Request on `0x750`, answer on `0x758`:

| | Data |
|---|---|
| Lock | `40 05 30 11 00 80 00 00` |
| Unlock | `40 05 30 11 00 40 00 00` |
| Both turn signals on | `40 05 30 15 00 00 30 00` |
| Both turn signals off | `40 05 30 15 00 00 00 00` |
| The remote's lock, unlock | on `0x623`: `19 80 00 00 00 00 00 20`, `… 40` |

The first two were [reported to work](https://priuschat.com/goto/post?id=1756198)
on a Prius Plug-in and a Prius+; [another project](https://github.com/cydia2020/toyota-can-bus-multitool)
has `80` and `40` the other way round, untested and wrong for this car.
ECU `40` was already seen answering the radio on `0x770` in
`usb_20261117_065425.log`.

### The hazards

A diagnostic lock does not go through the remote's receiver, so the car does
not flash its hazards by itself. Two ways to get them, both seen to work with
the car on:

- **The turn signal relays**, as on the
  [XP9](http://www.hit-karlsruhe.de/aol2mime/toyota_yaris_xp9.htm). *Lock* is
  followed by one flash and *Unlock* by two, only if the car confirmed the
  command. "Off" is sent even if maintenance closes or the car drives off.
- **The remote's own message.** On other Toyotas the smart key ECU announces
  the remote on `0x623` ([opendbc](https://github.com/commaai/opendbc),
  `CERTIFICATION_ECU`): byte 7, `20` for locked and `40` for unlocked, named as
  feedback lights. This car sends `0x623` too, once a second, `19` and zeros in
  every log so far; nobody pressed the remote in them, as far as is known.
  Sending `40` flashed the hazards. Sending `20` did not, but the driver's door
  was open, and it was unlocked and stayed so. Whether these only flash or lock
  and unlock too is not known: with everything unlocked already, `40` had nothing
  to unlock.

### What the body ECU can control

Asked on 2026-12-28 with `40 02 30 00`, and `40 03 a8 12 <id>` for the bits. The
names are the XP9's; only the locks and the turn signals have been tried.

| ID | Bits | |
|---|---|---|
| `11` | `c0 80` | `80` lock, `40` unlock; second byte `80` tailgate |
| `12` | `80` | interior light |
| `13` | `80` | power windows allowed with the ignition off |
| `14` | `80` | buzzer. No `40`, the XP9's hazards: refused, code `12` |
| `15` | `e8 c0` | tail lights, headlights, high beam, `08` daytime lights; fog lights, front and rear |

The turn signals' bits, `30` in the second byte of `15`, are not in that list,
and yet they work. Length `06` is refused for `14` and `15` alike.

## Procedure

The radio's USB port goes off with the car, so run steps 2 to 4 **from a
power bank**: unplug the cockpit from the radio first, never both at once,
and leave it on the power bank to the end, or the log is lost. The car's
ground then reaches the board only through the red SWG wire of the
steering-wheel buttons: before starting, check with a multimeter that the
board's GND has continuity with the car's bodywork. CAN needs it.

Keep **a window open and the key in your hand** throughout. Hold the lower
phone button to open maintenance, scan the code, open the test.

1. **Car on, in P, all doors closed.** *Lock*, then *Unlock*: one flash, then
   two? Then *Hazards alone*: does "remote's message, lock" work now, and do the
   doors move with it?
2. **Car off, doors closed: only listen.** Wait for the page to say *Asleep*,
   then lock with the **remote**, wait 20 seconds, unlock, wait again. Not a
   button on the page: this is to see what the remote puts on the bus.
3. **Car off.** *Lock*, *Unlock* and *Hazards alone* again.
4. **Car off, asleep.** Pick *Asleep 1 min* and press *Lock*, then the
   same with *Unlock*; repeat with 5 and 30 minutes, as ECUs can drop into a
   deeper sleep later on. The phone can be locked meanwhile. Each time the bus
   must go back to sleep by itself: if it does not, the test is keeping the
   car awake and draining its 12 V battery.

Save the log before unplugging the cockpit.

## Reading the result

| Log | Meaning |
|---|---|
| `answer: positive`, and the doors move | It works. Note which command did what |
| `answer: refused, code …` | The ECU is there but rejects it in this state |
| `acknowledged on the bus: NO`, car on | The transceiver's TX side: GPIO1 wire, or RS not on GND |
| `acknowledged on the bus: NO`, only with the car off | A CAN frame does not wake this car |

The acknowledge comes from any node on the bus, the Simplesoft box included:
only the answer and the doors tell whether the command was taken.

If the doors do not move with the car asleep, the way out is a spare original
remote inside the car, its buttons pressed by the ESP32.
