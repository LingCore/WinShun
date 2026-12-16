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

    width: parent ? parent.width : 0
    spacing: 20

    SettingsSection {
        width: parent.width
        title: qsTr("手势")
        glyph: "ph:sliders-horizontal"

        SettingRow {
            title: qsTr("触发手势的鼠标按键")
            description: qsTr("可同时启用多个按键（至少保留一个）；左键仅作为组合手势的第二个按键，不影响正常点击和拖拽")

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
            description: qsTr("画的时候显示鼠标走过的线，屏幕边上的小标记也归它")

            ToggleSwitch {
                dpr: page.dpr
                checked: page.editor.trail
                onToggled: (on) => page.editor.trail = on
            }
        }
        SettingRow {
            title: qsTr("显示文字提示")
            description: qsTr("画的时候说明松手会做什么；做完后“已复制”这类小提示也归它")

            ToggleSwitch {
                dpr: page.dpr
                checked: page.editor.hints
                onToggled: (on) => page.editor.hints = on
            }
        }
        SettingRow {
            title: qsTr("全屏的程序里也用手势")
            description: qsTr("关着时，游戏、放幻灯片、全屏看视频时鼠标按键和平常一样，角落和屏幕边也不触发")

            ToggleSwitch {
                dpr: page.dpr
                checked: page.editor.fullScreen
                onToggled: (on) => page.editor.fullScreen = on
            }
        }
        SettingRow { // GitHub #717
            objectName: "altDragRow"
            title: qsTr("Alt + 中键拖动移动窗口")
            description: qsTr("按住 Alt 和鼠标中键拖动，指针下面的窗口跟着走，最大化的先还原；只点一下不拖，仍是原来的点击。开着时 Alt + 中键拖动不再画手势。不少 3D 软件用它转视角，可以加进下面的排除名单")

            ToggleSwitch {
                objectName: "altDragSwitch"
                dpr: page.dpr
                checked: page.editor.altDrag
                onToggled: (on) => page.editor.altDrag = on
            }
        }
        SettingRow {
            title: qsTr("亮度调节步长")
            description: qsTr("每次“亮度加”或“亮度减”调整的百分比（1%–25%），滚轮也可微调")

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
            description: qsTr("暂停后划词工具条也会关闭。在 Win顺 里输入“手势”可暂停或恢复")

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
            description: qsTr("这些程序里鼠标按键和平常一样，角落和屏幕边也不触发（想让角落和屏幕边照常用，打开下一项）。在要排除的程序里，用手势、角落或快捷键做“这个程序里不用手势”，也能直接加进来")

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
            description: qsTr("开着时，上面的程序只是鼠标按键不触发手势，推到角落、在屏幕边蹭或滚滚轮照常做事。比如 Photoshop 里右键留给它自己，贴着屏幕边调音量仍然可以")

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
            description: page.confirming ? qsTr("所有手势、角落、屏幕边和滚轮都会改回刚装好时的样子，你加的会被清掉。确定吗？")
                                         : qsTr("把所有手势、角落、屏幕边和滚轮改回刚装好时的样子")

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
