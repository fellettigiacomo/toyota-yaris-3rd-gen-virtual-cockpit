#pragma once

#include <cstdint>

// --- TWAI / CAN ---
// 2014 Yaris Hybrid diagnostic (OBD-II) high-speed CAN bus, ISO 15765-4.
constexpr uint32_t CAN_BITRATE_BPS = 500000;

// --- Speed calibration ---
// The CAN SPEED signal reads low against the car's own speedometer: this
// screen showed 46 with the Yaris at 50 (and, with the correction wrongly
// inverted, 25 with the Yaris at 30). Scaled once in the decoder so every
// consumer (speed readout, session stats, 0-50/0-100 timer, G-meter) works
// from the same corrected value.
constexpr float SPEED_CORRECTION = 50.0f / 46.0f;

// --- FreeRTOS task priorities / core pinning ---
// Two-task split (no SD writer here, unlike obd-capture): CAN decode is the
// only latency-critical task, LVGL rendering is comparatively cheap and must
// never be starved for long enough to look janky, but can never be allowed to
// delay CAN reception either -- hence CAN stays highest-priority and on its
// own core, exactly like obd-capture.
constexpr int TASK_PRIO_CAN_RX = 20;
constexpr int TASK_PRIO_LVGL   = 10;

constexpr int CORE_CAN_RX = 1;
constexpr int CORE_LVGL   = 0;

constexpr uint32_t STACK_SIZE_CAN_RX = 4096;
constexpr uint32_t STACK_SIZE_LVGL   = 8192; // LVGL + canvas rasterization needs headroom

// --- Queues / buffers ---
constexpr int TWAI_DRIVER_RX_QUEUE_LEN = 100;
constexpr int TWAI_DRIVER_TX_QUEUE_LEN = 0; // never transmit (listen-only)

// --- LVGL timing ---
constexpr uint32_t LVGL_TICK_PERIOD_MS = 5;   // lv_tick_inc() cadence (esp_timer periodic cb)
constexpr uint32_t LVGL_TASK_DELAY_MS  = 16;  // longest sleep between lv_timer_handler() calls
constexpr uint32_t UI_SYNC_INTERVAL_MS = 33;  // VehicleState -> widget push rate (~30Hz)

// --- Serial control commands ---
constexpr uint32_t SERIAL_BAUD = 115200;

// USB CAN dump (usb_dump.cpp). Its task shares core 1 with canRxTask, below
// it in priority: RX never waits on USB, frames queue up instead (~0.5 s of
// a busy bus at ~2000 frames/s), and are dropped -- and counted -- past that.
constexpr int TASK_PRIO_USB_DUMP = 5;
constexpr int CORE_USB_DUMP = 1;
constexpr uint32_t STACK_SIZE_USB_DUMP = 4096;
constexpr int USB_DUMP_QUEUE_LEN = 1024;               // x 32 B = 32 KB of PSRAM
constexpr uint32_t USB_DUMP_STALL_TIMEOUT_MS = 2000;   // nobody reading for this long -> stop

// Steering-wheel buttons (steering_buttons.cpp). Sampled from their own task
// rather than the UI loop: an LVGL frame during a screen transition can run
// long enough to swallow a whole short press. Above LVGL on its core, so a
// slow frame can't delay a sample; each one is a few ADC reads, then sleep.
constexpr int TASK_PRIO_STEERING = TASK_PRIO_LVGL + 1;
constexpr int CORE_STEERING = CORE_LVGL;
constexpr uint32_t STACK_SIZE_STEERING = 3072;
constexpr uint32_t STEERING_SAMPLE_PERIOD_MS = 10;

// Ambient LEDs (lib/ambient): ESP-NOW to the WLED controller whose access
// point has this SSID, until another is saved on the maintenance page.
constexpr const char *AMBIENT_WLED_SSID = "YARIS";
// The link task sleeps almost all the time (20 ms polls, a send now and then,
// a WiFi scan while WLED is missing -- the scan itself runs in the WiFi
// driver's task), and nothing it does is in a hurry: a scene lands ~300 ms
// after the last press anyway. So it goes where it disturbs least. Not
// core 0: that core already carries LVGL and the WiFi driver's own task,
// and the frame rate is what the driver would feel. On core 1 it is below
// both CAN RX (20) and the USB dump (5), so it only ever runs when they are
// idle and can never delay a frame's reception.
constexpr int TASK_PRIO_AMBIENT = 3;
constexpr int CORE_AMBIENT = 1;

