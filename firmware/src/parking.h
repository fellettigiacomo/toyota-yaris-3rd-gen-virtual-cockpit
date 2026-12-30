#pragma once

// Parking mode: what the board does while the car is off, if it is wired to
// stay powered (on the radio's USB it simply loses power with the car, and
// every start is a power-up).
//
// Once parking_timer.h says so, display_driver.cpp switches the screen off and
// calls enter(), which restarts the board. The restart frees everything the
// cockpit had running -- WiFi, LVGL, the frame buffers -- and this time begin()
// keeps setup() from going any further: the CPU slows down and only listens to
// the CAN bus. When the car's bus goes to sleep, some time after the car, so
// does the ESP32 (deep sleep); the first message on it wakes the ESP32 up to
// listen again. Unlocking the car does that, for instance.
//
// With the key set up (keyless_service.h) it also searches for it, and locks and
// unlocks the car when the key goes away or arrives. It does not deep sleep
// then: a car whose bus is asleep still has a key coming back to it. After 48
// hours without the car being on, or if Bluetooth fails, the search ends and all
// is as above. Bluetooth takes memory that only a restart gives back, so on the
// way out the board restarts once more, straight into the cockpit.
//
// The way out is the car being switched on: begin() returns and the cockpit
// starts as at power-up, boot animation and welcome included. The BOOT button
// does the same with the car off (maintenance mode, say).
//
// Any other way of starting -- power-up, a crash, a build just flashed -- is
// never taken for parking, so whatever goes wrong ends with the screen on. Two
// minutes later the board parks again, having heard nothing of the car.
//
// With a computer on the USB port it listens but does not deep sleep: that
// would take the port away, and flashing by cable with it. The radio counts as
// one, as long as it is awake and keeps its USB on.
namespace Parking {

// First thing in setup(). Returns at once unless the board is parked, in which
// case it returns when it no longer is. True if it was, even if a crash ended it:
// the panel was asleep, not off (see display_driver.cpp), and WLED may have been
// left on.
bool begin();

// What begin() returned.
bool wasParked();

// The screen is off already: restarts into parking mode. Not while the running
// build is on trial (Maintenance::mayRestart()): a restart rolls it back.
// `carHeard`: the car has been on since start-up, so this is a new stay.
[[noreturn]] void enter(bool carHeard);

} // namespace Parking
