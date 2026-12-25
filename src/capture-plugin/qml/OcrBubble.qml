pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// 识别屏幕文字's answer (#198, CaptureApp::readScreenText): a small card by the
// region read, while it reads (正在识别…), then 已复制 with the first lines,
// or 没识别到文字. It never takes the focus, so Ctrl+V goes on into the window
// in front (WindowFrame::setNoActivate, Qt::WindowDoesNotAcceptFocus). Unless
// pinned (#531), clicking outside or switching windows dismisses it at once,
// moving the mouse off dismisses it briefly after, and an untouched card hides
// after hideSeconds (0: no timer). Dragging moves it without activating.
// 编辑 opens the words in the OCR window (OcrPanel), which takes the focus and
// closes on Esc. `host` is the CaptureApp: editOcrText.
Window {
    id: bubble

    required property WindowFrame frame
    required property QtObject host

    // "reading", "copied", "copiedTable", "copiedFallback" or "none"
    property string phase: "reading"
    property string words
    property string detail // summary for table/fallback, or why nothing was read
    property int hideSeconds: 2 // 0: no timer; 2 or 4 seconds (CaptureOptions::ocrBubbleSeconds)
    property bool unsure: false // the words may be another language's (CaptureOcr::textUnsure); set before present()
    property string activeLanguageName: "" // non-empty when a non-Chinese language model read the picture (#861)
    property bool pinned: false
    property bool hadHover: false

    readonly property bool copiedAny: phase === "copied" || phase === "copiedTable" || phase === "copiedFallback"
    readonly property int padding: 14
    readonly property real dpr: Screen.devicePixelRatio
    readonly property bool hovered: hover.hovered || pinButton.hovered || editButton.hovered || closeButton.hovered
                                    || (frame.pointer.x >= 0 && frame.pointer.y >= 0)
    // Watched by CaptureApp (OcrBubbleWatch): outside click or foreground change dismisses it.
    readonly property bool dismissOnOutside: visible && phase !== "reading" && !pinned
    readonly property real headerWidth: (mark.visible ? mark.width + 8 : 0) + headline.implicitWidth + 8 + buttons.implicitWidth

    // Called by the app with each change, before it places the window.
    function present(newPhase, newWords, newDetail) {
        pinned = false
        hadHover = false
        leaveTimer.stop()
        phase = newPhase
        words = newWords
        detail = newDetail
        if (phase !== "reading" && hideSeconds > 0)
            hideTimer.restart()
        else
            hideTimer.stop()
    }

    function dismiss() {
        hideTimer.stop()
        leaveTimer.stop()
        pinned = false
        hadHover = false
        visible = false
    }

    onHoveredChanged: {
        if (!visible || phase === "reading")
            return
        if (hovered) {
            hadHover = true
            leaveTimer.stop()
        } else if (!pinned && hadHover && hideSeconds > 0) {
            leaveTimer.restart()
        }
    }

    onPinnedChanged: {
        if (pinned) {
            hideTimer.stop()
            leaveTimer.stop()
        } else if (visible && phase !== "reading" && !hovered && hideSeconds > 0) {
            if (hadHover)
                leaveTimer.restart()
            else
                hideTimer.restart()
        }
    }

    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.WindowDoesNotAcceptFocus
    color: Theme.backdrop && SystemTheme.materials ? "transparent" : Theme.background
    title: qsTr("识别文字") // Qt adds " - Win顺"
    width: Math.min(480, Math.max(320 + 16 * Theme.step, Math.ceil(headerWidth) + 2 * padding))
    height: body.implicitHeight + 2 * padding

    Timer {
        id: hideTimer
        interval: ((bubble.phase === "copied" || bubble.phase === "copiedTable")
                   ? Math.max(bubble.hideSeconds, (bubble.unsure || bubble.activeLanguageName.length > 0) ? 4 : 0)
                   : Math.max(bubble.hideSeconds, bubble.activeLanguageName.length > 0 ? 4 : 3)) * 1000
        running: bubble.visible && bubble.phase !== "reading" && !bubble.pinned
                 && !bubble.hovered && !bubble.hadHover && bubble.hideSeconds > 0
        onTriggered: bubble.dismiss()
    }

    Timer {
        id: leaveTimer
        interval: 300
        onTriggered: if (!bubble.hovered && !bubble.pinned) bubble.dismiss()
    }

    // Whole window is draggable without activating (WindowFrame::setNoActivate + HTCAPTION).
    // HoverHandler sits on the window (ancestor of dragSurface and body) and is combined with
    // each button's hovered state so moving onto 编辑/钉住/关闭 (HTCLIENT MouseAreas) never drops
    // bubble.hovered and triggers leaveTimer/hideTimer under the cursor (#838).
    Item {
        id: dragSurface
        anchors.fill: parent
        Component.onCompleted: bubble.frame.addDragArea(dragSurface)
    }

    HoverHandler {
        id: hover
    }

    Column {
        id: body
        x: bubble.padding
        y: bubble.padding
        width: parent.width - 2 * bubble.padding
        spacing: 8
        Accessible.role: Accessible.Grouping

        Item {
            width: parent.width
            height: Math.max(headline.implicitHeight, 28)

            Glyph {
                id: mark
                anchors.verticalCenter: parent.verticalCenter
                visible: bubble.phase !== "reading"
                readonly property bool okMark: bubble.phase === "copied" || bubble.phase === "copiedTable"
                glyph: okMark ? String.fromCharCode(0xE73E) : String.fromCharCode(0xE7BA) // CheckMark, Warning
                size: 18
                color: okMark ? Theme.success : Theme.caution
            }
            Text {
                id: headline
                objectName: "ocrBubbleHeadline"
                anchors.left: mark.visible ? mark.right : parent.left
                anchors.leftMargin: mark.visible ? 8 : 0
                anchors.right: buttons.left
                anchors.rightMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                text: bubble.phase === "reading" ? qsTr("正在识别…")
                    : bubble.phase === "copied" ? qsTr("已复制识别的文字")
                    : bubble.phase === "copiedTable" ? (bubble.detail.length > 0 ? bubble.detail : qsTr("已复制为表格"))
                    : bubble.phase === "copiedFallback" ? (bubble.detail.length > 0 ? bubble.detail : qsTr("未检测到表格，已复制纯文字"))
                    : qsTr("没识别到文字")
                elide: Text.ElideRight
                color: Theme.text
                font.pixelSize: Theme.uiTitle
                font.weight: Theme.fontStrong
            }
            Row {
                id: buttons
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                spacing: 4

                FlatButton {
                    id: pinButton
                    objectName: "ocrBubblePin"
                    dpr: bubble.dpr
                    anchors.verticalCenter: parent.verticalCenter
                    visible: bubble.copiedAny
                    flat: !bubble.pinned
                    highlighted: bubble.pinned
                    role: "toolbar"
                    keyboardActivation: false
                    corner: Theme.smallControlRadius
                    width: 28
                    height: 28
                    glyphSize: 14
                    glyph: bubble.pinned ? "ph-fill:push-pin" : "ph:push-pin"
                    Accessible.role: Accessible.Button
                    Accessible.checkable: true
                    Accessible.checked: bubble.pinned
                    Accessible.name: bubble.pinned ? qsTr("取消钉住") : qsTr("钉住")
                    onClicked: bubble.pinned = !bubble.pinned
                    Component.onCompleted: bubble.frame.addControl(pinButton)
                }
                FlatButton {
                    id: editButton
                    objectName: "ocrBubbleEdit"
                    dpr: bubble.dpr
                    visible: bubble.copiedAny
                    flat: true
                    role: "toolbar"
                    keyboardActivation: false
                    corner: Theme.smallControlRadius
                    height: 28
                    fontSize: Theme.uiCaption
                    glyphSize: 2 * Math.round(Math.min(16, Theme.uiCaption + 2) / 2)
                    glyph: String.fromCharCode(0xE70F) // Edit
                    text: qsTr("编辑")
                    Accessible.role: Accessible.Button
                    Accessible.name: text
                    onClicked: {
                        bubble.host.editOcrText(bubble.words)
                        bubble.dismiss()
                    }
                    Component.onCompleted: bubble.frame.addControl(editButton)
                }
                FlatButton {
                    id: closeButton
                    objectName: "ocrBubbleClose"
                    dpr: bubble.dpr
                    anchors.verticalCenter: parent.verticalCenter
                    flat: true
                    role: "toolbar"
                    keyboardActivation: false
                    corner: Theme.smallControlRadius
                    width: 28
                    height: 28
                    glyphSize: 12
                    glyph: String.fromCharCode(0xE711) // Cancel
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("关闭")
                    onClicked: bubble.dismiss()
                    Component.onCompleted: bubble.frame.addControl(closeButton)
                }
            }
        }

        Text { // the first lines of what was copied, or why nothing was
            objectName: "ocrBubbleBody"
            width: parent.width
            visible: text.length > 0
            text: bubble.copiedAny ? bubble.words : bubble.phase === "none" ? bubble.detail : ""
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            maximumLineCount: 3
            elide: Text.ElideRight
            color: bubble.copiedAny ? Theme.text : Theme.subtext
            font.pixelSize: Theme.uiCaption
            lineHeight: 1.3
        }
        Text {
            objectName: "ocrBubbleUnsure"
            width: parent.width
            visible: (bubble.unsure && bubble.copiedAny) || (bubble.activeLanguageName.length > 0 && bubble.phase !== "reading")
            text: bubble.activeLanguageName.length > 0
                ? (bubble.copiedAny
                    ? qsTr("当前按「%1」识别，中文、日文认不出。点“编辑”可一键换回").arg(bubble.activeLanguageName)
                    : qsTr("当前按「%1」识别，中文、日文认不出，可在设置中改回“不用”").arg(bubble.activeLanguageName))
                : qsTr("认得不太准，可能是日文等别的语言。点“编辑”可以换识别语言")
            wrapMode: Text.Wrap
            color: Theme.subtext
            font.pixelSize: Theme.uiCaption
            lineHeight: 1.3
        }
    }

    WindowEdge {
        id: windowEdge
        objectName: "ocrBubbleEdge"
        fill: Theme.background
    }
}
