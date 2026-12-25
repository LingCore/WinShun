pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// The screen capture's options (CaptureSettings: [Capture] in capture.ini),
// the page of the plugin's settings window: one tab (group) at a time, its
// options in cards as on Win顺's settings window (SettingsSection holding
// SettingRows). Up to 0.16 they were the folded part of the 截图 card on
// Win顺's 插件 page.
//
// The column the sections read (see SettingsSection.qml): one page, whose
// tabs are the groups; no search (SettingsSearch.qml here is a stand-in).
Column {
    id: card

    objectName: "captureOptions"
    required property CaptureSettings editor
    property int currentGroup: 0
    property real dpr: Screen.devicePixelRatio
    readonly property int currentPage: 0
    readonly property int currentTab: currentGroup
    readonly property var groups: [
        { title: qsTr("快捷键") },
        { title: qsTr("按键") },
        { title: qsTr("截图") },
        { title: qsTr("鼠标") },
        { title: qsTr("贴图") },
        { title: qsTr("打码") },
        { title: qsTr("工具条") }
    ]

    spacing: 20

    // The hotkey box records: the plugin lets go of its hotkeys meanwhile (CaptureApp).
    readonly property bool recordingHotkey: !!group0.page?.recordingHotkey || !!group4.page?.recordingHotkey || keyRecording !== null
    // The key box (KeyRow) recording now: the plugin's hotkeys are let go of
    // then too, so that one of them pressed there is refused, not acted on.
    property Item keyRecording: null
    Binding {
        target: card.editor
        property: "recordingHotkey"
        value: card.recordingHotkey
    }

    // The mouse buttons' choices (Settings::captureMouse*), the right button's with 后退 besides.
    readonly property var mouseChoices: [
        { value: "none", text: qsTr("无") },
        { value: "copy", text: qsTr("复制并关闭") },
        { value: "copypin", text: qsTr("复制并贴图") },
        { value: "save", text: qsTr("保存") },
        { value: "pin", text: qsTr("贴图") },
        { value: "hang", text: qsTr("挂到晾衣绳") },
        { value: "collage", text: qsTr("加入拼图") },
        { value: "ocr", text: qsTr("识别文字") },
        { value: "ocrcopy", text: qsTr("识别文字并复制") },
        { value: "ocrsearch", text: qsTr("识别文字并搜索") },
        { value: "ocrweb", text: qsTr("识别文字并网页搜索") },
        { value: "ocrtranslate", text: qsTr("识别文字并翻译") },
        { value: "cancel", text: qsTr("取消截图") }
    ]
    readonly property var rightChoices: [mouseChoices[0], { value: "back", text: qsTr("后退（重新框选）") }].concat(mouseChoices.slice(1))
    readonly property var mouseValues: [editor.captureMouseDoubleLeft, editor.captureMouseRight, editor.captureMouseMiddle,
        editor.captureMouseBack, editor.captureMouseForward]

    // The five mouse-action drop-downs share one width, the widest option's
    // (rightChoices holds them all): text + gap + chevron + FlatButton's padding.
    readonly property int pickWidth: Math.ceil(Math.max(...rightChoices.map(c => pickMetrics.advanceWidth(c.text)))) + 6 + 10 + 24

    FontMetrics { id: pickMetrics; font.pixelSize: Theme.fontBody }

    // The toolbar's buttons left off (CaptureSettings.captureToolbarHidden).
    readonly property var hiddenButtons: editor.captureToolbarHidden.split(",")
    function setButtonShown(id, shown) {
        const left = hiddenButtons.filter(h => h.length > 0 && h !== id)
        if (!shown)
            left.push(id)
        editor.captureToolbarHidden = left.join(",")
    }

    // An option that is on or off.
    component ToggleRow: SettingRow {
        id: toggleRow

        property string key

        ToggleSwitch {
            objectName: "toggleRowSwitch"
            dpr: card.dpr
            checked: card.editor[toggleRow.key]
            onToggled: (on) => card.editor[toggleRow.key] = on
        }
    }

    // Under a shortcut: what went wrong registering it. Win+Shift+S is Windows' own
    // (GitHub #820): why, and the button that takes it or gives it back.
    component HotkeyNote: Column {
        id: note

        property string hotkey
        property string error
        property bool first // the page's first shortcut: also says that the key is still taken when none here uses it
        readonly property string who: card.editor.winShiftS
        readonly property string winShiftS: {
            if (hotkey !== "Win+Shift+S")
                return first && who === "lent" && !card.editor.winShiftSUsed ? "unused" : ""
            if (who === "lent")
                return error.length > 0 ? "" : "lent"
            return who === "busy" || who === "waiting" || (error.length > 0 && who !== "taken") ? who : ""
        }
        readonly property string words: {
            switch (winShiftS) {
            case "windows": return qsTr("Win+Shift+S 平时归 Windows 的截图工具。接管后按它就用这里的截图，Win+S 照旧打开 Windows 搜索；Win顺 没运行时，这两个键都没有反应。接管时资源管理器会重启，打开的文件夹窗口会关闭")
            case "failed": return qsTr("没能修改 Windows 的设置，Win+Shift+S 还归 Windows 的截图工具")
            case "busy": return qsTr("正在重启资源管理器，马上就好…")
            case "waiting": return qsTr("资源管理器重启后生效，重新登录 Windows 也行")
            case "lent": return qsTr("已从 Windows 接管，Win+S 照旧打开 Windows 搜索。还给 Windows 时资源管理器会重启，打开的文件夹窗口会关闭")
            case "unused": return qsTr("Win+Shift+S 还由 Win顺 接管着，现在按它打开 Windows 的截图工具。还给 Windows 时资源管理器会重启，打开的文件夹窗口会关闭")
            default: return error
            }
        }

        width: parent.width
        spacing: 8

        Text {
            objectName: "captureHotkeyNote"
            width: parent.width
            text: note.words
            color: note.winShiftS === "" || note.winShiftS === "failed" ? Theme.danger : Theme.subtext
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
        }
        FlatButton {
            objectName: "captureWinShiftSButton"
            readonly property bool back: note.winShiftS === "lent" || note.winShiftS === "unused"

            dpr: card.dpr
            visible: note.winShiftS !== "" && note.winShiftS !== "busy"
            text: back ? qsTr("还给 Windows") : note.winShiftS === "waiting" ? qsTr("现在重启资源管理器") : note.winShiftS === "failed" ? qsTr("再试一次") : qsTr("接管")
            onClicked: back ? card.editor.giveBackWinShiftS() : card.editor.takeWinShiftS()
        }
    }

    // A shortcut the user records (no default: PixPin and Snipaste have the usual ones), with what went wrong registering it.
    component HotkeyRow: SettingRow {
        id: row

        property string hotkey
        property string error
        readonly property bool recording: recorder.recording
        signal recorded(string hotkey)

        FlatButton {
            dpr: card.dpr
            visible: row.hotkey.length > 0 && !recorder.recording
            flat: true
            text: qsTr("清除")
            onClicked: row.recorded("")
        }
        HotkeyRecorder {
            id: recorder
            hotkey: row.hotkey
            onRecorded: (hotkey) => row.recorded(hotkey)
        }

        bodyShown: rowNote.words.length > 0
        body: HotkeyNote {
            id: rowNote
            hotkey: row.hotkey
            error: row.error
        }
    }

    // A key inside the capture or a pin (#187; CaptureSettings.captureKeys):
    // any key, Esc and Space too; one refused says why underneath and the box
    // goes on listening. 恢复默认 shows while it is not the default, 清除 while
    // the pointer is on the row (or the keyboard in the box).
    component KeyRow: SettingRow {
        id: keyRow

        required property string keyId
        property bool capture: false // the capture's: Esc stops recording there (it is never one of them)
        readonly property var info: card.editor.captureKeys[keyId]
        property string error

        // A click takes no focus: the box goes on recording until it is done here.
        FlatButton {
            dpr: card.dpr
            visible: keyRow.info.text.length > 0 && (keyRow.hovered || keyRecorder.recording || activeFocus)
            flat: true
            text: qsTr("清除")
            onClicked: {
                keyRecorder.stop()
                keyRow.error = ""
                card.editor.clearCaptureKey(keyRow.keyId)
            }
        }
        FlatButton {
            dpr: card.dpr
            visible: keyRow.info.changed
            flat: true
            text: qsTr("恢复默认")
            onClicked: {
                keyRecorder.stop()
                keyRow.error = ""
                card.editor.resetCaptureKey(keyRow.keyId)
            }
        }
        HotkeyRecorder {
            id: keyRecorder
            objectName: "captureKey" + keyRow.keyId
            keyMode: true
            // Ctrl+Shift+F12 and the like fit (about 170): the boxes line up; only three modifiers grow one.
            keyMinimumWidth: 180
            hotkey: keyRow.info.text
            prompt: qsTr("请按下按键…")
            placeholder: qsTr("未设置")
            onKeyPressed: (key, modifiers, scanCode) => {
                if (keyRow.capture && key === Qt.Key_Escape && modifiers === Qt.NoModifier) {
                    stop()
                    return
                }
                keyRow.error = card.editor.setCaptureKey(keyRow.keyId, key, modifiers, scanCode)
                if (keyRow.error.length === 0)
                    stop()
            }
            onRecordingChanged: {
                if (recording) {
                    keyRow.error = ""
                    card.keyRecording = keyRow
                } else if (card.keyRecording === keyRow) {
                    card.keyRecording = null
                }
            }
        }

        bodyShown: keyRow.error.length > 0 || keyRow.info.conflict.length > 0
        body: Text {
            width: parent.width
            text: keyRow.error.length > 0 ? keyRow.error : keyRow.info.conflict
            color: Theme.danger
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
        }
    }

    // Keys that cannot be changed, a keycap column and what they do beside
    // it, as the toolbar's 全部按键 list shows them (CaptureKeyList, #342).
    component FixedKeys: Item {
        id: fixed

        property var rows: [] // [keys, what they do] flattened
        readonly property real keyWidth: {
            let widest = 0
            for (let i = 0; i < rows.length; i += 2)
                widest = Math.max(widest, keyMetrics.advanceWidth(rows[i]))
            return Math.min(Math.ceil(widest), Math.round(width * 0.4))
        }

        FontMetrics {
            id: keyMetrics
            font.pixelSize: Theme.fontCaption
            font.weight: Theme.fontStrong
        }

        width: parent ? parent.width : 0
        implicitHeight: keyGrid.implicitHeight + 24

        Grid {
            id: keyGrid
            x: 18
            y: 12
            width: parent.width - 36
            columns: 2
            columnSpacing: 20
            rowSpacing: 8

            Repeater {
                model: fixed.rows

                Text {
                    required property string modelData
                    required property int index
                    readonly property bool isKey: index % 2 === 0

                    width: isKey ? fixed.keyWidth : keyGrid.width - fixed.keyWidth - keyGrid.columnSpacing
                    text: modelData
                    color: isKey ? Theme.text : Theme.subtext
                    font.pixelSize: Theme.fontCaption
                    font.weight: isKey ? Theme.fontStrong : Font.Normal
                    wrapMode: Text.Wrap
                }
            }
        }
    }

    // A tab's cards are made the first time it is shown, the other tabs' once
    // the window is up, one per turn (fill), not all with the window: all
    // seven at once were the largest part of the first opening (80 of its
    // 190 ms of the GUI thread before the first frame, measured 2026-11-04),
    // many times longer on a busy computer, the window already showing.
    component GroupSlot: Item {
        id: slot

        required property int group
        required property Component content
        property GroupPage page: null

        function make() {
            if (!slot.page)
                slot.page = slot.content.createObject(slot) as GroupPage
        }

        width: parent ? parent.width : 0
        implicitHeight: slot.page ? slot.page.implicitHeight : 0
        visible: card.currentGroup === slot.group
    }

    // A tab's cards: the column its sections read (SettingsSection.qml).
    component GroupPage: Column {
        readonly property int currentPage: card.currentPage
        readonly property int currentTab: card.currentTab
        readonly property real dpr: card.dpr
        property bool recordingHotkey: false // one of its hotkey boxes records

        width: parent ? parent.width : 0
        spacing: 20
    }

    readonly property list<GroupSlot> slots: [group0, group1, group2, group3, group4, group5, group6]
    property bool allMade: false
    function ensureCurrentTab() {
        slots[currentGroup].make()
    }
    function unloadTabs() {
        for (let i = 0; i < slots.length; ++i) {
            if (slots[i].page) {
                slots[i].page.destroy()
                slots[i].page = null
            }
        }
        allMade = false
    }
    Component.onCompleted: ensureCurrentTab()
    onCurrentGroupChanged: ensureCurrentTab()

    Timer { // fill: the tabs not made yet, once the window shows
        interval: 100
        repeat: true
        running: !card.allMade && card.Window.window !== null && card.Window.window.visible
        onTriggered: {
            for (let i = 0; i < card.slots.length; ++i) {
                if (!card.slots[i].page) {
                    card.slots[i].make()
                    return
                }
            }
            card.allMade = true
        }
    }

    // ---- 快捷键 ----

    GroupSlot {
        id: group0
        group: 0
        content: Component {
            GroupPage {
                recordingHotkey: hotkeyRecorder.recording || pinCaptureHotkeyRow.recording || copyCaptureHotkeyRow.recording || ocrHotkeyRow.recording || ocrTableHotkeyRow.recording || translateHotkeyRow.recording || presentHotkeyRow.recording

                SettingsSection {
                    page: 0
                    tab: 0
                    width: parent.width
                    title: qsTr("开始截图")
                    glyph: "" // Keyboard

                    SettingRow {
                        title: qsTr("快捷键")
                        description: qsTr("按它开始截图，截图时再按一次取消")

                        FlatButton {
                            dpr: card.dpr
                            visible: card.editor.captureHotkey.length > 0 && !hotkeyRecorder.recording
                            flat: true
                            text: qsTr("清除")
                            onClicked: card.editor.captureHotkey = ""
                        }
                        HotkeyRecorder {
                            id: hotkeyRecorder
                            hotkey: card.editor.captureHotkey
                            onRecorded: (hotkey) => card.editor.captureHotkey = hotkey
                        }

                        bodyShown: captureNote.words.length > 0
                        body: HotkeyNote {
                            id: captureNote
                            first: true
                            hotkey: card.editor.captureHotkey
                            error: card.editor.captureHotkeyError
                        }
                    }

                    HotkeyRow {
                        id: pinCaptureHotkeyRow
                        objectName: "capturePinCaptureHotkey"
                        title: qsTr("截图并直接贴图")
                        description: qsTr("按下后直接拖选区域或单击窗口，松开鼠标就贴到原位置，没有截图工具条。Esc 或右键取消；普通截图选好区域后按它也能直接贴图")
                        hotkey: card.editor.capturePinCaptureHotkey
                        error: card.editor.capturePinCaptureHotkeyError
                        onRecorded: (hotkey) => card.editor.capturePinCaptureHotkey = hotkey
                    }

                    HotkeyRow { // #612: a key that copies beside the one that goes on to the toolbar
                        id: copyCaptureHotkeyRow
                        objectName: "captureCopyCaptureHotkey"
                        title: qsTr("截图并直接复制")
                        description: qsTr("按下后直接拖选区域或单击窗口，松开鼠标就复制并关闭，没有截图工具条。Esc 或右键取消；普通截图选好区域后按它也能直接复制")
                        hotkey: card.editor.captureCopyCaptureHotkey
                        error: card.editor.captureCopyCaptureHotkeyError
                        onRecorded: (hotkey) => card.editor.captureCopyCaptureHotkey = hotkey
                    }

                    SettingRow {
                        title: qsTr("用 PrtScn 键截图")
                        description: qsTr("让 PrtScn 不再打开 Windows 的截图工具，改用这里的截图。Win顺 退出时还给截图工具，下次启动再接管；关掉这项也恢复原来的设置")

                        ToggleSwitch {
                            dpr: card.dpr
                            checked: card.editor.capturePrintScreen
                            onToggled: (on) => card.editor.capturePrintScreen = on
                        }

                        bodyShown: card.editor.captureNote.length > 0
                        body: Text {
                            width: parent.width
                            text: card.editor.captureNote
                            color: Theme.danger
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        }
                    }

                    SettingRow {
                        title: qsTr("游戏和全屏程序里按截图快捷键")
                        description: qsTr("玩游戏或其他程序全屏时按到截图快捷键、PrtScn：“再按一次”先在屏幕上方提示，提示还在时再按一次才截图，两次按键游戏都照常收到（独占全屏的游戏里没有提示）；“不响应”不截图，按键照常交给游戏，贴图和演示的快捷键若是单个键（不带 Ctrl、Alt、Shift、Win）也让给游戏。从菜单开始的截图不受影响")

                        ScopeTabs {
                            objectName: "captureGuardedKeysTabs"
                            labels: [qsTr("直接截图"), qsTr("再按一次"), qsTr("不响应")]
                            current: card.editor.captureGuardedKeys
                            onActivated: (index) => card.editor.captureGuardedKeys = index
                        }
                    }

                    SettingRow {
                        title: qsTr("截图和贴图时显示快捷键提示")
                        description: qsTr("截图或点了贴图后停下来时，在屏幕左下角列出此刻能用的按键，一按鼠标就消失，挡路时自动让开。关闭后按 ? 仍可临时显示")

                        ToggleSwitch {
                            dpr: card.dpr
                            objectName: "captureKeyHintsSwitch"
                            checked: card.editor.captureKeyHints
                            onToggled: (on) => card.editor.captureKeyHints = on
                        }
                    }
                }

                SettingsSection { // 识别屏幕文字 (#198): a key of its own, apart from the screenshot's
                    page: 0
                    tab: 0
                    width: parent.width
                    title: qsTr("识别屏幕文字")
                    glyph: String.fromCharCode(0xE8D2) // Font

                    HotkeyRow {
                        id: ocrHotkeyRow
                        objectName: "captureOcrHotkey"
                        title: qsTr("快捷键")
                        description: qsTr("按下后直接拖选区域或单击窗口，松开鼠标就识别文字并复制，没有截图工具条，也不留截图。Esc 或右键取消。不设时可从托盘菜单或搜索“识别屏幕文字”使用")
                        hotkey: card.editor.captureOcrHotkey
                        error: card.editor.captureOcrHotkeyError
                        onRecorded: (hotkey) => card.editor.captureOcrHotkey = hotkey
                    }

                    HotkeyRow {
                        id: ocrTableHotkeyRow
                        objectName: "captureOcrTableHotkey"
                        title: qsTr("识别表格快捷键")
                        description: qsTr("按下后直接拖选表格区域，松开鼠标就识别表格并复制（保留合并单元格，可直接粘贴进 Excel / WPS）。不设时可点截图工具条的“识别表格”，或从托盘菜单、贴图菜单、搜索“识别屏幕表格”使用")
                        hotkey: card.editor.captureOcrTableHotkey
                        error: card.editor.captureOcrTableHotkeyError
                        onRecorded: (hotkey) => card.editor.captureOcrTableHotkey = hotkey
                    }

                    SettingRow {
                        title: qsTr("复制后显示提示卡片")
                        unlocks: [ocrBubbleSecondsRow]
                        description: qsTr("识别屏幕文字、识别屏幕表格，或截图、贴图按 Shift+C 快速复制后，在选区旁显示提示卡片（可编辑或钉住）。关闭后静默复制；点截图工具条或贴图菜单的“识别文字”仍会打开完整识别窗口（含复制为表格、原图对照）；未识别到内容时仍会提示")

                        ToggleSwitch {
                            dpr: card.dpr
                            objectName: "captureOcrBubbleSwitch"
                            checked: card.editor.captureOcrBubble
                            onToggled: (on) => card.editor.captureOcrBubble = on
                        }
                    }

                    SettingRow {
                        id: ocrBubbleSecondsRow
                        sub: true
                        shown: card.editor.captureOcrBubble
                        title: qsTr("提示卡片自动消失")
                        description: qsTr("仅作用于上述提示卡片：点外部或切换窗口时立即消失，移开鼠标后短暂消失；点卡片上的钉住按钮可一直保持显示")

                        ScopeTabs {
                            objectName: "captureOcrBubbleSecondsTabs"
                            readonly property var seconds: [2, 4, 0]
                            labels: [qsTr("2 秒"), qsTr("4 秒"), qsTr("不限时")]
                            current: Math.max(0, seconds.indexOf(card.editor.captureOcrBubbleSeconds))
                            onActivated: (index) => card.editor.captureOcrBubbleSeconds = seconds[index]
                        }
                    }

                    ToggleRow {
                        key: "captureOcrMergeLines"
                        objectName: "captureOcrMergeLinesSwitch"
                        title: qsTr("识别出的文字自动合并换行")
                        description: qsTr("一段话被屏幕宽度拆成的几行接回一段再显示和复制，句末、列表项和空行处仍然断开。“识别结果”窗口右上角的“合并换行”亮着，点一下看原来的换行")
                    }
                }

                SettingsSection { // 截图翻译 (#356): the same picking, the words translated in place when it ends
                    page: 0
                    tab: 0
                    width: parent.width
                    title: qsTr("截图翻译")
                    glyph: String.fromCharCode(0xE8C1) // Translate

                    HotkeyRow {
                        id: translateHotkeyRow
                        objectName: "captureTranslateHotkey"
                        title: qsTr("快捷键")
                        description: qsTr("按下后直接拖选区域或单击窗口，松开鼠标就在原位置显示译文，没有截图工具条。Esc 或右键取消。用“翻译”插件里设好的服务。不设时可从托盘菜单或搜索“截图翻译”使用")
                        hotkey: card.editor.captureTranslateHotkey
                        error: card.editor.captureTranslateHotkeyError
                        onRecorded: (hotkey) => card.editor.captureTranslateHotkey = hotkey
                    }
                }

                SettingsSection { // the presenter (#189): nothing of the pins', among whose shortcuts nobody looked for it
                    page: 0
                    tab: 0
                    width: parent.width
                    title: qsTr("演示 / 白板")
                    glyph: String.fromCharCode(0xE70F) // Edit

                    HotkeyRow {
                        id: presentHotkeyRow
                        objectName: "capturePresentHotkey"
                        title: qsTr("快捷键")
                        description: qsTr("在屏幕上直接画、用激光笔指，W/K 切白板黑板，Esc 让鼠标去操作下面的程序；画的时候再按一次结束。录屏或共享时请选显示器采集或共享整个屏幕")
                        hotkey: card.editor.capturePresentHotkey
                        error: card.editor.capturePresentHotkeyError
                        onRecorded: (hotkey) => card.editor.capturePresentHotkey = hotkey
                    }
                }

            }
        }
    }

    // ---- 按键 ----

    GroupSlot {
        id: group1
        group: 1
        content: Component {
            GroupPage {

                SettingsSection { // the keys inside the capture and the editing window (#187)
                    page: 0
                    tab: 1
                    width: parent.width
                    title: qsTr("截图时")
                    glyph: "" // Keyboard
                    note: qsTr("截图和编辑图片时按，可以设成单个字母（如 L）。设成某个工具的字母后，那个工具改按数字键选。清除后仍可点工具条上的按钮")

                    KeyRow {
                        keyId: "Pin"
                        capture: true
                        title: qsTranslate("ws::capture::CaptureKeys", "贴到屏幕")
                    }
                    KeyRow {
                        keyId: "Save"
                        capture: true
                        title: qsTranslate("ws::capture::CaptureKeys", "保存")
                    }
                    KeyRow { // #455
                        keyId: "Long"
                        capture: true
                        title: qsTranslate("ws::capture::CaptureKeys", "长截图")
                    }
                    KeyRow {
                        keyId: "Record"
                        capture: true
                        title: qsTranslate("ws::capture::CaptureKeys", "录屏")
                    }
                    KeyRow { // onto the 晾衣绳, whether or not the others hang by themselves
                        keyId: "Hang"
                        capture: true
                        title: qsTranslate("ws::capture::CaptureKeys", "挂到晾衣绳")
                    }
                    KeyRow { // #802: into the 拼图 window, with others into one picture
                        keyId: "Collage"
                        capture: true
                        title: qsTranslate("ws::capture::CaptureKeys", "加入拼图")
                    }
                    KeyRow { // GitHub #758: toggle captured mouse cursor per capture
                        keyId: "Cursor"
                        capture: true
                        title: qsTranslate("ws::capture::CaptureKeys", "显示光标")
                    }
                }

                SettingsSection { // the keys of a pin window
                    page: 0
                    tab: 1
                    width: parent.width
                    title: qsTr("贴图窗口")
                    glyph: "" // Pin
                    note: qsTr("点一下贴图再按。清除后仍可从贴图的右键菜单操作")

                    Repeater {
                        model: [
                            { id: "PinClose", name: QT_TRANSLATE_NOOP("ws::capture::CaptureKeys", "关闭贴图") },
                            { id: "PinCopy", name: QT_TRANSLATE_NOOP("ws::capture::CaptureKeys", "复制") },
                            { id: "PinSave", name: QT_TRANSLATE_NOOP("ws::capture::CaptureKeys", "保存") },
                            { id: "PinHang", name: QT_TRANSLATE_NOOP("ws::capture::CaptureKeys", "挂到晾衣绳") },
                            { id: "PinCollage", name: QT_TRANSLATE_NOOP("ws::capture::CaptureKeys", "加入拼图") },
                            { id: "PinEdit", name: QT_TRANSLATE_NOOP("ws::capture::CaptureKeys", "编辑") },
                            { id: "PinOcr", name: QT_TRANSLATE_NOOP("ws::capture::CaptureKeys", "识别文字") },
                            { id: "PinOcrCopy", name: QT_TRANSLATE_NOOP("ws::capture::CaptureKeys", "复制全部文字") },
                            { id: "PinFormula", name: QT_TRANSLATE_NOOP("ws::capture::CaptureKeys", "识别公式") },
                            { id: "PinCollapseEdge", name: QT_TRANSLATE_NOOP("ws::capture::CaptureKeys", "收到屏幕顶边") },
                            { id: "PinCollapse", name: QT_TRANSLATE_NOOP("ws::capture::CaptureKeys", "收起/展开") },
                            { id: "PinTextPick", name: QT_TRANSLATE_NOOP("ws::capture::CaptureKeys", "选取文字") },
                            { id: "PinRotateRight", name: QT_TRANSLATE_NOOP("ws::capture::CaptureKeys", "向右转") },
                            { id: "PinRotateLeft", name: QT_TRANSLATE_NOOP("ws::capture::CaptureKeys", "向左转") },
                            { id: "PinFlipHorizontal", name: QT_TRANSLATE_NOOP("ws::capture::CaptureKeys", "左右翻转") },
                            { id: "PinFlipVertical", name: QT_TRANSLATE_NOOP("ws::capture::CaptureKeys", "上下翻转") }
                        ]

                        delegate: KeyRow {
                            required property var modelData
                            keyId: modelData.id
                            title: qsTranslate("ws::capture::CaptureKeys", modelData.name)
                        }
                    }
                }

                // The keys that are not set here, as the toolbar's 全部按键 lists
                // them (GitHub #342): those of a capture, then the editing window's own.
                SettingsSection {
                    page: 0
                    tab: 1
                    width: parent.width
                    title: qsTr("截图时的其他按键")
                    glyph: "" // Keyboard
                    note: qsTr("这些按键是固定的。截图时按 ? 可在屏幕角落列出此刻能用的")

                    FixedKeys {
                        readonly property CaptureKeyList keys: CaptureKeyList {}
                        rows: keys.rows
                    }
                }

                SettingsSection {
                    page: 0
                    tab: 1
                    width: parent.width
                    title: qsTr("编辑图片时")
                    glyph: "" // Edit
                    note: qsTr("打开图片编辑时。贴图按“编辑”就在贴图上编辑：Enter 完成，Esc 关闭编辑、贴图保持原样。撤销、打码等和截图时一样")

                    FixedKeys {
                        readonly property CaptureKeyList keys: CaptureKeyList { editor: true }
                        rows: keys.commonRows.slice(0, 2).concat(keys.editorRows) // its tool keys, then its own
                    }
                }

                // A pin's keys that are not set above (GitHub #343), as its key card lists them with the ones set.
                SettingsSection {
                    page: 0
                    tab: 1
                    width: parent.width
                    title: qsTr("贴图窗口里的其他按键")
                    glyph: "" // Pin
                    note: qsTr("这些按键是固定的。点了贴图后停下来，屏幕角落会列出它的按键，按 ? 也可以")

                    FixedKeys {
                        readonly property CaptureKeyList keys: CaptureKeyList {}
                        rows: keys.pinRows
                    }
                }

            }
        }
    }

    // ---- 截图 ----

    GroupSlot {
        id: group2
        group: 2
        content: Component {
            GroupPage {

                SettingsSection {
                    page: 0
                    tab: 2
                    width: parent.width
                    title: qsTr("框选")
                    glyph: "" // TouchPointer

                    ToggleRow {
                        key: "captureMagnifier"
                        title: qsTr("框选时显示放大镜")
                        description: qsTr("在指针旁放大显示像素和颜色值。关闭后，按 C 复制颜色、按 Shift 换颜色格式也一并停用。")
                    }
                    SettingRow { // #360: the same value Tab switches in a capture
                        title: qsTr("框选时只检测窗口")
                        description: qsTr("鼠标移到窗口上只框出整个窗口，不框里面的按钮、输入框等界面元素。截图时按 Tab 也能切换，下次截图沿用。")

                        ToggleSwitch {
                            dpr: card.dpr
                            objectName: "captureWindowsOnlySwitch"
                            checked: card.editor.captureWindowsOnly
                            onToggled: (on) => card.editor.captureWindowsOnly = on
                        }
                    }
                    ToggleRow {
                        visible: !card.editor.captureWindowsOnly // nothing inside a window is looked for then
                        key: "captureControlsUia"
                        title: qsTr("识别窗口里的元素")
                        description: qsTr("鼠标指到哪，就框出那里的按钮、图片、卡片或一段文字，浏览器、VS Code、微信里也行；滚轮向上框得更大。关闭后只框窗口和系统控件。")
                    }
                    SettingRow { // GitHub #761: smooth transition and gap anti-flicker between elements
                        title: qsTr("选框切换过渡动画")
                        description: qsTr("框选前鼠标在窗口和界面元素之间移动时，选框平滑缩放过渡，快速划过元素间隙时不闪烁。系统关闭“动画效果”时自动停用。")
                        keywords: qsTr("动画;过渡;缩放;闪烁;速率;速度;丝滑;PixPin;hover;animation;transition").split(";")

                        ScopeTabs {
                            objectName: "captureHoverAnimationTabs"
                            readonly property var values: ["off", "fast", "normal", "slow"]
                            labels: [qsTr("关闭", "hover animation"), qsTr("快"), qsTr("标准"), qsTr("柔和")]
                            current: Math.max(0, values.indexOf(card.editor.captureHoverAnimation))
                            onActivated: (index) => card.editor.captureHoverAnimation = values[index]
                        }
                    }
                    SettingRow { // GitHub #823
                        title: qsTr("选区边框粗细")
                        description: qsTr("框选时选区外面那圈线的粗细，长截图和录屏也一样。屏幕大、分辨率高，觉得边框不好找时选粗一点。只在屏幕上，不会出现在图片里。")
                        keywords: qsTr("边框;线条;粗细;太细;看不清;加粗;选框;border;thickness;frame").split(";")

                        ScopeTabs {
                            objectName: "captureLineWeightTabs"
                            readonly property var values: ["thin", "medium", "thick"]
                            labels: [qsTr("细"), qsTr("中"), qsTr("粗")]
                            current: Math.max(0, values.indexOf(card.editor.captureLineWeight))
                            onActivated: (index) => card.editor.captureLineWeight = values[index]
                        }
                    }
                    ToggleRow {
                        key: "captureGridLines"
                        title: qsTr("选区显示三分线")
                        description: qsTr("在选区里横竖各画两条细线，把它分成九格，方便构图和对齐。只在截图界面上，不会出现在图片里；拿起标注工具时收起。")
                    }
                    ToggleRow {
                        key: "captureKeepTool"
                        title: qsTr("框选或编辑时直接拿起上次的工具")
                        description: qsTr("截图框选完，或在贴图、编辑窗口里打开标注时，直接拿起上次用过的标注工具，不用先点工具条。截图里移动选区请拖边框，点工具条最前面的“选择”可放下工具。")
                        keywords: qsTr("工具;记忆;记住;上次;标注;贴图;编辑;keep;last;tool;remember;pin;edit").split(";")
                    }
                }

                SettingsSection {
                    page: 0
                    tab: 2
                    width: parent.width
                    title: qsTr("复制与保存")
                    glyph: "" // Copy

                    ToggleRow {
                        key: "captureCopyOnSelect"
                        title: qsTr("选好就复制")
                        description: qsTr("松开鼠标或点选窗口后立即复制并结束，不出工具条，不能标注和调整。关闭时可继续编辑，再按 Enter 复制，或按保存键保存。只想给某个键这样用，在“快捷键”分类设“截图并直接复制”。")
                    }
                    ToggleRow { // GitHub #727
                        key: "captureShutterSound"
                        title: qsTr("截图时响快门声")
                        description: qsTr("复制或保存截图时响一声。开着时复制提示音不会跟着再响一次；音量跟着 Windows 的“系统声音”。")
                        keywords: qsTr("提示音;声音;快门;sound;shutter").split(";")
                    }
                    Repeater { // 截当前窗口 / 截当前屏幕: what each does with the picture at once
                        model: [["captureWindowAction", qsTr("截当前窗口后"), qsTr("“截当前窗口”截的是最前面的那个窗口，不用框选。在托盘菜单“截图 › 其他截图方式”里，或在搜索框输入 cap 选它；收藏后可以在 Win顺 设置里给它设快捷键。")],
                            ["captureScreenAction", qsTr("截当前屏幕后"), qsTr("“截当前屏幕”截的是鼠标所在的整块屏幕，入口和快捷键的设法同上。选“留下标注”时停在截图界面，可以接着调整和标注。")]]

                        delegate: SettingRow {
                            id: wholeRow

                            required property var modelData

                            title: modelData[1]
                            description: modelData[2]

                            ScopeTabs {
                                objectName: wholeRow.modelData[0] + "Tabs"
                                readonly property var values: ["copy", "save", "pin", "none"]
                                labels: [qsTr("复制"), qsTr("保存"), qsTr("贴图"), qsTr("留下标注")]
                                current: values.indexOf(card.editor[wholeRow.modelData[0]])
                                onActivated: (index) => card.editor[wholeRow.modelData[0]] = values[index]
                            }
                        }
                    }
                    ToggleRow {
                        key: "capturePinOnCopy"
                        title: qsTr("复制截图时同时贴图")
                        description: qsTr("复制时同步贴到屏幕，也适用于“选好就复制”。只想偶尔使用，可在“鼠标”分类设置“复制并贴图”。")
                    }
                    ToggleRow {
                        key: "captureCursor"
                        title: qsTr("截图带上鼠标指针")
                        description: qsTr("在图片中保留截图那一刻的鼠标指针，复制、保存、贴图均生效。")
                    }
                    SettingRow { // GitHub #855: default rounded corner radius for every capture
                        objectName: "captureCornerRadiusRow"
                        title: qsTr("截图默认圆角")
                        description: qsTr("每次截图自动给图片四角加上圆角，复制、保存、贴图均生效；截图时仍可在工具条上临时换档或右键改回直角。")
                        keywords: qsTr("圆角;直角;方角;像素;默认;固定;corner;rounded;radius").split(";")

                        ScopeTabs {
                            objectName: "captureCornerRadiusTabs"
                            readonly property var values: [0, 6, 12, 20]
                            labels: [qsTr("直角"), qsTr("6 像素"), qsTr("12 像素"), qsTr("20 像素")]
                            current: values.indexOf(card.editor.captureCornerRadius)
                            onActivated: (index) => card.editor.captureCornerRadius = values[index]
                        }
                    }
                    ToggleRow { // GitHub #853: automatically save screenshots on copy/pin/hang/long
                        objectName: "captureAutoSaveRow"
                        key: "captureAutoSave"
                        title: qsTr("自动保存截图")
                        description: qsTr("复制、贴图、挂到晾衣绳或完成长截图时，在后台自动保存一份到下方设置的文件夹，使用下面的格式和命名规则；手动保存不会重复保存。")
                        keywords: qsTr("自动保存;自动存盘;留底;归档;auto;save;autosave;PixPin").split(";")
                    }
                    SettingRow {
                        title: qsTr("截图保存文件夹")
                        description: card.editor.captureSaveFolder.length > 0 ? card.editor.captureSaveFolder : qsTr("系统的“屏幕截图”文件夹")

                        FlatButton {
                            objectName: "captureSaveFolderOpen"
                            dpr: card.dpr
                            text: qsTr("打开")
                            onClicked: card.editor.openSaveFolder()
                        }
                        FlatButton {
                            dpr: card.dpr
                            text: qsTr("使用系统默认")
                            enabled: card.editor.captureSaveFolder.length > 0
                            onClicked: card.editor.captureSaveFolder = ""
                        }
                        FlatButton {
                            dpr: card.dpr
                            text: qsTr("选择文件夹…")
                            onClicked: {
                                const chosen = card.editor.pickFolder(qsTr("选择截图保存文件夹"), card.editor.captureSaveFolder)
                                if (chosen.length > 0) card.editor.captureSaveFolder = chosen
                            }
                        }
                    }
                    SettingRow {
                        id: saveFormatRow

                        readonly property var formats: [["png", "PNG", qsTr("和屏幕上一模一样，文件也最大。")],
                            ["jpg", "JPG", qsTr("什么软件都能打开；文字边缘会稍有损失，透明的地方变成白色。")],
                            ["webp", "WebP", qsTr("文件最小：窗口和文字一点不变，照片和视频画面看着一样；个别旧软件打不开。")]]
                        readonly property int current: Math.max(0, formats.findIndex((f) => f[0] === card.editor.captureSaveFormat))

                        objectName: "captureSaveFormatRow"
                        title: qsTr("截图保存格式")
                        description: formats[current][2] + (current === 0 ? "" : qsTr("长截图太长、这种格式存不下时，自动存成 PNG。"))
                            + qsTr("“另存为”也默认用它。")
                        keywords: ["PNG", "JPG", "JPEG", "WebP", qsTr("图片格式"), qsTr("压缩"), qsTr("文件大小")]

                        ScopeTabs {
                            objectName: "captureSaveFormatTabs"
                            labels: saveFormatRow.formats.map((f) => f[1])
                            current: saveFormatRow.current
                            onActivated: (index) => card.editor.captureSaveFormat = saveFormatRow.formats[index][0]
                        }
                    }
                    SettingRow { // GitHub #778: custom screenshot filename template with live preview and token chips
                        id: saveNameRow
                        objectName: "captureSaveNameRow"
                        title: qsTr("截图文件命名格式")
                        description: qsTr("直接保存、自动保存和“另存为”默认使用这个名字，留空恢复默认。点下方标签可插入占位符")
                        keywords: [qsTr("文件名"), qsTr("命名"), qsTr("模板"), qsTr("正则"), "WinShun_{yyyyMMdd}_{HHmmss}"]

                        InputBox {
                            id: saveNameInput
                            objectName: "captureSaveNameFormat"
                            dpr: card.dpr
                            implicitWidth: 272
                            maximumLength: 160
                            placeholder: "WinShun_{yyyyMMdd}_{HHmmss}"
                            text: card.editor.captureSaveNameFormat
                            function commit() {
                                card.editor.captureSaveNameFormat = text
                                text = Qt.binding(() => card.editor.captureSaveNameFormat)
                            }
                            onAccepted: commit()
                            onEditingFinished: commit()
                        }
                        FlatButton {
                            objectName: "captureSaveNameReset"
                            dpr: card.dpr
                            text: qsTr("恢复默认")
                            enabled: card.editor.captureSaveNameFormat.length > 0 || saveNameInput.text.length > 0
                            onClicked: {
                                card.editor.captureSaveNameFormat = ""
                                saveNameInput.text = Qt.binding(() => card.editor.captureSaveNameFormat)
                            }
                        }

                        body: [
                            Text {
                                objectName: "captureSaveNamePreview"
                                width: parent ? parent.width : 0
                                text: qsTr("预览：%1").arg(card.editor.previewSaveName(saveNameInput.text, card.editor.captureSaveFormat))
                                color: Theme.subtext
                                font.pixelSize: Theme.fontCaption
                                elide: Text.ElideMiddle
                            },
                            Flow {
                                width: parent ? parent.width : 0
                                spacing: 6

                                Repeater {
                                    model: [
                                        {token: "{yyyy}-{MM}-{dd}", label: qsTr("日期")},
                                        {token: "{yyyyMMdd}", label: qsTr("紧凑日期")},
                                        {token: "{HH}{mm}{ss}", label: qsTr("时间")},
                                        {token: "{w}x{h}", label: qsTr("尺寸")},
                                        {token: "{app}", label: qsTr("当前程序")}
                                    ]

                                    Rectangle {
                                        id: tokenChip
                                        required property var modelData
                                        height: 26
                                        width: tokenRow.implicitWidth + 14
                                        radius: Theme.controlRadius
                                        color: tokenArea.containsMouse ? Theme.hover : Theme.card
                                        border.width: Theme.edge(card.dpr)
                                        border.color: Theme.cardBorder

                                        MouseArea {
                                            id: tokenArea
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: {
                                                const cur = saveNameInput.text
                                                const sep = cur.length === 0 ? "WinShun_"
                                                    : (cur.endsWith("_") || cur.endsWith("-") || cur.endsWith(" ")) ? cur
                                                    : (cur + "_")
                                                card.editor.captureSaveNameFormat = sep + tokenChip.modelData.token
                                                saveNameInput.text = Qt.binding(() => card.editor.captureSaveNameFormat)
                                            }
                                        }

                                        Row {
                                            id: tokenRow
                                            anchors.centerIn: parent
                                            spacing: 5

                                            Text {
                                                anchors.verticalCenter: parent.verticalCenter
                                                text: tokenChip.modelData.token
                                                color: Theme.text
                                                font.pixelSize: Theme.fontCaption
                                                font.weight: Font.Medium
                                            }
                                            Text {
                                                anchors.verticalCenter: parent.verticalCenter
                                                text: tokenChip.modelData.label
                                                color: Theme.subtext
                                                font.pixelSize: Theme.fontCaption
                                            }
                                        }
                                    }
                                }
                            }
                        ]
                    }
                    SettingRow { // the recording panel's 保存到, findable here as well
                        objectName: "captureRecordingFolderRow"
                        title: qsTr("录屏保存文件夹")
                        description: card.editor.captureRecordingFolder.length > 0 ? card.editor.captureRecordingFolder
                                                                                    : card.editor.captureRecordingDefaultFolder

                        FlatButton {
                            objectName: "captureRecordingFolderOpen"
                            dpr: card.dpr
                            text: qsTr("打开")
                            onClicked: card.editor.openRecordingFolder()
                        }
                        FlatButton {
                            dpr: card.dpr
                            text: qsTr("使用默认")
                            enabled: card.editor.captureRecordingFolder.length > 0
                            onClicked: card.editor.captureRecordingFolder = ""
                        }
                        FlatButton {
                            dpr: card.dpr
                            text: qsTr("选择文件夹…")
                            onClicked: {
                                const chosen = card.editor.pickFolder(qsTr("选择录屏保存文件夹"), card.editor.captureRecordingFolder.length > 0
                                    ? card.editor.captureRecordingFolder : card.editor.captureRecordingDefaultFolder)
                                if (chosen.length > 0) card.editor.captureRecordingFolder = chosen
                            }
                        }
                    }
                    ToggleRow {
                        key: "captureHdrFile"
                        title: qsTr("HDR 屏幕上同时保存 HDR 图片")
                        description: qsTr("在开着 HDR 的屏幕上保存截图时，图片旁边再存一份同名的 .jxr，亮的地方保持原来的亮度，可用 Windows 自带的“照片”查看。复制和贴图不变。")
                    }
                }

                SettingsSection { // 晾衣绳 (LineWindow): the screenshots just taken, at the top of the screen
                    page: 0
                    tab: 2
                    width: parent.width
                    title: qsTr("截图晾衣绳")
                    glyph: String.fromCharCode(0xEB9F) // Picture

                    SettingRow {
                        title: qsTr("把截图挂在屏幕顶部")
                        unlocks: [lineAutoRow, linePeekRow, lineEdgeRow, lineKeyRow, lineZoomRow, lineStyleRow, lineCountRow, lineClickRow]
                        description: qsTr("截图挂在屏幕顶部的一根绳上，平时收在屏幕外。单击复制，拖到聊天窗口、文档或文件夹里就是图片文件，双击继续编辑，右键还有贴到屏幕、识别文字、固定等。也可以从托盘菜单“截图 › 贴图 › 截图晾衣绳”放下它")

                        ToggleSwitch {
                            dpr: card.dpr
                            objectName: "captureLineSwitch"
                            checked: card.editor.captureLine
                            onToggled: (on) => card.editor.captureLine = on
                        }
                    }
                    ToggleRow {
                        id: lineAutoRow
                        objectName: "captureLineAutoRow"
                        sub: true
                        shown: card.editor.captureLine
                        key: "captureLineAuto"
                        title: qsTr("复制、保存或贴图的截图也自动挂上")
                        description: qsTr("关着时绳上只挂你送上去的图：截图或编辑时按 F4（可在“按键”里改）或点工具条上的衣架按钮，贴图上按 F4 或右键“挂到晾衣绳”，资源管理器里右键图片也有这一项。打开后每张复制、保存或贴图的截图都会自己上绳")
                        keywords: qsTr("自动;全部;一刀切;手动;挑选;只挂;不挂;F4;auto;manual;hang").split(";")
                        unlocks: [linePeekRow]
                    }
                    ToggleRow {
                        id: linePeekRow
                        objectName: "captureLinePeekRow"
                        sub: true
                        shown: card.editor.captureLine && card.editor.captureLineAuto
                        key: "captureLinePeek"
                        title: qsTr("自动挂上时放下来看一眼")
                        description: qsTr("截图自动挂上时晾衣绳滑下来约 2 秒，新图挂在最右边；鼠标移上去就留住。你自己送上去的图总会放下来给你看")
                    }
                    ToggleRow {
                        id: lineEdgeRow
                        sub: true
                        shown: card.editor.captureLine
                        key: "captureLineEdge"
                        title: qsTr("鼠标停在屏幕顶边时放下")
                        description: qsTr("停在顶边中间，晾衣绳直接滑下来；停在两边或角上，先出现一个小衣架，往下移到它上面才放下，不会误触。移开后自动收起。只是路过、按着鼠标键或有程序全屏时不会放下")
                        unlocks: [lineKeyRow]
                    }
                    SettingRow {
                        id: lineKeyRow
                        sub: true
                        shown: card.editor.captureLine && card.editor.captureLineEdge
                        title: qsTr("同时要按住的键")
                        description: qsTr("选 Ctrl 或 Shift 后，要按住它、鼠标又停在顶边才放下，停在哪一段都行；平时鼠标碰到顶边不会放下。放下后可以松开键")
                        keywords: qsTr("按住;按键;误触;不想显示;Ctrl;Shift;hold;key").split(";")

                        ScopeTabs {
                            objectName: "captureLineKeyTabs"
                            readonly property var values: ["none", "ctrl", "shift"]
                            labels: [qsTr("不用按"), "Ctrl", "Shift"]
                            current: Math.max(0, values.indexOf(card.editor.captureLineKey))
                            onActivated: (index) => card.editor.captureLineKey = values[index]
                        }
                    }
                    ToggleRow { // GitHub #596
                        id: lineZoomRow
                        sub: true
                        shown: card.editor.captureLine
                        key: "captureLineZoom"
                        title: qsTr("鼠标停在图上时放大查看")
                        description: qsTr("鼠标在绳上的某张图上停一下，就在它下方按原始大小显示这张图（屏幕放不下时缩小到放得下），移开就收起；单击、拖动和右键照常")
                    }
                    SettingRow {
                        id: lineStyleRow
                        sub: true
                        shown: card.editor.captureLine
                        title: qsTr("样式")
                        description: qsTr("玻璃丝：一根透明的细线和小白夹，图片不加边框，尽量不打扰桌面；麻绳木夹：麻绳、小木夹，图片带一圈相纸白边")

                        ScopeTabs {
                            objectName: "captureLineStyleTabs"
                            readonly property var values: ["glass", "twine"]
                            labels: [qsTr("玻璃丝"), qsTr("麻绳木夹")]
                            current: Math.max(0, values.indexOf(card.editor.captureLineStyle))
                            onActivated: (index) => card.editor.captureLineStyle = values[index]
                        }
                    }
                    SettingRow {
                        id: lineClickRow
                        sub: true
                        shown: card.editor.captureLine
                        title: qsTr("双击绳上的图")
                        description: qsTr("编辑：打开编辑窗口，原来的标注还能改；贴到屏幕：钉在屏幕上，可缩放、移动；识别文字：读出图里的字。单击始终是复制，三项在右键菜单里都有")

                        ScopeTabs {
                            objectName: "captureLineClickTabs"
                            readonly property var values: ["edit", "pin", "ocr"]
                            labels: [qsTr("编辑"), qsTr("贴到屏幕"), qsTr("识别文字")]
                            current: Math.max(0, values.indexOf(card.editor.captureLineDoubleClick))
                            onActivated: (index) => card.editor.captureLineDoubleClick = values[index]
                        }
                    }
                    SettingRow {
                        id: lineCountRow
                        sub: true
                        shown: card.editor.captureLine
                        title: qsTr("最多挂几张")
                        description: qsTr("挂满后最早的一张让位给新的，右键“固定在绳上”的不会被挤掉")

                        ScopeTabs {
                            objectName: "captureLineCountTabs"
                            readonly property var counts: [6, 12, 20]
                            labels: [qsTr("6 张"), qsTr("12 张"), qsTr("20 张")]
                            current: Math.max(0, counts.indexOf(card.editor.captureLineCount))
                            onActivated: (index) => card.editor.captureLineCount = counts[index]
                        }
                    }
                }

                SettingsSection {
                    page: 0
                    tab: 2
                    width: parent.width
                    title: qsTr("延时与回看")
                    glyph: "" // History

                    SettingRow { // the delayed capture's seconds
                        title: qsTr("延时截图")
                        description: qsTr("从托盘菜单“截图 › 其他截图方式”选几秒后截图，或截图时按 Ctrl+Shift+D，适合截菜单和悬停提示。再次按截图快捷键或点击倒计时可取消。")

                        ScopeTabs {
                            objectName: "captureDelayTabs"
                            readonly property var seconds: [3, 5, 10]
                            labels: seconds.map(s => qsTr("%1 秒").arg(s))
                            current: seconds.indexOf(card.editor.captureDelay)
                            onActivated: (index) => card.editor.captureDelay = seconds[index]
                        }
                    }
                    SettingRow { // 之前的画面: how many captures , and . bring back
                        title: qsTr("截图时翻看之前的画面")
                        description: qsTr("截图时按 , 翻到上一次截图时的画面，按 . 往回翻：整个屏幕、选区和标注都恢复，可以重新框选或接着改。会在本机保存最近几次截图时的整屏画面；选“关闭”不再保存，并删除已保存的（不影响用关键词找截过的图）。")

                        ScopeTabs {
                            objectName: "captureHistoryTabs"
                            readonly property var counts: [0, 10, 30, 100]
                            labels: counts.map(n => n === 0 ? qsTr("关闭", "capture history") : qsTr("%1 次").arg(n))
                            current: counts.indexOf(card.editor.captureHistoryCount)
                            onActivated: (index) => card.editor.captureHistoryCount = counts[index]
                        }
                    }
                }

            }
        }
    }

    // ---- 鼠标 ----

    GroupSlot {
        id: group3
        group: 3
        content: Component {
            GroupPage {

                SettingsSection { // what the mouse buttons do after a selection (issue #46)
                    page: 0
                    tab: 3
                    width: parent.width
                    title: qsTr("框选后的鼠标操作")
                    glyph: "" // Mouse
                    note: qsTr("选好区域后，或鼠标框住窗口时，使用以下动作；还没选区时右键退出截图。双击左键只在选区内生效（选区外单击用于扩大选区）；中键、侧键和右键在选区外也能触发。标注时右键撤回当前笔画，其他鼠标动作暂停；Esc 可取消选区、重新框选。")
                          + "\n" + qsTr("识别出的文字可直接复制、送到 Win顺 搜索，或用网页搜索列表中的第一个网站查询。")

                    Repeater {
                        model: [
                            { title: qsTr("双击左键"), prop: "captureMouseDoubleLeft", withBack: false },
                            { title: qsTr("右键"), prop: "captureMouseRight", withBack: true },
                            { title: qsTr("中键"), prop: "captureMouseMiddle", withBack: false },
                            { title: qsTr("侧键（后退）"), prop: "captureMouseBack", withBack: false },
                            { title: qsTr("侧键（前进）"), prop: "captureMouseForward", withBack: false }
                        ]

                        delegate: SettingRow {
                            id: mouseRow

                            required property var modelData
                            required property int index
                            readonly property var choices: modelData.withBack ? card.rightChoices : card.mouseChoices
                            readonly property string value: card.mouseValues[index]
                            readonly property int chosen: choices.findIndex(c => c.value === value)

                            title: modelData.title

                            FlatButton {
                                dpr: card.dpr
                                id: pick
                                implicitWidth: card.pickWidth
                                text: mouseRow.chosen >= 0 ? mouseRow.choices[mouseRow.chosen].text : ""
                                trailingGlyph: String.fromCharCode(0xE70D) // ChevronDown
                                onClicked: pickMenu.open = !pickMenu.open
                                onVisibleChanged: if (!visible) pickMenu.open = false

                                DropMenu {
                                    id: pickMenu
                                    anchor: pick
                                    entries: mouseRow.choices.map((c, i) => ({
                                        text: c.text,
                                        glyph: i === mouseRow.chosen ? String.fromCharCode(0xE73E) : "" // CheckMark
                                    }))
                                    onActivated: (i) => card.editor[mouseRow.modelData.prop] = mouseRow.choices[i].value
                                }
                            }
                        }
                    }
                }

            }
        }
    }

    // ---- 贴图 ----

    GroupSlot {
        id: group4
        group: 4
        content: Component {
            GroupPage {
                recordingHotkey: lastPinHotkeyRow.recording || pinHistoryHotkeyRow.recording || pinsHotkeyRow.recording || pinGroupHotkeyRow.recording || restoreHotkeyRow.recording

                SettingsSection {
                    page: 0
                    tab: 4
                    width: parent.width
                    title: qsTr("贴图操作")
                    glyph: "" // Pin

                    SettingRow { // what a double click on a pin does
                        title: qsTr("双击贴图")
                        description: qsTr("复位：回到原来的大小；关闭：贴图不要了；收起：缩成小方块，点一下再展开。贴图里的按键在“按键”分类设置")

                        ScopeTabs {
                            objectName: "capturePinClickTabs"
                            readonly property var values: ["reset", "close", "collapse", "none"]
                            labels: [qsTr("复位"), qsTr("关闭"), qsTr("收起"), qsTr("不做")]
                            current: values.indexOf(card.editor.capturePinDoubleClick)
                            onActivated: (index) => card.editor.capturePinDoubleClick = values[index]
                        }
                    }

                    ToggleRow {
                        key: "capturePinAutoOcr"
                        objectName: "capturePinAutoOcrSwitch"
                        title: qsTr("贴图后自动识别文字")
                        description: qsTr("贴图出现后在后台识别图里的文字，鼠标移到文字上可直接拖选，按复制键复制选中文字；拖空白处或按住 Alt 仍可移动贴图。关闭后仍可按选取文字键或从右键菜单开启")
                    }

                    ToggleRow {
                        key: "capturePinFrame"
                        objectName: "capturePinFrameSwitch"
                        title: qsTr("贴图带边框和阴影")
                        description: qsTr("关闭后贴图只有图片本身，贴在原处和屏幕连成一片。单张贴图可在它的右键菜单“边框和阴影”里单独开关；收起的小块和顶边标签始终带边框")
                    }

                    ToggleRow { // #629: the pins on the screen come back after a restart
                        key: "capturePinKeep"
                        objectName: "capturePinKeepSwitch"
                        title: qsTr("重启后恢复贴图")
                        description: qsTr("Win顺 更新、重新启动或电脑重启后，屏幕上的贴图回到原来的位置、大小和分组，标注还能再编辑；关掉的贴图不会回来。贴图的图片保存在本机的插件数据里，关闭后立即删除")
                    }

                    SettingRow { // #446: recall previous captures/pins on repeated pin hotkey presses
                        title: qsTr("连按贴图键贴出历史记录")
                        description: qsTr("剪贴板没变化时，继续按贴图快捷键按顺序把之前截过或关掉的图贴回来，并保留标注；选“关闭”则只贴当前剪贴板或最近一张")

                        ScopeTabs {
                            objectName: "capturePinHistoryTabs"
                            readonly property var counts: [0, 10, 20, 50]
                            labels: counts.map(n => n === 0 ? qsTr("关闭", "pin history") : qsTr("%1 张").arg(n))
                            current: counts.indexOf(card.editor.capturePinHistoryCount)
                            onActivated: (index) => card.editor.capturePinHistoryCount = counts[index]
                        }
                    }

                    SettingRow { // #446: order for recalling pin history
                        enabled: card.editor.capturePinHistoryCount > 0
                        title: qsTr("历史贴图恢复顺序")
                        description: qsTr("最近关闭优先：优先找回刚关掉的贴图和最新截图；按截图时间：严格按截图先后依次贴出")

                        ScopeTabs {
                            objectName: "capturePinHistoryOrderTabs"
                            readonly property var values: ["closed", "created"]
                            labels: [qsTr("最近关闭优先"), qsTr("按截图时间")]
                            current: values.indexOf(card.editor.capturePinHistoryOrder)
                            onActivated: (index) => card.editor.capturePinHistoryOrder = values[index]
                        }
                    }

                    SettingRow { // #828, #835: what the pin shortcut (and tray/cap Pin) reads
                        title: qsTr("贴图快捷键内容")
                        description: qsTr("全部：优先贴剪贴板里的图片或文字，没变时按顺序找回历史贴图；不贴文字：忽略剪贴板里的文字，只贴图片和历史；仅历史贴图：不读剪贴板，只找回之前贴过并被关闭的贴图（不含未贴过的截图）。托盘菜单和 cap 里的“贴图”也按此生效；截图时按它仍直接贴选区")

                        ScopeTabs {
                            objectName: "capturePinSourceTabs"
                            readonly property var values: ["all", "no_text", "pins"]
                            labels: [qsTr("全部", "pin source"), qsTr("不贴文字"), qsTr("仅历史贴图")]
                            current: values.indexOf(card.editor.capturePinSource)
                            onActivated: (index) => card.editor.capturePinSource = values[index]
                        }

                        bodyShown: card.editor.capturePinHistoryCount === 0 && card.editor.capturePinSource === "pins"
                        body: Text {
                            objectName: "capturePinSourceHistoryNote"
                            width: parent.width
                            text: qsTr("上面已关闭历史记录，“仅历史贴图”不会找回任何贴图；请先选择 10、20 或 50 张")
                            color: Theme.danger
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        }
                    }
                }

                SettingsSection { // #451: pin groups by work context
                    page: 0
                    tab: 4
                    width: parent.width
                    title: qsTr("贴图分组")
                    glyph: "" // Folder

                    SettingRow {
                        id: pinGroupsRow
                        property string groupError: ""
                        title: qsTr("分组管理")
                        description: qsTr("为不同工作场景建立贴图分组，切换分组时只显示当前组的贴图；删除分组后，里面的贴图会安全回到“默认”分组。也可从贴图右键菜单、托盘菜单或 cap 搜索里操作")

                        InputBox {
                            id: newPinGroupInput
                            objectName: "capturePinGroupInput"
                            dpr: card.dpr
                            implicitWidth: 168
                            maximumLength: 32
                            placeholder: qsTr("新分组名称")
                            error: pinGroupsRow.groupError.length > 0
                            onTextChanged: if (pinGroupsRow.groupError.length > 0) pinGroupsRow.groupError = ""
                            onAccepted: {
                                const err = card.editor.addPinGroup(text)
                                pinGroupsRow.groupError = err
                                if (err.length === 0)
                                    text = ""
                            }
                        }
                        FlatButton {
                            objectName: "capturePinGroupAddButton"
                            dpr: card.dpr
                            text: qsTr("新建")
                            enabled: newPinGroupInput.text.trim().length > 0
                            onClicked: {
                                const err = card.editor.addPinGroup(newPinGroupInput.text)
                                pinGroupsRow.groupError = err
                                if (err.length === 0)
                                    newPinGroupInput.text = ""
                            }
                        }

                        body: [
                            Text {
                                width: parent ? parent.width : 0
                                visible: pinGroupsRow.groupError.length > 0
                                text: pinGroupsRow.groupError
                                color: Theme.danger
                                font.pixelSize: Theme.fontCaption
                                wrapMode: Text.WordWrap
                            },
                            Flow {
                                width: parent ? parent.width : 0
                                spacing: 8

                                Repeater {
                                    model: card.editor.capturePinGroups

                                    Rectangle {
                                        id: groupChip
                                        required property var modelData
                                        readonly property bool active: modelData.active === true
                                        readonly property bool builtin: modelData.builtin === true
                                        height: 28
                                        width: chipRow.implicitWidth + 16
                                        radius: Theme.controlRadius
                                        color: active ? Theme.accentFill : chipArea.containsMouse ? Theme.hover : Theme.card
                                        border.width: active ? 0 : Theme.edge(card.dpr)
                                        border.color: Theme.cardBorder

                                        MouseArea {
                                            id: chipArea
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: card.editor.selectPinGroup(groupChip.modelData.id)
                                        }

                                        Row {
                                            id: chipRow
                                            anchors.centerIn: parent
                                            spacing: 6

                                            Text {
                                                anchors.verticalCenter: parent.verticalCenter
                                                text: groupChip.modelData.name
                                                color: groupChip.active ? Theme.accentText : Theme.text
                                                font.pixelSize: Theme.fontCaption
                                                font.weight: groupChip.active ? Font.DemiBold : Font.Normal
                                            }
                                            Item {
                                                visible: !groupChip.builtin
                                                anchors.verticalCenter: parent.verticalCenter
                                                width: 16
                                                height: 16

                                                Glyph {
                                                    anchors.centerIn: parent
                                                    glyph: "" // Cancel
                                                    size: 12
                                                    color: groupChip.active ? Theme.accentText
                                                         : removeArea.containsMouse ? Theme.danger : Theme.subtext
                                                }
                                                MouseArea {
                                                    id: removeArea
                                                    anchors.fill: parent
                                                    hoverEnabled: true
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: (mouse) => {
                                                        mouse.accepted = true
                                                        card.editor.removePinGroup(groupChip.modelData.id)
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }

                                Rectangle {
                                    id: allGroupsChip
                                    visible: card.editor.capturePinGroups.length > 1
                                    readonly property bool active: card.editor.capturePinGroupsShowAll
                                    height: 28
                                    width: allChipText.implicitWidth + 20
                                    radius: Theme.controlRadius
                                    color: active ? Theme.accentFill : allChipArea.containsMouse ? Theme.hover : Theme.card
                                    border.width: active ? 0 : Theme.edge(card.dpr)
                                    border.color: Theme.cardBorder

                                    Text {
                                        id: allChipText
                                        anchors.centerIn: parent
                                        text: qsTr("显示全部")
                                        color: allGroupsChip.active ? Theme.accentText : Theme.text
                                        font.pixelSize: Theme.fontCaption
                                        font.weight: allGroupsChip.active ? Font.DemiBold : Font.Normal
                                    }
                                    MouseArea {
                                        id: allChipArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: card.editor.selectPinGroup("*")
                                    }
                                }
                            }
                        ]
                    }
                }

                SettingsSection {
                    page: 0
                    tab: 4
                    width: parent.width
                    title: qsTr("快捷键")
                    glyph: "" // Keyboard

                    HotkeyRow {
                        id: lastPinHotkeyRow
                        objectName: "capturePinImageHotkey"
                        title: qsTr("贴图的快捷键")
                        description: card.editor.capturePinSource === "pins"
                            ? qsTr("当前已设为“仅历史贴图”：不读取剪贴板，只按历史顺序找回之前贴过并被关闭的贴图（并保留标注，不含未贴过的截图；重启后内存历史清空）。截图时按它直接贴出选区，可以和“截图时 › 贴到屏幕”设成同一个键。不设时仍可从托盘菜单操作")
                            : card.editor.capturePinSource === "no_text"
                            ? qsTr("优先贴剪贴板里的图片或复制的图片文件，忽略剪贴板里的文字；连续按下会按顺序贴出之前的历史截图与贴图（并保留标注）。截图时按它直接贴出选区，可以和“截图时 › 贴到屏幕”设成同一个键。不设时仍可从托盘菜单操作")
                            : qsTr("优先贴剪贴板里的图片、复制的图片文件或文字（本地图片在资源管理器 Ctrl+C 后按此键即可贴图）；连续按下会按顺序贴出之前的历史截图与贴图（并保留标注）。截图时按它直接贴出选区，可以和“截图时 › 贴到屏幕”设成同一个键。不设时仍可从托盘菜单操作")
                        hotkey: card.editor.captureLastPinHotkey
                        error: card.editor.captureLastPinHotkeyError
                        onRecorded: (hotkey) => card.editor.captureLastPinHotkey = hotkey
                    }
                    HotkeyRow { // #868: open the visual pin history overview window
                        id: pinHistoryHotkeyRow
                        objectName: "capturePinHistoryHotkey"
                        title: qsTr("打开历史贴图的快捷键")
                        description: qsTr("打开历史贴图窗口，直观查看所有可找回的贴图、点击恢复或删除不需要的记录；不设时可从托盘菜单“截图 › 贴图 › 历史贴图…”或 cap 搜索打开")
                        hotkey: card.editor.capturePinHistoryHotkey
                        error: card.editor.capturePinHistoryHotkeyError
                        onRecorded: (hotkey) => card.editor.capturePinHistoryHotkey = hotkey
                    }
                    HotkeyRow {
                        id: pinsHotkeyRow
                        title: qsTr("隐藏 / 显示全部贴图的快捷键")
                        description: qsTr("按一下藏起所有贴图，再按一下放回来；新贴一张图时也会放回来。不设就只能从托盘菜单或贴图的右键菜单操作")
                        hotkey: card.editor.capturePinsHotkey
                        error: card.editor.capturePinsHotkeyError
                        onRecorded: (hotkey) => card.editor.capturePinsHotkey = hotkey
                    }
                    HotkeyRow { // #451: cycle pin groups
                        id: pinGroupHotkeyRow
                        objectName: "capturePinGroupHotkey"
                        title: qsTr("切换贴图分组的快捷键")
                        description: qsTr("按一下依次切换贴图分组，只显示当前分组的贴图；不设时仍可从贴图右键菜单、托盘菜单或 cap 搜索切换")
                        hotkey: card.editor.capturePinGroupHotkey
                        error: card.editor.capturePinGroupHotkeyError
                        onRecorded: (hotkey) => card.editor.capturePinGroupHotkey = hotkey
                    }
                    HotkeyRow {
                        id: restoreHotkeyRow
                        title: qsTr("找回穿透贴图的快捷键")
                        description: qsTr("设成“鼠标穿透”的贴图点不到时，按它让所有贴图都能点；平时按住 Ctrl 把鼠标放上去也行")
                        hotkey: card.editor.capturePinsRestoreHotkey
                        error: card.editor.capturePinsRestoreHotkeyError
                        onRecorded: (hotkey) => card.editor.capturePinsRestoreHotkey = hotkey
                    }
                }

            }
        }
    }

    // ---- 打码 ----

    GroupSlot {
        id: group5
        group: 5
        content: Component {
            GroupPage {

                SettingsSection { // smart redaction (4.1)
                    page: 0
                    tab: 5
                    width: parent.width
                    title: qsTr("智能打码")
                    glyph: "" // Admin (shield)
                    note: qsTr("在打码工具里点“智能打码”（或按 Shift+B），自动找出图里的手机号、身份证号、银行卡号、邮箱、密钥和密码、本机用户名，一次全部盖住，Ctrl+Z 一次撤销。识别在本机完成，图和文字都不会发出去；自动找的可能有漏，发出去前再看一眼")

                    ToggleRow {
                        key: "captureSmartPrescan"
                        title: qsTr("框选后自动识别")
                        description: qsTr("选好区域停一会儿，就在后台找要打码的内容，找到了在工具条边上提示“发现 N 处”。关掉后，点“智能打码”时才识别")
                    }
                    ToggleRow {
                        key: "captureSmartIpMac"
                        title: qsTr("也打码 IP 和 MAC 地址")
                    }
                    ToggleRow {
                        key: "captureSmartAllText"
                        title: qsTr("把所有文字都打码")
                        description: qsTr("点“智能打码”就盖住图里每一行字")
                    }
                    SettingRow { // the user's own words
                        title: qsTr("我自己的词")
                        description: qsTr("图里出现这些词就打码，用逗号隔开，比如项目代号、客户名")

                        InputBox {
                            dpr: card.dpr
                            id: wordsBox
                            objectName: "captureSmartWords"
                            width: 220
                            text: card.editor.captureSmartWords
                            maximumLength: 400
                            function commit() {
                                card.editor.captureSmartWords = text
                                text = Qt.binding(() => card.editor.captureSmartWords)
                            }
                            onAccepted: commit()
                            onEditingFinished: commit()
                        }
                    }
                }

            }
        }
    }

    // ---- 工具条 ----

    GroupSlot {
        id: group6
        group: 6
        content: Component {
            GroupPage {

                SettingsSection { // which action buttons the toolbar shows (#57)
                    page: 0
                    tab: 6
                    width: parent.width
                    title: qsTr("工具条上的按钮")
                    glyph: "" // ViewAll
                    note: qsTr("下面就是截图时的工具条，上面一行靠近选区。按住按钮拖动可以换位置，也能拖到另一行；点一下隐藏或显示，隐藏后快捷键仍可使用。“二维码”只在选区里有二维码时出现。识别文字没有快捷键，隐藏后可在“鼠标”分类设置动作。")

                    SettingRow { // #589: looked for here by who turned 选好就复制 on and then found no toolbar
                        objectName: "captureToolbarNeverShown"
                        shown: card.editor.captureCopyOnSelect
                        title: qsTr("现在截图时不会出现工具条")
                        description: qsTr("“选好就复制”开着：松开鼠标或点选窗口就直接复制并结束。要用工具条标注，先把它关掉。")

                        FlatButton {
                            dpr: card.dpr
                            objectName: "captureToolbarCopyOnSelectOff"
                            text: qsTr("关闭“选好就复制”")
                            onClicked: card.editor.captureCopyOnSelect = false
                        }
                    }

                    SettingRow { // (#57, #579)
                        title: qsTr("按钮的顺序和显示")

                        FlatButton {
                            dpr: card.dpr
                            objectName: "captureToolbarReset"
                            visible: card.editor.captureToolbarChanged
                            flat: true
                            text: qsTr("恢复默认")
                            onClicked: card.editor.resetCaptureToolbar()
                        }
                    }
                    Item {
                        width: parent ? parent.width : 0
                        implicitHeight: toolbarEditor.implicitHeight + 24

                        CaptureToolbarEditor {
                            id: toolbarEditor
                            objectName: "captureToolbarEditor"
                            x: 18
                            y: 12
                            width: parent.width - 36
                            dpr: card.dpr
                            order: card.editor.captureToolbarOrder
                            hidden: card.hiddenButtons
                            onMoved: (order) => card.editor.captureToolbarOrder = order
                            onToggled: (id, shown) => card.setButtonShown(id, shown)
                        }
                    }
                    SettingRow { // GitHub #790
                        objectName: "captureToolbarFamiliesRow"
                        title: qsTr("同类按钮合在一起")
                        description: qsTr("矩形和椭圆、箭头和直线、画笔和荧光笔，以及识别文字、表格、公式、二维码，各合成一个按钮。鼠标停上去就展开，点哪个用哪个")
                        tip: qsTr("直接点按钮就用它正显示的那个：画图工具显示上次用的，识别类显示上面排在最前的。快捷键不变")

                        ToggleSwitch {
                            objectName: "captureToolbarFamiliesSwitch"
                            dpr: card.dpr
                            checked: card.editor.captureToolbarFamilies
                            onToggled: (on) => card.editor.captureToolbarFamilies = on
                        }
                    }
                    SettingRow { // GitHub #796
                        objectName: "captureToolbarFoldSecondRowRow"
                        title: qsTr("默认收起第二行")
                        description: qsTr("截图时先只显示第一行，需要时点第一行末尾的展开按钮再显示第二行")
                        tip: qsTr("展开后本次截图保持展开，下次截图再自动收起；第二行里的按钮移空或全部隐藏时不显示展开按钮。收起时第二行功能的快捷键照常可用")

                        ToggleSwitch {
                            objectName: "captureToolbarFoldSecondRowSwitch"
                            dpr: card.dpr
                            checked: card.editor.captureToolbarFoldSecondRow
                            onToggled: (on) => card.editor.captureToolbarFoldSecondRow = on
                        }
                    }
                }
            }
        }
    }
}
