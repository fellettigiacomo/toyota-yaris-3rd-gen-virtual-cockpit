#include "keyless_radio.h"
#include "protocol.h"

#include <Arduino.h>
#include <cstring>

#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/ble_store.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"

using namespace Keyless;

extern "C" void ble_store_config_init(void); // in no header

namespace {

constexpr int kQueue = 32;
constexpr int32_t kConnectMs = 3000;
constexpr uint8_t kSecured = 16; // bytes of encryption key: no less

constexpr uint16_t units625(uint32_t us) { return static_cast<uint16_t>(us / 625); }
constexpr uint16_t units1250(uint32_t us) { return static_cast<uint16_t>(us / 1250); }

ble_uuid128_t uuid128(uint16_t which) {
    ble_uuid128_t u = {};
    u.u.type = BLE_UUID_TYPE_128;
    const Uuid from = uuid(which);
    memcpy(u.value, from.bytes, sizeof(u.value));
    return u;
}

bool is(const ble_uuid_any_t &uuid, uint16_t which) {
    const ble_uuid128_t wanted = uuid128(which);
    return ble_uuid_cmp(&uuid.u, &wanted.u) == 0;
}

KeylessRadio *g_radio = nullptr; // for the callbacks

} // namespace

// --- events ------------------------------------------------------------------------

void KeylessRadio::push(const RadioEvent &event) {
    // Full only if whoever reads it is stuck. An advertisement less is no loss;
    // anything else pushes the oldest out.
    if (xQueueSend(m_events, &event, 0) == pdTRUE || event.type == Type::Advert) return;
    RadioEvent oldest;
    xQueueReceive(m_events, &oldest, 0);
    xQueueSend(m_events, &event, 0);
}

void KeylessRadio::push(Type type, int reason) {
    RadioEvent event;
    event.type = type;
    event.reason = reason;
    push(event);
}

bool KeylessRadio::next(RadioEvent &event) { return m_events && xQueueReceive(m_events, &event, 0) == pdTRUE; }

void KeylessRadio::wait(uint32_t ms) {
    RadioEvent event;
    if (m_events) {
        xQueuePeek(m_events, &event, pdMS_TO_TICKS(ms));
    } else {
        vTaskDelay(pdMS_TO_TICKS(ms));
    }
}

// --- start ---------------------------------------------------------------------------

void KeylessRadio::hostTask(void *) {
    nimble_port_run(); // until nimble_port_stop(), which nobody calls: a restart ends it
    nimble_port_freertos_deinit();
}

void KeylessRadio::onSync() {
    int rc = ble_hs_util_ensure_addr(0);
    if (rc == 0) rc = ble_hs_id_infer_auto(0, &g_radio->m_ownAddressType);
    // Not an address of its own: as good as not started, and given up on.
    if (rc == 0) g_radio->push(Type::Started);
}

void KeylessRadio::onReset(int reason) {
    g_radio->m_connection = kNone;
    g_radio->push(Type::Stopped, reason); // it starts again by itself: onSync()
}

bool KeylessRadio::start() {
    if (g_radio) return false;
    m_events = xQueueCreate(kQueue, sizeof(RadioEvent));
    if (!m_events) return false;
    g_radio = this;
    if (const esp_err_t err = nimble_port_init(); err != ESP_OK) {
        Serial.printf("[keyless] Bluetooth did not start: %s\n", esp_err_to_name(err));
        return false;
    }
    ble_hs_cfg.sync_cb = onSync;
    ble_hs_cfg.reset_cb = onReset;
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;
    ble_hs_cfg.sm_bonding = 0;
    ble_hs_cfg.sm_mitm = 0;
    ble_hs_cfg.sm_sc = 1;
    // This side of NimBLE only takes it to mean full-length keys, and does not
    // say how a link was encrypted. The key does know, and takes no secret
    // unless it was by LE Secure Connections (remote/src/main.cpp).
    ble_hs_cfg.sm_sc_only = 1;
    ble_hs_cfg.sm_our_key_dist = 0;
    ble_hs_cfg.sm_their_key_dist = 0;
    ble_store_config_init();
    nimble_port_freertos_init(hostTask);
    return true;
}

// --- finding and connecting ----------------------------------------------------------

bool KeylessRadio::scan(bool on) {
    if (!on) {
        const int rc = ble_gap_disc_cancel();
        return rc == 0 || rc == BLE_HS_EALREADY;
    }
    ble_gap_disc_params params = {};
    params.passive = 1;
    params.filter_duplicates = 0; // every one of them says how strong it is
    params.itvl = units625(m_shared ? 100000 : 90000);
    params.window = units625(m_shared ? 60000 : 90000);
    const int rc = ble_gap_disc(m_ownAddressType, BLE_HS_FOREVER, &params, onGap, nullptr);
    return rc == 0 || rc == BLE_HS_EALREADY;
}

