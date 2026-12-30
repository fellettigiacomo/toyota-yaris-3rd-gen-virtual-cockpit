#include "app_ui.h"
#include "cockpit_ui.h"
#include "energy_flow_ui.h"
#include "efficiency_ui.h"
#include "gmeter_ui.h"
#include "boot_ui.h"
#include "summary_ui.h"
#include "ambient_ui.h"
#include "maintenance_ui.h"
#include "keyless_service.h"
#include "maintenance.h"
#include "welcome_ui.h"
#include "profiles.h"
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
#include "parking_timer.h"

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
// Profiles (profiles.h): the active one is put in place at boot, behind the
// splash -- its screen, its LED scene -- and greeted ("Welcome, <name>",
// welcome_ui.h) as the splash goes. Holding the upper phone button (Off
// Hook) with the car standing still switches to the next one, the same way;
// with none made yet, it says so. A profile made or changed on the
// maintenance page comes on when maintenance closes. The LED screen and the
// screen button change what is shown, never a profile.
//
// Overlays rank: the boot splash first (any input skips it), then the
// maintenance screen, then the welcome (any input but another switch puts it
// away), then the trip summary (any input puts it away, and the board into
// parking mode; it also closes the LED screen when it comes up), then the LED
// screen.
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

// The car switched off: the powertrain messages stop at once, which is the
// cue. The trip summary comes up, then parking mode takes over -- unless the
// board has lost power with the car by then. A trip shorter than kSummaryMinKm
// is not worth a screen.
constexpr float kSummaryMinKm = 0.1f;
ParkingTimer g_parkingTimer;
bool g_parkingDue = false;
bool g_summaryShown = false;
bool g_farewellSent = false; // WLED's goodbye, once per switch-off

// Profiles: what was last put in place, to tell whether the page changed it.
bool g_firstUpdate = true;
bool g_sweepPending = false; // the gauge sweep waits for the welcome to go
bool g_applied = false;
int g_appliedIndex = -1;
Profiles::Profile g_appliedProfile;
enum class Greeting : uint8_t { None, Welcome, NoProfiles };

// Maintenance opens only at a standstill, and closes once the car is clearly
// moving (CAN speed noise at rest stays well below this).
constexpr float kMaintStillKph = 1.0f;
constexpr float kMaintMovingKph = 5.0f;

