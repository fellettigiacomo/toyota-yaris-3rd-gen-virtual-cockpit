#pragma once

#include <cstdint>

// Steering-wheel buttons on the radio's SW2 line, read by voltage.
//
// The pink SW2 wire is pulled out of the radio's 28-pin connector (pin 22)
// and wired here instead; SWG (pin 23, red) stays on the radio and is
// tapped for ground:
//
//   3V3 --[10k]--+-- SW2 (pink, steering-wheel side)
//                |
//                +--[1k]-- PIN_STEERING_SW2
//   GND ----------------- SWG (red)
//
// MODE shorts SW2 to SWG (~0 V). On Hook / Off Hook go through resistors,
// and a fixed resistor across the pad keeps the idle level high. Levels
// measured on the car (2026-12-04, several presses each, mV at the pin):
//
//   idle      ~2906
//   MODE      ~90-117
//   Off Hook  ~223-257   (upper phone button, "up")
//   On Hook   ~468-474   (lower phone button, "down")
//
// The 10k must be external: the internal pull-up (~45k) alone would pull
// the phone buttons down near MODE's level. begin() still enables it, so a
// board without this mod idles instead of reading a floating pin as random
// presses.
namespace SteeringButtons {

// A long press fires while the button is still held (after kLongPressMs);
// a short one on release, and only if the long one did not fire. So a short
// MODE arrives ~100-150 ms after the finger lifts rather than when it lands:
// that is the price of telling it apart from a long one before acting.
// The phone buttons have a long press too, held clearly longer than MODE's:
// the upper one switches profile, the lower one opens maintenance mode.
enum class Event : uint8_t {
    None,
    ModeShort,
    ModeLong,
    HookUpShort,   // upper phone button (Off Hook)
    HookDownShort, // lower phone button (On Hook)
    HookDownLong,  // lower phone button held: maintenance mode in and out
    HookUpLong,    // upper phone button held: next profile
};

// Claims the pin for the ADC, re-enables its internal pull-up (ADC setup
// turns it off) and starts the sampling task. Call once at startup.
void begin();

// Returns the oldest event not yet taken, None if there is none. Safe to
// call from any task, at any rate: events queue up in between.
Event poll();

const char *eventName(Event event);

} // namespace SteeringButtons
