// The key: it says that it is there while it is being carried, and answers what
// the cockpit asks it. All it decides is when to talk (firmware/lib/keyless/fob.h);
// what is near, what is far, and what to do about it is the cockpit's business.
//
// Everything happens in loop(), four times a second and whenever Bluetooth has
// something. Bluetooth's own task only passes on what comes in.

#include "board.h"
#include "motion.h"
#include "secret_store.h"
#include "version.h"

#include "aes_cmac.h"
#include "fob.h"
#include "protocol.h"

#include <Adafruit_TinyUSB.h>
#include <Arduino.h>
#include <bluefruit.h>

#include <cstring>

using namespace Keyless;

namespace {

constexpr uint32_t kPollMs = 250; // how often the motion sensor's line is looked at
constexpr uint32_t kLedPollMs = 25;
constexpr uint16_t kAdvertUnits = 400; // x 0.625 ms = 250 ms
constexpr int8_t kTxPowerDbm = 8;      // as much as there is
constexpr uint32_t kBatteryEveryMs = 60000;
constexpr uint16_t kBatteryLowMv = 3500;
constexpr uint32_t kSensorCheckEveryMs = 300000;
constexpr uint32_t kMuteForMs = 30000; // should be advertising and cannot: restart

// --- across resets -------------------------------------------------------------

// Set while the motion sensor is being started, to how many times that has been
// tried: a bus that hangs has Wire waiting for ever, until the watchdog ends it.
// After two of those in a row the sensor is left alone until the next reset, so
// that at least the red light gets its turn.
constexpr uint32_t kSensorStarting = 0x4D4F5600;
constexpr uint32_t kSensorTries = 2;
constexpr uint32_t kSensorForgivenMs = 3600000;
__attribute__((section(".noinit"))) uint32_t g_sensorMark;
bool g_sensorLeftAlone = false;
uint32_t g_sensorHung = 0; // watchdog resets in a row while talking to it

// --- state -----------------------------------------------------------------------

Fob g_fob;
bool g_radioWorks = false;
bool g_paired = false;
uint8_t g_secret[kSecretSize];

uint8_t g_faults = 0;
uint8_t g_resetReason = 0;
uint16_t g_batteryMv = 0;
uint32_t g_batteryReadMs = 0;
uint32_t g_startMs = 0;

uint16_t g_link = BLE_CONN_HANDLE_INVALID;
bool g_lesc = false; // this connection was encrypted by LE Secure Connections
bool g_nonceKnown = false;
uint8_t g_nonce[kNonceSize]; // of the last challenge on this connection
bool g_noticeDue = false;

int g_advertised = -1; // the status being advertised, -1: nothing is
uint32_t g_muteSinceMs = 0;

// --- Bluetooth --------------------------------------------------------------------

const Uuid kService = uuid(kUuidService);
const Uuid kChallenge = uuid(kUuidChallenge);
const Uuid kAnswer = uuid(kUuidAnswer);
const Uuid kPairing = uuid(kUuidPairing);
const Uuid kInfo = uuid(kUuidInfo);

BLEService g_service(kService.bytes);
BLECharacteristic g_challenge(kChallenge.bytes);
BLECharacteristic g_answer(kAnswer.bytes);
BLECharacteristic g_pairing(kPairing.bytes);
BLECharacteristic g_info(kInfo.bytes);

struct Event {
    enum class Type : uint8_t { Connected, Disconnected, Secured, Challenge, Pairing };
    Type type;
    uint8_t length;
    uint16_t link;
    uint8_t data[20];
};
QueueHandle_t g_events = nullptr;

// In Bluetooth's task, after the library has done its part.
void onBleEvent(ble_evt_t *evt) {
    Event e = {};
    e.link = evt->evt.common_evt.conn_handle;
    switch (evt->header.evt_id) {
    case BLE_GAP_EVT_CONNECTED: e.type = Event::Type::Connected; break;
    case BLE_GAP_EVT_DISCONNECTED: e.type = Event::Type::Disconnected; break;
    case BLE_GAP_EVT_AUTH_STATUS: {
        const ble_gap_evt_auth_status_t &status = evt->evt.gap_evt.params.auth_status;
        if (status.auth_status != BLE_GAP_SEC_STATUS_SUCCESS || !status.lesc) return;
        e.type = Event::Type::Secured;
        break;
    }
    case BLE_GATTS_EVT_WRITE: {
        const ble_gatts_evt_write_t &w = evt->evt.gatts_evt.params.write;
        if (w.op != BLE_GATTS_OP_WRITE_REQ && w.op != BLE_GATTS_OP_WRITE_CMD) return;
        if (w.len > sizeof(e.data)) return;
        if (w.handle == g_challenge.handles().value_handle) {
            e.type = Event::Type::Challenge;
        } else if (w.handle == g_pairing.handles().value_handle) {
            e.type = Event::Type::Pairing;
        } else {
            return;
        }
        e.length = static_cast<uint8_t>(w.len);
        memcpy(e.data, w.data, w.len);
        break;
    }
    default: return;
    }
    xQueueSend(g_events, &e, 0); // full: loop() notices a missing one by itself
    wipe(e.data, sizeof(e.data));
}

bool startBluetooth() {
    Bluefruit.autoConnLed(false);
    if (!Bluefruit.begin(1, 0)) return false;
    Board::useDcDc();
    Bluefruit.setTxPower(kTxPowerDbm);
    Bluefruit.setName(kDeviceName);
    Bluefruit.setEventCallback(onBleEvent);

    g_service.begin();
    g_challenge.setProperties(CHR_PROPS_WRITE | CHR_PROPS_WRITE_WO_RESP);
    g_challenge.setPermission(SECMODE_NO_ACCESS, SECMODE_OPEN);
    g_challenge.setMaxLen(kChallengeSize);
    g_answer.setProperties(CHR_PROPS_NOTIFY);
    g_answer.setPermission(SECMODE_OPEN, SECMODE_NO_ACCESS);
    g_answer.setMaxLen(kAnswerSize);
    // The SoftDevice refuses this one on a link that is not encrypted. That it is
    // so by LE Secure Connections is checked in onPairing().
    g_pairing.setProperties(CHR_PROPS_WRITE);
    g_pairing.setPermission(SECMODE_NO_ACCESS, SECMODE_ENC_NO_MITM);
    g_pairing.setMaxLen(kPairingSize);
    g_info.setProperties(CHR_PROPS_READ);
    g_info.setPermission(SECMODE_OPEN, SECMODE_NO_ACCESS);
    g_info.setFixedLen(kInfoSize);
    if (g_challenge.begin() != ERROR_NONE || g_answer.begin() != ERROR_NONE || g_pairing.begin() != ERROR_NONE ||
        g_info.begin() != ERROR_NONE) {
        return false;
    }

    Bluefruit.Advertising.restartOnDisconnect(false); // loop() sees to it
    Bluefruit.Advertising.setInterval(kAdvertUnits, kAdvertUnits);
    Bluefruit.Advertising.setFastTimeout(0);
    Bluefruit.ScanResponse.addName();
    return true;
}

uint8_t advertStatus() {
    uint8_t status = 0;
    if (g_fob.pairingOpen()) status |= AdvertStatus::kPairingOpen;
    if (g_fob.state() == Fob::State::Resting) status |= AdvertStatus::kResting;
    if (g_paired) status |= AdvertStatus::kPaired;
    return status;
}

// Advertises what is to be advertised now, if anything. A connection stops it.
void updateAdvertising(uint32_t nowMs) {
    if (g_fob.isConnected()) {
        g_advertised = -1;
        g_muteSinceMs = nowMs;
        return;
    }
    if (g_fob.state() == Fob::State::Silent) {
        if (g_advertised >= 0 && Bluefruit.Advertising.isRunning()) Bluefruit.Advertising.stop();
        g_advertised = -1;
        g_muteSinceMs = nowMs;
        return;
    }
    const uint8_t status = advertStatus();
    if (g_advertised == status && Bluefruit.Advertising.isRunning()) {
        g_muteSinceMs = nowMs;
        return;
    }
    // Its data can only be changed while it is stopped.
    if (Bluefruit.Advertising.isRunning()) Bluefruit.Advertising.stop();
    uint8_t data[31];
    const size_t length = encodeAdvert(status, data);
    Bluefruit.Advertising.setData(data, static_cast<uint8_t>(length));
    g_advertised = Bluefruit.Advertising.start(0) ? status : -1;
}

bool notify(const uint8_t (&data)[kAnswerSize]) {
    uint16_t length = kAnswerSize;
    ble_gatts_hvx_params_t p = {};
    p.handle = g_answer.handles().value_handle;
    p.type = BLE_GATT_HVX_NOTIFICATION;
    p.p_len = &length;
    p.p_data = data;
    return sd_ble_gatts_hvx(g_link, &p) == NRF_SUCCESS;
}

// --- what is said -------------------------------------------------------------------

Report report() {
    Report r;
    if (g_fob.state() != Fob::State::Talking) r.flags |= Report::kResting;
    if (g_faults) r.flags |= Report::kFault;
    if (Board::onUsbPower()) r.flags |= Report::kCharging;
    r.motion = g_fob.motion();
    r.battery = batteryPercent(g_batteryMv);
    int8_t rssi = 0;
    uint8_t channel = 0;
    if (sd_ble_gap_rssi_get(g_link, &rssi, &channel) == NRF_SUCCESS) r.rssi = rssi;
    return r;
}

void updateInfo(uint32_t nowMs) {
    Info info;
    info.major = kVersionMajor;
    info.minor = kVersionMinor;
    info.patch = kVersionPatch;
    info.battery = batteryPercent(g_batteryMv);
    info.batteryMv = g_batteryMv;
    info.faults = g_faults;
    if (g_paired) info.flags |= Info::kPaired;
    if (g_fob.pairingOpen()) info.flags |= Info::kPairingOpen;
    info.resetReason = g_resetReason;
    const uint32_t minutes = (nowMs - g_startMs) / 60000;
    info.upMinutes = minutes > 0xFFFF ? 0xFFFF : static_cast<uint16_t>(minutes);
    memcpy(info.build, REMOTE_COMMIT "????", sizeof(info.build));
    uint8_t data[kInfoSize];
    encodeInfo(info, data);
    g_info.write(data, sizeof(data));
}

void readBattery(uint32_t nowMs) {
    g_batteryReadMs = nowMs;
    g_batteryMv = Board::batteryMv();
    if (g_batteryMv < kBatteryLowMv && !Board::onUsbPower()) {
        g_faults |= Info::kFaultBattery;
    } else {
        g_faults &= ~Info::kFaultBattery;
    }
}

// --- what comes in --------------------------------------------------------------------

void onConnected(uint16_t link, uint32_t nowMs) {
    g_link = link;
    g_lesc = false;
    g_nonceKnown = false;
    g_noticeDue = false;
    g_fob.connected(nowMs);
    // So that the cockpit measures the same strength as from the advertisements.
    sd_ble_gap_tx_power_set(BLE_GAP_TX_POWER_ROLE_CONN, link, kTxPowerDbm);
    sd_ble_gap_rssi_start(link, BLE_GAP_RSSI_THRESHOLD_INVALID, 0);
    updateInfo(nowMs);
}

void onDisconnected() {
    g_link = BLE_CONN_HANDLE_INVALID;
    g_lesc = false;
    g_nonceKnown = false;
    g_noticeDue = false;
    g_fob.disconnected();
}

void onChallenge(const Event &e, uint32_t nowMs) {
    Purpose purpose;
    uint8_t nonce[kNonceSize];
    if (!g_paired || !decodeChallenge(e.data, e.length, purpose, nonce)) return;
    g_fob.challenged(nowMs);
    memcpy(g_nonce, nonce, sizeof(g_nonce));
    g_nonceKnown = true;
    uint8_t answer[kAnswerSize];
    encodeAnswer(g_secret, purpose, nonce, report(), answer);
    notify(answer); // not taken: the cockpit asks again
}

void onPairing(Event &e, uint32_t nowMs) {
    uint8_t secret[kSecretSize];
    if (g_lesc && g_fob.pairingOpen() && decodePairing(e.data, e.length, secret)) {
        if (SecretStore::save(secret)) {
            memcpy(g_secret, secret, sizeof(g_secret));
            g_paired = true;
            g_faults &= ~Info::kFaultStorage;
            g_fob.paired();
        } else {
            g_faults |= Info::kFaultStorage;
        }
        g_fob.challenged(nowMs);
        updateInfo(nowMs);
    }
    wipe(secret, sizeof(secret));
    wipe(e.data, sizeof(e.data));
    // The SoftDevice has kept what was written: nobody can read it, and it goes.
    const uint8_t nothing[kPairingSize] = {};
    g_pairing.write(nothing, sizeof(nothing));
}

void handle(Event &e, uint32_t nowMs) {
    if (e.type == Event::Type::Connected) return onConnected(e.link, nowMs);
    if (e.link != g_link) return;
    switch (e.type) {
    case Event::Type::Disconnected: onDisconnected(); break;
    case Event::Type::Secured:
        g_lesc = true;
        g_fob.challenged(nowMs); // no stranger: give it time
        break;
    case Event::Type::Challenge: onChallenge(e, nowMs); break;
    case Event::Type::Pairing: onPairing(e, nowMs); break;
    default: break;
    }
}

// --- the motion sensor ----------------------------------------------------------------

constexpr uint8_t kSensorFaults = Info::kFaultMotionSensor | Info::kFaultMotionInterrupt;

// Whatever hangs in here takes the board down, and is counted at the next start.
struct SensorMark {
    SensorMark() { g_sensorMark = kSensorStarting + g_sensorHung + 1; }
    ~SensorMark() { g_sensorMark = 0; }
};

void startSensor(bool afterWatchdog) {
    const uint32_t tried = g_sensorMark - kSensorStarting;
    const uint32_t hung = afterWatchdog && tried <= kSensorTries ? tried : 0;
    if (hung >= kSensorTries) {
        g_sensorLeftAlone = true;
        g_faults |= Info::kFaultMotionSensor;
        return;
    }
    g_sensorHung = hung;
    const SensorMark mark;
    g_faults |= Motion::begin();
}

// Without it the key falls silent for good, and nobody would know why: one that
// has lost its settings, or does not answer any more, is started again.
void checkSensor() {
    if (g_sensorLeftAlone) return;
    const SensorMark mark;
    if (Motion::healthy()) return;
    const uint8_t faults = Motion::restart();
    g_faults = static_cast<uint8_t>((g_faults & ~kSensorFaults) | faults);
}

// --- time ----------------------------------------------------------------------------

// millis() jumps when the tick count behind it comes round, after 48 days: this
// one runs through all 32 bits, as the differences taken everywhere expect.
uint32_t nowMs() {
    static uint64_t ticks = 0;
    static uint32_t last = 0;
    const uint32_t count = xTaskGetTickCount();
    ticks += static_cast<uint32_t>(count - last);
    last = count;
    return static_cast<uint32_t>(ticks * 1000 / configTICK_RATE_HZ);
}

// RESETREAS in one byte: bits 0 to 3 as they are (reset button, watchdog,
// software, lockup), bits 16 to 19 (out of System OFF) above them. 0: power-on.
uint8_t foldResetReason(uint32_t reason) {
    return static_cast<uint8_t>((reason & 0x0F) | (reason >> 16 & 0x0F) << 4);
}

} // namespace

