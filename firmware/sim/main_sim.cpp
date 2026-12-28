#include <lvgl.h>
#include <SDL2/SDL.h>

#include "lv_port_disp_sdl.h"

#include "ui/app_ui.h"
#include "can_decoder.h"
#include "app_config.h"
#include "screen_nav.h"
#include "touch_nav.h"
#include "g_meter.h"
#include "steering_buttons.h"
#include "ambient_control.h"
#include "ambient_link.h"
#include "maintenance.h"
#include "profiles.h"

#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <ctime>

// Arduino.h shim's simulated GPIO for screen_nav.cpp's BOOT-button read;
// set from the spacebar below.
extern bool g_simButtonHeld;

// Wire.h shim's simulated touch-controller response for touch_nav.cpp; set
// from the left mouse button below -- a click anywhere in the window stands
// in for a tap anywhere on the panel (TouchNav never looks at coordinates).
extern bool g_simTouchHeld;

// usb_dump_sim.cpp: stands in for a USB CAN dump streaming; toggled with D.
extern bool g_simUsbDump;

// steering_buttons_sim.cpp / ambient_link_sim.cpp: steering-wheel events and
// the WLED link state, from the keyboard below.
namespace SteeringButtons { void simPush(Event event); }
namespace AmbientLink { void simSetLinkStatus(Status s); }

namespace {
constexpr int kLogicalW = 640; // matches the real panel's logical (post-rotation) resolution
constexpr int kLogicalH = 172;
constexpr int kWindowScale = 3; // the real panel is tiny -- scale the window up for a Mac screen
} // namespace

int main(int, char **argv) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return 1;
    }

    SDL_Window *window =
        SDL_CreateWindow("Yaris Virtual Cockpit -- Simulator", SDL_WINDOWPOS_CENTERED,
                          SDL_WINDOWPOS_CENTERED, kLogicalW * kWindowScale, kLogicalH * kWindowScale,
                          SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    if (!window) {
        SDL_Log("SDL_CreateWindow failed: %s", SDL_GetError());
        return 1;
    }

    SDL_Renderer *renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
    if (!renderer) {
        SDL_Log("SDL_CreateRenderer failed: %s", SDL_GetError());
        return 1;
    }
    // Lets the window be freely resized while everything drawn through
    // `renderer` still uses 640x172 coordinates -- SDL handles the scaling.
    SDL_RenderSetLogicalSize(renderer, kLogicalW, kLogicalH);

    lv_init();
    SdlDispPort::init(renderer, kLogicalW, kLogicalH);

    ScreenNav::begin();
    TouchNav::begin();
    GMeter::begin();
    CanDecoder::begin();
    AmbientControl::begin();
    AmbientLink::begin(Maintenance::wledSsid());
    Profiles::begin(); // none: the desktop has no NVS, and none are made here
    AppUi::build();

    std::printf("Yaris virtual cockpit simulator -- press SPACE or click anywhere in the window to "
                "cycle screens, D to toggle the USB CAN dump indicator, close the window to quit.\n"
                "Steering wheel: M = MODE short, L = MODE long (LED screen), UP / DOWN = phone "
                "buttons, H = hold the lower one (maintenance), P = hold the upper one (next profile).\n"
                "N = low beam on/off, W = cycle the WLED link state, O = car off/on.\n");

    VehicleState state;
    bool carOn = true;
    bool parked = false;
    bool lowBeam = false;
    int linkState = 0;

    uint32_t lastTickMs = SDL_GetTicks();
    uint32_t lastSyncMs = 0;
    bool running = true;

    while (running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) {
                running = false;
            } else if (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_SPACE && !e.key.repeat) {
                g_simButtonHeld = true;
            } else if (e.type == SDL_KEYUP && e.key.keysym.sym == SDLK_SPACE) {
                g_simButtonHeld = false;
            } else if (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_d && !e.key.repeat) {
                g_simUsbDump = !g_simUsbDump; // preview the cockpit's "CAN DUMP USB" row
            } else if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym == SDLK_m) {
                SteeringButtons::simPush(SteeringButtons::Event::ModeShort);
            } else if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym == SDLK_l) {
                SteeringButtons::simPush(SteeringButtons::Event::ModeLong);
            } else if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym == SDLK_UP) {
                SteeringButtons::simPush(SteeringButtons::Event::HookUpShort);
            } else if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym == SDLK_DOWN) {
                SteeringButtons::simPush(SteeringButtons::Event::HookDownShort);
            } else if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym == SDLK_h) {
                SteeringButtons::simPush(SteeringButtons::Event::HookDownLong);
            } else if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym == SDLK_p) {
                SteeringButtons::simPush(SteeringButtons::Event::HookUpLong);
            } else if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym == SDLK_n) {
                lowBeam = !lowBeam;
                std::printf("[sim] low beam %s\n", lowBeam ? "on" : "off");
            } else if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym == SDLK_o) {
                carOn = !carOn;
                state.speed_kph = 0.0f; // off, nothing else is heard from the car
                std::printf("[sim] car %s\n", carOn ? "on" : "off");
            } else if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym == SDLK_w) {
                static const AmbientLink::Status kStates[] = {AmbientLink::Status::Ok, AmbientLink::Status::Searching,
                                                              AmbientLink::Status::NoAck};
                linkState = (linkState + 1) % 3;
                AmbientLink::simSetLinkStatus(kStates[linkState]);
                std::printf("[sim] WLED link %s\n", AmbientLink::statusName(kStates[linkState]));
            } else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) {
                g_simTouchHeld = true;
            } else if (e.type == SDL_MOUSEBUTTONUP && e.button.button == SDL_BUTTON_LEFT) {
                g_simTouchHeld = false;
            }
        }

        if (parked) {
            // A dark screen, until the car is on or BOOT is pressed. Then the
            // board starts over, and so does this.
            if (carOn || g_simButtonHeld) {
                SDL_Quit();
                execvp(argv[0], argv);
                return 1;
            }
            SDL_RenderClear(renderer);
            SDL_RenderPresent(renderer);
            SDL_Delay(LVGL_TASK_DELAY_MS);
            continue;
        }

        uint32_t nowMs = SDL_GetTicks();
        lv_tick_inc(nowMs - lastTickMs);
        lastTickMs = nowMs;

        lv_timer_handler();
        SdlDispPort::present();

        if (nowMs - lastSyncMs >= UI_SYNC_INTERVAL_MS) {
            lastSyncMs = nowMs;
            if (carOn) state = CanDecoder::getSnapshot();
            state.low_beam = lowBeam;
            AppUi::update(state);
            if (AppUi::parkingDue()) {
                parked = true;
                std::printf("[sim] parked: O = car on, SPACE = BOOT\n");
            }
        }

        SDL_Delay(LVGL_TASK_DELAY_MS);
    }

    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
