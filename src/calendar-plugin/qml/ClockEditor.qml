pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import WinShun

ColumnLayout {
    id: form
    required property Planner planner
    property real dpr: 1
    property int clockTick: 0
    readonly property var settings: planner.clock
    readonly property var topPresets: [
        { pattern: "HH:mm", label: "", bottom: null },
        { pattern: "HH:mm:ss", label: "", bottom: null },
        { pattern: Qt.locale().name.startsWith("zh") ? "AP h:mm" : "h:mm AP", label: "", bottom: null },
        { pattern: "HH:mm:ss ddd {festival}", label: qsTr("节日节气"),
          bottom: Qt.locale().name.startsWith("zh") ? "M月d日 {lunar}" : "M/d {lunar}" }
    ]
    readonly property var bottomPresets: [
        { pattern: "M/d ddd", label: "" },
        { pattern: "M/d {lunar}", label: "" },
        { pattern: Qt.locale().name.startsWith("zh") ? "M/d {lunar_short}" : "M/d {week}", label: "" },
        { pattern: "", label: qsTr("仅一行") }
    ]
    readonly property string previewNote: (form.clockTick, form.planner.clockPreviewNote(topLine.text, bottomLine.text))
    readonly property bool linesFit: form.planner.clockLinesFit(topLine.text, bottomLine.text)
    signal done()
    spacing: 10
    Timer {
        interval: 1000
        running: true
        repeat: true
        onTriggered: form.clockTick++
    }
    function submit() {
        if (save.enabled && planner.configure({enabled: mode.currentIndex === 0, font: face.currentIndex,
            tone: tone.currentIndex, align: alignBox.currentIndex, top: topLine.text.trim(), bottom: bottomLine.text.trim()}))
            done()
    }
    component Label: Text {
        color: Theme.subtext
        font.pixelSize: Theme.fontBody
        Layout.minimumWidth: 96
    }
    Item {
        Layout.fillWidth: true
        Layout.fillHeight: true
        Flickable {
            id: clockFlick
            anchors.fill: parent
            anchors.rightMargin: clockScroll.visible ? clockScroll.width : 0
            clip: true
            contentHeight: fields.implicitHeight + 12
            boundsBehavior: Flickable.StopAtBounds
            ListWheelScroll {
                view: clockFlick
                animate: SystemTheme.animations
            }
            GridLayout {
                id: fields
                x: 20
                y: 6
                width: parent.width - 40
                columns: 2
                rowSpacing: 9
                columnSpacing: 8
                Rectangle {
                    id: previewCard
                    Layout.columnSpan: 2
                    Layout.fillWidth: true
                    implicitHeight: Math.max(56, previewCol.implicitHeight + 18)
                radius: Theme.largeControlRadius
                color: Theme.card
                border.width: Theme.edge(form.dpr)
                border.color: Theme.cardBorder
                ColumnLayout {
                    id: previewCol
                    anchors.centerIn: parent
                    spacing: 0
                    ColumnLayout {
                        Layout.alignment: Qt.AlignHCenter
                        spacing: 1
                        Repeater {
                            model: [topLine.text, bottomLine.text]
                            Text {
                                required property int index
                                required property string modelData
                                visible: modelData.length > 0
                                Layout.alignment: alignBox.currentIndex === 1 ? Qt.AlignHCenter : Qt.AlignRight
                                Layout.maximumWidth: previewCard.width - 16
                                horizontalAlignment: alignBox.currentIndex === 1 ? Text.AlignHCenter : Text.AlignRight
                                text: (form.clockTick, form.planner.format(modelData))
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                                color: [Theme.text, Theme.accent, Theme.success][tone.currentIndex] ?? Theme.text
                                font.family: ["Segoe UI Variable Text", "Consolas", "Microsoft YaHei UI"][face.currentIndex] ?? "Segoe UI"
                                font.pixelSize: Theme.fontBody
                                font.preferTypoLineMetrics: true
                            }
                        }
                    }
                    Text {
                        visible: form.previewNote.length > 0
                        Layout.alignment: Qt.AlignHCenter
                        Layout.topMargin: 5
                        Layout.maximumWidth: previewCard.width - 20
                        horizontalAlignment: Text.AlignHCenter
                        text: form.previewNote
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        color: Theme.subtext
                        font.pixelSize: Theme.fontCaption
                        font.preferTypoLineMetrics: true
                    }
                }
            }
            Label { text: qsTr("显示") }
            ChoiceBox {
                id: mode
                Layout.fillWidth: true
                dpr: form.dpr
                model: [qsTr("自定义系统时钟"), qsTr("保留系统时钟")]
                currentIndex: form.settings.enabled ? 0 : 1
            }
            Label { text: qsTr("第一行") }
            InputBox {
                id: topLine
                Layout.fillWidth: true
                text: form.settings.top
                maximumLength: 32
                placeholder: "HH:mm:ss"
                onAccepted: form.submit()
            }
            RowLayout {
                Layout.columnSpan: 2
                Layout.fillWidth: true
                spacing: 6
                Repeater {
                    model: form.topPresets
                    CalendarKey {
                        required property var modelData
                        Layout.fillWidth: true
                        text: modelData.label.length > 0 ? modelData.label : (form.clockTick, form.planner.format(modelData.pattern))
                        highlighted: topLine.text.trim() === modelData.pattern
                            && (modelData.bottom === null || bottomLine.text.trim() === modelData.bottom)
                        flat: false
                        fontSize: Theme.fontCaption
                        dpr: form.dpr
                        onClicked: {
                            topLine.text = modelData.pattern
                            if (modelData.bottom !== null)
                                bottomLine.text = modelData.bottom
                        }
                    }
                }
            }
            Label { text: qsTr("第二行") }
            InputBox {
                id: bottomLine
                Layout.fillWidth: true
                text: form.settings.bottom
                maximumLength: 32
                placeholder: qsTr("留空只显示一行")
                onAccepted: form.submit()
            }
            RowLayout {
                Layout.columnSpan: 2
                Layout.fillWidth: true
                spacing: 6
                Repeater {
                    model: form.bottomPresets
                    CalendarKey {
                        required property var modelData
                        Layout.fillWidth: true
                        text: modelData.label.length > 0 ? modelData.label : form.planner.format(modelData.pattern)
                        highlighted: bottomLine.text.trim() === modelData.pattern
                        flat: false
                        fontSize: Theme.fontCaption
                        dpr: form.dpr
                        onClicked: bottomLine.text = modelData.pattern
                    }
                }
            }
            Text {
                Layout.columnSpan: 2
                Layout.fillWidth: true
                text: qsTr("HH:mm:ss 时分秒 · M/d 月日 · ddd 星期 · {lunar}/{lunar_short} 农历 · {festival} 节日/节气 · {term} 节气 · {week} 周次 · {n} 换行")
                color: Theme.subtext
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.Wrap
            }
            Label { text: qsTr("字体") }
            ChoiceBox {
                id: face
                Layout.fillWidth: true
                dpr: form.dpr
                model: [qsTr("跟随任务栏"), "Consolas", "Microsoft YaHei UI"]
                currentIndex: form.settings.font
            }
            Label { text: qsTr("颜色") }
            ChoiceBox {
                id: tone
                Layout.fillWidth: true
                dpr: form.dpr
                model: [qsTr("自动"), qsTr("蓝色"), qsTr("青绿")]
                currentIndex: form.settings.tone
            }
            Label { text: qsTr("对齐") }
            ChoiceBox {
                id: alignBox
                Layout.fillWidth: true
                dpr: form.dpr
                model: [qsTr("跟随任务栏"), qsTr("居中")]
                currentIndex: form.settings.align ?? 0
            }
            RowLayout {
                Layout.columnSpan: 2
                Layout.fillWidth: true
                spacing: 8
                Text {
                    Layout.fillWidth: true
                    text: form.planner.fallback || qsTr("中键或 Shift+单击时钟可打开系统通知中心。")
                    color: form.planner.fallback ? Theme.caution : Theme.subtext
                    font.pixelSize: Theme.fontCaption
                    wrapMode: Text.Wrap
                }
                CalendarKey {
                    text: qsTr("系统时间设置")
                    flat: false
                    fontSize: Theme.fontCaption
                    dpr: form.dpr
                    onClicked: form.planner.openSystemDateTime()
                }
            }
            }
        }
        ListScrollBar {
            id: clockScroll
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            flickable: clockFlick
            dpr: form.dpr
        }
    }
    RowLayout {
        Layout.leftMargin: 18
        Layout.rightMargin: 18
        Layout.bottomMargin: 18
        CalendarKey {
            text: qsTr("恢复默认")
            dpr: form.dpr
            onClicked: {
                topLine.text = "HH:mm"
                bottomLine.text = "M/d ddd"
                mode.currentIndex = face.currentIndex = tone.currentIndex = alignBox.currentIndex = 0
            }
        }
        Item { Layout.fillWidth: true }
        CalendarKey { text: qsTr("取消"); dpr: form.dpr; onClicked: form.done() }
        CalendarKey {
            id: save
            text: qsTr("保存")
            enabled: mode.currentIndex === 1 || (topLine.text.trim().length > 0 && form.linesFit)
            flat: false
            highlighted: true
            dpr: form.dpr
            onClicked: form.submit()
        }
    }
}
