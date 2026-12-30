#include "variant.h"

#include "nrf.h"
#include "wiring_constants.h"
#include "wiring_digital.h"

const uint32_t g_ADigitalPinMap[] = {
    2,  // D0  P0.02
    3,  // D1  P0.03
    28, // D2  P0.28
    29, // D3  P0.29
    4,  // D4  P0.04
    5,  // D5  P0.05
    43, // D6  P1.11
    44, // D7  P1.12
    45, // D8  P1.13
    46, // D9  P1.14
    47, // D10 P1.15
    26, // D11 P0.26 LED, red
    6,  // D12 P0.06 LED, blue
    30, // D13 P0.30 LED, green
    14, // D14 P0.14 battery voltage on P0.31, low = on
    40, // D15 P1.08 the motion sensor's power
    27, // D16 P0.27 ... SCL
    7,  // D17 P0.07 ... SDA
    11, // D18 P0.11 ... INT1
    42, // D19 P1.10 the microphone's power
    32, // D20 P1.00 ... clock
    16, // D21 P0.16 ... data
    13, // D22 P0.13 charge current, low = 100 mA instead of 50
    17, // D23 P0.17 low while charging
    21, // D24 P0.21 flash chip, SCK
    25, // D25 P0.25 ... CS
    20, // D26 P0.20 ... IO0
    24, // D27 P0.24 ... IO1
    22, // D28 P0.22 ... IO2
    23, // D29 P0.23 ... IO3
    9,  // D30 P0.09 NFC1
    10, // D31 P0.10 NFC2
    31, // D32 P0.31 battery voltage / 2.96
};

// The first thing that runs, right after the core has set every output's level
// high (init() in wiring.c): hence the level first, the direction after.
void initVariant() {
    // Low for good: high, or left alone, the battery's full voltage comes to
    // P0.31 while it charges, which is more than that pin takes.
    NRF_P0->OUTCLR = 1ul << 14;
    NRF_P0->PIN_CNF[14] = GPIO_PIN_CNF_DIR_Output << GPIO_PIN_CNF_DIR_Pos;
    // The microphone off.
    NRF_P1->OUTCLR = 1ul << 10;
    NRF_P1->PIN_CNF[10] = GPIO_PIN_CNF_DIR_Output << GPIO_PIN_CNF_DIR_Pos;
    // Everything else stays an input, disconnected, as after a reset: LEDs off,
    // 50 mA of charge.
}
