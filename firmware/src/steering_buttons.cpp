#include "steering_buttons.h"
#include "app_config.h"
#include "board_pins.h"

#include <Arduino.h>
#include <driver/gpio.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

namespace SteeringButtons {

namespace {

enum class Button : uint8_t { None, Mode, HookUp, HookDown };

constexpr int kAdcSamples = 8;
// Halfway between neighbouring levels (see steering_buttons.h), checked on
// the car: MODE ~90-117, Off Hook ~223-257, On Hook ~468-474, idle ~2906.
constexpr uint32_t kModeMaxMv = 160;
constexpr uint32_t kHookUpMaxMv = 350;
constexpr uint32_t kHookDownMaxMv = 1700;
constexpr int kStableSamples = 3;        // x STEERING_SAMPLE_PERIOD_MS of debounce
constexpr uint32_t kLongPressMs = 700;
// Maintenance mode and a profile switch are not things to set off by brushing
// a button: the phone buttons have to be held clearly longer than MODE.
constexpr uint32_t kHookLongPressMs = 1500;
constexpr int kEventQueueLen = 8;

QueueHandle_t g_events = nullptr;

uint32_t readMv() {
    uint32_t sum = 0;
    for (int i = 0; i < kAdcSamples; i++) sum += analogReadMilliVolts(PIN_STEERING_SW2);
    return sum / kAdcSamples;
}

// A press passes through the higher buttons' levels on its way down (and
// back up on release), for a sample or two; the debounce below rides that out.
Button classify(uint32_t mv) {
    if (mv < kModeMaxMv) return Button::Mode;
    if (mv < kHookUpMaxMv) return Button::HookUp;
    if (mv < kHookDownMaxMv) return Button::HookDown;
    return Button::None;
}

void emit(Event event) { xQueueSend(g_events, &event, 0); }

Event shortEvent(Button button) {
    switch (button) {
    case Button::Mode: return Event::ModeShort;
    case Button::HookUp: return Event::HookUpShort;
    case Button::HookDown: return Event::HookDownShort;
    case Button::None: break;
    }
    return Event::None;
}

Event longEvent(Button button) {
    switch (button) {
    case Button::Mode: return Event::ModeLong;
    case Button::HookUp: return Event::HookUpLong;
    case Button::HookDown: return Event::HookDownLong;
    case Button::None: break;
    }
    return Event::None;
}

void samplingTask(void *) {
    Button stable = Button::None;
    Button candidate = Button::None;
    int candidateCount = 0;
    TickType_t pressedAt = 0;
    bool longFired = false;
    TickType_t lastWake = xTaskGetTickCount();

    for (;;) {
        uint32_t mv = readMv();
        Button raw = classify(mv);

        if (raw == candidate) {
            if (candidateCount < kStableSamples) candidateCount++;
        } else {
            candidate = raw;
            candidateCount = 1;
        }

        if (candidateCount >= kStableSamples && candidate != stable) {
            // The held button is let go (or, rarely, another one takes over
            // without the line returning to idle): its short press is now known.
            if (stable != Button::None && !longFired) emit(shortEvent(stable));
            stable = candidate;
            pressedAt = xTaskGetTickCount();
            longFired = false;
        }

        if (stable != Button::None && !longFired &&
            xTaskGetTickCount() - pressedAt >= pdMS_TO_TICKS(stable == Button::Mode ? kLongPressMs : kHookLongPressMs)) {
            longFired = true;
            emit(longEvent(stable));
        }

        vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(STEERING_SAMPLE_PERIOD_MS));
    }
}

} // namespace

void begin() {
    analogReadMilliVolts(PIN_STEERING_SW2);
    gpio_pullup_en(static_cast<gpio_num_t>(PIN_STEERING_SW2));

    g_events = xQueueCreate(kEventQueueLen, sizeof(Event));
    xTaskCreatePinnedToCore(samplingTask, "steering", STACK_SIZE_STEERING, nullptr,
                            TASK_PRIO_STEERING, nullptr, CORE_STEERING);
}

Event poll() {
    Event event = Event::None;
    if (g_events) xQueueReceive(g_events, &event, 0);
    return event;
}

const char *eventName(Event event) {
    switch (event) {
    case Event::None: return "none";
    case Event::ModeShort: return "MODE short";
    case Event::ModeLong: return "MODE long";
    case Event::HookUpShort: return "hook up short";
    case Event::HookDownShort: return "hook down short";
    case Event::HookDownLong: return "hook down long";
    case Event::HookUpLong: return "hook up long";
    }
    return "?";
}

} // namespace SteeringButtons
