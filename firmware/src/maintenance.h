#pragma once

#include <cstdint>

// Maintenance mode: over-the-air updates and the settings page.
//
// Opened and closed by holding the lower phone button (On Hook) with the car
// standing still. It runs on its own task, borrowing the radio from the
// ambient-LED link for as long as it is open:
//
//   1. Join the saved network (the phone's hotspot), if there is one.
//   2. Joined: ask GitHub for the latest build (the "firmware-latest"
//      release's version.json). A different build is downloaded, written to
//      the other app slot and started; the board comes back up straight into
//      maintenance mode, joins again and finds itself up to date.
//      Then the settings page is served at http://<the address it got>.
//   3. Not joined (no network saved, or it did not answer): the cockpit opens
//      an access point of its own, YARIS-COCKPIT, and serves the same page at
//      http://192.168.4.1, with a captive portal so it opens by itself.
//
// The page sets the network, the access point's password, checks for an
// update again, and takes a firmware.bin uploaded from the phone. It is also
// where driver profiles are made and edited (profiles.h).
//
// The ambient LEDs: WLED's presets.json and remote.json are built into the
// firmware (ambient/scenes.json, scripts/gen_ambient.py). Back from an update
// whose files differ from the last ones sent, the session starts by sending
// them: the station joins WLED's access point (YARIS unless renamed on the
// page) for a few seconds and uploads both through WLED's /upload, as its
// file editor does; WLED takes them without a restart. Otherwise they are
// only sent from the page.
//
// WLED itself is kept on one release (ambient/wled_firmware.json), as part of
// the update check: each time maintenance joins the saved network, or the
// page asks. A WLED last seen on an older version is first asked for it, on
// its own network; then, the cockpit having nothing of its own to install,
// its new version is downloaded from WLED's GitHub release into RAM, sent
// through WLED's /update, as its update page does, and WLED is asked again
// once it has restarted. WLED writes it to its other app slot: cut off half
// way, it stays on the version it had. It keeps its settings and presets.
//
// The key (keyless_service.h): its card on the page shows and changes what is
// stored at any time. The guided procedure needs Bluetooth, and so a restart of
// the board: maintenance then opens again by itself, with nothing but that card,
// joins the saved network (never opening its own: Bluetooth and an access point
// do not go together on this chip) and checks for no updates. Closing it
// restarts the board once more, into parking mode if the car is off.
//
// Rollback: a new build only counts as good once it has booted and brought
// the network up (step 2 or 3 reached), or -- if maintenance could not
// reopen, the car being on the move -- once its UI has run for two minutes.
// If it dies before that, the board goes back to the build it had, which
// then refuses to install the same build again on its own.
//
// The screen (ui/maintenance_ui.cpp) only reads status(). All calls are safe
// from any task.
namespace Maintenance {

enum class Phase : uint8_t {
    Off,
    Connecting,  // joining the saved network
    Checking,    // joined: asking GitHub for the latest build
    Downloading, // a new build coming from GitHub (progressPct)
    Uploading,   // a firmware.bin coming from the page (progressPct)
    Restarting,  // the new build is written: about to boot it
    Online,      // on the saved network: page at http://<address>
    Hotspot,     // own access point: page at http://192.168.4.1
    SyncingLeds, // sending the scenes to WLED
    CheckingWled, // asking WLED for its version
    UpdatingWled, // a new WLED: down from GitHub, then on to WLED (progressPct;
                  // at 100 WLED is restarting)
};

// What the last step came to, shown under the address.
enum class Note : uint8_t {
    None,
    UpToDate,        // GitHub has this very build
    Updated,         // just booted into a build installed from here
    CheckFailed,     // joined, but GitHub could not be asked (no internet?)
    UpdateFailed,    // a download or upload did not complete: nothing changed
    RolledBack,      // the newest build did not start: kept this one
    NoNetwork,       // Hotspot: no network saved yet
    NetworkNotFound, // Hotspot: the saved network did not answer
    LedsSynced,      // WLED has this build's scenes now
    LedSyncFailed,   // ... and could not be given them: the page says why
    WledUpdated,     // WLED runs the version it should now
    WledNotUpdated,  // ... and does not, though it is due: the page says why
    KeySetup,        // the key's guided procedure is open: follow the page
};

struct Status {
    Phase phase = Phase::Off;
    Note note = Note::None;
    uint8_t progressPct = 0;
    char network[33] = {};  // Connecting/Online: the saved network; Hotspot: the cockpit's own
    char password[65] = {}; // Hotspot: the cockpit's own network's password
    char address[16] = {};  // where the page is
    char newBuild[56] = {}; // Downloading: the build on its way; UpdatingWled: "<old> -> <new>"
};

// Reads the settings; called once at boot, before anything else here.
void begin();

// This build: "#57 a1b2c3d" for a GitHub Actions build, "a1b2c3d-dev" for one
// built anywhere else.
const char *buildName();

// WLED's access point's name, as saved on the page (AMBIENT_WLED_SSID until
// then). Read once at boot, for the LED link; the page hands it a new one.
const char *wledSsid();

// An update (or an upload) just rebooted the board, or the key's guided
// procedure did: maintenance should open again as soon as the boot splash is
// over, to finish the job.
bool reopenAfterBoot();

void start(); // no-op if already open
void stop();  // closes; aborts a download (an upload is let finish)
bool active(); // false once stopped, including by itself after a long idle

Status status();

// Called by the UI on every update: proof of life for the rollback above.
void uiRunning();

// Whether restarting the board now would break nothing: no session is open (or
// still closing), and this build is not on trial, when any restart rolls it
// back. Parking mode waits for this.
bool mayRestart();

} // namespace Maintenance
