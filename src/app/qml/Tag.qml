import QtQuick
import WinShun

// A small tag beside a name, in the accent colour: 随包, AI (PluginCard);
// in green, tone "success": 官方, a plugin of Win顺's own; or in warm amber,
// tone "caution": pricing badges (含付费 / 付费买断) on plugin library cards.
Rectangle {
    id: tag

    property string text
    property string tone: "accent" // "accent" | "success" | "caution"
    readonly property bool green: tone === "success"
    readonly property bool amber: tone === "caution"

    anchors.verticalCenter: parent ? parent.verticalCenter : undefined
    implicitWidth: label.implicitWidth + 12
    height: 20
    radius: Theme.smallControlRadius
    // Green / amber: tinted status color at 8–10 % (light) / 14–16 % (dark), ≥ 4.5:1 on every style's card.
    color: tag.green ? Qt.rgba(Theme.success.r, Theme.success.g, Theme.success.b, Theme.dark ? 0.14 : 0.08)
         : tag.amber ? Qt.rgba(Theme.caution.r, Theme.caution.g, Theme.caution.b, Theme.dark ? 0.16 : 0.10)
         : Theme.badge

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
        color: tag.green ? Theme.success : tag.amber ? Theme.caution : Theme.accent
        font.pixelSize: 12
    }
}
