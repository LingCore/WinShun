pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import WinShun

Window {
    id: panel
    required property Planner planner
    property int page: 0
    property var entry: null
    readonly property var info: planner.month
    readonly property int unit: Theme.step
    readonly property real dpr: Screen.devicePixelRatio > 0 ? Screen.devicePixelRatio : 1
    readonly property int desiredHeight: 558 + unit * 56
    property int available: desiredHeight
    width: 416 + unit * 42
    height: Math.min(desiredHeight, available)
    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint
    color: Theme.page
    title: qsTr("时钟与日历")
    WindowEdge {
        fill: Theme.page
    }
    function back() {
        page = 0
        grid.forceActiveFocus()
    }
    function edit(row) {
        entry = row
        page = 1
    }
    Shortcut {
        sequence: "Escape"
        onActivated: panel.page ? panel.back() : panel.hide()
    }
    Shortcut {
        sequence: "Ctrl+N"
        enabled: !panel.page
        onActivated: panel.edit(null)
    }
    Shortcut {
        sequence: "Home"
        enabled: !panel.page
        onActivated: panel.planner.select("")
    }
    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 10
            Layout.preferredHeight: 54 + panel.unit * 4
            spacing: 2
            Accessible.role: Accessible.Pane
            CalendarKey {
                visible: panel.page !== 0
                icon: "arrow-left"
                hint: qsTr("返回")
                dpr: panel.dpr
                onClicked: panel.back()
            }
            Text {
                Layout.fillWidth: true
                Layout.leftMargin: 4
                text: panel.page === 2 ? qsTr("任务栏时钟") : panel.page === 1
                    ? panel.entry ? qsTr("编辑提醒") : qsTr("添加提醒") : panel.info.title
                color: Theme.text
                font.pixelSize: Theme.fontSearch
                font.weight: Theme.fontStrong
                fontSizeMode: Text.HorizontalFit
                minimumPixelSize: 15
            }
            CalendarKey {
                visible: !panel.page
                text: qsTr("今天")
                flat: false
                dpr: panel.dpr
                onClicked: panel.planner.select("")
            }
            CalendarKey {
                visible: !panel.page
                icon: "caret-left"
                hint: qsTr("上个月")
                dpr: panel.dpr
                onClicked: panel.planner.move(-1, 0)
            }
            CalendarKey {
                visible: !panel.page
                icon: "caret-right"
                hint: qsTr("下个月")
                dpr: panel.dpr
                onClicked: panel.planner.move(1, 0)
            }
            CalendarKey {
                visible: !panel.page
                icon: "gear-six"
                hint: qsTr("任务栏时钟")
                dpr: panel.dpr
                onClicked: panel.page = 2
            }
            CalendarKey {
                icon: "x"
                hint: qsTr("关闭")
                dpr: panel.dpr
                onClicked: panel.hide()
            }
        }
        Text {
            visible: text.length > 0
            text: panel.planner.issue
            color: Theme.danger
            Layout.fillWidth: true
            Layout.leftMargin: 18
            Layout.rightMargin: 18
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
        }
        ColumnLayout {
            visible: panel.page === 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0
            Accessible.role: Accessible.Pane
            MonthGrid {
                id: grid
                Layout.fillWidth: true
                Layout.leftMargin: 12
                Layout.rightMargin: 12
                Layout.preferredHeight: 26 + panel.info.weeks * (48 + panel.unit * 6)
                Layout.minimumHeight: 26 + panel.info.weeks * (40 + panel.unit * 5)
                planner: panel.planner
                dpr: panel.dpr
                Keys.onReturnPressed: panel.edit(null)
            }
            Text {
                visible: !panel.info.known
                Layout.leftMargin: 18
                text: qsTr("本年暂无中国调休数据")
                font.pixelSize: Theme.fontCaption
                color: Theme.subtext
            }
            Rectangle {
                Layout.fillWidth: true
                Layout.topMargin: 9
                height: Theme.edge(panel.dpr)
                color: Theme.divider
            }
            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: 98
                color: Theme.card
                Accessible.role: Accessible.Pane
                RowLayout {
                    id: selected
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.margins: 18
                    height: 62 + panel.unit * 6
                    Column {
                        Layout.fillWidth: true
                        spacing: 2
                        Text {
                            text: panel.info.selected
                            font.pixelSize: Theme.fontTitle
                            font.weight: Theme.fontStrong
                            color: Theme.text
                        }
                        Text {
                            width: parent.width
                            text: panel.info.label
                            color: Theme.subtext
                            font.pixelSize: Theme.fontCaption
                            fontSizeMode: Text.HorizontalFit
                            minimumPixelSize: 10
                            elide: Text.ElideRight
                        }
                    }
                    CalendarKey {
                        text: qsTr("添加提醒")
                        highlighted: true
                        flat: false
                        dpr: panel.dpr
                        onClicked: panel.edit(null)
                    }
                }
                ListView {
                    id: list
                    anchors.top: selected.bottom
                    anchors.bottom: parent.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.leftMargin: 10
                    anchors.rightMargin: agendaScroll.visible ? agendaScroll.width : 10
                    anchors.bottomMargin: 6
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    model: panel.planner.agenda
                    delegate: Rectangle {
                        id: eventRow
                        required property var modelData
                        readonly property var row: modelData
                        width: list.width
                        height: 51 + panel.unit * 6
                        radius: Theme.controlRadius
                        color: touch.containsMouse || activeFocus ? Theme.hover : "transparent"
                        activeFocusOnTab: true
                        Accessible.role: Accessible.Button
                        Accessible.name: row.title + " " + row.next
                        Accessible.onPressAction: panel.edit(row)
                        Keys.onReturnPressed: panel.edit(row)
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 8
                            spacing: 12
                            Glyph {
                                iconName: ["hourglass", "cake", "heart"][eventRow.row.kind]
                                color: eventRow.row.kind === 2 ? Theme.danger : Theme.accent
                                size: 20
                            }
                            Column {
                                Layout.fillWidth: true
                                Text {
                                    text: eventRow.row.title
                                    textFormat: Text.PlainText
                                    width: parent.width
                                    elide: Text.ElideRight
                                    color: Theme.text
                                    font.pixelSize: Theme.fontBody
                                }
                                Text {
                                    text: eventRow.row.next + (eventRow.row.lead < 0 ? "" : "   ·   "
                                        + (eventRow.row.lead > 0 ? qsTr("提前 %1 天").arg(eventRow.row.lead) + "  " : "") + eventRow.row.time)
                                    width: parent.width
                                    fontSizeMode: Text.HorizontalFit
                                    minimumPixelSize: 10
                                    color: Theme.subtext
                                    font.pixelSize: Theme.fontCaption
                                }
                            }
                            Text {
                                readonly property int n: eventRow.row.days
                                text: n === 0 ? qsTr("今天") : n > 0 ? qsTr("还有 %1 天").arg(n) : qsTr("已过 %1 天").arg(-n)
                                font.pixelSize: Theme.fontBody
                                color: n >= 0 ? Theme.accent : Theme.subtext
                            }
                        }
                        MouseArea {
                            id: touch
                            anchors.fill: parent
                            hoverEnabled: true
                            onClicked: panel.edit(eventRow.row)
                        }
                    }
                    Text {
                        visible: !list.count
                        anchors.centerIn: parent
                        text: qsTr("选个日子，记下生日、纪念日或倒数日")
                        color: Theme.subtext
                        font.pixelSize: Theme.fontBody
                    }
                }
                ListScrollBar {
                    id: agendaScroll
                    anchors.right: parent.right
                    anchors.top: list.top
                    anchors.bottom: list.bottom
                    flickable: list
                    dpr: panel.dpr
                }
            }
        }
        Loader {
            active: panel.page !== 0
            visible: active
            Layout.fillWidth: true
            Layout.fillHeight: true
            sourceComponent: panel.page === 2 ? settings : editor
        }
    }
    Component {
        id: editor
        EventEditor { planner: panel.planner; entry: panel.entry; onDone: panel.back() }
    }
    Component {
        id: settings
        ClockEditor { planner: panel.planner; onDone: panel.back() }
    }
}
