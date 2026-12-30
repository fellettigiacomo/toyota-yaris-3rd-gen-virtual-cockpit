#pragma once

// A made-up world for keyless entry: the car, whose answers on the CAN bus are
// the ones recorded in re/data/logs; the key, which runs the real code of its
// firmware (fob.h, protocol.h); the radio between the two, with distance, walls,
// bodies and fading; and a clock that only moves when told to. The cockpit in
// it is the real engine and the real CAN sequence, wired together the way
// src/keyless_service.cpp does it.
#include "../../lib/keyless/engine.h"
#include "../../lib/keyless/fob.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <string>
#include <vector>

#include <cmath>

using namespace Keyless;

// --- chance, the same at every run -------------------------------------------------
struct Rng {
    uint64_t s = 88172645463325252ull;
    explicit Rng(uint64_t seed = 1) : s(seed * 0x9E3779B97F4A7C15ull + 1) {}
    uint32_t next() {
        s ^= s << 13;
        s ^= s >> 7;
        s ^= s << 17;
        return static_cast<uint32_t>(s >> 32);
    }
    double unit() { return next() / 4294967296.0; }
    double between(double a, double b) { return a + (b - a) * unit(); }
    double normal() { // near enough
        double sum = 0;
        for (int i = 0; i < 12; i++) sum += unit();
        return sum - 6;
    }
};

// --- the car ---------------------------------------------------------------------
struct Timed {
    uint32_t offsetMs;
    CanFrame frame;
};
using Recorded = std::vector<Timed>;

// Frames received in a log from `from` on, for `forS`: what followed a frame sent.
inline Recorded recorded(const std::string &log, double from, double forS) {
    Recorded out;
    FILE *f = fopen(log.c_str(), "r");
    if (!f) {
        fprintf(stderr, "cannot open %s\n", log.c_str());
        exit(2);
    }
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        double t;
        unsigned id;
        char hex[32];
        if (sscanf(line, "(%lf) can0 %x#%16s", &t, &id, hex) != 3) continue; // "[tx] (" does not match
        if (t < from || t > from + forS || id == kIdRemote || id >= 0x700) continue;
        Timed e{static_cast<uint32_t>((t - from) * 1000 + 0.5), {}};
        e.frame.id = static_cast<uint16_t>(id);
        e.frame.length = static_cast<uint8_t>(strlen(hex) / 2);
        for (int i = 0; i < e.frame.length; i++) {
            unsigned b;
            sscanf(hex + 2 * i, "%2x", &b);
            e.frame.data[i] = static_cast<uint8_t>(b);
        }
        out.push_back(e);
    }
    fclose(f);
    return out;
}

class Car {
public:
    explicit Car(const std::string &logs) {
        const std::string asleep = logs + "/remote_asleep_20261228.log", awake = logs + "/remote_20261228.log";
        m_wake = recorded(asleep, 2112.530631, 0.7);
        const Recorded burst = recorded(asleep, 11.702566, 0.7); // all that follows a wake-up, 0x638 included
        for (const Timed &t : burst) {
            if (t.frame.id == kIdLocks) m_wake.push_back(t);
        }
        m_unlock = recorded(asleep, 2113.368875, 1.4);
        m_lock = recorded(asleep, 2120.119536, 1.5);
        m_lockAgain = recorded(asleep, 135.591645, 1.4);
        m_remoteUnlock = recorded(awake, 145.720180, 1.4);
        m_remoteLock = recorded(awake, 94.758144, 1.5);
        if (m_wake.size() < 3 || m_unlock.size() < 8 || m_lock.size() < 8 || m_lockAgain.size() < 3 ||
            m_remoteUnlock.size() < 8 || m_remoteLock.size() < 8) {
            fprintf(stderr, "the logs do not have what they should\n");
            exit(2);
        }
    }

