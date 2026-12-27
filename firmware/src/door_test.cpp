#include "door_test.h"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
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
constexpr uint8_t kSidNegative = 0x7F;
constexpr uint8_t kSidPositiveOffset = 0x40;
constexpr uint8_t kNrcResponsePending = 0x78;

struct Request {
    const char *name;
    uint32_t id;
    uint8_t data[8];
};

// Input/output control of local ID 0x11; byte 5 picks the action. As reported
// for the Prius Plug-in and Prius+; one other project has 0x80 and 0x40 the
// other way round, which is what this test is here to settle.
constexpr Request kLock = {"lock (0x80)", 0x750, {kEcuBody, 0x05, kSidIoControl, 0x11, 0x00, 0x80, 0x00, 0x00}};
constexpr Request kUnlock = {"unlock (0x40)", 0x750, {kEcuBody, 0x05, kSidIoControl, 0x11, 0x00, 0x40, 0x00, 0x00}};
// A read, seen on 0x770 in that log and answered with "40 04 61 14 8a".
constexpr Request kProbeKnown = {"probe on 0x770", 0x770, {kEcuBody, 0x02, 0x21, 0x14, 0x00, 0x00, 0x00, 0x00}};
constexpr Request kProbeBody = {"probe on 0x750", 0x750, {kEcuBody, 0x02, 0x21, 0x14, 0x00, 0x00, 0x00, 0x00}};

constexpr uint32_t kIdSpeed = 0x0B4;
constexpr uint32_t kIdGear = 0x127;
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
constexpr int kMaxAttempts = 3; // the first frame may only wake the car up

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
    uint8_t data[8] = {};
};

struct Timed {
    int64_t atUs = 0; // 0 = never seen
    uint16_t value = 0;
};

enum class Reply : uint8_t { None, Positive, Negative };
enum class Step : uint8_t { Idle, Armed, WaitAck, Pause, WaitReply, Watch };

struct Session {
    Frame body[0x100]; // last payload of 0x600-0x6FF
    Timed speed;
    Timed gear;

    bool heard = false;
    bool awake = false;
    int64_t lastFrameUs = 0; // until one is heard: when the session opened
    int64_t awakeSinceUs = 0;
    int64_t lastCommandUs = 0;

    Step step = Step::Idle;
    Command command = Command::Probe;
    uint32_t armedForS = 0;
    const Request *request = nullptr;
    const Request *next = nullptr; // about to be sent (or armed)
    const Request *then = nullptr; // after that one: the probe's second half
    int attempt = 0;
    bool transmitting = false;
    bool acked = false;
    int64_t startedUs = 0;
    int64_t deadlineUs = 0;
    Frame locksBefore;
    Reply reply = Reply::None;
    uint8_t replyNrc = 0;

    int64_t publishedUs = 0;
};

Session *g_session = nullptr; // in PSRAM: 8 KB, most of it the body frames
bool g_running = false; // the CAN task has seen open()

unsigned long tenths(int64_t us) { return static_cast<unsigned long>(us / (100 * kMs)); }
#define SECONDS_FMT "%lu.%lu"
#define SECONDS_ARG(us) tenths(us) / 10, tenths(us) % 10

const Frame &body(uint32_t id) { return g_session->body[id & 0xFF]; }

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
    logf("  locks: 0x638 byte2 = %02x, %s (to be confirmed: 1f = unlocked, 00 = locked)", b,
         bits == 0x1F ? "all unlocked" : bits == 0 ? "all locked" : "mixed");
}

void logDoors(uint8_t b) {
    logf("  doors: %s%s%s%s%s", b & 0x3C ? "open:" : "all closed", b & 0x20 ? " FL" : "", b & 0x10 ? " FR" : "",
         b & 0x04 ? " RL" : "", b & 0x08 ? " RR" : "");
}

// Standing still in P, or no powertrain on the bus at all (car off, or on but
// not READY). In the logs SPEED is exactly 0 at every standstill.
bool parked(int64_t now) {
    const Session &s = *g_session;
    if (s.speed.atUs && now - s.speed.atUs < kDriveFrameFreshUs && s.speed.value != 0) return false;
    if (s.gear.atUs && now - s.gear.atUs < kDriveFrameFreshUs && s.gear.value != 0) return false;
    return true;
}

void checkReply(uint32_t id, uint8_t len, const uint8_t *d) {
    Session &s = *g_session;
    if (s.step != Step::WaitAck && s.step != Step::WaitReply) return;
    if (id != s.request->id + 8 || len < 4 || d[0] != kEcuBody) return;
    const uint8_t sid = s.request->data[2];
    if (d[2] == kSidNegative && d[3] == sid && len >= 5) {
        if (d[4] == kNrcResponsePending) return; // the real answer follows
        s.reply = Reply::Negative;
        s.replyNrc = d[4];
    } else if (d[2] == sid + kSidPositiveOffset) {
        s.reply = Reply::Positive;
    }
}

// --- sending -------------------------------------------------------------------

void begin(const Request &r, int64_t now) {
    Session &s = *g_session;
    logf("=== %s ===", r.name);
    if (s.awake) {
        logf("[bus] awake before sending");
    } else {
        logf("[bus] %s for " SECONDS_FMT " s before sending", s.heard ? "asleep" : "nothing heard",
             SECONDS_ARG(now - s.lastFrameUs));
    }
    s.request = &r;
    s.attempt = 0;
    s.acked = false;
    s.startedUs = now;
    s.locksBefore = body(kIdLocks);
    s.reply = Reply::None;
    s.step = Step::Pause; // the first attempt goes out on this same tick
    s.deadlineUs = now;
}

