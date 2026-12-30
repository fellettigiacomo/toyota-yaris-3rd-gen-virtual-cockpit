#pragma once

#include "car_state.h"
#include "decider.h"
#include "door_command.h"
#include "event_log.h"
#include "link.h"
#include "settings.h"
#include "survey.h"

#include <cstdint>

// The cockpit's side of keyless entry, put together: link, decisions, guided
// procedure, log. It runs in one of two ways:
//
//   Parked   the board is in parking mode: it locks and unlocks by itself, as
//            far as the two switches allow
//   Guided   the "Key" session of the maintenance page: it pairs, records, and
//            locks and unlocks when told to, never by itself
//
// The CAN sequence is not in here: it runs next to the CAN driver
// (door_command.h), and is only started from here.
namespace Keyless {

// What the guided procedure has achieved so far. Kept in NVS.
struct Progress {
    PlaceStats places[kPlaces];
    Verdict verdict;
    bool unlockWorked = false;
    bool lockWorked = false;
    bool insideOpened = false;
    bool bootSeen = false; // the car reports an open boot, asleep before or not: it is not locked while being loaded
};

// The CAN sequence as the engine sees it.
struct DoorStatus {
    bool busy = false;
    uint32_t finished = 0; // how many are over since start-up
    DoorAction action = DoorAction::None;
    DoorResult result = DoorResult::None;
    uint8_t presses = 0;
    uint32_t tookMs = 0;
    bool releaseLost = false;
    uint32_t lateReleases = 0; // acknowledged after all, since start-up
};

class EngineHost {
public:
    virtual ~EngineHost() = default;
    virtual void random(uint8_t *out, size_t n) = 0;
    virtual void log(LogType type, const uint8_t *data, size_t n) = 0;
    virtual bool startDoor(DoorAction action) = 0; // false: one is under way
    virtual void savePairing(const Pairing &pairing) = 0; // not valid: forget it
    virtual void saveSettings(const Settings &settings) = 0;
    virtual void saveProgress(const Progress &progress) = 0;
};

// Why the page's request was not taken.
enum class Refusal : uint8_t {
    None,
    NotGuided,
    NotPaired,
    NotConnected,
    Busy,
    CarOn,
    DoorOpen,
    EarlierSteps,
    BadValue,
    RadioOff,
};

enum class Manual : uint8_t { None, Asking, Sending, Over }; // a lock or unlock asked for on the page

class Engine : private LinkUser {
public:
    enum class Mode : uint8_t { Off, Parked, Guided };

    Engine(Radio &radio, EngineHost &host) : m_host(host), m_link(radio, *this) {}

    void load(const Settings &settings, const Pairing &pairing, const Progress &progress);
    void begin(Mode mode, uint32_t nowMs);
    void tick(uint32_t nowMs, const CarState &car, const DoorStatus &door);

    // --- the page ---
    Refusal pair(uint32_t nowMs);
    void cancelPairing(uint32_t nowMs) { m_link.cancelPairing(nowMs); }
    Refusal forget(uint32_t nowMs);
    Refusal record(Place place, uint32_t nowMs);
    void stopRecording(uint32_t nowMs);
    Refusal command(DoorAction action, uint32_t nowMs);
    Refusal setSwitch(DoorAction action, bool on);
    Refusal setSetting(const char *key, int value);

    bool mayUnlock() const; // the steps the switches wait for are done
    bool mayLock() const;

    // --- for the page and the parking code ---
    Mode mode() const { return m_mode; }
    const Settings &settings() const { return m_settings; }
    const Pairing &pairing() const { return m_pairing; }
    const Progress &progress() const { return m_progress; }
    const Link &link() const { return m_link; }
    const Decider &decider() const { return m_decider; }
    const Recorder &recorder() const { return m_recorder; }
    RecordingFault recordingFault(Place place) const { return m_faults[static_cast<int>(place)]; }
    PairingFault pairingFault() const { return m_pairingFault; } // of the last attempt
    bool infoKnown() const { return m_infoKnown; }
    const Info &info() const { return m_info; }
    const Sample &lastSample() const { return m_lastSample; }
    bool sampled() const { return m_sampled; }
    uint8_t battery() const { return m_battery; }
    bool wrongKey() const { return m_wrongKey; }

    Manual manual() const { return m_manual; }
    DoorAction manualAction() const { return m_manualAction; }
    DoorResult manualResult() const { return m_manualResult; } // None once Over: the key did not answer
    bool waitingInside() const { return m_insideWait; }
    // ... but the car had been unlocked before the door opened: by another way
    // than the handle, for all that can be told.
    bool insideMissed() const { return m_insideMissed; }
    // The car is asleep, or does not go to sleep: a boot opened now counts.
    bool bootReady() const { return m_bootReady; }

private:
    // LinkUser
    void random(uint8_t *out, size_t n) override { m_host.random(out, n); }
    void onSample(const Sample &sample, const Report &report) override;
    void onAdvert(int8_t rssi, bool resting) override;
    void onLinked(bool up, int reason) override;
    void onInfo(const Info &info) override;
    void onWrongAnswers() override;
    void onRadioFailed(int reason) override;
    void onConfirmed(Purpose purpose, const Sample *sample) override;
    void onPaired(const Pairing &pairing, const Info &info) override;
    void onPairingFailed(PairingFault fault) override;

    template <typename... Bytes> void log(LogType type, Bytes... bytes) {
        const uint8_t data[sizeof...(bytes) + 1] = {static_cast<uint8_t>(bytes)..., 0};
        m_host.log(type, data, sizeof...(bytes));
    }
    void logDecision(DoorAction action, bool manual);
    void logCounters();
    void watchCar(const CarState &car);
    void onDoorOver(const DoorStatus &door);
    void switchOffWhatIsNotReady();

    EngineHost &m_host;
    Link m_link;
    Decider m_decider;
    Recorder m_recorder;
    Mode m_mode = Mode::Off;
    uint32_t m_nowMs = 0;

    Settings m_settings;
    Pairing m_pairing;
    Progress m_progress;
    RecordingFault m_faults[kPlaces] = {};
    PairingFault m_pairingFault = PairingFault::None;
    Info m_info;
    bool m_infoKnown = false;
    bool m_infoLogged = false;
    bool m_wrongKey = false;
    Sample m_lastSample;
    bool m_sampled = false;
    uint8_t m_battery = 0;

    // The command being confirmed with the key or carried out by the car.
    DoorAction m_pending = DoorAction::None;
    bool m_sent = false;
    bool m_pendingManual = false;
    uint32_t m_doorsFinished = 0;
    uint32_t m_lateReleases = 0;
    bool m_doorKnown = false;
    Manual m_manual = Manual::None;
    DoorAction m_manualAction = DoorAction::None;
    DoorResult m_manualResult = DoorResult::None;
    bool m_insideWait = false;
    bool m_insideMissed = false;
    int m_bodyFrames = 0; // logged so far
    uint32_t m_beganMs = 0;
    uint32_t m_bootReadyMs = 0; // last
    bool m_bootReady = false;
    bool m_insideClosed = false;
    uint32_t m_insideMs = 0;
    uint32_t m_lockedMs = 0; // last known not to be all unlocked, while waiting for that

    // What was last logged of the car, so as to log only changes.
    CarState m_car;
    bool m_carKnown = false;
    Whereabouts m_where = Whereabouts::Unknown;
    uint32_t m_whereMs = 0;
    bool m_limited = false;
    uint32_t m_countersMs = 0;
    uint32_t m_countersEveryMs = 0;
};

const char *name(Refusal refusal);

} // namespace Keyless
