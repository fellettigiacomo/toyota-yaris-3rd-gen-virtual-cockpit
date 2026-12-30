#include "maintenance.h"
#include "app_config.h"
#include "build_info.h"
#include "web_page.h"
#include "ambient_control.h"
#include "ambient_link.h"
#include "ambient_scenes.h"
#include "ambient_wled_files.h"
#include "ambient_wled_firmware.h"
#include "can_decoder.h"
#include "keyless_service.h"
#include "keyless_web.h"
#include "profiles.h"
#include "restart.h"
#include "wled_version.h"

#include <Arduino.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <Update.h>
#include <WebServer.h>
#include <WiFi.h>
#include <atomic>
#include <cstring>
#include <esp_app_desc.h>
#include <esp_app_format.h>
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <esp_heap_caps.h>
#include <esp_https_ota.h>
#include <esp_ota_ops.h>
#include <esp_random.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <mbedtls/sha256.h>

// Arduino's core marks a freshly booted build good on its own, before
// setup(), unless told this sketch decides when (esp32-hal-misc.c). It does:
// see confirmBuild() below.
extern "C" bool verifyRollbackLater() { return true; }

namespace Maintenance {

namespace {

// --- settings (NVS) ----------------------------------------------------------
// Namespace "maint":
//   ssid, pass   the network to join (the phone's hotspot)
//   ap_pass      the cockpit's own access point's password, made up at first
//                boot: someone who has not seen the screen cannot guess it
//   reopen       1: the board restarted into a new build, open again after boot
//   prev_part    the app slot it restarted from: booting there again means
//                the new build did not start and the bootloader rolled back
//   ota_try      the GitHub build being installed (its commit)
//   bad_sha      a GitHub build that rolled back: never installed by itself again
//   wled_ssid    WLED's access point's name (AMBIENT_WLED_SSID until set)
//   wled_pass    ... and its password (MAINT_WLED_DEFAULT_PASS until set)
//   wled_hash    the scenes WLED was last given (AmbientWledFiles::kHash)
//   wled_ver     the version WLED last said it runs
//   wled_try     the version last installed on it from here, until it is seen
//                running: still on an older one, WLED went back by itself
constexpr const char *kNs = "maint";

char g_ssid[33] = {};
char g_pass[65] = {};
char g_apPass[65] = {};
char g_badSha[16] = {};
char g_wledSsid[33] = {};
char g_wledPass[65] = {};
char g_wledHash[16] = {};
char g_wledVer[24] = {};
char g_wledTry[24] = {};

bool g_reopen = false;     // this boot came from an update or an upload
bool g_rolledBack = false; // ... and the bootloader went back to the old build
bool g_firstSession = true;

void loadSettings() {
    Preferences p;
    p.begin(kNs, true);
    p.getString("ssid", g_ssid, sizeof(g_ssid));
    p.getString("pass", g_pass, sizeof(g_pass));
    p.getString("ap_pass", g_apPass, sizeof(g_apPass));
    p.getString("bad_sha", g_badSha, sizeof(g_badSha));
    if (!p.getString("wled_ssid", g_wledSsid, sizeof(g_wledSsid))) {
        strncpy(g_wledSsid, AMBIENT_WLED_SSID, sizeof(g_wledSsid) - 1);
    }
    if (!p.getString("wled_pass", g_wledPass, sizeof(g_wledPass))) {
        strncpy(g_wledPass, MAINT_WLED_DEFAULT_PASS, sizeof(g_wledPass) - 1);
    }
    p.getString("wled_hash", g_wledHash, sizeof(g_wledHash));
    p.getString("wled_ver", g_wledVer, sizeof(g_wledVer));
    p.getString("wled_try", g_wledTry, sizeof(g_wledTry));
    p.end();
}

void makeApPassword() {
    // No 0/O, 1/I/L: it is read off the screen and typed.
    static const char kChars[] = "ABCDEFGHJKMNPQRSTUVWXYZ23456789";
    for (int i = 0; i < 8; i++) g_apPass[i] = kChars[esp_random() % (sizeof(kChars) - 1)];
    g_apPass[8] = '\0';
    Preferences p;
    p.begin(kNs, false);
    p.putString("ap_pass", g_apPass);
    p.end();
}

// --- shared state ----------------------------------------------------------

SemaphoreHandle_t g_lock = nullptr;
Status g_status;

template <typename F> void edit(F f) {
    xSemaphoreTake(g_lock, portMAX_DELAY);
    f(g_status);
    xSemaphoreGive(g_lock);
}

void setPhase(Phase phase) { edit([&](Status &s) { s.phase = phase; }); }
void setNote(Note note) { edit([&](Status &s) { s.note = note; }); }
void setProgress(int pct) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    edit([&](Status &s) { s.progressPct = static_cast<uint8_t>(pct); });
}

void copy(char *dst, size_t n, const char *src) {
    strncpy(dst, src, n - 1);
    dst[n - 1] = '\0';
}

TaskHandle_t g_task = nullptr;
std::atomic<bool> g_running{false}; // the task is in a session (start() to teardown)
std::atomic<bool> g_stopReq{false};
std::atomic<uint32_t> g_lastActivityMs{0};
std::atomic<bool> g_confirmed{false};
std::atomic<bool> g_onTrial{false}; // just installed: rolled back unless confirmed

// Requests from the page, carried out by the task between two requests.
enum Request : uint8_t { kNone = 0, kRejoin = 1, kCheck = 2, kRestart = 4, kSyncLeds = 8 };
std::atomic<uint8_t> g_requests{0};

char g_buildName[32] = {};

bool stopping() { return g_stopReq.load(); }
void touch() { g_lastActivityMs = millis(); }

// The LEDs' scenes, as the page sees them. Only the maintenance task (the
// session and the page's handlers, which it runs) touches these.
enum class LedState : uint8_t { Pending, Syncing, Synced, Failed };
LedState g_ledState = LedState::Pending;
char g_ledError[128] = {};

bool ledsInSync() { return strcmp(g_wledHash, AmbientWledFiles::kHash) == 0; }

// WLED's own version. Same rule: only the maintenance task touches these.
WledVersion::Info g_wled;   // what WLED said in this session, empty if it did not
bool g_wledAsked = false;   // it was asked in this session
char g_wledError[224] = {}; // why it is not on the version it should be

bool wledCurrent() { return WledVersion::current(g_wledVer); }

// --- rollback --------------------------------------------------------------

void confirmBuild() {
    if (g_confirmed.exchange(true)) return;
    if (g_onTrial && esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
        g_onTrial = false;
        Serial.println("[maint] new build confirmed: rollback cancelled");
    }
}

// Remembers what is being installed, then boots it.
void restartInto(const char *sha) {
    setPhase(Phase::Restarting);
    Preferences p;
    p.begin(kNs, false);
    p.putUChar("reopen", 1);
    p.putString("prev_part", esp_ota_get_running_partition()->label);
    p.putString("ota_try", sha);
    p.end();
    Serial.printf("[maint] restarting into the new build (%s)\n", sha[0] ? sha : "upload");
    vTaskDelay(pdMS_TO_TICKS(1500)); // the screen says so, the page gets its answer
    esp_restart();
}

// --- web server ----------------------------------------------------------------

WebServer g_server(80);
DNSServer g_dns;
bool g_serving = false;
bool g_hotspot = false; // this session's network is the cockpit's own

bool g_uploadOk = false;
const char *g_uploadError = nullptr;
int g_uploadTotal = 0;

void serve() {
    if (!g_serving) return;
    g_server.handleClient();
    if (g_hotspot) g_dns.processNextRequest();
}

String jsonString(const char *s) {
    String out = "\"";
    for (; *s; s++) {
        char c = *s;
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (static_cast<uint8_t>(c) < 0x20) {
            char buf[8];
            snprintf(buf, sizeof(buf), "\\u%04x", c);
            out += buf;
        } else {
            out += c;
        }
    }
    return out + "\"";
}

const char *phaseName(Phase p) {
    switch (p) {
    case Phase::Off: return "off";
    case Phase::Connecting: return "connecting";
    case Phase::Checking: return "checking";
    case Phase::Downloading: return "downloading";
    case Phase::Uploading: return "uploading";
    case Phase::Restarting: return "restarting";
    case Phase::Online: return "online";
    case Phase::Hotspot: return "hotspot";
    case Phase::SyncingLeds: return "syncing_leds";
    case Phase::CheckingWled: return "checking_wled";
    case Phase::UpdatingWled: return "updating_wled";
    }
    return "?";
}

const char *noteName(Note n) {
    switch (n) {
    case Note::None: return "";
    case Note::UpToDate: return "up_to_date";
    case Note::Updated: return "updated";
    case Note::CheckFailed: return "check_failed";
    case Note::UpdateFailed: return "update_failed";
    case Note::RolledBack: return "rolled_back";
    case Note::NoNetwork: return "no_network";
    case Note::NetworkNotFound: return "network_not_found";
    case Note::LedsSynced: return "leds_synced";
    case Note::LedSyncFailed: return "led_sync_failed";
    case Note::WledUpdated: return "wled_updated";
    case Note::WledNotUpdated: return "wled_not_updated";
    }
    return "";
}

void sendJson(int code, const String &body) {
    g_server.sendHeader("Cache-Control", "no-store");
    g_server.send(code, "application/json", body);
}

// The key's guided procedure is open: the radio is shared with Bluetooth, and
// there is no memory to spare for a download.
bool keySetup() { return KeylessService::role() == KeylessService::Role::Guided; }

// Another site open on the phone can send requests here too, updates included, but
// not with a header of the page's own: the browser would first ask this server,
// which does not answer. Nor under a name of its own pointed at this address.
bool byAddress() {
    const String host = g_server.hostHeader();
    return host == WiFi.localIP().toString() || (g_hotspot && host == WiFi.softAPIP().toString());
}
bool trusted() { return g_server.hasHeader("X-Cockpit") && byAddress(); }

constexpr char kNotFromThePage[] = "Not from the cockpit's own page: reload it.";

void sendOk() { sendJson(200, "{\"ok\":true}"); }
void sendError(int code, const char *msg) { sendJson(code, String("{\"ok\":false,\"error\":") + jsonString(msg) + "}"); }

bool refusedInKeySetup() {
    if (!keySetup()) return false;
    sendError(409, "Not while the key is being set up: close that first.");
    return true;
}

// A request that does something, and not just shows it.
void onPost(const char *path, void (*handler)()) {
    g_server.on(path, HTTP_POST, [handler] {
        touch();
        if (!trusted()) return sendError(403, kNotFromThePage);
        handler();
    });
}

void handleStatus() {
    touch();
    if (!byAddress()) return sendError(403, kNotFromThePage); // it has passwords in it
    Status s = status();
    String j = "{";
    j += "\"phase\":" + jsonString(phaseName(s.phase));
    j += ",\"note\":" + jsonString(noteName(s.note));
    j += ",\"progress\":" + String(s.progressPct);
    j += ",\"build\":" + jsonString(g_buildName);
    j += ",\"sha\":" + jsonString(BuildInfo::kSha);
    j += ",\"run\":" + String(BuildInfo::kRun);
    j += ",\"ci\":" + String(BuildInfo::kCi ? "true" : "false");
    j += ",\"newBuild\":" + jsonString(s.newBuild);
    j += ",\"address\":" + jsonString(s.address);
    j += ",\"saved\":" + jsonString(g_ssid);
    j += ",\"hotspot\":{\"ssid\":" + jsonString(MAINT_AP_SSID) + ",\"password\":" + jsonString(g_apPass) + "}";
    j += ",\"repo\":" + jsonString(OTA_REPO);
    j += ",\"own\":" + String(g_hotspot ? "true" : "false"); // on the cockpit's own network
    j += ",\"rssi\":" + String(g_hotspot ? 0 : WiFi.RSSI());
    j += ",\"keySetup\":" + String(keySetup() ? "true" : "false");
    bool synced = ledsInSync() && g_ledState != LedState::Syncing;
    const char *led = synced ? "synced"
                      : g_ledState == LedState::Syncing ? "syncing"
                      : g_ledState == LedState::Failed  ? "failed"
                                                        : "pending";
    j += ",\"leds\":{\"state\":" + jsonString(led);
    j += ",\"error\":" + jsonString(synced ? "" : g_ledError);
    j += ",\"ssid\":" + jsonString(g_wledSsid);
    j += ",\"password\":" + jsonString(g_wledPass);
    j += ",\"channel\":" + String(AmbientLink::channel());
    j += ",\"files\":" + jsonString(AmbientWledFiles::kHash) + "}";
    const char *wled = wledCurrent()       ? "current"
                       : g_wledError[0]    ? "failed"
                       : g_wledVer[0]      ? "due"
                                           : "unknown";
    j += ",\"wled\":{\"state\":" + jsonString(wled);
    j += ",\"error\":" + jsonString(wledCurrent() ? "" : g_wledError);
    j += ",\"installed\":" + jsonString(g_wledVer);
    j += ",\"wanted\":" + jsonString(AmbientWledFirmware::kVersion) + "}";
    j += "}";
    sendJson(200, j);
}

void handleScan() {
    touch();
    if (refusedInKeySetup()) return;
    // On the cockpit's own network the LED link is running and may scan for
    // WLED itself: one scan at a time.
    if (g_hotspot) AmbientLink::pause();
    int n = WiFi.scanNetworks(false, false, false, 120);
    if (g_hotspot) AmbientLink::resume(true);
    // Strongest first, each name once (a mesh shows up several times).
    int order[24];
    int count = 0;
    for (int i = 0; i < n && count < 24; i++) {
        if (WiFi.SSID(i).isEmpty()) continue;
        bool dup = false;
        for (int k = 0; k < count && !dup; k++) dup = WiFi.SSID(order[k]) == WiFi.SSID(i);
        if (dup) continue;
        order[count++] = i;
    }
    for (int a = 0; a < count; a++)
        for (int b = a + 1; b < count; b++)
            if (WiFi.RSSI(order[b]) > WiFi.RSSI(order[a])) std::swap(order[a], order[b]);
    String j = "[";
    for (int k = 0; k < count; k++) {
        int i = order[k];
        if (k) j += ",";
        j += "{\"ssid\":" + jsonString(WiFi.SSID(i).c_str()) + ",\"rssi\":" + String(WiFi.RSSI(i)) +
             ",\"secure\":" + String(WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? "false" : "true") + "}";
    }
    j += "]";
    WiFi.scanDelete();
    sendJson(200, j);
}

void handleWifi() {
    touch();
    if (refusedInKeySetup()) return;
    String ssid = g_server.arg("ssid");
    String pass = g_server.arg("password");
    if (ssid.isEmpty() || ssid.length() > 32) return sendError(400, "The network name must be 1 to 32 characters.");
    if (pass.length() > 0 && (pass.length() < 8 || pass.length() > 63))
        return sendError(400, "A Wi-Fi password is 8 to 63 characters (or none, for an open network).");
    copy(g_ssid, sizeof(g_ssid), ssid.c_str());
    copy(g_pass, sizeof(g_pass), pass.c_str());
    Preferences p;
    p.begin(kNs, false);
    p.putString("ssid", g_ssid);
    p.putString("pass", g_pass);
    p.end();
    Serial.printf("[maint] network saved: \"%s\"\n", g_ssid);
    sendOk();
    g_requests |= kRejoin; // after the answer is out
}

void handleHotspotPassword() {
    touch();
    String pass = g_server.arg("password");
    if (pass.length() < 8 || pass.length() > 63) return sendError(400, "The password must be 8 to 63 characters.");
    copy(g_apPass, sizeof(g_apPass), pass.c_str());
    Preferences p;
    p.begin(kNs, false);
    p.putString("ap_pass", g_apPass);
    p.end();
    sendOk(); // used the next time the access point opens: this one stays as it is
}

void handleCheck() {
    touch();
    if (refusedInKeySetup()) return;
    if (g_hotspot) return sendError(409, "Not on the internet: the cockpit is on its own network.");
    g_requests |= kCheck;
    sendOk();
}

// WLED's network: its name, and its password unless left empty (kept).
void handleWledNetwork() {
    touch();
    String ssid = g_server.arg("ssid");
    String pass = g_server.arg("password");
    ssid.trim();
    if (ssid.isEmpty() || ssid.length() > 32) return sendError(400, "WLED's network name must be 1 to 32 characters.");
    if (!pass.isEmpty() && (pass.length() < 8 || pass.length() > 63))
        return sendError(400, "A WLED network password is 8 to 63 characters.");
    Preferences p;
    p.begin(kNs, false);
    if (ssid != g_wledSsid) {
        copy(g_wledSsid, sizeof(g_wledSsid), ssid.c_str());
        p.putString("wled_ssid", g_wledSsid);
        AmbientLink::setSsid(g_wledSsid);
        // Maybe another WLED altogether: what the last one said is void.
        g_wledVer[0] = g_wledTry[0] = g_wledError[0] = '\0';
        g_wledAsked = false;
        p.remove("wled_ver");
        p.remove("wled_try");
    }
    if (!pass.isEmpty()) {
        copy(g_wledPass, sizeof(g_wledPass), pass.c_str());
        p.putString("wled_pass", g_wledPass);
    }
    p.end();
    Serial.printf("[maint] WLED's network: \"%s\"\n", g_wledSsid);
    sendOk();
}

void handleSyncLeds() {
    touch();
    if (refusedInKeySetup()) return;
    if (AmbientLink::channel() <= 0) return sendError(409, "WLED has not been seen since the cockpit started: is it on?");
    g_requests |= kSyncLeds;
    sendOk();
}

// --- profiles --------------------------------------------------------------------

void handleProfiles() {
    touch();
    Profiles::List list = Profiles::list();
    String j = "{\"max\":" + String(Profiles::kMax) + ",\"active\":" + String(list.active) + ",\"profiles\":[";
    for (int i = 0; i < list.count; i++) {
        const Profiles::Profile &p = list.items[i];
        if (i) j += ",";
        j += "{\"name\":" + jsonString(p.name) + ",\"screen\":" + String(p.screen) + ",\"scene\":" + jsonString(p.scene) + "}";
    }
    j += "],\"screens\":[";
    for (int i = 0; i < Profiles::kScreenCount; i++) {
        if (i) j += ",";
        j += jsonString(Profiles::kScreenNames[i]);
    }
    j += "],\"scenes\":[";
    for (int i = 0; i < AmbientScenes::kCount; i++) {
        const AmbientScenes::Scene &sc = AmbientScenes::kScenes[i];
        char colors[24];
        snprintf(colors, sizeof(colors), "\"#%06X\",\"#%06X\"", static_cast<unsigned>(sc.color1),
                 static_cast<unsigned>(sc.color2));
        if (i) j += ",";
        j += "{\"id\":" + jsonString(sc.id) + ",\"name\":" + jsonString(sc.name) + ",\"colors\":[" + colors + "]}";
    }
    j += "]}";
    sendJson(200, j);
}

int argInt(const char *name, int fallback) {
    String v = g_server.arg(name);
    return v.isEmpty() ? fallback : v.toInt();
}

void handleProfileSave() {
    touch();
    const char *err = Profiles::save(argInt("index", -1), g_server.arg("name").c_str(), argInt("screen", -1),
                                     g_server.arg("scene").c_str());
    if (err) return sendError(400, err);
    sendOk();
}

void handleProfileDelete() {
    touch();
    const char *err = Profiles::remove(argInt("index", -1));
    if (err) return sendError(400, err);
    sendOk();
}

void handleExit() {
    touch();
    sendOk();
    g_stopReq = true;
}

void handleUploadDone() {
    touch();
    if (!g_uploadOk) return sendError(400, g_uploadError ? g_uploadError : "The upload did not complete.");
    sendOk();
    g_requests |= kRestart;
}

// The image must be an app, not merged-flash.bin (bootloader + partition
// table + app, which also starts with 0xE9): an app has its description
// right after the image header and the first segment's header.
bool looksLikeApp(const uint8_t *buf, size_t len) {
    constexpr size_t kDescOffset = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t);
    if (len < kDescOffset + 4 || buf[0] != ESP_IMAGE_HEADER_MAGIC) return false;
    uint32_t magic;
    memcpy(&magic, buf + kDescOffset, sizeof(magic));
    return magic == ESP_APP_DESC_MAGIC_WORD;
}

