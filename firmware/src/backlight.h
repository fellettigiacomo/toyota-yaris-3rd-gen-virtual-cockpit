#pragma once

// The display's backlight. To be used from one task only (LVGL's).
//
// Its LED driver (AP3032) has an enable, on the I/O expander (board.h), and is
// dimmed by a PWM the ESP32 mixes into its feedback: the longer the pin is
// high, the dimmer. Full brightness is the pin not driven at all, which leaves
// the driver to itself, as at power-up.
namespace Backlight {

// Brightness in %, at once. 100 is full; 0 is off, LED driver included.
void set(float pct);

// One step of a fade: at most `stepPct` closer to `pct`. True once there.
bool fade(float pct, float stepPct);

} // namespace Backlight
