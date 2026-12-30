#pragma once

#include "decider.h"
#include "protocol.h"
#include "settings.h"

#include <cstdint>

// The cockpit's end of the Bluetooth link to the key: finding it, connecting,
// asking it for one fresh answer after the other, pairing. A state machine over
// an abstract radio, so that the tests can run it against a made-up one; every
// wait in it has a limit, after which it starts over.
namespace Keyless {

struct BleAddress {
    uint8_t type = 0;
    uint8_t bytes[6] = {};
    bool operator==(const BleAddress &o) const { return type == o.type && sameBytes(bytes, o.bytes, 6); }
};

struct Pairing {
    bool valid = false;
    BleAddress address;
    uint8_t secret[kSecretSize] = {};
};

struct RadioEvent {
    enum class Type : uint8_t {
        Started,
        Stopped, // by itself: it has to be started again
        Advert,
        Connected,
        ConnectFailed,
        Disconnected,
        Prepared, // characteristics found, answers subscribed to
        PrepareFailed,
        Secured, // encrypted; that it is by LE Secure Connections the key checks
        SecureFailed,
        Info,
        Stored, // the pairing characteristic took what was written
        StoreFailed,
        Answer, // a notification
    };
    Type type = Type::Started;
    int8_t rssi = 0;        // Advert
    bool ours = false;      // Advert: carries our service, in our version
    uint8_t status = 0;     // Advert, if ours: AdvertStatus
    int reason = 0;         // of a failure, for the log
    uint8_t length = 0;     // Info, Answer
    uint8_t data[20] = {};
    BleAddress address;     // Advert
};

// Nothing in here waits: requests are taken or refused at once, and what comes
// of them arrives as an event.
class Radio {
public:
    static constexpr int kNoRssi = 127;

    virtual ~Radio() = default;
    virtual bool start() = 0;
    virtual bool scan(bool on) = 0;
    virtual bool connect(const BleAddress &address) = 0; // gives up by itself after a few seconds
    virtual void disconnect() = 0; // or stops connecting; Disconnected or ConnectFailed follows
    virtual bool prepare() = 0;
    virtual bool readInfo() = 0;
    virtual bool secure() = 0;
    virtual bool storeSecret(const uint8_t *data, size_t length) = 0;
    virtual bool challenge(const uint8_t *data, size_t length) = 0;
    virtual int rssi() = 0; // of the connection's last packet
    virtual bool next(RadioEvent &event) = 0; // the oldest not yet taken
    // Advertisements of anything else, which make no events: they say that the
    // radio hears, and how busy the place is.
    virtual uint32_t othersHeard() const = 0;
};

enum class PairingFault : uint8_t {
    None,
    NotFound,      // no key heard at all
    WindowClosed,  // heard, but its minute is over
    LinkLost,
    NotEncrypted,
    NotStored,     // written, but the key does not know it afterwards
    TooFar,        // heard, ready to be paired, but not next to the cockpit
};

// What the link tells its owner.
class LinkUser {
public:
    virtual ~LinkUser() = default;
    virtual void random(uint8_t *out, size_t n) = 0;
    virtual void onSample(const Sample &sample, const Report &report) = 0;
    virtual void onAdvert(int8_t rssi, bool resting) = 0; // the paired key's
    virtual void onLinked(bool up, int reason) = 0;
    virtual void onInfo(const Info &info) = 0;
    virtual void onWrongAnswers() = 0; // somebody else, or a key paired anew
    virtual void onRadioFailed(int reason) = 0;
    virtual void onConfirmed(Purpose purpose, const Sample *sample) = 0; // nullptr: it did not
    virtual void onPaired(const Pairing &pairing, const Info &info) = 0;
    virtual void onPairingFailed(PairingFault fault) = 0;
};

class Link {
public:
    enum class State : uint8_t {
        Off,
        Starting,
        Idle, // between two scans
        Scanning,
        Connecting,
        Preparing,
        ReadingInfo,
        Securing,
        Storing,
        Proving, // that the key has the new secret
        Ready,
        Closing,
        Failed,
    };

