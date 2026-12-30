// virtual-cockpit: LVGL instrument cluster for the Toyota Yaris Hybrid
// (3rd gen / XP130). FreeRTOS tasks (see include/app_config.h):
//   canRxTask (can_decoder.cpp) - TWAI listen-only RX + DBC decode, core 1
//   lvglTask  (display_driver.cpp) - LVGL rendering, core 0
//   ambient   (lib/ambient) - ESP-NOW link to the WLED ambient LEDs, core 1
//   maint     (maintenance.cpp) - OTA updates and the settings page, core 1,
//             idle until maintenance mode is opened
//   keyless   (keyless_service.cpp) - Bluetooth to the key, core 0; only in a
//             start with Bluetooth: the key's guided procedure, or parked
// None of the others exist while the board is parked, the car being off: setup()
// then stops at Parking::begin() (parking.h).
//
// Build with `pio run -e demo` (DEMO_FAKE_DATA) to sweep the UI through
// fake values with no TWAI/vehicle connection at all. Normal builds
// (`pio run`) use live CAN.

#include <Arduino.h>
#include "app_config.h"
#include "board.h"
#include "can_decoder.h"
#include "display_driver.h"
#include "keyless_service.h"
#include "parking.h"
#include "usb_dump.h"
#include "ambient_control.h"
#include "ambient_link.h"
#include "maintenance.h"
#include "profiles.h"

void setup() {
    Serial.begin(SERIAL_BAUD);
    KeylessService::begin(); // before anything can wait: a door press may be left to release
    const bool fromParking = Parking::begin(); // parked: returns when the car is on
    if (!fromParking) delay(300); // let USB-CDC/serial monitor attach
    Serial.println("\n[main] virtual-cockpit starting");

#ifdef DEMO_FAKE_DATA
    Serial.println("[main] DEMO_FAKE_DATA build -- no CAN/vehicle connection needed");
#endif

    Board::begin(); // before the display and the IMU, both started by the LVGL task
    // Before the LVGL task, which ticks it from AppUi::update().
    AmbientControl::begin(fromParking);
    // Before the LVGL task too: AppUi asks it at once whether to reopen, and
    // puts the active profile in place on its first update.
    Maintenance::begin();
    Profiles::begin();

    // The key's guided procedure needs the RAM of what it can do without.
    const bool keySetup = KeylessService::role() == KeylessService::Role::Guided;
    if (!keySetup) UsbDump::begin(); // before CanDecoder, whose RX task feeds it
    CanDecoder::begin();
    DisplayDriver::begin();

    // WiFi takes a large share of internal RAM; the display's DMA chunk
    // buffer has to come from there too, so it is allocated first.
    if (!DisplayDriver::waitBuffersReady(5000)) Serial.println("[main] display buffers not ready after 5 s");
    // ESP-NOW is a radio of its own: the CAN side stays listen-only. It keeps
    // the antenna to itself, which Bluetooth does not stand.
    if (!keySetup) {
        AmbientLink::begin(Maintenance::wledSsid(), CORE_AMBIENT, TASK_PRIO_AMBIENT); // as saved on the page
    }

    Serial.println("[main] all tasks started");
}

void loop() {
    vTaskDelay(pdMS_TO_TICKS(50));
}
