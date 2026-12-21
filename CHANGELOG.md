# Changelog

All notable changes to miyu-wl are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), versions use
[Semantic Versioning](https://semver.org/).

## [0.3.0] - 2026-12-21

### Added
- `src/overlay.c`: cairo/Pango HUD drawn into a wl_shm scene buffer above the
  Android surface. `F12` or `--hud` shows every binding as a key badge; a
  binding lights up while its key is held and for a moment after.
- Per-app keymap schemes picked with `--scheme NAME`; MuMu/Netease emulator
  keymap JSON import through `--import PATH` (single file or directory),
  stored under `<keymap-dir>/imported`.
- `miyu-wl --list-schemes` lists `app<TAB>scheme` pairs found in a keymap dir.
- Keymap engine: bunch click (hold-to-repeat and one-off), macro loops
  (`count`, `until release`), press/release touch steps, raw key and button
  steps, multi-point `curve_rel` swipes, look sensitivity fields.
- `--control-socket PATH`: line protocol (`hud on|off|toggle`, `scheme NAME`,
  `reload`, `editor on|off X Y`, `import PATH`, `quit`).
- `gui/`: PySide6/QML control panel (`miyu-wl-ui`) - start/stop the compositor,
  Waydroid status, install APK, launch apps, resolution presets, scheme picker,
  keymap import, binding list, HUD toggle, log viewer and screenshots.
- `miyu-wl-ui.desktop`, installed GUI files, tests for MuMu import.

### Changed
- Keymap profile lookup prefers hand-written profiles over imported MuMu ones
  for the same app/scheme.
- `-F12` HUD state is remembered per compositor instance; the HUD is re-synced
  when the focused app or keymap changes.
- `km_reload()` re-reads the keymap directory and releases active touches.

## [0.2.0] - 2026-12-20

### Added
- Long options via `getopt_long` (`--width`, `--height`, `--refresh`,
  `--keymap-dir`, `--startup`, `--socket`, `--log-level`, `--no-keys`,
  `--check-keymaps`, `--version`, `--help`).
- XDG keymap directory lookup and the `MIYU_WL_KEYMAPS` override.
- `miyu-wl-waydroid` wrapper installed to `bin`, plus a desktop entry, a
  systemd user unit, an icon, bash and zsh completions, and a man page.
- `CMakeLists.txt` install rules, version reporting and `ctest` target.
- Arch PKGBUILD, a GitHub Actions workflow (`.github/workflows/ci.yml`), and
  project governance files.

### Changed
- Keymap profile list is logged to stderr so it is visible with the compositor
  log level.

## [0.1.0] - 2026-12-20

### Added
- Nested wlroots compositor based on tinywl: fixed logical resolution, scalable
  letterboxed window, aspect snapping, flicker-free resize, mouse-left as a
  finger, real touch passthrough.
- Per-app JSON keymap engine: tap, swipe, joystick, look and macro bindings,
  Super never forwarded, unbound keys forwarded unchanged.
- Headless keymap test.
