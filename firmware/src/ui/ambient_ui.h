#pragma once

#include <lvgl.h>

// Ambient-LED screen: an overlay, like the trip summary, outside the screen
// cycle. Opened with a long MODE, it shows the scene AmbientControl has
// selected as a vertical list (previous above, current in the middle, next
// below) over a gradient of the scene's own colours, plus the WLED link
// state, the night moon, the position in the list and a bar that runs down
// the seconds until it closes by itself.
//
// Design: firmware/ambient/design/ (Screen.dc.html, Spec.dc.html).
//
// AppUi owns the input: it calls AmbientControl::next()/prev() and then
// step() here, and hides the screen on MODE or once expired(). All calls
// from the LVGL task, like every screen.
namespace AmbientUi {

void build(lv_obj_t *parent);

void show();          // current scene, timer restarted, name slides in
void hide();
bool shown();

// AmbientControl has moved one scene on (+1) or back (-1): animate to it and
// restart the close timer.
void step(int direction);

void update();        // link, night, timer bar; every UI sync while shown
bool expired();       // no press for the close timeout

} // namespace AmbientUi
