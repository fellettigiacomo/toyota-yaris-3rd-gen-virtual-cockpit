#include "link.h"

namespace Keyless {

namespace {
constexpr uint32_t kStartMs = 10000;
constexpr uint32_t kConnectMs = 5000; // the radio gives up sooner by itself
constexpr uint32_t kPrepareMs = 6000;
constexpr uint32_t kInfoMs = 2000;
constexpr uint32_t kSecureMs = 8000;
constexpr uint32_t kStoreMs = 3000;
constexpr uint32_t kCloseMs = 5000;
constexpr uint32_t kAnswerMs = 1000;
constexpr uint32_t kPairMs = 45000;
constexpr int8_t kPairMinDbm = -75; // within arm's reach: not somebody else's, out in the street
constexpr uint32_t kSlowPollMs = 1000; // while it lies still
constexpr uint32_t kFirstWrongPauseMs = 5000;
constexpr uint32_t kMaxWrongPauseMs = 15000; // no more, or whoever plays the key keeps the real one out
constexpr int kMaxMissed = 3;
constexpr int kMaxWrong = 3;
constexpr int kMaxRestarts = 3;
} // namespace

const char *name(Link::State state) {
    switch (state) {
    case Link::State::Off: return "off";
    case Link::State::Starting: return "starting";
    case Link::State::Idle: return "between two searches";
    case Link::State::Scanning: return "searching";
    case Link::State::Connecting: return "connecting";
    case Link::State::Preparing: return "opening";
    case Link::State::ReadingInfo: return "reading the key";
    case Link::State::Securing: return "encrypting";
    case Link::State::Storing: return "handing over the secret";
    case Link::State::Proving: return "checking the key";
    case Link::State::Ready: return "connected";
    case Link::State::Closing: return "closing";
    case Link::State::Failed: return "failed";
    }
    return "";
}

const char *name(PairingFault fault) {
    switch (fault) {
    case PairingFault::None: return "no fault";
    case PairingFault::NotFound: return "no key heard";
    case PairingFault::WindowClosed: return "the key's minute for pairing was over";
    case PairingFault::LinkLost: return "the connection was lost";
    case PairingFault::NotEncrypted: return "the connection could not be encrypted";
    case PairingFault::NotStored: return "the key did not keep the secret";
    case PairingFault::TooFar: return "the key was too far from the cockpit";
    }
    return "";
}

void Link::to(State state, uint32_t nowMs, uint32_t forMs) {
    m_state = state;
    m_deadlineMs = nowMs + forMs;
}

void Link::start(uint32_t nowMs) {
    if (m_state != State::Off && m_state != State::Failed) return;
    m_restarts = 0;
    beEager(nowMs);
    if (m_radio.start()) {
        to(State::Starting, nowMs, kStartMs);
    } else {
        failRadio(0, nowMs);
    }
}

void Link::failRadio(int reason, uint32_t nowMs) {
    const bool pairing = m_pairMode;
    m_pairMode = false;
    down(reason);
    to(State::Failed, nowMs, 0);
    if (pairing) m_user.onPairingFailed(PairingFault::NotFound);
    m_user.onRadioFailed(reason);
}

// No more answers from this connection: whoever was waiting for one is told.
void Link::down(int reason) {
    m_waiting = m_nonceKnown = false;
    if (m_confirm) {
        m_confirm = false;
        m_user.onConfirmed(m_confirmFor, nullptr);
    }
    if (m_up) {
        m_up = false;
        m_user.onLinked(false, reason);
    }
}

// Lets go of the key, and leaves it alone for a while.
void Link::close(uint32_t nowMs, uint32_t pauseMs) {
    down(0);
    m_hold = pauseMs > 0;
    m_holdMs = nowMs + pauseMs;
    m_radio.disconnect();
    to(State::Closing, nowMs, kCloseMs);
}

void Link::lost(int reason, uint32_t nowMs) {
    if (m_up) beEager(nowMs);
    const bool wasPairing = m_pairMode && (m_state == State::Preparing || m_state == State::ReadingInfo ||
                                           m_state == State::Securing || m_state == State::Storing ||
                                           m_state == State::Proving);
    down(reason);
    to(State::Idle, nowMs, 0);
    if (wasPairing) failPairing(PairingFault::LinkLost, nowMs);
}

void Link::pair(uint32_t nowMs) {
    if (m_state == State::Off || m_state == State::Failed) {
        m_user.onPairingFailed(PairingFault::NotFound);
        return;
    }
    m_pairMode = true;
    m_seenClosed = m_seenFar = false;
    m_pairMs = nowMs;
    m_hold = false;
    if (m_state != State::Idle && m_state != State::Scanning && m_state != State::Starting) close(nowMs, 0);
}

void Link::cancelPairing(uint32_t nowMs) {
    if (!m_pairMode) return;
    m_pairMode = false;
    wipe(m_candidate.secret, sizeof(m_candidate.secret));
    if (m_state != State::Idle && m_state != State::Scanning && m_state != State::Starting) close(nowMs, 0);
}

void Link::failPairing(PairingFault fault, uint32_t nowMs) {
    cancelPairing(nowMs);
    m_user.onPairingFailed(fault);
}

void Link::forget(uint32_t nowMs) {
    cancelPairing(nowMs);
    wipe(m_pairing.secret, sizeof(m_pairing.secret));
    m_pairing = Pairing();
    if (m_state == State::Starting || m_state == State::Off || m_state == State::Failed) return;
    if (m_state == State::Scanning) {
        m_radio.scan(false);
        to(State::Idle, nowMs, 0);
    } else if (m_state != State::Idle && m_state != State::Closing) {
        close(nowMs, 0);
    }
}

bool Link::confirm(Purpose purpose) {
    if (m_state != State::Ready || m_confirm) return false;
    m_confirm = true;
    m_confirmFor = purpose;
    return true;
}

void Link::ask(uint32_t nowMs) {
    if (m_state == State::Ready) m_purpose = m_confirm ? m_confirmFor : Purpose::Presence;
    m_user.random(m_nonce, sizeof(m_nonce));
    uint8_t message[kChallengeSize];
    encodeChallenge(m_purpose, m_nonce, message);
    m_waiting = true;
    m_nonceKnown = true;
    m_noticeTaken = false;
    m_askedMs = nowMs;
    // Not taken by the radio: nobody answers, and it is tried again.
    m_radio.challenge(message, sizeof(message));
}

Sample Link::sampleOf(const Report &report, uint32_t nowMs) {
    int rssi = m_radio.rssi();
    if (rssi == Radio::kNoRssi || rssi >= 0) rssi = report.rssi; // as the key hears us: about the same
    if (rssi >= 0) rssi = -127;
    if (rssi < -127) rssi = -127;
    return {nowMs, static_cast<int8_t>(rssi), report.motion, (report.flags & Report::kResting) != 0};
}

void Link::onAnswer(const RadioEvent &event, uint32_t nowMs, const Settings &settings) {
    if (m_state != State::Ready && m_state != State::Proving) return;
    const Pairing &with = m_state == State::Proving ? m_candidate : m_pairing;
    Report report;
    if (m_waiting && checkAnswer(with.secret, m_purpose, m_nonce, event.data, event.length, report)) {
        m_waiting = false;
        m_missedInRow = m_wrong = 0;
        m_wrongPauseMs = 0;
        if (m_state == State::Proving) {
            m_pairing = m_candidate;
            m_pairing.valid = true;
            m_pairMode = false;
            wipe(m_candidate.secret, sizeof(m_candidate.secret));
            m_user.onPaired(m_pairing, m_info);
            startAsking(nowMs);
            return;
        }
        const Sample sample = sampleOf(report, nowMs);
        const uint32_t pollMs = m_guided || report.motion ? static_cast<uint32_t>(settings.pollMs) : kSlowPollMs;
        m_nextAskMs = m_askedMs + pollMs;
        if (sample.rssi != -127) m_user.onSample(sample, report);
        if (m_confirm && m_purpose == m_confirmFor) {
            m_confirm = false;
            m_user.onConfirmed(m_confirmFor, &sample);
        }
        return;
    }
    if (m_state == State::Ready && m_nonceKnown && !m_noticeTaken &&
        checkNotice(with.secret, m_nonce, event.data, event.length, report)) {
        m_noticeTaken = true;
        const Sample sample = sampleOf(report, nowMs);
        if (sample.rssi != -127) m_user.onSample(sample, report);
        return;
    }
    // One may be the answer to a challenge given up on; more is somebody else.
    if (!m_waiting || ++m_wrong < kMaxWrong) return;
    if (m_state == State::Proving) {
        failPairing(PairingFault::NotStored, nowMs);
        return;
    }
    m_wrongPauseMs = m_wrongPauseMs == 0 ? kFirstWrongPauseMs
                                         : (m_wrongPauseMs * 2 > kMaxWrongPauseMs ? kMaxWrongPauseMs : m_wrongPauseMs * 2);
    m_user.onWrongAnswers();
    close(nowMs, m_wrongPauseMs);
}

void Link::onAdvert(const RadioEvent &event, uint32_t nowMs) {
    if (!event.ours) return;
    const bool mine = m_pairing.valid && event.address == m_pairing.address;
    const bool resting = event.status & AdvertStatus::kResting;
    if (m_pairMode) {
        if (!(event.status & AdvertStatus::kPairingOpen)) {
            m_seenClosed = true;
            return;
        }
        if (event.rssi < kPairMinDbm) {
            m_seenFar = true;
            return;
        }
    } else if (mine) {
        m_keyHeard++;
        m_user.onAdvert(event.rssi, resting);
        if (resting) return; // about to go silent: nothing more to ask
    } else {
        return;
    }
    if (m_state != State::Scanning || m_hold) return;
    if (m_pairMode) m_candidate.address = event.address;
    m_radio.scan(false);
    if (m_radio.connect(event.address)) {
        to(State::Connecting, nowMs, kConnectMs);
    } else {
        m_connectFailures++;
        to(State::Idle, nowMs, 500);
    }
}

void Link::beginSecure(uint32_t nowMs) {
    if (m_radio.secure()) {
        to(State::Securing, nowMs, kSecureMs);
    } else {
        failPairing(PairingFault::NotEncrypted, nowMs);
    }
}

void Link::startAsking(uint32_t nowMs) {
    m_waiting = false;
    m_missedInRow = m_wrong = 0;
    m_nextAskMs = nowMs;
    to(State::Ready, nowMs, 0);
    m_up = true;
    m_user.onLinked(true, 0);
}

void Link::afterPrepared(uint32_t nowMs) {
    if ((m_pairMode || m_guided) && m_radio.readInfo()) {
        to(State::ReadingInfo, nowMs, kInfoMs);
    } else if (m_pairMode) {
        failPairing(PairingFault::LinkLost, nowMs);
    } else {
        startAsking(nowMs);
    }
}

void Link::handle(const RadioEvent &event, uint32_t nowMs, const Settings &settings) {
    using Type = RadioEvent::Type;
    switch (event.type) {
    case Type::Started:
        if (m_state == State::Starting) to(State::Idle, nowMs, 0);
        break;

    case Type::Stopped:
        if (m_state == State::Off || m_state == State::Failed) break;
        lost(event.reason, nowMs);
        if (++m_restarts > kMaxRestarts) {
            failRadio(event.reason, nowMs);
        } else {
            to(State::Starting, nowMs, kStartMs); // it comes back by itself, or not
        }
        break;

    case Type::Advert: onAdvert(event, nowMs); break;

    case Type::Connected:
        if (m_state != State::Connecting) {
            m_radio.disconnect(); // given up on meanwhile
            break;
        }
        m_connections++;
        m_nonceKnown = m_waiting = false;
        if (m_radio.prepare()) {
            to(State::Preparing, nowMs, kPrepareMs);
        } else {
            close(nowMs, 1000);
        }
        break;

    case Type::ConnectFailed:
        if (m_state != State::Connecting && m_state != State::Closing) break;
        if (m_state == State::Connecting) m_connectFailures++;
        to(State::Idle, nowMs, 0);
        break;

    case Type::Disconnected:
        if (m_state == State::Off || m_state == State::Failed || m_state == State::Starting) break;
        if (m_state == State::Idle || m_state == State::Scanning) break;
        lost(event.reason, nowMs);
        break;

    case Type::Prepared:
        if (m_state == State::Preparing) afterPrepared(nowMs);
        break;

    case Type::PrepareFailed:
        if (m_state != State::Preparing) break;
        if (m_pairMode) {
            failPairing(PairingFault::LinkLost, nowMs);
        } else {
            close(nowMs, 1000);
        }
        break;

    case Type::Info:
        if (m_state != State::ReadingInfo) break;
        if (decodeInfo(event.data, event.length, m_info)) {
            m_user.onInfo(m_info);
        } else if (m_pairMode) {
            failPairing(PairingFault::LinkLost, nowMs);
            break;
        }
        if (m_pairMode) {
            beginSecure(nowMs);
        } else {
            startAsking(nowMs);
        }
        break;

    case Type::Secured: {
        if (m_state != State::Securing) break;
        m_user.random(m_candidate.secret, sizeof(m_candidate.secret));
        uint8_t message[kPairingSize];
        encodePairing(m_candidate.secret, message);
        const bool sent = m_radio.storeSecret(message, sizeof(message));
        wipe(message, sizeof(message));
        if (sent) {
            to(State::Storing, nowMs, kStoreMs);
        } else {
            failPairing(PairingFault::NotStored, nowMs);
        }
        break;
    }

    case Type::SecureFailed:
        if (m_state == State::Securing) failPairing(PairingFault::NotEncrypted, nowMs);
        break;

    case Type::Stored:
        if (m_state != State::Storing) break;
        m_purpose = Purpose::Pairing;
        m_missedInRow = m_wrong = 0;
        to(State::Proving, nowMs, 0);
        ask(nowMs);
        break;

    case Type::StoreFailed:
        if (m_state == State::Storing) failPairing(PairingFault::NotStored, nowMs);
        break;

    case Type::Answer: onAnswer(event, nowMs, settings); break;
    }
}

void Link::tick(uint32_t nowMs, const Settings &settings) {
    RadioEvent event;
    // Not for ever: a street full of adverts must not keep the rest waiting.
    for (int i = 0; i < 40 && m_radio.next(event); i++) handle(event, nowMs, settings);
    wipe(event.data, sizeof(event.data));

    if (m_eager && nowMs - m_eagerMs >= settings.eagerS * 1000u) m_eager = false;
    if (m_hold && static_cast<int32_t>(nowMs - m_holdMs) >= 0) m_hold = false;

    if (m_pairMode && nowMs - m_pairMs >= kPairMs && (m_state == State::Idle || m_state == State::Scanning)) {
        failPairing(m_seenFar      ? PairingFault::TooFar
                    : m_seenClosed ? PairingFault::WindowClosed
                                   : PairingFault::NotFound,
                    nowMs);
    }

    switch (m_state) {
    case State::Off:
    case State::Failed: break;

    case State::Starting:
        if (over(nowMs)) failRadio(-1, nowMs);
        break;

    case State::Idle:
        if (!over(nowMs) || (!m_pairMode && (!m_pairing.valid || m_hold))) break;
        if (m_radio.scan(true)) {
            to(State::Scanning, nowMs, settings.scanOnMs);
        } else {
            to(State::Idle, nowMs, 1000);
        }
        break;

    case State::Scanning:
        if (!over(nowMs)) break;
        if (m_pairMode || m_eager) {
            // Renewed from time to time, in case the radio has stopped it.
            if (nowMs - m_deadlineMs >= 10000) {
                m_radio.scan(false);
                to(State::Idle, nowMs, 0);
            }
            break;
        }
        m_radio.scan(false);
        to(State::Idle, nowMs, static_cast<uint32_t>(settings.scanEveryMs - settings.scanOnMs));
        break;

    case State::Connecting:
        if (!over(nowMs)) break;
        m_connectFailures++;
        close(nowMs, 0);
        break;

    case State::Preparing:
    case State::ReadingInfo:
        if (!over(nowMs)) break;
        if (m_pairMode) {
            failPairing(PairingFault::LinkLost, nowMs);
        } else {
            close(nowMs, 1000);
        }
        break;

    case State::Securing:
        if (over(nowMs)) failPairing(PairingFault::NotEncrypted, nowMs);
        break;

    case State::Storing:
        if (over(nowMs)) failPairing(PairingFault::NotStored, nowMs);
        break;

    case State::Proving:
    case State::Ready:
        if (m_waiting && nowMs - m_askedMs >= kAnswerMs) {
            m_waiting = false;
            m_missed++;
            m_missedInRow++;
            m_nextAskMs = nowMs;
            if (m_state == State::Ready && m_confirm && m_purpose == m_confirmFor) {
                m_confirm = false;
                m_user.onConfirmed(m_confirmFor, nullptr);
            }
            if (m_missedInRow >= kMaxMissed) {
                if (m_state == State::Proving) {
                    failPairing(PairingFault::NotStored, nowMs);
                } else {
                    beEager(nowMs);
                    close(nowMs, 0);
                }
                break;
            }
        }
        if (!m_waiting && (m_confirm || static_cast<int32_t>(nowMs - m_nextAskMs) >= 0)) ask(nowMs);
        break;

    case State::Closing:
        // Gone without saying so: as if it had.
        if (over(nowMs)) to(State::Idle, nowMs, 0);
        break;
    }
}

} // namespace Keyless
