#!/bin/sh
# Import test: copy a MuMu file into a temp dir and list the resulting scheme.
set -eu
BIN="${1:-./build/miyu-wl}"
DIR=$(mktemp -d)
trap 'rm -rf "$DIR"' EXIT
"$BIN" --import "$(dirname "$0")/fixtures/com.netease.tom-牛杰.json" --keymap-dir "$DIR"
"$BIN" --list-schemes --keymap-dir "$DIR" | grep -q '牛杰'
"$BIN" --check-keymaps --keymap-dir "$DIR" --scheme 牛杰
echo "import test passed"
