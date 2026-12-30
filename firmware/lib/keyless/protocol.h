#pragma once

#include "aes_cmac.h"

#include <cstddef>
#include <cstdint>

// What the key and the cockpit say to each other over Bluetooth LE. The key is
// the peripheral. It advertises one service with four characteristics:
//
//   challenge  written by the cockpit: version, purpose, 16 random bytes
//   answer     notified by the key: its report (4 bytes) and the AES-CMAC, in
//              full, of purpose, random bytes and report
//   pairing    written by the cockpit, on an encrypted link only: the secret
//   info       read by the cockpit: version, battery, self-test
//
// What proves that the key is there is an answer to random bytes the cockpit
// has just made: recorded, it is worth nothing later. An answer for one purpose
// is no good for another. The Bluetooth link itself proves nothing and is not
// trusted for anything but carrying the secret, once, at pairing.
//
// Everything fits the 20 bytes every BLE link can carry without negotiating.
//
// What this does not stop is a relay: somebody near the key passing on, as they
// come, the messages of somebody else near the car. No plain BLE key does. The
// key being silent while it lies still is what limits it.
namespace Keyless {

constexpr uint8_t kProtocolVersion = 1;

constexpr size_t kSecretSize = 16;
constexpr size_t kNonceSize = 16;
constexpr size_t kMacSize = 16;
constexpr size_t kReportSize = 4;
constexpr size_t kChallengeSize = 2 + kNonceSize;
constexpr size_t kAnswerSize = kReportSize + kMacSize;
constexpr size_t kPairingSize = 1 + kSecretSize;
constexpr size_t kInfoSize = 16;
static_assert(kChallengeSize <= 20 && kAnswerSize <= 20, "more than a BLE packet carries without asking");

// 39edeXXX-2740-43ac-af19-67662c50cbaa, made up for this project. Little-endian,
// as both Bluetooth stacks want them; bytes 12 and 13 tell them apart.
constexpr uint16_t kUuidService = 0xe250;
constexpr uint16_t kUuidChallenge = 0xe251;
constexpr uint16_t kUuidAnswer = 0xe252;
constexpr uint16_t kUuidPairing = 0xe253;
constexpr uint16_t kUuidInfo = 0xe254;

struct Uuid {
    uint8_t bytes[16];
};
constexpr Uuid uuid(uint16_t which) {
    return {{0xaa, 0xcb, 0x50, 0x2c, 0x66, 0x67, 0x19, 0xaf, 0xac, 0x43, 0x40, 0x27,
             static_cast<uint8_t>(which & 0xff), static_cast<uint8_t>(which >> 8), 0xed, 0x39}};
}

// Neutral: what a phone nearby would show.
constexpr char kDeviceName[] = "Tag";

// What an answer is asked for.
enum class Purpose : uint8_t {
    Presence = 1, // where the key is
    Unlock = 2,   // right before the car is unlocked
    Lock = 3,     // ... and locked
    Pairing = 4,  // the key has stored the new secret
};

// What the key knows about itself, in every answer and covered by its AES-CMAC.
struct Report {
    static constexpr uint8_t kResting = 1 << 0; // has been still for so long that it stops talking now
    static constexpr uint8_t kFault = 1 << 1;   // the self-test found something: see Info
    static constexpr uint8_t kCharging = 1 << 2;

    uint8_t flags = 0;
    uint8_t motion = 0; // the last 8 half seconds, bit 0 the latest: 1 if it moved
    uint8_t battery = 0; // percent
    int8_t rssi = 0;     // of the cockpit, as the key hears it; 0 = not known
};

// How many of the last `slots` half seconds the key moved in.
int movingSlots(uint8_t motion, int slots);

// --- challenge ---
void encodeChallenge(Purpose purpose, const uint8_t nonce[kNonceSize], uint8_t out[kChallengeSize]);
// False if it is no challenge of this version.
bool decodeChallenge(const uint8_t *data, size_t length, Purpose &purpose, uint8_t nonce[kNonceSize]);

// --- answer ---
void encodeAnswer(const uint8_t secret[kSecretSize], Purpose purpose, const uint8_t nonce[kNonceSize],
                  const Report &report, uint8_t out[kAnswerSize]);
// False if it is not the one to this challenge, from the holder of this secret.
bool checkAnswer(const uint8_t secret[kSecretSize], Purpose purpose, const uint8_t nonce[kNonceSize],
                 const uint8_t *data, size_t length, Report &report);

// --- resting notice ---
// Not asked for: sent before the key goes silent, on the answer characteristic,
// over the last random bytes it was sent. Its report has kResting set.
void encodeNotice(const uint8_t secret[kSecretSize], const uint8_t nonce[kNonceSize], const Report &report,
                  uint8_t out[kAnswerSize]);
bool checkNotice(const uint8_t secret[kSecretSize], const uint8_t nonce[kNonceSize], const uint8_t *data,
                 size_t length, Report &report);

// --- pairing ---
void encodePairing(const uint8_t secret[kSecretSize], uint8_t out[kPairingSize]);
bool decodePairing(const uint8_t *data, size_t length, uint8_t secret[kSecretSize]);

// --- info ---
struct Info {
    // Faults: bit n is n+1 red flashes at reset.
    static constexpr uint8_t kFaultMotionSensor = 1 << 0;    // 1 flash: the sensor does not answer
    static constexpr uint8_t kFaultMotionInterrupt = 1 << 1; // 2: its wake-up line does not work
    static constexpr uint8_t kFaultStorage = 1 << 2;         // 3: the secret cannot be stored or read back
    static constexpr uint8_t kFaultBluetooth = 1 << 3;       // 4
    static constexpr uint8_t kFaultBattery = 1 << 4;         // 5: nearly empty
    static constexpr uint8_t kFaultCrypto = 1 << 5;          // 6
    static constexpr int kFaultCount = 6;

    static constexpr uint8_t kPaired = 1 << 0;
    static constexpr uint8_t kPairingOpen = 1 << 1;

    uint8_t major = 0, minor = 0, patch = 0;
    uint8_t battery = 0; // percent
    uint16_t batteryMv = 0;
    uint8_t faults = 0;
    uint8_t flags = 0;
    uint8_t resetReason = 0; // the nRF52840's RESETREAS, folded: see remote/src/main.cpp
    uint16_t upMinutes = 0;
    uint8_t build[4] = {}; // the first characters of its commit
};
void encodeInfo(const Info &info, uint8_t out[kInfoSize]);
bool decodeInfo(const uint8_t *data, size_t length, Info &info);

// --- advertisement ---
// Manufacturer data: 0xFFFF ("no company"), protocol version, status.
constexpr uint16_t kCompanyId = 0xFFFF;
struct AdvertStatus {
    static constexpr uint8_t kPairingOpen = 1 << 0;
    static constexpr uint8_t kResting = 1 << 1; // about to go silent, being still
    static constexpr uint8_t kPaired = 1 << 2;
};

// The advertisement's data as sent, at most 31 bytes; returns the length.
size_t encodeAdvert(uint8_t status, uint8_t out[31]);
// False unless it is one of ours, of this version.
bool decodeAdvert(const uint8_t *data, size_t length, uint8_t &status);

} // namespace Keyless
