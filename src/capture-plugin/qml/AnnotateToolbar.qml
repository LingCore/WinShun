pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// The capture toolbar. In the capture
// overlay it is two cards, each as wide as its buttons, their edges together
// at the end the pointer is at (atEnd: the right ones; else the left ones):
// the common row (grip, select, rectangle, ellipse, arrow, pen, text, number, mosaic;
// undo, redo; pin, save; and at the right end cancel and copy, the check mark,
// the primary one) lies next to the selection; the other row (line, highlighter;
// OCR, QR; long, record, delay; the "?" that lists every key) on its far side.
// That is the order it has by itself: the settings may put any button in
// either row, anywhere in it, or leave it off (rowIds, hidden; GitHub #579).
// The editing window (EditWindow) has one row with all of them, and no
// session: its buttons then say what they want through action(), and the key
// list has the editor's keys. CaptureOverlay places the whole box and the
// style panel (AnnotateStylePanel) beside it.
Item {
    id: bar

    // The capture's; none in the editing window, which answers action().
    property CaptureSession session: null
    required property AnnotationModel annot
    property bool editor: false
    property bool movable: false
    property Item keyTarget: null
    readonly property bool dragging: toolbarDrag.active || first.dragging || second.dragging
    property bool ocrAvailable: session ? session.ocrAvailable : false
    // The buttons the settings leave off (CaptureSession.hiddenButtons; the
    // editing window shows them all): their keys work all the same.
    readonly property var hidden: session ? session.hiddenButtons : []
    // Which buttons stand in which row, in what order: the settings' in a
    // capture (CaptureSession.toolbarRows, GitHub #579), the editing window's
    // own one row. After the grip and 选择, which stay first.
    readonly property CaptureToolbarButtons buttons: CaptureToolbarButtons {}
    // With 同类按钮合在一起 on, "rect+ellipse" is one place for both (GitHub #790).
    readonly property var rowIds: session ? session.toolbarRows.map(row => row.split(",")) : [buttons.editorRow]
    // A row as its Repeater takes it: the ids that show, and "|" where one
    // group ends and the next begins (the tools; undo and redo; reading;
    // ways of capturing; pin and save; the key list; cancel and copy).
    // `after`: the group of what stands before the row's first (选择 is a tool), -1 for nothing.
    function laidOut(ids, after) {
        const out = []
        let last = after
        for (const id of ids) {
            if (id.length === 0 || !shows(id) || (id === "pin" && !pinnable) || (id === "hang" && !hangable)
                    || (id === "collage" && !collageable)
                    || ((id === "round" || id === "cursor") && session === null)) // a capture's, not the editing window's
                continue
            const members = id.split("+")
            const group = buttons.group(members[0])
            if (last >= 0 && group !== last)
                out.push("|")
            // Copy is a second way to read the same selection, never an extra
            // toolbar slot. Follow OCR when moved, grouped or hidden (#912).
            const ocr = members.indexOf("ocr")
            if (session && ocrAvailable && ocr >= 0)
                members.splice(ocr + 1, 0, "ocrcopy")
            out.push(members.join("+"))
            last = group
        }
        return out
    }
    readonly property var firstRow: laidOut(rowIds[0] ?? [], 0)
    readonly property var secondRow: twoRows ? laidOut(rowIds[1] ?? [], -1) : []
    // What the last button, the check mark, says in its tip (the editing
    // window: 完成 on a pin) and whether there is a 贴图 button (not when the picture is a pin already).
    property string copyText: qsTr("复制")
    property string sourceFileName: ""
    property bool pinnable: true
    // 挂到晾衣绳 has a button: the 晾衣绳 is on (and in the editing window the picture is not a lent one).
    property bool hangable: session ? session.lineAvailable : false
    // Opened from 晾衣绳: clicking the hanger button (or F4) updates that card in place; right-click hangs a new copy.
    property bool fromLine: false
    // 加入拼图 has a button (#802): not in the editing window on a lent picture.
    property bool collageable: true
    // The toolbar's rows on the screen now (this one, and the style panel
    // when it shows), logical px in the window, and whether the toolbar
    // lies below the selection: the key list opens on the side away from it.
    property rect blockRect
    property bool opensDown: true
    property real dpr: 1
    // In a pin's editing window (GitHub #343) the window is the card: no cards of its own.
    property bool flat: false
    // What has screenArea() and prepareMenuWindow() (CaptureEditor): the key
    // list, and a tip with no room, go into windows of their own beside the
    // window, which is as short as the pin there.
    property QtObject popupHost: null
    readonly property bool keysDetached: popupHost !== null
    // A pin's editing window: Enter and Esc as they are there, and the pin's 编辑 key (CaptureKeyList).
    property bool pin: false
    property string pinEditKey: ""
    property bool pinEditFinishes: false

    // The key list: the rows both have, then the overlay's or the editor's
    // (CaptureKeyList, which the settings' 按键 tab lists too).
    readonly property CaptureKeyList keyList: CaptureKeyList {
        editor: bar.editor
        annot: bar.annot
        pin: bar.pin
        hangable: bar.hangable
        fromLine: bar.fromLine
        collageable: bar.collageable
        pinEditKey: bar.pinEditKey
        pinEditFinishes: bar.pinEditFinishes
        sourceFileName: bar.sourceFileName
    }
    readonly property var keyRows: keyList.rows

    // ---- geometry, logical px ----
    readonly property int pad: 4 // card edge to the buttons
    readonly property int spacing: 4 // between buttons
    readonly property int buttonHeight: 36 // as FlatButton
    readonly property int toolWidth: 32 // a tool, an action
    readonly property int helpWidth: 24 // the "?"
    readonly property int iconSize: 18 // drawn tool icons and glyphs
    readonly property int separatorWidth: 8 // a 1 device px line in the middle
    readonly property int separatorHeight: 20
    readonly property int rowGap: 4 // between the two cards
    readonly property int popupGap: 4 // the key list off the toolbar
    readonly property int popupMargin: 4 // the key list off the screen's edge
    readonly property int popupPadX: 16
    readonly property int popupPadY: 12
    readonly property int popupTitleGap: 8 // the key list's title to its rows
    readonly property int popupColumnGap: 16 // keys to what they do
    readonly property int popupRowGap: 6

    // A CaptureSession.Action asked for.
    signal action(int which)
    signal moveStarted()
    signal moveBy(real dx, real dy)
    signal keyForwarded(var event)
    signal keyReleased(var event)

    function act(which) {
        if (session)
            session.act(which)
        else
            action(which)
    }

    // ---- one place for several buttons (CaptureFamilyButton, #790) ----
    // Which of them it shows. Tools: the one in hand, else the one last in
    // hand. Actions: always the first (the settings' order says which), so
    // that a click there does today what it did yesterday.
    function faceOf(members) {
        const kinds = members.map(id => buttons.toolKinds[id] ?? -1)
        if (annot !== null && annot.tool >= 0 && kinds.indexOf(annot.tool) >= 0)
            return members[kinds.indexOf(annot.tool)]
        return (session ? session.lastTools : []).find(id => members.indexOf(id) >= 0) ?? members[0]
    }
    // As a click on the button of its own. `pick`: out of the list, where the
    // tool in hand stays in hand; its button puts it away.
    function pressed(id, pick) {
        const kind = buttons.toolKinds[id] ?? -1
        if (kind >= 0)
            annot.tool = annot.tool === kind && !pick ? -1 : kind
        else
            act({ ocr: CaptureSession.Ocr, ocrcopy: CaptureSession.OcrCopy, table: CaptureSession.OcrTable,
                  formula: CaptureSession.Formula, qr: CaptureSession.Qr }[id])
    }
    function toolKeys(kind) {
        const t = annot ? annot.tools[kind] : null
        if (!t)
            return ""
        // The digit alone: R and A pick the area in a capture, and a letter may be the user's own key's (#455).
        if ((!editor && (t.digit === 1 || t.digit === 3)) || t.letter.length === 0)
            return String(t.digit)
        return t.digit > 0 ? t.letter + " / " + t.digit : t.letter
    }
    readonly property CaptureFamilyMenu familyMenu: familyMenuLoader.item as CaptureFamilyMenu

    // The tool or button the mouse is on, for the one HoverTip.
    property var tip: null // item and tool change together, including when a drag crosses buttons
    property bool keysOpen: false
    // The window's WindowFrame, where it has one (the editor's, as `frame`;
    // the capture overlay has none). In a short editor window the open key
    // list goes up over the title bar: a popup to the frame, it takes the
    // presses there, not the drag area or the maximise button.
    readonly property var hostWindow: bar.Window.window
    onKeysOpenChanged: {
        const frame = hostWindow ? (hostWindow.frame ?? null) : null
        if (keysOpen && frame && !keysDetached)
            frame.addPopup(keysCard)
    }
    // A key list in a window of its own goes when this window is left.
    Connections {
        target: bar.hostWindow
        enabled: bar.keysDetached
        function onActiveChanged() {
            if (!bar.hostWindow.active)
                bar.keysOpen = false
        }
    }
    // Beside the window, on the side away from the picture (opensDown: the
    // toolbar lies below it), within the work area there; right-aligned with the toolbar.
    function placeKeysWindow(popup) {
        const host = hostWindow
        if (!popup || !host || !popupHost)
            return
        const at = host.contentItem.mapToGlobal(blockRect.x + blockRect.width, blockRect.y)
        const area = popupHost.screenArea(at)
        const below = host.y + host.height + popupGap
        const above = host.y - popupGap - popup.height
        const fitsBelow = below + popup.height <= area.y + area.height
        const fitsAbove = above >= area.y
        const y = opensDown ? (fitsBelow || !fitsAbove ? below : above) : (fitsAbove || !fitsBelow ? above : below)
        const x = Math.round(Math.max(area.x, Math.min(at.x - popup.width, area.x + area.width - popup.width)))
        const top = Math.round(Math.max(area.y, Math.min(y, area.y + area.height - popup.height)))
        popup.setGeometry(x, top, popup.width, popup.height)
    }

    function shows(id) { return hidden.indexOf(id) < 0 }
    // Logical to whole device pixels.
    function snap(v) { return Math.round(v * dpr) / dpr }
    // Esc while the key list, or a button's list, is open closes it (CaptureOverlay asks first).
    function closeKeys() {
        if (corners.visible) {
            corners.dismiss()
            return true
        }
        if (familyMenu !== null && familyMenu.owner !== null) {
            familyMenu.dismiss()
            return true
        }
        if (!keysOpen)
            return false
        keysOpen = false
        return true
    }
    function hover(item, hovered, tool) {
        if (hovered) {
            tip = {item: item, tool: tool}
        } else if (tip && tip.item === item) {
            tip = null
        }
    }

    // Two cards in the overlay, one in the editor. The first is the row next
    // to the selection (opensDown: the toolbar lies below it, so it is on top).
    readonly property bool twoRows: !editor
    readonly property bool hasSecondRow: twoRows && secondRow.length > 0
    readonly property bool foldSecondRow: session !== null && session.toolbarFoldSecondRow
    readonly property bool secondExpanded: session !== null && session.toolbarSecondRowExpanded
    readonly property bool canFoldSecondRow: hasSecondRow && foldSecondRow
    // The second card, while it has a button and is not folded away (#796).
    readonly property bool secondShown: hasSecondRow && (!foldSecondRow || secondExpanded)
    readonly property int secondRowExtent: buttonHeight + 2 * pad + rowGap
    readonly property bool flipped: secondShown && !opensDown
    function toggleSecondRow() {
        if (session)
            session.toolbarSecondRowExpanded = !session.toolbarSecondRowExpanded
    }
    onSecondShownChanged: {
        corners.dismiss()
        if (!secondShown) {
            if (familyMenu !== null && familyMenu.owner !== null)
                familyMenu.dismiss()
            if (secondRow.indexOf("help") >= 0)
                keysOpen = false
        }
    }
    // The narrower card at the box's right end, not its left: the end the
    // pointer is at when the selection is made (CaptureOverlay; GitHub #586).
    property bool atEnd: false
    // The cards as rects in this item, the first row first.
    readonly property var rowRects: secondShown ? [Qt.rect(first.x, first.y, first.width, first.height),
                                                   Qt.rect(second.x, second.y, second.width, second.height)]
                                                : [Qt.rect(first.x, first.y, first.width, first.height)]

    implicitWidth: secondShown ? Math.max(first.width, second.width) : first.width
    implicitHeight: secondShown ? first.height + rowGap + second.height : first.height
    onVisibleChanged: if (!visible) keysOpen = false

    Card {
        id: first
        objectName: "captureToolbarRow1"
        x: bar.atEnd ? bar.snap(bar.width - width) : 0
        y: bar.flipped ? second.height + bar.rowGap : 0

        Item {
            id: grip
            objectName: "captureToolbarGrip"
            property string tipText: qsTr("按住拖动工具条；可在“截图设置 › 工具条”调整顺序或隐藏按钮")
            property string tipKeys: ""
            visible: bar.movable
            width: bar.helpWidth
            height: bar.buttonHeight
            activeFocusOnTab: true
            onVisibleChanged: if (!visible && activeFocus && bar.keyTarget) bar.keyTarget.forceActiveFocus()
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("移动工具条")
            Accessible.description: qsTr("按住拖动；聚焦后可用方向键移动，Shift 加速")
            Accessible.onPressAction: forceActiveFocus()

            KeyFace {
                id: gripFace
                hovered: gripHover.hovered
                pressed: toolbarDrag.active
            }
            Rectangle { // keyboard focus
                anchors.fill: parent
                visible: grip.activeFocus
                radius: Theme.controlRadius
                color: "transparent"
                border.width: 1
                border.color: Theme.text
            }

            Glyph {
                anchors.centerIn: parent
                anchors.verticalCenterOffset: gripFace.out("contentOffsetY", 0)
                iconName: "dots-six-vertical"
                size: bar.iconSize
                color: gripFace.out("foreground", gripHover.hovered || toolbarDrag.active ? Theme.text : Theme.subtext)
            }
            HoverHandler {
                id: gripHover
                cursorShape: Qt.OpenHandCursor
                onHoveredChanged: bar.hover(grip, hovered, -1)
            }
            DragHandler {
                id: toolbarDrag
                target: null
                acceptedButtons: Qt.LeftButton
                cursorShape: Qt.ClosedHandCursor
                onActiveChanged: if (active) {
                    bar.keysOpen = false
                    bar.moveStarted()
                    bar.moveBy(centroid.scenePosition.x - centroid.scenePressPosition.x,
                               centroid.scenePosition.y - centroid.scenePressPosition.y)
                }
                onActiveTranslationChanged: if (active) {
                    bar.moveBy(centroid.scenePosition.x - centroid.scenePressPosition.x,
                               centroid.scenePosition.y - centroid.scenePressPosition.y)
                }
            }
            Keys.onPressed: (event) => {
                const dx = event.key === Qt.Key_Left ? -1 : event.key === Qt.Key_Right ? 1 : 0
                const dy = event.key === Qt.Key_Up ? -1 : event.key === Qt.Key_Down ? 1 : 0
                if (!dx && !dy) {
                    if (event.key === Qt.Key_Shift && event.isAutoRepeat) {
                        event.accepted = true
                        return
                    }
                    if (event.key === Qt.Key_Escape && bar.closeKeys()) {
                        event.accepted = true
                        return
                    }
                    event.accepted = bar.session ? bar.session.keyPressed(event.key, event.modifiers, event.isAutoRepeat) : false
                    return
                }
                const step = event.modifiers & Qt.ShiftModifier ? 10 : 1
                bar.moveStarted()
                bar.moveBy(dx * step, dy * step)
                event.accepted = true
            }
            Keys.onReleased: (event) => {
                if (bar.session && !event.isAutoRepeat)
                    bar.session.keyReleased(event.key)
            }
        }

        SelectButton { objectName: "captureToolbarSelect" }

        Repeater {
            model: bar.firstRow
            delegate: Slot { nearSelection: true }
        }

        Separator { visible: bar.canFoldSecondRow }
        SecondRowToggleButton {
            objectName: "captureToolbarExpandRow2"
            visible: bar.canFoldSecondRow
        }
    }

    Card {
        id: second
        objectName: "captureToolbarRow2"
        visible: bar.secondShown
        x: bar.atEnd ? bar.snap(bar.width - width) : 0
        y: bar.flipped ? 0 : first.height + bar.rowGap

        Repeater {
            model: bar.secondRow
            delegate: Slot {}
        }
    }

    // The list of a button that stands for several, over everything on the window.
    Loader {
        id: familyMenuLoader
        parent: bar.Window.contentItem
        z: 890
        active: bar.firstRow.concat(bar.secondRow).some(id => id.indexOf("+") > 0)
        sourceComponent: CaptureFamilyMenu {
            area: bar.Window.contentItem
            buttons: bar.buttons
            keyOf: (id) => bar.buttons.isTool(id) ? bar.toolKeys(bar.buttons.toolKinds[id])
                                                : ({ ocrcopy: "Shift+C", formula: "Shift+F", qr: "Q" })[id] ?? ""
            opensDown: bar.opensDown
            allowed: bar.visible && bar.enabled && !bar.keysOpen && !bar.dragging
            dpr: bar.dpr
            onPicked: (id) => bar.pressed(id, true)
        }
    }

    CaptureButtonPopup {
        id: corners
        objectName: "captureCornerPopup"
        parent: bar.Window.contentItem
        area: bar.Window.contentItem
        z: 891
        nearSelection: bar.firstRow.includes("round")
        centered: true
        opensDown: bar.opensDown
        allowed: bar.visible && bar.enabled && !bar.keysOpen && !bar.dragging && bar.session !== null
        dpr: bar.dpr
        width: Math.ceil(Math.max(caption.implicitWidth + 216, hint.implicitWidth + 24))
        height: hint.y + hint.height + 8
        interacting: radiusLoader.item?.pressed ?? false
        onWheeled: (delta) => adjust(delta)

        // Precision wheels can split one notch across events or combine several.
        property int wheelRemainder: 0
        onOwnerChanged: wheelRemainder = 0
        function adjust(delta) {
            if (!delta || interacting)
                return
            const total = wheelRemainder + delta
            const steps = Math.trunc(total / 120)
            wheelRemainder = total % 120
            if (steps)
                bar.session.setCornerRadius(bar.session.cornerRadius + steps)
        }

        Text {
            id: caption
            x: 12
            y: bar.snap(22 - height / 2)
            text: qsTr("圆角")
            font.pixelSize: Theme.fontBody
            color: Theme.text
        }
        Loader {
            id: radiusLoader
            active: corners.visible
            x: caption.x + Math.ceil(caption.implicitWidth) + 10
            y: 4
            width: corners.width - x - 12
            sourceComponent: SettingSlider {
                label: caption.text
                rail: Theme.controlBorder
                dpr: bar.dpr
                sliderFocusPolicy: Qt.NoFocus // Enter, arrows and Esc still belong to the selection
                to: CaptureSession.MaxCornerRadius
                unit: " px"
                value: bar.session ? bar.session.cornerRadius : 0
                onPreviewed: (value) => bar.session.setCornerRadius(value)
                onCommitted: (value) => bar.session.setCornerRadius(value)
            }
        }
        Text {
            id: hint
            x: caption.x
            y: 40
            text: qsTr("点击换档，滚轮微调，右键恢复直角")
            font.pixelSize: Theme.fontCaption
            color: Theme.subtext
        }
    }

    // ---- the buttons, each made where the rows above name it ----

    readonly property var parts: ({
        eraser: eraserPart, undo: undoPart, redo: redoPart, ocr: ocrPart, table: tablePart, formula: formulaPart, translate: translatePart,
        qr: qrPart, long: longPart, record: recordPart, delay: delayPart, cursor: cursorPart, round: roundPart, pin: pinPart, hang: hangPart,
        collage: collagePart, save: savePart,
        help: helpPart, cancel: cancelPart, copy: copyPart
    })

    Component { // in hand as a tool is: a second click, its key, Esc or a tool puts it away
        id: eraserPart
        ActionButton {
            objectName: "captureToolbarEraser"
            glyph: bar.buttons.glyphs.eraser
            name: qsTr("橡皮擦")
            tipText: qsTr("橡皮擦：点一下或划过画好的标注，把它删掉")
            tipKeys: bar.annot ? bar.annot.eraserKeyText : ""
            checked: bar.annot !== null && bar.annot.erasing
            onClicked: bar.annot.erasing = !bar.annot.erasing
        }
    }
    Component {
        id: undoPart
        ActionButton {
            glyph: bar.buttons.glyphs.undo
            name: qsTr("撤销")
            tipText: bar.annot && bar.annot.undoLabel.length > 0 ? qsTr("撤销 %1").arg(bar.annot.undoLabel) : qsTr("撤销")
            tipKeys: "Ctrl+Z"
            enabled: bar.annot !== null && bar.annot.canUndo
            onClicked: bar.annot.undo()
        }
    }
    Component {
        id: redoPart
        ActionButton {
            glyph: bar.buttons.glyphs.redo
            name: qsTr("重做")
            tipText: bar.annot && bar.annot.redoLabel.length > 0 ? qsTr("重做 %1").arg(bar.annot.redoLabel) : qsTr("重做")
            tipKeys: "Ctrl+Y"
            enabled: bar.annot !== null && bar.annot.canRedo
            onClicked: bar.annot.redo()
        }
    }
    Component { // without the models it still says why, in its tip and the OCR window
        id: ocrPart
        ActionButton {
            objectName: "captureToolbarOcr"
            glyph: bar.buttons.glyphs.ocr
            name: qsTr("识别文字")
            tipText: bar.ocrAvailable ? qsTr("识别文字：打开识别结果窗口")
                                      : qsTr("识别文字：安装增强文字识别后继续，安装后可离线使用")
            acceptsRightClick: true // 识别表格, as it was before that had a button of its own
            onClicked: bar.act(CaptureSession.Ocr)
            onRightClicked: bar.act(CaptureSession.OcrTable)
        }
    }
    Component { // GitHub #645
        id: tablePart
        ActionButton {
            objectName: "captureToolbarTable"
            glyph: bar.buttons.glyphs.table
            name: qsTr("识别表格")
            tipText: bar.ocrAvailable ? qsTr("识别表格：直接复制成表格，可以粘进 Excel / WPS")
                                      : qsTr("识别表格：安装增强文字识别后继续，安装后可离线使用")
            onClicked: bar.act(CaptureSession.OcrTable)
        }
    }
    Component {
        id: formulaPart
        ActionButton {
            glyph: bar.buttons.glyphs.formula
            name: qsTr("公式")
            tipText: qsTr("公式识别：把图里的公式转成 LaTeX，可改、可复制为 Word 公式等")
            tipKeys: bar.editor ? "" : "Shift+F"
            onClicked: bar.act(CaptureSession.Formula)
        }
    }
    Component { // GitHub #191: a pin where the selection is, its words translated in place
        id: translatePart
        ActionButton {
            glyph: bar.buttons.glyphs.translate
            name: qsTr("翻译")
            tipText: qsTr("翻译：把图里的文字翻译好，贴在原来的位置；用“翻译”插件里设好的服务")
            tipKeys: bar.editor ? "" : "Shift+T"
            onClicked: bar.act(CaptureSession.OcrTranslate)
        }
    }
    Component {
        id: qrPart
        ActionButton {
            objectName: "captureToolbarQr"
            glyph: bar.buttons.glyphs.qr
            name: qsTr("二维码")
            tipText: qsTr("二维码：识别选区里的二维码，可复制文字或打开链接")
            tipKeys: "Q"
            onClicked: bar.act(CaptureSession.Qr)
        }
    }
    Component {
        id: longPart
        ActionButton {
            glyph: bar.buttons.glyphs.long
            name: qsTr("长截图")
            tipText: qsTr("长截图：滚动着截下选区里更长的内容")
            tipKeys: bar.annot ? bar.annot.longKeyText : ""
            onClicked: bar.act(CaptureSession.Long)
        }
    }
    Component {
        id: recordPart
        ActionButton {
            glyph: bar.buttons.glyphs.record
            name: qsTr("录屏")
            tipText: qsTr("区域录屏：录制选区里的操作，保存为 MP4 或 GIF")
            tipKeys: bar.annot ? bar.annot.recordKeyText : ""
            onClicked: bar.act(CaptureSession.Record)
        }
    }
    Component {
        id: delayPart
        ActionButton {
            glyph: bar.buttons.glyphs.delay
            name: qsTr("延时")
            tipText: qsTr("延时：关掉这次截图，倒计时后重新截（秒数在设置里选）")
            tipKeys: "Ctrl+Shift+D"
            onClicked: bar.act(CaptureSession.Delay)
        }
    }
    Component { // GitHub #758: toggle the mouse pointer in this capture's frozen picture
        id: cursorPart
        ActionButton {
            readonly property bool shown: bar.session !== null && bar.session.cursorShown
            readonly property bool available: bar.session !== null && bar.session.cursorAvailable
            objectName: "captureToolbarCursor"
            glyph: bar.buttons.glyphs.cursor
            name: qsTr("光标")
            enabled: available
            checked: available && shown
            tipText: !available ? qsTr("光标：这次截图没有捕获到光标")
                                : shown ? qsTr("光标：当前包含光标，再点一下隐藏（只管这次截图）")
                                        : qsTr("光标：当前不含光标，点一下显示截屏时的光标（只管这次截图）")
            tipKeys: bar.annot ? bar.annot.cursorKeyText : ""
            onClicked: bar.session.toggleCursor()
        }
    }
    Component { // the corners of what this capture copies, saves or pins (CaptureSession.cornerRadius)
        id: roundPart
        ActionButton {
            id: roundButton
            readonly property int radius: bar.session ? bar.session.cornerRadius : 0
            objectName: "captureToolbarRound"
            glyph: bar.buttons.glyphs.round
            name: qsTr("圆角")
            checked: radius > 0
            acceptsRightClick: true
            Accessible.description: hint.text
            onHoveredChanged: hovered ? corners.restOn(roundButton) : corners.letGo(roundButton)
            Component.onDestruction: corners.forget(roundButton)
            WheelHandler {
                target: null
                onWheel: (event) => {
                    corners.show(roundButton)
                    corners.adjust(event.angleDelta.y)
                }
            }
            onClicked: bar.session.stepCornerRadius()
            onRightClicked: bar.session.setCornerRadius(0)
        }
    }
    Component {
        id: pinPart
        ActionButton {
            glyph: bar.buttons.glyphs.pin
            name: qsTr("贴图")
            tipText: qsTr("贴图：留在屏幕上，可拖动、缩放")
            tipKeys: bar.annot ? bar.annot.pinKeyText : ""
            onClicked: bar.act(CaptureSession.Pin)
        }
    }
    Component {
        id: hangPart
        ActionButton {
            objectName: "captureToolbarHang"
            glyph: bar.buttons.glyphs.hang
            name: bar.fromLine ? qsTr("更新回晾衣绳") : qsTr("挂到晾衣绳")
            current: bar.fromLine
            acceptsRightClick: bar.fromLine
            tipText: bar.fromLine
                ? qsTr("更新回晾衣绳：替换绳上原图，保留位置、固定状态和标注；右键另挂一张，不改剪贴板")
                : qsTr("挂到晾衣绳：挂在屏幕顶部，之后单击复制或拖进别的程序；不改剪贴板")
            tipKeys: bar.annot ? bar.annot.hangKeyText : ""
            onClicked: bar.act(CaptureSession.Hang)
            onRightClicked: bar.act(CaptureSession.HangNew)
        }
    }
    Component {
        id: collagePart
        ActionButton {
            objectName: "captureToolbarCollage"
            glyph: bar.buttons.glyphs.collage
            name: qsTr("加入拼图")
            tipText: qsTr("加入拼图：和别的截图、贴图排成一张，再复制或保存；不改剪贴板")
            tipKeys: bar.annot ? bar.annot.collageKeyText : ""
            onClicked: bar.act(CaptureSession.Collage)
        }
    }
    Component {
        id: savePart
        CaptureSaveButton {
            keyText: bar.annot ? bar.annot.saveKeyText : ""
            direct: bar.annot ? bar.annot.saveDirect : false
            sourceFileName: bar.sourceFileName
            detached: bar.keysDetached
            tipsEnabled: !bar.keysOpen && !bar.dragging
            onSaveRequested: bar.act(CaptureSession.Save)
            onSavePreviousRequested: bar.act(CaptureSession.SavePrevious)
            onSaveAsRequested: bar.act(CaptureSession.SaveAs)
            onSavePdfRequested: bar.act(CaptureSession.SavePdf)
            onKeyForwarded: (event) => bar.keyForwarded(event)
            onKeyReleased: (event) => bar.keyReleased(event)
        }
    }
    Component {
        id: helpPart
        HelpButton { objectName: "captureToolbarHelp" }
    }
    Component {
        id: cancelPart
        ActionButton {
            glyph: bar.buttons.glyphs.cancel
            name: qsTr("取消")
            tipText: qsTr("取消")
            tipKeys: "Esc"
            onClicked: bar.act(CaptureSession.Cancel)
        }
    }
    Component { // the way out that matters: accentFill, a white check
        id: copyPart
        ActionButton {
            primary: true
            glyph: bar.buttons.glyphs.copy
            name: bar.copyText
            tipText: bar.copyText
            tipKeys: "Enter"
            onClicked: bar.act(CaptureSession.Copy)
        }
    }
    Component {
        id: separatorPart
        Separator {}
    }

    // One place in a row: the line between two groups, a tool, an action's button, or several's.
    component Slot: Loader {
        id: slot

        required property string modelData
        property bool nearSelection: false
        readonly property int kind: bar.buttons.toolKinds[modelData] ?? -1

        sourceComponent: modelData === "|" ? separatorPart : modelData.indexOf("+") > 0 ? familyPart
            : kind >= 0 ? toolPart : (bar.parts[modelData] ?? null)

        Component {
            id: familyPart
            CaptureFamilyButton {
                width: bar.toolWidth
                height: bar.buttonHeight
                members: slot.modelData.split("+")
                face: bar.faceOf(members)
                buttons: bar.buttons
                menu: bar.familyMenu
                checked: bar.annot !== null && bar.annot.tool >= 0 && bar.buttons.toolKinds[face] === bar.annot.tool
                nearSelection: slot.nearSelection
                iconSize: bar.iconSize
                dpr: bar.dpr
                onClicked: bar.pressed(face, false)
                onRightClicked: {
                    // The separate OCR button has always read tables on a right click.
                    if (slot.modelData === "ocr+ocrcopy") {
                        menu.dismiss()
                        bar.act(CaptureSession.OcrTable)
                    } else {
                        menu.show(this)
                    }
                }
            }
        }

        Component {
            id: toolPart
            ToolButton {
                index: slot.kind
                modelData: bar.annot ? bar.annot.tools[slot.kind] : ({ kind: slot.kind, name: "", letter: "", digit: 0 })
            }
        }
    }

    HoverTip {
        target: bar.visible && !bar.keysOpen && !bar.dragging && !corners.visible && bar.tip ? bar.tip.item : null
        text: {
            const a = bar.annot
            const t = bar.tip
            if (t && t.tool >= 0 && a)
                return a.tools[t.tool].name
            return t ? t.item.tipText : ""
        }
        shortcut: {
            const tip = bar.tip
            return !tip ? "" : tip.tool >= 0 ? bar.toolKeys(tip.tool) : tip.item.tipKeys
        }
        host: bar.popupHost
    }

    // ---- the key list: on the window, above everything, until a click anywhere ----

    MouseArea { // a press anywhere else closes the list, and does nothing more
        parent: bar.Window.contentItem
        anchors.fill: parent
        z: 899
        visible: bar.keysOpen
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        hoverEnabled: true
        cursorShape: Qt.ArrowCursor
        onPressed: bar.keysOpen = false
        onWheel: (wheel) => { wheel.accepted = true }
    }

    // The key list's own window, while it is open (keysDetached).
    Loader {
        id: keysWindow
        active: bar.keysOpen && bar.keysDetached
        sourceComponent: Window {
            objectName: "captureKeysWindow"
            flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.WindowDoesNotAcceptFocus
            color: Theme.menuBackground
            width: keysCard.width
            height: keysCard.height
            Component.onCompleted: { // placed first, then shown: no flash where it was made
                bar.popupHost.prepareMenuWindow(this)
                bar.placeKeysWindow(this)
                visible = true
            }
        }
    }

    Item {
        id: keysCard

        readonly property bool detached: bar.keysDetached && keysWindow.item !== null
        readonly property real roomBelow: parent ? parent.height - (bar.blockRect.y + bar.blockRect.height) : 0
        readonly property bool down: bar.opensDown ? roomBelow >= height + bar.popupGap + bar.popupMargin
                                                   : bar.blockRect.y < height + bar.popupGap + bar.popupMargin

        parent: detached ? keysWindow.item.contentItem : bar.Window.contentItem
        z: 900
        visible: bar.keysOpen
        width: Math.ceil((keysGrid.width + 2 * bar.popupPadX) / 4) * 4
        height: Math.ceil((keysTitle.height + bar.popupTitleGap + keysGrid.height + 2 * bar.popupPadY) / 4) * 4
        x: !parent || detached ? 0 : bar.snap(Math.max(bar.popupMargin, Math.min(bar.blockRect.x + bar.blockRect.width - width,
                                                                                  parent.width - width - bar.popupMargin)))
        y: !parent || detached ? 0 : bar.snap(Math.max(bar.popupMargin, Math.min(down ? bar.blockRect.y + bar.blockRect.height + bar.popupGap
                                                                                       : bar.blockRect.y - bar.popupGap - height,
                                                                                  parent.height - height - bar.popupMargin)))

        Hook { // the style's floating panel (Theme.menuFrame)
            anchors.fill: parent
            part: Theme.menuFrame
            extra: ({ floating: true })
            dpr: bar.dpr
        }

        MouseArea { // clicks on the list keep it open
            anchors.fill: parent
            hoverEnabled: true
            acceptedButtons: Qt.LeftButton | Qt.RightButton
            cursorShape: Qt.ArrowCursor
            onWheel: (wheel) => { wheel.accepted = true }
        }

        Text {
            id: keysTitle
            x: bar.popupPadX
            y: bar.popupPadY
            text: qsTr("按键")
            color: Theme.text
            font.pixelSize: Theme.fontBody
            font.weight: Theme.fontStrong
        }

        Grid {
            id: keysGrid
            x: bar.popupPadX
            y: bar.popupPadY + keysTitle.height + bar.popupTitleGap
            columns: 2
            columnSpacing: bar.popupColumnGap
            rowSpacing: bar.popupRowGap

            Repeater {
                // [keys, what they do] flattened: even cells are keys.
                model: bar.keyRows
                delegate: Text {
                    required property int index
                    required property string modelData
                    text: modelData
                    color: index % 2 === 0 ? Theme.text : Theme.subtext
                    font.pixelSize: Theme.fontCaption
                    font.weight: index % 2 === 0 ? Theme.fontStrong : Font.Normal
                }
            }
        }
    }

    // ---- the parts ----

    // A thin upright line between groups (the style's separator), on whole device pixels.
    component Separator: Item {
        width: bar.separatorWidth
        height: bar.buttonHeight

        Hook {
            y: bar.snap((bar.buttonHeight - bar.separatorHeight) / 2)
            width: bar.separatorWidth
            height: bar.separatorHeight
            part: Theme.separator
            orientation: Qt.Vertical
            dpr: bar.dpr
        }
    }

    // A toolbar key's face (Theme.keySurface): flat until the pointer is on it.
    // The marks on it take the colour the face gives (`foreground`).
    component KeyFace: Hook {
        anchors.fill: parent
        part: Theme.keySurface
        flat: true
        role: "toolbar"
        dpr: bar.dpr
    }

    // One card of the toolbar: its buttons go into the row inside.
    component Card: Item {
        default property alias content: cardRow.data
        readonly property alias dragging: cardBg.moving

        implicitWidth: cardRow.width + 2 * bar.pad
        implicitHeight: bar.buttonHeight + 2 * bar.pad

        Hook { // the style's floating panel (Theme.menuFrame)
            anchors.fill: parent
            visible: !bar.flat
            part: Theme.menuFrame
            extra: ({ floating: true })
            dpr: bar.dpr
        }

        MouseArea { // presses between the buttons stay here; dragging empty margins/gaps moves the toolbar when movable
            id: cardBg
            property bool arming: false
            property bool moving: false
            property point pressScene: Qt.point(0, 0)
            anchors.fill: parent
            hoverEnabled: true
            acceptedButtons: Qt.LeftButton | Qt.RightButton
            cursorShape: moving ? Qt.ClosedHandCursor : Qt.ArrowCursor
            onPressed: (mouse) => {
                if (bar.movable && mouse.button === Qt.LeftButton) {
                    arming = true
                    moving = false
                    pressScene = mapToItem(null, mouse.x, mouse.y)
                }
            }
            onPositionChanged: (mouse) => {
                if (!arming)
                    return
                const now = mapToItem(null, mouse.x, mouse.y)
                const dx = now.x - pressScene.x
                const dy = now.y - pressScene.y
                if (!moving) {
                    if (Math.hypot(dx, dy) < Qt.styleHints.startDragDistance)
                        return
                    moving = true
                    bar.keysOpen = false
                    bar.moveStarted()
                }
                bar.moveBy(dx, dy)
            }
            onReleased: {
                arming = false
                moving = false
            }
            onCanceled: {
                arming = false
                moving = false
            }
            onWheel: (wheel) => { wheel.accepted = true }
        }

        Row {
            id: cardRow
            x: bar.pad
            y: bar.pad
            spacing: bar.spacing
        }
    }

    // Expand / collapse the second toolbar row when 默认收起第二行 is on (#796).
    component SecondRowToggleButton: Item {
        id: toggleRow2

        property string tipText: bar.secondExpanded ? qsTr("收起第二行") : qsTr("展开第二行")
        property string tipKeys: ""

        onVisibleChanged: if (!visible) bar.hover(toggleRow2, false, -1)

        width: bar.helpWidth
        height: bar.buttonHeight
        Accessible.role: Accessible.Button
        Accessible.name: bar.secondExpanded ? qsTr("收起第二行工具条") : qsTr("展开第二行工具条")
        Accessible.onPressAction: bar.toggleSecondRow()

        KeyFace {
            id: toggleRow2Face
            hovered: toggleRow2Area.containsMouse
            pressed: toggleRow2Area.pressed
            current: bar.secondExpanded
        }
        Glyph {
            anchors.centerIn: parent
            anchors.verticalCenterOffset: toggleRow2Face.out("contentOffsetY", 0)
            iconName: (bar.opensDown !== bar.secondExpanded) ? "caret-down" : "caret-up"
            size: 16
            color: toggleRow2Face.out("foreground", toggleRow2Area.containsMouse || bar.secondExpanded ? Theme.text : Theme.subtext)
        }
        MouseArea {
            id: toggleRow2Area
            anchors.fill: parent
            hoverEnabled: true
            onClicked: bar.toggleSecondRow()
            onContainsMouseChanged: bar.hover(toggleRow2, containsMouse, -1)
        }
    }

    // "?": every key, in a list by the toolbar.
    component HelpButton: Item {
        id: help

        property string tipText: qsTr("全部按键")
        property string tipKeys: ""

        visible: bar.shows("help")
        onVisibleChanged: if (!visible) {
            bar.keysOpen = false
            bar.hover(help, false, -1)
        }

        width: bar.helpWidth
        height: bar.buttonHeight
        Accessible.role: Accessible.Button
        Accessible.name: qsTr("全部按键")

        KeyFace {
            id: helpFace
            hovered: helpArea.containsMouse
            pressed: helpArea.pressed
            current: bar.keysOpen
        }
        Glyph {
            anchors.centerIn: parent
            anchors.verticalCenterOffset: helpFace.out("contentOffsetY", 0)
            iconName: "question"
            size: bar.iconSize
            color: helpFace.out("foreground", helpArea.containsMouse || bar.keysOpen ? Theme.text : Theme.subtext)
        }
        MouseArea {
            id: helpArea
            anchors.fill: parent
            hoverEnabled: true
            onClicked: bar.keysOpen = !bar.keysOpen
            onContainsMouseChanged: bar.hover(help, containsMouse, -1)
        }
    }

    // An icon-only action: flat, as wide as a tool; primary: accentFill and a
    // white mark. The tip (name, keys) is read by the one HoverTip.
    component ActionButton: Item {
        id: action

        property string glyph
        property string name
        property string tipText
        property string tipKeys
        property bool primary: false
        property bool checked: false // on, as a tool in hand is
        property bool current: false // active target (e.g. updating the card back onto the clothesline)
        property bool acceptsRightClick: false
        readonly property alias hovered: actionArea.containsMouse
        signal clicked()
        signal rightClicked()

        width: bar.toolWidth
        height: bar.buttonHeight
        opacity: enabled ? 1 : actionFace.out("disabledOpacity", 0.45)
        Accessible.role: Accessible.Button
        Accessible.name: name
        Accessible.onPressAction: if (enabled) action.clicked()

        KeyFace {
            id: actionFace
            hovered: actionArea.containsMouse
            pressed: actionArea.pressed
            highlighted: action.primary
            checked: action.checked
            current: action.current
            flat: !action.primary // the primary one is a filled key at rest
        }
        Glyph {
            x: bar.snap((bar.toolWidth - bar.iconSize) / 2)
            y: bar.snap((bar.buttonHeight - bar.iconSize) / 2 + actionFace.out("contentOffsetY", 0))
            width: bar.iconSize
            height: bar.iconSize
            glyph: action.glyph
            size: bar.iconSize
            color: actionFace.out("foreground", action.primary || action.checked ? Theme.accentText
                                                : action.current ? Theme.accent : Theme.text)
        }

        MouseArea {
            id: actionArea
            anchors.fill: parent
            hoverEnabled: true
            acceptedButtons: action.acceptsRightClick ? (Qt.LeftButton | Qt.RightButton) : Qt.LeftButton
            onClicked: (mouse) => {
                if (mouse.button === Qt.RightButton)
                    action.rightClicked()
                else
                    action.clicked()
            }
            onContainsMouseChanged: bar.hover(action, containsMouse, -1)
        }
    }

    // No tool: the mouse picks what was drawn, to move, change or delete it
    // (and moves the selection, crops the picture). The first of the tools and
    // on while none of them is, so the way back from drawing is in sight: Esc,
    // a right click and a second click on the tool do the same, but who would
    // know.
    component SelectButton: Item {
        id: select

        readonly property bool current: bar.annot !== null && bar.annot.tool < 0 && !bar.annot.erasing
        property string tipText: qsTr("选择：点选画好的标注，再移动、修改或删除")
        property string tipKeys: "Esc"

        width: bar.toolWidth
        height: bar.buttonHeight
        Accessible.role: Accessible.Button
        Accessible.name: qsTr("选择")
        Accessible.onPressAction: if (bar.annot) bar.annot.tool = -1

        KeyFace {
            id: selectFace
            hovered: selectArea.containsMouse
            pressed: selectArea.pressed
            checked: select.current
        }
        Glyph {
            x: bar.snap((bar.toolWidth - bar.iconSize) / 2)
            y: bar.snap((bar.buttonHeight - bar.iconSize) / 2 + selectFace.out("contentOffsetY", 0))
            width: bar.iconSize
            height: bar.iconSize
            iconName: "cursor"
            size: bar.iconSize
            color: selectFace.out("foreground", select.current ? Theme.accentText : Theme.text)
        }

        MouseArea {
            id: selectArea
            anchors.fill: parent
            hoverEnabled: true
            onClicked: bar.annot.tool = -1
            onContainsMouseChanged: bar.hover(select, containsMouse, -1)
        }
    }

    // A tool: accentFill and a white icon while it is on; a click turns it
    // on, or off again when it is on (the key that opens it closes it too).
    component ToolButton: Item {
        id: tool

        required property int index
        required property var modelData
        readonly property bool current: bar.annot !== null && bar.annot.tool === index

        width: bar.toolWidth
        height: bar.buttonHeight
        Accessible.role: Accessible.Button
        Accessible.name: modelData.name

        KeyFace {
            id: toolFace
            hovered: toolArea.containsMouse
            pressed: toolArea.pressed
            checked: tool.current
        }
        AnnotateToolIcon {
            x: bar.snap((bar.toolWidth - bar.iconSize) / 2)
            y: bar.snap((bar.buttonHeight - bar.iconSize) / 2 + toolFace.out("contentOffsetY", 0))
            kind: tool.modelData.kind
            size: bar.iconSize
            color: toolFace.out("foreground", tool.current ? Theme.accentText : Theme.text)
        }

        MouseArea {
            id: toolArea
            anchors.fill: parent
            hoverEnabled: true
            onClicked: bar.annot.tool = tool.current ? -1 : tool.index
            onContainsMouseChanged: bar.hover(tool, containsMouse, tool.index)
        }
    }
}
