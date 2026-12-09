pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// Search-only page header shown above the first matching SettingsSection of a page.
Item {
    required property SettingsSection section

    anchors.fill: parent

    Glyph {
        id: pageGlyph
        x: 0 // its container on the edge the card below starts at
        anchors.verticalCenter: parent.verticalCenter
        glyph: section.pageInfo?.glyph ?? ""
        size: 18
        color: Theme.text
    }
    Text {
        anchors.left: pageGlyph.right
        anchors.leftMargin: 10
        anchors.right: pageLink.left
        anchors.rightMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        text: section.pageInfo?.title ?? ""
        color: Theme.text
        font.pixelSize: Theme.fontTitle
        font.weight: Theme.fontStrong
        elide: Text.ElideRight
    }
    Text { // leaves the search for the whole page
        id: pageLink
        anchors.right: parent.right
        anchors.rightMargin: 4
        anchors.verticalCenter: parent.verticalCenter
        text: qsTranslate("SettingsSection", "在“%1”中查看").arg(section.pageInfo?.title ?? "") + "  ›"
        color: linkArea.pressed ? Theme.subtext : Theme.accent
        font.pixelSize: Theme.fontCaption
        font.underline: linkArea.containsMouse

        MouseArea {
            id: linkArea
            anchors.fill: parent
            anchors.margins: -4
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: section.column.openPage(section.page, section.tab)
        }
    }
}
