#pragma once

#include "link.h"

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#include <atomic>
#include <cstdint>

struct ble_gap_event;
struct ble_gatt_attr;
struct ble_gatt_chr;
struct ble_gatt_dsc;
struct ble_gatt_error;
struct ble_gatt_svc;

// Keyless::Radio on the ESP32-S3: NimBLE, the Bluetooth host that comes with the
// Arduino core, called directly. The core's own BLEClient waits inside its calls
// and, told that the other side has lost its key, pairs anew by itself.
//
// NimBLE's task runs the callbacks, which only put events in a queue; the
// methods are called by keyless_service.cpp's task. Nothing is ever bonded: the
// encryption is there to carry the secret once, not to prove anything.
//
// There is one of these at most: NimBLE has room for no more.
class KeylessRadio : public Keyless::Radio {
public:
    // Wi-Fi is on as well, and needs its share of the antenna.
    void shareWithWifi() { m_shared = true; }

    // Until an event is there, or this has passed.
    void wait(uint32_t ms);

    bool start() override;
    bool scan(bool on) override;
    bool connect(const Keyless::BleAddress &address) override;
    void disconnect() override;
    bool prepare() override;
    bool readInfo() override;
    bool secure() override;
    bool storeSecret(const uint8_t *data, size_t length) override;
    bool challenge(const uint8_t *data, size_t length) override;
    int rssi() override;
    bool next(Keyless::RadioEvent &event) override;
    uint32_t othersHeard() const override { return m_others; }

private:
    using Type = Keyless::RadioEvent::Type;
    static constexpr uint16_t kNone = 0xFFFF; // BLE_HS_CONN_HANDLE_NONE

    struct Handles { // of the key's characteristics
        bool known = false;
        uint16_t challenge = 0, answer = 0, answerConfig = 0, pairing = 0, info = 0;
    };

    void push(Type type, int reason = 0);
    void push(const Keyless::RadioEvent &event);
    bool subscribe(); // to the answers
    void prepared(bool ok, int reason);
    bool mine(uint16_t connection) const { return connection == m_connection; }

    // In NimBLE's task.
    static void hostTask(void *);
    static void onSync();
    static void onReset(int reason);
    static int onGap(ble_gap_event *event, void *);
    static int onService(uint16_t, const ble_gatt_error *, const ble_gatt_svc *, void *);
    static int onCharacteristic(uint16_t, const ble_gatt_error *, const ble_gatt_chr *, void *);
    static int onDescriptor(uint16_t, const ble_gatt_error *, uint16_t, const ble_gatt_dsc *, void *);
    static int onSubscribed(uint16_t, const ble_gatt_error *, ble_gatt_attr *, void *);
    static int onInfoRead(uint16_t, const ble_gatt_error *, ble_gatt_attr *, void *);
    static int onStored(uint16_t, const ble_gatt_error *, ble_gatt_attr *, void *);
    int handleGap(ble_gap_event *event);

    bool m_shared = false;
    QueueHandle_t m_events = nullptr;
    std::atomic<uint32_t> m_others{0};
    std::atomic<uint16_t> m_connection{kNone};
    std::atomic<bool> m_answered{false}; // a notification has come on this connection
    uint8_t m_ownAddressType = 0;

    // Found once and used again on later connections. Written in NimBLE's
    // task before Prepared is told, read after.
    Handles m_handles;
    uint16_t m_serviceStart = 0, m_serviceEnd = 0;
    uint16_t m_answerEnd = 0; // last handle that can belong to the answers
    bool m_storing = false;   // the subscription under way is the one after the secret
};
