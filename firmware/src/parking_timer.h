#pragma once

#include "app_config.h"

#include <cstdint>

// Decides when the trip summary is up and when the board goes into parking
// mode (parking.h). app_ui.cpp feeds it on every update and shows what it says.
//
//   car on                            the normal screens
//   switched off, after a trip        the summary: 15 s, or until a press; then park
//   switched off, without a trip      park after 5 s
//   not heard at all since start-up   park 2 min after the last press
//   nothing to wait for (parkNow)     park at once, unless the car is on
//
// Maintenance, while it is open, holds all of this; closing it starts it over.
//
// Nothing here touches the hardware, not even the clock, so that
// sim/parking_timer_test.cpp can run it on a computer.
class ParkingTimer {
public:
    enum class State : uint8_t { Awake, Recap, Park };

    struct Input {
        uint32_t nowMs = 0;
        bool carHeard = false;   // the car has been on since start-up...
        uint32_t carHeardMs = 0; // ...and this is when it was last heard
        bool trip = false;       // there is a trip worth a summary
        bool press = false;      // a button or a tap
        bool hold = false;       // maintenance is open
        bool mayPark = true;     // false while a restart would break something
        bool parkNow = false;    // the driver is getting out, and the key is waited for
    };

    State update(const Input &in) {
        const bool carOff = in.carHeard && in.nowMs - in.carHeardMs > PARKING_CAR_OFF_MS;
        const bool awake = in.hold || (in.carHeard && !carOff);
        if (!m_started || awake || carOff != m_carOff) {
            m_started = true;
            m_carOff = carOff;
            m_sinceMs = in.nowMs;
            m_pressed = false;
            m_recapOver = false;
        }
        if (awake) return State::Awake;
        if (in.parkNow && in.mayPark) return State::Park;

        if (carOff && in.trip && !m_recapOver) {
            // One that runs out while parking has to wait just stays up.
            const bool over = in.nowMs - m_sinceMs >= PARKING_RECAP_MS && in.mayPark;
            if (!in.press && !over) return State::Recap;
            m_recapOver = true;
        }
        if (m_recapOver) return in.mayPark ? State::Park : State::Awake;

        if (in.press) {
            m_pressed = true;
            m_sinceMs = in.nowMs;
        }
        const uint32_t limitMs = carOff && !m_pressed ? PARKING_NO_RECAP_MS : PARKING_IDLE_MS;
        return in.nowMs - m_sinceMs >= limitMs && in.mayPark ? State::Park : State::Awake;
    }

    // The car was on and has been switched off.
    bool carOff() const { return m_carOff; }

private:
    bool m_started = false;
    bool m_carOff = false;
    uint32_t m_sinceMs = 0;   // what the limits count from
    bool m_pressed = false;   // someone is using it, car off or not
    bool m_recapOver = false; // run out, or put away with a press
};
