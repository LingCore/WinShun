import QtQuick
import QtQuick.Shapes

// Check box mark/dash for brand/Toggle.qml, created only when kind === "check".
Shape {
    required property var sw

    visible: sw.isCheck && sw.lit
    anchors.fill: parent
    preferredRendererType: Shape.CurveRenderer

    ShapePath {
        fillColor: "transparent"
        strokeColor: sw.look ? sw.look.neutralFillInk : "transparent"
        strokeWidth: 1.6
        capStyle: ShapePath.RoundCap
        joinStyle: ShapePath.RoundJoin
        PathSvg {
            readonly property real s: sw.height / 20
            path: sw.mixed ? "M" + 6 * s + " " + 10 * s + "H" + 14 * s
                           : "M" + 5.5 * s + " " + 10.25 * s + "L" + 8.5 * s + " " + 13.25 * s + "L" + 14.5 * s + " " + 7 * s
        }
    }
}
