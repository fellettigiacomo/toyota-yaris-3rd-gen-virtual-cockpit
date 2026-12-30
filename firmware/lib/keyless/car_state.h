#pragma once

#include <cstdint>

// What the car's bus says about locks, doors and the ignition, and what the
// original remote does. Fed with every frame by whoever owns the CAN driver.
// The frames: re/docs/keyless_entry.md.
namespace Keyless {

struct CanFrame {
    uint16_t id = 0;
    uint8_t length = 8;
    uint8_t data[8] = {};
};

constexpr uint16_t kIdCarOn = 0x0B4; // speed: on the bus only while the car is on
constexpr uint16_t kIdDoors = 0x620;
constexpr uint16_t kIdRemote = 0x631;
constexpr uint16_t kIdLocks = 0x638;

struct CarState {
    // Locks, 0x638 byte 2.
    bool locksKnown = false;
    uint8_t locks = 0;     // 0x1F all unlocked, 0 all locked, in between: some
    uint32_t locksMs = 0;  // last heard

    // Doors, 0x620. Every bit of byte 5 counts as one being open, not just the
    // four known ones: which one the boot has, if any, is not known, and the
    // guided procedure looks for it.
    bool doorsKnown = false;
    uint8_t doors = 0;
    uint32_t doorsMs = 0;       // last heard
    uint32_t doorsChangedMs = 0;
    uint8_t ignition = 0; // 0x620 byte 4, bits 0x30: accessory, ignition on
    uint8_t body[8] = {}; // 0x620 whole, for the log

    bool carOnSeen = false;
    uint32_t carOnMs = 0; // last 0x0B4

    bool heard = false;
    uint32_t heardMs = 0; // last frame of any kind

    // The original remote, 0x631. Our own frames never come back to us.
    uint32_t remotePresses = 0; // since start-up
    uint8_t remoteButton = 0;   // of the last one: 2 lock, 4 unlock
    uint8_t pressCount = 3;     // the car's count of presses, 0 to 3, theirs or ours

    static constexpr uint8_t kAllUnlocked = 0x1F;
    static constexpr uint8_t kSideDoors = 0x3C; // FL 20, FR 10, RR 08, RL 04

    void onFrame(const CanFrame &frame, uint32_t nowMs);

    bool allLocked() const { return locksKnown && locks == 0; }
    bool allUnlocked() const { return locksKnown && locks == kAllUnlocked; }
    bool doorsClosed() const { return doorsKnown && doors == 0; }
    bool doorsOpen() const { return doorsKnown && doors != 0; }
    bool bootOpen() const { return doorsKnown && (doors & ~kSideDoors) != 0; }
    // Off as far as anything heard says. With the car on both are repeated
    // several times a second; the ignition's last word stands until the next.
    bool carOff(uint32_t nowMs) const;

private:
    uint32_t m_remoteMs = 0;
    bool m_remoteDown = false;
};

} // namespace Keyless
