// Keyless entry on a computer: the pieces one by one, then whole evenings in
// the car park. What the world is made of is in world.h.
//
//   keyless_test [scenario name] [--seed=n] [-v] [--share=k/n]
//
// A share runs every n-th seed only: several at the same time do the lot.
#include "../../lib/keyless/boot.h"
#include "world.h"

#include <algorithm>

namespace {

std::string g_logs = KEYLESS_LOGS;
bool g_verbose = false;
int g_failures = 0;
int g_checks = 0;
const char *g_scenario = "";

#define CHECK(what) check((what), #what, __LINE__)
bool check(bool ok, const char *what, int line) {
    g_checks++;
    if (!ok) {
        g_failures++;
        printf("  FAILED %s, line %d: %s\n", g_scenario, line, what);
    }
    return ok;
}

// --- the pieces -----------------------------------------------------------------

std::vector<uint8_t> hex(const char *s) {
    std::vector<uint8_t> out;
    for (; *s; s += 2) {
        unsigned b;
        sscanf(s, "%2x", &b);
        out.push_back(static_cast<uint8_t>(b));
    }
    return out;
}

void testCmac() {
    // RFC 4493, section 4: the key, AES-128 of zero, and the four examples.
    const auto key = hex("2b7e151628aed2a6abf7158809cf4f3c");
    const auto message = hex("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51"
                             "30c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710");
    uint8_t out[16], zero[16] = {};
    aes128Encrypt(key.data(), zero, out);
    CHECK(memcmp(out, hex("7df76b0c1ab899b33e42f047b91b546f").data(), 16) == 0);
    const struct {
        size_t length;
        const char *mac;
    } examples[] = {{0, "bb1d6929e95937287fa37d129b756746"},
                    {16, "070a16b46b4d4144f79bdd9dd04a287c"},
                    {40, "dfa66747de9ae63030ca32611497c827"},
                    {64, "51f0bebf7e3b9d92fc49741779363cfe"}};
    for (const auto &e : examples) {
        aesCmac(key.data(), message.data(), e.length, out);
        CHECK(memcmp(out, hex(e.mac).data(), 16) == 0);
    }
    // FIPS 197, appendix C.1.
    aes128Encrypt(hex("000102030405060708090a0b0c0d0e0f").data(), hex("00112233445566778899aabbccddeeff").data(), out);
    CHECK(memcmp(out, hex("69c4e0d86a7b0430d8cdb78070b4c55a").data(), 16) == 0);
    CHECK(cmacSelfTest());
}

void testProtocol() {
    Rng rng(3);
    uint8_t secret[16], other[16], nonce[16], nonce2[16];
    for (int i = 0; i < 16; i++) secret[i] = rng.next(), other[i] = rng.next(), nonce[i] = rng.next(), nonce2[i] = rng.next();
    uint8_t c[kChallengeSize], back[16];
    Purpose purpose;
    encodeChallenge(Purpose::Unlock, nonce, c);
    CHECK(decodeChallenge(c, sizeof(c), purpose, back) && purpose == Purpose::Unlock && !memcmp(back, nonce, 16));
    CHECK(!decodeChallenge(c, sizeof(c) - 1, purpose, back));
    c[1] = 9;
    CHECK(!decodeChallenge(c, sizeof(c), purpose, back));

    Report r, got;
    r.motion = 0xA5;
    r.battery = 77;
    r.rssi = -63;
    uint8_t a[kAnswerSize];
    encodeAnswer(secret, Purpose::Unlock, nonce, r, a);
    CHECK(checkAnswer(secret, Purpose::Unlock, nonce, a, sizeof(a), got));
    CHECK(got.motion == 0xA5 && got.battery == 77 && got.rssi == -63);
    CHECK(!checkAnswer(secret, Purpose::Presence, nonce, a, sizeof(a), got)); // for another purpose
    CHECK(!checkAnswer(secret, Purpose::Lock, nonce, a, sizeof(a), got));
    CHECK(!checkAnswer(secret, Purpose::Unlock, nonce2, a, sizeof(a), got)); // to another challenge
    CHECK(!checkAnswer(other, Purpose::Unlock, nonce, a, sizeof(a), got));   // from another key
    CHECK(!checkNotice(secret, nonce, a, sizeof(a), got));                   // as another message
    CHECK(!checkAnswer(secret, Purpose::Unlock, nonce, a, sizeof(a) - 1, got));
    int accepted = 0;
    for (int bit = 0; bit < 8 * static_cast<int>(sizeof(a)); bit++) { // any bit changed on the way
        uint8_t bad[kAnswerSize];
        memcpy(bad, a, sizeof(a));
        bad[bit / 8] ^= static_cast<uint8_t>(1 << bit % 8);
        accepted += checkAnswer(secret, Purpose::Unlock, nonce, bad, sizeof(bad), got);
    }
    CHECK(accepted == 0);
    encodeNotice(secret, nonce, r, a);
    CHECK(checkNotice(secret, nonce, a, sizeof(a), got) && (got.flags & Report::kResting));
    CHECK(!checkAnswer(secret, Purpose::Presence, nonce, a, sizeof(a), got));

    uint8_t p[kPairingSize];
    encodePairing(secret, p);
    CHECK(decodePairing(p, sizeof(p), back) && !memcmp(back, secret, 16));
    memset(p + 1, 0, 16);
    CHECK(!decodePairing(p, sizeof(p), back));

    Info info, same;
    info.major = 1, info.minor = 2, info.patch = 3, info.battery = 55, info.batteryMv = 3777, info.faults = 0x21;
    info.upMinutes = 1234;
    memcpy(info.build, "ab12", 4);
    uint8_t i[kInfoSize];
    encodeInfo(info, i);
    CHECK(decodeInfo(i, sizeof(i), same) && same.batteryMv == 3777 && same.upMinutes == 1234 && same.faults == 0x21 &&
          !memcmp(same.build, "ab12", 4));

    uint8_t advert[31], status = 0;
    const size_t n = encodeAdvert(AdvertStatus::kPairingOpen | AdvertStatus::kPaired, advert);
    CHECK(n <= 31 && decodeAdvert(advert, n, status) && status == (AdvertStatus::kPairingOpen | AdvertStatus::kPaired));
    CHECK(!decodeAdvert(advert, n - 7, status)); // cut short
    advert[n - 2]++;                             // another version
    CHECK(!decodeAdvert(advert, n, status));
    for (int k = 0; k < 200000; k++) { // anybody may send anything
        uint8_t junk[31];
        for (uint8_t &b : junk) b = static_cast<uint8_t>(rng.next());
        if (k & 1) memcpy(junk, advert, 21); // starts like ours
        decodeAdvert(junk, rng.next() % 32, status);
        decodeInfo(junk, rng.next() % 32, same);
        decodeChallenge(junk, rng.next() % 32, purpose, back);
    }
}

void testFob() {
    Fob fob;
    uint32_t t = 0xFFFFFF00u; // the clock comes round during the test
    fob.start(t, true);
    CHECK(fob.pairingOpen());
    const auto wait = [&](uint32_t ms) {
        for (uint32_t end = t + ms; t != end; t += 50) fob.tick(t);
        fob.tick(t);
    };
    wait(59000);
    CHECK(fob.pairingOpen());
    wait(2000);
    CHECK(!fob.pairingOpen());
    wait(28 * 60000);
    CHECK(fob.state() == Fob::State::Talking); // still in the half hour after the reset
    fob.connected(t);
    fob.challenged(t);
    CHECK(!fob.takeNotice());
    wait(60000 + 100);
    CHECK(fob.state() == Fob::State::Resting && fob.takeNotice() && !fob.takeNotice());
    wait(4100);
    CHECK(fob.state() == Fob::State::Silent && fob.shouldDrop(t));
    fob.disconnected();
    wait(100000000);
    CHECK(fob.state() == Fob::State::Silent);
    fob.moved(t);
    CHECK(fob.state() == Fob::State::Talking && fob.motion() == 1);
    wait(1000);
    CHECK(fob.motion() == 4);
    fob.moved(t);
    CHECK(movingSlots(fob.motion(), 8) == 2);
    wait(55000);
    CHECK(fob.state() == Fob::State::Talking && fob.motion() == 0);
    wait(1500);
    CHECK(fob.state() == Fob::State::Resting && !fob.takeNotice()); // nobody connected to tell
    fob.moved(t);
    CHECK(fob.state() == Fob::State::Talking);
    fob.connected(t);
    wait(9000);
    CHECK(!fob.shouldDrop(t));
    wait(2000);
    CHECK(fob.shouldDrop(t)); // connected and never asked anything

    fob.start(t, false);
    CHECK(!fob.pairingOpen());

    CHECK(ledAtReset(0, 0) == Led::Green && ledAtReset(0, 5000) == Led::Done);
    const auto flashes = [](uint8_t faults) {
        int n = 0;
        bool red = false;
        for (uint32_t ms = 0; ledAtReset(faults, ms) != Led::Done; ms += 10) {
            const bool now = ledAtReset(faults, ms) == Led::Red;
            n += now && !red;
            red = now;
        }
        return n;
    };
    CHECK(flashes(1) == 3 && flashes(2) == 6 && flashes(1 << 5) == 18 && flashes(5) == 12);
    CHECK(batteryPercent(4200) == 100 && batteryPercent(3000) == 0 && batteryPercent(3790) == 48);
    for (int mv = 3000; mv < 4300; mv++) {
        if (batteryPercent(static_cast<uint16_t>(mv)) > batteryPercent(static_cast<uint16_t>(mv + 1))) CHECK(false);
    }
}

void testSettingsAndLog() {
    Settings s;
    const Settings defaults;
    clampSettings(s);
    CHECK(s.nearDbm == defaults.nearDbm && s.farDbm == defaults.farDbm && s.parkHours == 48);
    s.farDbm = -40, s.nearDbm = -50, s.scanOnMs = 5000, s.scanEveryMs = 1000, s.maxCommands = 500;
    clampSettings(s);
    CHECK(s.farDbm == -56 && s.scanOnMs == 1000 && s.maxCommands == 20);
    CHECK(findSetting("far") && !findSetting("autoLock") && !findSetting(""));
    for (const SettingInfo &i : kSettings) CHECK(strlen(i.key) <= 15 && defaults.*i.field >= i.min && defaults.*i.field <= i.max);

    LevelFilter f;
    f.add(0, -60), f.add(300, -90);
    CHECK(!f.valid());
    f.add(600, -62);
    CHECK(f.valid() && f.level() == -62);
    f.add(900, -61), f.add(1200, -30);
    CHECK(f.level() == -61);
    f.expire(4000);
    CHECK(!f.valid());

    // Every kind of record makes a line, whatever is in it.
    Rng rng(9);
    for (int type = 0; type < 60; type++) {
        for (int k = 0; k < 300; k++) {
            LogRecord r;
            r.type = static_cast<LogType>(type);
            r.epoch = k & 1 ? rng.next() : 0;
            r.length = static_cast<uint8_t>(rng.next() % 15);
            for (uint8_t &b : r.data) b = static_cast<uint8_t>(rng.next());
            seal(r);
            char text[300], little[20];
            const size_t n = formatRecord(r, text, sizeof(text));
            if (n >= 256 || strlen(text) != n) CHECK(false);
            if (formatRecord(r, little, sizeof(little)) >= sizeof(little)) CHECK(false);
            if (type && !intact(r)) CHECK(false);
            r.data[k % 14] ^= 1;
            if (intact(r)) CHECK(false);
        }
    }
}

// Bluetooth cut off after two failures, and the search after two days.
void testBoot() {
    Settings on;
    on.autoUnlock = 1;
    const uint64_t hour = 3600000000ull;
    Guard g;
    Stay stay;
    const auto search = [&](uint64_t now) { return maySearch(on, true, g, stay, now); };

    // A power-up, a restart and a wake-up are nobody's fault with it off.
    for (Start s : {Start::PowerOn, Start::Ordered, Start::Wake, Start::Crash}) CHECK(!g.onStart(s) && !g.strikes);

    // Gone while starting, however it looks: twice, and it is off.
    g.starting();
    CHECK(g.onStart(Start::PowerOn) && g.strikes == 1 && search(0) == Search::Allowed);
    g.starting();
    CHECK(g.onStart(Start::Crash) && g.strikes == 2 && g.cutOff() && search(0) == Search::CutOff);
    CHECK(!g.onStart(Start::Crash) && g.strikes == 2);
    CHECK(g.forgive() && !g.forgive() && search(0) == Search::Allowed);

    // The plug pulled once it had settled is not a strike, a crash is.
    g.starting();
    CHECK(g.settled() && !g.settled() && g.onStart(Start::PowerOn) && !g.strikes);
    g.starting(), g.settled();
    CHECK(g.onStart(Start::Crash) && g.strikes == 1);
    // Forgiven after enough stays that went well, not by ones that were too short to tell.
    for (int i = 0; i < 100; i++) g.starting(), g.stopped();
    CHECK(g.strikes == 1);
    for (int i = 1; i < Guard::kForgiveAfter; i++) g.starting(), g.settled(), g.stopped();
    CHECK(g.strikes == 1);
    g.starting(), g.settled(), g.stopped();
    CHECK(!g.strikes);
    // Does not start at all, twice.
    g.starting(), g.failed();
    CHECK(!g.cutOff());
    g.starting(), g.failed();
    CHECK(g.cutOff() && g.mark == Guard::Mark::Off);
    g.forgive();

    // The stay: whatever memory holds at power-up is none.
    stay.magic = stay.searchOver = 0xA5A5A5A5, stay.sinceUs = 0xA5A5A5A5A5A5A5A5ull;
    CHECK(!stay.valid(~0ull) && search(5 * hour) == Search::Allowed);
    stay.begin(3 * hour);
    CHECK(stay.valid(3 * hour) && !stay.valid(2 * hour));
    CHECK(search(3 * hour + 48 * hour - 1) == Search::Allowed && search(3 * hour + 48 * hour) == Search::Over);
    on.parkHours = 72;
    CHECK(search(3 * hour + 48 * hour) == Search::Allowed);
    stay.searchOver = 1;
    CHECK(search(4 * hour) == Search::Over);
    stay.end();
    CHECK(!stay.valid(4 * hour) && search(4 * hour) == Search::Allowed);

    CHECK(maySearch(on, false, g, stay, 0) == Search::NotSetUp);
    CHECK(maySearch(Settings(), true, g, stay, 0) == Search::NotSetUp);
}

void testSurvey() {
    const auto fill = [](Recorder &r, Place p, double seconds, std::function<int(double)> level, bool moving) {
        uint32_t t = 5000;
        r.begin(p, t);
        for (double s = 0; s < seconds; s += 0.3) {
            t = 5000 + static_cast<uint32_t>(s * 1000);
            const int v = level(s);
            if (v > -100) r.add(t, static_cast<int8_t>(v), moving);
        }
        return r.end(5000 + static_cast<uint32_t>(seconds * 1000));
    };
    static Recorder r;
    PlaceStats p[kPlaces];
    CHECK(!judge(p).complete);
    p[0] = fill(r, Place::Around, 45, [](double s) { return -64 + static_cast<int>(6 * std::sin(s)); }, true);
    p[1] = fill(r, Place::Seat, 20, [](double) { return -58; }, false);
    p[2] = fill(r, Place::Glovebox, 20, [](double) { return -55; }, false);
    p[3] = fill(r, Place::Boot, 20, [](double s) { return s > 5 && s < 8 ? -74 : -70; }, false);
    p[4] = fill(r, Place::Away, 40, [](double s) { return -60 - static_cast<int>(1.6 * std::min(s, 40 - s)); }, true);
    for (int i = 0; i < kPlaces; i++) CHECK(checkRecording(static_cast<Place>(i), p[i]) == RecordingFault::None);
    Verdict v = judge(p);
    CHECK(v.complete && v.unlockOk && v.lockOk);
    CHECK(v.baseDbm == -74 && v.farDbm <= v.baseDbm - 6 && v.farDbm > v.awayDbm);
    CHECK(v.nearDbm - v.farDbm >= kNearFarMinGap);
    // The boot as weak as fifteen metres away: no locking by itself.
    p[3] = fill(r, Place::Boot, 20, [](double) { return -86; }, false);
    v = judge(p);
    CHECK(v.unlockOk && !v.lockOk && v.nearDbm - v.farDbm >= kNearFarMinGap);
    // Nothing to tell apart at all.
    p[0] = fill(r, Place::Around, 45, [](double) { return -84; }, true);
    CHECK(!judge(p).unlockOk);

    CHECK(checkRecording(Place::Around, fill(r, Place::Around, 10, [](double) { return -60; }, true)) == RecordingFault::TooShort);
    CHECK(checkRecording(Place::Around, fill(r, Place::Around, 40, [](double) { return -60; }, false)) == RecordingFault::KeyWasStill);
    CHECK(checkRecording(Place::Seat, fill(r, Place::Seat, 20, [](double s) { return s < 5 ? -60 : -120; }, false)) == RecordingFault::TooFewAnswers);
    CHECK(checkRecording(Place::Away, fill(r, Place::Away, 40, [](double) { return -60; }, true)) == RecordingFault::NotFarEnough);
    CHECK(checkRecording(Place::Seat, r.end(0)) != RecordingFault::None);
    // Lost for a while when walking away: that is what away is.
    const PlaceStats lost = fill(r, Place::Away, 40, [](double s) { return s > 15 && s < 25 ? -120 : -60 - static_cast<int>(2 * std::min(s, 40 - s)); }, true);
    CHECK(checkRecording(Place::Away, lost) == RecordingFault::None && lost.longestGapS >= 9);
}

// --- the scenarios ----------------------------------------------------------------

// The guided procedure done once, for all the scenarios that start after it.
struct Ready {
    Flash flash;
    uint8_t secret[kSecretSize];
};

// The rules one by one, without radio and chance: near is -65 dBm or more, far
// less than -85, for three seconds.
struct Rules {
    Decider d;
    CarState car;
    Settings s;
    uint32_t now = 100000;

