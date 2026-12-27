# door-lock-test

In-car test for one question: does this car lock and unlock its doors on a
CAN diagnostic command, both awake and **asleep**? The answer decides how a
keyless entry module could work the locks.

> **This firmware transmits.** Everything else in this repository only
> listens. It stays listen-only until you type a command, sends that one
> request (three attempts at most) and goes back to listening. It refuses to
> send if the car is moving or not in P. Use it parked only.

## The command

Request on `0x750`, answer on `0x758`:

| | Data |
|---|---|
| `lock` | `40 05 30 11 00 80 00 00` |
| `unlock` | `40 05 30 11 00 40 00 00` |
| `probe` (a read) | `40 02 21 14 00 00 00 00` |

The first two are [reported to work](https://priuschat.com/goto/post?id=1756198)
on a Prius Plug-in and a Prius+. No report was found for the Yaris XP130, and
[another project](https://github.com/cydia2020/toyota-can-bus-multitool)
has `80` and `40` the other way round, untested.

The probe is a request already seen on this car, on `0x770`, in
`usb_20261117_065425.log`, where ECU `40` answered it.

## Wiring

An SN65HVD230 on the same two CAN wires the dashboard uses, or on OBD-II
pins 6 (CANH), 14 (CANL) and 4 or 5 (ground). RS to GND, 120 Ω jumper open.

| Board | Environment | TX | RX |
|---|---|---|---|
| The cockpit's own (already wired) | `waveshare-esp32s3-lcd349` (default) | GPIO1 | GPIO2 |
| Any classic ESP32 dev board | `esp32dev` | GPIO21 | GPIO22 |

Power the board from a laptop over USB, so it stays on with the car off. The
cockpit's screen stays dark during the test; its profiles and WiFi are kept.

## Build and flash

```sh
cd re/door-lock-test
pio run -t upload                 # the cockpit's board
pio run -e esp32dev -t upload     # or a dev board
pio device monitor
```

The monitor also saves the session to `platformio-device-monitor-*.log`.
To put the dashboard back: `cd firmware && pio run -t upload`.

## Procedure

Keep **a window open and the key in your hand** throughout.

**1. Listen only.** Car on, in P, doors closed. Type nothing: lock and unlock
with the switch on the driver's door and watch `0x638`. If byte 2 goes
`1f` → `00` → `1f`, it is the lock state. Then switch the car off, step out
with the key and do the same with the remote: this shows whether the bus
wakes up for it, and how long it takes to go back to sleep (`[bus] asleep`).

**2. Car on.** Type `probe`, then `lock`, then `unlock`.

**3. Car off.** Close the doors, wait for `[bus] asleep`, then `lock` and
`unlock`. Repeat after about 5 and 30 minutes: ECUs can drop into a deeper
sleep later on. Each time, check that `[bus] asleep` comes back. If it does
not, the test is keeping the car awake and draining its 12 V battery.

## Reading the result

| Output | Meaning |
|---|---|
| `answer: positive`, and the doors move | It works. Note which command did what |
| `answer: refused, code …` | The ECU is there but rejects it in this state |
| `answer: none`, probe answered on `0x770` only | Wiring is fine, but nothing listens on `0x750` |
| `acknowledged on the bus: NO`, car on | Wiring: CANH/CANL swapped, no ground, or RS not on GND |
| `acknowledged on the bus: NO`, only with the car off | A CAN frame does not wake this car |

The acknowledge comes from any node on the bus, the Simplesoft box included:
only the answer and the doors tell whether the command was taken.

If the doors do not move with the car asleep, the way out is a spare original
remote inside the car, its buttons pressed by the ESP32.

## Status

Not run on the car yet. The code was exercised on a PC against the recorded
logs and a simulated car (asleep, refusing, silent, moving).
