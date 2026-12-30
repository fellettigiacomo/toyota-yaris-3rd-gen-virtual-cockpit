#pragma once

#include <cstdint>

// The CAN controller (TWAI), 500 kbit/s, every frame accepted, and listen-only:
// it never sends, not even an acknowledge. Whoever starts it reads it with
// twai_receive(): the decoder's task (can_decoder.cpp), or parking mode before
// that task exists.
//
// The one exception is locking and unlocking the car for the key, a few
// seconds at a time: keyless_can.cpp asks for transmit(true), and gives it back.
namespace CanBus {

// `alerts`: the TWAI_ALERT_* to be told about through twai_read_alerts().
void start(uint32_t alerts = 0);

// Starts the controller afresh, able to transmit or listen-only again, with
// nothing left over from before. False if the driver did not come up; it is
// not running then, and transmit() may be called again. While it can transmit,
// TWAI_ALERT_TX_SUCCESS and _BUS_OFF are told about too. From the task that
// reads it only.
bool transmit(bool on);

// Stops it and gives the pins back. Not while a task is inside twai_receive().
void stop();

} // namespace CanBus
