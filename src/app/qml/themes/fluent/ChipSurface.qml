import QtQuick

// chipSurface: a chip to pick (the type strip, the clipboard's groups, a
// filter). Fluent's: nothing at rest, a hover fill, the accent fill when
// chosen; 不限 (isAll), the resting choice, chosen is neutral. On a filled
// chip the part itself supplies white foreground and iconColor so no host
// can ever render dark text or a dark glyph on accentFill.
Rectangle {
    id: part

    property QtObject look: null
    property bool checked: false
    property bool hovered: false
    property bool pressed: false
    property bool isAll: false
    property int hueIndex: -1
    property real dpr: 1

    readonly property bool filled: checked && !isAll
    readonly property var foreground: !look ? undefined : filled ? look.accentText : undefined
    readonly property var iconColor: foreground

    radius: look ? look.chipRadius : 0
    color: !look ? "transparent"
           : checked ? (isAll ? look.chipRest : pressed ? Qt.darker(look.accentFill, 1.15) : look.accentFill)
           : pressed ? look.pressed : hovered ? look.hover
           : Qt.rgba(look.hover.r, look.hover.g, look.hover.b, 0)

    Behavior on color { ColorAnimation { duration: 120 } }
}
