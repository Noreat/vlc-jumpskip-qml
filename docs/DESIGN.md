# Design: JumpSkip for VLC 4 (QML)

VLC 4 (`master`, 4.0.0-dev) uses Qt Quick. This document lists the concrete
integration points found in the source and the plan for the remaining steps.

## Seek bar

`modules/gui/qt/player/qml/SliderBar.qml`

- `T.ProgressBar` with a custom `background: Item`.
- Chapters are drawn with `Repeater { model: Player.chapters }` using
  `model.startPosition` / `model.endPosition` (normalized 0..1).
- The patch adds a second `Repeater` over `Jumpskip.segments` at the same
  place, before the background item closes.

The overlay section can also be moved into its own QML component once the
module has a registered QML directory.

## QML singleton

VLC 4 registers the QML globals in `modules/gui/qt/maininterface/`:

- `mainctx.hpp` / `mainctx.cpp`: `MainCtx` singleton
- `mainui.cpp`: registers the main interface types
- `player/player_controller.*`: `Player`, `PlayerControlbarModel`, ...

The JumpSkip model should follow the same pattern:

```
modules/gui/qt/player/jumpskipmodel.hpp
modules/gui/qt/player/jumpskipmodel.cpp
```

```cpp
class JumpskipModel : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QVariantList segments READ segments NOTIFY segmentsChanged)
    Q_PROPERTY(bool autoSkip READ autoSkip WRITE setAutoSkip NOTIFY autoSkipChanged)
public:
    ...
};
```

`segments` entries: `{ "kind": QString, "startPosition": double,
"endPosition": double }`.

Sources:

- input: `PlayerController::inputChanged` or `MainCtx::hasPlayer`
- length: `Player.length` (a `VLCTick`, microseconds)
- position: `Player.time` (microseconds)
- seek: `PlayerController::setTime` / `Player.jumpTo`

## Core library

Vendor `libjumpskip` (same sources as `vlc-jumpskip-native`):

- `util.c`, `http.c`, `config.c`, `media.c`, `segment.c`, `cache.c`,
  `providers.c`, `resolve.c`, jsmn
- populate on input change in a worker thread (`QThreadPool`/`QThread`)
- normalization: `startPosition = start / lengthSeconds`

## Auto-skip

VLC 4 stores `Player.time` in microseconds and the length in `VLCTick`
(microseconds). The VLC 3 integration had a unit bug here; use:

```cpp
double positionSeconds = Player.time / 1000000.0;
double lengthSeconds   = Player.length / 1000000.0;
// seek:
playerController->setTime(static_cast<vlc_tick_t>(endSeconds * 1000000.0));
```

Only skip segment kinds enabled in `~/.config/vlc-jumpskip/config.ini`
(`[skip] auto_skip`, `types`), and once per segment.

## Settings

QML dialog under `modules/gui/qt/player/qml/settings/` with fields for API
keys, priorities and skip types. It writes the same INI file the CLI reads.

## Build

VLC 4 uses Meson. New C++ sources must be added to the Qt module's
`meson.build`; QML files are picked up through the QML module definition. The
patch series will handle both once the C++ side exists.

## Open questions

- VLC 4.0 is unreleased; file layout and QML API may change.
- The QML module registration mechanism (`QML_ELEMENT` vs explicit
  `qmlRegisterSingletonInstance`) must follow the current tree.
- VLC 4 may replace `Player.length` semantics during the beta; verify units
  before shipping.
