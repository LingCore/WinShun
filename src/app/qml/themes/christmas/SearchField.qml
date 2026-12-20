import QtQuick

// Warm holiday search field: flat in launcher (Main.qml / Panel.qml already
// draw the single Theme.layerEdge divider beneath the bar); warm card surface
// with festive focus ring in clipboard and settings search boxes.
Item {
    id: part

    property QtObject look: null
    property bool flat: false
    property bool focused: false
    property bool hovered: false
    property real corner: -1
    property real dpr: 1

    readonly property color textColor: look ? look.text : "transparent"
    readonly property color placeholderColor: look ? look.faint : "transparent"
    readonly property color caretColor: look ? look.accentLine : "transparent"
    readonly property color iconColor: look ? look.subtext : "transparent"

    function edge(): real { return look ? look.edge(dpr) : 1 }

    Rectangle {
        anchors.fill: parent
        visible: !part.flat && part.look !== null
        radius: !part.look ? 0 : part.corner >= 0 ? part.corner : part.look.fieldRadius
        color: !part.look ? "transparent"
               : part.focused ? part.look.inputFocused
               : part.hovered ? part.look.controlHover : part.look.control
        border.width: part.edge()
        border.color: !part.look ? "transparent"
                      : part.focused ? part.look.accentLine : part.look.controlBorder
    }
}
