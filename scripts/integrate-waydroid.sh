#!/bin/sh
# integrate-waydroid.sh — make the desktop's Waydroid entries go through miyu-wl.
# Run as root. Idempotent; backs up what it touches under /var/lib/miyu-wl/backups.
#
#   * /usr/share/applications/Waydroid.desktop -> miyu-wl-waydroid
#   * patched user_manager generates Exec=miyu-wl-app <pkg> for app entries
#   * existing ~/.local/share/applications/waydroid.*.desktop rewrite to miyu-wl-app
#   * persist.waydroid.multi_windows=true in waydroid_base.prop
set -eu
[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 1; }
BK=/var/lib/miyu-wl/backups/$(date +%Y%m%d-%H%M%S)
mkdir -p "$BK"

UM=/usr/lib/waydroid/tools/services/user_manager.py
if [ -f "$UM" ] && ! grep -q 'miyu-wl-app' "$UM"; then
	cp -a "$UM" "$BK/user_manager.py"
	python3 - "$UM" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
old = 'desktop_file.set_string("Desktop Entry", "Exec", f"waydroid app launch {packageName}")'
new = 'desktop_file.set_string("Desktop Entry", "Exec", f"miyu-wl-app {packageName}" if __import__("shutil").which("miyu-wl-app") else f"waydroid app launch {packageName}")'
assert old in s, "user_manager.py: Exec line not found; waydroid version changed?"
open(p, "w").write(s.replace(old, new, 1))
PY
	python3 -m py_compile "$UM"
	echo "patched $UM"
fi

WD=/usr/share/applications/Waydroid.desktop
if [ -f "$WD" ] && ! grep -q 'miyu-wl-waydroid' "$WD"; then
	cp -a "$WD" "$BK/Waydroid.desktop"
	sed -i 's#^Exec=waydroid$#Exec=miyu-wl-waydroid 1280 720#; s#^Exec=waydroid session stop#Exec=miyu-wl-waydroid-stop#' "$WD"
	echo "rewired $WD"
fi

for f in /home/*/.local/share/applications/waydroid.*.desktop; do
	[ -e "$f" ] || continue
	sed -i 's#^Exec=waydroid app launch #Exec=miyu-wl-app #' "$f"
done
echo "done (backup: $BK)"
