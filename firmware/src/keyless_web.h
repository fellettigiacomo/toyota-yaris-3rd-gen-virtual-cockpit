#pragma once

class WebServer;

// The "Key" card of the maintenance page (web/index.html), server side: what
// keyless entry is doing, the guided procedure, settings, and a diagnostics
// file. Runs in maintenance's task. Nothing here ever shows the secret.
namespace KeylessWeb {

struct Hooks { // into maintenance.cpp
    void (*touch)();         // somebody is using the page
    bool (*trusted)();       // the request comes from the page itself, not from another site
    bool (*ownNetwork)();    // the page is on YARIS-COCKPIT, not on the phone's hotspot
    bool (*networkSaved)();
    bool (*mayRestart)();    // false: a new build on trial, which a restart would undo
    void (*close)();         // ends the session
};

void setupRoutes(WebServer &server, const Hooks &hooks);

} // namespace KeylessWeb
