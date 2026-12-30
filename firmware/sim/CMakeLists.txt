cmake_minimum_required(VERSION 3.16)
project(yaris_cockpit_sim CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 99)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug)
endif()

set(PROJECT_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)

find_package(SDL2 REQUIRED)

# --- LVGL 8.3.11, same version platformio.ini pins for the firmware build ---
# LV_CONF_PATH points LVGL's own CMake at this project's real include/lv_conf.h
# (not a separate simulator-only copy) so the simulator renders with the exact
# same widget/color config the firmware ships with -- e.g. LV_COLOR_16_SWAP=1
# matters for correctness here, see lv_port_disp_sdl.cpp's flush_cb for why
# the byte-swap setting specifically needs undoing for SDL.
#
# These must be CACHE variables, not plain ones: LVGL's own
# env_support/cmake/custom.cmake declares each of them with option(), and
# option() under policy CMP0077 OLD (which LVGL 8.3's
# `cmake_minimum_required(VERSION 3.12.4)` selects) *unsets* a same-named
# plain variable before writing its cache entry. Set plainly, LV_CONF_PATH
# would therefore be wiped to OFF inside FetchContent's add_subdirectory,
# LVGL's own sources would fail to find include/lv_conf.h and silently fall
# back to LV_CONF_SKIP defaults -- while this project's own sources here,
# which reach lv_conf.h through their own include path, would still compile
# against the real one. The two halves then disagree on LV_FONT_FMT_TXT_LARGE
# and LV_COLOR_16_SWAP, so every glyph reports adv_w=0 and no text renders at
# all. A cache entry pre-empts option(), which never overwrites one.
set(LV_CONF_PATH ${PROJECT_ROOT}/include/lv_conf.h CACHE STRING "" FORCE)
set(LV_CONF_INCLUDE_SIMPLE ON CACHE BOOL "" FORCE)
set(LV_LVGL_H_INCLUDE_SIMPLE ON CACHE BOOL "" FORCE)

include(FetchContent)
FetchContent_Declare(
    lvgl
    GIT_REPOSITORY https://github.com/lvgl/lvgl.git
    GIT_TAG v8.3.11
)
FetchContent_MakeAvailable(lvgl)

add_executable(sim
    main_sim.cpp
    imu_sim.cpp
    lv_port_disp_sdl.cpp
    ${PROJECT_ROOT}/src/can_decoder.cpp
    ${PROJECT_ROOT}/src/demo_log_data.cpp
    ${PROJECT_ROOT}/src/g_meter.cpp
    ${PROJECT_ROOT}/src/screen_nav.cpp
    ${PROJECT_ROOT}/src/touch_nav.cpp
    ${PROJECT_ROOT}/src/hybrid_stats.cpp
    ${PROJECT_ROOT}/src/pwr_history.cpp
    ${PROJECT_ROOT}/src/accel_timer.cpp
    ${PROJECT_ROOT}/src/ui/cockpit_ui.cpp
    ${PROJECT_ROOT}/src/ui/energy_flow_ui.cpp
    ${PROJECT_ROOT}/src/ui/efficiency_ui.cpp
    ${PROJECT_ROOT}/src/ui/gmeter_ui.cpp
    ${PROJECT_ROOT}/src/ui/summary_ui.cpp
    ${PROJECT_ROOT}/src/ui/ambient_ui.cpp
    ${PROJECT_ROOT}/src/ui/maintenance_ui.cpp
    ${PROJECT_ROOT}/src/ui/welcome_ui.cpp
    ${PROJECT_ROOT}/src/profiles.cpp
    ${PROJECT_ROOT}/sim/maintenance_sim.cpp
    ${PROJECT_ROOT}/lib/ambient/ambient_control.cpp
    ${PROJECT_ROOT}/sim/ambient_link_sim.cpp
    ${PROJECT_ROOT}/src/ui/boot_ui.cpp
    ${PROJECT_ROOT}/sim/usb_dump_sim.cpp
    ${PROJECT_ROOT}/sim/steering_buttons_sim.cpp
    ${PROJECT_ROOT}/src/ui/boot_images.c
    ${PROJECT_ROOT}/src/ui/app_ui.cpp
    ${PROJECT_ROOT}/src/ui/glow.cpp
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_106_speed.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_13_pct.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_14_chgpwr.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_25_battery.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_25_rpm.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_27_ev.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_29_units.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_39_gear.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_23_label.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_27_stat.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_39_accel_time.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_39_accel_label.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_96_speed.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_20_rpm.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_18_tag.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_18_unit.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_35_value.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_19_value.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_12_label.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_14_caption.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_16_status.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_20_scene.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_52_scene.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_16_maint.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_22_maint.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_40_maint.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_44_welcome.c
    ${PROJECT_ROOT}/src/ui/fonts/spacegrotesk_44_name.c
)

target_compile_definitions(sim PRIVATE DEMO_FAKE_DATA)

# Not part of the simulator: checks src/parking_timer.h by itself.
add_executable(parking_timer_test parking_timer_test.cpp)
target_include_directories(parking_timer_test PRIVATE ${PROJECT_ROOT}/include ${PROJECT_ROOT}/src)

target_include_directories(sim PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/arduino_shim # provides a stand-in <Arduino.h>
    ${PROJECT_ROOT}/include
    ${PROJECT_ROOT}/src
    ${PROJECT_ROOT}/lib/ambient
    ${PROJECT_ROOT}/lib/keyless
)

if(TARGET SDL2::SDL2)
    target_link_libraries(sim PRIVATE SDL2::SDL2 lvgl)
else()
    # Older/plain FindSDL2.cmake modules only set variables, no imported target.
    target_include_directories(sim PRIVATE ${SDL2_INCLUDE_DIRS})
    target_link_libraries(sim PRIVATE ${SDL2_LIBRARIES} lvgl)
endif()