void handleUpload() {
    HTTPUpload &u = g_server.upload();
    touch();
    switch (u.status) {
    case UPLOAD_FILE_START:
        g_uploadOk = false;
        g_uploadError = nullptr;
        g_uploadTotal = g_server.clientContentLength();
        if (!trusted()) {
            g_uploadError = kNotFromThePage;
            break;
        }
        setProgress(0);
        setPhase(Phase::Uploading);
        Serial.printf("[maint] upload: %s, %d bytes\n", u.filename.c_str(), g_uploadTotal);
        if (keySetup()) {
            g_uploadError = "Not while the key is being set up: close that first.";
            break;
        }
        if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) g_uploadError = "No room for the new build.";
        break;
    case UPLOAD_FILE_WRITE:
        if (g_uploadError) break;
        if (u.totalSize == 0 && !looksLikeApp(u.buf, u.currentSize)) {
            g_uploadError = "That is not a firmware.bin (merged-flash.bin is for the cable only).";
            Update.abort();
            break;
        }
        if (Update.write(u.buf, u.currentSize) != u.currentSize) {
            g_uploadError = "Writing the new build failed.";
            Update.abort();
            break;
        }
        if (g_uploadTotal > 0) setProgress(static_cast<int>((u.totalSize + u.currentSize) * 100LL / g_uploadTotal));
        break;
    case UPLOAD_FILE_END:
        if (g_uploadError) break;
        if (Update.end(true)) {
            g_uploadOk = true;
        } else {
            g_uploadError = "The file is damaged or not a build for this board.";
        }
        break;
    case UPLOAD_FILE_ABORTED:
        Update.abort();
        g_uploadError = "The upload was interrupted.";
        break;
    }
    if (g_uploadError && u.status != UPLOAD_FILE_START) {
        // Back to where the page was; the page shows the error.
        setPhase(g_hotspot ? Phase::Hotspot : Phase::Online);
        setNote(Note::UpdateFailed);
    }
}