// Display backlight (src/backlight.h), in % of full brightness: the same day
// and night. The low beam dims only the cabin LEDs.
constexpr int BACKLIGHT_PCT = 100;

// Parking mode (src/parking.h): with the car off the screen goes dark and only
// the CAN bus is listened to, until the car is back on.
//
// What says the car is on: 0x0B4 (SPEED) comes every 24 ms while it is, moving
// or not, and is never there with the car off, even while the rest of the bus
// is awake (every log in re/data/logs/).
constexpr uint32_t CAN_ID_CAR_ON = 0x0B4;
constexpr uint32_t PARKING_CAR_OFF_MS = 1500;    // not heard for this long: the car was switched off
constexpr uint32_t PARKING_RECAP_MS = 15 * 1000; // then the trip summary, for this long
constexpr uint32_t PARKING_NO_RECAP_MS = 5 * 1000; // ... or the screen as it is, with no trip to show
constexpr uint32_t PARKING_IDLE_MS = 2 * 60 * 1000; // car not heard since start-up: from the last press
constexpr uint32_t PARKING_FADE_MS = 800;           // the screen fading out
constexpr uint32_t PARKING_BUS_QUIET_MS = 10 * 1000; // the bus asleep for this long: deep sleep
constexpr uint32_t PARKING_CPU_MHZ = 80; // until then; any lower would change the CAN controller's clock

// Keyless entry (src/keyless_service.cpp; what can be tuned from the page is in
// lib/keyless/settings.h). On core 0, as NimBLE itself is, and below it; the
// CAN side runs in the loop that reads the bus, on core 1.
constexpr int TASK_PRIO_KEYLESS = 4;
constexpr int CORE_KEYLESS = 0;
constexpr uint32_t STACK_SIZE_KEYLESS = 6144;
constexpr uint32_t KEYLESS_TICK_MS = 20;         // the longest it waits for something to happen
constexpr uint32_t KEYLESS_WATCHDOG_MS = 15000;  // parked: nobody would press a button on a hung board

// Maintenance mode (src/maintenance.cpp): OTA updates and the settings page.
// Updates come from this repository's rolling GitHub release, which the
// build workflow (.github/workflows/build-firmware.yml) refreshes on every
// push to main.
constexpr const char *OTA_REPO = "fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit";
constexpr const char *OTA_RELEASE_TAG = "firmware-latest";
constexpr const char *MAINT_AP_SSID = "YARIS-COCKPIT"; // the cockpit's own network, when the saved one is missing
constexpr uint32_t MAINT_JOIN_TIMEOUT_MS = 15000;      // waiting for the saved network
constexpr uint32_t MAINT_KEY_JOIN_TIMEOUT_MS = 90000;  // ... for the key's guided procedure, which has no other
constexpr uint32_t MAINT_KEY_REJOIN_MS = 8000;         // ... and lost during it: tried again this often
constexpr uint32_t MAINT_IDLE_CLOSE_MS = 10 * 60 * 1000; // nothing pressed, no page open: close by itself
// Sending the scenes to WLED (maintenance.cpp): its access point is joined
// with this password until another is set on the page (WLED's own default).
constexpr const char *MAINT_WLED_DEFAULT_PASS = "wled1234";
constexpr uint32_t MAINT_WLED_JOIN_TIMEOUT_MS = 10000;
constexpr uint32_t MAINT_WLED_RESTART_TIMEOUT_MS = 90000; // updated: until it answers again, on the new version
// Mostly waiting on the network: below everything that matters on core 1.
// The stack is for TLS (the GitHub download) and the web server together.
constexpr int TASK_PRIO_MAINT = 2;
constexpr int CORE_MAINT = 1;
constexpr uint32_t STACK_SIZE_MAINT = 12288;
