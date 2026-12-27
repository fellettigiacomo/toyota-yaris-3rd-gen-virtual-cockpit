// door-lock-test: does this car lock and unlock on the 0x750 diagnostic
// command, awake and asleep? Serial console, see README.md.
//
// The controller is listen-only except while a command typed on the console
// is being sent and answered; nothing is ever sent on its own.

#include <Arduino.h>
#include <cstring>

#include "driver/twai.h"
#include "esp_timer.h"

namespace {

// --- Protocol ---------------------------------------------------------------
// Toyota diagnostics with a sub-address: byte 0 = ECU, byte 1 = length, then
// the service. The answer comes on request ID + 8. 0x40 is the ECU that takes
// the door command on the Prius family, and the one already seen answering on
// 0x770 in re/data/logs/usb_20261117_065425.log.
constexpr uint8_t ECU_BODY = 0x40;
constexpr uint32_t ID_BODY_REQUEST = 0x750;
constexpr uint32_t ID_KNOWN_REQUEST = 0x770;
constexpr uint8_t SID_NEGATIVE = 0x7F;
constexpr uint8_t SID_POSITIVE_OFFSET = 0x40;
constexpr uint8_t NRC_RESPONSE_PENDING = 0x78;

// Input/output control (0x30) of local ID 0x11; byte 5 picks the action. As
// reported for the Prius Plug-in and Prius+; one other project has 0x80 and
// 0x40 the other way round, which is what this test is here to settle.
constexpr uint8_t CMD_LOCK[8] = {ECU_BODY, 0x05, 0x30, 0x11, 0x00, 0x80, 0x00, 0x00};
constexpr uint8_t CMD_UNLOCK[8] = {ECU_BODY, 0x05, 0x30, 0x11, 0x00, 0x40, 0x00, 0x00};
// A read, seen on 0x770 in that log and answered with "40 04 61 14 8a".
constexpr uint8_t CMD_PROBE[8] = {ECU_BODY, 0x02, 0x21, 0x14, 0x00, 0x00, 0x00, 0x00};

constexpr uint32_t ID_SPEED = 0x0B4;
constexpr uint32_t ID_GEAR = 0x127;
constexpr uint32_t ID_DOORS = 0x620;
constexpr uint32_t ID_LOCKS = 0x638;
constexpr uint32_t ID_BODY_COUNTER = 0x63B; // counts up twice a second, noise here

// --- Timing -----------------------------------------------------------------
constexpr int64_t MS = 1000;
constexpr int64_t BUS_ASLEEP_AFTER_US = 3000 * MS; // awake, the body IDs alone make ~35 frames/s
constexpr int64_t DRIVE_FRAME_FRESH_US = 1000 * MS;
constexpr int64_t ACK_TIMEOUT_US = 500 * MS;
constexpr int64_t REPLY_TIMEOUT_US = 700 * MS;
constexpr int64_t RETRY_PAUSE_US = 200 * MS;
constexpr int64_t WATCH_AFTER_US = 2000 * MS;
constexpr int MAX_ATTEMPTS = 3; // the first frame may only wake the car up

// --- State ------------------------------------------------------------------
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

enum class Reply { None, Positive, Negative };

Frame g_body[0x100]; // last payload of 0x600-0x6FF
Timed g_speed;
Timed g_gear;

int64_t g_lastFrameUs = 0;
int64_t g_awakeSinceUs = 0;
int64_t g_lastCommandUs = 0;
bool g_busAwake = false;
bool g_canRunning = false;

uint32_t g_replyId = 0; // 0 = not waiting for an answer
uint8_t g_requestSid = 0;
Reply g_reply = Reply::None;
uint8_t g_replyNrc = 0;

double seconds(int64_t us) { return us / 1e6; }

// --- Decoding ---------------------------------------------------------------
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
        default: return "unknown code";
    }
}

void printFrame(const char *tag, uint32_t id, const uint8_t *data, uint8_t len) {
    const int64_t now = esp_timer_get_time();
    char hex[17] = "";
    for (int i = 0; i < len; i++) snprintf(hex + 2 * i, 3, "%02x", data[i]);
    // Received frames are plain candump lines, readable by re/tools.
    Serial.printf("%s(%lu.%06lu) can0 %03lx#%s\n", tag, (unsigned long)(now / 1000000),
                  (unsigned long)(now % 1000000), (unsigned long)id, hex);
}

