pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// Win顺's own preview of a result (FilePreview, Alt+P on a row): its name and
// 打开 over what PreviewBody shows (a picture, text, a document's handler, or
// a thumbnail and what is known about the file). Beside the launcher, never
// taking the focus from it: the keys stay there, Alt+P or the × closes this,
// ↑ ↓ show the next row's file here. Its edges size it (GitHub #186): that
// size is then every file's, until an edge is double clicked.
//
// 空格预览's window too (QuickLook, `quickLook` set): in the middle of the
// screen, over File Explorer, which keeps the keys the same way.
Window {
    id: window

    required property FilePreview preview
    required property WindowFrame frame
    property QuickLook quickLook: null

    readonly property int padding: 16
    readonly property real dpr: Screen.devicePixelRatio
    // Dragged narrow, or a small picture's size: the header's words give way to the file's name.
    readonly property bool narrow: width < 480
    // A native COM preview handler floats in its own popup over PreviewBody
    // (PreviewHost); header tooltips detach instead of dropping behind it (#833).
    readonly property real tipFloor: window.preview.kind === FilePreview.Handler ? header.height : 0

    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.WindowDoesNotAcceptFocus
    // See-through to Mica, as the launcher; drawn as active though it never is (WindowFrame::setNoActivate).
    color: Theme.backdrop && SystemTheme.materials ? "transparent" : Theme.background
    title: qsTr("预览") // Qt adds " - Win顺"
    minimumWidth: 360 // previewplacement::kSmallest: what an edge can be dragged to
    minimumHeight: 280

    function onPixel(v) { return Math.round(v * dpr) / dpr }

    Connections {
        target: window.frame
        function onDoubleClicked() { window.preview.toggleEnlarged() }
    }

    // ---- the header: the file, what it is, 打开 and close ----------------------------

    Item {
        id: header
        width: parent.width
        height: Theme.headerHeight
        Component.onCompleted: window.frame.addDragArea(header)

        Image {
            id: icon
            x: window.padding
            anchors.verticalCenter: parent.verticalCenter
            width: 24
            height: 24
            sourceSize: Qt.size(24 * window.dpr, 24 * window.dpr) // image://: logical × the scale
            source: window.preview.iconUrl
            asynchronous: true
            smooth: false
        }
        Column {
            anchors.left: icon.right
            anchors.leftMargin: 10
            anchors.right: buttons.left
            anchors.rightMargin: 12
            y: window.onPixel((header.height - height) / 2)
            spacing: 1

            Text {
                objectName: "previewName"
                width: parent.width
                text: window.preview.name
                textFormat: Text.PlainText
                elide: Text.ElideMiddle
                color: Theme.text
                font.pixelSize: Theme.uiTitle
                font.weight: Theme.fontStrong
            }
            Text {
                objectName: "previewSummary"
                width: parent.width
                visible: text.length > 0
                text: window.narrow ? window.preview.narrowSummary : window.preview.summary
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: Theme.subtext
                font.pixelSize: Theme.uiCaption
            }
        }
        Row {
            id: buttons
            anchors.right: parent.right
            anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            spacing: 4

            // Reserve the file name and every icon first. A translated label
            // can be wider than the name even before the window is narrow.
            FontMetrics {
                id: labels
                font.pixelSize: Theme.fontBody
                font.weight: Theme.fontStrong
            }
            function labelCost(label: string): int {
                return Math.ceil(labels.advanceWidth(label)) + 16
            }
            readonly property real labelRoom: window.width - 160 - visibleChildren.length * (32 + spacing)
            readonly property real afterTable: labelRoom - (spreadsheetButton.showLabel ? labelCost(spreadsheetButton.label) : 0)
                - (hexButton.showLabel ? labelCost(hexButton.label) : 0)
            readonly property real afterOpen: afterTable - (openButton.text.length ? labelCost(openButton.text) : 0)
            readonly property real afterAll: afterOpen - (copyAllButton.visible && copyAllButton.text.length ? labelCost(copyAllButton.text) : 0)

            // While partial text is picked: copies it whatever window has the
            // keyboard (a pinned preview beside an editor gets no Ctrl+C).
            // Hidden once the whole document is selected (copyAllButton covers it).
            FlatButton {
                id: copyButton
                objectName: "previewCopy"
                dpr: window.dpr
                visible: window.preview.textPicked && !window.preview.allTextPicked
                flat: true
                height: 32
                glyph: "ph:copy"
                readonly property string label: qsTr("复制选中")
                text: window.width >= 580 && buttons.afterAll >= buttons.labelCost(label) ? label : ""
                Accessible.name: qsTr("复制选中的文字")
                onClicked: {
                    copyTip.dismiss()
                    window.preview.copySelection()
                }
                Component.onCompleted: window.frame.addControl(copyButton)

                HoverTip {
                    id: copyTip
                    target: copyButton.hovered ? copyButton : null
                    text: copyButton.Accessible.name
                    dpr: window.dpr
                    host: window.preview
                    floor: window.tipFloor
                }
            }
            // All loaded text/Markdown in one click (GitHub #755).
            FlatButton {
                id: copyAllButton
                objectName: "previewCopyAll"
                property bool copied: false
                dpr: window.dpr
                visible: window.preview.hasText
                flat: true
                height: 32
                glyph: copied ? "ph:check" : "ph:copy"
                readonly property string label: copied ? qsTr("已复制") : qsTr("复制全部")
                text: window.width >= 520 && buttons.afterOpen >= buttons.labelCost(label) ? label : ""
                Accessible.name: qsTr("复制全部内容")
                onClicked: {
                    copyAllTip.dismiss()
                    if (window.preview.copyAllText()) {
                        copied = true
                        copiedReset.restart()
                    }
                }
                Component.onCompleted: window.frame.addControl(copyAllButton)

                Connections {
                    target: window.preview
                    function onContentChanged() {
                        copyAllButton.copied = false
                        copiedReset.stop()
                    }
                }
                Timer {
                    id: copiedReset
                    interval: 1500
                    onTriggered: copyAllButton.copied = false
                }
                HoverTip {
                    id: copyAllTip
                    target: copyAllButton.hovered ? copyAllButton : null
                    text: copyAllButton.copied ? qsTr("已复制全部内容") : copyAllButton.Accessible.name
                    dpr: window.dpr
                    host: window.preview
                    floor: window.tipFloor
                }
            }
            FlatButton {
                dpr: window.dpr
                id: openButton
                objectName: "previewOpen"
                visible: window.preview.path.length > 0
                flat: true
                height: 32
                glyph: "" // OpenInNewWindow
                readonly property string label: qsTr("打开")
                text: !window.narrow && buttons.afterTable >= buttons.labelCost(label) ? label : ""
                Accessible.name: qsTr("打开")
                onClicked: {
                    openTip.dismiss()
                    window.preview.openFile()
                }
                Component.onCompleted: window.frame.addControl(openButton)

                HoverTip {
                    id: openTip
                    target: !openButton.text.length && openButton.hovered ? openButton : null
                    text: openButton.Accessible.name
                    dpr: window.dpr
                    host: window.preview
                    floor: window.tipFloor
                }
            }
            // A Markdown file's source, or laid out again (GitHub #691).
            FlatButton {
                id: sourceButton
                objectName: "previewSource"
                dpr: window.dpr
                visible: window.preview.markdown
                flat: true
                width: 32
                height: 32
                glyph: window.preview.markdownRendered ? "ph:code" : "ph:article"
                Accessible.name: window.preview.markdownRendered ? qsTr("看源码") : qsTr("按排版显示")
                onClicked: {
                    sourceTip.dismiss()
                    window.preview.toggleMarkdownSource()
                }
                Component.onCompleted: window.frame.addControl(sourceButton)

                HoverTip {
                    id: sourceTip
                    target: sourceButton.hovered ? sourceButton : null
                    text: sourceButton.Accessible.name
                    dpr: window.dpr
                    host: window.preview
                    floor: window.tipFloor
                }
            }
            MarkdownOutlineButton {
                id: mdOutlineButton
                dpr: window.dpr
                preview: window.preview
                available: window.width >= 560
                tipHost: window.preview
                tipFloor: window.tipFloor
                width: 32
                height: 32
                Component.onCompleted: window.frame.addControl(mdOutlineButton)
            }
            PdfThumbnailsButton {
                id: pdfThumbsButton
                dpr: window.dpr
                preview: window.preview
                available: window.width >= 560
                tipHost: window.preview
                tipFloor: window.tipFloor
                width: 32
                height: 32
                Component.onCompleted: window.frame.addControl(pdfThumbsButton)
            }
            SpreadsheetButton {
                id: spreadsheetButton
                dpr: window.dpr
                preview: window.preview
                tipFloor: window.tipFloor
                showLabel: visible && window.width >= 560 && buttons.labelRoom >= buttons.labelCost(label)
                height: 32
                Component.onCompleted: window.frame.addControl(spreadsheetButton)
            }
            HexButton {
                id: hexButton
                dpr: window.dpr
                preview: window.preview
                tipHost: window.preview
                tipFloor: window.tipFloor
                showLabel: visible && window.width >= 560 && buttons.labelRoom >= buttons.labelCost(label)
                height: 32
                Component.onCompleted: window.frame.addControl(hexButton)
            }
            PdfTextButton {
                id: pdfTextButton
                dpr: window.dpr
                preview: window.preview
                tipHost: window.preview
                tipFloor: window.tipFloor
                width: 32
                height: 32
                Component.onCompleted: window.frame.addControl(pdfTextButton)
            }
            // 空格预览 固定 (GitHub #691): a preview pane beside the folder.
            FlatButton {
                id: pinButton
                objectName: "previewPin"
                readonly property bool pinned: window.quickLook?.pinned ?? false
                dpr: window.dpr
                visible: window.quickLook?.canPin ?? false
                flat: true
                width: 32
                height: 32
                glyph: pinned ? "ph-fill:push-pin" : "ph:push-pin"
                Accessible.name: pinned ? qsTr("取消固定") : qsTr("固定在旁边，切到别的窗口也不关")
                onClicked: {
                    pinTip.dismiss()
                    window.quickLook.togglePin()
                }
                Component.onCompleted: window.frame.addControl(pinButton)

                HoverTip {
                    id: pinTip
                    target: pinButton.hovered ? pinButton : null
                    text: pinButton.Accessible.name
                    dpr: window.dpr
                    host: window.preview
                    floor: window.tipFloor
                }
            }
            // As large as the screen lets it be, and back (a double click on
            // the header too): the launcher's names stay in sight beside it.
            FlatButton {
                dpr: window.dpr
                id: enlargeButton
                objectName: "previewEnlarge"
                flat: true
                width: 32
                height: 32
                glyph: window.preview.enlarged ? "ph:arrows-in-simple" : "ph:arrows-out-simple"
                Accessible.role: Accessible.Button
                Accessible.name: window.preview.enlarged ? qsTr("还原") : qsTr("放大")
                onClicked: window.preview.toggleEnlarged()
                Component.onCompleted: window.frame.addControl(enlargeButton)
            }
            FlatButton {
                dpr: window.dpr
                id: closeButton
                objectName: "previewClose"
                flat: true
                width: 32
                height: 32
                glyph: "" // ChromeClose
                onClicked: window.preview.closeByUser()
                Component.onCompleted: window.frame.addControl(closeButton)
            }
        }
        Hook { // the style's seam
            anchors.bottom: parent.bottom
            width: parent.width
            height: Theme.edge(window.dpr)
            part: Theme.separator
            dpr: window.dpr
        }
    }

    // ---- the content -----------------------------------------------------------------

    PreviewBody {
        anchors.top: header.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: hintBar.top
        preview: window.preview
        dpr: window.dpr
        padding: window.padding
        resizeMargin: window.frame.resizeMargin(window.dpr)
    }

    // ---- how 空格预览 works, under its first few previews ----------------------------

    Item {
        id: hintBar
        objectName: "previewHint"
        visible: window.quickLook !== null && window.quickLook.hint
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        // No room for the sentence beside the keys: a line of its own above them.
        readonly property bool stacked: hintText.implicitWidth > width - window.padding - 12 - hintButtons.width - 8
        height: visible ? offButton.height + 12 + (stacked ? hintText.height + 8 : 0) : 0
        onHeightChanged: window.preview.setFooterHeight(height)
        Component.onCompleted: window.preview.setFooterHeight(height)

        Hook {
            width: parent.width
            height: Theme.edge(window.dpr)
            part: Theme.separator
            dpr: window.dpr
        }
        Text {
            id: hintText
            objectName: "previewHintText"
            x: window.padding
            y: hintBar.stacked ? 8 : window.onPixel((hintBar.height - height) / 2)
            width: hintBar.stacked ? hintBar.width - 2 * window.padding : hintButtons.x - 12 - x
            text: qsTr("再按空格或 Esc 关闭，方向键看别的文件")
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: Theme.subtext
            font.pixelSize: Theme.uiCaption
        }
        Row {
            id: hintButtons
            anchors.right: parent.right
            anchors.rightMargin: 8
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 6
            spacing: 4

            FlatButton {
                id: offButton
                objectName: "previewHintOff"
                dpr: window.dpr
                flat: true
                height: 32
                text: qsTr("关掉空格预览")
                onClicked: window.quickLook.turnOff()
                Component.onCompleted: window.frame.addControl(offButton)
            }
            FlatButton {
                id: gotItButton
                objectName: "previewHintDone"
                dpr: window.dpr
                height: 32
                text: qsTr("知道了")
                onClicked: window.quickLook.dismissHint()
                Component.onCompleted: window.frame.addControl(gotItButton)
            }
        }
    }

    WindowEdge {
        id: windowEdge
        fill: Theme.background
    }
}
