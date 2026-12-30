#pragma once

#include "boot.h"
#include "engine.h"
#include "event_log.h"

#include <cstddef>
#include <cstdint>

// What keyless entry keeps in flash.
//
//   NVS, namespace "keyless": one key per setting (Keyless::kSettings) and per
//   switch, the pairing with its secret, how far the guided procedure has got,
//   and whether Bluetooth can be trusted (Keyless::Guard).
//
//   The log: 32-byte records, one after the other round the first 256 KB of the
//   partition the board's table calls "spiffs", which nothing else uses. What
//   has not been written yet is in RTC memory, so that the last records before
//   a crash are not the ones that are missing.
//
// The secret leaves this file only for the link's own use: it is in no log, no
// page and no print.
namespace KeylessStore {

struct Kept {
    Keyless::Settings settings;
    Keyless::Pairing pairing;
    Keyless::Progress progress;
    Keyless::Guard guard;
};

// Needs NVS and nothing else: also used before setup(), from bleInUse().
Kept load();

void saveSettings(const Keyless::Settings &settings);
void savePairing(const Keyless::Pairing &pairing); // not valid: erases it
void saveProgress(const Keyless::Progress &progress);
void saveGuard(const Keyless::Guard &guard);

// --- the log ---
// Finds its place in flash, and saves what the last start left in RTC memory.
// Whoever writes or reads calls it first; again does nothing.
void openLog();
void log(Keyless::LogType type, const uint8_t *data = nullptr, size_t n = 0);
void flushLog(); // to flash; takes up to a tenth of a second when a sector is due

// Calls `line` for the last `most` records, oldest first, until it says false.
void readLog(size_t most, bool (*line)(const Keyless::LogRecord &record, void *arg), void *arg);

// Seconds since 1970, 0 if nobody has set the clock. The phone does, on the page.
uint32_t clockNow();
void setClock(uint32_t epoch);

} // namespace KeylessStore
