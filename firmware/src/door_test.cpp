#include "door_test.h"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <new>

#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace DoorTest {

namespace {

// --- protocol ----------------------------------------------------------------
// Toyota diagnostics with a sub-address: byte 0 = ECU, byte 1 = length, then
// the service. The answer comes on request ID + 8. 0x40 is the ECU that takes
// the door command on the Prius family, and the one already seen answering on
// 0x770 in re/data/logs/usb_20261117_065425.log.
constexpr uint8_t kEcuBody = 0x40;
constexpr uint8_t kSidIoControl = 0x30;
constexpr uint8_t kSidSupported = 0xA8;
constexpr uint8_t kSidNegative = 0x7F;
constexpr uint8_t kSidPositiveOffset = 0x40;
constexpr uint8_t kNrcResponsePending = 0x78;

enum class Kind : uint8_t {
    Read, // moves nothing
    Locks,
    On,  // lights; in a list of ops always followed by its Off
    Off, // the only one sent whatever the car is doing
    Event, // an ordinary frame, another ECU's: nobody answers
};

struct Request {
    const char *name;
    Kind kind;
    uint32_t id;
    uint8_t data[8];
};

// Input/output control of local ID 0x11; byte 5 picks the action. Confirmed on
// this car on 2026-12-27: 0x80 locks, 0x40 unlocks.
constexpr Request kLock = {
    "lock (0x80)", Kind::Locks, 0x750, {kEcuBody, 0x05, kSidIoControl, 0x11, 0x00, 0x80, 0x00, 0x00}};
constexpr Request kUnlock = {
    "unlock (0x40)", Kind::Locks, 0x750, {kEcuBody, 0x05, kSidIoControl, 0x11, 0x00, 0x40, 0x00, 0x00}};

// The search for the hazards. The previous Yaris (XP9) has them as local ID
// 0x14, bit 0x40; this car refused that on 2026-12-27, in the short form (05).
// The same source has the turn signal relays, right and left, as 0x15, second
// byte, bits 0x20 and 0x10. Which length a car wants, 05 or 06, varies.
constexpr Request kHazardOn = {
    "try 1: hazards, 14", Kind::On, 0x750, {kEcuBody, 0x06, kSidIoControl, 0x14, 0x00, 0x40, 0x00, 0x00}};
constexpr Request kHazardOff = {
    "try 1 off", Kind::Off, 0x750, {kEcuBody, 0x06, kSidIoControl, 0x14, 0x00, 0x00, 0x00, 0x00}};
constexpr Request kTurnOn = {
    "try 2: both turn signals, 15", Kind::On, 0x750, {kEcuBody, 0x06, kSidIoControl, 0x15, 0x00, 0x00, 0x30, 0x00}};
constexpr Request kTurnOff = {
    "try 2 off", Kind::Off, 0x750, {kEcuBody, 0x06, kSidIoControl, 0x15, 0x00, 0x00, 0x00, 0x00}};
constexpr Request kTurnShortOn = {
    "try 3: as 2, short form", Kind::On, 0x750, {kEcuBody, 0x05, kSidIoControl, 0x15, 0x00, 0x00, 0x30, 0x00}};
constexpr Request kTurnShortOff = {
    "try 3 off", Kind::Off, 0x750, {kEcuBody, 0x05, kSidIoControl, 0x15, 0x00, 0x00, 0x00, 0x00}};
// What the smart key ECU says when the remote is pressed, on other Toyotas
// (opendbc, CERTIFICATION_ECU): "feedback light" bits for locked and unlocked.
// This car sends the same frame once a second, with nothing but the 19 in it;
// byte 1, 0x80, is how all of these say "just changed".
constexpr Request kRemoteLock = {
    "try 4: as the remote, lock", Kind::Event, 0x623, {0x19, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x20}};
constexpr Request kRemoteUnlock = {
    "try 5: as the remote, unlock", Kind::Event, 0x623, {0x19, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40}};
// Local ID 0 answers which IDs can be controlled, one bit each from 0x01 up.
constexpr Request kControls = {
    "list of controls", Kind::Read, 0x750, {kEcuBody, 0x02, kSidIoControl, 0x00, 0x00, 0x00, 0x00, 0x00}};
// Which bits of one control exist. Pieced together: the XP9 answers A8 02 with
// all of them, and in that log the radio asks this car for its settings, A8 03
// on the XP9, one ID at a time as A8 13 <id>.
constexpr Request bitsOf(uint8_t control) {
    return {"bits of a control", Kind::Read, 0x750,
            {kEcuBody, 0x03, kSidSupported, 0x12, control, 0x00, 0x00, 0x00}};
}
constexpr Request kBits[] = {bitsOf(0x06), bitsOf(0x07), bitsOf(0x11), bitsOf(0x12), bitsOf(0x13), bitsOf(0x14),
                             bitsOf(0x15), bitsOf(0x16), bitsOf(0x17), bitsOf(0x18), bitsOf(0x19), bitsOf(0x1A)};
// "Go on" with an answer longer than a frame, as the radio sends it.
constexpr uint8_t kFlowControl[8] = {kEcuBody, 0x30, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00};

constexpr uint32_t kIdSpeed = 0x0B4;
constexpr uint32_t kIdGear = 0x127;
constexpr uint32_t kIdLevers = 0x614;
constexpr uint32_t kIdDoors = 0x620;
constexpr uint32_t kIdLocks = 0x638;
constexpr uint32_t kIdBodyCounter = 0x63B; // counts up twice a second, noise here

// --- timing ------------------------------------------------------------------
constexpr int64_t kMs = 1000;
constexpr int64_t kSec = 1000 * kMs;
constexpr int64_t kAsleepAfterUs = 3 * kSec; // awake, the body IDs alone make ~35 frames/s
constexpr int64_t kDriveFrameFreshUs = 1 * kSec;
constexpr int64_t kAckTimeoutUs = 500 * kMs;
constexpr int64_t kReplyTimeoutUs = 700 * kMs;
constexpr int64_t kRetryPauseUs = 200 * kMs;
constexpr int64_t kWatchUs = 2 * kSec; // for 0x638 (1 Hz) to report the outcome
constexpr int64_t kPublishUs = 200 * kMs;
constexpr int64_t kTryUs = 2 * kSec; // lights on; long enough to see them blink more than once
constexpr int64_t kBetweenTriesUs = 1500 * kMs;
constexpr uint8_t kMaxLinesPerId = 12;
constexpr int kMaxAttempts = 3; // the first frame may only wake the car up

// --- what each command sends ---------------------------------------------------
struct Op {
    const Request *request;
    int64_t holdUs; // before the next one
};

constexpr Op kOpsLock[] = {{&kLock, 0}};
constexpr Op kOpsUnlock[] = {{&kUnlock, 0}};
constexpr Op kOpsHazards[] = {
    {&kControls, 0},
    {&kBits[0], 0}, {&kBits[1], 0}, {&kBits[2], 0}, {&kBits[3], 0}, {&kBits[4], 0}, {&kBits[5], 0},
    {&kBits[6], 0}, {&kBits[7], 0}, {&kBits[8], 0}, {&kBits[9], 0}, {&kBits[10], 0}, {&kBits[11], 0},
    {&kHazardOn, kTryUs}, {&kHazardOff, kBetweenTriesUs},
    {&kTurnOn, kTryUs}, {&kTurnOff, kBetweenTriesUs},
    {&kTurnShortOn, kTryUs}, {&kTurnShortOff, kBetweenTriesUs},
    {&kRemoteLock, 2 * kTryUs}, {&kRemoteUnlock, kTryUs},
};

// --- shared between the two tasks ----------------------------------------------
std::atomic<bool> g_open{false};
std::atomic<bool> g_cancel{false};
std::atomic<bool> g_active{false}; // the CAN task has a request in hand
// A request on its way to the CAN task: kMailFull | command << 24 | seconds.
constexpr uint32_t kMailFull = 1u << 31;
std::atomic<uint32_t> g_mail{0};

SemaphoreHandle_t g_lock = nullptr; // over the snapshot and the log
Snapshot g_snapshot;

// The log: a ring in PSRAM, addressed by how many bytes were ever written.
constexpr size_t kLogSize = 64 * 1024;
char *g_log = nullptr;
uint32_t g_logEnd = 0;

void append(const char *s, size_t n) {
    xSemaphoreTake(g_lock, portMAX_DELAY);
    for (size_t i = 0; i < n; i++) g_log[(g_logEnd + i) % kLogSize] = s[i];
    g_logEnd += n;
    xSemaphoreGive(g_lock);
}

// No %f in here: it needs more stack than the CAN task has to spare.
__attribute__((format(printf, 1, 2))) void logf(const char *fmt, ...) {
    char line[160];
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(line, sizeof(line) - 1, fmt, args);
    va_end(args);
    if (n < 0) return;
    if (n > static_cast<int>(sizeof(line)) - 2) n = sizeof(line) - 2;
    line[n++] = '\n';
    append(line, n);
}

// --- the CAN task's own state ----------------------------------------------------
struct Frame {
    bool seen = false;
    int64_t atUs = 0; // last received, changed or not
    uint8_t len = 0;
    uint8_t lines = 0; // logged so far
    uint8_t data[8] = {};
};

struct Timed {
    int64_t atUs = 0; // 0 = never seen
    uint16_t value = 0;
};

enum class Reply : uint8_t { None, Positive, Negative };
enum class Step : uint8_t { Idle, Armed, WaitAck, Pause, WaitReply, Hold, Watch };

struct Session {
    Frame last[0x800]; // by ID
    Timed speed;
    Timed gear;

