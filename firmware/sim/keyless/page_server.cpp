// The maintenance page's "Key" card, with the cockpit's real answers: serves
// web/index.html on this computer, over the real src/keyless_web.cpp and the
// real engine, in the made-up world of world.h. page_test.js goes through the
// whole guided procedure on it, as a phone would.
//
//   page_server <port> [speed]     then open http://localhost:<port>/
//
// Besides the page's own requests it takes what hands and feet do:
//   POST /world?do=reset|pocket|seat|glovebox|boot|around|walk|still|handle|button|open|close|deaf|heal|cut&m=<metres>
#include "world.h"

#include "WebServer.h"
#include "can_decoder.h"
#include "keyless_can.h"
#include "keyless_service.h"
#include "keyless_web.h"
#include "maintenance.h"
#include "restart.h"

#include <arpa/inet.h>
#include <chrono>
#include <csignal>
#include <fstream>
#include <netinet/in.h>
#include <poll.h>
#include <sstream>
#include <sys/socket.h>
#include <unistd.h>

namespace {
World *g_world = nullptr;
WebServer g_web;
Guard g_guard;
KeylessService::Role g_role = KeylessService::Role::None;
bool g_setupDue = false; // restarting into the guided procedure
uint32_t g_dueMs = 0;
bool g_closed = false;
uint32_t g_clock = 0;
std::vector<LogRecord> g_log;

// Where the owner is going, a step at a time, the pages being served meanwhile.
enum class Going { Nowhere, Around, Straight } g_going = Going::Nowhere;
double g_target = 1;

class LoggingWorld : public World {
public:
    using World::World;
    void log(LogType type, const uint8_t *data, size_t n) override {
        World::log(type, data, n);
        LogRecord r;
        r.type = type;
        r.upMs = now;
        r.epoch = g_clock;
        r.length = static_cast<uint8_t>(n);
        memcpy(r.data, data, n);
        seal(r);
        g_log.push_back(r);
    }
};
} // namespace

uint32_t millis() { return g_world->now; }
void delay(uint32_t) {}

// --- the rest of the cockpit, as far as keyless_web.cpp sees it ---------------------
namespace CanDecoder {
VehicleState getSnapshot() { return {}; }
} // namespace CanDecoder
namespace Maintenance {
const char *buildName() { return "#57 a1b2c3d"; }
} // namespace Maintenance
namespace Restart {
[[noreturn]] void into(For) { throw 1; }
} // namespace Restart
namespace KeylessCan {
void read(CarState &car, DoorStatus &door) {
    car = g_world->state;
    door = g_world->status;
}
} // namespace KeylessCan
namespace KeylessStore {
void openLog() {}
void readLog(size_t most, bool (*line)(const LogRecord &, void *), void *arg) {
    for (size_t i = g_log.size() > most ? g_log.size() - most : 0; i < g_log.size(); i++) line(g_log[i], arg);
}
uint32_t clockNow() { return g_clock; }
void setClock(uint32_t epoch) { g_clock = epoch; }
} // namespace KeylessStore
namespace KeylessService {
Role role() { return g_role; }
const char *setupRefused() { return nullptr; }
bool recording() { return g_world->engine->recorder().active(); }
Engine &lock() { return *g_world->engine; }
void unlock() {}
Health health() {
    const Engine &e = *g_world->engine;
    return {g_guard, maySearch(e.settings(), e.pairing().valid, g_guard, Stay(), 0), 0, 95000, 52000, 41000};
}
void searchAgain() { g_guard.forgive(); }
} // namespace KeylessService

