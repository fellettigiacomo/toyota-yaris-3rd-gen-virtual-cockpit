#include "keyless_store.h"
#include "protocol.h"

#include <Arduino.h>
#include <Preferences.h>
#include <algorithm>
#include <cstring>
#include <ctime>
#include <sys/time.h>
#include <type_traits>

#include "esp_attr.h"
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

using namespace Keyless;

namespace KeylessStore {

namespace {

// --- NVS -------------------------------------------------------------------------

constexpr const char *kNs = "keyless";
constexpr const char *kUnlockKey = "autoUnlock";
constexpr const char *kLockKey = "autoLock";

// Stored as it is: a build that lays it out differently changes the version,
// and the old one then counts as none.
template <typename T> struct Blob {
    static_assert(std::is_trivially_copyable<T>::value, "stored byte by byte");
    uint32_t version;
    T value;
    uint16_t crc;
};
constexpr uint32_t kPairingVersion = 1;
constexpr uint32_t kProgressVersion = 1;

template <typename T> uint16_t crcOf(const Blob<T> &blob) { return crc16(&blob, offsetof(Blob<T>, crc)); }

template <typename T> bool getBlob(Preferences &p, const char *key, uint32_t version, T &value) {
    Blob<T> blob;
    memset(static_cast<void *>(&blob), 0, sizeof(blob));
    const bool good = p.isKey(key) && p.getBytesLength(key) == sizeof(blob) &&
                      p.getBytes(key, &blob, sizeof(blob)) == sizeof(blob) && blob.version == version &&
                      blob.crc == crcOf(blob);
    if (good) value = blob.value;
    wipe(&blob, sizeof(blob));
    return good;
}

template <typename T> void putBlob(Preferences &p, const char *key, uint32_t version, const T &value) {
    Blob<T> blob;
    memset(static_cast<void *>(&blob), 0, sizeof(blob)); // the gaps between the fields too: they are in the CRC
    blob.version = version;
    memcpy(static_cast<void *>(&blob.value), &value, sizeof(value));
    blob.crc = crcOf(blob);
    if (p.putBytes(key, &blob, sizeof(blob)) != sizeof(blob)) Serial.printf("[keyless] %s not stored\n", key);
    wipe(&blob, sizeof(blob));
}

// --- log ---------------------------------------------------------------------------

constexpr size_t kSector = 4096;
constexpr size_t kPerSector = kSector / sizeof(LogRecord);
constexpr size_t kSectors = 64;
constexpr size_t kSlots = kSectors * kPerSector; // 8192

const esp_partition_t *g_partition = nullptr;
SemaphoreHandle_t g_mutex = nullptr;
size_t g_at = 0;          // the next slot to be written
uint32_t g_next = 1;      // the next sequence number
uint32_t g_flushed = 0;   // the last one in flash
uint16_t g_boot = 0;      // of this start: one more than the last in the log

// Told apart from what a power-up leaves there by their CRC and sequence.
constexpr size_t kWaiting = 32;
RTC_NOINIT_ATTR LogRecord g_waiting[kWaiting]; // record n at n % kWaiting

struct Locked {
    Locked() { xSemaphoreTake(g_mutex, portMAX_DELAY); }
    ~Locked() { xSemaphoreGive(g_mutex); }
};

bool readSlot(size_t slot, LogRecord &record) {
    return esp_partition_read(g_partition, slot * sizeof(LogRecord), &record, sizeof(record)) == ESP_OK;
}

bool blank(const LogRecord &record) {
    const uint8_t *p = reinterpret_cast<const uint8_t *>(&record);
    return std::all_of(p, p + sizeof(record), [](uint8_t b) { return b == 0xFF; });
}

void findPlace() {
    // The newest sector is the one with the highest sequence in it. The first
    // record of each will do, or the next few should it be damaged.
    size_t newest = kSectors;
    uint32_t highest = 0;
    LogRecord r;
    for (size_t sector = 0; sector < kSectors; sector++) {
        for (size_t i = 0; i < 4; i++) {
            if (!readSlot(sector * kPerSector + i, r) || !intact(r)) continue;
            if (r.sequence > highest) highest = r.sequence, newest = sector;
            break;
        }
    }
    if (newest == kSectors) {
        g_at = 0; // empty, or somebody else's
        return;
    }
    size_t used = 0;
    for (size_t i = 0; i < kPerSector; i++) {
        if (!readSlot(newest * kPerSector + i, r)) continue;
        if (!blank(r)) used = i + 1;
        if (intact(r) && r.sequence >= highest) highest = r.sequence, g_boot = r.boot;
    }
    g_at = (newest * kPerSector + used) % kSlots;
    g_flushed = highest;
    g_next = highest + 1;
}

void write(const LogRecord &record) {
    if (g_at % kPerSector == 0) {
        esp_partition_erase_range(g_partition, g_at * sizeof(LogRecord), kSector);
    }
    esp_partition_write(g_partition, g_at * sizeof(LogRecord), &record, sizeof(record));
    g_at = (g_at + 1) % kSlots;
}

void flushLocked() {
    if (!g_partition) return;
    while (g_flushed + 1 != g_next) {
        g_flushed++;
        const LogRecord record = g_waiting[g_flushed % kWaiting]; // flash is not written from RTC memory
        if (intact(record) && record.sequence == g_flushed) write(record);
    }
}

void appendLocked(LogType type, const uint8_t *data, size_t n) {
    if (g_next - g_flushed > kWaiting) flushLocked();
    if (!g_partition) g_flushed = g_next - 1; // nowhere to go: the latest are kept in RTC memory
    LogRecord r;
    r.sequence = g_next++;
    r.epoch = clockNow();
    r.upMs = millis();
    r.boot = g_boot;
    r.type = type;
    r.length = static_cast<uint8_t>(std::min(n, LogRecord::kData));
    if (r.length) memcpy(r.data, data, r.length);
    seal(r);
    g_waiting[r.sequence % kWaiting] = r;

    char text[256];
    formatRecord(r, text, sizeof(text));
    Serial.printf("[keyless] %s\n", text);
}

} // namespace

Kept load() {
    Kept k;
    Preferences p;
    if (!p.begin(kNs, true)) return k; // nothing stored yet
    for (const SettingInfo &s : kSettings) k.settings.*s.field = p.getShort(s.key, k.settings.*s.field);
    k.settings.autoUnlock = p.getShort(kUnlockKey, 0) == 1;
    k.settings.autoLock = p.getShort(kLockKey, 0) == 1;
    clampSettings(k.settings);
    if (!getBlob(p, "pairing", kPairingVersion, k.pairing)) k.pairing = Pairing();
    if (!getBlob(p, "progress", kProgressVersion, k.progress)) k.progress = Progress();
    k.guard.mark = static_cast<Guard::Mark>(p.getUChar("mark", 0));
    k.guard.strikes = p.getUChar("strikes", 0);
    k.guard.clean = p.getUChar("clean", 0);
    p.end();
    return k;
}

void saveSettings(const Settings &settings) {
    const Settings defaults;
    Preferences p;
    p.begin(kNs, false);
    // A setting nobody has touched is not stored: it follows the build's default.
    for (const SettingInfo &s : kSettings) {
        const int16_t value = settings.*s.field;
        if (value == defaults.*s.field) {
            if (p.isKey(s.key)) p.remove(s.key);
        } else if (p.getShort(s.key, defaults.*s.field) != value) {
            p.putShort(s.key, value);
        }
    }
    p.putShort(kUnlockKey, settings.autoUnlock);
    p.putShort(kLockKey, settings.autoLock);
    p.end();
}

void savePairing(const Pairing &pairing) {
    Preferences p;
    p.begin(kNs, false);
    if (pairing.valid) {
        putBlob(p, "pairing", kPairingVersion, pairing);
    } else {
        p.remove("pairing");
    }
    p.end();
}

void saveProgress(const Progress &progress) {
    Preferences p;
    p.begin(kNs, false);
    putBlob(p, "progress", kProgressVersion, progress);
    p.end();
}

void saveGuard(const Guard &guard) {
    Preferences p;
    p.begin(kNs, false);
    p.putUChar("mark", static_cast<uint8_t>(guard.mark));
    p.putUChar("strikes", guard.strikes);
    p.putUChar("clean", guard.clean);
    p.end();
}

void openLog() {
    if (g_mutex) return;
    g_mutex = xSemaphoreCreateMutex();
    Locked lock;
    // By its label: it is the board's standard table (default_16MB.csv), and
    // an update over the air cannot change that.
    g_partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "spiffs");
    if (g_partition && g_partition->size < kSectors * kSector) g_partition = nullptr;
    if (!g_partition) {
        Serial.println("[keyless] no room for the log in flash");
        return;
    }
    findPlace();
    // What the last start did not get round to writing, in order: a number
    // that is missing was damaged, or has been in flash all along.
    for (uint32_t n = g_flushed + 1; n <= g_flushed + kWaiting; n++) {
        const LogRecord &r = g_waiting[n % kWaiting];
        if (intact(r) && r.sequence == n) g_next = n + 1, g_boot = r.boot;
    }
    g_boot++;
    flushLocked();
}

