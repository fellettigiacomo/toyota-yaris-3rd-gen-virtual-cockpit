#pragma once

#include <cstdint>

// Restarts the board makes on purpose, and what for: told across the restart
// in RTC memory, which only a power-up clears.
namespace Restart {

enum class For : uint32_t {
    Nothing = 0,
    Parking = 0x5041524B, // "PARK": the car is off, see parking.h
    Cockpit = 0x434F434B, // "COCK": out of parking mode, with Bluetooth left behind
    Maintenance = 0x4D41494E, // "MAIN": the cockpit, with maintenance open
    KeySetup = 0x4B455953, // "KEYS": the key's guided procedure, see keyless_service.h
};

// What this start is for. Nothing: a power-up, a crash, a new build, deep sleep.
For reason();

[[noreturn]] void into(For what);

} // namespace Restart
