#pragma once

#include <cstdint>

// Driver profiles: a name, the screen the cockpit starts on and the scene the
// ambient LEDs start with. At most kMax, made and edited on the maintenance
// page only (src/maintenance.cpp); there are none until the first is made,
// and with none the cockpit starts as it always did, and says no welcome.
//
// One profile is the active one: the first one made, then whichever holding
// the upper phone button (Off Hook) last switched to (see ui/app_ui.cpp). It
// is kept across power cycles, with the list, in NVS (namespace "profiles");
// the desktop simulator keeps them in memory.
//
// All calls are safe from any task: the page edits from the maintenance task
// while the UI reads from the LVGL task.
namespace Profiles {

constexpr int kMax = 3;
constexpr int kNameChars = 16; // as shown: a letter with an accent is one

// The screens a profile can start on, in AppUi's order.
constexpr int kScreenCount = 4;
extern const char *const kScreenNames[kScreenCount];

struct Profile {
    char name[2 * kNameChars + 1] = {}; // UTF-8; Latin-1 letters take two bytes
    uint8_t screen = 0;                 // index into kScreenNames
    char scene[16] = {};                // an AmbientScenes id: survives reordering the scenes
};

struct List {
    int count = 0;
    int active = -1; // -1 only while there are none
    Profile items[kMax];
    const Profile *current() const { return active >= 0 && active < count ? &items[active] : nullptr; }
};

// Loads the saved profiles. Call once at boot, before the UI asks.
void begin();

List list();

// Makes the next profile the active one (wrapping) and returns its index;
// -1 if there are none.
int next();

// From the page. `index` -1 adds a profile (the first one made becomes the
// active one). Returns nullptr when saved, else what was wrong, in words for
// the page. The name is trimmed; it may hold letters, digits, punctuation
// and Latin-1 accented letters, which is what the welcome screen's font has.
const char *save(int index, const char *name, int screen, const char *scene);
const char *remove(int index);

// AmbientScenes index of a scene id, -1 if no scene has it (anymore).
int sceneIndex(const char *id);

bool equal(const Profile &a, const Profile &b);

} // namespace Profiles
