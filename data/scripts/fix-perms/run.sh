#!/bin/sh
# chmod 777 on Waydroid's Android data and obb dirs (as root through the helper).
set -eu
D="/home/${WAYDROID_USER:-$(id -un)}/.local/share/waydroid/data"
[ -d "$D" ] || exit 0
chmod 777 "$D" "$D/media" "$D/media/0" 2>/dev/null || true
find "$D/media/0" -maxdepth 3 -type d -exec chmod 777 {} + 2>/dev/null || true
echo "permissions fixed under $D/media/0"
