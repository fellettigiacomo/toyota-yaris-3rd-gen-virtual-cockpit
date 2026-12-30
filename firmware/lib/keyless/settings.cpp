#include "settings.h"

#include <cstring>

namespace Keyless {

void clampSettings(Settings &s) {
    s.autoUnlock = s.autoUnlock != 0;
    s.autoLock = s.autoLock != 0;
    for (const SettingInfo &info : kSettings) {
        int16_t &value = s.*info.field;
        if (value < info.min) value = info.min;
        if (value > info.max) value = info.max;
    }
    if (s.scanOnMs > s.scanEveryMs) s.scanOnMs = s.scanEveryMs;
    if (s.farDbm > s.nearDbm - kNearFarMinGap) s.farDbm = static_cast<int16_t>(s.nearDbm - kNearFarMinGap);
}

const SettingInfo *findSetting(const char *key) {
    for (const SettingInfo &info : kSettings) {
        if (strcmp(info.key, key) == 0) return &info;
    }
    return nullptr;
}

} // namespace Keyless
