import QtQuick
import WinShun

// A small tag beside a name, in the accent colour: 随包, AI (PluginCard); or in
// green, tone "success": 官方, a plugin of Win顺's own.
Rectangle {
    id: tag

    property string text
    property string tone: "accent" // or "success"
    readonly property bool green: tone === "success"

    anchors.verticalCenter: parent ? parent.verticalCenter : undefined
    implicitWidth: label.implicitWidth + 12
    height: 20
    radius: Theme.smallControlRadius
    // Green: success at 8 % (light) / 14 % (dark), the words ≥ 4.5:1 on it on every style's card.
    color: tag.green ? Qt.rgba(Theme.success.r, Theme.success.g, Theme.success.b, Theme.dark ? 0.14 : 0.08) : Theme.badge

    property real dpr: Screen.devicePixelRatio // a host with the window's can pass it (GitHub #111)
    function onPixel(v) { return Math.round(v * dpr) / dpr }

    Text {
        id: label
        x: tag.onPixel((tag.width - width) / 2)
        y: tag.onPixel((tag.height - height) / 2)
        width: Math.max(0, tag.width - 12)
        elide: Text.ElideRight
        textFormat: Text.PlainText
        text: tag.text
        color: tag.green ? Theme.success : Theme.accent
        font.pixelSize: 12
    }
}