void finish(const Bus &bus) {
    Session &s = *g_session;
    if (s.transmitting) bus.setTransmit(false);
    s.transmitting = false;
    s.step = Step::Idle;
    s.request = nullptr;
}

void logResult() {
    const Session &s = *g_session;
    logf("--- result: %s ---", s.request->name);
    logf("  acknowledged on the bus: %s (attempts: %d)", s.acked ? "yes" : "NO", s.attempt);
    if (s.reply == Reply::Positive) {
        logf("  answer: positive");
    } else if (s.reply == Reply::Negative) {
        logf("  answer: refused, code %02x (%s)", s.replyNrc, nrcName(s.replyNrc));
    } else {
        logf("  answer: none");
    }
    if (s.request->data[2] != kSidIoControl) return;
    // What 0x638 did: an old value must not pass for the outcome.
    const Frame &locks = body(kIdLocks);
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

void conclude(const Bus &bus) {
    logResult();
    finish(bus);
}

void attempt(const Bus &bus, int64_t now) {
    Session &s = *g_session;
    if (!parked(now)) {
        logf("[refused] the car is moving or not in P");
        s.next = s.then = nullptr;
        finish(bus);
        return;
    }
    if (!s.transmitting && !bus.setTransmit(true)) {
        logf("[can] could not leave listen-only");
        s.transmitting = true; // so that finish() puts the driver back
        s.next = s.then = nullptr;
        finish(bus);
        return;
    }
    s.transmitting = true;
    s.attempt++;
    s.lastCommandUs = now;
    logFrame("[tx] ", s.request->id, s.request->data, 8);
    bus.send(s.request->id, s.request->data); // not queued: no acknowledge either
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
        if (s.next) {
            const Request *r = s.next;
            s.next = s.then;
            s.then = nullptr;
            begin(*r, now);
            attempt(bus, now);
        }
        break;
    case Step::Armed:
        if (g_cancel.exchange(false)) {
            logf("[armed] cancelled");
            s.next = s.then = nullptr;
            s.step = Step::Idle;
        } else if (!s.awake && now - s.lastFrameUs >= s.armedForS * kSec) {
            s.step = Step::Idle; // and off it goes, on the next tick
        }
        break;
    case Step::WaitAck:
        if (acked) {
            s.acked = true;
            s.step = Step::WaitReply;
            s.deadlineUs = now + kReplyTimeoutUs;
        } else if (busOff || now >= s.deadlineUs) {
            logf("[tx] attempt %d: %s", s.attempt, busOff ? "bus-off, check CANH/CANL" : "no acknowledge");
            if (s.attempt >= kMaxAttempts) {
                conclude(bus);
            } else {
                bus.setTransmit(true); // afresh: drops the frame still being repeated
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
            s.step = Step::Watch;
            s.deadlineUs = now + kWatchUs;
        }
        break;
    case Step::Watch:
        if (now >= s.deadlineUs) conclude(bus);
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
    switch (s.command) {
    case Command::Probe:
        s.next = &kProbeKnown;
        s.then = &kProbeBody;
        break;
    case Command::Lock: s.next = &kLock; break;
    case Command::Unlock: s.next = &kUnlock; break;
    }
    g_cancel = false;
    if (s.armedForS == 0) return;
    s.step = Step::Armed;
    logf("[armed] %s, once the bus has been silent for %lu s (now: %s, " SECONDS_FMT " s)", s.next->name,
         static_cast<unsigned long>(s.armedForS), s.awake ? "awake" : "silent",
         SECONDS_ARG(now - (s.awake ? s.awakeSinceUs : s.lastFrameUs)));
}

void publish(int64_t now) {
    const Session &s = *g_session;
    Snapshot p;
    p.activity = s.step == Step::Armed ? Activity::Armed
                 : s.step == Step::Idle && !s.next ? Activity::Idle
                                                   : Activity::Sending;
    p.command = s.command;
    p.armedForS = s.armedForS;
    p.heard = s.heard;
    p.awake = s.awake;
    p.stateS = (now - (s.awake ? s.awakeSinceUs : s.lastFrameUs)) / kSec;
    p.parked = parked(now);
    if (body(kIdLocks).seen) p.locks = body(kIdLocks).data[2];
    if (body(kIdDoors).seen) p.doors = body(kIdDoors).data[5];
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
    } else if (id >= 0x620 && id != kIdBodyCounter) {
        Frame &f = s.body[id & 0xFF];
        f.atUs = now;
        if (f.seen && f.len == len && memcmp(f.data, data, len) == 0) return;
        const bool first = !f.seen;
        const uint8_t doorsBefore = f.data[5];
        f.seen = true;
        f.len = len;
        memcpy(f.data, data, len);
        logFrame("", id, data, len);
        if (id == kIdLocks) logLocks(data[2]);
        if (id == kIdDoors && (first || doorsBefore != f.data[5])) logDoors(f.data[5]);
    }
}

void tick(const Bus &bus, bool acked, bool busOff) {
    const int64_t now = esp_timer_get_time();
    if (g_open != g_running) {
        if (g_running) {
            if (g_session->step != Step::Idle) logf("[closed] maintenance closed: request dropped");
            finish(bus);
            g_running = false;
            g_active = false;
            return;
        }
        g_running = true;
        new (g_session) Session(); // in place: the CAN task's stack has no room for one
        g_session->lastFrameUs = now;
        logf("--- maintenance opened ---");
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
    if (s.step == Step::Idle && !s.next) takeMail(now);

    const Step before = s.step;
    step(bus, acked, busOff, now);

    if (s.step != before || now - s.publishedUs >= kPublishUs) {
        s.publishedUs = now;
        publish(now);
        if (s.step == Step::Idle && !s.next) g_active = false; // now that the page can see it
    }
}

} // namespace DoorTest
