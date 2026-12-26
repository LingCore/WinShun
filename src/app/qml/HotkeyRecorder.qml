import QtQuick
import WinShun

// Click, then press the key combination. Esc cancels, Backspace clears.
// While it records, the keys come straight from the keyboard (SettingsEditor
// starts a ShortcutCapture), so that Alt+Space, Win+… and combinations other
// programs registered arrive here too.
//
// keyMode: a key inside a window (the screen capture's, #187), not a global
// hotkey. Every key but the modifiers and Tab (the focus's) is handed over
// as it is, Esc and Backspace too, through keyPressed; whoever takes it
// decides and calls stop(). A second click cancels.
Rectangle {
    id: recorder

    property string hotkey
    property bool previewShortcut: false
    property bool allowLetter: false // Only a clipboard entry can own a panel-local letter.
    property bool keyMode: false
    // tapMode: one key to double tap, a modifier alone too. Every key but
    // Tab goes to keyPressed (whoever takes it calls stop()); Esc cancels,
    // Backspace clears.
    property bool tapMode: false
    // The keys are kept somewhere else: shown here, a click or Enter goes
    // there (opened) instead of recording.
    property bool opensElsewhere: false
    property int keyMinimumWidth: 140 // keyMode: the narrowest the box gets (a page lines its boxes up with it)
    property string prompt: qsTr("请按下组合键…")
    property string placeholder: qsTr("点击设置快捷键")
    readonly property bool recording: activeFocus && !opensElsewhere
    property string partial // modifiers held so far, or a hint
    property bool partialIsHint: false
    property real dpr: Screen.devicePixelRatio // one Screen attached object for all its items (GitHub #111)

    signal recorded(string hotkey)
    signal keyPressed(int key, int modifiers, int scanCode)
    signal opened()

    function modifierNames(modifiers) {
        const names = [] // in Windows' own order: Win + Ctrl + Alt + Shift
        if (modifiers & Qt.MetaModifier) names.push("Win")
        if (modifiers & Qt.ControlModifier) names.push("Ctrl")
        if (modifiers & Qt.AltModifier) names.push("Alt")
        if (modifiers & Qt.ShiftModifier) names.push("Shift")
        return names
    }

    readonly property string marks: "-=[]\\;',./" // HotkeyText.h's kPunctuationKeys
    readonly property string shiftedMarks: "_+{}|:\"<>?" // what each types with Shift held, in the same order

    // The key part, in the spelling the app's hotkey parser understands.
    function keyName(key) {
        if (key >= Qt.Key_A && key <= Qt.Key_Z) return String.fromCharCode(key)
        if (key >= Qt.Key_0 && key <= Qt.Key_9) return String.fromCharCode(key)
        if (key >= Qt.Key_F1 && key <= Qt.Key_F24) return "F" + (key - Qt.Key_F1 + 1)
        if (key === Qt.Key_Space) return "Space"
        if (key === Qt.Key_Home) return "Home"
        if (key === Qt.Key_End) return "End"
        if (key === Qt.Key_PageUp) return "PgUp"
        if (key === Qt.Key_PageDown) return "PgDown"
        if (key === Qt.Key_QuoteLeft || key === Qt.Key_AsciiTilde) return "`"
        if (key < 128) { // the marks beside the letters, by the mark on them: Qt's key codes are the marks' own
            const ch = String.fromCharCode(key)
            if (marks.indexOf(ch) >= 0) return ch
            // Without the capture Qt names the key by what Shift makes of it (the right bracket key arrives as a right brace)
            const typedWithShift = shiftedMarks.indexOf(ch)
            if (typedWithShift >= 0) return marks[typedWithShift]
        }
        const shiftedDigit = ")!@#$%^&*(".indexOf(String.fromCharCode(key)) // from Qt, without the capture, Shift+1 arrives as "!"
        if (key < 128 && shiftedDigit >= 0) return String(shiftedDigit)
        return ""
    }

    function stop() {
        partial = ""
        partialIsHint = false
        focus = false
    }

    // Wide enough for the longest label it shows itself, so it does not
    // change width while recording.
    TextMetrics {
        id: widest
        font.pixelSize: Theme.fontBody
        font.weight: Theme.fontStrong
        text: qsTr("这个键不能用，换一个试试")
    }
    TextMetrics {
        id: widest2
        font.pixelSize: Theme.fontBody
        font.weight: Theme.fontStrong
        text: qsTr("请同时按住 Ctrl、Alt 或 Win")
    }
    TextMetrics {
        id: prompted
        font.pixelSize: Theme.fontBody
        text: recorder.prompt
    }
    // Keep the keycaps inside the field when a chord has several modifiers.
    implicitWidth: Math.max(keyMode ? keyMinimumWidth : Math.max(150, widest.width, widest2.width, prompted.width) + 28,
                            keycaps.implicitWidth + 24)
    implicitHeight: [32, 36, 40][Theme.step]
    radius: Theme.controlRadius
    activeFocusOnTab: true
    // For screen readers and UI Automation: a button that records, named
    // by what it holds.
    Accessible.role: Accessible.Button
    Accessible.name: recording ? qsTr("正在录制快捷键") : hotkey.length > 0 ? hotkey : qsTr("录制快捷键")
    Accessible.onPressAction: opensElsewhere ? opened() : recording ? stop() : forceActiveFocus()
    color: "transparent"

    Hook { // the style's field (Theme.inputField): recording is its focus
        id: field
        anchors.fill: parent
        part: Theme.inputField
        focused: recorder.activeFocus
        hovered: area.containsMouse
        dpr: recorder.dpr
    }

    onRecordingChanged: if (!recording) { partial = ""; partialIsHint = false }
    // Keeping the focus on another page, or in a window closed or left, it
    // would go on taking the keys (Win among them) as soon as the window is
    // in front again. `focus`, not `recording`: in a window left, no item has
    // the active focus any more.
    onVisibleChanged: if (!visible && focus) stop()

    Connections {
        target: recorder.Window.window
        function onActiveChanged() {
            if (!recorder.Window.window.active && recorder.focus)
                recorder.stop()
        }
    }

    Keys.onPressed: (event) => {
        if (opensElsewhere) {
            event.accepted = event.key === Qt.Key_Return || event.key === Qt.Key_Enter || event.key === Qt.Key_Space
            if (event.accepted)
                opened()
            return
        }
        event.accepted = true
        const mods = modifierNames(event.modifiers)
        if (tapMode) {
            if (event.key === Qt.Key_Escape) {
                stop()
            } else if (event.key === Qt.Key_Backspace || event.key === Qt.Key_Delete) {
                recorded("")
                stop()
            } else if (event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab) {
                event.accepted = false // keep Tab for moving the focus
            } else if (!event.isAutoRepeat) {
                keyPressed(event.key, event.modifiers, event.nativeScanCode)
            }
            return
        }
        switch (event.key) {
        case Qt.Key_Control:
        case Qt.Key_Alt:
        case Qt.Key_Shift:
        case Qt.Key_Meta:
            partial = mods.join(" + ") + " + …"
            partialIsHint = false
            return
        }
        if (keyMode) {
            if ((event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab) && mods.length === 0)
                event.accepted = false // keep Tab for moving the focus
            else
                keyPressed(event.key, event.modifiers, event.nativeScanCode)
            return
        }
        switch (event.key) {
        case Qt.Key_Escape:
            stop()
            return
        case Qt.Key_Backspace:
        case Qt.Key_Delete:
            if (mods.length === 0) {
                recorded("")
                stop()
                return
            }
            break
        case Qt.Key_Tab:
        case Qt.Key_Backtab:
            if (mods.length === 0) { // keep Tab for moving the focus
                event.accepted = false
                return
            }
            break
        }
        // The number pad's keys make no hotkey: "Ctrl+0" would be the main row's 0.
        const key = event.modifiers & Qt.KeypadModifier ? "" : keyName(event.key)
        const combination = mods.concat([key]).join("+")
        const letter = allowLetter && event.modifiers === Qt.NoModifier && event.key >= Qt.Key_A && event.key <= Qt.Key_Z
        if (key.length === 0) {
            partial = qsTr("这个键不能用，换一个试试")
            partialIsHint = true
        } else if (!letter && !(previewShortcut ? HotkeyRule.previewAllowed(combination) : HotkeyRule.allowed(combination))) {
            partial = previewShortcut ? qsTr("这个快捷键与其他操作冲突") : qsTr("请同时按住 Ctrl、Alt 或 Win")
            partialIsHint = true
        } else {
            recorded(combination)
            stop()
        }
    }
    Keys.onReleased: (event) => {
        event.accepted = true
        if (!partialIsHint)
            partial = modifierNames(event.modifiers).length > 0 ? partial : ""
    }

    Text {
        id: label
        anchors.centerIn: parent
        width: Math.min(implicitWidth, parent.width - 28)
        elide: Text.ElideRight
        visible: recorder.recording
        text: recorder.partial.length > 0 ? recorder.partial : recorder.prompt
        color: recorder.partialIsHint ? Theme.danger : Theme.text
        font.pixelSize: Theme.fontBody
        font.weight: Font.Normal
    }

    Row {
        visible: !recorder.recording && recorder.hotkey.length === 0
        x: Theme.snap((parent.width - width) / 2, recorder.dpr)
        y: Theme.snap((parent.height - height) / 2, recorder.dpr)
        spacing: 6

        Glyph {
            anchors.verticalCenter: parent.verticalCenter
            glyph: "\uE765"
            size: 16
            color: area.containsMouse ? Theme.accent : Theme.subtext
        }

        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: recorder.placeholder
            color: area.containsMouse ? Theme.accent : Theme.subtext
            font.pixelSize: Theme.fontCaption
        }
    }

    Row {
        id: keycaps
        visible: !recorder.recording && recorder.hotkey.length > 0
        x: Theme.snap((parent.width - width) / 2, recorder.dpr)
        y: Theme.snap((parent.height - height) / 2, recorder.dpr)
        spacing: 4

        Repeater {
            model: recorder.hotkey.length > 0 ? recorder.hotkey.split("+") : []

            delegate: Row {
                required property int index
                required property string modelData

                anchors.verticalCenter: parent ? parent.verticalCenter : undefined
                spacing: 4

                Text {
                    visible: index > 0
                    width: Theme.snapUp(implicitWidth, recorder.dpr)
                    anchors.verticalCenter: parent ? parent.verticalCenter : undefined
                    horizontalAlignment: Text.AlignHCenter
                    text: "+"
                    color: Theme.subtext
                    font.pixelSize: Theme.fontCaption
                }

                Item {
                    anchors.verticalCenter: parent ? parent.verticalCenter : undefined
                    width: Math.max(24, Theme.snapUp(keyPartText.implicitWidth + 12, recorder.dpr))
                    height: 24

                    Hook { // the style's key cap (Theme.keyHint): the chord's keys only tell
                        id: keyPartCap
                        anchors.fill: parent
                        part: Theme.keyHint
                        dpr: recorder.dpr
                    }
                    Text {
                        id: keyPartText
                        x: Theme.snap((parent.width - width) / 2, recorder.dpr)
                        y: Theme.snap((parent.height - height) / 2 + keyPartCap.out("contentOffsetY", 0), recorder.dpr)
                        text: modelData
                        color: keyPartCap.out("foreground", Theme.text)
                        font.pixelSize: Theme.fontCaption
                        font.weight: Theme.fontStrong
                    }
                }
            }
        }
    }

    MouseArea {
        id: area
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: recorder.opensElsewhere ? recorder.opened() : recorder.recording ? recorder.stop() : recorder.forceActiveFocus()
    }

}
