#include "decider.h"

#include "protocol.h"

namespace Keyless {

const char *name(Whereabouts where) {
    switch (where) {
    case Whereabouts::Unknown: return "not heard yet";
    case Whereabouts::Near: return "at the car";
    case Whereabouts::Between: return "nearby";
    case Whereabouts::Far: return "away";
    case Whereabouts::Lost: return "out of reach";
    case Whereabouts::Resting: return "lying still";
    }
    return "";
}

void Decider::begin(uint32_t nowMs) {
    *this = Decider();
    m_heardMs = nowMs;
}

void Decider::away() {
    m_armed = true;
    m_remote = false;
    m_unlockFailures = 0;
}

void Decider::onSample(const Sample &s, const Settings &settings) {
    const bool gap = !m_heard || s.ms - m_last.ms > kMaxGapMs;
    m_heard = true;
    m_last = s;
    m_heardMs = s.ms;
    m_lost = false;
    m_filter.add(s.ms, s.rssi);
    if (gap) {
        m_nearRun = m_farRun = false;
        m_leaving = 0;
    }

    if (!m_filter.valid()) {
        m_resting = s.resting;
        return;
    }
    const int level = m_filter.level();
    const bool far = level < settings.farDbm;
    m_lastFar = far && !s.resting;
    const bool near = level >= settings.nearDbm;
    m_where = near ? Whereabouts::Near : far ? Whereabouts::Far : Whereabouts::Between;

    // Falls silent where it is: unless that is clearly away, take it for here.
    m_resting = s.resting && !far;
    if (m_resting) m_where = Whereabouts::Resting;

    if (near && !m_nearRun) m_nearMs = s.ms;
    m_nearRun = near;

    if (far && !m_farRun) m_farMs = s.ms;
    m_farRun = far;
    if (far && s.ms - m_farMs >= kAwayMs) away();

    // Half way will do for having been at the car: whoever gets out and walks
    // off may never be as near as when they come back to a door handle. Not
    // after the original remote, though: then the key has to be back for real.
    if (!m_remote && (near || (!m_backFirst && level * 2 >= settings.nearDbm + settings.farDbm))) {
        m_wasNear = true;
        m_backFirst = false;
        m_lockFailures = 0;
    }

    const bool leaving = far && !s.resting && movingSlots(s.motion, 8) >= 4;
    if (leaving && m_leaving == 0) m_leavingMs = s.ms;
    m_leaving = leaving ? m_leaving + 1 : 0;
}

void Decider::onAdvert(uint32_t nowMs, int8_t rssi, bool resting, const Settings &settings) {
    if (rssi < settings.farDbm) return;
    m_heardMs = nowMs;
    m_lost = false;
    if (resting) m_resting = true;
}

void Decider::onRemoteUsed() {
    m_remote = true;
    m_backFirst = true;
    m_armed = false;
    m_wasNear = false;
    m_farRun = false; // away counts from now on
    m_leaving = 0;
}

bool Decider::mayCommand(uint32_t nowMs, const Settings &settings) {
    while (m_commandCount && nowMs - m_commandMs[m_commandCount - 1] >= kPeriodMs) m_commandCount--;
    m_limited = m_commandCount >= settings.maxCommands;
    if (m_limited) return false;
    return m_commandCount == 0 || nowMs - m_commandMs[0] >= kMinPauseMs;
}

DoorAction Decider::next(uint32_t nowMs, const CarState &car, const Settings &settings) {
    m_filter.expire(nowMs);
    if (!m_lost && !m_resting && nowMs - m_heardMs >= settings.lostS * 1000u) {
        m_lost = true;
        m_where = Whereabouts::Lost;
        // Silent, it is away only if it was on its way out when last heard. Else
        // it may be asleep right here, and the next bump would open the car.
        if (m_lastFar) away();
    }
    if (!m_heard || !m_filter.valid() || nowMs - m_last.ms > kFreshMs || m_last.resting) return DoorAction::None;
    if (m_remote || !car.carOff(nowMs)) return DoorAction::None;

    if (settings.autoUnlock && m_armed && m_nearRun && m_last.ms - m_nearMs >= static_cast<uint32_t>(settings.nearMs) &&
        movingSlots(m_last.motion, 8) >= 2 && (!car.locksKnown || car.allLocked())) {
        return mayCommand(nowMs, settings) ? DoorAction::Unlock : DoorAction::None;
    }
    // Doors nobody has reported yet are looked at again before locking.
    const bool closed =
        !car.doorsKnown || (car.doorsClosed() && nowMs - car.doorsChangedMs >= settings.closedS * 1000u);
    if (settings.autoLock && m_wasNear && closed && !car.allLocked() && m_leaving >= kMinRun &&
        m_last.ms - m_leavingMs >= static_cast<uint32_t>(settings.farMs)) {
        return mayCommand(nowMs, settings) ? DoorAction::Lock : DoorAction::None;
    }
    return DoorAction::None;
}

bool Decider::stillWanted(DoorAction action, const Sample &s, const Settings &settings) const {
    if (m_remote || s.resting || !m_filter.valid()) return false;
    // The answer itself may be a few dB off its neighbours; the level may not.
    if (action == DoorAction::Unlock) {
        return m_filter.level() >= settings.nearDbm - 3 && movingSlots(s.motion, 8) >= 1;
    }
    if (action == DoorAction::Lock) return m_filter.level() < settings.farDbm && movingSlots(s.motion, 4) >= 1;
    return false;
}

void Decider::onOutcome(DoorAction action, DoorResult result, uint32_t nowMs) {
    if (result == DoorResult::RemoteUsed) onRemoteUsed();
    for (int i = kMaxCommands - 1; i > 0; i--) m_commandMs[i] = m_commandMs[i - 1];
    m_commandMs[0] = nowMs;
    if (m_commandCount < kMaxCommands) m_commandCount++;

    m_leaving = 0;
    m_nearRun = false;
    switch (result) {
    // Nothing was pressed, or nobody was there to hear it: once more.
    case DoorResult::NoBus:
    case DoorResult::NoAnswer:
    case DoorResult::NoStatus:
    case DoorResult::DriverError:
        if (++(action == DoorAction::Unlock ? m_unlockFailures : m_lockFailures) < 2) return;
        break;
    // A door left ajar: when it is closed the key may still be in sight.
    case DoorResult::DoorOpen: return;
    default: break;
    }
    if (action == DoorAction::Unlock) m_armed = false;
    if (action == DoorAction::Lock) m_wasNear = false;
}

void Decider::onUnconfirmed() {
    m_leaving = 0;
    m_nearRun = false;
}

} // namespace Keyless