bool KeylessRadio::connect(const BleAddress &address) {
    ble_addr_t to = {};
    to.type = address.type;
    memcpy(to.val, address.bytes, sizeof(to.val));
    ble_gap_conn_params params = {};
    params.scan_itvl = units625(60000);
    params.scan_window = units625(m_shared ? 40000 : 60000);
    params.itvl_min = units1250(30000);
    params.itvl_max = units1250(50000);
    params.latency = 0;
    params.supervision_timeout = 400; // x 10 ms
    return ble_gap_connect(m_ownAddressType, &to, kConnectMs, &params, onGap, nullptr) == 0;
}

void KeylessRadio::disconnect() {
    const uint16_t connection = m_connection;
    if (connection != kNone) {
        const int rc = ble_gap_terminate(connection, BLE_ERR_REM_USER_CONN_TERM);
        if (rc == 0 || rc == BLE_HS_EALREADY) return; // BLE_GAP_EVENT_DISCONNECT follows
        m_connection = kNone;
        push(Type::Disconnected, rc);
    } else if (ble_gap_conn_cancel() != 0) {
        push(Type::ConnectFailed); // there was nothing to cancel; else BLE_GAP_EVENT_CONNECT says so
    }
}

int KeylessRadio::rssi() {
    int8_t dbm = 0;
    if (ble_gap_conn_rssi(m_connection, &dbm) != 0) return kNoRssi;
    return dbm;
}

int KeylessRadio::onGap(ble_gap_event *event, void *) { return g_radio->handleGap(event); }

int KeylessRadio::handleGap(ble_gap_event *event) {
    switch (event->type) {
    case BLE_GAP_EVENT_DISC: {
        RadioEvent e;
        e.type = Type::Advert;
        if (!decodeAdvert(event->disc.data, event->disc.length_data, e.status)) {
            m_others++;
            return 0;
        }
        e.ours = true;
        e.rssi = event->disc.rssi;
        e.address.type = event->disc.addr.type;
        memcpy(e.address.bytes, event->disc.addr.val, sizeof(e.address.bytes));
        push(e);
        return 0;
    }

    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status != 0) {
            push(Type::ConnectFailed, event->connect.status);
            return 0;
        }
        m_connection = event->connect.conn_handle;
        m_answered = false;
        push(Type::Connected);
        return 0;

    case BLE_GAP_EVENT_DISCONNECT:
        if (!mine(event->disconnect.conn.conn_handle)) return 0;
        m_connection = kNone;
        // Never an answer: maybe the characteristics have moved, with a new
        // firmware in the key. Looked for again next time.
        if (!m_answered) m_handles.known = false;
        push(Type::Disconnected, event->disconnect.reason);
        return 0;

    case BLE_GAP_EVENT_TERM_FAILURE:
        ble_hs_sched_reset(BLE_HS_ECONTROLLER); // the controller has lost track: from the start
        return 0;

    case BLE_GAP_EVENT_ENC_CHANGE: {
        if (!mine(event->enc_change.conn_handle)) return 0;
        ble_gap_conn_desc desc;
        const bool good = event->enc_change.status == 0 && ble_gap_conn_find(event->enc_change.conn_handle, &desc) == 0 &&
                          desc.sec_state.encrypted && desc.sec_state.key_size >= kSecured;
        push(good ? Type::Secured : Type::SecureFailed, event->enc_change.status);
        return 0;
    }

    case BLE_GAP_EVENT_PARING_COMPLETE: // sic
        // Failed before there was any encryption to change.
        if (mine(event->pairing_complete.conn_handle) && event->pairing_complete.status != 0) {
            push(Type::SecureFailed, event->pairing_complete.status);
        }
        return 0;

    case BLE_GAP_EVENT_REPEAT_PAIRING: return BLE_GAP_REPEAT_PAIRING_IGNORE; // nothing is stored to repeat

    case BLE_GAP_EVENT_NOTIFY_RX: {
        if (!mine(event->notify_rx.conn_handle) || event->notify_rx.attr_handle != m_handles.answer) return 0;
        RadioEvent e;
        e.type = Type::Answer;
        const uint16_t length = OS_MBUF_PKTLEN(event->notify_rx.om);
        if (length > sizeof(e.data) || os_mbuf_copydata(event->notify_rx.om, 0, length, e.data) != 0) return 0;
        e.length = static_cast<uint8_t>(length);
        m_answered = true;
        push(e);
        return 0;
    }

    default: return 0; // a new connection interval, asked for by the key: let it
    }
}

// --- the key's characteristics -----------------------------------------------------------

void KeylessRadio::prepared(bool ok, int reason) {
    if (!ok) m_handles.known = false;
    push(ok ? Type::Prepared : Type::PrepareFailed, reason);
}

bool KeylessRadio::prepare() {
    m_storing = false;
    if (m_handles.known) return subscribe();
    m_handles = Handles();
    m_serviceStart = m_serviceEnd = 0;
    const ble_uuid128_t service = uuid128(kUuidService);
    return ble_gattc_disc_svc_by_uuid(m_connection, &service.u, onService, nullptr) == 0;
}