    // State.
    uint8_t locks = CarState::kAllUnlocked;
    uint8_t doors = 0;
    bool on = false;
    bool accessory = false;

    // Faults.
    bool deaf = false;       // presses do nothing
    bool unplugged = false;  // nobody on the bus acknowledges
    bool mute = false;       // the body ECU never answers the wake-up
    bool noDoorFrames = false;
    bool shakyRelease = false; // the first two releases are not acknowledged
    bool relocks = false;      // locks itself half a minute after we unlocked it, no door opened

    // What it has been through.
    int unlocks = 0, lockings = 0; // by our presses
    bool held = false;
    uint32_t heldMs = 0;
    uint32_t longestHeldMs = 0;
    int pressesWhileOn = 0;
    int doorsOpenWhenLocked = 0;

    bool awake() const { return m_awake; }

    void wakeUp(uint32_t now) {
        m_lastMs = now;
        if (m_awake) return;
        m_awake = true;
        m_awakeMs = now;
        m_next620 = now + 900;
        m_next638 = now + 1360;
        play(m_wake, now);
    }
    // Doors, handles, the ignition: whatever moves wakes the bus.
    void openDoor(uint8_t bit, uint32_t now) {
        wakeUp(now);
        doors |= bit;
        m_next620 = now + 10;
    }
    void openFromInside(uint32_t now) {
        wakeUp(now);
        locks = 0x1F;
        m_next638 = now + 10;
        openDoor(0x20, now);
    }
    // The lock button on the door, inside.
    void unlockInside(uint32_t now) {
        wakeUp(now);
        locks = 0x1F;
        m_next638 = now + 10;
    }
    void lockInside(uint32_t now) {
        wakeUp(now);
        locks = 0;
        m_next638 = now + 10;
    }
    void closeDoors(uint32_t now) {
        wakeUp(now);
        doors = 0;
        m_next620 = now + 10;
    }
    void turn(bool isOn, uint32_t now) {
        wakeUp(now);
        on = isOn;
        m_next620 = now + 10;
        m_nextSpeed = now;
    }
    // The original remote. Theirs is the count that ours has to follow.
    void remote(uint8_t button, uint32_t now) {
        wakeUp(now);
        m_count = (m_count + 1) & 3;
        for (int i = 0; i < 9; i++) m_queue.push_back({now + 5 + 50u * i, remoteFrame(button)});
        m_queue.push_back({now + 5 + 490, remoteFrame(0)});
        act(button, now, button == 4 ? m_remoteUnlock : m_remoteLock);
    }

    // One frame of ours. True if acknowledged.
    bool take(const CanFrame &f, uint32_t now) {
        if (unplugged) return false;
        if (f.id == kIdRemote && f.data[3] == 0 && shakyRelease && m_shaken++ < 2) return false;
        const bool was = m_awake;
        const uint32_t awakeFor = m_awake ? now - m_awakeMs : 0;
        wakeUp(now);
        if (f.id == 0x750 && was && awakeFor > 500 && !mute) {
            m_queue.push_back({now + 9, {0x758, 8, {0x40, 0x06, 0x70, 0, 0, 0, 0xf8, 0x01}}});
        }
        if (f.id == kIdRemote) {
            const uint8_t button = f.data[3];
            if (button) {
                if (on) pressesWhileOn++;
                held = true;
                heldMs = now;
                const uint8_t count = f.data[5] >> 3 & 3;
                // Told apart from the last press by the count only; not taken
                // while the bus is still waking up.
                if (count != m_count && was && awakeFor > 500 && !deaf) {
                    m_count = count;
                    if (button == 2 && doors) doorsOpenWhenLocked++;
                    (button == 4 ? unlocks : lockings)++;
                    m_relockMs = button == 4 && relocks ? now + 30000 : 0;
                    act(button, now, button == 4 ? m_unlock : locks == 0 ? m_lockAgain : m_lock);
                }
            } else if (held) {
                held = false;
                longestHeldMs = std::max(longestHeldMs, now - heldMs);
            }
        }
        return true;
    }

