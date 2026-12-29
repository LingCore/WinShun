pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// The words read from a capture or a pin (识别文字, CaptureOcr): beside the
// picture, one window used again each time. The text can be selected and
// edited before it goes anywhere: 复制全部 and 复制为表格 put it on the
// clipboard (into the history) and close the window (GitHub #852), 用它搜索
// takes the selection, else all of it, as one line into the launcher's search
// box, 网页搜索 into the default web search. 翻译 (GitHub #191) puts their
// translation under them, the window taller by that part: the translate
// plugin's, asked through Win顺; its ✕ closes that part again. All of these
// stand in one bar over the words, by which the window is dragged; the window
// is as high as its words, three lines at least. Esc or ✕ closes the window;
// so does Ctrl+C with nothing selected, all the words copied (Ctrl+Enter: the
// selection, else all). Copying a selection or the translation keeps it open.
//
// Words read from a picture have it at their left, or over them when it is
// wide and would be small there (GitHub #779): the way that shows it larger
// (原图对照, the header's button puts it away; kept for next time). Fitted,
// Ctrl+wheel or its percentage makes it larger. The two go together (CaptureOcr, OcrTextMap):
// what is selected in the words is marked on the picture, and a drag over
// the picture's words selects them at the right, as in a text: a double
// click a word, Shift+click up to there. Ctrl+C then copies the selection.
Window {
    id: window

    required property CaptureOcr ocr
    required property WindowFrame frame

    readonly property int padding: 16
    readonly property real dpr: Screen.devicePixelRatio

    function onPixel(v) { return Math.round(v * dpr) / dpr }

    // The picture beside the words: wanted (the header's button, kept by the
    // application), and there is one.
    property bool pictureWanted: true
    readonly property bool pictureShown: pictureWanted && ocr.pictureSize.width > 0 && ocr.pictureSize.height > 0
    // Its own size here: one of its pixels on one of the screen's.
    readonly property size natural: Qt.size(ocr.pictureSize.width / dpr, ocr.pictureSize.height / dpr)
    readonly property int pictureMargin: 12
    // Its part of the window: as wide and as high as the picture where that
    // is neither cramped nor a window too large to stand beside a capture.
    readonly property size roomBeside: Qt.size(520, 516 - 2 * pictureMargin)
    readonly property size roomOver: Qt.size(Math.min(936, Math.max(400, Screen.width - 64)), Math.min(320, Screen.height * 0.4))
    function fitted(room: size): real {
        return Math.min(1, room.width / Math.max(1, natural.width), room.height / Math.max(1, natural.height))
    }
    // Over the words only where that shows it clearly larger, as with a line
    // or a few across the screen; else beside them, where more of both is in
    // sight (a whole screen's picture is small either way).
    readonly property bool stacked: pictureShown && fitted(roomOver) > 1.3 * fitted(roomBeside)
    readonly property int pictureWidth: !pictureShown ? 0
        : stacked ? Math.ceil(natural.width * fitted(roomOver)) + 2 * pictureMargin
        : Math.round(Math.max(240, Math.min(roomBeside.width, natural.width))) + 2 * pictureMargin
    readonly property int pictureHeight: !pictureShown ? 0
        : stacked ? Math.ceil(natural.height * fitted(roomOver)) + 2 * pictureMargin
        : Math.min(roomBeside.height, Math.round(natural.height)) + 2 * pictureMargin
    // Where the picture's corner is in the window when it is over the words in
    // its own size: the window can then stand so that it does not move from
    // where it was on the screen (CaptureApp::placeOcr). Else (-1, -1).
    readonly property point pictureCorner: stacked && view.scale > 0.9999 && view.zoom === 0
        ? Qt.point(view.x + picture.x, header.height + view.y + picture.y) : Qt.point(-1, -1)
    // As high as its words (three lines at least, then they scroll), or as the picture beside them.
    readonly property int wordsMargin: 12
    readonly property int wordsMost: !pictureShown ? 436 : !stacked ? 516
        : Math.max(84, Math.min(280, Screen.height * 0.9 - header.height - pictureHeight - (ocr.translationShown ? translationHeight : 0)))
    readonly property int wordsHeight: flick.visible
        ? Math.max(84, Math.min(wordsMost, Math.ceil(words.contentHeight) + 2 * wordsMargin))
        : window.ocr.needsPackage ? 132 : 84
    readonly property int plainHeight: header.height + (stacked ? pictureHeight + wordsHeight + unsure.height
                                                                 : Math.max(wordsHeight + unsure.height, pictureHeight))
    // The bar's buttons in a row (wider in English), and no narrower than a line of words reads well.
    readonly property int wordsWidth: Math.max(400, actions.x + actions.width + 16 + tools.width + 8)
    // What is selected in the words, on the picture: its pixels, a box a line's part.
    property var marks: []

    function refreshMarks() {
        marks = pictureShown && words.selectionEnd > words.selectionStart
            ? ocr.selectionBoxes(words.selectionStart, words.selectionEnd) : []
        if (marks.length > 0 && !pick.pressed)
            view.show(marks[0])
    }
    onPictureShownChanged: {
        view.zoom = 0
        refreshMarks()
    }

    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint
    color: Theme.backdrop && SystemTheme.materials ? "transparent" : Theme.background
    title: qsTr("识别结果") // Qt adds " - Win顺"
    width: stacked ? Math.max(wordsWidth, pictureWidth) : wordsWidth + pictureWidth
    height: ocr.translationShown ? plainHeight + translationHeight : plainHeight
    onVisibleChanged: {
        if (!visible) {
            headerTip.dismiss()
            autoCopiedTimer.stop()
            autoCopiedShown = false
        }
    }

    readonly property int translationHeight: 200
    property bool linesMerged: false
    property string textBeforeMerge: ""
    property bool copiedShown: false
    property bool autoCopiedShown: false
    readonly property bool canMergeLines: words.text.indexOf("\n") >= 0
                                          && window.ocr.mergeLines(words.text) !== words.text
    readonly property string activeText: words.selectedText.length > 0 ? words.selectedText : words.text
    readonly property string activeUrl: !window.ocr.busy && window.ocr.link.length === 0
                                        ? window.ocr.webAddress(activeText) : ""

    function flashCopied() {
        copiedShown = true
        copiedTimer.restart()
    }

    function copyAndClose() {
        if (window.ocr.busy)
            return
        if (translation.activeFocus && translation.selectedText.length > 0) {
            window.ocr.copyAll(translation.selectedText)
            window.ocr.close()
            return
        }
        const chosen = words.selectedText.length > 0 ? words.selectedText : words.text
        if (chosen.length === 0)
            return
        window.ocr.copyAll(chosen)
        window.ocr.close()
    }

    // Ctrl+C with nothing selected, which would copy nothing: all the words
    // (all of the translation with the keyboard there), and the window
    // closes. A selection is the field's own to copy, the window staying.
    // True when the key was taken.
    function copyKey(event) {
        if (event.key !== Qt.Key_C || (event.modifiers & ~Qt.KeypadModifier) !== Qt.ControlModifier || window.ocr.busy)
            return false
        const field = translation.activeFocus ? translation : words
        if (field.selectedText.length > 0 || field.text.length === 0)
            return false
        window.ocr.copyAll(field.text)
        window.ocr.close()
        return true
    }

    function toggleMergeLines() {
        if (linesMerged) {
            words.text = textBeforeMerge
            linesMerged = false
        } else {
            const merged = window.ocr.mergeLines(words.text)
            if (merged === words.text)
                return
            textBeforeMerge = words.text
            words.text = merged
            linesMerged = true
        }
        words.cursorPosition = 0
        words.forceActiveFocus()
    }

    Timer {
        id: copiedTimer
        interval: 1500
        onTriggered: window.copiedShown = false
    }
    Timer {
        id: autoCopiedTimer
        interval: 2000
        onTriggered: window.autoCopiedShown = false
    }

    // 复制 beside what is selected in a text (the words, their translation):
    // Ctrl+C does the same, which few find. It comes once the selection has
    // rested a moment, just past the cursor: under its line after a drag
    // down, over it after a drag up, the other way where that has no room.
    // It stands beside the view, not in it, so that in a window of three
    // lines it can reach into the margin round the text (`room`) and leave
    // what is selected in sight; it scrolls with the text and goes with the
    // selection; the keyboard stays in the text.
    component SelectionCopy: FlatButton {
        id: chip

        required property TextEdit edit
        required property Flickable scroller
        required property CaptureOcr ocr
        property real room: 0 // how far past the view's top and bottom it may stand
        property bool rested: false
        property bool copied: false
        property point spot: Qt.point(0, 0) // where it stands, in the text
        readonly property int gap: 4

        function snapped(v) { return Math.round(v * dpr) / dpr }
        // The chip can span two or more lines. Only use the blank space
        // beside them when it clears every line it would touch.
        function besideLines(y: real): real {
            if (edit.effectiveHorizontalAlignment !== TextEdit.AlignLeft)
                return -1
            let x = 0
            const stop = Math.min(y + height, edit.contentHeight)
            let row = Math.max(0, y)
            while (row < stop) {
                const pos = edit.positionAt(edit.width - 1, row + 0.5)
                if (pos < 0)
                    return -1
                const end = edit.positionToRectangle(pos)
                if (end.y > row + 0.5 || end.y + end.height <= row)
                    return -1 // a soft wrap can put the caret on the next line
                x = Math.max(x, end.x + end.width + gap)
                row = end.y + end.height
            }
            return x + width <= edit.width ? x : -1
        }
        function place() {
            const cursor = edit.cursorRectangle
            const under = cursor.y + cursor.height + gap
            const over = cursor.y - height - gap
            const top = chip.scroller.contentY - room
            const bottom = chip.scroller.contentY + chip.scroller.height + room - height
            const forward = edit.cursorPosition >= edit.selectionEnd
            let to = forward ? under : over
            if ((forward ? to > bottom : to < top) && cursor.y + cursor.height >= top && cursor.y <= bottom + height) {
                const y = Math.max(top, Math.min(forward ? cursor.y : cursor.y + cursor.height - height, bottom))
                const x = besideLines(y)
                if (x >= 0) {
                    spot = Qt.point(x, y)
                    return
                }
            }
            if (to > bottom)
                to = over
            if (to < top)
                to = under
            spot = Qt.point(Math.max(0, Math.min(cursor.x - width / 2, edit.width - width)), Math.max(top, Math.min(to, bottom)))
        }
        function selectionMoved() {
            rested = false
            copied = false
            copiedBack.stop()
            if (edit.selectedText.length > 0)
                rest.restart()
            else
                rest.stop()
        }

        x: snapped(chip.scroller.x + spot.x)
        y: snapped(chip.scroller.y + spot.y - chip.scroller.contentY)
        height: 28
        fontSize: Theme.uiCaption
        glyphSize: 14
        highlighted: true
        keyboardActivation: false
        // Scrolled out of sight with its line: gone until the selection is in sight again.
        visible: rested && edit.selectedText.length > 0 && !ocr.busy && chip.scroller.visible
            && y >= chip.scroller.y - room - 0.5 && y + height <= chip.scroller.y + chip.scroller.height + room + 0.5
        glyph: copied ? "ph:check" : "ph:copy"
        text: copied ? qsTr("已复制") : qsTr("复制")
        Accessible.role: Accessible.Button
        Accessible.name: qsTr("复制选中的文字")
        onClicked: {
            ocr.copyAll(edit.selectedText)
            copied = true
            copiedBack.restart()
        }
        onWidthChanged: if (rested) place() // 已复制 is wider: still inside the text

        Connections {
            target: chip.edit
            function onSelectionStartChanged() { chip.selectionMoved() }
            function onSelectionEndChanged() { chip.selectionMoved() }
            function onCursorPositionChanged() { chip.selectionMoved() } // the same words, from their other end
        }
        Timer {
            id: rest
            interval: 300
            onTriggered: {
                chip.place()
                chip.rested = true
            }
        }
        Timer {
            id: copiedBack
            interval: 1500
            onTriggered: chip.copied = false
        }
    }

    // A new picture: its text replaces whatever was edited before.
    Connections {
        target: window.ocr
        function onChanged() {
            window.linesMerged = false
            window.textBeforeMerge = ""
            window.copiedShown = false
            window.autoCopiedShown = false
            copiedTimer.stop()
            autoCopiedTimer.stop()
            if (!window.ocr.busy) {
                words.text = window.ocr.text
                // 默认合并换行 (the settings): the words read arrive joined, 合并换行 lit, a click on it the lines as read.
                if (window.ocr.mergeLinesByDefault && window.ocr.title.length === 0 && window.ocr.link.length === 0) {
                    const merged = window.ocr.mergeLines(words.text)
                    if (merged !== words.text) {
                        window.textBeforeMerge = words.text
                        words.text = merged
                        window.linesMerged = true
                    }
                }
                if (window.ocr.autoCopied) {
                    window.autoCopiedShown = true
                    autoCopiedTimer.restart()
                }
                words.cursorPosition = 0
                words.forceActiveFocus()
            } else {
                words.text = ""
            }
            view.zoom = 0
            window.refreshMarks()
        }
    }

    Item {
        anchors.fill: parent
        focus: true
        Keys.onEscapePressed: window.ocr.close()
        Keys.onPressed: (event) => {
            if ((event.modifiers & Qt.ControlModifier)
                && (event.key === Qt.Key_Return || event.key === Qt.Key_Enter)) {
                window.copyAndClose()
                event.accepted = true
            } else if (window.copyKey(event)) {
                event.accepted = true
            }
        }
    }

    // ---- the bar: what to do with the words, the picture, close (the window is dragged by it) ----

    Item {
        id: header
        width: parent.width
        height: [44, 48, 52][Theme.step]
        Component.onCompleted: window.frame.addDragArea(header)

        Row {
            id: actions
            x: window.wordsMargin // the first button's edge over the words' first letter
            anchors.verticalCenter: parent.verticalCenter
            spacing: 6

            Text { // only what is not read from a picture's words says what it is (二维码)
                anchors.verticalCenter: parent.verticalCenter
                visible: window.ocr.title.length > 0
                leftPadding: 8
                rightPadding: 4
                text: window.ocr.title
                color: Theme.text
                font.pixelSize: Theme.uiBody
                font.weight: Theme.fontStrong
            }
            FlatButton {
                id: copyAllButton
                dpr: window.dpr
                objectName: "copyAllWords"
                readonly property int stableWidth: Math.ceil(Math.max(copyAllLabelMetrics.advanceWidth,
                                                                      14 + contentSpacing + copyAllDoneMetrics.advanceWidth)) + 24
                width: (window.ocr.autoCopy || window.autoCopiedShown) ? Math.max(implicitWidth, stableWidth) : implicitWidth
                highlighted: window.ocr.link.length === 0
                glyph: window.autoCopiedShown ? "ph:check" : ""
                glyphSize: 14
                text: window.autoCopiedShown ? qsTr("已复制") : qsTr("复制全部")
                enabled: !window.ocr.busy && words.text.length > 0
                onClicked: {
                    window.ocr.copyAll(words.text)
                    window.ocr.close()
                }
                Component.onCompleted: window.frame.addControl(copyAllButton)
                HoverHandler { id: copyAllHover }

                TextMetrics {
                    id: copyAllLabelMetrics
                    font.pixelSize: copyAllButton.fontSize
                    font.weight: Theme.fontStrong
                    text: qsTr("复制全部")
                }
                TextMetrics {
                    id: copyAllDoneMetrics
                    font.pixelSize: copyAllButton.fontSize
                    font.weight: Theme.fontStrong
                    text: qsTr("已复制")
                }
            }
            FlatButton { // the words read stand as a table: tab between cells, so Excel and WPS paste them into cells
                id: copyTableButton
                dpr: window.dpr
                objectName: "copyTable"
                visible: window.ocr.table.length > 0
                text: qsTr("复制为表格")
                enabled: !window.ocr.busy
                onClicked: {
                    window.ocr.copyTable()
                    window.ocr.close()
                }
                Component.onCompleted: window.frame.addControl(copyTableButton)
                HoverHandler { id: copyTableHover }
            }
            FlatButton { // a QR code that holds a web address: opened only by this click
                id: openLinkButton
                dpr: window.dpr
                visible: window.ocr.link.length > 0
                highlighted: true
                text: qsTr("打开链接")
                onClicked: window.ocr.openLink(window.ocr.link)
                Component.onCompleted: window.frame.addControl(openLinkButton)
            }
            FlatButton { // the words' (the selected ones', else all) translation, under them
                id: translateButton
                dpr: window.dpr
                objectName: "translateWords"
                visible: window.ocr.link.length === 0
                text: qsTr("翻译")
                enabled: !window.ocr.busy && !window.ocr.translating && words.text.trim().length > 0
                onClicked: window.ocr.translate(words.selectedText.length > 0 ? words.selectedText : words.text)
                Component.onCompleted: window.frame.addControl(translateButton)
            }
            FlatButton {
                id: searchButton
                dpr: window.dpr
                text: qsTr("用它搜索")
                enabled: !window.ocr.busy && words.text.trim().length > 0
                onClicked: window.ocr.search(words.selectedText.length > 0 ? words.selectedText : words.text)
                Component.onCompleted: window.frame.addControl(searchButton)
            }
            FlatButton {
                id: webButton
                objectName: "ocrWebAction"
                dpr: window.dpr
                visible: window.ocr.link.length === 0
                text: window.activeUrl.length > 0 ? qsTr("打开网址") : qsTr("网页搜索")
                enabled: !window.ocr.busy && words.text.trim().length > 0
                onClicked: window.ocr.webSearch(window.activeText)
                Component.onCompleted: window.frame.addControl(webButton)
                HoverHandler { id: webButtonHover }
            }
        }
        // The picture's and the lines' buttons and the close, at the right: as wide as what is shown of them.
        Item {
            id: tools
            anchors.right: parent.right
            height: parent.height
            width: parent.width - (languageButton.visible ? languageButton.x : mergeButton.visible ? mergeButton.x
                : scaleButton.visible ? scaleButton.x : pictureButton.visible ? pictureButton.x : closeButton.x)
        }
        FlatButton { // the picture beside the words, or the words alone
            id: pictureButton
            objectName: "ocrPictureToggle"
            dpr: window.dpr
            anchors.right: closeButton.left
            anchors.rightMargin: 4
            anchors.verticalCenter: parent.verticalCenter
            width: 28
            height: 28
            flat: !window.pictureWanted
            glyphSize: 16
            glyph: "ph:image"
            visible: window.ocr.pictureSize.width > 0
            Accessible.role: Accessible.Button
            Accessible.name: window.pictureWanted ? qsTr("收起原图") : qsTr("原图对照")
            onClicked: window.pictureWanted = !window.pictureWanted
            Component.onCompleted: window.frame.addControl(pictureButton)
            HoverHandler { id: pictureButtonHover }
        }
        // How large the picture is shown, when not as it is: a click, its own size, and back to fitted.
        FlatButton {
            id: scaleButton
            objectName: "ocrPictureScale"
            dpr: window.dpr
            anchors.right: pictureButton.left
            anchors.rightMargin: 4
            anchors.verticalCenter: parent.verticalCenter
            height: 28
            flat: true
            fontSize: Theme.uiCaption
            text: Math.round(view.scale * 100) + "%"
            visible: window.pictureShown && (view.fitScale < 0.9999 || view.zoom > 0)
            Accessible.role: Accessible.Button
            Accessible.name: view.zoom > 0 ? qsTr("缩小到整张可见") : qsTr("按原始大小显示")
            onClicked: {
                if (view.zoom > 0)
                    view.zoom = 0
                else
                    view.zoomAt(1 / view.scale, view.width / 2, view.height / 2)
            }
            Component.onCompleted: window.frame.addControl(scaleButton)
            HoverHandler { id: scaleButtonHover }
        }
        FlatButton {
            id: mergeButton
            objectName: "ocrMergeLines"
            dpr: window.dpr
            anchors.right: scaleButton.visible ? scaleButton.left : pictureButton.visible ? pictureButton.left : closeButton.left
            anchors.rightMargin: 4
            anchors.verticalCenter: parent.verticalCenter
            height: 28
            flat: !window.linesMerged
            width: 28
            glyphSize: 16
            glyph: "ph:paragraph"
            visible: !window.ocr.busy && window.ocr.link.length === 0
                     && (window.linesMerged || window.canMergeLines)
            Accessible.role: Accessible.Button
            Accessible.name: window.linesMerged ? qsTr("还原原始换行") : qsTr("合并段落内的换行")
            onClicked: window.toggleMergeLines()
            Component.onCompleted: window.frame.addControl(mergeButton)
            HoverHandler { id: mergeButtonHover }
        }
        // Words in another language read wrongly: to where its reading model
        // is picked (Win顺's settings, 识别其他语言).
        FlatButton {
            id: languageButton
            objectName: "ocrLanguage"
            dpr: window.dpr
            anchors.right: mergeButton.visible ? mergeButton.left : scaleButton.visible ? scaleButton.left
                : pictureButton.visible ? pictureButton.left : closeButton.left
            anchors.rightMargin: 4
            anchors.verticalCenter: parent.verticalCenter
            height: 28
            width: 28
            flat: window.ocr.activeLanguage.length === 0
            glyphSize: 16
            glyph: "ph:globe"
            visible: !window.ocr.busy && !window.ocr.needsPackage && window.ocr.link.length === 0
            Accessible.role: Accessible.Button
            Accessible.name: window.ocr.activeLanguage.length > 0
                ? qsTr("当前按「%1」识别（不含中文），点击切换识别语言…").arg(window.ocr.activeLanguageName)
                : qsTr("识别语言：认韩文、俄文、阿拉伯文等其他语言…")
            onClicked: window.ocr.chooseLanguage()
            Component.onCompleted: window.frame.addControl(languageButton)
            HoverHandler { id: languageButtonHover }
        }
        FlatButton {
            dpr: window.dpr
            id: closeButton
            anchors.right: parent.right
            anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            flat: true
            width: 32
            height: 32
            glyph: "" // ChromeClose
            Accessible.name: qsTr("关闭")
            onClicked: window.ocr.close()
            Component.onCompleted: window.frame.addControl(closeButton)
            HoverHandler { id: closeButtonHover }
        }
        Hook { // the style's separator
            anchors.bottom: parent.bottom
            width: parent.width
            height: Theme.edge(window.dpr)
            part: Theme.separator
            orientation: Qt.Horizontal
            dpr: window.dpr
        }
    }

    // ---- the picture the words are from ---------------------------------------------

    Item {
        id: picturePart
        objectName: "ocrPicturePart"
        y: header.height
        width: window.stacked ? window.width : window.pictureWidth
        height: window.stacked ? window.pictureHeight : window.height - header.height
        visible: window.pictureShown

        Flickable {
            id: view
            objectName: "ocrPictureView"
            // Fitted: made smaller to be seen whole, never larger than it is.
            readonly property real fitScale: Math.min(1, width / Math.max(1, window.natural.width),
                                                      height / Math.max(1, window.natural.height))
            property real zoom: 0 // 0: fitted
            readonly property real scale: zoom > 0 ? zoom : fitScale
            // The picture's pixels to this view's.
            readonly property real perPixel: picture.width / Math.max(1, window.ocr.pictureSize.width)

            function zoomAt(factor, px, py) { // px, py: in the view
                const old = scale
                const next = Math.max(fitScale, Math.min(4, old * factor))
                if (Math.abs(next - old) < 0.0001)
                    return
                const cx = (contentX + px - picture.x) / old
                const cy = (contentY + py - picture.y) / old
                zoom = Math.abs(next - fitScale) < 0.0001 ? 0 : next
                contentX = Math.max(0, Math.min(contentWidth - width, picture.x + cx * next - px))
                contentY = Math.max(0, Math.min(contentHeight - height, picture.y + cy * next - py))
            }
            // A box of the picture (its pixels) brought into sight when the
            // picture is larger than the view: to the middle, not to an edge.
            function show(box) {
                const left = picture.x + box.x * perPixel
                const top = picture.y + box.y * perPixel
                const wide = box.width * perPixel
                const high = box.height * perPixel
                if (left < contentX || left + wide > contentX + width)
                    contentX = Math.max(0, Math.min(contentWidth - width, wide > width ? left : left + (wide - width) / 2))
                if (top < contentY || top + high > contentY + height)
                    contentY = Math.max(0, Math.min(contentHeight - height, high > height ? top : top + (high - height) / 2))
            }
            readonly property bool larger: contentWidth > width + 0.5 || contentHeight > height + 0.5

            anchors.fill: parent
            anchors.margins: window.pictureMargin
            clip: true
            contentWidth: Math.max(width, picture.width)
            contentHeight: Math.max(height, picture.height)
            boundsBehavior: Flickable.StopAtBounds
            interactive: false // a drag selects words or, beside them, moves the picture

            CaptureImage {
                id: picture
                objectName: "ocrPicture"
                // On whole device pixels: at its own size, each of its pixels on one of the screen's.
                x: window.onPixel(Math.max(0, (view.contentWidth - width) / 2))
                y: window.onPixel(Math.max(0, (view.contentHeight - height) / 2))
                width: window.onPixel(window.natural.width * view.scale)
                height: window.onPixel(window.natural.height * view.scale)
                image: window.ocr.picture
                resized: true

                Repeater { // what is selected in the words
                    model: window.marks
                    Rectangle {
                        required property rect modelData
                        objectName: "ocrPictureMark"
                        x: modelData.x * view.perPixel
                        y: modelData.y * view.perPixel
                        width: modelData.width * view.perPixel
                        height: modelData.height * view.perPixel
                        color: Theme.accentFill
                        opacity: 0.35
                    }
                }

                MouseArea {
                    id: pick
                    objectName: "ocrPicturePick"
                    property int anchor: -1 // where the selection started, in the words
                    property bool onWords: false
                    // A drag beside the words moves a picture larger than its part.
                    property bool moving: false
                    property point movedFrom
                    property point contentFrom
                    function inPart(mouse) { return pick.mapToItem(picturePart, mouse.x, mouse.y) }

                    function pixel(mouse) { return Qt.point(mouse.x / view.perPixel, mouse.y / view.perPixel) }
                    function selectTo(mouse) {
                        const to = window.ocr.positionAt(pixel(mouse))
                        if (anchor < 0 || to < 0)
                            return
                        if (to === anchor) {
                            words.deselect()
                            words.cursorPosition = to
                        } else {
                            words.select(anchor, to)
                        }
                    }

                    anchors.fill: parent
                    enabled: window.ocr.placed && !window.ocr.busy
                    hoverEnabled: true
                    acceptedButtons: Qt.LeftButton
                    cursorShape: moving ? Qt.ClosedHandCursor : onWords ? Qt.IBeamCursor
                        : view.larger ? Qt.OpenHandCursor : Qt.ArrowCursor
                    onPositionChanged: (mouse) => {
                        if (moving) {
                            const now = inPart(mouse)
                            view.contentX = Math.max(0, Math.min(view.contentWidth - view.width, contentFrom.x - (now.x - movedFrom.x)))
                            view.contentY = Math.max(0, Math.min(view.contentHeight - view.height, contentFrom.y - (now.y - movedFrom.y)))
                        } else if (pressed) {
                            selectTo(mouse)
                        } else {
                            onWords = window.ocr.wordsAt(pixel(mouse), 3 / view.perPixel)
                        }
                    }
                    onExited: onWords = false
                    onReleased: moving = false
                    onCanceled: moving = false
                    onPressed: (mouse) => {
                        words.forceActiveFocus() // Ctrl+C, the arrows: the words' own
                        onWords = window.ocr.wordsAt(pixel(mouse), 3 / view.perPixel)
                        if (view.larger && !onWords && !(mouse.modifiers & Qt.ShiftModifier)) {
                            moving = true
                            movedFrom = inPart(mouse)
                            contentFrom = Qt.point(view.contentX, view.contentY)
                            anchor = -1
                            return
                        }
                        const at = window.ocr.positionAt(pixel(mouse))
                        if ((mouse.modifiers & Qt.ShiftModifier) && at >= 0) {
                            // Up to here from where the selection started.
                            anchor = words.selectionStart === words.selectionEnd ? words.cursorPosition
                                : words.cursorPosition === words.selectionStart ? words.selectionEnd : words.selectionStart
                        } else {
                            anchor = at
                        }
                        selectTo(mouse)
                    }
                    onDoubleClicked: (mouse) => {
                        const at = window.ocr.positionAt(pixel(mouse))
                        if (at < 0 || !window.ocr.wordsAt(pixel(mouse), 3 / view.perPixel))
                            return
                        words.cursorPosition = at
                        words.selectWord()
                        anchor = -1 // the release leaves the word selected
                    }
                }
            }

            // Ctrl+wheel: larger and smaller about the pointer. The wheel
            // alone moves a picture larger than its part up and down, with Shift sideways.
            WheelHandler {
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                acceptedModifiers: Qt.KeyboardModifierMask
                onWheel: (event) => {
                    if (event.modifiers & Qt.ControlModifier) {
                        const steps = event.angleDelta.y / 120
                        if (steps !== 0)
                            view.zoomAt(Math.pow(1.2, steps), event.x, event.y)
                        return
                    }
                    const sideways = (event.modifiers & Qt.ShiftModifier) !== 0
                    const dx = sideways ? event.angleDelta.y + event.angleDelta.x : event.angleDelta.x
                    const dy = sideways ? 0 : event.angleDelta.y
                    view.contentX = Math.max(0, Math.min(view.contentWidth - view.width, view.contentX - dx * 0.5))
                    view.contentY = Math.max(0, Math.min(view.contentHeight - view.height, view.contentY - dy * 0.5))
                }
            }
        }

        ListScrollBar {
            dpr: window.dpr
            flickable: view
            anchors.right: parent.right
            anchors.top: view.top
            anchors.bottom: view.bottom
        }

        Hook { // the style's separator, between the picture and its words
            readonly property real edge: Theme.edge(window.dpr)
            x: window.stacked ? 0 : parent.width - edge
            y: window.stacked ? parent.height - edge : 0
            width: window.stacked ? parent.width : edge
            height: window.stacked ? edge : parent.height
            part: Theme.separator
            orientation: window.stacked ? Qt.Horizontal : Qt.Vertical
            dpr: window.dpr
        }
    }

    // ---- the text ---------------------------------------------------------------------

    Item {
        id: field
        anchors.top: header.bottom
        anchors.topMargin: window.stacked ? window.pictureHeight : 0
        anchors.left: parent.left
        anchors.leftMargin: window.stacked ? 0 : window.pictureWidth
        anchors.right: parent.right
        anchors.bottom: unsure.top

        // No field drawn round them: the window is the words, under its bar.
        Flickable {
            id: flick
            anchors.fill: parent
            anchors.margins: window.wordsMargin
            anchors.rightMargin: window.padding // room for the scroll bar
            clip: true
            contentWidth: width
            contentHeight: words.height
            boundsBehavior: Flickable.StopAtBounds
            visible: !window.ocr.busy && window.ocr.message.length === 0

            function ensureVisible(r) {
                if (contentY >= r.y)
                    contentY = r.y
                else if (contentY + height <= r.y + r.height)
                    contentY = r.y + r.height - height
            }

            TextEdit {
                id: words
                objectName: "ocrWords"
                width: flick.width
                height: Math.max(contentHeight, flick.height) // a click below short text still lands in it
                textFormat: TextEdit.PlainText
                wrapMode: TextEdit.Wrap
                selectByMouse: true
                persistentSelection: true
                color: Theme.text
                selectionColor: Theme.textSelection
                selectedTextColor: Theme.text
                font.pixelSize: Theme.uiBody
                onCursorRectangleChanged: flick.ensureVisible(cursorRectangle)
                // The words keep their places in the picture while they are edited.
                onTextChanged: {
                    if (window.autoCopiedShown) {
                        window.autoCopiedShown = false
                        autoCopiedTimer.stop()
                    }
                    window.ocr.wordsEdited(text)
                    window.refreshMarks()
                }
                onSelectionStartChanged: window.refreshMarks()
                onSelectionEndChanged: window.refreshMarks()
                Keys.onEscapePressed: (event) => {
                    if (words.inputMethodComposing) // Esc while composing belongs to the input method
                        event.accepted = false
                    else
                        window.ocr.close()
                }
                Keys.onPressed: (event) => {
                    if (words.inputMethodComposing)
                        return
                    if ((event.modifiers & Qt.ControlModifier)
                        && (event.key === Qt.Key_Return || event.key === Qt.Key_Enter)) {
                        window.copyAndClose()
                        event.accepted = true
                    } else if (window.copyKey(event)) {
                        event.accepted = true
                    }
                }
            }
        }
        SelectionCopy {
            objectName: "copySelectedWords"
            dpr: window.dpr
            ocr: window.ocr
            edit: words
            scroller: flick
            room: window.wordsMargin - 2
        }

        ListScrollBar {
            dpr: window.dpr
            flickable: flick
            visible: flick.visible && flick.contentHeight > flick.height
            anchors.right: parent.right
            anchors.rightMargin: 2
            anchors.top: flick.top
            anchors.bottom: flick.bottom
        }

        Column { // reading, or the next action when the component is missing
            anchors.centerIn: parent
            width: parent.width - 32
            visible: !flick.visible
            spacing: 12
            Text {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                text: window.ocr.busy ? qsTr("正在识别…") : window.ocr.message
                color: Theme.subtext
                font.pixelSize: Theme.uiBody
            }
            FlatButton {
                dpr: window.dpr
                objectName: "setupEnhancedOcr"
                anchors.horizontalCenter: parent.horizontalCenter
                visible: window.ocr.needsPackage
                text: qsTr("安装增强文字识别…")
                onClicked: window.ocr.setupRecognition()
            }
        }
    }

    // ---- the words may be wrong: another language's, and where to choose it ----------------

    Item {
        id: unsure
        objectName: "ocrUnsure"
        anchors.left: field.left
        anchors.leftMargin: window.wordsMargin
        anchors.right: field.right
        anchors.rightMargin: window.wordsMargin
        anchors.bottom: translated.top
        readonly property bool otherLanguage: window.ocr.activeLanguage.length > 0
        visible: !window.ocr.busy && !window.ocr.needsPackage && window.ocr.link.length === 0
                 && (window.ocr.unsure || otherLanguage)
        height: visible ? Math.max(unsureText.implicitHeight, unsureButton.height) + 12 : 0

        Glyph {
            id: unsureMark
            y: window.onPixel(unsureButton.y + (unsureButton.height - height) / 2)
            glyph: String.fromCharCode(0xE7BA) // Warning
            size: 16
            color: Theme.caution
        }
        Text {
            id: unsureText
            anchors.left: unsureMark.right
            anchors.leftMargin: 8
            anchors.right: unsureButton.left
            anchors.rightMargin: 8
            anchors.verticalCenter: unsureButton.verticalCenter
            wrapMode: Text.Wrap
            text: unsure.otherLanguage
                ? qsTr("当前按「%1」识别，中文、日文认不出").arg(window.ocr.activeLanguageName)
                : qsTr("认得不太准，可能是日文等别的语言，也可能是图太糊")
            color: Theme.subtext
            font.pixelSize: Theme.uiCaption
        }
        FlatButton {
            id: unsureButton
            objectName: "ocrUnsureLanguage"
            dpr: window.dpr
            anchors.right: parent.right
            y: window.onPixel((parent.height - 12 - height) / 2)
            height: 28
            fontSize: Theme.uiCaption
            text: unsure.otherLanguage ? qsTr("换回中英文") : qsTr("换识别语言…")
            onClicked: unsure.otherLanguage ? window.ocr.restoreDefaultLanguage() : window.ocr.chooseLanguage()
        }
    }

    // ---- the translation, when asked for ----------------------------------------------

    Item {
        id: translated
        objectName: "ocrTranslation"
        anchors.left: field.left
        anchors.leftMargin: window.wordsMargin
        anchors.right: field.right
        anchors.rightMargin: window.padding
        anchors.bottom: parent.bottom
        anchors.bottomMargin: window.ocr.translationShown ? window.wordsMargin : 0
        height: window.ocr.translationShown ? window.translationHeight - window.wordsMargin : 0
        visible: window.ocr.translationShown

        Hook { // the style's separator, between the words and their translation
            x: -window.wordsMargin
            width: parent.width + window.wordsMargin + window.padding
            height: Theme.edge(window.dpr)
            part: Theme.separator
            orientation: Qt.Horizontal
            dpr: window.dpr
        }

        Item { // what the part below is, and its copy
            id: translatedCaption
            width: parent.width
            height: 36

            Text {
                anchors.verticalCenter: parent.verticalCenter
                anchors.verticalCenterOffset: 2
                text: qsTr("译文")
                color: Theme.subtext
                font.pixelSize: Theme.uiCaption
            }
            FlatButton {
                id: copyTranslationButton
                dpr: window.dpr
                objectName: "copyTranslation"
                anchors.right: closeTranslation.left
                anchors.rightMargin: 2
                anchors.verticalCenter: parent.verticalCenter
                anchors.verticalCenterOffset: 2
                flat: true
                width: 28
                height: 28
                glyph: window.copiedShown ? "ph:check" : "\uE8C8" // Copy
                visible: window.ocr.translation.length > 0
                Accessible.name: qsTr("复制译文")
                onClicked: {
                    window.ocr.copyAll(translation.selectedText.length > 0 ? translation.selectedText : translation.text)
                    window.flashCopied()
                }
                HoverHandler { id: copyTranslationHover }
            }
            FlatButton { // the part closed again: the window is the words' alone, as before 翻译
                id: closeTranslation
                dpr: window.dpr
                objectName: "closeTranslation"
                anchors.right: parent.right
                anchors.rightMargin: -6 // its ✕ under the window's own
                anchors.verticalCenter: parent.verticalCenter
                anchors.verticalCenterOffset: 2
                flat: true
                width: 28
                height: 28
                glyph: "ph:x"
                glyphSize: 14
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("收起译文")
                onClicked: {
                    window.ocr.closeTranslation()
                    words.forceActiveFocus()
                }
            }
        }

        Item {
            anchors.top: translatedCaption.bottom
            anchors.bottom: parent.bottom
            width: parent.width

            Flickable { // as the words over it: no field drawn round it
                id: translatedFlick
                anchors.fill: parent
                clip: true
                contentWidth: width
                contentHeight: translation.height
                boundsBehavior: Flickable.StopAtBounds
                visible: window.ocr.translation.length > 0

                TextEdit { // read, selected, copied; not edited
                    id: translation
                    objectName: "ocrTranslationText"
                    width: translatedFlick.width
                    height: Math.max(contentHeight, translatedFlick.height)
                    textFormat: TextEdit.PlainText
                    wrapMode: TextEdit.Wrap
                    readOnly: true
                    selectByMouse: true
                    persistentSelection: true
                    text: window.ocr.translation
                    color: Theme.text
                    selectionColor: Theme.textSelection
                    selectedTextColor: Theme.text
                    font.pixelSize: Theme.uiBody
                    Keys.onEscapePressed: window.ocr.close()
                    Keys.onPressed: (event) => {
                        if ((event.modifiers & Qt.ControlModifier)
                            && (event.key === Qt.Key_Return || event.key === Qt.Key_Enter)) {
                            window.copyAndClose()
                            event.accepted = true
                        } else if (window.copyKey(event)) {
                            event.accepted = true
                        }
                    }
                }
            }
            SelectionCopy {
                objectName: "copySelectedTranslation"
                dpr: window.dpr
                ocr: window.ocr
                edit: translation
                scroller: translatedFlick
                room: window.wordsMargin - 2
            }

            ListScrollBar {
                dpr: window.dpr
                flickable: translatedFlick
                visible: translatedFlick.visible && translatedFlick.contentHeight > translatedFlick.height
                anchors.right: parent.right
                anchors.rightMargin: 2 - window.padding
                anchors.top: translatedFlick.top
                anchors.bottom: translatedFlick.bottom
            }

            Column { // under way, or what is in the way of one and the way past it
                anchors.centerIn: parent
                width: parent.width - 32
                visible: !translatedFlick.visible
                spacing: 12
                Text {
                    objectName: "ocrTranslationNote"
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    text: window.ocr.translating ? qsTr("正在翻译…") : window.ocr.translationNote
                    color: Theme.subtext
                    font.pixelSize: Theme.uiBody
                }
                FlatButton {
                    dpr: window.dpr
                    objectName: "setupTranslation"
                    anchors.horizontalCenter: parent.horizontalCenter
                    visible: !window.ocr.translating && window.ocr.translationNeeds.length > 0
                    text: window.ocr.translationNeeds === "plugin" ? qsTr("安装翻译插件…")
                        : window.ocr.translationNeeds === "on" ? qsTr("打开翻译插件…") : qsTr("设置翻译服务…")
                    onClicked: window.ocr.setupTranslation()
                }
            }
        }
    }

    HoverTip {
        id: headerTip
        dpr: window.dpr
        target: copyAllHover.hovered ? copyAllButton
            : copyTableHover.hovered ? copyTableButton
            : webButtonHover.hovered && window.activeUrl.length > 0 ? webButton
            : copyTranslationHover.hovered ? copyTranslationButton
            : pictureButtonHover.hovered ? pictureButton
            : scaleButtonHover.hovered ? scaleButton
            : mergeButtonHover.hovered ? mergeButton
            : languageButtonHover.hovered ? languageButton
            : closeButtonHover.hovered ? closeButton : null
        text: copyAllHover.hovered
            ? (window.autoCopiedShown ? qsTr("已自动复制到剪贴板；点击可再次复制并关闭") : qsTr("复制全部文字并关闭"))
            : copyTableHover.hovered ? qsTr("复制为表格并关闭，可粘进 Excel / WPS")
            : webButtonHover.hovered && window.activeUrl.length > 0 ? window.activeUrl
            : copyTranslationHover.hovered ? copyTranslationButton.Accessible.name
            : pictureButtonHover.hovered ? pictureButton.Accessible.name
            : languageButtonHover.hovered ? languageButton.Accessible.name
            : mergeButtonHover.hovered ? mergeButton.Accessible.name
            : scaleButtonHover.hovered ? scaleButton.Accessible.name + qsTr("（Ctrl+滚轮缩放）")
            : closeButtonHover.hovered ? closeButton.Accessible.name : ""
        shortcut: copyAllHover.hovered ? "Ctrl+Enter"
            : closeButtonHover.hovered ? "Esc" : ""
    }

    WindowEdge {
        id: windowEdge
        fill: Theme.background
    }
}
