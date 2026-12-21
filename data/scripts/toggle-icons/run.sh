#!/bin/sh
# Toggle ~/.local/share/applications/waydroid.*.desktop files
set -eu
D="/home/${WAYDROID_USER:-$(id -un)}/.local/share/applications"
mkdir -p "$D"
N=$(ls "$D"/waydroid.*.desktop 2>/dev/null | wc -l)
if [ "$N" -gt 0 ]; then
  mkdir -p "$D/waydroid-icons-hidden"
  mv "$D"/waydroid.*.desktop "$D/waydroid-icons-hidden/" 2>/dev/null || true
  echo "hidden $N icons"
else
  if [ -d "$D/waydroid-icons-hidden" ]; then
    mv "$D/waydroid-icons-hidden"/waydroid.*.desktop "$D/" 2>/dev/null || true
  fi
  echo "restored icons"
fi
update-desktop-database "$D" 2>/dev/null || true
