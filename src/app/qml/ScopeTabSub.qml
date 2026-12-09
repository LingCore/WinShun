pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// 文件 › 文件夹 sub-chip inside a ScopeTabs tab, created only when subOf matches.
Item {
    id: root

    required property ScopeTabs tabs
    required property var tab

    readonly property int fullWidth: chevron.width + subChip.width + 6

    x: tab.labelWidth - 8
    width: fullWidth
    height: tab.height
    opacity: tab.open ? 1 : 0
    Behavior on opacity { enabled: tabs.animate; NumberAnimation { duration: 150 } }

    Glyph {
        id: chevron
        anchors.verticalCenter: parent.verticalCenter
        width: 14
        glyph: "\uE76C" // ChevronRight
        size: 12
        color: Theme.faint
    }

    Rectangle {
        id: subChip
        anchors.left: chevron.right
        anchors.leftMargin: 2
        anchors.verticalCenter: parent.verticalCenter
        width: Math.ceil(subText.implicitWidth) + 16
        height: tabs.tabHeight - 8
        radius: Theme.controlRadius
        color: tab.subCurrent ? Theme.accentFill : subArea.containsMouse ? Theme.chipHover : "transparent"

        Text {
            id: subText
            x: tabs.onPixel((subChip.width - width) / 2)
            y: tabs.onPixel((subChip.height - height) / 2)
            text: tabs.subLabel
            color: tab.subCurrent ? Theme.accentText : subArea.containsMouse ? Theme.text : Theme.subtext
            font.pixelSize: tabs.captionSize
            font.weight: tab.subCurrent ? Theme.fontStrong : Font.Normal
        }

        MouseArea {
            id: subArea
            anchors.fill: parent
            anchors.margins: -4 // easier to hit than the chip itself
            enabled: tab.open
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: tabs.activated(tab.subCurrent ? tab.index : tabs.subValue)
        }
    }
}
