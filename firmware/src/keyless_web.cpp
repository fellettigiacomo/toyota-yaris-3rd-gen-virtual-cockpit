#include "keyless_web.h"
#include "can_decoder.h"
#include "keyless_can.h"
#include "keyless_service.h"
#include "maintenance.h"
#include "restart.h"

#include <Arduino.h>
#include <WebServer.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "esp_heap_caps.h"
#include "esp_system.h"

using namespace Keyless;

namespace KeylessWeb {

namespace {

WebServer *g_server = nullptr;
Hooks g_hooks;

constexpr size_t kDiagnosticsRecords = 4000;

// --- answers ------------------------------------------------------------------------

// Text put together piece by piece. Every string that goes through it is one of
// this firmware's own, with nothing in it to escape.
class Text {
public:
    explicit Text(size_t reserve) { m_text.reserve(reserve); }
    __attribute__((format(printf, 2, 3))) void add(const char *format, ...) {
        char piece[320];
        va_list args;
        va_start(args, format);
        vsnprintf(piece, sizeof(piece), format, args);
        va_end(args);
        m_text += piece;
    }
    const String &text() const { return m_text; }
    void clear() { m_text = ""; }

private:
    String m_text;
};

const char *yes(bool b) { return b ? "true" : "false"; }

void send(int code, const String &json) {
    g_server->sendHeader("Cache-Control", "no-store");
    g_server->send(code, "application/json", json);
}
void ok() { send(200, "{\"ok\":true}"); }
void refuse(int code, const char *why) {
    // The texts quote the page's own buttons: \" is all there is to escape.
    String text = why;
    text.replace("\"", "\\\"");
    send(code, "{\"ok\":false,\"error\":\"" + text + "\"}");
}
void answer(Refusal refusal) {
    if (refusal == Refusal::None) {
        ok();
    } else {
        refuse(409, name(refusal));
    }
}

// Every request that does something carries a header of the page's own. Another
// site open on the phone can send requests here too, but not with that header:
// the browser would first ask this server, which does not answer.
bool fromThePage() {
    g_hooks.touch();
    if (g_server->hasHeader("X-Cockpit")) return true;
    refuse(403, "Not from the cockpit's own page.");
    return false;
}

// --- status --------------------------------------------------------------------------

constexpr const char *kPlaceIds[kPlaces] = {"around", "seat", "glovebox", "boot", "away"};

const char *faultId(RecordingFault fault) {
    switch (fault) {
    case RecordingFault::None: return "";
    case RecordingFault::TooShort: return "short";
    case RecordingFault::TooFewAnswers: return "gaps";
    case RecordingFault::KeyWasStill: return "still";
    case RecordingFault::NotFarEnough: return "near";
    }
    return "";
}

const char *faultId(PairingFault fault) {
    switch (fault) {
    case PairingFault::None: return "";
    case PairingFault::NotFound: return "not_found";
    case PairingFault::WindowClosed: return "closed";
    case PairingFault::LinkLost: return "lost";
    case PairingFault::NotEncrypted: return "encryption";
    case PairingFault::NotStored: return "storage";
    }
    return "";
}

const char *searchId(Search search) {
    switch (search) {
    case Search::Allowed: return "allowed";
    case Search::NotSetUp: return "not_set_up";
    case Search::CutOff: return "cut_off";
    case Search::Over: return "over";
    }
    return "";
}

const char *manualId(Manual manual) {
    switch (manual) {
    case Manual::None: return "";
    case Manual::Asking: return "asking";
    case Manual::Sending: return "sending";
    case Manual::Over: return "over";
    }
    return "";
}

// The unlocking of a car found unlocked is as good for the user, but proves
// nothing: only Done does.
const char *resultText(const Engine &e) {
    if (e.manual() != Manual::Over) return "";
    if (e.manualResult() == DoorResult::None) return "the key did not answer";
    return name(e.manualResult());
}

void addStatus(Text &t, const Engine &e, uint32_t now) {
    const Link &link = e.link();
    t.add("\"setup\":%s,\"radio\":\"%s\",\"connected\":%s", yes(e.mode() == Engine::Mode::Guided), name(link.state()),
          yes(link.ready()));
    t.add(",\"radioFailed\":%s,\"othersHeard\":%u,\"keyHeard\":%u", yes(link.state() == Link::State::Failed),
          static_cast<unsigned>(link.othersHeard()), static_cast<unsigned>(link.keyHeard()));
    t.add(",\"paired\":%s,\"pairing\":%s,\"pairingFault\":\"%s\",\"wrongKey\":%s", yes(e.pairing().valid),
          yes(link.pairingUnderWay()), faultId(e.pairingFault()), yes(e.wrongKey()));

    if (e.infoKnown()) {
        const Info &i = e.info();
        t.add(",\"key\":{\"version\":\"%u.%u.%u\",\"battery\":%u,\"mv\":%u,\"faults\":%u}", i.major, i.minor, i.patch,
              e.battery(), i.batteryMv, i.faults);
    }
    if (e.sampled()) {
        const Sample &s = e.lastSample();
        t.add(",\"signal\":{\"dbm\":%d,\"agoMs\":%u,\"moving\":%s}",
              e.decider().levelValid() ? e.decider().level() : s.rssi, static_cast<unsigned>(now - s.ms),
              yes(movingSlots(s.motion, 4) > 0));
    }

    t.add(",\"places\":{");
    for (int i = 0; i < kPlaces; i++) {
        const Place place = static_cast<Place>(i);
        const PlaceStats &p = e.progress().places[i];
        t.add("%s\"%s\":{\"done\":%s,\"fault\":\"%s\",\"minS\":%u,\"maxS\":%u", i ? "," : "", kPlaceIds[i],
              yes(p.samples > 0), faultId(e.recordingFault(place)), static_cast<unsigned>(Recorder::minMs(place) / 1000),
              static_cast<unsigned>(Recorder::maxMs(place) / 1000));
        if (p.samples) t.add(",\"min\":%d,\"low\":%d,\"median\":%d,\"max\":%d", p.min, p.p10, p.median, p.max);
        t.add("}");
    }
    t.add("}");
    const Recorder &r = e.recorder();
    if (r.active()) {
        t.add(",\"recording\":{\"place\":\"%s\",\"seconds\":%u,\"answers\":%d}", kPlaceIds[static_cast<int>(r.place())],
              static_cast<unsigned>(r.elapsedMs(now) / 1000), r.count());
    }
    const Verdict &v = e.progress().verdict;
    if (v.complete) {
        t.add(",\"verdict\":{\"unlock\":%s,\"lock\":%s,\"near\":%d,\"far\":%d,\"base\":%d,\"away\":%d}", yes(v.unlockOk),
              yes(v.lockOk), v.nearDbm, v.farDbm, v.baseDbm, v.awayDbm);
    }

    t.add(",\"command\":{\"state\":\"%s\",\"action\":\"%s\",\"done\":%s,\"result\":\"%s\"}", manualId(e.manual()),
          name(e.manualAction()), yes(e.manualResult() == DoorResult::Done), resultText(e));
    t.add(",\"worked\":{\"unlock\":%s,\"lock\":%s,\"inside\":%s},\"waitingInside\":%s", yes(e.progress().unlockWorked),
          yes(e.progress().lockWorked), yes(e.progress().insideOpened), yes(e.waitingInside()));
    t.add(",\"switches\":{\"unlock\":%s,\"lock\":%s,\"mayUnlock\":%s,\"mayLock\":%s}", yes(e.settings().autoUnlock),
          yes(e.settings().autoLock), yes(e.mayUnlock()), yes(e.mayLock()));
    t.add(",\"settings\":[");
    for (const SettingInfo &s : kSettings) {
        t.add("%s{\"key\":\"%s\",\"value\":%d,\"min\":%d,\"max\":%d,\"default\":%d}", &s == kSettings ? "" : ",", s.key,
              e.settings().*s.field, s.min, s.max, Settings().*s.field);
    }
    t.add("]");
}

void addCar(Text &t) {
    CarState car;
    DoorStatus door;
    KeylessCan::read(car, door);
    const char *locks = !car.locksKnown      ? "unknown"
                        : car.allLocked()    ? "locked"
                        : car.allUnlocked()  ? "unlocked"
                                             : "mixed";
    t.add(",\"car\":{\"locks\":\"%s\",\"doors\":\"%s\",\"off\":%s}", locks,
          !car.doorsKnown ? "unknown" : car.doors ? "open" : "closed", yes(car.carOff(millis())));
}

void handleStatus() {
    g_hooks.touch();
    // The phone knows what time it is, for the log.
    if (g_server->hasArg("t")) KeylessStore::setClock(static_cast<uint32_t>(strtoul(g_server->arg("t").c_str(), nullptr, 10)));

    Text t(3000);
    t.add("{");
    KeylessService::with([&](Engine &e) { addStatus(t, e, millis()); });
    addCar(t);
    const KeylessService::Health h = KeylessService::health();
    t.add(",\"search\":\"%s\",\"strikes\":%u,\"own\":%s,\"network\":%s}", searchId(h.search), h.guard.strikes,
          yes(g_hooks.ownNetwork()), yes(g_hooks.networkSaved()));
    send(200, t.text());
}

// --- requests ---------------------------------------------------------------------------

DoorAction actionArg() {
    const String action = g_server->arg("action");
    return action == "unlock" ? DoorAction::Unlock : action == "lock" ? DoorAction::Lock : DoorAction::None;
}

void handleStart() {
    if (!fromThePage()) return;
    if (KeylessService::role() == KeylessService::Role::Guided) return ok();
    if (const char *why = KeylessService::setupRefused()) return refuse(409, why);
    if (!g_hooks.networkSaved()) {
        return refuse(409, "Save your phone's hotspot on this page first: the setup needs it.");
    }
    if (g_hooks.ownNetwork()) {
        return refuse(409, "The cockpit is on its own network, YARIS-COCKPIT, where Bluetooth is not reliable. Turn on "
                           "your phone's hotspot, close maintenance on the cockpit and open it again.");
    }
    if (!g_hooks.mayRestart()) {
        return refuse(409, "This build has just been installed and is still being tried out. Again in two minutes.");
    }
    if (CanDecoder::getSnapshot().speed_kph >= 1.0f) return refuse(409, "Not while the car is moving.");
    ok();
    delay(300); // for the answer to get there
    Restart::into(Restart::For::KeySetup);
}

void handleFinish() {
    if (!fromThePage()) return;
    if (KeylessService::recording()) return refuse(409, "Something is still going on: wait for it to end.");
    ok();
    g_hooks.close();
}

void handlePair() {
    if (fromThePage()) answer(KeylessService::with([](Engine &e) { return e.pair(millis()); }));
}

void handlePairCancel() {
    if (!fromThePage()) return;
    KeylessService::with([](Engine &e) { e.cancelPairing(millis()); });
    ok();
}

void handleForget() {
    if (!fromThePage()) return;
    KeylessStore::openLog();
    answer(KeylessService::with([](Engine &e) { return e.forget(millis()); }));
}

void handleRecord() {
    if (!fromThePage()) return;
    const String place = g_server->arg("place");
    for (int i = 0; i < kPlaces; i++) {
        if (place != kPlaceIds[i]) continue;
        return answer(KeylessService::with([&](Engine &e) { return e.record(static_cast<Place>(i), millis()); }));
    }
    refuse(400, "No such place.");
}

void handleRecordStop() {
    if (!fromThePage()) return;
    KeylessService::with([](Engine &e) { e.stopRecording(millis()); });
    ok();
}

void handleDoor() {
    if (!fromThePage()) return;
    const DoorAction action = actionArg();
    if (action == DoorAction::None) return refuse(400, "Lock or unlock?");
    answer(KeylessService::with([&](Engine &e) { return e.command(action, millis()); }));
}

void handleSwitch() {
    if (!fromThePage()) return;
    const DoorAction action = actionArg();
    if (action == DoorAction::None) return refuse(400, "Lock or unlock?");
    const bool on = g_server->arg("on") == "1";
    answer(KeylessService::with([&](Engine &e) { return e.setSwitch(action, on); }));
}

void handleSetting() {
    if (!fromThePage()) return;
    const String key = g_server->arg("key"), text = g_server->arg("value");
    char *end = nullptr;
    const long value = strtol(text.c_str(), &end, 10);
    if (text.isEmpty() || *end || value < -30000 || value > 30000) return refuse(400, "That is not a number.");
    answer(KeylessService::with([&](Engine &e) { return e.setSetting(key.c_str(), static_cast<int>(value)); }));
}

void handleEnable() {
    if (!fromThePage()) return;
    KeylessService::searchAgain();
    ok();
}

// --- diagnostics ---------------------------------------------------------------------------

void addHeader(Text &t) {
    const KeylessService::Health h = KeylessService::health();
    t.add("Keyless entry diagnostics. No secret is in this file.\n\n");
    t.add("cockpit: %s, up %u min, reset reason %d\n", Maintenance::buildName(), static_cast<unsigned>(millis() / 60000),
          static_cast<int>(esp_reset_reason()));
    t.add("clock: %u (seconds since 1970)\n", static_cast<unsigned>(KeylessStore::clockNow()));
    t.add("search: %s, strikes %u, parked for %u h\n", searchId(h.search), h.guard.strikes,
          static_cast<unsigned>(h.parkedHours));
    t.add("internal RAM: %u free now, %u at the lowest, %u before Bluetooth and %u after\n",
          static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)), static_cast<unsigned>(h.heapLowest),
          static_cast<unsigned>(h.heapAtStart), static_cast<unsigned>(h.heapWithBluetooth));
    CarState car;
    DoorStatus door;
    KeylessCan::read(car, door);
    t.add("car: locks %s %02x, doors %s %02x, ignition %02x, press count %u\n", car.locksKnown ? "" : "?", car.locks,
          car.doorsKnown ? "" : "?", car.doors, car.ignition, car.pressCount);

