import QtQuick
import QtQuick.Shapes

// Check box surface + ink mark for tactile/Toggle.qml, created only when kind === "check".
KeySurface {
    id: box

    required property var toggle

    visible: toggle.isCheck
    anchors.fill: parent
    corner: toggle.look ? (toggle.look?.smallControlRadius ?? 0) : 0
    hovered: toggle.hovered
    pressed: toggle.pressed
    checked: toggle.active && (toggle.checked || toggle.mixed)
    enabled: toggle.enabled
    dpr: toggle.dpr
    look: toggle.look

    Shape {
        visible: box.checked && toggle.look !== null
        anchors.centerIn: parent
        anchors.verticalCenterOffset: box.contentOffsetY
        width: 12
        height: 12
        preferredRendererType: Shape.CurveRenderer
        ShapePath {
            strokeColor: !toggle.look ? "transparent" : box.enabled ? (toggle.look?.ink ?? Qt.rgba(0, 0, 0, 0)) : (toggle.look?.ink3 ?? Qt.rgba(0, 0, 0, 0))
            strokeWidth: 1.75
            fillColor: "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: toggle.mixed ? "M2.5 6L9.5 6" : "M1.8 6.4L4.8 9.3L10.2 3.2" }
        }
    }
}
