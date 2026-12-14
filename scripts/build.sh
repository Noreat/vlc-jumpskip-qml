#!/bin/sh
# Downloads VLC 4 (master), applies JumpSkip and builds it.
#
# VLC 4 needs Qt >= 6.8 and Meson >= 1.10. If the host does not provide them,
# the script builds inside a Debian trixie container (Docker).
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
MODE=${MODE:-auto}
SRC=${VLC_DIR:-}
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 2)}

usage() {
    cat <<USAGE
usage: [MODE=host|docker|auto] [VLC_DIR=/path] $0

  MODE=auto     build on the host when Qt >= 6.8 and meson >= 1.10 are
                available, otherwise use Docker (default)
  MODE=host     install packages with apt-get (root) and build on the host
  MODE=docker   build in a debian:trixie container

  VLC_DIR       use an existing VLC source tree instead of downloading one
  JOBS          parallel build jobs
USAGE
}

qt_version() {
    pkg-config --modversion Qt6Core 2>/dev/null || echo 0
}

meson_version() {
    meson --version 2>/dev/null || echo 0
}

version_ge() { # version_ge A B
    [ "$(printf '%s\n%s\n' "$2" "$1" | sort -V | head -n1)" = "$2" ]
}

prepare_and_build() {
    dir=$1
    if [ -z "${VLC_DIR:-}" ]; then
        echo "fetching VLC master ..."
        git clone --depth 1 https://github.com/videolan/vlc.git "$dir"
    else
        dir=$VLC_DIR
    fi
    "$ROOT/scripts/apply.sh" "$dir"

    echo "configuring ..."
    ( cd "$dir" && meson setup build --buildtype=release -Dqt=enabled -Dlua=disabled )
    echo "building with $JOBS jobs ..."
    ( cd "$dir" && ninja -C build -j "$JOBS" )
    echo "built: $dir/build"
}

build_host() {
    if command -v apt-get >/dev/null 2>&1; then
        if [ "$(id -u)" -eq 0 ]; then
            apt-get update
            apt-get install -y build-essential ninja-build pkg-config git \
                qt6-base-dev qt6-declarative-dev qt6-base-private-dev qt6-declarative-private-dev \
                qt6-tools-dev qt6-shader-baker libcurl4-openssl-dev \
                flex bison libgcrypt20-dev libavcodec-dev libavformat-dev libavutil-dev \
                libswscale-dev libpostproc-dev libxcb1-dev libwayland-dev wayland-protocols \
                libpulse-dev libasound2-dev libarchive-dev libdvdnav-dev libbluray-dev \
                libdbus-1-dev libsystemd-dev libx11-dev libegl-dev libgles-dev libgl-dev
        else
            echo "run as root or install: build-essential meson ninja-build pkg-config git qt6-base-dev qt6-declarative-dev qt6-tools-dev libcurl4-openssl-dev" >&2
        fi
    fi
    prepare_and_build "${TMPDIR:-/tmp}/vlc-jumpskip-qml-src"
}

build_docker() {
    if ! command -v docker >/dev/null 2>&1; then
        echo "docker is required for MODE=docker" >&2
        exit 1
    fi
    docker run --rm -v "$ROOT:/mnt/jumpskip:ro" -w /build debian:trixie \
        bash -euc '
            apt-get update
            apt-get install -y build-essential ninja-build pkg-config git python3-venv \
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
            python3 -m venv /opt/meson
            /opt/meson/bin/pip install -q "meson==1.10.0"
            export PATH=/opt/meson/bin:$PATH
            git clone --depth 1 https://github.com/videolan/vlc.git /build/vlc
            /mnt/jumpskip/scripts/apply.sh /build/vlc
            cd /build/vlc
            meson setup build --buildtype=release -Dqt=enabled -Dlua=disabled
            ninja -C build -j '"$JOBS"'
        '
}

case ${1:-} in
    -h|--help) usage; exit 0 ;;
esac

case "$MODE" in
docker) build_docker ;;
host) build_host ;;
auto)
    if version_ge "$(qt_version)" "6.8" && version_ge "$(meson_version)" "1.10"; then
        build_host
    else
        echo "Qt $(qt_version) / meson $(meson_version) too old, using Docker"
        build_docker
    fi
    ;;
*) echo "unknown MODE=$MODE" >&2; usage >&2; exit 1 ;;
esac
