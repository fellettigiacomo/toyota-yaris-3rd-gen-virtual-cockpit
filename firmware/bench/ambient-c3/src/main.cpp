// Bench stand-in for the cockpit's ambient-LED control, on an ESP32-C3 Super
// Mini. Everything LED-related lives in lib/ambient and is shared with the
// cockpit; this file only maps inputs onto it.
//
// BOOT button (GPIO9):  short press -> next scene
//                       hold 0.6 s  -> toggle the simulated headlights
// Onboard LED (GPIO8):  on = WLED answering, slow blink = searching,
//                       fast blink = found but not answering
// Serial commands: type "help".

#include <Arduino.h>
#include <WiFi.h>

#include "ambient_control.h"
#include "ambient_link.h"
#include "ambient_scenes.h"

namespace {

constexpr const char *kWledSsid = "YARIS";

constexpr int kPinButton = 9; // BOOT, active low
constexpr int kPinLed = 8;    // onboard blue LED, active low

constexpr uint32_t kDebounceMs = 30;
constexpr uint32_t kLongPressMs = 600;

bool g_headlights = false;

// --- BOOT button: short on release, long while held ---
bool g_btnRaw = false, g_btnStable = false, g_longFired = false;
uint32_t g_btnChangedMs = 0, g_btnDownMs = 0;

void pollButton() {
    uint32_t now = millis();
    bool raw = digitalRead(kPinButton) == LOW;
    if (raw != g_btnRaw) {
        g_btnRaw = raw;
        g_btnChangedMs = now;
    }
    if (g_btnRaw != g_btnStable && now - g_btnChangedMs >= kDebounceMs) {
        g_btnStable = g_btnRaw;
        if (g_btnStable) {
            g_btnDownMs = now;
            g_longFired = false;
        } else if (!g_longFired) {
            AmbientControl::next();
            Serial.printf("[bench] next: %s\n", AmbientScenes::kScenes[AmbientControl::scene()].name);
        }
    }
    if (g_btnStable && !g_longFired && now - g_btnDownMs >= kLongPressMs) {
        g_longFired = true;
        g_headlights = !g_headlights;
        AmbientControl::setHeadlights(g_headlights);
        Serial.printf("[bench] headlights %s\n", g_headlights ? "ON" : "OFF");
    }
}

// --- status LED ---
void updateLed() {
    uint32_t now = millis();
    bool on = false;
    switch (AmbientLink::status()) {
    case AmbientLink::Status::Ok: on = true; break;
    case AmbientLink::Status::Searching: on = (now / 500) % 2; break;
    case AmbientLink::Status::NoAck: on = (now / 100) % 2; break;
    }
    digitalWrite(kPinLed, on ? LOW : HIGH);
}

// --- serial commands ---
void printStatus() {
    uint8_t mac[6];
    Serial.printf("[bench] link %s", AmbientLink::statusName(AmbientLink::status()));
    if (AmbientLink::peerMac(mac)) {
        Serial.printf(", WLED %02X:%02X:%02X:%02X:%02X:%02X ch %d", mac[0], mac[1], mac[2], mac[3], mac[4],
                      mac[5], AmbientLink::channel());
    }
    Serial.printf(" | this board %s\n", WiFi.macAddress().c_str());
    Serial.printf("[bench] scene %d %s | headlights %s | brightness %s\n", AmbientControl::scene(),
                  AmbientScenes::kScenes[AmbientControl::scene()].name, g_headlights ? "on" : "off",
                  AmbientControl::night() ? "night" : "day");
}

void printHelp() {
    Serial.println("commands:");
    Serial.println("  scenes          list scenes");
    Serial.println("  scene N         select scene N");
    Serial.println("  next | prev     scroll scenes");
    Serial.println("  lights on|off   simulated headlights");
    Serial.println("  welcome         replay WLED's welcome playlist");
    Serial.println("  farewell        car-off goodbye playlist");
    Serial.println("  code N          send a raw remote.json code (0-255)");
    Serial.println("  rescan          search for WLED again");
    Serial.println("  status          link and state");
}

void handleLine(String line) {
    line.trim();
    if (line.isEmpty()) return;
    if (line == "help") {
        printHelp();
    } else if (line == "status") {
        printStatus();
    } else if (line == "scenes") {
        for (int i = 0; i < AmbientScenes::kCount; i++) {
            Serial.printf("  %d  %-14s code %u%s\n", i, AmbientScenes::kScenes[i].name,
                          AmbientScenes::kScenes[i].code, i == AmbientScenes::kDefault ? "  (default)" : "");
        }
    } else if (line.startsWith("scene ")) {
        AmbientControl::select(line.substring(6).toInt());
    } else if (line == "next") {
        AmbientControl::next();
    } else if (line == "prev") {
        AmbientControl::prev();
    } else if (line == "lights on" || line == "lights off") {
        g_headlights = line.endsWith("on");
        AmbientControl::setHeadlights(g_headlights);
    } else if (line == "welcome") {
        AmbientControl::welcome();
    } else if (line == "farewell") {
        AmbientControl::farewell();
    } else if (line.startsWith("code ")) {
        int code = line.substring(5).toInt();
        if (code >= 0 && code <= 255) AmbientLink::sendRaw(static_cast<uint8_t>(code));
    } else if (line == "rescan") {
        AmbientLink::rescan();
    } else {
        Serial.printf("? %s (try help)\n", line.c_str());
    }
}

String g_line;

void pollSerial() {
    while (Serial.available()) {
        char c = static_cast<char>(Serial.read());
        if (c == '\n' || c == '\r') {
            handleLine(g_line);
            g_line = "";
        } else if (g_line.length() < 64) {
            g_line += c;
        }
    }
}

} // namespace

void setup() {
    Serial.begin(115200);
    delay(1500); // let the USB serial monitor attach
    Serial.println("\n[bench] ambient-c3 starting");

    pinMode(kPinButton, INPUT_PULLUP);
    pinMode(kPinLed, OUTPUT);
    digitalWrite(kPinLed, HIGH);

    WiFi.mode(WIFI_STA);
    // Many C3 Super Minis have a badly matched antenna and drop packets at
    // full power; 8.5 dBm is the usual fix and plenty inside a car.
    WiFi.setTxPower(WIFI_POWER_8_5dBm);

    AmbientLink::begin(kWledSsid);
    AmbientControl::begin();
    printHelp();
}

void loop() {
    pollButton();
    pollSerial();
    AmbientControl::tick();
    updateLed();
    delay(5);
}
