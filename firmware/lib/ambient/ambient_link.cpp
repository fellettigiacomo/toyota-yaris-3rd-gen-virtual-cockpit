#include "ambient_link.h"

#include <Arduino.h>
#include <WiFi.h>
#include <atomic>
#include <cstring>
#include <esp_idf_version.h>
#include <esp_now.h>
#include <esp_random.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace AmbientLink {

namespace {

// WLED's WiZmote message (wled00/remote.cpp): exactly 13 bytes or WLED drops
// it, first byte 0x81 ("program", any button but ON), sequence LSB first.
struct __attribute__((packed)) WizMotePacket {
    uint8_t program;
    uint8_t seq[4];
    uint8_t dt1;
    uint8_t button;
    uint8_t dt2;
    uint8_t batLevel;
    uint8_t pad[4];
};
static_assert(sizeof(WizMotePacket) == 13, "WLED requires exactly 13 bytes");

constexpr uint32_t kAckWaitMs = 60;       // one try: send, wait for the radio's verdict
constexpr uint32_t kRetryGapMs = 120;     // between tries of one command
constexpr uint32_t kGiveUpMs = 2000;      // one command (or presence check) is retried this long
constexpr uint32_t kCommandGapMs = 100;   // WLED holds one pending button: space them
constexpr uint32_t kRescanDelayMs = 3000; // between scans while WLED is not found
constexpr uint32_t kScanMsPerChannel = 120;
// WLED goes deaf for a second or two now and then (in the car it keeps
// looking for its absent home WiFi, off its AP's channel), so one missed
// check means nothing: the link is called lost only after kLostMs of
// silence, and the channel is only searched again after kRescanSilenceMs
// (WLED's AP channel is fixed, so that is a last resort).
constexpr uint32_t kHeartbeatMs = 3000;      // idle: check WLED is still there this often
constexpr uint32_t kLostMs = 8000;           // silence -> Status::NoAck
constexpr uint32_t kRescanSilenceMs = 20000; // silence -> scan again, then this often

constexpr int16_t kEmpty = -1;
std::atomic<int16_t> g_pendingScene{kEmpty};
std::atomic<int16_t> g_pendingBri{kEmpty};
std::atomic<int16_t> g_pendingRaw{kEmpty};

std::atomic<Status> g_status{Status::Searching};
std::atomic<int> g_channel{0};
std::atomic<bool> g_rescan{false};
uint8_t g_peer[6] = {};
portMUX_TYPE g_peerMux = portMUX_INITIALIZER_UNLOCKED;

const char *g_ssid = "";
uint32_t g_seq = 0;
TaskHandle_t g_task = nullptr;

enum : uint32_t { kNotifyAck = 1, kNotifyFail = 2 };

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)
void onSent(const wifi_tx_info_t *, esp_now_send_status_t st) {
#else
void onSent(const uint8_t *, esp_now_send_status_t st) {
#endif
    if (g_task) xTaskNotify(g_task, st == ESP_NOW_SEND_SUCCESS ? kNotifyAck : kNotifyFail, eSetValueWithOverwrite);
}

bool findWled() {
    Serial.printf("[ambient] scanning for \"%s\"...\n", g_ssid);
    int n = WiFi.scanNetworks(false, true, false, kScanMsPerChannel);
    bool found = false;
    for (int i = 0; i < n && !found; i++) {
        if (WiFi.SSID(i) != g_ssid) continue;
        int ch = WiFi.channel(i);
        const uint8_t *bssid = WiFi.BSSID(i);

        esp_now_del_peer(g_peer); // harmless if absent
        portENTER_CRITICAL(&g_peerMux);
        memcpy(g_peer, bssid, 6);
        portEXIT_CRITICAL(&g_peerMux);

        esp_wifi_set_channel(static_cast<uint8_t>(ch), WIFI_SECOND_CHAN_NONE);
        esp_now_peer_info_t peer = {};
        memcpy(peer.peer_addr, g_peer, 6);
        peer.channel = 0; // the current one, just set
        peer.ifidx = WIFI_IF_STA;
        peer.encrypt = false;
        if (esp_now_add_peer(&peer) != ESP_OK) {
            Serial.println("[ambient] esp_now_add_peer failed");
            break;
        }
        g_channel = ch;
        found = true;
        Serial.printf("[ambient] WLED at %02X:%02X:%02X:%02X:%02X:%02X, channel %d, %d dBm\n", g_peer[0],
                      g_peer[1], g_peer[2], g_peer[3], g_peer[4], g_peer[5], ch, WiFi.RSSI(i));
    }
    WiFi.scanDelete();
    if (!found) Serial.println("[ambient] not found");
    return found;
}

// Sends `len` bytes once and waits for the radio's verdict.
bool sendOnce(const uint8_t *data, size_t len) {
    xTaskNotifyStateClear(nullptr);
    if (esp_now_send(g_peer, data, len) != ESP_OK) return false;
    uint32_t result = 0;
    return xTaskNotifyWait(0, UINT32_MAX, &result, pdMS_TO_TICKS(kAckWaitMs)) == pdTRUE && result == kNotifyAck;
}

// Sends `len` bytes, retrying until the radio reports an ack or kGiveUpMs
// passes. Returns the number of tries it took, 0 if none was acknowledged.
int sendRetried(const uint8_t *data, size_t len, uint32_t &elapsedMs) {
    uint32_t start = millis();
    int tries = 0;
    do {
        tries++;
        if (sendOnce(data, len)) {
            elapsedMs = millis() - start;
            return tries;
        }
        vTaskDelay(pdMS_TO_TICKS(kRetryGapMs));
    } while (millis() - start < kGiveUpMs);
    elapsedMs = millis() - start;
    return 0;
}

// Presence check: a 1-byte frame. WLED drops it (too short for any of its
// ESP-NOW formats), but the radio still acknowledges it.
bool probe() {
    static const uint8_t kProbe[1] = {0x00};
    uint32_t ms = 0;
    int tries = sendRetried(kProbe, sizeof(kProbe), ms);
    if (tries > 1) Serial.printf("[ambient] heartbeat ok (try %d, %lu ms)\n", tries, static_cast<unsigned long>(ms));
    return tries > 0;
}

// One command, retried with the same sequence number (WLED drops a repeat of
// the last sequence it took, so a retry never runs twice). True if acknowledged.
bool sendCode(uint8_t code) {
    WizMotePacket p = {};
    p.program = 0x81;
    g_seq++;
    for (int i = 0; i < 4; i++) p.seq[i] = static_cast<uint8_t>(g_seq >> (8 * i));
    p.dt1 = 0x20;
    p.button = code;
    p.dt2 = 0x01;
    p.batLevel = 100;

    uint32_t ms = 0;
    int tries = sendRetried(reinterpret_cast<const uint8_t *>(&p), sizeof(p), ms);
    if (tries > 0)
        Serial.printf("[ambient] code %u ok (try %d, %lu ms)\n", code, tries, static_cast<unsigned long>(ms));
    else
        Serial.printf("[ambient] code %u: no ack for %lu ms, will retry\n", code, static_cast<unsigned long>(ms));
    return tries > 0;
}

// Puts an unacknowledged command back, unless a newer one of its kind came in.
void restore(int16_t code, std::atomic<int16_t> &slot) {
    int16_t expected = kEmpty;
    slot.compare_exchange_strong(expected, code);
}

void linkTask(void *) {
    uint32_t lastContactMs = 0; // last ack of any kind
    uint32_t lastProbeMs = 0;
    uint32_t lastScanMs = 0;

    auto contact = [&] {
        if (g_status == Status::NoAck)
            Serial.printf("[ambient] WLED answering again after %lu ms\n",
                          static_cast<unsigned long>(millis() - lastContactMs));
        g_status = Status::Ok;
        lastContactMs = millis();
    };

    for (;;) {
        if (g_rescan.exchange(false)) {
            g_channel = 0;
            g_status = Status::Searching;
        }
        if (g_channel == 0) {
            if (!findWled()) {
                vTaskDelay(pdMS_TO_TICKS(kRescanDelayMs));
                continue;
            }
            // Found: Searching until the first ack, NoAck if none comes
            // (most likely this board missing from WLED's Linked MACs).
            lastContactMs = lastScanMs = lastProbeMs = millis();
            if (probe()) contact();
        }

        // Which slot did it come from? Needed to put it back on failure.
        std::atomic<int16_t> *slot = nullptr;
        int16_t code = kEmpty;
        for (auto *s : {&g_pendingScene, &g_pendingBri, &g_pendingRaw}) {
            code = s->exchange(kEmpty);
            if (code != kEmpty) {
                slot = s;
                break;
            }
        }

        if (slot) {
            if (sendCode(static_cast<uint8_t>(code))) {
                contact();
                vTaskDelay(pdMS_TO_TICKS(kCommandGapMs));
            } else {
                restore(code, *slot); // retried next round, on the same channel
            }
        } else if (millis() - lastContactMs >= kHeartbeatMs && millis() - lastProbeMs >= kHeartbeatMs) {
            lastProbeMs = millis();
            if (probe()) contact();
        } else {
            vTaskDelay(pdMS_TO_TICKS(20));
        }

        uint32_t silentMs = millis() - lastContactMs;
        if (silentMs >= kLostMs && g_status != Status::NoAck) {
            Serial.printf("[ambient] no answer for %lu ms\n", static_cast<unsigned long>(silentMs));
            g_status = Status::NoAck;
        }
        if (silentMs >= kRescanSilenceMs && millis() - lastScanMs >= kRescanSilenceMs) {
            // Has WLED moved channel? Keep the old one if it is not seen.
            lastScanMs = millis();
            int known = g_channel;
            if (!findWled()) esp_wifi_set_channel(static_cast<uint8_t>(known), WIFI_SECOND_CHAN_NONE);
        }
    }
}

} // namespace

