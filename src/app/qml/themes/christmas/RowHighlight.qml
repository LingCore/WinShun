import QtQuick

// Warm festive row highlight: cozy champagne/ember fill, delicate warm border
// rim, and a crimson-to-gold vertical indicator pill on the left edge.
Rectangle {
    id: part

    property QtObject look: null
    property bool selected: false
    property bool hovered: false
    property bool current: false
    property string role
    property real position: 0
    property real dpr: 1

    readonly property bool menu: role === "menu"

    function snap(v) { return Math.round(v * dpr) / dpr }
    function edge() { return look ? look.edge(dpr) : 1 }

    radius: !look ? 0 : menu ? look.menuItemRadius : look.rowRadius
    color: !look ? "transparent"
           : menu ? (selected || hovered ? look.menuHover : Qt.rgba(look.menuHover.r, look.menuHover.g, look.menuHover.b, 0))
           : selected ? look.accentTint : hovered ? look.hover
           : Qt.rgba(look.hover.r, look.hover.g, look.hover.b, 0)
    border.width: !menu && selected && look ? edge() : 0
    border.color: !menu && selected && look ? look.rowSelectedEdge : "transparent"

    Rectangle {
        id: pill
        visible: !part.menu && (part.selected || part.current)
        x: 0
        width: part.snap(3)
        height: Math.min(18, part.height - 8)
        y: part.snap((part.height - height) / 2)
        radius: part.look ? part.look.pill(width) : 0
        gradient: Gradient {
            GradientStop { position: 0.0; color: part.look ? part.look.accentGold : "transparent" }
            GradientStop { position: 1.0; color: part.look ? part.look.accentLine : "transparent" }
        }
        transform: Scale { id: grow; origin.y: pill.height / 2 }
    }

    readonly property bool animate: part.look !== null && part.look.animations && (part.Window.window?.visible ?? false)
    NumberAnimation {
        id: pop
        target: grow
        property: "yScale"
        from: 0.35
        to: 1
        duration: part.look ? part.look.animMove : 0
        easing.type: Easing.OutCubic
    }
    onPositionChanged: if (pill.visible && animate) pop.restart()
    onSelectedChanged: if (pill.visible && animate) pop.restart()
}
