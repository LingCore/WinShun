pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// What a FilePreview shows, without a frame: a picture fitted in (the wheel
// zooms, a double click goes to its own size and back), a video playing
// (VideoPreview), the start of a text
// file, the files inside an archive, a document through the handler
// Explorer's preview pane uses (a
// window of its own over the content area, see PreviewHost), a PDF's pages
// where there is none (PdfPreview), or a large
// thumbnail and what is known about the file. In the preview's own window
// (PreviewWindow.qml) and in the search panel's 预览 tab (ContentPreviewView,
// GitHub #224), the same.
Item {
    id: body

    required property FilePreview preview
    required property real dpr
    property int padding: 16
    property real resizeMargin: 0

    function onPixel(v) { return Math.round(v * dpr) / dpr }
    function scrollList(view, action, lineStep) {
        if (!view || !view.visible)
            return
        view.cancelFlick()
        const minY = view.originY
        const maxY = minY + Math.max(0, view.contentHeight - view.height)
        if (maxY <= minY)
            return
        const pageStep = Math.max(lineStep, Math.round(view.height * 0.85))
        let next = view.contentY
        if (action === FilePreview.LineDown)
            next += lineStep
        else if (action === FilePreview.LineUp)
            next -= lineStep
        else if (action === FilePreview.PageDown)
            next += pageStep
        else if (action === FilePreview.PageUp)
            next -= pageStep
        else if (action === FilePreview.Top)
            next = minY
        else if (action === FilePreview.Bottom)
            next = maxY
        else
            return
        view.contentY = Math.max(minY, Math.min(maxY, next))
    }

    clip: true

    Loader {
        anchors.fill: parent
        anchors.margins: 8
        active: body.preview.kind === FilePreview.Table
        sourceComponent: Item {
            ListView {
                id: sheets
                width: parent.width
                height: visible ? 28 : 0
                visible: count > 1
                orientation: ListView.Horizontal
                clip: true
                spacing: 4
                model: body.preview.sheetNames
                RowWheel { view: sheets }
                delegate: ContentChip {
                    required property int index
                    required property string modelData
                    objectName: "previewSheet" + index
                    text: modelData
                    maximumWidth: Math.min(280, sheets.width)
                    checked: grid.tableModel.activeSheet === index
                    checkable: false
                    focusPolicy: Qt.NoFocus
                    onClicked: if (!checked) body.preview.showSheet(index)
                    Accessible.role: Accessible.RadioButton
                    Accessible.checked: checked
                }
            }
            ContentTableView {
                id: grid
                objectName: "previewTable"
                anchors.fill: parent
                anchors.topMargin: sheets.visible ? sheets.height + 6 : 0
                preview: body.preview
                textView: true
                dpr: body.dpr
            }
            Connections {
                target: body.preview
                function onScrollRequested(action) {
                    const view = grid.view
                    if (action === FilePreview.LineLeft || action === FilePreview.LineRight) {
                        const dx = (action === FilePreview.LineLeft ? -1 : 1) * Math.max(40, Math.round(view.width * 0.15))
                        view.contentX = Math.max(0, Math.min(view.contentWidth - view.width, view.contentX + dx))
                    } else {
                        body.scrollList(view, action, grid.rowHeight * 3)
                    }
                }
            }
        }
    }

    // Tracks pointer over text/Markdown/hex so Ctrl+A in the launcher or clipboard
    // selects preview text instead of result rows (GitHub #755, #895).
    HoverHandler {
        id: textHover
        enabled: lines.shown || markdown.shown || hex.shown
        onHoveredChanged: body.preview.setPointerInText(enabled && hovered)
        onEnabledChanged: body.preview.setPointerInText(enabled && hovered)
    }
    Component.onDestruction: body.preview.setPointerInText(false)

    // A picture: fitted in, never larger than its own size (one pixel of
    // it on one of the screen's); the wheel zooms about the pointer, a
    // double click toggles fitted and its own size.
    Flickable {
        id: picture
        objectName: "previewPictureFlick"
        readonly property bool shown: body.preview.kind === FilePreview.Picture
        readonly property size natural: Qt.size(body.preview.imageSize.width / body.dpr,
                                                body.preview.imageSize.height / body.dpr)
        readonly property real acrossScale: natural.width > 0
            ? Math.min(1, Math.max(1, width - 2 * body.padding) / natural.width) : 1
        readonly property real downScale: natural.height > 0
            ? Math.min(1, Math.max(1, height - 2 * body.padding) / natural.height) : 1
        readonly property real wholeFitScale: natural.width > 0 && natural.height > 0
            ? Math.min(acrossScale, downScale) : 1
        readonly property bool longPicture: natural.width > 0 && natural.height > 0
            && wholeFitScale < 0.5 && Math.max(acrossScale, downScale) >= wholeFitScale * 2.0
        readonly property real fitScale: longPicture ? Math.max(acrossScale, downScale) : wholeFitScale
        property real zoom: 0 // 0: fitted (short-side fit for long pictures)
        readonly property real scale: zoom > 0 ? zoom : fitScale
        readonly property bool atNative: Math.abs(scale - 1) < 0.0001

        function zoomAt(factor, px, py) { // px, py: in the view
            const old = scale
            const next = Math.max(Math.min(wholeFitScale, 0.05), Math.min(16, old * factor))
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
        interactive: contentWidth > width || contentHeight > height

        Connections {
            target: body.preview
            function onContentChanged() { picture.zoom = 0; picture.contentX = 0; picture.contentY = 0 }
            function onZoomRequested(action) {
                if (!picture.shown)
                    return
                if (action === FilePreview.ZoomIn)
                    picture.zoomAt(1.2, picture.width / 2, picture.height / 2)
                else if (action === FilePreview.ZoomOut)
                    picture.zoomAt(1 / 1.2, picture.width / 2, picture.height / 2)
                else if (action === FilePreview.ZoomReset) {
                    picture.zoom = 0
                    picture.contentX = 0
                    picture.contentY = 0
                }
            }
            function onScrollRequested(action) {
                if (!picture.shown || (picture.contentWidth <= picture.width && picture.contentHeight <= picture.height))
                    return
                picture.cancelFlick()
                const maxX = Math.max(0, picture.contentWidth - picture.width)
                const maxY = Math.max(0, picture.contentHeight - picture.height)
                const stepY = Math.max(40, Math.round(picture.height * 0.15))
                const pageY = Math.max(stepY, Math.round(picture.height * 0.75))
                const stepX = Math.max(40, Math.round(picture.width * 0.15))
                if (action === FilePreview.LineDown)
                    picture.contentY = Math.min(maxY, picture.contentY + stepY)
                else if (action === FilePreview.LineUp)
                    picture.contentY = Math.max(0, picture.contentY - stepY)
                else if (action === FilePreview.PageDown)
                    picture.contentY = Math.min(maxY, picture.contentY + pageY)
                else if (action === FilePreview.PageUp)
                    picture.contentY = Math.max(0, picture.contentY - pageY)
                else if (action === FilePreview.LineLeft)
                    picture.contentX = Math.max(0, picture.contentX - stepX)
                else if (action === FilePreview.LineRight)
                    picture.contentX = Math.min(maxX, picture.contentX + stepX)
                else if (action === FilePreview.Top)
                    picture.contentY = 0
                else if (action === FilePreview.Bottom)
                    picture.contentY = maxY
            }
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
                const alt = (event.modifiers & Qt.AltModifier) !== 0
                const shift = (event.modifiers & Qt.ShiftModifier) !== 0
                const maxX = Math.max(0, picture.contentWidth - picture.width)
                const maxY = Math.max(0, picture.contentHeight - picture.height)
                if (alt || (shift && maxX > 0)) {
                    // Qt turns Alt+wheel sideways (vertical delta arrives in angleDelta.x).
                    const raw = event.angleDelta.y !== 0 ? event.angleDelta.y : event.angleDelta.x
                    const delta = -raw / 120 * 108
                    if ((shift && maxX > 0) || (maxY === 0 && maxX > 0))
                        picture.contentX = Math.max(0, Math.min(maxX, picture.contentX + delta))
                    else if (maxY > 0)
                        picture.contentY = Math.max(0, Math.min(maxY, picture.contentY + delta))
                    return
                }
                if (event.angleDelta.x !== 0 && event.angleDelta.y === 0 && maxX > 0) {
                    picture.contentX = Math.max(0, Math.min(maxX, picture.contentX - event.angleDelta.x / 120 * 108))
                    return
                }
                const steps = event.angleDelta.y / 120
                if (steps !== 0)
                    picture.zoomAt(Math.pow(1.2, steps), event.x, event.y)
            }
        }
        TapHandler {
            onDoubleTapped: (eventPoint) => {
                if (picture.zoom > 0) {
                    picture.zoom = 0
                    picture.contentX = 0
                    picture.contentY = 0
                } else if (picture.longPicture && picture.fitScale >= 0.99) {
                    picture.zoomAt(picture.wholeFitScale / picture.scale, eventPoint.position.x, eventPoint.position.y)
                } else {
                    picture.zoomAt(1 / picture.scale, eventPoint.position.x, eventPoint.position.y)
                }
            }
        }
    }
    ListScrollBar {
        objectName: "previewPictureBar"
        visible: picture.shown && scrollable
        dpr: body.dpr
        flickable: picture
        anchors.right: parent.right
        anchors.rightMargin: body.resizeMargin
        anchors.top: parent.top
        anchors.bottom: parent.bottom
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
        anchors.topMargin: 8 + archiveDocumentBar.height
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
                // The page of a PDF that was being looked at (togglePages);
                // else the first line with a word searched for in it, in sight.
                const start = body.preview.startRow
                const row = start > 0 ? start : body.preview.firstMarkRow
                if (lines.shown && row > 0)
                    Qt.callLater(() => lines.positionViewAtIndex(Math.min(row, lines.count - 1),
                                                                 start > 0 ? ListView.Beginning : ListView.Center))
            }
            function onSelectAllRequested() {
                if (lines.shown && lines.count > 0) {
                    const last = lines.count - 1
                    lines.pick(0, 0, last, body.preview.lineAt(last).length)
                }
            }
            function onScrollRequested(action) {
                body.scrollList(lines, action, Math.max(40, Math.round(lines.height * 0.12)))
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

        ListWheelScroll {
            view: lines
            lineHeight: Math.max(18, lineFont.font.pixelSize + 6)
            logicalPixelSteps: true
            animate: SystemTheme.animations
        }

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
        anchors.rightMargin: body.resizeMargin
        anchors.top: lines.top
        anchors.bottom: lines.bottom
    }

    // Read-only hex dump for binary files (GitHub #895): offset + grouped hex
    // bytes + printable ASCII in a virtualized list. Auto-switches from 16 to 8
    // bytes/row in narrow windows so columns stay aligned with no wrapping or
    // horizontal clipping at any DPI scale or UI size.
    Item {
        id: hex
        objectName: "previewHexView"
        readonly property bool shown: body.preview.kind === FilePreview.Hex
        readonly property int sidePad: width < 420 ? 12 : body.padding
        readonly property real rightReserve: Math.max(sidePad, body.resizeMargin + 16)
        readonly property real usableWidth: Math.max(0, width - sidePad - rightReserve)
        readonly property int targetBytes: usableWidth >= hexSample16.advanceWidth ? 16 : 8
        // Keep font size even so 150% DPI renders crisp whole physical pixels.
        readonly property int fontSize: targetBytes === 8 && usableWidth < hexSample8.advanceWidth && Theme.uiCaption > 12
            ? 12 : Theme.uiCaption
        readonly property real rowHeight: body.onPixel(Math.max(hexSampleRow.implicitHeight, fontSize + 6))
        readonly property list<color> hexColors: [Theme.faint, Theme.subtext]

        function syncColumns() {
            if (shown && width > 0)
                body.preview.hexRows.bytesPerRow = targetBytes
        }

        visible: shown
        anchors.fill: parent
        Accessible.role: Accessible.Pane
        Accessible.name: qsTr("十六进制预览")
        onShownChanged: syncColumns()
        onTargetBytesChanged: syncColumns()
        onWidthChanged: syncColumns()
        Component.onCompleted: syncColumns()

        Text {
            id: hexBaseFont
            visible: false
            font.family: "Consolas"
            font.pixelSize: Theme.uiCaption
        }
        Text {
            id: hexFont
            visible: false
            font.family: "Consolas"
            font.pixelSize: hex.fontSize
            font.contextFontMerging: true
        }
        Text {
            id: hexSampleRow
            visible: false
            font: hexFont.font
            text: "00000000"
        }
        TextMetrics {
            id: hexSample16
            font: hexBaseFont.font
            text: "00000000  00 01 02 03 04 05 06 07  08 09 0A 0B 0C 0D 0E 0F  0123456789ABCDEF"
        }
        TextMetrics {
            id: hexSample8
            font: hexBaseFont.font
            text: "00000000  00 01 02 03  04 05 06 07  01234567"
        }
        TextMetrics {
            id: hexOffsetCol
            font: hexFont.font
            text: "00000000"
        }
        TextMetrics {
            id: hexBytesStart
            font: hexFont.font
            text: "00000000  "
        }
        TextMetrics {
            id: hexAsciiStart
            font: hexFont.font
            text: "00000000  " + body.preview.hexRows.hexHeader + "  "
        }

        Item {
            id: hexHead
            objectName: "previewHexHeader"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: body.onPixel(Math.max(28, hexOffsetLabel.implicitHeight + 12))
            Accessible.role: Accessible.Grouping

            Text {
                id: hexOffsetLabel
                objectName: "previewHexOffsetHeader"
                x: hex.sidePad
                y: body.onPixel((parent.height - height) / 2)
                width: hexOffsetCol.advanceWidth + 4
                text: qsTr("偏移")
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: Theme.faint
                font: hexFont.font
            }
            Text {
                id: hexBytesLabel
                objectName: "previewHexBytesHeader"
                x: hex.sidePad + hexBytesStart.advanceWidth
                y: body.onPixel((parent.height - height) / 2)
                text: body.preview.hexRows.hexHeader
                textFormat: Text.PlainText
                color: Theme.faint
                font: hexFont.font
            }
            Text {
                id: hexAsciiLabel
                objectName: "previewHexAsciiHeader"
                x: hex.sidePad + hexAsciiStart.advanceWidth
                y: body.onPixel((parent.height - height) / 2)
                width: Math.max(0, parent.width - x - hex.sidePad)
                text: "ASCII"
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: Theme.faint
                font: hexFont.font
            }
            Hook {
                anchors.bottom: parent.bottom
                width: parent.width
                height: Theme.edge(body.dpr)
                part: Theme.separator
                dpr: body.dpr
            }
        }

        ListView {
            id: hexList
            objectName: "previewHexRows"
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
            function pointAt(x: real, y: real): var {
                if (count === 0)
                    return null
                const row = indexAt(1, contentY + Math.max(0, Math.min(height - 1, y)))
                if (row < 0)
                    return {row: count - 1, pos: itemAtIndex(count - 1)?.length ?? 0}
                const item = itemAtIndex(row)
                if (!item)
                    return null
                return {row: row, pos: y < 0 ? 0 : y >= height ? item.length : item.positionAt(x, y)}
            }

            anchors.top: hexHead.bottom
            anchors.topMargin: 4
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 6
            clip: true
            model: hex.shown ? body.preview.hexRows : null
            boundsBehavior: Flickable.StopAtBounds
            reuseItems: true
            Accessible.role: Accessible.List
            Accessible.name: qsTr("十六进制内容")

            Connections {
                target: body.preview
                function onContentChanged() {
                    hexList.pick(0, 0, 0, 0)
                    if (hex.shown)
                        hexList.positionViewAtBeginning()
                }
                function onSelectAllRequested() {
                    if (hex.shown && hexList.count > 0) {
                        const last = hexList.count - 1
                        hexList.pick(0, 0, last, body.preview.hexRowAt(last).length)
                    }
                }
                function onScrollRequested(action) {
                    if (hex.shown)
                        body.scrollList(hexList, action, hex.rowHeight * 3)
                }
            }
            Connections {
                target: body.preview.hexRows
                function onLayoutChanged() { hexList.pick(0, 0, 0, 0) }
            }

            delegate: Item {
                id: hexRow
                required property int index
                readonly property int rev: body.preview.revision
                readonly property int bpr: body.preview.hexRows.bytesPerRow
                readonly property string content: (rev, bpr, body.preview.hexRowAt(index))
                readonly property int length: hexRowText.length
                readonly property bool inPick: (hexList.fromRow !== hexList.toRow || hexList.fromPos !== hexList.toPos)
                    && index >= hexList.fromRow && index <= hexList.toRow
                readonly property int pickFrom: inPick && index === hexList.fromRow ? hexList.fromPos : 0
                readonly property int pickTo: !inPick ? 0 : index === hexList.toRow ? hexList.toPos : hexRowText.length

                width: hexList.width
                height: hex.rowHeight
                Accessible.role: Accessible.ListItem
                Accessible.name: content

                function positionAt(x: real, y: real): int {
                    const p = hexList.mapToItem(hexRowText, x, y)
                    return hexRowText.positionAt(Math.max(0, Math.min(hexRowText.width, p.x)),
                                                 Math.max(0, Math.min(hexRowText.height, p.y)))
                }
                function wordAt(position: int): var {
                    hexRowText.cursorPosition = position
                    hexRowText.selectWord()
                    return {from: hexRowText.selectionStart, to: hexRowText.selectionEnd}
                }
                function showPick() { hexRowText.select(pickFrom, pickTo) }
                onPickFromChanged: showPick()
                onPickToChanged: showPick()
                Component.onCompleted: showPick()
                ListView.onReused: showPick()

                TextEdit {
                    id: hexRowText
                    x: hex.sidePad
                    y: body.onPixel((parent.height - height) / 2)
                    width: Math.max(1, hexList.width - hex.sidePad - hex.rightReserve)
                    text: hexRow.content
                    textFormat: TextEdit.PlainText
                    wrapMode: TextEdit.NoWrap
                    readOnly: true
                    activeFocusOnPress: false
                    persistentSelection: true
                    selectionColor: Theme.textSelection
                    selectedTextColor: Theme.text
                    color: Theme.text
                    font: hexFont.font
                }
                LineHighlighter {
                    textDocument: hexRowText.textDocument
                    spans: (hexRow.rev, hexRow.bpr, body.preview.hexSpansAt(hexRow.index))
                    colors: hex.hexColors
                    basePixelSize: hexFont.font.pixelSize
                }
            }
        }
        MouseArea {
            id: hexPicker
            objectName: "previewHexPicker"
            property real lastX: 0
            property real lastY: 0
            visible: hex.shown
            anchors.fill: hexList
            acceptedButtons: Qt.LeftButton
            cursorShape: Qt.IBeamCursor

            ListWheelScroll {
                view: hexList
                lineHeight: hex.rowHeight
                snapRows: true
                animate: SystemTheme.animations
            }

            function extend() {
                const at = hexList.pointAt(lastX, lastY)
                if (at)
                    hexList.pick(hexList.anchorRow, hexList.anchorPos, at.row, at.pos)
            }
            onPressed: (mouse) => {
                if (mouse.source !== Qt.MouseEventNotSynthesized) {
                    mouse.accepted = false
                    return
                }
                body.preview.markTextInteracted()
                const at = hexList.pointAt(mouse.x, mouse.y)
                if (at)
                    hexList.pick(at.row, at.pos, at.row, at.pos)
            }
            onPositionChanged: (mouse) => {
                if (!pressed)
                    return
                lastX = mouse.x
                lastY = mouse.y
                extend()
            }
            onDoubleClicked: (mouse) => {
                const at = hexList.pointAt(mouse.x, mouse.y)
                const item = at ? hexList.itemAtIndex(at.row) : null
                if (item) {
                    const word = item.wordAt(at.pos)
                    hexList.pick(at.row, word.from, at.row, word.to)
                }
            }
            Timer {
                interval: 30
                repeat: true
                running: hexPicker.pressed && (hexPicker.lastY < 0 || hexPicker.lastY > hexPicker.height)
                onTriggered: {
                    const step = Math.min(60, 4 + Math.abs(hexPicker.lastY < 0 ? hexPicker.lastY : hexPicker.lastY - hexPicker.height) / 4)
                    hexList.contentY = Math.max(hexList.originY, Math.min(hexList.originY + hexList.contentHeight - hexList.height,
                                                                          hexList.contentY + (hexPicker.lastY < 0 ? -step : step)))
                    hexPicker.extend()
                }
            }
        }
        ListScrollBar {
            objectName: "previewHexBar"
            dpr: body.dpr
            visible: hex.shown && hexList.contentHeight > hexList.height
            flickable: hexList
            anchors.right: parent.right
            anchors.rightMargin: body.resizeMargin
            anchors.top: hexList.top
            anchors.bottom: hexList.bottom
        }
    }

    // Left heading-outline sidebar for Markdown documents with >= 2 headings (GitHub #843).
    readonly property bool showMarkdownOutline: markdown.shown && body.preview.markdownOutline
        && body.preview.markdownHeadings.length >= 2 && body.width >= 560
    readonly property int markdownOutlineWidth: 192 // multiple of 4: whole device pixels at 100/125/150/175 %

    Item {
        id: mdOutlineRail
        objectName: "previewMarkdownOutline"
        visible: body.showMarkdownOutline
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: why.visible ? why.top : parent.bottom
        width: visible ? body.markdownOutlineWidth : 0
        clip: true
        Accessible.role: Accessible.Pane
        Accessible.name: qsTr("文档目录")

        Rectangle {
            anchors.fill: parent
            color: Theme.layer
            opacity: Theme.backdrop && SystemTheme.materials ? 0.6 : 1
        }

        Text {
            id: mdOutlineHeader
            x: 12
            y: 10
            width: parent.width - 24
            text: qsTr("目录")
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: Theme.faint
            font.pixelSize: Theme.uiSmall
            font.weight: Theme.fontStrong
        }

        ListView {
            id: mdOutlineList
            objectName: "previewMarkdownOutlineList"
            anchors.left: parent.left
            anchors.right: mdOutlineRule.left
            anchors.top: mdOutlineHeader.bottom
            anchors.topMargin: 6
            anchors.bottom: parent.bottom
            bottomMargin: 8
            spacing: 2
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: body.showMarkdownOutline ? body.preview.markdownHeadings : []
            Accessible.role: Accessible.List
            Accessible.name: qsTr("文档目录")

            ListWheelScroll {
                view: mdOutlineList
                logicalPixelSteps: true
                animate: SystemTheme.animations
            }

            delegate: Item {
                id: headingItem
                objectName: "previewMarkdownHeading"
                required property int index
                required property var modelData
                readonly property bool current: markdown.currentHeading === index
                readonly property real indentPx: 10 + (modelData.indent ?? 0) * 10

                function jump() {
                    markdown.cancelFlick()
                    markdown.currentHeading = index
                    markdown.positionViewAtIndex(modelData.block, ListView.Beginning)
                }

                width: mdOutlineList.width
                height: Math.max(26, headingLabel.implicitHeight + 10)
                Accessible.role: Accessible.ListItem
                Accessible.name: modelData.title ?? ""
                Accessible.onPressAction: jump()

                Rectangle {
                    anchors.fill: parent
                    anchors.leftMargin: 6
                    anchors.rightMargin: 6
                    radius: Theme.smallControlRadius
                    color: headingItem.current ? Theme.selection : headingArea.containsMouse ? Theme.hover : "transparent"
                }

                Text {
                    id: headingLabel
                    anchors.left: parent.left
                    anchors.leftMargin: headingItem.indentPx + 4
                    anchors.right: parent.right
                    anchors.rightMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    text: headingItem.modelData.title ?? ""
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    color: headingItem.current ? Theme.accent : (headingItem.modelData.indent ?? 0) === 0 ? Theme.text : Theme.subtext
                    font.pixelSize: Theme.uiCaption
                    font.weight: headingItem.current || (headingItem.modelData.indent ?? 0) === 0 ? Theme.fontStrong : Font.Normal
                    font.contextFontMerging: true
                }

                MouseArea {
                    id: headingArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: headingItem.jump()
                }
            }
        }

        ListScrollBar {
            objectName: "previewMarkdownOutlineBar"
            dpr: body.dpr
            visible: body.showMarkdownOutline && mdOutlineList.contentHeight > mdOutlineList.height
            flickable: mdOutlineList
            anchors.right: mdOutlineRule.left
            anchors.top: mdOutlineList.top
            anchors.bottom: mdOutlineList.bottom
        }

        Hook {
            id: mdOutlineRule
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: Theme.edge(body.dpr)
            part: Theme.separator
            orientation: Qt.Vertical
            dpr: body.dpr
        }
    }

    // A Markdown file laid out as virtualized blocks (GitHub #691): parsed off
    // the GUI thread into Rich / Code / Image / Rule chunks so long documents
    // with tables and local images open in milliseconds and resize/scroll smoothly.
    ListView {
        id: markdown
        objectName: "previewMarkdown"
        readonly property bool shown: body.preview.markdownRendered
        readonly property real ruleWidth: Theme.edge(body.dpr)
        property int currentHeading: 0

        function syncCurrentHeading() {
            if (!body.showMarkdownOutline || count === 0)
                return
            const headings = body.preview.markdownHeadings
            if (headings.length === 0)
                return
            const topBlock = indexAt(body.padding + 1, contentY + 24)
            if (topBlock < 0)
                return
            let active = 0
            for (let i = 0; i < headings.length; ++i) {
                if (headings[i].block <= topBlock)
                    active = i
                else
                    break
            }
            if (currentHeading !== active) {
                currentHeading = active
                mdOutlineList.positionViewAtIndex(active, ListView.Contain)
            }
        }
        onContentYChanged: syncCurrentHeading()

        // Cross-block selection: anchor/focus block index and character position.
        property int anchorBlock: 0
        property int anchorPos: 0
        property string anchorHeadText: ""
        property string anchorTailText: ""
        property int focusBlock: 0
        property int focusPos: 0
        property bool selectAllMode: false
        readonly property bool backwards: focusBlock < anchorBlock || (focusBlock === anchorBlock && focusPos < anchorPos)
        readonly property int fromBlock: backwards ? focusBlock : anchorBlock
        readonly property int fromPos: backwards ? focusPos : anchorPos
        readonly property int toBlock: backwards ? anchorBlock : focusBlock
        readonly property int toPos: backwards ? anchorPos : focusPos

        function clearPick() {
            selectAllMode = false
            anchorBlock = 0
            anchorPos = 0
            anchorHeadText = ""
            anchorTailText = ""
            focusBlock = 0
            focusPos = 0
            body.preview.setMarkdownSelection(0, 0, 0, 0)
        }
        function setAnchor(aBlock: int, aPos: int) {
            const item = itemAtIndex(aBlock)
            anchorHeadText = item ? item.sliceText(0, aPos) : ""
            anchorTailText = item ? item.sliceText(aPos, item.length) : ""
            pick(aBlock, aPos, aBlock, aPos)
        }
        function pick(aBlock: int, aPos: int, fBlock: int, fPos: int) {
            selectAllMode = false
            anchorBlock = aBlock
            anchorPos = aPos
            focusBlock = fBlock
            focusPos = fPos
            if (fromBlock === toBlock && fromPos === toPos) {
                body.preview.setMarkdownSelection(0, 0, 0, 0)
                return
            }
            const firstItem = itemAtIndex(fromBlock)
            const lastItem = itemAtIndex(toBlock)
            if (fromBlock === toBlock) {
                const slice = firstItem ? firstItem.sliceText(fromPos, toPos) : ""
                body.preview.setMarkdownSelection(fromBlock, fromPos, toBlock, toPos, slice)
            } else {
                const firstSlice = firstItem ? firstItem.sliceText(fromPos, firstItem.length)
                    : (fromBlock === anchorBlock ? anchorTailText : "")
                const lastSlice = lastItem ? lastItem.sliceText(0, toPos)
                    : (toBlock === anchorBlock ? anchorHeadText : "")
                body.preview.setMarkdownSelection(fromBlock, fromPos, toBlock, toPos, firstSlice, lastSlice)
            }
        }
        function pointAt(x: real, y: real): var {
            if (count === 0)
                return null
            const clampedY = Math.max(0, Math.min(height - 1, y))
            const row = indexAt(Math.max(1, x), contentY + clampedY)
            if (row < 0) {
                const fallback = y < 0 ? 0 : count - 1
                const item = itemAtIndex(fallback)
                return {block: fallback, pos: y < 0 ? 0 : (item ? item.length : 0)}
            }
            const item = itemAtIndex(row)
            if (!item)
                return null
            return {block: row, pos: y < 0 ? 0 : y >= height ? item.length : item.positionAt(x, y)}
        }
        function linkUnder(x: real, y: real): string {
            if (count === 0)
                return ""
            const row = indexAt(Math.max(1, x), contentY + y)
            if (row < 0)
                return ""
            const item = itemAtIndex(row)
            return item ? item.linkAt(x, y) : ""
        }

        visible: shown
        anchors.left: mdOutlineRail.right
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.topMargin: 8
        anchors.bottomMargin: why.visible ? why.height : 8
        clip: true
        model: shown ? body.preview.markdownBlockCount : 0
        boundsBehavior: Flickable.StopAtBounds
        reuseItems: true
        cacheBuffer: 480
        Accessible.role: Accessible.Pane

        Connections {
            target: body.preview
            function onContentChanged() {
                markdown.contentY = 0
                markdown.currentHeading = 0
                markdown.clearPick()
            }
            function onSelectAllRequested() {
                if (markdown.shown && markdown.count > 0) {
                    markdown.selectAllMode = true
                    markdown.anchorBlock = 0
                    markdown.anchorPos = 0
                    markdown.focusBlock = markdown.count - 1
                    markdown.focusPos = 1000000000
                }
            }
            function onScrollRequested(action) {
                body.scrollList(markdown, action, Math.max(48, Math.round(markdown.height * 0.12)))
            }
        }

        delegate: Item {
            id: mdBlock
            required property int index
            readonly property int rev: body.preview.revision
            readonly property int blockKind: (rev, body.preview.markdownBlockKind(index))
            readonly property string blockText: (rev, body.preview.markdownBlockText(index))
            readonly property url imageUrl: (rev, body.preview.markdownBlockImageUrl(index))
            readonly property size imageSize: (rev, body.preview.markdownBlockImageSize(index))
            readonly property real topGap: (rev, body.preview.markdownBlockTopGap(index))
            readonly property real bottomGap: (rev, body.preview.markdownBlockBottomGap(index))
            readonly property real innerWidth: Math.max(40, markdown.width - 2 * body.padding)
            readonly property TextEdit activeEditor: blockKind === 0 ? richText : blockKind === 1 ? codeText : null
            readonly property int length: activeEditor ? activeEditor.length : 0
            readonly property bool inPick: markdown.selectAllMode
                || ((markdown.fromBlock !== markdown.toBlock || markdown.fromPos !== markdown.toPos)
                    && index >= markdown.fromBlock && index <= markdown.toBlock)
            readonly property int pickFrom: !inPick ? 0 : (markdown.selectAllMode || index > markdown.fromBlock) ? 0 : markdown.fromPos
            readonly property int pickTo: !inPick ? 0 : (markdown.selectAllMode || index < markdown.toBlock) ? length : Math.min(length, markdown.toPos)
            property bool richHasImages: false

            Accessible.role: Accessible.Grouping
            width: markdown.width
            height: topGap + bottomGap + (blockKind === 0 ? richText.implicitHeight
                : blockKind === 1 ? codeCard.height
                : blockKind === 2 ? mdImage.height
                : ruleBar.height)

            function positionAt(x: real, y: real): int {
                if (!activeEditor)
                    return 0
                const p = markdown.mapToItem(activeEditor, x, y)
                return activeEditor.positionAt(Math.max(0, Math.min(activeEditor.width, p.x)),
                                               Math.max(0, Math.min(activeEditor.height, p.y)))
            }
            function wordAt(pos: int): var {
                if (!activeEditor)
                    return {from: 0, to: 0}
                activeEditor.cursorPosition = Math.max(0, Math.min(activeEditor.length, pos))
                activeEditor.selectWord()
                return {from: activeEditor.selectionStart, to: activeEditor.selectionEnd}
            }
            function sliceText(from: int, to: int): string {
                if (!activeEditor)
                    return ""
                const a = Math.max(0, Math.min(activeEditor.length, from))
                const b = Math.max(a, Math.min(activeEditor.length, to))
                return b > a ? activeEditor.getText(a, b) : ""
            }
            function linkAt(x: real, y: real): string {
                if (blockKind !== 0)
                    return ""
                const p = markdown.mapToItem(richText, x, y)
                if (p.x < 0 || p.y < 0 || p.x > richText.width || p.y > richText.height)
                    return ""
                return richText.linkAt(p.x, p.y)
            }
            function showPick() {
                if (blockKind === 0)
                    richText.select(pickFrom, pickTo)
                else if (blockKind === 1)
                    codeText.select(pickFrom, pickTo)
            }
            function restyleRich() {
                if (blockKind !== 0 || !visible)
                    return
                richHasImages = body.preview.styleMarkdownBlock(richText.textDocument, richText.width, Theme.accent,
                    Theme.tagFill, Qt.alpha(Theme.subtext, 0.35), Theme.background, markdown.ruleWidth)
                showPick()
            }

            onPickFromChanged: showPick()
            onPickToChanged: showPick()
            onLengthChanged: if (inPick) showPick()
            ListView.onPooled: {
                visible = false
                richHasImages = false
            }
            ListView.onReused: {
                visible = true
                if (blockKind === 0)
                    Qt.callLater(restyleRich)
                showPick()
            }
            Component.onCompleted: {
                if (blockKind === 0)
                    Qt.callLater(restyleRich)
                showPick()
            }

            // Kind 0: Rich Markdown chunk (heading, paragraph, list, blockquote, table)
            TextEdit {
                id: richText
                visible: mdBlock.blockKind === 0
                x: body.padding
                y: mdBlock.topGap
                width: mdBlock.innerWidth
                textFormat: TextEdit.MarkdownText
                text: mdBlock.blockKind === 0 ? mdBlock.blockText : ""
                baseUrl: body.preview.markdownBase
                wrapMode: TextEdit.Wrap
                readOnly: true
                activeFocusOnPress: false
                selectByMouse: false
                persistentSelection: true
                color: Theme.text
                selectionColor: Theme.textSelection
                selectedTextColor: Theme.text
                font.pixelSize: Theme.uiBody + 1
                font.contextFontMerging: true

                readonly property string styleKey: Theme.text + "|" + Theme.accent + "|" + Theme.tagFill + "|" + Theme.background + "|" + markdown.ruleWidth
                onTextChanged: Qt.callLater(mdBlock.restyleRich)
                onStyleKeyChanged: if (mdBlock.blockKind === 0) Qt.callLater(mdBlock.restyleRich)
                onWidthChanged: {
                    if (mdBlock.richHasImages)
                        body.preview.resizeMarkdownBlockImages(textDocument, width)
                }
            }

            // Kind 1: Fenced code block in a rounded tinted card (sliced long blocks join seamlessly)
            Rectangle {
                id: codeCard
                readonly property bool joinAbove: mdBlock.blockKind === 1 && mdBlock.index > 0
                    && mdBlock.topGap === 0 && (mdBlock.rev, body.preview.markdownBlockKind(mdBlock.index - 1)) === 1
                readonly property bool joinBelow: mdBlock.blockKind === 1 && mdBlock.bottomGap === 0
                visible: mdBlock.blockKind === 1
                x: body.padding
                y: mdBlock.topGap
                width: mdBlock.innerWidth
                height: codeText.implicitHeight + (joinAbove ? 0 : 8) + (joinBelow ? 0 : 8)
                topLeftRadius: joinAbove ? 0 : 6
                topRightRadius: joinAbove ? 0 : 6
                bottomLeftRadius: joinBelow ? 0 : 6
                bottomRightRadius: joinBelow ? 0 : 6
                color: Theme.tagFill

                TextEdit {
                    id: codeText
                    x: 12
                    y: codeCard.joinAbove ? 0 : 8
                    width: parent.width - 24
                    textFormat: TextEdit.PlainText
                    text: mdBlock.blockKind === 1 ? mdBlock.blockText : ""
                    wrapMode: TextEdit.WrapAtWordBoundaryOrAnywhere
                    readOnly: true
                    activeFocusOnPress: false
                    selectByMouse: false
                    persistentSelection: true
                    color: Theme.text
                    selectionColor: Theme.textSelection
                    selectedTextColor: Theme.text
                    font.family: "Consolas"
                    font.pixelSize: Theme.uiCaption + 1
                    font.contextFontMerging: true
                }
                LineHighlighter {
                    textDocument: codeText.textDocument
                    spans: mdBlock.blockKind === 1 ? (mdBlock.rev, body.preview.markdownBlockSpans(mdBlock.index)) : []
                    colors: lines.syntaxColors
                    basePixelSize: codeText.font.pixelSize
                }
            }

            // Kind 2: Standalone local image (decoded asynchronously, zero GUI-thread disk I/O)
            Image {
                id: mdImage
                readonly property real natW: mdBlock.imageSize.width > 0 ? mdBlock.imageSize.width : 1
                readonly property real natH: mdBlock.imageSize.height > 0 ? mdBlock.imageSize.height : 1
                readonly property real shownW: Math.min(natW, mdBlock.innerWidth)
                visible: mdBlock.blockKind === 2
                x: body.padding
                y: mdBlock.topGap
                width: body.onPixel(shownW)
                height: body.onPixel(natH * shownW / natW)
                source: mdBlock.blockKind === 2 ? mdBlock.imageUrl : ""
                asynchronous: true
                cache: true
                mipmap: true
                smooth: true
                fillMode: Image.PreserveAspectFit
                sourceSize.width: Math.max(1, Math.min(Math.round(natW), 1600))
            }

            // Kind 3: Crisp 1-device-pixel horizontal rule
            Rectangle {
                id: ruleBar
                visible: mdBlock.blockKind === 3
                x: body.padding
                y: mdBlock.topGap
                width: mdBlock.innerWidth
                height: markdown.ruleWidth
                color: Qt.alpha(Theme.subtext, 0.35)
            }
        }
    }
    // Preserves the previewMarkdownText anchor for probes and cross-block selection/link clicks.
    MouseArea {
        id: mdPicker
        objectName: "previewMarkdownText"
        property real pressX: 0
        property real pressY: 0
        property real lastX: 0
        property real lastY: 0
        property bool dragging: false
        property string hoveredLink: ""
        visible: markdown.shown
        anchors.fill: markdown
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton
        cursorShape: hoveredLink.length > 0 ? Qt.PointingHandCursor : Qt.IBeamCursor

        ListWheelScroll {
            view: markdown
            logicalPixelSteps: true
            animate: SystemTheme.animations
        }

        function extend() {
            const at = markdown.pointAt(lastX, lastY)
            if (at)
                markdown.pick(markdown.anchorBlock, markdown.anchorPos, at.block, at.pos)
        }
        onPressed: (mouse) => {
            if (mouse.source !== Qt.MouseEventNotSynthesized) { // touch flicks the view
                mouse.accepted = false
                return
            }
            body.preview.markTextInteracted()
            pressX = lastX = mouse.x
            pressY = lastY = mouse.y
            dragging = false
            const at = markdown.pointAt(mouse.x, mouse.y)
            if (at)
                markdown.setAnchor(at.block, at.pos)
        }
        onPositionChanged: (mouse) => {
            if (!pressed) {
                hoveredLink = markdown.linkUnder(mouse.x, mouse.y)
                return
            }
            lastX = mouse.x
            lastY = mouse.y
            if (!dragging && (Math.abs(mouse.x - pressX) > 3 || Math.abs(mouse.y - pressY) > 3))
                dragging = true
            if (dragging)
                extend()
        }
        onReleased: (mouse) => {
            if (!dragging) {
                const link = markdown.linkUnder(mouse.x, mouse.y)
                if (link.length > 0)
                    body.preview.openLink(link)
            }
            dragging = false
        }
        onExited: hoveredLink = ""
        onDoubleClicked: (mouse) => {
            const at = markdown.pointAt(mouse.x, mouse.y)
            const item = at ? markdown.itemAtIndex(at.block) : null
            if (item) {
                const word = item.wordAt(at.pos)
                markdown.pick(at.block, word.from, at.block, word.to)
            }
        }
        // Held beyond the top or bottom edge, the selection scrolls on.
        Timer {
            interval: 30
            repeat: true
            running: mdPicker.pressed && mdPicker.dragging && (mdPicker.lastY < 0 || mdPicker.lastY > mdPicker.height)
            onTriggered: {
                const step = Math.min(60, 4 + Math.abs(mdPicker.lastY < 0 ? mdPicker.lastY : mdPicker.lastY - mdPicker.height) / 4)
                markdown.contentY = Math.max(markdown.originY, Math.min(markdown.originY + markdown.contentHeight - markdown.height,
                                                                       markdown.contentY + (mdPicker.lastY < 0 ? -step : step)))
                mdPicker.extend()
            }
        }
    }
    ListScrollBar {
        dpr: body.dpr
        visible: markdown.shown && markdown.contentHeight > markdown.height
        flickable: markdown
        anchors.right: parent.right
        anchors.rightMargin: body.resizeMargin
        anchors.top: markdown.top
        anchors.bottom: markdown.bottom
    }

    // Keep the archive model alive underneath so Back preserves the
    // expanded branches and scroll position. Reuse the normal text/PDF panes.
    Item {
        id: archiveDocumentBar
        objectName: "previewArchiveDocumentBar"
        visible: body.preview.archiveDocument.length > 0
        width: parent.width
        height: visible ? Math.max(40, documentBack.implicitHeight + 8) : 0
        FlatButton {
            id: documentBack
            objectName: "previewArchiveDocumentBack"
            anchors.left: parent.left
            anchors.leftMargin: 6
            anchors.verticalCenter: parent.verticalCenter
            dpr: body.dpr
            height: 32
            flat: true
            keyboardActivation: false
            glyph: "ph:arrow-left"
            text: qsTr("返回清单")
            onClicked: body.preview.closeArchiveDocument()
        }
        Text {
            objectName: "previewArchiveDocumentName"
            anchors.left: documentBack.right
            anchors.right: parent.right
            anchors.leftMargin: 10
            anchors.rightMargin: body.padding
            anchors.verticalCenter: parent.verticalCenter
            text: body.preview.archiveDocument
            textFormat: Text.PlainText
            elide: Text.ElideMiddle
            font.pixelSize: Theme.uiBody
            color: Theme.text
            font.contextFontMerging: true
        }
        Hook {
            anchors.bottom: parent.bottom
            width: parent.width
            height: Theme.edge(body.dpr)
            part: Theme.separator
            dpr: body.dpr
        }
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
            Row {
                id: folderPictures
                objectName: "folderPictures"
                width: parent.width
                spacing: 6
                readonly property int side: Math.max(1, Math.min(96, Math.floor((width - (samples.count - 1) * spacing)
                    / Math.max(1, samples.count)), Math.floor(archive.height / 4)))
                Repeater {
                    id: samples
                    model: archive.shown ? body.preview.folderThumbnails : []
                    delegate: Image {
                        required property string modelData
                        width: folderPictures.side
                        height: width
                        source: modelData
                        sourceSize: Qt.size(96, 96)
                        fillMode: Image.PreserveAspectFit
                        asynchronous: true
                        visible: status === Image.Ready && implicitWidth > 0
                    }
                }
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
            visible: !archivePicture.shown // kept as it was underneath: back from a picture, the list is where it was left
            clip: true
            model: body.preview.archiveRows
            boundsBehavior: Flickable.StopAtBounds
            reuseItems: true

            ListWheelScroll {
                view: archiveList
                lineHeight: archive.rowHeight
                snapRows: true
                animate: SystemTheme.animations
            }

            Connections {
                target: body.preview
                function onScrollRequested(action) {
                    if (archive.shown)
                        body.scrollList(archiveList, action, archive.rowHeight * 3)
                }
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
                required property int picture
                required property int document
                readonly property real indent: body.padding + Math.min(row.depth, 12) * 16
                readonly property bool clickable: row.folder || row.picture >= 0 || row.document >= 0
                function activateRow() {
                    if (row.folder)
                        body.preview.toggleArchiveFolder(row.index)
                    else if (row.picture >= 0)
                        body.preview.openArchivePicture(row.picture)
                    else if (row.document >= 0)
                        body.preview.openArchiveDocument(row.document)
                }
                Accessible.role: clickable ? Accessible.Button : Accessible.StaticText
                Accessible.name: row.name
                Accessible.onPressAction: activateRow()

                width: archiveList.width
                height: archive.rowHeight

                Rectangle { // Folders and previewable files respond to the pointer.
                    anchors.fill: parent
                    anchors.leftMargin: 6
                    anchors.rightMargin: 6
                    radius: Theme.smallControlRadius
                    color: Theme.hover
                    visible: row.clickable && pointer.hovered
                }
                HoverHandler {
                    id: pointer
                    cursorShape: row.clickable ? Qt.PointingHandCursor : Qt.ArrowCursor
                }
                TapHandler {
                    enabled: row.clickable
                    onTapped: row.activateRow()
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
                    iconName: row.folder ? (row.open ? "folder-open" : "folder") : row.picture >= 0 ? "image"
                              : row.document >= 0 ? (row.name.toLowerCase().endsWith(".pdf") ? "file-pdf" : "text-t") : "file"
                    color: row.clickable && !row.folder ? Theme.accent : Theme.subtext
                    visible: !row.more
                }
                Text {
                    id: sizeText
                    anchors.right: parent.right
                    anchors.rightMargin: archiveScroll.visible ? Math.max(body.padding, body.resizeMargin + archiveScroll.width + 4) : body.padding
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
            id: archiveScroll
            dpr: body.dpr
            visible: archive.shown && !archivePicture.shown && archiveList.contentHeight > archiveList.height
            flickable: archiveList
            anchors.right: parent.right
            anchors.rightMargin: body.resizeMargin
            anchors.top: archiveList.top
            anchors.bottom: archiveList.bottom
        }

        // A picture of the archive, where its list was (官网 66d5f578): a bar
        // to go back with its name and which of how many it is, the one
        // before and after at its sides. A click on it goes back to the list.
        Item {
            id: archivePicture
            objectName: "previewArchivePicture"
            readonly property bool shown: archive.shown && body.preview.archivePicture >= 0
            readonly property bool loading: shown && body.preview.archivePictureUrl.length === 0 && body.preview.archivePictureNote.length === 0
            visible: shown
            anchors.top: archiveRule.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom

            Item {
                id: pictureBar
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: 6
                anchors.rightMargin: body.padding
                height: 40

                FlatButton {
                    id: backToList
                    objectName: "previewArchiveBack"
                    dpr: body.dpr
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    height: 32
                    flat: true
                    keyboardActivation: false
                    glyph: "ph:arrow-left"
                    text: qsTr("返回清单")
                    onClicked: body.preview.closeArchivePicture()
                }
                Text {
                    id: pictureCount
                    objectName: "previewArchivePictureCount"
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("第 %1 / %2 张").arg(body.preview.archivePicture + 1).arg(body.preview.archivePictureCount)
                    textFormat: Text.PlainText
                    color: Theme.faint
                    font.pixelSize: Theme.uiCaption
                    font.features: { "tnum": 1 }
                }
                Text {
                    objectName: "previewArchivePictureName"
                    anchors.left: backToList.right
                    anchors.leftMargin: 12
                    anchors.right: pictureCount.left
                    anchors.rightMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    text: body.preview.archivePictureName
                    textFormat: Text.PlainText
                    elide: Text.ElideMiddle
                    color: Theme.text
                    font.pixelSize: Theme.uiBody
                    font.contextFontMerging: true
                }
            }

            Item {
                id: pictureArea
                anchors.top: pictureBar.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.margins: 8

                TapHandler {
                    onTapped: body.preview.closeArchivePicture()
                }
                Image {
                    id: archiveImage
                    objectName: "previewArchiveImage"
                    anchors.fill: parent
                    anchors.leftMargin: 44
                    anchors.rightMargin: 44
                    source: body.preview.archivePictureUrl
                    fillMode: Image.PreserveAspectFit
                    cache: false
                    smooth: true
                    mipmap: true
                }
                Text {
                    anchors.centerIn: parent
                    width: parent.width - 2 * 48
                    visible: archivePicture.loading || body.preview.archivePictureNote.length > 0
                    text: archivePicture.loading ? qsTr("正在从压缩包里取出图片…") : body.preview.archivePictureNote
                    textFormat: Text.PlainText
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    color: Theme.faint
                    font.pixelSize: Theme.uiBody
                }
                FlatButton {
                    objectName: "previewArchivePrevious"
                    dpr: body.dpr
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    width: 36
                    height: 36
                    flat: true
                    keyboardActivation: false
                    glyph: "ph:caret-left"
                    glyphSize: 20
                    enabled: body.preview.archivePicture > 0
                    Accessible.name: qsTr("上一张")
                    onClicked: body.preview.stepArchivePicture(-1)
                }
                FlatButton {
                    objectName: "previewArchiveNext"
                    dpr: body.dpr
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    width: 36
                    height: 36
                    flat: true
                    keyboardActivation: false
                    glyph: "ph:caret-right"
                    glyphSize: 20
                    enabled: body.preview.archivePicture < body.preview.archivePictureCount - 1
                    Accessible.name: qsTr("下一张")
                    onClicked: body.preview.stepArchivePicture(1)
                }
            }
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

    // A PDF's pages.
    PdfPreview {
        id: pdf
        anchors.fill: parent
        anchors.topMargin: archiveDocumentBar.height
        preview: body.preview
        dpr: body.dpr
        resizeMargin: body.resizeMargin

        Connections {
            target: pdf.shown ? body.preview : null
            function onScrollRequested(action) {
                if (action === FilePreview.LineLeft || action === FilePreview.LineRight)
                    pdf.view.moveBy((action === FilePreview.LineLeft ? -1 : 1) * Math.max(40, Math.round(pdf.width * 0.15)), 0)
                else
                    body.scrollList(pdf.view, action, Math.max(40, Math.round(pdf.height * 0.12)))
            }
        }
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
            property real labels: 0 // the widest of them, which a narrow window's values leave room for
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
                    width: index % 2 === 0 ? implicitWidth
                         : Math.min(implicitWidth, facts.width - Math.max(120, factsTable.labels + factsTable.columnSpacing))
                    Component.onCompleted: if (index % 2 === 0) factsTable.labels = Math.max(factsTable.labels, implicitWidth)
                    // A long value (a deep folder, the note on a downloaded
                    // file) goes on over a line or two, not cut off.
                    wrapMode: index % 2 === 0 ? Text.NoWrap : Text.WrapAtWordBoundaryOrAnywhere
                    maximumLineCount: 4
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
        readonly property real buttonsRowWidth: (showDiagnostics ? diagnosticsButton.implicitWidth : 0)
            + (showRetry ? formatButton.implicitWidth : 0)
            + (showDiagnostics && showRetry ? 4 : 0)
        readonly property bool buttonsWrap: hasButtons && buttonsRowWidth > width - 16
        readonly property real inlineRoom: hasButtons
            ? width - body.padding - 12 - buttonsRowWidth - 8
            : width - 2 * body.padding
        readonly property bool stacked: hasButtons && (buttonsWrap || (reasonMetrics.width > inlineRoom && inlineRoom < 280))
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
                : body.preview.plainNote.length > 0 ? body.preview.plainNote
                : qsTr("电脑上没有它的预览程序，不能按原样显示（Word、Excel、PowerPoint 文件要装 Microsoft Office 或较新的 WPS Office）")
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: Theme.subtext
            font.pixelSize: Theme.uiCaption
        }
        Flow {
            id: whyButtons
            visible: why.hasButtons
            width: why.buttonsWrap ? Math.max(0, why.width - 16) : why.buttonsRowWidth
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
