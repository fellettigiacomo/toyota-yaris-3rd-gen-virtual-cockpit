#pragma once

#include "settings.h"

#include <cstdint>

// Whether Bluetooth may be used at this start of the board, and the search for
// the key with it. Two things say no by themselves:
//
//   - Bluetooth that does not start, or takes the board down with it: a strike.
//     After the second the search is off until it is switched back on by hand,
//     and everything else goes on as if there were no key.
//   - A car that has been parked for too long: no more searching until the
//     next drive, so that the board can go to deep sleep.
//
// No hardware, no clock and no storage in here.
namespace Keyless {

// How the board came to start.
enum class Start : uint8_t {
    PowerOn, // or a reset that looks like it
    Ordered, // the firmware restarted itself
    Wake,    // out of deep sleep
    Crash,   // panic, watchdog, brownout
};

// Kept in NVS.
struct Guard {
    enum class Mark : uint8_t { Off, Starting, Running };
    static constexpr uint8_t kMaxStrikes = 2;
    static constexpr uint8_t kForgiveAfter = 20; // orderly ends since the last strike
    static constexpr uint32_t kSettledMs = 60000;

    Mark mark = Mark::Off; // what Bluetooth was doing when last heard of
    uint8_t strikes = 0;
    uint8_t clean = 0; // orderly ends since the last strike

    // Each returns true if there is something new to store.
    bool onStart(Start start); // first of all; may be a strike
    bool starting();           // Bluetooth is about to be switched on
    bool settled();            // ... has been on for kSettledMs
    bool stopped();            // ... has been switched off in an orderly way
    bool failed();             // ... did not work: a strike
    bool forgive();            // by hand
    bool cutOff() const { return strikes >= kMaxStrikes; }
};

// From the car being switched off to its being switched on. Kept in RTC
// memory: a restart or deep sleep does not end it.
struct Stay {
    static constexpr uint32_t kMagic = 0x53544159; // "STAY"

    uint32_t magic = 0;
    uint32_t searchOver = 0; // not before the next one
    uint64_t sinceUs = 0;    // on a clock that runs on in deep sleep

    void begin(uint64_t nowUs);
    void end() { magic = 0; }
    // Whatever RTC memory comes up with after a power-up is no stay.
    bool valid(uint64_t nowUs) const { return magic == kMagic && searchOver <= 1 && sinceUs <= nowUs; }
    uint32_t hours(uint64_t nowUs) const { return static_cast<uint32_t>((nowUs - sinceUs) / 3600000000ull); }
    bool tooLong(uint64_t nowUs, const Settings &settings) const {
        return hours(nowUs) >= static_cast<uint32_t>(settings.parkHours);
    }
};

enum class Search : uint8_t { Allowed, NotSetUp, CutOff, Over };

// For a board that is parked.
Search maySearch(const Settings &settings, bool paired, const Guard &guard, const Stay &stay, uint64_t nowUs);

} // namespace Keyless
