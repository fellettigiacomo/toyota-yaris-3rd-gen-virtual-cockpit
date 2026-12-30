#include "board.h"

#include <Arduino.h>
#include <nrf_gpio.h>
#include <nrf_soc.h>

namespace Board {

namespace {

constexpr uint32_t kLedRed = NRF_GPIO_PIN_MAP(0, 26);
constexpr uint32_t kLedGreen = NRF_GPIO_PIN_MAP(0, 30);

constexpr uint32_t kFlashSck = NRF_GPIO_PIN_MAP(0, 21);
constexpr uint32_t kFlashCs = NRF_GPIO_PIN_MAP(0, 25);
constexpr uint32_t kFlashIo0 = NRF_GPIO_PIN_MAP(0, 20);
constexpr uint32_t kFlashIo1 = NRF_GPIO_PIN_MAP(0, 24);
constexpr uint32_t kFlashIo2 = NRF_GPIO_PIN_MAP(0, 22); // write protect
constexpr uint32_t kFlashIo3 = NRF_GPIO_PIN_MAP(0, 23); // hold

void output(uint32_t pin, bool high) {
    nrf_gpio_pin_write(pin, high); // the level first: no glitch
    nrf_gpio_cfg_output(pin);
}

// The 2 MB flash chip is not used and draws some 15 uA waiting to be. Its deep
// power-down command, by hand: one byte on one wire, clocked on the rising edge.
// Then its inputs are held where they are, floating they would draw current.
void flashChipToSleep() {
    output(kFlashCs, true);
    output(kFlashSck, false);
    output(kFlashIo0, false);
    output(kFlashIo2, true);
    output(kFlashIo3, true);
    nrf_gpio_cfg_input(kFlashIo1, NRF_GPIO_PIN_PULLDOWN);
    delay(2); // it takes no commands right after power-on

    constexpr uint8_t kDeepPowerDown = 0xB9;
    nrf_gpio_pin_write(kFlashCs, 0);
    delayMicroseconds(1);
    for (int bit = 7; bit >= 0; bit--) {
        nrf_gpio_pin_write(kFlashIo0, kDeepPowerDown >> bit & 1);
        delayMicroseconds(1);
        nrf_gpio_pin_write(kFlashSck, 1);
        delayMicroseconds(1);
        nrf_gpio_pin_write(kFlashSck, 0);
    }
    delayMicroseconds(1);
    nrf_gpio_pin_write(kFlashCs, 1);
    nrf_gpio_pin_write(kFlashIo0, 0);
}

} // namespace

void begin() {
    flashChipToSleep();

    analogReadResolution(12);
    analogReference(AR_INTERNAL_2_4);
    analogSampleTime(40); // the divider is 340 kOhm: as long as there is
    analogOversampling(16);
}

void useDcDc() { sd_power_dcdc_mode_set(NRF_POWER_DCDC_ENABLE); }

void led(Keyless::Led led) {
    static Keyless::Led shown = Keyless::Led::Done;
    if (led == shown) return;
    shown = led;
    if (led == Keyless::Led::Done) { // for good: as after a reset
        nrf_gpio_cfg_default(kLedRed);
        nrf_gpio_cfg_default(kLedGreen);
        return;
    }
    output(kLedRed, led != Keyless::Led::Red); // low = on
    output(kLedGreen, led != Keyless::Led::Green);
}

uint16_t batteryMv() {
    // P0.31 has the battery's voltage through 1 MOhm over 510 kOhm.
    return static_cast<uint16_t>(analogRead(PIN_VBAT) * 2400u / 4096u * 1510u / 510u);
}

bool onUsbPower() {
    uint32_t status = 0;
    if (sd_power_usbregstatus_get(&status) != NRF_SUCCESS) return false;
    return status & POWER_USBREGSTATUS_VBUSDETECT_Msk;
}

void startWatchdog() {
    if (NRF_WDT->RUNSTATUS) return; // still on from before a reset that leaves it alone
    NRF_WDT->CONFIG = WDT_CONFIG_SLEEP_Run << WDT_CONFIG_SLEEP_Pos | WDT_CONFIG_HALT_Pause << WDT_CONFIG_HALT_Pos;
    NRF_WDT->CRV = 8 * 32768 - 1;
    NRF_WDT->RREN = WDT_RREN_RR0_Msk;
    NRF_WDT->TASKS_START = 1;
}

void feedWatchdog() { NRF_WDT->RR[0] = WDT_RR_RR_Reload; }

} // namespace Board
