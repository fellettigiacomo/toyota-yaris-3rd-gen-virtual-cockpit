#pragma once

#include <cstddef>
#include <cstdint>

// TEMPORARY: does the car lock and unlock on a CAN frame of ours, awake and
// asleep? Driven from the "Door lock test" card of the maintenance page;
// what it is for and how to run it: re/docs/door_lock_test.md.
//
// This is the only code in the cockpit that transmits on the car's bus. It
// can do so only while maintenance mode is open, for a request made on the
// page, with the car standing still in P; the controller leaves listen-only
// for the seconds the request takes and goes back to it. Nothing runs, and
// nothing is logged, while maintenance is closed.
//
// To remove it: door_test.{h,cpp}, and what mentions DoorTest in
// can_decoder.cpp and maintenance.cpp, and "door" in web/index.html.
namespace DoorTest {

enum class Command : uint8_t {
    Lock, // by the body ECU's diagnostics
    Unlock,
    RemoteLock, // by the frame the remote's press makes on the bus
    RemoteUnlock,
};

constexpr Command kCommands[] = {Command::Lock, Command::Unlock, Command::RemoteLock, Command::RemoteUnlock};
const char *name(Command command); // as the page and the log have it

enum class Activity : uint8_t {
    Idle,
    Armed,   // waiting for the bus to have been silent long enough
    Sending, // a request is out, or its effect is being watched
};

struct Snapshot {
    Activity activity = Activity::Idle;
    Command command = Command::Lock; // the one armed or being sent
    const char *sending = "";         // Sending: which part of it
    uint32_t armedForS = 0;           // Armed: seconds of silence it waits for
    bool heard = false;               // any frame since maintenance opened
    bool awake = false;               // the bus is talking
    uint32_t stateS = 0;              // seconds it has been awake, or silent
    bool parked = false;              // a request would be let through
    int16_t locks = -1;               // 0x638 byte 2, -1 if not seen
    int16_t doors = -1;               // 0x620 byte 5 (DOOR_OPEN_* in the DBC), -1 if not seen
};

// --- maintenance mode's side (its own task) ----------------------------------

void open();  // maintenance opened: start listening
void close(); // ... closed: drops whatever is armed or being sent (the remote released first)

// Sends now (afterS = 0), or once the bus has been silent for afterS seconds.
// nullptr if taken, else why not, for the page.
const char *request(Command command, uint32_t afterS);
void cancel(); // an armed request; one already being sent is let finish

// Armed or sending: maintenance must not close by itself.
bool busy();
Snapshot snapshot();

// Copies the log from byte `from` on, at most n bytes, and returns how many.
// `from` moves up if that part has been overwritten already, and back to 0 if
// it is past the end (the board has restarted since).
size_t readLog(uint32_t &from, char *dst, size_t n);

// --- the CAN task's side -----------------------------------------------------

struct Bus {
    bool (*setTransmit)(bool on); // false: back to listen-only. Drops an unsent frame
    bool (*send)(uint32_t id, const uint8_t (&data)[8]);
};

void onFrame(uint32_t id, bool extended, bool rtr, uint8_t dlc, const uint8_t *data);
// Once per pass of the receive loop. acked: the frame sent was acknowledged.
void tick(const Bus &bus, bool acked, bool busOff);

} // namespace DoorTest
