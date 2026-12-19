#include "app_ui.h"
#include "cockpit_ui.h"
#include "energy_flow_ui.h"
#include "efficiency_ui.h"
#include "gmeter_ui.h"
#include "boot_ui.h"
#include "summary_ui.h"
#include "ambient_ui.h"
#include "maintenance_ui.h"
#include "maintenance.h"
#include "glow.h"
#include "colors.h"
#include "screen_nav.h"
#include "steering_buttons.h"
#include "touch_nav.h"
#include "hybrid_stats.h"
#include "pwr_history.h"
#include "accel_timer.h"
#include "g_meter.h"
#include "ambient_control.h"

#include <Arduino.h>
#include <lvgl.h>

// The BOOT button, a short press of the steering-wheel MODE button and a tap
// anywhere on the panel (TouchNav -- presence-only, no coordinates/gestures)
// all cycle the screens: cockpit -> energy flow -> efficiency (PWR graph) ->
// G-meter -> cockpit.
//
// A long MODE opens the ambient-LED screen over whichever screen is up (see
// ambient_ui.h). While it is open no input changes screen: the phone buttons
// scroll the scenes (up = previous, down = next), and so do a tap and the
// BOOT button (next); MODE closes it, and so do 5 s without a press. Closing
// it shows the screen that was there before, which never went away.
//
// Holding the lower phone button (On Hook) with the car standing still opens
// maintenance mode (OTA updates, the settings page; see maintenance.h), over
// everything; holding it again closes it, and so does driving off. While it
// is open no other input does anything.
//
// Overlays rank: the boot splash first (any input skips it), then the
// maintenance screen, then the trip summary (any input puts it away; it also
// closes the LED screen when it comes up), then the LED screen.
//
// The cockpit cluster is never hidden: it sits above the other screens'
// content and CockpitUi::setCompact() animates it between its full layout and
// the narrow centre column the other screens are built around. Their content
// lives in plain always-built containers that are shown or hidden, the newly
// shown one fading in once the cluster has made room for it.
namespace AppUi {

namespace {
constexpr int16_t kScreenW = 640;
constexpr int16_t kScreenH = 172;

constexpr uint32_t kFadeMs = 280;
constexpr uint32_t kFadeDelayFromCockpitMs = 250; // let the full-size cluster clear the content first
constexpr uint32_t kFadeDelayMs = 60;
constexpr lv_coord_t kFadeRisePx = 6;

enum Screen { ScreenCockpit = 0, ScreenEnergy, ScreenEfficiency, ScreenGMeter, ScreenCount };
lv_obj_t *g_content[ScreenCount] = {}; // ScreenCockpit has none: it is the cluster alone
int g_active = ScreenCockpit;
bool g_bootShown = true; // the splash was still up at the previous update()

// Trip summary. The board stays powered for some seconds after the car is
// switched off; the powertrain messages stop at once, which is the cue.
// kCarOffMs is long enough to ride out a dropped frame or two (0x0B4 comes
// every 24 ms) and short enough to leave the summary most of that window.
// A trip shorter than kSummaryMinKm is not worth a screen.
constexpr uint32_t kCarOffMs = 1500;
constexpr float kSummaryMinKm = 0.1f;
bool g_summaryShown = false;
bool g_summaryDismissed = false; // tapped away; stays away until the car is back on
bool g_farewellSent = false;     // WLED's goodbye, once per switch-off

// Maintenance opens only at a standstill, and closes once the car is clearly
// moving (CAN speed noise at rest stays well below this).
constexpr float kMaintStillKph = 1.0f;
constexpr float kMaintMovingKph = 5.0f;

void openMaintenance() {
    AmbientUi::hide();
    Maintenance::start();
    MaintenanceUi::show();
}

void closeMaintenance() {
    Maintenance::stop();
    MaintenanceUi::hide();
}

lv_obj_t *createContentContainer(lv_obj_t *parent) {
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, kScreenW, kScreenH);
    lv_obj_set_pos(c, 0, 0);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);
    return c;
}

void fadeExec(void *obj, int32_t v) {
    lv_obj_t *c = static_cast<lv_obj_t *>(obj);
    lv_obj_set_style_opa(c, static_cast<lv_opa_t>(v), 0);
    lv_obj_set_style_translate_y(c, static_cast<lv_coord_t>(kFadeRisePx - kFadeRisePx * v / 255), 0);
}

void fadeIn(lv_obj_t *c, uint32_t delayMs) {
    fadeExec(c, LV_OPA_TRANSP);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_HIDDEN);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, c);
    lv_anim_set_exec_cb(&a, fadeExec);
    lv_anim_set_values(&a, LV_OPA_TRANSP, LV_OPA_COVER);
    lv_anim_set_time(&a, kFadeMs);
    lv_anim_set_delay(&a, delayMs);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

void showScreen(int active, int previous) {
    for (int i = 0; i < ScreenCount; i++) {
        if (!g_content[i] || i == active) continue;
        lv_anim_del(g_content[i], nullptr);
        lv_obj_add_flag(g_content[i], LV_OBJ_FLAG_HIDDEN);
    }
    if (g_content[active]) {
        fadeIn(g_content[active], previous == ScreenCockpit ? kFadeDelayFromCockpitMs : kFadeDelayMs);
    }
    CockpitUi::setCompact(active != ScreenCockpit);
}
} // namespace

