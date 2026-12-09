pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// Detached non-activating popup window for HoverTip when the host window is too short.
Window {
    required property HoverTip tip

    objectName: "hoverTipWindow"
    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.WindowDoesNotAcceptFocus | Qt.WindowTransparentForInput
    color: Theme.menuBackground
    width: Math.ceil(tip.fullWidth)
    height: tip.bubble ? Math.ceil(tip.bubble.height) : 1
    visible: tip.shown && tip.anchor !== null && tip.anchor.Window.window !== null && tip.anchor.Window.window.visible
    Component.onCompleted: { tip.host.prepareMenuWindow(this); Qt.callLater(tip.place) }
}