    void tick(uint32_t now, std::vector<CanFrame> &out) {
        if (doors) m_relockMs = 0;
        if (m_relockMs && static_cast<int32_t>(now - m_relockMs) >= 0) {
            m_relockMs = 0;
            wakeUp(now);
            locks = 0;
            m_next638 = now + 10;
        }
        if (on) {
            m_lastMs = now;
            if (static_cast<int32_t>(now - m_nextSpeed) >= 0) {
                m_nextSpeed = now + 24;
                out.push_back({kIdCarOn, 8, {0, 0, 0, 0, 0, 0, 0, 0xbc}});
            }
        }
        if (accessory) m_lastMs = now;
        for (size_t i = 0; i < m_queue.size();) {
            if (static_cast<int32_t>(now - m_queue[i].offsetMs) < 0) {
                i++;
                continue;
            }
            CanFrame f = m_queue[i].frame;
            m_queue.erase(m_queue.begin() + static_cast<long>(i));
            if (f.id == kIdLocks && f.length == 7) { // marked: the state of this moment, not the log's
                f.length = 8;
                f.data[2] = locks;
            } else if (f.id == kIdLocks) {
                locks = f.data[2] & 0x1F;
                if ((f.data[1] & 0x80) == 0) m_next638 = now + 1000;
            }
            if (f.id == kIdDoors) fillDoors(f);
            if (f.id == kIdDoors && noDoorFrames) continue;
            out.push_back(f);
        }
        if (m_awake && now - m_lastMs > 4800 && m_queue.empty()) m_awake = false;
        if (!m_awake) return;
        if (static_cast<int32_t>(now - m_next620) >= 0) {
            m_next620 = now + 300;
            CanFrame f{kIdDoors, 8, {0x10, 0x00, 0xff, 0xff, 0x80, 0, 0, 0x80}};
            fillDoors(f);
            if (!noDoorFrames) out.push_back(f);
        }
        if (static_cast<int32_t>(now - m_next638) >= 0) {
            m_next638 = now + 1000;
            out.push_back({kIdLocks, 8, {0x13, 0x00, locks, 0, 0, 0, 0, 0}});
        }
    }

private:
    CanFrame remoteFrame(uint8_t button) const {
        return {kIdRemote, 8, {0x18, 0x80, 0x53, button, 0, static_cast<uint8_t>(0x02 | m_count << 3), 0, 0}};
    }
    void fillDoors(CanFrame &f) const {
        f.data[4] = static_cast<uint8_t>(0x80 | (on ? 0x30 : accessory ? 0x10 : 0));
        f.data[5] = doors;
    }
    void play(const Recorded &r, uint32_t now) {
        for (Timed t : r) {
            t.offsetMs += now;
            if (t.frame.id == kIdLocks && &r == &m_wake) t.frame.length = 7;
            m_queue.push_back(t);
        }
    }
    void act(uint8_t, uint32_t now, const Recorded &r) {
        m_lastMs = now;
        m_next638 = now + 2300;
        play(r, now);
    }

    Recorded m_wake, m_unlock, m_lock, m_lockAgain, m_remoteUnlock, m_remoteLock;
    std::deque<Timed> m_queue;
    bool m_awake = false;
    uint32_t m_awakeMs = 0, m_lastMs = 0, m_next620 = 0, m_next638 = 0, m_nextSpeed = 0;
    uint8_t m_count = 1;
    int m_shaken = 0;
    uint32_t m_relockMs = 0;
};

// --- the key and the radio ----------------------------------------------------------
enum class Where { Outside, Seat, Glovebox, Boot };

