// Standalone prototype of the segment overlay used by the SliderBar patch.
// It expects a list of { kind, startPosition, endPosition } objects where the
// positions are normalized to 0..1.
import QtQuick

Item {
    id: root

    property var segments: []
    property real barHeight: 5
    property real radius: 1
    property real opacityFactor: 0.85

    function segmentColor(kind) {
        switch (kind) {
        case "intro":   return "#E0A030"
        case "recap":   return "#4A80D0"
        case "outro":   return "#D05050"
        case "preview": return "#50A050"
        default:        return "#8050B0"
        }
    }

    Repeater {
        model: root.segments

        delegate: Rectangle {
            required property var modelData

            readonly property real _start: Math.max(0.0, Math.min(1.0, modelData.startPosition))
            readonly property real _end: Math.max(_start, Math.min(1.0, modelData.endPosition))

            x: _start * root.width
            width: Math.max(2, (_end - _start) * root.width)
            height: root.barHeight
            y: 0
            radius: root.radius
            color: root.segmentColor(modelData.kind)
            opacity: root.opacityFactor
        }
    }
}
