# Keyless entry without the car

The real code of [keyless entry](../../../re/docs/keyless_entry.md) on a computer, in a
made-up world (`world.h`): a car whose answers on the CAN bus are the ones recorded in
[`re/data/logs`](../../../re/data/logs), the key's own logic, a radio with distance,
walls, bodies and fading, and a clock that only moves when told to.

## The scenarios

```sh
cd firmware/sim/keyless
cmake -B build && cmake --build build -j
ctest --test-dir build -j4 --output-on-failure
```

AES-CMAC against the vectors of RFC 4493, the protocol, the settings and the log, then
arrivals, departures, keys left in the car and in the boot, lost connections, false
and repeated answers, the original remote, open doors, a sleeping bus, crashes in
the middle of a press and so on, each with many seeds. Some rules hold in all of them:
nothing is pressed with the car on, every press is released, nothing is sent
while listening only. About a minute; CI does it before every release.
`build/keyless_test <scenario> --seed=3 -v` plays one, with its log.

## The page

`page_server` serves [`web/index.html`](../../web/index.html) with the answers of the real
`src/keyless_web.cpp`, in the same world: `build/page_server 8088`, then
<http://localhost:8088/>. `page_test.js` goes through the whole guided procedure on it as
a phone would, and takes a picture of each step (needs Node and Playwright):

```sh
node page_test.js build/page_server pictures
node page_test.js build/page_server pictures short    # inside and away look alike
```

What none of this can tell: how the key's signal behaves in and around the real car, and
whether the two boards' radios do what their libraries promise.
