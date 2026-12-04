// virtual-cockpit: LVGL instrument cluster for the Toyota Yaris Hybrid
// (3rd gen / XP130). FreeRTOS tasks (see include/app_config.h):
//   canRxTask (can_decoder.cpp) - TWAI listen-only RX + DBC decode, core 1
//   lvglTask  (display_driver.cpp) - LVGL rendering, core 0
//   ambient   (lib/ambient) - ESP-NOW link to the WLED ambient LEDs, core 1
//
// Build with `pio run -e demo` (DEMO_FAKE_DATA) to sweep the UI through
// fake values with no TWAI/vehicle connection at all. Normal builds
// (`pio run`) use live CAN.

#include <Arduino.h>
#include <esp_heap_caps.h>
#include "app_config.h"
#include "can_decoder.h"
#include "display_driver.h"
#include "usb_dump.h"
#include "ambient_control.h"
#include "ambient_link.h"

namespace {

void printInternalRam(const char *when) {
    Serial.printf("[main] internal RAM %s: %u B free, largest block %u B, DMA-capable %u B\n", when,
                  static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                  static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
                  static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_DMA)));
}

} // namespace

void setup() {
    Serial.begin(SERIAL_BAUD);
    delay(300); // let USB-CDC/serial monitor attach
    Serial.println("\n[main] virtual-cockpit starting");

#ifdef DEMO_FAKE_DATA
    Serial.println("[main] DEMO_FAKE_DATA build -- no CAN/vehicle connection needed");
#endif

    // Before the LVGL task, which ticks it from AppUi::update().
    AmbientControl::begin();

    UsbDump::begin(); // before CanDecoder, whose RX task feeds it
    CanDecoder::begin();
    DisplayDriver::begin();

    // WiFi takes a large share of internal RAM; the display's DMA chunk
    // buffer has to come from there too, so it is allocated first.
    if (!DisplayDriver::waitBuffersReady(5000)) Serial.println("[main] display buffers not ready after 5 s");
    printInternalRam("before WiFi");
    // ESP-NOW is a radio of its own: the CAN side stays listen-only.
    AmbientLink::begin(AMBIENT_WLED_SSID, CORE_AMBIENT, TASK_PRIO_AMBIENT);
    printInternalRam("with WiFi and display buffers");

    Serial.println("[main] all tasks started");
}

void loop() {
    vTaskDelay(pdMS_TO_TICKS(50));
}
