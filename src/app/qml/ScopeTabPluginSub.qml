pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Effects
import WinShun

// 全部 › [icon] 结束进程 plugin-command sub-chip inside a ScopeTabs tab, created on demand.
Item {
    id: root

    required property ScopeTabs tabs
    required property var tab

    readonly property int fullWidth: pluginChevron.width + pluginChip.width + 6

    x: tab.labelWidth - 8
    width: fullWidth
    height: tab.height
    opacity: tab.pluginOpen ? 1 : 0
    Behavior on opacity { enabled: tabs.animate; NumberAnimation { duration: 150 } }

    Glyph {
        id: pluginChevron
        anchors.verticalCenter: parent.verticalCenter
        width: 14
        glyph: "\uE76C" // ChevronRight
        size: 12
        color: Theme.faint
    }

    Rectangle { // current as long as it shows: the accent, as the smaller tab when current
        id: pluginChip
        anchors.left: pluginChevron.right
        anchors.leftMargin: 2
        anchors.verticalCenter: parent.verticalCenter
        width: 8 + pluginIconSlot.width + 6 + Math.ceil(pluginText.implicitWidth) + 8
        height: tabs.tabHeight - 8
        radius: Theme.controlRadius
        color: Theme.accentFill

        Item {
            id: pluginIconSlot
            objectName: "pluginIconSlot"
            x: 8
            anchors.verticalCenter: parent.verticalCenter
            width: 16
            height: 16

            Image { // as a row's icon (ResultRow.qml): its own device pixels, unsmoothed
                id: pluginImage
                // A glyph (Segoe or Phosphor) is drawn grey for a row: on the accent fill it must be white as the words are (a logo keeps its own).
                readonly property bool mono: tabs.pluginIcon.startsWith("image://fileicon/glyph/")
                                           || tabs.pluginIcon.startsWith("image://fileicon/ph/")
                readonly property real dpr: tabs.pixelRatio
                readonly property int pixels: Math.round(pluginIconSlot.width * dpr)

                x: 1 / 64
                y: 1 / 64
                width: pixels / dpr
                height: pixels / dpr
                source: tabs.pluginIcon
                visible: !mono
                sourceSize.width: pixels / dpr
                sourceSize.height: pixels / dpr
                smooth: false
                asynchronous: true
                fillMode: Image.PreserveAspectFit
            }
            MultiEffect {
                visible: pluginImage.mono
                x: pluginImage.x
                y: pluginImage.y
                width: pluginImage.width
                height: pluginImage.height
                source: pluginImage
                // Tinting retains the row icon's grey luminance. Lift the ink
                // to white (accentText) while keeping antialiased edges.
                brightness: 1
            }
        }

        Text {
            id: pluginText
            x: 8 + pluginIconSlot.width + 6
            y: tabs.onPixel((pluginChip.height - height) / 2)
            text: tabs.pluginLabel
            color: Theme.accentText
            font.pixelSize: tabs.captionSize
            font.weight: Theme.fontStrong
        }

        MouseArea {
            anchors.fill: parent
            anchors.margins: -4
            enabled: tab.pluginOpen
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: tabs.pluginClicked()
        }
    }
}