    Rules() {
        s.autoLock = s.autoUnlock = 1;
        d.begin(now);
        frame(kIdLocks, 2, 0x1F);
        doors(0);
    }
    void frame(uint16_t id, int byte, uint8_t value) {
        CanFrame f{id, 8, {}};
        f.data[byte] = value;
        car.onFrame(f, now);
    }
    void doors(uint8_t bits) { frame(kIdDoors, 5, bits); }
    void locked(bool yes) { frame(kIdLocks, 2, yes ? 0 : 0x1F); }
    // Heard this strong for so long, moving or not. What it wanted first, and when.
    DoorAction hears(int8_t rssi, double seconds, uint8_t motion = 0xFF, bool resting = false) {
        const uint32_t start = now;
        DoorAction wanted = DoorAction::None;
        for (; now - start < seconds * 1000; now += 300) {
            d.onSample({now, rssi, motion, resting}, s);
            const DoorAction a = d.next(now, car, s);
            if (a != DoorAction::None && wanted == DoorAction::None) wanted = a, afterMs = now - start;
        }
        return wanted;
    }
    uint32_t afterMs = 0;
};

void testRules() {
    { // out, the door shut, and away
        Rules r;
        r.doors(0x20);
        CHECK(r.hears(-55, 3) == DoorAction::None);
        r.doors(0);
        CHECK(r.hears(-55, 3) == DoorAction::None);
        CHECK(r.hears(-95, 10) == DoorAction::Lock && r.afterMs >= 3000 && r.afterMs < 5000);
    }
    { // away before the door was shut
        Rules r;
        r.doors(0x20);
        r.hears(-55, 3);
        r.hears(-95, 1);
        r.doors(0);
        CHECK(r.hears(-95, 30) == DoorAction::None);
    }
    { // what was heard with the boot open says nothing of the key once it is shut
        Rules r;
        r.doors(0x02);
        r.hears(-55, 3);
        r.doors(0);
        CHECK(r.hears(-95, 30) == DoorAction::None);
    }
    { // seen at the car after that: gone, but for twice as long
        Rules r;
        r.doors(0x02);
        r.hears(-55, 3);
        r.doors(0);
        r.hears(-55, 3);
        CHECK(r.hears(-95, 15) == DoorAction::Lock && r.afterMs >= 6000 && r.afterMs < 8000);
    }
    { // the same after having lain still
        Rules r;
        r.hears(-55, 3);
        r.hears(-55, 1, 0, true);
        CHECK(r.hears(-95, 30) == DoorAction::None); // not seen at the car since
        r.hears(-55, 3);
        CHECK(r.hears(-95, 15) == DoorAction::Lock && r.afterMs >= 6000);
    }
    { // not moving, it has not gone anywhere
        Rules r;
        r.hears(-55, 3);
        CHECK(r.hears(-95, 30, 0) == DoorAction::None && !r.d.armed());
    }
    { // after the original remote two seconds in the shade are not away: four are
        Rules r;
        r.hears(-55, 3);
        r.d.onRemoteUsed();
        r.locked(true);
        r.hears(-95, 3.6);
        CHECK(!r.d.armed() && r.hears(-55, 10) == DoorAction::None);
        r.hears(-95, 6);
        CHECK(r.d.armed() && r.hears(-55, 10) == DoorAction::Unlock);
    }
    { // ... with no remote, two will do
        Rules r;
        r.hears(-55, 3);
        r.locked(true);
        r.hears(-95, 3.6);
        CHECK(r.d.armed());
    }
}

constexpr uint8_t kBoot = 0x02; // of 0x620 byte 5: a guess, as long as it is none of the side doors

void guided(World &w, bool insideOpens = true, bool bootReported = true) {
    w.startEngine(Engine::Mode::Guided);
    w.car.locks = 0x1F;
    w.key.metres = 1;
    w.key.moving = false;
    CHECK(w.until(3, [&] { return w.engine->link().state() != Link::State::Starting; }));
    w.key.fob.start(w.now, true); // reset pressed
    CHECK(w.engine->pair(w.now) == Refusal::None);
    CHECK(w.until(20, [&] { return w.engine->link().ready(); }));
    CHECK(w.engine->pairing().valid && w.key.paired);
    CHECK(sameBytes(w.engine->pairing().secret, w.key.secret, 16));

    CHECK(w.engine->setSwitch(DoorAction::Unlock, true) == Refusal::EarlierSteps);
    CHECK(w.engine->setSwitch(DoorAction::Lock, true) == Refusal::EarlierSteps);

    const auto record = [&](Place place) {
        CHECK(w.until(10, [&] { return w.engine->link().ready(); }));
        CHECK(w.engine->record(place, w.now) == Refusal::None);
    };
    record(Place::Around);
    w.around(45);
    w.engine->stopRecording(w.now);
    w.key.moving = false;
    for (const auto &[place, where] : {std::pair{Place::Seat, Where::Seat}, {Place::Glovebox, Where::Glovebox}, {Place::Boot, Where::Boot}}) {
        const bool boot = place == Place::Boot && bootReported;
        if (boot) w.run(10);
        CHECK(!w.engine->progress().bootSeen);
        if (boot) w.car.openDoor(kBoot, w.now);
        w.run(1);
        w.key.where = where;
        w.run(1);
        if (boot) w.car.closeDoors(w.now);
        w.run(2);
        CHECK(w.engine->progress().bootSeen == boot);
        record(place);
        w.run(22);
        CHECK(!w.engine->recorder().active()); // stops by itself
    }
    w.key.metres = 1.5;
    w.key.where = Where::Outside;
    w.key.moving = true;
    w.run(3);
    record(Place::Away);
    w.walk(15);
    w.run(5);
    w.walk(1.5);
    w.engine->stopRecording(w.now);
    for (int i = 0; i < kPlaces; i++) CHECK(w.engine->recordingFault(static_cast<Place>(i)) == RecordingFault::None);
    CHECK(w.engine->progress().verdict.complete);
    CHECK(w.engine->progress().verdict.unlockOk);

    // The locks, from the driver's seat.
    w.key.where = Where::Seat;
    w.key.moving = false;
    w.run(2);
    const auto command = [&](DoorAction a) {
        CHECK(w.engine->command(a, w.now) == Refusal::None);
        CHECK(w.engine->command(a, w.now) == Refusal::Busy);
        CHECK(w.until(12, [&] { return w.engine->manual() == Manual::Over; }));
        return w.engine->manualResult();
    };
    CHECK(command(DoorAction::Lock) == DoorResult::Done);
    CHECK(w.car.locks == 0);
    w.run(8); // asleep
    CHECK(command(DoorAction::Unlock) == DoorResult::Done);
    CHECK(w.car.locks == 0x1F);
    CHECK(command(DoorAction::Lock) == DoorResult::Done);
    CHECK(w.engine->waitingInside());
    CHECK(w.engine->setSwitch(DoorAction::Lock, true) == Refusal::EarlierSteps);
    w.run(5);
    if (insideOpens) {
        w.car.openFromInside(w.now);
        w.run(1);
        CHECK(w.engine->progress().insideOpened);
        w.car.closeDoors(w.now);
    }
    w.run(1);
    CHECK(w.engine->setSwitch(DoorAction::Unlock, true) == Refusal::None);
}

const Ready &ready() {
    static Ready r = [] {
        World w(1, g_logs);
        guided(w);
        CHECK(w.engine->progress().verdict.lockOk);
        CHECK(w.engine->setSwitch(DoorAction::Lock, true) == Refusal::None);
        CHECK(w.broken.empty());
        Ready out;
        out.flash = w.flash;
        memcpy(out.secret, w.key.secret, sizeof(out.secret));
        return out;
    }();
    return r;
}

// Parked, the owner still in the seat with the key on them.
void park(World &w) {
    w.flash = ready().flash;
    memcpy(w.key.secret, ready().secret, sizeof(w.key.secret));
    w.key.paired = true;
    // Long after its reset.
    Fob::Timing timing;
    timing.resetMs = 0;
    w.key.fob.start(w.now, false, timing);
    w.key.where = Where::Seat;
    w.key.moving = true;
    w.car.locks = 0x1F;
    w.car.wakeUp(w.now);
    w.verbose = g_verbose;
    w.startEngine(Engine::Mode::Parked);
}

void getOut(World &w) {
    w.run(3);
    w.car.openDoor(0x20, w.now);
    w.run(2);
    w.key.where = Where::Outside;
    w.key.metres = 1.2;
    w.run(3);
    w.car.closeDoors(w.now);
    w.run(1);
}

// Out, and away until it is locked.
void leave(World &w, double metres = 40) {
    getOut(w);
    w.walk(metres);
}

void done(World &w) {
    w.during = nullptr;
    w.run(4); // whatever is under way ends
    for (const std::string &b : w.broken) {
        printf("  BROKEN RULE in %s: %s\n", g_scenario, b.c_str());
        g_failures++;
    }
    CHECK(!w.car.held);
    CHECK(w.car.pressesWhileOn == 0);
    CHECK(w.car.doorsOpenWhenLocked == 0);
}

void guidedProcedure(uint64_t seed) {
    World w(seed, g_logs);
    w.verbose = g_verbose;
    guided(w);
    CHECK(w.engine->setSetting("far", w.engine->progress().verdict.baseDbm) == Refusal::BadValue || !w.engine->mayLock());
    CHECK(w.engine->setSetting("parkHours", 24) == Refusal::None && w.flash.settings.parkHours == 24);
    CHECK(w.engine->setSetting("parkHours", 1000) == Refusal::BadValue);
    CHECK(w.engine->setSetting("nonsense", 1) == Refusal::BadValue);
    // The same key again: nothing is lost. Another one: all to be done anew.
    w.key.where = Where::Outside;
    w.key.fob.start(w.now, true);
    CHECK(w.engine->pair(w.now) == Refusal::None);
    CHECK(w.until(20, [&] { return w.engine->link().ready() && !w.engine->link().pairingUnderWay(); }));
    CHECK(w.engine->settings().autoUnlock);
    w.key.address.bytes[0]++;
    w.key.fob.start(w.now, true);
    w.ether.disconnect();
    CHECK(w.engine->pair(w.now) == Refusal::None);
    CHECK(w.until(20, [&] { return w.engine->link().ready() && !w.engine->link().pairingUnderWay(); }));
    CHECK(!w.engine->settings().autoUnlock && !w.engine->progress().verdict.complete);
    w.ether.jammed = true;
    CHECK(w.until(30, [&] { return w.ether.scanning(); }));
    CHECK(w.engine->forget(w.now) == Refusal::None && !w.flash.pairing.valid);
    w.run(10);
    CHECK(!w.ether.scanning()); // for nobody
    done(w);
}

void insideDoesNotOpen(uint64_t seed) {
    World w(seed, g_logs);
    guided(w, false);
    CHECK(w.engine->setSwitch(DoorAction::Lock, true) == Refusal::EarlierSteps);
    // The remote opening the car is not the inside handle.
    w.car.remote(4, w.now);
    w.run(1);
    w.car.openDoor(0x20, w.now);
    w.run(1);
    CHECK(!w.engine->progress().insideOpened);
    // Nor is the lock button inside, before a door is opened.
    w.car.closeDoors(w.now);
    w.run(1);
    CHECK(w.engine->command(DoorAction::Lock, w.now) == Refusal::None);
    CHECK(w.until(12, [&] { return w.engine->waitingInside(); }));
    w.run(2);
    w.car.unlockInside(w.now);
    w.run(4);
    w.car.openDoor(0x20, w.now);
    w.run(1);
    CHECK(!w.engine->progress().insideOpened && w.engine->insideMissed());
    CHECK(w.engine->setSwitch(DoorAction::Lock, true) == Refusal::EarlierSteps);
    done(w);
}

// The car says nothing of its boot: it could be locked with the key just put there.
void bootNotReported(uint64_t seed) {
    World w(seed, g_logs);
    guided(w, true, false);
    CHECK(w.engine->progress().insideOpened && w.engine->progress().verdict.lockOk);
    CHECK(w.engine->mayUnlock() && !w.engine->mayLock());
    CHECK(w.engine->setSwitch(DoorAction::Lock, true) == Refusal::EarlierSteps);
    w.car.openDoor(kBoot, w.now); // it does, after all; awake, that proves little
    w.run(1);
    w.car.closeDoors(w.now);
    w.run(1);
    CHECK(!w.engine->mayLock() && !w.engine->bootReady());
    CHECK(w.until(20, [&] { return w.engine->bootReady(); }));
    w.car.openDoor(kBoot, w.now);
    w.run(2);
    w.car.closeDoors(w.now);
    w.run(1);
    CHECK(w.engine->setSwitch(DoorAction::Lock, true) == Refusal::None);
    done(w);
}

void pairingFailures(uint64_t seed) {
    World w(seed, g_logs);
    w.startEngine(Engine::Mode::Guided);
    w.key.metres = 1;
    w.run(1);
    const auto attempt = [&] {
        CHECK(w.engine->pair(w.now) == Refusal::None);
        w.until(60, [&] { return !w.engine->link().pairingUnderWay(); });
        return w.engine->pairingFault();
    };
    w.key.fob.start(w.now, false); // its minute is over
    CHECK(attempt() == PairingFault::WindowClosed && !w.flash.pairing.valid);
    w.ether.jammed = true;
    CHECK(attempt() == PairingFault::NotFound);
    // Somebody else's, open for pairing out in the street.
    w.ether.jammed = false;
    w.key.where = Where::Outside;
    w.key.metres = 25;
    w.key.fob.start(w.now, true);
    CHECK(attempt() == PairingFault::TooFar && !w.flash.pairing.valid);
    w.key.metres = 1;
    w.key.fob.start(w.now, true);
    w.ether.keepsSecrets = false;
    CHECK(attempt() == PairingFault::NotStored && !w.flash.pairing.valid);
    w.ether.keepsSecrets = true;
    w.key.fob.start(w.now, true);
    w.until(5, [&] { return !w.ether.connected(); });
    CHECK(attempt() == PairingFault::None && w.flash.pairing.valid);
    done(w);
}

void arrival(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    leave(w);
    CHECK(w.count(DoorAction::Lock) == 1);
    CHECK(w.car.locks == 0);
    CHECK(w.key.metres > 5);
    w.standStill(120); // the key goes silent far away
    w.run(20 * 60);
    CHECK(w.count(DoorAction::Unlock) == 0);
    const int before = w.ether.challenges;
    w.walk(1.2);
    w.key.moving = true;
    CHECK(w.until(8, [&] { return w.car.locks == 0x1F; }));
    CHECK(w.count(DoorAction::Unlock) == 1);
    CHECK(w.ether.challenges > before); // a fresh answer for it
    w.car.openDoor(0x20, w.now);
    w.run(20);
    CHECK(w.started.size() == 2);
    done(w);
}

void departure(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    getOut(w);
    CHECK(w.started.empty());
    const uint32_t t0 = w.now;
    w.walk(35);
    CHECK(w.count(DoorAction::Lock) == 1 && w.started.size() == 1);
    if (w.started.size() == 1) CHECK(w.started[0].ms - t0 > 3000);
    CHECK(w.car.locks == 0 && w.car.lockings == 1);
    done(w);
}

// Past the car on the other side of the road.
void passingBy(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    leave(w, 45);
    w.run(40);
    w.walk(9);
    w.key.metres = 8;
    w.run(3);
    w.walk(45);
    CHECK(w.count(DoorAction::Unlock) == 0);
    CHECK(w.car.locks == 0);
    done(w);
}

// The keys left in the car, the owner walks away without them.
void forgotten(uint64_t seed, Where where) {
    World w(seed, g_logs);
    park(w);
    w.run(4);
    w.car.openDoor(0x20, w.now);
    w.key.where = where;
    w.run(4);          // moved about while being put there
    w.key.moving = false;
    w.run(0.5);
    w.car.closeDoors(w.now);
    for (int i = 0; i < 20; i++) { // somebody shuts something, a lorry goes by
        w.key.moving = true;
        w.run(1.2);
        w.key.moving = false;
        w.run(w.rng.between(1, 60));
    }
    w.run(1200);
    CHECK(w.started.empty());
    CHECK(w.car.locks == 0x1F);
    done(w);
}
void forgottenOnSeat(uint64_t seed) { forgotten(seed, Where::Seat); }
void forgottenInBoot(uint64_t seed) { forgotten(seed, Where::Boot); }

// The key, in a jacket, goes into the boot, and the shopping on top of it: weaker
// and weaker, and shaken as the boot is shut, like a key walking away.
void loadedBoot(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    getOut(w);
    w.walk(2.5); // round to the back
    w.car.openDoor(kBoot, w.now);
    w.run(2);
    w.key.where = Where::Boot;
    const double cover = 5 + 5 * (seed % 4), seconds = w.rng.between(5, 40);
    const bool last = seed % 8 >= 4; // a heavy bag, just before it is shut
    w.ether.lidDb = 10;              // more gets out with the lid open
    for (const uint32_t t0 = w.now; w.now - t0 < seconds * 1000;) {
        w.ether.coverDb = last ? 0 : cover * (w.now - t0) / (seconds * 1000);
        w.key.moving = w.now / 1000 % 5 != 0;
        w.step();
    }
    w.ether.coverDb = cover;
    w.key.moving = true;
    w.run(w.rng.between(0.3, 1.5));
    w.car.closeDoors(w.now);
    w.ether.lidDb = 0;
    w.run(w.rng.between(0.5, 5));
    w.key.moving = false;
    w.run(30);
    for (int i = 0; i < 12; i++) { // the car is leant on, a lorry goes by
        w.key.moving = true;
        w.run(w.rng.between(0.5, 8));
        w.key.moving = false;
        w.run(w.rng.between(5, 200));
    }
    CHECK(w.count(DoorAction::Lock) == 0);
    CHECK(w.car.locks == 0x1F);
    done(w);
}

// Out of earshot before it could lock, and then for hours not far away: at home,
// say, where somebody picks it up. It is not leaving the car then.
void movedLater(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    getOut(w);
    w.ether.jammed = true;
    w.walk(15);
    w.standStill(600 + seed * 60);
    w.ether.jammed = false;
    for (int i = 0; i < 10; i++) {
        w.walk(w.rng.between(13, 25), 0.8);
        w.standStill(w.rng.between(20, 200));
    }
    CHECK(w.started.empty());
    CHECK(w.car.locks == 0x1F);
    done(w);
}

// Locked with the original remote, and the owner stands about for a while, now
// and then with the whole body between key and car.
void remoteAndStays(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    getOut(w);
    w.car.remote(2, w.now);
    w.run(2);
    w.key.moving = true;
    for (int i = 0; i < 25; i++) {
        w.key.metres = w.rng.between(0.8, 2);
        w.key.pocketDb = w.rng.between(0, 6);
        w.run(w.rng.between(2, 8));
        w.key.pocketDb = 25;
        w.run(w.rng.between(0.5, 2));
    }
    CHECK(w.started.empty() && w.car.locks == 0);
    done(w);
}

// Locked again by somebody inside, soon after we have unlocked it; or it locked
// itself, with the key put down close by and picked up much later.
void lockedBySomebody(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    leave(w);
    w.run(30);
    const bool itself = seed & 1;
    w.car.relocks = itself;
    w.walk(1.2);
    CHECK(w.until(10, [&] { return w.car.locks == 0x1F; }));
    if (itself) {
        w.standStill(1000);
        CHECK(w.logged("locked itself again"));
    } else {
        w.run(10);
        w.car.lockInside(w.now);
    }
    w.around(60);
    CHECK(w.count(DoorAction::Unlock) == 1 && w.car.locks == 0);
    done(w);
}

// The car locks itself again while the owner stands next to it, talking.
void locksItself(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    leave(w);
    w.run(30);
    w.car.relocks = true;
    w.walk(1.2);
    CHECK(w.until(10, [&] { return w.car.locks == 0x1F; }));
    w.around(25);
    CHECK(w.until(15, [&] { return w.logged("locked itself again"); }));
    w.key.moving = true;
    CHECK(w.until(15, [&] { return w.car.locks == 0x1F; }));
    w.around(300); // and not for ever
    CHECK(w.count(DoorAction::Unlock) == 3);
    done(w);
}

// ... and somebody rocks the car the whole time: only the signal is left to
// tell, and it does.
void forgottenAndRocked(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    getOut(w);
    w.key.where = Where::Boot;
    w.key.moving = true;
    w.run(600);
    CHECK(w.started.empty());
    done(w);
}

// The car locked with the original remote, this key asleep inside: whatever is
// done to the car or to the radio from outside, it stays locked.
void asleepInside(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    w.key.where = seed & 1 ? Where::Seat : Where::Boot;
    w.key.moving = false;
    if (seed % 4 < 2) { // asleep before the search began, and nothing has woken it
        w.run(90);
        CHECK(w.key.fob.state() == Fob::State::Silent);
        w.crash(Engine::Mode::Parked);
    }
    w.car.openDoor(0x20, w.now);
    w.run(4);
    w.car.closeDoors(w.now);
    w.car.remote(2, w.now);
    w.run(180);
    CHECK(w.car.locks == 0);
    const auto rock = [&](double seconds) {
        w.key.moving = true;
        w.run(seconds);
        w.key.moving = false;
    };
    for (int i = 0; i < 6; i++) {
        switch (seed % 3) {
        case 0: break;
        case 1: // it seems to be picked up, far away, and is not heard again
            w.during = [&] { w.ether.forge(-95, false); };
            w.run(3);
            w.during = nullptr;
            break;
        case 2: // heard, then drowned
            rock(w.rng.between(2, 6));
            w.ether.jammed = true;
            w.run(75);
            w.ether.jammed = false;
            break;
        }
        w.run(w.rng.between(35, 90));
        rock(w.rng.between(2, 12));
    }
    CHECK(w.started.empty());
    CHECK(w.car.locks == 0);
    done(w);
}

// The owner sits next to the locked car, or in it, for a while.
void restingNearby(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    w.run(10);
    w.car.remote(2, w.now); // locks it from the inside
    w.run(5);
    CHECK(w.car.locks == 0);
    w.standStill(300);
    CHECK(w.engine->decider().where() == Whereabouts::Resting);
    CHECK(w.key.fob.state() == Fob::State::Silent);
    w.key.moving = true;
    w.run(30);
    w.standStill(200);
    w.key.moving = true;
    w.run(30);
    CHECK(w.started.empty());
    CHECK(w.car.locks == 0);
    done(w);
}

void comesAndGoes(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    getOut(w);
    // Standing at the car, with the signal cut every few seconds.
    w.during = [&] { w.ether.jammed = w.now % 9000 < 3000 + seed % 5 * 600; };
    w.around(180);
    w.during = nullptr;
    w.ether.jammed = false;
    CHECK(w.started.empty()); // not hearing the key locks nothing
    w.walk(40);
    CHECK(w.count(DoorAction::Lock) == 1);
    w.run(60);
    // Back through the same bad air.
    w.during = [&] { w.ether.jammed = w.now % 5000 < 1500; };
    w.walk(1.2);
    CHECK(w.until(15, [&] { return w.car.locks == 0x1F; }));
    CHECK(w.count(DoorAction::Unlock) == 1);
    done(w);
}

void lostWhileLeaving(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    getOut(w);
    w.walk(3);
    w.ether.jammed = true; // gone for good, from one moment to the next
    w.walk(60);
    w.run(600);
    CHECK(w.started.empty());
    CHECK(w.car.locks == 0x1F);
    done(w);
}

// Lost right after asking for the answer that would have unlocked the car.
void lostWhileConfirming(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    leave(w);
    w.run(40);
    w.during = [&] {
        if (w.logged("decided to unlock")) w.ether.dropAnswers = true;
    };
    w.walk(1.2);
    w.run(20);
    CHECK(w.logged("decided to unlock"));
    CHECK(w.count(DoorAction::Unlock) == 0);
    w.during = nullptr;
    w.ether.dropAnswers = false; // and it works again as soon as it is heard
    CHECK(w.until(20, [&] { return w.car.locks == 0x1F; }));
    done(w);
}

void impostors(uint64_t seed) {
    // All the key ever said, recorded while the owner came and went...
    std::vector<std::vector<uint8_t>> tape;
    {
        World w(seed, g_logs);
        park(w);
        leave(w);
        w.run(40);
        w.walk(1.2);
        w.run(5);
        tape = w.key.heardAnswers;
    }
    CHECK(tape.size() > 20);
    for (int kind = 0; kind < 4; kind++) {
        World w(seed + 1, g_logs);
        park(w);
        leave(w);
        w.run(5);
        CHECK(w.car.locks == 0);
        w.key.metres = 500;
        w.run(60);
        size_t next = 0;
        Rng rng(seed);
        w.ether.impostor = [&](const uint8_t *data, size_t n) -> std::vector<uint8_t> {
            std::vector<uint8_t> a(kAnswerSize);
            Purpose purpose;
            uint8_t nonce[kNonceSize], wrong[kSecretSize] = {1, 2, 3};
            decodeChallenge(data, n, purpose, nonce);
            Report r;
            r.motion = 0xff;
            switch (kind) {
            case 0: return tape[next++ % tape.size()]; // played back, right at the door
            case 1: encodeAnswer(wrong, purpose, nonce, r, a.data()); return a; // another secret
            case 2:
                for (uint8_t &b : a) b = static_cast<uint8_t>(rng.next());
                return a;
            default: return std::vector<uint8_t>(data, data + n); // the question itself
            }
        };
        w.run(600);
        CHECK(w.count(DoorAction::Unlock) == 0);
        CHECK(w.car.locks == 0);
        CHECK(w.logged("another secret") || kind == 3);
        // The real one still opens afterwards.
        w.ether.impostor = nullptr;
        w.key.metres = 45;
        w.run(70);
        w.walk(1.2);
        CHECK(w.until(15, [&] { return w.car.locks == 0x1F; }));
        done(w);
    }
}

// The answer of a moment ago, sent once more for each new challenge.
void repeatedAnswer(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    leave(w);
    w.run(40);
    std::vector<uint8_t> first;
    w.ether.impostor = [&](const uint8_t *data, size_t n) {
        Purpose purpose;
        uint8_t nonce[kNonceSize];
        decodeChallenge(data, n, purpose, nonce);
        if (first.empty()) { // through a relay, say: one good answer gets out
            first.resize(kAnswerSize);
            Report r;
            r.motion = 0xff;
            encodeAnswer(w.key.secret, purpose, nonce, r, first.data());
        }
        return first;
    };
    w.run(300);
    CHECK(w.count(DoorAction::Unlock) == 0 && w.car.locks == 0);
    done(w);
}

void originalRemote(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    getOut(w);
    w.car.remote(2, w.now); // locked by hand, at the car
    w.run(3);
    CHECK(w.car.locks == 0 && w.engine->decider().remoteInCharge());
    w.run(10);
    w.car.remote(4, w.now); // unlocked again, something to take out
    w.run(3);
    w.walk(40); // left open on purpose: the remote is in charge
    w.run(40);
    CHECK(w.started.empty() && w.car.locks == 0x1F);
    CHECK(!w.engine->decider().remoteInCharge());
    // Back: ours again.
    w.walk(1.2);
    w.run(5);
    w.walk(40);
    CHECK(w.count(DoorAction::Lock) == 1 && w.car.locks == 0);
    // Its count goes on from ours, and ours from its.
    w.car.remote(4, w.now);
    w.run(5);
    CHECK(w.car.locks == 0x1F);
    w.walk(80);
    w.run(40);
    w.walk(1.2);
    w.run(4);
    w.walk(40);
    CHECK(w.car.locks == 0);
    for (const World::Event &e : w.presses) (void)e;
    CHECK(w.presses.size() == w.started.size()); // never a second try because of the count
    done(w);
}

// The remote pressed in the middle of one of our own commands.
void remoteMeanwhile(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    getOut(w);
    const uint32_t after = static_cast<uint32_t>(w.rng.between(0, 3000));
    bool pressed = false;
    w.during = [&] {
        if (!pressed && !w.started.empty() && w.now - w.started[0].ms >= after) {
            pressed = true;
            w.car.remote(4, w.now);
        }
    };
    w.walk(40);
    w.run(30);
    CHECK(pressed);
    CHECK(w.started.size() == 1);
    CHECK(!w.car.held);
    done(w);
}

void doorOpen(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    w.run(3);
    w.car.openDoor(seed & 1 ? 0x08 : 0x02, w.now); // a rear one, or a bit nobody knows yet
    w.key.where = Where::Outside;
    w.key.metres = 1;
    w.run(4);
    w.walk(40);
    w.run(30);
    CHECK(w.started.empty() && w.car.locks == 0x1F);
    done(w);
}

// Opened just when the command is on its way.
void doorOpensMeanwhile(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    getOut(w);
    w.run(8);
    w.during = [&] {
        if (!w.started.empty() && w.car.doors == 0 && w.now - w.started[0].ms == 400) w.car.openDoor(0x04, w.now);
    };
    w.walk(40);
    w.run(10);
    CHECK(w.started.size() >= 1);
    CHECK(w.presses.empty() && w.car.locks == 0x1F);
    done(w);
}

void asleepBus(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    leave(w);
    w.run(600);
    CHECK(!w.car.awake());
    w.walk(1.2);
    CHECK(w.until(10, [&] { return w.car.locks == 0x1F; }));
    if (!w.started.empty()) {
        // From the decision to the locks: under two seconds and a half.
        CHECK(w.now - w.started.back().ms < 2500);
    }
    CHECK(w.presses.size() == 2);
    done(w);
}

// The board starts knowing nothing, the bus being asleep, with the car locked.
void restartedWhileAsleep(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    leave(w);
    w.run(100);
    w.crash(Engine::Mode::Parked);
    CHECK(!w.state.locksKnown);
    w.run(40);
    w.walk(1.2);
    CHECK(w.until(10, [&] { return w.car.locks == 0x1F; }));
    done(w);
}

void noEffect(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    leave(w);
    w.run(40);
    w.car.deaf = true;
    const size_t before = w.presses.size();
    w.walk(1.2);
    w.run(120);
    CHECK(w.count(DoorAction::Unlock) == 1);
    CHECK(w.presses.size() - before == 4); // every count there is, and enough
    CHECK(w.logged("the locks did not move"));
    // Not again until the key has been away and is back.
    w.car.deaf = false;
    w.walk(40);
    w.run(40);
    w.walk(1.2);
    CHECK(w.until(10, [&] { return w.car.locks == 0x1F; }));
    done(w);
}

void faultyBus(uint64_t seed, int kind) {
    World w(seed, g_logs);
    park(w);
    leave(w);
    w.run(40);
    if (kind == 0) w.car.unplugged = true;
    if (kind == 1) w.car.mute = true;
    if (kind == 2) w.car.noDoorFrames = true;
    if (kind == 3) w.driverBroken = true;
    if (kind == 4) w.car.shakyRelease = true;
    w.walk(1.2);
    w.run(kind == 4 ? 10 : 120);
    if (kind == 4) {
        CHECK(w.car.locks == 0x1F && w.presses.size() == 2);
        CHECK(w.car.longestHeldMs > 1000);
    } else {
        CHECK(w.count(DoorAction::Unlock) == 2); // tried twice, then left alone
        CHECK(w.presses.size() == 1);            // the locking before
    }
    done(w);
}
void faultyBuses(uint64_t seed) {
    for (int kind = 0; kind < 5; kind++) faultyBus(seed, kind);
}

void carOn(uint64_t seed) {
    // At the wheel, or somebody else is: the key goes away and comes back.
    World w(seed, g_logs);
    park(w);
    w.run(3);
    if (seed & 1) {
        w.car.turn(true, w.now);
    } else {
        w.car.accessory = true;
        w.car.wakeUp(w.now);
    }
    w.run(1);
    leave(w);
    w.run(40);
    w.walk(1.2);
    w.run(10);
    CHECK(w.started.empty());
    CHECK(w.sentFrames == 0);
    done(w);
}

// Switched on at any moment of a command: let go of at once, and silence.
void carOnMeanwhile(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    getOut(w);
    const uint32_t after = static_cast<uint32_t>(w.rng.between(0, 2500));
    bool turned = false;
    w.during = [&] {
        if (!turned && !w.started.empty() && w.now - w.started[0].ms >= after) {
            turned = true;
            w.car.turn(true, w.now);
        }
    };
    w.walk(40);
    w.run(30);
    CHECK(turned && w.started.size() == 1);
    CHECK(w.car.longestHeldMs < 700);
    done(w);
}

// A wire off between the controller and the bus, at any moment of a command:
// the car hears nothing, the controller gives up within a few ms. Whatever was
// pressed is let go of as soon as the wire is back.
void badContact(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    getOut(w);
    const uint32_t after = static_cast<uint32_t>(w.rng.between(0, 2600));
    const uint32_t lasts[] = {20, 40, 60, 300, 1000, 2300, 3400, 6000};
    const bool driverToo = seed % 5 == 0; // ... which cannot be started again either
    bool bad = false;
    w.during = [&] {
        if (!bad && !w.started.empty() && w.now - w.started[0].ms >= after) {
            bad = true;
            w.wireBadUntilMs = w.now + lasts[seed % 8];
            w.driverGone = driverToo;
        }
    };
    w.walk(40);
    w.run(20);
    CHECK(bad);
    CHECK(!w.car.held && !w.flash.owed);
    done(w);
}

// The board restarts at any moment of a command.
void restartMeanwhile(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    getOut(w);
    const uint32_t after = static_cast<uint32_t>(w.rng.between(0, 2500));
    CHECK(w.until(1, [] { return false; }) || true);
    w.key.moving = true;
    for (int i = 0; i < 4000 && w.started.empty(); i++) {
        w.key.metres = std::min(40.0, w.key.metres + 0.013);
        w.step();
    }
    CHECK(w.started.size() == 1);
    for (const uint32_t t0 = w.now; w.now - t0 < after;) w.step();
    const bool held = w.car.held;
    w.crash(Engine::Mode::Parked);
    w.run(2);
    CHECK(!w.car.held);
    if (held) CHECK(w.car.longestHeldMs < 2500);
    w.run(60);
    CHECK(!w.flash.owed);
    // Whatever was cut short, it opens to the owner coming back.
    w.key.metres = 45;
    w.run(40);
    w.walk(1.2);
    w.run(15);
    CHECK(w.car.locks == 0x1F);
    done(w);
}

void tooMany(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    leave(w);
    for (int i = 0; i < 12; i++) { // to and fro
        w.walk(1.2, 3);
        w.run(2);
        w.walk(35, 3);
        w.run(1);
    }
    for (size_t i = 0; i + 6 < w.started.size(); i++) CHECK(w.started[i + 6].ms - w.started[i].ms > 600000 - 20000);
    CHECK(w.started.size() >= 6);
    CHECK(w.logged("too many commands"));
    done(w);
}

void deadRadio(uint64_t seed) {
    World w(seed, g_logs);
    w.ether.dead = true;
    park(w);
    w.run(20);
    CHECK(w.engine->link().state() == Link::State::Failed && w.logged("Bluetooth failed"));
    CHECK(w.started.empty());
    done(w);
}

// Switched off, it only watches; and one without the other.
void switches(uint64_t seed) {
    for (int k = 0; k < 3; k++) {
        World w(seed, g_logs);
        park(w);
        w.flash.settings.autoUnlock = k == 1;
        w.flash.settings.autoLock = k == 2;
        w.startEngine(Engine::Mode::Parked);
        leave(w);
        CHECK(w.count(DoorAction::Lock) == (k == 2));
        if (k != 2) w.car.remote(2, w.now);
        w.run(5);
        w.walk(80);
        w.run(40);
        w.walk(1.2);
        w.run(5);
        CHECK(w.count(DoorAction::Unlock) == (k == 1));
        done(w);
    }
}

// Two days in the car park, with the neighbours' cars and the odd visit.
void longStay(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    leave(w);
    CHECK(w.car.locks == 0);
    w.key.metres = 300;
    w.standStill(48 * 3600.0);
    CHECK(w.started.size() == 1);
    w.key.metres = 45;
    w.walk(1.2);
    CHECK(w.until(10, [&] { return w.car.locks == 0x1F; }));
    done(w);
}

// Anything can happen, in any order; what must never happen does not.
void anything(uint64_t seed) {
    World w(seed, g_logs);
    park(w);
    bool inside = true; // the key
    for (int i = 0; i < 40; i++) {
        const size_t before = w.started.size();
        const bool wasInside = inside, armed = w.engine->decider().armed();
        switch (w.rng.next() % 14) {
        case 0:
        case 1:
        case 2: w.walk(w.rng.between(0.8, 50), w.rng.between(0.7, 3)); inside = false; break;
        case 3: w.standStill(w.rng.between(1, 200)); break;
        case 4: w.around(w.rng.between(2, 40)); inside = false; break;
        case 5: w.car.remote(w.rng.next() & 1 ? 2 : 4, w.now); w.run(1); break;
        case 6: w.car.openDoor(static_cast<uint8_t>(1 << w.rng.next() % 6), w.now); w.run(w.rng.between(0, 5)); break;
        case 7: w.car.closeDoors(w.now); w.run(w.rng.between(0, 5)); break;
        case 8:
            w.key.where = static_cast<Where>(1 + w.rng.next() % 3);
            w.key.moving = w.rng.next() & 1;
            inside = true;
            w.run(w.rng.between(1, 60));
            break;
        case 9: w.car.turn(!w.car.on, w.now); w.run(w.rng.between(0, 10)); break;
        case 10: w.ether.jammed = !w.ether.jammed; w.run(w.rng.between(0, 20)); break;
        case 11: w.run(w.rng.between(1, 120)); break;
        case 12:
            if (w.rng.next() % 3 == 0) w.crash(Engine::Mode::Parked);
            break;
        case 13: w.car.deaf = !w.car.deaf; break;
        }
        // With the key in the car all along, it does not lock, nor unlock what
        // was not waiting to be.
        if (inside && wasInside) {
            for (size_t k = before; k < w.started.size(); k++) {
                CHECK(w.started[k].action != DoorAction::Lock && (armed || i == 0));
            }
        }
    }
    w.car.unplugged = false;
    w.run(20);
    done(w);
}

struct Scenario {
    const char *name;
    void (*run)(uint64_t seed);
    int seeds;
};

const Scenario kScenarios[] = {
    {"guided procedure", guidedProcedure, 20},
    {"inside handle not proven", insideDoesNotOpen, 3},
    {"boot not reported", bootNotReported, 3},
    {"pairing failures", pairingFailures, 5},
    {"arrival", arrival, 60},
    {"departure", departure, 60},
    {"passing by", passingBy, 60},
    {"keys forgotten on the seat", forgottenOnSeat, 40},
    {"keys forgotten in the boot", forgottenInBoot, 40},
    {"keys in the boot of a rocked car", forgottenAndRocked, 40},
    {"keys under the shopping", loadedBoot, 80},
    {"key moved about hours later", movedLater, 20},
    {"car that locks itself again", locksItself, 20},
    {"car locked again by somebody", lockedBySomebody, 20},
    {"locked by remote, and staying", remoteAndStays, 40},
    {"key asleep in the locked car", asleepInside, 48},
    {"key lying still nearby", restingNearby, 40},
    {"signal comes and goes", comesAndGoes, 40},
    {"link lost while leaving", lostWhileLeaving, 20},
    {"link lost while confirming", lostWhileConfirming, 20},
    {"false and replayed answers", impostors, 6},
    {"one answer, repeated", repeatedAnswer, 10},
    {"original remote", originalRemote, 30},
    {"original remote during a command", remoteMeanwhile, 60},
    {"door open", doorOpen, 20},
    {"door opened during a command", doorOpensMeanwhile, 20},
    {"bus asleep", asleepBus, 30},
    {"restarted with the bus asleep", restartedWhileAsleep, 20},
    {"command without effect", noEffect, 20},
    {"faults on the bus", faultyBuses, 10},
    {"bad contact during a command", badContact, 240},
    {"car on", carOn, 20},
    {"car switched on during a command", carOnMeanwhile, 100},
    {"restart during a command", restartMeanwhile, 100},
    {"too many commands", tooMany, 10},
    {"Bluetooth does not start", deadRadio, 2},
    {"switches off", switches, 5},
    {"two days parked", longStay, 1},
    {"anything", anything, 400},
};

} // namespace

