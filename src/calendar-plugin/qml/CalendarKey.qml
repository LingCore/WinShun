import QtQuick
import WinShun

FlatButton {
    id: key
    property string icon
    property string hint: text
    flat: true
    Accessible.role: Accessible.Button
    Accessible.name: hint
    Accessible.onPressAction: clicked()
    Glyph {
        anchors.centerIn: parent
        visible: key.icon.length > 0
        iconName: key.icon
        color: key.foreground
        size: 18
    }
    HoverTip {
        target: key.hovered && key.icon.length > 0 ? key : null
        text: key.hint
        dpr: key.dpr
    }
}
