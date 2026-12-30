#pragma once

#include <cstdint>

// Everything about keyless entry that can be changed from the maintenance page,
// so that tuning it never takes a new build. All of one type, for the table
// below: the page, the storage and the diagnostics go through it.
namespace Keyless {

struct Settings {
    int16_t autoUnlock = 0; // the two switches of the page's last step
    int16_t autoLock = 0;

    int16_t nearDbm = -65; // at least this: the key is at the car
    int16_t farDbm = -85;  // less than this: it has gone away
    int16_t nearMs = 500;  // ... for this long, before unlocking
    int16_t farMs = 3000;  // ... before locking
    int16_t lostS = 30;    // not heard for this long, without having said it lies still: away
    int16_t closedS = 2;   // the doors have been closed for this long, before locking

    int16_t scanOnMs = 270; // listen for this long...
    int16_t scanEveryMs = 1300; // ... out of this
    int16_t eagerS = 180;   // all the time, for this long after parking
    int16_t pollMs = 300;   // connected: how often the key is asked
    int16_t parkHours = 48; // then no more searching, and deep sleep
    int16_t maxCommands = 6; // by itself, in ten minutes
};

struct SettingInfo {
    const char *key; // in the page's requests and in NVS (15 characters at most)
    int16_t Settings::*field;
    int16_t min, max;
};

inline constexpr SettingInfo kSettings[] = {
    {"near", &Settings::nearDbm, -95, -30},
    {"far", &Settings::farDbm, -100, -36},
    {"nearMs", &Settings::nearMs, 0, 5000},
    {"farMs", &Settings::farMs, 2000, 15000},
    {"lostS", &Settings::lostS, 15, 600},
    {"closedS", &Settings::closedS, 1, 60},
    {"scanOnMs", &Settings::scanOnMs, 60, 2000},
    {"scanEveryMs", &Settings::scanEveryMs, 300, 10000},
    {"eagerS", &Settings::eagerS, 10, 1800},
    {"pollMs", &Settings::pollMs, 150, 1000},
    {"parkHours", &Settings::parkHours, 1, 168},
    {"maxCommands", &Settings::maxCommands, 1, 20},
};

constexpr int kNearFarMinGap = 6; // dB

// Every field within its limits, and near above far.
void clampSettings(Settings &settings);
// nullptr: no such setting.
const SettingInfo *findSetting(const char *key);

} // namespace Keyless
