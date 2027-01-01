pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// Uninstalled plugins from the plugin library that match the settings search:
// shown both in SettingsNoResults (when no setting fits) and below matching
// settings so searching "桌面" or "翻译" still surfaces the plugin.
Column {
    id: root

    required property var items
    required property real dpr
    property string heading: ""

    signal pluginPicked(string pluginId)

    spacing: 8
    Accessible.role: Accessible.Grouping
    Accessible.name: heading.length > 0 ? heading : qsTr("插件库里的相关功能")

    Text {
        visible: root.heading.length > 0
        width: parent.width
        text: root.heading
        textFormat: Text.PlainText
        color: Theme.subtext
        font.pixelSize: Theme.fontCaption
        wrapMode: Text.Wrap
    }

    Item {
        width: parent.width
        height: list.implicitHeight

        Hook { // the style's card (Theme.cardPart)
            anchors.fill: parent
            part: Theme.cardPart
            dpr: root.dpr
        }

        Column {
            id: list
            width: parent.width

            Repeater {
                model: root.items

                delegate: Item {
                    id: row

                    required property int index
                    required property var modelData

                    readonly property real edge: Theme.edge(root.dpr)
                    readonly property bool interactive: area.containsMouse || activeFocus

                    width: list.width
                    height: Theme.snap(rowContent.implicitHeight + 24, root.dpr)
                    activeFocusOnTab: true

                    Accessible.role: Accessible.Button
                    Accessible.name: row.modelData.name
                    Accessible.description: row.modelData.description
                    Accessible.onPressAction: root.pluginPicked(row.modelData.id)

                    Keys.onReturnPressed: root.pluginPicked(row.modelData.id)
                    Keys.onEnterPressed: root.pluginPicked(row.modelData.id)
                    Keys.onSpacePressed: root.pluginPicked(row.modelData.id)

                    Hook { // under the mouse: the style's highlight (Theme.rowHighlight)
                        anchors.fill: parent
                        anchors.margins: row.edge
                        part: area.containsMouse ? Theme.rowHighlight : null
                        hovered: true
                        role: "panel"
                        dpr: root.dpr
                    }

                    Hook { // between the rows (Theme.separator)
                        x: row.edge
                        width: parent.width - 2 * x
                        height: row.edge
                        part: row.index > 0 ? Theme.separator : null
                        extra: ({ card: true })
                        dpr: root.dpr
                    }

                    Rectangle { // keyboard focus
                        visible: row.activeFocus
                        anchors.fill: parent
                        anchors.margins: row.edge + 1
                        radius: Theme.insetCardRadius
                        color: "transparent"
                        border.width: 2
                        border.color: Theme.text
                    }

                    Item {
                        id: rowContent
                        x: 18
                        y: 12
                        width: parent.width - 36
                        implicitHeight: Math.max(texts.implicitHeight, trailing.implicitHeight, 24)
                        height: implicitHeight

                        Item {
                            id: iconBox
                            anchors.left: parent.left
                            y: Theme.snap((parent.height - height) / 2, root.dpr)
                            width: 24
                            height: 24

                            Image { // whole device pixels, unsmoothed (see SettingsNoResults)
                                readonly property int pixels: Math.round(iconBox.width * root.dpr)

                                x: 1 / 64
                                y: 1 / 64
                                width: pixels / root.dpr
                                height: pixels / root.dpr
                                source: row.modelData.icon
                                sourceSize.width: pixels / root.dpr
                                sourceSize.height: pixels / root.dpr
                                smooth: false
                                asynchronous: true
                                fillMode: Image.PreserveAspectFit
                            }
                        }

                        Column {
                            id: texts
                            anchors.left: iconBox.right
                            anchors.leftMargin: 12
                            anchors.right: trailing.left
                            anchors.rightMargin: 12
                            y: Theme.snap((parent.height - height) / 2, root.dpr)
                            spacing: 2

                            Row {
                                width: parent.width
                                height: Theme.snapUp(Math.max(nameText.implicitHeight,
                                                              officialTag.visible ? officialTag.height : 0,
                                                              pricingTag.visible ? pricingTag.height : 0), root.dpr)
                                spacing: 6

                                Text {
                                    id: nameText
                                    y: Theme.snap((parent.height - height) / 2, root.dpr)
                                    width: Math.max(0, Math.min(implicitWidth, parent.width
                                        - (officialTag.visible ? officialTag.width + parent.spacing : 0)
                                        - (pricingTag.visible ? pricingTag.width + parent.spacing : 0)))
                                    text: row.modelData.name
                                    textFormat: Text.PlainText
                                    color: Theme.text
                                    font.pixelSize: Theme.fontBody
                                    elide: Text.ElideRight
                                }

                                Tag {
                                    id: officialTag
                                    y: Theme.snap((parent.height - height) / 2, root.dpr)
                                    visible: !!row.modelData.official
                                    dpr: root.dpr
                                    tone: "success"
                                    text: qsTr("官方")
                                }

                                Tag {
                                    id: pricingTag
                                    y: Theme.snap((parent.height - height) / 2, root.dpr)
                                    visible: (row.modelData.pricingTag ?? "").length > 0
                                    dpr: root.dpr
                                    tone: "caution"
                                    text: row.modelData.pricingTag ?? ""
                                }
                            }

                            Text {
                                width: parent.width
                                visible: text.length > 0
                                text: row.modelData.description
                                textFormat: Text.PlainText
                                color: Theme.subtext
                                font.pixelSize: Theme.fontCaption
                                elide: Text.ElideRight
                            }
                        }

                        Row {
                            id: trailing
                            anchors.right: parent.right
                            y: Theme.snap((parent.height - height) / 2, root.dpr)
                            spacing: 6

                            Text {
                                y: Theme.snap((parent.height - height) / 2, root.dpr)
                                text: qsTr("去插件库查看")
                                textFormat: Text.PlainText
                                color: row.interactive ? Theme.accent : Theme.subtext
                                font.pixelSize: Theme.fontCaption
                            }

                            Glyph {
                                y: Theme.snap((parent.height - height) / 2, root.dpr)
                                iconName: "caret-right"
                                size: 14
                                color: row.interactive ? Theme.accent : Theme.subtext
                            }
                        }
                    }

                    MouseArea {
                        id: area
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.pluginPicked(row.modelData.id)
                    }
                }
            }
        }
    }
}
