#include "protocol.h"

#include <cstring>

namespace Keyless {

namespace {

// What an AES-CMAC is over: which message it is, first, so that one kind can
// never stand in for another.
constexpr uint8_t kLabelAnswer[4] = {'Y', 'K', 'A', kProtocolVersion};
constexpr uint8_t kLabelNotice[4] = {'Y', 'K', 'R', kProtocolVersion};

void packReport(const Report &report, uint8_t out[kReportSize]) {
    out[0] = report.flags;
    out[1] = report.motion;
    out[2] = report.battery;
    out[3] = static_cast<uint8_t>(report.rssi);
}

void macOf(const uint8_t label[4], const uint8_t secret[kSecretSize], uint8_t purpose, const uint8_t *nonce,
           const uint8_t *report, uint8_t mac[kMacSize]) {
    uint8_t message[4 + 1 + kNonceSize + kReportSize];
    memcpy(message, label, 4);
    message[4] = purpose;
    memcpy(message + 5, nonce, kNonceSize);
    memcpy(message + 5 + kNonceSize, report, kReportSize);
    aesCmac(secret, message, sizeof(message), mac);
}

void sign(const uint8_t label[4], const uint8_t *secret, uint8_t purpose, const uint8_t *nonce,
          const Report &report, uint8_t out[kAnswerSize]) {
    packReport(report, out);
    macOf(label, secret, purpose, nonce, out, out + kReportSize);
}

bool verify(const uint8_t label[4], const uint8_t *secret, uint8_t purpose, const uint8_t *nonce,
            const uint8_t *data, size_t length, Report &report) {
    if (length != kAnswerSize) return false;
    uint8_t mac[kMacSize];
    macOf(label, secret, purpose, nonce, data, mac);
    const bool good = sameBytes(mac, data + kReportSize, kMacSize);
    wipe(mac, sizeof(mac)); // the right answer to a challenge that may still be open
    if (!good) return false;
    report.flags = data[0];
    report.motion = data[1];
    report.battery = data[2];
    report.rssi = static_cast<int8_t>(data[3]);
    return true;
}

} // namespace

int movingSlots(uint8_t motion, int slots) {
    int n = 0;
    for (int i = 0; i < slots && i < 8; i++) n += motion >> i & 1;
    return n;
}

void encodeChallenge(Purpose purpose, const uint8_t nonce[kNonceSize], uint8_t out[kChallengeSize]) {
    out[0] = kProtocolVersion;
    out[1] = static_cast<uint8_t>(purpose);
    memcpy(out + 2, nonce, kNonceSize);
}

bool decodeChallenge(const uint8_t *data, size_t length, Purpose &purpose, uint8_t nonce[kNonceSize]) {
    if (length != kChallengeSize || data[0] != kProtocolVersion) return false;
    if (data[1] < static_cast<uint8_t>(Purpose::Presence) || data[1] > static_cast<uint8_t>(Purpose::Pairing)) {
        return false;
    }
    purpose = static_cast<Purpose>(data[1]);
    memcpy(nonce, data + 2, kNonceSize);
    return true;
}

void encodeAnswer(const uint8_t secret[kSecretSize], Purpose purpose, const uint8_t nonce[kNonceSize],
                  const Report &report, uint8_t out[kAnswerSize]) {
    sign(kLabelAnswer, secret, static_cast<uint8_t>(purpose), nonce, report, out);
}

bool checkAnswer(const uint8_t secret[kSecretSize], Purpose purpose, const uint8_t nonce[kNonceSize],
                 const uint8_t *data, size_t length, Report &report) {
    return verify(kLabelAnswer, secret, static_cast<uint8_t>(purpose), nonce, data, length, report);
}

void encodeNotice(const uint8_t secret[kSecretSize], const uint8_t nonce[kNonceSize], const Report &report,
                  uint8_t out[kAnswerSize]) {
    Report resting = report;
    resting.flags |= Report::kResting;
    sign(kLabelNotice, secret, 0, nonce, resting, out);
}

bool checkNotice(const uint8_t secret[kSecretSize], const uint8_t nonce[kNonceSize], const uint8_t *data,
                 size_t length, Report &report) {
    return verify(kLabelNotice, secret, 0, nonce, data, length, report) && (report.flags & Report::kResting);
}

void encodePairing(const uint8_t secret[kSecretSize], uint8_t out[kPairingSize]) {
    out[0] = kProtocolVersion;
    memcpy(out + 1, secret, kSecretSize);
}

bool decodePairing(const uint8_t *data, size_t length, uint8_t secret[kSecretSize]) {
    if (length != kPairingSize || data[0] != kProtocolVersion) return false;
    // All the same byte is a mistake somewhere, not something made at random.
    bool random = false;
    for (size_t i = 2; i < kPairingSize; i++) random = random || data[i] != data[1];
    if (!random) return false;
    memcpy(secret, data + 1, kSecretSize);
    return true;
}

void encodeInfo(const Info &info, uint8_t out[kInfoSize]) {
    out[0] = kProtocolVersion;
    out[1] = info.major;
    out[2] = info.minor;
    out[3] = info.patch;
    out[4] = info.battery;
    out[5] = static_cast<uint8_t>(info.batteryMv & 0xff);
    out[6] = static_cast<uint8_t>(info.batteryMv >> 8);
    out[7] = info.faults;
    out[8] = info.flags;
    out[9] = info.resetReason;
    out[10] = static_cast<uint8_t>(info.upMinutes & 0xff);
    out[11] = static_cast<uint8_t>(info.upMinutes >> 8);
    memcpy(out + 12, info.build, 4);
}

bool decodeInfo(const uint8_t *data, size_t length, Info &info) {
    if (length < kInfoSize || data[0] != kProtocolVersion) return false;
    info.major = data[1];
    info.minor = data[2];
    info.patch = data[3];
    info.battery = data[4];
    info.batteryMv = static_cast<uint16_t>(data[5] | data[6] << 8);
    info.faults = data[7];
    info.flags = data[8];
    info.resetReason = data[9];
    info.upMinutes = static_cast<uint16_t>(data[10] | data[11] << 8);
    memcpy(info.build, data + 12, 4);
    return true;
}

size_t encodeAdvert(uint8_t status, uint8_t out[31]) {
    size_t n = 0;
    out[n++] = 2; // flags: general discoverable, no classic Bluetooth
    out[n++] = 0x01;
    out[n++] = 0x06;
    out[n++] = 17; // the service, complete list of 128-bit UUIDs
    out[n++] = 0x07;
    const Uuid service = uuid(kUuidService);
    memcpy(out + n, service.bytes, 16);
    n += 16;
    out[n++] = 5; // manufacturer data
    out[n++] = 0xFF;
    out[n++] = kCompanyId & 0xff;
    out[n++] = kCompanyId >> 8;
    out[n++] = kProtocolVersion;
    out[n++] = status;
    return n;
}

bool decodeAdvert(const uint8_t *data, size_t length, uint8_t &status) {
    const Uuid service = uuid(kUuidService);
    bool ours = false;
    bool versionOk = false;
    for (size_t i = 0; i + 1 < length;) {
        const size_t len = data[i];
        if (len == 0 || i + 1 + len > length) break;
        const uint8_t type = data[i + 1];
        const uint8_t *value = data + i + 2;
        const size_t n = len - 1;
        if ((type == 0x07 || type == 0x06) && n >= 16) {
            for (size_t u = 0; u + 16 <= n; u += 16) ours = ours || memcmp(value + u, service.bytes, 16) == 0;
        } else if (type == 0xFF && n >= 4 && value[0] == (kCompanyId & 0xff) && value[1] == kCompanyId >> 8) {
            versionOk = value[2] == kProtocolVersion;
            status = value[3];
        }
        i += 1 + len;
    }
    return ours && versionOk;
}

} // namespace Keyless