// --- hands and feet ----------------------------------------------------------------
namespace {
void act(const std::string &what, double metres) {
    World &w = *g_world;
    const auto put = [&](Where where) {
        w.key.where = where;
        w.key.moving = false;
        g_going = Going::Nowhere;
    };
    if (what == "reset") w.key.fob.start(w.now, true);
    if (what == "seat") put(Where::Seat);
    if (what == "glovebox") put(Where::Glovebox);
    if (what == "boot") put(Where::Boot);
    if (what == "still" || what == "pocket") {
        put(Where::Outside);
        w.key.metres = 1.5;
    }
    if (what == "around" || what == "walk") {
        w.key.where = Where::Outside;
        w.key.moving = true;
        g_going = what == "walk" ? Going::Straight : Going::Around;
        g_target = metres;
    }
    if (what == "handle") w.car.openFromInside(w.now);
    if (what == "button") w.car.unlockInside(w.now);
    if (what == "open") w.car.openDoor(0x20, w.now);
    if (what == "cover") w.ether.coverDb = 10;
    if (what == "lid") w.car.openDoor(0x02, w.now); // the boot: a guess, see CarState::doors
    if (what == "close") w.car.closeDoors(w.now);
    if (what == "deaf") w.car.deaf = true;
    if (what == "heal") w.car.deaf = false;
    if (what == "cut") g_guard.strikes = Guard::kMaxStrikes;
}

void walk() {
    World &w = *g_world;
    if (g_going == Going::Around) {
        const double angle = w.now / 1000.0 / 20 * 6.283;
        w.key.metres = 2.0 + 0.9 * std::sin(angle);
        w.key.pocketDb = 4 + 4 * std::cos(angle * 1.3);
    } else if (g_going == Going::Straight) {
        const double step = 1.3 * World::kStep / 1000;
        w.key.pocketDb = 2;
        w.key.metres += w.key.metres < g_target ? std::min(step, g_target - w.key.metres)
                                                : -std::min(step, w.key.metres - g_target);
    }
}

// --- the web -----------------------------------------------------------------------
std::string fileText(const char *path) {
    std::ifstream f(path);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}
std::string page(int code, const char *type, const std::string &body) {
    return "HTTP/1.1 " + std::to_string(code) + " x\r\nContent-Type: " + type +
           "\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
}
std::map<std::string, std::string> parseArgs(const std::string &text) {
    std::map<std::string, std::string> out;
    std::stringstream s(text);
    for (std::string pair; std::getline(s, pair, '&');) {
        const size_t eq = pair.find('=');
        if (eq != std::string::npos) out[pair.substr(0, eq)] = pair.substr(eq + 1);
    }
    return out;
}

std::string statusJson() {
    std::string s = R"({"phase":"online","note":")";
    s += g_role == KeylessService::Role::Guided ? "" : "up_to_date";
    s += R"(","progress":0,"build":"#57 a1b2c3d","sha":"a1b2c3d","run":57,"ci":true,"newBuild":"","address":"172.20.10.3",)"
         R"("saved":"iPhone di Giacomo","hotspot":{"ssid":"YARIS-COCKPIT","password":"K7MQ2XPR"},)"
         R"("repo":"fellettigiacomo/toyota-yaris-3rd-gen-virtual-cockpit","rssi":-52,"own":false,"keySetup":)";
    s += g_role == KeylessService::Role::Guided ? "true" : "false";
    return s + R"(,"leds":{"state":"synced","error":"","ssid":"YARIS","password":"wled1234","channel":6,"files":"ab923a23",)"
               R"("wled":{"state":"current","error":"","installed":"16.1.0","wanted":"16.1.0"}}})";
}

