#include "parking.h"
#include "app_config.h"
#include "board_pins.h"
#include "can_bus.h"
#include "keyless_can.h"
#include "keyless_service.h"
#include "restart.h"
#include "usb_dump.h"

#include <Arduino.h>
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "driver/twai.h"
#include "esp_sleep.h"
#include "esp_system.h"

namespace Parking {

namespace {

// Set while the panel sleeps, which outlasts any restart but a power-up. A
// power-up fills it with whatever, hence a number rather than a flag.
constexpr uint32_t kAsleep = 0x534C4550; // "SLEP"
RTC_NOINIT_ATTR uint32_t g_panel;

bool g_wasParked = false;

// 0x0B4 frames, each within kCarGapMs of the last, that make the car on.
constexpr int kCarFrames = 3;
constexpr uint32_t kCarGapMs = 500;

constexpr uint32_t kButtonDebounceMs = 30;
constexpr uint32_t kButtonReleaseMs = 3000;

// Lines with nothing driving them while the cockpit is not running. The panel
// must not take noise for commands, nor the car's bus a low on TX.
constexpr int kIdleHigh[] = {PIN_LCD_QSPI_CS, PIN_LCD_QSPI_SCK, PIN_LCD_QSPI_D0,
                             PIN_LCD_QSPI_D1, PIN_LCD_QSPI_D2,  PIN_LCD_QSPI_D3,
                             PIN_TWAI_TX,     PIN_TWAI_RX,      PIN_BOOT_BUTTON};

bool buttonDown() { return digitalRead(PIN_BOOT_BUTTON) == LOW; }

// The cockpit is about to start and would take a button still down for a press.
void waitButtonReleased() {
    const uint32_t t0 = millis();
    while (buttonDown() && millis() - t0 < kButtonReleaseMs) delay(10);
}

[[noreturn]] void deepSleep() {
    Serial.println("[parking] the bus is asleep: deep sleep until it wakes up, or BOOT");
    Serial.flush();
    CanBus::stop();
    // The normal pull-ups go with the rest of the chip; the RTC's stay, as long
    // as its peripherals do.
    for (int pin : kIdleHigh) {
        const gpio_num_t gpio = static_cast<gpio_num_t>(pin);
        rtc_gpio_init(gpio);
        rtc_gpio_set_direction(gpio, RTC_GPIO_MODE_INPUT_ONLY);
        rtc_gpio_pulldown_dis(gpio);
        rtc_gpio_pullup_en(gpio);
    }
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
    // The transceiver's output is high while the bus is idle, and low in every message.
    esp_sleep_enable_ext1_wakeup_io((1ULL << PIN_TWAI_RX) | (1ULL << PIN_BOOT_BUTTON), ESP_EXT1_WAKEUP_ANY_LOW);
    esp_deep_sleep_start();
}

using Keyless::StopReason;

// A press may be out on the bus: its release goes out before anything else.
void letGo() {
    KeylessCan::abort();
    while (KeylessCan::busy()) { // for 7 s at most, see DoorCommand
        twai_message_t msg;
        if (twai_receive(&msg, KeylessCan::wait()) == ESP_OK) KeylessCan::onFrame(msg);
        uint32_t alerts = 0;
        twai_read_alerts(&alerts, 0);
        KeylessCan::tick(alerts);
        KeylessService::alive();
    }
}

// Returns once the car is on, or BOOT is pressed. Searching for the key as well
// (KeylessService::Role::Parked), the board never sleeps, and this may also
// return because the search is over.
StopReason listen(bool searching) {
    CanBus::start();
    StopReason why;
    uint32_t awakeMs = millis(); // the last sign of life: the bus, or a computer on the USB port
    uint32_t carMs = 0;
    int carFrames = 0;
    for (;;) {
        twai_message_t msg;
        const bool received = twai_receive(&msg, KeylessCan::wait()) == ESP_OK;
        const uint32_t now = millis();
        if (searching) {
            if (received) KeylessCan::onFrame(msg);
            uint32_t alerts = 0;
            twai_read_alerts(&alerts, 0);
            KeylessCan::tick(alerts);
            KeylessService::alive();
            if (!KeylessCan::busy() && KeylessService::searchOver()) {
                why = KeylessService::searchFailed() ? StopReason::Failed : StopReason::ParkLimit;
                break;
            }
        }
        if (received && !msg.extd && !msg.rtr && msg.identifier == CAN_ID_CAR_ON) {
            carFrames = now - carMs <= kCarGapMs ? carFrames + 1 : 1;
            carMs = now;
            if (carFrames >= kCarFrames) {
                Serial.println("[parking] car on");
                why = StopReason::CarOn;
                break;
            }
        }
        if (buttonDown()) {
            delay(kButtonDebounceMs);
            if (buttonDown()) {
                Serial.println("[parking] BOOT pressed");
                if (searching) letGo(); // before waiting for a finger
                waitButtonReleased();
                why = StopReason::Button;
                break;
            }
        }
        // Low with nothing received is a bus (or a transceiver) in trouble; going
        // to sleep on it would wake up again at once.
        if (received || digitalRead(PIN_TWAI_RX) == LOW || UsbDump::hostPresent()) awakeMs = now;
        if (!searching && now - awakeMs >= PARKING_BUS_QUIET_MS) deepSleep();
    }
    if (searching) letGo();
    CanBus::stop();
    return why;
}

// The cockpit starts now, and wakes the panel up.
bool ready() {
    g_panel = 0;
    return g_wasParked;
}

} // namespace

bool begin() {
    const bool fromSleep = esp_reset_reason() == ESP_RST_DEEPSLEEP;
    const bool entering = Restart::reason() == Restart::For::Parking;
    // Whatever restarts the board while it is parked, a crash included, the
    // panel needs waking up: only a power-up does that by itself.
    g_wasParked = esp_reset_reason() != ESP_RST_POWERON && g_panel == kAsleep;
    if (!fromSleep && !entering) return ready();

    if (fromSleep) {
        // The pins are still the RTC's: hand them back, or nothing on them works.
        for (int pin : kIdleHigh) {
            rtc_gpio_pullup_dis(static_cast<gpio_num_t>(pin));
            rtc_gpio_deinit(static_cast<gpio_num_t>(pin));
        }
    }
    for (int pin : kIdleHigh) pinMode(pin, INPUT_PULLUP);

    // A short press is over before the chip is up: the wake-up remembers it.
    if (fromSleep && (esp_sleep_get_ext1_wakeup_status() & (1ULL << PIN_BOOT_BUTTON))) {
        Serial.println("[parking] woken up with BOOT");
        waitButtonReleased();
        return ready();
    }

    const bool searching = KeylessService::role() == KeylessService::Role::Parked;
    Serial.printf("[parking] %s: listening to the CAN bus%s\n", fromSleep ? "the bus woke up" : "parked",
                  searching ? ", and for the key" : "");
    const uint32_t cpuMhz = getCpuFrequencyMhz();
    setCpuFrequencyMhz(PARKING_CPU_MHZ); // before Bluetooth starts, which takes the clocks as it finds them
    if (searching) KeylessService::startSearch();
    const StopReason why = listen(searching);
    if (why == StopReason::CarOn) KeylessService::carIsOn();
    if (searching) {
        // Bluetooth holds on to RAM the cockpit needs, and only a restart gets
        // it back. The next start is told what this one was.
        KeylessService::stop(why);
        const bool stay = why == StopReason::Failed || why == StopReason::ParkLimit;
        Restart::into(stay ? Restart::For::Parking : Restart::For::Cockpit);
    }
    setCpuFrequencyMhz(cpuMhz);
    return ready();
}

bool wasParked() { return g_wasParked; }

[[noreturn]] void enter(bool carHeard) {
    Serial.println("[parking] restarting into parking mode");
    // Off the CAN controller, and pulled up, while the board restarts under it.
    gpio_reset_pin(static_cast<gpio_num_t>(PIN_TWAI_TX));
    g_panel = kAsleep;
    KeylessService::parking(carHeard);
    Restart::into(Restart::For::Parking);
}

} // namespace Parking
