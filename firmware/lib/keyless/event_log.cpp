#include "event_log.h"

#include "decider.h"
#include "door_command.h"
#include "link.h"
#include "settings.h"
#include "survey.h"

#include <cstdarg>
#include <cstdio>
#include <ctime>

namespace Keyless {

uint16_t crc16(const void *data, size_t n) { // CCITT, from 0xFFFF
    const uint8_t *p = static_cast<const uint8_t *>(data);
    uint16_t crc = 0xFFFF;
    while (n--) {
        crc = static_cast<uint16_t>(crc ^ *p++ << 8);
        for (int i = 0; i < 8; i++) crc = static_cast<uint16_t>(crc & 0x8000 ? crc << 1 ^ 0x1021 : crc << 1);
    }
    return crc;
}

void seal(LogRecord &r) { r.crc = crc16(&r, offsetof(LogRecord, crc)); }
bool intact(const LogRecord &r) {
    return r.type != LogType::None && r.length <= LogRecord::kData && r.crc == crc16(&r, offsetof(LogRecord, crc));
}

namespace {

class Text {
public:
    Text(char *out, size_t size) : m_out(out), m_size(size) {
        if (size) out[0] = 0;
    }
    __attribute__((format(printf, 2, 3))) void add(const char *format, ...) {
        if (m_length + 1 >= m_size) return;
        va_list args;
        va_start(args, format);
        const int n = vsnprintf(m_out + m_length, m_size - m_length, format, args);
        va_end(args);
        if (n > 0) m_length += static_cast<size_t>(n);
        if (m_length >= m_size) m_length = m_size - 1;
    }
    size_t length() const { return m_length; }

private:
    char *m_out;
    size_t m_size;
    size_t m_length = 0;
};

const char *stopName(uint8_t reason) {
    switch (static_cast<StopReason>(reason)) {
    case StopReason::CarOn: return "the car is on";
    case StopReason::Button: return "BOOT was pressed";
    case StopReason::ParkLimit: return "parked for too long";
    case StopReason::Failed: return "Bluetooth failed";
    case StopReason::SessionOver: return "the guided procedure was closed";
    }
    return "?";
}

const char *faultName(uint8_t fault) {
    switch (static_cast<RecordingFault>(fault)) {
    case RecordingFault::None: return "good";
    case RecordingFault::TooShort: return "too short";
    case RecordingFault::TooFewAnswers: return "too few answers";
    case RecordingFault::KeyWasStill: return "the key did not move";
    case RecordingFault::NotFarEnough: return "not far enough";
    }
    return "?";
}

} // namespace

size_t formatRecord(const LogRecord &r, char *out, size_t size) {
    Text t(out, size);
    if (r.epoch) {
        const time_t seconds = static_cast<time_t>(r.epoch);
        struct tm when;
        gmtime_r(&seconds, &when);
        t.add("%04d-%02d-%02d %02d:%02d:%02dZ ", when.tm_year + 1900, when.tm_mon + 1, when.tm_mday, when.tm_hour,
              when.tm_min, when.tm_sec);
    } else {
        t.add("(clock not set)      ");
    }
    t.add("#%u +%lu.%lu ", r.boot, static_cast<unsigned long>(r.upMs / 1000),
          static_cast<unsigned long>(r.upMs % 1000 / 100));

    const uint8_t *d = r.data;
    const auto dbm = [&](int i) { return static_cast<int8_t>(d[i]); };
    const auto word = [&](int i) { return static_cast<unsigned>(d[i] | d[i + 1] << 8); };
    const auto action = [&](int i) { return name(static_cast<DoorAction>(d[i])); };
    switch (r.type) {
    case LogType::None: break;
    case LogType::Boot:
        t.add("board started: mode %u, reset reason %u, strikes %u, search %s", d[0], d[1], d[2],
              d[3] == 0 ? "allowed" : d[3] == 1 ? "not set up" : d[3] == 2 ? "cut off after failures" : "over for this stop");
        break;
    case LogType::SearchStarted: t.add("search started, Bluetooth up in %u ms", d[0] * 10u); break;
    case LogType::SearchStopped: t.add("search stopped: %s", stopName(d[0])); break;
    case LogType::Strike:
        t.add("%s: strike %u", d[1] ? "the CAN driver got stuck" : "Bluetooth took the board down, or did not start", d[0]);
        break;
    case LogType::RadioFailed: t.add("Bluetooth failed (%d)", static_cast<int16_t>(word(0))); break;
    case LogType::Linked: t.add("key connected"); break;
    case LogType::Unlinked: t.add("key disconnected (%d)", static_cast<int16_t>(word(0))); break;
    case LogType::KeyInfo:
        t.add("key: firmware %u.%u.%u, battery %u%% (%u mV), faults %02x, flags %02x, reset reason %02x, up %u min",
              d[0], d[1], d[2], d[3], word(4), d[6], d[7], d[8], word(9));
        break;
    case LogType::Where:
        t.add("key %s, %d dBm, battery %u%%", name(static_cast<Whereabouts>(d[0])), dbm(1), d[2]);
        break;
    case LogType::RemoteUsed:
        t.add("original remote pressed: %s", d[0] == 2 ? "lock" : d[0] == 4 ? "unlock" : "?");
        break;
    case LogType::Decision:
        t.add("%s %s: %d dBm (near %d, far %d), motion %02x, key battery %u%%", d[6] ? "asked to" : "decided to",
              action(0), dbm(1), dbm(2), dbm(3), d[4], d[5]);
        break;
    case LogType::Unconfirmed:
        t.add("%s dropped: %s", action(0), d[1] ? "no longer so at the last moment" : "the key did not answer");
        break;
    case LogType::Outcome:
        t.add("%s%s: %s (presses %u, %u.%u s)", action(0), d[4] ? " by hand" : "",
              name(static_cast<DoorResult>(d[1])), d[2], d[3] / 10u, d[3] % 10u);
        break;
    case LogType::BodyFrame:
        t.add("0x620 = %02x %02x %02x %02x %02x %02x %02x %02x", d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7]);
        break;
    case LogType::BootSeen: 
        t.add("the car reports its boot: 0x620 byte 5 = %02x%s", d[0], d[1] ? "" : ", but it was awake: does not count");
        break;
    case LogType::ReleaseLate: t.add("the release has got through after all"); break;
    case LogType::Relocked: t.add("the car has locked itself again%s", d[0] ? ": may be unlocked once more" : ""); break;
    case LogType::Limited: t.add("too many commands in ten minutes: waiting"); break;
    case LogType::ReleaseLost: t.add("nobody acknowledged the release"); break;
    case LogType::ReleaseRecovered: t.add("the board had restarted with a press held: released"); break;
    case LogType::Doors:
        t.add("doors: 0x620 bytes 4-5 = %02x %02x%s%s%s%s%s%s%s", d[0], d[1], d[1] ? ", open:" : ", closed",
              d[1] & 0x20 ? " FL" : "", d[1] & 0x10 ? " FR" : "", d[1] & 0x04 ? " RL" : "", d[1] & 0x08 ? " RR" : "",
              d[1] & 0xC3 ? " another" : "", d[0] & 0x30 ? ", ignition not off" : "");
        break;
    case LogType::Locks:
        t.add("locks: %s (0x638 byte 2 = %02x)", d[0] == 0 ? "all locked" : d[0] == 0x1F ? "all unlocked" : "mixed", d[0]);
        break;
    case LogType::CarOn: t.add("the car is on"); break;
    case LogType::WrongAnswers: t.add("the key answers with another secret, or it is not the key"); break;
    case LogType::PairingStarted: t.add("pairing started"); break;
    case LogType::Paired: t.add("paired%s", d[0] ? " with a new key" : " again with the same key"); break;
    case LogType::PairingFailed: t.add("pairing failed: %s", name(static_cast<PairingFault>(d[0]))); break;
    case LogType::Forgotten: t.add("key forgotten"); break;
    case LogType::Recording:
        t.add("recording %s: %u levels in %u s, min %d p5 %d p10 %d p25 %d median %d max %d dBm, moving %u%%, "
              "longest gap %u s: %s",
              name(static_cast<Place>(d[0])), word(1), d[3], dbm(4), dbm(5), dbm(6), dbm(7), dbm(8), dbm(9), d[10],
              d[11], faultName(d[12]));
        break;
    case LogType::Levels:
        t.add("  %s:", name(static_cast<Place>(d[0])));
        for (int i = 1; i < r.length; i++) t.add(" -%u", d[i]);
        break;
    case LogType::Verdict:
        t.add("range: unlock %s, lock %s; near %d, far %d, weakest at the car %d, 15 m away %d dBm", d[0] ? "ok" : "NO",
              d[1] ? "ok" : "NO", dbm(2), dbm(3), dbm(4), dbm(5));
        break;
    case LogType::InsideOpened: t.add("opened from the inside after our lock"); break;
    case LogType::Switch: t.add("automatic %s switched %s", action(0), d[1] ? "on" : "off"); break;
    case LogType::Setting:
        t.add("setting %s = %d", d[0] < sizeof(kSettings) / sizeof(kSettings[0]) ? kSettings[d[0]].key : "?",
              static_cast<int16_t>(word(1)));
        break;
    case LogType::Counters:
        t.add("so far: others heard %u0, key heard %u, connections %u, failed %u, answers missed %u, key battery %u%%, "
              "last %d dBm",
              word(0), word(2), word(4), word(6), word(8), d[10], dbm(11));
        break;
    case LogType::SearchEnabled: t.add("search switched back on by hand"); break;
    case LogType::ClockSet: t.add("clock set"); break;
    case LogType::ParkLimit: t.add("parked for %u hours: no more searching", d[0]); break;
    default: t.add("record of type %u", static_cast<unsigned>(r.type)); break;
    }
    return t.length();
}

} // namespace Keyless
