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
void sendScene(uint8_t code) { std::printf("[ambient sim] scene code %u\n", code); }
void sendBrightness(uint8_t code) { std::printf("[ambient sim] brightness code %u\n", code); }
void sendRaw(uint8_t code) { std::printf("[ambient sim] raw code %u\n", code); }

Status status() { return g_status; }
int channel() { return g_status == Status::Searching ? 0 : 6; }

bool peerMac(uint8_t out[6]) {
    if (g_status == Status::Searching) return false;
    for (int i = 0; i < 6; i++) out[i] = 0;
    return true;
}

void rescan() { g_status = Status::Searching; }

const char *statusName(Status s) {
    switch (s) {
    case Status::Searching: return "searching";
    case Status::Ok: return "ok";
    case Status::NoAck: return "no-ack";
    }
    return "?";
}

} // namespace AmbientLink
