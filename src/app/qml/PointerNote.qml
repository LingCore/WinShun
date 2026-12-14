pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// A few words by the pointer, gone by themselves: no focus, no clicks, no
// balloon to wait out (App::showPointerNote; GitHub #687, the drop pie's
// shortcut with nothing selected).
Window {
    id: note

    property string message: ""
    readonly property real dpr: Screen.devicePixelRatio

    function present(words: string) {
        message = words
        gone.restart()
    }

    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.WindowDoesNotAcceptFocus | Qt.WindowTransparentForInput
    color: Theme.menuBackground
    width: Math.ceil(label.implicitWidth) + 24
    height: Math.ceil(label.implicitHeight) + 16

    Timer {
        id: gone
        interval: 1800
        onTriggered: note.visible = false
    }

    Text {
        id: label
        x: Theme.snap((note.width - width) / 2, note.dpr)
        y: Theme.snap((note.height - height) / 2, note.dpr)
        text: note.message
        textFormat: Text.PlainText
        color: Theme.text
        font.pixelSize: Theme.uiBody
    }
}
