#pragma once

#include <lvgl.h>
#include <cstdint>

// "Welcome, <name>": shown when a driver profile comes on (after the boot
// splash, and on each switch with the upper phone button), over a blurred,
// darkened picture of the screen behind it with a blue halo -- the cockpit's
// glow -- behind the words. Under them, the screen and LED scene the profile
// starts with, and with more than one profile, which one this is. It plays
// for about three seconds and fades away onto the live screen, which it
// never stopped covering anything but in looks.
//
// The same overlay says "No profiles yet" when the button is held with none.
//
// The picture is taken (lv_snapshot) at show time, with this overlay and
// everything drawn above it left out, so the screen the profile starts on
// must already be in place, its layout final, when show*() is called.
// All calls from the LVGL task.
namespace WelcomeUi {

struct Content {
    const char *name;     // the profile's name, UTF-8
    const char *screen;   // "Cockpit"; shown in capitals
    const char *scene;    // the scene's name on the LED screen ("RIVIERA")
    uint32_t sceneColor;  // 0xRRGGBB, for the dot before it
    int index;            // which profile, of count
    int count;
};

// Builds the (hidden) overlay on `parent`. Call after the screens and the
// overlays it covers (summary, LED screen), before those it must stay under
// (maintenance, boot splash).
void build(lv_obj_t *parent);

// `waitForPlay`: the boot splash is still up (above this). The overlay is
// laid out over a plain background, the splash's own, and stays still until
// play() -- so when the splash goes, the welcome rises out of it rather than
// over a glimpse of the cockpit. Otherwise it plays at once, from the live
// screen.
void showWelcome(const Content &c, bool waitForPlay);
void showNoProfiles();
void play();

// Any input: fades away quickly from wherever it is.
void skip();

bool shown();    // on screen, including its fade-out
bool covering(); // shown and not yet fading out

} // namespace WelcomeUi
