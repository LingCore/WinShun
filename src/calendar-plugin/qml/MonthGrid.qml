pragma ComponentBehavior: Bound
import QtQuick
import WinShun

FocusScope {
    id: grid
    required property Planner planner
    property real dpr: 1
    property Item hoveredCell: null
    property string hoveredTip: ""
    readonly property var info: planner.month
    readonly property int cellWidth: Math.floor(width / 7)
    readonly property int cellHeight: Math.floor((height - 26) / info.weeks)
    signal dayActivated(string iso)

    focus: true
    activeFocusOnTab: true
    onInfoChanged: {
        hoveredCell = null
        hoveredTip = ""
    }
    Keys.onLeftPressed: planner.move(0, -1)
    Keys.onRightPressed: planner.move(0, 1)
    Keys.onUpPressed: planner.move(0, -7)
    Keys.onDownPressed: planner.move(0, 7)
    Keys.onPressed: event => {
        if (event.key === Qt.Key_PageUp || event.key === Qt.Key_PageDown) {
            planner.move(event.key === Qt.Key_PageUp ? -1 : 1, 0)
            event.accepted = true
        }
    }
    WheelHandler {
        onWheel: event => {
            if (event.angleDelta.y !== 0)
                grid.planner.move(event.angleDelta.y > 0 ? -1 : 1, 0)
        }
    }
    Row {
        anchors.horizontalCenter: parent.horizontalCenter
        Repeater {
            model: grid.info.week
            Text {
                required property string modelData
                required property int index
                width: grid.cellWidth
                height: 26
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                font.pixelSize: Theme.fontCaption
                font.weight: index > 4 ? Font.Medium : Font.Normal
                color: index > 4 ? Theme.accent : Theme.subtext
                text: modelData
            }
        }
    }
    Grid {
        anchors.horizontalCenter: parent.horizontalCenter
        y: 26
        columns: 7
        Repeater {
            model: grid.info.days
            delegate: Item {
                id: cell
                required property var modelData
                required property int index
                readonly property var day: modelData
                readonly property bool chosen: day.chosen
                readonly property bool off: day.shift === 2
                readonly property bool work: day.shift === 3
                readonly property color dayInk: chosen ? Theme.accentText
                    : !day.current ? Theme.faint
                    : day.today ? Theme.accent : Theme.text
                readonly property color captionInk: chosen ? Theme.accentText
                    : !day.current ? Theme.faint
                    : day.special ? Theme.accent : Theme.subtext
                width: grid.cellWidth
                height: grid.cellHeight
                Accessible.role: Accessible.Button
                Accessible.name: day.iso + " " + grid.planner.describe(day.iso)
                Accessible.selected: chosen
                Accessible.onPressAction: grid.planner.select(day.iso)
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 2
                    radius: Theme.largeControlRadius
                    color: cell.chosen ? Theme.accentFill : hit.containsMouse ? Theme.hover
                        : cell.day.today ? Theme.accentTint : "transparent"
                    border.width: cell.day.today && !cell.chosen ? Theme.edge(grid.dpr) : 0
                    border.color: Theme.accent
                }
                Column {
                    anchors.centerIn: parent
                    anchors.verticalCenterOffset: cell.day.mark ? -3 : -1
                    width: parent.width - 8
                    spacing: 1
                    Text {
                        width: parent.width
                        horizontalAlignment: Text.AlignHCenter
                        text: cell.day.day
                        color: cell.dayInk
                        font.pixelSize: Theme.fontTitle
                        font.weight: cell.day.today || cell.chosen ? Theme.fontStrong : Font.Normal
                        font.preferTypoLineMetrics: true
                    }
                    Text {
                        width: parent.width
                        horizontalAlignment: Text.AlignHCenter
                        text: cell.day.caption
                        color: cell.captionInk
                        font.pixelSize: Theme.fontCaption
                        font.preferTypoLineMetrics: true
                        fontSizeMode: Text.HorizontalFit
                        minimumPixelSize: 9
                        elide: Text.ElideRight
                    }
                }
                Rectangle {
                    id: shiftBadge
                    visible: cell.off || cell.work
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.rightMargin: 4
                    anchors.topMargin: 4
                    width: [16, 16, 18][Theme.step]
                    height: [16, 16, 18][Theme.step]
                    radius: Theme.smallControlRadius
                    color: cell.chosen
                        ? Qt.rgba(Theme.accentText.r, Theme.accentText.g, Theme.accentText.b, 0.22)
                        : !cell.day.current
                            ? Qt.rgba(Theme.faint.r, Theme.faint.g, Theme.faint.b, 0.10)
                            : cell.off
                                ? Qt.rgba(Theme.success.r, Theme.success.g, Theme.success.b, Theme.dark ? 0.20 : 0.13)
                                : Qt.rgba(Theme.caution.r, Theme.caution.g, Theme.caution.b, Theme.dark ? 0.20 : 0.14)
                    Text {
                        anchors.centerIn: parent
                        text: cell.off ? qsTr("休") : qsTr("班")
                        font.pixelSize: [10, 10, 12][Theme.step]
                        font.weight: Font.Medium
                        font.preferTypoLineMetrics: true
                        color: cell.chosen ? Theme.accentText
                            : !cell.day.current ? Theme.faint
                            : cell.off ? Theme.success : Theme.caution
                    }
                }
                Rectangle {
                    visible: cell.day.mark
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: 4
                    width: 4
                    height: 4
                    radius: Theme.pillRadius(4)
                    color: cell.chosen ? Theme.accentText : Theme.accentFill
                }
                MouseArea {
                    id: hit
                    anchors.fill: parent
                    hoverEnabled: true
                    onContainsMouseChanged: {
                        if (containsMouse) {
                            grid.hoveredCell = cell
                            grid.hoveredTip = cell.Accessible.name
                        } else if (grid.hoveredCell === cell) {
                            grid.hoveredCell = null
                            grid.hoveredTip = ""
                        }
                    }
                    onClicked: {
                        gridTip.dismiss()
                        grid.forceActiveFocus()
                        grid.planner.select(cell.day.iso)
                    }
                    onDoubleClicked: {
                        gridTip.dismiss()
                        grid.planner.select(cell.day.iso)
                        grid.dayActivated(cell.day.iso)
                    }
                }
            }
        }
    }
    HoverTip {
        id: gridTip
        target: grid.hoveredCell
        text: grid.hoveredTip
        dpr: grid.dpr
        delay: 550
    }
}
