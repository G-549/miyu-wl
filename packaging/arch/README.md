# Arch packaging

The PKGBUILD installs the compositor, keymaps, man page, desktop entry, systemd
user unit and shell completions.

```sh
cd packaging/arch
makepkg -si
```

For publishing to the AUR, generate `.SRCINFO` with `makepkg --printsrcinfo`
after the first tag exists and replace the placeholder checksum with the real
`sha256sum`.
