// Checks ../src/parking_timer.h against a made-up clock. Built along with the
// simulator (README.md): ./build/parking_timer_test

#include "parking_timer.h"

#include <cstdio>

namespace {

using State = ParkingTimer::State;

const char *name(State s) { return s == State::Awake ? "awake" : s == State::Recap ? "recap" : "park"; }

int g_failures = 0;

// A board just started, and a car to switch on and off.
struct Bench {
    static constexpr uint32_t kStepMs = 10;

    const char *title;
    ParkingTimer timer;
    ParkingTimer::Input in;
    bool carOn = false;

    explicit Bench(const char *t, uint32_t startMs = 0) : title(t) { in.nowMs = startMs; }

    State step() {
        in.nowMs += kStepMs;
        if (carOn) {
            in.carHeard = true;
            in.carHeardMs = in.nowMs;
        }
        const State s = timer.update(in);
        in.press = false;
        return s;
    }

    // Runs until the state is `expected`, which must take `ms`, give or take
    // two steps. The clock is left there.
    void until(State expected, uint32_t ms) {
        const uint32_t t0 = in.nowMs;
        while (step() != expected && in.nowMs - t0 < ms + 1000) {}
        const uint32_t took = in.nowMs - t0;
        if (took + 2 * kStepMs < ms || took > ms + 2 * kStepMs) {
            std::printf("FAILED  %s: %s after %u ms, not %u\n", title, name(expected), took, ms);
            g_failures++;
        }
    }

    // Runs for `ms`, all along in the state `expected`.
    void stay(State expected, uint32_t ms) {
        const uint32_t t0 = in.nowMs;
        while (in.nowMs - t0 < ms) {
            const State s = step();
            if (s == expected) continue;
            std::printf("FAILED  %s: %s at %u ms, not %s\n", title, name(s), in.nowMs - t0, name(expected));
            g_failures++;
            return;
        }
    }

    void drive(bool trip) {
        carOn = true;
        in.trip = trip;
        stay(State::Awake, 60000);
        carOn = false;
    }
};

void tripThenPark(uint32_t startMs) {
    Bench b("a trip, then the car off", startMs);
    b.drive(true);
    b.until(State::Recap, PARKING_CAR_OFF_MS);
    b.until(State::Park, PARKING_RECAP_MS);
}

void noTrip() {
    Bench b("the car on and off without moving");
    b.drive(false);
    b.until(State::Park, PARKING_CAR_OFF_MS + PARKING_NO_RECAP_MS);
}

void backOnDuringRecap() {
    Bench b("back on during the summary");
    b.drive(true);
    b.until(State::Recap, PARKING_CAR_OFF_MS);
    b.stay(State::Recap, PARKING_RECAP_MS - 1000);
    b.drive(true);
    b.until(State::Recap, PARKING_CAR_OFF_MS); // and the whole of it again
    b.until(State::Park, PARKING_RECAP_MS);
}

void lostFrames() {
    Bench b("a second of bus lost while driving");
    b.drive(true);
    b.stay(State::Awake, 1000);
    b.drive(true);
}

void pressOnRecap() {
    Bench b("a press on the summary");
    b.drive(true);
    b.until(State::Recap, PARKING_CAR_OFF_MS);
    b.stay(State::Recap, 3000);
    b.in.press = true;
    b.until(State::Park, 0);
}

void mayNotPark() {
    Bench b("a build still on trial");
    b.in.mayPark = false;
    b.drive(true);
    b.until(State::Recap, PARKING_CAR_OFF_MS);
    b.stay(State::Recap, 3 * PARKING_RECAP_MS); // stays up until it may
    b.in.mayPark = true;
    b.until(State::Park, 0);

    Bench c("a build still on trial, summary put away");
    c.in.mayPark = false;
    c.drive(true);
    c.until(State::Recap, PARKING_CAR_OFF_MS);
    c.in.press = true;
    c.stay(State::Awake, 60000);
    c.in.mayPark = true;
    c.until(State::Park, 0);
}

void noCar() {
    Bench b("no car since start-up");
    b.stay(State::Awake, PARKING_IDLE_MS - 1000);
    b.in.press = true;
    b.until(State::Park, PARKING_IDLE_MS); // from the press

    Bench c("no car at first");
    c.stay(State::Awake, PARKING_IDLE_MS - 1000);
    c.drive(true);
    c.until(State::Recap, PARKING_CAR_OFF_MS);
}

void inUseWithoutTrip() {
    Bench b("the car off without a trip, then a press");
    b.drive(false);
    b.stay(State::Awake, PARKING_CAR_OFF_MS + 1000);
    b.in.press = true;
    b.until(State::Park, PARKING_IDLE_MS);
}

void maintenance() {
    Bench b("maintenance opened on the summary");
    b.drive(true);
    b.until(State::Recap, PARKING_CAR_OFF_MS);
    b.in.hold = true;
    b.stay(State::Awake, 30 * 60 * 1000);
    b.in.press = true; // the one that closes it
    b.step();
    b.in.hold = false;
    b.until(State::Recap, 0);
    b.until(State::Park, PARKING_RECAP_MS);
}

void nothingToWaitFor() {
    Bench b("the driver getting out during the summary");
    b.drive(true);
    b.until(State::Recap, PARKING_CAR_OFF_MS);
    b.stay(State::Recap, 3000);
    b.in.parkNow = true;
    b.until(State::Park, 0);

    Bench c("the same with a build still on trial");
    c.in.mayPark = false;
    c.in.parkNow = true;
    c.drive(true); // never with the car on
    c.until(State::Recap, PARKING_CAR_OFF_MS);
    c.stay(State::Recap, 3 * PARKING_RECAP_MS);
    c.in.mayPark = true;
    c.until(State::Park, 0);

    Bench d("the key's session over, the car not heard");
    d.in.hold = true;
    d.stay(State::Awake, 60000);
    d.in.parkNow = true;
    d.stay(State::Awake, 1000);
    d.in.hold = false;
    d.until(State::Park, 0);
}

} // namespace

int main() {
    tripThenPark(0);
    tripThenPark(0xFFFFFFFFu - 61000); // the clock wrapping around as the car goes off
    noTrip();
    backOnDuringRecap();
    lostFrames();
    pressOnRecap();
    mayNotPark();
    noCar();
    inUseWithoutTrip();
    maintenance();
    nothingToWaitFor();
    if (g_failures == 0) std::printf("parking timer: all as expected\n");
    return g_failures != 0;
}