struct Key {
    Fob fob;
    uint8_t secret[kSecretSize] = {};
    bool paired = false;
    BleAddress address{1, {1, 2, 3, 4, 5, 0xC6}};
    Where where = Where::Outside;
    double metres = 1;    // Outside: from the car's antenna
    bool moving = false;
    double pocketDb = 0;  // what the owner's body takes away, right now
    uint8_t battery = 80;

    uint32_t nextMoveMs = 0;
    uint32_t nextAdvertMs = 0;
    int answers = 0;
    std::vector<std::vector<uint8_t>> heardAnswers; // all it ever sent, for whoever records it

    void tick(uint32_t now, Rng &rng) {
        if (moving && static_cast<int32_t>(now - nextMoveMs) >= 0) {
            fob.moved(now);
            nextMoveMs = now + 150 + rng.next() % 400; // a step
        }
        fob.tick(now);
    }
    Report report() const {
        Report r;
        r.motion = fob.motion();
        r.battery = battery;
        if (fob.state() == Fob::State::Resting) r.flags |= Report::kResting;
        return r;
    }
};

class Ether : public Radio {
public:
    Ether(Key &key, Rng &rng, uint32_t &now) : m_key(key), m_rng(rng), m_now(now) {}

    // Faults.
    bool dead = false;        // does not start
    bool jammed = false;      // nothing gets through
    double extraLossDb = 0;
    double coverDb = 0, lidDb = 0; // the shopping on top of a key in the car, or somebody sitting on it
    bool dropAnswers = false;
    // Somebody else at the key's address: gets the challenge, returns what to
    // answer (empty: nothing). Without it the key itself answers.
    std::function<std::vector<uint8_t>(const uint8_t *, size_t)> impostor;
    double impostorRssi = -50;

    // --- physics
    double level() {
        double l;
        switch (m_key.where) {
        case Where::Seat: l = -58 - coverDb; break;
        case Where::Glovebox: l = -56 - coverDb; break;
        case Where::Boot: l = -72 - coverDb + lidDb; break;
        default: l = -58 - 22 * std::log10(std::max(m_key.metres, 0.7)) - m_key.pocketDb; break;
        }
        if (impostor) l = impostorRssi;
        return l + m_shadow - extraLossDb;
    }
    bool through() { // one packet
        if (jammed) return false;
        const double l = level() + 2.5 * m_rng.normal();
        if (l < -99) return false;
        return l > -92 || m_rng.unit() < (l + 99) / 7;
    }

    bool start() override {
        if (dead) return false;
        m_starting = true;
        m_atMs = m_now + 250;
        return true;
    }
    bool scan(bool on) override {
        if (m_connected) return false;
        m_scanning = on;
        return true;
    }
    bool connect(const BleAddress &) override {
        if (m_connected || m_connecting) return false;
        m_connecting = true;
        m_atMs = m_now + 3000;
        return true;
    }
    void disconnect() override {
        if (m_connecting) {
            m_connecting = false;
            push(RadioEvent::Type::ConnectFailed);
        }
        if (m_connected) drop();
    }
    bool prepare() override { return later(RadioEvent::Type::Prepared, 400); }
    bool readInfo() override {
        Info info;
        info.major = 1;
        info.battery = m_key.battery;
        info.batteryMv = 3900;
        RadioEvent e;
        e.type = RadioEvent::Type::Info;
        encodeInfo(info, e.data);
        e.length = kInfoSize;
        return laterEvent(e, 60);
    }
    bool secure() override { return later(RadioEvent::Type::Secured, 700); }
    bool storeSecret(const uint8_t *data, size_t n) override {
        if (keepsSecrets && m_key.fob.pairingOpen() && decodePairing(data, n, m_key.secret)) {
            m_key.paired = true;
            m_key.fob.paired();
        }
        return later(RadioEvent::Type::Stored, 60);
    }
    bool keepsSecrets = true;