void printLocks() {
    const Frame &f = g_body[ID_LOCKS & 0xFF];
    if (!f.seen) {
        Serial.println("  locks: 0x638 not seen yet");
        return;
    }
    const uint8_t bits = f.data[2] & 0x1F;
    Serial.printf("  locks: 0x638 byte2 = %02x -> %s (to be confirmed: 1f = unlocked, 00 = locked)\n",
                  f.data[2], bits == 0x1F ? "all unlocked" : bits == 0 ? "all locked" : "mixed");
}

// What 0x638 did after a command: an old value must not pass for its outcome.
void printLockOutcome(const Frame &before, int64_t sentUs) {
    const Frame &f = g_body[ID_LOCKS & 0xFF];
    if (f.atUs <= sentUs) {
        Serial.println("  locks: 0x638 not heard after the command, look at the doors");
    } else if (!before.seen) {
        Serial.println("  locks: 0x638 heard for the first time, nothing to compare with");
        printLocks();
    } else if (before.data[2] == f.data[2]) {
        Serial.printf("  locks: 0x638 byte2 unchanged, %02x\n", f.data[2]);
    } else {
        Serial.printf("  locks: 0x638 byte2 CHANGED, %02x -> %02x\n", before.data[2], f.data[2]);
    }
}

void printDoors() {
    const Frame &f = g_body[ID_DOORS & 0xFF];
    if (!f.seen) {
        Serial.println("  doors: 0x620 not seen yet");
        return;
    }
    const uint8_t b = f.data[5]; // DOOR_OPEN_* in dbc/toyota_yaris_xp130_reversed.dbc
    const bool any = b & 0x3C;
    Serial.printf("  doors: %s%s%s%s%s\n", any ? "open:" : "all closed", b & 0x20 ? " FL" : "",
                  b & 0x10 ? " FR" : "", b & 0x04 ? " RL" : "", b & 0x08 ? " RR" : "");
}

void checkReply(const twai_message_t &m) {
    if (g_replyId == 0 || m.identifier != g_replyId || m.data_length_code < 4) return;
    if (m.data[0] != ECU_BODY) return;
    if (m.data[2] == SID_NEGATIVE && m.data[3] == g_requestSid && m.data_length_code >= 5) {
        if (m.data[4] == NRC_RESPONSE_PENDING) return; // the real answer follows
        g_reply = Reply::Negative;
        g_replyNrc = m.data[4];
    } else if (m.data[2] == g_requestSid + SID_POSITIVE_OFFSET) {
        g_reply = Reply::Positive;
    }
}

void handleFrame(const twai_message_t &m) {
    const int64_t now = esp_timer_get_time();
    if (!g_busAwake) {
        g_busAwake = true;
        g_awakeSinceUs = now;
        if (g_lastFrameUs == 0) {
            Serial.println("[bus] awake");
        } else {
            Serial.printf("[bus] awake, after %.1f s of silence\n", seconds(now - g_lastFrameUs));
        }
    }
    g_lastFrameUs = now;

    if (m.extd || m.rtr) return;
    const uint32_t id = m.identifier;
    const uint8_t len = m.data_length_code > 8 ? 8 : m.data_length_code;

    if (id == ID_SPEED && len >= 7) {
        g_speed = {now, (uint16_t)(m.data[5] << 8 | m.data[6])};
    } else if (id == ID_GEAR && len >= 6) {
        g_gear = {now, (uint16_t)(m.data[5] >> 4)};
    } else if (id >= 0x700) {
        printFrame("", id, m.data, len);
        checkReply(m);
    } else if (id >= 0x620 && id < 0x700 && id != ID_BODY_COUNTER) {
        Frame &f = g_body[id & 0xFF];
        f.atUs = now;
        if (f.seen && f.len == len && memcmp(f.data, m.data, len) == 0) return;
        f.seen = true;
        f.len = len;
        memcpy(f.data, m.data, len);
        printFrame("", id, m.data, len);
        if (id == ID_LOCKS) printLocks();
        if (id == ID_DOORS) printDoors();
    }
}

