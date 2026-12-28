#pragma once

#include <cstdint>

// What the ambient LEDs should be doing, decided here and sent through
// AmbientLink. No UI and no input handling: the cockpit's steering buttons
// and LED screen drive this.
//
// Scenes: the current one starts as AmbientScenes::kDefault, which is where
// WLED's boot playlist ends too, so the two agree without a word sent.
// Selecting a scene previews it on the LEDs after kPreviewDelayMs without
// further changes, so scrolling past three scenes sends only the fourth.
// Nothing is sent during the first kWelcomeMs: a scene selected at boot (the
// active profile's) takes over once WLED's welcome has played out.
//
// Out of parking mode (begin(true)) none of that can be taken for granted: WLED
// may be powering up along with the car, as usual, or have been on all along,
// dark since its farewell. So its welcome is counted from its first answer, and
// the scene is always sent.
//
// Brightness follows the headlights: night once they have been on for
// kHeadlightHoldMs, day again once they have been off as long. WLED boots at
// its own brightness, so the current level is always sent once, as soon as
// the first kWelcomeMs (WLED's welcome animation) are over.
//
// Call tick() regularly (every UI update is fine), from one task, the only one
// to call anything here but wledRestarted().
namespace AmbientControl {

void begin(bool fromParking = false);
void tick();

int scene();               // index into AmbientScenes::kScenes
void select(int index);
void next();               // wraps around
void prev();

void setHeadlights(bool on); // raw signal; debounced here
bool night();                // night brightness requested

void farewell();             // car switched off: WLED's goodbye playlist

// WLED has restarted on its own (updated by maintenance mode): the scene and
// the brightness are sent again once its welcome has played out. From any task.
void wledRestarted();

} // namespace AmbientControl
