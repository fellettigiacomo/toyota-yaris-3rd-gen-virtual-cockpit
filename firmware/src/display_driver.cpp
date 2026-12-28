#include "display_driver.h"
#include "backlight.h"
#include "board.h"
#include "board_pins.h"
#include "app_config.h"
#include "can_decoder.h"
#include "imu.h"
#include "parking.h"
#include "ui/app_ui.h"
#include "screen_nav.h"
#include "steering_buttons.h"
#include "touch_nav.h"
#include "g_meter.h"
#include "axs15231b/esp_lcd_axs15231b.h"
#include "ambient_control.h"

#include <Arduino.h>
#include <lvgl.h>
#include <atomic>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_lcd_io_spi.h"
#include "esp_lcd_panel_commands.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"

// Drives the AXS15231B over QSPI via ESP-IDF's esp_lcd component + Waveshare's
// own panel driver (ported verbatim into src/axs15231b/ and src/touch/ from
// their official 09_LVGL_V8_Test/10_LVGL_V9_Test examples), NOT Arduino_GFX.
//
// Why: this panel, in QSPI mode, has no row-seek command -- panel_axs15231b
// _draw_bitmap() deliberately never sends RASET when use_qspi_interface=1.
// Its RAMWR/RAMWRC protocol only supports writing the *entire* frame,
// sequentially, top-to-bottom, every time (RAMWR resets the internal write
// pointer to the top, RAMWRC continues from wherever it currently is).
// Arduino_GFX's generic AXS15231B driver doesn't know this and happily
// issues arbitrary partial-rectangle writes -- exactly what LVGL's default
// partial-refresh flush does -- which desyncs the panel's internal write
// pointer. That is what produced the flicker/split-screen/black-line
// corruption on real hardware (both here and in obd-capture, which used the
// same Arduino_GFX approach).
//
// The fix, matching Waveshare's own official example byte-for-byte:
// `full_refresh=1` (LVGL always hands the flush callback the complete
// frame) and drive the panel in its native 172(w)x640(h) portrait
// orientation, rotating the landscape frame in software while streaming it
// out in fixed-size DMA chunks -- there is no working hardware-rotation path
// for this panel on this board revision (Waveshare's own comment for this:
// "软件实现旋转", "software-implemented rotation").
namespace {

// --- Native (physical) vs logical (LVGL/UI) orientation ---
constexpr int kNativeW = LCD_PANEL_NATIVE_WIDTH;  // 172, physical panel width
constexpr int kNativeH = LCD_PANEL_NATIVE_HEIGHT; // 640, physical panel height
constexpr int kLogicalW = kNativeH; // 640, LVGL/UI landscape width
constexpr int kLogicalH = kNativeW; // 172, LVGL/UI landscape height

constexpr int kChunkRows = 64; // native rows per DMA chunk, matches Waveshare's example
static_assert(kNativeH % kChunkRows == 0, "kNativeH must divide evenly into kChunkRows-sized chunks");
constexpr int kChunkCount = kNativeH / kChunkRows;
constexpr size_t kDmaChunkBytes = static_cast<size_t>(kNativeW) * kChunkRows * sizeof(uint16_t);
constexpr size_t kFullFrameBytes = static_cast<size_t>(kLogicalW) * kLogicalH * sizeof(uint16_t);

esp_lcd_panel_io_handle_t g_panelIo = nullptr;
esp_lcd_panel_handle_t g_panel = nullptr;
SemaphoreHandle_t g_flushSem = nullptr;

uint16_t *g_dmaChunkBuf = nullptr; // small, MALLOC_CAP_DMA, internal RAM

lv_disp_draw_buf_t g_drawBuf;
lv_disp_drv_t g_dispDrv;
lv_color_t *g_buf1 = nullptr;
lv_color_t *g_buf2 = nullptr;

esp_timer_handle_t g_tickTimer = nullptr;
std::atomic<bool> g_buffersReady{false};

// Night dims the backlight. Called once per UI sync, and a fade takes one step
// each time, so the change never jumps.
void backlightFollow(bool night) {
    constexpr float kStep =
        static_cast<float>(BACKLIGHT_PCT_DAY - BACKLIGHT_PCT_NIGHT) * UI_SYNC_INTERVAL_MS / BACKLIGHT_FADE_MS;
    Backlight::fade(night ? BACKLIGHT_PCT_NIGHT : BACKLIGHT_PCT_DAY, kStep);
}

bool IRAM_ATTR onColorTransDone(esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t *, void *) {
    BaseType_t taskWoken = pdFALSE;
    xSemaphoreGiveFromISR(g_flushSem, &taskWoken);
    return taskWoken == pdTRUE;
}

// Fills one DMA chunk (kChunkRows native rows, i.e. kChunkRows landscape
// columns) of the panel's native portrait frame, pixel for pixel the transpose
// Waveshare's example does over the whole frame. The reads run along landscape
// rows on purpose: the frame is in PSRAM behind a 32 KB, 8-way, 32 B-line
// cache, and walking it a column at a time (1280 B stride) lands every read
// in the same 16 sets, so each one is a cache miss.
void rotateChunk(const uint16_t *landscape, int chunk, uint16_t *native) {
    const int col0 = chunk * kChunkRows;
    for (int i = 0; i < kNativeW; i++) {
        const uint16_t *src = landscape + kLogicalW * (kLogicalH - 1 - i) + col0;
        uint16_t *dst = native + i;
        for (int k = 0; k < kChunkRows; k++) {
            dst[k * kNativeW] = src[k];
        }
    }
}

void dispFlush(lv_disp_drv_t *disp, const lv_area_t *area, lv_color_t *color_p) {
    // full_refresh=1 guarantees area always covers the whole screen and
    // color_p always holds the complete current frame.
    (void)area;
    const uint16_t *frame = reinterpret_cast<const uint16_t *>(color_p);

    xSemaphoreGive(g_flushSem); // prime the first iteration
    for (int i = 0; i < kChunkCount; i++) {
        xSemaphoreTake(g_flushSem, portMAX_DELAY);
        rotateChunk(frame, i, g_dmaChunkBuf);
        esp_lcd_panel_draw_bitmap(g_panel, 0, i * kChunkRows, kNativeW, (i + 1) * kChunkRows, g_dmaChunkBuf);
    }
    xSemaphoreTake(g_flushSem, portMAX_DELAY); // wait for the last chunk to finish
    lv_disp_flush_ready(disp);
}

void IRAM_ATTR onLvglTick(void *) {
    lv_tick_inc(LVGL_TICK_PERIOD_MS);
}

// Writes an all-black frame into the panel's GRAM. Called while the panel is
// still DISPOFF: after power-up its GRAM holds random leftovers, which would
// otherwise show up as a screen of coloured noise between DISPON and LVGL's
// first flush (a few hundred ms later, after the whole UI is built).
void clearPanelRam() {
    uint16_t *black = static_cast<uint16_t *>(heap_caps_calloc(1, kDmaChunkBytes, MALLOC_CAP_DMA));
    if (black == nullptr) return; // only cosmetic -- carry on without it
    xSemaphoreGive(g_flushSem); // prime the first iteration, as in dispFlush()
    for (int i = 0; i < kChunkCount; i++) {
        xSemaphoreTake(g_flushSem, portMAX_DELAY);
        esp_lcd_panel_draw_bitmap(g_panel, 0, i * kChunkRows, kNativeW, (i + 1) * kChunkRows, black);
    }
    xSemaphoreTake(g_flushSem, portMAX_DELAY); // last chunk done before the buffer goes
    heap_caps_free(black);
}

void resetPanel() {
    const int pin = Board::panelResetPin();
    if (pin >= 0) {
        // The V1's own reset pulse, as in Waveshare's example.
        pinMode(pin, OUTPUT);
        digitalWrite(pin, HIGH);
        vTaskDelay(pdMS_TO_TICKS(30));
        digitalWrite(pin, LOW);
        vTaskDelay(pdMS_TO_TICKS(250));
        digitalWrite(pin, HIGH);
        vTaskDelay(pdMS_TO_TICKS(30));
    } else if (Parking::wasParked()) {
        // The V2 has no line to pulse. At power-up the panel comes out of its
        // own reset; out of parking mode it has been asleep all along, and
        // with permanent power this is the only reset it ever gets.
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_lcd_panel_reset(g_panel));
    }
}

