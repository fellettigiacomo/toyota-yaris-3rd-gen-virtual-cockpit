#include "profiles.h"
#include "ambient_scenes.h"

#include <cstring>
#include <mutex>

#if __has_include(<Preferences.h>)
#include <Preferences.h>
#define PROFILES_NVS 1
#endif

namespace Profiles {

const char *const kScreenNames[kScreenCount] = {"Cockpit", "Energy flow", "Efficiency", "G-meter"};

namespace {

std::mutex g_mutex;
List g_list;

// NVS: namespace "profiles", key "list": this struct as a blob. kVersion
// changes with its layout; a blob of another version is ignored (no
// profiles) rather than misread.
constexpr uint8_t kVersion = 1;
struct Stored {
    uint8_t version;
    uint8_t count;
    int8_t active;
    Profile items[kMax];
};

void persist() {
#ifdef PROFILES_NVS
    Stored s = {};
    s.version = kVersion;
    s.count = static_cast<uint8_t>(g_list.count);
    s.active = static_cast<int8_t>(g_list.active);
    memcpy(s.items, g_list.items, sizeof(s.items));
    Preferences p;
    p.begin("profiles", false);
    p.putBytes("list", &s, sizeof(s));
    p.end();
#endif
}

void copy(char *dst, size_t n, const char *src) {
    strncpy(dst, src, n - 1);
    dst[n - 1] = '\0';
}

// Characters in a UTF-8 name, or -1 if it holds one the welcome screen's
// font does not have (it carries U+0020-007E and U+00A0-00FF) or is not
// UTF-8 at all.
int nameChars(const char *s, size_t len) {
    int chars = 0;
    for (size_t i = 0; i < len; chars++) {
        uint8_t c = static_cast<uint8_t>(s[i]);
        if (c >= 0x20 && c < 0x7f) {
            i++;
        } else if ((c == 0xc2 || c == 0xc3) && i + 1 < len && (static_cast<uint8_t>(s[i + 1]) & 0xc0) == 0x80) {
            uint32_t cp = ((c & 0x1f) << 6) | (static_cast<uint8_t>(s[i + 1]) & 0x3f);
            if (cp < 0xa0) return -1; // C1 controls
            i += 2;
        } else {
            return -1;
        }
    }
    return chars;
}

} // namespace

void begin() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_list = List{};
#ifdef PROFILES_NVS
    Stored s = {};
    Preferences p;
    p.begin("profiles", true);
    size_t n = p.getBytesLength("list") == sizeof(s) ? p.getBytes("list", &s, sizeof(s)) : 0;
    p.end();
    if (n == sizeof(s) && s.version == kVersion && s.count <= kMax) {
        g_list.count = s.count;
        memcpy(g_list.items, s.items, sizeof(s.items));
        for (Profile &pr : g_list.items) {
            pr.name[sizeof(pr.name) - 1] = '\0';
            pr.scene[sizeof(pr.scene) - 1] = '\0';
            if (pr.screen >= kScreenCount) pr.screen = 0;
        }
        g_list.active = g_list.count == 0 ? -1 : (s.active >= 0 && s.active < s.count ? s.active : 0);
    }
#endif
}

List list() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_list;
}

int next() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_list.count == 0) return -1;
    int was = g_list.active;
    g_list.active = (g_list.active + 1) % g_list.count;
    if (g_list.active != was) persist();
    return g_list.active;
}

const char *save(int index, const char *name, int screen, const char *scene) {
    // Trimmed, as typed: a phone keyboard likes to leave a space at the end.
    while (*name == ' ') name++;
    size_t len = strlen(name);
    while (len > 0 && name[len - 1] == ' ') len--;
    if (len == 0) return "Give the profile a name.";
    int chars = nameChars(name, len);
    if (chars < 0) return "The name can hold letters (accented ones too), digits and punctuation, but no emoji.";
    if (chars > kNameChars) return "The name is too long: 16 characters at most.";
    if (screen < 0 || screen >= kScreenCount) return "Pick the screen to start on.";
    if (sceneIndex(scene) < 0) return "Pick the LED effect to start with.";

    std::lock_guard<std::mutex> lock(g_mutex);
    if (index == -1) {
        if (g_list.count >= kMax) return "There are already 3 profiles: delete one first.";
        index = g_list.count++;
        if (g_list.active < 0) g_list.active = index;
    } else if (index < 0 || index >= g_list.count) {
        return "That profile is gone: reload the page.";
    }
    Profile &p = g_list.items[index];
    p = Profile{};
    memcpy(p.name, name, len);
    p.screen = static_cast<uint8_t>(screen);
    copy(p.scene, sizeof(p.scene), scene);
    persist();
    return nullptr;
}

const char *remove(int index) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (index < 0 || index >= g_list.count) return "That profile is gone: reload the page.";
    for (int i = index; i + 1 < g_list.count; i++) g_list.items[i] = g_list.items[i + 1];
    g_list.count--;
    g_list.items[g_list.count] = Profile{};
    // The active one stays the active one; if it is the one deleted, the
    // next in line takes over.
    if (g_list.count == 0) {
        g_list.active = -1;
    } else if (g_list.active > index || g_list.active >= g_list.count) {
        g_list.active--;
        if (g_list.active < 0) g_list.active = 0;
    }
    persist();
    return nullptr;
}

int sceneIndex(const char *id) {
    for (int i = 0; i < AmbientScenes::kCount; i++) {
        if (strcmp(AmbientScenes::kScenes[i].id, id) == 0) return i;
    }
    return -1;
}

bool equal(const Profile &a, const Profile &b) {
    return strcmp(a.name, b.name) == 0 && a.screen == b.screen && strcmp(a.scene, b.scene) == 0;
}

} // namespace Profiles
