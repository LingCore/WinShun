pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import WinShun

Window {
    id: panel
    required property Planner planner
    property int page: 0
    property var entry: null
    property bool arriving: false
    property bool fromTop: false
    property int revealSerial: 0
    property bool pickerOpen: false
    property int pickerYear: info.year
    readonly property var info: planner.month
    readonly property int unit: Theme.step
    readonly property real dpr: Screen.devicePixelRatio > 0 ? Screen.devicePixelRatio : 1
    readonly property int cellRowH: 48 + unit * 6
    readonly property int gridH: 26 + info.weeks * cellRowH
    readonly property int headerH: 52 + unit * 4
    readonly property int agendaTargetH: 234 + unit * 24
    readonly property int desiredHeight: page === 0
        ? headerH + gridH + (info.known ? 0 : 22) + 8 + agendaTargetH
        : page === 2 ? 624 + unit * 56 : 576 + unit * 56
    property int available: desiredHeight
    width: 416 + unit * 42
    height: Math.min(desiredHeight, available)
    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint
    color: Theme.backdrop && SystemTheme.materials && (panel.active || panel.arriving || SystemTheme.uiStyle === "liquid")
        ? "transparent" : Theme.page
    title: qsTr("时钟与日历")

    Timer {
        interval: 1000
        running: panel.arriving
        onTriggered: panel.arriving = false
    }
    onActiveChanged: if (active) arriving = false
    onVisibleChanged: {
        if (!visible) {
            arriving = false
            enterAnim.stop()
            stage.y = 0
            stage.opacity = 1
        }
    }
    onRevealSerialChanged: {
        if (revealSerial > 0 && SystemTheme.animations)
            enterAnim.restart()
    }
    onPickerOpenChanged: {
        if (pickerOpen)
            pickerYear = info.year
    }

    WindowEdge {
        fill: Theme.page
    }
    function back() {
        page = 0
        pickerOpen = false
        grid.forceActiveFocus()
    }
    function edit(row) {
        pickerOpen = false
        entry = row
        page = 1
    }
    Shortcut {
        sequence: "Escape"
        onActivated: panel.pickerOpen ? (panel.pickerOpen = false) : panel.page ? panel.back() : panel.hide()
    }
    Shortcut {
        sequence: "Ctrl+N"
        enabled: !panel.page
        onActivated: panel.edit(null)
    }
    Shortcut {
        sequence: "Home"
        enabled: !panel.page
        onActivated: {
            panel.pickerOpen = false
            panel.planner.select("")
        }
    }

    Item {
        id: stage
        width: parent.width
        height: parent.height
        ParallelAnimation {
            id: enterAnim
            NumberAnimation {
                target: stage
                property: "y"
                from: panel.fromTop ? -10 : 10
                to: 0
                duration: 140
                easing.type: Easing.OutCubic
            }
            NumberAnimation {
                target: stage
                property: "opacity"
                from: 0.86
                to: 1
                duration: 120
                easing.type: Easing.OutCubic
            }
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 0
            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: false
                Layout.minimumHeight: panel.headerH
                Layout.preferredHeight: panel.headerH
                Layout.maximumHeight: panel.headerH
                Layout.leftMargin: 14
                Layout.rightMargin: 10
                spacing: 2
                Accessible.role: Accessible.Pane
                CalendarKey {
                    visible: panel.page !== 0
                    icon: "arrow-left"
                    hint: qsTr("返回")
                    dpr: panel.dpr
                    onClicked: panel.back()
                }
                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Rectangle {
                        id: titleButton
                        visible: panel.page === 0
                        anchors.verticalCenter: parent.verticalCenter
                        height: [32, 36, 40][Theme.step]
                        width: Math.min(parent.width, titleRow.implicitWidth + 14)
                        radius: Theme.controlRadius
                        color: titleArea.pressed ? Theme.pressed : titleArea.containsMouse ? Theme.hover : "transparent"
                        Accessible.role: Accessible.Button
                        Accessible.name: panel.info.title + " " + qsTr("选择年月")
                        Accessible.onPressAction: panel.pickerOpen = !panel.pickerOpen
                        Row {
                            id: titleRow
                            anchors.verticalCenter: parent.verticalCenter
                            x: 6
                            spacing: 6
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: panel.pickerOpen ? qsTr("%1年").arg(panel.pickerYear) : panel.info.title
                                color: Theme.text
                                font.pixelSize: Theme.fontSearch
                                font.weight: Theme.fontStrong
                            }
                            Glyph {
                                anchors.verticalCenter: parent.verticalCenter
                                iconName: panel.pickerOpen ? "caret-up" : "caret-down"
                                color: Theme.subtext
                                size: 14
                            }
                        }
                        MouseArea {
                            id: titleArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: panel.pickerOpen = !panel.pickerOpen
                        }
                    }
                    Text {
                        visible: panel.page !== 0
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.leftMargin: 4
                        text: panel.page === 2 ? qsTr("任务栏时钟")
                            : panel.entry ? qsTr("编辑提醒") : qsTr("添加提醒")
                        color: Theme.text
                        font.pixelSize: Theme.fontSearch
                        font.weight: Theme.fontStrong
                        elide: Text.ElideRight
                    }
                }
                CalendarKey {
                    visible: !panel.page && (!panel.info.isToday || panel.pickerOpen)
                    text: qsTr("今天")
                    flat: false
                    dpr: panel.dpr
                    onClicked: {
                        panel.pickerOpen = false
                        panel.planner.select("")
                    }
                }
                CalendarKey {
                    visible: !panel.page
                    icon: "caret-left"
                    hint: panel.pickerOpen ? qsTr("上一年") : qsTr("上个月")
                    dpr: panel.dpr
                    onClicked: panel.pickerOpen
                        ? (panel.pickerYear = Math.max(1901, panel.pickerYear - 1))
                        : panel.planner.move(-1, 0)
                }
                CalendarKey {
                    visible: !panel.page
                    icon: "caret-right"
                    hint: panel.pickerOpen ? qsTr("下一年") : qsTr("下个月")
                    dpr: panel.dpr
                    onClicked: panel.pickerOpen
                        ? (panel.pickerYear = Math.min(2100, panel.pickerYear + 1))
                        : panel.planner.move(1, 0)
                }
                CalendarKey {
                    visible: !panel.page
                    icon: "gear-six"
                    hint: qsTr("任务栏时钟")
                    dpr: panel.dpr
                    onClicked: {
                        panel.pickerOpen = false
                        panel.page = 2
                    }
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
                Item {
                    Layout.fillWidth: true
                    Layout.leftMargin: 12
                    Layout.rightMargin: 12
                    Layout.preferredHeight: panel.gridH
                    Layout.minimumHeight: 26 + panel.info.weeks * (40 + panel.unit * 5)
                    MonthGrid {
                        id: grid
                        anchors.fill: parent
                        visible: !panel.pickerOpen
                        planner: panel.planner
                        dpr: panel.dpr
                        Keys.onReturnPressed: panel.edit(null)
                        onDayActivated: panel.edit(null)
                    }
                    Item {
                        id: yearMonthPicker
                        anchors.fill: parent
                        visible: panel.pickerOpen
                        Accessible.role: Accessible.Pane
                        WheelHandler {
                            onWheel: event => {
                                if (event.angleDelta.y !== 0)
                                    panel.pickerYear = Math.max(1901, Math.min(2100, panel.pickerYear + (event.angleDelta.y > 0 ? -1 : 1)))
                            }
                        }
                        GridLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 8
                            anchors.rightMargin: 8
                            anchors.topMargin: 14
                            anchors.bottomMargin: 14
                            columns: 4
                            rowSpacing: 10
                            columnSpacing: 10
                            Repeater {
                                model: 12
                                delegate: Rectangle {
                                    id: monthTile
                                    required property int index
                                    readonly property int monthNum: index + 1
                                    readonly property bool isCurrent: panel.pickerYear === panel.info.year && monthNum === panel.info.monthNum
                                    readonly property bool isTodayM: panel.pickerYear === panel.info.todayYear && monthNum === panel.info.todayMonth
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    radius: Theme.controlRadius
                                    color: isCurrent ? Theme.accentFill
                                        : mArea.pressed ? Theme.pressed
                                        : mArea.containsMouse ? Theme.hover
                                        : isTodayM ? Theme.accentTint : "transparent"
                                    border.width: isTodayM && !isCurrent ? Theme.edge(panel.dpr) : 0
                                    border.color: Theme.accent
                                    Accessible.role: Accessible.Button
                                    Accessible.name: qsTr("%1年%2月").arg(panel.pickerYear).arg(monthNum)
                                    Accessible.onPressAction: {
                                        panel.planner.jump(panel.pickerYear, monthTile.monthNum)
                                        panel.pickerOpen = false
                                    }
                                    Text {
                                        anchors.centerIn: parent
                                        text: Qt.locale().name.startsWith("zh")
                                            ? qsTr("%1月").arg(monthTile.monthNum)
                                            : Qt.locale().standaloneMonthName(monthTile.monthNum, Locale.ShortFormat)
                                        color: monthTile.isCurrent ? Theme.accentText
                                            : monthTile.isTodayM ? Theme.accent : Theme.text
                                        font.pixelSize: Theme.fontBody
                                        font.weight: monthTile.isCurrent || monthTile.isTodayM ? Theme.fontStrong : Font.Normal
                                    }
                                    MouseArea {
                                        id: mArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            panel.planner.jump(panel.pickerYear, monthTile.monthNum)
                                            panel.pickerOpen = false
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
                Text {
                    visible: !panel.info.known && !panel.pickerOpen
                    Layout.leftMargin: 18
                    Layout.topMargin: 2
                    text: qsTr("本年暂无中国调休数据（可放 holidays.json 补充）")
                    font.pixelSize: Theme.fontCaption
                    color: Theme.subtext
                }
                Rectangle {
                    Layout.fillWidth: true
                    Layout.topMargin: 6
                    height: Theme.edge(panel.dpr)
                    color: Theme.divider
                }
                Rectangle {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumHeight: 112
                    color: Theme.backdrop ? Theme.layer : Theme.card
                    Accessible.role: Accessible.Pane
                    RowLayout {
                        id: selected
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.leftMargin: 16
                        anchors.rightMargin: 14
                        anchors.topMargin: 12
                        height: 48 + panel.unit * 6
                        spacing: 10
                        Column {
                            Layout.fillWidth: true
                            spacing: 2
                            Text {
                                width: parent.width
                                text: panel.info.selectedTitle
                                font.pixelSize: Theme.fontTitle
                                font.weight: Theme.fontStrong
                                font.preferTypoLineMetrics: true
                                color: Theme.text
                                elide: Text.ElideRight
                            }
                            Text {
                                width: parent.width
                                text: panel.info.selectedSub
                                color: Theme.subtext
                                font.pixelSize: Theme.fontCaption
                                font.preferTypoLineMetrics: true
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
                        anchors.topMargin: 6
                        anchors.bottom: parent.bottom
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.leftMargin: 10
                        anchors.rightMargin: agendaScroll.visible ? agendaScroll.width : 10
                        anchors.bottomMargin: 8
                        clip: true
                        spacing: 2
                        boundsBehavior: Flickable.StopAtBounds
                        model: panel.planner.agenda
                        ListWheelScroll {
                            view: list
                            animate: SystemTheme.animations
                            snapRows: true
                        }
                        delegate: Rectangle {
                            id: eventRow
                            required property var modelData
                            readonly property var row: modelData
                            readonly property bool isHere: row.here
                            readonly property int milestone: row.milestone ?? 0
                            readonly property string milestoneText: milestone > 0
                                ? (row.kind === 1 ? qsTr("%1岁").arg(milestone) : qsTr("%1周年").arg(milestone))
                                : ""
                            width: list.width
                            height: 50 + panel.unit * 6
                            radius: Theme.controlRadius
                            color: touch.containsMouse || activeFocus ? Theme.hover
                                : isHere ? Theme.accentTint : "transparent"
                            activeFocusOnTab: true
                            Accessible.role: Accessible.Button
                            Accessible.name: row.title + " " + row.next
                            Accessible.onPressAction: panel.edit(row)
                            Keys.onReturnPressed: panel.edit(row)
                            Rectangle {
                                visible: eventRow.isHere
                                x: 3
                                anchors.verticalCenter: parent.verticalCenter
                                width: 3
                                height: parent.height - 16
                                radius: Theme.lineRadius
                                color: Theme.accentLine
                            }
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 12
                                anchors.rightMargin: 10
                                spacing: 10
                                Glyph {
                                    iconName: ["hourglass", "cake", "heart"][eventRow.row.kind]
                                    color: eventRow.row.kind === 2 ? Theme.danger : Theme.accent
                                    size: 18
                                }
                                Column {
                                    Layout.fillWidth: true
                                    spacing: 1
                                    RowLayout {
                                        width: parent.width
                                        spacing: 6
                                        Text {
                                            Layout.fillWidth: true
                                            text: eventRow.row.title
                                            textFormat: Text.PlainText
                                            elide: Text.ElideRight
                                            color: Theme.text
                                            font.pixelSize: Theme.fontBody
                                            font.weight: eventRow.isHere ? Font.Medium : Font.Normal
                                            font.preferTypoLineMetrics: true
                                        }
                                        Rectangle {
                                            visible: eventRow.milestoneText.length > 0
                                            implicitWidth: mLabel.implicitWidth + 10
                                            implicitHeight: [18, 20, 22][Theme.step]
                                            radius: Theme.smallControlRadius
                                            color: Theme.badge
                                            Text {
                                                id: mLabel
                                                anchors.centerIn: parent
                                                text: eventRow.milestoneText
                                                color: Theme.accent
                                                font.pixelSize: [10, 10, 12][Theme.step]
                                                font.weight: Font.Medium
                                            }
                                        }
                                    }
                                    Text {
                                        readonly property string lunarPart: eventRow.row.lunarLabel ? (" · " + eventRow.row.lunarLabel) : ""
                                        readonly property string alertPart: eventRow.row.lead < 0 ? ""
                                            : (" · " + (eventRow.row.lead > 0
                                                ? qsTr("提前%1天").arg(eventRow.row.lead) + (eventRow.row.onDay ? qsTr("+当天") : "") + " "
                                                : "") + eventRow.row.time)
                                        text: eventRow.row.next + lunarPart + alertPart
                                        width: parent.width
                                        elide: Text.ElideRight
                                        color: Theme.subtext
                                        font.pixelSize: Theme.fontCaption
                                        font.preferTypoLineMetrics: true
                                    }
                                }
                                Text {
                                    readonly property int n: eventRow.row.days
                                    text: n === 0 ? qsTr("今天") : n > 0 ? qsTr("还有 %1 天").arg(n) : qsTr("已过 %1 天").arg(-n)
                                    font.pixelSize: Theme.fontBody
                                    font.weight: n === 0 || eventRow.isHere ? Font.Medium : Font.Normal
                                    color: n >= 0 ? Theme.accent : Theme.subtext
                                }
                            }
                            MouseArea {
                                id: touch
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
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
    }
    Component {
        id: editor
        EventEditor { planner: panel.planner; entry: panel.entry; dpr: panel.dpr; onDone: panel.back() }
    }
    Component {
        id: settings
        ClockEditor { planner: panel.planner; dpr: panel.dpr; onDone: panel.back() }
    }
}
