// Headless renderer for the README's screenshots.
//
// Builds the real LVGL UI (src/ui/*, unmodified), drives it with a scripted
// VehicleState, and dumps the framebuffer the panel would have received. No
// SDL and no window, so it runs anywhere the simulator's toolchain builds --
// including CI containers with no display.
//
// It is deliberately NOT a mockup tool: every pixel comes from the same
// build()/update() the firmware calls, which is what makes these frames
// usable as documentation. It has caught real bugs, too -- the G-meter's
// gravity capture was tilted by braking-to-a-halt, and that showed up here
// before it ever reached a car.
//
// Timing note: the UI modules integrate against millis(), so the scenes below
// play out in real time rather than being fast-forwarded. The efficiency
// scene is the slow one (~2 minutes): its PWR graph and trip stats only fill
// as fast as the clock runs, so it actually drives the distance.

#include <lvgl.h>

#include "ui/app_ui.h"
#include "ui/boot_ui.h"
#include "ui/cockpit_ui.h"
#include "imu.h"
#include "g_meter.h"
#include "hybrid_stats.h"
#include "vehicle_state.h"
#include "steering_buttons.h"
#include "ambient_link.h"
#include "maintenance.h"
#include "profiles.h"

#include <Arduino.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

namespace {

constexpr int kW = 640;
constexpr int kH = 172;

lv_disp_draw_buf_t g_drawBuf;
lv_disp_drv_t g_dispDrv;
lv_color_t *g_buf = nullptr;
uint16_t g_frame[kW * kH];
std::string g_outDir = ".";

void flushCb(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_p) {
    int w = area->x2 - area->x1 + 1;
    int h = area->y2 - area->y1 + 1;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int fx = area->x1 + x, fy = area->y1 + y;
            if (fx < 0 || fx >= kW || fy < 0 || fy >= kH) continue;
            // LV_COLOR_16_SWAP=1 in include/lv_conf.h pre-swaps each pixel for
            // the QSPI panel's wire format -- undo it, same as the SDL port's
            // flush_cb does.
            uint16_t v = color_p[y * w + x].full;
            g_frame[fy * kW + fx] = static_cast<uint16_t>((v >> 8) | (v << 8));
        }
    }
    lv_disp_flush_ready(drv);
}

