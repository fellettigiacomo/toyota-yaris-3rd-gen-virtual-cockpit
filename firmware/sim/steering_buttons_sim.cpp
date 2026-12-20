// Desktop stand-in for src/steering_buttons.cpp (no ADC, no FreeRTOS here):
// main_sim.cpp (keys) and the screenshot renderer (scripted presses) push
// the events the sampling task would have produced.
#include "steering_buttons.h"

#include <deque>

namespace SteeringButtons {

namespace {
std::deque<Event> g_events;
} // namespace

void simPush(Event event) { g_events.push_back(event); }

void begin() {}

Event poll() {
    if (g_events.empty()) return Event::None;
    Event event = g_events.front();
    g_events.pop_front();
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
