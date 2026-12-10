pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// The programs the entries were copied from, in the place of the categories
// while one is being named in the search ("@", "@wx"; GitHub #598): a chip
// each (Clipboard.sourceChoices), the one copied from last first, those the
// letters typed so far fit. A click names that program alone ("@微信") and
// the list is its entries; the one named already, clicked again, is taken
// out. Too many for the row: it scrolls, by the wheel or dragged.
Item {
    id: strip

    required property var clipboard
    property UiScale metrics: Theme.metrics
    readonly property real dpr: Screen.devicePixelRatio
    property real edge // the window's sizing border at its sides: a press there is Windows'

    signal chosen(string word) // a chip clicked: its "@name"

    implicitHeight: metrics.tabsHeight

    ListView {
        id: list
        objectName: "clipSourceChips"
        anchors.fill: parent
        // Not all the programs fit: room for the carets that say so (RowEnd),
        // inside the window's sizing border.
        readonly property real side: contentWidth > strip.width - 28 ? 14 + strip.edge : 14
        anchors.leftMargin: side
        anchors.rightMargin: side
        orientation: ListView.Horizontal
        spacing: 6
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        model: strip.clipboard.sourceChoices

        RowWheel {
            id: rowWheel
            view: list
        }

        delegate: Item {
            id: chip

            required property int index
            required property var modelData
            objectName: "clipSource" + index

            width: card.width
            height: list.height
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("%1，%2 条").arg(modelData.name).arg(modelData.count)
            Accessible.checkable: true
            Accessible.checked: modelData.chosen
            Accessible.onPressAction: strip.chosen(modelData.word)

            ClipTabChip {
                id: card
                y: Theme.snap((chip.height - height) / 2, strip.dpr)
                metrics: strip.metrics
                title: chip.modelData.name
                icon: chip.modelData.icon
                active: chip.modelData.chosen
                hovered: area.containsMouse
                pressed: area.pressed
            }

            MouseArea {
                id: area
                anchors.fill: card
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onContainsMouseChanged: {
                    if (containsMouse)
                        list.pointed = chip
                    else if (list.pointed === chip)
                        list.pointed = null
                }
                onClicked: strip.chosen(chip.modelData.word)
            }
        }

        property Item pointed: null // the chip under the pointer
    }

    RowEnd {
        wheel: rowWheel
        x: strip.edge
        height: parent.height
    }
    RowEnd {
        wheel: rowWheel
        forward: true
        x: strip.width - strip.edge - width
        height: parent.height
    }

    Text { // letters typed that no program's name has
        objectName: "clipSourceNone"
        visible: list.count === 0
        x: 18
        width: parent.width - 36
        height: parent.height
        verticalAlignment: Text.AlignVCenter
        text: qsTr("没有从这个程序复制的内容")
        textFormat: Text.PlainText
        color: Theme.subtext
        font.pixelSize: strip.metrics.uiTab
        elide: Text.ElideRight
    }

    HoverTip {
        target: list.pointed
        text: list.pointed ? (list.pointed.modelData.chosen ? qsTr("正在只看从“%1”复制的 %2 条，点一下取消")
                                                              : qsTr("只看从“%1”复制的 %2 条"))
                                 .arg(list.pointed.modelData.name).arg(list.pointed.modelData.count)
                           : ""
    }
}
