pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// What a rule does, chosen in one panel: the categories of built-in actions
// on the left, the chosen one's actions on the right; under them the other
// kinds (keys to press, a program or file or address to open, words to
// type, nothing). Keys are recorded here, in the window; Win+… and the like
// that Windows keeps for itself can be written instead.
//
// ask() opens it for a button: `choose(kind, value, name)` gets what was
// chosen (kind "builtin" with the action's id, "keys", "open", "type",
// "nothing") and the words of 提示文字 under it, `cancel()` runs when it is
// closed without a choice. With `rename(name)`, 提示文字 is there: the rule's
// own words for the hint in place of the action's title (GitHub #472), kept
// when it closes with a choice, with Enter in it, or with a click elsewhere;
// Esc drops them.
PickerPanel {
    id: picker

    required property GestureEditor editor
    // What the rule does now ({kind, id}, as RulesModel's roles give it), to mark it.
    property var current: ({ kind: "none", id: "" })
    property string stage: "menu" // menu | keys | open | url | type
    property int category: 0
    property var chooseHandler: null
    property var cancelHandler: null
    property var renameHandler: null
    property string nameStart // 提示文字 as it opened
    property bool decided: false
    property string keysProblem
    property string typed // the words of the type box, once they were taken from it
    property bool typedTaken: false

    readonly property int leftWidth: 192
    readonly property int rightWidth: 312
    readonly property int pad: Theme.menuPadding
    // As many rows as the longest category has (系统 has 14; GitHub #610: with
    // 12 written here its last ones ran over 提示文字 and out of the box), and
    // as the left column needs: the categories, the line (less than a row),
    // the five other kinds. Not more than the window has room for, with a gap
    // of 8 above and below: a column too long for that scrolls.
    readonly property int longest: editor.categories.reduce((most, c) => Math.max(most, c.items.length), 0)
    readonly property int leftRows: editor.categories.length + 6
    readonly property int roomRows: parent
        ? Math.floor((parent.height - 16 - 2 * pad - footerHeight) / Theme.menuItemHeight) : longest
    readonly property int rows: Math.max(4, Math.min(Math.max(leftRows, longest), roomRows))
    readonly property bool named: renameHandler !== null
    readonly property int footerHeight: named ? 12 + 32 + 4 : 0 // a line and room, 提示文字, room under it

    function ask(button: Item, now: var, choose: var, cancel: var, rename: var) {
        if (open && anchor === button) {
            open = false
            return
        }
        if (open)
            open = false
        decided = false
        typedTaken = false
        chooseHandler = choose
        cancelHandler = cancel
        renameHandler = rename ?? null
        current = now ?? ({ kind: "none", id: "" })
        nameStart = current.name ?? ""
        nameInput.text = nameStart
        anchor = button
        stage = "menu"
        keysProblem = ""
        const here = editor.categories.findIndex(c => c.items.some(item => item.id === current.id))
        category = current.kind === "builtin" && here >= 0 ? here : 0
        open = true
    }

    function choose(kind: string, value: string) {
        const handler = chooseHandler // closing lets go of it
        const name = nameInput.text
        decided = true
        open = false
        if (handler)
            handler(kind, value, name)
    }

    function stageFor(next: string) {
        stage = next
        keysProblem = ""
        if (next === "keys") {
            Qt.callLater(() => recorder.forceActiveFocus())
        } else if (next === "open") {
            Qt.callLater(() => pathInput.takeFocus())
        } else if (next === "url") {
            Qt.callLater(() => urlInput.takeFocus())
        }
    }

    boxWidth: leftWidth + 1 + rightWidth + 2 * pad
    boxHeight: rows * Theme.menuItemHeight + 2 * pad + footerHeight

    // The rules were replaced (the plugin sent others): the row it was for is not there any more.
    Connections {
        target: picker.editor.rules
        function onModelReset() { picker.open = false }
    }

    onClosed: {
        if (!decided) {
            // A rule there is, its words changed, not dropped with Esc.
            if (renameHandler && !escaped && current.kind !== "none" && nameInput.text !== nameStart)
                renameHandler(nameInput.text)
            if (cancelHandler)
                cancelHandler()
        }
        chooseHandler = null
        cancelHandler = null
        renameHandler = null
    }

    // ---- the left column: categories, then the other kinds ----
    Flickable {
        id: leftView
        objectName: "pickerKinds"
        x: picker.pad
        y: picker.pad
        width: picker.leftWidth
        height: picker.rows * Theme.menuItemHeight
        contentHeight: left.height
        boundsBehavior: Flickable.StopAtBounds
        interactive: contentHeight > height
        clip: interactive

        Column {
            id: left
            width: picker.leftWidth

            Repeater {
                model: picker.editor.categories

                delegate: PickRow {
                    id: categoryRow

                    required property var modelData
                    required property int index

                    width: left.width
                    icon: modelData.icon
                    text: modelData.title
                    chevron: true
                    active: picker.stage === "menu" && picker.category === index
                    onEntered: if (picker.stage === "menu") picker.category = index
                    onClicked: {
                        picker.stage = "menu"
                        picker.category = index
                    }
                }
            }

            Item { // a line between the built-in actions and the others
                width: left.width
                height: 9

                Hook {
                    x: 10
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width - 20
                    height: Theme.edge(picker.dpr)
                    part: Theme.separator
                    extra: ({ card: true })
                    orientation: Qt.Horizontal
                    dpr: picker.dpr
                }
            }

            PickRow {
                width: left.width
                icon: "ph:keyboard"
                text: qsTr("按下按键…")
                marked: picker.current.kind === "keys"
                active: picker.stage === "keys"
                onClicked: picker.stageFor("keys")
            }
            PickRow {
                width: left.width
                icon: "ph:arrow-square-out"
                text: qsTr("打开程序或文件…")
                marked: picker.current.kind === "open" && picker.current.id.indexOf("://") < 0
                active: picker.stage === "open"
                onClicked: picker.stageFor("open")
            }
            PickRow {
                width: left.width
                icon: "ph:globe-simple"
                text: qsTr("打开网址…")
                marked: picker.current.kind === "open" && picker.current.id.indexOf("://") >= 0
                active: picker.stage === "url"
                onClicked: picker.stageFor("url")
            }
            PickRow {
                width: left.width
                icon: "ph:text-t"
                text: qsTr("输入文字…")
                marked: picker.current.kind === "type"
                active: picker.stage === "type"
                onClicked: picker.stageFor("type")
            }
            PickRow {
                width: left.width
                icon: "ph:prohibit"
                text: qsTr("什么都不做")
                marked: picker.current.kind === "nothing"
                onClicked: picker.choose("nothing", "")
            }
        }
    }
    ListScrollBar {
        x: leftView.x + leftView.width - width
        y: leftView.y
        height: leftView.height
        visible: leftView.visible && scrollable
        flickable: leftView
        dpr: picker.dpr
    }

    Hook { // the line between the two columns
        x: picker.pad + picker.leftWidth
        y: picker.pad
        width: Theme.edge(picker.dpr)
        height: picker.rows * Theme.menuItemHeight
        part: Theme.separator
        extra: ({ card: true })
        orientation: Qt.Vertical
        dpr: picker.dpr
    }

    // ---- the right column ----
    readonly property real rightX: picker.pad + picker.leftWidth + 1

    Flickable { // the chosen category's actions; they scroll in a window too low for them all
        id: actions
        objectName: "pickerActions"

        readonly property var items: picker.editor.categories[picker.category]?.items ?? []

        // The one in use now in sight as its category opens, else from the top.
        function showMarked() {
            const at = picker.current.kind === "builtin" ? items.findIndex(item => item.id === picker.current.id) : -1
            const rowTop = Math.max(0, at) * Theme.menuItemHeight
            contentY = Math.max(0, Math.min(rowTop + Theme.menuItemHeight - height, contentHeight - height))
        }

        x: picker.rightX
        y: picker.pad
        width: picker.rightWidth
        height: picker.rows * Theme.menuItemHeight
        visible: picker.stage === "menu"
        contentHeight: actionRows.height
        boundsBehavior: Flickable.StopAtBounds
        interactive: contentHeight > height
        clip: interactive
        onItemsChanged: showMarked()
        onHeightChanged: showMarked()

        Column {
            id: actionRows
            width: actions.width

            Repeater {
                model: actions.items

                delegate: PickRow {
                    required property var modelData

                    width: actionRows.width
                    text: modelData.title
                    note: modelData.note
                    marked: picker.current.kind === "builtin" && picker.current.id === modelData.id
                    onClicked: picker.choose("builtin", modelData.id)
                }
            }
        }
    }
    ListScrollBar {
        x: actions.x + actions.width - width
        y: actions.y
        height: actions.height
        visible: actions.visible && scrollable
        flickable: actions
        dpr: picker.dpr
    }

    Column { // keys: pressed here, or written
        x: picker.rightX + 12
        y: picker.pad + 6
        width: picker.rightWidth - 24
        spacing: 8
        visible: picker.stage === "keys"

        Text {
            width: parent.width
            text: qsTr("点一下下面的框，再按想用的按键，例如 F5、Ctrl+Shift+T。按 Esc 取消")
            color: Theme.subtext
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
        }
        HotkeyRecorder {
            id: recorder
            width: parent.width
            keyMode: true
            keyMinimumWidth: picker.rightWidth - 24
            hotkey: picker.current.kind === "keys" ? picker.current.id : ""
            prompt: qsTr("请按下按键…")
            placeholder: qsTr("点这里，再按键")
            onRecordingChanged: picker.editor.setRecording(recording) // the plugin's shortcuts let go: they reach here too
            onKeyPressed: (key, modifiers, scanCode) => {
                if (key === Qt.Key_Escape && modifiers === Qt.NoModifier) {
                    picker.escaped = true
                    picker.open = false
                    return
                }
                const text = picker.editor.keyText(key, modifiers, scanCode)
                if (text.length === 0) {
                    picker.keysProblem = qsTr("这个键不能用，换一个试试")
                    return
                }
                stop()
                picker.choose("keys", text)
            }
        }
        Text {
            width: parent.width
            visible: picker.keysProblem.length > 0
            text: picker.keysProblem
            color: Theme.danger
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
        }
        Text {
            width: parent.width
            topPadding: 6
            text: qsTr("按不出来的组合（例如 Win+D）直接写在这里：")
            color: Theme.subtext
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
        }
        Row {
            width: parent.width
            spacing: 8

            InputBox {
                id: keysInput
                width: parent.width - keysOk.width - parent.spacing
                height: 32
                placeholder: "Win+D"
                error: text.length > 0 && !picker.editor.keysValid(text)
                onAccepted: if (picker.editor.keysValid(text)) picker.choose("keys", text.trim())
            }
            FlatButton {
                id: keysOk
                height: 32
                text: qsTr("确定")
                highlighted: true
                enabled: picker.editor.keysValid(keysInput.text)
                onClicked: picker.choose("keys", keysInput.text.trim())
            }
        }
    }

    Column { // a program, a shortcut, a file or a folder
        x: picker.rightX + 12
        y: picker.pad + 6
        width: picker.rightWidth - 24
        spacing: 8
        visible: picker.stage === "open"

        Text {
            width: parent.width
            text: qsTr("写下它的位置，或者点“浏览”选一个")
            color: Theme.subtext
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
        }
        InputBox {
            id: pathInput
            width: parent.width
            height: 32
            placeholder: qsTr("例如 notepad.exe，或完整的位置")
            text: picker.current.kind === "open" && picker.current.id.indexOf("://") < 0 ? picker.current.id : ""
            onAccepted: if (text.trim().length > 0) picker.choose("open", text.trim())
        }
        Row {
            spacing: 8

            FlatButton {
                height: 32
                text: qsTr("浏览…")
                glyph: "ph:folder-open"
                onClicked: {
                    const path = picker.editor.browseFile(qsTr("选择程序或文件"))
                    if (path.length > 0)
                        pathInput.text = path
                    pathInput.takeFocus()
                }
            }
            FlatButton {
                height: 32
                text: qsTr("确定")
                highlighted: true
                enabled: pathInput.text.trim().length > 0
                onClicked: picker.choose("open", pathInput.text.trim())
            }
        }
    }

    Column { // a web address
        x: picker.rightX + 12
        y: picker.pad + 6
        width: picker.rightWidth - 24
        spacing: 8
        visible: picker.stage === "url"

        Text {
            width: parent.width
            text: qsTr("用默认浏览器打开这个网址")
            color: Theme.subtext
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
        }
        InputBox {
            id: urlInput
            width: parent.width
            height: 32
            placeholder: "https://"
            text: picker.current.kind === "open" && picker.current.id.indexOf("://") >= 0 ? picker.current.id : ""
            function address(): string {
                const t = text.trim()
                return t.length === 0 ? "" : t.indexOf("://") >= 0 ? t : "https://" + t
            }
            onAccepted: if (address().length > 0) picker.choose("open", address())
        }
        FlatButton {
            height: 32
            text: qsTr("确定")
            highlighted: true
            enabled: urlInput.text.trim().length > 0
            onClicked: picker.choose("open", urlInput.address())
        }
    }

    Column { // words typed where the caret is
        x: picker.rightX + 12
        y: picker.pad + 6
        width: picker.rightWidth - 24
        spacing: 8
        visible: picker.stage === "type"

        Text {
            width: parent.width
            text: qsTr("这段文字会打到光标所在的地方")
            color: Theme.subtext
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
        }
        SettingTextArea {
            id: typeArea
            width: parent.width
            minLines: 4
            maxLines: 6
            label: qsTr("要输入的文字")
            value: picker.current.kind === "type" ? picker.current.id : ""
            onCommitted: (text) => {
                picker.typed = text
                picker.typedTaken = true
            }
        }
        FlatButton {
            height: 32
            text: qsTr("确定")
            highlighted: true
            onClicked: {
                typeArea.commit()
                const words = picker.typedTaken ? picker.typed : typeArea.value
                if (words.length > 0)
                    picker.choose("type", words)
            }
        }
    }

    Item { // 提示文字: under both columns
        x: picker.pad
        y: picker.pad + picker.rows * Theme.menuItemHeight
        width: picker.boxWidth - 2 * picker.pad
        height: picker.footerHeight
        visible: picker.named

        Hook {
            x: 10
            y: 4
            width: parent.width - 20
            height: Theme.edge(picker.dpr)
            part: Theme.separator
            extra: ({ card: true })
            orientation: Qt.Horizontal
            dpr: picker.dpr
        }
        Text {
            id: nameLabel
            x: 12
            anchors.verticalCenter: nameInput.verticalCenter
            text: qsTr("提示文字")
            color: Theme.subtext
            font.pixelSize: Theme.fontCaption
        }
        InputBox {
            id: nameInput
            objectName: "pickerNameInput"
            anchors.left: nameLabel.right
            anchors.leftMargin: 10
            anchors.right: parent.right
            anchors.rightMargin: 12
            y: 12
            height: 32
            dpr: picker.dpr
            maximumLength: 32 // gestures::kMaxNameLength
            clearable: true
            placeholder: qsTr("提示里显示的字，不填就显示动作")
            onAccepted: if (picker.current.kind !== "none") picker.open = false
            Accessible.name: qsTr("提示文字")
        }
    }
}