void setup() {
    const uint32_t reason = readResetReason();
    g_resetReason = foldResetReason(reason);
    // By itself, that is, or after its file was copied; a press of the button and
    // power coming on look different.
    const bool byItself =
        reason & (POWER_RESETREAS_DOG_Msk | POWER_RESETREAS_LOCKUP_Msk | POWER_RESETREAS_SREQ_Msk);

    Board::startWatchdog();
    Board::feedWatchdog();
    Board::begin();

    if (!cmacSelfTest()) g_faults |= Info::kFaultCrypto;

    startSensor(reason & POWER_RESETREAS_DOG_Msk);

    switch (SecretStore::load(g_secret)) {
    case SecretStore::Found::Secret: g_paired = true; break;
    case SecretStore::Found::Damaged: g_faults |= Info::kFaultStorage; break;
    case SecretStore::Found::Nothing: break;
    }

    g_events = xQueueCreate(12, sizeof(Event));
    g_radioWorks = g_events && startBluetooth();
    if (!g_radioWorks) g_faults |= Info::kFaultBluetooth;

    // The first reading comes with Bluetooth on: that is the voltage under load.
    g_startMs = nowMs();
    readBattery(g_startMs);
    g_fob.start(g_startMs, !byItself); // nobody asked for a pairing then
    if (g_radioWorks) updateInfo(g_startMs);
    Board::feedWatchdog();
}

