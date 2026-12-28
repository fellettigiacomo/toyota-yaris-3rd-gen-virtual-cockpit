#pragma once

#include <cstdint>

// The CAN controller (TWAI), always set up the one way this project uses it:
// 500 kbit/s, every frame accepted, and listen-only -- it never sends, not
// even an acknowledge. Whoever starts it reads it with twai_receive(): the
// decoder's task (can_decoder.cpp), or parking mode before that task exists.
namespace CanBus {

// `alerts`: the TWAI_ALERT_* to be told about through twai_read_alerts().
void start(uint32_t alerts = 0);

// Stops it and gives the pins back. Not while a task is inside twai_receive().
void stop();

} // namespace CanBus