void toThePage() {
    g_server.sendHeader("Location", "http://192.168.4.1/");
    g_server.send(302, "text/plain", "");
}

void handlePage() {
    touch();
    // Opened under some other name, the page could show but not do anything.
    if (g_hotspot && !byAddress()) return toThePage();
    g_server.sendHeader("Content-Encoding", "gzip");
    g_server.sendHeader("Cache-Control", "no-store");
    g_server.send_P(200, "text/html", reinterpret_cast<const char *>(WebPage::kGz), WebPage::kGzLen);
}

// Captive portal: on the cockpit's own network every name resolves here
// (DNSServer), and every unknown path -- the phone's "is there internet?"
// probe among them -- is sent to the page, which the phone then opens.
void handleNotFound() {
    if (g_hotspot) {
        toThePage();
    } else {
        g_server.send(404, "text/plain", "not found");
    }
}

void setupRoutes() {
    g_server.on("/", HTTP_GET, handlePage);
    g_server.on("/api/status", HTTP_GET, handleStatus);
    g_server.on("/api/scan", HTTP_GET, handleScan);
    onPost("/api/wifi", handleWifi);
    onPost("/api/hotspot", handleHotspotPassword);
    onPost("/api/check", handleCheck);
    onPost("/api/exit", handleExit);
    g_server.on("/api/update", HTTP_POST, handleUploadDone, handleUpload);
    onPost("/api/leds/network", handleWledNetwork);
    onPost("/api/leds/sync", handleSyncLeds);
    g_server.on("/api/profiles", HTTP_GET, handleProfiles);
    onPost("/api/profile", handleProfileSave);
    onPost("/api/profile/delete", handleProfileDelete);
    static const char *kHeaders[] = {"X-Cockpit"};
    g_server.collectHeaders(kHeaders, 1);
    KeylessWeb::setupRoutes(g_server, {touch, trusted, [] { return g_hotspot; }, [] { return g_ssid[0] != '\0'; },
                                       [] { return !g_onTrial; }, [] { g_stopReq = true; }});
    g_server.onNotFound(handleNotFound);
}

