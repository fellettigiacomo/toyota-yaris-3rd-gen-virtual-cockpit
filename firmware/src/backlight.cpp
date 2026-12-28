#include "backlight.h"
#include "board.h"

#include <Arduino.h>

namespace Backlight {

namespace {

constexpr uint32_t kPwmHz = 50000;
constexpr uint8_t kPwmBits = 8;

// The PWM (3.3 V, smoothed by 10k and 100 nF) reaches the driver's feedback
// through 39k, against 5.1k from the 27 ohm that senses the LED current; the
// driver holds that feedback at 0.2 V. Solving for the current, linear in the
// duty: none left from 164 of 255 up, and at 15 the same as with the pin not
// driven, which is this module's 100%.
constexpr float kDutyDark = 164.0f;
constexpr float kDutyFull = 15.0f;

float g_pct = 100.0f;
bool g_dimming = false; // the PWM is on the pin

enum class Power : uint8_t { Unknown, Off, On };
Power g_power = Power::Unknown; // the expander may have kept it off since the last boot

void setPower(Power power) {
    if (g_power != power && Board::backlightPower(power == Power::On)) g_power = power;
}

} // namespace

void set(float pct) {
    g_pct = pct;
    const int pin = Board::backlightPin();
    if (pct >= 100.0f) {
        if (g_dimming) ledcDetach(pin);
        g_dimming = false;
        pinMode(pin, INPUT);
    } else {
        if (!g_dimming) g_dimming = ledcAttach(pin, kPwmHz, kPwmBits);
        const float duty = kDutyDark + (kDutyFull - kDutyDark) * pct / 100.0f;
        ledcWrite(pin, static_cast<uint32_t>(lroundf(duty)));
    }
    setPower(pct > 0.0f ? Power::On : Power::Off);
}

bool fade(float pct, float stepPct) {
    if (g_pct == pct) return true;
    const float delta = pct - g_pct;
    set(fabsf(delta) <= stepPct ? pct : g_pct + copysignf(stepPct, delta));
    return g_pct == pct;
}

} // namespace Backlight
