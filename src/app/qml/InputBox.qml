import QtQuick
import WinShun

// Single-line text field with a placeholder and the accent underline when focused.
Rectangle {
    id: box

    property alias text: input.text
    property alias validator: input.validator
    property alias horizontalAlignment: input.horizontalAlignment
    property alias echoMode: input.echoMode // TextInput.Password for a plugin's password setting
    property alias readOnly: input.readOnly // shown to be copied (selectable still)
    property alias maximumLength: input.maximumLength // 32767 characters unless raised
    // Tab and Shift+Tab come here and go on from here, as with any field.
    // false for a box that takes Tab itself (Keys.onTabPressed on it: with
    // this on, the field would handle the key before the box hears of it).
    property alias tabFocus: input.activeFocusOnTab
    property bool tabMovesFocus: false
    property string placeholder
    readonly property bool inputFocused: input.activeFocus
    readonly property real textInset: input.anchors.leftMargin // from the box's left edge to its text

    signal accepted()
    signal editingFinished()

    function clear() { input.text = "" }
    function takeFocus() { input.forceActiveFocus() }
    function select(from: int, to: int) { input.select(from, to) }
    function showStart() { input.cursorPosition = 0 } // a text longer than the box: its beginning in view

    // A filter's box: an x at its right end empties it while it has text, so
    // what is being filtered by is never left there unnoticed.
    property bool clearable: false
    signal cleared()

    property bool error: false // the value is not taken: the style's error mark
    property real dpr: 0 // the window's, passed by a host that has it (GitHub #111)
    readonly property real pixelRatio: field.dpr

    implicitWidth: 220
    implicitHeight: [32, 36, 40][Theme.step]
    radius: Theme.controlRadius
    color: "transparent"
    opacity: enabled ? 1 : field.out("disabledOpacity", 0.4)

    Hook { // the style's field (Theme.inputField), with its focus mark
        id: field
        anchors.fill: parent
        part: Theme.inputField
        focused: input.activeFocus
        hovered: area.containsMouse
        error: box.error
        dpr: box.dpr
    }

    MouseArea {
        id: area
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.IBeamCursor
        // Only the margins beside the text reach here: the press is kept
        // (let through, the page under it took the focus back), and the
        // caret goes to the nearer end.
        onPressed: (mouse) => {
            input.forceActiveFocus(Qt.MouseFocusReason)
            input.cursorPosition = mouse.x < width / 2 ? 0 : input.length
        }
    }

    TextInput {
        id: input
        Keys.onPressed: event => {
            if (!box.tabMovesFocus || (event.key !== Qt.Key_Tab && event.key !== Qt.Key_Backtab)
                    || (event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier)))
                return
            const forward = event.key === Qt.Key_Tab && !(event.modifiers & Qt.ShiftModifier)
            const next = input.nextItemInFocusChain(forward)
            if (next && next !== input) {
                next.forceActiveFocus(forward ? Qt.TabFocusReason : Qt.BacktabFocusReason)
                event.accepted = true
            }
        }
        anchors.fill: parent
        anchors.leftMargin: 10
        anchors.rightMargin: clearButton.visible ? clearButton.width + 4 : 10
        verticalAlignment: TextInput.AlignVCenter
        activeFocusOnTab: true
        clip: true
        color: field.out("textColor", Theme.text)
        font.pixelSize: Theme.fontBody
        // A value wider than the box shows its start while nobody is
        // typing in it: set, the text leaves the cursor at the end, and
        // scrolling to the cursor would show the end ("d5 sha1 sha256").
        autoScroll: activeFocus
        selectByMouse: true
        selectionColor: Theme.textSelection
        selectedTextColor: Theme.text
        // The style's caret colour, where it has one (Qt's own caret otherwise).
        cursorDelegate: field.out("caretColor", "transparent").a > 0 ? caretPart : null
        Component {
            id: caretPart
            Caret { color: field.out("caretColor", Theme.text); dpr: box.pixelRatio }
        }
        onAccepted: box.accepted()
        onEditingFinished: box.editingFinished()

        Text {
            anchors.fill: parent
            verticalAlignment: Text.AlignVCenter
            horizontalAlignment: input.horizontalAlignment
            text: box.placeholder
            color: field.out("placeholderColor", Theme.faint)
            font: input.font
            elide: Text.ElideRight
            // Centred, the empty field's cursor stands in the middle of the
            // placeholder: it goes once the field is being typed in.
            visible: input.text.length === 0 && input.preeditText.length === 0
                     && !(input.activeFocus && input.horizontalAlignment !== TextInput.AlignLeft)
        }
    }

    Loader { // made in a box that can be emptied: few are
        id: clearButton
        active: box.clearable
        visible: box.clearable && !input.readOnly && input.text.length > 0
        anchors.right: parent.right
        anchors.rightMargin: 4
        anchors.verticalCenter: parent.verticalCenter
        width: 24
        height: 24

        sourceComponent: Item {
            id: clearItem
            objectName: "inputClear"
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("清空")
            Accessible.onPressAction: clearItem.empty()

            function empty() {
                input.text = ""
                input.forceActiveFocus(Qt.MouseFocusReason)
                box.cleared()
            }

            Rectangle {
                anchors.fill: parent
                radius: Theme.controlRadius
                color: Theme.text
                opacity: clearArea.pressed ? 0.12 : clearArea.containsMouse ? 0.07 : 0
            }
            Glyph {
                anchors.centerIn: parent
                iconName: "x"
                size: 14
                color: clearArea.containsMouse ? Theme.text : Theme.subtext
            }
            MouseArea {
                id: clearArea
                anchors.fill: parent
                hoverEnabled: true
                onClicked: clearItem.empty()
            }
        }
    }
}
