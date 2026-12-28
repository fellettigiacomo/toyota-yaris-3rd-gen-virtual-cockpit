#pragma once

#include <cstddef>

#include "ambient_wled_firmware.h"

// What WLED says it is, and whether the release this firmware is made for
// (ambient_wled_firmware.h) may be installed over it. No network here: that is
// maintenance mode's (src/maintenance.cpp).
namespace WledVersion {

struct Info {
    char version[24] = {}; // "16.0.1"
    char release[32] = {}; // the build: "ESP32"
    char repo[40] = {};    // "wled/WLED"; empty before WLED 0.15.2, which does not say
};

// Reads WLED's /json/info. Its beginning will do: all three come first.
bool parse(const char *json, Info &info);

// < 0 if version `a` is older than `b`, 0 if the same, > 0 if newer. A test
// version ("16.1.0-rc1") is older than its release.
int compare(const char *a, const char *b);

// Is `version` the release this firmware is made for, or a newer one? Never
// replaced then.
bool current(const char *version);

// The build to install over an older WLED, or nullptr and why not in `why`,
// for the page.
const AmbientWledFirmware::Build *updateFor(const Info &info, char *why, size_t n);

} // namespace WledVersion
