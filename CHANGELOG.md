# Changelog

All notable changes to miyu-wl are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), versions use
[Semantic Versioning](https://semver.org/).

## [0.2.0] - 2026-12-20

### Added
- Long options via `getopt_long` (`--width`, `--height`, `--refresh`,
  `--keymap-dir`, `--startup`, `--socket`, `--log-level`, `--no-keys`,
  `--check-keymaps`, `--version`, `--help`).
- XDG keymap directory lookup and the `MIYU_WL_KEYMAPS` override.
- `miyu-wl-waydroid` wrapper installed to `bin`, plus a desktop entry, a
  systemd user unit, an icon, bash and zsh completions, and a man page.
- `CMakeLists.txt` install rules, version reporting and `ctest` target.
- Arch PKGBUILD, a GitHub Actions workflow (`.github/ci.yml`, awaiting `workflow`
  scope to be installed), and project governance files.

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