    bool heard = false;
    bool awake = false;
    int64_t lastFrameUs = 0; // until one is heard: when the session opened
    int64_t awakeSinceUs = 0;
    int64_t lastCommandUs = 0;

    Step step = Step::Idle;
    Command command = Command::Lock;
    uint32_t armedForS = 0;
    const Op *op = nullptr; // being sent, or about to be (or armed); nullptr: nothing to do
    const Op *opsEnd = nullptr;
    int attempt = 0;
    bool transmitting = false;
    bool acked = false;
    bool lightsOn = false;    // "on" went out, and "off" has not got through yet
    bool longAnswer = false;  // the first frame of one is in...
    bool flowControl = false; // ... and wants its "go on"
    uint8_t firstBits = 0;    // what that frame had of them
    int64_t startedUs = 0;
    int64_t deadlineUs = 0;
    Frame locksBefore;
    Reply reply = Reply::None;
    uint8_t replyNrc = 0;

    int64_t publishedUs = 0;
};

Session *g_session = nullptr; // in PSRAM: 64 KB, most of it the last frames
bool g_running = false; // the CAN task has seen open()

unsigned long tenths(int64_t us) { return static_cast<unsigned long>(us / (100 * kMs)); }
#define SECONDS_FMT "%lu.%lu"
#define SECONDS_ARG(us) tenths(us) / 10, tenths(us) % 10

const Frame &last(uint32_t id) { return g_session->last[id & 0x7FF]; }

const char *nrcName(uint8_t nrc) {
    switch (nrc) {
    case 0x10: return "general reject";
    case 0x11: return "service not supported";
    case 0x12: return "sub-function not supported";
    case 0x13: return "wrong length or format";
    case 0x21: return "busy, repeat request";
    case 0x22: return "conditions not correct";
    case 0x31: return "request out of range";
    case 0x33: return "security access denied";
    case 0x7E:
    case 0x7F: return "not supported in this session";
    }
    return "unknown code";
}

// Received frames are plain candump lines, readable by re/tools.
void logFrame(const char *tag, uint32_t id, const uint8_t *data, uint8_t len) {
    const int64_t now = esp_timer_get_time();
    char hex[17] = "";
    for (int i = 0; i < len; i++) snprintf(hex + 2 * i, 3, "%02x", data[i]);
    logf("%s(%lu.%06lu) can0 %03lx#%s", tag, static_cast<unsigned long>(now / kSec),
         static_cast<unsigned long>(now % kSec), static_cast<unsigned long>(id), hex);
}

void logLocks(uint8_t b) {
    const uint8_t bits = b & 0x1F;
    logf("  locks: %s%s (0x638 byte2 = %02x)", bits == 0x1F ? "all unlocked" : bits == 0 ? "all locked" : "mixed",
         b & 0x80 ? ", by the remote" : "", b);
}

void logDoors(uint8_t b) {
    logf("  doors: %s%s%s%s%s", b & 0x3C ? "open:" : "all closed", b & 0x20 ? " FL" : "", b & 0x10 ? " FR" : "",
         b & 0x04 ? " RL" : "", b & 0x08 ? " RR" : "");
}

void logHazards(uint8_t b) {
    logf("  hazards: 0x614 says %s (to be confirmed)", b & 0x08 ? "on" : "off");
}

// The powertrain is on the bus: the car is on.
bool carOn(int64_t now) { return g_session->speed.atUs && now - g_session->speed.atUs < kDriveFrameFreshUs; }

// Standing still in P, or no powertrain on the bus at all (car off, or on but
// not READY). In the logs SPEED is exactly 0 at every standstill.
bool parked(int64_t now) {
    const Session &s = *g_session;
    if (carOn(now) && s.speed.value != 0) return false;
    if (s.gear.atUs && now - s.gear.atUs < kDriveFrameFreshUs && s.gear.value != 0) return false;
    return true;
}

void logControls(const uint8_t *bits) {
    char list[32 * 3 + 1] = "";
    int n = 0;
    for (int i = 0; i < 31; i++) // the 32nd only says that there are more IDs, above 0x20
        if (bits[i / 8] & (0x80 >> (i % 8))) n += snprintf(list + n, sizeof(list) - n, " %02x", i + 1);
    logf("  controls:%s (11 = door locks)", n ? list : " none");
}

void checkReply(uint32_t id, uint8_t len, const uint8_t *d) {
    Session &s = *g_session;
    if (s.step != Step::WaitAck && s.step != Step::WaitReply) return;
    const Request &r = *s.op->request;
    if (id != r.id + 8 || len < 4 || d[0] != kEcuBody) return;
    const uint8_t sid = r.data[2];
    if (r.data[2] == kSidSupported && len == 8 && (d[1] & 0xF0) == 0x10) {
        // Eight bytes at most, all that is ever asked for: this and one more frame.
        if (d[3] != sid + kSidPositiveOffset || d[5] != r.data[4]) return;
        s.longAnswer = s.flowControl = true;
        s.firstBits = d[7];
    } else if (s.longAnswer && len == 8 && d[1] == 0x21) {
        logf("  control %02x: bits %02x %02x %02x %02x", r.data[4], s.firstBits, d[2], d[3], d[4]);
        s.reply = Reply::Positive;
    } else if (d[2] == kSidNegative && d[3] == sid && len >= 5) {
        if (d[4] == kNrcResponsePending) return; // the real answer follows
        s.reply = Reply::Negative;
        s.replyNrc = d[4];
    } else if (d[2] == sid + kSidPositiveOffset && d[3] == r.data[3]) {
        s.reply = Reply::Positive;
        if (&r == &kControls && len == 8) logControls(d + 4);
    }
}

// --- sending -------------------------------------------------------------------

void attempt(const Bus &bus, int64_t now);

void beginOp(const Bus &bus, int64_t now) {
    Session &s = *g_session;
    logf("--- %s ---", s.op->request->name);
    s.attempt = 0;
    s.acked = false;
    s.reply = Reply::None;
    s.longAnswer = s.flowControl = false;
    attempt(bus, now);
}

void begin(const Bus &bus, int64_t now) {
    Session &s = *g_session;
    logf("=== %s ===", s.op->request->name);
    if (s.awake) {
        logf("[bus] awake before sending");
    } else {
        logf("[bus] %s for " SECONDS_FMT " s before sending", s.heard ? "asleep" : "nothing heard",
             SECONDS_ARG(now - s.lastFrameUs));
    }
    s.startedUs = now;
    s.locksBefore = last(kIdLocks);
    beginOp(bus, now);
}

void finish(const Bus &bus) {
    Session &s = *g_session;
    if (s.transmitting) bus.setTransmit(false);
    s.transmitting = false;
    s.step = Step::Idle;
    s.op = nullptr;
}

// Leaves the rest unsent, but never the lights on.
void giveUp(const Bus &bus, int64_t now) {
    Session &s = *g_session;
    if (s.lightsOn && s.op->request->kind == Kind::On) {
        if (s.step == Step::WaitAck) bus.setTransmit(true); // drops the frame still being repeated
        s.op++; // its Off
        s.opsEnd = s.op + 1;
        beginOp(bus, now);
    } else {
        finish(bus);
    }
}

void logAnswer() {
    const Session &s = *g_session;
    logf("  acknowledged on the bus: %s (attempts: %d)", s.acked ? "yes" : "NO", s.attempt);
    if (s.op->request->kind == Kind::Event) return;
    if (s.reply == Reply::Positive) {
        logf("  answer: positive");
    } else if (s.reply == Reply::Negative) {
        logf("  answer: refused, code %02x (%s)", s.replyNrc, nrcName(s.replyNrc));
    } else {
        logf("  answer: none");
    }
}

// What 0x638 did: an old value must not pass for the outcome.
void logLocksOutcome() {
    const Session &s = *g_session;
    const Frame &locks = last(kIdLocks);
    if (locks.atUs <= s.startedUs) {
        logf("  locks: 0x638 not heard after the command, look at the doors");
    } else if (!s.locksBefore.seen) {
        logf("  locks: 0x638 byte2 = %02x, not heard before the command: nothing to compare with", locks.data[2]);
    } else if (s.locksBefore.data[2] == locks.data[2]) {
        logf("  locks: 0x638 byte2 unchanged, %02x", locks.data[2]);
    } else {
        logf("  locks: 0x638 byte2 CHANGED, %02x -> %02x", s.locksBefore.data[2], locks.data[2]);
    }
}

// The request is over, answered or not: on to the next one, or to watching.
void endOp(const Bus &bus, int64_t now) {
    Session &s = *g_session;
    const Kind kind = s.op->request->kind;
    logAnswer();
    const int64_t hold = s.op->holdUs;
    if (kind == Kind::On && (!s.acked || s.reply == Reply::Negative)) {
        s.lightsOn = false; // they never came on
        s.op++;             // so there is nothing to put off
    } else if (kind == Kind::Off) {
        if (!s.acked) logf("[lights] \"off\" did not get through: check them");
        s.lightsOn = false; // nothing more to be done from here
    }
    if (s.op + 1 != s.opsEnd && s.acked) {
        s.step = Step::Hold;
        s.deadlineUs = now + (kind == Kind::On && !s.lightsOn ? 0 : hold);
        return;
    }
    s.step = Step::Watch;
    s.deadlineUs = now + kWatchUs;
}

void attempt(const Bus &bus, int64_t now) {
    Session &s = *g_session;
    const Request &r = *s.op->request;
    if (r.kind != Kind::Off && !parked(now)) {
        logf("[refused] the car is moving or not in P");
        giveUp(bus, now);
        return;
    }
    if (!s.transmitting && !bus.setTransmit(true)) {
        logf("[can] could not leave listen-only");
        s.transmitting = true; // so that finish() puts the driver back
        s.lightsOn = false;
        finish(bus);
        return;
    }
    s.transmitting = true;
    s.attempt++;
    s.lastCommandUs = now;
    if (r.kind == Kind::On) s.lightsOn = true;
    logFrame("[tx] ", r.id, r.data, 8);
    bus.send(r.id, r.data); // not queued: no acknowledge either
    s.step = Step::WaitAck;
    s.deadlineUs = now + kAckTimeoutUs;
}

// Until some node acknowledges the frame the controller keeps repeating it by
// itself, which may also be what wakes the bus. An acknowledge only says that
// somebody is awake, not that the body ECU took the command.
void step(const Bus &bus, bool acked, bool busOff, int64_t now) {
    Session &s = *g_session;
    switch (s.step) {
    case Step::Idle:
        if (s.op) begin(bus, now);
        break;
    case Step::Armed:
        if (g_cancel.exchange(false)) {
            logf("[armed] cancelled");
            s.op = nullptr;
            s.step = Step::Idle;
        } else if (!s.awake && now - s.lastFrameUs >= s.armedForS * kSec) {
            s.step = Step::Idle; // and off it goes, on the next tick
        }
        break;
    case Step::WaitAck:
        if (acked) {
            s.acked = true;
            if (s.op->request->kind == Kind::Event) {
                endOp(bus, now);
                break;
            }
            s.step = Step::WaitReply;
            s.deadlineUs = now + kReplyTimeoutUs;
        } else if (busOff || now >= s.deadlineUs) {
            logf("[tx] attempt %d: %s", s.attempt, busOff ? "bus-off, check CANH/CANL" : "no acknowledge");
            bus.setTransmit(true); // afresh: drops the frame still being repeated
            if (s.attempt >= kMaxAttempts) {
                endOp(bus, now);
            } else {
                s.step = Step::Pause;
                s.deadlineUs = now + kRetryPauseUs;
            }
        }
        break;
    case Step::Pause:
        if (now >= s.deadlineUs) attempt(bus, now);
        break;
    case Step::WaitReply:
        if (s.reply == Reply::None && now < s.deadlineUs) break;
        if (s.reply == Reply::None && s.attempt < kMaxAttempts) {
            attempt(bus, now);
        } else {
            endOp(bus, now);
        }
        break;
    case Step::Hold:
        if (now >= s.deadlineUs) {
            s.op++;
            beginOp(bus, now);
        }
        break;
    case Step::Watch:
        if (now < s.deadlineUs) break;
        if (s.command == Command::Lock || s.command == Command::Unlock) {
            logf("--- outcome ---");
            logLocksOutcome();
        }
        finish(bus);
        break;
    }
}

void takeMail(int64_t now) {
    Session &s = *g_session;
    if (!(g_mail & kMailFull)) return;
    g_active = true; // before the mail goes, so that busy() has no gap
    const uint32_t mail = g_mail.exchange(0);
    s.command = static_cast<Command>((mail >> 24) & 0x7F);
    s.armedForS = mail & 0xFFFFFF;
    const auto send = [&s](const auto &ops) {
        s.op = std::begin(ops);
        s.opsEnd = std::end(ops);
    };
    switch (s.command) {
    case Command::Lock: send(kOpsLock); break;
    case Command::Unlock: send(kOpsUnlock); break;
    case Command::Hazards: send(kOpsHazards); break;
    }
    g_cancel = false;
    if (s.armedForS == 0) return;
    s.step = Step::Armed;
    logf("[armed] %s, once the bus has been silent for %lu s (now: %s, " SECONDS_FMT " s)", s.op->request->name,
         static_cast<unsigned long>(s.armedForS), s.awake ? "awake" : "silent",
         SECONDS_ARG(now - (s.awake ? s.awakeSinceUs : s.lastFrameUs)));
}

void publish(int64_t now) {
    const Session &s = *g_session;
    Snapshot p;
    p.activity = s.step == Step::Armed ? Activity::Armed
                 : s.step == Step::Idle && !s.op ? Activity::Idle
                                                 : Activity::Sending;
    p.command = s.command;
    p.sending = p.activity == Activity::Sending && s.op ? s.op->request->name : "";
    p.armedForS = s.armedForS;
    p.heard = s.heard;
    p.awake = s.awake;
    p.stateS = (now - (s.awake ? s.awakeSinceUs : s.lastFrameUs)) / kSec;
    p.parked = parked(now);
    if (last(kIdLocks).seen) p.locks = last(kIdLocks).data[2];
    if (last(kIdDoors).seen) p.doors = last(kIdDoors).data[5];
    xSemaphoreTake(g_lock, portMAX_DELAY);
    g_snapshot = p;
    xSemaphoreGive(g_lock);
}

} // namespace

