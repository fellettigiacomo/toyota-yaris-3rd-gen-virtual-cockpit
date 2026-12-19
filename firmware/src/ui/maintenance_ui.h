#pragma once

#include <lvgl.h>

#include "maintenance.h"

// Maintenance screen: an overlay above every other screen while maintenance
// mode is open (see src/maintenance.h). Two layouts:
//
//  - working (connecting, checking, downloading, installing, restarting):
//    full width, what is happening in large type, a bar underneath;
//  - ready (on the network, or on the cockpit's own): a QR code on the left
//    -- the settings page's address, or the code that joins the cockpit's
//    network -- and, right of it, the address or the network and password,
//    and a line on how the update check went.
//
// AppUi owns the input and decides when it is shown; this only draws
// Maintenance::status(). All calls from the LVGL task.
namespace MaintenanceUi {

void build(lv_obj_t *parent);

void show();
void hide();
bool shown();

void update(const Maintenance::Status &status); // every UI sync while shown

} // namespace MaintenanceUi
