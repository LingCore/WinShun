pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import WinShun

Window {
    id: alert
    required property Planner planner
    property int revealSerial: 0
    property int available: 520
    readonly property var rows: planner.dueAlerts
    readonly property int unit: Theme.step
    readonly property real dpr: Screen.devicePixelRatio > 0 ? Screen.devicePixelRatio : 1
    readonly property int headerH: 48 + unit * 4
    readonly property int rowH: 56 + unit * 6
    readonly property int maxVisibleRows: 4
    readonly property int shownRows: Math.max(1, Math.min(rows.length, maxVisibleRows))
    readonly property int listH: shownRows * rowH + Math.max(0, shownRows - 1) * 2 + 16
    readonly property int footerH: 54 + unit * 6
    readonly property int desiredHeight: headerH + listH + footerH
    width: 372 + unit * 36
    height: Math.min(desiredHeight, available)
    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.WindowDoesNotAcceptFocus
    color: Theme.backdrop && SystemTheme.materials ? "transparent" : Theme.page
    title: qsTr("日历提醒")

    onVisibleChanged: {
        if (!visible) {
            enterAnim.stop()
            stage.y = 0
            stage.opacity = 1
        }
    }
    onRevealSerialChanged: {
        if (revealSerial > 0 && SystemTheme.animations)
            enterAnim.restart()
    }

    WindowEdge {
        fill: Theme.page
    }

    Item {
        id: stage
        width: parent.width
        height: parent.height
        Accessible.role: Accessible.Dialog
        Accessible.name: qsTr("日历提醒")

        ParallelAnimation {
            id: enterAnim
            NumberAnimation {
                target: stage
                property: "y"
                from: 10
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
                Layout.minimumHeight: alert.headerH
                Layout.preferredHeight: alert.headerH
                Layout.maximumHeight: alert.headerH
                Layout.leftMargin: 14
                Layout.rightMargin: 10
                spacing: 10
                Accessible.role: Accessible.Pane

                Rectangle {
                    implicitWidth: 28 + alert.unit * 2
                    implicitHeight: 28 + alert.unit * 2
                    radius: Theme.controlRadius
                    color: Theme.accentTint
                    Glyph {
                        anchors.centerIn: parent
                        iconName: "bell-ringing"
                        color: Theme.accent
                        size: 16
                    }
                }
                Text {
                    text: qsTr("日历提醒")
                    color: Theme.text
                    font.pixelSize: Theme.fontTitle
                    font.weight: Theme.fontStrong
                    font.preferTypoLineMetrics: true
                }
                Rectangle {
                    visible: alert.rows.length > 1
                    implicitWidth: Math.max(countText.implicitWidth + 12, implicitHeight)
                    implicitHeight: [20, 22, 24][Theme.step]
                    radius: Theme.pillRadius(implicitHeight)
                    color: Theme.accentTint
                    Text {
                        id: countText
                        anchors.centerIn: parent
                        text: String(alert.rows.length)
                        color: Theme.accent
                        font.pixelSize: Theme.fontCaption
                        font.weight: Theme.fontStrong
                        font.preferTypoLineMetrics: true
                    }
                }
                Item { Layout.fillWidth: true }
                CalendarKey {
                    icon: "calendar-blank"
                    hint: qsTr("打开日历")
                    dpr: alert.dpr
                    onClicked: alert.planner.openCalendar(alert.rows.length > 0 ? alert.rows[0].targetDate : "")
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: Theme.backdrop ? Theme.layer : Theme.card
                Accessible.role: Accessible.Pane

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    height: Theme.edge(alert.dpr)
                    color: Theme.divider
                }

                ListView {
                    id: alertList
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: alertScroll.visible ? alertScroll.width : 10
                    anchors.topMargin: 6 + Theme.edge(alert.dpr)
                    anchors.bottomMargin: 6 + Theme.edge(alert.dpr)
                    clip: true
                    spacing: 2
                    boundsBehavior: Flickable.StopAtBounds
                    model: alert.rows
                    ListWheelScroll {
                        view: alertList
                        animate: SystemTheme.animations
                        snapRows: true
                    }
                    delegate: Rectangle {
                        id: alertRow
                        required property var modelData
                        readonly property var row: modelData
                        readonly property int milestone: row.milestone ?? 0
                        readonly property string milestoneText: milestone > 0
                            ? (row.kind === 1 ? qsTr("%1岁").arg(milestone) : qsTr("%1周年").arg(milestone))
                            : ""
                        width: alertList.width
                        height: alert.rowH
                        radius: Theme.controlRadius
                        color: rowTouch.containsMouse ? Theme.hover : "transparent"
                        Accessible.role: Accessible.Button
                        Accessible.name: row.title + " " + row.whenLabel
                        Accessible.onPressAction: alert.planner.openCalendar(row.targetDate)

                        MouseArea {
                            id: rowTouch
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: alert.planner.openCalendar(alertRow.row.targetDate)
                        }

                        Rectangle {
                            x: 3
                            anchors.verticalCenter: parent.verticalCenter
                            width: 3
                            height: parent.height - 16
                            radius: Theme.lineRadius
                            color: alertRow.row.kind === 2 ? Theme.danger : Theme.accentLine
                        }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 12
                            anchors.rightMargin: 6
                            spacing: 10

                            Glyph {
                                iconName: ["hourglass", "cake", "heart"][alertRow.row.kind] ?? "hourglass"
                                color: alertRow.row.kind === 2 ? Theme.danger : Theme.accent
                                size: 18
                            }

                            Column {
                                Layout.fillWidth: true
                                spacing: 2

                                RowLayout {
                                    width: parent.width
                                    spacing: 6
                                    Text {
                                        Layout.fillWidth: true
                                        text: alertRow.row.title
                                        textFormat: Text.PlainText
                                        elide: Text.ElideRight
                                        color: Theme.text
                                        font.pixelSize: Theme.fontBody
                                        font.weight: Font.Medium
                                        font.preferTypoLineMetrics: true
                                    }
                                    Rectangle {
                                        visible: alertRow.milestoneText.length > 0
                                        implicitWidth: mLabel.implicitWidth + 10
                                        implicitHeight: [18, 20, 22][Theme.step]
                                        radius: Theme.smallControlRadius
                                        color: Theme.badge
                                        Text {
                                            id: mLabel
                                            anchors.centerIn: parent
                                            text: alertRow.milestoneText
                                            color: Theme.accent
                                            font.pixelSize: [10, 10, 12][Theme.step]
                                            font.weight: Font.Medium
                                        }
                                    }
                                }

                                Text {
                                    width: parent.width
                                    text: alertRow.row.whenLabel
                                    textFormat: Text.PlainText
                                    elide: Text.ElideRight
                                    color: Theme.subtext
                                    font.pixelSize: Theme.fontCaption
                                    font.preferTypoLineMetrics: true
                                }
                            }

                            CalendarKey {
                                visible: alert.rows.length > 1
                                icon: "check"
                                hint: qsTr("知道了")
                                dpr: alert.dpr
                                onClicked: alert.planner.dismissAlert(alertRow.row.id)
                            }
                        }
                    }
                }

                ListScrollBar {
                    id: alertScroll
                    anchors.right: parent.right
                    anchors.top: alertList.top
                    anchors.bottom: alertList.bottom
                    flickable: alertList
                    dpr: alert.dpr
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: Theme.edge(alert.dpr)
                    color: Theme.divider
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.minimumHeight: alert.footerH
                Layout.preferredHeight: alert.footerH
                Layout.maximumHeight: alert.footerH
                Layout.leftMargin: 12
                Layout.rightMargin: 12
                spacing: 8
                Accessible.role: Accessible.Pane

                CalendarKey {
                    text: qsTr("10 分钟后")
                    hint: qsTr("10 分钟后再次提醒")
                    flat: false
                    dpr: alert.dpr
                    onClicked: alert.planner.snoozeAlerts(10)
                }
                CalendarKey {
                    text: qsTr("1 小时后")
                    hint: qsTr("1 小时后再次提醒")
                    flat: false
                    dpr: alert.dpr
                    onClicked: alert.planner.snoozeAlerts(60)
                }
                Item { Layout.fillWidth: true }
                CalendarKey {
                    text: alert.rows.length > 1 ? qsTr("全部知道了") : qsTr("知道了")
                    highlighted: true
                    flat: false
                    dpr: alert.dpr
                    onClicked: alert.planner.dismissAlerts()
                }
            }
        }
    }
}
