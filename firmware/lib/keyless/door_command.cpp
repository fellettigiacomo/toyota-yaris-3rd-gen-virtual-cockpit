#include "door_command.h"

namespace Keyless {

namespace {

// Read out of the body ECU which outputs can be controlled: harmless, and
// answered awake, so good for waking the bus up and for knowing that it is.
constexpr CanFrame kWake = {0x750, 8, {0x40, 0x02, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00}};
constexpr uint16_t kIdWakeReply = 0x758;

constexpr uint32_t kAckMs = 500;
constexpr uint32_t kReplyMs = 700;
constexpr uint32_t kPauseMs = 200;
constexpr uint32_t kVerifyMs = 1300; // 0x638 comes once a second
constexpr uint32_t kLocksMoveMs = 1500;
constexpr uint32_t kRestoreMs = 3000;
constexpr uint32_t kLimitMs = 15000; // for the lot
constexpr uint8_t kMaxWakes = 4;
constexpr uint8_t kMaxPresses = 4; // every value the car's count of presses has
constexpr uint8_t kMaxReleases = 6;
constexpr uint8_t kMaxAgain = 3;
constexpr uint32_t kAgainMs = 10000; // without having heard anything meanwhile

CanFrame remoteFrame(uint8_t button, uint8_t count) {
    return {kIdRemote, 8, {0x18, 0x80, 0x53, button, 0x00, static_cast<uint8_t>(0x02 | count << 3), 0x00, 0x00}};
}

bool since(uint32_t whenMs, uint32_t startMs) { return static_cast<int32_t>(whenMs - startMs) >= 0; }

} // namespace

bool DoorCommand::start(DoorAction action, const CarState &car, uint32_t nowMs) {
    if (busy() || action == DoorAction::None) return false;
    m_action = action;
    m_result = m_ending = DoorResult::None;
    m_abort = m_answered = m_joined = false;
    m_attempts = m_presses = 0;
    m_remoteBefore = car.remotePresses;
    m_startMs = nowMs;
    m_tookMs = 0;
    to(Step::WakePause, nowMs, 0); // the first frame goes out on the next tick
    return true;
}

void DoorCommand::startRelease(uint8_t count, uint32_t nowMs) {
    if (busy()) return;
    m_count = count;
    m_againLeft = kMaxAgain;
    beginRelease(nowMs);
}

bool DoorCommand::releaseAgain(uint32_t nowMs) {
    if (busy() || !m_releaseLost || !m_againLeft) return false;
    if (!m_heard && nowMs - m_lostMs < kAgainMs) return false;
    m_againLeft--;
    beginRelease(nowMs);
    return true;
}

void DoorCommand::beginRelease(uint32_t nowMs) {
    m_action = DoorAction::None;
    m_result = DoorResult::None;
    m_ending = DoorResult::Aborted;
    m_abort = m_releaseLost = false;
    m_attempts = m_presses = 0;
    m_startMs = nowMs;
    to(Step::ReleaseAck, nowMs, 0); // over at once: sent on the next tick
}

void DoorCommand::onFrame(const CanFrame &frame) {
    m_heard = true;
    if (frame.id != kIdWakeReply || frame.length < 4 || frame.data[0] != kWake.data[0]) return;
    if (m_step != Step::WakeAck && m_step != Step::WakeReply) return;
    // 70: here is the list. 7F 30: refused, but awake all the same.
    m_answered = frame.data[2] == 0x70 || (frame.data[2] == 0x7F && frame.data[3] == 0x30);
}

void DoorCommand::to(Step step, uint32_t nowMs, uint32_t forMs) {
    m_step = step;
    m_deadlineMs = nowMs + forMs;
}

bool DoorCommand::inPlace(const CarState &car) const {
    return m_action == DoorAction::Unlock ? car.allUnlocked() : car.allLocked();
}

DoorResult DoorCommand::refusal(const CarState &car, uint32_t nowMs) const {
    if (!car.carOff(nowMs)) return DoorResult::CarOn;
    if (car.remotePresses != m_remoteBefore) return DoorResult::RemoteUsed;
    if (m_abort || nowMs - m_startMs >= kLimitMs) return DoorResult::Aborted;
    if (m_action == DoorAction::Lock && car.doorsKnown && !car.doorsClosed()) return DoorResult::DoorOpen;
    return DoorResult::None;
}

void DoorCommand::finish(CanPort &port, DoorResult result, uint32_t nowMs) {
    m_ending = result;
    m_tookMs = nowMs - m_startMs;
    if (port.transmit(false)) {
        m_result = result;
        m_step = Step::Idle;
    } else {
        to(Step::Restore, nowMs, kRestoreMs);
    }
}

void DoorCommand::sendWake(CanPort &port, uint32_t nowMs) {
    m_attempts++;
    m_answered = false;
    // Afresh unless the last one got through: that clears a bus-off, and the
    // frame the controller may still be repeating.
    if ((!m_joined && !port.transmit(true)) || !port.send(kWake)) {
        finish(port, DoorResult::DriverError, nowMs);
        return;
    }
    m_joined = false;
    to(Step::WakeAck, nowMs, kAckMs);
}

void DoorCommand::sendPress(CanPort &port, CarState &car, uint32_t nowMs) {
    m_count = car.pressCount = (car.pressCount + 1) & 3;
    m_presses++;
    m_againLeft = kMaxAgain;
    m_releaseLost = false; // this press's release will do for that one too
    m_pressMs = nowMs;
    port.releaseOwed(true, m_count); // before the press, not after
    if (!port.send(remoteFrame(m_action == DoorAction::Lock ? 0x02 : 0x04, m_count))) {
        m_ending = DoorResult::DriverError;
        letGo(port, nowMs);
        return;
    }
    to(Step::PressAck, nowMs, kAckMs);
}

void DoorCommand::letGo(CanPort &port, uint32_t nowMs) {
    m_attempts = 0;
    sendRelease(port, nowMs);
}

void DoorCommand::sendRelease(CanPort &port, uint32_t nowMs) {
    m_attempts++;
    // Not even queued: the controller has gone bus-off meanwhile. Started anew
    // at once; if that is not enough it is tried again, like one nobody acknowledges.
    if (!port.send(remoteFrame(0x00, m_count)) && port.transmit(true)) port.send(remoteFrame(0x00, m_count));
    to(Step::ReleaseAck, nowMs, kAckMs);
}

void DoorCommand::tick(CanPort &port, CarState &car, bool acked, bool busOff, uint32_t nowMs) {
    const bool unacked = busOff || over(nowMs);
    if (m_step == Step::WakeAck || m_step == Step::WakeReply || (m_step == Step::WaitLocks && !inPlace(car))) {
        // Nothing is pressed: out of the car's way without waiting for more.
        const DoorResult no = refusal(car, nowMs);
        if (no == DoorResult::CarOn || no == DoorResult::RemoteUsed || no == DoorResult::Aborted) {
            finish(port, no, nowMs);
            return;
        }
    }
    switch (m_step) {
    case Step::Idle: break;

    case Step::WakePause:
        if (!over(nowMs)) break;
        if (const DoorResult no = refusal(car, nowMs); no != DoorResult::None) {
            finish(port, no, nowMs);
        } else {
            sendWake(port, nowMs);
        }
        break;

    case Step::WakeAck:
        if (acked) {
            m_joined = true;
            to(Step::WakeReply, nowMs, kReplyMs);
        } else if (unacked) {
            if (m_attempts >= kMaxWakes) {
                finish(port, DoorResult::NoBus, nowMs);
            } else {
                to(Step::WakePause, nowMs, kPauseMs);
            }
        }
        break;

    case Step::WakeReply:
        if (m_answered) {
            to(Step::Verify, nowMs, kVerifyMs);
        } else if (over(nowMs)) {
            // The first one only wakes the car up.
            if (m_attempts >= kMaxWakes) {
                finish(port, DoorResult::NoAnswer, nowMs);
            } else {
                to(Step::WakePause, nowMs, 0);
            }
        }
        break;

    case Step::Verify: {
        if (const DoorResult no = refusal(car, nowMs); no != DoorResult::None) {
            finish(port, no, nowMs);
            break;
        }
        const bool doorsFresh = car.doorsKnown && since(car.doorsMs, m_startMs);
        const bool locksFresh = car.locksKnown && since(car.locksMs, m_presses ? m_pressMs : m_startMs);
        if (doorsFresh && locksFresh && inPlace(car)) {
            finish(port, m_presses ? DoorResult::Done : DoorResult::Already, nowMs);
        } else if (doorsFresh && (locksFresh || (over(nowMs) && m_presses == 0))) { // never again blindly
            sendPress(port, car, nowMs);
        } else if (over(nowMs)) {
            finish(port, DoorResult::NoStatus, nowMs);
        }
        break;
    }

    case Step::PressAck:
        if (acked) {
            to(Step::Hold, nowMs, kHoldMs);
        } else if (unacked) {
            // It may have been heard all the same: let go of it.
            m_ending = DoorResult::NoBus;
            port.transmit(true);
            letGo(port, nowMs);
        }
        break;

    case Step::Hold:
        if (const DoorResult no = refusal(car, nowMs); no == DoorResult::CarOn || no == DoorResult::RemoteUsed ||
                                                       no == DoorResult::Aborted) {
            m_ending = no;
            letGo(port, nowMs);
        } else if (over(nowMs)) {
            m_ending = DoorResult::None;
            letGo(port, nowMs);
        }
        break;

    case Step::ReleaseAck:
        if (acked) {
            port.releaseOwed(false, 0);
            if (m_ending != DoorResult::None) {
                finish(port, m_ending, nowMs);
            } else {
                to(Step::WaitLocks, nowMs, kLocksMoveMs);
            }
        } else if (over(nowMs)) { // not sooner after a bus-off: a bad contact needs time to pass
            if (!port.transmit(true)) {
                // The driver is gone. Still owed, it goes out after the restart.
                if (++m_attempts > kMaxReleases) m_stuck = true;
                to(Step::ReleaseAck, nowMs, kAckMs);
            } else if (m_attempts >= kMaxReleases) {
                // Three seconds, and nobody on the bus hears it: later, if at all.
                m_releaseLost = true;
                m_heard = false;
                m_lostMs = nowMs;
                port.releaseOwed(false, 0);
                finish(port, m_ending == DoorResult::None ? DoorResult::NoBus : m_ending, nowMs);
            } else {
                sendRelease(port, nowMs);
            }
        }
        break;

    case Step::WaitLocks:
        if (inPlace(car) && since(car.locksMs, m_pressMs)) {
            finish(port, DoorResult::Done, nowMs);
        } else if (over(nowMs)) {
            if (m_presses >= kMaxPresses) {
                finish(port, DoorResult::NoEffect, nowMs);
            } else {
                to(Step::Verify, nowMs, kVerifyMs); // and again, with the next count
            }
        }
        break;

    case Step::Restore:
        if (port.transmit(false)) {
            m_result = m_ending;
            m_step = Step::Idle;
        } else if (over(nowMs)) {
            m_stuck = true;
        }
        break;
    }
}

const char *name(DoorAction action) {
    switch (action) {
    case DoorAction::None: return "nothing";
    case DoorAction::Unlock: return "unlock";
    case DoorAction::Lock: return "lock";
    }
    return "";
}

const char *name(DoorResult result) {
    switch (result) {
    case DoorResult::None: return "under way";
    case DoorResult::Done: return "done";
    case DoorResult::Already: return "already so";
    case DoorResult::NoEffect: return "the locks did not move";
    case DoorResult::CarOn: return "refused, the ignition is on";
    case DoorResult::DoorOpen: return "refused, a door is open";
    case DoorResult::NoBus: return "nobody on the CAN bus acknowledged";
    case DoorResult::NoAnswer: return "the car did not wake up";
    case DoorResult::NoStatus: return "the car did not report its doors or locks";
    case DoorResult::RemoteUsed: return "left to the original remote";
    case DoorResult::Aborted: return "stopped";
    case DoorResult::DriverError: return "the CAN driver failed";
    }
    return "";
}

} // namespace Keyless
