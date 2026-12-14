#!/bin/sh
# Builds VLC 4 with the JumpSkip QML integration on the local machine.
#
# Requires Qt >= 6.8, Meson >= 1.10 and the VLC build dependencies. Missing
# apt packages are installed (as root or via sudo); Meson is installed into a
# private virtualenv when the system version is too old.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 2)}
SRC=${VLC_DIR:-${TMPDIR:-/tmp}/vlc-jumpskip-qml-src}

usage() {
    cat <<USAGE
usage: [VLC_DIR=/path] [JOBS=n] $0

  VLC_DIR   existing VLC 4 source tree (default: clone master)
  JOBS      parallel build jobs (default: nproc)
USAGE
}

case ${1:-} in
    -h|--help) usage; exit 0 ;;
esac

need_root() {
    if [ "$(id -u)" -eq 0 ]; then
        "$@"
    elif command -v sudo >/dev/null 2>&1; then
        sudo "$@"
    else
        echo "error: need root (or sudo) for: $*" >&2
        exit 1
    fi
}

install_packages() {
    if ! command -v apt-get >/dev/null 2>&1; then
        echo "warning: no apt-get found, install the VLC build dependencies manually" >&2
        return
    fi
    need_root apt-get update
    need_root apt-get install -y \
        build-essential ninja-build pkg-config git curl python3-venv \
        qt6-base-dev qt6-declarative-dev qt6-base-private-dev qt6-declarative-private-dev \
        qt6-tools-dev qt6-shader-baker libcurl4-openssl-dev \
        flex bison libgcrypt20-dev \
        libavcodec-dev libavformat-dev libavutil-dev libswscale-dev libpostproc-dev \
        libxcb1-dev libxcb-composite0-dev libxcb-randr0-dev libxcb-render0-dev \
        libxcb-shm0-dev libxcb-xkb-dev libxcb-keysyms1-dev libxcb-damage0-dev \
        libxcb-xfixes0-dev libx11-xcb-dev \
        libwayland-dev wayland-protocols \
        libpulse-dev libasound2-dev libjack-jackd2-dev \
        libarchive-dev libdvdread-dev libdvdnav-dev libbluray-dev \
        libpng-dev libjpeg-dev libxml2-dev \
        libdbus-1-dev libsystemd-dev libudev-dev \
        libx11-dev libxext-dev libxinerama-dev libxpm-dev \
        libegl-dev libgles-dev libgl-dev libva-dev libplacebo-dev \
        libmtp-dev librist-dev
}

version_ge() {
    [ "$(printf '%s\n%s\n' "$2" "$1" | sort -V | head -n1)" = "$2" ]
}

qt_version() { pkg-config --modversion Qt6Core 2>/dev/null || echo 0; }
meson_version() { meson --version 2>/dev/null || echo 0; }

install_packages

if ! version_ge "$(qt_version)" "6.8"; then
    echo "error: Qt $(qt_version) is too old, VLC 4 needs >= 6.8" >&2
    echo "hint: use a distribution with Qt 6.8 (for example Debian trixie) or the Docker build: MODE=docker $(basename "$0")" >&2
    exit 1
fi

if ! version_ge "$(meson_version)" "1.10"; then
    echo "installing Meson 1.10 into $ROOT/.meson ..."
    python3 -m venv "$ROOT/.meson"
    "$ROOT/.meson/bin/pip" install -q "meson==1.10.0"
    PATH="$ROOT/.meson/bin:$PATH"
    export PATH
fi

if [ -z "${VLC_DIR:-}" ]; then
    echo "fetching VLC master into $SRC ..."
    git clone --depth 1 https://github.com/videolan/vlc.git "$SRC"
else
    SRC=$VLC_DIR
fi

"$ROOT/scripts/apply.sh" "$SRC"

echo "configuring ..."
( cd "$SRC" && meson setup build --buildtype=release -Dqt=enabled -Dlua=disabled )

echo "building with $JOBS jobs ..."
( cd "$SRC" && ninja -C build -j "$JOBS" )

echo
echo "built: $SRC/build/bin/vlc"
echo "run with: $SRC/build/bin/vlc --no-plugins-cache"
