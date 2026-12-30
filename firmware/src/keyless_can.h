#pragma once

#include "car_state.h"
#include "door_command.h"
#include "engine.h"

#include "driver/twai.h"
#include "freertos/FreeRTOS.h"

#include <cstdint>

// Keyless entry's end of the CAN bus: what the car says about its locks and
// doors, and the only code in the cockpit that transmits. It has no task of its
// own: it runs in the loop of whoever reads the bus, parking mode (parking.cpp)
// or the decoder (can_decoder.cpp), so that nothing in Bluetooth, the page or
// the log can hold up the release of a press.
namespace KeylessCan {

// First thing in setup(): lets go of a press this board sent and did not live
// to release. Takes a few seconds at most, and only if there is one.
// True if there was.
bool releaseOwed();

// Nothing below does anything before this.
void enable();
bool enabled();

// --- in the loop that reads the bus ---
void onFrame(const twai_message_t &msg);
// After every twai_receive(), with the alerts read since. While it is busy the
// CAN driver is its own: no recovery, no stopping.
void tick(uint32_t alerts);
bool busy();
TickType_t wait(); // how long twai_receive() may take
void abort();      // lets go and ends, as soon as it can

// --- from any task ---
bool request(Keyless::DoorAction action); // false: one is under way
void read(Keyless::CarState &car, Keyless::DoorStatus &door);
// The car is off, and the driver's door has been opened since.
bool driverGettingOut();

} // namespace KeylessCan