    bool challenge(const uint8_t *data, size_t n) override {
        if (!m_connected) return false;
        challenges++;
        Purpose purpose;
        uint8_t nonce[kNonceSize];
        RadioEvent e;
        e.type = RadioEvent::Type::Answer;
        if (impostor) {
            const std::vector<uint8_t> a = impostor(data, n);
            if (a.empty()) return true;
            e.length = static_cast<uint8_t>(a.size());
            memcpy(e.data, a.data(), a.size());
            return laterEvent(e, 70);
        }
        if (!decodeChallenge(data, n, purpose, nonce)) return true;
        m_key.fob.challenged(m_now);
        memcpy(m_lastNonce, nonce, sizeof(nonce));
        m_challenged = true;
        encodeAnswer(m_key.secret, purpose, nonce, m_key.report(), e.data);
        e.length = kAnswerSize;
        m_key.answers++;
        m_key.heardAnswers.emplace_back(e.data, e.data + e.length);
        if (dropAnswers) return true;
        // Lost packets are sent again at the next connection event.
        uint32_t delay = 60 + m_rng.next() % 40;
        int tries = 0;
        while (!through() && tries++ < 20) delay += 45;
        if (tries < 20) laterEvent(e, delay);
        return true;
    }
    int rssi() override { return m_connected ? static_cast<int>(std::lround(level() + 3 * m_rng.normal())) : kNoRssi; }
    bool next(RadioEvent &e) override {
        if (m_ready.empty()) return false;
        e = m_ready.front();
        m_ready.pop_front();
        return true;
    }
    uint32_t othersHeard() const override { return 0; }
    bool scanning() const { return m_scanning; }

    // --- time passing
    void tick() {
        // Shadowing wanders by a few dB over a second or two.
        if (m_now % 100 == 0) m_shadow += -0.12 * m_shadow + 1.0 * m_rng.normal();
        for (size_t i = 0; i < m_later.size();) {
            if (static_cast<int32_t>(m_now - m_later[i].first) >= 0) {
                m_ready.push_back(m_later[i].second);
                m_later.erase(m_later.begin() + static_cast<long>(i));
            } else {
                i++;
            }
        }
        if (m_starting && static_cast<int32_t>(m_now - m_atMs) >= 0) {
            m_starting = false;
            push(RadioEvent::Type::Started);
        }
        Fob &fob = m_key.fob;
        const bool talks = fob.state() != Fob::State::Silent || impostor;
        if (!m_connected && talks && static_cast<int32_t>(m_now - m_key.nextAdvertMs) >= 0) {
            m_key.nextAdvertMs = m_now + 250 + m_rng.next() % 10;
            if ((m_scanning || m_connecting) && through()) {
                if (m_connecting) {
                    m_connecting = false;
                    m_connected = true;
                    m_goodMs = m_now;
                    m_challenged = false;
                    fob.connected(m_now);
                    push(RadioEvent::Type::Connected);
                } else {
                    RadioEvent e;
                    e.type = RadioEvent::Type::Advert;
                    e.ours = true;
                    e.address = m_key.address;
                    e.rssi = static_cast<int8_t>(std::lround(level()));
                    if (fob.pairingOpen()) e.status |= AdvertStatus::kPairingOpen;
                    if (fob.state() == Fob::State::Resting) e.status |= AdvertStatus::kResting;
                    m_ready.push_back(e);
                }
            }
        }
        if (m_connecting && static_cast<int32_t>(m_now - m_atMs) >= 0) {
            m_connecting = false;
            push(RadioEvent::Type::ConnectFailed);
        }
        if (m_connected) {
            if (m_now % 50 == 0 && through()) m_goodMs = m_now;
            if (fob.takeNotice() && m_challenged && !impostor) {
                RadioEvent e;
                e.type = RadioEvent::Type::Answer;
                encodeNotice(m_key.secret, m_lastNonce, m_key.report(), e.data);
                e.length = kAnswerSize;
                m_key.heardAnswers.emplace_back(e.data, e.data + e.length);
                if (!dropAnswers) laterEvent(e, 60);
            }
            if (m_now - m_goodMs > 4000 || (!impostor && fob.shouldDrop(m_now))) drop();
        }
    }
    bool connected() const { return m_connected; }
    void reset() { // the cockpit's half restarts, the key only notices
        m_ready.clear();
        m_later.clear();
        m_starting = m_scanning = m_connecting = false;
        if (m_connected) {
            m_connected = false;
            m_key.fob.disconnected();
        }
    }
    int challenges = 0;

