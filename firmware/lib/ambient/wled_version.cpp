#include "wled_version.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>

namespace WledVersion {

namespace {

// The string value of `key` ("\"ver\":", quotes and colon included), which
// WLED writes without spaces. None of the ones read here has escapes in it.
bool field(const char *json, const char *key, char *dst, size_t n) {
    const char *at = strstr(json, key);
    if (!at) return false;
    at += strlen(key);
    if (*at != '"') return false;
    const char *end = strchr(++at, '"');
    if (!end || end == at || static_cast<size_t>(end - at) >= n) return false;
    memcpy(dst, at, end - at);
    dst[end - at] = '\0';
    return true;
}

} // namespace

bool parse(const char *json, Info &info) {
    info = Info{};
    if (!field(json, "\"ver\":", info.version, sizeof(info.version))) return false;
    if (!field(json, "\"release\":", info.release, sizeof(info.release))) return false;
    field(json, "\"repo\":", info.repo, sizeof(info.repo));
    return true;
}

int compare(const char *a, const char *b) {
    for (int i = 0; i < 3; i++) {
        char *endA, *endB;
        long x = strtol(a, &endA, 10), y = strtol(b, &endB, 10);
        if (x != y) return x < y ? -1 : 1;
        a = *endA == '.' ? endA + 1 : endA;
        b = *endB == '.' ? endB + 1 : endB;
    }
    // Same x.y.z: anything left over ("-rc1", "beta1") makes it a test version.
    return (*b != '\0') - (*a != '\0');
}

bool current(const char *version) { return version[0] && compare(version, AmbientWledFirmware::kVersion) >= 0; }

const AmbientWledFirmware::Build *updateFor(const Info &info, char *why, size_t n) {
    namespace Fw = AmbientWledFirmware;
    if (info.repo[0] && strcasecmp(info.repo, Fw::kRepo) != 0) {
        snprintf(why, n, "This WLED is not the original one but %s: it is left alone.", info.repo);
        return nullptr;
    }
    // "ESP32_V4" is what WLED 0.15 called the build that is "ESP32" since 16.
    char release[sizeof(info.release)];
    snprintf(release, sizeof(release), "%s", info.release);
    size_t len = strlen(release);
    if (len > 3 && strcmp(release + len - 3, "_V4") == 0) release[len - 3] = '\0';

    for (const Fw::Build &b : Fw::kBuilds) {
        if (strcmp(b.release, release) != 0) continue;
        if (compare(info.version, b.from) >= 0) return &b;
        snprintf(why, n,
                 "WLED %s has to be brought to %s by cable, once (install.wled.me): its old bootloader may not "
                 "start the new version. After that it is updated from here.",
                 info.version, Fw::kVersion);
        return nullptr;
    }
    snprintf(why, n, "This firmware has no WLED for its board (%s): add it to wled_firmware.json.", info.release);
    return nullptr;
}

} // namespace WledVersion
