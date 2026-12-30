#include "fob.h"

namespace Keyless {

void Fob::start(uint32_t nowMs, bool mayPair, const Timing &timing) {
    *this = Fob();
    m_timing = timing;
    m_pairing = mayPair;
    m_startMs = m_slotMs = m_movedMs = nowMs;
}

void Fob::moved(uint32_t nowMs) {
    tick(nowMs); // so that it is noted in the right half second
    m_motion |= 1;
    m_movedMs = nowMs;
    m_state = State::Talking;
    m_noticeDue = false;
}

void Fob::connected(uint32_t nowMs) {
    m_connected = true;
    m_askedMs = nowMs;
}

void Fob::disconnected() {
    m_connected = false;
    m_noticeDue = false;
}

void Fob::challenged(uint32_t nowMs) { m_askedMs = nowMs; }

void Fob::tick(uint32_t nowMs) {
    const uint32_t slots = (nowMs - m_slotMs) / kSlotMs;
    m_motion = slots >= 8 ? 0 : static_cast<uint8_t>(m_motion << slots);
    m_slotMs += slots * kSlotMs;

    // Once over they stay over: the clock comes round again after 49 days.
    if (m_afterReset && nowMs - m_startMs >= m_timing.resetMs) m_afterReset = false;
    if (m_pairing && nowMs - m_startMs >= m_timing.pairingMs) m_pairing = false;

    switch (m_state) {
    case State::Talking:
        if (!m_afterReset && nowMs - m_movedMs >= m_timing.silentMs - m_timing.warnMs) {
            m_state = State::Resting;
            m_restingMs = nowMs;
            m_noticeDue = m_connected;
        }
        break;
    case State::Resting:
        if (nowMs - m_restingMs >= m_timing.warnMs) m_state = State::Silent;
        break;
    case State::Silent: break; // until it moves
    }
}

bool Fob::takeNotice() {
    const bool due = m_noticeDue;
    m_noticeDue = false;
    return due;
}

bool Fob::shouldDrop(uint32_t nowMs) const {
    return m_connected && (m_state == State::Silent || nowMs - m_askedMs >= m_timing.strangerMs);
}

Led ledAtReset(uint8_t faults, uint32_t ms) {
    constexpr uint32_t kGreenMs = 3000;
    constexpr uint32_t kFlashMs = 250, kGapMs = 350, kPauseMs = 1200;
    if (faults == 0) return ms < kGreenMs ? Led::Green : Led::Done;
    for (int round = 0; round < 3; round++) {
        for (int bit = 0; bit < 8; bit++) {
            if (!(faults >> bit & 1)) continue;
            for (int flash = 0; flash <= bit; flash++) {
                if (ms < kFlashMs) return Led::Red;
                ms -= kFlashMs;
                if (ms < kGapMs) return Led::Off;
                ms -= kGapMs;
            }
            if (ms < kPauseMs) return Led::Off;
            ms -= kPauseMs;
        }
    }
    return Led::Done;
}

uint8_t batteryPercent(uint16_t mv) {
    struct Point {
        uint16_t mv;
        uint8_t percent;
    };
    constexpr Point kCurve[] = {{4150, 100}, {4050, 90}, {3950, 78}, {3850, 62}, {3790, 48},
                                {3740, 32},  {3680, 18}, {3600, 8},  {3400, 2},  {3200, 0}};
    if (mv >= kCurve[0].mv) return 100;
    for (unsigned i = 1; i < sizeof(kCurve) / sizeof(kCurve[0]); i++) {
        const Point &high = kCurve[i - 1], &low = kCurve[i];
        if (mv >= low.mv) {
            return static_cast<uint8_t>(low.percent +
                                        (mv - low.mv) * (high.percent - low.percent) / (high.mv - low.mv));
        }
    }
    return 0;
}

} // namespace Keyless
