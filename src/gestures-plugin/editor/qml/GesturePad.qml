pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Shapes
import WinShun

// Where a new gesture or multi-button combo is drawn: a recessed area in its
// card, driven by PadReader's window event filter so multi-button chords
// (hold Right/Middle/Side + optional stroke + press a second button) are
// captured directly without MouseArea's single-button limitation.
Item {
    id: pad

    required property GestureEditor editor
    property string app // the program the new gesture is for ("" : all)
    property bool selection: false // for words selected
    property bool blocked: false // true while a picker popup is open
    property real dpr: Screen.devicePixelRatio
    property string message // why a recording was not taken, for a moment
    property string disabledButton // trigger button id ("middle", "x1", ...) drawn on the pad while not yet enabled
    property bool preferPin: true // in multi-button mode, scope newly drawn gestures to the held button by default
    readonly property bool multiButton: editor.buttons.length > 1
    readonly property bool effectivePin: multiButton && preferPin
    readonly property bool drawing: reader.drawing

    function buttonLabel(id: string): string {
        if (id === "middle")
            return qsTr("中键")
        if (id === "x1")
            return qsTr("侧键（后退）")
        if (id === "x2")
            return qsTr("侧键（前进）")
        return qsTr("右键")
    }

    readonly property string triggerSummary: {
        const list = editor.buttons
        if (!list || list.length === 0)
            return qsTr("右键")
        const labels = []
        for (let i = 0; i < list.length; ++i)
            labels.push(buttonLabel(list[i]))
        return labels.join(qsTr("、"))
    }
    readonly property string triggerGlyph: editor.buttons.length === 1 && editor.buttons[0] === "middle" ? "ph:mouse-middle-click"
        : editor.buttons.length === 1 && editor.buttons[0] === "right" ? "ph:mouse-right-click"
        : "ph:mouse"

    width: parent ? parent.width : 0
    height: Math.max(multiButton ? 188 : 156, idleColumn.implicitHeight + (multiButton ? 84 : 48))

    PadReader {
        id: reader
        target: area
        dpr: pad.dpr
        chinese: pad.editor.chinese
        active: !pad.blocked
        pinTrigger: pad.effectivePin
        enabledButtons: pad.editor.buttons

        onFinished: (gesture, tooLong, leftPrimaryChord, winHeld, disabledButton) => {
            pad.disabledButton = ""
            if (disabledButton.length > 0) {
                pad.disabledButton = disabledButton
                pad.message = qsTr("%1尚未启用为手势键，可在「常规」中开启").arg(pad.buttonLabel(disabledButton))
                messageTimer.interval = 6000
                messageTimer.restart()
                return
            }
            messageTimer.interval = 2800
            if (winHeld) {
                pad.message = qsTr("Win 键留给系统用，请换成 Ctrl、Alt 或 Shift")
            } else if (leftPrimaryChord) {
                pad.message = qsTr("左键不能作为组合手势的起始键，请先按住右键、中键或侧键")
            } else if (tooLong) {
                pad.message = qsTr("最多 6 段，画简单一点")
            } else if (gesture.length === 0) {
                pad.message = qsTr("没读出方向：请画长一点，或按住后再点另一鼠标键 / 按键盘键")
            } else {
                pad.message = ""
                pad.editor.addOrFind(gesture, 0, pad.selection, pad.app)
                return
            }
            messageTimer.restart()
        }
    }

    Timer {
        id: messageTimer
        interval: 2800
        onTriggered: {
            pad.message = ""
            pad.disabledButton = ""
        }
    }

    // Shown only when multiple trigger buttons are enabled: lets the user choose
    // whether new gestures recorded on the pad bind to the button physically held
    // (e.g. X1-only) or work with any enabled trigger button.
    Row {
        id: scopeBar
        visible: pad.multiButton
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.leftMargin: 14
        anchors.rightMargin: 14
        anchors.topMargin: 10
        height: visible ? 28 : 0
        spacing: 8

        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("录制按键范围：")
            color: Theme.subtext
            font.pixelSize: Theme.fontCaption
        }
        FlatButton {
            objectName: "scopePinButton"
            anchors.verticalCenter: parent.verticalCenter
            implicitHeight: 26
            fontSize: Theme.fontCaption
            highlighted: pad.preferPin
            text: qsTr("按所按按键")
            dpr: pad.dpr
            onClicked: pad.preferPin = true
        }
        FlatButton {
            objectName: "scopeAnyButton"
            anchors.verticalCenter: parent.verticalCenter
            implicitHeight: 26
            fontSize: Theme.fontCaption
            highlighted: !pad.preferPin
            text: qsTr("任意启用按键")
            dpr: pad.dpr
            onClicked: pad.preferPin = false
        }
    }

    Rectangle { // the recess: darker than the card, an edge inside it
        id: recess
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.top: pad.multiButton ? scopeBar.bottom : parent.top
        anchors.margins: 12
        anchors.topMargin: pad.multiButton ? 8 : 12
        radius: Theme.controlRadius
        color: Theme.page

        Hook {
            anchors.fill: parent
            part: Theme.cardPart
            corner: Theme.controlRadius
            extra: ({ inset: true })
            dpr: pad.dpr
        }

        Column { // at rest: what it is for
            id: idleColumn
            anchors.centerIn: parent
            width: parent.width - 32
            spacing: 8
            visible: !pad.drawing
            z: pad.disabledButton.length > 0 ? 2 : 0

            Glyph {
                anchors.horizontalCenter: parent.horizontalCenter
                glyph: pad.triggerGlyph
                size: 36
                color: Theme.faint
            }
            Text {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                // The shapes there are, said here: slants that nothing named looked unsupported.
                text: pad.message.length > 0 ? pad.message
                    : qsTr("按住%1画一下，松开选动作：横、竖、斜线 ↗ ↘、画圈 ↻ 都行").arg(pad.triggerSummary)
                color: pad.message.length > 0 ? Theme.danger : Theme.subtext
                font.pixelSize: Theme.fontCaption
            }
            FlatButton {
                objectName: "enableDisabledButton"
                visible: pad.disabledButton.length > 0
                anchors.horizontalCenter: parent.horizontalCenter
                dpr: pad.dpr
                implicitHeight: 28
                fontSize: Theme.fontCaption
                highlighted: true
                text: qsTr("立即启用%1").arg(pad.buttonLabel(pad.disabledButton))
                onClicked: {
                    const id = pad.disabledButton
                    pad.disabledButton = ""
                    pad.message = ""
                    messageTimer.stop()
                    pad.editor.toggleButton(id)
                }
            }
            Text { // combos, key chords and trigger-button discovery: said quietly, once nothing else is
                width: parent.width
                visible: pad.message.length === 0
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                text: qsTr("按住后再点另一鼠标键或按键盘键，或先按住 Ctrl / Alt / Shift 画；中键和侧键在「常规」开启")
                color: Theme.faint
                font.pixelSize: Theme.fontCaption
            }
        }

        Item { // the trail, kept inside the recess
            anchors.fill: parent
            anchors.margins: 1
            clip: true

            Shape {
                anchors.fill: parent
                visible: pad.drawing && reader.points.length >= 2
                preferredRendererType: Shape.GeometryRenderer

                ShapePath {
                    strokeColor: Theme.accent
                    strokeWidth: 3
                    fillColor: "transparent"
                    capStyle: ShapePath.RoundCap
                    joinStyle: ShapePath.RoundJoin

                    PathPolyline { path: reader.points }
                }
            }
        }

        Column { // while drawing: what is read (or prompt before movement/chord)
            anchors.centerIn: parent
            width: parent.width - 24
            spacing: 4
            visible: pad.drawing

            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                visible: reader.arrows.length > 0
                text: reader.arrows
                color: Theme.text
                font.family: "Segoe UI Symbol" // as the list's (RuleRow)
                font.pixelSize: reader.arrows.length <= 3 ? 40 : 28
                font.weight: Theme.fontStrong
            }
            Text {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                text: reader.tooLong ? qsTr("最多 6 段，画简单一点")
                    : reader.hasChord ? qsTr("已记录组合键，松开后选它要做的事")
                    : reader.arrows.length > 0 ? qsTr("松开选动作，或再点另一鼠标键 / 按键盘键组合")
                    : qsTr("拖动画出方向，或直接点另一鼠标键 / 按键盘键组合")
                color: reader.tooLong ? Theme.danger : Theme.subtext
                font.pixelSize: Theme.fontCaption
            }
        }

        // PadReader's window event filter captures all 5 mouse buttons on this item;
        // MouseArea only provides the crosshair cursor without stealing multi-button events.
        Item {
            id: area
            objectName: "padArea"
            anchors.fill: parent

            HoverHandler { cursorShape: Qt.CrossCursor }
        }
    }
}
