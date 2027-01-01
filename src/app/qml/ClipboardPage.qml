pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// The clipboard window's page (Win+V, ClipboardWindow.qml): a search field,
// the categories and groups, the history, hints below; the current entry in
// full on the right when asked for (a click on the row, Alt+P, → at the end
// of the search). A brief hover opens a separate, temporary preview. A row's paste
// button or a double click pastes it into the program that was in front,
// as Enter does; Shift+Enter the other way (as plain text, or kept formatted
// when plain is the usual: Clipboard.pastePlain), Alt+1…9 the first nine rows, Ctrl/Shift pick
// several, Tab switches categories. Opened from a field of Win顺's own (a
// search box, which it drops down under), it pastes into that field, and Esc
// goes back to it (Clipboard). Over another program that keeps the focus,
// the keys come from App (KeyRouter) to the item with the focus here, as the
// window's own would.
// From the top the sections go: the search field, the categories, the
// history, the hints; with clipboard.searchFar the history first, then the
// categories and the search field, the rows by the caret it opens under.
// Opened over the caret (or box: above), with clipboard.flipAbove they go
// from the bottom up, from the caret too, the history's newest entry by it
// (GitHub #38); the arrow keys go the way they point.
Item {
    id: page

    required property var clipboard
    property bool controllerEventsEnabled: true
    required property WindowFrame frame
    property int rows: 8 // the list shows this many (ClipboardWindow.qml: what fits below)
    property int listWidth: width // the list's part; the preview takes the rest
    property bool previewOpen: false
    property bool previewMade: false
    onPreviewOpenChanged: if (previewOpen) previewMade = true
    readonly property ClipPreview preview: previewLoader.item // no `as`: null with a second engine (docs/pitfalls)
    readonly property ClipTextEditor textEditor: textEditorLoader.item
    property bool above: false // over the caret or box it opens by (ClipboardWindow: Placement.above)

    property int previewWidth: 400 // as the window has it (ClipboardWindow.qml)
    property bool previewSizing: false // its edge is being dragged
    property bool findingGroup: false
    property string groupQuery
    property bool syncingSearch: false
    // The search box shown (设置 › 剪贴板 › 显示搜索框), or naming a group to
    // find. Hidden, the field stays the one the keys go to (arrows, Enter,
    // Ctrl+… and the rest), read-only: typed letters search nothing, and bare
    // 1–9 directly paste visible rows when number keys are on (#936).
    readonly property bool fieldShown: clipboard.searchBox || findingGroup
    readonly property bool directDigits: !fieldShown && numberKey >= 0 && !tabs.naming && editingId === 0
    // A program is being named in the search ("@", "@wx"; GitHub #598): its
    // choices take the categories' row (ClipSources), but not from a name
    // or a note being typed there.
    readonly property bool choosingSource: clipboard.namingSource && !findingGroup && !tabs.naming
    readonly property var currentCategory: clipboard.categories[clipboard.category] ?? ({})

    function syncSearch() {
        const text = findingGroup ? groupQuery : clipboard.query
        if (input.text === text) return
        syncingSearch = true
        input.text = text
        syncingSearch = false
    }
    function beginGroupSearch() {
        previewClickTimer.stop()
        clearHover()
        closeContextMenu()
        tabs.stopNaming()
        groupQuery = clipboard.query
        findingGroup = true
        focusSearch()
        input.selectAll()
    }
    function cancelGroupSearch() {
        findingGroup = false
        focusSearch()
    }
    function enterGroup(group) {
        if (clipboard.enterGroup(group)) {
            clipboard.query = "" // also update the independent display before its next state frame
            findingGroup = false
            focusSearch()
        }
    }
    // Tab while a program is being named: the next of those shown (the first
    // when none is named in full yet), Shift+Tab the one before.
    function cycleSource(delta) {
        const choices = clipboard.sourceChoices
        if (choices.length === 0)
            return
        const at = choices.findIndex(choice => choice.chosen)
        const next = at < 0 ? (delta > 0 ? 0 : choices.length - 1) : (at + delta + choices.length) % choices.length
        if (next !== at)
            clipboard.chooseSource(choices[next].word)
    }
    onFindingGroupChanged: syncSearch()
    onGroupQueryChanged: if (findingGroup) syncSearch()

    signal previewOpening() // just before: the window sizes it (ClipboardWindow.qml)
    signal previewResizing(int wanted) // the edge dragged: the width asked for
    signal previewResized() // ... let go
    signal previewWidthReset() // ... double clicked: the default

    // The window's, read once here and passed down (GitHub #111).
    readonly property real dpr: Screen.devicePixelRatio
    // Its own 界面大小 (Settings 剪贴板大小). Made on its own and pointed at:
    // written `metrics: UiScale {}`, this file did not compile once the settings
    // window's engine had loaded UiScale, and the clipboard window never came
    // (docs/pitfalls).
    UiScale { id: ownScale; size: page.clipboard.uiSize }
    readonly property UiScale metrics: ownScale
    readonly property int rowHeight: page.metrics.rowHeight // what the window's height is counted in
    // A picture's row: its thumbnail larger (ClipRow), larger still with "large";
    // with "small" a row like any other.
    readonly property int pictureRowHeight: clipboard.pictureSize === "large" ? 142
        : clipboard.pictureSize === "small" ? rowHeight : 80
    // Opened from a field of Win顺's own: Enter pastes there, Esc goes back.
    readonly property bool intoField: clipboard.fieldName.length > 0
    readonly property string pasteLabel: intoField ? qsTr("粘贴到%1").arg(clipboard.fieldName) : qsTr("粘贴")
    // 简洁样式 (Clipboard.simple): the rows what was copied alone (ClipRow),
    // the top row without its buttons (Ctrl+T, Alt+P, Ctrl+G stay), and the
    // footer only while it has something to say: a passing message, rows
    // picked (what joins them), letting go of the hotkey pastes, nothing
    // recorded. It then takes its room from the list; the window keeps its
    // height, which never counts it.
    readonly property bool simple: clipboard.simple
    readonly property bool footerShown: !simple || selectedCount > 0 || clipboard.flashing || !clipboard.recording || holdNote.shown
                                        || clipboard.spotOffered
    // Everything but the rows.
    readonly property int chromeHeight: header.height + tabs.implicitHeight + 1 + 8 + (simple ? 0 : footer.implicitHeight)

    implicitHeight: chromeHeight + rows * rowHeight

    // Upside down: the end by the caret is the bottom, the list's first row
    // there too (BottomToTop).
    readonly property bool flipped: above && clipboard.flipAbove
    // How far each section starts from the end they go out from (the top;
    // flipped, the bottom), in their order (see above). The line between the
    // categories and the history keeps between them; the footer has its own
    // line on its inner edge. The sizes are the same in every order: the
    // window's height, which Placement refits it by, never follows the order.
    readonly property real headerFrom: clipboard.searchFar ? body.height + 1 + tabs.height : 0
    readonly property real tabsFrom: clipboard.searchFar ? body.height + 1 : header.height
    readonly property real lineFrom: clipboard.searchFar ? body.height : header.height + tabs.height
    readonly property real bodyFrom: clipboard.searchFar ? 0 : header.height + tabs.height + 1
    readonly property real footerFrom: header.height + tabs.height + 1 + body.height
    // ... as a y, for a section that tall.
    function placed(from: real, size: real): real {
        return flipped ? height - from - size : from
    }
    // ↑ in rows: toward the first row; flipped, away from it.
    readonly property int rowUp: flipped ? 1 : -1

    function focusSearch() {
        input.forceActiveFocus()
    }
    function selectFirst() {
        pointerKeys.keysMoved() // opened, or other rows under a pointer that did not move
        list.stopScrolling()
        if (list.count > 0)
            list.currentIndex = 0
        // After rows went and came in place (ClipModel::setRows) the view
        // stops with the first row at the very top, its top margin scrolled
        // off; the true start is the margin above the origin. Flipped, it
        // stops with the bottom margin off just as well (list.restY).
        list.positionViewAtBeginning()
        list.contentY = list.restY()
    }
    // The clipboard's hotkey held (GitHub #107): on the entry its steps are
    // on (Clipboard.heldRow), wherever the list moved it.
    function selectHeld(row: int) {
        pointerKeys.keysMoved()
        selectionAnchor = -1
        list.currentIndex = row
        list.reveal(row)
    }
    function windowHidden() {
        cancelEntryDrag()
        findingGroup = false
        pictureViewOpen = false
        closePreview(clipboard.previewRestore) // kept for next time, if asked to (Settings::clipboardPreviewRestore)
        list.stopScrolling()
        numberHints.closed()
        closeContextMenu() // its window kept: made anew, it would draw its first frame again
        tabs.stopNaming()
    }

    // Left-button drag of an entry: inside the window it targets the group tabs
    // (全部 leaves a group, 固定/custom groups move there, + names a new group);
    // once the pointer leaves the window it hands off to Clipboard::dragOut.
    property int entryDragRow: -1
    property real entryDragClipId: 0
    property int entryDragCount: 0
    property int entryDragKind: 0
    property bool entryDragPinned: false
    property string entryDragGroupName: ""
    property string entryDragLabel: ""
    property point entryDragPos: Qt.point(0, 0)
    property point entryDragScenePos: Qt.point(0, 0)
    property var entryDropTarget: null
    readonly property bool entryDragActive: entryDragRow >= 0

    function resolveEntryDragRow(): int {
        if (entryDragRow < 0)
            return -1
        if (clipboard.items.idAt(entryDragRow) === entryDragClipId)
            return entryDragRow
        const limit = Math.min(clipboard.items.count, 100)
        for (let i = 0; i < limit; ++i) {
            if (clipboard.items.idAt(i) === entryDragClipId)
                return i
        }
        return -1
    }
    function canAcceptEntryDrop(tabIndex: int, tabData): bool {
        if (!tabData)
            return false
        const cur = page.currentCategory
        if ((cur.group ?? 0) > 0 && tabData.group === cur.group)
            return false
        if (entryDragCount <= 1) {
            if (tabData.group === 0)
                return entryDragPinned || entryDragGroupName.length > 0
            if (tabData.pinned)
                return !entryDragPinned
            return entryDragPinned || entryDragGroupName !== tabData.title
        }
        if (tabData.group === 0)
            return (cur.group ?? 0) > 0 || entryDragPinned || entryDragGroupName.length > 0
        return true
    }
    function beginEntryDrag(rowItem, scenePos: point) {
        clearHover()
        closeContextMenu()
        list.stopScrolling()
        const isPicked = selectedCount > 1 && rowItem.order > 0
        entryDragRow = rowItem.index
        entryDragClipId = rowItem.clipId
        entryDragCount = isPicked ? selectedCount : 1
        entryDragKind = rowItem.kind
        entryDragPinned = rowItem.pinned
        entryDragGroupName = rowItem.groupName
        entryDragLabel = rowItem.spoken.replace(/\s+/g, " ").trim().slice(0, 48)
        updateEntryDrag(scenePos)
    }
    function updateEntryDrag(scenePos: point) {
        if (!entryDragActive)
            return
        entryDragScenePos = scenePos
        const p = page.mapFromItem(null, scenePos.x, scenePos.y)
        if (p.x < 0 || p.x > page.width || p.y < 0 || p.y > page.height) {
            const targetRow = resolveEntryDragRow()
            cancelEntryDrag()
            if (targetRow >= 0)
                clipboard.dragOut(targetRow)
            return
        }
        entryDragPos = p
        entryDropTarget = tabs.hitEntryDrop(scenePos, (i, data) => page.canAcceptEntryDrop(i, data))
    }
    function finishEntryDrag(commit: bool) {
        const target = entryDropTarget
        const rowIdx = commit ? resolveEntryDragRow() : -1
        cancelEntryDrag()
        if (!commit || !target || rowIdx < 0)
            return
        if (target.kind === "new")
            clipboard.groupNameRequested(rowIdx, 0)
        else if (target.kind === "tab")
            clipboard.moveToGroup(rowIdx, target.group)
    }
    function cancelEntryDrag() {
        entryDragRow = -1
        entryDragClipId = 0
        entryDragCount = 0
        entryDragPinned = false
        entryDragGroupName = ""
        entryDragLabel = ""
        entryDropTarget = null
        tabs.clearEntryDrop()
    }

    // Several rows: Ctrl+click toggles one, Shift+click or Shift+arrows take
    // the rows from the anchor (where the range started) to here.
    property int selectionAnchor: -1
    readonly property int selectedCount: clipboard.items.selectedCount
    readonly property int keptLeft: clipboard.items.keptLeft // what a second Ctrl+A adds
    function moveSelection(delta) {
        pointerKeys.keysMoved() // the keys are for this row now, not one under a pointer left where it was
        if (list.count > 0) {
            list.currentIndex = Math.max(0, Math.min(list.count - 1, list.currentIndex + delta))
            list.reveal(list.currentIndex)
        }
        selectionAnchor = -1
    }
    function toggleRow(index) {
        clipboard.toggleSelected(index)
        list.currentIndex = index
        list.reveal(index)
        selectionAnchor = index
    }
    function selectTo(index, add) {
        if (list.count === 0 || index < 0)
            return
        if (selectionAnchor < 0 || selectionAnchor >= list.count)
            selectionAnchor = Math.max(0, list.currentIndex)
        clipboard.selectRange(selectionAnchor, index, add)
        list.currentIndex = index
        list.reveal(index)
    }
    function extendSelection(delta) {
        pointerKeys.keysMoved()
        if (list.count > 0)
            selectTo(Math.max(0, Math.min(list.count - 1, list.currentIndex + delta)), false)
    }
    // The number keys (Clipboard.numberKeys): Alt+1... pastes the rows shown,
    // counted from the first one at least half in view (ShownRows); showing
    // their hints never changes which keys paste them.
    readonly property int numberKey: clipboard.numberKeys === "alt" ? Qt.Key_Alt
                                   : clipboard.numberKeys === "ctrl" ? Qt.Key_Control : -1
    function presentNumberHints() { numberHints.presented() }
    function cancelNumberHints() { numberHints.cancelOpen() }

    NumberHints {
        id: numberHints
        objectName: "clipboardNumberHints"
        mode: page.clipboard.numberHints
        key: page.numberKey
        // Over another app the existing KeyRouter delivers modifier keys too.
        listening: page.visible && (page.Window.active || page.clipboard.keysRouted) && !page.menuOpen
        forceShow: page.directDigits
        // 字母直达 (GitHub #175); not while a group is looked for or an entry's words are changed.
        jumpEnabled: page.clipboard.letterJump && !page.findingGroup && page.editingId === 0
        // 打开即直达 (Settings::letterJumpClipboardOnOpen): it opens emptied (onShown);
        // anything typed before the letters come is a search.
        startOnOpen: page.clipboard.letterJumpOnOpen && page.clipboard.query.length === 0
        openDelayMs: page.clipboard.letterJumpOnOpenDelayMs
        composing: input.inputMethodComposing
        hasRows: list.count > 0
        trigger: page.clipboard.letterJumpKey
        letters: page.clipboard.letterJumpKeys
    }
    // A click while an opening waits for its letters (自动直达延迟): done by
    // hand, as a key typed; the letters do not come after it. Over everything
    // (the box takes a press, and a handler under it never sees one) and
    // passive: the press goes on to what is under it.
    Item {
        anchors.fill: parent
        z: 1000
        PointHandler {
            acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
            onActiveChanged: if (active) numberHints.cancelOpen()
        }
    }
    ShownRows {
        id: shownRows
        view: list
        tracking: numberHints.hintOpacity > 0 || numberHints.jumping // not per frame of a scroll while nothing shows
        span: numberHints.lettersShown ? numberHints.letters.length : 9 // a letter each, past the ninth row too
    }
    // A key while the letters show: a letter pastes its row (a picked one:
    // all the picked ones, as Enter or a click does), and is taken.
    // Shift+letter picks its row or lets it go, as Ctrl+click, and the
    // letters stay for the next one: rows put together with the keyboard
    // alone (GitHub #357), then pasted with Enter. Anything else puts the
    // numbers back and is that key as ever (Esc only puts them back, unless
    // they came with the opening: then Esc closes, as it would have).
    function letterKey(event) {
        if (!numberHints.jumping || [Qt.Key_Shift, Qt.Key_Control, Qt.Key_Alt, Qt.Key_Meta].includes(event.key))
            return false
        const offset = (event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier)) === 0
            ? numberHints.offsetOf(event) : -1
        const row = offset >= 0 ? shownRows.rowOf(offset + 1) : -1
        if (offset >= 0 && (event.modifiers & Qt.ShiftModifier)) {
            if (row >= 0 && !event.isAutoRepeat)
                toggleRow(row)
            return true
        }
        const escTaken = !numberHints.jumpedOnOpen
        numberHints.leave()
        if (offset >= 0) {
            if (row >= 0 && !event.isAutoRepeat) {
                list.currentIndex = row
                if (selectedCount > 0 && clipboard.items.isSelected(row)) {
                    clipboard.paste(row, false)
                } else {
                    if (selectedCount > 0)
                        clipboard.clearSelection()
                    clipboard.quickPaste(row, false)
                }
            }
            return true
        }
        return event.key === Qt.Key_Escape && escTaken
    }
    // A chord that is one of Win顺's own shortcuts stays that (Clipboard.numberKeysLeft):
    // the row still shows it, struck through (ClipRow.hintTaken).
    function numberUsable(number) {
        return (clipboard.numberKeysLeft & (1 << number)) === 0
    }
    readonly property int numberModifier: numberKey === Qt.Key_Alt ? Qt.AltModifier
                                        : numberKey === Qt.Key_Control ? Qt.ControlModifier : -1
    // The modifiers of the hotkey held (Clipboard.holdKeys, "Ctrl+Shift"); 0
    // for none and for one with Win, whose digits are the taskbar's.
    readonly property int holdModifiers: {
        const keys = clipboard.holdKeys.split("+")
        if (keys.includes("Win"))
            return 0
        return (keys.includes("Ctrl") ? Qt.ControlModifier : 0) | (keys.includes("Alt") ? Qt.AltModifier : 0)
            | (keys.includes("Shift") ? Qt.ShiftModifier : 0)
    }

    // What the keys act on: the picked rows (-1) if any, else the current one,
    // the pointer's taken first (takePointerRow).
    function takeTargetRow() {
        takePointerRow()
        return selectedCount > 0 ? -1 : list.currentIndex
    }
    // The keys for an entry (Enter, Ctrl+C, Delete, the preview's, Space, an
    // action's own, the menu key; not the arrows, which go from the
    // keyboard's row) are for the entry the hand is on when the mouse moved
    // after the keyboard last did: the row under the pointer, or the one a
    // preview shows with the pointer in it. Else for the keyboard's. That
    // row becomes the current one first, so the highlight says which entry
    // the key took. Picked rows stay the keys'. As in the search window
    // (Main.qml takePointerRow); the list itself still never moves under the
    // pointer (#174).
    PointerAfterKeys {
        id: pointerKeys
    }
    function takePointerRow() {
        const pointer = pointerKeys.moved()
        pointerKeys.keysMoved() // pressed again where it is: the same row
        if (pointer === undefined || selectedCount > 0 || findingGroup || list.count === 0)
            return
        const p = list.mapFromGlobal(pointer.x, pointer.y)
        const overPreview = (hoverLoader.item?.hovered ?? false)
            || (preview !== null && preview.visible && preview.contains(preview.mapFromGlobal(pointer.x, pointer.y)))
        const row = p.x >= 0 && p.y >= 0 && p.x < list.width && p.y < list.height
            ? list.indexAt(p.x + list.contentX, p.y + list.contentY)
            : overPreview ? previewIndex : -1
        if (row >= 0 && row < list.count)
            list.currentIndex = row
    }

    // The preview, of the row asked about; asked about the row it shows (or
    // with nothing to show), it closes. Explicit previews last this opening,
    // or come back the next time with clipboard.previewRestore.
    function togglePreview(index) {
        previewClickTimer.stop()
        if (previewOpen && (index === list.currentIndex || index < 0 || index >= list.count)) {
            closePreview()
        } else if (index >= 0 && index < list.count) {
            list.currentIndex = index
            showPreview()
            clipboard.previewOpen = true
        }
    }
    function showPreview() {
        clearHover()
        if (!previewOpen)
            previewOpening()
        previewOpen = true
    }
    // `keepWanted`: closed with the window, it opens again with it (onPlaced).
    function closePreview(keepWanted) {
        previewClickTimer.stop()
        clearHover()
        if (editingId > 0) { // closed over the words being changed: they are there the next time
            draftId = editingId
            draftText = textEditor ? textEditor.text : draftText
            editingId = 0
            editOpenedPreview = false
        }
        previewOpen = false
        if (!keepWanted)
            clipboard.previewOpen = false
    }

    // A picture large beside the window (ClipPictureViewer, GitHub #414): the
    // preview's (a copied picture, or one copied picture file's), else the
    // current row's. It follows them, and goes on a row with none.
    property bool pictureViewOpen: false
    // Hidden at once by its binding; let go a turn later (a Loader only
    // deletes a window later, and leaves it on the screen until then).
    onPictureViewOpenChanged: {
        if (pictureViewOpen)
            pictureViewLoader.active = true
        else
            Qt.callLater(() => { if (!pictureViewOpen) pictureViewLoader.active = false })
    }
    readonly property var viewedInfo: pictureViewOpen && list.count > 0 && previewRevision >= 0
        ? (previewOpen && preview ? preview.info : clipboard.preview(list.currentIndex)) : ({})
    readonly property FilePreview viewedFile: pictureViewOpen && fileView.shown ? clipboard.filePreview : null
    readonly property bool viewedFilePicture: viewedFile !== null && viewedFile.kind === FilePreview.Picture
    readonly property bool viewedFileLoading: viewedFile !== null && viewedFile.kind === FilePreview.Loading
    readonly property string viewedSource: viewedFilePicture ? viewedFile.imageUrl
        : (viewedInfo.kind ?? -1) === 4 && !(viewedInfo.masked ?? false) ? (viewedInfo.image ?? "") : ""
    onViewedSourceChanged: Qt.callLater(() => {
        if (pictureViewOpen && viewedSource.length === 0 && !viewedFileLoading)
            pictureViewOpen = false
    })
    // Open or close it; false: there is no picture to show (the key goes on).
    function togglePictureView(): bool {
        if (pictureViewOpen) {
            pictureViewOpen = false
            return true
        }
        // The preview follows the pointer's row: asked for there, the picture
        // is that row's, which becomes the current one. Left the pointer's
        // alone, the preview went back to the current row as soon as the
        // pointer moved on to the picture, and took the picture with it (#414).
        if (hoverIndex >= 0 && hoverIndex < list.count)
            list.currentIndex = hoverIndex
        pictureViewOpen = true
        if (viewedSource.length === 0 && !viewedFileLoading)
            pictureViewOpen = false
        return pictureViewOpen
    }
    Loader {
        id: pictureViewLoader
        active: false
        sourceComponent: Component {
            ClipPictureViewer {
                readonly property Window clipWindow: page.Window.window
                host: clipWindow
                popupHost: page.clipboard
                open: page.pictureViewOpen && clipWindow !== null && clipWindow.visible
                hostRect: clipWindow ? Qt.rect(clipWindow.x, clipWindow.y, clipWindow.width, clipWindow.height) : Qt.rect(0, 0, 0, 0)
                listWidth: page.previewOpen ? page.listWidth : page.width
                availableArea: page.frame.availableArea(page)
                source: page.viewedSource
                pixels: page.viewedFilePicture ? page.viewedFile.imageSize
                                               : Qt.size(page.viewedInfo.width ?? 0, page.viewedInfo.height ?? 0)
                animated: !page.viewedFilePicture && (page.viewedInfo.animated ?? false)
                caption: page.viewedFilePicture ? page.viewedFile.summary : (page.viewedInfo.size ?? "")
                onCloseRequested: page.pictureViewOpen = false
            }
        }
    }

    function requestRowPreview(index) {
        previewClickTimer.close = previewOpen && index === list.currentIndex
        list.currentIndex = index
        list.reveal(index)
        previewClickTimer.restart()
    }
    Timer {
        id: previewClickTimer
        property bool close: false
        interval: Application.styleHints.mouseDoubleClickInterval
        onTriggered: {
            if (close) {
                page.closePreview()
            } else {
                page.showPreview()
                page.clipboard.previewOpen = true
            }
        }
    }

    // Hover follows a manual preview or opens a separate compact window.
    // The list and keyboard selection never move under the pointer (#174).
    property int hoverIndex: -1 // -1: the current row
    property int hoverCandidate: -1
    readonly property bool hoverEnabled: previewOpen || (clipboard.hoverPreview ?? true)
    onHoverEnabledChanged: if (!hoverEnabled) clearHover()
    property bool hoverShown: false
    property rect hoverRect: Qt.rect(0, 0, 0, 0)
    property point hoverPos: Qt.point(-1, -1) // the last real mouse move, global
    // The row the preview shows; out of range (rows went) counts as none.
    readonly property int previewIndex: hoverIndex >= 0 && hoverIndex < list.count ? hoverIndex : list.currentIndex
    function clearHover() {
        hoverTimer.stop()
        hoverLeaveTimer.stop()
        hoverShown = false
        hoverIndex = -1
        hoverCandidate = -1
        previewAim.forget()
    }
    // The preview beside the rows, on the screen; empty with none.
    function previewArea(): rect {
        const floating = hoverLoader.item
        if (floating && floating.visible)
            return Qt.rect(floating.x, floating.y, floating.width, floating.height)
        if (!previewOpen || !preview || !preview.visible)
            return Qt.rect(0, 0, 0, 0)
        const at = preview.mapToGlobal(0, 0)
        return Qt.rect(at.x, at.y, preview.width, preview.height)
    }
    PointerAim { id: previewAim }
    function hoverRow(index: int, globalPos: point) {
        // A wheel moving rows under a still mouse sends the same position.
        if (!hoverEnabled || (globalPos.x === hoverPos.x && globalPos.y === hoverPos.y))
            return
        hoverPos = globalPos
        hoverLeaveTimer.stop()
        // On its way to the preview the pointer passes rows it is not going
        // for: the preview stays unless it stops on one (GitHub #713).
        const passing = previewAim.heading(globalPos, previewArea())
        if (findingGroup || menuOpen || previewSizing || list.rowDragging || entryDragActive || (Qt.application.keyboardModifiers & (Qt.ControlModifier | Qt.ShiftModifier)))
            return
        // Counted from entering the row, not from the last move: a hand
        // never holds quite still, so restarting on each move kept the
        // preview waiting. On the way past, from the last move: stopped.
        if (!passing && !hoverTimer.aiming && index === hoverCandidate && hoverTimer.running)
            return
        hoverCandidate = index
        if (index === previewIndex && (previewOpen || hoverShown)) {
            hoverTimer.stop()
        } else {
            hoverTimer.aiming = passing
            hoverTimer.restart()
        }
    }
    Timer {
        id: hoverTimer
        property bool aiming // the pointer heads for the preview
        // Resting on a row, not passing over it (GitHub #324).
        interval: aiming ? 250 : page.previewOpen ? 120 : 400
        onTriggered: {
            if (aiming && previewAim.over(page.previewArea()))
                return // gone on into the preview
            if (!page.findingGroup && !page.menuOpen && !page.previewSizing && !list.rowDragging && !page.entryDragActive
                    && !(Qt.application.keyboardModifiers & (Qt.ControlModifier | Qt.ShiftModifier))
                    && page.hoverCandidate >= 0 && page.hoverCandidate < list.count) {
                page.hoverIndex = page.hoverCandidate === list.currentIndex ? -1 : page.hoverCandidate
                const row = list.itemAtIndex(page.hoverCandidate)
                if (!page.previewOpen && row) {
                    const p = row.mapToGlobal(0, 0)
                    const left = listArea.mapToGlobal(0, 0).x
                    page.hoverRect = Qt.rect(left, p.y, listArea.width, row.height)
                    page.hoverShown = true
                }
            }
        }
    }
    // Text selected in the preview that shows, the one beside the list or
    // the one the pointer brought up (that window never has the keys, so
    // Ctrl+C and Enter in the page ask it; GitHub #439).
    readonly property string previewSelection: previewOpen ? (preview?.selectedText ?? "") : (hoverLoader.item?.selectedText ?? "")
    // Ctrl+C: what is selected there, copied as a new entry; false: nothing is.
    function copyPreviewSelection(): bool {
        if (previewOpen)
            return (fileView.item?.copySelection() ?? false) || (preview?.copySelection() ?? false)
        return hoverLoader.item?.copySelection() ?? false
    }
    Timer {
        id: hoverLeaveTimer
        interval: 120 // let the pointer cross the gap to scroll/read the preview
        onTriggered: if (!(hoverLoader.item?.hovered ?? false)) page.clearHover()
    }
    Loader {
        id: hoverLoader
        active: page.hoverShown && !page.previewOpen && !page.findingGroup
        sourceComponent: Component {
            ClipHoverPreview {
                host: page.Window.window
                popupHost: page.clipboard
                anchorRect: page.hoverRect
                availableArea: page.frame.availableArea(page)
                metrics: page.metrics
                info: page.previewRevision >= 0 ? page.clipboard.preview(page.previewIndex) : ({})
                plainByDefault: page.clipboard.pastePlain
                onCopyRequested: (text, remember) => page.clipboard.copyText(text, remember)
                onOpenLinkRequested: page.clipboard.trigger(page.previewIndex, Clipboard.OpenLink)
                onHoveredChanged: if (!hovered) hoverLeaveTimer.restart()
                wordsShown: page.clipboard.pictureWords
                onWordsToggled: page.clipboard.pictureWords = !page.clipboard.pictureWords
            }
        }
    }

    readonly property ContextMenu contextMenu: menuLoader.item
    readonly property bool menuOpen: contextMenu !== null && contextMenu.opened
    property int menuCategory: -1 // >= 0: the menu is a category tab's
    property bool menuTypeFilter: false // true: the menu is the type filter's

    // `globalPos` is where the mouse was; without it (Menu key, Shift+F10)
    // the menu opens under the current row (flipped: over it, away from the
    // caret, as the window is).
    function openContextMenu(index, globalPos) {
        previewClickTimer.stop()
        clearHover()
        if (index < 0 || index >= list.count)
            return
        if (!clipboard.items.isSelected(index))
            clipboard.clearSelection() // as in Explorer: the menu is for this row alone
        list.currentIndex = index
        const fromKeyboard = globalPos === undefined
        if (fromKeyboard) {
            list.reveal(index)
            globalPos = list.currentItem.mapToGlobal(56, flipped ? 6 : list.currentItem.height - 6)
        }
        menuCategory = -1
        menuTypeFilter = false
        menuLoader.active = true
        const menu = menuLoader.item
        menu.popup(index, clipboard.items.idAt(index), clipboard.menuItems(index), globalPos, fromKeyboard,
                   fromKeyboard && flipped)
    }
    function openCategoryMenu(category, globalPos) {
        clearHover()
        const entries = clipboard.categoryMenuItems(category)
        if (entries.length === 0)
            return
        menuCategory = category
        menuTypeFilter = false
        menuLoader.active = true
        const menu = menuLoader.item
        menu.popup(category, -1, entries, globalPos, false)
    }
    function openTypeFilterMenu(anchorItem) {
        clearHover()
        const entries = clipboard.typeFilterMenuItems()
        if (entries.length === 0)
            return
        menuCategory = -1
        menuTypeFilter = true
        menuLoader.active = true
        const menu = menuLoader.item
        const pos = anchorItem.mapToGlobal(anchorItem.width, anchorItem.height + 4)
        menu.popup(-1, -1, entries, pos, false, false, anchorItem)
    }
    function closeContextMenu() {
        if (contextMenu)
            contextMenu.dismiss()
    }
    // The row menu drawn once ahead, unseen (App, after the window's own
    // prewarm), as the launcher's is (Main.prewarmMenus): its first frame
    // takes a second or more on some PCs, the first right-click waiting.
    function prewarmMenus() {
        menuLoader.active = true
        contextMenu.prewarm(page.mapToGlobal(0, 0))
    }

    // A name for a group: row >= 0 a new group for that row (or the picked
    // ones), -2 a new empty one, -1 a new name for `group`.
    property int namingRow: -2
    property real namingGroup: 0
    // The same box for an entry's note (GitHub #267): the entry's id, 0 while it names a group.
    property real notingId: 0
    function commitName(name) {
        tabs.stopNaming()
        if (notingId > 0) { // an empty one takes the note away
            clipboard.setNote(notingId, name, tabs.noteColor)
            notingId = 0
            focusSearch()
            return
        }
        if (name.length > 0) {
            if (namingGroup > 0) {
                clipboard.renameGroup(namingGroup, name)
            } else {
                const id = clipboard.addGroup(name)
                if (id > 0 && namingRow >= 0) {
                    clipboard.moveToGroup(namingRow, id)
                } else if (id > 0) {
                    const list = clipboard.categories
                    for (let i = 0; i < list.length; ++i) {
                        if (list[i].group === id)
                            clipboard.category = i
                    }
                }
            }
        }
        focusSearch()
    }

    // An entry's own words being changed where the preview is (GitHub #267):
    // its id; what was typed and not saved is kept for the entry until Esc.
    property real editingId: 0
    property bool editOpenedPreview: false // the preview closes again with it
    property real draftId: 0
    property string draftText
    function beginEdit(id, text) {
        closeContextMenu()
        tabs.stopNaming()
        if (!previewOpen) {
            showPreview()
            editOpenedPreview = true
        }
        for (let i = 0; i < list.count; ++i) { // the row it is, wherever the list has it now
            if (clipboard.items.idAt(i) === id) {
                list.currentIndex = i
                list.reveal(i)
                break
            }
        }
        editingId = id
        if (textEditor)
            textEditor.begin(id === draftId ? draftText : text)
    }
    function endEdit(keepDraft) {
        if (editingId <= 0)
            return
        draftId = keepDraft ? editingId : 0
        draftText = keepDraft && textEditor ? textEditor.text : ""
        editingId = 0
        if (editOpenedPreview) {
            editOpenedPreview = false
            closePreview()
        }
        if (!input.activeFocus && page.Window.active)
            focusSearch()
    }

    function handleKey(event) {
        previewClickTimer.stop()
        // A key typed (not a modifier held for one) puts the key hints back.
        if (![Qt.Key_Shift, Qt.Key_Control, Qt.Key_Alt, Qt.Key_Meta].includes(event.key))
            pinyinHintTimer.stop()
        // Composing with the input method (the window active: opened from a
        // box of Win顺's, over the Start menu or an elevated program, naming
        // a group): the keys are its own. Alt+1 pastes no half-typed word,
        // Esc closes nothing. Not while the keys are routed: none composes
        // those, and a preedit left over must not deaden them.
        if (page.Window.active && input.preeditText.length > 0) {
            // Alt alone would open the window menu. A key with Ctrl or Alt
            // the input method leaves to the field, which would type it
            // (Alt+5: a 5 past the word, left in the search when Esc drops
            // the word) or act on its text (Ctrl+V, Ctrl+Z): neither.
            if (event.key === Qt.Key_Alt || (event.modifiers & (Qt.ControlModifier | Qt.AltModifier)))
                event.accepted = true
            return
        }
        numberHints.press(event)
        if (letterKey(event)) {
            event.accepted = true
            return
        }
        const hadMenu = menuOpen
        if (hadMenu && contextMenu.handleKey(event)) {
            event.accepted = true
            return
        }
        const ctrl = (event.modifiers & Qt.ControlModifier) !== 0
        const shift = (event.modifiers & Qt.ShiftModifier) !== 0
        const alt = (event.modifiers & Qt.AltModifier) !== 0
        const zoom = SearchKeys.uiZoomAction(event.key, event.modifiers)
        if (zoom !== SearchKeys.zoomNone) {
            if (pictureViewOpen && pictureViewLoader.item) {
                if (zoom === SearchKeys.zoomIn)
                    pictureViewLoader.item.zoomIn()
                else if (zoom === SearchKeys.zoomOut)
                    pictureViewLoader.item.zoomOut()
                else
                    pictureViewLoader.item.resetZoom()
            } else if (!event.isAutoRepeat) {
                page.clipboard.adjustUiSize(zoom === SearchKeys.zoomReset ? 0 : zoom)
            }
            event.accepted = true
            return
        }
        if (ctrl && !alt && pictureViewOpen && pictureViewLoader.item) {
            if (event.key === Qt.Key_PageDown) {
                pictureViewLoader.item.scrollByPage(1, shift)
                event.accepted = true
                return
            }
            if (event.key === Qt.Key_PageUp) {
                pictureViewLoader.item.scrollByPage(-1, shift)
                event.accepted = true
                return
            }
            if (event.key === Qt.Key_Home) {
                pictureViewLoader.item.scrollToEdge(false, shift)
                event.accepted = true
                return
            }
            if (event.key === Qt.Key_End) {
                pictureViewLoader.item.scrollToEdge(true, shift)
                event.accepted = true
                return
            }
        }
        if (matchesActionKey("FindGroup", event)) {
            findingGroup ? cancelGroupSearch() : beginGroupSearch()
            event.accepted = true
            return
        }
        if (findingGroup) {
            if (event.key === Qt.Key_Escape) {
                cancelGroupSearch()
                event.accepted = true
            } else {
                groupPicker.handleKey(event)
            }
            return // editing stays in the field; clipboard actions cannot run on a group row
        }
        // Letter jump above owns its visible row labels. Leave ordinary
        // typing alone once the user has clicked the field or begun a query.
        if (event.modifiers === Qt.NoModifier && event.key >= Qt.Key_A && event.key <= Qt.Key_Z
                && !hadMenu && !pictureViewOpen && editingId === 0 && !tabs.naming && !clipboard.holding
                && selectedCount === 0 && !header.fieldEngaged && !input.inputMethodComposing && input.text.length === 0) {
            const letter = String.fromCharCode(event.key)
            if (clipboard.entryLetters[letter] !== undefined) {
                if (!event.isAutoRepeat)
                    clipboard.pasteLetter(letter)
                event.accepted = true
                return
            }
        }
        if (event.key === Qt.Key_Alt) {
            event.accepted = true // alone, it would open the window menu
            return
        }
        const others = (event.modifiers & ~(Qt.ShiftModifier | Qt.KeypadModifier)) !== numberModifier
        const bareDigit = directDigits && !pictureViewOpen && !clipboard.holding
            && (event.modifiers & ~(Qt.ShiftModifier | Qt.KeypadModifier)) === 0
        // Its hotkey held: a digit with the hotkey's own modifiers is a row's
        // number too, whatever the number keys are (Ctrl+` held, 3; GitHub #539).
        const heldNumber = clipboard.holding && holdModifiers !== 0 && (event.modifiers & Qt.KeypadModifier) === 0
            && (event.modifiers === holdModifiers || event.modifiers === (holdModifiers | Qt.ShiftModifier))
        const digit = SearchKeys.digitOf(event)
        if (digit > 0 && ((numberModifier >= 0 && !others) || bareDigit || heldNumber)) {
            const row = shownRows.rowOf(digit)
            if (row >= 0 && (!bareDigit || !event.isAutoRepeat) && (bareDigit || heldNumber || numberUsable(digit))) {
                list.currentIndex = row
                if (clipboard.holding) { // its hotkey held: picked, letting go pastes it (GitHub #539)
                    clipboard.clearSelection()
                    selectionAnchor = -1
                    // Shift is the other way of pasting, unless it is part of the hotkey held.
                    clipboard.pickHeld(row, shift && !(heldNumber && (holdModifiers & Qt.ShiftModifier)))
                } else {
                    clipboard.quickPaste(row, shift)
                }
            }
            event.accepted = true
            return
        }
        if (matchesActionKey("TogglePreview", event)) {
            takePointerRow()
            togglePreview(list.currentIndex)
            event.accepted = true
            return
        }
        if (matchesActionKey("ToggleWindowPin", event)) {
            clipboard.pinned = !clipboard.pinned
            event.accepted = true
            return
        }
        // Ctrl+↑/↓: the current row up or down in its group's own order
        // ("固定" listed first, a group's tab), where it can move. At the end
        // of its group it stays put; rows that never move just go up or down.
        // Up and down on the screen: flipped, ↑ is later in the order.
        if (ctrl && !shift && !alt && selectedCount === 0 && (event.key === Qt.Key_Up || event.key === Qt.Key_Down)
                && list.currentItem?.movable) {
            const to = list.currentIndex + (event.key === Qt.Key_Up ? rowUp : -rowUp)
            if (clipboard.canMove(list.currentIndex, to)) {
                clipboard.moveRow(list.currentIndex, to)
                list.reveal(list.currentIndex)
            }
            event.accepted = true
            return
        }
        switch (event.key) {
        case Qt.Key_Down: shift ? extendSelection(-rowUp) : moveSelection(-rowUp); break
        case Qt.Key_Up: shift ? extendSelection(rowUp) : moveSelection(rowUp); break
        case Qt.Key_PageDown: shift ? extendSelection(-rowUp * rows) : moveSelection(-rowUp * rows); break
        case Qt.Key_PageUp: shift ? extendSelection(rowUp * rows) : moveSelection(rowUp * rows); break
        case Qt.Key_Right:
            // The preview, with the caret at the end of the search (the
            // arrow would move it nowhere); else the caret moves.
            if (ctrl || shift || alt || input.selectedText.length > 0 || input.cursorPosition < input.text.length)
                return
            togglePreview(list.currentIndex)
            break
        case Qt.Key_Left:
            if (ctrl || shift || alt || !previewOpen || input.text.length > 0)
                return
            closePreview()
            break
        case Qt.Key_Return:
        case Qt.Key_Enter:
            if (!clipboard.recording)
                clipboard.turnOn()
            else if (selectedCount === 0 && previewSelection.length > 0)
                clipboard.pasteText(previewSelection) // part of the entry, selected in a preview (GitHub #375, #439)
            else if (list.count > 0)
                clipboard.paste(takeTargetRow(), shift)
            break
        case Qt.Key_Space:
            // A picture large and away again, as QuickLook's Space, while
            // nothing is typed; on a row with none, it is typed (GitHub #414).
            if (ctrl || alt || shift || input.text.length > 0 || selectedCount > 0)
                return
            takePointerRow()
            if (!togglePictureView())
                return
            break
        case Qt.Key_Escape:
            if (entryDragActive)
                cancelEntryDrag()
            else if (pictureViewOpen)
                pictureViewOpen = false
            else if (selectedCount > 0)
                clipboard.clearSelection()
            else
                clipboard.close()
            break
        case Qt.Key_Tab: choosingSource ? cycleSource(1) : clipboard.cycleCategory(1); break
        case Qt.Key_Backtab: choosingSource ? cycleSource(-1) : clipboard.cycleCategory(-1); break
        case Qt.Key_C:
            // Ctrl+C copies text selected in the field, or what is selected
            // in a preview (a picture's words, a file's lines; the one beside
            // the list or the one the pointer brought up, GitHub #439);
            // otherwise the entry.
            if (!ctrl || shift || alt || (input.selectedText.length > 0 && selectedCount === 0)) {
                if (!triggerActionShortcut(event))
                    return
                break
            }
            if (selectedCount > 0 || !copyPreviewSelection())
                clipboard.copy(takeTargetRow())
            break
        case Qt.Key_A:
            // When hovering or interacting with a previewed text/Markdown file,
            // Ctrl+A selects all of its text (GitHub #755).
            if (ctrl && !shift && !alt && fileView.shown && (fileView.item?.takesSelectAll() ?? false)) {
                if (fileView.item.selectAll())
                    break
            }
            // The field's own first: Ctrl+A selects its text. With no text, or
            // all of it selected already, it picks the listed rows (not what
            // is in a group, unless this is a group's tab).
            if (!ctrl || shift || alt || (input.text.length > 0 && input.selectedText.length < input.text.length)) {
                if (!triggerActionShortcut(event))
                    return
                break
            }
            // Holding Ctrl+A must not auto-repeat into the second step (adding
            // pinned and grouped entries) or jump from field text into the list.
            if (event.isAutoRepeat)
                break
            if (clipboard.selectAll() === 0)
                return
            selectionAnchor = -1
            break
        case Qt.Key_Delete:
            // Deletes an entry only where it would delete no typed text; picked
            // rows are deleted whatever the field holds (Ctrl+A in a search
            // leaves its text selected).
            if (ctrl || shift || (selectedCount === 0 && (input.selectedText.length > 0 || input.cursorPosition < input.text.length)))
                return
            // Holding Delete must not cascade past a batch delete or the end of
            // the search field into remaining entries and overwrite undo.
            if (event.isAutoRepeat)
                break
            clipboard.remove(takeTargetRow())
            break
        case Qt.Key_Z:
            if (!ctrl || shift || alt || !clipboard.canUndo) {
                if (!triggerActionShortcut(event))
                    return
                break
            }
            clipboard.undo()
            break
        default:
            if (!triggerActionShortcut(event))
                return
        }
        event.accepted = true
    }

    function actionKeyText(id: string): string {
        return clipboard.actionKeys?.[id]?.text ?? ""
    }

    function matchesActionKey(id: string, event): bool {
        const entry = clipboard.actionKeys?.[id]
        if (!entry || !entry.key)
            return false
        const mods = event.modifiers & (Qt.ControlModifier | Qt.ShiftModifier | Qt.AltModifier | Qt.MetaModifier)
        return entry.modifiers === mods && entry.key === SearchKeys.unshiftedKey(event.key, mods)
    }

    // Customizable entry shortcuts (#530, #379): PinImage (F3), Pin (Ctrl+P),
    // Edit (Ctrl+E), SaveFiles (Ctrl+S), EditNote, Mask. The menu decides what
    // applies to the selected row(s) (e.g. PinImage requires the screenshot plugin).
    function triggerActionShortcut(event): bool {
        if (list.count === 0)
            return false
        if (matchesActionKey("Pin", event)) {
            clipboard.togglePin(takeTargetRow())
            return true
        }
        const pairs = [
            { id: "PinImage", actions: [Clipboard.PinImage] },
            { id: "Edit", actions: [Clipboard.EditImage, Clipboard.EditText] },
            { id: "SaveFiles", actions: [Clipboard.SaveFiles] },
            { id: "EditNote", actions: [Clipboard.EditNote] },
            { id: "Mask", actions: [Clipboard.Mask] },
            { id: "TypeText", actions: [Clipboard.TypeText] }
        ]
        for (const pair of pairs) {
            if (!matchesActionKey(pair.id, event))
                continue
            const row = takeTargetRow() // a key of these only: the letters typed go to the search
            const item = clipboard.menuItems(row).find(i => pair.actions.includes(i.action))
            if (!item)
                return false
            clipboard.trigger(row, item.action)
            return true
        }
        return false
    }

    // The preview follows the current row and any change to it.
    property int previewRevision: 0
    Connections {
        target: page.clipboard.items
        function onDataChanged(first, last) {
            if (!page.previewOpen && !page.hoverShown && !page.pictureViewOpen)
                return
            // A background file probe can finish for any row. Only rebuild
            // the preview if its entry was in the changed range.
            const at = page.pictureViewOpen && !page.previewOpen ? list.currentIndex : page.previewIndex
            if (at >= first.row && at <= last.row)
                page.previewRevision++
        }
        function onModelReset() { // an entry moved up (copied again): stay on a row
            page.clearHover()
            const held = page.clipboard.heldRow()
            if (held >= 0) {
                page.selectHeld(held)
            } else if (list.count > 0 && (list.currentIndex < 0 || list.currentIndex >= list.count)) {
                list.currentIndex = 0
                list.positionViewAtBeginning()
                list.contentY = list.restY()
            }
            page.previewRevision++
        }
        function onCountChanged() {
            page.clearHover() // the rows' indexes moved
            page.previewRevision++
        }
    }

    // A Shift pressed alone under a Chinese layout while the keys come from
    // the program in front (Clipboard.pinyinHintRequested): meant to switch
    // to Chinese, which no input method does without the keyboard focus, and
    // the window keeps off it (GitHub #42). Pinyin finds Chinese anyway, and
    // a click in the field gives it the focus for the input method. Both are
    // said: pinyin by the empty field until the window hides or has the
    // focus (no longer than fits beside its buttons), and both in the key
    // hints' place until a key is typed, 5 s at most.
    property bool pinyinHint: false // the empty field's placeholder says it
    readonly property string pinyinHintText: qsTr("打拼音：tupian → 图片")
    readonly property string pinyinNoteText: qsTr("打拼音能找到中文；要用输入法，点一下搜索框")
    Timer { id: pinyinHintTimer; interval: 5000 } // the footer says it while running

    Connections {
        target: page.clipboard
        enabled: page.controllerEventsEnabled
        function onShown() {
            page.closePreview(page.clipboard.previewRestore)
            page.findingGroup = false
            header.fieldEngaged = false
            input.text = ""
            page.pinyinHint = false
            pinyinHintTimer.stop()
            if (holdFade.running) // a hold's paste hid it mid-fade, no frame drawn to carry it on
                holdFade.complete()
            page.selectionAnchor = -1
            page.previewOpen = false // the list alone as it is put in place ...
            page.selectFirst()
            page.focusSearch()
            numberHints.opened() // each showing, also a pinned window called again: the search emptied above
        }
        function onPlaced() { // ... then the preview, if it was left open and is to come back
            // Placed only now (over the caret, maybe upside down, its rows):
            // at the first row as it ends up.
            page.selectFirst()
            if (page.clipboard.previewRestore && page.clipboard.previewOpen && list.count > 0)
                page.showPreview()
        }
        function onListChanged() {
            page.selectionAnchor = -1
            page.closeContextMenu()
            page.selectFirst()
            const held = page.clipboard.heldRow()
            if (held >= 0)
                page.selectHeld(held)
        }
        function onStepped(row) { page.selectHeld(row) }
        function onBrowseStepRequested() {
            if (page.findingGroup) return
            if (list.count > 0)
                page.selectHeld((list.currentIndex + 1) % list.count)
        }
        function onQueryChanged() {
            // A search may replace the entry in a visible slot in place.
            previewClickTimer.stop()
            page.clearHover()
            pointerKeys.keysMoved() // typed: the keys are for the entries it finds
            pinyinHintTimer.stop() // also for a paste, which goes past handleKey
            if (!page.findingGroup) page.syncSearch()
        }
        // The keys back from the program in front (pinned, or unpinned):
        // what is typed now replaces the last search, not adds to it.
        function onKeysRoutedChanged() {
            if (page.clipboard.keysRouted)
                input.selectAll()
            else
                page.pinyinHint = false // the input method's here now
        }
        function onContextMenuKeyPressed() {
            if (page.findingGroup)
                return
            page.takePointerRow()
            page.openContextMenu(list.currentIndex)
        }
        function onGroupSearchRequested() { page.findingGroup ? page.cancelGroupSearch() : page.beginGroupSearch() }
        function onPinyinHintRequested() {
            if (!page.fieldShown)
                return // nothing is typed into a search
            if (input.text.length === 0)
                page.pinyinHint = true
            pinyinHintTimer.restart() // below: the click that brings the input method
        }
        function onNoteRequested(id, note, color) {
            page.notingId = id
            tabs.namePlaceholder = qsTr("备注，搜它也能找到这一条")
            tabs.nameLength = 60
            tabs.noteColor = color // the one it has (GitHub #398)
            tabs.startNaming(note, true)
        }
        function onTextEditRequested(id, text) { page.beginEdit(id, text) }
        function onGroupNameRequested(row, group) {
            page.notingId = 0
            tabs.namePlaceholder = qsTr("分组名称")
            tabs.nameLength = 40
            page.namingRow = row
            page.namingGroup = group
            let name = ""
            if (group > 0) {
                for (const c of page.clipboard.categories) {
                    if (c.group === group)
                        name = c.title
                }
            }
            tabs.startNaming(name)
        }
    }

    Item { // the sections, each where page.placed() puts it
        width: page.width
        height: page.height

        Item { // header: drags the window, except for the field
            id: header
            y: page.placed(page.headerFrom, height)
            width: parent.width
            // With nothing to show, leave a drag strip inside the resize edge (#704).
            readonly property bool dragOnly: page.simple && !page.fieldShown && !icon.visible && !pausedTag.visible
            height: dragOnly ? Math.ceil(tabs.edge) + 10 : page.metrics.headerHeight

            // The pointer over the header: Windows takes its drag area as a
            // title bar, so QML hears of the pointer there only from the frame.
            readonly property bool hovered: headerHover.hovered || contains(mapFromItem(null, page.frame.pointer))
            property bool fieldEngaged: false
            readonly property bool mascotDucked: fieldEngaged || input.text.length > 0 || input.preeditText.length > 0
            HoverHandler { id: headerHover }

            Connections {
                target: header.Window.window
                function onVisibleChanged() {
                    if (!header.Window.window?.visible)
                        header.fieldEngaged = false
                }
            }

            Component.onCompleted: {
                page.frame.addDragArea(header)
                page.frame.addControl(input)
                page.frame.addControl(pinButton)
                page.frame.addControl(eyeButton)
                page.frame.addControl(groupButton)
                page.frame.addControl(syncButton)
            }

            // The style's search field (Theme.searchField), as the launcher's
            // row: inset by fieldInset (0 in fluent, where the row is the
            // field and nothing is drawn: flat), a box where the style has one;
            // less above and below in a low row (密集, GitHub #480).
            Hook {
                id: fieldPart
                visible: !header.dragOnly
                anchors.fill: parent
                anchors.margins: Theme.fieldInset
                anchors.topMargin: Theme.fieldInsetYIn(header.height)
                anchors.bottomMargin: Theme.fieldInsetYIn(header.height)
                part: Theme.searchField
                flat: Theme.fieldInset <= 0
                focused: input.activeFocus
                hovered: header.hovered
                corner: Theme.fieldRadius
                dpr: page.dpr
            }

            SeasonalFieldMascot {
                id: clipboardMascot
                x: fieldPart.x
                y: fieldPart.y
                width: Math.max(0, fieldPart.width)
                fieldHeight: Math.max(0, fieldPart.height)
                z: 10
                maxHeight: 38
                allowed: !header.dragOnly && page.fieldShown && input.width >= 120
                rightEdge: Math.max(0, input.x + input.width - x - 2)
                ducked: header.mascotDucked
                dpr: page.dpr
            }

            Image {
                id: icon
                objectName: "clipboardSearchLogo"
                visible: page.clipboard.searchLogo // 搜索框显示 Logo, as the launcher's (GitHub #547)
                anchors.left: parent.left
                anchors.leftMargin: Math.max(20, Theme.fieldInset + 12)
                anchors.verticalCenter: parent.verticalCenter
                width: page.metrics.searchIconSize
                height: width
                opacity: Theme.seasonalActive ? 0 : 1
                source: "qrc:/branding/logo.svg"
                sourceSize.width: width
                sourceSize.height: height
                smooth: false
                Accessible.ignored: true
            }
            Image {
                visible: icon.visible && Theme.seasonalActive
                readonly property real dressedSize: Math.round(page.metrics.searchIconSize * 1.48)
                width: dressedSize
                height: dressedSize
                anchors.right: icon.right
                anchors.bottom: icon.bottom
                anchors.bottomMargin: -1
                source: Theme.seasonalActive ? Theme.logoSource : ""
                sourceSize.width: Math.max(1, Math.round(width * page.dpr))
                sourceSize.height: Math.max(1, Math.round(height * page.dpr))
                asynchronous: true
                smooth: true
                cache: true
                Accessible.ignored: true
            }

            TextInput {
                id: input
                objectName: "clipboardSearchField"
                // Without the Logo, the words start where its left edge was.
                anchors.left: icon.visible ? icon.right : parent.left
                anchors.leftMargin: icon.visible ? 14 : icon.anchors.leftMargin
                anchors.right: pausedTag.visible ? pausedTag.left : page.simple ? parent.right : groupButton.left
                anchors.rightMargin: pausedTag.visible ? 16 : page.simple ? Math.max(14, Theme.fieldInset + 6) : 8
                anchors.verticalCenter: parent.verticalCenter
                focus: true
                // Keep receiving keys, but give the entire strip to native dragging.
                height: header.dragOnly ? 0 : implicitHeight
                // The letters showing: the keys are letters, not an input method's words.
                readOnly: numberHints.jumping || !page.fieldShown
                opacity: page.fieldShown ? 1 : 0
                // Typed into without the focus (keysRouted): the caret shows
                // where, steady (it blinks only with the focus).
                cursorVisible: page.fieldShown && (activeFocus || page.clipboard.keysRouted)
                clip: true
                color: fieldPart.out("textColor", Theme.text)
                font.pixelSize: page.metrics.uiSearch
                selectByMouse: true
                selectionColor: Theme.textSelection
                selectedTextColor: Theme.text
                // The style's caret colour, where it has one (Qt's own caret otherwise).
                cursorDelegate: fieldPart.out("caretColor", "transparent").a > 0 ? caretPart : null
                Component {
                    id: caretPart
                    Caret { color: fieldPart.out("caretColor", Theme.text); dpr: page.dpr }
                }
                onTextChanged: {
                    if (page.syncingSearch) return
                    if (page.findingGroup) page.groupQuery = text
                    else page.clipboard.query = text
                }
                Keys.onPressed: (event) => page.handleKey(event)
                Keys.onReleased: (event) => {
                    numberHints.release(event)
                    if (event.key === Qt.Key_Alt)
                        event.accepted = true
                }
                TapHandler {
                    acceptedButtons: Qt.LeftButton
                    onPressedChanged: if (pressed) header.fieldEngaged = true
                }
                onActiveFocusChanged: {
                    numberHints.reset()
                    if (!activeFocus)
                        header.fieldEngaged = false
                }

                Text {
                    objectName: "clipboardSearchPlaceholder"
                    anchors.fill: parent
                    anchors.rightMargin: clipboardMascot.shown && !clipboardMascot.ducked ? clipboardMascot.mascotWidth + 6 : 0
                    verticalAlignment: Text.AlignVCenter
                    FontMetrics { id: hintMetrics; font: input.font }
                    readonly property string searchHint: page.clipboard.keysRouted
                        ? qsTr("拼音搜索，点这里用输入法") : qsTr("搜索剪贴板，@ 按来源筛选")
                    text: page.findingGroup ? qsTr("输入分组名，回车进入")
                        : (page.currentCategory.group ?? 0) > 0 ? qsTr("在“%1”中搜索").arg(page.currentCategory.title)
                        : page.pinyinHint ? page.pinyinHintText
                        // Without the focus the keys are letters (pinyin finds
                        // Chinese), and the click that brings the input method
                        // is said where it is made (GitHub #470).
                        : hintMetrics.advanceWidth(searchHint) <= width ? searchHint
                        : page.clipboard.keysRouted ? qsTr("点此用输入法") : qsTr("搜索")
                    textFormat: Text.PlainText
                    color: fieldPart.out("placeholderColor", Theme.faint)
                    font: input.font
                    elide: Text.ElideRight
                    visible: input.text.length === 0 && input.preeditText.length === 0
                }

                // A click in the field asks to type in it: the window takes
                // the focus after all, and an input method composes here
                // (Chinese by 双拼 or 五笔; the routed keys are letters, for
                // pinyin alone). Opening still takes none, so what closes
                // without the focus (VS Code's quick open) only closes for
                // this click. A passive tap: TextInput's caret and selection
                // are its own. The field hidden, a click only recovers routing.
                TapHandler {
                    enabled: page.clipboard.keysRouted
                    onTapped: page.fieldShown ? page.clipboard.wantFocus() : page.clipboard.wantKeys()
                }

                // Pinned, the keys with the program in front: a click asks
                // for them (App routes them here, as the hotkey does).
                MouseArea {
                    anchors.fill: parent
                    enabled: page.clipboard.pinned && !page.clipboard.keysRouted && !page.Window.active
                    cursorShape: page.fieldShown ? Qt.IBeamCursor : Qt.ArrowCursor
                    onClicked: page.clipboard.wantKeys()
                }
            }

            // Pinned: stays up, on top, through pastes and clicks elsewhere
            // (Clipboard.pinned). Not while pasting into a field of Win顺's.
            RowAction {
                dpr: page.dpr
                id: pinButton
                small: page.metrics.dense
                visible: !page.intoField && !page.simple
                anchors.right: parent.right
                anchors.rightMargin: Math.max(14, Theme.fieldInset + 6)
                anchors.verticalCenter: parent.verticalCenter
                glyph: page.clipboard.pinned ? "" : "" // PinnedFill, Pin
                glyphOverlay: page.clipboard.pinned ? "" : "" // Pin: the needle (lines up with PinnedFill in Fluent and MDL2)
                checked: page.clipboard.pinned
                tip: page.clipboard.pinned ? qsTr("取消钉住") : qsTr("钉住：一直显示在最上面，粘贴后也不收起")
                tipShortcut: page.actionKeyText("ToggleWindowPin")
                onClicked: page.clipboard.pinned = !page.clipboard.pinned
            }

            // The preview bar on or off (GitHub #47: hovering a row previews it,
            // which some would rather not have in the way of the keys). The same
            // switch as Alt+P and →, so one state and one memory
            // (clipboard.previewOpen); it only makes it visible and clickable.
            RowAction {
                dpr: page.dpr
                id: eyeButton
                visible: !page.simple
                enabled: !page.findingGroup
                small: page.metrics.dense
                anchors.right: pinButton.visible ? pinButton.left : parent.right
                anchors.rightMargin: pinButton.visible ? 4 : Math.max(14, Theme.fieldInset + 6)
                anchors.verticalCenter: parent.verticalCenter
                glyph: page.previewOpen ? "" : "" // View, Hide
                checked: page.previewOpen
                tip: page.previewOpen ? qsTr("关闭预览") : qsTr("预览")
                tipShortcut: page.actionKeyText("TogglePreview")
                onClicked: page.togglePreview(list.currentIndex)
            }

            RowAction {
                id: syncButton
                objectName: "clipboardSyncButton"
                visible: !page.simple && !page.intoField && !page.findingGroup
                dpr: page.dpr
                small: page.metrics.dense
                anchors.right: eyeButton.left
                anchors.rightMargin: 4
                anchors.verticalCenter: parent.verticalCenter
                iconName: "arrows-clockwise"
                accent: page.clipboard.syncOnline
                tip: page.clipboard.syncStatus.length ? qsTr("剪贴板同步 · %1").arg(page.clipboard.syncStatus) : qsTr("开启跨设备剪贴板同步")
                Accessible.role: Accessible.Button
                Accessible.name: tip
                Accessible.onPressAction: page.clipboard.openSync()
                onClicked: page.clipboard.openSync()

                Rectangle {
                    objectName: "clipboardSyncPending"
                    visible: page.clipboard.syncPending > 0
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.rightMargin: -2
                    anchors.topMargin: -2
                    height: syncButton.small ? 13 : 15
                    width: Math.max(height, Math.ceil(countText.implicitWidth) + 6)
                    radius: height / 2
                    color: Theme.accentFill
                    Text {
                        id: countText
                        anchors.centerIn: parent
                        font.pixelSize: syncButton.small ? 10 : 11
                        font.weight: Font.DemiBold
                        color: Theme.accentText
                        text: page.clipboard.syncPending
                    }
                }
            }

            RowAction {
                id: groupButton
                objectName: "clipboardGroupButton"
                visible: !page.simple
                dpr: page.dpr
                small: page.metrics.dense
                anchors.right: syncButton.visible ? syncButton.left : eyeButton.left
                anchors.rightMargin: 4
                anchors.verticalCenter: parent.verticalCenter
                glyph: "\uE8B7"
                checked: page.findingGroup
                tip: page.findingGroup ? qsTr("返回内容搜索") : qsTr("查找分组")
                tipShortcut: page.actionKeyText("FindGroup")
                onClicked: page.findingGroup ? page.cancelGroupSearch() : page.beginGroupSearch()
            }

            Rectangle { // paused from the tray menu
                id: pausedTag
                visible: page.clipboard.paused
                anchors.right: page.simple ? parent.right : groupButton.left
                anchors.rightMargin: page.simple ? Math.max(14, Theme.fieldInset + 6) : 8
                anchors.verticalCenter: parent.verticalCenter
                width: pausedText.implicitWidth + 20
                height: 26
                radius: Theme.pillRadius(height)
                color: Theme.badge

                Text {
                    id: pausedText
                    anchors.centerIn: parent
                    text: qsTr("已暂停记录")
                    color: Theme.accent
                    font.pixelSize: page.metrics.uiCaption
                }
            }
        }

        ClipTabs {
            id: tabs
            objectName: "clipTabs"
            visible: !page.findingGroup && !page.choosingSource
            metrics: page.metrics
            y: page.placed(page.tabsFrom, height)
            width: parent.width
            parentLeft: page.x
            edge: page.frame.resizeMargin(page.dpr)
            clipboard: page.clipboard
            suppressTips: page.entryDragActive
            onNameCommitted: (name) => page.commitName(name)
            onNameCancelled: {
                page.notingId = 0
                tabs.stopNaming()
                page.focusSearch()
            }
            onMenuRequested: (category, globalPos) => page.openCategoryMenu(category, globalPos)
            onFilterMenuRequested: (anchorItem) => page.openTypeFilterMenu(anchorItem)
            onEntryDropScrolled: if (page.entryDragActive) page.updateEntryDrag(page.entryDragScenePos)
        }

        // A program named in the search ("@", "@wx"): the programs to choose
        // from, where the categories are (GitHub #598).
        ClipSources {
            objectName: "clipSources"
            visible: page.choosingSource
            metrics: page.metrics
            y: tabs.y
            width: parent.width
            height: tabs.height
            edge: tabs.edge
            clipboard: page.clipboard
            onChosen: (word) => {
                page.clipboard.chooseSource(word)
                page.focusSearch()
            }
        }

        Text {
            visible: page.findingGroup
            x: 18
            y: tabs.y
            height: tabs.height
            width: parent.width - 36
            text: qsTr("查找分组")
            color: Theme.subtext
            font.pixelSize: page.metrics.uiBody
            verticalAlignment: Text.AlignVCenter
        }

        Hook { // between the categories and the history (the style's seam)
            y: page.placed(page.lineFrom, Theme.edge(page.dpr))
            width: parent.width
            height: Theme.edge(page.dpr)
            part: Theme.separator
            dpr: page.dpr
        }

        Item {
            id: body
            y: page.placed(page.bodyFrom, height)
            width: parent.width
            height: Math.max(0, page.height - page.chromeHeight - (page.simple && page.footerShown ? footer.implicitHeight : 0)) + 8

            // The mouse left the list and the preview: the preview is the
            // current row's again. Into the preview it stays (to scroll it,
            // pick words in it).
            HoverHandler {
                onHoveredChanged: if (!hovered) hoverLeaveTimer.restart()
            }

            Item {
                id: listArea
                visible: !page.findingGroup
                width: page.previewOpen ? page.listWidth : parent.width
                height: parent.height
                readonly property real scrollbarInset: page.previewOpen ? 0 : page.frame.resizeMargin(page.dpr)

                // The rows' buttons: a few sets, lent to the rows that show them.
                // Sized to the list while hidden so reparenting on hover flips never resizes 0 <-> width.
                RowActionsPool {
                    id: clipActions
                    width: list.width
                    height: page.rowHeight
                    bar: Component {
                        ClipActions {
                            dpr: page.dpr
                        }
                    }
                }

                ListView {
                    id: list
                    onContentYChanged: {
                        if (page.hoverIndex >= 0 || page.hoverCandidate >= 0 || page.hoverShown || hoverTimer.running || hoverLeaveTimer.running)
                            page.clearHover()
                    }
                    objectName: "clipboardEntries"
                    Accessible.role: Accessible.List
                    Accessible.name: qsTr("剪贴板历史")
                    RowAnnouncer {
                        objectName: "clipboardRowAnnouncer"
                        view: list
                        listening: page.visible && (page.Window.active || page.clipboard.keysRouted)
                    }
                    anchors.fill: parent
                    topMargin: 4
                    bottomMargin: 4
                    clip: true
                    model: page.clipboard.items
                    boundsBehavior: Flickable.StopAtBounds
                    // The current row's highlight, one for the whole list: it
                    // jumps, or slides as the style says (Theme.rowSlide).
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
                            viewY: page.y + body.y + list.y
                            itemY: currentHighlight.y
                            dpr: page.dpr
                            bottomUp: page.flipped
                        }

                        Hook {
                            anchors.fill: parent
                            anchors.leftMargin: Theme.rowInset
                            anchors.rightMargin: Theme.rowInset
                            anchors.topMargin: Theme.edge(page.dpr) // a device pixel apart: 1.5 at 150 % put its edges on half ones
                            anchors.bottomMargin: Theme.edge(page.dpr)
                            part: Theme.rowHighlight
                            current: true
                            // With rows picked, the current one is marked as picked only when it is.
                            selected: page.selectedCount === 0 || (list.currentItem !== null && list.currentItem.order > 0)
                            position: list.currentItem !== null ? list.currentItem.y : 0
                            role: "list"
                            dpr: page.dpr
                        }
                    }
                    reuseItems: true
                    // Upside down (page.flipped): the first row at the bottom,
                    // by the caret, the later ones up from it.
                    verticalLayoutDirection: page.flipped ? ListView.BottomToTop : ListView.TopToBottom
                    // A row moved in its group's order (Ctrl+↑/↓, dragged)
                    // slides there, and the ones it passes make way.
                    // Not under a drag: the rows are where they go at once,
                    // for the next one to be found under the mouse.
                    // Any transition declared here, enabled or not, makes Qt
                    // leave some pooled rows drawn after removals (ClipRow hides them).
                    property bool rowDragging: false
                    onRowDraggingChanged: if (rowDragging) page.clearHover()
                    move: Transition {
                        enabled: SystemTheme.animations && !list.rowDragging && (page.Window.window?.visible ?? false)
                        NumberAnimation { property: "y"; duration: 150; easing.type: Easing.OutCubic }
                    }
                    moveDisplaced: Transition {
                        enabled: SystemTheme.animations && !list.rowDragging && (page.Window.window?.visible ?? false)
                        NumberAnimation { property: "y"; duration: 150; easing.type: Easing.OutCubic }
                    }
                    // Never call positionViewAtIndex() inside onCurrentIndexChanged:
                    // Qt flushes pending insertions before currentIndex mid-setCurrentIndex
                    // and emits currentIndexChanged; re-entering positionViewAtIndex() there
                    // makes ListView instantiate every row between the old and new positions (#846).
                    function reveal(index: int) {
                        if (index < 0 || index >= count)
                            return
                        if (index === 0) {
                            positionViewAtBeginning()
                            contentY = restY()
                        } else {
                            positionViewAtIndex(index, ListView.Contain)
                        }
                    }
                    onCurrentIndexChanged: page.clearHover() // the keys and clicks pick the row
                    onCountChanged: {
                        if (count > 0 && (currentIndex < 0 || currentIndex >= count))
                            currentIndex = Math.min(Math.max(0, currentIndex), count - 1)
                    }
                    // Where it rests at its first row, that row's margin in
                    // view too: the top, or upside down the bottom (as
                    // ListWheelScroll.restY).
                    function restY(): real {
                        return verticalLayoutDirection === ListView.BottomToTop
                            ? originY + contentHeight + bottomMargin - height
                            : originY - topMargin
                    }
                    // Turned over, or back (by the setting, while open): the
                    // current row in view again, the first one as it rests.
                    onVerticalLayoutDirectionChanged: {
                        stopScrolling()
                        if (currentIndex > 0) {
                            positionViewAtIndex(currentIndex, ListView.Contain)
                        } else {
                            positionViewAtBeginning()
                            contentY = restY()
                        }
                    }

                    // Mixed row heights re-estimate the range while scrolling.
                    // The shared wheel controller follows those ends without
                    // native wheel fixup or an old goal surviving a reversal.
                    function stopScrolling() {
                        wheelScroll.cancel()
                        cancelFlick()
                    }
                    ListWheelScroll {
                        id: wheelScroll
                        view: list
                        animate: SystemTheme.animations
                        logicalPixelSteps: true
                        snapRows: true
                    }

                    delegate: ClipRow {
                        id: clipRow
                        objectName: "clipboardRow-" + index
                        width: list.width
                        // A formula: as high as it needs, from a row of words' to a picture's.
                        height: clipRow.formula ? Math.max(page.rowHeight, Math.min(page.pictureRowHeight, clipRow.formulaNeeded))
                              : clipRow.picture ? page.pictureRowHeight : page.rowHeight
                        hint: page.numberKey >= 0 && !numberHints.jumping ? shownRows.numberOf(index) : 0
                        hintLetter: numberHints.lettersShown ? numberHints.letterOf(shownRows.numberOf(index) - 1) : ""
                        hintArmed: numberHints.jumping
                        hintJumpKey: numberHints.jumpKeyName
                        reserveHintSpace: (page.numberKey >= 0 && page.clipboard.numberHints !== "off") || page.clipboard.letterJump
                        hintOpacity: numberHints.hintOpacity
                        hintModifier: page.directDigits ? "" : (page.numberKey === Qt.Key_Control ? "Ctrl" : "Alt")
                        hintTaken: !page.directDigits && clipRow.hint > 0 && !page.numberUsable(clipRow.hint)
                        pasteTip: page.pasteLabel
                        previewShortcut: page.actionKeyText("TogglePreview")
                        pinShortcut: page.actionKeyText("Pin")
                        clickAction: page.clipboard.clickAction
                        pictureSize: page.clipboard.pictureSize
                        simple: page.simple
                        rowButtons: page.clipboard.rowButtons ?? true
                        searching: page.clipboard.query.length > 0
                        metrics: page.metrics
                        dpr: page.dpr
                        actionsPool: clipActions
                        canDragToGroup: tabs.visible && !tabs.naming && !page.clipboard.holding
                        entryDragged: page.entryDragActive && (page.entryDragRow === index || (page.entryDragCount > 1 && order > 0))
                        entryDropAccepted: page.entryDropTarget !== null
                        onDragRequested: (index) => page.clipboard.dragOut(index)
                        onEntryDragStarted: (index, scenePos) => page.beginEntryDrag(clipRow, scenePos)
                        onEntryDragMoved: (scenePos) => page.updateEntryDrag(scenePos)
                        onEntryDragFinished: (commit) => page.finishEntryDrag(commit)
                        onMoveHeld: (held) => {
                            list.rowDragging = held
                            if (held)
                                list.stopScrolling()
                        }
                        onMoveRequested: (from, to) => {
                            list.currentIndex = from
                            page.clipboard.moveRow(from, to)
                        }
                        // On whole device pixels wherever the list has scrolled
                        // to (see Main.qml).
                        transform: ScrollPixelAlignment {
                            view: list
                            viewY: page.y + body.y + list.y
                            itemY: clipRow.y
                            dpr: page.dpr
                            bottomUp: page.flipped
                        }
                        onHoverMoved: (index, globalPos) => page.hoverRow(index, globalPos)
                        onHoverLeft: (index) => {
                            if (!page.previewOpen && page.hoverCandidate === index)
                                hoverLeaveTimer.restart()
                        }
                        onClicked: (index, modifiers) => {
                            previewClickTimer.stop()
                            page.clearHover()
                            const ctrl = (modifiers & Qt.ControlModifier) !== 0
                            if (modifiers & Qt.ShiftModifier) {
                                page.selectTo(index, ctrl)
                            } else if (ctrl) {
                                page.toggleRow(index)
                            } else if (page.clipboard.holding) {
                                // Its hotkey held: the row chosen, as Enter's (below).
                                if (page.selectedCount > 0 && !page.clipboard.items.isSelected(index))
                                    page.clipboard.clearSelection()
                                list.currentIndex = index
                                list.reveal(index)
                            } else if (page.clipboard.clickAction === "none") {
                                if (page.selectedCount > 0)
                                    page.clipboard.clearSelection()
                                list.currentIndex = index
                                list.reveal(index)
                                page.selectionAnchor = index
                            } else if (page.clipboard.clickAction !== "select") {
                                // As Enter: a picked row takes all the picked ones; another, just itself.
                                if (page.selectedCount > 0 && !page.clipboard.items.isSelected(index))
                                    page.clipboard.clearSelection()
                                list.currentIndex = index
                                list.reveal(index)
                                if (page.clipboard.clickAction === "copy")
                                    page.clipboard.copyAndGo(index)
                                else
                                    page.clipboard.paste(index, false)
                            } else {
                                page.requestRowPreview(index)
                            }
                            // Picked while its hotkey is held: letting go pastes the
                            // rows picked, or this one (GitHub #539).
                            if (page.clipboard.holding)
                                page.clipboard.pickHeld(index, false)
                        }
                        onPreviewRequested: (index) => page.togglePreview(index)
                        onPasteRequested: (index) => {
                            previewClickTimer.stop()
                            list.currentIndex = index
                            page.clipboard.paste(index, false) // a picked row pastes all the picked ones
                        }
                        onActionRequested: (index, action) => {
                            list.currentIndex = index
                            page.clipboard.trigger(index, action)
                        }
                        onMenuRequested: (index, globalPos) => page.openContextMenu(index, globalPos)
                    }
                }

                ListScrollBar {
                    dpr: page.dpr
                    objectName: "clipboardListScrollBar"
                    flickable: list
                    anchors.right: parent.right
                    anchors.rightMargin: listArea.scrollbarInset
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                }

                Column { // nothing to list: why, and what to do
                    anchors.centerIn: parent
                    width: parent.width - 80
                    spacing: 6
                    visible: list.count === 0

                    readonly property bool off: !page.clipboard.recording
                    readonly property bool none: page.clipboard.total === 0
                    readonly property bool searched: page.clipboard.query.trim().length > 0
                    readonly property var category: page.clipboard.categories[page.clipboard.category] ?? ({})
                    readonly property bool typeFiltered: (page.clipboard.typeFilter ?? "all") !== "all"
                    readonly property string typeLabel: page.clipboard.typeFilter === "text" ? qsTr("文本")
                        : page.clipboard.typeFilter === "links" ? qsTr("链接")
                        : page.clipboard.typeFilter === "images" ? qsTr("图片")
                        : page.clipboard.typeFilter === "files" ? qsTr("文件") : ""

                    Text {
                        width: parent.width
                        horizontalAlignment: Text.AlignHCenter
                        text: parent.off ? qsTr("剪贴板历史没有打开")
                            // On one line: with a line break, it would spread over the page.
                            : parent.searched ? qsTr("没有找到“%1”").arg(page.clipboard.query.trim().replace(/\s+/g, " "))
                            : parent.none ? qsTr("还没有记录")
                            : parent.typeFiltered && (parent.category.group ?? 0) > 0
                                ? qsTr("“%1”里没有%2").arg(parent.category.title).arg(parent.typeLabel)
                            : parent.typeFiltered ? qsTr("没有%1记录").arg(parent.typeLabel)
                            : (parent.category.group ?? 0) > 0 ? qsTr("“%1”里还没有内容").arg(parent.category.title)
                            : qsTr("这一类还没有内容")
                        textFormat: Text.PlainText
                        elide: Text.ElideMiddle // a long query keeps its end and the quotes
                        color: Theme.subtext
                        font.pixelSize: page.metrics.uiTitle
                    }
                    Text {
                        width: parent.width
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        text: parent.off ? qsTr("打开后，复制过的文字、图片和文件都会记在这里，按 %1 随时找回来。")
                                           .arg(page.clipboard.shortcut.length > 0 ? page.clipboard.shortcut : "Win+V")
                            : parent.searched ? qsTr("按 Tab 换个分组试试")
                            : parent.none ? qsTr("复制一点什么，就会出现在这里")
                            : parent.typeFiltered ? qsTr("点右上角筛选按钮切换类型，或清除筛选")
                            : (parent.category.group ?? 0) > 0 ? qsTr("在条目上点右键，选“移到…”放进来；放进分组的内容不会过期")
                            : qsTr("按 Tab 看看别的分组")
                        color: Theme.faint
                        font.pixelSize: page.metrics.uiBody
                    }
                    Item {
                        width: 1
                        height: 8
                        visible: parent.off || (!parent.none && !parent.searched && parent.typeFiltered)
                    }
                    FlatButton {
                        dpr: page.dpr
                        anchors.horizontalCenter: parent.horizontalCenter
                        visible: parent.off
                        highlighted: true
                        text: qsTr("打开剪贴板历史")
                        onClicked: page.clipboard.turnOn()
                    }
                    FlatButton {
                        dpr: page.dpr
                        anchors.horizontalCenter: parent.horizontalCenter
                        visible: !parent.off && !parent.none && !parent.searched && parent.typeFiltered
                        text: qsTr("清除类型筛选")
                        onClicked: page.clipboard.setTypeFilter("all")
                    }
                }
            }

            Hook { // between the list and the preview
                visible: page.previewOpen && !page.findingGroup
                x: listArea.width
                width: Theme.edge(page.dpr)
                height: parent.height
                part: Theme.separator
                orientation: Qt.Vertical
                dpr: page.dpr
            }

            Loader {
                id: previewLoader
                active: page.previewMade || page.previewOpen
                sourceComponent: ClipPreview {
                    metrics: page.metrics
                    plainByDefault: page.clipboard.pastePlain
                    visible: page.previewOpen && !page.findingGroup
                    onCopyRequested: (text, remember) => page.clipboard.copyText(text, remember)
                    onOpenLinkRequested: page.clipboard.trigger(page.previewIndex, Clipboard.OpenLink)
                    pictureZoomable: true
                    pictureViewed: page.pictureViewOpen
                    onPictureClicked: page.togglePictureView()
                    wordsShown: page.clipboard.pictureWords
                    onWordsToggled: page.clipboard.pictureWords = !page.clipboard.pictureWords
                    fileShown: fileView.shown
                    x: listArea.width + 1
                    width: body.width - x
                    height: body.height
                    parentTop: page.y + body.y
                    resizeMargin: page.frame.resizeMargin(page.dpr)
                    // Re-read when the rows change. The revision is part of the
                    // condition: a bare read of it would be dropped by the QML
                    // compiler, and the binding would not depend on it.
                    info: page.previewOpen && page.previewRevision >= 0 && list.count > 0 && page.previewIndex >= 0
                          ? page.clipboard.preview(page.previewIndex) : ({})
                    opacity: page.textEditor !== null && page.textEditor.visible ? 0 : 1 // its place taken by the words being changed
                }
            }
            // One local file or folder copied: as the search's preview shows
            // it, over the preview's content (GitHub #324). Not in the display
            // process (no FilePreview there): the list of files stays.
            Loader {
                id: fileView
                property bool made: false
                readonly property bool wantsFile: Boolean(page.clipboard.filePreview) && page.preview !== null
                                                  && page.preview.visible && (page.preview.info.filePath ?? "").length > 0
                onWantsFileChanged: if (wantsFile) made = true
                readonly property bool shown: active && page.preview !== null && page.preview.visible && page.preview.opacity > 0
                                              && (page.preview.info.filePath ?? "").length > 0
                active: Boolean(page.clipboard.filePreview) && (made || wantsFile)
                visible: shown
                x: page.preview ? page.preview.x : 0
                width: page.preview ? page.preview.width : 0
                height: page.preview ? page.preview.contentBottom : 0
                sourceComponent: ClipFilePreview {
                    host: page.clipboard
                    metrics: page.metrics
                    file: (page.preview?.info.files ?? [])[0] ?? ({})
                    path: fileView.shown && page.preview ? page.preview.info.filePath : ""
                    isDir: page.preview?.info.fileIsDir ?? false
                    padding: page.preview ? page.preview.padding : 16
                    offsetX: fileView.x
                    offsetY: page.preview ? page.preview.parentTop : 0
                    pictureViewed: page.pictureViewOpen
                    onPictureClicked: page.togglePictureView()
                }
            }
            Loader {
                id: textEditorLoader
                active: page.editingId > 0
                sourceComponent: ClipTextEditor {
                    metrics: page.metrics
                    dpr: page.dpr
                    visible: page.preview !== null && page.preview.visible && page.editingId > 0
                    x: page.preview ? page.preview.x : 0
                    width: page.preview ? page.preview.width : 0
                    height: page.preview ? page.preview.height : 0
                    resizeMargin: page.preview ? page.preview.resizeMargin : 0
                    onSaveRequested: (text) => {
                        if (page.clipboard.setText(page.editingId, text))
                            page.endEdit(false)
                    }
                    onCancelled: page.endEdit(false)
                    // The list or the search clicked, another window: put by, not lost.
                    onFocusLost: page.endEdit(true)
                    onUiSizeRequested: (delta) => page.clipboard.adjustUiSize(delta)
                }
            }

            // The edge between the list and the preview: drag to size the
            // preview (the window's left edge stays), double click for the
            // default.
            MouseArea {
                id: edge
                visible: page.previewOpen && !page.findingGroup
                x: listArea.width // the line and 7 px of the preview; the scroll bar ends before it
                width: 8
                height: parent.height
                hoverEnabled: true
                cursorShape: Qt.SplitHCursor
                preventStealing: true
                property real pressX: 0
                property int pressWidth: 0
                property bool moved: false
                onPressed: (mouse) => {
                    page.clearHover()
                    page.previewSizing = true
                    pressX = mouse.x
                    pressWidth = page.previewWidth
                    moved = false
                }
                onPositionChanged: (mouse) => {
                    if (!pressed)
                        return
                    const wanted = pressWidth + Math.round(mouse.x - pressX)
                    if (wanted !== page.previewWidth) {
                        moved = true
                        page.previewResizing(wanted)
                    }
                }
                onReleased: {
                    page.previewSizing = false
                    if (moved)
                        page.previewResized()
                }
                onCanceled: {
                    page.previewSizing = false
                    if (moved)
                        page.previewResized()
                }
                onDoubleClicked: {
                    moved = false
                    page.previewWidthReset()
                }
            }
        }

        ClipGroupPicker {
            id: groupPicker
            visible: page.findingGroup
            x: body.x
            y: body.y
            width: body.width
            height: body.height
            groups: page.clipboard.categories
            query: page.groupQuery
            flipped: page.flipped
            dpr: page.dpr
            rowHeight: page.rowHeight
            onChosen: group => page.enterGroup(group)
        }
        Text {
            visible: page.findingGroup
            y: footer.y
            height: footer.height
            width: parent.width
            text: qsTr("↑ ↓ 选择 · Enter 进入 · Esc 返回")
            color: Theme.faint
            font.pixelSize: page.metrics.uiCaption
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }

        Item { // footer: status or how picked rows are joined, and key hints; drags the window
            id: footer
            objectName: "clipboardFooter"
            visible: !page.findingGroup && page.footerShown
            y: page.placed(page.footerFrom, height)
            width: parent.width
            implicitHeight: page.metrics.footerHeight
            height: implicitHeight

            Component.onCompleted: {
                page.frame.addDragArea(footer)
                page.frame.addControl(separatorChip)
                page.frame.addControl(spotKey)
                page.frame.addControl(clearKey)
            }

            Hook { // on its inner edge
                y: page.flipped ? parent.height - height : 0
                width: parent.width
                height: Theme.edge(page.dpr)
                part: Theme.separator
                dpr: page.dpr
            }

            Text {
                id: statusLabel
                anchors.left: parent.left
                anchors.leftMargin: 18
                anchors.right: holdNote.visible ? holdNote.left
                             : spotKey.visible ? spotKey.left
                             : pinyinNote.visible ? pinyinNote.left
                             : hints.shown ? hints.left : infoButton.left
                anchors.rightMargin: (holdNote.visible || spotKey.visible || pinyinNote.visible || hints.shown ? 12 : 8) + clearKey.room
                anchors.verticalCenter: parent.verticalCenter
                // Beside the hold's note only if it fits whole: the note says what letting go does.
                visible: page.selectedCount === 0
                         && (!holdNote.visible || statusLabel.implicitWidth <= footer.width - hints.reserved - holdNote.width)
                text: page.clipboard.statusText
                textFormat: Text.PlainText
                color: Theme.subtext
                font.pixelSize: page.metrics.uiBody
                elide: Text.ElideRight
            }

            // 清空, right after the count it empties (Clipboard.clearHistory; website
            // feedback 1a9469e2: a history grown messy could only be emptied in
            // the settings): every entry in no group goes, 固定 and the groups
            // stay, and Ctrl+Z brings them back, so nothing is asked. Beside the
            // count only: a message has the line to itself, picked rows and a
            // held hotkey say their own; gone when there is nothing to clear.
            Item {
                id: clearKey
                objectName: "clipClearKey"

                readonly property bool able: page.clipboard.clearable > 0
                readonly property real room: visible ? width + 2 : 0 // what the count leaves it, and the hints

                visible: able && page.selectedCount === 0 && !page.clipboard.flashing && page.clipboard.recording
                         && !holdNote.visible && !pinyinNote.visible
                x: Theme.snap(statusLabel.x + Math.min(statusLabel.implicitWidth, statusLabel.width) + 2, page.dpr)
                anchors.verticalCenter: parent.verticalCenter
                width: 28
                height: 28
                Accessible.role: Accessible.Button
                Accessible.name: clearTip.text
                Accessible.onPressAction: page.clipboard.clearHistory()

                Hook {
                    id: clearSurface
                    anchors.fill: parent
                    part: Theme.keySurface
                    hovered: clearArea.containsMouse
                    pressed: clearArea.pressed
                    flat: true
                    corner: Theme.chipRadius
                    role: "toolbar"
                    dpr: page.dpr
                }
                Glyph {
                    x: Theme.snap((parent.width - width) / 2, page.dpr)
                    y: Theme.snap((parent.height - height) / 2, page.dpr)
                    glyph: "ph:broom"
                    size: 18 // as the info key at the other end
                    color: clearSurface.out("foreground", clearArea.containsMouse ? Theme.text : Theme.subtext)
                    inkScale: clearSurface.out("contentScale", 1)
                }
                MouseArea {
                    id: clearArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: page.clipboard.clearHistory()
                }
            }

            Row { // picked: how many (some may be out of the list), and joined by what
                anchors.left: parent.left
                anchors.leftMargin: 18
                anchors.verticalCenter: parent.verticalCenter
                visible: page.selectedCount > 0
                spacing: 8

                Text { // the order they go in: on the rows
                    anchors.verticalCenter: parent.verticalCenter
                    // Ctrl+A in 全部 skips pinned and grouped entries so Delete never wipes them.
                    width: page.keptLeft > 0 ? Math.min(implicitWidth, infoButton.x - 18 - 8) : implicitWidth
                    elide: Text.ElideRight
                    text: page.keptLeft > 0 ? qsTr("已选 %1 条（固定和分组 %2 条已保留）").arg(page.selectedCount).arg(page.keptLeft)
                        : page.selectedCount === 1 ? qsTr("已选 1 条，Esc 取消选择")
                                                   : qsTr("已选 %Ln 条，合在一起，用", "", page.selectedCount)
                    color: Theme.subtext
                    font.pixelSize: page.metrics.uiBody
                }
                Item {
                    id: separatorChip
                    visible: page.selectedCount >= 2 && page.keptLeft === 0
                    anchors.verticalCenter: parent.verticalCenter
                    width: separatorText.implicitWidth + 20
                    height: 26

                    Hook { // the style's key (a button in the footer), round as a chip
                        id: separatorKey
                        anchors.fill: parent
                        part: Theme.keySurface
                        hovered: separatorArea.containsMouse
                        pressed: separatorArea.pressed
                        flat: false
                        corner: Theme.pillRadius(separatorChip.height)
                        role: "footer"
                        dpr: page.dpr
                    }

                    Text {
                        id: separatorText
                        anchors.centerIn: parent
                        anchors.verticalCenterOffset: separatorKey.out("contentOffsetY", 0)
                        text: page.clipboard.separatorName
                        color: separatorKey.out("foreground", Theme.text)
                        font.pixelSize: page.metrics.uiCaption
                    }
                    MouseArea {
                        id: separatorArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: page.clipboard.cycleSeparator()
                    }
                }
                Text {
                    visible: separatorChip.visible
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("隔开")
                    color: Theme.subtext
                    font.pixelSize: page.metrics.uiBody
                }
            }

            Row {
                id: hints
                anchors.right: infoButton.left
                anchors.rightMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                spacing: 14

                // Room for them all, unless rows are picked: what says so (and
                // what several are joined with) takes it.
                readonly property bool roomy: page.selectedCount === 0 || page.previewOpen
                // Beside the hints: the status's margin and gap, the info button.
                readonly property real reserved: 18 + 12 + 8 + infoButton.width + infoButton.anchors.rightMargin + clearKey.room
                // Out of the way of a message too long to share the line with
                // them ("已删除 1 条，按 Ctrl+Z 撤销"), while it shows.
                // Pinned without the keys: no key does anything here; the
                // status says what a click does.
                readonly property bool shown: !page.simple // simple: shown for what it has to say, not for the keys
                                              && !(page.clipboard.pinned && !page.clipboard.keysRouted && !page.Window.active)
                                              && page.editingId === 0 // the keys are the editor's, which says its own
                                              && page.keptLeft === 0 // what Ctrl+A left out has the line
                                              && (page.selectedCount > 0
                                                  || statusLabel.implicitWidth <= footer.width - reserved - implicitWidth)
                // Still laid out when unseen: its width tells when it fits again.
                opacity: shown && !pinyinNote.visible && !holdNote.visible && !spotKey.visible ? 1 : 0

                // The ones always there, and their gaps; then Tab's and →'s
                // where there is room beside them and the status (beside the
                // list alone there often is not). The rest: the info button.
                readonly property real alwaysWidth: {
                    const widths = [enterHint, backHint].filter(h => h.visible).map(h => h.fullWidth)
                    return widths.reduce((sum, w) => sum + w, 0) + Math.max(0, widths.length - 1) * spacing
                }
                readonly property real free: footer.width - reserved - statusLabel.implicitWidth - alwaysWidth
                readonly property bool tabFits: page.selectedCount < 2 && spacing + tabHint.fullWidth <= free
                readonly property bool previewFits: page.selectedCount === 0
                    && (tabFits ? spacing + tabHint.fullWidth : 0) + spacing + previewHint.fullWidth <= free

                KeyHint { dpr: page.dpr; id: enterHint; metrics: page.metrics; keys: "Enter"; label: page.pasteLabel }
                KeyHint { dpr: page.dpr; id: backHint; metrics: page.metrics; keys: "Esc"; label: qsTr("返回"); visible: page.intoField && hints.roomy }
                KeyHint { dpr: page.dpr; id: tabHint; metrics: page.metrics; keys: "Tab"; label: page.choosingSource ? qsTr("来源") : qsTr("分组"); visible: hints.tabFits }
                KeyHint {
                    dpr: page.dpr
                    id: previewHint
                    metrics: page.metrics
                    keys: "→"
                    label: page.previewOpen ? qsTr("关闭预览") : qsTr("预览")
                    visible: hints.previewFits
                }
            }

            // In the key hints' place for a while, the field not empty (see
            // page.pinyinHint): pinyin finds Chinese. Only while the keys come
            // from the program in front, which is when no input method has them.
            Text {
                id: pinyinNote
                objectName: "clipboardInputMethodNote"
                readonly property bool shown: pinyinHintTimer.running && page.selectedCount === 0
                                              && page.clipboard.keysRouted && !holdNote.shown && !page.clipboard.spotOffered
                anchors.right: infoButton.left
                anchors.rightMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                width: Math.min(implicitWidth, footer.width - hints.reserved - statusLabel.implicitWidth) // never over the status
                opacity: shown ? 1 : 0
                visible: opacity > 0
                Behavior on opacity { enabled: SystemTheme.animations && (page.Window.window?.visible ?? false); NumberAnimation { duration: 150 } }
                text: page.pinyinNoteText
                textFormat: Text.PlainText
                color: Theme.faint
                font.pixelSize: page.metrics.uiBody
                elide: Text.ElideRight
            }

            // In the key hints' place after the window was dragged while it
            // opens elsewhere next time: one press keeps it here (GitHub #682).
            Item {
                id: spotKey
                objectName: "clipSpotKey"
                visible: page.clipboard.spotOffered && page.selectedCount === 0 && !holdNote.shown
                anchors.right: infoButton.left
                anchors.rightMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                width: spotText.implicitWidth + 20
                height: 26
                Accessible.role: Accessible.Button
                Accessible.name: spotText.text
                Accessible.onPressAction: page.clipboard.keepSpot()

                Hook {
                    id: spotSurface
                    anchors.fill: parent
                    part: Theme.keySurface
                    hovered: spotArea.containsMouse
                    pressed: spotArea.pressed
                    flat: false
                    corner: Theme.pillRadius(spotKey.height)
                    role: "footer"
                    dpr: page.dpr
                }
                Text {
                    id: spotText
                    anchors.centerIn: parent
                    anchors.verticalCenterOffset: spotSurface.out("contentOffsetY", 0)
                    text: qsTr("记住这个位置")
                    color: spotSurface.out("foreground", Theme.text)
                    font.pixelSize: page.metrics.uiCaption
                }
                MouseArea {
                    id: spotArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: page.clipboard.keepSpot()
                }
            }

            // In the key hints' place while letting go of the hotkey pastes the
            // current row (GitHub #107, Clipboard.holdHint): only once it does,
            // a step made or held a second, so a quick press shows nothing.
            Row {
                id: holdNote
                readonly property bool shown: page.clipboard.holdHint && list.count > 0
                // Where the line is short (a narrow list, longer words), Esc's goes first.
                readonly property bool escFits: holdReleaseHint.fullWidth + spacing + holdEscHint.fullWidth
                                                <= footer.width - hints.reserved
                anchors.right: infoButton.left
                anchors.rightMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                spacing: 14
                opacity: shown ? 1 : 0
                visible: opacity > 0
                Behavior on opacity { enabled: SystemTheme.animations && (page.Window.window?.visible ?? false); NumberAnimation { id: holdFade; duration: 150 } }

                KeyHint { dpr: page.dpr; id: holdReleaseHint; metrics: page.metrics; keys: page.clipboard.holdKeys; label: qsTr("松开粘贴") }
                KeyHint { dpr: page.dpr; id: holdEscHint; metrics: page.metrics; keys: "Esc"; label: qsTr("取消"); visible: holdNote.escFits }
            }

            // The other keys, when it is clicked.
            ShortcutsButton {
                id: infoButton
                objectName: "shortcutsButton"
                visible: !page.simple

                readonly property string modifier: page.numberKey === Qt.Key_Alt ? "Alt" : "Ctrl"

                host: page.clipboard
                frame: page.frame
                anchors.right: parent.right
                anchors.rightMargin: 6
                anchors.verticalCenter: parent.verticalCenter
                where: "clipboard"
                context: ({
                    numberModifier: page.numberKey < 0 ? "" : modifier, // the numbers in the rows' left column
                    directDigits: page.directDigits,
                    intoField: page.intoField,
                    plainByDefault: page.clipboard.pastePlain,
                    holdKey: page.clipboard.holdToStep ? page.clipboard.shortcut : "",
                    clipKeys: page.clipboard.actionKeys
                })
            }
        }
    }

    HoverTip {
        target: !page.entryDragActive && separatorArea.containsMouse ? separatorChip : null
        text: qsTr("点一下换一种：换行、空格、逗号、Tab、不分隔")
    }

    HoverTip {
        target: !page.entryDragActive && spotArea.containsMouse ? spotKey : null
        text: qsTr("以后剪贴板都开在这里；设置 › 剪贴板里可以改回")
    }

    HoverTip {
        id: clearTip
        target: !page.entryDragActive && clearArea.containsMouse ? clearKey : null
        text: page.clipboard.clearable < page.clipboard.total
              ? qsTr("清空 %Ln 条，固定和分组里的保留（Ctrl+Z 可撤销）", "", page.clipboard.clearable)
              : qsTr("清空全部 %Ln 条（Ctrl+Z 可撤销）", "", page.clipboard.clearable)
    }

    HoverTip {
        target: !page.entryDragActive && pinButton.tipWanted ? pinButton : null
        text: pinButton.tip
        shortcut: pinButton.tipShortcut
    }
    HoverTip {
        target: !page.entryDragActive && syncButton.tipWanted ? syncButton : null
        text: syncButton.tip
    }
    HoverTip {
        target: !page.entryDragActive && groupButton.tipWanted ? groupButton : null
        text: groupButton.tip
        shortcut: groupButton.tipShortcut
    }

    HoverTip {
        target: !page.entryDragActive && eyeButton.tipWanted ? eyeButton : null
        text: eyeButton.tip
        shortcut: eyeButton.tipShortcut
    }

    Item {
        id: entryDragGhost
        objectName: "clipEntryDragGhost"
        visible: page.entryDragActive
        z: 200

        readonly property bool hasTarget: page.entryDropTarget !== null
        readonly property string targetGlyph: !hasTarget
            ? (page.entryDragCount > 1 ? "ph:stack"
               : page.entryDragKind === 1 ? "ph:link"
               : page.entryDragKind === 2 || page.entryDragKind === 3 ? "ph:folder"
               : page.entryDragKind === 4 ? "ph:image" : "ph:text-aa")
            : page.entryDropTarget.kind === "new" ? "ph:folder-plus"
            : page.entryDropTarget.group === 0 ? "ph:folder-minus"
            : page.entryDropTarget.pinned ? "ph:push-pin" : "ph:folder"
        readonly property string labelText: !hasTarget
            ? (page.entryDragCount > 1
               ? qsTr("拖动 %Ln 条到分组", "", page.entryDragCount)
               : page.entryDragLabel.length > 0 ? page.entryDragLabel : qsTr("拖动到分组"))
            : page.entryDropTarget.kind === "new"
               ? (page.entryDragCount > 1 ? qsTr("移 %Ln 条到新分组…", "", page.entryDragCount) : qsTr("移到新分组…"))
            : page.entryDropTarget.group === 0
               ? (page.entryDragCount > 1 ? qsTr("移出分组（%Ln 条）", "", page.entryDragCount) : qsTr("移出分组"))
            : page.entryDropTarget.pinned
               ? (page.entryDragCount > 1 ? qsTr("固定 %Ln 条", "", page.entryDragCount) : qsTr("固定"))
            : (page.entryDragCount > 1
               ? qsTr("移 %1 条到“%2”").arg(page.entryDragCount).arg(page.entryDropTarget.title)
               : qsTr("移到“%1”").arg(page.entryDropTarget.title))
        readonly property real hPad: 10
        readonly property real iconGap: 6
        readonly property real maxWidth: Math.max(120, Math.min(240, page.width - 24))
        readonly property real maxTextWidth: Math.max(40, maxWidth - hPad * 2 - 14 - iconGap)

        TextMetrics {
            id: ghostMetrics
            font: ghostText.font
            text: entryDragGhost.labelText
        }

        width: Theme.snapUp(Math.min(maxWidth, hPad * 2 + 14 + iconGap + ghostMetrics.advanceWidth), page.dpr)
        height: Theme.snap(page.metrics.chipHeight + 4, page.dpr)
        readonly property real preferredY: page.entryDragPos.y - height - 14
        x: Theme.snap(Math.max(8, Math.min(page.width - width - 8, page.entryDragPos.x + 14)), page.dpr)
        y: Theme.snap(Math.max(6, Math.min(page.height - height - 8,
            preferredY >= 6 ? preferredY : page.entryDragPos.y + 18)), page.dpr)

        Hook {
            anchors.fill: parent
            lazy: true
            visible: !entryDragGhost.hasTarget
            part: Theme.menuFrame
            dpr: page.dpr
        }

        Rectangle {
            anchors.fill: parent
            visible: entryDragGhost.hasTarget
            radius: Theme.chipRadius
            color: Theme.accentFill
        }

        Row {
            x: entryDragGhost.hPad
            y: Theme.snap((parent.height - height) / 2, page.dpr)
            spacing: entryDragGhost.iconGap

            Glyph {
                anchors.verticalCenter: parent.verticalCenter
                glyph: entryDragGhost.targetGlyph
                size: 14
                color: entryDragGhost.hasTarget ? Theme.accentText : Theme.subtext
            }
            Text {
                id: ghostText
                anchors.verticalCenter: parent.verticalCenter
                width: Math.min(ghostMetrics.advanceWidth, entryDragGhost.maxTextWidth)
                text: entryDragGhost.labelText
                textFormat: Text.PlainText
                elide: Text.ElideRight
                maximumLineCount: 1
                color: entryDragGhost.hasTarget ? Theme.accentText : Theme.text
                font.pixelSize: page.metrics.uiTab
                font.weight: entryDragGhost.hasTarget ? Theme.fontStrong : Font.Normal
            }
        }
    }

    // While the menu is open, a click anywhere on the page closes it (a right
    // click on a row then opens it again there).
    MouseArea {
        anchors.fill: parent
        enabled: page.menuOpen
        acceptedButtons: Qt.AllButtons
        onPressed: (mouse) => {
            page.closeContextMenu()
            mouse.accepted = mouse.button !== Qt.RightButton
        }
        onWheel: (wheel) => page.closeContextMenu()
    }

    Loader {
        id: menuLoader
        active: false
        sourceComponent: ContextMenu {
            host: page.clipboard
            onTriggered: (row, action) => {
                if (page.menuTypeFilter)
                    page.clipboard.triggerTypeFilter(action)
                else if (page.menuCategory >= 0)
                    page.clipboard.triggerCategory(row, action)
                else
                    page.clipboard.trigger(row, action)
            }
        }
    }
}