int KeylessRadio::onService(uint16_t connection, const ble_gatt_error *error, const ble_gatt_svc *service, void *) {
    KeylessRadio &r = *g_radio;
    if (!r.mine(connection)) return 0;
    if (error->status == 0) {
        r.m_serviceStart = service->start_handle;
        r.m_serviceEnd = service->end_handle;
        return 0;
    }
    int rc = error->status;
    if (rc == BLE_HS_EDONE && r.m_serviceStart) {
        rc = ble_gattc_disc_all_chrs(connection, r.m_serviceStart, r.m_serviceEnd, onCharacteristic, nullptr);
        if (rc == 0) return 0;
    }
    r.prepared(false, rc);
    return 0;
}

int KeylessRadio::onCharacteristic(uint16_t connection, const ble_gatt_error *error, const ble_gatt_chr *chr, void *) {
    KeylessRadio &r = *g_radio;
    if (!r.mine(connection)) return 0;
    Handles &h = r.m_handles;
    if (error->status == 0) {
        // In the order of their handles: the one after the answers ends them.
        if (h.answer && r.m_answerEnd == r.m_serviceEnd) r.m_answerEnd = chr->def_handle - 1;
        if (is(chr->uuid, kUuidChallenge)) h.challenge = chr->val_handle;
        if (is(chr->uuid, kUuidPairing)) h.pairing = chr->val_handle;
        if (is(chr->uuid, kUuidInfo)) h.info = chr->val_handle;
        if (is(chr->uuid, kUuidAnswer)) {
            h.answer = chr->val_handle;
            r.m_answerEnd = r.m_serviceEnd;
        }
        return 0;
    }
    int rc = error->status;
    if (rc == BLE_HS_EDONE && h.challenge && h.answer && h.pairing && h.info) {
        rc = ble_gattc_disc_all_dscs(connection, h.answer, r.m_answerEnd, onDescriptor, nullptr);
        if (rc == 0) return 0;
    }
    r.prepared(false, rc);
    return 0;
}

int KeylessRadio::onDescriptor(uint16_t connection, const ble_gatt_error *error, uint16_t, const ble_gatt_dsc *dsc,
                               void *) {
    KeylessRadio &r = *g_radio;
    if (!r.mine(connection)) return 0;
    if (error->status == 0) {
        if (ble_uuid_u16(&dsc->uuid.u) == BLE_GATT_DSC_CLT_CFG_UUID16) r.m_handles.answerConfig = dsc->handle;
        return 0;
    }
    if (error->status == BLE_HS_EDONE && r.m_handles.answerConfig && r.subscribe()) return 0;
    r.prepared(false, error->status);
    return 0;
}

bool KeylessRadio::subscribe() {
    const uint8_t notifications[2] = {1, 0};
    return ble_gattc_write_flat(m_connection, m_handles.answerConfig, notifications, sizeof(notifications), onSubscribed,
                                nullptr) == 0;
}

int KeylessRadio::onSubscribed(uint16_t connection, const ble_gatt_error *error, ble_gatt_attr *, void *) {
    KeylessRadio &r = *g_radio;
    if (!r.mine(connection)) return 0;
    if (r.m_storing) {
        r.push(error->status == 0 ? Type::Stored : Type::StoreFailed, error->status);
        return 0;
    }
    if (error->status == 0) r.m_handles.known = true;
    r.prepared(error->status == 0, error->status);
    return 0;
}

bool KeylessRadio::readInfo() { return ble_gattc_read(m_connection, m_handles.info, onInfoRead, nullptr) == 0; }

int KeylessRadio::onInfoRead(uint16_t connection, const ble_gatt_error *error, ble_gatt_attr *attr, void *) {
    if (!g_radio->mine(connection)) return 0;
    RadioEvent e;
    e.type = Type::Info; // with nothing in it if it could not be read
    if (error->status == 0 && attr) {
        const uint16_t length = OS_MBUF_PKTLEN(attr->om);
        if (length <= sizeof(e.data) && os_mbuf_copydata(attr->om, 0, length, e.data) == 0) {
            e.length = static_cast<uint8_t>(length);
        }
    }
    g_radio->push(e);
    return 0;
}

// --- pairing --------------------------------------------------------------------------------

bool KeylessRadio::secure() { return ble_gap_security_initiate(m_connection) == 0; }

bool KeylessRadio::storeSecret(const uint8_t *data, size_t length) {
    m_storing = true;
    return ble_gattc_write_flat(m_connection, m_handles.pairing, data, static_cast<uint16_t>(length), onStored, nullptr) ==
           0;
}

int KeylessRadio::onStored(uint16_t connection, const ble_gatt_error *error, ble_gatt_attr *, void *) {
    KeylessRadio &r = *g_radio;
    if (!r.mine(connection)) return 0;
    // The key has forgotten that it was subscribed to: its Bluetooth stack does,
    // the moment a connection is encrypted. Said to be stored once that is mended.
    if (error->status != 0 || !r.subscribe()) r.push(Type::StoreFailed, error->status);
    return 0;
}

bool KeylessRadio::challenge(const uint8_t *data, size_t length) {
    return ble_gattc_write_no_rsp_flat(m_connection, m_handles.challenge, data, static_cast<uint16_t>(length)) == 0;
}
