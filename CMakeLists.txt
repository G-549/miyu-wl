cmake_minimum_required(VERSION 3.20)
project(miyu-wl VERSION 0.5.1 LANGUAGES C)

include(GNUInstallDirs)

find_package(PkgConfig REQUIRED)
pkg_check_modules(WLROOTS REQUIRED IMPORTED_TARGET wlroots-0.21)
pkg_check_modules(WAYLAND REQUIRED IMPORTED_TARGET wayland-server)
pkg_check_modules(XKB REQUIRED IMPORTED_TARGET xkbcommon)
pkg_check_modules(JSONC REQUIRED IMPORTED_TARGET json-c)
pkg_check_modules(EVDEV REQUIRED IMPORTED_TARGET libevdev)
pkg_check_modules(CAIRO REQUIRED IMPORTED_TARGET cairo)
pkg_check_modules(PANGOCAIRO REQUIRED IMPORTED_TARGET pangocairo)
pkg_check_modules(PIXMAN REQUIRED IMPORTED_TARGET pixman-1)

add_executable(miyu-wl
    src/miyu-wl.c
    src/keymap.c
    src/overlay.c
)
target_compile_definitions(miyu-wl PRIVATE
    WLR_USE_UNSTABLE
    MIYU_WL_VERSION="${PROJECT_VERSION}"
)
target_compile_options(miyu-wl PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(miyu-wl PRIVATE
    PkgConfig::WLROOTS
    PkgConfig::WAYLAND
    PkgConfig::XKB
    PkgConfig::JSONC
    PkgConfig::EVDEV
    PkgConfig::CAIRO
    PkgConfig::PANGOCAIRO
    PkgConfig::PIXMAN
    m
)

# ---- tests ----
enable_testing()
add_executable(keymap-test
    tests/keymap_test.c
    src/keymap.c
)
target_include_directories(keymap-test PRIVATE src)
target_link_libraries(keymap-test PRIVATE PkgConfig::JSONC PkgConfig::EVDEV m)
add_test(NAME keymap
    COMMAND keymap-test ${CMAKE_CURRENT_SOURCE_DIR}/keymaps
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures)
add_test(NAME import
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/import_test.sh
        $<TARGET_FILE:miyu-wl>)

# ---- install ----
install(TARGETS miyu-wl RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(PROGRAMS data/miyu-wl-waydroid
    DESTINATION ${CMAKE_INSTALL_BINDIR})
install(PROGRAMS data/miyu-wl-app data/miyu-wl-waydroid-stop
    DESTINATION ${CMAKE_INSTALL_BINDIR})
install(PROGRAMS scripts/integrate-waydroid.sh
    DESTINATION ${CMAKE_INSTALL_DATADIR}/miyu-wl/scripts)
configure_file(data/miyu-wl.service.in
    ${CMAKE_CURRENT_BINARY_DIR}/miyu-wl.service @ONLY)
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/miyu-wl.service
    DESTINATION ${CMAKE_INSTALL_DATADIR}/systemd/user)
install(FILES
    data/miyu-wl-waydroid.desktop
    data/miyu-wl-app.desktop
    data/miyu-wl.desktop
    DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES data/miyu-wl.svg
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES data/miyu-wl-ctl.desktop
    DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES data/miyu-wl.1
    DESTINATION ${CMAKE_INSTALL_MANDIR}/man1)
install(FILES
    data/completions/miyu-wl.bash
    DESTINATION ${CMAKE_INSTALL_DATADIR}/bash-completion/completions)
install(FILES
    data/completions/_miyu-wl
    DESTINATION ${CMAKE_INSTALL_DATADIR}/zsh/site-functions)
install(DIRECTORY keymaps/
    DESTINATION ${CMAKE_INSTALL_DATADIR}/miyu-wl/keymaps
    FILES_MATCHING PATTERN "*.json")
install(FILES README.md LICENSE
    DESTINATION ${CMAKE_INSTALL_DOCDIR})
install(PROGRAMS gui/miyu-wl-ui
    DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY gui/
    DESTINATION ${CMAKE_INSTALL_DATADIR}/miyu-wl/gui
    FILES_MATCHING PATTERN "*.qml" PATTERN "*.py"
    PATTERN "__pycache__" EXCLUDE)
install(PROGRAMS host/miyu-wl-ctl
    DESTINATION ${CMAKE_INSTALL_BINDIR})
configure_file(host/waydroid-ctl.policy.in
    ${CMAKE_CURRENT_BINARY_DIR}/org.miyuwl.ctl.policy @ONLY)
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/org.miyuwl.ctl.policy
    DESTINATION ${CMAKE_INSTALL_DATADIR}/polkit-1/actions)
install(DIRECTORY data/scripts/
    DESTINATION ${CMAKE_INSTALL_DATADIR}/miyu-wl/scripts
    USE_SOURCE_PERMISSIONS)
