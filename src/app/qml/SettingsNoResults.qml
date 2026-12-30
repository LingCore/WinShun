import QtQuick
import WinShun

// The settings searched for something that is none of them (SettingsWindow):
// said, with what it may be instead.
Column {
    id: noResults

    required property string query
    required property SettingsEditor editor
    required property real dpr
    property var pluginMatches: []

    signal pluginPicked(string pluginId)

    // What it may be instead: a setting of Windows (as the
    // launcher finds them), such as 蓝牙 or 显示器. Depends on
    // Theme.dark so place/app icons switch /light <-> /dark live.
    readonly property var windowsSettings: !visible ? []
        : Theme.dark ? noResults.editor.findWindowsSettings(noResults.query, 3)
                     : noResults.editor.findWindowsSettings(noResults.query, 3)
    readonly property bool hasPlugins: pluginMatches && pluginMatches.length > 0

    spacing: 8

    Text {
        width: parent.width
        text: qsTr("没有找到“%1”相关的设置").arg(noResults.query.replace(/\s+/g, " ").trim())
        textFormat: Text.PlainText
        color: Theme.text
        font.pixelSize: Theme.fontTitle
        elide: Text.ElideRight
    }
    Text {
        visible: !noResults.hasPlugins && noResults.windowsSettings.length === 0
        width: parent.width
        text: qsTr("换个说法、少输几个字，或者用拼音首字母试试，例如 jtb 找“剪贴板”")
        color: Theme.subtext
        font.pixelSize: Theme.fontCaption
        wrapMode: Text.Wrap
    }
    SettingsPluginMatches {
        visible: noResults.hasPlugins
        width: parent.width
        dpr: noResults.dpr
        heading: qsTr("要找的功能可能在插件库里：")
        items: noResults.pluginMatches
        onPluginPicked: (pluginId) => noResults.pluginPicked(pluginId)
    }
    Text {
        visible: noResults.windowsSettings.length > 0
        width: parent.width
        topPadding: noResults.hasPlugins ? 8 : 0
        text: qsTr("要找的可能是 Windows 的设置：")
        color: Theme.subtext
        font.pixelSize: Theme.fontCaption
        wrapMode: Text.Wrap
    }
    Item {
        visible: noResults.windowsSettings.length > 0
        width: parent.width
        height: windowsList.implicitHeight

        Hook { // the style's card (Theme.cardPart)
            anchors.fill: parent
            part: Theme.cardPart
            dpr: noResults.dpr
        }

        Column {
            id: windowsList
            width: parent.width

            Repeater {
                model: noResults.windowsSettings

                delegate: Item { // opens it, as the launcher does
                    id: windowsRow

                    required property int index
                    required property var modelData

                    width: windowsList.width
                    height: 52

                    Hook { // under the mouse: the style's highlight (Theme.rowHighlight)
                        anchors.fill: parent
                        anchors.margins: Theme.edge(noResults.dpr) // inside the card's border
                        part: windowsArea.containsMouse ? Theme.rowHighlight : null
                        hovered: true
                        role: "panel"
                        dpr: noResults.dpr
                    }
                    Hook { // between the rows (Theme.separator)
                        x: Theme.edge(noResults.dpr) // inside the card's border
                        width: parent.width - 2 * x
                        height: Theme.edge(noResults.dpr)
                        part: windowsRow.index > 0 ? Theme.separator : null
                        extra: ({ card: true })
                        dpr: noResults.dpr
                    }
                    Item {
                        id: windowsIcon
                        x: 18
                        anchors.verticalCenter: parent.verticalCenter
                        width: 24
                        height: 24

                        Image { // whole device pixels, unsmoothed (see ResultRow)
                            readonly property real dpr: noResults.dpr
                            readonly property int pixels: Math.round(windowsIcon.width * dpr)

                            x: 1 / 64
                            y: 1 / 64
                            width: pixels / dpr
                            height: pixels / dpr
                            source: windowsRow.modelData.icon
                            sourceSize.width: pixels / dpr
                            sourceSize.height: pixels / dpr
                            smooth: false
                            asynchronous: true
                            fillMode: Image.PreserveAspectFit
                        }
                    }
                    Text {
                        anchors.left: windowsIcon.right
                        anchors.leftMargin: 12
                        anchors.right: windowsChevron.left
                        anchors.rightMargin: 12
                        anchors.verticalCenter: parent.verticalCenter
                        text: windowsRow.modelData.name
                        textFormat: Text.PlainText
                        color: Theme.text
                        font.pixelSize: Theme.fontBody
                        elide: Text.ElideRight
                    }
                    Glyph {
                        id: windowsChevron
                        anchors.right: parent.right
                        anchors.rightMargin: 18
                        anchors.verticalCenter: parent.verticalCenter
                        glyph: "\uE76C" // ChevronRight
                        size: 14
                    }
                    MouseArea {
                        id: windowsArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: noResults.editor.openWindowsSetting(windowsRow.modelData.command)
                    }
                }
            }
        }
    }
}
