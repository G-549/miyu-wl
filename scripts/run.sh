#!/bin/sh
# Run Waydroid against our own compositor.
#   scripts/run.sh [width] [height] [keymap_dir]
# The compositor is stateless: everything comes from arguments and env.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
BIN="${MIYU_WL:-$ROOT/build/miyu-wl}"
W="${1:-1920}"
H="${2:-1080}"
KM="${3:-$ROOT/keymaps}"
export WAYLAND_DISPLAY="${HOST_WAYLAND_DISPLAY:-wayland-1}"
"$BIN" -w "$W" -h "$H" -k "$KM" >"${MIYU_WL_LOG:-/tmp/miyu-wl.log}" 2>&1 &
PID=$!
sleep 2
if ! kill -0 "$PID" 2>/dev/null; then
  echo "miyu-wl exited early, see ${MIYU_WL_LOG:-/tmp/miyu-wl.log}" >&2
  exit 1
fi
# The compositor advertises its socket as WAYLAND_DISPLAY to its child; the
# socket name is printed in the log. Pass it to Waydroid.
CHILD_WS=$(sed -n 's/.*Running Wayland compositor on WAYLAND_DISPLAY=//p' "${MIYU_WL_LOG:-/tmp/miyu-wl.log}" | tail -n 1)
[ -n "$CHILD_WS" ] || { echo "no compositor socket in log" >&2; exit 1; }
export WAYLAND_DISPLAY="$CHILD_WS"
waydroid session stop >/dev/null 2>&1 || true
waydroid session start
echo "socket=$CHILD_WS pid=$PID"
