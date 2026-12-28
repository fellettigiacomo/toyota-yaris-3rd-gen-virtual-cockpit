#include "board.h"
#include "board_pins.h"

#include <Arduino.h>
#include <Wire.h>

namespace Board {

namespace {

// --- TCA9554 registers, one bit per pin ---
constexpr uint8_t kRegInput = 0x00; // reading it also releases the interrupt line
constexpr uint8_t kRegOutput = 0x01;
constexpr uint8_t kRegConfig = 0x03; // 1 = input, how every pin starts

constexpr int kDetectTries = 50; // 1 ms apart

bool g_isV2 = true; // what this project's own board is

bool readReg(uint8_t reg, uint8_t &value) {
    Wire1.beginTransmission(I2C_ADDR_EXPANDER_TCA9554);
    Wire1.write(reg);
    if (Wire1.endTransmission(false) != 0) return false;
    if (Wire1.requestFrom(static_cast<int>(I2C_ADDR_EXPANDER_TCA9554), 1) != 1) return false;
    value = static_cast<uint8_t>(Wire1.read());
    return true;
}

bool writeReg(uint8_t reg, uint8_t value) {
    Wire1.beginTransmission(I2C_ADDR_EXPANDER_TCA9554);
    Wire1.write(reg);
    Wire1.write(value);
    return Wire1.endTransmission() == 0;
}

// The two versions have the same two lines swapped between the same two pins,
// and at rest they look nothing alike: the expander's interrupt is pulled up to
// 3V3 (10k), the backlight's dimming line sits near 0 V, on the LED driver's
// feedback. So whichever pin reads high is the interrupt. No internal pulls:
// they would blur exactly that.
void detect() {
    pinMode(PIN_V1_LCD_BACKLIGHT, INPUT);
    pinMode(PIN_V2_LCD_BACKLIGHT, INPUT);
    delay(20); // a dimming line driven up to the restart goes down slowly (39k and 100 nF)
    for (int i = 0; i < kDetectTries; i++) {
        // An input that changed holds the interrupt low until it is read.
        uint8_t inputs;
        readReg(kRegInput, inputs);
        delay(1);
        const bool v1Pin = digitalRead(PIN_V1_LCD_BACKLIGHT) == HIGH;
        const bool v2Pin = digitalRead(PIN_V2_LCD_BACKLIGHT) == HIGH;
        if (v1Pin != v2Pin) {
            g_isV2 = v1Pin;
            Serial.printf("[board] Waveshare 3.49 %s\n", g_isV2 ? "V2 (Rev1.1)" : "V1");
            return;
        }
    }
    Serial.println("[board] cannot tell the board's version: taking it for a V2");
}

} // namespace

void begin() {
    Wire1.begin(PIN_SENSOR_I2C_SDA, PIN_SENSOR_I2C_SCL);
    Wire1.setClock(400000);
    detect();
    // On the V2 the panel drives this pin (TE), so nothing here may. A build
    // that took it for the reset leaves it driven, and a restart does not
    // change that.
    if (g_isV2) pinMode(PIN_V1_LCD_RESET, INPUT);
}

int backlightPin() { return g_isV2 ? PIN_V2_LCD_BACKLIGHT : PIN_V1_LCD_BACKLIGHT; }

int panelResetPin() { return g_isV2 ? -1 : PIN_V1_LCD_RESET; }

bool backlightPower(bool on) {
    constexpr uint8_t kMask = 1 << EXIO_BACKLIGHT_EN;
    // Worth insisting: out of parking mode, a miss here is a dark screen.
    for (int attempt = 0; attempt < 10; attempt++) {
        uint8_t output, config;
        // The level first, then the direction, so the line never glitches.
        if (readReg(kRegOutput, output) && readReg(kRegConfig, config) &&
            writeReg(kRegOutput, static_cast<uint8_t>(on ? output | kMask : output & ~kMask)) &&
            writeReg(kRegConfig, static_cast<uint8_t>(config & ~kMask))) {
            return true;
        }
        delay(5);
    }
    Serial.println("[board] the I/O expander does not answer: backlight power left as it is");
    return false;
}

} // namespace Board