// --- GitHub ----------------------------------------------------------------

struct Remote {
    char sha[16] = {};
    int run = 0;
};

char g_body[512];
int g_bodyLen = 0;

esp_err_t onHttpEvent(esp_http_client_event_t *e) {
    if (e->event_id == HTTP_EVENT_ON_CONNECTED || e->event_id == HTTP_EVENT_REDIRECT) {
        g_bodyLen = 0; // only the last hop's body counts
    } else if (e->event_id == HTTP_EVENT_ON_DATA) {
        int n = e->data_len;
        if (g_bodyLen + n > static_cast<int>(sizeof(g_body)) - 1) n = sizeof(g_body) - 1 - g_bodyLen;
        if (n > 0) {
            memcpy(g_body + g_bodyLen, e->data, n);
            g_bodyLen += n;
        }
    }
    return ESP_OK;
}

esp_http_client_config_t httpConfig(const char *url) {
    esp_http_client_config_t c = {};
    c.url = url;
    c.crt_bundle_attach = esp_crt_bundle_attach;
    c.timeout_ms = 15000;
    c.buffer_size = 4096;    // GitHub's redirect to its asset store has a very long Location
    c.buffer_size_tx = 2048; // ... which then goes out as the next request line
    c.keep_alive_enable = true;
    return c;
}