// --- Bus --------------------------------------------------------------------
void stopBus() {
    if (!g_canRunning) return;
    twai_stop(); // fails if the controller went bus-off; uninstalling is what counts
    twai_driver_uninstall();
    g_canRunning = false;
}

bool startBus(twai_mode_t mode) {
    stopBus();
    twai_general_config_t general =
        TWAI_GENERAL_CONFIG_DEFAULT((gpio_num_t)PIN_TWAI_TX, (gpio_num_t)PIN_TWAI_RX, mode);
    general.rx_queue_len = 128;
    general.tx_queue_len = mode == TWAI_MODE_NORMAL ? 1 : 0;
    general.alerts_enabled = TWAI_ALERT_TX_SUCCESS | TWAI_ALERT_BUS_OFF;
    twai_timing_config_t timing = TWAI_TIMING_CONFIG_500KBITS();
    twai_filter_config_t filter = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    if (twai_driver_install(&general, &timing, &filter) != ESP_OK) {
        Serial.println("[can] driver install failed");
        return false;
    }
    if (twai_start() != ESP_OK) {
        twai_driver_uninstall();
        Serial.println("[can] start failed");
        return false;
    }
    g_canRunning = true;
    return true;
}

void pollBus(uint32_t waitMs) {
    twai_message_t m;
    if (g_canRunning && twai_receive(&m, pdMS_TO_TICKS(waitMs)) == ESP_OK) handleFrame(m);

    const int64_t now = esp_timer_get_time();
    if (g_busAwake && now - g_lastFrameUs > BUS_ASLEEP_AFTER_US) {
        g_busAwake = false;
        Serial.printf("[bus] asleep: it was awake for %.1f s", seconds(g_lastFrameUs - g_awakeSinceUs));
        if (g_lastCommandUs != 0 && g_lastFrameUs > g_lastCommandUs) {
            Serial.printf(", last frame %.1f s after the last command",
                          seconds(g_lastFrameUs - g_lastCommandUs));
        }
        Serial.println();
    }
}

void pollFor(int64_t us) {
    const int64_t end = esp_timer_get_time() + us;
    while (esp_timer_get_time() < end) pollBus(10);
}

// Parked = standing still in P, or no powertrain on the bus at all (car off,
// or on but not READY). In the logs SPEED is exactly 0 at every standstill.
bool parked() {
    const int64_t now = esp_timer_get_time();
    const bool speedFresh = g_speed.atUs != 0 && now - g_speed.atUs < DRIVE_FRAME_FRESH_US;
    const bool gearFresh = g_gear.atUs != 0 && now - g_gear.atUs < DRIVE_FRAME_FRESH_US;
    if (speedFresh && g_speed.value != 0) return false;
    if (gearFresh && g_gear.value != 0) return false;
    return true;
}

// Queues the frame and waits until any node acknowledges it: that only says
// somebody is awake, not that the body ECU took the command. Until then the
// controller keeps repeating it by itself, which may also wake the bus.
bool transmitAcked(uint32_t id, const uint8_t (&data)[8]) {
    twai_message_t m = {};
    m.identifier = id;
    m.data_length_code = 8;
    memcpy(m.data, data, 8);
    printFrame("[tx] ", id, data, 8);
    if (twai_transmit(&m, 0) != ESP_OK) return false;

    const int64_t end = esp_timer_get_time() + ACK_TIMEOUT_US;
    while (esp_timer_get_time() < end) {
        pollBus(5);
        uint32_t alerts = 0;
        twai_read_alerts(&alerts, 0);
        if (alerts & TWAI_ALERT_TX_SUCCESS) return true;
        if (alerts & TWAI_ALERT_BUS_OFF) {
            Serial.println("[can] bus-off: check CANH/CANL and the bitrate");
            return false;
        }
    }
    return false;
}

