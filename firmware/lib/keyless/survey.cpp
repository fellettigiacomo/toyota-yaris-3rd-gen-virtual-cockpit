#include "survey.h"

#include <algorithm>
#include <iterator>

namespace Keyless {

namespace {
constexpr int kMinGapDb = 10;     // between at the car and away, to lock by itself
constexpr int kMinUnlockGapDb = 10;
constexpr uint32_t kLostMs = 3000;
} // namespace

const char *name(Place place) {
    switch (place) {
    case Place::Around: return "around";
    case Place::Seat: return "seat";
    case Place::Glovebox: return "glovebox";
    case Place::Boot: return "boot";
    case Place::Away: return "away";
    }
    return "";
}

uint32_t Recorder::minMs(Place place) {
    return place == Place::Around ? 25000 : place == Place::Away ? 25000 : 15000;
}

uint32_t Recorder::maxMs(Place place) { return place == Place::Around || place == Place::Away ? 60000 : 20000; }

void Recorder::begin(Place place, uint32_t nowMs) {
    m_active = true;
    m_place = place;
    m_startMs = m_lastMs = nowMs;
    m_gapMs = 0;
    m_count = m_answers = m_moving = 0;
    m_filter.clear();
}

void Recorder::add(uint32_t nowMs, int8_t rssi, bool moving) {
    if (!m_active) return;
    m_gapMs = std::max(m_gapMs, nowMs - m_lastMs);
    m_lastMs = nowMs;
    m_answers++;
    m_moving += moving;
    m_filter.add(nowMs, rssi);
    if (m_filter.valid() && m_count < kMaxSamples) m_levels[m_count++] = m_filter.level();
}

PlaceStats Recorder::end(uint32_t nowMs) {
    PlaceStats stats;
    if (!m_active) return stats;
    m_active = false;
    m_gapMs = std::max(m_gapMs, nowMs - m_lastMs);
    stats.seconds = static_cast<uint16_t>((nowMs - m_startMs + 500) / 1000);
    stats.longestGapS = static_cast<uint8_t>(std::min<uint32_t>(m_gapMs / 1000, 255));
    stats.movingPercent = static_cast<uint8_t>(m_answers ? 100 * m_moving / m_answers : 0);
    stats.samples = static_cast<uint16_t>(m_count);
    if (m_count == 0) return stats;
    // The levels stay in the order they came, for the log.
    int16_t histogram[128] = {};
    for (int i = 0; i < m_count; i++) histogram[std::clamp<int>(-m_levels[i], 0, 127)]++;
    const auto percentile = [&](int percent) {
        int left = (m_count - 1) * percent / 100;
        for (int v = 127; v >= 0; v--) { // the weakest first
            if (left < histogram[v]) return static_cast<int8_t>(-v);
            left -= histogram[v];
        }
        return static_cast<int8_t>(0);
    };
    stats.min = percentile(0);
    stats.p5 = percentile(5);
    stats.p10 = percentile(10);
    stats.p25 = percentile(25);
    stats.median = percentile(50);
    stats.max = percentile(100);
    return stats;
}

RecordingFault checkRecording(Place place, const PlaceStats &stats) {
    if (stats.seconds * 1000u + 1000u < Recorder::minMs(place)) return RecordingFault::TooShort;
    if (stats.samples < stats.seconds) return RecordingFault::TooFewAnswers; // of three or so a second
    // Out of reach for a while is fine when walking away, and nowhere else.
    if (place != Place::Away && stats.longestGapS >= 8) return RecordingFault::TooFewAnswers;
    const bool walking = place == Place::Around || place == Place::Away;
    if (walking && stats.movingPercent < 50) return RecordingFault::KeyWasStill;
    if (place == Place::Away && stats.max - stats.min < 10) return RecordingFault::NotFarEnough;
    return RecordingFault::None;
}

Verdict judge(const PlaceStats (&places)[kPlaces]) {
    Verdict v;
    v.complete = std::all_of(std::begin(places), std::end(places), [](const PlaceStats &p) { return p.samples > 0; });
    if (!v.complete) return v;
    const auto &at = [&](Place p) -> const PlaceStats & { return places[static_cast<int>(p)]; };
    const PlaceStats &around = at(Place::Around);
    const PlaceStats &away = at(Place::Away);

    v.baseDbm = std::min({at(Place::Seat).min, at(Place::Glovebox).min, at(Place::Boot).min, around.p5});
    v.awayDbm = away.longestGapS * 1000u >= kLostMs ? away.min : away.p10;
    v.nearDbm = around.p25;
    v.unlockOk = v.nearDbm - v.awayDbm >= kMinUnlockGapDb;

    const int gap = v.baseDbm - v.awayDbm;
    v.lockOk = gap >= kMinGapDb;
    if (v.lockOk) {
        v.farDbm = static_cast<int8_t>(v.baseDbm - std::clamp(gap * 6 / 10, 6, 12));
    } else {
        // Good only for noticing that the key comes from afar, not for locking.
        const int far = v.awayDbm + std::max(0, v.nearDbm - v.awayDbm) * 3 / 10;
        v.farDbm = static_cast<int8_t>(std::min(far, v.nearDbm - 6));
    }
    return v;
}

} // namespace Keyless
