# miyu-wl

A nested wlroots compositor for Waydroid with an app-aware touch keymap engine.
It replaces the kiosk compositor Waydroid would otherwise start inside your
desktop, without a global keyboard grab, without adb touch injection, and
without touching Waydroid or its images.

[User documentation](https://github.com/G-549/miyu-wl/blob/main/README.md) ·
[Changelog](CHANGELOG.md) · [Contributing](CONTRIBUTING.md) · [Security](SECURITY.md)

## What it does

- **Fixed logical resolution** (`--width` / `--height`, default 1920x1080).
  Android is configured once at that size and never reconfigured when the
  host window is resized.
- **Scalable window**. The host window can be dragged and resized freely; the
  Android picture scales uniformly in the scene graph with letterboxing.
- **Aspect snapping**. Interactive resizes are snapped to the logical aspect
  ratio, so the picture fills the window.
- **Flicker-free resize**. Output mode changes are committed in the same frame
  as the rendered buffer.
- **Touch input**. Real touchscreens pass through; the left mouse button acts as
  one finger (wl_touch id 0) while held. No virtual touch device is ever created
  on the host.
- **Multi-window tiling** (`--tiling`). With Waydroid's
  `persist.waydroid.multi_windows=true`, every app window is placed in a grid
  cell and scaled to fit, using that window's own content box.
- **Keymap engine**. Per-app JSON profiles. A bound key is eaten and translated
  into wl_touch events; an unbound key is forwarded to Android unchanged.
  `Super` is never forwarded, so KWin's launcher and global shortcuts keep
  working.
- **Stateless**. Everything comes from the command line, the environment and the
  keymap files; the compositor writes no config and stores no state.

## Install

The ordinary way — clone, run the installer, done:

```sh
git clone https://github.com/G-549/miyu-wl
cd miyu-wl
./install.sh
```

`install.sh` checks dependencies (Arch: installs missing ones with pacman, builds
wlroots 0.21 from source if the repos do not ship it yet), builds, runs the tests
and installs to `/usr`. Other options: `--prefix=$HOME/.local`, `--no-build`,
`-y`, `--help`.

Then start the console: `miyu-wl-ui` (or "Miyu WL Console" in the app menu).

Manual build, Arch Linux:

```sh
sudo pacman -S --needed base-devel cmake pkgconf wlroots wayland \
    libxkbcommon json-c libevdev
git clone https://github.com/G-549/miyu-wl
cd miyu-wl
cmake -B build -S . -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build
sudo cmake --install build
```

`packaging/arch/PKGBUILD` is also available for `makepkg -si`.

Installed files:

| path | what |
|---|---|
| `/usr/bin/miyu-wl` | the compositor |
| `/usr/bin/miyu-wl-waydroid` | wrapper: start compositor, point Waydroid at it |
| `/usr/share/miyu-wl/keymaps/*.json` | default profiles |
| `/usr/share/applications/miyu-wl-waydroid.desktop` | launcher entry |
| `/usr/lib/systemd/user/miyu-wl.service` | user unit (disabled by default) |
| `/usr/share/man/man1/miyu-wl.1` | manual page |
| `/usr/share/{bash-completion/completions,zsh/site-functions}` | completions |
| `/usr/share/icons/hicolor/scalable/apps/miyu-wl.svg` | icon |

## Run

Inside a running desktop session:

```sh
miyu-wl-waydroid 1920 1080 ~/.config/miyu-wl/keymaps
```

The wrapper starts the compositor with your host `WAYLAND_DISPLAY`, waits for
its socket, then restarts the Waydroid session with that socket exported. Apps
then start as usual:

```sh
waydroid show-full-ui
waydroid app launch com.netease.tom
```

Manual equivalent:

```sh
miyu-wl --width 1920 --height 1080 --keymap-dir ~/.config/miyu-wl/keymaps
# in another shell, with the socket printed by the compositor:
WAYLAND_DISPLAY=wayland-0 waydroid session start
WAYLAND_DISPLAY=wayland-0 waydroid show-full-ui
```

### Options

| option | meaning |
|---|---|
| `-w`, `--width PX` | logical width Android renders at (default 1920) |
| `-h`, `--height PX` | logical height Android renders at (default 1080) |
| `-r`, `--refresh MHZ` | refresh for DRM outputs in mHz (default 60000) |
| `-k`, `--keymap-dir DIR` | directory of `*.json` keymap profiles |
| `-s`, `--startup CMD` | command to run once the socket is up |
| `--socket NAME` | fix the socket name (default auto `wayland-N`) |
| `--log-level LEVEL` | `quiet`, `error`, `info` or `debug` (default `info`) |
| `--no-keys` | forward every key, do not load keymaps |
| `--check-keymaps` | validate profiles and exit |
| `-V`, `--version` | print version |
| `--help` | print usage |

| environment | meaning |
|---|---|
| `WAYLAND_DISPLAY` | host compositor display at startup |
| `MIYU_WL_KEYMAPS` | override the default keymap directory |
| `XDG_CONFIG_HOME` | locates `miyu-wl/keymaps` |
| `MIYU_WL` (wrapper) | path to the compositor binary |
| `MIYU_WL_LOG` (wrapper) | log file (default `$XDG_RUNTIME_DIR/miyu-wl.log`) |
| `MIYU_WL_SOCKET` (wrapper) | socket name to request |
| `HOST_WAYLAND_DISPLAY` (wrapper) | host display to use |

> The nested Wayland backend must use a refresh of 0 internally; `--refresh` is
> only meaningful for DRM outputs.

## Keymap profiles

One JSON file per Android package in the keymap directory, `default.json` as the
fallback. Directory lookup order when `--keymap-dir` is omitted:
`$MIYU_WL_KEYMAPS`, then `$XDG_CONFIG_HOME/miyu-wl/keymaps`.
`/usr/share/miyu-wl/keymaps` is the system default.

Shared keymaps (games) belong in `$XDG_CONFIG_HOME/miyu-wl/keymaps`; the
example `com.netease.tom.json` is installed to the system directory as a
starting point.

Matching against the focused window's `app_id`: exact name, name without a
leading `waydroid.`, then `default`.

Coordinates are **fractions of the virtual screen** (`0.0`–`1.0`), never pixels,
so they are independent of the configured resolution and window scale.

Key names are evdev names (`KEY_A`, `KEY_SPACE`, ...), resolved with libevdev.

### Binding types

```jsonc
{ "type": "tap", "key": "KEY_J", "x": 0.82, "y": 0.80, "hold": 0 }
// hold 0: press until the key is released; hold > 0: fixed ms press

{ "type": "swipe", "key": "KEY_SHIFT",
  "from": [0.5, 0.45], "to": [0.5, 0.28], "ms": 160 }

{ "type": "joystick", "x": 0.15, "y": 0.78, "radius": 0.09,
  "keys": { "KEY_W": [0, -1], "KEY_S": [0, 1], "KEY_A": [-1, 0], "KEY_D": [1, 0] } }
// radius is a fraction of virtual height; the finger lands on the centre first

{ "type": "look", "key": "KEY_BACKSLASH", "sensitivity": 1.0, "toggle": false,
  "region": [0.5, 0.1, 0.45, 0.7] }
// turns mouse motion into a dragging touch inside region while held (or toggled)

{ "type": "macro", "key": "KEY_1",
  "steps": [
    { "type": "tap", "x": 0.63, "y": 0.88, "hold": 60 },
    { "type": "wait", "ms": 90 },
    { "type": "swipe", "from": [0.70, 0.35], "to": [0.60, 0.56], "ms": 180 }
  ] }
```

Up to 9 keymap touches can be active at once; touch id 0 is reserved for the
left mouse button acting as a finger. Keymap touches are allocated first-free
and never overlap a binding that is still active.

Useful checks:

```sh
miyu-wl --check-keymaps --keymap-dir ~/.config/miyu-wl/keymaps
```

## Development

```sh
cmake -B build -S . -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

Headless smoke test (no Wayland session needed):

```sh
WLR_BACKENDS=headless WLR_RENDERER=pixman \
  ./build/miyu-wl --width 1280 --height 720 --keymap-dir keymaps --startup true
```

The log should show `Running Wayland compositor on WAYLAND_DISPLAY=wayland-0`
and the loaded profiles.

GitHub Actions runs the same steps on every push and pull request
(`.github/workflows/ci.yml`).

## HUD and keymap schemes

`F12` inside the compositor window toggles the key hint HUD, or start with
`--hud`. Every binding of the focused app's profile is drawn as a key badge at
its screen position; pressing a bound key lights its badge up.

`--scheme NAME` picks one profile out of several for the same app (for example
the five MuMu character schemes for Tom and Jerry). Import NetEase MuMu keymap
JSON files directly:

```sh
miyu-wl --import ~/Downloads/com.netease.tom-牛杰.json --keymap-dir ~/.config/miyu-wl/keymaps
miyu-wl --list-schemes --keymap-dir ~/.config/miyu-wl/keymaps
```

Imported files land in `<keymap-dir>/imported/`. The importer understands
`Click`, `BunchClick` (hold-to-repeat and one-off), `Observe` (look), and
`Macro` with `click_rel`, `press_rel`, `release_rel`, `curve_rel`, `sleep`,
`keyboard_press`/`keyboard_release`, and `start_loop`/`stop_loop`
(`until_release` or a count).

A running compositor can be driven through `--control-socket PATH`; the line
protocol accepts `hud on|off|toggle`, `scheme NAME`, `reload`, `import PATH`,
`editor on|off X Y` and `quit`. The installed `miyu-wl-ui` control panel
(PySide6/QML) uses this socket to start/stop the compositor, list and launch
apps, install APKs, pick resolution presets, import keymaps, switch schemes,
toggle the HUD and read logs.

## Console and Waydroid management (0.4.0)

`miyu-wl-ui` is now a seven-page Waydroid console: **Device & apps** (Waydroid
session start/stop, init, upgrade, restart, install APK, launch apps,
resolution), **Keymaps** (schemes, MuMu import, HUD, visual editor),
**Properties** (persist, privileged and waydroid.cfg keys), **Extensions**
(install/remove from the Waydroid Helper catalog: arm translation, GApps, root,
launchers, DRM, ...), **Shared folders**, **Scripts** and **Log**. Privileged
operations go through `miyu-wl-ctl` (installed to `/usr/local/bin`, polkit
action `org.miyuwl.ctl`, `pkexec`).

See [docs/console.md](docs/console.md) for the full walkthrough and the
verification log (2026-12-21: properties, smartdock/hidestatusbar install and
uninstall, shared folder mount, script listing, QML offscreen load).

## Status

Beta, version 0.5.0. Unit and import tests, the headless compositor smoke test
and a live Waydroid session (1280x720, MuMu 牛杰 scheme, HUD visible over the
game) have been exercised. End-to-end game input via the HUD-imported MuMu
keys has not been verified yet.

## Not doing

- Global keyboard capture based on window focus guessing
- Touch injection over adb/scrcpy
- Creating a virtual touch device on the host
- Patching Waydroid upstream or its vendor image

## License

MIT. See [LICENSE](LICENSE).
