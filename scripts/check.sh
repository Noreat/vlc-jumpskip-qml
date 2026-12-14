#!/bin/sh
# Checks the QML patch against the current VLC master SliderBar.qml.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT INT TERM

mkdir -p "$TMP/modules/gui/qt/player/qml"
curl -fsSL -o "$TMP/modules/gui/qt/player/qml/SliderBar.qml" \
    https://raw.githubusercontent.com/videolan/vlc/master/modules/gui/qt/player/qml/SliderBar.qml

cd "$TMP"
patch -p1 --batch --dry-run < "$ROOT/patches/0001-slider-segments-overlay.patch"
echo "QML patch applies to current VLC master"
