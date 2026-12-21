#!/bin/sh
# Miyu WL installer: the ordinary "clone, run, done" path.
#
#   ./install.sh            build, test and install to /usr
#   ./install.sh --prefix ~/.local
#   ./install.sh --no-build   use an existing ./build
#
# Arch: installs missing packages with pacman and builds wlroots 0.21 from
# source when the repository does not have it yet.
set -eu

PREFIX="${PREFIX:-/usr}"
NO_BUILD=0
ASSUME_YES=0
while [ $# -gt 0 ]; do
	case "$1" in
	--prefix=*) PREFIX="${1#--prefix=}" ;;
	--prefix)
		shift
		[ $# -gt 0 ] || { echo "install.sh: --prefix needs a path" >&2; exit 2; }
		PREFIX="$1"
		;;
	--no-build) NO_BUILD=1 ;;
	-y|--yes) ASSUME_YES=1 ;;
	-h|--help)
		sed -n '2,9p' "$0" | sed 's/^# \{0,1\}//'
		exit 0
		;;
	*)
		echo "install.sh: unknown option $1" >&2
		exit 2
		;;
	esac
	shift
done

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cd "$ROOT"

say() { printf '\033[1;34m==>\033[0m %s\n' "$*"; }
warn() { printf '\033[1;33m==>\033[0m %s\n' "$*" >&2; }

# ---- 1. dependencies -------------------------------------------------------
if command -v pacman >/dev/null 2>&1; then
	need=""
	for spec in \
		"cmake:cmake" "pkg-config:pkgconf" "wayland-scanner:wayland" \
		"xkbcommon:pkg" "libevdev:pkg" "cairo:pkg" "pango:pkg" "pixman-1:pkg" \
		"json-c:pkg"; do
		name=${spec%%:*}
		kind=${spec##*:}
		case "$kind" in
		pkg) pkg-config --exists "$name" 2>/dev/null || need="$need $name" ;;
		*) command -v "$name" >/dev/null 2>&1 || need="$need $name" ;;
		esac
	done
	# python3 + PySide6 for the console UI
	command -v python3 >/dev/null 2>&1 || need="$need python"
	python3 -c 'import PySide6' 2>/dev/null || need="$need pyside6"
	if ! pkg-config --exists wlroots-0.21 2>/dev/null && ! ldconfig -p 2>/dev/null | grep -q 'libwlroots-0\.21'; then
		need="$need wlroots-0.21"
	fi

	if [ -n "$need" ]; then
		say "missing dependencies:$need"
		pkgs=""
		for n in $need; do
			case "$n" in
			xkbcommon) pkgs="$pkgs libxkbcommon" ;;
			json-c) pkgs="$pkgs json-c" ;;
			cairo) pkgs="$pkgs cairo" ;;
			pango) pkgs="$pkgs pango" ;;
			pixman-1) pkgs="$pkgs pixman" ;;
			libevdev) pkgs="$pkgs libevdev" ;;
			cmake) pkgs="$pkgs cmake" ;;
			pkgconf) pkgs="$pkgs pkgconf" ;;
			wayland) pkgs="$pkgs wayland" ;;
			python) pkgs="$pkgs python" ;;
			pyside6) pkgs="$pkgs pyside6" ;;
			wlroots-0.21) ;; # built below
			*) pkgs="$pkgs $n" ;;
			esac
		done
		if [ "$ASSUME_YES" = 1 ] || [ -t 0 ]; then
			printf 'Install these with pacman? [%s] (Y/n) ' "$pkgs"
			read -r ans
			case "$ans" in
			""|y|Y|yes) SUDO=""; [ "$(id -u)" = 0 ] || SUDO="sudo"; $SUDO pacman -S --needed --noconfirm $pkgs ;;
			*) warn "skipping pacman install" ;;
			esac
		else
			warn "run: sudo pacman -S --needed$pkgs"
		fi
	fi

	if ! pkg-config --exists wlroots-0.21 2>/dev/null; then
		say "wlroots 0.21 is not installed; building it from source (needs meson, ninja, git)"
		command -v meson >/dev/null 2>&1 || { SUDO=""; [ "$(id -u)" = 0 ] || SUDO="sudo"; $SUDO pacman -S --needed --noconfirm meson ninja git base-devel wayland-protocols vulkan-headers vulkan-icd-loader; }
		if [ ! -d "$ROOT/.cache/wlroots" ]; then
			mkdir -p "$ROOT/.cache"
			git clone --depth 1 https://gitlab.freedesktop.org/wlroots/wlroots.git "$ROOT/.cache/wlroots"
		fi
		meson setup "$ROOT/.cache/wlroots/build" "$ROOT/.cache/wlroots" --prefix=/usr \
			-Dexamples=false -Dtests=false -Dbuildtype=release >/dev/null
		meson compile -C "$ROOT/.cache/wlroots/build"
		SUDO=""; [ "$(id -u)" = 0 ] || SUDO="sudo"
		$SUDO meson install -C "$ROOT/.cache/wlroots/build"
	fi
else
	say "non-pacman system: make sure wlroots 0.21, wayland, xkbcommon, json-c, libevdev, cairo, pango, pixman and PySide6 are installed"
fi

# ---- 2. build --------------------------------------------------------------
if [ "$NO_BUILD" = 0 ]; then
	say "building miyu-wl"
	cmake -B build -S . -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PREFIX"
	cmake --build build -j"$(nproc 2>/dev/null || echo 2)"
	say "running tests"
	ctest --test-dir build --output-on-failure
fi

# ---- 3. install ------------------------------------------------------------
SUDO=""; [ "$(id -u)" = 0 ] || SUDO="sudo"
if [ "$PREFIX" = "/usr" ] || [ "$PREFIX" = "/usr/local" ]; then
	say "installing to $PREFIX"
	$SUDO cmake --install build
	command -v update-desktop-database >/dev/null 2>&1 && $SUDO update-desktop-database "$PREFIX/share/applications" >/dev/null 2>&1 || true
	command -v gtk-update-icon-cache >/dev/null 2>&1 && $SUDO gtk-update-icon-cache -q -t "$PREFIX/share/icons/hicolor" >/dev/null 2>&1 || true
else
	say "installing to $PREFIX"
	cmake --install build
fi

say "done. Start the console with: miyu-wl-ui"
say "or use the launcher entry: Miyu WL Console"
