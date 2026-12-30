#pragma once

#include "fob.h"

#include <cstdint>

// The XIAO nRF52840 Sense itself: LEDs, battery, and everything on it that has
// to be told not to draw current. The pins: variants/xiao_nrf52840_sense.
namespace Board {

// First of all, before the motion sensor and Bluetooth.
void begin();
// The nRF52840's DC/DC converter, instead of its linear regulator: about half
// the current. Only once the SoftDevice runs, which owns that register.
void useDcDc();

void led(Keyless::Led led);

uint16_t batteryMv();
bool onUsbPower();

// Restarts the board if feedWatchdog() is not called for 8 s.
void startWatchdog();
void feedWatchdog();

} // namespace Board
