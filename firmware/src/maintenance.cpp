#include "maintenance.h"
#include "app_config.h"
#include "build_info.h"
#include "web_page.h"
#include "ambient_link.h"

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
constexpr const char *kNs = "maint";

char g_ssid[33] = {};
char g_pass[65] = {};
char g_apPass[65] = {};
char g_badSha[16] = {};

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

// Requests from the page, carried out by the task between two requests.
enum Request : uint8_t { kNone = 0, kRejoin = 1, kCheck = 2, kRestart = 4 };
std::atomic<uint8_t> g_requests{0};

char g_buildName[32] = {};

bool stopping() { return g_stopReq.load(); }
void touch() { g_lastActivityMs = millis(); }

// --- rollback --------------------------------------------------------------

void confirmBuild() {
    if (g_confirmed.exchange(true)) return;
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(running, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY) {
        esp_ota_mark_app_valid_cancel_rollback();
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
    }
    return "";
}

void sendJson(int code, const String &body) {
    g_server.sendHeader("Cache-Control", "no-store");
    g_server.send(code, "application/json", body);
}

void sendOk() { sendJson(200, "{\"ok\":true}"); }
void sendError(int code, const char *msg) { sendJson(code, String("{\"ok\":false,\"error\":") + jsonString(msg) + "}"); }

void handleStatus() {
    touch();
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
    j += ",\"rssi\":" + String(g_hotspot ? 0 : WiFi.RSSI());
    j += "}";
    sendJson(200, j);
}

void handleScan() {
    touch();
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
    if (g_hotspot) return sendError(409, "Not on the internet: the cockpit is on its own network.");
    g_requests |= kCheck;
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
        setProgress(0);
        setPhase(Phase::Uploading);
        Serial.printf("[maint] upload: %s, %d bytes\n", u.filename.c_str(), g_uploadTotal);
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

void handlePage() {
    touch();
    g_server.sendHeader("Content-Encoding", "gzip");
    g_server.sendHeader("Cache-Control", "no-store");
    g_server.send_P(200, "text/html", reinterpret_cast<const char *>(WebPage::kGz), WebPage::kGzLen);
}

// Captive portal: on the cockpit's own network every name resolves here
// (DNSServer), and every unknown path -- the phone's "is there internet?"
// probe among them -- is sent to the page, which the phone then opens.
void handleNotFound() {
    if (g_hotspot) {
        g_server.sendHeader("Location", "http://192.168.4.1/");
        g_server.send(302, "text/plain", "");
    } else {
        g_server.send(404, "text/plain", "not found");
    }
}

void setupRoutes() {
    g_server.on("/", HTTP_GET, handlePage);
    g_server.on("/api/status", HTTP_GET, handleStatus);
    g_server.on("/api/scan", HTTP_GET, handleScan);
    g_server.on("/api/wifi", HTTP_POST, handleWifi);
    g_server.on("/api/hotspot", HTTP_POST, handleHotspotPassword);
    g_server.on("/api/check", HTTP_POST, handleCheck);
    g_server.on("/api/exit", HTTP_POST, handleExit);
    g_server.on("/api/update", HTTP_POST, handleUploadDone, handleUpload);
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
// restarts into it, and this does not return.
void checkForUpdate() {
    setPhase(Phase::Checking);
    Remote r;
    if (!fetchRemote(r)) {
        setNote(Note::CheckFailed);
        return;
    }
    Serial.printf("[maint] latest build: %s (run %d), this one: %s\n", r.sha, r.run, BuildInfo::kSha);
    if (strcmp(r.sha, BuildInfo::kSha) == 0) {
        setNote(Note::UpToDate);
        return;
    }
    if (strcmp(r.sha, g_badSha) == 0) {
        setNote(Note::RolledBack); // it was tried, and did not start
        return;
    }
    edit([&](Status &s) {
        formatBuild(s.newBuild, sizeof(s.newBuild), r.sha, r.run);
        s.progressPct = 0;
        s.phase = Phase::Downloading;
    });
    if (download()) restartInto(r.sha);
    if (!stopping()) setNote(Note::UpdateFailed);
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

// One pass: join or open the hotspot, check, serve until closed. True if the
// page asked to start over (a new network saved).
bool session() {
    edit([&](Status &s) {
        s = Status{};
        s.phase = Phase::Connecting; // with no network named: just starting up
    });
    bool joined = g_ssid[0] && join();
    if (stopping()) return false;

    if (joined) {
        if (g_firstSession && g_reopen) {
            // Back from a restart into a new build: that was the job.
            setNote(g_rolledBack ? Note::RolledBack : Note::Updated);
        } else {
            checkForUpdate();
        }
        if (stopping()) return false;
        setPhase(Phase::Online);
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

    g_server.begin();
    g_serving = true;
    touch();
    for (;;) {
        serve();
        uint8_t req = g_requests.exchange(kNone);
        if (req & kRestart) restartInto(""); // does not return
        if (req & kRejoin) return true;
        if ((req & kCheck) && !g_hotspot) {
            checkForUpdate();
            if (!stopping()) setPhase(Phase::Online);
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

bool reopenAfterBoot() { return g_reopen; }

void start() {
    if (!g_task || g_running) return;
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

} // namespace Maintenance
