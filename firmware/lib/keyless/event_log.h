#pragma once

#include <cstddef>
#include <cstdint>

// The log of keyless entry: what it did and why, what it heard, what failed.
// Fixed-size records, so that they can be kept in flash one after the other
// (src/keyless_store.cpp) and turned into text only when somebody downloads
// them. Never a secret in here, nor anything that helps to guess one.
namespace Keyless {

enum class LogType : uint8_t {
    None = 0,
    Boot,            // mode, reset reason, strikes, search allowed or why not
    SearchStarted,   // ms it took / 10
    SearchStopped,   // StopReason
    Strike,          // how many, 1: the CAN driver
    RadioFailed,     // reason (2)
    Linked,          //
    Unlinked,        // reason (2)
    KeyInfo,         // major, minor, patch, battery, mV (2), faults, flags, reset reason, up minutes (2)
    Where,           // Whereabouts, level, battery
    RemoteUsed,      // button
    Decision,        // DoorAction, level, near, far, motion, battery, manual
    Unconfirmed,     // DoorAction, 0 no answer / 1 no longer so
    Outcome,         // DoorAction, DoorResult, presses, ms / 100, manual
    Limited,         //
    ReleaseLost,     //
    ReleaseRecovered, // the board restarted with a press still to release
    Doors,           // 0x620 bytes 4 and 5
    Locks,           // 0x638 byte 2
    CarOn,           //
    WrongAnswers,    //
    PairingStarted,  //
    Paired,          // 1: a new key, what depended on the old one is forgotten
    PairingFailed,   // PairingFault
    Forgotten,       //
    Recording,       // Place, samples (2), seconds, min, p5, p10, p25, median, max, moving %, gap s, RecordingFault
    Levels,          // Place, then up to 13 levels in dBm, all negated
    Verdict,         // unlock ok, lock ok, near, far, base, away
    InsideOpened,    //
    Switch,          // DoorAction, on
    Setting,         // index in kSettings, value (2)
    Counters,        // heard others (2, tens), key heard (2), connections (2), failures (2), missed (2), battery, level
    SearchEnabled,   // by hand, after a cut-off
    ClockSet,        //
    ParkLimit,       // hours
    BodyFrame,       // 0x620, all of it, when it changes during the guided procedure
    BootSeen,        // 0x620 byte 5, 1: it was asleep before
    Relocked,        // 1: unlocks once more
    ReleaseLate,     //
};

enum class StopReason : uint8_t { CarOn, Button, ParkLimit, Failed, SessionOver };

struct LogRecord {
    static constexpr size_t kData = 14;

    uint32_t sequence = 0;
    uint32_t epoch = 0; // seconds since 1970, 0 if the clock was not set
    uint32_t upMs = 0;  // since the board started
    uint16_t boot = 0;  // counts the starts
    LogType type = LogType::None;
    uint8_t length = 0;
    uint8_t data[kData] = {};
    uint16_t crc = 0;
};
static_assert(sizeof(LogRecord) == 32, "stored as it is");

uint16_t crc16(const void *data, size_t n);
void seal(LogRecord &record);          // sets the CRC
bool intact(const LogRecord &record);

// One line, without the line break. Returns its length.
size_t formatRecord(const LogRecord &record, char *out, size_t size);

} // namespace Keyless