    // An advertisement as anybody can make one, at the key's address.
    void forge(int8_t rssi, bool resting) {
        if (!m_scanning) return;
        RadioEvent e;
        e.type = RadioEvent::Type::Advert;
        e.ours = true;
        e.address = m_key.address;
        e.rssi = rssi;
        if (resting) e.status |= AdvertStatus::kResting;
        m_ready.push_back(e);
    }

private:
    void push(RadioEvent::Type t) {
        RadioEvent e;
        e.type = t;
        m_ready.push_back(e);
    }
    void drop() {
        m_connected = false;
        m_later.clear();
        m_key.fob.disconnected();
        push(RadioEvent::Type::Disconnected);
    }
    bool laterEvent(const RadioEvent &e, uint32_t ms) {
        if (!m_connected) return false;
        m_later.emplace_back(m_now + ms, e);
        return true;
    }
    bool later(RadioEvent::Type t, uint32_t ms) {
        RadioEvent e;
        e.type = t;
        return laterEvent(e, ms);
    }

    Key &m_key;
    Rng &m_rng;
    uint32_t &m_now;
    double m_shadow = 0;
    bool m_starting = false, m_scanning = false, m_connecting = false, m_connected = false;
    uint32_t m_atMs = 0, m_goodMs = 0;
    bool m_challenged = false;
    uint8_t m_lastNonce[kNonceSize] = {};
    std::deque<RadioEvent> m_ready;
    std::vector<std::pair<uint32_t, RadioEvent>> m_later;
};

// --- the cockpit ----------------------------------------------------------------------
struct Flash { // what survives a restart
    Settings settings;
    Pairing pairing;
    Progress progress;
    bool owed = false;
    uint8_t owedCount = 0;
    uint8_t pressCount = 3;
};

class World : public CanPort, public EngineHost {
public:
    static constexpr uint32_t kStep = 10;

    explicit World(uint64_t seed, const std::string &logs) : rng(seed), car(logs), ether(key, rng, now) {
        now = 1000 + 100 * (rng.next() % 1000);
        key.fob.start(now, true);
        startEngine(Engine::Mode::Off);
    }
    ~World() override { delete engine; }

    Rng rng;
    uint32_t now = 0;
    Car car;
    Key key;
    Ether ether;
    Flash flash;
    Engine *engine = nullptr;
    DoorCommand door;
    CarState state;
    uint32_t finished = 0;
    DoorStatus status;
    std::vector<std::string> lines; // the log as text
    int randomCalls = 0;
    bool verbose = false;

    // Broken rules, by name: whatever the scenario, there must be none.
    std::vector<std::string> broken;
    void rule(bool ok, const char *what) {
        if (ok) return;
        for (const std::string &b : broken) {
            if (b == what) return;
        }
        broken.push_back(what);
    }

    // --- EngineHost
    void random(uint8_t *out, size_t n) override {
        randomCalls++;
        for (size_t i = 0; i < n; i++) out[i] = static_cast<uint8_t>(rng.next() >> 11);
    }
    void log(LogType type, const uint8_t *data, size_t n) override {
        LogRecord r;
        r.type = type;
        r.upMs = now;
        r.length = static_cast<uint8_t>(n);
        rule(n <= LogRecord::kData, "a log record is too long");
        memcpy(r.data, data, std::min<size_t>(n, LogRecord::kData));
        seal(r);
        rule(intact(r), "a sealed record is not intact");
        char text[256];
        formatRecord(r, text, sizeof(text));
        lines.push_back(text);
        if (verbose) printf("    %8.1f %s\n", (now - began) / 1000.0, text);
    }
    bool startDoor(DoorAction action) override {
        if (!door.start(action, state, now)) return false;
        started.push_back({action, now});
        return true;
    }
    void savePairing(const Pairing &p) override { flash.pairing = p; }
    void saveSettings(const Settings &s) override { flash.settings = s; }
    void saveProgress(const Progress &p) override { flash.progress = p; }

