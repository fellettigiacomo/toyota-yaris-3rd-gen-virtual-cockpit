// Desktop stand-in for lib/ambient/ambient_link.cpp (no WiFi, no ESP-NOW):
// every command is printed instead of sent, and the link state is whatever
// the simulator or the screenshot renderer sets with simSetLinkStatus().
// lib/ambient/ambient_control.cpp itself is the real one.
#include "ambient_link.h"

#include <cstdio>

namespace AmbientLink {

namespace {
Status g_status = Status::Ok;
} // namespace

void simSetLinkStatus(Status s) { g_status = s; }

void begin(const char *wledSsid, int, unsigned) { std::printf("[ambient sim] link to \"%s\" (stub)\n", wledSsid); }
void setSsid(const char *wledSsid) { std::printf("[ambient sim] WLED is now \"%s\"\n", wledSsid); }
void sendScene(uint8_t code) { std::printf("[ambient sim] scene code %u\n", code); }
void sendBrightness(uint8_t code) { std::printf("[ambient sim] brightness code %u\n", code); }

void pause() {}
void resume(bool) {}
int channel() { return 6; }

Status status() { return g_status; }

const char *statusName(Status s) {
    switch (s) {
    case Status::Searching: return "searching";
    case Status::Ok: return "ok";
    case Status::NoAck: return "no-ack";
    }
    return "?";
}

} // namespace AmbientLink
