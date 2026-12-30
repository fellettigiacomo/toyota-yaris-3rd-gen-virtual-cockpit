#pragma once

// Seeed XIAO nRF52840 Sense, as this firmware uses it: the pins from Seeed's
// page (https://wiki.seeedstudio.com/XIAO_BLE/) and Zephyr's board files.

#define VARIANT_MCK (64000000ul)

#define USE_LFXO // the board has the 32.768 kHz crystal

#include "WVariant.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PINS_COUNT (33)
#define NUM_DIGITAL_PINS (33)
#define NUM_ANALOG_INPUTS (8)
#define NUM_ANALOG_OUTPUTS (0)

// The three LEDs in one, low = on. The core wants an LED_BUILTIN, which it
// flashes when it writes to flash, and an LED_BLUE.
#define PIN_LED1 (11)
#define PIN_LED2 (12)
#define LED_BUILTIN (12)
#define LED_CONN (12)
#define LED_RED (11)
#define LED_BLUE (12)
#define LED_GREEN (13)
#define LED_STATE_ON (0)

#define PIN_A0 (0)
#define PIN_A1 (1)
#define PIN_A2 (2)
#define PIN_A3 (3)
#define PIN_A4 (4)
#define PIN_A5 (5)
#define PIN_VBAT (32)
#define PIN_A7 (32)
#define ADC_RESOLUTION 12

#define PIN_NFC1 (30)
#define PIN_NFC2 (31)

#define PIN_SERIAL1_RX (7)
#define PIN_SERIAL1_TX (6)

#define SPI_INTERFACES_COUNT 1
#define PIN_SPI_MISO (9)
#define PIN_SPI_MOSI (10)
#define PIN_SPI_SCK (8)

// Not the pins on the edge: the ones to the motion sensor.
#define WIRE_INTERFACES_COUNT 1
#define PIN_WIRE_SDA (17)
#define PIN_WIRE_SCL (16)

#ifdef __cplusplus
}
#endif
