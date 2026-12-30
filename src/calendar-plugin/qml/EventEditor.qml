pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import WinShun

ColumnLayout {
    id: form
    required property Planner planner
    required property var entry
    property real dpr: 1
    readonly property var leads: [0, 1, 3, 7, -1]
    readonly property string detail: planner.describe(date.text)
    readonly property bool validTime: /^(?:[01]?[0-9]|2[0-3]):[0-5]?[0-9]$/.test(time.text.trim())
    readonly property bool isLunarRepeat: kind.currentIndex !== 0 && repeat.currentIndex === 1
    property bool lunarInput: false
    property int lunarYear: 2026
    property int lunarMonth: 1
    property int lunarDay: 1
    property bool lunarLeap: false
    property bool syncingLunar: false
    property bool ready: false
    property bool onDayAlso: entry ? !!entry.onDay : true
    property bool armed: false
    readonly property int leapOfYear: planner.leapMonthOf(lunarYear)
    readonly property int daysInLunarMonth: Math.max(29, planner.lunarMonthDays(lunarYear, lunarMonth, lunarLeap && leapOfYear === lunarMonth))
    readonly property var lunarMonthNames: [
        qsTr("正月"), qsTr("二月"), qsTr("三月"), qsTr("四月"), qsTr("五月"), qsTr("六月"),
        qsTr("七月"), qsTr("八月"), qsTr("九月"), qsTr("十月"), qsTr("冬月"), qsTr("腊月")
    ]
    readonly property var lunarDayNames: qsTr("正月") === "正月" ? [
        "初一","初二","初三","初四","初五","初六","初七","初八","初九","初十",
        "十一","十二","十三","十四","十五","十六","十七","十八","十九","二十",
        "廿一","廿二","廿三","廿四","廿五","廿六","廿七","廿八","廿九","三十"
    ] : [
        "1","2","3","4","5","6","7","8","9","10","11","12","13","14","15",
        "16","17","18","19","20","21","22","23","24","25","26","27","28","29","30"
    ]
    signal done()
    spacing: 10

    function pullLunarFromDate() {
        const info = planner.lunarOf(date.text)
        if (!info.valid)
            return
        syncingLunar = true
        lunarYear = info.year
        lunarMonth = info.month
        lunarDay = info.day
        lunarLeap = info.leap
        lunarYearBox.text = String(info.year)
        syncingLunar = false
    }
    function pushLunarToDate() {
        if (!ready || !lunarInput || syncingLunar)
            return
        const y = parseInt(lunarYearBox.text, 10)
        if (isNaN(y) || y < 1901 || y > 2100)
            return
        lunarYear = y
        const useLeap = lunarLeap && planner.leapMonthOf(y) === lunarMonth
        const maxD = Math.max(29, planner.lunarMonthDays(y, lunarMonth, useLeap))
        const d = Math.min(lunarDay, maxD)
        const iso = planner.fromLunar(y, lunarMonth, d, useLeap)
        if (iso.length > 0 && date.text !== iso)
            date.text = iso
    }
    Component.onCompleted: {
        pullLunarFromDate()
        lunarInput = isLunarRepeat
        ready = true
    }
    onIsLunarRepeatChanged: {
        if (!ready)
            return
        if (isLunarRepeat) {
            pullLunarFromDate()
            lunarInput = true
        } else {
            lunarInput = false
        }
    }

    function submit() {
        if (save.enabled && planner.save(entry ? entry.idx : -1, {
            title: name.text, date: date.text, kind: kind.currentIndex,
            moon: isLunarRepeat,
            lead: leads[lead.currentIndex],
            onDay: lead.currentIndex > 0 && lead.currentIndex < 4 && onDayAlso,
            time: time.enabled ? time.text : "09:00"
        }))
            done()
    }
    component Label: Text {
        color: Theme.subtext
        font.pixelSize: Theme.fontBody
        Layout.preferredWidth: 100
    }
    Item {
        Layout.fillWidth: true
        Layout.fillHeight: true
        Flickable {
            id: formFlick
            anchors.fill: parent
            anchors.rightMargin: formScroll.visible ? formScroll.width : 0
            clip: true
            contentHeight: fields.implicitHeight + 16
            boundsBehavior: Flickable.StopAtBounds
            ListWheelScroll {
                view: formFlick
                animate: SystemTheme.animations
            }
            GridLayout {
                id: fields
                x: 20
                y: 8
                width: parent.width - 40
                columns: 2
                rowSpacing: 11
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
                dpr: form.dpr
                model: [qsTr("倒数日"), qsTr("生日"), qsTr("纪念日")]
                currentIndex: form.entry ? form.entry.kind : 0
            }
            Label { text: qsTr("重复") }
            ChoiceBox {
                id: repeat
                enabled: kind.currentIndex !== 0
                Layout.fillWidth: true
                dpr: form.dpr
                model: enabled ? [qsTr("每年 · 公历"), qsTr("每年 · 农历")] : [qsTr("仅一次")]
                currentIndex: enabled && form.entry && form.entry.moon ? 1 : 0
            }
            Label {
                visible: form.isLunarRepeat
                text: qsTr("录入方式")
            }
            RowLayout {
                visible: form.isLunarRepeat
                Layout.fillWidth: true
                spacing: 6
                CalendarKey {
                    Layout.fillWidth: true
                    text: qsTr("按农历")
                    highlighted: form.lunarInput
                    flat: false
                    dpr: form.dpr
                    onClicked: {
                        form.pullLunarFromDate()
                        form.lunarInput = true
                    }
                }
                CalendarKey {
                    Layout.fillWidth: true
                    text: qsTr("按公历")
                    highlighted: !form.lunarInput
                    flat: false
                    dpr: form.dpr
                    onClicked: form.lunarInput = false
                }
            }
            Label {
                visible: !form.lunarInput
                text: qsTr("公历日期")
            }
            InputBox {
                id: date
                visible: !form.lunarInput
                Layout.fillWidth: true
                maximumLength: 10
                text: form.entry ? form.entry.date : form.planner.month.selected
                placeholder: "YYYY-MM-DD"
                error: !form.detail
                onAccepted: form.submit()
            }
            Label {
                visible: form.lunarInput
                text: qsTr("农历日期")
            }
            ColumnLayout {
                visible: form.lunarInput
                Layout.fillWidth: true
                spacing: 6
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    InputBox {
                        id: lunarYearBox
                        Layout.preferredWidth: 74
                        maximumLength: 4
                        placeholder: "1990"
                        text: String(form.lunarYear)
                        error: form.lunarInput && !(/^\d{4}$/.test(text.trim()) && parseInt(text, 10) >= 1901 && parseInt(text, 10) <= 2100)
                        onTextChanged: form.pushLunarToDate()
                    }
                    ChoiceBox {
                        id: lunarMonthBox
                        Layout.fillWidth: true
                        dpr: form.dpr
                        model: form.lunarMonthNames
                        currentIndex: Math.max(0, form.lunarMonth - 1)
                        onActivated: idx => {
                            form.lunarMonth = idx + 1
                            form.lunarLeap = false
                            form.pushLunarToDate()
                        }
                    }
                    ChoiceBox {
                        id: lunarDayBox
                        Layout.fillWidth: true
                        dpr: form.dpr
                        model: form.lunarDayNames.slice(0, form.daysInLunarMonth)
                        currentIndex: Math.max(0, Math.min(form.lunarDay - 1, form.daysInLunarMonth - 1))
                        onActivated: idx => {
                            form.lunarDay = idx + 1
                            form.pushLunarToDate()
                        }
                    }
                }
                RowLayout {
                    visible: form.leapOfYear === form.lunarMonth
                    Layout.fillWidth: true
                    spacing: 8
                    Text {
                        text: qsTr("闰%1").arg(form.lunarMonthNames[form.lunarMonth - 1] ?? "")
                        color: Theme.subtext
                        font.pixelSize: Theme.fontCaption
                    }
                    ToggleSwitch {
                        word: false
                        checked: form.lunarLeap
                        dpr: form.dpr
                        onToggled: on => {
                            form.lunarLeap = on
                            form.pushLunarToDate()
                        }
                    }
                }
            }
            Text {
                Layout.columnSpan: 2
                Layout.fillWidth: true
                Layout.topMargin: -7
                text: form.detail
                    ? (form.lunarInput ? qsTr("对应公历 %1 · %2").arg(date.text).arg(form.detail) : form.detail)
                    : qsTr("请输入 1901–2100 年内的日期，例如 2027-01-01")
                font.pixelSize: Theme.fontCaption
                color: form.detail ? Theme.subtext : Theme.danger
                wrapMode: Text.Wrap
            }
            Label { text: qsTr("提醒") }
            ChoiceBox {
                id: lead
                Layout.fillWidth: true
                dpr: form.dpr
                model: [qsTr("当天"), qsTr("提前 1 天"), qsTr("提前 3 天"), qsTr("提前 7 天"), qsTr("不提醒")]
                currentIndex: form.entry ? Math.max(0, form.leads.indexOf(form.entry.lead)) : 0
            }
            Label {
                visible: lead.currentIndex > 0 && lead.currentIndex < 4
                text: qsTr("当天复提醒")
            }
            RowLayout {
                visible: lead.currentIndex > 0 && lead.currentIndex < 4
                Layout.fillWidth: true
                spacing: 8
                ToggleSwitch {
                    word: false
                    checked: form.onDayAlso
                    dpr: form.dpr
                    onToggled: on => form.onDayAlso = on
                }
                Text {
                    Layout.fillWidth: true
                    text: qsTr("提前提醒后，当天再提醒一次")
                    color: Theme.subtext
                    font.pixelSize: Theme.fontCaption
                    elide: Text.ElideRight
                }
            }
            Label { text: qsTr("时间") }
            InputBox {
                id: time
                Layout.fillWidth: true
                enabled: lead.currentIndex !== 4
                opacity: enabled ? 1 : 0.5
                maximumLength: 5
                text: form.entry ? form.entry.time : form.planner.defaultTimeFor(form.planner.month.selected)
                placeholder: "HH:mm"
                error: enabled && !form.validTime
                onAccepted: form.submit()
            }
            Text {
                Layout.columnSpan: 2
                Layout.fillWidth: true
                text: !form.validTime && time.enabled ? qsTr("请输入 24 小时制时间，例如 09:30")
                    : !kind.currentIndex && date.text < form.planner.month.today && form.detail ? qsTr("日期已过，仅保留记录。")
                    : form.isLunarRepeat ? qsTr("没有对应闰月时按同名月份提醒，遇小月取最后一天。") : ""
                font.pixelSize: Theme.fontCaption
                color: Theme.subtext
                wrapMode: Text.Wrap
            }
            }
        }
        ListScrollBar {
            id: formScroll
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            flickable: formFlick
            dpr: form.dpr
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
            dpr: form.dpr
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
        CalendarKey { text: qsTr("取消"); dpr: form.dpr; onClicked: form.done() }
        CalendarKey {
            id: save
            flat: false
            highlighted: true
            text: qsTr("保存")
            dpr: form.dpr
            enabled: name.text.trim().length > 0 && !!form.detail && !lunarYearBox.error && (!time.enabled || form.validTime)
            onClicked: form.submit()
        }
    }
}