void initPanel() {
    // Created here rather than in initLvgl(): clearPanelRam() below already
    // waits on it, through the same on_color_trans_done callback.
    g_flushSem = xSemaphoreCreateBinary();

    spi_bus_config_t busConf = {};
    busConf.data0_io_num = PIN_LCD_QSPI_D0;
    busConf.data1_io_num = PIN_LCD_QSPI_D1;
    busConf.sclk_io_num = PIN_LCD_QSPI_SCK;
    busConf.data2_io_num = PIN_LCD_QSPI_D2;
    busConf.data3_io_num = PIN_LCD_QSPI_D3;
    busConf.max_transfer_sz = kDmaChunkBytes;
    ESP_ERROR_CHECK(spi_bus_initialize(SPI3_HOST, &busConf, SPI_DMA_CH_AUTO));

    esp_lcd_panel_io_spi_config_t ioConf = {};
    ioConf.cs_gpio_num = PIN_LCD_QSPI_CS;
    ioConf.dc_gpio_num = -1;
    ioConf.spi_mode = 3;
    ioConf.pclk_hz = 40 * 1000 * 1000;
    ioConf.trans_queue_depth = 10;
    ioConf.on_color_trans_done = onColorTransDone;
    ioConf.lcd_cmd_bits = 32;
    ioConf.lcd_param_bits = 8;
    ioConf.flags.quad_mode = true;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(SPI3_HOST, &ioConf, &g_panelIo));

    // Minimal init sequence -- matches Waveshare's own working example
    // (09_LVGL_V8_Test.ino / 10_LVGL_V9_Test.ino), which overrides the
    // driver's elaborate default gamma/timing table with just these two
    // commands. This board/panel apparently doesn't need the rest at boot.
    // DISPON is deliberately not in here: it is sent at the end of
    // initPanel(), once clearPanelRam() has blanked the GRAM.
    static const axs15231b_lcd_init_cmd_t kInitCmds[] = {
        {0x11, (uint8_t[]){0x00}, 0, 100}, // SLPOUT
    };
    axs15231b_vendor_config_t vendorConf = {};
    vendorConf.init_cmds = kInitCmds;
    vendorConf.init_cmds_size = sizeof(kInitCmds) / sizeof(kInitCmds[0]);
    vendorConf.flags.use_qspi_interface = 1;

    esp_lcd_panel_dev_config_t panelConf = {};
    panelConf.reset_gpio_num = -1; // no pin for the driver's own reset: see resetPanel()
    panelConf.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
    panelConf.bits_per_pixel = 16;
    panelConf.vendor_config = &vendorConf;
    ESP_ERROR_CHECK(esp_lcd_new_panel_axs15231b(g_panelIo, &panelConf, &g_panel));

    resetPanel();
    ESP_ERROR_CHECK(esp_lcd_panel_init(g_panel));

    clearPanelRam();
    // DISPON. Note the inverted argument: Waveshare's driver registers its
    // panel_axs15231b_disp_off(panel, bool off) as the disp_on_off hook, so
    // `false` here means "not off", i.e. on.
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(g_panel, false));
    vTaskDelay(pdMS_TO_TICKS(20));
}

