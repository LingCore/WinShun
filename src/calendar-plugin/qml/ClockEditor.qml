pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import WinShun

ColumnLayout {
    id: form
    required property Planner planner
    property int clockTick: 0
    readonly property var settings: planner.clock
    readonly property var patterns: ["HH:mm", "HH:mm:ss", Qt.locale().name.startsWith("zh") ? "AP h:mm" : "h:mm AP"]
    readonly property bool linesFit: form.planner.format(topLine.text.trim()).length < 96
        && form.planner.format(bottomLine.text.trim()).length < 96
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
            tone: tone.currentIndex, top: topLine.text.trim(), bottom: bottomLine.text.trim()}))
            done()
    }
    component Label: Text {
        color: Theme.subtext
        font.pixelSize: Theme.fontBody
        Layout.preferredWidth: 104
    }
    Flickable {
        Layout.fillWidth: true
        Layout.fillHeight: true
        clip: true
        contentHeight: fields.implicitHeight + 12
        boundsBehavior: Flickable.StopAtBounds
        GridLayout {
            id: fields
            x: 20
            y: 6
            width: parent.width - 40
            columns: 2
            rowSpacing: 12
            columnSpacing: 8
            Rectangle {
                Layout.columnSpan: 2
                Layout.fillWidth: true
                implicitHeight: 76
                radius: Theme.controlRadius
                color: Theme.card
                Column {
                    anchors.centerIn: parent
                    width: parent.width - 16
                    Repeater {
                        model: [topLine.text, bottomLine.text]
                        Text {
                            required property int index
                            required property string modelData
                            visible: modelData.length > 0
                            width: parent.width
                            horizontalAlignment: Text.AlignHCenter
                            text: (form.clockTick, form.planner.format(modelData))
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                            color: [Theme.text, Theme.accent, Theme.success][tone.currentIndex] ?? Theme.text
                            font.family: ["Segoe UI Variable Text", "Consolas", "Microsoft YaHei UI"][face.currentIndex] ?? "Segoe UI"
                            font.pixelSize: Theme.fontBody
                        }
                    }
                }
            }
            Label { text: qsTr("显示") }
            ChoiceBox {
                id: mode
                Layout.fillWidth: true
                model: [qsTr("自定义系统时钟"), qsTr("保留系统时钟")]
                currentIndex: form.settings.enabled ? 0 : 1
            }
            RowLayout {
                Layout.columnSpan: 2
                Layout.fillWidth: true
                spacing: 6
                Repeater {
                    model: form.patterns
                    CalendarKey {
                        required property string modelData
                        Layout.fillWidth: true
                        text: form.planner.format(modelData)
                        highlighted: topLine.text === modelData
                        flat: false
                        fontSize: Theme.fontCaption
                        onClicked: topLine.text = modelData
                    }
                }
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
            Label { text: qsTr("第二行") }
            InputBox {
                id: bottomLine
                Layout.fillWidth: true
                text: form.settings.bottom
                maximumLength: 32
                placeholder: qsTr("留空只显示一行")
                onAccepted: form.submit()
            }
            Text {
                Layout.columnSpan: 2
                Layout.fillWidth: true
                text: qsTr("HH:mm:ss 时分秒  ·  M/d 月日  ·  ddd 星期  ·  {lunar} 农历")
                color: Theme.subtext
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.Wrap
            }
            Label { text: qsTr("字体") }
            ChoiceBox {
                id: face
                Layout.fillWidth: true
                model: [qsTr("跟随任务栏"), "Consolas", "Microsoft YaHei UI"]
                currentIndex: form.settings.font
            }
            Label { text: qsTr("颜色") }
            ChoiceBox {
                id: tone
                Layout.fillWidth: true
                model: [qsTr("自动"), qsTr("蓝色"), qsTr("青绿")]
                currentIndex: form.settings.tone
            }
            Text {
                Layout.columnSpan: 2
                Layout.fillWidth: true
                text: form.planner.fallback || qsTr("只更改 Windows 11 任务栏时钟，点击时间打开日历。")
                color: form.planner.fallback ? Theme.caution : Theme.subtext
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.Wrap
            }
        }
    }
    RowLayout {
        Layout.leftMargin: 18
        Layout.rightMargin: 18
        Layout.bottomMargin: 18
        CalendarKey {
            text: qsTr("恢复默认")
            onClicked: {
                topLine.text = "HH:mm"
                bottomLine.text = "M/d ddd"
                mode.currentIndex = face.currentIndex = tone.currentIndex = 0
            }
        }
        Item { Layout.fillWidth: true }
        CalendarKey { text: qsTr("取消"); onClicked: form.done() }
        CalendarKey {
            id: save
            text: qsTr("保存")
            enabled: mode.currentIndex === 1 || (topLine.text.trim().length > 0 && form.linesFit)
            flat: false
            highlighted: true
            onClicked: form.submit()
        }
    }
}