    // --- CanPort
    bool transmit(bool on) override {
        if (driverBroken) return !on;
        if (driverGone) return m_transmit = m_onTheWay = false;
        m_transmit = on;
        m_onTheWay = m_busOff = m_busOffNow = false;
        return true;
    }
    bool send(const CanFrame &f) override {
        rule(m_transmit, "sent in listen-only");
        if (m_busOff) return false;
        const bool release = f.id == kIdRemote && f.data[3] == 0;
        if (car.on && carOnForMs() > 200) rule(release, "sent something else than a release with the car on");
        if (f.id == kIdRemote && !release) {
            rule(flash.owed && flash.owedCount == (f.data[5] >> 3 & 3), "a press not noted down before being sent");
            presses.push_back({f.data[3] == 2 ? DoorAction::Lock : DoorAction::Unlock, now});
        }
        sentFrames++;
        m_onTheWay = true;
        if (static_cast<int32_t>(wireBadUntilMs - now) > 0) {
            m_busOffNow = m_busOff = true; // eight errors a try: a few ms
        } else if (car.take(f, now)) {
            m_acked = true;
        }
        return true;
    }
    void releaseOwed(bool owed, uint8_t count) override {
        flash.owed = owed;
        flash.owedCount = count;
    }
    bool driverBroken = false; // does not transmit
    bool driverGone = false;   // cannot be started at all, until the board restarts
    uint32_t wireBadUntilMs = 0; // between the controller and its transceiver
    int stuckRestarts = 0;
    int lateRounds = 0;

    struct Event {
        DoorAction action;
        uint32_t ms;
    };
    std::vector<Event> started; // commands
    std::vector<Event> presses; // frames
    int sentFrames = 0;
    uint32_t began = 0;

    // --- running
    void startEngine(Engine::Mode mode) {
        delete engine;
        engine = new Engine(ether, *this);
        engine->load(flash.settings, flash.pairing, flash.progress);
        door = DoorCommand();
        state = CarState();
        state.pressCount = flash.pressCount;
        status = DoorStatus();
        finished = 0;
        began = now;
        m_mode = mode;
        if (flash.owed) door.startRelease(flash.owedCount, now); // as at start-up, before anything else
        if (mode != Engine::Mode::Off) engine->begin(mode, now);
    }
    // The board goes down at any moment and comes back a second later.
    void crash(Engine::Mode mode) {
        ether.reset();
        m_transmit = m_onTheWay = m_acked = m_busOff = m_busOffNow = driverGone = false;
        delete engine;
        engine = nullptr;
        for (int i = 0; i < 100; i++) stepRest();
        startEngine(mode);
    }

    void stepRest() {
        now += kStep;
        std::vector<CanFrame> frames;
        car.tick(now, frames);
        key.tick(now, rng);
        ether.tick();
        m_frames = frames;
        if (car.on && !m_wasOn) m_onMs = now;
        m_wasOn = car.on;
        // Where nobody hears the release, there is nothing to be done until somebody does.
        if (now - wireBadUntilMs > 0x80000000u) m_wireBad = now;
        if (car.held) rule(now - car.heldMs < 4000 || now - m_wireBad < 13000, "a press held for more than four seconds");
    }

