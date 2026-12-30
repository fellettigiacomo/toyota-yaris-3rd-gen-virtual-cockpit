#pragma once

#include "car_state.h"

#include <cstdint>

// Locks or unlocks the car with the frames its own remote makes on the bus, as
// tried on the car on 2026-12-28 (re/docs/keyless_entry.md): wake the bus,
// check, press, let go 0.4 s later, see what the locks did, press again if they
// did nothing. The only thing in the cockpit that transmits.
//
// Two rules hold whatever goes wrong on the way:
//  - a press that was sent, acknowledged or not, is followed by its release;
//    the port remembers one still owed across a restart of the board;
//  - the controller is out of listen-only only between start() and the end.
//
// It runs where the CAN driver is read, never behind Bluetooth or anything else
// that can wait. No hardware and no clock in here.
namespace Keyless {

enum class DoorAction : uint8_t { None, Unlock, Lock };

enum class DoorResult : uint8_t {
    None,        // not over yet
    Done,        // the locks did it, says 0x638
    Already,     // they were that way: nothing pressed
    NoEffect,    // pressed as often as makes sense, and they did not move
    CarOn,       // refused, or let go at once
    DoorOpen,    // no locking with a door open
    NoBus,       // nobody acknowledged
    NoAnswer,    // the body ECU did not wake up
    NoStatus,    // it did, but 0x620 did not come, or 0x638 after a press
    RemoteUsed,  // the original remote was pressed meanwhile: its turn
    Aborted,     // took too long, or was told to stop
    DriverError, // the CAN driver would not transmit
};

class CanPort {
public:
    virtual ~CanPort() = default;
    // true: able to transmit, with nothing left over from before waiting to go.
    // false: listen-only.
    virtual bool transmit(bool on) = 0;
    virtual bool send(const CanFrame &frame) = 0;
    // A press is about to go out, with this count, or its release has.
    virtual void releaseOwed(bool owed, uint8_t count) = 0;
};

class DoorCommand {
public:
    // False if one is under way.
    bool start(DoorAction action, const CarState &car, uint32_t nowMs);
    // Only lets go of a press the board did not live to release.
    void startRelease(uint8_t count, uint32_t nowMs);
    // While idle: a release that nobody acknowledged goes out again as soon as the
    // car is heard once more, or a while later. True if it is under way.
    bool releaseAgain(uint32_t nowMs);
    void abort() { m_abort = m_step != Step::Idle; }

    void onFrame(const CanFrame &frame);
    // Every few ms while busy(). acked: the frame sent last was acknowledged
    // since the last call; busOff: the controller has given up transmitting.
    void tick(CanPort &port, CarState &car, bool acked, bool busOff, uint32_t nowMs);

    bool busy() const { return m_step != Step::Idle; }
    DoorAction action() const { return m_action; }
    DoorResult result() const { return m_result; } // of the last one, once !busy()
    uint8_t presses() const { return m_presses; }
    uint32_t tookMs() const { return m_tookMs; } // from start() to the outcome
    bool releaseLost() const { return m_releaseLost; } // nobody acknowledged it
    // Listen-only cannot be had back: only a restart of the board gives it.
    bool stuck() const { return m_stuck; }

    static constexpr uint32_t kHoldMs = 400;

private:
    enum class Step : uint8_t { Idle, WakeAck, WakeReply, WakePause, Verify, PressAck, Hold, ReleaseAck, WaitLocks, Restore };

    bool inPlace(const CarState &car) const;
    // Why a press must not go out now; None if it may.
    DoorResult refusal(const CarState &car, uint32_t nowMs) const;
    void sendWake(CanPort &port, uint32_t nowMs);
    void sendPress(CanPort &port, CarState &car, uint32_t nowMs);
    void sendRelease(CanPort &port, uint32_t nowMs);
    void letGo(CanPort &port, uint32_t nowMs);
    void beginRelease(uint32_t nowMs);
    void finish(CanPort &port, DoorResult result, uint32_t nowMs);
    void to(Step step, uint32_t nowMs, uint32_t forMs);
    bool over(uint32_t nowMs) const { return static_cast<int32_t>(nowMs - m_deadlineMs) >= 0; }

    Step m_step = Step::Idle;
    DoorAction m_action = DoorAction::None;
    DoorResult m_result = DoorResult::None;
    DoorResult m_ending = DoorResult::None; // what it ends with once the release is out
    bool m_abort = false;
    bool m_answered = false;
    bool m_joined = false; // transmitting, and the last wake-up frame was acknowledged
    bool m_releaseLost = false;
    bool m_stuck = false;
    bool m_heard = false;    // a frame, since the release was given up
    uint8_t m_againLeft = 0; // rounds
    uint32_t m_lostMs = 0;
    uint8_t m_count = 0; // of the press under way
    uint8_t m_attempts = 0;
    uint8_t m_presses = 0;
    uint32_t m_remoteBefore = 0;
    uint32_t m_startMs = 0;
    uint32_t m_pressMs = 0;
    uint32_t m_deadlineMs = 0;
    uint32_t m_tookMs = 0;
};

const char *name(DoorAction action);
const char *name(DoorResult result);

} // namespace Keyless