void openMaintenance() {
    AmbientUi::hide();
    WelcomeUi::skip();
    Maintenance::start();
    MaintenanceUi::show();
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

// No animation: the screen a profile starts on, put in place behind the
// welcome, which takes a picture of it at once.
void showScreenNow(int active) {
    for (int i = 0; i < ScreenCount; i++) {
        if (!g_content[i]) continue;
        lv_anim_del(g_content[i], nullptr);
        if (i == active) {
            fadeExec(g_content[i], LV_OPA_COVER);
            lv_obj_clear_flag(g_content[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(g_content[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
    CockpitUi::setCompact(active != ScreenCockpit, false);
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

// The active profile's screen and LED scene. The scene goes out after WLED's
// welcome if this is the boot (AmbientControl holds it).
void applyProfile(const Profiles::List &list) {
    const Profiles::Profile *p = list.current();
    if (!p) return;
    int screen = p->screen < ScreenCount ? p->screen : ScreenCockpit;
    if (screen != g_active) {
        g_active = screen;
        showScreenNow(screen);
    }
    int scene = Profiles::sceneIndex(p->scene);
    if (scene >= 0 && scene != AmbientControl::scene()) AmbientControl::select(scene);
    g_applied = true;
    g_appliedIndex = list.active;
    g_appliedProfile = *p;
}

// Holding Off Hook: the next profile, put in place and greeted.
Greeting switchProfile() {
    AmbientUi::hide();
    if (Profiles::next() < 0) return Greeting::NoProfiles;
    applyProfile(Profiles::list());
    return Greeting::Welcome;
}

// Closing maintenance: the page may have made the first profile, or changed
// or deleted the active one. Whatever is active now comes on, greeted, if it
// is not what was in place (only at a standstill: driving off closes
// maintenance too, and then it waits for the next start or switch).
Greeting closeMaintenance(bool standing) {
    Maintenance::stop();
    MaintenanceUi::hide();
    Profiles::List list = Profiles::list();
    const Profiles::Profile *p = list.current();
    if (!standing || !p) return Greeting::None;
    if (g_applied && g_appliedIndex == list.active && Profiles::equal(*p, g_appliedProfile)) return Greeting::None;
    applyProfile(list);
    return Greeting::Welcome;
}

void greet(Greeting g) {
    if (g == Greeting::NoProfiles) {
        WelcomeUi::showNoProfiles();
        return;
    }
    if (g != Greeting::Welcome) return;
    Profiles::List list = Profiles::list();
    const Profiles::Profile *p = list.current();
    if (!p) return;
    // During the splash it waits, laid out, for the splash to go.
    WelcomeUi::showWelcome(p->name, BootUi::active());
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
    WelcomeUi::build(scr);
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
    const bool maintenanceWasShown = MaintenanceUi::shown();
    // The splash just went (played out or skipped): run the gauge sweep now,
    // so it is seen rather than played behind the logos -- or behind the
    // welcome, which rises out of the splash and has it wait.
    if (g_bootShown && !BootUi::active()) {
        g_bootShown = false;
        if (WelcomeUi::shown()) {
            WelcomeUi::play();
            g_sweepPending = true;
        } else {
            CockpitUi::startSweep();
        }
        // An update just restarted the board: maintenance picks up where it
        // was, to show how it went (and to confirm the new build).
        if (Maintenance::reopenAfterBoot() && state.speed_kph < kMaintStillKph) openMaintenance();
    }
    if (g_sweepPending && !WelcomeUi::covering()) {
        g_sweepPending = false;
        CockpitUi::startSweep();
    }
    Maintenance::uiRunning();

    bool standing = state.speed_kph < kMaintStillKph;
    Greeting greeting = Greeting::None; // shown once the screens below are updated
    if (anyInput && BootUi::active()) {
        // A press during the splash just skips it -- it shouldn't also
        // land the driver one screen past the cockpit.
        BootUi::skip();
    } else if (MaintenanceUi::shown()) {
        if (steering == Event::HookDownLong) greeting = closeMaintenance(standing);
    } else if (steering == Event::HookDownLong) {
        if (standing) openMaintenance();
    } else if (anyInput && g_summaryShown) {
        // A press on the summary puts it away instead of changing screen: the
        // parking timer, below, sees it too.
    } else if (steering == Event::HookUpLong) {
        // Also over the welcome: holding again goes on to the next profile.
        if (standing) greeting = switchProfile();
    } else if (anyInput && WelcomeUi::covering()) {
        WelcomeUi::skip();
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
    // Outside the LED screen the phone buttons only do their long presses.

    if (MaintenanceUi::shown()) {
        // Closed from the page, by itself after a long idle, or by driving off.
        if (!Maintenance::active() || state.speed_kph > kMaintMovingKph) {
            greeting = closeMaintenance(standing);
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

    ParkingTimer::Input parking;
    parking.nowMs = millis();
    parking.carHeard = state.powertrain_seen;
    parking.carHeardMs = state.powertrain_ms;
    parking.trip = HybridStats::getSnapshot().distanceKm >= kSummaryMinKm;
    parking.press = anyInput;
    // Still open when this update began: the press that closed it is its own.
    parking.hold = maintenanceWasShown || MaintenanceUi::shown();
    parking.mayPark = !state.usb_dump && Maintenance::mayRestart();
    parking.parkNow = KeylessService::parkNow();
    const ParkingTimer::State parkingState = g_parkingTimer.update(parking);
    const bool carOff = g_parkingTimer.carOff();
    g_parkingDue = parkingState == ParkingTimer::State::Park;

    // The LEDs say goodbye once per switch-off, trip or no trip. They run off
    // the radio's USB, which may lose power at once: then it is never seen,
    // and that is fine. Back on before the board goes down, they return to
    // the scene. Parking without the car ever on (woken up with BOOT) is a
    // goodbye too: they came on with the cockpit.
    const bool goodbye = carOff || g_parkingDue;
    if (goodbye && !g_farewellSent) {
        g_farewellSent = true;
        AmbientControl::farewell();
    } else if (!goodbye && g_farewellSent) {
        g_farewellSent = false;
        AmbientControl::select(AmbientControl::scene());
    }

    // Low beam on = dark, for this car (no AUTO position, never driven with
    // the lights on by day); AmbientControl holds it 2.5 s before believing it.
    // With the car off the bus says off whatever the stalk's position: night
    // stays night, or the LEDs would go back to day brightness for the farewell.
    AmbientControl::setHeadlights(carOff ? AmbientControl::night() : state.low_beam);
    AmbientControl::tick();

    const bool wantSummary = parkingState == ParkingTimer::State::Recap;
    if (wantSummary && !g_summaryShown) {
        AmbientUi::hide(); // the summary outranks the LED screen
        SummaryUi::show();
    } else if (!wantSummary && g_summaryShown) {
        SummaryUi::hide(); // over, or the car came back on: the trip goes on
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

    // First update: the active profile goes in place behind the splash, and
    // its welcome is laid out (on the cluster as just updated) to follow the
    // splash. Not when maintenance reopens to finish an update.
    if (g_firstUpdate) {
        g_firstUpdate = false;
        Profiles::List list = Profiles::list();
        if (list.current()) {
            applyProfile(list);
            if (!Maintenance::reopenAfterBoot()) greeting = Greeting::Welcome;
        }
        // The screen it starts on has not been updated yet: once, now, so
        // the welcome's picture of it shows live values.
        if (g_active == ScreenEnergy) EnergyFlowUi::update(state);
        else if (g_active == ScreenEfficiency) EfficiencyUi::update(state);
        else if (g_active == ScreenGMeter) GMeterUi::update(state);
    }
    // Last, so its picture of the screen behind it is of this update's.
    greet(greeting);
}

bool parkingDue() { return g_parkingDue; }

} // namespace AppUi
