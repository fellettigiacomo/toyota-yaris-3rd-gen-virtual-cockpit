#pragma once

#include <cstdint>

// ESP-NOW link to the ambient-LED controller, a stock WLED with ESP-NOW on.
// It speaks WLED's WiZmote remote format: one 13-byte packet per command,
// whose "button" byte WLED looks up in /remote.json (see
// firmware/ambient/README.md). No WLED fork, no pairing beyond adding this
// board's MAC to WLED's "Linked MACs".
//
// Finding WLED: its access point (SSID kept in WLED's WiFi settings, "YARIS"
// unless renamed on the maintenance page) is scanned for; the scan gives both
// the channel and the AP's MAC,
// which is where packets go. That works in the car (WLED alone, AP only) and
// at home (WLED also on the home WiFi, AP on the router's channel) alike.
//
// Sending: unicast, so the radio reports whether WLED acknowledged it. Each
// command is retried with the SAME sequence number until it is (WLED drops a
// repeat of the last sequence it took, so a retry never runs twice). While
// idle a 1-byte probe checks every few seconds that WLED is still there.
// WLED goes deaf for a second or two now and then, so the link is only
// reported lost after several seconds of silence, and its channel is only
// scanned for again after a longer one; until then it keeps trying.
//
// Commands are absolute ("apply scene 4", "night brightness"), never relative,
// and each kind keeps only its latest: scrolling through five scenes quickly
// sends the last one, not five.
//
// All functions are safe to call from any task.
namespace AmbientLink {

enum class Status : uint8_t {
    Searching, // WLED's AP not found yet
    Ok,        // last packet acknowledged
    NoAck,     // found, but silent for several seconds; still trying
};

// Puts WiFi in station mode (never connects), starts ESP-NOW and the link
// task. `wledSsid` is WLED's AP name (copied). `core` pins the task (-1: any
// core, what a single-core chip wants); the cockpit pins it away from LVGL
// and below its CAN task, see its app_config.h.
void begin(const char *wledSsid, int core = -1, unsigned priority = 3);

// A new name for WLED's AP (copied), used from the next scan on. WLED keeps
// its MAC and channel when its AP is renamed, so a link that is up stays up.
void setSsid(const char *wledSsid);

void sendScene(uint8_t code);      // replaces a scene not sent yet
void sendBrightness(uint8_t code); // replaces a brightness not sent yet

Status status();
const char *statusName(Status s);

// Maintenance mode borrows the radio (cockpit/src/maintenance.cpp): joining
// a network moves it to that network's channel, and a scan or a channel
// change from here would get in the way.
//
// pause() waits (up to a few seconds: a scan or a retried send finishing)
// until the link task has let go of the radio; from then on it sends,
// probes and scans nothing, and commands just wait in their slots.
// resume(false) gives the radio back: WLED is searched for again from
// scratch, as at boot, the channel being whatever maintenance left.
// resume(true) is for an access point of the cockpit's own, opened on
// channel(): the link goes on there, but never scans for or moves to
// another channel, which would take the access point with it.
void pause();
void resume(bool keepChannel);
int channel(); // WLED's channel, 0 while it has not been found

} // namespace AmbientLink
