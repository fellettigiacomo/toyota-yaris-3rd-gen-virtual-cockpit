#include "restart.h"

#include "esp_attr.h"
#include "esp_system.h"

namespace Restart {

namespace {
// A power-up fills it with whatever, hence numbers rather than flags.
RTC_NOINIT_ATTR uint32_t g_request;
} // namespace

For reason() {
    // Good for one start only: read once, and gone.
    static const For what = [] {
        const uint32_t request = g_request;
        g_request = 0;
        if (esp_reset_reason() != ESP_RST_SW) return For::Nothing;
        switch (static_cast<For>(request)) {
        case For::Parking:
        case For::Cockpit:
        case For::Maintenance:
        case For::KeySetup: return static_cast<For>(request);
        case For::Nothing: break;
        }
        return For::Nothing;
    }();
    return what;
}

void into(For what) {
    reason(); // or a later call would take the new one for this start's
    g_request = static_cast<uint32_t>(what);
    esp_restart();
}

} // namespace Restart