// Raw RGB888, one byte per channel, row-major. topng.py turns it into the
// .png -- writing PNG from here would mean a zlib dependency for something
// Python's standard library already does.
void dump(const char *name) {
    std::string path = g_outDir + "/" + name + ".rgb";
    FILE *f = fopen(path.c_str(), "wb");
    if (!f) {
        std::printf("cannot write %s\n", path.c_str());
        return;
    }
    for (int i = 0; i < kW * kH; i++) {
        uint16_t v = g_frame[i];
        uint8_t rgb[3] = {static_cast<uint8_t>(((v >> 11) & 0x1F) * 255 / 31),
                          static_cast<uint8_t>(((v >> 5) & 0x3F) * 255 / 63),
                          static_cast<uint8_t>((v & 0x1F) * 255 / 31)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    std::printf("  wrote %s.rgb\n", name);
}

// --- scripted IMU ---------------------------------------------------------
// Stands in for src/imu.cpp (there is no QMI8658 here), and deliberately does
// not hand g_meter.cpp pre-aligned axes: it synthesizes what a real chip
// would have measured and rotates it through an arbitrary mounting, so the
// calibration has to do its real job to produce the frame below.
float g_scriptLongG = 0.0f;
float g_scriptLatG = 0.0f;

void toSensorFrame(float vx, float vy, float vz, float &sx, float &sy, float &sz) {
    constexpr float kDeg = 3.14159265358979f / 180.0f;
    const float cosYaw = std::cos(35 * kDeg), sinYaw = std::sin(35 * kDeg);
    const float cosPitch = std::cos(20 * kDeg), sinPitch = std::sin(20 * kDeg);
    const float cosRoll = std::cos(10 * kDeg), sinRoll = std::sin(10 * kDeg);

    float x1 = cosYaw * vx - sinYaw * vy;
    float y1 = sinYaw * vx + cosYaw * vy;
    float z1 = vz;

    float x2 = cosPitch * x1 + sinPitch * z1;
    float y2 = y1;
    float z2 = -sinPitch * x1 + cosPitch * z1;

    sx = x2;
    sy = cosRoll * y2 - sinRoll * z2;
    sz = sinRoll * y2 + cosRoll * z2;
}

} // namespace

namespace Imu {
void begin() {}
bool present() { return true; }
Sample read() {
    Sample s;
    s.valid = true;
    // Specific force in vehicle axes (x forward, y right, z down): the car's
    // own acceleration minus gravity, which is why z reads -1 g at rest.
    toSensorFrame(g_scriptLongG, g_scriptLatG, -1.0f, s.ax, s.ay, s.az);
    return s;
}
} // namespace Imu

// ../steering_buttons_sim.cpp, ../ambient_link_sim.cpp: scripted steering-wheel
// presses and WLED link state.
namespace SteeringButtons { void simPush(Event event); }
namespace AmbientLink { void simSetLinkStatus(Status s); }
namespace Maintenance { void simSet(const Status &s); }

namespace {

int g_screen = 0; // 0 cockpit, 1 energy, 2 efficiency, 3 G-meter
VehicleState g_state;

bool g_carOn = true; // scenes drive with the car on; the summary scene switches it off

void step(int ms) {
    lv_tick_inc(ms);
    if (g_carOn) {
        g_state.powertrain_seen = true;
        g_state.powertrain_ms = millis();
    }
    AppUi::update(g_state);
    lv_timer_handler();
}

void runFor(uint32_t ms) {
    uint32_t t0 = millis();
    while (millis() - t0 < ms) {
        step(16);
        std::this_thread::sleep_for(std::chrono::milliseconds(12));
    }
}

// Screens are cycled through the same BOOT-button path the cluster uses, so
// nothing here reaches around AppUi's own navigation. Press AND release have
// to outlast ScreenNav's 30ms debounce -- a release that ends early leaves
// the debouncer latched and every later press is swallowed.
void hold(bool held, int steps) {
    g_simButtonHeld = held;
    for (int i = 0; i < steps; i++) {
        step(20);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

void gotoScreen(int target) {
    while (g_screen != target) {
        hold(true, 4);
        hold(false, 4);
        g_screen = (g_screen + 1) % 4;
    }
}

// --- 00 boot splash -------------------------------------------------------
// Two frames from the power-on splash, one per beat, then it is played out
// to the end so every later scene starts on the bare cockpit.
void sceneBoot() {
    std::printf("00_boot\n");
    // Already moving, though the splash hides it: from a standstill the
    // AccelTimer would arm here and latch a bogus 0-50 in the cockpit frame.
    g_state = VehicleState{};
    g_state.gear = Gear::D;
    g_state.ice_running = true;
    g_state.speed_kph = 64.0f;
    g_state.battery_soc_pct = 68.0f;
    // Stepped on LVGL's clock, not runFor()'s wall clock: the splash runs off
    // lv_tick, which step() advances faster than real time.
    for (int i = 0; i < 1100 / 16; i++) step(16);
    dump("00_boot_toyota");
    for (int i = 0; i < 2900 / 16; i++) step(16); // ~4 s: second logo fully in
    dump("00_boot_gr_yaris");
    while (BootUi::active()) step(16);
    for (int i = 0; i < 700 / 16; i++) step(16); // mid-sweep: both gauges near the top
    dump("00_boot_sweep");
    while (CockpitUi::sweeping()) step(16);
}

// --- 01 cockpit -----------------------------------------------------------
// Rendered first, and never from a standstill: AccelTimer arms itself at zero
// and would then latch a bogus 0-50 the instant speed jumps, replacing the
// gear letter with a timer readout.
void sceneCockpit() {
    std::printf("01_cockpit\n");
    g_state = VehicleState{};
    g_state.gear = Gear::D;
    g_state.ice_running = true;
    g_state.speed_kph = 64.0f;
    g_state.rpm = 1850;
    g_state.battery_soc_pct = 68.0f;
    g_state.hsi_power = 38; // 19% PWR once the display's halved scale is applied
    gotoScreen(0);
    runFor(400);
    dump("01_cockpit");

    // Same frame with a USB CAN dump streaming: the RPM row says so.
    g_state.usb_dump = true;
    runFor(200);
    dump("05_cockpit_usb_dump");
    g_state.usb_dump = false;
    runFor(200);
}

// --- 07-10 LED screen --------------------------------------------------------
// Opened from the cockpit with a long MODE and scrolled with the phone
// buttons, the same events the steering task produces. Each frame waits for
// the name to settle; the close bar shows the time since the last press.
void press(SteeringButtons::Event event, uint32_t settleMs) {
    SteeringButtons::simPush(event);
    runFor(settleMs);
}

void sceneAmbient() {
    using SteeringButtons::Event;
    std::printf("07-10 LED screen\n");
    gotoScreen(0);
    g_state.low_beam = false;
    AmbientLink::simSetLinkStatus(AmbientLink::Status::Ok);

    press(Event::ModeLong, 1200);
    dump("07_ambient_riviera");
    press(Event::HookDownShort, 1200);
    dump("07_ambient_velvet");

    // Low beam on: night once it has been on 2.5 s; WLED being searched for.
    g_state.low_beam = true;
    AmbientLink::simSetLinkStatus(AmbientLink::Status::Searching);
    press(Event::HookDownShort, 2800);
    dump("08_ambient_northern_night_searching");

    AmbientLink::simSetLinkStatus(AmbientLink::Status::NoAck);
    for (int i = 0; i < 3; i++) press(Event::HookDownShort, 300);
    runFor(500);
    dump("09_ambient_white_no_response");

    AmbientLink::simSetLinkStatus(AmbientLink::Status::Ok);
    g_state.low_beam = false;
    press(Event::HookDownShort, 1500);
    dump("10_ambient_off");

    press(Event::ModeShort, 300); // closed: back on the cockpit
}

// --- 02 energy flow -------------------------------------------------------
// Hybrid drive: the engine feeding the wheels while the pack assists through
// the motor, which lights three of the four links and leaves one idle -- the
// mix that shows both states of a link in one frame.
void sceneEnergyFlow() {
    std::printf("02_energy_flow\n");
    g_state.speed_kph = 60.0f;
    g_state.gear = Gear::D;
    g_state.ice_running = true;
    g_state.ev_drive = false;
    g_state.brake_pressed = false;
    g_state.accel_demand = 40;
    g_state.hsi_power = 60;
    g_state.soc_trend_pct_per_s = -0.3f;
    g_state.fuel_flow_mm3s = 1100.0f;
    g_state.inst_consumption_l100 = 5.8f;
    g_state.battery_current_a = 12.0f;
    gotoScreen(1);
    // Long enough for the travelling segments to be caught mid-run rather
    // than parked at a link's start.
    runFor(500);
    dump("02_energy_flow");
}

// --- 03 efficiency --------------------------------------------------------
// The PWR graph only fills as fast as real time does, so this scene actually
// drives ~2 minutes: light-throttle EV cruising with a couple of regen dips,
// then the engine taking over under heavier load. The stats in the corners
// come from the same drive, so they read as a plausible short trip.
void sceneEfficiency() {
    std::printf("03_efficiency (the slow one -- ~2 minutes of simulated driving)\n");
    gotoScreen(2);
    g_state.ice_running = false;
    g_state.ev_drive = true;
    g_state.speed_kph = 70.0f;
    g_state.hsi_power = 20;
    g_state.accel_demand = 20;

    uint32_t t0 = millis();
    for (;;) {
        float t = static_cast<float>(millis() - t0) / 1000.0f;
        bool onMotor = t < 75.0f;
        g_state.ev_drive = onMotor;
        g_state.ice_running = !onMotor;
        if (onMotor) {
            bool regen = std::fmod(t, 30.0f) > 24.0f;
            g_state.hsi_power =
                regen ? -40 : static_cast<int16_t>(30.0f + 20.0f * std::sin(t * 0.4f));
        } else {
            g_state.hsi_power = static_cast<int16_t>(110.0f + 50.0f * std::sin(t * 0.7f));
        }
        // Fuel: none on the motor, a steady 5.8 l/100 km at this speed on the
        // engine; range and tank level as the car would report them.
        g_state.inst_consumption_l100 = 5.8f;
        g_state.fuel_flow_mm3s = onMotor ? 0.0f : 5.8f * g_state.speed_kph / 0.36f;
        g_state.range_km = 287.0f;
        g_state.fuel_level_pct = 47.0f;
        step(16);
        HybridStats::Snapshot s = HybridStats::getSnapshot();
        if (t > 76.0f && s.evSharePct <= 72.0f) {
            std::printf("  ev=%.0f%% dist=%.2fkm avg=%.0fkm/h\n", s.evSharePct, s.distanceKm,
                        s.avgSpeedKph);
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    dump("03_efficiency");
}

// --- 06 trip summary ------------------------------------------------------
// The car is switched off: the powertrain frames stop, and after the
// debounce the summary of everything the scenes above drove comes up.
void sceneSummary() {
    std::printf("06_trip_summary\n");
    g_state.speed_kph = 0.0f;
    g_state.ice_running = false;
    g_state.ev_drive = false;
    g_state.hsi_power = 0;
    g_state.fuel_flow_mm3s = 0.0f;
    g_state.battery_soc_pct = 64.0f;
    runFor(300);
    g_carOn = false;
    runFor(2200);
    dump("06_trip_summary");
}

// --- 04 G-meter -----------------------------------------------------------
// Plays a short drive so the calibration actually converges: a standstill for
// the level reference, a launch for the forward axis, then braking and both
// corners to put something in the peaks, ending trail-braking into a right.
void sceneGMeter() {
    std::printf("04_gmeter\n");
    gotoScreen(3);
    g_state = VehicleState{};
    g_state.gear = Gear::D;
    g_state.ice_running = true;
    g_state.battery_soc_pct = 68.0f;
    GMeter::begin(); // starts the level-capture window here, not at boot

    struct Leg {
        float seconds, longG, latG;
    };
    const Leg kLegs[] = {
        {1.6f, 0.00f, 0.00f},   // stopped: gravity only, level captured
        {2.8f, 0.07f, 0.00f},   // gentle roll away
        {4.0f, 0.30f, 0.00f},   // a real launch: the forward axis converges
        {1.0f, -0.45f, 0.00f},  // hard braking
        {1.0f, 0.00f, 0.55f},   // right-hander
        {1.0f, 0.00f, -0.62f},  // left-hander
        {1.4f, -0.28f, 0.34f},  // trail-braking into a right: the frame
    };

    float speedKph = 0.0f;
    uint32_t last = millis();
    for (const Leg &leg : kLegs) {
        uint32_t t0 = millis();
        while (millis() - t0 < static_cast<uint32_t>(leg.seconds * 1000.0f)) {
            uint32_t now = millis();
            float dt = static_cast<float>(now - last) / 1000.0f;
            last = now;
            g_scriptLongG = leg.longG;
            g_scriptLatG = leg.latG;
            // Speed is integrated from the scripted longitudinal g so CAN and
            // the IMU agree -- the calibration is built on them agreeing.
            speedKph += leg.longG * 9.80665f * dt * 3.6f;
            if (speedKph < 0.0f) speedKph = 0.0f;
            g_state.speed_kph = speedKph;
            step(16);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    GMeter::Reading r = GMeter::get();
    std::printf("  long=%+.2f lat=%+.2f mag=%.2f\n", r.longG, r.latG, r.magG);
    dump("04_gmeter");
}

// --- 11-17, 23-25 maintenance ---------------------------------------------------------
// Opened the way the driver does, holding the lower phone button at a
// standstill; each state is then set on the stand-in (../maintenance_sim.cpp),
// whose screen is the real one.
Maintenance::Status maintStatus(Maintenance::Phase phase, Maintenance::Note note = Maintenance::Note::None) {
    Maintenance::Status s;
    s.phase = phase;
    s.note = note;
    return s;
}

void setText(char *dst, size_t n, const char *src) { std::snprintf(dst, n, "%s", src); }

void memReport(const char *when) {
    lv_mem_monitor_t m;
    lv_mem_monitor(&m);
    std::printf("  [lv_mem] %s: %u%% used, biggest free %u B, frag %u%%\n", when, m.used_pct,
                static_cast<unsigned>(m.free_biggest_size), m.frag_pct);
}

void maintFrame(const Maintenance::Status &s, const char *name, uint32_t settleMs = 400) {
    Maintenance::simSet(s);
    runFor(settleMs);
    memReport(name);
    dump(name);
}

void sceneMaintenance() {
    using Maintenance::Note;
    using Maintenance::Phase;
    using SteeringButtons::Event;
    std::printf("11-17, 23-25 maintenance\n");
    g_carOn = true;
    g_state.speed_kph = 0.0f;
    gotoScreen(0);

    Maintenance::Status s = maintStatus(Phase::Connecting);
    setText(s.network, sizeof(s.network), "iPhone di Giacomo");
    Maintenance::simSet(s);
    press(Event::HookDownLong, 300);
    runFor(500); // the sweep part-way across
    dump("11_maint_connecting");

    s = maintStatus(Phase::Downloading);
    setText(s.network, sizeof(s.network), "iPhone di Giacomo");
    setText(s.newBuild, sizeof(s.newBuild), "#58 e4f5a6b");
    s.progressPct = 48;
    maintFrame(s, "12_maint_downloading");

    s = maintStatus(Phase::Online, Note::Updated);
    setText(s.network, sizeof(s.network), "iPhone di Giacomo");
    setText(s.address, sizeof(s.address), "172.20.10.3");
    maintFrame(s, "13_maint_online_updated");

    s.note = Note::UpToDate;
    maintFrame(s, "14_maint_online_up_to_date");

    s = maintStatus(Phase::Hotspot, Note::NetworkNotFound);
    setText(s.network, sizeof(s.network), "YARIS-COCKPIT");
    setText(s.password, sizeof(s.password), "K7MQ2XPR");
    setText(s.address, sizeof(s.address), "192.168.4.1");
    maintFrame(s, "15_maint_hotspot");

    s = maintStatus(Phase::Online, Note::CheckFailed);
    setText(s.network, sizeof(s.network), "iPhone di Giacomo");
    setText(s.address, sizeof(s.address), "172.20.10.3");
    maintFrame(s, "16_maint_check_failed");

    // Back from an update that brought other LED scenes: sent first thing.
    s = maintStatus(Phase::SyncingLeds);
    maintFrame(s, "17_maint_syncing_leds");

    // The cockpit up to date, WLED not: its new version on the way.
    s = maintStatus(Phase::UpdatingWled);
    setText(s.newBuild, sizeof(s.newBuild), "16.0.1  \xE2\x86\x92  16.1.0");
    s.progressPct = 63;
    maintFrame(s, "23_maint_updating_wled");
    s.progressPct = 100;
    maintFrame(s, "24_maint_wled_restarting");

    s = maintStatus(Phase::Online, Note::WledUpdated);
    setText(s.network, sizeof(s.network), "iPhone di Giacomo");
    setText(s.address, sizeof(s.address), "172.20.10.3");
    maintFrame(s, "25_maint_wled_updated");

    s = maintStatus(Phase::Online, Note::KeySetup);
    maintFrame(s, "26_maint_key_setup");

    press(Event::HookDownLong, 300); // closed again
}

// --- 18-22 profiles: the welcome ------------------------------------------------
// Three profiles exist (main() makes them, as the page would) before the UI
// is built, so the boot goes the way it does in the car: the first profile
// put in place behind the splash, greeted as the splash goes. Then the upper
// phone button is held, as the driver does, to go through the others; last,
// with every profile deleted, it says there are none. Stepped on LVGL's
// clock, which the welcome's timeline runs on.
void advance(uint32_t ms) {
    for (uint32_t t = 0; t < ms; t += 16) step(16);
}

void sceneWelcome() {
    using SteeringButtons::Event;
    std::printf("18-22 welcome\n");
    while (BootUi::active()) step(16);
    advance(1100); // all in
    memReport("welcome");
    dump("18_welcome_boot");
    advance(1800); // the words all but gone, the blur clearing onto the live cockpit
    dump("19_welcome_reveal");
    advance(1400);

    SteeringButtons::simPush(Event::HookUpLong);
    advance(1100);
    dump("20_welcome_switch");
    SteeringButtons::simPush(Event::HookUpLong);
    advance(1100);
    dump("21_welcome_long_name");
    advance(2500);

    while (Profiles::list().count > 0) Profiles::remove(0);
    SteeringButtons::simPush(Event::HookUpLong);
    advance(1100);
    dump("22_no_profiles");
    advance(2500);
}

} // namespace

int main(int argc, char **argv) {
    g_outDir = argc > 1 ? argv[1] : ".";

    lv_init();
    g_buf = static_cast<lv_color_t *>(malloc(kW * kH * sizeof(lv_color_t)));
    lv_disp_draw_buf_init(&g_drawBuf, g_buf, nullptr, kW * kH);
    lv_disp_drv_init(&g_dispDrv);
    g_dispDrv.hor_res = kW;
    g_dispDrv.ver_res = kH;
    g_dispDrv.flush_cb = flushCb;
    g_dispDrv.draw_buf = &g_drawBuf;
    lv_disp_drv_register(&g_dispDrv);

    // `screenshot <dir> welcome`: the profile frames, from a boot with three
    // profiles made. Every other run boots with none, as a new board does.
    bool welcome = argc > 2 && std::string(argv[2]) == "welcome";
    Profiles::begin();
    if (welcome) {
        Profiles::save(-1, "Giacomo", 0, "riviera");
        Profiles::save(-1, "Niccol\xC3\xB2", 1, "velvet");
        Profiles::save(-1, "Wilhelmina Moser", 3, "northern");
        g_state = VehicleState{}; // parked, car on: the profile button works at a standstill only
        g_state.gear = Gear::P;
        g_state.battery_soc_pct = 68.0f;
    }

    AppUi::build();

    if (welcome) {
        sceneWelcome();
        return 0;
    }

    // `screenshot <dir> maintenance`: only the maintenance frames, quickly.
    if (argc > 2 && std::string(argv[2]) == "maintenance") {
        for (int i = 0; i < 6000 / 16; i++) step(16); // splash over
        while (CockpitUi::sweeping()) step(16);
        memReport("before maintenance");
        sceneMaintenance();
        return 0;
    }

    sceneBoot();
    sceneCockpit();
    sceneAmbient();
    sceneEnergyFlow();
    sceneEfficiency();
    sceneGMeter();
    sceneSummary();
    sceneMaintenance();

    std::printf("done -- run topng.py over the .rgb files\n");
    return 0;
}
