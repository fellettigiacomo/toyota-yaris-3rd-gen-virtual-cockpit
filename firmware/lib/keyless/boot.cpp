#include "boot.h"

namespace Keyless {

bool Guard::onStart(Start start) {
    if (mark == Mark::Off) return false;
    // Hardly on, and gone: whatever the reset looks like, a supply that broke
    // down under the radio looks like a power-up. Later only a crash counts:
    // the plug may have been pulled, and Bluetooth had been running well.
    const bool strike = start == Start::Crash || (mark == Mark::Starting && start == Start::PowerOn);
    mark = Mark::Off;
    if (strike) failed();
    return true;
}

bool Guard::starting() {
    mark = Mark::Starting;
    return true;
}

bool Guard::settled() {
    if (mark != Mark::Starting) return false;
    mark = Mark::Running;
    return true;
}

bool Guard::stopped() {
    if (mark == Mark::Off) return false;
    // One that ended before it had settled proves nothing.
    if (mark == Mark::Running && strikes && ++clean >= kForgiveAfter) strikes = clean = 0;
    mark = Mark::Off;
    return true;
}

bool Guard::failed() {
    mark = Mark::Off;
    clean = 0;
    if (strikes < kMaxStrikes) strikes++;
    return true;
}

bool Guard::forgive() {
    if (!strikes && !clean) return false;
    strikes = clean = 0;
    return true;
}

void Stay::begin(uint64_t nowUs) {
    magic = kMagic;
    searchOver = 0;
    sinceUs = nowUs;
}

Search maySearch(const Settings &settings, bool paired, const Guard &guard, const Stay &stay, uint64_t nowUs) {
    if (!paired || (!settings.autoUnlock && !settings.autoLock)) return Search::NotSetUp;
    if (guard.cutOff()) return Search::CutOff;
    if (stay.valid(nowUs) && (stay.searchOver || stay.tooLong(nowUs, settings))) return Search::Over;
    return Search::Allowed;
}

} // namespace Keyless
