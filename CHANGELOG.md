# Changelog

All notable changes to miyu-wl are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), versions use
[Semantic Versioning](https://semver.org/).

## [0.5.1] - 2026-12-26

### Added
- `miyu-wl-app <package>`: launches one Android app in miyu-wl (starts the
  compositor and Waydroid session first when needed; waits for the session).
- `miyu-wl-waydroid-stop`: stops the session and quits the compositor.
- `miyu-wl.desktop` (Waydroid entry), `scripts/integrate-waydroid.sh`: make
  Waydroid's desktop entries and per-app entries go through miyu-wl. The fork
  also patches Waydroid's user_manager so newly installed apps get
  `Exec=miyu-wl-app <pkg>` entries.
- `miyu-wl-waydroid` reuses a live miyu-wl instance on the same socket instead
  of starting a second one, clears stale sockets, and detaches
  `waydroid session start` so desktop launches return at once.
- Console backend detects an externally started compositor via the control
  socket, defaults tiling on, and defaults the character scheme to 牛杰.
- Waydroid config: `persist.waydroid.multi_windows=true` (written to
  waydroid.cfg `[properties]`, synced into waydroid_base.prop).

## [0.5.0] - 2026-12-25

### Added
- `--tiling` and control-socket commands `tiling on|off`: tile every mapped
  Waydroid multi-window app in a grid inside miyu-wl. Each window is scaled to
  fill its cell using its own content box (the union of its subsurface layers),
  and the layout order is the window creation serial so focus changes do not
  reshuffle tiles.
- `wp_viewporter` global, required by Waydroid's multi-window hwcomposer.
- Keymap touches now target the focused app window and use Android display
  coordinates, independent of tiling.
- Launcher: `平铺` toggle on the keymap page (passes `--tiling` on start and
  `tiling on/off` over the control socket).

## [0.4.0] - 2026-12-21

### Added
- `host/miyu-wl-ctl`: privileged host helper (pkexec + polkit action
  `org.miyuwl.ctl`, policy installed to `polkit-1/actions`). Commands:
  `props list|set|reset`, `waydroid status|start|stop|restart|show-ui|init|upgrade`,
  `ext refresh|list|installed|install|remove`, `shared list|add|remove`,
  `scripts list|run`, `apk install`.
- Extension catalog support for all 18 entries of
  `waydroid-helper/extension-catalog` (houdini, ndk_translation, teto, gapps,
  microg, magisk, kitsune, smartdock, widevine, ...): release selection by
  Android version/arch, checksummed download with resume, `fakeroot` recipe
  build, overlay extraction, hook execution (rm_apk, rm_overlay_rw, rm_data,
  cp_to_data, props, seccomp_allow), install records and clean uninstall.
- Waydroid property model: 11 persist properties via `waydroid prop set`,
  5 privileged properties written to `waydroid.cfg [properties]`, and the
  `[waydroid]` config keys (`mount_overlays`, `auto_adb`, `images_path`,
  `drm_device`).
- Shared folders via bind mount / bindfs (uid 1023) into
  `~/.local/share/waydroid/data/media/0/<name>`.
- Script plugin system: `data/scripts/*/script.json` + `run.sh`, three bundled
  scripts (fix Android permissions, save logs, toggle app icons).
- Console UI rewritten as a seven-page window: Device & apps, Keymaps,
  Properties, Extensions, Shared folders, Scripts, Log.
- `docs/console.md` user guide; `data/miyu-wl-ctl.desktop`.

### Changed
- `gui/backend.py` talks to the helper through pkexec and passes the proxy via
  `--proxy` (pkexec strips the environment).
- README updated for install, GUI, and helper usage.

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
