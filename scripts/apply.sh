#!/bin/sh
# Applies the JumpSkip QML overlay to a VLC 4 source tree.
set -eu

VLC_DIR=${1:-}
if [ -z "$VLC_DIR" ] || [ ! -d "$VLC_DIR" ]; then
    echo "usage: $0 /path/to/vlc4-source" >&2
    exit 1
fi

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)

for patch in "$ROOT"/patches/*.patch; do
    [ -e "$patch" ] || continue
    if [ -d "$VLC_DIR/.git" ]; then
        ( cd "$VLC_DIR" && git apply --check "$patch" && git apply "$patch" )
    else
        ( cd "$VLC_DIR" && patch -p1 --batch --dry-run < "$patch" && patch -p1 --batch < "$patch" )
    fi
    echo "applied $(basename "$patch")"
done

echo "JumpSkip QML overlay applied to $VLC_DIR"