std::string answer(const std::string &request) {
    std::stringstream lines(request.substr(0, request.find("\r\n\r\n")));
    std::string method, target, line;
    lines >> method >> target;
    std::getline(lines, line);
    std::map<std::string, std::string> headers;
    while (std::getline(lines, line)) {
        const size_t colon = line.find(':');
        if (colon != std::string::npos && strcasecmp(line.substr(0, colon).c_str(), "X-Cockpit") == 0) headers["X-Cockpit"] = "1";
    }
    const size_t q = target.find('?');
    const std::string path = target.substr(0, q);
    std::map<std::string, std::string> args = parseArgs(q == std::string::npos ? "" : target.substr(q + 1));
    for (const auto &[k, v] : parseArgs(request.substr(request.find("\r\n\r\n") + 4))) args[k] = v;

    if (path == "/") return page(200, "text/html; charset=utf-8", fileText(WEB_PAGE));
    if (path == "/api/status") return page(200, "application/json", statusJson());
    if (path == "/api/profiles") return page(200, "application/json", R"({"max":3,"active":-1,"screens":["Cockpit"],"scenes":[{"id":"riviera","name":"RIVIERA","colors":["#7BFBEC","#0081BE"]}],"profiles":[]})");
    if (path == "/world") {
        act(args["do"], atof(args["m"].c_str()));
        return page(200, "text/plain", "ok");
    }
    std::string response;
    try {
        if (g_web.handle(path, method == "POST" ? HTTP_POST : HTTP_GET, args, headers, response)) return response;
    } catch (int) { // Restart::into(): the answer has gone out before it
        g_setupDue = true;
        g_dueMs = g_world->now + 8000;
        return page(200, "application/json", "{\"ok\":true}");
    }
    return page(404, "text/plain", "");
}

void serve(int listener) {
    pollfd p{listener, POLLIN, 0};
    if (poll(&p, 1, 2) <= 0) return;
    const int c = accept(listener, nullptr, nullptr);
    if (c < 0) return;
    std::string request;
    char buffer[4096];
    for (;;) {
        const ssize_t n = recv(c, buffer, sizeof(buffer), 0);
        if (n <= 0) break;
        request.append(buffer, static_cast<size_t>(n));
        const size_t end = request.find("\r\n\r\n");
        if (end == std::string::npos) continue;
        size_t want = 0;
        for (const char *name : {"\r\nContent-Length: ", "\r\ncontent-length: "}) {
            const size_t at = request.find(name);
            if (at != std::string::npos && at < end) want = static_cast<size_t>(atoi(request.c_str() + at + 18));
        }
        if (request.size() >= end + 4 + want) break;
    }
    if (!request.empty() && !g_setupDue) { // while it restarts nobody answers
        const std::string out = answer(request);
        send(c, out.data(), out.size(), MSG_NOSIGNAL);
    }
    close(c);
}
} // namespace

int main(int argc, char **argv) {
    const int port = argc > 1 ? atoi(argv[1]) : 8088;
    const double speed = argc > 2 ? atof(argv[2]) : 1;
    signal(SIGPIPE, SIG_IGN);
    LoggingWorld world(7, KEYLESS_LOGS);
    g_world = &world;
    world.key.metres = 1;
    KeylessWeb::setupRoutes(g_web, {[] {}, [] { return g_web.hasHeader("X-Cockpit"); }, [] { return false; }, [] { return true; }, [] { return true; }, [] { g_closed = true; }});

    const int listener = socket(AF_INET, SOCK_STREAM, 0);
    const int yes = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<uint16_t>(port));
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(listener, reinterpret_cast<sockaddr *>(&a), sizeof(a)) != 0 || listen(listener, 16) != 0) {
        perror("page_server");
        return 1;
    }
    printf("http://localhost:%d/\n", port);
    fflush(stdout);

    auto last = std::chrono::steady_clock::now();
    double owed = 0;
    while (!g_closed) {
        serve(listener);
        const auto t = std::chrono::steady_clock::now();
        owed += std::chrono::duration<double, std::milli>(t - last).count() * speed;
        last = t;
        for (; owed >= World::kStep; owed -= World::kStep) {
            walk();
            world.step();
            if (g_setupDue && static_cast<int32_t>(world.now - g_dueMs) >= 0) {
                g_setupDue = false;
                g_role = KeylessService::Role::Guided;
                world.startEngine(Engine::Mode::Guided);
            }
        }
    }
    close(listener);
    for (const std::string &b : world.broken) printf("BROKEN RULE: %s\n", b.c_str());
    return world.broken.empty() ? 0 : 1;
}