void loop() {
    static uint32_t polledMs = 0;
    static uint32_t checkedMs = 0;
    static bool ledDone = false;

    uint32_t now = nowMs();
    Event e;
    while (g_radioWorks && xQueueReceive(g_events, &e, 0) == pdTRUE) handle(e, now);
    // A lost event must not leave it believing that somebody is still there.
    if (g_fob.isConnected() && !Bluefruit.connected()) onDisconnected();

    if (now - polledMs >= kPollMs) {
        polledMs = now;
        if (!g_sensorLeftAlone) {
            const SensorMark mark;
            if (Motion::moved()) g_fob.moved(now);
        }
        if (now - g_startMs >= kSensorForgivenMs) g_sensorHung = 0;
    }
    if (now - checkedMs >= kSensorCheckEveryMs) {
        checkedMs = now;
        checkSensor();
    }
    g_fob.tick(now);

    if (g_radioWorks) {
        if (g_fob.takeNotice()) g_noticeDue = true;
        if (g_fob.state() == Fob::State::Talking) g_noticeDue = false; // moving again meanwhile
        if (g_noticeDue && g_nonceKnown) {
            uint8_t notice[kAnswerSize];
            encodeNotice(g_secret, g_nonce, report(), notice);
            if (notify(notice)) g_noticeDue = false;
        }
        if (g_fob.shouldDrop(now)) sd_ble_gap_disconnect(g_link, BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
        updateAdvertising(now);
        if (now - g_muteSinceMs >= kMuteForMs) NVIC_SystemReset();
        if (g_fob.state() != Fob::State::Silent && now - g_batteryReadMs >= kBatteryEveryMs) {
            readBattery(now);
            updateInfo(now);
        }
    }

    if (!ledDone) {
        const Led led = ledAtReset(g_faults, now - g_startMs);
        Board::led(led);
        ledDone = led == Led::Done;
    }
    Board::feedWatchdog();

    // Until the next look at the sensor, or Bluetooth has something.
    const uint32_t wait = ledDone ? kPollMs : kLedPollMs;
    if (g_radioWorks) {
        xQueuePeek(g_events, &e, ms2tick(wait));
    } else {
        delay(wait);
    }
}
