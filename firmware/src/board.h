#pragma once

// Which version of the Waveshare board this is, and what depends on it.
//
// Waveshare sells this board in two versions whose display is wired
// differently (the table is in include/board_pins.h); the same firmware runs
// on both. Both have the TCA9554 I/O expander, and on it the enable of the
// backlight's LED driver.
namespace Board {

// Starts the sensor I2C bus (Wire1) and finds out the version. Call once,
// before the display and the IMU.
void begin();

// The pin that dims the backlight (see backlight.h).
int backlightPin();

// The pin wired to the panel's reset, or -1 where there is none to use. The V2
// has it on the expander, but its schematic also ties the line to 3V3 through
// a 0 ohm resistor (R40): pulling it low there could short the supply, so it
// is left alone and the panel is reset by command instead.
int panelResetPin();

// Switches the backlight's LED driver. The expander stays powered and keeps
// this through a restart or a deep sleep of the ESP32; at power-up a pull-up
// has it on. False if the expander does not answer (nothing changes then).
bool backlightPower(bool on);

} // namespace Board
