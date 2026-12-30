#include "car_state.h"

namespace Keyless {

namespace {
constexpr uint32_t kCarOnFreshMs = 2000;
constexpr uint32_t kRemoteRepeatMs = 300; // it comes every 50 ms while pressed
} // namespace

void CarState::onFrame(const CanFrame &frame, uint32_t nowMs) {
    heard = true;
    heardMs = nowMs;
    const uint8_t *d = frame.data;
    if (frame.id == kIdCarOn) {
        carOnSeen = true;
        carOnMs = nowMs;
    } else if (frame.id == kIdDoors && frame.length >= 6) {
        if (!doorsKnown || doors != d[5]) doorsChangedMs = nowMs;
        doorsKnown = true;
        doors = d[5];
        ignition = d[4] & 0x30;
        doorsMs = nowMs;
        for (int i = 0; i < 8; i++) body[i] = i < frame.length ? d[i] : 0;
    } else if (frame.id == kIdLocks && frame.length >= 3) {
        locksKnown = true;
        locks = d[2] & 0x1F;
        locksMs = nowMs;
    } else if (frame.id == kIdRemote && frame.length >= 6) {
        const bool down = d[3] != 0;
        const uint8_t count = d[5] >> 3 & 3;
        if (down) {
            // A new press: the count moved on, or the last one was let go.
            if (!m_remoteDown || count != pressCount || nowMs - m_remoteMs > kRemoteRepeatMs) remotePresses++;
            remoteButton = d[3];
            pressCount = count;
        }
        m_remoteDown = down;
        m_remoteMs = nowMs;
    }
}

bool CarState::carOff(uint32_t nowMs) const {
    if (carOnSeen && nowMs - carOnMs < kCarOnFreshMs) return false;
    return ignition == 0;
}

} // namespace Keyless
