# miyu-wl

A nested wlroots compositor for Waydroid, plus a keymap engine that turns keys
into touches without any global keyboard grab.

Waydroid's `show-full-ui` normally runs a kiosk compositor (cage) inside your
desktop. `miyu-wl` replaces that part only: it opens a normal window in KWin,
exports a `WAYLAND_DISPLAY` socket, and Waydroid's hwcomposer connects to it as a
Wayland client. Nothing in Waydroid, its images or the kernel is patched.

## What it does

- **Fixed logical resolution** (`-w/-h`, default 1920x1080). Android is
  configured once at that size and never re-configured on window resize.
- **Scalable window**. The host window can be resized or dragged freely; the
  Android picture is scaled uniformly with letterboxing in the scene graph.
- **Aspect lock**. Drag updates are snapped to the logical aspect ratio
  (`cfg_width / cfg_height`) so the picture fills the window.
- **Flicker-free resize**. Output mode changes are committed in the same frame
  as the rendered buffer, never as an uninitialised buffer.
- **Touch input**. Real touchscreens pass through; the left mouse button acts as
  one finger (wl_touch id 0) while held. No virtual touch device is ever created
  on the host.
- **Keymap engine** (`-k keymap_dir`). Per-app JSON profiles. A bound key is
  eaten and translated into wl_touch events; an unbound key is forwarded to
  Android unchanged. `Super` is never forwarded, so KWin's launcher and global
  shortcuts keep working.

## Build

Dependencies (Arch): `wlroots` (0.21), `wayland`, `libxkbcommon`, `json-c`,
`libevdev`, `cmake`, `meson` not needed.

```sh
cmake -B build -S .
cmake --build build
```

## Run

Inside your desktop session (with `WAYLAND_DISPLAY` pointing at KWin):

```sh
scripts/run.sh 1920 1080 keymaps
```

The script starts the compositor, reads its socket name from the log, stops any
running Waydroid session, and starts Waydroid against that socket. Afterwards
launch apps as usual (`waydroid show-full-ui`, `waydroid app launch ...`) with
the printed `WAYLAND_DISPLAY`.

Manual equivalent:

```sh
./build/miyu-wl -w 1920 -h 1080 -k keymaps
# in another shell, with the socket name printed by the compositor:
WAYLAND_DISPLAY=wayland-0 waydroid session start
WAYLAND_DISPLAY=wayland-0 waydroid show-full-ui
```

Options:

| flag | meaning |
|---|---|
| `-w`, `-h` | logical resolution Android renders at |
| `-r` | refresh in mHz for DRM outputs (ignored on the nested Wayland backend, which must use 0) |
| `-k` | directory of `*.json` keymap profiles |
| `-s` | command to run after the socket is up |

## Keymap profiles

One JSON file per Android package in the keymap directory (`default.json` is the
fallback). Matching order for the focused window's `app_id`: exact name, name
without a leading `waydroid.`, then `default`.

Coordinates are **fractions of the virtual screen** (`0.0`–`1.0`), never pixels,
so they are independent of the configured resolution and window scale.

Binding types:

```jsonc
{ "type": "tap", "key": "KEY_J", "x": 0.82, "y": 0.80, "hold": 0 }
// hold 0: press until the key is released; hold > 0: fixed ms press

{ "type": "swipe", "key": "KEY_SHIFT",
  "from": [0.5, 0.45], "to": [0.5, 0.28], "ms": 160 }

{ "type": "joystick", "x": 0.15, "y": 0.78, "radius": 0.09,
  "keys": { "KEY_W": [0, -1], "KEY_S": [0, 1], "KEY_A": [-1, 0], "KEY_D": [1, 0] } }
// radius is a fraction of virtual height; first touch lands on the centre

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

Key names are evdev names (`KEY_A`, `KEY_SPACE`, ...), resolved with libevdev.
Up to 9 keymap touches can be active at once; touch id 0 is reserved for the
left mouse button acting as a finger.

## Status

Early. The compositor and the keymap engine build and are covered by a headless
test (`make -C build` plus the command in `tests/keymap_test.c`). The included
`com.netease.tom.json` is a small example, not a full MuMu layout.

## Not doing

- Global keyboard capture based on window focus guessing
- Touch injection over adb/scrcpy
- Creating a virtual touch device on the host
- Patching Waydroid upstream or its vendor image

## License

MIT. See `LICENSE`.
