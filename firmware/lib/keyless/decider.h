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
// all along. Never because it is no longer heard. "At the car" is since the
// last door was shut, and since it last lay still or was lost: a key that was
// just covered up by the shopping in the boot is as weak as one far away, and
// must not pass for one that has left. One that has lain still for a while is
// more likely to have been left in the car, and so is any once the boot has been
// open: they have to be gone twice as long.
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
    // The car has locked itself again after we unlocked it: once for each time.
    bool takeRelocked() {
        const bool is = m_relocked;
        m_relocked = false;
        return is;
    }
    bool limited() const { return m_limited; }   // the limit on commands is holding it back

private:
    static constexpr int kMaxCommands = 20;
    static constexpr uint32_t kFreshMs = 1000;
    static constexpr uint32_t kMaxGapMs = 3500;
    static constexpr uint32_t kAwayMs = 2000;
    static constexpr uint32_t kMinPauseMs = 5000;
    static constexpr uint32_t kPeriodMs = 600000;
    static constexpr int kMinRun = 4;
    static constexpr int kHereRun = 4;
    static constexpr uint32_t kRelockMinMs = 20000; // sooner or later than this it is somebody's doing
    static constexpr uint32_t kRelockMs = 90000;
    static constexpr uint32_t kReopenMs = 120000; // for this long after it
    static constexpr int kMaxReopen = 2;

    void away(); // it has gone away, or is known to have been
    void notHere(); // whatever it did so far, it has to be seen at the car for sure before it can leave
    void watchRelock(uint32_t nowMs, const CarState &car);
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

    int m_hereRun = 0;      // answers in a row from half way or nearer: the level lags behind by two
    bool m_nearRun = false; // at or above `near`...
    uint32_t m_nearMs = 0;  // ... since
    bool m_farRun = false;  // under `far`...
    uint32_t m_farMs = 0;   // ... since
    int m_leaving = 0;      // answers in a row under `far`, and moving
    uint32_t m_leavingMs = 0;

    uint8_t m_unlockFailures = 0; // in a row, of the kind worth another try
    uint8_t m_lockFailures = 0;
    bool m_limited = false;

    bool m_slept = false;  // or was lost, or the remote was used, with no door opened since
    bool m_loaded = false; // the boot has been open since we last unlocked

    bool m_unlocked = false; // by us...
    uint32_t m_unlockedMs = 0; // ... then, and no door has been opened since
    int m_reopened = 0; // times it has been made ready again since it was last away
    bool m_again = false; // it is ready only for that...
    uint32_t m_againMs = 0; // ... since then
    bool m_relocked = false;
    int m_commandCount = 0;
    uint32_t m_commandMs[kMaxCommands] = {}; // the latest first
};

} // namespace Keyless
