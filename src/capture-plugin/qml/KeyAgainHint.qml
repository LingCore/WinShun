pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// "再按一次 Ctrl+Alt+A 截图" (截图设置 "游戏和全屏程序里按截图快捷键" at 再按一次):
// a capture hotkey pressed in a game or over a full-screen program does
// nothing but show this for as long as the second press counts (GameGuard.h's
// kKeyAgainMs). At the top of that screen, away from a game's crosshair and
// its bars below. It never takes the focus and the mouse goes through it:
// the game keeps its keys and its clicks. Not shown over exclusive full
// screen (keyAgainHintShown), where a window cannot stand.
Window {
    id: hint

    required property WindowFrame frame
    property string key // "Ctrl+Alt+A"
    property string what // "截图"
    readonly property real dpr: Screen.devicePixelRatio

    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.WindowDoesNotAcceptFocus
           | Qt.WindowTransparentForInput
    color: Theme.backdrop && SystemTheme.materials ? "transparent" : Theme.background
    title: qsTr("再按一次") // Qt adds " - Win顺"
    width: Math.ceil(words.implicitWidth) + 32
    height: [40, 44, 48][Theme.step]

    Text {
        id: words
        objectName: "keyAgainWords"
        anchors.centerIn: parent
        textFormat: Text.StyledText
        text: qsTr("再按一次 <b>%1</b> %2").arg(hint.key).arg(hint.what)
        color: Theme.text
        font.pixelSize: Theme.uiBody
    }

    WindowEdge {
        fill: Theme.background
    }
}