    void step() {
        if (during) during();
        stepRest();
        const bool deaf = static_cast<int32_t>(wireBadUntilMs - now) > 0; // the cockpit, both ways
        for (const CanFrame &f : m_frames) {
            if (deaf) break;
            state.onFrame(f, now);
            door.onFrame(f);
        }
        const bool acked = m_acked && m_onTheWay;
        m_acked = false;
        if (acked) m_onTheWay = false;
        const bool was = door.busy();
        const bool busOff = m_busOffNow;
        m_busOffNow = false;
        if (door.releaseAgain(now)) lateRounds++;
        door.tick(*this, state, acked, busOff, now);
        flash.pressCount = state.pressCount;
        if (door.stuck()) { // as keyless_can.cpp: the board restarts
            stuckRestarts++;
            crash(m_mode);
            return;
        }
        if (was && !door.busy() && door.action() == DoorAction::None) {
            if (!door.releaseLost()) status.lateReleases++;
            rule(!flash.owed, "a release is over and still owed");
        } else if (was && !door.busy()) {
            finished++;
            status = {false, finished, door.action(), door.result(), door.presses(), door.tookMs(), door.releaseLost(),
                      status.lateReleases};
            rule(!flash.owed, "a command is over and its release still owed");
        }
        status.busy = door.busy();
        if (!door.busy()) rule(!m_transmit, "able to transmit with nothing to send");
        if (engine) engine->tick(now, state, status);
    }
    std::function<void()> during;

    void run(double seconds) {
        for (uint32_t end = now + static_cast<uint32_t>(seconds * 1000); static_cast<int32_t>(now - end) < 0;) step();
    }
    bool until(double seconds, const std::function<bool()> &what) {
        for (uint32_t end = now + static_cast<uint32_t>(seconds * 1000); static_cast<int32_t>(now - end) < 0;) {
            step();
            if (what()) return true;
        }
        return false;
    }
    // On foot, from where the key is.
    void walk(double toMetres, double metresPerSecond = 1.3) {
        key.where = Where::Outside;
        key.moving = true;
        const double from = key.metres;
        const double seconds = std::fabs(toMetres - from) / metresPerSecond;
        const uint32_t t0 = now;
        while (now - t0 < seconds * 1000) {
            const double part = (now - t0) / (seconds * 1000);
            key.metres = from + (toMetres - from) * part;
            body();
            step();
        }
        key.metres = toMetres;
    }
    void standStill(double seconds) {
        key.moving = false;
        run(seconds);
    }
    // Round the car at a pace from it: the antenna is on one side, and the
    // owner's body now on the way and now not.
    void around(double seconds) {
        key.where = Where::Outside;
        key.moving = true;
        for (const uint32_t t0 = now; now - t0 < seconds * 1000;) {
            const double angle = (now - t0) / 1000.0 / 20 * 6.283;
            key.metres = 2.0 + 0.9 * std::sin(angle);
            key.pocketDb = 4 + 4 * std::cos(angle * 1.3);
            step();
        }
        key.pocketDb = 0;
    }

    int count(DoorAction a) const {
        int n = 0;
        for (const Event &e : started) n += e.action == a;
        return n;
    }
    bool logged(const char *what) const {
        for (const std::string &l : lines) {
            if (l.find(what) != std::string::npos) return true;
        }
        return false;
    }

private:
    uint32_t carOnForMs() const { return m_wasOn ? now - m_onMs : 0; }
    void body() {
        if (now % 500 == 0) key.pocketDb = std::max(0.0, key.pocketDb * 0.6 + 1.5 * rng.normal() + 1.5);
    }

    std::vector<CanFrame> m_frames;
    bool m_transmit = false;
    bool m_onTheWay = false;
    bool m_acked = false;
    bool m_busOff = false;
    bool m_busOffNow = false;
    uint32_t m_wireBad = 0;
    bool m_wasOn = false;
    uint32_t m_onMs = 0;
    Engine::Mode m_mode = Engine::Mode::Off;
};
