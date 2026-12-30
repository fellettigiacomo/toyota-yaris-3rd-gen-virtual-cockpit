#include <bluefruit.h>
#include <utility/bonding.h>

// Bluefruit keeps the keys of everything that has ever paired with the board in a
// file system in flash, and writes to it behind our back. This key has no use for
// them: Bluetooth's own pairing only carries our secret over once, encrypted, and
// proves nothing (firmware/lib/keyless/protocol.h). So here are its functions
// again, all of them, doing nothing; the linker then leaves its own out.
void bond_init(void) {}
void bond_clear_prph(void) {}
void bond_clear_cntr(void) {}
void bond_clear_all(void) {}
void bond_remove_key(uint8_t, ble_gap_addr_t const *) {}
bool bond_save_keys(uint8_t, uint16_t, bond_keys_t const *) { return false; }
bool bond_load_keys(uint8_t, ble_gap_addr_t *, bond_keys_t *) { return false; }
bool bond_save_cccd(uint8_t, uint16_t, ble_gap_addr_t const *) { return false; }
bool bond_load_cccd(uint8_t, uint16_t, ble_gap_addr_t const *) { return false; }
void bond_print_list(uint8_t) {}
