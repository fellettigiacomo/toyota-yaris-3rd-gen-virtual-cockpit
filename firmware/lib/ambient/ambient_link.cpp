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

std::atomic<Status> g_status{Status::Searching};
std::atomic<int> g_channel{0};
uint8_t g_peer[6] = {};

std::atomic<bool> g_pauseReq{false};
std::atomic<bool> g_parked{false};
std::atomic<bool> g_keepChannel{false};

// WLED's AP name: set from the maintenance task, read by the link task.
char g_ssid[33] = {};
portMUX_TYPE g_ssidLock = portMUX_INITIALIZER_UNLOCKED;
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

uint8_t radioChannel() {
    uint8_t primary = 0;
    wifi_second_chan_t second = WIFI_SECOND_CHAN_NONE;
    esp_wifi_get_channel(&primary, &second);
    return primary;
}

bool findWled() {
    // While the channel is held (an access point of the cockpit's own is
    // up), WLED only counts on that channel: moving would take the AP along.
    bool keep = g_keepChannel;
    uint8_t held = keep ? radioChannel() : 0;
    char ssid[sizeof(g_ssid)];
    taskENTER_CRITICAL(&g_ssidLock);
    memcpy(ssid, g_ssid, sizeof(ssid));
    taskEXIT_CRITICAL(&g_ssidLock);
    int n = WiFi.scanNetworks(false, true, false, kScanMsPerChannel);
    bool found = false;
    for (int i = 0; i < n && !found; i++) {
        if (WiFi.SSID(i) != ssid) continue;
        int ch = WiFi.channel(i);
        if (keep && ch != held) continue;
        const uint8_t *bssid = WiFi.BSSID(i);

        esp_now_del_peer(g_peer); // harmless if absent
        memcpy(g_peer, bssid, 6);

        if (!keep) esp_wifi_set_channel(static_cast<uint8_t>(ch), WIFI_SECOND_CHAN_NONE);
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
    }
    WiFi.scanDelete();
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
// passes. True if acknowledged.
bool sendRetried(const uint8_t *data, size_t len) {
    uint32_t start = millis();
    do {
        if (sendOnce(data, len)) return true;
        vTaskDelay(pdMS_TO_TICKS(kRetryGapMs));
    } while (millis() - start < kGiveUpMs);
    return false;
}

// Presence check: a 1-byte frame. WLED drops it (too short for any of its
// ESP-NOW formats), but the radio still acknowledges it.
bool probe() {
    static const uint8_t kProbe[1] = {0x00};
    return sendRetried(kProbe, sizeof(kProbe));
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

    return sendRetried(reinterpret_cast<const uint8_t *>(&p), sizeof(p));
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
        g_status = Status::Ok;
        lastContactMs = millis();
    };

    for (;;) {
        if (g_pauseReq) {
            // Maintenance has the radio: touch nothing. The slots keep
            // whatever comes in meanwhile.
            g_parked = true;
            vTaskDelay(pdMS_TO_TICKS(50));
            lastContactMs = lastScanMs = lastProbeMs = millis(); // no silence counted while away
            continue;
        }
        g_parked = false;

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
        for (auto *s : {&g_pendingScene, &g_pendingBri}) {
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
        if (silentMs >= kLostMs) g_status = Status::NoAck;
        if (silentMs >= kRescanSilenceMs && millis() - lastScanMs >= kRescanSilenceMs) {
            // Has WLED moved channel? Keep the old one if it is not seen.
            lastScanMs = millis();
            int known = g_channel;
            if (!findWled() && !g_keepChannel) esp_wifi_set_channel(static_cast<uint8_t>(known), WIFI_SECOND_CHAN_NONE);
        }
    }
}

} // namespace

void setSsid(const char *wledSsid) {
    taskENTER_CRITICAL(&g_ssidLock);
    strncpy(g_ssid, wledSsid, sizeof(g_ssid) - 1);
    g_ssid[sizeof(g_ssid) - 1] = '\0';
    taskEXIT_CRITICAL(&g_ssidLock);
}

void begin(const char *wledSsid, int core, unsigned priority) {
    setSsid(wledSsid);
    g_seq = esp_random(); // WLED ignores a repeat of its last sequence: never restart at a fixed value

    WiFi.mode(WIFI_STA);
    WiFi.disconnect(false, false); // station mode only for the radio: never join a network
    esp_wifi_set_ps(WIFI_PS_NONE); // keep the radio listening: no modem sleep between packets
    if (esp_now_init() != ESP_OK) {
        Serial.println("[ambient] esp_now_init failed");
        return;
    }
    esp_now_register_send_cb(onSent);
    // WiFi.macAddress() can still read zeros this early: ask the driver.
    uint8_t mac[6] = {};
    esp_wifi_get_mac(WIFI_IF_STA, mac);
    Serial.printf("[ambient] this board: %02X:%02X:%02X:%02X:%02X:%02X (add it to WLED's Linked MACs)\n", mac[0],
                  mac[1], mac[2], mac[3], mac[4], mac[5]);

    xTaskCreatePinnedToCore(linkTask, "ambient", 4096, nullptr, priority, &g_task,
                            core < 0 ? tskNO_AFFINITY : static_cast<BaseType_t>(core));
}

void pause() {
    g_pauseReq = true;
    if (!g_task) return;
    // The longest thing the task can be in the middle of: a channel scan
    // (~14 x kScanMsPerChannel) or a send retried for kGiveUpMs.
    uint32_t start = millis();
    while (!g_parked && millis() - start < 4000) vTaskDelay(pdMS_TO_TICKS(20));
}

void resume(bool keepChannel) {
    g_keepChannel = keepChannel;
    if (!keepChannel) {
        // Wherever maintenance left the radio, WLED is looked for afresh.
        g_channel = 0;
        g_status = Status::Searching;
    }
    g_parked = false;
    g_pauseReq = false;
}

int channel() { return g_channel; }

void sendScene(uint8_t code) { g_pendingScene = code; }
void sendBrightness(uint8_t code) { g_pendingBri = code; }

Status status() { return g_status; }

const char *statusName(Status s) {
    switch (s) {
    case Status::Searching: return "searching";
    case Status::Ok: return "ok";
    case Status::NoAck: return "no-ack";
    }
    return "?";
}

} // namespace AmbientLink
