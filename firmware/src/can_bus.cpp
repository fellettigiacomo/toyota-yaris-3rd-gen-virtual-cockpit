#include "can_bus.h"
#include "app_config.h"
#include "board_pins.h"

#include <Arduino.h>
#include "driver/gpio.h"
#include "driver/twai.h"

namespace CanBus {

namespace {

bool g_running = false;
uint32_t g_alerts = 0;

bool install(bool transmit) {
    twai_general_config_t g_config = TWAI_GENERAL_CONFIG_DEFAULT(
        (gpio_num_t)PIN_TWAI_TX, (gpio_num_t)PIN_TWAI_RX, transmit ? TWAI_MODE_NORMAL : TWAI_MODE_LISTEN_ONLY);
    g_config.rx_queue_len = TWAI_DRIVER_RX_QUEUE_LEN;
    g_config.tx_queue_len = transmit ? 1 : TWAI_DRIVER_TX_QUEUE_LEN;
    g_config.alerts_enabled = g_alerts;
    if (transmit) g_config.alerts_enabled |= TWAI_ALERT_TX_SUCCESS | TWAI_ALERT_BUS_OFF;

    twai_timing_config_t t_config = TWAI_TIMING_CONFIG_500KBITS();
    static_assert(CAN_BITRATE_BPS == 500000,
                  "t_config above is hardcoded for 500kbps -- update if CAN_BITRATE_BPS changes");
    twai_filter_config_t f_config = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    if (twai_driver_install(&g_config, &t_config, &f_config) != ESP_OK) return false;
    if (twai_start() != ESP_OK) {
        twai_driver_uninstall();
        return false;
    }
    g_running = true;
    return true;
}

} // namespace

void start(uint32_t alerts) {
    g_alerts = alerts;
    ESP_ERROR_CHECK(install(false) ? ESP_OK : ESP_FAIL);
    Serial.println("[can_bus] TWAI started: 500kbps, LISTEN_ONLY, accept-all filter");
}

bool transmit(bool on) {
    stop();
    return install(on);
}

void stop() {
    if (!g_running) return;
    g_running = false;
    twai_stop(); // fails after a bus-off, when uninstalling is all it takes
    // Off the controller, and pulled up, before the controller goes: the
    // transceiver puts a low here on the car's bus for as long as it lasts.
    gpio_reset_pin((gpio_num_t)PIN_TWAI_TX);
    twai_driver_uninstall();
}

} // namespace CanBus