// version.json, written by the build workflow next to firmware.bin:
//   {"sha":"a1b2c3d","run":57,...}
void logHeap(const char *when) {
    // TLS takes its buffers (~40 KB) from internal RAM in this build of the
    // core (CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC): if a check fails, this says
    // whether memory was why.
    Serial.printf("[maint] %s: internal heap free %u, largest block %u\n", when,
                  static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                  static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
}

bool fetchRemote(Remote &r) {
    logHeap("asking GitHub");
    char url[192];
    snprintf(url, sizeof(url), "https://github.com/%s/releases/download/%s/version.json", OTA_REPO, OTA_RELEASE_TAG);
    esp_http_client_config_t c = httpConfig(url);
    c.event_handler = onHttpEvent;
    g_bodyLen = 0;
    esp_http_client_handle_t h = esp_http_client_init(&c);
    esp_err_t err = esp_http_client_perform(h);
    int code = esp_http_client_get_status_code(h);
    esp_http_client_cleanup(h);
    g_body[g_bodyLen] = '\0';
    if (err != ESP_OK || code != 200) {
        Serial.printf("[maint] version.json: %s, HTTP %d\n", esp_err_to_name(err), code);
        return false;
    }
    const char *sha = strstr(g_body, "\"sha\"");
    const char *run = strstr(g_body, "\"run\"");
    if (!sha) return false;
    sha = strchr(sha + 5, '"');
    if (!sha) return false;
    sha++;
    const char *end = strchr(sha, '"');
    if (!end || end - sha < 7 || end - sha >= static_cast<int>(sizeof(r.sha))) return false;
    memcpy(r.sha, sha, end - sha);
    r.sha[end - sha] = '\0';
    if (run) {
        const char *colon = strchr(run, ':');
        if (colon) r.run = atoi(colon + 1);
    }
    return true;
}

// Downloads firmware.bin into the other app slot, serving the page between
// chunks so it can show the progress. True if it is written and set to boot.
bool download() {
    char url[192];
    snprintf(url, sizeof(url), "https://github.com/%s/releases/download/%s/firmware.bin", OTA_REPO, OTA_RELEASE_TAG);
    esp_http_client_config_t http = httpConfig(url);
    esp_https_ota_config_t cfg = {};
    cfg.http_config = &http;

    esp_https_ota_handle_t h = nullptr;
    esp_err_t err = esp_https_ota_begin(&cfg, &h);
    if (err != ESP_OK) {
        Serial.printf("[maint] download: %s\n", esp_err_to_name(err));
        return false;
    }
    int total = esp_https_ota_get_image_size(h);
    while ((err = esp_https_ota_perform(h)) == ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
        if (stopping()) {
            esp_https_ota_abort(h);
            Serial.println("[maint] download aborted");
            return false;
        }
        if (total > 0) setProgress(static_cast<int>(esp_https_ota_get_image_len_read(h) * 100LL / total));
        serve();
    }
    if (err != ESP_OK || !esp_https_ota_is_complete_data_received(h)) {
        Serial.printf("[maint] download: %s\n", esp_err_to_name(err));
        esp_https_ota_abort(h);
        return false;
    }
    err = esp_https_ota_finish(h);
    if (err != ESP_OK) {
        Serial.printf("[maint] download: %s\n", esp_err_to_name(err));
        return false;
    }
    setProgress(100);
    return true;
}

void formatBuild(char *dst, size_t n, const char *sha, int run) {
    if (run > 0) {
        snprintf(dst, n, "#%d %s", run, sha);
    } else {
        snprintf(dst, n, "%s", sha);
    }
}

// Joined: is there a newer build? If so it is installed and the board
// restarts into it, and this does not return. True if there is nothing (more)
// to install, false if GitHub could not be asked or the update failed.
bool checkForUpdate() {
    setPhase(Phase::Checking);
    Remote r;
    if (!fetchRemote(r)) {
        setNote(Note::CheckFailed);
        return false;
    }
    Serial.printf("[maint] latest build: %s (run %d), this one: %s\n", r.sha, r.run, BuildInfo::kSha);
    if (strcmp(r.sha, BuildInfo::kSha) == 0) {
        setNote(Note::UpToDate);
        return true;
    }
    if (strcmp(r.sha, g_badSha) == 0) {
        setNote(Note::RolledBack); // it was tried, and did not start
        return true;
    }
    edit([&](Status &s) {
        formatBuild(s.newBuild, sizeof(s.newBuild), r.sha, r.run);
        s.progressPct = 0;
        s.phase = Phase::Downloading;
    });
    if (download()) restartInto(r.sha);
    if (!stopping()) setNote(Note::UpdateFailed);
    return false;
}

// --- WLED --------------------------------------------------------------------------

// Posts one file to WLED as a browser's form does. Returns the HTTP status,
// kNotSent if the file did not get through, kNoAnswer if it did but WLED said
// nothing.
constexpr int kNotSent = -1;
constexpr int kNoAnswer = 0;

int postToWled(const char *path, const char *field, const char *name, const char *mime, const uint8_t *data, int len,
               int timeoutMs, void (*progress)(int pct) = nullptr) {
    static const char kBoundary[] = "----YarisCockpit";
    char head[192], tail[48], url[48], type[64];
    int headLen = snprintf(head, sizeof(head),
                           "--%s\r\nContent-Disposition: form-data; name=\"%s\"; filename=\"%s\"\r\n"
                           "Content-Type: %s\r\n\r\n",
                           kBoundary, field, name, mime);
    int tailLen = snprintf(tail, sizeof(tail), "\r\n--%s--\r\n", kBoundary);
    snprintf(url, sizeof(url), "http://%s%s", WiFi.gatewayIP().toString().c_str(), path);
    snprintf(type, sizeof(type), "multipart/form-data; boundary=%s", kBoundary);

    esp_http_client_config_t c = {};
    c.url = url;
    c.method = HTTP_METHOD_POST;
    c.timeout_ms = timeoutMs;
    esp_http_client_handle_t h = esp_http_client_init(&c);
    esp_http_client_set_header(h, "Content-Type", type);
    auto writeAll = [&](const char *p, int n) {
        while (n > 0) {
            int w = esp_http_client_write(h, p, n);
            if (w <= 0) return false;
            p += w;
            n -= w;
        }
        return true;
    };
    auto writeData = [&] {
        constexpr int kChunk = 4096;
        for (int at = 0; at < len; at += kChunk) {
            if (!writeAll(reinterpret_cast<const char *>(data) + at, len - at < kChunk ? len - at : kChunk)) return false;
            if (progress) progress(static_cast<int>(at * 100LL / len));
        }
        return true;
    };
    int code = kNotSent;
    if (esp_http_client_open(h, headLen + len + tailLen) == ESP_OK && writeAll(head, headLen) && writeData() &&
        writeAll(tail, tailLen)) {
        code = kNoAnswer;
    }
    // Asked for even if the file did not get through: WLED may have said why
    // and closed the connection on the rest.
    if (esp_http_client_fetch_headers(h) >= 0 && esp_http_client_get_status_code(h) > 0) {
        code = esp_http_client_get_status_code(h);
    }
    esp_http_client_close(h);
    esp_http_client_cleanup(h);
    Serial.printf("[maint] %s to WLED: HTTP %d\n", name, code);
    return code;
}

// One file to WLED's /upload, the way its file editor sends it. nullptr if
// WLED took it, else why not, for the page.
const char *sendToWled(const char *name, const char *data) {
    int code = postToWled("/upload", "data", name, "application/json", reinterpret_cast<const uint8_t *>(data),
                          static_cast<int>(strlen(data)), 8000);
    switch (code) {
    case 200: return nullptr;
    case 401: return "WLED asks for its settings PIN: remove the PIN in WLED (Config, Security) and send again.";
    case 403: return "WLED refused the files.";
    case kNotSent:
    case kNoAnswer: return "WLED did not answer.";
    default: return "WLED did not take the files.";
    }
}

// The beginning of WLED's /json/info: its version and build.
bool readWledInfo(WledVersion::Info &info) {
    char url[48], body[768];
    snprintf(url, sizeof(url), "http://%s/json/info", WiFi.gatewayIP().toString().c_str());
    for (int attempt = 0; attempt < 3; attempt++) { // WLED answers 503 while it is busy with another request
        if (attempt) vTaskDelay(pdMS_TO_TICKS(500));
        esp_http_client_config_t c = {};
        c.url = url;
        c.timeout_ms = 5000;
        esp_http_client_handle_t h = esp_http_client_init(&c);
        int got = 0;
        if (esp_http_client_open(h, 0) == ESP_OK && esp_http_client_fetch_headers(h) >= 0 &&
            esp_http_client_get_status_code(h) == 200) {
            got = esp_http_client_read_response(h, body, sizeof(body) - 1);
        }
        esp_http_client_close(h);
        esp_http_client_cleanup(h);
        body[got > 0 ? got : 0] = '\0';
        if (WledVersion::parse(body, info)) return true;
    }
    return false;
}

// Joins WLED's access point on the station side (on channel `ch`, 0: any) and
// asks WLED for its version while there. nullptr once joined, whatever came of
// the question (g_wled is empty if it was not answered); else why not.
const char *joinWled(int ch) {
    g_wledAsked = true;
    g_wled = WledVersion::Info{};
    g_wledError[0] = '\0';

    WiFi.persistent(false);
    WiFi.setAutoReconnect(false);
    if (!g_hotspot) WiFi.mode(WIFI_STA);
    WiFi.begin(g_wledSsid, g_wledPass[0] ? g_wledPass : nullptr, ch);
    uint32_t start = millis();
    while (WiFi.status() != WL_CONNECTED) {
        const char *err = nullptr;
        if (stopping()) err = "Maintenance closed first.";
        else if (millis() - start >= MAINT_WLED_JOIN_TIMEOUT_MS)
            err = "Could not join WLED's network: check its name and password below.";
        if (err) {
            copy(g_wledError, sizeof(g_wledError), err);
            return err;
        }
        serve();
        vTaskDelay(pdMS_TO_TICKS(50));
    }

    if (!readWledInfo(g_wled)) {
        copy(g_wledError, sizeof(g_wledError), "WLED did not say which version it runs.");
        return nullptr;
    }
    Serial.printf("[maint] WLED is on %s (%s)\n", g_wled.version, g_wled.release);
    Preferences p;
    p.begin(kNs, false);
    if (strcmp(g_wledVer, g_wled.version) != 0) {
        copy(g_wledVer, sizeof(g_wledVer), g_wled.version);
        p.putString("wled_ver", g_wledVer);
    }
    if (g_wledTry[0] && WledVersion::compare(g_wledVer, g_wledTry) >= 0) { // it took
        g_wledTry[0] = '\0';
        p.remove("wled_try");
    }
    p.end();
    return nullptr;
}

void leaveWled() { WiFi.disconnect(false, true); }

// Joins WLED's access point (with the cockpit's own one up, on the same
// channel: it was opened there), sends both files, leaves.
void syncLeds() {
    g_ledState = LedState::Syncing;
    g_ledError[0] = '\0';
    setPhase(Phase::SyncingLeds);
    Serial.printf("[maint] sending the scenes (%s) to WLED\n", AmbientWledFiles::kHash);

    const char *err = nullptr;
    int ch = AmbientLink::channel();
    if (ch <= 0) err = "WLED has not been seen since the cockpit started: is it on?";
    if (!err) err = joinWled(ch);
    if (!err) err = sendToWled("/presets.json", AmbientWledFiles::kPresets);
    if (!err) err = sendToWled("/remote.json", AmbientWledFiles::kRemote);
    leaveWled();

    if (err) {
        g_ledState = LedState::Failed;
        copy(g_ledError, sizeof(g_ledError), err);
        setNote(Note::LedSyncFailed);
        Serial.printf("[maint] WLED not synced: %s\n", err);
        return;
    }
    g_ledState = LedState::Synced;
    copy(g_wledHash, sizeof(g_wledHash), AmbientWledFiles::kHash);
    Preferences p;
    p.begin(kNs, false);
    p.putString("wled_hash", g_wledHash);
    p.end();
    setNote(Note::LedsSynced);
    Serial.println("[maint] WLED has the scenes");
}

// WLED's new version, from its GitHub release into RAM (PSRAM), checked against
// the file scripts/pin_wled.py saw. nullptr if it could not be had; the caller
// frees it.
uint8_t *downloadWled(const AmbientWledFirmware::Build &build) {
    logHeap("downloading WLED");
    int size = static_cast<int>(build.size);
    uint8_t *image = static_cast<uint8_t *>(ps_malloc(build.size));
    if (!image) {
        Serial.println("[maint] WLED download: no memory");
        return nullptr;
    }
    char url[192];
    snprintf(url, sizeof(url), "https://github.com/%s/releases/download/v%s/WLED_%s_%s.bin", AmbientWledFirmware::kRepo,
             AmbientWledFirmware::kVersion, AmbientWledFirmware::kVersion, build.release);
    esp_http_client_config_t c = httpConfig(url);
    esp_http_client_handle_t h = esp_http_client_init(&c);

    // GitHub redirects to its asset store: followed by hand, as esp_https_ota does.
    esp_err_t err = ESP_FAIL;
    int code = 0;
    for (int hop = 0; hop < 5; hop++) {
        err = esp_http_client_open(h, 0);
        if (err != ESP_OK) break;
        if (esp_http_client_fetch_headers(h) < 0) {
            err = ESP_FAIL;
            break;
        }
        code = esp_http_client_get_status_code(h);
        if (code != 301 && code != 302 && code != 303 && code != 307 && code != 308) break;
        err = esp_http_client_set_redirection(h);
        if (err != ESP_OK) break;
        char rest[128];
        while (esp_http_client_read(h, rest, sizeof(rest)) > 0) {}
    }

    int got = 0;
    if (err == ESP_OK && code == 200) {
        while (got < size && !stopping()) {
            int n = esp_http_client_read(h, reinterpret_cast<char *>(image) + got, size - got < 4096 ? size - got : 4096);
            if (n <= 0) break;
            got += n;
            setProgress(static_cast<int>(got * 50LL / size)); // the first half: the other is sending it on
        }
    }
    esp_http_client_close(h);
    esp_http_client_cleanup(h);

    uint8_t sha[32] = {};
    if (got == size) mbedtls_sha256(image, build.size, sha, 0);
    if (got != size || memcmp(sha, build.sha256, sizeof(sha)) != 0) {
        Serial.printf("[maint] WLED download: %s, HTTP %d, %d of %d bytes%s\n", esp_err_to_name(err), code, got, size,
                      got == size ? ", not the expected file" : "");
        free(image);
        return nullptr;
    }
    return image;
}

// Sent: WLED restarts into its new version. Waits until it says so (nullptr),
// or gives up and says how it was left.
const char *awaitWled() {
    setProgress(100);
    uint32_t start = millis();
    bool seen = false; // it answered, still on the old version
    do {
        leaveWled();
        for (int i = 0; i < 50 && !stopping(); i++) vTaskDelay(pdMS_TO_TICKS(100)); // booting, or about to
        if (stopping()) return "Maintenance closed before WLED came back: open it again to see how it went.";
        if (joinWled(0)) continue; // on any channel: it may come back on another
        if (g_wled.version[0]) {
            if (wledCurrent()) return nullptr;
            seen = true;
        }
    } while (millis() - start < MAINT_WLED_RESTART_TIMEOUT_MS);
    return seen ? "WLED took the new version but is still on the old one."
                : "WLED has not come back after the update. Give it a minute, then turn it off and on again.";
}

bool join(); // the saved network, below

// The WLED side of an update check, with the saved network joined. False if
// that network could not be joined again after leaving it for WLED's.
bool updateWled() {
    if (!g_wledAsked || wledCurrent()) return true;
    const AmbientWledFirmware::Build *build = nullptr;
    if (!g_wledError[0]) build = WledVersion::updateFor(g_wled, g_wledError, sizeof(g_wledError));
    if (build && strcmp(g_wledTry, AmbientWledFirmware::kVersion) == 0) {
        snprintf(g_wledError, sizeof(g_wledError),
                 "WLED was given %s and went back to %s by itself: not tried again. Update it from its own page or by cable.",
                 g_wledTry, g_wled.version);
        build = nullptr;
    }
    if (!build) {
        Serial.printf("[maint] WLED not updated: %s\n", g_wledError);
        setNote(Note::WledNotUpdated);
        return true;
    }

    Serial.printf("[maint] updating WLED: %s -> %s (%s)\n", g_wled.version, AmbientWledFirmware::kVersion, build->release);
    edit([&](Status &s) {
        snprintf(s.newBuild, sizeof(s.newBuild), "%s  \xE2\x86\x92  %s", g_wled.version, AmbientWledFirmware::kVersion);
        s.progressPct = 0;
        s.phase = Phase::UpdatingWled;
    });
    uint8_t *image = downloadWled(*build);
    if (!image) {
        if (stopping()) return true;
        copy(g_wledError, sizeof(g_wledError), "WLED's new version could not be downloaded: nothing changed.");
        setNote(Note::WledNotUpdated);
        return true;
    }

    // From here WLED is seen through: closing maintenance does not cut the
    // sending short, only the wait for WLED's restart.
    WiFi.disconnect(false, true);
    vTaskDelay(pdMS_TO_TICKS(200));
    const char *err = joinWled(AmbientLink::channel());
    if (!err && !g_wled.version[0]) err = "WLED stopped answering before the update: nothing changed.";
    if (!err) {
        char name[64];
        snprintf(name, sizeof(name), "WLED_%s_%s.bin", AmbientWledFirmware::kVersion, build->release);
        int code = postToWled("/update", "update", name, "application/octet-stream", image, static_cast<int>(build->size),
                              20000, [](int pct) { setProgress(50 + pct / 2); });
        if (code == 200) {
            copy(g_wledTry, sizeof(g_wledTry), AmbientWledFirmware::kVersion);
            Preferences p;
            p.begin(kNs, false);
            p.putString("wled_try", g_wledTry);
            p.end();
        }
        switch (code) {
        case 200:
        case kNoAnswer: // it may have restarted before its answer was out: its version tells
            err = awaitWled();
            // It booted into its welcome and the default scene, at its own brightness.
            AmbientControl::wledRestarted();
            break;
        case 401:
            err = "WLED does not take updates: remove its settings PIN and its OTA lock (Config, Security & Updates).";
            break;
        case kNotSent:
            err = "The connection to WLED broke off half way: it stays on the version it had. If it keeps happening, "
                  "check that WLED has no settings PIN and no OTA lock (Config, Security & Updates).";
            break;
        default: err = "WLED refused the new version."; break;
        }
    }
    free(image);
    leaveWled();
    if (stopping()) return true;

    // join() says so on the screen, and leaves the note alone.
    if (err) {
        copy(g_wledError, sizeof(g_wledError), err);
        Serial.printf("[maint] WLED not updated: %s\n", err);
    }
    setNote(err ? Note::WledNotUpdated : Note::WledUpdated);
    return join();
}

// --- network -----------------------------------------------------------------

bool join() {
    edit([&](Status &s) {
        s.phase = Phase::Connecting;
        copy(s.network, sizeof(s.network), g_ssid);
        s.address[0] = '\0';
    });
    WiFi.persistent(false); // the settings live in our own namespace, not the driver's
    WiFi.setAutoReconnect(false);
    WiFi.mode(WIFI_STA);
    WiFi.begin(g_ssid, g_pass[0] ? g_pass : nullptr);
    uint32_t start = millis();
    while (WiFi.status() != WL_CONNECTED) {
        if (stopping() || millis() - start >= MAINT_JOIN_TIMEOUT_MS) {
            WiFi.disconnect(false, true);
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    edit([&](Status &s) { copy(s.address, sizeof(s.address), WiFi.localIP().toString().c_str()); });
    Serial.printf("[maint] joined \"%s\": %s\n", g_ssid, WiFi.localIP().toString().c_str());
    return true;
}

void openHotspot() {
    if (!g_apPass[0]) makeApPassword();
    // On WLED's channel if it is known, so the LEDs go on listening.
    int ch = AmbientLink::channel();
    if (ch <= 0) ch = 1;
    WiFi.mode(WIFI_AP_STA);
    WiFi.softAP(MAINT_AP_SSID, g_apPass, ch);
    g_dns.setErrorReplyCode(DNSReplyCode::NoError);
    g_dns.start(53, "*", WiFi.softAPIP());
    g_hotspot = true;
    AmbientLink::resume(true);
    edit([&](Status &s) {
        copy(s.network, sizeof(s.network), MAINT_AP_SSID);
        copy(s.password, sizeof(s.password), g_apPass);
        copy(s.address, sizeof(s.address), WiFi.softAPIP().toString().c_str());
    });
    Serial.printf("[maint] own network \"%s\" on channel %d\n", MAINT_AP_SSID, ch);
}

void closeNetwork() {
    if (g_serving) {
        g_server.stop();
        g_serving = false;
    }
    if (g_hotspot) {
        AmbientLink::pause(); // it was let back on, on the AP's channel
        g_dns.stop();
        WiFi.softAPdisconnect(true);
        g_hotspot = false;
    }
    WiFi.disconnect(false, true);
    WiFi.mode(WIFI_STA);
}

// The whole of a session with the key's guided procedure in it: join the saved
// network, start Bluetooth, serve until closed. Nothing else: see maintenance.h.
// Always false: there is no starting over.
bool keySession() {
    // The phone may have gone looking for another network meanwhile: it is given time.
    const uint32_t start = millis();
    while (!join()) {
        if (stopping()) return false;
        if (millis() - start >= MAINT_KEY_JOIN_TIMEOUT_MS) {
            Serial.println("[maint] key setup: the saved network is not there");
            closeNetwork();
            Restart::into(Restart::For::Maintenance); // which has other ways to be reached
        }
    }
    confirmBuild();
    setNote(Note::KeySetup);
    setPhase(Phase::Online);
    g_server.begin();
    g_serving = true;
    KeylessService::startSetup();
    touch();
    uint32_t tryMs = millis();
    bool online = true;
    while (!stopping()) {
        serve();
        const uint32_t now = millis();
        if (WiFi.status() == WL_CONNECTED) {
            tryMs = now;
            if (!online) { // maybe under another address: the code on the screen is the way back
                online = true;
                edit([&](Status &s) {
                    copy(s.address, sizeof(s.address), WiFi.localIP().toString().c_str());
                    s.phase = Phase::Online;
                });
            }
        } else if (now - tryMs >= MAINT_KEY_REJOIN_MS && !KeylessService::recording()) {
            // The phone, out for a walk with the key, has lost it. Not while the
            // key is being measured: looking for the network takes the antenna away.
            tryMs = now;
            online = false;
            setPhase(Phase::Connecting);
            WiFi.disconnect();
            WiFi.begin(g_ssid, g_pass[0] ? g_pass : nullptr);
        }
        if (KeylessService::recording()) touch();
        if (millis() - g_lastActivityMs >= MAINT_IDLE_CLOSE_MS) {
            Serial.println("[maint] idle: closing");
            g_stopReq = true;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    return false;
}

// One pass: join or open the hotspot, check, serve until closed. True to start
// over: a new network saved, WLED to be asked for its version, or the saved
// network lost on the way back from it.
bool session() {
    edit([&](Status &s) {
        s = Status{};
        s.phase = Phase::Connecting; // with no network named: just starting up
    });
    // Back from an update that brought other scenes: first those, while the
    // radio is free. Otherwise (and after a failure) only from the page.
    g_wledAsked = false;
    g_wledError[0] = '\0';
    if (keySetup()) return keySession();
    if (g_firstSession && g_reopen && !ledsInSync() && AmbientLink::channel() > 0) syncLeds();
    if (stopping()) return false;
    // Is WLED due an update as well? Not known to be on the right version, it
    // is asked now: its network and the saved one cannot be joined together.
    if (g_ssid[0] && !g_wledAsked && !wledCurrent() && AmbientLink::channel() > 0) {
        setPhase(Phase::CheckingWled);
        joinWled(AmbientLink::channel());
        leaveWled();
    }
    if (stopping()) return false;
    bool joined = g_ssid[0] && join();
    if (stopping()) return false;

    bool settled = true; // the cockpit itself has nothing to install
    if (joined) {
        if (g_firstSession && g_reopen) {
            // Back from a restart into a new build: that was the job.
            setNote(g_rolledBack ? Note::RolledBack : Note::Updated);
        } else {
            settled = checkForUpdate();
        }
        if (stopping()) return false;
    } else {
        openHotspot();
        if (g_firstSession && g_reopen) {
            setNote(g_rolledBack ? Note::RolledBack : Note::Updated);
        } else {
            setNote(g_ssid[0] ? Note::NetworkNotFound : Note::NoNetwork);
        }
        setPhase(Phase::Hotspot);
    }
    g_firstSession = false;

    // The network is up: whatever this build is, it can be updated again.
    confirmBuild();

    if (joined) {
        // Only now that this build is confirmed: a power cut while WLED is
        // being updated must not count against it.
        if (settled && !updateWled()) return true;
        if (stopping()) return false;
        setPhase(Phase::Online);
    }

    g_server.begin();
    g_serving = true;
    touch();
    for (;;) {
        serve();
        uint8_t req = g_requests.exchange(kNone);
        if (req & kRestart) restartInto(""); // does not return
        if (req & kRejoin) return true;
        if ((req & kCheck) && !g_hotspot) {
            // WLED due as well: start over, which asks it on the way back here.
            if (!wledCurrent() && AmbientLink::channel() > 0) return true;
            checkForUpdate();
            if (!stopping()) setPhase(Phase::Online);
        }
        if (req & kSyncLeds) {
            if (g_hotspot) {
                // The page stays: only the station side goes to WLED.
                AmbientLink::pause();
                syncLeds();
                AmbientLink::resume(true);
                if (!stopping()) setPhase(Phase::Hotspot);
            } else {
                // Off the saved network for a few seconds; the page waits.
                WiFi.disconnect(false, true);
                vTaskDelay(pdMS_TO_TICKS(200));
                syncLeds();
                if (stopping()) return false;
                if (!join()) return true; // start over: back on it, or on the cockpit's own
                setPhase(Phase::Online);
            }
        }
        if (stopping()) return false;
        if (millis() - g_lastActivityMs >= MAINT_IDLE_CLOSE_MS) {
            Serial.println("[maint] idle: closing");
            g_stopReq = true;
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

void maintTask(void *) {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        Serial.println("[maint] open");
        AmbientLink::pause();
        while (session()) {
            closeNetwork();
            vTaskDelay(pdMS_TO_TICKS(300)); // let the page show its answer first
        }
        if (keySetup()) {
            KeylessService::stop(Keyless::StopReason::SessionOver);
            const VehicleState car = CanDecoder::getSnapshot();
            // Bluetooth's memory and the LEDs come back with a restart. With
            // the car off that is the one into parking mode, which is next.
            if (car.powertrain_seen && millis() - car.powertrain_ms < PARKING_CAR_OFF_MS) Restart::into(Restart::For::Cockpit);
        }
        closeNetwork();
        AmbientLink::resume(false);
        setPhase(Phase::Off);
        g_running = false;
        Serial.println("[maint] closed");
    }
}

} // namespace

void begin() {
    g_lock = xSemaphoreCreateMutex();
    formatBuild(g_buildName, sizeof(g_buildName), BuildInfo::kSha, BuildInfo::kRun);
    Serial.printf("[maint] this build: %s\n", g_buildName);
    esp_ota_img_states_t state;
    g_onTrial = esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
                state == ESP_OTA_IMG_PENDING_VERIFY;

    loadSettings();
    Preferences p;
    p.begin(kNs, false);
    g_reopen = p.getUChar("reopen", 0) == 1;
    if (g_reopen) {
        p.putUChar("reopen", 0);
        char prev[17] = {}, tried[16] = {};
        p.getString("prev_part", prev, sizeof(prev));
        p.getString("ota_try", tried, sizeof(tried));
        // Booted from the slot it restarted from: the new build never took.
        g_rolledBack = strcmp(prev, esp_ota_get_running_partition()->label) == 0;
        if (g_rolledBack && tried[0]) {
            copy(g_badSha, sizeof(g_badSha), tried);
            p.putString("bad_sha", g_badSha);
        }
        Serial.printf("[maint] back from an update: %s\n", g_rolledBack ? "ROLLED BACK" : "new build running");
    }
    p.end();
    if (!g_apPass[0]) makeApPassword();

    setupRoutes();
    xTaskCreatePinnedToCore(maintTask, "maint", STACK_SIZE_MAINT, nullptr, TASK_PRIO_MAINT, &g_task, CORE_MAINT);
}

const char *buildName() { return g_buildName; }

const char *wledSsid() { return g_wledSsid; }

bool reopenAfterBoot() { return g_reopen || keySetup() || Restart::reason() == Restart::For::Maintenance; }

void start() {
    if (!g_task || g_running) return;
    if (keySetup() && KeylessService::setupStarted()) return; // over: the board is about to restart
    g_stopReq = false;
    g_requests = kNone;
    g_running = true;
    setPhase(Phase::Connecting); // at once, so the screen has something to show
    xTaskNotifyGive(g_task);
}

void stop() {
    if (g_running) g_stopReq = true;
}

bool active() { return g_running && !g_stopReq; }

Status status() {
    Status s;
    if (!g_lock) return s;
    xSemaphoreTake(g_lock, portMAX_DELAY);
    s = g_status;
    xSemaphoreGive(g_lock);
    return s;
}

void uiRunning() {
    // A build the board could not reopen maintenance in (the car moving) is
    // kept once its UI has run this long without a reset.
    if (!g_confirmed && millis() > 120000) confirmBuild();
}

bool mayRestart() { return !g_running && !g_onTrial; }

} // namespace Maintenance
