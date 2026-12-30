pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import WinShun

ColumnLayout {
    id: form
    required property Planner planner
    required property var entry
    readonly property var leads: [0, 1, 3, 7, -1]
    readonly property string detail: planner.describe(date.text)
    readonly property bool validTime: /^(?:[01]?[0-9]|2[0-3]):[0-5]?[0-9]$/.test(time.text.trim())
    property bool armed: false
    signal done()
    spacing: 10

    function submit() {
        if (save.enabled && planner.save(entry ? entry.idx : -1, {
            title: name.text, date: date.text, kind: kind.currentIndex,
            moon: kind.currentIndex !== 0 && repeat.currentIndex === 1,
            lead: leads[lead.currentIndex], time: time.enabled ? time.text : "09:00"
        }))
            done()
    }
    component Label: Text {
        color: Theme.subtext
        font.pixelSize: Theme.fontBody
        Layout.preferredWidth: 108
    }
    Flickable {
        Layout.fillWidth: true
        Layout.fillHeight: true
        clip: true
        contentHeight: fields.implicitHeight + 16
        boundsBehavior: Flickable.StopAtBounds
        GridLayout {
            id: fields
            x: 20
            y: 8
            width: parent.width - 40
            columns: 2
            rowSpacing: 15
            columnSpacing: 8
            InputBox {
                id: name
                Layout.fillWidth: true
                Layout.columnSpan: 2
                maximumLength: 100
                placeholder: qsTr("提醒名称")
                text: form.entry ? form.entry.title : ""
                onAccepted: form.submit()
                Component.onCompleted: takeFocus()
            }
            Label { text: qsTr("类型") }
            ChoiceBox {
                id: kind
                Layout.fillWidth: true
                model: [qsTr("倒数日"), qsTr("生日"), qsTr("纪念日")]
                currentIndex: form.entry ? form.entry.kind : 0
            }
            Label { text: qsTr("公历日期") }
            InputBox {
                id: date
                Layout.fillWidth: true
                maximumLength: 10
                text: form.entry ? form.entry.date : form.planner.month.selected
                placeholder: "YYYY-MM-DD"
                error: !form.detail
                onAccepted: form.submit()
            }
            Text {
                Layout.columnSpan: 2
                Layout.fillWidth: true
                Layout.topMargin: -9
                text: form.detail || qsTr("请输入 1901–2100 年内的日期，例如 2027-01-01")
                font.pixelSize: Theme.fontCaption
                color: form.detail ? Theme.subtext : Theme.danger
                wrapMode: Text.Wrap
            }
            Label { text: qsTr("重复") }
            ChoiceBox {
                id: repeat
                enabled: kind.currentIndex !== 0
                Layout.fillWidth: true
                model: enabled ? [qsTr("每年 · 公历"), qsTr("每年 · 农历")] : [qsTr("仅一次")]
                currentIndex: enabled && form.entry && form.entry.moon ? 1 : 0
            }
            Label { text: qsTr("提醒") }
            ChoiceBox {
                id: lead
                Layout.fillWidth: true
                model: [qsTr("当天"), qsTr("提前 1 天"), qsTr("提前 3 天"), qsTr("提前 7 天"), qsTr("不提醒")]
                currentIndex: form.entry ? Math.max(0, form.leads.indexOf(form.entry.lead)) : 0
            }
            Label { text: qsTr("时间") }
            InputBox {
                id: time
                Layout.fillWidth: true
                enabled: lead.currentIndex !== 4
                opacity: enabled ? 1 : 0.5
                maximumLength: 5
                text: form.entry ? form.entry.time : "09:00"
                placeholder: "HH:mm"
                error: enabled && !form.validTime
                onAccepted: form.submit()
            }
            Text {
                Layout.columnSpan: 2
                Layout.fillWidth: true
                text: !form.validTime && time.enabled ? qsTr("请输入 24 小时制时间，例如 09:30")
                    : !kind.currentIndex && date.text < form.planner.month.today && form.detail ? qsTr("日期已过，仅保留记录。")
                    : repeat.enabled && repeat.currentIndex === 1 ? qsTr("没有对应闰月时按同名月份提醒，遇小月取最后一天。") : ""
                font.pixelSize: Theme.fontCaption
                color: Theme.subtext
                wrapMode: Text.Wrap
            }
        }
    }
    RowLayout {
        Layout.leftMargin: 18
        Layout.rightMargin: 18
        Layout.bottomMargin: 18
        spacing: 8
        CalendarKey {
            visible: !!form.entry
            text: form.armed ? qsTr("确认删除") : qsTr("删除")
            danger: form.armed
            flat: !form.armed
            onClicked: {
                if (form.armed) {
                    if (form.planner.remove(form.entry.idx))
                        form.done()
                } else {
                    form.armed = true
                    disarm.restart()
                }
            }
            Timer { id: disarm; interval: 3000; onTriggered: form.armed = false }
        }
        Item { Layout.fillWidth: true }
        CalendarKey { text: qsTr("取消"); onClicked: form.done() }
        CalendarKey {
            id: save
            flat: false
            highlighted: true
            text: qsTr("保存")
            enabled: name.text.trim().length > 0 && !!form.detail && (!time.enabled || form.validTime)
            onClicked: form.submit()
        }
    }
}
