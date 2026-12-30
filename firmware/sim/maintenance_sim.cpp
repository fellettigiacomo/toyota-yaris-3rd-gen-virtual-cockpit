// Desktop stand-in for src/maintenance.cpp (no WiFi, no OTA): maintenance
// mode plays a scripted update -- joining the hotspot, a check, a download,
// the restart, back online -- so the simulator shows every state of the
// screen. The screenshot renderer sets each state itself with simSet().
#include "keyless_service.h"
#include "maintenance.h"

#include <Arduino.h>
#include <cstdio>
#include <cstring>

namespace Maintenance {

namespace {
bool g_active = false;
bool g_scripted = true;
uint32_t g_startMs = 0;
Status g_fixed;

void copy(char *dst, size_t n, const char *src) { std::snprintf(dst, n, "%s", src); }

Status scripted() {
    Status s;
    uint32_t t = millis() - g_startMs;
    copy(s.network, sizeof(s.network), "iPhone di Giacomo");
    if (t < 2500) {
        s.phase = Phase::Connecting;
    } else if (t < 4000) {
        s.phase = Phase::Checking;
        copy(s.address, sizeof(s.address), "172.20.10.3");
    } else if (t < 10000) {
        s.phase = Phase::Downloading;
        s.progressPct = static_cast<uint8_t>((t - 4000) / 60);
        copy(s.newBuild, sizeof(s.newBuild), "#58 e4f5a6b");
    } else if (t < 11500) {
        s.phase = Phase::Restarting;
    } else {
        s.phase = Phase::Online;
        s.note = Note::UpToDate;
        copy(s.address, sizeof(s.address), "172.20.10.3");
    }
    return s;
}
} // namespace

void simSet(const Status &s) {
    g_scripted = false;
    g_fixed = s;
}

void begin() {}
const char *buildName() { return "#57 a1b2c3d"; }
const char *wledSsid() { return "YARIS"; }
bool reopenAfterBoot() { return false; }

void start() {
    if (g_active) return;
    g_active = true;
    g_startMs = millis();
    std::printf("[maint sim] open\n");
}

void stop() {
    if (!g_active) return;
    g_active = false;
    std::printf("[maint sim] closed\n");
}

bool active() { return g_active; }

Status status() { return g_scripted ? scripted() : g_fixed; }

void uiRunning() {}
bool mayRestart() { return !g_active; }

} // namespace Maintenance

// Keyless entry has no part in the simulator: see sim/keyless for its own.
namespace KeylessService {
bool parkNow() { return false; }
} // namespace KeylessService
