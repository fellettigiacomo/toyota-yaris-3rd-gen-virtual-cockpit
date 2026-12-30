#pragma once

#include "car_state.h"
#include "door_command.h"
#include "level.h"
#include "settings.h"

#include <cstdint>

// When to unlock and when to lock, from the key's answers and the car's state.
//
// Unlocks: the car is off and locked, the key has been away (heard under `far`,
// for two seconds or as the last thing before it was lost) and is now at the
// car, moving. A key that has merely fallen silent has not been away: it may be
// asleep on the back seat.
//
// Locks: the car is off, the doors are closed, and the key, which has been at
// the car, is heard going away: under `far` for a few seconds in a row, moving
// all along. Never because it is no longer heard. A key left in the car lies
// still, and gets nowhere near `far` if the thresholds come from the survey.
//
// Neither: while the original remote is in charge, which is from a press of it
// until the key has gone away and is back; or too often.
//
// It only ever says what it would like: the caller asks the key once more, for
// that very purpose, before anything is sent to the car.
namespace Keyless {

// An authenticated answer.
struct Sample {
    uint32_t ms = 0;
    int8_t rssi = -127;
    uint8_t motion = 0;   // Report::motion
    bool resting = false; // it says it stops talking now, being still
};

enum class Whereabouts : uint8_t {
    Unknown, // not heard since parking
    Near,
    Between,
    Far,
    Lost,    // not heard for a while
    Resting, // lies still at the car, silent
};
const char *name(Whereabouts where);

class Decider {
public:
    void begin(uint32_t nowMs); // just parked: the key is likely here

    void onSample(const Sample &sample, const Settings &settings);
    // Not authenticated, hence only ever a reason not to do something: the key
    // seems to be at the car, or says it lies still.
    void onAdvert(uint32_t nowMs, int8_t rssi, bool resting, const Settings &settings);
    void onRemoteUsed();
    // How a command asked for by next() went...
    void onOutcome(DoorAction action, DoorResult result, uint32_t nowMs);
    // ... or that the key did not confirm it, and nothing was sent.
    void onUnconfirmed();

    // What should be done now, if anything.
    DoorAction next(uint32_t nowMs, const CarState &car, const Settings &settings);
    // Still true at the last moment, with the answer that confirms it?
    bool stillWanted(DoorAction action, const Sample &confirming, const Settings &settings) const;

    Whereabouts where() const { return m_where; }
    bool levelValid() const { return m_filter.valid(); }
    int8_t level() const { return m_filter.level(); }
    bool armed() const { return m_armed; }       // it has been away: may unlock
    bool wasNear() const { return m_wasNear; }   // it has been at the car: may lock
    bool remoteInCharge() const { return m_remote; }
    bool limited() const { return m_limited; }   // the limit on commands is holding it back

private:
    static constexpr int kMaxCommands = 20;
    static constexpr uint32_t kFreshMs = 1000;
    static constexpr uint32_t kMaxGapMs = 3500;
    static constexpr uint32_t kAwayMs = 2000;
    static constexpr uint32_t kMinPauseMs = 5000;
    static constexpr uint32_t kPeriodMs = 600000;
    static constexpr int kMinRun = 4;

    void away(); // it has gone away, or is known to have been
    bool mayCommand(uint32_t nowMs, const Settings &settings);

    LevelFilter m_filter;
    Sample m_last;
    bool m_heard = false;
    Whereabouts m_where = Whereabouts::Unknown;
    uint32_t m_heardMs = 0; // last sign of the key; since begin() if none yet
    bool m_resting = false; // at the car, as far as it can be told
    bool m_lost = false;
    bool m_lastFar = false; // the last answer was under `far`, and it was not lying still

    bool m_armed = false;
    bool m_wasNear = false;
    bool m_remote = false;
    bool m_backFirst = false; // since the remote: half way is not enough for having been at the car

    bool m_nearRun = false; // at or above `near`...
    uint32_t m_nearMs = 0;  // ... since
    bool m_farRun = false;  // under `far`...
    uint32_t m_farMs = 0;   // ... since
    int m_leaving = 0;      // answers in a row under `far`, and moving
    uint32_t m_leavingMs = 0;

    uint8_t m_unlockFailures = 0; // in a row, of the kind worth another try
    uint8_t m_lockFailures = 0;
    bool m_limited = false;
    int m_commandCount = 0;
    uint32_t m_commandMs[kMaxCommands] = {}; // the latest first
};

} // namespace Keyless
