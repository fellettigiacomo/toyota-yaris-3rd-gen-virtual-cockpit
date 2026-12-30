#pragma once

#include <cstdint>

// The secret shared with the cockpit, in the last pages of the chip's own flash
// before the bootloader. Two pages, written in turn, so that a battery giving up
// half way leaves the one from before. A new firmware does not touch them.
namespace SecretStore {

enum class Found : uint8_t { Nothing, Secret, Damaged };

Found load(uint8_t secret[16]);

// False if what is read back afterwards is not it. Takes some 0.2 s, and only
// works with Bluetooth on: the SoftDevice does the writing.
bool save(const uint8_t secret[16]);

} // namespace SecretStore
