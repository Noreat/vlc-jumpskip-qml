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

- `patches/0001-slider-segments-overlay.patch` adds the colored overlay to
  `SliderBar.qml`.
- `qml/JumpskipSegments.qml` is the standalone prototype of the same overlay.
- `docs/DESIGN.md` describes the C++ singleton, its registration, the settings
  and the auto-skip loop.

The patch applies to current `master` but shows nothing yet: `Jumpskip` is not
registered. That is the next step.

## Apply

```sh
git clone --depth 1 https://github.com/videolan/vlc.git vlc4
cd vlc4
/path/to/vlc-jumpskip-qml/scripts/apply.sh .
meson setup build     # VLC 4 uses Meson
ninja -C build
```

`scripts/check.sh` downloads the current `SliderBar.qml` from `master` and
verifies that the patch still applies.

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