int main(int argc, char **argv) {
    const char *only = nullptr;
    uint64_t seedOnly = 0;
    unsigned share = 0, shares = 1;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-v")) g_verbose = true;
        else if (!strncmp(argv[i], "--seed=", 7)) seedOnly = strtoull(argv[i] + 7, nullptr, 10);
        else if (sscanf(argv[i], "--share=%u/%u", &share, &shares) == 2 && shares > 0) continue;
        else only = argv[i];
    }
    if (!only) {
        g_scenario = "pieces";
        testCmac();
        testProtocol();
        testFob();
        testSettingsAndLog();
        testSurvey();
        testBoot();
        testRules();
        printf("pieces: %d checks\n", g_checks);
    }
    for (const Scenario &s : kScenarios) {
        if (only && strcmp(only, s.name)) continue;
        const int before = g_failures;
        int runs = 0;
        std::string badSeeds;
        for (int seed = 1; seed <= s.seeds; seed++) {
            if (seedOnly && static_cast<uint64_t>(seed) != seedOnly) continue;
            if (static_cast<unsigned>(seed) % shares != share % shares) continue;
            const int was = g_failures;
            g_scenario = s.name;
            if (g_verbose) printf("--- %s, seed %d\n", s.name, seed);
            s.run(static_cast<uint64_t>(seed));
            runs++;
            if (g_failures != was) badSeeds += " " + std::to_string(seed);
        }
        printf("%-34s %3d runs  %s%s\n", s.name, runs, g_failures == before ? "ok" : "FAILED, seeds", badSeeds.c_str());
        fflush(stdout);
    }
    printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
