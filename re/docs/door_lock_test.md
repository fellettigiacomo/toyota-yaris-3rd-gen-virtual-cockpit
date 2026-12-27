# Door lock test

**2026-12-27: it works.** `80` locks and `40` unlocks, first try. Still open:
whether also with the car asleep (step 4), and the hazards (step 3).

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
| Hazards on | `40 05 30 14 00 40 00 00` |
| Hazards off | `40 05 30 14 00 00 00 00` |
| Probe (a read) | `40 02 21 14 00 00 00 00` |
| List of what can be controlled | `40 02 30 00 00 00 00 00` |

The first two were [reported to work](https://priuschat.com/goto/post?id=1756198)
on a Prius Plug-in and a Prius+; [another project](https://github.com/cydia2020/toyota-can-bus-multitool)
has `80` and `40` the other way round, untested and wrong for this car. The
probe is a request already seen on this car, on `0x770`, in
`usb_20261117_065425.log`, where ECU `40` answered it; it is sent on both IDs.

A diagnostic lock does not go through the remote's receiver, so the car does
not flash its hazards by itself: that takes a command of its own. This one is
listed for the [previous Yaris, the XP9](http://www.hit-karlsruhe.de/aol2mime/toyota_yaris_xp9.htm),
and not known to work here. That page also says that bit `08` of setting `14`
is the remote's hazard answer-back, and this car answers `8a`: on, as seen.
*Lock* is followed by one flash and *Unlock* by two, only if the car confirmed
the command. "Off" is sent even if maintenance closes or the car drives off.

## Procedure

The radio's USB port goes off with the car, so run the whole test **from a
power bank**: unplug the cockpit from the radio first, never both at once,
and leave it on the power bank to the end, or the log is lost. The car's
ground then reaches the board only through the red SWG wire of the
steering-wheel buttons: before starting, check with a multimeter that the
board's GND has continuity with the car's bodywork. CAN needs it.

Keep **a window open and the key in your hand** throughout. Hold the lower
phone button to open maintenance, scan the code, open the test.

1. **Only listen.** Car on, in P, doors closed: lock and unlock with the
   switch on the driver's door. If `0x638` byte 2 goes `1f` → `00` → `1f`, it
   is the lock state. Then switch the car off, step out and do the same with
   the remote: this shows whether the bus wakes up for it, and how long it
   takes to go back to sleep.
2. **Car on, in P.** *Probe*, then *Lock*, then *Unlock*.
3. **Hazards.** *Hazards 3 s*: count the blinks. Several mean that they go on
   until "off", one that each "on" is a single flash.
4. **Car off, doors closed.** Pick *Asleep 1 min* and press *Lock*, then the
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
| `controls:` without `14`, or hazards refused | No hazards this way: wire the module to the hazard switch instead |
| `answer: none`, probe answered on `0x770` only | Sending works, but nothing listens on `0x750` |
| `acknowledged on the bus: NO`, car on | The transceiver's TX side: GPIO1 wire, or RS not on GND |
| `acknowledged on the bus: NO`, only with the car off | A CAN frame does not wake this car |

The acknowledge comes from any node on the bus, the Simplesoft box included:
only the answer and the doors tell whether the command was taken.

If the doors do not move with the car asleep, the way out is a spare original
remote inside the car, its buttons pressed by the ESP32.
