#!/bin/sh
set -eu
OUT="/home/${WAYDROID_USER:-$(id -un)}/Desktop"
mkdir -p "$OUT"
cp /var/lib/waydroid/waydroid.log "$OUT/waydroid-$(date +%Y%m%d-%H%M%S).log" 2>/dev/null || true
echo "logs saved to $OUT"
