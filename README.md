# vlc-jumpskip-qml

JumpSkip for **VLC 4** (QML interface): colored intro/recap/outro segments on
the Qt Quick seek bar.

**Status: start / work in progress.** VLC 4 is `4.0.0-dev`, has no stable
release and its QML API can change. This repository begins with the seek bar
overlay; the C++ singleton that supplies the segments and does the automatic
skipping follows.

## What VLC 4 changes

VLC 3 used QWidgets; VLC 4 renders the interface with Qt Quick/QML. The seek
bar is `modules/gui/qt/player/qml/SliderBar.qml`. It already draws chapter
marks with a `Repeater` over `Player.chapters`, which is exactly the place
where colored segments belong.

QML alone cannot read the cache or query providers, so a small C++ side is
required: a `Jumpskip` singleton with a `segments` list. The overlay is written
so that it stays **inert** while that singleton does not exist.

## Current state

- `patches/0001-slider-segments-overlay.patch`: colored segment overlay,
  colored dashed previous-episode suggestions, multiple editable markers
  (F7 start, F8 end, F9 precise dialog, Ctrl+Shift/Alt+Left/Right nudge),
  draggable handles, pending markers (solid bar + white dashed outline),
  local submission queue, media-data dialog with automatic completion,
  context menus, automatic skipping and the settings dialog.
- `patches/0002-meson-jumpskip.patch`: builds the model and the vendored
  library, adds libcurl and the include paths.
- `src/jumpskipmodel.{hpp,cpp}`: `JumpskipModel` QML singleton. Loads the
  cache, resolves titles, queries providers and computes previous-episode
  suggestions in a worker thread; exposes `segments`, `suggestions`,
  `pending`/`pendingCount`, `autoSkip`, `skipTypes`; provides `submit()`,
  `sendPending()`, media overrides with `autoCompleteMedia()`; reads/writes
  `~/.config/vlc-jumpskip/config.ini` and the cache JSON files.
- `vendor/`: the libjumpskip sources.
- `qml/JumpskipSegments.qml`: standalone prototype of the overlay.

The model was compiled and tested standalone against Qt 6: it loads a cached
entry, normalizes the positions and emits `segmentsChanged`. A full VLC 4
build is what `scripts/build.sh` automates (see below).

## Prebuilt package (Debian 13 / trixie, amd64)

The [latest release](https://github.com/Noreat/vlc-jumpskip-qml/releases)
contains `vlc-jumpskip-qml_4.0.0~git20261214_amd64.deb`, a complete VLC
4.0.0-dev built with the integration:

```sh
sudo apt install ./vlc-jumpskip-qml_4.0.0~git20261214_amd64.deb
```

It bundles VLC, libvlc, the plugins and a `ld.so.conf.d` entry for VLC's
private libraries, and replaces the distribution's VLC packages.

## Build

VLC 4 needs **Qt >= 6.8** and **Meson >= 1.10**. The script installs the
packages when needed and, if the host is too old, builds inside a
`debian:trixie` container:

```sh
./scripts/build-local.sh        # local build, no Docker (installs apt packages)
./scripts/build.sh              # auto: host if Qt/meson are new enough
MODE=docker ./scripts/build.sh  # always in Docker
MODE=host ./scripts/build.sh    # install packages on the host
VLC_DIR=/path/to/vlc ./scripts/build.sh   # use an existing tree
```

It downloads VLC `master`, copies `vendor/`, applies the patches and runs
`meson setup build -Dqt=enabled` plus `ninja`.

For a source tree only:

```sh
./scripts/apply.sh /path/to/vlc4
```

`scripts/check.sh` downloads the current `SliderBar.qml` and verifies that the
QML patch still applies.

## Data contract

The overlay expects one entry per segment:

```json
{ "kind": "intro", "startPosition": 0.0, "endPosition": 0.042 }
```

`kind` is `intro`, `recap`, `outro`, `preview` or `post_credits`; the positions
are normalized to the media length. The C++ singleton will compute them from
the cached `js_segment` timestamps and the current input length.

## Next steps

1. Vendor `libjumpskip` and add `modules/gui/qt/player/jumpskipmodel.{hpp,cpp}`
   with a `segments` property, registered as a QML singleton next to
   `MainCtx`/`Player`.
2. Update segments when the input or its length changes.
3. Add the seek bar context menu (skip, auto-skip, settings) and a QML settings
   dialog for the API keys.
4. Automatic skipping: timer on the player position, same rules as the VLC 3
   integration (microseconds for `Player.time`, seconds for the length).
5. Meson integration and a build script.

## Requirements

- VLC `master` (4.0.0-dev) source
- Meson, Ninja, Qt 6 development packages
- `jumpskipctl`-compatible cache (`~/.cache/vlc-jumpskip`)

## License

GPL-2.0-or-later, matching VLC.