    KeylessService::with([&](Engine &e) {
        const Pairing &p = e.pairing();
        if (p.valid) {
            t.add("key: paired, address ..:%02x:%02x\n", p.address.bytes[1], p.address.bytes[0]);
        } else {
            t.add("key: none\n");
        }
        if (e.infoKnown()) {
            const Info &i = e.info();
            t.add("key firmware %u.%u.%u (%.4s), battery %u%% %u mV, faults %02x, flags %02x, reset reason %02x, up %u min\n",
                  i.major, i.minor, i.patch, i.build, i.battery, i.batteryMv, i.faults, i.flags, i.resetReason, i.upMinutes);
        }
        t.add("link: %s, others heard %u, key heard %u, connections %u, failed %u, answers missed %u\n",
              name(e.link().state()), static_cast<unsigned>(e.link().othersHeard()),
              static_cast<unsigned>(e.link().keyHeard()), static_cast<unsigned>(e.link().connections()),
              static_cast<unsigned>(e.link().connectFailures()), static_cast<unsigned>(e.link().missedAnswers()));
        for (int i = 0; i < kPlaces; i++) {
            const PlaceStats &s = e.progress().places[i];
            t.add("recorded %s: %u answers in %u s, min %d p5 %d p10 %d p25 %d median %d max %d dBm, moving %u%%, gap %u s\n",
                  kPlaceIds[i], s.samples, s.seconds, s.min, s.p5, s.p10, s.p25, s.median, s.max, s.movingPercent,
                  s.longestGapS);
        }
        const Verdict &v = e.progress().verdict;
        t.add("verdict: complete %d, unlock %d, lock %d, near %d, far %d, base %d, away %d\n", v.complete, v.unlockOk,
              v.lockOk, v.nearDbm, v.farDbm, v.baseDbm, v.awayDbm);
        t.add("worked: unlock %d, lock %d, from the inside %d\n", e.progress().unlockWorked, e.progress().lockWorked,
              e.progress().insideOpened);
        t.add("switches: unlock %d, lock %d\nsettings:", e.settings().autoUnlock, e.settings().autoLock);
        for (const SettingInfo &s : kSettings) t.add(" %s=%d", s.key, e.settings().*s.field);
        t.add("\n\n");
    });
}