// --- maintenance mode's side -----------------------------------------------------

void open() {
    if (!g_lock) g_lock = xSemaphoreCreateMutex();
    if (!g_log) g_log = static_cast<char *>(heap_caps_malloc(kLogSize, MALLOC_CAP_SPIRAM));
    if (!g_session) g_session = static_cast<Session *>(heap_caps_malloc(sizeof(Session), MALLOC_CAP_SPIRAM));
    if (!g_lock || !g_log || !g_session) return;
    g_mail = 0;
    g_cancel = false;
    g_open = true;
}

void close() { g_open = false; }

const char *request(Command command, uint32_t afterS) {
#ifdef DEMO_FAKE_DATA
    (void)command;
    (void)afterS;
    return "This is the demo build: there is no bus to send on.";
#else
    if (!g_open) return "Not available: out of memory.";
    if (afterS > 3600) return "An hour at most.";
    if (busy()) return "Another request is still going.";
    if (afterS == 0 && !snapshot().parked) return "Only at a standstill, in P.";
    g_mail = kMailFull | static_cast<uint32_t>(command) << 24 | afterS;
    return nullptr;
#endif
}

void cancel() { g_cancel = true; }

bool busy() { return (g_mail & kMailFull) || g_active; }

Snapshot snapshot() {
    if (!g_lock) return Snapshot{};
    xSemaphoreTake(g_lock, portMAX_DELAY);
    Snapshot s = g_snapshot;
    xSemaphoreGive(g_lock);
    return s;
}

