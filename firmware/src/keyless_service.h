#pragma once

#include "engine.h"
#include "keyless_store.h"

#include <cstdint>

// Keyless entry in the cockpit: opens the car when the key arrives, closes it
// when the key goes away. What it does and when is lib/keyless, which the PC
// tests run; here it gets its radio (keyless_radio.h), its end of the CAN bus
// (keyless_can.h), its storage (keyless_store.h) and a task.
//
// Running, Bluetooth takes tens of KB of the internal RAM that the display, the
// Wi-Fi and the update's TLS live on, and only a restart is sure to give them all
// back. So each start of the board is of one of three kinds, decided before
// setup() (role()):
//
//   None     no Bluetooth at all: the cockpit as it is, and parking mode with
//            nothing to search for. Every start, until the guided procedure is
//            done and one of the two switches is on.
//   Parked   parking mode, searching for the key: parking.cpp runs it
//   Guided   the cockpit with the maintenance page's "Key" procedure open:
//            maintenance.cpp runs it, once the phone's hotspot is joined
//
// Restart::into() leads from one to the other.
namespace KeylessService {

enum class Role : uint8_t { None, Parked, Guided };

Role role();

// First thing in setup(), after the serial port: finishes what the last start
// left undone on the CAN bus, and writes this one in the log.
void begin();

// --- parking mode ---
// The board is about to be parked. A stay starts when the car is switched off,
// and restarts of a board that has not heard the car since are part of it.
void parking(bool carHeard);
void carIsOn(); // the stay is over
// Parked only: Bluetooth on, from the task that reads the bus.
void startSearch();
// The search is to end for this stay: too long, or Bluetooth has failed. The
// caller stops it and restarts the board without. Never waits.
bool searchOver();
bool searchFailed(); // ... and it is because of Bluetooth
// Before leaving parking mode, in every case.
void stop(Keyless::StopReason reason);
// From the loop that reads the bus, or the watchdog bites.
void alive();
// The CAN driver does not go back to listening only: writes it down against the
// search, so that it cannot go on for ever, and restarts the board.
[[noreturn]] void canStuck();

// --- the guided procedure ---
// nullptr if it can be started, else why not, for the page.
const char *setupRefused();
void startSetup(); // Guided only: Bluetooth on. Again does nothing.
bool setupStarted();
bool recording(); // or anything else that must not be cut short

// The driver is getting out and the key is to be searched for, or the guided
// procedure has just been closed: no reason to wait before parking.
bool parkNow();

// --- the page, in any role ---
// Runs `f` with the engine to itself. In a start without Bluetooth the engine
// only holds what is stored: settings and switches can be changed all the same.
Keyless::Engine &lock();
void unlock();
template <typename F> auto with(F f) {
    Keyless::Engine &engine = lock();
    struct Unlock {
        ~Unlock() { unlock(); }
    } after;
    return f(engine);
}

struct Health {
    Keyless::Guard guard;
    Keyless::Search search; // what parking now would do
    uint32_t parkedHours;   // of the current stay
    uint32_t heapAtStart;   // free internal RAM before Bluetooth and after, bytes; 0 if it was not started
    uint32_t heapWithBluetooth;
    uint32_t heapLowest;
};
Health health();
void searchAgain(); // by hand, after a cut-off

} // namespace KeylessService