void handleDiagnostics() {
    g_hooks.touch();
    KeylessStore::openLog();
    g_server->sendHeader("Content-Disposition", "attachment; filename=\"yaris-key-diagnostics.txt\"");
    g_server->sendHeader("Cache-Control", "no-store");
    g_server->setContentLength(CONTENT_LENGTH_UNKNOWN);
    g_server->send(200, "text/plain; charset=utf-8", "");
    Text t(4096);
    addHeader(t);
    KeylessStore::readLog(
        kDiagnosticsRecords,
        [](const LogRecord &record, void *arg) {
            Text &out = *static_cast<Text *>(arg);
            char line[260];
            formatRecord(record, line, sizeof(line));
            out.add("%s\n", line);
            if (out.text().length() > 3500) {
                g_server->sendContent(out.text());
                out.clear();
                g_hooks.touch();
            }
            return g_server->client().connected() != 0;
        },
        &t);
    t.add("end\n");
    g_server->sendContent(t.text());
    g_server->sendContent(""); // the last chunk
}

} // namespace

void setupRoutes(WebServer &server, const Hooks &hooks) {
    g_server = &server;
    g_hooks = hooks;
    static const char *kHeaders[] = {"X-Cockpit"};
    server.collectHeaders(kHeaders, 1);
    server.on("/api/key", HTTP_GET, handleStatus);
    server.on("/api/key/diagnostics", HTTP_GET, handleDiagnostics);
    server.on("/api/key/start", HTTP_POST, handleStart);
    server.on("/api/key/finish", HTTP_POST, handleFinish);
    server.on("/api/key/pair", HTTP_POST, handlePair);
    server.on("/api/key/pair/cancel", HTTP_POST, handlePairCancel);
    server.on("/api/key/forget", HTTP_POST, handleForget);
    server.on("/api/key/record", HTTP_POST, handleRecord);
    server.on("/api/key/record/stop", HTTP_POST, handleRecordStop);
    server.on("/api/key/door", HTTP_POST, handleDoor);
    server.on("/api/key/switch", HTTP_POST, handleSwitch);
    server.on("/api/key/setting", HTTP_POST, handleSetting);
    server.on("/api/key/enable", HTTP_POST, handleEnable);
}

} // namespace KeylessWeb