void sendRequest(const char *what, uint32_t id, const uint8_t (&data)[8]) {
    Serial.printf("\n=== %s ===\n", what);
    if (g_busAwake) {
        Serial.println("[bus] awake before sending");
    } else if (g_lastFrameUs == 0) {
        Serial.println("[bus] silent since this board started");
    } else {
        Serial.printf("[bus] asleep for %.0f s before sending\n",
                      seconds(esp_timer_get_time() - g_lastFrameUs));
    }

    const Frame locksBefore = g_body[ID_LOCKS & 0xFF];
    const int64_t startedUs = esp_timer_get_time();
    g_replyId = id + 8;
    g_requestSid = data[2];
    g_reply = Reply::None;
    bool acked = false;
    int attempt = 0;

    while (attempt < MAX_ATTEMPTS && g_reply == Reply::None) {
        if (!parked()) {
            Serial.println("[refused] the car is moving or not in P");
            break;
        }
        attempt++;
        // A fresh driver each time also drops a frame nobody acknowledged.
        if (!startBus(TWAI_MODE_NORMAL)) break;
        g_lastCommandUs = esp_timer_get_time();
        if (!transmitAcked(id, data)) {
            Serial.printf("[tx] attempt %d: no acknowledge\n", attempt);
            stopBus();
            delay(RETRY_PAUSE_US / MS);
            continue;
        }
        acked = true;
        const int64_t end = esp_timer_get_time() + REPLY_TIMEOUT_US;
        while (g_reply == Reply::None && esp_timer_get_time() < end) pollBus(10);
    }

    if (acked) pollFor(WATCH_AFTER_US); // let 0x638 report the new state
    g_replyId = 0;
    startBus(TWAI_MODE_LISTEN_ONLY);
    if (attempt == 0) return;

    Serial.printf("--- result: %s ---\n", what);
    Serial.printf("  acknowledged on the bus: %s (attempts: %d)\n", acked ? "yes" : "NO", attempt);
    if (g_reply == Reply::Positive) {
        Serial.println("  answer: positive");
    } else if (g_reply == Reply::Negative) {
        Serial.printf("  answer: refused, code %02x (%s)\n", g_replyNrc, nrcName(g_replyNrc));
    } else {
        Serial.println("  answer: none");
    }
    if (g_requestSid == CMD_LOCK[2]) printLockOutcome(locksBefore, startedUs);
}

// --- Console ----------------------------------------------------------------
void printStatus() {
    Serial.println("\n--- status ---");
    if (g_lastFrameUs == 0) {
        Serial.println("  bus: nothing received since this board started");
    } else {
        Serial.printf("  bus: %s, last frame %.1f s ago\n", g_busAwake ? "awake" : "asleep",
                      seconds(esp_timer_get_time() - g_lastFrameUs));
    }
    Serial.printf("  sending: %s\n", parked() ? "allowed" : "blocked, moving or not in P");
    printLocks();
    printDoors();
}

void printHelp() {
    Serial.println(
        "\ndoor-lock-test -- listen-only until you type one of:\n"
        "  probe    harmless read, on 0x770 (known to answer) and on 0x750\n"
        "  lock     send the lock command (0x80 on the Prius)\n"
        "  unlock   send the unlock command (0x40 on the Prius)\n"
        "  status   bus, locks and doors\n"
        "Keep a window open and the key in your hand.");
}

void runCommand(const char *cmd) {
    if (strcmp(cmd, "lock") == 0) {
        sendRequest("lock (0x80)", ID_BODY_REQUEST, CMD_LOCK);
    } else if (strcmp(cmd, "unlock") == 0) {
        sendRequest("unlock (0x40)", ID_BODY_REQUEST, CMD_UNLOCK);
    } else if (strcmp(cmd, "probe") == 0) {
        sendRequest("probe on 0x770", ID_KNOWN_REQUEST, CMD_PROBE);
        sendRequest("probe on 0x750", ID_BODY_REQUEST, CMD_PROBE);
    } else if (strcmp(cmd, "status") == 0) {
        printStatus();
    } else {
        printHelp();
    }
}

void pollConsole() {
    static char line[16];
    static size_t len = 0;
    while (Serial.available() > 0) {
        const char c = (char)Serial.read();
        if (c == '\r') continue;
        if (c != '\n') {
            // An overlong line is cut and matches no command.
            if (len < sizeof(line) - 1) line[len++] = (char)tolower(c);
            continue;
        }
        line[len] = '\0';
        len = 0;
        runCommand(line);
    }
}

} // namespace

void setup() {
    Serial.begin(115200);
    printHelp();
    startBus(TWAI_MODE_LISTEN_ONLY);
}

void loop() {
    if (!g_canRunning) delay(10);
    pollBus(10);
    pollConsole();
}
