#pragma once

#include <cstdint>

// The LSM6DS3TR-C on the board, set up to do one thing: raise its INT1 line when
// the key is moved. 9 uA, the gyroscope off. Its line stays up until it is read,
// so looking at it a few times a second misses nothing.
namespace Motion {

// Returns the Keyless::Info::kFault... it found. Waits up to 0.4 s.
uint8_t begin();

// Whether the key has moved since the last call.
bool moved();

// Still answering, and still set up as begin() left it.
bool healthy();

// Takes the sensor's power away and begins anew; as begin().
uint8_t restart();

} // namespace Motion
