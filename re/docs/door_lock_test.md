# Door lock test

**Known so far** (2026-12-27 and 28):

- The diagnostic command locks and unlocks, with the car on and off, answered in
  about 10 ms. `0x638` byte 2 goes `1f` (unlocked) to `00` (locked) and back.
- It wakes the car up: after 59 s of silence the first frame started the bus and
  the second, 0.75 s later, was answered. The doors were locked already, so an
  unlock from asleep is still to be seen.
- After a lock by the **remote**, the diagnostic unlock does nothing: see below.
- The remote's press is on the bus, on `0x631`. Sending it is the next test.

Temporary. One question: does this car lock and unlock its doors on a CAN
frame of ours, both awake and **asleep**? The answer decides how a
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
| The remote's lock | on `0x631`: `18 80 53 02 00 0a 00 00` |
| The remote's unlock | on `0x631`: `18 80 53 04 00 0a 00 00` |
| The remote released | on `0x631`: `18 80 53 00 00 0a 00 00` |
| Hazards for locked, unlocked | on `0x623`: `19 80 00 00 00 00 00 20`, `… 40` |

The first two were [reported to work](https://priuschat.com/goto/post?id=1756198)
on a Prius Plug-in and a Prius+; [another project](https://github.com/cydia2020/toyota-can-bus-multitool)
has `80` and `40` the other way round, untested and wrong for this car.
ECU `40` was already seen answering the radio on `0x770` in
`usb_20261117_065425.log`.

### The remote

Pressing it, car off, makes this on the bus (five presses, 2026-12-28; `0x631` is
in no other log):

| After | Frame | |
|---|---|---|
| 0 | `631 18 80 53 02 …` | the press: `02` lock, `04` unlock |
| 5 ms | `621 11 80 21 …`, `… a1 …` for unlock | `78` and `f8` when it is the diagnostics |
| 15 ms | `638 13 80 1e …`, then `00` | the locks move |
| 0.02 to 0.1 s | `623 19 80 … 20`, `40` for unlock | the hazards |
| 0.3 to 0.5 s | `631 18 80 53 00 …` | released |

Byte 5 of `0x631`, `0a` above, was `1a`, `02`, `0a`, `12`, `1a` in turn, locks and
unlocks alike: bits 3 and 4 count the presses, 0 to 3 and round again. There is
nothing else in the frame that changes. *As the remote* sends the press with the
next count, the release 0.4 s later, and if the locks have not moved tries the
other counts.

After a lock by the remote the body ECU still answers the diagnostic unlock, but
with `40 03 70 11 00` instead of `40 02 70 11`, and nothing moves; a diagnostic
lock on top does not change that. The remote's unlock ends it. Presumably the
same protection that, on many cars, keeps the inside button from unlocking a car
locked from outside. So a module that only had the diagnostics could not open a
car its owner has locked with the remote.

### The hazards

Two ways to flash them without the remote:

- `0x623`, the frame that follows the remote's press. Once for `20`, twice for
  `40`, with the car off. Used after the diagnostic lock and unlock, once `0x638`
  says that the locks have moved.
- The turn signal relays, `40 05 30 15 00 00 30 00` and the same with `00`, as on
  the [XP9](http://www.hit-karlsruhe.de/aol2mime/toyota_yaris_xp9.htm): answered
  every time, but they light only with the car on. Dropped.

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

The radio's USB port goes off with the car, so run the test **from a
power bank**: unplug the cockpit from the radio first, never both at once,
and leave it on the power bank to the end, or the log is lost. The car's
ground then reaches the board only through the red SWG wire of the
steering-wheel buttons: before starting, check with a multimeter that the
board's GND has continuity with the car's bodywork. CAN needs it.

Keep **the key in your hand** throughout. Hold the lower
phone button to open maintenance, scan the code, open the test.

All with the car off and the doors closed. Watch the doors and the hazards each
time, and look at *Locks* on the page.

1. *As the remote*: **Unlock**, then **Lock**. Do the hazards flash by themselves?
2. Lock with the real **remote**, then *As the remote*: **Unlock**. This is what
   the diagnostics cannot do.
3. Lock and unlock with the real remote again: does it still work at the first
   press, after ours?
4. **Asleep.** Lock, pick *Asleep 1 min*, press *As the remote*: **Unlock**.
   Repeat with 5 and 30 minutes, as ECUs can drop into a deeper sleep later on.
   The phone can be locked meanwhile. Each time the bus must go back to sleep by
   itself: if it does not, the test is keeping the car awake and draining its
   12 V battery.

The cockpit can stay locked in the car: once the test has been opened on a page,
the network stays up for 3 hours without a page open instead of 10 minutes.

Save the log before unplugging the cockpit.

## Reading the result

| Log | Meaning |
|---|---|
| `answer: positive`, and the doors move | It works. Note which command did what |
| `answer: refused, code …` | The ECU is there but rejects it in this state |
| `the locks have not moved` | Taken or not, it did nothing: compare with the doors |
| `acknowledged on the bus: NO`, car on | The transceiver's TX side: GPIO1 wire, or RS not on GND |
| `acknowledged on the bus: NO`, only with the car off | A CAN frame does not wake this car |

The acknowledge comes from any node on the bus, the Simplesoft box included:
only the answer and the doors tell whether the command was taken.

If the doors do not move with the car asleep, the way out is the original remote,
its buttons pressed by a Bluetooth board.
