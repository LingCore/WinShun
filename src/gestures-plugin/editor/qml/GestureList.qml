pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// The gestures of one page, as the settings window's pages are made: a card
// with the pad to draw on, a card with the gestures drawn so far (a row
// each), and a card for the wheel. `mode`: 0 the gestures drawn anywhere, 1
// those for words selected, 2 one program's (`app`). It is the column its
// sections read (see SettingsSection.qml): one page, no tabs, no search.
Column {
    id: list

    required property GestureEditor editor
    required property ActionPicker picker
    property int mode: 0
    property string app
    property bool isGroup: false
    property real dpr: Screen.devicePixelRatio
    property Flickable flick: null // the page's, to scroll the row just drawn into view
    readonly property bool wheel: mode !== 1

    readonly property int currentPage: -1
    readonly property int currentTab: 0

    width: parent ? parent.width : 0
    spacing: 20

    RulesFilter {
        id: filter
        sourceModel: list.editor.rules
        mode: list.mode
        app: list.app
    }
    QtObject { // a gesture dragged by its handle: its place, and the place it takes when let go
        id: dragOrder
        property int from: -1
        property int to: -1
        readonly property int count: rows.count
        function drop() {
            const moved = rows.itemAt(from)
            const there = rows.itemAt(to)
            const changed = from >= 0 && to >= 0 && from !== to
            from = -1
            to = -1
            if (changed && moved && there)
                list.editor.moveRule(moved.sourceRow, there.sourceRow)
        }
    }
    RulesFilter { // the shortcuts, on the page of words selected
        id: shortcutFilter
        sourceModel: list.editor.rules
        mode: 3
    }

    function scrollTo(item: Item) {
        if (!list.flick)
            return
        // A row just added is not placed until the next frame: the layout now, to read where it is.
        rowsSection.layoutNow()
        list.forceLayout()
        const top = item.mapToItem(list.flick.contentItem, 0, 0).y
        const bottom = top + item.height
        if (top < list.flick.contentY + 8)
            list.flick.contentY = Math.max(0, top - 8)
        else if (bottom > list.flick.contentY + list.flick.height - 8)
            list.flick.contentY = Math.min(bottom + 8 - list.flick.height, Math.max(0, list.flick.contentHeight - list.flick.height))
    }

    Connections {
        target: list.editor

        // A gesture drawn: shown where it is (flashed), or asked for what it does.
        function onRuleFocused(sourceRow: int, created: bool) {
            const at = filter.proxyRow(sourceRow)
            const item = at >= 0 ? rows.itemAt(at) : null
            if (!item)
                return
            Qt.callLater(() => {
                list.scrollTo(item)
                if (created)
                    item.askAction()
                else
                    item.flash()
            })
        }

        // A shortcut recorded: its row shown and flashed (a new one translates; its action can be changed there).
        function onShortcutFocused(sourceRow: int) {
            if (list.mode !== 1)
                return
            const at = shortcutFilter.proxyRow(sourceRow)
            const item = at >= 0 ? shortcuts.itemAt(at) : null
            if (!item)
                return
            Qt.callLater(() => {
                shortcutsSection.layoutNow()
                list.scrollTo(item)
                item.flash()
            })
        }
    }

    RulesFilter { // the selection bar's buttons, on the same page
        id: barFilter
        sourceModel: list.editor.rules
        mode: 4
    }

    SettingsSection {
        id: barSection
        width: parent.width
        visible: list.mode === 1
        title: qsTr("划词工具条")
        glyph: "ph:cursor-text"

        SettingRow {
            title: qsTr("选中文字后弹出工具条")
            tip: qsTr("拖选或双击文字后弹出快捷操作条（含浏览器），点击别处或按任意键收起")

            ToggleSwitch {
                objectName: "barSwitch"
                enabled: !list.editor.barOnly
                dpr: list.dpr
                checked: list.editor.bar
                onToggled: (on) => list.editor.bar = on
            }
        }
        SettingRow {
            title: qsTr("仅使用划词工具条")
            description: qsTr("停用画手势、角落、屏幕边、滚轮和快捷键，原规则保留")

            ToggleSwitch {
                objectName: "barOnlySwitch"
                dpr: list.dpr
                checked: list.editor.barOnly
                onToggled: (on) => list.editor.barOnly = on
            }
        }
        Repeater {
            id: barRows
            model: list.editor.bar ? barFilter : null

            delegate: BarRow {
                editor: list.editor
                picker: list.picker
                count: barRows.count
                dpr: list.dpr
            }
        }
        Item {
            width: parent.width
            height: Theme.snap(48, list.dpr)
            visible: list.editor.bar && barRows.count < 8

            Hook {
                x: Theme.edge(list.dpr)
                width: parent.width - 2 * Theme.edge(list.dpr)
                height: Theme.edge(list.dpr)
                part: Theme.separator
                extra: ({ card: true })
                orientation: Qt.Horizontal
                dpr: list.dpr
            }
            FlatButton {
                objectName: "barAdd"
                x: 18
                anchors.verticalCenter: parent.verticalCenter
                dpr: list.dpr
                implicitHeight: 32
                glyph: "ph:plus"
                text: qsTr("添加按钮")
                onClicked: {
                    const added = list.editor.addBarButton()
                    if (added < 0)
                        return
                    Qt.callLater(() => {
                        barSection.layoutNow()
                        const item = barRows.itemAt(barFilter.proxyRow(added))
                        if (item) {
                            list.scrollTo(item)
                            item.askAction()
                        }
                    })
                }
            }
        }
    }

    SettingsSection {
        width: parent.width
        title: qsTr("画一个新手势")
        glyph: list.editor.buttons.length === 1 && list.editor.buttons[0] === "middle" ? "ph:mouse-middle-click"
             : list.editor.buttons.length === 1 && list.editor.buttons[0] === "right" ? "ph:mouse-right-click"
             : "ph:mouse"

        GesturePad {
            editor: list.editor
            app: list.app
            selection: list.mode === 1
            blocked: list.picker.open
            dpr: list.dpr
        }
    }

    SettingsSection {
        id: rowsSection
        width: parent.width
        title: list.mode === 1 ? qsTr("选中文字时的手势")
             : list.mode === 2 ? (list.isGroup ? qsTr("这个分组里的手势") : qsTr("这个程序里的手势"))
             : qsTr("画出的手势")
        glyph: "ph:hand-pointing"
        note: list.mode === 1 ? qsTr("先选中一段文字，再按住手势键画：只在有选中文字时生效，没选中时还是上一页的手势。浏览器、VS Code、微信里画的时候看不到选中的字：上一页也设了的手势按上一页的做，只在这一页设的松手后照样生效")
            : list.mode === 2 ? (list.isGroup
                ? qsTr("这些手势在分组里的所有程序中生效，并优先于全局手势；单个程序里设了同一个手势时会覆盖分组；设成“什么都不做”可以在分组里关掉某个手势")
                : qsTr("这些手势只在这个程序里生效，并且优先于分组和其它页上的同一个手势；设成“什么都不做”可以在这个程序里关掉某个手势"))
            : ""

        Repeater {
            id: rows
            model: filter

            delegate: RuleRow {
                editor: list.editor
                picker: list.picker
                order: dragOrder
                flick: list.flick
                app: list.app
                showSelection: list.mode !== 1
                dpr: list.dpr
            }
        }
        Item { // nothing yet
            width: parent.width
            height: 56
            visible: rows.count === 0

            Text {
                anchors.verticalCenter: parent.verticalCenter
                x: 18
                width: parent.width - 36
                text: qsTr("还没有手势：在上面的框里画一个")
                color: Theme.subtext
                font.pixelSize: Theme.fontBody
                elide: Text.ElideRight
            }
        }
    }

    SettingsSection {
        id: shortcutsSection
        width: parent.width
        visible: list.mode === 1
        title: qsTr("选中文字后按快捷键")
        glyph: "ph:keyboard"
        note: qsTr("先选中一段文字，再按快捷键。浏览器、VS Code、微信这些程序里也能用：Win顺 替你按一下 Ctrl+C 读出选中的字，读完把剪贴板原样放回去，Win顺 的剪贴板历史里不会多一条")

        Repeater {
            id: shortcuts
            model: shortcutFilter

            delegate: ShortcutRow {
                editor: list.editor
                picker: list.picker
                dpr: list.dpr
            }
        }
        Item { // a new one: recorded here, it translates at first
            id: addRow
            width: parent.width
            height: Theme.snap(Math.max(56, addHint.implicitHeight + 16), list.dpr)

            property string problem

            Hook { // the separator above, when there are rows
                x: Theme.edge(list.dpr)
                width: parent.width - 2 * Theme.edge(list.dpr)
                height: Theme.edge(list.dpr)
                part: shortcuts.count > 0 ? Theme.separator : null
                extra: ({ card: true })
                orientation: Qt.Horizontal
                dpr: list.dpr
            }
            HotkeyRecorder {
                id: addRecorder
                objectName: "addShortcutRecorder"
                x: 18
                anchors.verticalCenter: parent.verticalCenter
                placeholder: qsTr("点这里，再按快捷键")
                onRecordingChanged: {
                    list.editor.setRecording(recording)
                    if (recording)
                        addRow.problem = ""
                }
                onRecorded: (hotkey) => {
                    if (hotkey.length > 0)
                        addRow.problem = list.editor.addShortcut(hotkey)
                }
            }
            Text {
                id: addHint
                anchors.left: addRecorder.right
                anchors.leftMargin: 14
                anchors.right: parent.right
                anchors.rightMargin: 18
                anchors.verticalCenter: parent.verticalCenter
                wrapMode: Text.Wrap
                maximumLineCount: 2
                text: addRow.problem.length > 0 ? addRow.problem
                    : shortcuts.count > 0 ? qsTr("再加一个快捷键")
                    : qsTr("加一个快捷键，选中文字后按它就翻译；动作可以再改")
                color: addRow.problem.length > 0 ? Theme.danger : Theme.subtext
                font.pixelSize: Theme.fontCaption
                elide: Text.ElideRight
            }
        }
    }

    SettingsSection {
        width: parent.width
        visible: list.wheel
        title: qsTr("按住手势键滚滚轮")
        glyph: "ph:mouse-scroll"

        SlotRow {
            editor: list.editor
            picker: list.picker
            trigger: "wheel:up"
            title: qsTr("向上滚")
            caption: list.mode === 2 ? (list.isGroup ? qsTr("没设置：沿用通用设置") : qsTr("没设置：沿用分组或通用设置")) : qsTr("滚轮向上滚一格做一次")
            app: list.app
            dpr: list.dpr
        }
        SlotRow {
            editor: list.editor
            picker: list.picker
            trigger: "wheel:down"
            title: qsTr("向下滚")
            caption: list.mode === 2 ? (list.isGroup ? qsTr("没设置：沿用通用设置") : qsTr("没设置：沿用分组或通用设置")) : qsTr("滚轮向下滚一格做一次")
            app: list.app
            dpr: list.dpr
        }
        Repeater {
            model: {
                list.editor.revision
                return list.editor.modifierWheelSlots(list.app)
            }

            delegate: SlotRow {
                required property var modelData
                editor: list.editor
                picker: list.picker
                trigger: modelData.trigger
                title: modelData.title
                caption: qsTr("按住修饰键和手势键滚一格做一次")
                app: list.app
                dpr: list.dpr
            }
        }
        Item { // GitHub #769: add modifier + trigger + wheel rules (Ctrl, Shift, Alt combinations)
            id: addModWheelRow

            property bool modCtrl: false
            property bool modShift: false
            property bool modAlt: false
            property bool wheelUp: true
            readonly property bool hasMod: modCtrl || modShift || modAlt
            readonly property real edge: Theme.edge(list.dpr)

            width: parent.width
            height: Theme.snapUp(modWheelFlow.implicitHeight + 24, list.dpr)

            Hook {
                x: addModWheelRow.edge
                width: parent.width - 2 * addModWheelRow.edge
                height: addModWheelRow.edge
                part: Theme.separator
                extra: ({ card: true })
                orientation: Qt.Horizontal
                dpr: list.dpr
            }

            Flow {
                id: modWheelFlow
                x: 18
                y: 12
                width: parent.width - 36
                spacing: 8

                Text {
                    height: 30
                    verticalAlignment: Text.AlignVCenter
                    text: qsTr("修饰键组合")
                    color: Theme.subtext
                    font.pixelSize: Theme.fontCaption
                }
                FlatButton {
                    objectName: "wheelModCtrl"
                    dpr: list.dpr
                    implicitHeight: 30
                    fontSize: Theme.fontCaption
                    highlighted: addModWheelRow.modCtrl
                    text: "Ctrl"
                    onClicked: addModWheelRow.modCtrl = !addModWheelRow.modCtrl
                }
                FlatButton {
                    objectName: "wheelModShift"
                    dpr: list.dpr
                    implicitHeight: 30
                    fontSize: Theme.fontCaption
                    highlighted: addModWheelRow.modShift
                    text: "Shift"
                    onClicked: addModWheelRow.modShift = !addModWheelRow.modShift
                }
                FlatButton {
                    objectName: "wheelModAlt"
                    dpr: list.dpr
                    implicitHeight: 30
                    fontSize: Theme.fontCaption
                    highlighted: addModWheelRow.modAlt
                    text: "Alt"
                    onClicked: addModWheelRow.modAlt = !addModWheelRow.modAlt
                }
                FlatButton {
                    objectName: "wheelDirUp"
                    dpr: list.dpr
                    implicitHeight: 30
                    fontSize: Theme.fontCaption
                    glyphSize: 14
                    glyph: "ph:arrow-line-up"
                    highlighted: addModWheelRow.wheelUp
                    text: qsTr("向上滚")
                    onClicked: addModWheelRow.wheelUp = true
                }
                FlatButton {
                    objectName: "wheelDirDown"
                    dpr: list.dpr
                    implicitHeight: 30
                    fontSize: Theme.fontCaption
                    glyphSize: 14
                    glyph: "ph:arrow-line-down"
                    highlighted: !addModWheelRow.wheelUp
                    text: qsTr("向下滚")
                    onClicked: addModWheelRow.wheelUp = false
                }
                FlatButton {
                    id: addModWheelBtn
                    objectName: "wheelModAdd"
                    dpr: list.dpr
                    implicitHeight: 30
                    fontSize: Theme.fontCaption
                    glyphSize: 14
                    glyph: "ph:plus"
                    text: qsTr("添加")
                    enabled: addModWheelRow.hasMod
                    onClicked: {
                        const trigger = list.editor.wheelTrigger(
                            addModWheelRow.modCtrl, addModWheelRow.modShift, addModWheelRow.modAlt, addModWheelRow.wheelUp)
                        const existing = list.editor.slot(trigger, list.app)
                        list.picker.ask(addModWheelBtn, existing,
                            (kind, value, name) => list.editor.setSlot(trigger, list.app, kind, value, name),
                            null, (name) => list.editor.setSlotName(trigger, list.app, name))
                    }
                }
            }
        }
    }
}