void begin(const char *wledSsid, int core, unsigned priority) {
    g_ssid = wledSsid;
    g_seq = esp_random(); // WLED ignores a repeat of its last sequence: never restart at a fixed value

    WiFi.mode(WIFI_STA);
    WiFi.disconnect(false, false); // station mode only for the radio: never join a network
    esp_wifi_set_ps(WIFI_PS_NONE); // keep the radio listening: no modem sleep between packets
    if (esp_now_init() != ESP_OK) {
        Serial.println("[ambient] esp_now_init failed");
        return;
    }
    esp_now_register_send_cb(onSent);
    Serial.printf("[ambient] this board: %s (add it to WLED's Linked MACs)\n", WiFi.macAddress().c_str());

    xTaskCreatePinnedToCore(linkTask, "ambient", 4096, nullptr, priority, &g_task,
                            core < 0 ? tskNO_AFFINITY : static_cast<BaseType_t>(core));
}

void sendScene(uint8_t code) { g_pendingScene = code; }
void sendBrightness(uint8_t code) { g_pendingBri = code; }
void sendRaw(uint8_t code) { g_pendingRaw = code; }

Status status() { return g_status; }
int channel() { return g_channel; }

bool peerMac(uint8_t out[6]) {
    if (g_channel == 0) return false;
    portENTER_CRITICAL(&g_peerMux);
    memcpy(out, g_peer, 6);
    portEXIT_CRITICAL(&g_peerMux);
    return true;
}

void rescan() { g_rescan = true; }

const char *statusName(Status s) {
    switch (s) {
    case Status::Searching: return "searching";
    case Status::Ok: return "ok";
    case Status::NoAck: return "no-ack";
    }
    return "?";
}

} // namespace AmbientLink
