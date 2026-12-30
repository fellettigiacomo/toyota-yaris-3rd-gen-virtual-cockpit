#include "keyless_can.h"
#include "can_bus.h"
#include "keyless_service.h"

#include <Arduino.h>
#include <atomic>
#include <cstring>

#include "esp_attr.h"
#include "esp_system.h"

using namespace Keyless;

namespace KeylessCan {

namespace {

// --- a press still to be released, across a restart ----------------------------

struct Owed {
    static constexpr uint32_t kMagic = 0x4F574544; // "OWED"
    uint32_t magic;
    uint32_t count;    // the press's
    uint32_t attempts; // starts that have tried
};
RTC_NOINIT_ATTR volatile Owed g_owed;
constexpr uint32_t kMaxAttempts = 3;

// The car's count of presses, or the last one known: a press with the count of
// the one before is taken for its repetition.
constexpr uint32_t kCountMagic = 0x434E5400; // "CNT", and the count
RTC_NOINIT_ATTR volatile uint32_t g_count;

class Port : public CanPort {
public:
    bool transmit(bool on) override { return CanBus::transmit(on); }

    bool send(const CanFrame &frame) override {
        twai_message_t m = {};
        m.identifier = frame.id;
        m.data_length_code = frame.length;
        memcpy(m.data, frame.data, sizeof(m.data));
        return twai_transmit(&m, 0) == ESP_OK;
    }

    void releaseOwed(bool owed, uint8_t count) override {
        if (owed) {
            g_owed.count = count;
            g_owed.attempts = 0;
            g_owed.magic = Owed::kMagic;
        } else {
            g_owed.magic = 0;
        }
    }
};

// --- state -----------------------------------------------------------------------

constexpr uint8_t kDriverDoor = 0x20; // of 0x620 byte 5

Port g_port;
DoorCommand g_command; // the reading task's only
CarState g_car;        // ... which alone changes it; read by others under the lock
bool g_enabled = false;

portMUX_TYPE g_lock = portMUX_INITIALIZER_UNLOCKED;
DoorStatus g_status;                              // under the lock
DoorAction g_requested = DoorAction::None;        // under the lock
std::atomic<bool> g_gettingOut{false};

bool toFrame(const twai_message_t &msg, CanFrame &frame) {
    if (msg.extd || msg.rtr) return false;
    frame.id = static_cast<uint16_t>(msg.identifier);
    frame.length = msg.data_length_code > 8 ? 8 : msg.data_length_code;
    memset(frame.data, 0, sizeof(frame.data));
    memcpy(frame.data, msg.data, frame.length);
    return true;
}

} // namespace

bool releaseOwed() {
    if (esp_reset_reason() == ESP_RST_POWERON || esp_reset_reason() == ESP_RST_DEEPSLEEP) {
        g_owed.magic = 0; // the car has long let go of it by itself
        return false;
    }
    if (g_owed.magic != Owed::kMagic || g_owed.count > 3) return false;
    if (g_owed.attempts >= kMaxAttempts) { // this very code may be what restarts the board
        g_owed.magic = 0;
        return false;
    }
    g_owed.attempts = g_owed.attempts + 1;
    Serial.println("[keyless] a press was left unreleased: letting go of it");

    DoorCommand command;
    CarState car;
    command.startRelease(static_cast<uint8_t>(g_owed.count), millis());
    while (command.busy() && !command.stuck()) {
        uint32_t alerts = 0;
        twai_read_alerts(&alerts, 0); // fails until the first tick has started the driver
        command.tick(g_port, car, alerts & TWAI_ALERT_TX_SUCCESS, alerts & TWAI_ALERT_BUS_OFF, millis());
        delay(5);
    }
    CanBus::stop(); // whoever comes next starts it, listen-only
    return true;
}

void enable() {
    if ((g_count & ~3u) == kCountMagic) g_car.pressCount = g_count & 3;
    g_enabled = true;
}
bool enabled() { return g_enabled; }

void onFrame(const twai_message_t &msg) {
    CanFrame frame;
    if (!g_enabled || !toFrame(msg, frame)) return;
    const uint32_t now = millis();
    g_command.onFrame(frame);
    portENTER_CRITICAL(&g_lock);
    g_car.onFrame(frame, now);
    portEXIT_CRITICAL(&g_lock);
    g_count = kCountMagic | g_car.pressCount;

    if (frame.id == kIdCarOn) {
        g_gettingOut = false;
    } else if (frame.id == kIdDoors && g_car.carOnSeen && g_car.carOff(now) && (g_car.doors & kDriverDoor)) {
        g_gettingOut = true;
    }
}

void tick(uint32_t alerts) {
    if (!g_enabled) return;
    const uint32_t now = millis();
    if (!g_command.busy()) {
        portENTER_CRITICAL(&g_lock);
        const DoorAction action = g_requested;
        g_requested = DoorAction::None;
        portEXIT_CRITICAL(&g_lock);
        if (action != DoorAction::None) {
            g_command.start(action, g_car, now);
        } else if (!g_command.releaseAgain(now)) {
            return;
        }
    }
    // It changes the car's press count, on a copy: the lock is not for the
    // time it takes to restart the CAN driver.
    CarState car = g_car;
    g_command.tick(g_port, car, alerts & TWAI_ALERT_TX_SUCCESS, alerts & TWAI_ALERT_BUS_OFF, now);
    portENTER_CRITICAL(&g_lock);
    g_car.pressCount = car.pressCount;
    g_count = kCountMagic | car.pressCount;
    if (!g_command.busy() && g_command.action() == DoorAction::None) {
        if (!g_command.releaseLost()) g_status.lateReleases++;
    } else if (!g_command.busy()) {
        g_status.busy = false;
        g_status.finished++;
        g_status.action = g_command.action();
        g_status.result = g_command.result();
        g_status.presses = g_command.presses();
        g_status.tookMs = g_command.tookMs();
        g_status.releaseLost = g_command.releaseLost();
    }
    portEXIT_CRITICAL(&g_lock);
    if (g_command.stuck()) {
        // Listen-only is not to be had back from the driver: a restart gives it.
        Serial.println("[keyless] the CAN driver is stuck: restarting");
        KeylessService::canStuck();
    }
}

bool busy() { return g_command.busy(); }

TickType_t wait() { return pdMS_TO_TICKS(g_command.busy() ? 5 : 50); }

void abort() { g_command.abort(); }

bool request(DoorAction action) {
    portENTER_CRITICAL(&g_lock);
    const bool taken = g_enabled && !g_status.busy;
    if (taken) {
        g_status.busy = true;
        g_requested = action;
    }
    portEXIT_CRITICAL(&g_lock);
    return taken;
}

void read(CarState &car, DoorStatus &door) {
    portENTER_CRITICAL(&g_lock);
    car = g_car;
    door = g_status;
    portEXIT_CRITICAL(&g_lock);
}

bool driverGettingOut() { return g_gettingOut; }

} // namespace KeylessCan
