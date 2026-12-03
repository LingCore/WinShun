pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// The search syntax page of the footer's help card (ShortcutTip, GitHub
// #516): SearchSyntax's groups in two columns side by side, each row an
// example in a key cap and what it does; a click on a row picks it (the card
// puts it in the search box). In the card's type, as its keys page.
Item {
    id: sheet

    property var groups: [] // SearchSyntax.groups()
    // The tallest it may be (the card on the screen): the columns scroll past it.
    property real maxHeight: Infinity
    signal picked(string example, bool replace)

    readonly property real dpr: Screen.devicePixelRatio
    readonly property int columnGap: 20
    readonly property int capPadding: 10 // a key cap's text inset, both sides together (ShortcutTip)
    readonly property int labelGap: 12
    readonly property int rowPadding: 6 // the highlight's reach past the row's ink, each side

    readonly property real columnsTop: intro.implicitHeight + 8
    // A few rows at least, however short the screen.
    readonly property real columnsRoom: Math.max(4 * (Theme.keycapHeight + 6), maxHeight - columnsTop)

    implicitWidth: Math.max(intro.implicitWidth, columns.implicitWidth)
    implicitHeight: columnsTop + scroll.height

    function onPixel(v) { return Math.round(v * dpr) / dpr }

    FontMetrics { id: capMetrics; font.pixelSize: Theme.menuCaptionSize }
    FontMetrics { id: textMetrics; font.pixelSize: Theme.menuTextSize }

    Text {
        id: intro
        objectName: "syntaxIntro"
        text: qsTr("点一下例子，就加到搜索框里")
        color: Theme.subtext
        font.pixelSize: Theme.menuCaptionSize
    }

    Flickable {
        id: scroll
        objectName: "syntaxScroll"
        y: sheet.columnsTop
        width: columns.implicitWidth
        height: Math.min(columns.implicitHeight, sheet.columnsRoom)
        contentWidth: columns.implicitWidth
        contentHeight: columns.implicitHeight
        boundsBehavior: Flickable.StopAtBounds
        interactive: contentHeight > height
        clip: interactive

        ListWheelScroll {
            view: scroll
            animate: SystemTheme.animations
        }

        Row {
            id: columns
            spacing: sheet.columnGap

            Repeater {
                model: 2

                Column {
                    id: column

                    required property int index
                    spacing: 4
                    readonly property var shown: sheet.groups.filter(group => group.column === column.index)
                    readonly property var rows: shown.reduce((all, group) => all.concat(group.rows), [])
                    // One cap width for the whole column: what the rows do starts at one edge.
                    readonly property real capWidth: Math.ceil(rows.reduce((width, row) => Math.max(width, capMetrics.advanceWidth(row.example)), 0)) + sheet.capPadding
                    readonly property real textWidth: Math.ceil(rows.reduce((width, row) => Math.max(width, textMetrics.advanceWidth(row.text)), 0))
                    readonly property real rowWidth: capWidth + sheet.labelGap + textWidth + 2 * sheet.rowPadding

                    Repeater {
                        model: column.shown

                        Column {
                            id: group

                            required property var modelData

                            Item { // the heading, as the keys page's
                                width: column.rowWidth
                                height: heading.implicitHeight + 6

                                Text {
                                    id: heading
                                    x: sheet.rowPadding
                                    anchors.bottom: parent.bottom
                                    anchors.bottomMargin: 2
                                    text: group.modelData.title
                                    color: Theme.subtext
                                    font.pixelSize: Theme.menuCaptionSize
                                    font.weight: Theme.fontStrong
                                }
                            }

                            Repeater {
                                model: group.modelData.rows

                                Item {
                                    id: row

                                    required property var modelData

                                    objectName: "syntaxRow"
                                    width: column.rowWidth
                                    height: Theme.keycapHeight + 6
                                    Accessible.role: Accessible.Button
                                    Accessible.name: row.modelData.example + " " + row.modelData.text

                                    MenuHighlight {
                                        anchors.fill: parent
                                        visible: rowArea.containsMouse
                                        dpr: sheet.dpr
                                    }

                                    Item { // the example, in a key cap as the keys page's keys
                                        id: cap
                                        x: sheet.rowPadding
                                        y: sheet.onPixel((row.height - height) / 2)
                                        width: capText.implicitWidth + sheet.capPadding
                                        height: Theme.keycapHeight

                                        Hook { // the style's key cap (Theme.keyHint): it only tells, never pressed
                                            id: capPart
                                            anchors.fill: parent
                                            part: Theme.keyHint
                                            dpr: sheet.dpr
                                        }

                                        Text {
                                            id: capText
                                            objectName: "syntaxExample"
                                            x: sheet.onPixel((cap.width - width) / 2)
                                            y: sheet.onPixel((cap.height - height) / 2 + capPart.out("contentOffsetY", 0))
                                            text: row.modelData.example
                                            textFormat: Text.PlainText
                                            color: rowArea.containsMouse ? Theme.text : capPart.out("foreground", Theme.subtext)
                                            font.pixelSize: Theme.menuCaptionSize
                                        }
                                    }

                                    Text {
                                        objectName: "syntaxText"
                                        x: sheet.rowPadding + column.capWidth + sheet.labelGap
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: row.modelData.text
                                        textFormat: Text.PlainText
                                        color: Theme.text
                                        font.pixelSize: Theme.menuTextSize
                                    }

                                    MouseArea {
                                        id: rowArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: sheet.picked(row.modelData.example, row.modelData.replace === true)
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    ListScrollBar {
        flickable: scroll
        x: scroll.width - width
        y: scroll.y
        height: scroll.height
        dpr: sheet.dpr
    }
}
