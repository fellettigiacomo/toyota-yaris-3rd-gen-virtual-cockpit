#include "motion.h"

#include "protocol.h"

#include <Arduino.h>
#include <Wire.h>
#include <nrf_gpio.h>

namespace Motion {

namespace {

constexpr uint32_t kPower = NRF_GPIO_PIN_MAP(1, 8);
constexpr uint32_t kSda = NRF_GPIO_PIN_MAP(0, 7);
constexpr uint32_t kScl = NRF_GPIO_PIN_MAP(0, 27);
constexpr uint32_t kInt1 = NRF_GPIO_PIN_MAP(0, 11);

constexpr uint8_t kAddress = 0x6A;

// Registers, from ST's datasheet (DocID030071) and AN5130.
constexpr uint8_t kWhoAmI = 0x0F;  // 0x6A; 0x69 is its predecessor, set up the same way
constexpr uint8_t kCtrl1Xl = 0x10; // accelerometer: rate, full scale
constexpr uint8_t kCtrl2G = 0x11;  // gyroscope
constexpr uint8_t kCtrl3C = 0x12;  // bit 0 reset, 2 address increment, 5 INT1 active low, 6 block update
constexpr uint8_t kCtrl6C = 0x15;  // bit 4: accelerometer in low-power mode
constexpr uint8_t kWakeUpSrc = 0x1B; // bit 3: moved. Reading it lets go of a latched INT1
constexpr uint8_t kTapCfg = 0x58;    // bit 7 interrupts on, bit 0 latched
constexpr uint8_t kWakeUpThs = 0x5B; // in 1/64 of the full scale
constexpr uint8_t kWakeUpDur = 0x5C;
constexpr uint8_t kMd1Cfg = 0x5E; // bit 5: moved, on INT1

constexpr uint8_t kCtrl1Normal = 0x10; // 12.5 Hz, +-2 g
constexpr uint8_t kMd1Normal = 0x20;
constexpr uint8_t kCtrl3Normal = 0x44;
constexpr uint8_t kCtrl3ActiveLow = kCtrl3Normal | 0x20;

// Half the difference between two samples 80 ms apart, with gravity gone by
// itself: 62 mg. Every step does several times that, a table nobody touches a
// thirtieth.
constexpr uint8_t kThreshold = 2; // x 31 mg

bool g_working = false;
bool g_lineWorks = false;
bool g_wire = false; // Wire has been started
int g_failures = 0; // in a row
constexpr int kMaxFailures = 20;

bool write(uint8_t reg, uint8_t value) {
    Wire.beginTransmission(kAddress);
    Wire.write(reg);
    Wire.write(value);
    return Wire.endTransmission() == 0;
}

bool read(uint8_t reg, uint8_t &value) {
    Wire.beginTransmission(kAddress);
    Wire.write(reg);
    if (Wire.endTransmission() != 0) return false;
    if (Wire.requestFrom(kAddress, static_cast<uint8_t>(1)) != 1) return false;
    value = static_cast<uint8_t>(Wire.read());
    return true;
}

bool settingsKept() {
    uint8_t rate = 0, routed = 0;
    return read(kCtrl1Xl, rate) && read(kMd1Cfg, routed) && rate == kCtrl1Normal && routed == kMd1Normal;
}

bool lineHigh() { return nrf_gpio_pin_read(kInt1); }

bool configure() {
    uint8_t who = 0;
    if (!read(kWhoAmI, who) || (who != 0x6A && who != 0x69)) return false;

    if (!write(kCtrl3C, 0x01)) return false; // everything as after power-on
    uint8_t ctrl3 = 1;
    for (int i = 0; i < 20 && (ctrl3 & 1); i++) {
        delay(2);
        if (!read(kCtrl3C, ctrl3)) ctrl3 = 1;
    }
    if (ctrl3 & 1) return false;

    return write(kCtrl3C, kCtrl3Normal) && write(kCtrl2G, 0x00) && write(kCtrl6C, 0x10) &&
           write(kCtrl1Xl, kCtrl1Normal) && write(kWakeUpDur, 0x00) && write(kWakeUpThs, kThreshold) &&
           write(kTapCfg, 0x81);
}

// With nothing routed to it yet, INT1 rests low when it is active high, and high
// when it is active low: seen from here, that is the line working both ways.
bool lineTest() {
    delay(1);
    if (lineHigh()) return false;
    if (!write(kCtrl3C, kCtrl3ActiveLow)) return false;
    delay(1);
    const bool up = lineHigh();
    if (!write(kCtrl3C, kCtrl3Normal)) return false;
    delay(1);
    return up && !lineHigh();
}

} // namespace

uint8_t begin() {
    using Keyless::Info;
    g_working = g_lineWorks = false;
    g_failures = 0;
    // High drive, as Seeed wants it: this pin is all the power the sensor has.
    nrf_gpio_pin_write(kPower, 1);
    nrf_gpio_cfg(kPower, NRF_GPIO_PIN_DIR_OUTPUT, NRF_GPIO_PIN_INPUT_DISCONNECT, NRF_GPIO_PIN_NOPULL,
                 NRF_GPIO_PIN_H0H1, NRF_GPIO_PIN_NOSENSE);
    nrf_gpio_cfg_input(kInt1, NRF_GPIO_PIN_NOPULL);
    // The bus' pull-ups hang from the same pin. A wire that stays low is a sensor
    // without power or a short, and Wire would wait for it for ever.
    nrf_gpio_cfg_input(kSda, NRF_GPIO_PIN_NOPULL);
    nrf_gpio_cfg_input(kScl, NRF_GPIO_PIN_NOPULL);
    delay(50);
    if (!nrf_gpio_pin_read(kSda) || !nrf_gpio_pin_read(kScl)) return Info::kFaultMotionSensor;

    Wire.begin();
    g_wire = true;
    Wire.setClock(400000);
    if (!configure()) return Info::kFaultMotionSensor;
    g_working = true;

    g_lineWorks = lineTest();
    // The first samples after it is switched on count as motion: read them away.
    bool ok = write(kMd1Cfg, kMd1Normal);
    delay(250);
    uint8_t ignored;
    ok = read(kWakeUpSrc, ignored) && ok;
    if (!ok) return Info::kFaultMotionSensor;
    // Without the line it is asked over the bus every time instead (moved()).
    return g_lineWorks ? 0 : Info::kFaultMotionInterrupt;
}

bool moved() {
    if (!g_working || (g_lineWorks && !lineHigh())) return false;
    uint8_t source = 0;
    if (!read(kWakeUpSrc, source)) {
        if (++g_failures >= kMaxFailures) g_working = false;
        return false;
    }
    g_failures = 0;
    return source & 0x08;
}

bool healthy() { return g_working && settingsKept(); }

uint8_t restart() {
    if (g_wire) Wire.end();
    g_wire = false;
    nrf_gpio_pin_write(kPower, 0);
    delay(20);
    return begin();
}

} // namespace Motion
