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
                width: grid.cellWidth
                height: 26
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                font.pixelSize: Theme.fontCaption
                color: Theme.subtext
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
                readonly property color ink: chosen ? Theme.accentText : !day.current ? Theme.faint
                    : off ? Theme.success : work ? Theme.caution : index % 7 > 4 ? Theme.accent : Theme.text
                width: grid.cellWidth
                height: grid.cellHeight
                Accessible.role: Accessible.Button
                Accessible.name: day.iso + " " + grid.planner.describe(day.iso)
                Accessible.selected: chosen
                Accessible.onPressAction: grid.planner.select(day.iso)
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 1
                    radius: Theme.largeControlRadius
                    color: cell.chosen ? Theme.accentFill : hit.containsMouse ? Theme.hover
                        : cell.day.today ? Theme.accentTint : "transparent"
                    border.width: cell.day.today && !cell.chosen ? Theme.edge(grid.dpr) : 0
                    border.color: Theme.accent
                }
                Column {
                    anchors.centerIn: parent
                    anchors.verticalCenterOffset: cell.day.mark ? -3 : -1
                    width: parent.width - 6
                    spacing: 1
                    Text {
                        width: parent.width
                        horizontalAlignment: Text.AlignHCenter
                        text: cell.day.day
                        color: cell.ink
                        font.pixelSize: Theme.fontTitle
                        font.weight: cell.day.today || cell.chosen ? Theme.fontStrong : Font.Normal
                        font.preferTypoLineMetrics: true
                    }
                    Text {
                        width: parent.width
                        horizontalAlignment: Text.AlignHCenter
                        text: cell.day.caption
                        color: cell.chosen || cell.day.special && cell.day.current ? cell.ink
                            : cell.day.current ? Theme.subtext : Theme.faint
                        font.pixelSize: Theme.fontCaption
                        font.preferTypoLineMetrics: true
                        fontSizeMode: Text.HorizontalFit
                        minimumPixelSize: 9
                        elide: Text.ElideRight
                    }
                }
                Text {
                    anchors.right: parent.right
                    anchors.rightMargin: 4
                    y: 2
                    text: cell.off ? qsTr("休") : cell.work ? qsTr("班") : ""
                    font.pixelSize: [10, 10, 12][Theme.step]
                    color: cell.ink
                }
                Rectangle {
                    visible: cell.day.mark
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: 3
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