size_t readLog(uint32_t &from, char *dst, size_t n) {
    if (!g_lock || !g_log) return 0;
    xSemaphoreTake(g_lock, portMAX_DELAY);
    if (from > g_logEnd) from = 0;
    if (g_logEnd - from > kLogSize) {
        from = g_logEnd - kLogSize;
        while (from < g_logEnd && g_log[from++ % kLogSize] != '\n') {} // to a line's start
    }
    size_t len = g_logEnd - from;
    if (len > n) len = n;
    for (size_t i = 0; i < len; i++) dst[i] = g_log[(from + i) % kLogSize];
    xSemaphoreGive(g_lock);
    return len;
}

// --- the CAN task's side ---------------------------------------------------------

void onFrame(uint32_t id, bool extended, bool rtr, uint8_t dlc, const uint8_t *data) {
    if (!g_running) return;
    Session &s = *g_session;
    const int64_t now = esp_timer_get_time();
    if (!s.awake) {
        if (s.heard) {
            logf("[bus] awake, after " SECONDS_FMT " s of silence", SECONDS_ARG(now - s.lastFrameUs));
        } else {
            logf("[bus] awake");
        }
        s.awake = s.heard = true;
        s.awakeSinceUs = now;
    }
    s.lastFrameUs = now;

    if (extended || rtr) return;
    const uint8_t len = dlc > 8 ? 8 : dlc;
    if (id == kIdSpeed && len >= 7) {
        s.speed = {now, static_cast<uint16_t>(data[5] << 8 | data[6])};
    } else if (id == kIdGear && len >= 6) {
        s.gear = {now, static_cast<uint16_t>(data[5] >> 4)};
    } else if (id >= 0x700) {
        logFrame("", id, data, len);
        checkReply(id, len, data);
    } else if (id != kIdBodyCounter) {
        // With the car on, only the body: the rest would bury it. With the car
        // off, whatever moves, to find what the remote's press looks like; the
        // odd frame that never stops changing gets a few lines and no more.
        const bool ofBody = id == kIdLevers || id >= 0x620;
        if (!ofBody && carOn(now)) return;
        Frame &f = s.last[id];
        f.atUs = now;
        if (f.seen && f.len == len && memcmp(f.data, data, len) == 0) return;
        const bool first = !f.seen;
        const uint8_t doorsBefore = f.data[5];
        const uint8_t hazardsBefore = f.data[3] & 0x08;
        f.seen = true;
        f.len = len;
        memcpy(f.data, data, len);
        if (!ofBody && f.lines >= kMaxLinesPerId) return;
        f.lines++;
        logFrame("", id, data, len);
        if (!ofBody && f.lines == kMaxLinesPerId) logf("  %03lx keeps changing: no more of it", static_cast<unsigned long>(id));
        if (id == kIdLocks) logLocks(data[2]);
        if (id == kIdLevers && (first || hazardsBefore != (f.data[3] & 0x08))) logHazards(f.data[3]);
        if (id == kIdDoors && (first || doorsBefore != f.data[5])) logDoors(f.data[5]);
    }
}