void initLvgl() {

    g_dmaChunkBuf = static_cast<uint16_t *>(heap_caps_malloc(kDmaChunkBytes, MALLOC_CAP_DMA));
    g_buf1 = static_cast<lv_color_t *>(heap_caps_malloc(kFullFrameBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    g_buf2 = static_cast<lv_color_t *>(heap_caps_malloc(kFullFrameBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (g_dmaChunkBuf == nullptr || g_buf1 == nullptr || g_buf2 == nullptr) {
        Serial.println("[display_driver] FATAL: display buffer allocation failed");
        while (true) {
            delay(1000);
        }
    }

    lv_init();
    lv_disp_draw_buf_init(&g_drawBuf, g_buf1, g_buf2, static_cast<uint32_t>(kLogicalW) * kLogicalH);

    lv_disp_drv_init(&g_dispDrv);
    g_dispDrv.hor_res = kLogicalW;
    g_dispDrv.ver_res = kLogicalH;
    g_dispDrv.flush_cb = dispFlush;
    g_dispDrv.draw_buf = &g_drawBuf;
    g_dispDrv.full_refresh = 1; // mandatory -- see the file header comment
    lv_disp_drv_register(&g_dispDrv);

    const esp_timer_create_args_t tickArgs = {
        .callback = &onLvglTick,
        .arg = nullptr,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "lv_tick",
        .skip_unhandled_events = true,
    };
    ESP_ERROR_CHECK(esp_timer_create(&tickArgs, &g_tickTimer));
    ESP_ERROR_CHECK(esp_timer_start_periodic(g_tickTimer, LVGL_TICK_PERIOD_MS * 1000));
}

// The screen fades out on whatever it was showing, the panel and the IMU go to
// sleep, and the board restarts into parking mode.
[[noreturn]] void park() {
    constexpr uint32_t kStepMs = 20;
    while (!Backlight::fade(0.0f, 100.0f * kStepMs / PARKING_FADE_MS)) vTaskDelay(pdMS_TO_TICKS(kStepMs));
    esp_lcd_panel_disp_on_off(g_panel, true); // DISPOFF: inverted, see initPanel()
    // The vendored driver has no call for this one: its own commands go out
    // the same way, opcode 0x02 and the command in the middle byte.
    esp_lcd_panel_io_tx_param(g_panelIo, (0x02 << 24) | (LCD_CMD_SLPIN << 8), nullptr, 0);
    Imu::sleep();
    Parking::enter();
}

void lvglTask(void *) {
    initPanel();
    initLvgl();
    g_buffersReady = true; // setup() starts WiFi only now: see main.cpp
    ScreenNav::begin();
    SteeringButtons::begin();
    TouchNav::begin(); // after initPanel(): touch die shares the panel's reset line
    GMeter::begin();   // brings up the IMU; from this task only, so the sensor bus has one owner
    AppUi::build();
    Backlight::set(BACKLIGHT_PCT_DAY); // already on, but for a start out of parking mode

    uint32_t lastSyncMs = 0;
    for (;;) {
        uint32_t idleMs = lv_timer_handler();

        uint32_t nowMs = millis();
        if (nowMs - lastSyncMs >= UI_SYNC_INTERVAL_MS) {
            lastSyncMs = nowMs;
            VehicleState state = CanDecoder::getSnapshot();
            AppUi::update(state);
            if (AppUi::parkingDue()) park();
            backlightFollow(AmbientControl::night());
        }

        // Sleep only until LVGL's next timer is due, so a long frame is not
        // followed by a fixed pause; at least one tick, so the idle task (and
        // the task watchdog it feeds) gets to run.
        if (idleMs < 1) idleMs = 1;
        if (idleMs > LVGL_TASK_DELAY_MS) idleMs = LVGL_TASK_DELAY_MS;
        vTaskDelay(pdMS_TO_TICKS(idleMs));
    }
}

} // namespace

namespace DisplayDriver {

void begin() {
    xTaskCreatePinnedToCore(lvglTask, "lvgl", STACK_SIZE_LVGL, nullptr,
                             TASK_PRIO_LVGL, nullptr, CORE_LVGL);
}

bool waitBuffersReady(uint32_t timeoutMs) {
    uint32_t start = millis();
    while (!g_buffersReady) {
        if (millis() - start >= timeoutMs) return false;
        delay(10);
    }
    return true;
}

} // namespace DisplayDriver
