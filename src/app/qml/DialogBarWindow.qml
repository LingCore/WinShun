pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// By an Open or Save dialog of another program (see DialogBar): a box to
// search folders and files, and the folder shown in File Explorer to go to
// (or, after the dialog went there by itself, the one it came from). Picking
// one takes the dialog there. A path typed lists what is in that folder: Tab
// goes into the folder of a row, Shift+Tab up one. The list opens while the
// box has the focus; it sits below the box, or above it where there is more
// room. Right-click or "more": the menus (pin a folder, hide the bar).
// Once, while the list is closed, a line under the box asks whether dialogs
// should go to the file manager's folder by themselves (GitHub #14).
Window {
    id: window

    required property DialogBar bar

    // The window's, read once here and passed down (GitHub #111).
    readonly property real dpr: Screen.devicePixelRatio
    readonly property int groupStripHeight: bar.groupStripHeight
    readonly property int noteHeight: bar.noteHeight // the line that says the rows are guesses; with the pills never
    readonly property int stripHeight: groupStripHeight + noteHeight // over the rows
    readonly property int listHeight: bar.rows > 0 ? bar.rows * bar.rowHeight + 9 : 0
    readonly property bool asking: bar.asking && bar.rows === 0 && groupStripHeight === 0
    // What is above or below the box: the list (and optional group pills or note), or the line that asks.
    readonly property int extraHeight: (listHeight + stripHeight) > 0 ? listHeight + stripHeight : asking ? bar.askHeight : 0
    readonly property bool typed: bar.query.trim().length > 0
    readonly property ContextMenu contextMenu: menuLoader.item
    readonly property bool menuOpen: contextMenu !== null && contextMenu.opened

    // Native ownership follows the file dialog, including its Z-order band.
    flags: Qt.Tool | Qt.FramelessWindowHint
    color: Theme.background
    title: qsTr("Win顺")

    // Settings::dialogBarHover (GitHub #686): the pointer resting on the box or
    // on the Favorites or Recent button, with another window in front, opens
    // that list (DialogBar::peek); leaving the bar closes it. -1: on none.
    readonly property int hoverTarget: !bar.hover || active || menuOpen ? -1
        : favButton.visible && favButton.hovered ? DialogBar.FavoritesView
        : recentButton.visible && recentButton.hovered ? DialogBar.RecentView
        : boxHover.hovered && boxHover.point.position.x < trailing.x ? DialogBar.AllView : -1
    property int hoverOpened: -1 // the view hover put up: a click on its button keeps it
    readonly property bool pointerAway: bar.peeking && !barHover.hovered && !menuOpen
    onHoverTargetChanged: hoverTarget >= 0 ? hoverDwell.restart() : hoverDwell.stop()
    onPointerAwayChanged: pointerAway ? hoverLeave.restart() : hoverLeave.stop()

    Timer { // the pointer rests (quicker from one list to the next)
        id: hoverDwell
        interval: window.bar.peeking ? 150 : 350
        onTriggered: {
            // A bar that came up under a pointer not moved since is not rested on.
            if (window.hoverTarget < 0 || pointerKeys.moved() === undefined)
                return
            window.hoverOpened = window.hoverTarget
            window.bar.peek(window.hoverTarget)
        }
    }
    Timer { // gone, not merely over the edge for a moment
        id: hoverLeave
        interval: 300
        onTriggered: window.bar.unpeek()
    }
    HoverHandler {
        id: barHover
    }

    onActiveChanged: {
        if (active) {
            input.forceActiveFocus() // clicked, double Ctrl, or typed into
        } else {
            previewHoverTimer.stop()
            closeMenu()
            nameTip.dismiss()
            barTip.dismiss()
        }
    }
    // Hidden: its menu closes, its window kept (made anew, it would draw its
    // first frame again at the next dialog's right-click, a second or more on
    // some PCs).
    onVisibleChanged: {
        pointerKeys.keysMoved() // shown under a pointer that has not moved yet
        if (!visible) {
            spaceTogglesPreview = false
            previewHoverTimer.stop()
            hoverOpened = -1
            hoverDwell.stop()
            numberHints.closed()
            closeMenu()
            nameTip.dismiss()
            barTip.dismiss()
        }
    }
    // Moved with the dialog: the tip would stay behind.
    onXChanged: { nameTip.dismiss(); barTip.dismiss() }
    onYChanged: { nameTip.dismiss(); barTip.dismiss() }

    // The whole name and folder of a row that shows them cut (NameTip).
    NameTip {
        id: nameTip
        host: window.bar
    }

    // Shared tooltip for the toolbar's icon buttons; detaches cleanly when the
    // list is collapsed and the window is only barHeight tall. Clicking a
    // button suppresses its tip until the pointer leaves so it does not cover
    // the top result row right after toggling a view.
    HoverTip {
        id: barTip
        objectName: "dialogBarTip"
        dpr: window.dpr
        host: window.bar
        property Item mutedButton: null
        function mute(button) {
            mutedButton = button
            dismiss()
        }
        // Where hover opens a list instead (DialogBar::hover), no tip over it.
        readonly property bool listsOpen: window.bar.hover && !window.active
        readonly property Item hoveredButton: window.menuOpen ? null
            : favButton.visible && favButton.hovered && !favButton.pressed && mutedButton !== favButton && !listsOpen ? favButton
            : recentButton.visible && recentButton.hovered && !recentButton.pressed && mutedButton !== recentButton && !listsOpen ? recentButton
            : moreButton.visible && moreButton.hovered && !moreButton.pressed && mutedButton !== moreButton ? moreButton
            : null
        target: hoveredButton
        text: hoveredButton === favButton
              ? (window.bar.quickView === DialogBar.FavoritesView ? qsTr("收藏 · 再点返回全部") : qsTr("收藏"))
            : hoveredButton === recentButton
              ? (window.bar.quickView === DialogBar.RecentView ? qsTr("最近 · 再点返回全部") : qsTr("最近"))
            : hoveredButton === moreButton ? qsTr("更多") : ""
        shortcut: hoveredButton === favButton ? (window.bar.previewHotkey === "Alt+B" ? "" : "Alt+B")
                : hoveredButton === recentButton ? (window.bar.previewHotkey === "Alt+R" ? "" : "Alt+R") : ""
    }

    Binding {
        target: window.bar.results
        property: "highlightColor"
        value: Theme.matchColor
    }
    Binding {
        target: window.bar.results
        property: "highlightWeight"
        value: Theme.matchWeight
    }

    // Space types a space while typing until the selection was moved or the
    // preview opened (when previewHotkey is Space), or while nothing is typed
    // (GitHub #836).
    property bool spaceTogglesPreview: false
    property point previewHoverPos: Qt.point(-1, -1)
    property int previewHoverRow: -1
    PointerAim { id: previewAim }
    Timer {
        id: previewHoverTimer
        property bool aiming
        interval: aiming ? 300 : 200
        onTriggered: {
            if (!aiming || !previewAim.over(window.bar.previewWindowArea()))
                window.bar.previewHover(window.previewHoverRow)
        }
    }
    function rowHoverMoved(index, globalPos) {
        if (globalPos.x === previewHoverPos.x && globalPos.y === previewHoverPos.y)
            return
        previewHoverPos = globalPos
        const passing = previewAim.heading(globalPos, window.bar.previewWindowArea())
        if (Qt.application.keyboardModifiers & (Qt.ControlModifier | Qt.ShiftModifier))
            return
        if (!passing && !previewHoverTimer.aiming && index === previewHoverRow && previewHoverTimer.running)
            return
        if (index !== previewHoverRow)
            window.bar.previewPointerMoved()
        previewHoverRow = index
        previewHoverTimer.aiming = passing
        previewHoverTimer.restart()
    }
    function togglePreview() {
        spaceTogglesPreview = true
        previewHoverTimer.stop()
        const row = takeTargetRow()
        if (row >= 0)
            window.bar.togglePreview(row)
    }
    function rowPreviewRequested(index) {
        spaceTogglesPreview = true
        previewHoverTimer.stop()
        window.bar.clearPreviewTextInteracted()
        window.bar.togglePreview(index)
        list.currentIndex = index
        list.reveal(index)
        window.bar.chooseRow(index)
        pointerKeys.keysMoved()
    }

    function move(delta) {
        pointerKeys.keysMoved() // the keys are for this row now, not one under a pointer left where it was
        spaceTogglesPreview = true
        previewHoverTimer.stop()
        window.bar.clearPreviewTextInteracted()
        if (list.count > 0) {
            list.currentIndex = Math.max(0, Math.min(list.count - 1, list.currentIndex + delta))
            list.reveal(list.currentIndex)
        }
    }

    // The keys for a row (Enter, Ctrl+Enter, Tab, Ctrl+Shift+C, Ctrl+O, the
    // menu key; not the arrows) are for the row under the pointer when the
    // mouse moved there after the keyboard last moved, else for the
    // keyboard's; that row becomes the current one first. As the launcher's
    // rows (Main.qml takePointerRow).
    PointerAfterKeys {
        id: pointerKeys
    }
    // The row the keys act on, -1 for none.
    function takeTargetRow() {
        const pointer = pointerKeys.moved()
        pointerKeys.keysMoved() // pressed again where it is: the same row
        if (pointer !== undefined && list.visible) {
            const p = list.mapFromGlobal(pointer.x, pointer.y)
            const at = p.x >= 0 && p.y >= 0 && p.x < list.width && p.y < list.height
                ? list.indexAt(p.x + list.contentX, p.y + list.contentY) : -1
            if (at >= 0 && at < list.count)
                list.currentIndex = at
        }
        return list.count > 0 ? list.currentIndex : -1
    }

    // A row's menu, or the bar's own (index -1). `globalPos` is where the
    // mouse was; without it (Menu key, Shift+F10) under the row or the "⋯".
    function openMenu(index, globalPos) {
        barTip.dismiss()
        const fromKeyboard = globalPos === undefined
        if (index >= 0) {
            if (index >= list.count)
                return
            list.currentIndex = index
            if (fromKeyboard) {
                list.positionViewAtIndex(index, ListView.Contain)
                globalPos = list.currentItem.mapToGlobal(56, window.bar.rowHeight - 6)
            }
        } else if (fromKeyboard) {
            globalPos = moreButton.mapToGlobal(moreButton.width - 240, moreButton.height + 2)
        }
        menuLoader.active = true
        // Not a line starting with "(": it would continue the line above.
        const menu = menuLoader.item
        menu.popup(index, index >= 0 ? window.bar.results.pathAt(index) : "", window.bar.menuItems(index), globalPos,
                   fromKeyboard)
    }

    function closeMenu() {
        if (contextMenu)
            contextMenu.dismiss()
    }

    // `pointerRow`: Ctrl+O's, for the row under the pointer when the mouse
    // moved last (takeTargetRow); Right, an arrow, opens the keyboard's.
    function openKeyboardMenu(repeated, pointerRow) {
        if (input.preeditText.length > 0 || !list.visible || list.currentIndex < 0 || list.currentIndex >= list.count)
            return false
        if (!repeated)
            openMenu(pointerRow ? takeTargetRow() : list.currentIndex)
        return true
    }

    // A click on the button of the list hover just put up keeps it (the click
    // made the bar active); else on and off, as ever.
    function toggleFromButton(view) {
        if (hoverOpened === view) {
            hoverOpened = -1
            return
        }
        bar.toggleQuickView(view)
    }

    // Ctrl+1… (or Alt+1…) as in the launcher (see Main.qml): the nth row
    // shown, its number on its left as the settings say (always, while the
    // modifier is held, or never), and 字母直达 the same (GitHub #357).
    readonly property int numberKey: bar.numberKeys === "ctrl" ? Qt.Key_Control
                                   : bar.numberKeys === "alt" ? Qt.Key_Alt : -1
    readonly property string numberModifier: numberKey === Qt.Key_Alt ? "Alt" : "Ctrl"
    // Subtract list.originY so model resets after scrolling never drift the
    // shortcut numbers or visible range, and exclude the top/bottom margins so
    // firstShownRow and lastRowInView step symmetrically without flashing an extra row.
    readonly property int firstShownRow: bar.rowHeight > 0
        ? Math.max(0, Math.floor((list.contentY + list.topMargin - list.originY + bar.rowHeight / 2) / bar.rowHeight)) : 0
    readonly property int lastRowInView: bar.rowHeight > 0
        ? Math.floor((list.contentY + list.height - list.bottomMargin - list.originY - bar.rowHeight / 2) / bar.rowHeight) : -1
    readonly property int lastShownRow: Math.min(list.count - 1, firstShownRow + 8, lastRowInView)
    readonly property int lastLetterRow: Math.min(list.count - 1, firstShownRow + numberHints.letters.length - 1, lastRowInView)
    readonly property real hintOffsetY: {
        if (bar.rowHeight <= 0 || !wheelScroll.running)
            return 0
        const innerHeight = list.height - list.topMargin - list.bottomMargin
        if (innerHeight <= 0)
            return 0
        const rem = innerHeight % bar.rowHeight
        if (Math.min(rem, bar.rowHeight - rem) >= 1)
            return 0
        const scroll = list.contentY + list.topMargin - list.originY
        return scroll - firstShownRow * bar.rowHeight
    }
    // Where the viewport stands in an overflowing list (e.g. "14–19 / 28"):
    // keeps scrolling oriented while the left 1–9 hints stay shortcut keys.
    readonly property int shownFrom: list.count > 0 ? Math.min(list.count, Math.max(1, firstShownRow + 1)) : 0
    readonly property int shownTo: list.count > 0 ? Math.min(list.count, Math.max(shownFrom, lastRowInView + 1)) : 0
    readonly property string positionText: list.visible && scrollBar.scrollable && bar.rowHeight > 0
                                           ? (shownFrom === shownTo ? shownFrom + " / " + list.count
                                                                    : shownFrom + "–" + shownTo + " / " + list.count)
                                           : ""
    function presentNumberHints() { numberHints.presented() }

    NumberHints {
        id: numberHints
        objectName: "dialogNumberHints"
        mode: window.bar.numberHints
        key: window.numberKey
        listening: window.active && !window.menuOpen
        // Letters only on the list as it shows (a tap with it closed would
        // take the next letter from the box); an opening waits for it.
        jumpEnabled: window.bar.letterJump && (list.visible || numberHints.openPending)
        // 打开即直达 (Settings::letterJumpDialogBarOnOpen): the bar comes with every
        // dialog, so it opens as the keyboard goes into it (DialogBar::enteredByKey,
        // double Ctrl), with the box empty; a click into the box is for typing.
        startOnOpen: window.bar.letterJumpOnOpen && input.text.length === 0
        openDelayMs: window.bar.letterJumpOnOpenDelayMs
        composing: input.inputMethodComposing
        // The list opens a moment after the bar takes the keys (DialogBar
        // holds it for a click that may come): the rows are there once it shows.
        hasRows: list.visible
        trigger: window.bar.letterJumpKey
        letters: window.bar.letterJumpKeys
    }
    // A click while an opening waits for its letters (自动直达延迟): a click
    // into the box is for typing, as ever. Over everything (the box takes a
    // press, and a handler under it never sees one) and passive: the press
    // goes on to what is under it.
    Item {
        objectName: "letterJumpClickWatch"
        parent: window.contentItem
        width: window.width // the window's, as the rest of the bar: not the content item's
        height: window.height
        z: 1000
        PointHandler {
            acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
            onActiveChanged: if (active) numberHints.cancelOpen()
        }
    }
    function letterOf(index) {
        return numberHints.lettersShown && index >= firstShownRow && index <= lastLetterRow
            ? numberHints.letterOf(index - firstShownRow) : ""
    }
    // A key while the letters show: a letter takes the dialog to its row, as
    // Enter does; Shift+letter only makes it the current row (for Tab,
    // Ctrl+Enter, the menu). The letter is taken; anything else puts the
    // numbers back and is that key as ever (Esc only puts them back, unless
    // they came as the keyboard went in: then Esc goes back, as it would have).
    function letterKey(event) {
        if (!numberHints.jumping || [Qt.Key_Shift, Qt.Key_Control, Qt.Key_Alt, Qt.Key_Meta].includes(event.key))
            return false
        const plain = (event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier)) === 0
        const offset = plain ? numberHints.offsetOf(event) : -1
        const row = firstShownRow + offset
        const escTaken = !numberHints.jumpedOnOpen
        numberHints.leave()
        if (offset >= 0) {
            if (row <= lastLetterRow && !event.isAutoRepeat) {
                list.currentIndex = row
                if ((event.modifiers & Qt.ShiftModifier) === 0)
                    window.bar.choose(row, true) // as Enter
            }
            return true
        }
        return event.key === Qt.Key_Escape && escTaken
    }
    // As the launcher's (Main.qml): a chord that is one of Win顺's own
    // shortcuts stays that, its row's chord struck through.
    function numberUsable(number) {
        return number >= 1 && (bar.numberKeysLeft & (1 << number)) === 0
    }
    function numberOf(index) { // none while hover alone has the list up: the keys are the dialog's
        return numberKey >= 0 && list.visible && !bar.peeking && index >= firstShownRow && index <= lastShownRow
            ? index - firstShownRow + 1 : 0
    }
    // The row the pointer is on, -1 for none.
    function rowUnderPointer() {
        if (!barHover.hovered || !list.visible)
            return -1
        const p = list.mapFromItem(window.contentItem, barHover.point.position.x, barHover.point.position.y)
        return p.x >= 0 && p.y >= 0 && p.x < list.width && p.y < list.height
            ? list.indexAt(p.x + list.contentX, p.y + list.contentY) : -1
    }
    function openNumber(number) {
        const row = firstShownRow + number - 1
        if (!numberUsable(number) || row > lastShownRow || !list.visible)
            return
        numberHints.reset()
        list.currentIndex = row
        window.bar.choose(row, true) // as Enter
    }
    function isNumberChord(event) {
        if (event.key < Qt.Key_1 || event.key > Qt.Key_9)
            return false
        const keypad = (event.modifiers & Qt.KeypadModifier) !== 0
        const modifiers = event.modifiers & ~Qt.KeypadModifier
        return numberKey === Qt.Key_Control ? modifiers === Qt.ControlModifier
             : numberKey === Qt.Key_Alt ? modifiers === Qt.AltModifier && !keypad : false
    }
    function handleKeyRelease(event) {
        numberHints.release(event)
    }

    // Settings::typeKeywordSpace (GitHub #599, feedback 557c2fe5): space after
    // a prefix puts its colon in; a second space right then takes it back.
    property string spaceCompleted
    function completeKeyword(event): bool {
        if (event.key !== Qt.Key_Space || event.modifiers !== Qt.NoModifier || input.preeditText.length > 0
                || input.selectedText.length > 0 || input.cursorPosition !== input.length)
            return false
        if (spaceCompleted.length > 0 && input.text === spaceCompleted) {
            spaceCompleted = ""
            input.text = input.text.slice(0, -2) + " "
            return true
        }
        const completed = window.bar.keywordSpaceCompletion(input.text)
        if (completed.length === 0)
            return false
        spaceCompleted = completed
        input.text = completed
        return true
    }

    function handleKey(event) {
        nameTip.dismiss() // as Windows' tips go on a key
        barTip.dismiss()
        if (menuOpen && contextMenu.handleKey(event)) {
            event.accepted = true
            return
        }
        numberHints.press(event)
        if (letterKey(event)) {
            event.accepted = true
            return
        }
        if (event.key === Qt.Key_Alt) {
            event.accepted = true // alone, it would open the window menu (see Main.qml)
            return
        }
        if (isNumberChord(event) && input.preeditText.length === 0) {
            window.bar.pressNumber(event.key - Qt.Key_0)
            event.accepted = true
            return
        }
        if (input.preeditText.length === 0 && list.visible && list.count > 0) {
            const spacePreview = window.bar.takesSpacePreview(
                event.key, event.modifiers, input.text.length === 0, spaceTogglesPreview)
            const hotkeyPreview = event.key !== Qt.Key_Space && window.bar.isPreviewKey(event.key, event.modifiers)
            if (spacePreview || hotkeyPreview) {
                if (!event.isAutoRepeat)
                    togglePreview()
                event.accepted = true
                return
            }
        }
        if (completeKeyword(event)) {
            event.accepted = true
            return
        }
        if (input.preeditText.length === 0 && (event.modifiers & ~Qt.KeypadModifier) === Qt.AltModifier) {
            if (event.key === Qt.Key_B && window.bar.hasFavorites) {
                if (!event.isAutoRepeat)
                    window.bar.toggleQuickView(DialogBar.FavoritesView)
                event.accepted = true
                return
            }
            if (event.key === Qt.Key_R && window.bar.hasRecent) {
                if (!event.isAutoRepeat)
                    window.bar.toggleQuickView(DialogBar.RecentView)
                event.accepted = true
                return
            }
        }
        const zoom = input.preeditText.length === 0 ? SearchKeys.uiZoomAction(event.key, event.modifiers) : SearchKeys.zoomNone
        if (zoom !== SearchKeys.zoomNone) {
            if (window.bar.previewTakesZoom()) {
                if (!event.isAutoRepeat || zoom !== SearchKeys.zoomReset)
                    window.bar.zoomPreview(zoom === SearchKeys.zoomReset ? FilePreview.ZoomReset
                                           : zoom === SearchKeys.zoomIn ? FilePreview.ZoomIn : FilePreview.ZoomOut)
            } else if (!event.isAutoRepeat) {
                window.bar.adjustUiSize(zoom === SearchKeys.zoomReset ? 0 : zoom)
            }
            event.accepted = true
            return
        }
        const ctrl = (event.modifiers & Qt.ControlModifier) !== 0
        const shift = (event.modifiers & Qt.ShiftModifier) !== 0
        // Ctrl+PageUp/PageDown/Home/End scroll or page an open preview (#795, #836).
        if (ctrl && !shift && (event.modifiers & Qt.AltModifier) === 0 && input.preeditText.length === 0
                && (event.key === Qt.Key_PageDown || event.key === Qt.Key_PageUp
                    || event.key === Qt.Key_Home || event.key === Qt.Key_End)) {
            const action = event.key === Qt.Key_PageDown ? FilePreview.PageDown
                         : event.key === Qt.Key_PageUp ? FilePreview.PageUp
                         : event.key === Qt.Key_Home ? FilePreview.Top : FilePreview.Bottom
            if (window.bar.scrollPreview(action)) {
                event.accepted = true
                return
            }
        }
        // Ctrl+Tab, Ctrl+Shift+Tab: the next or previous pill over the list.
        if (ctrl && (event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab) && window.groupStripHeight > 0) {
            window.bar.stepGroup(shift || event.key === Qt.Key_Backtab ? -1 : 1)
            event.accepted = true
            return
        }
        const key = SearchKeys.navigationKey(event.key, event.modifiers, input.preeditText.length > 0)
        switch (key) {
        case Qt.Key_Down: // with nothing typed and no list (#417): the suggestions
            if (!window.bar.askSuggestions())
                move(1)
            break
        case Qt.Key_Up: move(-1); break
        case Qt.Key_PageDown: move(Math.max(1, window.bar.rows)); break
        case Qt.Key_PageUp: move(-Math.max(1, window.bar.rows)); break
        case Qt.Key_Right:
            if ((event.modifiers & ~Qt.KeypadModifier) !== Qt.NoModifier || input.selectedText.length > 0
                    || input.cursorPosition !== input.length || !openKeyboardMenu(event.isAutoRepeat))
                return
            break
        case Qt.Key_O:
            if ((event.modifiers & ~Qt.KeypadModifier) !== Qt.ControlModifier || !openKeyboardMenu(event.isAutoRepeat, true))
                return
            break
        case Qt.Key_Return:
        case Qt.Key_Enter: {
            // A file opens where the dialog opens files, as Enter does in the
            // launcher (and in Listary); Ctrl+Enter only goes to it (#353).
            if (window.bar.holdUntilShown(0, !ctrl))
                break // typed a moment ago: on the rows for it
            const row = takeTargetRow()
            if (row >= 0)
                window.bar.choose(row, !ctrl)
            break
        }
        case Qt.Key_Tab: { // into the row's folder; the focus stays in the box
            const row = takeTargetRow()
            if (row >= 0)
                window.bar.enter(row)
            break
        }
        case Qt.Key_Backtab:
            window.bar.up()
            break
        case Qt.Key_A:
            if (ctrl && !shift && (event.modifiers & Qt.AltModifier) === 0
                    && window.bar.previewTakesSelectAll() && window.bar.selectAllPreviewText())
                break
            return
        case Qt.Key_C: {
            if (!ctrl)
                return
            if (!shift) {
                if (input.selectedText.length === 0 && window.bar.copyPreviewSelection())
                    break
                return // Ctrl+C copies the text in the box
            }
            const row = takeTargetRow()
            if (row >= 0)
                window.bar.trigger(row, DialogBar.CopyPath)
            break
        }
        case Qt.Key_D: // only the folder the dialog shows, or everywhere again
            if (!ctrl || !shift)
                return
            window.bar.toggleFolderOnly()
            break
        case Qt.Key_Escape:
            if (window.bar.closePreview())
                break
            if (input.text.length > 0)
                input.text = ""
            else
                window.bar.back()
            break
        default:
            return
        }
        event.accepted = true
    }

    Connections {
        target: window.bar
        function onEnteredByKey() { numberHints.opened() } // 打开即直达: the letters once it is in front
        // No row current while hover alone has the list up (Enter is the
        // dialog's); clicked into, the row under the pointer, else the first.
        function onPeekingChanged() {
            const at = window.bar.peeking ? -1 : window.rowUnderPointer()
            list.currentIndex = window.bar.peeking || list.count === 0 ? -1 : at >= 0 ? at : 0
            if (list.currentIndex === 0 && at < 0)
                list.reveal(0)
        }
        function onNumberPressed(number) { window.openNumber(number) }
        function onHeldKey(number, open) {
            if (number > 0)
                window.openNumber(number)
            else if (list.count > 0 && list.currentIndex >= 0)
                window.bar.choose(list.currentIndex, open)
        }
        function onResultsReplaced() {
            nameTip.dismiss() // another row under the pointer, maybe
            // A row's menu goes when its row now holds another; the bar's own stays.
            if (window.menuOpen && window.contextMenu.row >= 0
                    && window.bar.results.pathAt(window.contextMenu.row) !== window.contextMenu.key)
                window.closeMenu()
            if (window.menuOpen)
                return // its row stays the current one
            list.stopScrolling()
            pointerKeys.keysMoved() // other rows under a pointer that did not move
            list.currentIndex = list.count > 0 && !window.bar.peeking ? 0 : -1
            list.positionViewAtBeginning()
            list.contentY = list.originY - list.topMargin
        }
        function onQueryChanged() {
            nameTip.dismiss()
            pointerKeys.keysMoved() // typed: Enter is for the rows it brings
            if (input.text !== window.bar.query)
                input.text = window.bar.query
        }
        function onContextMenuKeyPressed() {
            window.openMenu(window.bar.rows > 0 ? window.takeTargetRow() : -1)
        }
    }

    Item { // the box
        id: box
        y: window.bar.listAbove ? window.extraHeight : 0
        width: window.width
        height: window.bar.barHeight

        HoverHandler {
            id: boxHover
            // Resting, not passing: each move starts the wait anew.
            onPointChanged: if (window.hoverTarget >= 0 && !window.bar.peeking) hoverDwell.restart()
        }

        Image {
            id: searchIcon
            objectName: "dialogSearchLogo"
            visible: window.bar.searchLogo // 搜索框显示 Logo, as the launcher's (GitHub #547)
            anchors.left: parent.left
            anchors.leftMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            width: 20
            height: width
            opacity: Theme.seasonalActive ? 0 : 1
            source: "qrc:/branding/logo.svg"
            sourceSize.width: width
            sourceSize.height: height
            smooth: false
            Accessible.ignored: true
        }
        Image {
            visible: searchIcon.visible && Theme.seasonalActive
            readonly property real dressedSize: Math.round(searchIcon.width * 1.45)
            width: dressedSize
            height: dressedSize
            anchors.right: searchIcon.right
            anchors.bottom: searchIcon.bottom
            anchors.bottomMargin: -1
            source: Theme.seasonalActive ? Theme.logoSource : ""
            sourceSize.width: Math.max(1, Math.round(width * window.dpr))
            sourceSize.height: Math.max(1, Math.round(height * window.dpr))
            asynchronous: true
            smooth: true
            cache: true
            Accessible.ignored: true
        }

        Text { // searching only the folder the dialog shows: its name; a click goes back (the whole PC, or that folder first)
            id: scopeTag
            objectName: "dialogScopeTag"
            // Without the Logo, it starts where the Logo's left edge was (so do the words).
            anchors.left: searchIcon.visible ? searchIcon.right : parent.left
            anchors.leftMargin: searchIcon.visible ? 8 : searchIcon.anchors.leftMargin
            anchors.verticalCenter: parent.verticalCenter
            visible: window.bar.scopeName.length > 0
            width: Math.min(implicitWidth, Math.round(window.width * (window.width < 560 && (favButton.visible || recentButton.visible) ? 0.24 : 0.3)))
            text: qsTr("%1 ›").arg(window.bar.scopeName)
            textFormat: Text.PlainText
            elide: Text.ElideMiddle
            color: scopeArea.containsMouse ? Theme.text : Theme.accent
            font.pixelSize: Theme.uiBody
            Accessible.role: Accessible.Button
            Accessible.name: window.bar.folderFirst ? qsTr("只搜“%1”里面，按下后也搜其他位置").arg(window.bar.scopeName)
                                                    : qsTr("只搜“%1”里面，按下后搜索整个电脑").arg(window.bar.scopeName)
            Accessible.onPressAction: window.bar.toggleFolderOnly()

            MouseArea {
                id: scopeArea
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: window.bar.toggleFolderOnly()
            }
        }

        TextInput {
            id: input
            objectName: "dialogSearchField"
            anchors.left: scopeTag.visible ? scopeTag.right : searchIcon.visible ? searchIcon.right : parent.left
            anchors.leftMargin: scopeTag.visible ? 6 : searchIcon.visible ? 8 : searchIcon.anchors.leftMargin
            anchors.right: trailing.left
            anchors.rightMargin: 10
            anchors.verticalCenter: parent.verticalCenter
            focus: true
            clip: true
            color: Theme.text
            font.pixelSize: Theme.uiBody
            selectByMouse: true
            selectionColor: Theme.textSelection
            selectedTextColor: Theme.text
            // The letters showing: a letter picks a row, not typed; read-only
            // also keeps the input method from composing it (see ClipboardPage).
            readOnly: numberHints.jumping
            onTextChanged: {
                window.spaceTogglesPreview = false
                previewHoverTimer.stop()
                window.bar.query = text
            }
            onPreeditTextChanged: if (preeditText.length > 0) window.closeMenu()
            Keys.onPressed: (event) => window.handleKey(event)
            Keys.onReleased: (event) => window.handleKeyRelease(event)
            Accessible.role: Accessible.EditableText
            Accessible.name: placeholder.text

            Text {
                id: placeholder
                anchors.fill: parent
                verticalAlignment: Text.AlignVCenter
                // Tessoa's own window takes a folder only in its address bar
                // (its file name box refuses one), a file's whole path in either.
                text: window.bar.pathCopied ? (window.bar.copyOnlyHint === "tessoa" ? qsTr("路径已复制：文件夹粘贴到 Tessoa 的地址栏，文件粘贴到文件名框")
                                                                                   : qsTr("路径已复制，请粘贴到对话框的路径输入框"))
                      : window.bar.copyOnly ? (window.bar.copyOnlyHint === "tessoa" ? qsTr("Tessoa 的窗口不能自动跳转：搜索后复制路径，或点“改用系统窗口”")
                                               : window.bar.copyOnlyHint === "other" ? qsTr("管理员窗口：搜索后复制路径再手动粘贴（服务属于另一份 Win顺）")
                                               : window.bar.copyOnlyHint === "service" ? qsTr("管理员窗口：搜索后复制路径再手动粘贴（装 Win顺 服务可直接跳转）")
                                               : qsTr("管理员窗口：搜索后复制路径再手动粘贴"))
                      : window.bar.elevatedJump ? qsTr("管理员窗口：转过去并填好文件名，由你点打开")
                      : window.bar.scopeName.length > 0 ? (window.bar.folderFirst ? qsTr("只搜这个文件夹，Ctrl+Shift+D 也搜其他位置")
                                                                                   : qsTr("只搜这个文件夹，Ctrl+Shift+D 搜索整个电脑"))
                      : window.bar.quickView === DialogBar.FavoritesView ? qsTr("收藏 · 直接打字即可搜索")
                      : window.bar.quickView === DialogBar.RecentView ? qsTr("最近 · 直接打字即可搜索")
                      : window.bar.foldersOnly ? qsTr("搜索文件夹，或输入路径")
                      : window.width < 560 && chip.visible ? qsTr("搜索或输入路径") : qsTr("搜索文件或文件夹，或输入路径")
                color: Theme.faint
                font: input.font
                elide: Text.ElideRight
                visible: input.text.length === 0 && input.preeditText.length === 0
            }
        }

        MouseArea { // right-click: the bar's menu; the left button reaches the box
            anchors.fill: parent
            acceptedButtons: Qt.RightButton
            onClicked: (mouse) => window.openMenu(-1, mapToGlobal(mouse.x, mouse.y))
        }

        Row { // that nothing was found, or a folder to go to; the menu
            id: trailing
            anchors.right: parent.right
            anchors.rightMargin: 6
            anchors.verticalCenter: parent.verticalCenter
            spacing: 2

            Text {
                id: flashLabel
                objectName: "dialogStatusFlash"
                anchors.verticalCenter: parent.verticalCenter
                visible: window.bar.statusFlash.length > 0
                rightPadding: 8
                text: window.bar.statusFlash
                textFormat: Text.PlainText
                color: Theme.accent
                font.pixelSize: Theme.uiCaption
                font.weight: Theme.fontStrong
            }

            Text {
                id: notFound
                anchors.verticalCenter: parent.verticalCenter
                visible: !flashLabel.visible && window.bar.nothingFound && window.typed
                rightPadding: 8
                text: qsTr("没有找到")
                color: Theme.faint
                font.pixelSize: Theme.uiCaption
            }

            Text {
                id: positionLabel
                objectName: "dialogPositionLabel"
                anchors.verticalCenter: parent.verticalCenter
                visible: !flashLabel.visible && window.positionText.length > 0 && !notFound.visible
                         && (!scopeTag.visible || !chip.visible || window.width >= 560)
                rightPadding: 8
                text: window.positionText
                textFormat: Text.PlainText
                color: Theme.faint
                font.pixelSize: Theme.uiCaption
                font.features: ({ "tnum": 1 })
                Accessible.role: Accessible.StaticText
                Accessible.name: window.shownFrom === window.shownTo
                                 ? qsTr("第 %1 项，共 %2 项").arg(window.shownFrom).arg(list.count)
                                 : qsTr("第 %1 到 %2 项，共 %3 项").arg(window.shownFrom).arg(window.shownTo).arg(list.count)
            }

            Item {
                id: chip

                // After the dialog went to the file manager's folder by
                // itself: back to where it was; else to that folder.
                readonly property bool toOrigin: window.bar.originName.length > 0

                visible: !window.bar.copyOnly && !notFound.visible && (toOrigin || window.bar.explorerName.length > 0)
                anchors.verticalCenter: parent.verticalCenter
                width: chipRow.implicitWidth + 16
                height: 32

                Hook { // the style's key, flat until hovered
                    id: chipKey
                    anchors.fill: parent
                    part: Theme.keySurface
                    hovered: chipArea.containsMouse
                    pressed: chipArea.pressed
                    flat: true
                    corner: Theme.largeControlRadius
                    role: "dialog"
                    dpr: window.dpr
                }

                Row {
                    id: chipRow
                    anchors.centerIn: parent
                    anchors.verticalCenterOffset: chipKey.out("contentOffsetY", 0)
                    spacing: 8

                    Glyph {
                        inkScale: chipKey.out("contentScale", 1)
                        anchors.verticalCenter: parent.verticalCenter
                        glyph: chip.toOrigin ? "" : "" // Back, Folder
                        size: 18
                        color: Theme.accent
                    }
                    Text {
                        id: chipText
                        anchors.verticalCenter: parent.verticalCenter
                        width: Math.min(implicitWidth,
                               window.width < 560 && (favButton.visible || recentButton.visible)
                               ? Math.max(64, window.width * 0.22) : Math.max(80, window.width * 0.3))
                        text: chip.toOrigin ? qsTr("回到“%1”").arg(window.bar.originName) : window.bar.explorerName
                        textFormat: Text.PlainText
                        elide: Text.ElideMiddle
                        color: chipKey.out("foreground", Theme.text)
                        font.pixelSize: Theme.uiCaption
                    }
                    Item { // the key that does the same; not where the box would be too short (beside the dialog)
                        visible: !chip.toOrigin && window.bar.jumpHotkey.length > 0
                                 && window.width >= 560 + Math.max(0, width - 56)
                        anchors.verticalCenter: parent.verticalCenter
                        width: keyText.implicitWidth + 10
                        height: Theme.keycapHeight - 2

                        Hook { // the style's key cap (Theme.keyHint): it only tells, never pressed
                            id: capPart
                            anchors.fill: parent
                            part: Theme.keyHint
                            dpr: window.dpr
                        }

                        Text {
                            id: keyText
                            anchors.centerIn: parent
                            anchors.verticalCenterOffset: capPart.out("contentOffsetY", 0)
                            text: window.bar.jumpHotkey
                            color: capPart.out("foreground", Theme.subtext)
                            font.pixelSize: Theme.uiSmall
                        }
                    }
                }

                function press() {
                    if (toOrigin)
                        window.bar.goBack()
                    else
                        window.bar.chooseExplorer()
                }

                Accessible.role: Accessible.Button
                Accessible.name: toOrigin ? chipText.text
                                          : qsTr("转到%1中的“%2”").arg(window.bar.explorerSource).arg(window.bar.explorerName)
                Accessible.onPressAction: press()

                MouseArea {
                    id: chipArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: chip.press()
                }
            }

            ToolIconButton {
                id: favButton
                objectName: "dialogFavoritesButton"
                anchors.verticalCenter: parent.verticalCenter
                visible: window.bar.hasFavorites
                dpr: window.dpr
                glyph: "ph:star"
                activeGlyph: "ph-fill:star"
                active: window.bar.quickView === DialogBar.FavoritesView
                onHoveredChanged: {
                    if (hovered)
                        return
                    if (barTip.mutedButton === favButton)
                        barTip.mutedButton = null
                    if (window.hoverOpened === DialogBar.FavoritesView)
                        window.hoverOpened = -1
                }
                Accessible.role: Accessible.Button
                Accessible.checkable: true
                Accessible.checked: active
                Accessible.name: qsTr("收藏")
                Accessible.onPressAction: clicked()
                onClicked: {
                    barTip.mute(favButton)
                    window.toggleFromButton(DialogBar.FavoritesView)
                }
            }

            ToolIconButton {
                id: recentButton
                objectName: "dialogRecentButton"
                anchors.verticalCenter: parent.verticalCenter
                visible: window.bar.hasRecent
                dpr: window.dpr
                glyph: "ph:clock"
                activeGlyph: "ph-fill:clock"
                active: window.bar.quickView === DialogBar.RecentView
                onHoveredChanged: {
                    if (hovered)
                        return
                    if (barTip.mutedButton === recentButton)
                        barTip.mutedButton = null
                    if (window.hoverOpened === DialogBar.RecentView)
                        window.hoverOpened = -1
                }
                Accessible.role: Accessible.Button
                Accessible.checkable: true
                Accessible.checked: active
                Accessible.name: qsTr("最近")
                Accessible.onPressAction: clicked()
                onClicked: {
                    barTip.mute(recentButton)
                    window.toggleFromButton(DialogBar.RecentView)
                }
            }

            ToolIconButton {
                id: moreButton
                objectName: "dialogMoreButton"
                anchors.verticalCenter: parent.verticalCenter
                dpr: window.dpr
                glyph: "ph:dots-three"
                active: window.menuOpen && window.contextMenu.row < 0
                onHoveredChanged: if (!hovered && barTip.mutedButton === moreButton) barTip.mutedButton = null
                Accessible.role: Accessible.ButtonMenu
                Accessible.name: qsTr("更多")
                Accessible.onPressAction: press()
                function press() {
                    barTip.mute(moreButton)
                    window.openMenu(-1, mapToGlobal(width - 240, height + 2))
                }
                onClicked: press()
            }
        }
    }

    Hook { // between the box and the list (the style's seam)
        visible: window.bar.rows > 0 || window.groupStripHeight > 0 || window.asking
        y: window.bar.listAbove ? window.extraHeight - height : window.bar.barHeight
        width: window.width
        height: Theme.edge(window.dpr)
        part: Theme.separator
        dpr: window.dpr
    }

    Item { // compact pills over the list: the favorite groups, or 最近's folders and files
        id: dialogGroupBar
        objectName: "dialogFavoriteGroupBar"
        visible: window.groupStripHeight > 0
        y: window.bar.listAbove ? 0 : window.bar.barHeight + 1
        width: window.width
        height: window.groupStripHeight

        FavoriteGroupStrip {
            objectName: "dialogFavoriteGroupStrip"
            readonly property bool recent: window.bar.quickView === DialogBar.RecentView
            x: 12
            y: 2
            width: Math.max(0, parent.width - 24)
            height: Math.max(0, parent.height - 4)
            groups: recent ? window.bar.recentGroups : window.bar.favoriteGroups
            current: recent ? window.bar.recentGroup : window.bar.favoriteGroup
            firstIsAll: !recent
            dpr: window.dpr
            // Up by hover, the pills pick as the buttons above them do; not
            // with the list above, which moves them as it changes height.
            hoverSelects: window.bar.peeking && !window.active && !window.bar.listAbove
            onSelected: (groupId) => {
                if (recent)
                    window.bar.recentGroup = groupId
                else
                    window.bar.favoriteGroup = groupId
            }
        }
    }

    Item { // the rows are guesses (bar.approximateNote): in the body's size and colour on a tag's fill, the answer with a colour under it; a gray line was read past and the rows taken for hits
        id: guessNote
        objectName: "dialogApproximateNote"
        visible: window.noteHeight > 0
        y: window.bar.listAbove ? 0 : window.bar.barHeight + 1
        width: window.width
        height: window.noteHeight
        Accessible.role: Accessible.StaticText
        Accessible.name: window.bar.approximateLead + " " + window.bar.approximateNote

        Rectangle {
            anchors.fill: parent
            anchors.leftMargin: Theme.rowInset
            anchors.rightMargin: Theme.rowInset
            anchors.topMargin: 2
            anchors.bottomMargin: 2
            radius: Theme.smallControlRadius
            color: Theme.tagFill
        }

        Rectangle { // the answer (没找到) with a colour under it: white words on accentFill
            id: noteLead
            objectName: "dialogApproximateLead"
            anchors.left: parent.left
            anchors.leftMargin: Theme.rowInset + 5
            anchors.verticalCenter: parent.verticalCenter
            width: noteLeadText.implicitWidth + 16
            height: Math.min(parent.height - 8, noteLeadText.implicitHeight + 6)
            radius: Theme.smallControlRadius
            color: Theme.accentFill

            Text {
                id: noteLeadText
                anchors.centerIn: parent
                text: window.bar.approximateLead
                textFormat: Text.PlainText
                color: Theme.accentText
                font.pixelSize: Theme.uiBody
                font.weight: Theme.fontStrong
                Accessible.ignored: true
            }
        }

        Text {
            objectName: "dialogApproximateText"
            anchors.left: noteLead.right
            anchors.leftMargin: 8
            anchors.right: parent.right
            anchors.rightMargin: Theme.rowInset + 10
            anchors.verticalCenter: parent.verticalCenter
            text: window.bar.approximateNote
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: Theme.text
            font.pixelSize: Theme.uiBody
            Accessible.ignored: true
        }
    }

    Item { // asks once: go by itself as a dialog opens, as the user comes back to it, or not
        id: ask
        visible: window.asking
        y: window.bar.listAbove ? 0 : window.bar.barHeight + 1
        width: window.width
        height: window.bar.askHeight - 1

        Text {
            anchors.left: parent.left
            anchors.leftMargin: 14
            anchors.right: answers.left
            anchors.rightMargin: 10
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("以后自动转到%1的文件夹？").arg(window.bar.explorerSource)
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: Theme.subtext
            font.pixelSize: Theme.uiCaption
        }

        Row {
            id: answers
            anchors.right: parent.right
            anchors.rightMargin: 6
            anchors.verticalCenter: parent.verticalCenter
            spacing: 2

            Repeater {
                // [what it says, the answer]: the first two turn it on
                model: [[qsTr("打开时就转"), "open"], [qsTr("切回来时再转"), "back"], [qsTr("不用"), ""]]

                Item {
                    id: answer

                    required property var modelData

                    width: answerText.implicitWidth + 16
                    height: Theme.chipHeight
                    Accessible.role: Accessible.Button
                    Accessible.name: answerText.text
                    Accessible.onPressAction: window.bar.answerAutoJump(answer.modelData[1])

                    Hook { // the style's key, flat until hovered
                        id: answerKey
                        anchors.fill: parent
                        part: Theme.keySurface
                        hovered: answerArea.containsMouse
                        pressed: answerArea.pressed
                        flat: true
                        corner: Theme.largeControlRadius
                        role: "dialog"
                        dpr: window.dpr
                    }

                    Text {
                        id: answerText
                        anchors.centerIn: parent
                        anchors.verticalCenterOffset: answerKey.out("contentOffsetY", 0)
                        text: answer.modelData[0]
                        color: answer.modelData[1].length > 0 ? Theme.accent : Theme.subtext
                        font.pixelSize: Theme.uiCaption
                    }

                    MouseArea {
                        id: answerArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: window.bar.answerAutoJump(answer.modelData[1])
                    }
                }
            }
        }
    }

    ListView {
        id: list
        objectName: "dialogResults"
        visible: window.bar.rows > 0
        y: window.bar.listAbove ? window.stripHeight : window.bar.barHeight + 1 + window.stripHeight
        width: window.width
        height: Math.max(0, window.listHeight - 1)
        topMargin: 4
        bottomMargin: 4
        clip: true
        model: window.bar.results
        boundsBehavior: Flickable.StopAtBounds
        // The current row's highlight, one for the whole list: it jumps, or
        // slides as the style says (Theme.rowSlide).
        highlightMoveDuration: Theme.rowSlide
        highlightMoveVelocity: -1
        highlightResizeDuration: 0
        highlightResizeVelocity: -1
        highlight: Item {
            id: currentHighlight
            width: list.width
            visible: list.currentItem !== null
            transform: ScrollPixelAlignment { // on whole device pixels, as the rows
                view: list
                viewY: list.y
                itemY: currentHighlight.y
                dpr: window.dpr
            }

            Hook {
                anchors.fill: parent
                anchors.leftMargin: Theme.rowInset
                anchors.rightMargin: Theme.rowInset
                anchors.topMargin: Theme.edge(window.dpr)
                anchors.bottomMargin: Theme.edge(window.dpr)
                part: Theme.rowHighlight
                current: true
                selected: true
                position: list.currentItem !== null ? list.currentItem.y : 0
                role: "list"
                dpr: window.dpr
            }
        }
        function stopScrolling() {
            wheelScroll.cancel()
            cancelFlick()
        }
        ListWheelScroll {
            id: wheelScroll
            view: list
            animate: SystemTheme.animations
            snapRows: true
        }
        function reveal(index: int) {
            if (index < 0 || index >= count)
                return
            positionViewAtIndex(index, ListView.Contain)
            if (index === 0)
                contentY = originY - topMargin
        }
        onCurrentIndexChanged: window.bar.chooseRow(currentIndex)
        onContentYChanged: nameTip.dismiss() // scrolled: another row under the pointer
        Accessible.role: Accessible.List
        Accessible.name: placeholder.text

        delegate: DialogBarRow {
            id: rowItem
            width: list.width
            height: window.bar.rowHeight
            dpr: window.dpr
            showModified: window.bar.showModified
            hint: window.numberOf(index)
            hintLetter: window.letterOf(index)
            hintArmed: numberHints.jumping
            hintJumpKey: numberHints.jumpKeyName
            hintOpacity: numberHints.hintOpacity
            hintOffsetY: window.hintOffsetY
            reserveHintSpace: (window.numberKey >= 0 && window.bar.numberHints !== "off") || window.bar.letterJump
            hintModifier: window.numberModifier
            hintTaken: rowItem.hint > 0 && !window.numberUsable(rowItem.hint)
            // ListView's default delegate z is 1 (above highlightItem at z 0);
            // raise active-hint rows to 2 during smooth gliding so hints stay on top.
            z: window.hintOffsetY !== 0 && (rowItem.hint > 0 || rowItem.hintLetter.length > 0) ? 2 : 1
            canOpen: window.bar.canOpen
            copyOnly: window.bar.copyOnly
            nameTip: nameTip
            tipHost: window.bar
            // On whole device pixels wherever the list has scrolled to (see
            // Main.qml). Below the bar the rows start at 49 logical pixels:
            // at 150 % on a half pixel even before any scrolling.
            transform: ScrollPixelAlignment {
                view: list
                viewY: list.y
                itemY: rowItem.y
                dpr: window.dpr
            }
            // On the current row while typing: a key that does more with it.
            tag: {
                if (window.bar.copyOnly && rowItem.current)
                    return qsTr("Enter 复制路径")
                if (window.bar.elevatedJump && rowItem.current && !rowItem.isDir)
                    return qsTr("Enter 转到所在文件夹")
                if (window.typed && rowItem.current) {
                    // An app's program (scalc.exe): which app it is says more than the keys, the same on every file.
                    if (rowItem.index < window.bar.appPrograms)
                        return window.bar.tags[rowItem.index] ?? ""
                    if (!rowItem.isDir && window.bar.canOpen)
                        return qsTr("Enter 打开 · Ctrl+Enter 转到")
                    if (rowItem.isDir && rowItem.path !== window.bar.browsedFolder)
                        return qsTr("Tab 展开")
                }
                return window.bar.tags[rowItem.index] ?? ""
            }
            onClicked: (index, goOnly) => window.bar.choose(index, !goOnly) // as Enter, as Ctrl+Enter
            onMenuRequested: (index, globalPos) => window.openMenu(index, globalPos)
            onPreviewRequested: (index) => window.rowPreviewRequested(index)
            onHoverMoved: (index, globalPos) => window.rowHoverMoved(index, globalPos)
        }
    }

    ListScrollBar {
        id: scrollBar
        objectName: "dialogListScrollBar"
        dpr: window.dpr
        visible: list.visible && scrollable
        flickable: list
        x: window.width - width
        y: list.y
        height: list.height
    }

    // While the menu is open, a press anywhere else closes it (a right click
    // on a row then opens that row's).
    MouseArea {
        anchors.fill: parent
        enabled: window.menuOpen
        acceptedButtons: Qt.AllButtons
        onPressed: (mouse) => {
            window.closeMenu()
            mouse.accepted = mouse.button !== Qt.RightButton
        }
        onWheel: (wheel) => window.closeMenu()
    }

    Loader {
        id: menuLoader
        active: false
        sourceComponent: ContextMenu {
            host: window.bar
            onTriggered: (row, action) => window.bar.trigger(row, action)
        }
    }

    WindowEdge {
        id: windowEdge
        fill: Theme.background
    }

    component ToolIconButton : Item {
        id: btn

        required property real dpr
        property string glyph
        property string activeGlyph
        property bool active: false
        readonly property bool hovered: btnArea.containsMouse
        readonly property bool pressed: btnArea.pressed

        signal clicked()

        width: 32
        height: 32

        Hook { // the style's key, flat until hovered; lit while its view or menu is open
            id: btnKey
            anchors.fill: parent
            part: Theme.keySurface
            hovered: btnArea.containsMouse
            pressed: btnArea.pressed
            flat: true
            corner: Theme.largeControlRadius
            role: "dialog"
            current: btn.active
            dpr: btn.dpr
        }

        Glyph {
            anchors.centerIn: parent
            anchors.verticalCenterOffset: btnKey.out("contentOffsetY", 0)
            inkScale: btnKey.out("contentScale", 1)
            glyph: btn.active && btn.activeGlyph.length > 0 ? btn.activeGlyph : btn.glyph
            size: 18
            color: btnKey.out("foreground", btnArea.containsMouse ? Theme.text : Theme.subtext)
        }

        MouseArea {
            id: btnArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: btn.clicked()
        }
    }
}
