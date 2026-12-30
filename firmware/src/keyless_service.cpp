#include "keyless_service.h"
#include "app_config.h"
#include "keyless_can.h"
#include "keyless_radio.h"
#include "restart.h"

#include <Arduino.h>
#include <atomic>

#include "esp32-hal-bt.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_rtc_time.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "board_pins.h"

using namespace Keyless;

// Arduino's core asks this before setup(), once NVS is up, and gives the
// Bluetooth controller's RAM away for good if the answer is no.
extern "C" bool bleInUse(void) { return KeylessService::role() != KeylessService::Role::None; }

namespace KeylessService {

namespace {

RTC_NOINIT_ATTR Stay g_stay;

KeylessStore::Kept g_kept; // as loaded; the guard is kept up to date in here
Role g_role = Role::None;
Search g_search = Search::NotSetUp; // when the board started
bool g_struck = false;

class Host : public EngineHost {
public:
    void random(uint8_t *out, size_t n) override { esp_fill_random(out, n); }
    void log(LogType type, const uint8_t *data, size_t n) override { KeylessStore::log(type, data, n); }
    bool startDoor(DoorAction action) override { return KeylessCan::request(action); }
    void savePairing(const Pairing &pairing) override { KeylessStore::savePairing(pairing); }
    void saveSettings(const Settings &settings) override { KeylessStore::saveSettings(settings); }
    void saveProgress(const Progress &progress) override { KeylessStore::saveProgress(progress); }
};

KeylessRadio g_radio;
Host g_host;
Engine g_engine(g_radio, g_host);

SemaphoreHandle_t g_mutex = nullptr;
TaskHandle_t g_task = nullptr;
std::atomic<bool> g_stop{false};
std::atomic<bool> g_failed{false};
std::atomic<bool> g_canStuck{false}; // the driver, see canStuck()
std::atomic<bool> g_tooLong{false}; // the stay
uint32_t g_startMs = 0;
uint32_t g_heapBefore = 0, g_heapAfter = 0;

template <typename... Bytes> void log(LogType type, Bytes... bytes) {
    const uint8_t data[sizeof...(bytes) + 1] = {static_cast<uint8_t>(bytes)..., 0};
    KeylessStore::log(type, data, sizeof...(bytes));
}

Start howStarted() {
    switch (esp_reset_reason()) {
    case ESP_RST_SW: return Start::Ordered;
    case ESP_RST_DEEPSLEEP: return Start::Wake;
    case ESP_RST_PANIC:
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
    case ESP_RST_BROWNOUT:
    case ESP_RST_PWR_GLITCH:
    case ESP_RST_CPU_LOCKUP: return Start::Crash;
    default: return Start::PowerOn;
    }
}

Search searchNow(const Settings &settings, bool paired) {
    return maySearch(settings, paired, g_kept.guard, g_stay, esp_rtc_get_time_us());
}

bool stayTooLong() {
    const uint64_t now = esp_rtc_get_time_us();
    return g_stay.valid(now) && g_stay.tooLong(now, g_kept.settings);
}

Role decide() {
#ifdef DEMO_FAKE_DATA
    return Role::None; // no car on this one
#else
    g_kept = KeylessStore::load();
    const uint8_t strikes = g_kept.guard.strikes;
    if (g_kept.guard.onStart(howStarted())) KeylessStore::saveGuard(g_kept.guard);
    g_struck = g_kept.guard.strikes > strikes;
    g_search = searchNow(g_kept.settings, g_kept.pairing.valid);

    if (Restart::reason() == Restart::For::KeySetup) return g_kept.guard.cutOff() ? Role::None : Role::Guided;
    // As parking.cpp has it: woken up with BOOT, the cockpit is about to start.
    const bool parked =
        Restart::reason() == Restart::For::Parking ||
        (esp_reset_reason() == ESP_RST_DEEPSLEEP && !(esp_sleep_get_ext1_wakeup_status() & (1ULL << PIN_BOOT_BUTTON)));
    return parked && g_search == Search::Allowed ? Role::Parked : Role::None;
#endif
}

void saveGuardIf(bool changed) {
    if (changed) KeylessStore::saveGuard(g_kept.guard);
}

// --- the task ---------------------------------------------------------------------

void task(void *) {
    const bool parked = g_role == Role::Parked;
    esp_task_wdt_add(nullptr);
    bool up = false;
    while (!g_stop) {
        g_radio.wait(KEYLESS_TICK_MS);
        const uint32_t now = millis();
        if (g_canStuck) {
            saveGuardIf(g_kept.guard.failed()); // or it could go on restarting for ever
            log(LogType::Strike, g_kept.guard.strikes, 1);
            KeylessStore::flushLog();
            esp_restart();
        }
        CarState car;
        DoorStatus door;
        KeylessCan::read(car, door);

        Link::State state;
        {
            Engine &engine = lock();
            engine.tick(now, car, door);
            state = engine.link().state();
            unlock();
        }
        if (parked && stayTooLong()) g_tooLong = true;
        if (!up && state != Link::State::Off && state != Link::State::Starting && state != Link::State::Failed) {
            up = true;
            g_heapAfter = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
            const uint32_t took = (now - g_startMs) / 10;
            log(LogType::SearchStarted, took > 255 ? 255 : took);
        }
        if (state == Link::State::Failed && !g_failed) {
            // Once: with the search off for this stay, the rest goes on.
            saveGuardIf(g_kept.guard.failed());
            log(LogType::Strike, g_kept.guard.strikes);
            g_failed = true;
        }
        // Erasing flash holds everything up for a moment: not while a press is out.
        if (!door.busy) {
            if (up && !g_failed && now - g_startMs >= Guard::kSettledMs) saveGuardIf(g_kept.guard.settled());
            KeylessStore::flushLog();
        }
        esp_task_wdt_reset();
    }
    esp_task_wdt_delete(nullptr);
    g_task = nullptr;
    vTaskDelete(nullptr);
}

void start(Engine::Mode mode) {
    g_heapBefore = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    g_startMs = millis();
    // Longer than the 5 s it has: a flash sector may take a while, and
    // parking.cpp waits up to 3 s for a button to be let go of.
    const esp_task_wdt_config_t wdt = {KEYLESS_WATCHDOG_MS, 1 << 0, true};
    esp_task_wdt_reconfigure(&wdt);
    saveGuardIf(g_kept.guard.starting());
    {
        Engine &engine = lock();
        if (mode == Engine::Mode::Guided) g_radio.shareWithWifi();
        engine.begin(mode, g_startMs);
        unlock();
    }
    if (xTaskCreatePinnedToCore(task, "keyless", STACK_SIZE_KEYLESS, nullptr, TASK_PRIO_KEYLESS, &g_task, CORE_KEYLESS) !=
        pdPASS) {
        saveGuardIf(g_kept.guard.failed());
        g_failed = true;
    }
}

} // namespace

Role role() {
    static const Role decided = [] {
        g_role = decide();
        return g_role;
    }();
    return decided;
}

Engine &lock() {
    xSemaphoreTake(g_mutex, portMAX_DELAY);
    return g_engine;
}
void unlock() { xSemaphoreGive(g_mutex); }

void begin() {
    g_mutex = xSemaphoreCreateMutex();
#ifndef DEMO_FAKE_DATA
    const bool released = KeylessCan::releaseOwed();
    g_engine.load(g_kept.settings, g_kept.pairing, g_kept.progress);
    // Without a key there is nothing to log: the flash is left alone.
    if (!g_kept.pairing.valid && role() != Role::Guided) return;
    KeylessStore::openLog();
    log(LogType::Boot, role(), esp_reset_reason(), g_kept.guard.strikes, g_search);
    if (g_struck) log(LogType::Strike, g_kept.guard.strikes);
    if (released) log(LogType::ReleaseRecovered);
    KeylessCan::enable(); // in the cockpit it only listens in, for driverGettingOut()
#endif
}

// --- parking mode ----------------------------------------------------------------------

void parking(bool carHeard) {
    const uint64_t now = esp_rtc_get_time_us();
    if (carHeard || !g_stay.valid(now)) g_stay.begin(now);
}

void carIsOn() { g_stay.end(); }

void startSearch() {
    const uint64_t now = esp_rtc_get_time_us();
    if (!g_stay.valid(now)) g_stay.begin(now); // or it would never end
    start(Engine::Mode::Parked);
    esp_task_wdt_add(nullptr);
}

// Called with little stack left: the keyless task writes it down and restarts.
void canStuck() {
    g_canStuck = true;
    for (const uint32_t t0 = millis(); millis() - t0 < 2000;) delay(10);
    esp_restart();
}

void alive() {
    if (g_role == Role::Parked) esp_task_wdt_reset();
}

// Never by asking the engine: it may be waiting for Bluetooth, and the caller
// has a car to let go of.
bool searchOver() { return g_failed || g_tooLong; }
bool searchFailed() { return g_failed; }

void stop(StopReason reason) {
    if (g_task) {
        g_stop = true;
        const uint32_t t0 = millis();
        while (g_task && millis() - t0 < 3000) {
            alive();
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        // It lets go of the key, which would otherwise wait for it for a while.
        if (!g_task) {
            g_radio.disconnect();
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        saveGuardIf(g_task ? g_kept.guard.failed() : g_kept.guard.stopped()); // it hangs, or it is over
    }
    if (reason == StopReason::ParkLimit || reason == StopReason::Failed) {
        if (g_stay.valid(esp_rtc_get_time_us())) g_stay.searchOver = 1;
        if (reason == StopReason::ParkLimit) log(LogType::ParkLimit, g_stay.hours(esp_rtc_get_time_us()));
    }
    log(LogType::SearchStopped, reason);
    KeylessStore::flushLog();
}

// --- the guided procedure -----------------------------------------------------------------

const char *setupRefused() {
#ifdef DEMO_FAKE_DATA
    return "This is the demo build: it has no car to lock.";
#else
    if (g_kept.guard.cutOff()) return "It failed twice and is switched off. Switch it back on first, with the button above.";
    return nullptr;
#endif
}

void startSetup() {
    if (g_role != Role::Guided || setupStarted()) return;
    g_stay.end(); // somebody is here: the 48 hours start over once it is closed
    start(Engine::Mode::Guided);
}

bool setupStarted() { return g_startMs != 0; }

bool recording() {
    if (!setupStarted()) return false;
    return with([](Engine &e) {
        return e.recorder().active() || e.link().pairingUnderWay() || e.manual() == Manual::Asking ||
               e.manual() == Manual::Sending;
    });
}

bool parkNow() {
    if (g_role == Role::Guided) return g_task == nullptr && setupStarted();
    if (!KeylessCan::driverGettingOut()) return false;
    return with([](Engine &e) { return searchNow(e.settings(), e.pairing().valid) == Search::Allowed; });
}

// --- the page --------------------------------------------------------------------------------

Health health() {
    Health h;
    h.guard = g_kept.guard;
    const uint64_t now = esp_rtc_get_time_us();
    h.search = with([&](Engine &e) { return searchNow(e.settings(), e.pairing().valid); });
    h.parkedHours = g_stay.valid(now) ? g_stay.hours(now) : 0;
    h.heapAtStart = g_heapBefore;
    h.heapWithBluetooth = g_heapAfter;
    h.heapLowest = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    return h;
}

void searchAgain() {
    if (!g_kept.guard.forgive()) return;
    g_stay.searchOver = 0;
    KeylessStore::saveGuard(g_kept.guard);
    KeylessStore::openLog();
    log(LogType::SearchEnabled);
}

} // namespace KeylessService