    Link(Radio &radio, LinkUser &user) : m_radio(radio), m_user(user) {}

    void start(uint32_t nowMs);
    void setPairing(const Pairing &pairing) { m_pairing = pairing; }
    void forget(uint32_t nowMs); // and lets go of the key
    // Somebody is looking: the key's info is read at every connection, and it
    // is asked as often lying still as moving.
    void setGuided(bool on) { m_guided = on; }
    void tick(uint32_t nowMs, const Settings &settings);

    void pair(uint32_t nowMs);
    void cancelPairing(uint32_t nowMs);
    bool pairingUnderWay() const { return m_pairMode; }

    // Asks the key for one more answer, for this purpose; onConfirmed() follows
    // within a second or so. False if it cannot be asked now.
    bool confirm(Purpose purpose);
    bool confirming() const { return m_confirm; }

    // Search without pauses from now on, for the settings' eagerS.
    void beEager(uint32_t nowMs) {
        m_eagerMs = nowMs;
        m_eager = true;
    }

    State state() const { return m_state; }
    bool ready() const { return m_state == State::Ready; }
    // For the page and the log: how it goes.
    uint32_t othersHeard() const { return m_radio.othersHeard(); }
    uint32_t keyHeard() const { return m_keyHeard; }
    uint32_t connections() const { return m_connections; }
    uint32_t connectFailures() const { return m_connectFailures; }
    uint32_t missedAnswers() const { return m_missed; }

private:
    void to(State state, uint32_t nowMs, uint32_t forMs);
    bool over(uint32_t nowMs) const { return static_cast<int32_t>(nowMs - m_deadlineMs) >= 0; }
    void handle(const RadioEvent &event, uint32_t nowMs, const Settings &settings);
    void onAdvert(const RadioEvent &event, uint32_t nowMs);
    void onAnswer(const RadioEvent &event, uint32_t nowMs, const Settings &settings);
    void ask(uint32_t nowMs);
    void down(int reason);
    void close(uint32_t nowMs, uint32_t pauseMs);
    void lost(int reason, uint32_t nowMs);
    void failPairing(PairingFault fault, uint32_t nowMs);
    void failRadio(int reason, uint32_t nowMs);
    void afterPrepared(uint32_t nowMs);
    void beginSecure(uint32_t nowMs);
    void startAsking(uint32_t nowMs);
    Sample sampleOf(const Report &report, uint32_t nowMs);

    Radio &m_radio;
    LinkUser &m_user;
    State m_state = State::Off;
    uint32_t m_deadlineMs = 0;
    Pairing m_pairing;
    bool m_guided = false;
    int m_restarts = 0; // the radio stopped by itself

    bool m_eager = false;
    uint32_t m_eagerMs = 0;
    bool m_hold = false; // no connecting until...
    uint32_t m_holdMs = 0;
    uint32_t m_wrongPauseMs = 0; // grows with every wrong answer in a row

    bool m_up = false; // the user has been told onLinked(true)

    // The challenge that is out.
    bool m_waiting = false;
    bool m_nonceKnown = false;  // m_nonce has been sent on this connection
    bool m_noticeTaken = false; // ... and its one notice used up
    Purpose m_purpose = Purpose::Presence;
    uint8_t m_nonce[kNonceSize] = {};
    uint32_t m_askedMs = 0;
    uint32_t m_nextAskMs = 0;
    int m_missedInRow = 0;
    int m_wrong = 0; // on this connection
    bool m_confirm = false;
    Purpose m_confirmFor = Purpose::Presence;

    bool m_pairMode = false;
    bool m_seenClosed = false;
    bool m_seenFar = false;
    uint32_t m_pairMs = 0;
    Pairing m_candidate;
    Info m_info;

    uint32_t m_keyHeard = 0, m_connections = 0, m_connectFailures = 0, m_missed = 0;
};

const char *name(Link::State state);
const char *name(PairingFault fault);

} // namespace Keyless
