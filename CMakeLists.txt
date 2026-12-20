cmake_minimum_required(VERSION 3.20)
project(miyu-wl C)

find_package(PkgConfig REQUIRED)
pkg_check_modules(WLROOTS REQUIRED IMPORTED_TARGET wlroots-0.21)
pkg_check_modules(WAYLAND REQUIRED IMPORTED_TARGET wayland-server)
pkg_check_modules(XKB REQUIRED IMPORTED_TARGET xkbcommon)
pkg_check_modules(JSONC REQUIRED IMPORTED_TARGET json-c)
pkg_check_modules(EVDEV REQUIRED IMPORTED_TARGET libevdev)

add_executable(miyu-wl
    src/miyu-wl.c
    src/keymap.c
)
target_compile_definitions(miyu-wl PRIVATE WLR_USE_UNSTABLE)
target_link_libraries(miyu-wl PRIVATE
    PkgConfig::WLROOTS
    PkgConfig::WAYLAND
    PkgConfig::XKB
    PkgConfig::JSONC
    PkgConfig::EVDEV
    m
)
