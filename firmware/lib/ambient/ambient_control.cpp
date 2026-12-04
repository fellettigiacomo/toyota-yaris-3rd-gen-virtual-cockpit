#include "ambient_control.h"
#include "ambient_link.h"
#include "ambient_scenes.h"

#include <Arduino.h>

namespace AmbientControl {

namespace {

constexpr uint32_t kPreviewDelayMs = 300;
constexpr uint32_t kHeadlightHoldMs = 2500;
constexpr uint32_t kWelcomeMs = 6000; // WLED's boot playlist: welcome, then the default scene

int g_scene = AmbientScenes::kDefault;
bool g_sceneDirty = false;
uint32_t g_sceneChangedMs = 0;

bool g_lightsRaw = false;
uint32_t g_lightsChangedMs = 0;
bool g_night = false;     // debounced target
bool g_briSent = false;   // a level has been sent since boot (WLED boots at its own, not ours)
bool g_nightSent = false; // the last level sent
uint32_t g_bootMs = 0;

} // namespace

void begin() {
    g_bootMs = millis();
    g_scene = AmbientScenes::kDefault;
}

void tick() {
    uint32_t now = millis();

    if (g_sceneDirty && now - g_sceneChangedMs >= kPreviewDelayMs) {
        g_sceneDirty = false;
        AmbientLink::sendScene(AmbientScenes::kScenes[g_scene].code);
        Serial.printf("[ambient] scene -> %s\n", AmbientScenes::kScenes[g_scene].name);
    }

    if (g_lightsRaw != g_night && now - g_lightsChangedMs >= kHeadlightHoldMs) g_night = g_lightsRaw;

    if ((!g_briSent || g_night != g_nightSent) && now - g_bootMs >= kWelcomeMs) {
        g_briSent = true;
        g_nightSent = g_night;
        AmbientLink::sendBrightness(g_night ? AmbientScenes::kCodeNight : AmbientScenes::kCodeDay);
        Serial.printf("[ambient] brightness -> %s\n", g_night ? "night" : "day");
    }
}

int scene() { return g_scene; }

void select(int index) {
    if (index < 0 || index >= AmbientScenes::kCount) return;
    g_scene = index;
    g_sceneDirty = true;
    g_sceneChangedMs = millis();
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

void farewell() {
    AmbientLink::sendScene(AmbientScenes::kCodeFarewell);
    Serial.println("[ambient] farewell");
}

void welcome() {
    // The welcome playlist ends on the default scene: follow it, and send the
    // brightness again once it has played out.
    g_scene = AmbientScenes::kDefault;
    g_sceneDirty = false;
    g_bootMs = millis();
    g_briSent = false;
    AmbientLink::sendScene(AmbientScenes::kCodeWelcome);
    Serial.println("[ambient] welcome");
}

} // namespace AmbientControl
