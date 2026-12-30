#pragma once

#include "protocol.h"

#include <cstdint>

// The key's own decisions, few on purpose: when to talk, when to accept a
// pairing, what to flash at reset. Everything else is up to the cockpit.
// No hardware in here, not even the clock: remote/src/main.cpp feeds it.
namespace Keyless {

class Fob {
public:
    struct Timing {
        uint32_t silentMs = 60000;           // still for this long: stop talking...
        uint32_t warnMs = 4000;              // ... having said so for the last part of it
        uint32_t resetMs = 30u * 60u * 1000u; // after a reset it talks for this long, moving or not
        uint32_t pairingMs = 60000;          // ... and takes a pairing for this long
        uint32_t strangerMs = 10000;         // connected without asking anything: thrown out
    };

    enum class State : uint8_t {
        Talking, // advertising, or connected
        Resting, // still so, but saying that it is about to stop
        Silent,
    };

    // mayPair: false after a reset nobody made (the watchdog's, or its own).
    void start(uint32_t nowMs, bool mayPair, const Timing &timing);
    void start(uint32_t nowMs, bool mayPair) { start(nowMs, mayPair, Timing()); }

    void moved(uint32_t nowMs);
    void connected(uint32_t nowMs);
    void disconnected();
    void challenged(uint32_t nowMs); // by a well-formed one
    void paired() { m_pairing = false; } // one per reset

    void tick(uint32_t nowMs);

    State state() const { return m_state; }
    bool pairingOpen() const { return m_pairing; }
    bool isConnected() const { return m_connected; }
    uint8_t motion() const { return m_motion; } // Report::motion

    // True once when it starts resting while connected: the cockpit is to be told.
    bool takeNotice();
    // The one connected should be let go: silent by now, or it is a stranger.
    bool shouldDrop(uint32_t nowMs) const;

private:
    static constexpr uint32_t kSlotMs = 500;

    Timing m_timing;
    State m_state = State::Talking;
    bool m_connected = false;
    bool m_pairing = false;
    bool m_afterReset = true;
    bool m_noticeDue = false;
    uint8_t m_motion = 0;
    uint32_t m_startMs = 0;
    uint32_t m_slotMs = 0;    // when the current half second began
    uint32_t m_movedMs = 0;   // last motion
    uint32_t m_restingMs = 0; // since when it is Resting
    uint32_t m_askedMs = 0;   // connected, or challenged
};

// The LED at reset, msSinceReset later: green for a while, or each fault's
// number of red flashes (bit n of Info::faults: n + 1), the lot three times over.
enum class Led : uint8_t { Off, Green, Red, Done };
Led ledAtReset(uint8_t faults, uint32_t msSinceReset);

// Percent left in a lithium cell from its voltage with next to no load.
uint8_t batteryPercent(uint16_t millivolts);

} // namespace Keyless
