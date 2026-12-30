#include "secret_store.h"

#include "aes_cmac.h"
#include "event_log.h"

#include <InternalFileSystem.h>
#include <flash/flash_nrf5x.h>

#include <cstring>

namespace SecretStore {

namespace {

// Outside the program's own space (linker/xiao_s140_v7.ld).
constexpr uint32_t kPages[2] = {0xED000, 0xEE000};
constexpr uint32_t kMagic = 0x594B5331; // "YKS1"

struct Record {
    uint32_t magic;
    uint32_t sequence;
    uint8_t secret[16];
    uint16_t crc; // of all of the above
    uint16_t unused;
};

const Record &at(int page) { return *reinterpret_cast<const Record *>(kPages[page]); }

bool good(const Record &r) { return r.magic == kMagic && r.crc == Keyless::crc16(&r, offsetof(Record, crc)); }

int newest() {
    const bool a = good(at(0)), b = good(at(1));
    if (a && b) return static_cast<int32_t>(at(1).sequence - at(0).sequence) > 0 ? 1 : 0;
    return a ? 0 : b ? 1 : -1;
}

} // namespace

Found load(uint8_t secret[16]) {
    const int page = newest();
    if (page >= 0) {
        memcpy(secret, at(page).secret, 16);
        return Found::Secret;
    }
    // Something of ours that is not good any more is worth a red light. Anything
    // else is what the factory left there.
    return at(0).magic == kMagic || at(1).magic == kMagic ? Found::Damaged : Found::Nothing;
}

bool save(const uint8_t secret[16]) {
    const int current = newest();
    const int page = current == 0 ? 1 : 0;
    Record r = {};
    r.magic = kMagic;
    r.sequence = current >= 0 ? at(current).sequence + 1 : 1;
    memcpy(r.secret, secret, 16);
    r.crc = Keyless::crc16(&r, offsetof(Record, crc));
    flash_nrf5x_write(kPages[page], &r, sizeof(r));
    flash_nrf5x_flush();
    const bool stored = memcmp(&at(page), &r, sizeof(r)) == 0 && newest() == page;
    Keyless::wipe(&r, sizeof(r));
    return stored;
}

} // namespace SecretStore
