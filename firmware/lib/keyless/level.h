#pragma once

#include <cstdint>

// The key's signal, smoothed: the median of its last five answers, none older
// than three seconds. The same for the recordings the thresholds come from and
// for the decisions they are used in. A body in the way costs 10 dB or more
// from one answer to the next; the median lets one or two such pass.
namespace Keyless {

class LevelFilter {
public:
    static constexpr int kSamples = 5;
    static constexpr int kEnough = 3;
    static constexpr uint32_t kMaxAgeMs = 3000;

    void clear() { m_count = 0; }

    void add(uint32_t nowMs, int8_t rssi) {
        for (int i = kSamples - 1; i > 0; i--) m_last[i] = m_last[i - 1];
        m_last[0] = {nowMs, rssi};
        if (m_count < kSamples) m_count++;
        expire(nowMs);
    }

    void expire(uint32_t nowMs) {
        while (m_count && nowMs - m_last[m_count - 1].ms > kMaxAgeMs) m_count--;
    }

    bool valid() const { return m_count >= kEnough; }

    // Of the values there are; the lower of the middle two if they are even.
    int8_t level() const {
        int8_t v[kSamples];
        for (int i = 0; i < m_count; i++) {
            int j = i;
            for (; j > 0 && v[j - 1] > m_last[i].rssi; j--) v[j] = v[j - 1];
            v[j] = m_last[i].rssi;
        }
        return m_count ? v[(m_count - 1) / 2] : -127;
    }

private:
    struct Value {
        uint32_t ms;
        int8_t rssi;
    };
    Value m_last[kSamples] = {}; // the latest first
    int m_count = 0;
};

} // namespace Keyless