void build() {
    lv_obj_t *scr = lv_scr_act();
    lv_obj_remove_style_all(scr);
    lv_obj_set_style_bg_color(scr, Colors::kBg, 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    Glow::create(scr);

    for (int i = 0; i < ScreenCount; i++) {
        if (i != ScreenCockpit) g_content[i] = createContentContainer(scr);
    }
    EfficiencyUi::build(g_content[ScreenEfficiency]);
    EnergyFlowUi::build(g_content[ScreenEnergy]);
    GMeterUi::build(g_content[ScreenGMeter]);

    // Above the content, so the shrinking speed passes over it, never under.
    CockpitUi::build(scr);
    g_active = ScreenCockpit;

    // Above the screens, below the splash.
    SummaryUi::build(scr);
    AmbientUi::build(scr);
    MaintenanceUi::build(scr);

    // Last, so it is drawn above every screen; it removes itself when done.
    BootUi::build(scr);
}

void update(const VehicleState &state) {
    // Both pollers must run unconditionally (not short-circuited) -- each is
    // its own debouncer sampling live hardware state, and skipping a poll on
    // one input just because the other already fired would let its raw-state
    // timing drift. Steering presses are debounced in their own task and only
    // collected here.
    using SteeringButtons::Event;
    bool bootPressed = ScreenNav::pressed();
    bool tapped = TouchNav::pressed();
    Event steering = SteeringButtons::poll();
    bool anyInput = bootPressed || tapped || steering != Event::None;
    // The splash just went (played out or skipped): run the gauge sweep now,
    // so it is seen rather than played behind the logos.
    if (g_bootShown && !BootUi::active()) {
        g_bootShown = false;
        CockpitUi::startSweep();
        // An update just restarted the board: maintenance picks up where it
        // was, to show how it went (and to confirm the new build).
        if (Maintenance::reopenAfterBoot() && state.speed_kph < kMaintStillKph) openMaintenance();
    }
    Maintenance::uiRunning();

    bool standing = state.speed_kph < kMaintStillKph;
    if (anyInput && BootUi::active()) {
        // A press during the splash just skips it -- it shouldn't also
        // land the driver one screen past the cockpit.
        BootUi::skip();
    } else if (MaintenanceUi::shown()) {
        if (steering == Event::HookDownLong) closeMaintenance();
    } else if (steering == Event::HookDownLong) {
        if (standing) openMaintenance();
    } else if (anyInput && g_summaryShown) {
        // A press on the summary puts it away instead of changing screen.
        g_summaryDismissed = true;
    } else if (AmbientUi::shown()) {
        if (steering == Event::ModeShort || steering == Event::ModeLong) {
            AmbientUi::hide();
        } else if (steering == Event::HookUpShort) {
            AmbientControl::prev();
            AmbientUi::step(-1);
        } else if (steering == Event::HookDownShort || bootPressed || tapped) {
            AmbientControl::next();
            AmbientUi::step(+1);
        }
    } else if (steering == Event::ModeLong) {
        AmbientUi::show();
    } else if (bootPressed || tapped || steering == Event::ModeShort) {
        int previous = g_active;
        g_active = (g_active + 1) % ScreenCount;
        showScreen(g_active, previous);
    }
    // The phone buttons do nothing outside the LED screen.

    if (MaintenanceUi::shown()) {
        // Closed from the page, by itself after a long idle, or by driving off.
        if (!Maintenance::active() || state.speed_kph > kMaintMovingKph) {
            closeMaintenance();
        } else {
            MaintenanceUi::update(Maintenance::status());
        }
    }

    if (AmbientUi::shown()) {
        if (AmbientUi::expired()) {
            AmbientUi::hide();
        } else {
            AmbientUi::update();
        }
    }

    // Session stats, the PWR history and the 0-50/0-100 timer integrate
    // continuously, regardless of the visible screen -- a run started while
    // the energy or efficiency screen is shown must still be caught, and the
    // efficiency graph has to cover the whole drive, not just the parts it
    // was looked at.
    HybridStats::update(state);
    PwrHistory::update(state);
    AccelTimer::update(state);
    // Same rule, and for this one it is load-bearing twice over: the G-meter
    // only learns the board's mounting from stationary and straight-line
    // driving (see g_meter.cpp), which mostly happens while the driver is
    // looking at some other screen.
    GMeter::update(state);

    bool carOff = state.powertrain_seen && millis() - state.powertrain_ms > kCarOffMs;
    if (!carOff) g_summaryDismissed = false;

    // The LEDs say goodbye once per switch-off, trip or no trip. They run off
    // the radio's USB, which may lose power at once: then it is never seen,
    // and that is fine. Back on before the board goes down, they return to
    // the scene.
    if (carOff && !g_farewellSent) {
        g_farewellSent = true;
        AmbientControl::farewell();
    } else if (!carOff && g_farewellSent) {
        g_farewellSent = false;
        AmbientControl::select(AmbientControl::scene());
    }

    // Low beam on = dark, for this car (no AUTO position, never driven with
    // the lights on by day); AmbientControl holds it 2.5 s before believing it.
    AmbientControl::setHeadlights(state.low_beam);
    AmbientControl::tick();

    bool wantSummary = carOff && !g_summaryDismissed && !MaintenanceUi::shown() &&
                       HybridStats::getSnapshot().distanceKm >= kSummaryMinKm;
    if (wantSummary && !g_summaryShown) {
        AmbientUi::hide(); // the summary outranks the LED screen
        SummaryUi::show();
    } else if (!wantSummary && g_summaryShown) {
        SummaryUi::hide(); // dismissed, or the car came back on: the trip goes on
    }
    g_summaryShown = wantSummary;

    CockpitUi::update(state);

    // The other screens are only updated while shown -- the energy particles
    // and the graph cost a redraw, and there's no reason to format labels for
    // a hidden screen.
    if (g_active == ScreenEnergy) {
        EnergyFlowUi::update(state);
    } else if (g_active == ScreenEfficiency) {
        EfficiencyUi::update(state);
    } else if (g_active == ScreenGMeter) {
        GMeterUi::update(state);
    }
}

} // namespace AppUi
