#pragma once

#include <cstdint>

// What the ambient LEDs should be doing, decided here and sent through
// AmbientLink. No UI and no input handling: the cockpit (steering buttons,
// LED screen) and the bench board (BOOT button) both drive this.
//
// Scenes: the current one starts as AmbientScenes::kDefault, which is where
// WLED's boot playlist ends too, so the two agree without a word sent.
// Selecting a scene previews it on the LEDs after kPreviewDelayMs without
// further changes, so scrolling past three scenes sends only the fourth.
//
// Brightness follows the headlights: WLED boots at its own default (day);
// night is sent once the lights have been on for kHeadlightHoldMs, day again
// once they have been off as long. Nothing is sent during the first
// kWelcomeMs, to let WLED's welcome animation play out.
//
// Call tick() regularly (every UI update is fine), from one task.
namespace AmbientControl {

void begin();
void tick();

int scene();               // index into AmbientScenes::kScenes
void select(int index);
void next();               // wraps around
void prev();

void setHeadlights(bool on); // raw signal; debounced here
bool night();                // night brightness requested

} // namespace AmbientControl
