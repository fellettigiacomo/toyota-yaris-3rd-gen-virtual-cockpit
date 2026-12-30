#pragma once

#include "level.h"

#include <cstdint>

// The range recordings of the guided procedure and what follows from them: the
// two thresholds, and whether they leave enough room to lock by itself.
namespace Keyless {

enum class Place : uint8_t {
    Around,   // the owner walks round the car, the key in their pocket
    Seat,     // the key inside, three times
    Glovebox,
    Boot,     // closed
    Away,     // the owner walks 15 m away and back
};
constexpr int kPlaces = 5;
const char *name(Place place);

// One recording, in dBm, of the smoothed signal.
struct PlaceStats {
    uint16_t samples = 0; // 0: not recorded
    uint16_t seconds = 0;
    int8_t min = 0, p5 = 0, p10 = 0, p25 = 0, median = 0, max = 0;
    uint8_t movingPercent = 0;
    uint8_t longestGapS = 0; // without an answer
};

enum class RecordingFault : uint8_t { None, TooShort, TooFewAnswers, KeyWasStill, NotFarEnough };
RecordingFault checkRecording(Place place, const PlaceStats &stats);

struct Verdict {
    bool complete = false; // all five there
    bool unlockOk = false;
    bool lockOk = false;   // inside and away can be told apart with room to spare
    int8_t nearDbm = 0;
    int8_t farDbm = 0;
    int8_t baseDbm = 0; // the weakest the key gets at the car, in it or next to it
    int8_t awayDbm = 0; // what is left of it 15 m away
};
Verdict judge(const PlaceStats (&places)[kPlaces]);

// Never closer than this to the weakest the key gets at the car.
constexpr int kFarBelowBase = 6;
constexpr int kNearAboveAway = 6; // ... and `near` above `away`

class Recorder {
public:
    static constexpr int kMaxSamples = 600;

    // For how long: less is refused, more is not needed.
    static uint32_t minMs(Place place);
    static uint32_t maxMs(Place place);

    void begin(Place place, uint32_t nowMs);
    void add(uint32_t nowMs, int8_t rssi, bool moving);
    PlaceStats end(uint32_t nowMs);
    void cancel() { m_active = false; }

    bool active() const { return m_active; }
    Place place() const { return m_place; }
    uint32_t elapsedMs(uint32_t nowMs) const { return m_active ? nowMs - m_startMs : 0; }
    bool full(uint32_t nowMs) const { return m_active && elapsedMs(nowMs) >= maxMs(m_place); }
    int count() const { return m_count; }
    const int8_t *levels() const { return m_levels; } // smoothed, in order

private:
    bool m_active = false;
    Place m_place = Place::Around;
    uint32_t m_startMs = 0;
    uint32_t m_lastMs = 0;
    uint32_t m_gapMs = 0;
    int m_count = 0;
    int m_answers = 0;
    int m_moving = 0;
    LevelFilter m_filter;
    int8_t m_levels[kMaxSamples];
};

} // namespace Keyless
