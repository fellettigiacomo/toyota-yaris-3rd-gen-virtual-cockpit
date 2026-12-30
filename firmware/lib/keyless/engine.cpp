#include "engine.h"

namespace Keyless {

namespace {
constexpr uint32_t kWhereLogMs = 2000;      // not more often than this
constexpr uint32_t kInsideWaitMs = 300000;  // for the car to be opened from the inside
constexpr uint32_t kHandleMs = 2500;        // from the handle unlocking it to the door being open
constexpr int kMaxBodyFrames = 100;         // logged per session
constexpr uint32_t kQuietMs = 3000;         // no frame for this long: asleep
constexpr uint32_t kWakesUpMs = 3000;       // from the first frame to the doors'
constexpr uint32_t kLeftAloneMs = 120000;
constexpr uint32_t kFirstCountersMs = 300000;
constexpr uint32_t kCountersMs = 3600000;

Purpose purposeOf(DoorAction action) { return action == DoorAction::Lock ? Purpose::Lock : Purpose::Unlock; }
} // namespace

const char *name(Refusal refusal) {
    switch (refusal) {
    case Refusal::None: return "";
    case Refusal::NotGuided: return "The guided procedure is not open.";
    case Refusal::NotPaired: return "No key is paired yet.";
    case Refusal::NotConnected: return "The key is not connected. Shake it, or press its reset, and wait for \"connected\".";
    case Refusal::Busy: return "Something else is still going on.";
    case Refusal::CarOn: return "The ignition is on: switch the car off first.";
    case Refusal::DoorOpen: return "A door is open: close it first.";
    case Refusal::EarlierSteps: return "Finish the steps before this one first.";
    case Refusal::BadValue: return "That value is not allowed: outside the limits, or too close to what step 2 measured.";
    case Refusal::RadioOff: return "Bluetooth is not running.";
    }
    return "";
}

void Engine::load(const Settings &settings, const Pairing &pairing, const Progress &progress) {
    m_settings = settings;
    clampSettings(m_settings);
    m_pairing = pairing;
    m_progress = progress;
    m_link.setPairing(pairing);
}

void Engine::begin(Mode mode, uint32_t nowMs) {
    m_mode = mode;
    m_nowMs = m_beganMs = nowMs;
    m_decider.begin(nowMs);
    m_link.setGuided(mode == Mode::Guided);
    m_countersMs = nowMs;
    m_countersEveryMs = kFirstCountersMs;
    m_link.start(nowMs);
}

// --- what the link reports ---------------------------------------------------

void Engine::onSample(const Sample &sample, const Report &report) {
    m_lastSample = sample;
    m_sampled = true;
    m_wrongKey = false;
    m_battery = report.battery;
    m_decider.onSample(sample, m_settings);
    m_recorder.add(sample.ms, sample.rssi, movingSlots(sample.motion, 4) > 0);
}

void Engine::onAdvert(int8_t rssi, bool resting) { m_decider.onAdvert(m_nowMs, rssi, resting, m_settings); }

void Engine::onLinked(bool up, int reason) {
    if (up) {
        log(LogType::Linked);
    } else {
        log(LogType::Unlinked, reason, reason >> 8);
    }
}

void Engine::onInfo(const Info &info) {
    const bool news = !m_infoLogged || info.faults != m_info.faults || info.upMinutes < m_info.upMinutes;
    m_info = info;
    m_infoKnown = true;
    m_battery = info.battery;
    if (!news) return;
    m_infoLogged = true;
    log(LogType::KeyInfo, info.major, info.minor, info.patch, info.battery, info.batteryMv, info.batteryMv >> 8,
        info.faults, info.flags, info.resetReason, info.upMinutes, info.upMinutes >> 8);
}

void Engine::onWrongAnswers() {
    if (!m_wrongKey) log(LogType::WrongAnswers);
    m_wrongKey = true;
}

void Engine::onRadioFailed(int reason) { log(LogType::RadioFailed, reason, reason >> 8); }

void Engine::onPaired(const Pairing &pairing, const Info &info) {
    const bool another = !m_pairing.valid || !(m_pairing.address == pairing.address);
    m_pairing = pairing;
    m_pairingFault = PairingFault::None;
    m_wrongKey = false;
    m_info = info;
    m_infoKnown = true;
    if (another) {
        // Another antenna, another signal; and whatever was switched on was so
        // on the strength of tests made with the old one.
        const bool bootSeen = m_progress.bootSeen; // that is the car's
        m_progress = Progress();
        m_progress.bootSeen = bootSeen;
        for (RecordingFault &fault : m_faults) fault = RecordingFault::None;
        m_host.saveProgress(m_progress);
        switchOffWhatIsNotReady();
    }
    m_host.savePairing(m_pairing);
    log(LogType::Paired, another);
}

void Engine::onPairingFailed(PairingFault fault) {
    m_pairingFault = fault;
    log(LogType::PairingFailed, fault);
}

// --- commands ------------------------------------------------------------------

void Engine::logDecision(DoorAction action, bool manual) {
    log(LogType::Decision, action, m_decider.levelValid() ? m_decider.level() : m_lastSample.rssi, m_settings.nearDbm,
        m_settings.farDbm, m_lastSample.motion, m_battery, manual);
}

void Engine::onConfirmed(Purpose purpose, const Sample *sample) {
    if (m_pending == DoorAction::None || m_sent || purpose != purposeOf(m_pending)) return;
    const DoorAction action = m_pending;
    const bool wanted = sample && (m_pendingManual || m_decider.stillWanted(action, *sample, m_settings));
    if (wanted && m_host.startDoor(action)) {
        m_sent = true;
        if (m_pendingManual) m_manual = Manual::Sending;
        return;
    }
    log(LogType::Unconfirmed, action, sample != nullptr);
    m_pending = DoorAction::None;
    if (m_pendingManual) {
        m_manual = Manual::Over;
        m_manualResult = DoorResult::None;
    } else {
        m_decider.onUnconfirmed();
    }
}

void Engine::onDoorOver(const DoorStatus &door) {
    const bool manual = m_pending != DoorAction::None && m_pendingManual;
    log(LogType::Outcome, door.action, door.result, door.presses, door.tookMs / 100 > 255 ? 255 : door.tookMs / 100,
        manual);
    if (door.releaseLost) log(LogType::ReleaseLost);
    if (!m_sent || m_pending != door.action) return;
    m_pending = DoorAction::None;
    m_sent = false;
    if (!manual) {
        m_decider.onOutcome(door.action, door.result, m_nowMs);
        return;
    }
    m_manual = Manual::Over;
    m_manualResult = door.result;
    m_insideWait = false;
    if (door.result != DoorResult::Done) return;
    if (door.action == DoorAction::Lock) {
        m_insideWait = true;
        m_insideMs = m_lockedMs = m_nowMs;
        if (m_progress.lockWorked) return;
        m_progress.lockWorked = true;
    } else {
        if (m_progress.unlockWorked) return;
        m_progress.unlockWorked = true;
    }
    m_host.saveProgress(m_progress);
}

// --- the car -------------------------------------------------------------------

void Engine::watchCar(const CarState &car) {
    const bool first = !m_carKnown;
    m_carKnown = true;
    if (!first && car.remotePresses != m_car.remotePresses) {
        log(LogType::RemoteUsed, car.remoteButton);
        m_decider.onRemoteUsed();
        m_insideWait = false;
    }
    if (car.doorsKnown && (!m_car.doorsKnown || car.doors != m_car.doors || car.ignition != m_car.ignition)) {
        log(LogType::Doors, car.ignition, car.doors);
    }
    // On its way from one to the other it is mixed for a moment: no news.
    if (m_mode == Mode::Guided && car.doorsKnown) {
        // Byte 1 says that something has changed, and goes back by itself.
        bool news = !m_car.doorsKnown;
        for (int i = 2; i < 8; i++) news |= car.body[i] != m_car.body[i];
        if (news && m_bodyFrames < kMaxBodyFrames) {
            m_bodyFrames++;
            log(LogType::BodyFrame, car.body[0], car.body[1], car.body[2], car.body[3], car.body[4], car.body[5],
                car.body[6], car.body[7]);
        }
        // Any day it is opened with the car asleep: it has to report it then too.
        if (car.bootOpen() && !m_car.bootOpen() && !m_progress.bootSeen) {
            const bool asleep = m_bootReadyMs && m_nowMs - m_bootReadyMs < kWakesUpMs;
            log(LogType::BootSeen, car.doors, asleep);
            if (asleep) {
                m_progress.bootSeen = true;
                m_host.saveProgress(m_progress);
            }
        }
    }
    // A car that does not go to sleep, all left alone, is as good.
    const uint32_t since = car.heard ? car.heardMs : m_beganMs;
    m_bootReady = static_cast<int32_t>(m_nowMs - since) >= static_cast<int32_t>(kQuietMs) ||
                  (car.doorsKnown && static_cast<int32_t>(m_nowMs - car.doorsChangedMs) >= static_cast<int32_t>(kLeftAloneMs));
    if (m_bootReady) m_bootReadyMs = m_nowMs;
    if (car.locksKnown && (!m_car.locksKnown || car.locks != m_car.locks)) log(LogType::Locks, car.locks);
    if (car.carOnSeen && !m_car.carOnSeen) log(LogType::CarOn);

    // The handle unlocks and opens in one go. All doors unlocked and none open is
    // the button inside, say: a door opened after that proves nothing.
    if (m_insideWait && !car.allUnlocked()) m_lockedMs = m_nowMs;
    if (m_insideWait && m_nowMs - m_lockedMs > kHandleMs) {
        m_insideWait = false;
        m_insideMissed = true;
    }
    if (m_insideWait) {
        if (car.doorsKnown && car.doors != 0) {
            m_insideWait = false;
            if (!m_progress.insideOpened) {
                m_progress.insideOpened = true;
                m_host.saveProgress(m_progress);
            }
            log(LogType::InsideOpened);
        } else if (m_nowMs - m_insideMs >= kInsideWaitMs) {
            m_insideWait = false;
        }
    }
    m_car = car;
}

void Engine::logCounters() {
    const auto capped = [](uint32_t n) { return n > 65535 ? 65535u : n; };
    const uint32_t others = capped(m_link.othersHeard() / 10), heard = capped(m_link.keyHeard()),
                   connections = capped(m_link.connections()), failures = capped(m_link.connectFailures()),
                   missed = capped(m_link.missedAnswers());
    log(LogType::Counters, others, others >> 8, heard, heard >> 8, connections, connections >> 8, failures,
        failures >> 8, missed, missed >> 8, m_battery, m_lastSample.rssi);
}

void Engine::tick(uint32_t nowMs, const CarState &car, const DoorStatus &door) {
    m_nowMs = nowMs;
    if (m_mode == Mode::Off) return;
    if (!m_doorKnown) {
        m_doorsFinished = door.finished;
        m_lateReleases = door.lateReleases;
    }
    m_doorKnown = true;
    watchCar(car);
    if (door.lateReleases != m_lateReleases) log(LogType::ReleaseLate);
    m_lateReleases = door.lateReleases;
    if (door.finished != m_doorsFinished) {
        m_doorsFinished = door.finished;
        onDoorOver(door);
    }
    m_link.tick(nowMs, m_settings);

    if (m_recorder.full(nowMs)) stopRecording(nowMs);

    // The decider keeps track of the key in either mode; it is listened to
    // only when parked.
    const DoorAction wanted = m_decider.next(nowMs, car, m_settings);
    if (m_decider.limited() && !m_limited) log(LogType::Limited);
    m_limited = m_decider.limited();
    if (m_mode == Mode::Parked && wanted != DoorAction::None && m_pending == DoorAction::None && !door.busy &&
        m_link.confirm(purposeOf(wanted))) {
        m_pending = wanted;
        m_pendingManual = m_sent = false;
        logDecision(wanted, false);
    }

    if (m_decider.takeRelocked()) log(LogType::Relocked, m_decider.armed());
    if (m_decider.where() != m_where && nowMs - m_whereMs >= kWhereLogMs) {
        m_where = m_decider.where();
        m_whereMs = nowMs;
        log(LogType::Where, m_where, m_lastSample.rssi, m_battery);
    }
    if (nowMs - m_countersMs >= m_countersEveryMs) {
        m_countersMs = nowMs;
        m_countersEveryMs = kCountersMs;
        logCounters();
    }
}

// --- the page --------------------------------------------------------------------

Refusal Engine::pair(uint32_t nowMs) {
    if (m_mode != Mode::Guided) return Refusal::NotGuided;
    if (m_link.state() == Link::State::Failed || m_link.state() == Link::State::Off) return Refusal::RadioOff;
    if (m_pending != DoorAction::None) return Refusal::Busy;
    m_recorder.cancel();
    m_pairingFault = PairingFault::None;
    log(LogType::PairingStarted);
    m_link.pair(nowMs);
    return Refusal::None;
}

Refusal Engine::forget(uint32_t nowMs) {
    if (m_pending != DoorAction::None) return Refusal::Busy;
    m_link.forget(nowMs);
    m_recorder.cancel();
    wipe(m_pairing.secret, sizeof(m_pairing.secret));
    m_pairing = Pairing();
    m_progress = Progress();
    m_infoKnown = m_sampled = m_wrongKey = false;
    m_host.savePairing(m_pairing);
    m_host.saveProgress(m_progress);
    switchOffWhatIsNotReady();
    log(LogType::Forgotten);
    return Refusal::None;
}

Refusal Engine::record(Place place, uint32_t nowMs) {
    if (m_mode != Mode::Guided) return Refusal::NotGuided;
    if (!m_pairing.valid) return Refusal::NotPaired;
    if (!m_link.ready()) return Refusal::NotConnected;
    if (m_recorder.active() || m_pending != DoorAction::None || m_link.pairingUnderWay()) return Refusal::Busy;
    m_recorder.begin(place, nowMs);
    return Refusal::None;
}

void Engine::stopRecording(uint32_t nowMs) {
    if (!m_recorder.active()) return;
    const Place place = m_recorder.place();
    const PlaceStats s = m_recorder.end(nowMs);
    const RecordingFault fault = checkRecording(place, s);
    m_faults[static_cast<int>(place)] = fault;
    log(LogType::Recording, place, s.samples, s.samples >> 8, s.seconds > 255 ? 255 : s.seconds, s.min, s.p5, s.p10,
        s.p25, s.median, s.max, s.movingPercent, s.longestGapS, fault);
    // All of it, thirteen at a time: what the thresholds would have been with
    // another rule can be worked out later.
    for (int i = 0; i < m_recorder.count(); i += 13) {
        uint8_t data[LogRecord::kData] = {static_cast<uint8_t>(place)};
        int n = 1;
        for (; n < 14 && i + n - 1 < m_recorder.count(); n++) {
            data[n] = static_cast<uint8_t>(-m_recorder.levels()[i + n - 1]);
        }
        m_host.log(LogType::Levels, data, static_cast<size_t>(n));
    }
    if (fault != RecordingFault::None) return; // what was there before stays

    m_progress.places[static_cast<int>(place)] = s;
    const Verdict v = m_progress.verdict = judge(m_progress.places);
    m_host.saveProgress(m_progress);
    if (!v.complete) return;
    log(LogType::Verdict, v.unlockOk, v.lockOk, v.nearDbm, v.farDbm, v.baseDbm, v.awayDbm);
    m_settings.nearDbm = v.nearDbm;
    m_settings.farDbm = v.farDbm;
    clampSettings(m_settings);
    m_host.saveSettings(m_settings);
    switchOffWhatIsNotReady();
}

Refusal Engine::command(DoorAction action, uint32_t) {
    if (m_mode != Mode::Guided) return Refusal::NotGuided;
    if (!m_pairing.valid) return Refusal::NotPaired;
    if (m_pending != DoorAction::None || m_link.pairingUnderWay() || m_recorder.active()) return Refusal::Busy;
    if (!m_car.carOff(m_nowMs)) return Refusal::CarOn;
    if (action == DoorAction::Lock && m_car.doorsKnown && !m_car.doorsClosed()) return Refusal::DoorOpen;
    if (!m_link.confirm(purposeOf(action))) return Refusal::NotConnected;
    m_pending = action;
    m_pendingManual = true;
    m_sent = false;
    m_manual = Manual::Asking;
    m_manualAction = action;
    m_manualResult = DoorResult::None;
    m_insideWait = m_insideMissed = false;
    logDecision(action, true);
    return Refusal::None;
}

bool Engine::mayUnlock() const {
    return m_pairing.valid && m_progress.verdict.complete && m_progress.verdict.unlockOk && m_progress.unlockWorked &&
           m_progress.lockWorked;
}

bool Engine::mayLock() const {
    return m_pairing.valid && m_progress.verdict.complete && m_progress.verdict.lockOk && m_progress.unlockWorked &&
           m_progress.lockWorked && m_progress.insideOpened && m_progress.bootSeen;
}

void Engine::switchOffWhatIsNotReady() {
    const bool unlock = m_settings.autoUnlock && !mayUnlock();
    const bool lock = m_settings.autoLock && !mayLock();
    if (unlock) m_settings.autoUnlock = 0, log(LogType::Switch, DoorAction::Unlock, false);
    if (lock) m_settings.autoLock = 0, log(LogType::Switch, DoorAction::Lock, false);
    if (unlock || lock) m_host.saveSettings(m_settings);
}

Refusal Engine::setSwitch(DoorAction action, bool on) {
    const bool unlock = action == DoorAction::Unlock;
    if (on && !(unlock ? mayUnlock() : mayLock())) return Refusal::EarlierSteps;
    (unlock ? m_settings.autoUnlock : m_settings.autoLock) = on;
    m_host.saveSettings(m_settings);
    log(LogType::Switch, action, on);
    return Refusal::None;
}

Refusal Engine::setSetting(const char *key, int value) {
    const SettingInfo *info = findSetting(key);
    if (!info || value < info->min || value > info->max) return Refusal::BadValue;
    Settings changed = m_settings;
    changed.*info->field = static_cast<int16_t>(value);
    const Verdict &v = m_progress.verdict;
    // Weaker than this and the car opens to a key that is still some way off.
    if (v.complete && changed.nearDbm != m_settings.nearDbm && changed.nearDbm < v.awayDbm + kNearAboveAway) {
        return Refusal::BadValue;
    }
    // Nearer than this and a key left in the car could pass for one going away.
    if (v.lockOk && changed.farDbm > v.baseDbm - kFarBelowBase) return Refusal::BadValue;
    Settings clamped = changed;
    clampSettings(clamped);
    // Changing one must not quietly change another.
    for (const SettingInfo &other : kSettings) {
        if (clamped.*other.field != changed.*other.field) return Refusal::BadValue;
    }
    m_settings = changed;
    m_host.saveSettings(m_settings);
    log(LogType::Setting, info - kSettings, value, value >> 8);
    return Refusal::None;
}

} // namespace Keyless
