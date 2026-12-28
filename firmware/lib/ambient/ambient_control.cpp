#include "ambient_control.h"
#include "ambient_link.h"
#include "ambient_scenes.h"

#include <Arduino.h>
#include <atomic>

namespace AmbientControl {

namespace {

constexpr uint32_t kPreviewDelayMs = 300;
constexpr uint32_t kHeadlightHoldMs = 2500;
constexpr uint32_t kWelcomeMs = 6000; // WLED's boot playlist: welcome, then the default scene

int g_scene = AmbientScenes::kDefault;
bool g_sceneDirty = false;
bool g_sceneSent = false; // a scene (or the farewell) has been sent since boot
uint32_t g_sceneChangedMs = 0;

bool g_lightsRaw = false;
uint32_t g_lightsChangedMs = 0;
bool g_night = false;     // debounced target
bool g_briSent = false;   // a level has been sent since boot (WLED boots at its own, not ours)
bool g_nightSent = false; // the last level sent
uint32_t g_bootMs = 0;    // ours, or WLED's if it has restarted since
bool g_awaitWled = false; // out of parking mode: g_bootMs is when WLED first answers
std::atomic<bool> g_wledRestarted{false};

} // namespace

void begin(bool fromParking) {
    g_bootMs = millis();
    g_scene = AmbientScenes::kDefault;
    if (fromParking) {
        g_awaitWled = true;
        g_sceneSent = true; // the farewell, before parking
        g_sceneDirty = true;
    }
}

void tick() {
    uint32_t now = millis();

    if (g_awaitWled) {
        g_bootMs = now;
        g_awaitWled = AmbientLink::status() != AmbientLink::Status::Ok;
    }

    if (g_wledRestarted.exchange(false)) {
        // As after our own boot: WLED ends its welcome on the default scene.
        g_bootMs = now;
        g_briSent = false;
        g_sceneSent = false;
        g_sceneDirty = g_scene != AmbientScenes::kDefault;
        g_sceneChangedMs = now;
    }

    // Not over WLED's welcome either: a profile's scene picked at boot waits
    // for it to play out.
    if (g_sceneDirty && now - g_sceneChangedMs >= kPreviewDelayMs && now - g_bootMs >= kWelcomeMs) {
        g_sceneDirty = false;
        g_sceneSent = true;
        AmbientLink::sendScene(AmbientScenes::kScenes[g_scene].code);
    }

    if (g_lightsRaw != g_night && now - g_lightsChangedMs >= kHeadlightHoldMs) g_night = g_lightsRaw;

    if ((!g_briSent || g_night != g_nightSent) && now - g_bootMs >= kWelcomeMs) {
        g_briSent = true;
        g_nightSent = g_night;
        AmbientLink::sendBrightness(g_night ? AmbientScenes::kCodeNight : AmbientScenes::kCodeDay);
    }
}

int scene() { return g_scene; }

void select(int index) {
    if (index < 0 || index >= AmbientScenes::kCount) return;
    g_scene = index;
    g_sceneChangedMs = millis();
    // WLED's boot playlist ends on the default scene by itself: nothing to
    // send for it until something else has been.
    g_sceneDirty = g_sceneSent || index != AmbientScenes::kDefault;
}

void next() { select((g_scene + 1) % AmbientScenes::kCount); }
void prev() { select((g_scene + AmbientScenes::kCount - 1) % AmbientScenes::kCount); }

void setHeadlights(bool on) {
    if (on != g_lightsRaw) {
        g_lightsRaw = on;
        g_lightsChangedMs = millis();
    }
}

bool night() { return g_night; }

void wledRestarted() { g_wledRestarted = true; }

void farewell() {
    g_sceneSent = true;
    AmbientLink::sendScene(AmbientScenes::kCodeFarewell);
}

} // namespace AmbientControl