void tick(const Bus &bus, bool acked, bool busOff) {
    const int64_t now = esp_timer_get_time();
    if (g_open != g_running) {
        if (g_running && g_session->lightsOn) {
            // Closing waits for "off" to get through, a few seconds at worst.
            if (g_session->op->request->kind == Kind::On) {
                giveUp(bus, now);
                return; // what was acknowledged until now was not "off"
            }
        } else if (g_running) {
            if (g_session->step != Step::Idle) logf("[closed] maintenance closed: request dropped");
            finish(bus);
            g_running = false;
            g_active = false;
            return;
        } else {
            g_running = true;
            new (g_session) Session(); // in place: the CAN task's stack has no room for one
            g_session->lastFrameUs = now;
            logf("--- maintenance opened ---");
        }
    }
    if (!g_running) return;

    Session &s = *g_session;
    if (s.awake && now - s.lastFrameUs > kAsleepAfterUs) {
        s.awake = false;
        if (s.lastCommandUs && s.lastFrameUs > s.lastCommandUs) {
            logf("[bus] asleep: it was awake for " SECONDS_FMT " s, last frame " SECONDS_FMT " s after the last command",
                 SECONDS_ARG(s.lastFrameUs - s.awakeSinceUs), SECONDS_ARG(s.lastFrameUs - s.lastCommandUs));
        } else {
            logf("[bus] asleep: it was awake for " SECONDS_FMT " s", SECONDS_ARG(s.lastFrameUs - s.awakeSinceUs));
        }
    }
    if (s.step == Step::Idle && !s.op) takeMail(now);
    if (s.flowControl && s.step == Step::WaitReply) {
        s.flowControl = false;
        logFrame("[tx] ", s.op->request->id, kFlowControl, 8);
        bus.send(s.op->request->id, kFlowControl);
    }

    const Step before = s.step;
    step(bus, acked, busOff, now);

    if (s.step != before || now - s.publishedUs >= kPublishUs) {
        s.publishedUs = now;
        publish(now);
        if (s.step == Step::Idle && !s.op) g_active = false; // now that the page can see it
    }
}

} // namespace DoorTest
