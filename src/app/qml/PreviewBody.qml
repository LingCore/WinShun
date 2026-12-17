pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// What a FilePreview shows, without a frame: a picture fitted in (the wheel
// zooms, a double click goes to its own size and back), a video playing
// (VideoPreview), the start of a text
// file, the files inside an archive, a document through the handler
// Explorer's preview pane uses (a
// window of its own over the content area, see PreviewHost), or a large
// thumbnail and what is known about the file. In the preview's own window
// (PreviewWindow.qml) and in the search panel's 预览 tab (ContentPreviewView,
// GitHub #224), the same.
Item {
    id: body

    required property FilePreview preview
    required property real dpr
    property int padding: 16

    function onPixel(v) { return Math.round(v * dpr) / dpr }

    clip: true

    // Tracks pointer over text/Markdown so Ctrl+A in the launcher or clipboard
    // selects preview text instead of result rows (GitHub #755).
    HoverHandler {
        id: textHover
        enabled: lines.shown || markdown.shown
        onHoveredChanged: body.preview.setPointerInText(enabled && hovered)
        onEnabledChanged: body.preview.setPointerInText(enabled && hovered)
    }
    Component.onDestruction: body.preview.setPointerInText(false)

    // A picture: fitted in, never larger than its own size (one pixel of
    // it on one of the screen's); the wheel zooms about the pointer, a
    // double click toggles fitted and its own size.
    Flickable {
        id: picture
        readonly property bool shown: body.preview.kind === FilePreview.Picture
        readonly property size natural: Qt.size(body.preview.imageSize.width / body.dpr,
                                                body.preview.imageSize.height / body.dpr)
        readonly property real fitScale: natural.width > 0 && natural.height > 0
            ? Math.min(1, (width - 2 * body.padding) / natural.width, (height - 2 * body.padding) / natural.height) : 1
        property real zoom: 0 // 0: fitted
        readonly property real scale: zoom > 0 ? zoom : fitScale
        readonly property bool atNative: Math.abs(scale - 1) < 0.0001

        function zoomAt(factor, px, py) { // px, py: in the view
            const old = scale
            const next = Math.max(Math.min(fitScale, 0.05), Math.min(16, old * factor))
            if (Math.abs(next - old) < 0.0001)
                return
            const cx = (contentX + px - image.x) / old
            const cy = (contentY + py - image.y) / old
            zoom = next
            returnToBounds()
            contentX = Math.max(0, Math.min(contentWidth - width, image.x + cx * next - px))
            contentY = Math.max(0, Math.min(contentHeight - height, image.y + cy * next - py))
        }

        visible: shown
        anchors.fill: parent
        contentWidth: Math.max(width, natural.width * scale + 2 * body.padding)
        contentHeight: Math.max(height, natural.height * scale + 2 * body.padding)
        boundsBehavior: Flickable.StopAtBounds
        interactive: zoom > 0 && (contentWidth > width || contentHeight > height)

        Connections {
            target: body.preview
            function onContentChanged() { picture.zoom = 0; picture.contentX = 0; picture.contentY = 0 }
        }

        Image {
            id: image
            objectName: "previewPicture"
            // On whole device pixels: at its own size, each of its pixels on one of the screen's.
            x: body.onPixel(Math.max(body.padding, (picture.contentWidth - width) / 2))
            y: body.onPixel(Math.max(body.padding, (picture.contentHeight - height) / 2))
            width: body.onPixel(picture.natural.width * picture.scale)
            height: body.onPixel(picture.natural.height * picture.scale)
            source: picture.shown ? body.preview.imageUrl : ""
            cache: false
            fillMode: Image.Stretch
            smooth: !picture.atNative
            mipmap: !picture.atNative && picture.scale < 1
        }

        WheelHandler {
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: (event) => {
                const steps = event.angleDelta.y / 120
                if (steps !== 0)
                    picture.zoomAt(Math.pow(1.2, steps), event.x, event.y)
            }
        }
        TapHandler {
            onDoubleTapped: (eventPoint) => {
                if (picture.zoom > 0)
                    picture.zoom = 0
                else
                    picture.zoomAt(1 / picture.scale, eventPoint.position.x, eventPoint.position.y)
            }
        }
    }

    // The start of a text file, a line a row (long ones in pieces): numbered, monospaced, wrapped.
    // Picked with the mouse (the area over it; it does not flick), across rows;
    // Ctrl+C in the launcher copies it (FilePreview.selectedText).
    ListView {
        id: lines
        objectName: "previewTextLines"
        readonly property bool shown: body.preview.kind === FilePreview.Text && !body.preview.markdownRendered
        readonly property int digits: Math.max(2, String(body.preview.lineCount).length)
        readonly property real numberWidth: digitMetrics.advanceWidth * digits + 12

        // What is picked: from where the press was (the anchor) to where
        // the mouse is (the focus), each a row and a position in it.
        property int anchorRow: 0
        property int anchorPos: 0
        property int focusRow: 0
        property int focusPos: 0
        readonly property bool backwards: focusRow < anchorRow || (focusRow === anchorRow && focusPos < anchorPos)
        readonly property int fromRow: backwards ? focusRow : anchorRow
        readonly property int fromPos: backwards ? focusPos : anchorPos
        readonly property int toRow: backwards ? anchorRow : focusRow
        readonly property int toPos: backwards ? anchorPos : focusPos

        function pick(aRow: int, aPos: int, fRow: int, fPos: int) {
            anchorRow = aRow
            anchorPos = aPos
            focusRow = fRow
            focusPos = fPos
            body.preview.setSelection(fromRow, fromPos, toRow, toPos)
        }
        // The row and position under (x, y) of this view; above or below it, the start or end of the row at its edge.
        function pointAt(x: real, y: real): var {
            if (count === 0)
                return null
            const row = indexAt(1, contentY + Math.max(0, Math.min(height - 1, y)))
            if (row < 0) // under the last row
                return {row: count - 1, pos: itemAtIndex(count - 1)?.length ?? 0}
            const item = itemAtIndex(row)
            if (!item)
                return null
            return {row: row, pos: y < 0 ? 0 : y >= height ? item.length : item.positionAt(x, y)}
        }

        visible: shown
        anchors.fill: parent
        anchors.topMargin: 8
        anchors.bottomMargin: why.visible ? why.height : 8
        clip: true
        model: shown ? body.preview.lines : null
        boundsBehavior: Flickable.StopAtBounds
        reuseItems: true

        TextMetrics {
            id: digitMetrics
            font: lineFont.font
            text: "0"
        }
        // Chinese and other words Consolas has no letters for: from one
        // font for the whole line, not a different one now and then (a
        // character's own fallback mixed two weights in a line).
        Text {
            id: lineFont
            visible: false
            font.family: "Consolas"
            font.pixelSize: Theme.uiCaption + 1
            font.contextFontMerging: true
        }

        // The colours of code, data files and Markdown (GitHub #291), by
        // syntax::Kind: comment, string, number, keyword, type, key, tag;
        // Markdown's headings (three), strong, emphasis, code, link, quote
        // and its marks. Each reads on the card in its theme (>= 4.5:1).
        readonly property list<color> syntaxColors: Theme.dark
            ? ["#8B949E", "#7EE787", "#FFA657", "#D2A8FF", "#79C0FF", "#79C0FF", "#D2A8FF",
               Theme.text, Theme.text, Theme.text, Theme.text, Theme.text, "#FFA657", "#58A6FF", Theme.subtext, Theme.faint]
            : ["#636C76", "#116329", "#953800", "#8250DF", "#0550AE", "#0550AE", "#8250DF",
               Theme.text, Theme.text, Theme.text, Theme.text, Theme.text, "#953800", "#0969DA", Theme.subtext, Theme.faint]

        // The words searched for (GitHub #482): a marker's fill with the
        // text's own colour on it, bold. A colour alone was one more among
        // the colours of code (a blue word in a blue string). Both read
        // on the fill at 4.5:1 or more; the line of the first of them,
        // which is brought into sight, has a band across the card.
        readonly property color markFill: Theme.dark ? "#7A5A00" : "#FFE08A"
        readonly property color markText: Theme.dark ? "#FFFFFF" : "#1B1B1B"

        Connections {
            target: body.preview
            function onContentChanged() {
                lines.pick(0, 0, 0, 0)
                // The first line with a word searched for in it, in sight.
                const row = body.preview.firstMarkRow
                if (lines.shown && row > 0)
                    Qt.callLater(() => lines.positionViewAtIndex(Math.min(row, lines.count - 1), ListView.Center))
            }
            function onSelectAllRequested() {
                if (lines.shown && lines.count > 0) {
                    const last = lines.count - 1
                    lines.pick(0, 0, last, body.preview.lineAt(last).length)
                }
            }
        }

        delegate: Item {
            id: line
            required property int index
            // Asked of the preview by row, anew with every text (revision):
            // a row kept for reuse and given the same number again in the
            // next file's list keeps what the model told it before.
            readonly property string content: (body.preview.revision, body.preview.lineAt(index))
            readonly property int number: (body.preview.revision, body.preview.lineNumberAt(index))
            readonly property int length: lineText.length
            readonly property bool inPick: index >= lines.fromRow && index <= lines.toRow
            readonly property int pickFrom: inPick && index === lines.fromRow ? lines.fromPos : 0
            readonly property int pickTo: !inPick ? 0 : index === lines.toRow ? lines.toPos : lineText.length
            width: lines.width
            height: lineText.height

            Rectangle { // the line the list's match is on
                anchors.fill: parent
                visible: (body.preview.revision, line.index === body.preview.firstMarkRow)
                color: Theme.hover
            }

            function positionAt(x: real, y: real): int {
                const p = lines.mapToItem(lineText, x, y)
                return lineText.positionAt(p.x, p.y)
            }
            function wordAt(position: int): var {
                lineText.cursorPosition = position
                lineText.selectWord()
                return {from: lineText.selectionStart, to: lineText.selectionEnd}
            }
            function showPick() { lineText.select(pickFrom, pickTo) }
            onPickFromChanged: showPick()
            onPickToChanged: showPick()
            Component.onCompleted: showPick()
            ListView.onReused: showPick()

            Text {
                width: lines.numberWidth
                horizontalAlignment: Text.AlignRight
                text: line.number > 0 ? line.number : ""
                color: Theme.faint
                font: lineFont.font
            }
            TextEdit {
                id: lineText
                x: lines.numberWidth + 12
                width: lines.width - x - body.padding
                text: line.content
                textFormat: TextEdit.PlainText
                wrapMode: TextEdit.WrapAtWordBoundaryOrAnywhere
                readOnly: true
                activeFocusOnPress: false
                persistentSelection: true
                selectionColor: Theme.textSelection
                selectedTextColor: Theme.text
                color: Theme.text
                font: lineFont.font
            }
            LineHighlighter {
                textDocument: lineText.textDocument
                spans: (body.preview.revision, body.preview.spansAt(line.index))
                marks: (body.preview.revision, body.preview.marksAt(line.index))
                colors: lines.syntaxColors
                markColor: lines.markText
                markFill: lines.markFill
                basePixelSize: lineFont.font.pixelSize
            }
        }
    }
    MouseArea {
        id: picker
        objectName: "previewTextPicker"
        property real lastX: 0
        property real lastY: 0
        visible: lines.shown
        anchors.fill: lines
        acceptedButtons: Qt.LeftButton
        cursorShape: Qt.IBeamCursor
        function extend() {
            const at = lines.pointAt(lastX, lastY)
            if (at)
                lines.pick(lines.anchorRow, lines.anchorPos, at.row, at.pos)
        }
        onPressed: (mouse) => {
            if (mouse.source !== Qt.MouseEventNotSynthesized) { // touch flicks the text
                mouse.accepted = false
                return
            }
            body.preview.markTextInteracted()
            const at = lines.pointAt(mouse.x, mouse.y)
            if (at)
                lines.pick(at.row, at.pos, at.row, at.pos)
        }
        onPositionChanged: (mouse) => {
            if (!pressed)
                return
            lastX = mouse.x
            lastY = mouse.y
            extend()
        }
        onDoubleClicked: (mouse) => {
            const at = lines.pointAt(mouse.x, mouse.y)
            const item = at ? lines.itemAtIndex(at.row) : null
            if (item) {
                const word = item.wordAt(at.pos)
                lines.pick(at.row, word.from, at.row, word.to)
            }
        }
        // Held beyond the top or bottom edge, the text runs on.
        Timer {
            interval: 30
            repeat: true
            running: picker.pressed && (picker.lastY < 0 || picker.lastY > picker.height)
            onTriggered: {
                const step = Math.min(60, 4 + Math.abs(picker.lastY < 0 ? picker.lastY : picker.lastY - picker.height) / 4)
                lines.contentY = Math.max(lines.originY, Math.min(lines.originY + lines.contentHeight - lines.height,
                                                                     lines.contentY + (picker.lastY < 0 ? -step : step)))
                picker.extend()
            }
        }
    }
    ListScrollBar {
        dpr: body.dpr
        visible: lines.shown && lines.contentHeight > lines.height // none when it all fits
        flickable: lines
        anchors.right: parent.right
        anchors.top: lines.top
        anchors.bottom: lines.bottom
    }

    // A Markdown file laid out (GitHub #691), picked with the mouse as the
    // lines are; FilePreview.styleMarkdown colours it once it has the source.
    Flickable {
        id: markdown
        objectName: "previewMarkdown"
        readonly property bool shown: body.preview.markdownRendered
        visible: shown
        anchors.fill: parent
        anchors.topMargin: 8
        anchors.bottomMargin: why.visible ? why.height : 8
        clip: true
        contentWidth: width
        contentHeight: page.implicitHeight + 16
        acceptedButtons: Qt.NoButton // the mouse picks words; the wheel and touch scroll
        boundsBehavior: Flickable.StopAtBounds

        Connections {
            target: body.preview
            function onContentChanged() {
                markdown.contentY = 0
                page.deselect()
            }
            function onSelectAllRequested() {
                if (markdown.shown)
                    page.selectAll()
            }
        }

        TextEdit {
            id: page
            objectName: "previewMarkdownText"
            x: body.padding
            width: markdown.width - 2 * body.padding
            textFormat: TextEdit.MarkdownText
            text: body.preview.markdownText
            baseUrl: body.preview.markdownBase
            wrapMode: TextEdit.Wrap
            readOnly: true
            activeFocusOnPress: false
            selectByMouse: true
            persistentSelection: true
            color: Theme.text
            selectionColor: Theme.textSelection
            selectedTextColor: Theme.text
            font.pixelSize: Theme.uiBody + 1
            font.contextFontMerging: true

            // A table's lines are a whole number of device pixels thick (GitHub #732).
            readonly property real ruleWidth: Theme.edge(body.dpr)
            function restyle() {
                if (markdown.shown)
                    body.preview.styleMarkdown(textDocument, width, Theme.accent, Theme.tagFill, Qt.alpha(Theme.subtext, 0.35),
                        Theme.background, ruleWidth)
            }
            onTextChanged: Qt.callLater(restyle)
            onWidthChanged: Qt.callLater(restyle)
            onColorChanged: Qt.callLater(restyle)
            onRuleWidthChanged: Qt.callLater(restyle) // moved to a screen of another scale
            onSelectedTextChanged: body.preview.setPickedText(selectedText)
            onLinkActivated: (link) => body.preview.openLink(link)
        }

        // Held beyond the top or bottom edge, the pick runs on.
        PointHandler {
            id: held
            acceptedButtons: Qt.LeftButton
            onActiveChanged: if (active) body.preview.markTextInteracted()
        }
        Timer {
            interval: 30
            repeat: true
            running: held.active && (held.point.position.y < 0 || held.point.position.y > markdown.height)
            onTriggered: {
                const y = held.point.position.y
                const step = Math.min(60, 4 + Math.abs(y < 0 ? y : y - markdown.height) / 4)
                markdown.contentY = Math.max(0, Math.min(markdown.contentHeight - markdown.height,
                                                         markdown.contentY + (y < 0 ? -step : step)))
                page.moveCursorSelection(page.positionAt(held.point.position.x - page.x, y + markdown.contentY))
            }
        }
    }
    ListScrollBar {
        dpr: body.dpr
        visible: markdown.shown && markdown.contentHeight > markdown.height
        flickable: markdown
        anchors.right: parent.right
        anchors.top: markdown.top
        anchors.bottom: markdown.bottom
    }

    // What is inside an archive (GitHub #739): what it holds in all, and what
    // else there is to say of it (cut short, a password), over the tree of its
    // folders. A click on a folder opens or closes it; the rows of an open
    // one come in under it.
    Item {
        id: archive
        objectName: "previewArchive"
        readonly property bool shown: body.preview.kind === FilePreview.Archive
        readonly property int rowHeight: Theme.uiBody + 14
        visible: shown
        anchors.fill: parent

        Column {
            id: archiveHead
            x: body.padding
            y: 12
            width: parent.width - 2 * body.padding
            spacing: 2

            Text {
                objectName: "previewArchiveSummary"
                width: parent.width
                text: body.preview.archiveSummary
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                maximumLineCount: 2
                elide: Text.ElideRight
                color: Theme.text
                font.pixelSize: Theme.uiBody
            }
            Text {
                objectName: "previewArchiveNote"
                width: parent.width
                visible: text.length > 0
                text: body.preview.archiveNote
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                maximumLineCount: 3
                elide: Text.ElideRight
                color: Theme.subtext
                font.pixelSize: Theme.uiCaption
            }
        }
        Hook {
            id: archiveRule
            anchors.top: archiveHead.bottom
            anchors.topMargin: 10
            width: parent.width
            height: Theme.edge(body.dpr)
            part: Theme.separator
            dpr: body.dpr
        }

        ListView {
            id: archiveList
            objectName: "previewArchiveRows"
            anchors.top: archiveRule.bottom
            anchors.topMargin: 4
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 6
            clip: true
            model: archive.shown ? body.preview.archiveRows : null
            boundsBehavior: Flickable.StopAtBounds
            reuseItems: true

            Connections {
                target: body.preview
                function onContentChanged() { archiveList.positionViewAtBeginning() }
            }

            delegate: Item {
                id: row
                required property int index
                required property string name
                required property int depth
                required property bool folder
                required property bool open
                required property string size
                required property string items
                required property bool locked
                required property bool more
                readonly property real indent: body.padding + Math.min(row.depth, 12) * 16

                width: archiveList.width
                height: archive.rowHeight

                Rectangle { // a folder is a button: it answers the pointer
                    anchors.fill: parent
                    anchors.leftMargin: 6
                    anchors.rightMargin: 6
                    radius: Theme.smallControlRadius
                    color: Theme.hover
                    visible: row.folder && pointer.hovered
                }
                HoverHandler {
                    id: pointer
                    cursorShape: row.folder ? Qt.PointingHandCursor : Qt.ArrowCursor
                }
                TapHandler {
                    enabled: row.folder
                    onTapped: body.preview.toggleArchiveFolder(row.index)
                }

                Glyph {
                    id: caret
                    x: row.indent
                    anchors.verticalCenter: parent.verticalCenter
                    size: 14
                    iconName: row.open ? "caret-down" : "caret-right"
                    color: Theme.faint
                    visible: row.folder
                }
                Glyph {
                    id: kind
                    x: row.indent + 18
                    anchors.verticalCenter: parent.verticalCenter
                    size: 18
                    iconName: row.folder ? (row.open ? "folder-open" : "folder") : "file"
                    color: Theme.subtext
                    visible: !row.more
                }
                Text {
                    id: sizeText
                    anchors.right: parent.right
                    anchors.rightMargin: body.padding
                    anchors.verticalCenter: parent.verticalCenter
                    text: row.folder && row.items.length > 0 ? (row.size.length > 0 ? row.items + "  ·  " + row.size : row.items) : row.size
                    textFormat: Text.PlainText
                    color: Theme.faint
                    font.pixelSize: Theme.uiCaption
                }
                Glyph {
                    id: lock
                    anchors.right: sizeText.left
                    anchors.rightMargin: 8
                    anchors.verticalCenter: parent.verticalCenter
                    size: 14
                    iconName: "lock"
                    color: Theme.faint
                    visible: row.locked
                }
                Text {
                    anchors.left: kind.right
                    anchors.leftMargin: 8
                    anchors.right: row.locked ? lock.left : sizeText.left
                    anchors.rightMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    text: row.name
                    textFormat: Text.PlainText
                    elide: Text.ElideMiddle
                    color: row.more ? Theme.faint : Theme.text
                    font.italic: row.more
                    font.pixelSize: Theme.uiBody
                    font.contextFontMerging: true
                }
            }
        }
        ListScrollBar {
            dpr: body.dpr
            visible: archive.shown && archiveList.contentHeight > archiveList.height
            flickable: archiveList
            anchors.right: parent.right
            anchors.top: archiveList.top
            anchors.bottom: archiveList.bottom
        }
    }
    // A document through its preview handler: drawn by the handler in a
    // window of its own placed over this area (PreviewHost).
    Item {
        id: handlerArea
        readonly property bool shown: body.preview.kind === FilePreview.Handler
        anchors.fill: parent
        // A page on the window: the handler's window has corners of its
        // own (small round ones), which would notch the header's edge
        // if it filled the area.
        anchors.margins: 8
        visible: shown
        onShownChanged: if (shown) body.preview.setHandlerArea(handlerArea)
        onWidthChanged: if (shown) body.preview.setHandlerArea(handlerArea)
        onHeightChanged: if (shown) body.preview.setHandlerArea(handlerArea)
    }

    // A video, played by Windows, its controls under it.
    VideoPreview {
        anchors.fill: parent
        preview: body.preview
        dpr: body.dpr
    }

    // A thumbnail (or the icon) and what is known about it: a folder, or
    // a file nothing else shows. A document's too, under its handler's
    // window until that has drawn it (Word, Edge's PDF take a moment, and
    // start only once the row stayed): never an empty window meanwhile.
    Column {
        id: facts
        objectName: "previewFacts"
        readonly property bool opening: body.preview.kind === FilePreview.Handler
        readonly property bool shown: body.preview.kind === FilePreview.Facts || opening
        visible: shown
        anchors.centerIn: parent
        anchors.verticalCenterOffset: -why.height / 2
        width: Math.min(parent.width - 2 * body.padding, 520)
        spacing: 16

        Image {
            id: thumbnail
            anchors.horizontalCenter: parent.horizontalCenter
            readonly property real side: Math.min(256, body.height - why.height - factsTable.height - 3 * body.padding)
            width: Math.max(0, Math.min(side, implicitWidth / body.dpr))
            height: implicitWidth > 0 ? width * implicitHeight / implicitWidth : 0
            visible: status === Image.Ready && implicitWidth > 0
            source: facts.shown ? body.preview.imageUrl : ""
            cache: false
            smooth: true
            mipmap: true
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            visible: facts.opening
            text: qsTr("正在打开预览…")
            color: Theme.faint
            font.pixelSize: Theme.uiBody
        }
        Grid {
            id: factsTable
            anchors.horizontalCenter: parent.horizontalCenter
            visible: !facts.opening
            columns: 2
            columnSpacing: 16
            rowSpacing: 6

            Repeater {
                model: facts.shown && !facts.opening ? body.preview.facts : []
                delegate: Text {
                    required property var modelData
                    required property int index
                    text: modelData
                    textFormat: Text.PlainText
                    color: index % 2 === 0 ? Theme.subtext : Theme.text
                    font.pixelSize: Theme.uiBody
                    horizontalAlignment: index % 2 === 0 ? Text.AlignRight : Text.AlignLeft
                    width: index % 2 === 0 ? implicitWidth : Math.min(implicitWidth, facts.width - 120)
                    // A long value (a deep folder, the note on a downloaded
                    // file) goes on over a line or two, not cut off.
                    wrapMode: index % 2 === 0 ? Text.NoWrap : Text.WrapAtWordBoundaryOrAnywhere
                    maximumLineCount: 3
                    elide: Text.ElideRight
                }
            }
        }
    }

    // A document shown without its formatting: why (FilePreview.plain), and
    // what can be done about it here.
    Item {
        id: why
        objectName: "previewWhyPlain"
        visible: body.preview.plain !== FilePreview.Formatted
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        readonly property bool showRetry: body.preview.plain === FilePreview.FromInternet || body.preview.plain === FilePreview.HandlerFailed
        readonly property bool showDiagnostics: body.preview.plain === FilePreview.HandlerFailed && body.preview.canExportDiagnostics
        readonly property bool hasButtons: showRetry || showDiagnostics
        readonly property real inlineRoom: hasButtons
            ? width - body.padding - 12 - whyButtons.width - 8
            : width - 2 * body.padding
        readonly property bool stacked: hasButtons && reasonMetrics.width > inlineRoom && inlineRoom < 280
        height: visible ? (stacked ? reason.implicitHeight + whyButtons.height + 20 : Math.max(44, reason.implicitHeight + 16)) : 0

        Hook {
            width: parent.width
            height: Theme.edge(body.dpr)
            part: Theme.separator
            dpr: body.dpr
        }
        TextMetrics {
            id: reasonMetrics
            font: reason.font
            text: reason.text
        }
        Text {
            id: reason
            objectName: "previewWhyReason"
            x: body.padding
            y: why.stacked ? 8 : body.onPixel((why.height - height) / 2)
            width: Math.max(0, why.stacked ? why.width - 2 * body.padding : why.inlineRoom)
            text: body.preview.plain === FilePreview.FromInternet ? qsTr("网上下载的文件，解除锁定后才能按原样显示")
                : body.preview.plain === FilePreview.StaysLocked ? qsTr("没能解除锁定：文件是只读的，或者没有权限修改它")
                : body.preview.plain === FilePreview.HandlerFailed
                    ? (body.preview.diagnosticsNotice.length > 0 ? body.preview.diagnosticsNotice
                       : body.preview.plainNote.length > 0 ? body.preview.plainNote
                       : qsTr("预览程序没能打开它"))
                : qsTr("电脑上没有它的预览程序，不能按原样显示（Word、Excel、PowerPoint 文件要装 Microsoft Office 或较新的 WPS Office）")
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: Theme.subtext
            font.pixelSize: Theme.uiCaption
        }
        Row {
            id: whyButtons
            visible: why.hasButtons
            anchors.right: parent.right
            anchors.rightMargin: 8
            anchors.bottom: parent.bottom
            anchors.bottomMargin: why.stacked ? 6 : body.onPixel((why.height - height) / 2)
            spacing: 4

            FlatButton {
                id: diagnosticsButton
                objectName: "previewExportDiagnostics"
                visible: why.showDiagnostics
                dpr: body.dpr
                flat: true
                height: 32
                enabled: !body.preview.diagnosticsBusy
                text: body.preview.diagnosticsBusy ? qsTr("正在导出…") : qsTr("导出诊断")
                Accessible.name: text
                onClicked: body.preview.exportDiagnostics()
            }
            FlatButton {
                id: formatButton
                objectName: "previewShowFormatted"
                visible: why.showRetry
                dpr: body.dpr
                height: 32
                text: body.preview.plain === FilePreview.FromInternet ? qsTr("解除锁定") : qsTr("重试")
                Accessible.name: text
                onClicked: body.preview.showFormatted()
            }
        }
    }

    // Reading it, a moment after it began (seconds after: the file's place
    // may not be answering, GitHub #307); or why there is nothing to show.
    Text {
        anchors.centerIn: parent
        width: parent.width - 2 * body.padding
        horizontalAlignment: Text.AlignHCenter
        visible: text.length > 0
        text: body.preview.kind === FilePreview.Loading
              ? (body.preview.stalled ? qsTr("读取时间比平时长，文件所在的磁盘或网络位置可能没有响应")
                 : body.preview.slow ? qsTr("正在读取…") : "")
            : body.preview.kind === FilePreview.Message ? body.preview.message : ""
        wrapMode: Text.Wrap
        color: Theme.faint
        font.pixelSize: Theme.uiBody
    }
}
