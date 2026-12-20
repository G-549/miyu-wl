# Contributing

Thanks for taking a look. The project is small: one compositor file, one keymap
engine file, and a test.

## Building and testing

```sh
cmake -B build -S .
cmake --build build
ctest --test-dir build --output-on-failure
./build/miyu-wl --version
WLR_BACKENDS=headless WLR_RENDERER=pixman \
  ./build/miyu-wl --width 1280 --height 720 --startup true
```

Dependencies: `wlroots` 0.21, `wayland-server`, `libxkbcommon`, `json-c`,
`libevdev`, `cmake`, `pkg-config`.

## Style

- C11, tabs for indentation, keep functions small and obvious.
- Comments explain *why*, not *what*.
- No new dependencies unless they are already in the Arch base repos.
- The program stays stateless: no config files of its own beyond keymaps.

## Pull requests

- One change per PR.
- Test what you touched; include the command you ran in the description.
- Update `CHANGELOG.md` under an `Unreleased` heading.
- Do not touch Waydroid upstream, vendor images or the kernel.

## Reporting bugs

Use the issue templates. For display or input issues, include: desktop
(Wayland compositor and version), GPU, miyu-wl version, the command line, and
the log (`--log-level debug`).
