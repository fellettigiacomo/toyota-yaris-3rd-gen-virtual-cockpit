#pragma once

#include <cstddef>
#include <cstdint>

// AES-128 and AES-CMAC (RFC 4493), in plain C++: the cockpit, the key and the
// tests on the PC run the same code, checked there against the RFC's vectors
// and at every start of the key against one of them (cmacSelfTest()).
namespace Keyless {

constexpr size_t kAesBlock = 16;

void aes128Encrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]);
void aesCmac(const uint8_t key[16], const uint8_t *message, size_t length, uint8_t mac[16]);

// Takes the same time wherever the first difference is.
bool sameBytes(const uint8_t *a, const uint8_t *b, size_t n);

// Overwrites a secret for good: a plain memset() may be optimised away.
void wipe(void *p, size_t n);

bool cmacSelfTest();

} // namespace Keyless
