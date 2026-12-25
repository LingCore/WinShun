pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// The card's own options, here too: the trail and the words, full-screen programs, pausing,
// the programs left alone; and putting the gestures back as they came.
// The column its sections read (see SettingsSection.qml).
Column {
    id: page

    required property GestureEditor editor
    required property ProgramPicker programPicker
    property real dpr: Screen.devicePixelRatio
    property bool confirming: false // 恢复默认 asked once

    readonly property int currentPage: -1
    readonly property int currentTab: 0

    function comboLabel(combo: string): string {
        const idx = combo.lastIndexOf("+")
        if (idx <= 0)
            return combo
        const modsRaw = combo.slice(0, idx)
        const btnRaw = combo.slice(idx + 1)
        const modMap = { "alt": "Alt", "ctrl+alt": "Ctrl+Alt", "ctrl+shift": "Ctrl+Shift", "alt+shift": "Alt+Shift" }
        const btnMap = {
            "left": qsTr("左键", "drag button"),
            "middle": qsTr("中键", "drag button"),
            "right": qsTr("右键", "drag button"),
            "x1": qsTr("侧键 1"),
            "x2": qsTr("侧键 2")
        }
        return (modMap[modsRaw] || modsRaw) + " + " + (btnMap[btnRaw] || btnRaw)
    }

    component DragComboPicker: Column {
        id: picker

        required property string combo
        property string blockedCombo: ""
        property string namePrefix: "drag"
        signal chosen(string value)

        readonly property int sep: combo.lastIndexOf("+")
        readonly property string mods: sep > 0 ? combo.slice(0, sep) : "alt"
        readonly property string button: sep > 0 ? combo.slice(sep + 1) : "middle"
        readonly property var modOptions: [
            { id: "alt", label: "Alt" },
            { id: "ctrl+alt", label: "Ctrl+Alt" },
            { id: "ctrl+shift", label: "Ctrl+Shift" },
            { id: "alt+shift", label: "Alt+Shift" }
        ]
        readonly property var btnOptions: [
            { id: "left", label: qsTr("左键", "drag button") },
            { id: "middle", label: qsTr("中键", "drag button") },
            { id: "right", label: qsTr("右键", "drag button") },
            { id: "x1", label: qsTr("侧键 1") },
            { id: "x2", label: qsTr("侧键 2") }
        ]
        readonly property bool hasBlockedButton: blockedCombo.length > 0 && blockedCombo.indexOf(mods + "+") === 0

        function pickModifier(modId: string) {
            let candidate = modId + "+" + button
            if (candidate === blockedCombo) {
                for (let i = 0; i < btnOptions.length; ++i) {
                    const alt = modId + "+" + btnOptions[i].id
                    if (alt !== blockedCombo) {
                        candidate = alt
                        break
                    }
                }
            }
            picker.chosen(candidate)
        }

        width: parent ? parent.width : 0
        spacing: 8

        Flow {
            width: parent.width
            spacing: 6

            Text {
                height: 28
                verticalAlignment: Text.AlignVCenter
                text: qsTr("修饰键")
                color: Theme.subtext
                font.pixelSize: Theme.fontCaption
            }
            Repeater {
                model: picker.modOptions
                delegate: FlatButton {
                    required property var modelData
                    objectName: picker.namePrefix + "Mod_" + modelData.id
                    dpr: page.dpr
                    implicitHeight: 28
                    fontSize: Theme.fontCaption
                    highlighted: picker.mods === modelData.id
                    text: modelData.label
                    onClicked: picker.pickModifier(modelData.id)
                }
            }
        }

        Flow {
            width: parent.width
            spacing: 6

            Text {
                height: 28
                verticalAlignment: Text.AlignVCenter
                text: qsTr("鼠标键")
                color: Theme.subtext
                font.pixelSize: Theme.fontCaption
            }
            Repeater {
                model: picker.btnOptions
                delegate: FlatButton {
                    required property var modelData
                    readonly property string candidate: picker.mods + "+" + modelData.id
                    readonly property bool blocked: picker.blockedCombo.length > 0 && candidate === picker.blockedCombo
                    objectName: picker.namePrefix + "Btn_" + modelData.id
                    dpr: page.dpr
                    implicitHeight: 28
                    fontSize: Theme.fontCaption
                    highlighted: picker.button === modelData.id
                    enabled: !blocked
                    text: modelData.label
                    onClicked: picker.chosen(candidate)
                }
            }
        }

        Text {
            visible: picker.hasBlockedButton
            width: parent.width
            text: qsTr("与另一项窗口操作相同的按键已禁用")
            color: Theme.subtext
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
        }
    }

    width: parent ? parent.width : 0
    spacing: 20

    SettingsSection {
        width: parent.width
        title: qsTr("手势")
        glyph: "ph:sliders-horizontal"

        SettingRow {
            title: qsTr("触发手势的鼠标按键")
            description: qsTr("可多选（至少保留一个）")
            tip: qsTr("左键仅作为组合手势的第二个按键，不影响正常点击和拖拽")

            body: Flow {
                width: parent.width
                spacing: 8

                Repeater {
                    model: [
                        { id: "right", label: qsTr("右键"), glyph: "ph:mouse-right-click" },
                        { id: "middle", label: qsTr("中键"), glyph: "ph:mouse-middle-click" },
                        { id: "x1", label: qsTr("侧键（后退）"), glyph: "ph:mouse" },
                        { id: "x2", label: qsTr("侧键（前进）"), glyph: "ph:mouse" }
                    ]

                    delegate: FlatButton {
                        required property var modelData
                        readonly property bool active: page.editor.buttons.indexOf(modelData.id) >= 0

                        objectName: "triggerBtn_" + modelData.id
                        dpr: page.dpr
                        implicitHeight: 32
                        fontSize: Theme.fontCaption
                        glyphSize: 16
                        highlighted: active
                        glyph: active ? "ph:check" : modelData.glyph
                        text: modelData.label
                        onClicked: page.editor.toggleButton(modelData.id)
                    }
                }
            }
        }
        SettingRow { // GitHub #747: the line and the words are two switches
            title: qsTr("画出轨迹")
            tip: qsTr("绘制手势时显示鼠标轨迹与屏幕边缘标记")

            ToggleSwitch {
                dpr: page.dpr
                checked: page.editor.trail
                onToggled: (on) => page.editor.trail = on
            }
        }
        SettingRow {
            title: qsTr("显示文字提示")
            tip: qsTr("绘制时显示动作提示，以及执行后的“已复制”等小提示")

            ToggleSwitch {
                dpr: page.dpr
                checked: page.editor.hints
                onToggled: (on) => page.editor.hints = on
            }
        }
        SettingRow {
            title: qsTr("全屏的程序里也用手势")
            tip: qsTr("关闭时，全屏游戏、幻灯片或视频里不触发手势、角落和屏幕边")

            ToggleSwitch {
                dpr: page.dpr
                checked: page.editor.fullScreen
                onToggled: (on) => page.editor.fullScreen = on
            }
        }
        SettingRow { // GitHub #717, #829
            objectName: "altDragRow"
            title: qsTr("按住组合键拖动移动窗口")
            description: qsTr("当前：%1").arg(page.comboLabel(page.editor.dragCombo))
            tip: qsTr("按住组合键拖动指针下方的窗口（最大化窗口会先还原），按 Esc 取消；只点一下仍原样放行。与修饰键手势冲突时以此项优先，可在下方排除名单避开特定软件")
            bodyShown: page.editor.altDrag

            ToggleSwitch {
                objectName: "altDragSwitch"
                dpr: page.dpr
                checked: page.editor.altDrag
                onToggled: (on) => page.editor.altDrag = on
            }

            body: DragComboPicker {
                namePrefix: "drag"
                combo: page.editor.dragCombo
                blockedCombo: page.editor.altResize ? page.editor.resizeCombo : ""
                onChosen: (value) => page.editor.dragCombo = value
            }
        }
        SettingRow { // GitHub #829
            objectName: "altResizeRow"
            title: qsTr("按住组合键拖动调整窗口大小")
            description: qsTr("当前：%1").arg(page.comboLabel(page.editor.resizeCombo))
            tip: qsTr("按窗口九宫格分区缩放，按 Esc 恢复原大小；最大化或固定大小的窗口不动，只点一下仍原样放行")
            bodyShown: page.editor.altResize

            ToggleSwitch {
                objectName: "altResizeSwitch"
                dpr: page.dpr
                checked: page.editor.altResize
                onToggled: (on) => page.editor.altResize = on
            }

            body: DragComboPicker {
                namePrefix: "resize"
                combo: page.editor.resizeCombo
                blockedCombo: page.editor.altDrag ? page.editor.dragCombo : ""
                onChosen: (value) => page.editor.resizeCombo = value
            }
        }
        SettingRow {
            title: qsTr("亮度调节步长")
            tip: qsTr("每次“亮度加/减”的百分比（1%–25%），滚轮也可微调")

            Row {
                spacing: 6

                Repeater {
                    model: [2, 5, 10]
                    delegate: FlatButton {
                        required property int modelData
                        objectName: "brightnessPreset_" + modelData
                        dpr: page.dpr
                        implicitHeight: 28
                        fontSize: Theme.fontCaption
                        highlighted: page.editor.brightnessStep === modelData
                        text: modelData + "%"
                        onClicked: page.editor.brightnessStep = modelData
                    }
                }
                Row {
                    spacing: 2
                    FlatButton {
                        objectName: "brightnessStepMinus"
                        dpr: page.dpr
                        implicitWidth: 28
                        implicitHeight: 28
                        glyph: "ph:minus"
                        glyphSize: 13
                        enabled: page.editor.brightnessStep > 1
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("减小亮度步长")
                        onClicked: page.editor.brightnessStep = page.editor.brightnessStep - 1
                    }
                    Item {
                        width: 44
                        height: 28
                        Text {
                            anchors.centerIn: parent
                            text: page.editor.brightnessStep + "%"
                            color: Theme.text
                            font.pixelSize: Theme.fontCaption
                            font.weight: Theme.fontStrong
                        }
                        MouseArea {
                            anchors.fill: parent
                            acceptedButtons: Qt.NoButton
                            onWheel: (wheel) => {
                                const delta = wheel.angleDelta.y > 0 ? 1 : wheel.angleDelta.y < 0 ? -1 : 0
                                if (delta !== 0)
                                    page.editor.brightnessStep = Math.max(1, Math.min(25, page.editor.brightnessStep + delta))
                                wheel.accepted = true
                            }
                        }
                    }
                    FlatButton {
                        objectName: "brightnessStepPlus"
                        dpr: page.dpr
                        implicitWidth: 28
                        implicitHeight: 28
                        glyph: "ph:plus"
                        glyphSize: 13
                        enabled: page.editor.brightnessStep < 25
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("增大亮度步长")
                        onClicked: page.editor.brightnessStep = page.editor.brightnessStep + 1
                    }
                }
            }
        }
        SettingRow {
            title: qsTr("暂停鼠标手势")
            description: qsTr("暂停后划词工具条也会关闭；在 Win顺 中搜“手势”可切换")

            ToggleSwitch {
                dpr: page.dpr
                checked: page.editor.paused
                onToggled: (on) => page.editor.paused = on
            }
        }
    }

    SettingsSection {
        width: parent.width
        title: qsTr("不用手势的程序")
        glyph: "ph:prohibit"

        SettingRow {
            id: leftAlone

            title: qsTr("这些程序里不用手势")
            tip: qsTr("排除程序内默认同时停用角落和屏幕边（可由下方开关放行）；也可在目标程序中通过“这个程序里不用手势”动作快速加入")

            FlatButton {
                id: addExcluded
                objectName: "addExcludedButton"
                dpr: page.dpr
                glyph: "ph:plus"
                text: qsTr("添加程序")
                onClicked: page.programPicker.ask(addExcluded, page.editor.excluded, (name) => page.editor.addExcluded(name))
            }

            body: Flow {
                width: parent.width
                spacing: 8

                Repeater {
                    model: page.editor.excluded

                    delegate: Chip {
                        required property string modelData

                        text: modelData
                        onRemoveClicked: page.editor.removeExcluded(modelData)
                    }
                }
                Text {
                    visible: page.editor.excluded.length === 0
                    height: 32
                    verticalAlignment: Text.AlignVCenter
                    text: qsTr("还没有")
                    color: Theme.faint
                    font.pixelSize: Theme.fontCaption
                }
            }
        }
        SettingRow { // GitHub #651
            objectName: "cornersInExcludedRow"
            title: qsTr("排除的程序里，角落和屏幕边照常用")
            tip: qsTr("例如在 Photoshop 中把右键留给软件本身，贴着屏幕边滚轮调音量仍照常生效")

            ToggleSwitch {
                objectName: "cornersInExcludedSwitch"
                dpr: page.dpr
                checked: page.editor.cornersInExcluded
                onToggled: (on) => page.editor.cornersInExcluded = on
            }
        }
    }

    SettingsSection {
        width: parent.width
        title: qsTr("恢复")
        glyph: "ph:arrow-counter-clockwise"

        SettingRow {
            title: qsTr("恢复默认手势")
            description: page.confirming ? qsTr("将清除所有自定义手势、角落、屏幕边和滚轮规则，确定吗？") : ""

            FlatButton {
                visible: !page.confirming
                dpr: page.dpr
                text: qsTr("恢复默认…")
                onClicked: page.confirming = true
            }
            FlatButton {
                visible: page.confirming
                dpr: page.dpr
                text: qsTr("取消")
                onClicked: page.confirming = false
            }
            FlatButton {
                visible: page.confirming
                dpr: page.dpr
                highlighted: true
                text: qsTr("恢复默认")
                onClicked: {
                    page.editor.restoreDefaults()
                    page.confirming = false
                }
            }
        }
    }
}