void log(LogType type, const uint8_t *data, size_t n) {
    if (!g_mutex) return;
    Locked lock;
    appendLocked(type, data, n);
}

void flushLog() {
    if (!g_mutex) return;
    Locked lock;
    flushLocked();
}

void readLog(size_t most, bool (*line)(const LogRecord &record, void *arg), void *arg) {
    if (!g_mutex) return;
    flushLog();
    if (!g_partition) return;
    size_t at, count = std::min(most, kSlots - kPerSector); // the sector about to be erased is left out
    {
        Locked lock;
        at = (g_at + kSlots - count) % kSlots;
    }
    for (; count > 0; count--, at = (at + 1) % kSlots) {
        LogRecord r;
        if (readSlot(at, r) && intact(r) && !line(r, arg)) return;
    }
}

uint32_t clockNow() {
    const time_t now = time(nullptr);
    return now > 1700000000 ? static_cast<uint32_t>(now) : 0;
}

void setClock(uint32_t epoch) {
    if (epoch < 1700000000) return;
    const uint32_t now = clockNow();
    if (now && now + 60 > epoch && epoch + 60 > now) return; // close enough
    const timeval tv = {static_cast<time_t>(epoch), 0};
    settimeofday(&tv, nullptr); // runs on through restarts and deep sleep
    log(LogType::ClockSet);
}

} // namespace KeylessStore
