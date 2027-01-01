pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// The launcher window: search bar, up to eight results, status footer.
// Keyboard first: everything works without touching the mouse. The clipboard
// history (Win+V) has a window of its own (ClipboardWindow.qml); opened from
// the search box, it drops down under it, and the rows and the footer fold
// away until it is gone: the box shows what a paste goes into.
Window {
    id: window

    required property Launcher launcher
    required property Clipboard clipboard
    required property Placement placement
    required property WindowFrame frame

    // The clipboard dropped down under the search box (see above).
    readonly property bool clipboardBelow: clipboard.active && clipboard.field === searchBar.field

    // Grown into the search panel (Launcher.panel, Panel.qml): the filters
    // down the left, the rows in columns. The app sizes the window for it
    // (App::setPanel), so the bindings on the window's size let go then;
    // the rows' list and the search bar are the panel's own, and everything
    // here that works a list or the bar goes through `view` and `searchBar`.
    readonly property bool panel: launcher.panel
    // Made ahead, a little at a time without holding anything up, when the
    // app asks (App::createWindow); else on the first expanding. Kept from
    // then on.
    property bool preloadPanel: false
    onPreloadPanelChanged: if (preloadPanel) panelLoader.active = true
    function makePanel() { // now, all of it (a preload under way is finished)
        panelLoader.asynchronous = false
        panelLoader.active = true
    }
    readonly property Panel panelPage: panelLoader.item
    readonly property bool columnMenuOpen: panelPage !== null && panelPage.columnMenuOpen
    readonly property var view: panel && panelPage ? panelPage.view : appsMode ? appsGrid : boxList
    readonly property int gridColumns: panel && panelPage ? panelPage.gridColumns : appsMode ? appsGrid.columns : 1
    // Keep the input method in the text field while arrows browse the grid.
    // Typing or clicking the field returns horizontal arrows to its caret.
    property bool galleryNavigation: false
    readonly property SearchBar searchBar: panel && panelPage ? panelPage.searchBar : boxBar
    readonly property int viewRowHeight: panel && panelPage ? panelPage.rowHeight : appsMode ? appsGrid.tileHeight : rowHeight

    readonly property bool folderMode: !panel && launcher.folderSearch
    // 应用 (GitHub #296): the rows are a grid of app icons (AppsGrid), there with nothing typed too.
    readonly property bool appsMode: !panel && launcher.rowsAreApps
    readonly property bool pureEmpty: launcher.pureSearch && !panel && !folderMode && !launcher.inTaskbarBox && !appsMode
                                      && launcher.query.trim().length === 0 && searchBar.composition.length === 0
    readonly property int rowHeight: folderMode ? 40 : Theme.rowHeight
    // Read once here for all the window's parts and rows (GitHub #111): every
    // item that reads Screen has an attached object of its own.
    readonly property real dpr: Screen.devicePixelRatio > 0 ? Screen.devicePixelRatio : 1
    // The user's (设置 › 外观 › 搜索框显示行数); typed in a folder's window, no more than 6.
    readonly property int maxRows: folderMode ? Math.min(6, launcher.maxRows) : launcher.maxRows
    readonly property int minRows: 3 // the window settles no lower than these fit below
    // Everything but the rows: header, the strip of kinds of file, divider,
    // the list's margins, footer. Budget the full strip in every scope so
    // opening it does not change the row count. At the taskbar the list
    // gives the strip its room instead.
    readonly property int chromeHeight: chromeBesideTiles + favoriteTiles.height + favoriteListGroups.height // favorites chrome over the rows
    readonly property int chromeBesideTiles: searchBar.implicitHeight + (fullHeight || folderMode ? 0 : typeStrip.fullHeight) + 1 + 8
                                             + footer.implicitHeight + (showScopeBar ? scopeBar.implicitHeight : 0)
    // The favorites' lines as icons: the user's number (Settings::favoriteTileLines),
    // fewer where the screen would not leave the fewest rows under them. When no
    // start list is shown below (NoStartList), only reserve room for rows that
    // actually exist (e.g. a keep-awake status row) so the icon grid gets full room.
    readonly property int reservedRowsBelow: launcher.startList === Launcher.NoStartList
        ? Math.min(minRows, Math.max(0, launcher.results.count - tileRows)) : minRows
    // TypeStrip's animated height sizes this window through the column, so
    // its outer edge, rows and footer follow the same animation. At the
    // taskbar the list gives the strip its room and the window stays full height.
    // As many rows as fit between the window's top and the bottom of the screen
    // (with the caption over the rows found elsewhere, when it is among them).
    readonly property int fitRows: Math.max(minRows, Math.min(maxRows,
                                            Math.floor((placement.room - chromeHeight - captionRoom - (fullHeight ? 0 : detailSpace)) / rowHeight)))
    // Rows whose title is the payload (a translation, a sum: a plugin's row
    // that only copies, ResultModel.copyTexts) and one of them cut short by
    // its line (GitHub #117): the list gets a text area (detailBlock) under
    // the rows, tall enough for the longest of them, and it shows the text of
    // the current row when that is one. So the window changes its height only
    // when the results change, not as the selection moves. The rows keep
    // their one height; the area is budgeted in fitRows (within the screen),
    // or, at the taskbar, takes room from the list.
    property var copyTexts: [] // per row, "" for any other
    function refreshCopyTexts() { copyTexts = panel ? [] : launcher.results.copyTexts() }
    Connections {
        target: window.panel ? null : window.launcher.results
        function onModelReset() { Qt.callLater(window.refreshCopyTexts) }
        function onRowsInserted() { Qt.callLater(window.refreshCopyTexts) }
        function onRowsRemoved() { Qt.callLater(window.refreshCopyTexts) }
        function onRowsMoved() { Qt.callLater(window.refreshCopyTexts) }
        function onLayoutChanged() { Qt.callLater(window.refreshCopyTexts) }
        function onDataChanged() { Qt.callLater(window.refreshCopyTexts) }
    }
    QtObject { Component.onCompleted: window.refreshCopyTexts() }
    FontMetrics { id: detailMetrics; font.pixelSize: Theme.uiTitle }
    // A row's title gets about the list's width less its icon and the buttons
    // (a little less, so that no cut row is missed).
    readonly property real detailLine: Math.max(0, boxList.width - 160)
    readonly property string detailLongest: {
        if (panel || clipboardBelow)
            return ""
        let best = ""
        let wide = detailLine
        for (const t of copyTexts) {
            const w = t ? detailMetrics.advanceWidth(t) : 0
            if (w > wide) {
                best = t
                wide = w
            }
        }
        return best
    }
    // What the area shows: the current row's text; empty on any other row.
    readonly property string detailText: detailLongest.length === 0 ? "" : (copyTexts[boxList.currentIndex] || "")
    readonly property int detailSpace: detailLongest.length === 0 ? 0
                                       : fullHeight ? Math.min(detailBlock.wanted, Math.max(0, (listRows - 1) * rowHeight))
                                       : detailBlock.wanted
    // Typed in a folder's window, its own rows first (GitHub #110): the rows
    // found elsewhere start here (Launcher.results.elsewhereRow; -1: none),
    // under a caption between the rows (ElsewhereCaption, the list's section
    // heading). Among the rows the window shows, the list area grows by it;
    // at the taskbar the area keeps its height, and the rows scroll.
    readonly property int elsewhereRow: launcher.results.elsewhereRow
    readonly property int captionHeight: Theme.labelRowHeight
    readonly property int captionRoom: !fullHeight && elsewhereRow >= 0
                                       && elsewhereRow < Math.min(maxRows, Math.floor((placement.room - chromeHeight) / rowHeight))
                                       ? captionHeight : 0
    // Only where it fits: at the fewest rows (minRows) the window keeps those
    // and the caption scrolls with the rows, as at the taskbar.
    readonly property int captionSpace: !fullHeight && elsewhereRow >= 0 && elsewhereRow < listRows
                                        && listRows * rowHeight + hintSpace + captionHeight <= placement.room - chromeHeight
                                        ? captionHeight : 0
    // The row at `y` in the list (its content's own coordinates), a caption
    // taken as part of the row after it (`after`), or of the one before. With
    // one, the rows are not all of a height: the list places those it has not
    // made by their average size, so the ones made are asked where they are
    // (again once laid out: contentHeight); where there is none, counted.
    function rowAtY(y, after) {
        const h = viewRowHeight
        if (h <= 0)
            return tileRows
        const origin = view.originY
        if (panel || appsMode || boxList.contentHeight <= 0)
            return Math.floor((y - origin) / h) + tileRows // the tiles' rows take no room in the list
        const at = boxList.indexAt(boxList.contentX + 1, y)
        if (at >= 0)
            return at
        if (elsewhereRow < 0)
            return Math.floor((y - origin) / h) + tileRows
        const under = boxList.itemAtIndex(elsewhereRow)
        const top = under ? under.y - captionHeight : origin + elsewhereRow * h
        if (y >= top && y < top + captionHeight)
            return after ? elsewhereRow : elsewhereRow - 1
        return Math.floor(((y < top ? y : y - captionHeight) - origin) / h)
    }
    readonly property bool contentMode: launcher.scope === Launcher.Content
    readonly property string trimmedQuery: launcher.query.trim()
    // What was typed, on one line to show it (with a line break in it, it
    // would spread over the window).
    readonly property string shownQuery: trimmedQuery.replace(/\s+/g, " ")
    // After the list area has closed (see settleRows), not while it is held
    // open. Set in settleEmpty, with what it says (emptyShown*): it stays as
    // it is while the next search runs, as the rows do (Launcher.stale), and
    // goes when that one has rows or has found nothing too. Taken away as the
    // search started (Tab from 内容 back to 全部), the window shrank to the
    // search box and grew again for the rows a frame later.
    property bool showEmptyState: false
    property string emptyShownTitle
    property string emptyShownHint
    property var emptyShownHints: []
    property bool dimEmpty: false // held long enough to notice (as dimRows): it is the last query's
    function settleEmpty() {
        // Not while the key that opened it from a file manager is on its
        // way: "没有找到" of the folder alone showed until its rows came (GitHub #234).
        if (trimmedQuery.length > 0 && view.count === 0 && !launcher.searching && shownRows === 0 && !appsMode
                && !launcher.typingAwaited) {
            emptyShownTitle = emptyTitle
            emptyShownHint = emptyHint
            emptyShownHints = hints
            showEmptyState = true
            emptyDimDelay.stop()
            dimEmpty = false
        } else if (showEmptyState && trimmedQuery.length > 0 && view.count === 0 && launcher.searching) {
            if (!dimEmpty && !emptyDimDelay.running)
                emptyDimDelay.start()
        } else {
            showEmptyState = false
            emptyDimDelay.stop()
            dimEmpty = false
        }
    }
    Timer {
        id: emptyDimDelay
        interval: 250 // as dimDelay
        onTriggered: window.dimEmpty = true
    }
    onTrimmedQueryChanged: Qt.callLater(settleRows)
    readonly property bool typingAwaited: launcher.typingAwaited
    onTypingAwaitedChanged: Qt.callLater(settleRows)
    onEmptyTitleChanged: Qt.callLater(settleRows)
    onEmptyHintChanged: Qt.callLater(settleRows)

    // What the search behind the rows passed over (Launcher.leftOutHints:
    // files over the size limit, system folders, other kinds of text, a USB
    // drive not indexed): said in rows after the last result, each with what
    // a click does (searched this once), or with Enter once ↓ past the last
    // row has put the keyboard on one (hintIndex; as homeIndex for the apps
    // above), ↓ ↑ going along them. With no result at all, the empty state
    // lists them instead, and ↓ ↑ Enter work there too. The one running
    // shows how far it is; Enter or a click on it stops it.
    // Typed in a folder's window, that folder alone searched: where it looked
    // and the ways to widen it ("everywhere", "level") in a bar held under
    // the rows (ScopeBar, GitHub #246), not after the last of them. With no
    // rows, under 没有找到 as before.
    readonly property var scopeHints: launcher.leftOutHints.filter(h => h.kind === "everywhere" || h.kind === "level")
    readonly property bool showScopeBar: scopeHints.length > 0 && view.count > 0 && !panel && !fullHeight
                                         && !pureEmpty && !clipboardBelow
    readonly property var hints: showScopeBar ? launcher.leftOutHints.filter(h => h.kind !== "everywhere" && h.kind !== "level")
                                              : launcher.leftOutHints
    readonly property bool showHints: hints.length > 0 && view.count > 0 && !panel
    readonly property int hintHeight: Theme.hintRowHeight
    // Room for the rows after the last result: when every result is shown
    // without scrolling (else they come into view at the end), and the window
    // keeps its own height (at the taskbar the list area is as tall as it gets).
    readonly property int hintSpace: showHints && !fullHeight && shownRows < fitRows ? hints.length * hintHeight : 0
    property int hintIndex: -1 // the hint the keyboard is on; -1: none
    // Where the current row stood in the list when the launcher went
    // (Settings::reopenWhereLeft): opened again on it, it stands there again.
    property string leftPath
    property real leftRowY
    property int rowsBeforeHints: 0 // view.count when the keyboard went onto the hints: where what one brings starts
    function enterHints() {
        rowsBeforeHints = view.count
        hintIndex = 0
        view.currentIndex = -1
        view.positionViewAtEnd()
    }
    function takeHint(index) {
        if (index < 0 || index >= hints.length)
            return
        if (hints[index].running)
            launcher.stopLeftOut()
        else
            launcher.searchLeftOut(hints[index].kind)
    }
    function takeHint2(index) { // the second link on the row (a hint's kind2): by mouse
        if (index >= 0 && index < hints.length && hints[index].kind2)
            launcher.searchLeftOut(hints[index].kind2)
    }
    onHintsChanged: {
        Qt.callLater(settleRows) // what the empty state lists
        // Changed under the keyboard (one taken up: it alone, running; done:
        // the rest, or none): the hint in the same place, or, none left, the
        // first row the one taken up brought in (they go after the last
        // row), else the last row.
        if (hintIndex < 0)
            return
        if (hints.length > 0) {
            hintIndex = Math.min(hintIndex, hints.length - 1)
        } else {
            hintIndex = -1
            if (view.count > 0) {
                view.currentIndex = Math.min(rowsBeforeHints, view.count - 1)
                revealCurrent()
            }
        }
    }
    // Nothing is named as typed, and these rows are guesses: a note over them
    // (Launcher.approximateHeading), above the list so the rows stay where
    // the number keys count them. A hint row's height: it must be seen.
    readonly property int headingHeight: launcher.approximateHeading.length > 0 && view.count > 0 ? Theme.hintRowHeight : 0
    // Opened from the taskbar (its button, Win+S), the window stands on the
    // taskbar: the list area keeps the height of all the rows that fit, so
    // the search box stays where it is as results come and go.
    readonly property bool fullHeight: placement.atTaskbar && !clipboardBelow
    readonly property int listRows: fullHeight || appsMode ? fitRows : shownRows // the grid keeps its room
    readonly property int appsGroupBarHeight: appsMode && launcher.appsView === Launcher.FavoriteApps
                                              && trimmedQuery.length === 0 && launcher.appFavoriteGroups.length > 0
                                              ? Theme.labelRowHeight : 0
    // The height those rows take. A plugin's rows may have looks of their own
    // (a dictionary's headings are shorter than a row): with all of them on
    // screen, the list ends where they do. Never taller: longer rows scroll.
    // In 应用 (outside taskbar fullHeight), align to whole tile rows so the
    // bottom row's labels are never sliced in half.
    readonly property real rowsHeight: {
        const full = listRows * rowHeight
        if (appsMode && !fullHeight) {
            const tileH = appsGrid.tileHeight
            const tileRowsFit = Math.max(2, Math.floor(Math.max(tileH * 2, full - appsGroupBarHeight) / tileH))
            return appsGroupBarHeight + tileRowsFit * tileH
        }
        if (panel || appsMode || fullHeight || tileRows > 0 || launcher.pluginKeyword.length === 0
                || boxList.count !== listRows || boxList.contentHeight <= 0)
            return full
        return Math.min(full, Math.ceil(boxList.contentHeight))
    }
    // There, with nothing typed: the apps opened most in a row over the
    // recent ones, as Windows' own search starts out.
    // Which apps, launcher.homeApps says (the row's menu, openHomeMenu): the
    // favorite ones keep the row while there is none yet, with a line on how
    // one gets there.
    readonly property bool showHome: fullHeight && !appsMode && trimmedQuery.length === 0
                                     && (launcher.frequentApps.length > 0 || launcher.homeApps === Launcher.FavoriteHome)
    readonly property bool homeHasApps: showHome && launcher.frequentApps.length > 0 // the keyboard can go there
    // The app the keyboard is on (↑ from the first row); -1: in the view.
    property int homeIndex: -1
    onShowHomeChanged: if (!showHome) homeIndex = -1
    // The row's menu: a right click on an app (`index`) or on the row (-1),
    // its ⋯, the Menu key on an app. The rows' ContextMenu with a key of its own.
    readonly property string homeMenuKey: "home:"
    property int homeMenuIndex: -1
    function openHomeMenu(index, globalPos) {
        const fromKeyboard = globalPos === undefined
        if (fromKeyboard) {
            const tile = homeTiles.itemAt(index)
            globalPos = tile ? tile.mapToGlobal(8, tile.height - 4) : homeMore.mapToGlobal(0, homeMore.height + 2)
        }
        nameTip.dismiss()
        menuLoader.active = true
        homeMenuIndex = index
        const menu = menuLoader.item
        menu.popup(-1, homeMenuKey, launcher.homeMenuItems(index), globalPos, fromKeyboard)
    }
    Connections { // other apps in the row: the keyboard stays on one, a menu for one of them goes
        target: window.launcher
        function onFrequentAppsChanged() {
            if (window.menuOpen && window.contextMenu.key === window.homeMenuKey)
                window.closeContextMenu()
            const count = window.launcher.frequentApps.length
            if (window.homeIndex >= count) {
                if (count > 0)
                    window.homeIndex = count - 1
                else
                    window.leaveHome()
            }
        }
    }
    function enterHome() {
        homeIndex = 0
        view.currentIndex = -1
    }
    function leaveHome() {
        homeIndex = -1
        if (view.count > 0) {
            view.currentIndex = 0
            revealCurrent()
        }
    }

    // Nothing found: under the search box, or in the list area at full height.
    readonly property string emptyTitle: launcher.queryError.length > 0 ? launcher.queryError
        : launcher.runPrompt && launcher.runFolder.length > 0 ? qsTr("在 %1 中运行命令，按 Enter 运行").arg(launcher.runFolder)
        : launcher.runPrompt ? qsTr("输入要运行的命令，按 Enter 运行")
        : contentMode && launcher.whereMissing.length > 0
        ? qsTr("%1 不在索引里，没法在里面搜").arg(launcher.whereMissing)
        : contentMode && launcher.contentWhere.length > 0 && launcher.contentWords.length === 0
        ? qsTr("在 %1 里搜：接着输入要找的文字").arg(launcher.contentWhere)
        : contentMode && !launcher.contentFilesLabel ? qsTr("还没选择要搜索的文件类型")
        : contentMode && launcher.contentWhere.length > 0
        ? qsTr("%1 里没有 %2包含“%3”").arg(launcher.contentWhere).arg(launcher.contentFilesLabel)
                                      .arg(launcher.contentWords.replace(/\s+/g, " "))
        : contentMode
        ? qsTr("没有 %1包含“%2”").arg(launcher.contentFilesLabel).arg(shownQuery)
        : launcher.pluginKeyword.length > 0 && launcher.keywordWords.length > 0
        ? qsTr("%1 没有找到“%2”").arg(launcher.pluginLabel).arg(launcher.keywordWords.replace(/\s+/g, " "))
        : launcher.screenshotMode && launcher.screenshotEmptyReason === "clipboardOff"
        ? qsTr("剪贴板历史未开启，暂无截图历史")
        : launcher.screenshotMode && launcher.screenshotEmptyReason === "paused"
        ? qsTr("剪贴板已暂停，暂无截图历史")
        : launcher.screenshotMode && launcher.screenshotEmptyReason === "screenshotsOff"
        ? qsTr("未开启“记录截图”，暂无截图历史")
        : launcher.screenshotMode
        ? qsTr("还没有截图历史")
        : launcher.pluginKeyword.length > 0
        ? qsTr("%1 暂无结果").arg(launcher.pluginLabel)
        : qsTr("没有找到“%1”").arg(shownQuery)
    readonly property string emptyHint: launcher.runPrompt && launcher.runFolder.length > 0
        ? qsTr("例如 mkdir folder01、code .、git status；运行过的命令会列在这里")
        : launcher.runPrompt ? qsTr("例如 ipconfig /all、regedit、shell:startup；运行过的命令会列在这里")
        : contentMode && !launcher.contentFilesLabel ? qsTr("请到“设置 › 搜索范围 › 文件内容”选择类型")
        : contentMode && launcher.contentWhere.length > 0
        ? qsTr("按 Ctrl+Tab 换个文件夹，Tab 切换范围")
        : contentMode && launcher.folderChips.length > 1 ? qsTr("按 Ctrl+Tab 只搜某个文件夹，Tab 切换范围")
        : contentMode ? qsTr("按 Tab 回到文件名搜索")
        : typeStrip.shown ? qsTr("按 Ctrl+Tab 换个类型，Tab 切换范围")
        // Where Shift+Tab sends the words: the names, or the scope the command was typed in (as the footer says).
        : launcher.pluginKeyword.length > 0 && launcher.keywordWords.length > 0
        ? qsTr("按 Shift+Tab %1，Esc 清空关键字后面的文字").arg(launcher.keyHints.tab || qsTranslate("ws::Launcher", "改搜文件名"))
        : launcher.screenshotMode && launcher.screenshotEmptyReason === "clipboardOff"
        ? qsTr("在“设置 › 剪贴板”开启后即可记录，也可在“历史贴图”查看最近截图")
        : launcher.screenshotMode && launcher.screenshotEmptyReason === "paused"
        ? qsTr("恢复剪贴板记录后，新截图会列在这里")
        : launcher.screenshotMode && launcher.screenshotEmptyReason === "screenshotsOff"
        ? qsTr("在“设置 › 剪贴板 › 记录截图”开启，也可在“历史贴图”查看最近截图")
        : launcher.screenshotMode
        ? qsTr("截过图后会列在这里，接着输入文字可按图中文字筛选")
        : launcher.pluginKeyword.length > 0
        ? qsTr("按 Shift+Tab %1，Esc 清空搜索框").arg(launcher.keyHints.tab || qsTranslate("ws::Launcher", "改搜文件名"))
        : launcher.searchesContent && launcher.contentFilesLabel ? qsTr("文件名、%1的内容里都没有").arg(launcher.contentFilesLabel)
        : launcher.contentEnabled ? qsTr("按 Tab 切换范围，或搜索文件内容")
        : qsTr("按 Tab 切换范围")
    component EmptyState: Column {
        property string title
        property string hint
        spacing: 4

        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            // A long query keeps its start and its end, and the quotes.
            elide: Text.ElideMiddle
            text: parent.title
            textFormat: Text.PlainText // holds what was typed
            color: Theme.subtext
            font.pixelSize: Theme.uiTitle
        }
        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            maximumLineCount: 2
            elide: Text.ElideRight
            text: parent.hint
            color: Theme.faint
            font.pixelSize: Theme.uiBody
        }
        Repeater { // what the search passed over, each with its action (as after the last row; ↓ ↑ and Enter too)
            model: window.emptyShownHints

            delegate: Item {
                id: emptyHint

                required property int index
                required property var modelData
                // The first is current until ↓ ↑ say otherwise: it is what Enter takes.
                readonly property bool current: window.hintIndex === index || (window.hintIndex < 0 && index === 0)

                anchors.horizontalCenter: parent.horizontalCenter
                width: Math.min(parent.width, hintLine.implicitWidth + 24)
                height: Theme.labelRowHeight
                Accessible.role: Accessible.Button
                Accessible.name: modelData.text + " " + modelData.action

                Hook { // with the keyboard on it, or hovered, as a row
                    anchors.fill: parent
                    part: Theme.rowHighlight
                    selected: emptyHint.current
                    hovered: emptyHintArea.containsMouse
                    role: "list"
                    dpr: window.dpr
                }
                Row {
                    id: hintLine
                    z: 1 // over emptyHintArea: the second link has an area of its own
                    anchors.centerIn: parent

                    Text {
                        text: emptyHint.modelData.text
                        textFormat: Text.PlainText
                        color: Theme.faint
                        font.pixelSize: Theme.uiBody
                        elide: Text.ElideRight
                        width: Math.min(implicitWidth, Math.max(0, emptyHint.parent.width - 24
                            - hintSep.implicitWidth - hintAct.implicitWidth
                            - (hintAct2.visible ? hintGap.implicitWidth + hintAct2.implicitWidth : 0)))
                    }
                    Text {
                        id: hintSep
                        text: " · "
                        color: Theme.faint
                        font.pixelSize: Theme.uiBody
                    }
                    Text { // the action: accent words on the plain background, as a link
                        id: hintAct
                        text: emptyHint.modelData.action
                        color: Theme.accent
                        font.pixelSize: Theme.uiBody
                    }
                    Text {
                        id: hintGap
                        visible: !!emptyHint.modelData.action2
                        text: "  "
                        font.pixelSize: Theme.uiBody
                    }
                    Text { // a second link on the row
                        id: hintAct2
                        visible: !!emptyHint.modelData.action2
                        text: emptyHint.modelData.action2
                        color: Theme.accent
                        font.pixelSize: Theme.uiBody
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: window.takeHint2(emptyHint.index)
                        }
                    }
                }
                MouseArea {
                    id: emptyHintArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: window.takeHint(emptyHint.index)
                }
            }
        }
    }

    // Rows the list area is sized for. It grows at once but shrinks only
    // once the search has settled (or after a grace period), so a list that
    // is about to fill up again does not collapse and spring back.
    property int shownRows: 0
    function settleRows() {
        const wanted = Math.min(launcher.results.count - tileRows, fitRows)
        if (wanted >= shownRows || !launcher.searching) {
            shownRows = wanted
            shrinkGrace.stop()
        } else if (!shrinkGrace.running) {
            shrinkGrace.start()
        }
        settleEmpty() // in the same go: no frame with both the rows and the empty state
    }
    Timer {
        id: shrinkGrace
        interval: 2000 // a content scan's first matches often take over a second
        onTriggered: {
            window.shownRows = Math.min(window.launcher.results.count - window.tileRows, window.fitRows)
            window.settleEmpty()
        }
    }
    onFitRowsChanged: { // the window was put somewhere else
        shownRows = Math.min(shownRows, fitRows) // no room for them: at once
        settleRows()
    }

    // The previous query's rows while a slow search (内容) has found nothing
    // yet: dimmed, but only once that lasts long enough to notice.
    property bool dimRows: false
    readonly property bool stale: launcher.stale
    onStaleChanged: {
        if (stale) {
            dimDelay.start()
        } else {
            dimDelay.stop()
            dimRows = false
        }
    }
    Timer {
        id: dimDelay
        interval: 250
        onTriggered: window.dimRows = window.stale
    }

    // Its size, unless it is the panel: then the app sizes it, and its user
    // resizes it. Its width is its user's (Placement.boxWidth: dragged at its
    // left or right edge, 760 until then).
    Binding {
        target: window
        property: "width"
        value: window.placement.boxWidth > 0 ? window.placement.boxWidth : 760
        when: !window.panel
        restoreMode: Binding.RestoreNone
    }
    Binding {
        target: window
        property: "height"
        // In a file list's corner the placement moves and sizes the window
        // in one step first (Placement.fitHeight, GitHub #234).
        value: window.placement.fitHeight(layout.implicitHeight, typeStrip.moves)
        // Once the panel's minimumHeight has gone too: both follow `panel` in
        // no set order, and set while it still held, a box shorter than the
        // panel stayed 360 tall, empty under its footer.
        when: !window.panel && window.minimumHeight === 0
        restoreMode: Binding.RestoreNone
    }
    minimumWidth: panel ? 640 : 0
    Binding {
        target: window.placement
        property: "contentSize"
        value: Qt.size(window.placement.boxWidth > 0 ? window.placement.boxWidth : 760, layout.implicitHeight)
        when: !window.panel
        restoreMode: Binding.RestoreNone
    }
    minimumHeight: panel ? 360 : 0
    // Opened to be put in front (App::showLauncher): drawn as an active window
    // from its first frame, not one frame opaque and then faded to Mica.
    // Until it is active, or for a second should another window keep the front.
    property bool arriving: false
    Timer { interval: 1000; running: window.arriving; onTriggered: window.arriving = false }
    // See-through to Mica, as the settings window (see there).
    color: Theme.backdrop && SystemTheme.materials && (window.active || window.arriving || SystemTheme.uiStyle === "liquid") ? "transparent" : Theme.background
    // F11 on a monitor without a taskbar enters full screen. Suppress Qt's
    // hidden caption and the font scan for it, as in CaptureOverlay (#893).
    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.CustomizeWindowHint | Qt.WindowStaysOnTopHint
    title: qsTr("Win顺")

    Binding {
        target: window.launcher.results
        property: "highlightColor"
        value: Theme.matchColor
    }
    Binding {
        target: window.launcher.results
        property: "highlightWeight"
        value: Theme.matchWeight
    }
    Binding {
        target: window.launcher
        property: "currentRow"
        // On a hint after the last row, that row: what the search brings
        // goes after it (never above the row the keyboard is on).
        value: window.hintIndex >= 0 ? view.count - 1 : view.currentIndex
    }
    Binding { // a row's menu open: the list does not refresh itself under it
        target: window.launcher
        property: "rowsHeld"
        value: window.menuOpen
    }
    Binding { // the pointer on the rows (reading, aiming at one): nor does it re-sort under that
        target: window.launcher
        property: "pointerOnRows"
        value: window.visible && !window.appsMode
               && (window.panel && window.panelPage ? window.panelPage.pointerOnRows : boxHover.hovered)
    }
    Binding { // with the fewest rows: kept room for below the window
        target: window.placement
        property: "roomNeeded"
        value: window.chromeHeight + window.minRows * window.rowHeight
    }
    Binding { // reserve normal result capacity before choosing a temporary spot beside Explorer
        target: window.placement
        property: "roomWanted"
        value: window.chromeHeight + window.maxRows * window.rowHeight + window.captionHeight
               + window.headingHeight + window.detailSpace
    }

    onClipboardBelowChanged: closeContextMenu()

    function revealCurrent() {
        if (isTileRow(view.currentIndex))
            favoriteTiles.reveal(view.currentIndex)
        else if (view.currentIndex >= 0)
            view.reveal(view.currentIndex)
    }
    function moveSelection(delta, wrap) {
        selectionMoved()
        if (hintIndex >= 0) { // on the hints after the last row: ↓ ↑ along them, ↑ from the first back to the last row
            if (delta > 0) {
                hintIndex = Math.min(hints.length - 1, hintIndex + 1)
            } else if (hintIndex > 0) {
                hintIndex -= 1
            } else if (view.count > 0) {
                view.currentIndex = view.count - 1 // onCurrentIndexChanged leaves the hints
                revealCurrent()
            }
        } else if (view.count > 0) {
            const next = view.currentIndex + delta
            if (delta === 1 && next >= view.count && showHints) {
                enterHints() // ↓ past the last row
            } else {
                if (wrap && next < 0)
                    view.currentIndex = view.count - 1
                else if (wrap && next >= view.count)
                    view.currentIndex = 0
                else
                    view.currentIndex = Math.max(0, Math.min(view.count - 1, next))
                revealCurrent()
            }
        } else if (hints.length > 0) { // nothing found: along the hints under 没有找到, the first already shown as current
            hintIndex = Math.max(0, Math.min(hints.length - 1, Math.max(hintIndex, 0) + delta))
        }
        selectionAnchor = -1
        chooseCurrentRow()
    }
    // The user put the keyboard on this row (the keys, a click): Tab steps
    // into it if it is a folder (GitHub #361). Not on the hints.
    function chooseCurrentRow() {
        if (hintIndex < 0)
            window.launcher.chooseRow(view.currentIndex)
    }

    // Several rows: Ctrl+click toggles one, Shift+click or Shift+arrows take
    // the rows from the anchor (where the range started) to here.
    property int selectionAnchor: -1
    readonly property int selectedCount: launcher.results.selectedCount
    // The favorites drawn as tiles (Settings::favoriteTiles): the list's first
    // rows, left out of it here; the tiles over it are those rows.
    readonly property int tileRows: panel || appsMode ? 0 : launcher.tileRows
    function isTileRow(index) { return index >= 0 && index < tileRows }
    function toggleRow(index) {
        window.launcher.toggleSelected(index)
        view.currentIndex = index
        revealCurrent()
        selectionAnchor = index
    }
    function selectTo(index, add) {
        if (view.count === 0 || index < 0)
            return
        if (selectionAnchor < 0 || selectionAnchor >= view.count)
            selectionAnchor = Math.max(0, view.currentIndex)
        window.launcher.selectRange(selectionAnchor, index, add)
        view.currentIndex = index
        revealCurrent()
    }
    // The keys moved it: Space previews from here (spaceTogglesPreview), and a
    // hover still waiting does not take the preview off the current row.
    function selectionMoved() {
        spaceTogglesPreview = true
        previewHoverTimer.stop()
        window.launcher.clearPreviewTextInteracted()
    }
    function extendSelection(delta) {
        if (appsMode) {
            moveSelection(delta)
            return
        }
        selectionMoved()
        if (view.count > 0)
            selectTo(Math.max(0, Math.min(view.count - 1, view.currentIndex + delta)), false)
        chooseCurrentRow()
    }

    // Ctrl+1… (or Alt+1…, Launcher.numberKeys) opens the nth row shown,
    // counted from the first one at least half in view. The keys come here as
    // the window's own, also a digit another program holds as a global hotkey
    // (numberkeys::Hook, GitHub #175).
    readonly property int numberKey: launcher.numberKeys === "ctrl" ? Qt.Key_Control
                                   : launcher.numberKeys === "alt" ? Qt.Key_Alt : -1
    readonly property int firstShownRow: Math.max(tileRows, rowAtY(view.contentY + view.topMargin + viewRowHeight / 2, true) * gridColumns)
    readonly property int lastRowInView: Math.min(view.count - 1,
                                                  rowAtY(view.contentY + view.height - view.bottomMargin - viewRowHeight / 2, false) * gridColumns + gridColumns - 1)
    readonly property int lastShownRow: Math.min(firstShownRow + 8, lastRowInView)
    readonly property string numberModifier: numberKey === Qt.Key_Alt ? "Alt" : "Ctrl"
    // Keep the left 1–9 (and letter) shortcut column visually pinned to the
    // visible row slots during smooth wheel scrolling on whole-row popup lists,
    // so shortcut hints never slide, clip, or strobe every half-row.
    readonly property real hintOffsetY: {
        if (panel || appsMode || elsewhereRow >= 0 || launcher.pluginKeyword.length > 0 || rowHeight <= 0 || !wheelScroll.running)
            return 0
        const innerHeight = boxList.height - boxList.topMargin - boxList.bottomMargin
        if (innerHeight <= 0)
            return 0
        const rem = innerHeight % rowHeight
        if (Math.min(rem, rowHeight - rem) >= 1)
            return 0
        const scroll = boxList.contentY + boxList.topMargin - boxList.originY
        return scroll - (firstShownRow - tileRows) * rowHeight
    }
    // Scrolled past the top of the popup list: show the visible range in the
    // footer so the user keeps their bearings while 1–9 stay shortcut keys.
    readonly property string scrollPositionText: {
        if (panel || view.count <= tileRows || firstShownRow <= tileRows)
            return ""
        const listCount = view.count - tileRows
        const from = Math.min(listCount, Math.max(1, firstShownRow - tileRows + 1))
        const to = Math.min(listCount, Math.max(from, lastRowInView - tileRows + 1))
        const knownTotal = tileRows > 0 ? listCount : Math.max(listCount, launcher.totalMatches)
        const total = launcher.moreAvailable && knownTotal <= listCount ? knownTotal + "+" : String(knownTotal)
        return from === to ? from + " / " + total : from + "–" + to + " / " + total
    }
    function presentNumberHints() { numberHints.presented() }

    NumberHints {
        id: numberHints
        objectName: "launcherNumberHints"
        mode: window.launcher.numberHints
        key: window.numberKey
        // Refused the front over the folder typed in, its keys come through
        // its KeyRouter, Ctrl, Alt and Shift too (as the clipboard's do).
        listening: window.visible && (window.active || window.launcher.keysRouted) && !window.menuOpen && !window.clipboardBelow
        // 字母直达 (GitHub #175): the plain list only (its rows have the room for a letter).
        jumpEnabled: window.launcher.letterJump && window.gridColumns === 1 && !window.panel
        // 打开即直达 (Settings::letterJumpLauncherOnOpen): only on an empty box. Opened
        // with words in it (typed in a folder, what was just copied, --query, left
        // as it was) the next keys are more words; so is anything typed meanwhile.
        startOnOpen: window.launcher.letterJumpOnOpen && window.launcher.query.length === 0
        openDelayMs: window.launcher.letterJumpOnOpenDelayMs
        composing: searchBar.inputMethodComposing
        hasRows: view.count > window.tileRows // rows of the list, not only the favorites' tiles
        trigger: window.launcher.letterJumpKey
        letters: window.launcher.letterJumpKeys
    }
    // A click while an opening waits for its letters (自动直达延迟): done by
    // hand, as a key typed; the letters do not come after it. Over everything
    // (the box takes a press, and a handler under it never sees one) and
    // passive: the press goes on to what is under it.
    Item {
        parent: window.contentItem
        anchors.fill: parent
        z: 1000
        PointHandler {
            acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
            onActiveChanged: if (active) numberHints.cancelOpen()
        }
    }
    // The rows the letters are on: from the first at least half in view to the last, one letter each.
    readonly property int lastLetterRow: Math.min(view.count - 1, firstShownRow + numberHints.letters.length - 1,
                                                  rowAtY(view.contentY + view.height - view.bottomMargin - viewRowHeight / 2, false))
    function letterOf(index) {
        return numberHints.lettersShown && index >= firstShownRow && index <= lastLetterRow
            ? numberHints.letterOf(index - firstShownRow) : ""
    }
    // A key while the letters show: a letter opens its row; Shift+letter
    // picks the row and puts the letters on its buttons (GitHub #357), where
    // a letter is that button's click (delete: twice, as with the mouse).
    // The letter is taken; anything else puts the numbers back and is that
    // key as ever (Esc only puts them back, unless they came with the
    // opening: then Esc closes, as it would have).
    function letterKey(event) {
        if ((!numberHints.jumping && !numberHints.picking)
                || [Qt.Key_Shift, Qt.Key_Control, Qt.Key_Alt, Qt.Key_Meta].includes(event.key))
            return false
        const plain = (event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier)) === 0
        const offset = plain ? numberHints.offsetOf(event) : -1
        if (numberHints.picking) {
            const bar = view.currentItem ? view.currentItem.actions : null
            numberHints.leave()
            if (offset < 0)
                return event.key === Qt.Key_Escape
            if (!event.isAutoRepeat && bar !== null && bar.clickLettered(offset, event.modifiers & Qt.ShiftModifier)
                    && view.currentItem && view.currentItem.deleteArmed)
                numberHints.pick() // delete armed: its letter again deletes
            return true
        }
        const row = firstShownRow + offset
        const last = lastLetterRow
        const escTaken = !numberHints.jumpedOnOpen
        numberHints.leave()
        if (offset >= 0) {
            if (row <= last && !event.isAutoRepeat) {
                window.launcher.clearSelection() // that row alone
                view.currentIndex = row
                if (event.modifiers & Qt.ShiftModifier) {
                    pointerKeys.keysMoved()
                    window.launcher.chooseRow(row)
                    view.positionViewAtIndex(row, ListView.Contain)
                    if (!window.folderMode) // the box typed open in a folder: rows without buttons, only selected
                        numberHints.pick()
                } else {
                    window.launcher.trigger(row, Launcher.Open)
                }
            }
            return true
        }
        return event.key === Qt.Key_Escape && escTaken
    }
    Connections { // the row picked for its buttons' letters is no longer the one under the keyboard
        target: view
        enabled: numberHints.picking
        function onCurrentIndexChanged() { numberHints.leave() }
        function onCountChanged() { numberHints.leave() }
    }
    Connections {
        target: window.searchBar
        function onKeyReleased(event) {
            numberHints.release(event)
            if (event.key === Qt.Key_Control)
                window.peekKeywords(false)
        }
    }
    // The type chips say their prefixes (":doc") once Ctrl has been held by
    // itself a moment. At every press of it they flickered, names to
    // prefixes and back, and their widths with them: at each Ctrl+C, at each
    // double tap that opens the window (GitHub #279).
    Timer {
        id: keywordPeek
        interval: 400
        onTriggered: typeStrip.showKeywords = true
    }
    function peekKeywords(held) {
        if (held) {
            keywordPeek.restart()
            return
        }
        keywordPeek.stop()
        typeStrip.showKeywords = false
    }
    onActiveFocusItemChanged: numberHints.reset()
    // A chord that is one of Win顺's own shortcuts stays that (Launcher.numberKeysLeft):
    // the row still shows it, struck through (ResultRow.hintTaken).
    function numberUsable(number) {
        return number >= 1 && (launcher.numberKeysLeft & (1 << number)) === 0
    }
    function numberOf(index) {
        return numberKey >= 0 && index >= firstShownRow && index <= lastShownRow ? index - firstShownRow + 1 : 0
    }
    function openNumber(number) {
        const row = firstShownRow + number - 1
        if (!numberUsable(number) || row > lastShownRow)
            return
        window.launcher.clearSelection() // that row alone
        view.currentIndex = row
        window.launcher.trigger(row, Launcher.Open)
    }
    // Exactly the modifier of the number keys (the number pad counts with Ctrl only: Alt+0169 types ©).
    function isNumberChord(event) {
        if (event.key < Qt.Key_1 || event.key > Qt.Key_9)
            return false
        const keypad = (event.modifiers & Qt.KeypadModifier) !== 0
        const modifiers = event.modifiers & ~Qt.KeypadModifier
        return numberKey === Qt.Key_Control ? modifiers === Qt.ControlModifier
             : numberKey === Qt.Key_Alt ? modifiers === Qt.AltModifier && !keypad : false
    }

    // On the selection when there is one, else on the current row (the
    // pointer's, takePointerRow).
    function act(action) {
        takePointerRow(false)
        if (selectedCount > 0)
            window.launcher.triggerSelection(action)
        else if (view.count > 0 && view.currentIndex >= 0)
            window.launcher.trigger(view.currentIndex, action)
    }

    readonly property ContextMenu contextMenu: menuLoader.item
    readonly property bool menuOpen: contextMenu !== null && contextMenu.opened

    // `globalPos` is where the mouse was; without it (Menu key, Shift+F10)
    // the menu opens under the current row.
    function openContextMenu(index, globalPos) {
        if (index < 0 || index >= view.count)
            return
        // A file still waited for (a slow server, GitHub #116) is not opened
        // under the menu once it answers: the menu is what is asked for now.
        window.launcher.dropServerWait()
        if (!window.launcher.results.isSelected(index))
            window.launcher.clearSelection() // as in Explorer: the menu is for this row alone
        view.currentIndex = index
        window.launcher.chooseRow(index) // its row now: Tab goes into the folder, as a click on it
        const fromKeyboard = globalPos === undefined
        if (fromKeyboard) {
            globalPos = rowPoint(index)
        }
        nameTip.dismiss()
        menuLoader.active = true
        // Not a line starting with "(": it would continue the line above, "true(...)".
        const menu = menuLoader.item
        menu.popup(index, launcher.results.pathAt(index), launcher.menuItems(index), globalPos, fromKeyboard)
    }

    // The row menu drawn once ahead, unseen (App, after the launcher's own
    // prewarm): the first right-click is as quick as any other. A window's
    // first frame sets up its graphics, a second or more on some PCs, with
    // the menu blank meanwhile. Kept from then on, as the launcher keeps its.
    function prewarmMenus() {
        menuLoader.active = true
        contextMenu.prewarm(Qt.point(window.x, window.y))
    }

    function closeContextMenu(keepHeaderMenu = false) {
        if (searchBar && !(keepHeaderMenu && (searchBar.editMenuOpen || searchBar.favoritesMenuOpen))) searchBar.closeMenu()
        if (contextMenu)
            contextMenu.dismiss()
        if (panelPage)
            panelPage.closeColumns() // the panel's columns menu goes with it
    }

    // `pointerRow`: Ctrl+O's, for the row under the pointer when the mouse
    // moved last (takePointerRow); Right, an arrow, opens the keyboard's.
    function openKeyboardMenu(repeated, pointerRow) {
        if (homeIndex >= 0 && !clipboardBelow && searchBar.composition.length === 0) { // on the row of apps: its menu
            if (!repeated)
                openHomeMenu(homeIndex)
            return true
        }
        if (clipboardBelow || homeIndex >= 0 || hintIndex >= 0 || searchBar.composition.length > 0
                || view.currentIndex < 0 || view.currentIndex >= view.count)
            return false
        if (!repeated) {
            if (pointerRow)
                takePointerRow(false)
            else
                pointerKeys.keysMoved()
            openContextMenu(view.currentIndex)
        }
        return true
    }

    // The system's own menu for a file's or folder's row (the shell's, with
    // every extension; Launcher.showSystemMenu): Shift+right-click,
    // Shift+Menu (Ctrl+Shift+F10), 更多选项 in Win顺's menu. `globalPos`
    // (logical): where to put it; none: at the pointer. False for a row that
    // has none (an app, a place, a web page, a plugin's): the caller shows
    // Win顺's menu instead.
    function openKeyboardContextMenu(system) {
        if (homeIndex >= 0 && !clipboardBelow && searchBar.composition.length === 0) { // an app there has Win顺's menu only
            openHomeMenu(homeIndex)
            return true
        }
        if (clipboardBelow || homeIndex >= 0 || hintIndex >= 0 || searchBar.composition.length > 0
                || view.currentIndex < 0 || view.currentIndex >= view.count)
            return false
        takePointerRow(false)
        const wantSystem = window.launcher.defaultSystemMenu ? !system : system
        if (wantSystem && openSystemMenu(view.currentIndex, rowPoint(view.currentIndex)))
            return true
        openContextMenu(view.currentIndex)
        return true
    }
    function openSystemMenu(index, globalPos) {
        if (index < 0 || index >= view.count || !window.launcher.hasSystemMenu(index))
            return false
        closeContextMenu()
        if (!window.launcher.results.isSelected(index))
            window.launcher.clearSelection() // as in Explorer: the menu is for this row alone
        view.currentIndex = index
        window.launcher.chooseRow(index)
        window.launcher.showSystemMenu(index, globalPos)
        return true
    }
    function rowPoint(index) { // under the row's icon, where the keyboard's menus open
        view.currentIndex = index
        if (isTileRow(index)) { // under a tile's icon
            const tile = favoriteTiles.tileAt(index)
            return tile.mapToGlobal(tile.width / 2, 46)
        }
        view.positionViewAtIndex(index, ListView.Contain)
        return view.currentItem.mapToGlobal(56, viewRowHeight - 6)
    }

    // Hidden: its menu closes, its window kept (made anew, it would draw its
    // first frame again at the next right-click: see prewarmMenus).
    onVisibleChanged: {
        if (!visible) {
            numberHints.closed()
            arriving = false
            leftPath = launcher.results.pathAt(view.currentIndex)
            leftRowY = view.currentItem ? view.currentItem.y - view.contentY : 0
            endRename(false)
            hotkeyBox.close()
            closeContextMenu()
            footer.sortMenuOpen = false // not still open when the launcher comes back
            nameTip.dismiss()
            uiSizeToast.dismiss()
        }
    }
    onActiveChanged: {
        if (active) {
            arriving = false
        } else {
            nameTip.dismiss()
            peekKeywords(false)
            if (searchBar && searchBar.favoritesMenuOpen)
                searchBar.closeMenu()
        }
    }

    // The whole name and folder of a row that shows them cut, as the mouse
    // rests on it (NameTip; the box's rows and the panel's).
    NameTip {
        id: nameTip
        objectName: "nameTip" // App's --dump reads it
        host: window.launcher
    }

    // Space types a space until the selection was moved or the preview
    // opened, when Space is the preview key; typing brings the space back.
    property bool spaceTogglesPreview: false
    Connections {
        target: window.searchBar
        function onTyped() {
            window.spaceTogglesPreview = false
            previewHoverTimer.stop()
        }
    }

    Connections {
        target: window.searchBar
        function onCompositionChanged() {
            if (window.searchBar.composition.length > 0) {
                window.closeContextMenu()
                window.galleryNavigation = false
            }
        }
    }

    // Along the strip under the box: in 文件 the kinds, in 内容 the folders.
    function stepStrip(delta) {
        if (launcher.pluginKeyword.length > 0 || !typeStrip.shown)
            return
        if (typeStrip.apps)
            launcher.cycleAppsView(delta)
        else if (typeStrip.folders)
            launcher.cycleFolderChip(delta)
        else
            launcher.cycleFileType(delta)
    }

    function handleKey(event) {
        if (searchBar.favoritesKey(event)) { event.accepted = true; return }
        if (searchBar.menuKey(event)) { event.accepted = true; return }
        if (event.key !== Qt.Key_Control)
            peekKeywords(false) // a shortcut, or typing: no time to read them
        else if (!event.isAutoRepeat)
            peekKeywords(true)
        numberHints.press(event)
        if (letterKey(event)) {
            event.accepted = true
            return
        }
        nameTip.dismiss() // as Windows' tips go on a key
        if (panel && panelPage && !menuOpen && !columnMenuOpen && panelPage.handleContentKey(event))
            return
        if (menuOpen && contextMenu.handleKey(event)) {
            event.accepted = true
            return
        }
        if (columnMenuOpen && panelPage.columnMenu.handleKey(event)) {
            event.accepted = true
            return
        }
        if (footer.sortMenuOpen && event.key === Qt.Key_Escape) { // the footer's 更多 menu: Esc closes it, not the launcher
            footer.sortMenuOpen = false
            event.accepted = true
            return
        }
        // Alone, it would open the window menu, and the next keys would go to
        // that: also on the first of a double Alt that comes too slowly.
        if (event.key === Qt.Key_Alt) {
            event.accepted = true
            return
        }
        if (isNumberChord(event) && searchBar.composition.length === 0) {
            window.launcher.pressNumber(event.key - Qt.Key_0)
            event.accepted = true
            return
        }
        if (searchBar.composition.length === 0 && window.launcher.isPreviewKey(event.key, event.modifiers)
                && homeIndex < 0 && hintIndex < 0
                && (event.key !== Qt.Key_Space
                    || ((spaceTogglesPreview || searchBar.text.length === 0) && view.count > 0 && view.currentIndex >= 0))) {
            if (!event.isAutoRepeat)
                togglePreview()
            event.accepted = true
            return
        }
        if (!searchBar.composition.length && homeIndex < 0 && hintIndex < 0) {
            const action = window.launcher.fileActionKey(event.key, event.modifiers)
            if (action === Launcher.RevealLocation) {
                if (!event.isAutoRepeat && !window.launcher.holdUntilShown(action, 0))
                    act(action)
                event.accepted = true
                return
            }
            if (action >= 0 && view.count > 0) {
                if (!event.isAutoRepeat) {
                    takePointerRow(false)
                    if (view.currentIndex >= 0)
                        window.launcher.trigger(view.currentIndex, action)
                }
                event.accepted = true
                return
            }
        }
        // The second key for Enter (GitHub #293): what Enter alone does,
        // once a press.
        if (searchBar.composition.length === 0 && window.launcher.isOpenKey(event.key, event.modifiers)) {
            if (!event.isAutoRepeat) {
                if (homeIndex >= 0)
                    launcher.openFrequentApp(homeIndex)
                else if (hintIndex >= 0 || (view.count === 0 && hints.length > 0))
                    takeHint(Math.max(hintIndex, 0))
                else if (!window.launcher.holdUntilShown(Launcher.Open, 0))
                    act(Launcher.Open)
            }
            event.accepted = true
            return
        }
        const ctrl = (event.modifiers & Qt.ControlModifier) !== 0
        const shift = (event.modifiers & Qt.ShiftModifier) !== 0
        if (event.key === Qt.Key_Comma && (event.modifiers & ~Qt.KeypadModifier) === Qt.ControlModifier
                && searchBar.composition.length === 0) {
            if (!event.isAutoRepeat)
                window.launcher.openSettings()
            event.accepted = true
            return
        }
        const zoom = searchBar.composition.length === 0 ? SearchKeys.uiZoomAction(event.key, event.modifiers) : SearchKeys.zoomNone
        if (zoom !== SearchKeys.zoomNone) {
            if (window.launcher.previewTakesZoom()) {
                if (!event.isAutoRepeat || zoom !== SearchKeys.zoomReset)
                    window.launcher.zoomPreview(zoom === SearchKeys.zoomReset ? FilePreview.ZoomReset
                                                : zoom === SearchKeys.zoomIn ? FilePreview.ZoomIn : FilePreview.ZoomOut)
            } else if (!event.isAutoRepeat) {
                window.launcher.adjustUiSize(zoom === SearchKeys.zoomReset ? 0 : zoom)
            }
            event.accepted = true
            return
        }
        // Ctrl+PageUp/PageDown/Home/End scroll or page an open preview without moving the result list (#795).
        if (ctrl && !shift && (event.modifiers & Qt.AltModifier) === 0 && searchBar.composition.length === 0
                && (event.key === Qt.Key_PageDown || event.key === Qt.Key_PageUp
                    || event.key === Qt.Key_Home || event.key === Qt.Key_End)) {
            const action = event.key === Qt.Key_PageDown ? FilePreview.PageDown
                         : event.key === Qt.Key_PageUp ? FilePreview.PageUp
                         : event.key === Qt.Key_Home ? FilePreview.Top : FilePreview.Bottom
            if (window.launcher.scrollPreview(action)) {
                event.accepted = true
                return
            }
        }
        const key = SearchKeys.navigationKey(event.key, event.modifiers, searchBar.composition.length > 0)
        // Ctrl+T: pinned, or not (the pin at the box's corner; Lertaro's key,
        // linux.do #157). From the row of apps too.
        if (event.key === Qt.Key_T && ctrl && !shift && (event.modifiers & Qt.AltModifier) === 0) {
            window.launcher.togglePin()
            event.accepted = true
            return
        }
        // Ctrl+R: regex mode, as Everything's (the .* chip by the box says it is on).
        if (event.key === Qt.Key_R && ctrl && !shift && (event.modifiers & Qt.AltModifier) === 0) {
            window.launcher.toggleRegexMode()
            event.accepted = true
            return
        }
        if (homeIndex >= 0) { // on the row of apps (nothing typed, so ← → move nothing else)
            if (event.key === Qt.Key_O && (event.modifiers & ~Qt.KeypadModifier) === Qt.ControlModifier) { // the app's menu
                openKeyboardMenu(event.isAutoRepeat, false)
                event.accepted = true
                return
            }
            const appCount = launcher.frequentApps.length
            switch (key) {
            case Qt.Key_Left:
                if (appCount > 0)
                    homeIndex = (homeIndex - 1 + appCount) % appCount
                break
            case Qt.Key_Right:
                if (appCount > 0)
                    homeIndex = (homeIndex + 1) % appCount
                break
            case Qt.Key_Home:
                if (appCount > 0)
                    homeIndex = 0
                break
            case Qt.Key_End:
                if (appCount > 0)
                    homeIndex = appCount - 1
                break
            case Qt.Key_Down: leaveHome(); break
            case Qt.Key_Up: break
            case Qt.Key_Return:
            case Qt.Key_Enter:
                if ((event.modifiers & Qt.AltModifier) === 0)
                    launcher.openFrequentApp(homeIndex)
                break
            case Qt.Key_Escape: launcher.dismiss(); break
            default: return
            }
            event.accepted = true
            return
        }
        // Alt+← / Alt+→ reorders a favorite tile in place (both home FavoriteTiles and 应用 › 收藏).
        if ((event.modifiers & ~Qt.KeypadModifier) === Qt.AltModifier && hintIndex < 0
                && searchBar.composition.length === 0) {
            const altDelta = event.key === Qt.Key_Left ? -1
                           : event.key === Qt.Key_Right ? 1
                           : (appsMode && event.key === Qt.Key_Up) ? -gridColumns
                           : (appsMode && event.key === Qt.Key_Down) ? gridColumns : 0
            if (altDelta !== 0) {
                if (isTileRow(view.currentIndex) && tileRows > 1) {
                    const target = view.currentIndex + altDelta
                    if (target >= 0 && target < tileRows && window.launcher.moveFavoriteTile(view.currentIndex, target)) {
                        pointerKeys.keysMoved()
                        view.currentIndex = target
                        revealCurrent()
                        chooseCurrentRow()
                        event.accepted = true
                        return
                    }
                } else if (appsMode && launcher.appsView === Launcher.FavoriteApps && trimmedQuery.length === 0 && view.count > 1) {
                    const target = view.currentIndex + altDelta
                    if (target >= 0 && target < view.count && window.launcher.moveAppFavorite(view.currentIndex, target)) {
                        pointerKeys.keysMoved()
                        view.currentIndex = target
                        revealCurrent()
                        chooseCurrentRow()
                        event.accepted = true
                        return
                    }
                }
            }
        }
        // On a favorite's tile (nothing typed, so ← → move nothing else): the
        // arrows go along the grid (wrapping at the ends, GitHub #756); ↓ from
        // its last line to the list's first row.
        if (isTileRow(view.currentIndex) && hintIndex < 0 && searchBar.composition.length === 0 && !shift && !ctrl
                && (event.modifiers & Qt.AltModifier) === 0) {
            const at = view.currentIndex
            const columns = favoriteTiles.columns
            let next = -1
            if (event.key === Qt.Key_Left) {
                next = at > 0 ? at - 1 : tileRows - 1
            } else if (event.key === Qt.Key_Right) {
                next = at < tileRows - 1 ? at + 1 : 0
            } else if (event.key === Qt.Key_Home) {
                next = 0
            } else if (event.key === Qt.Key_End) {
                next = tileRows - 1
            } else if (key === Qt.Key_Up) {
                if (at < columns && homeHasApps) {
                    enterHome()
                    event.accepted = true
                    return
                }
                next = at >= columns ? at - columns : at
            } else if (key === Qt.Key_Down) {
                next = at + columns < tileRows ? at + columns
                     : Math.floor(at / columns) < Math.floor((tileRows - 1) / columns) ? tileRows - 1 // the last line is short
                     : view.count > tileRows ? tileRows : at
            } else if (key === Qt.Key_PageDown) {
                const page = Math.max(1, favoriteTiles.shownLines) * columns
                next = Math.min(tileRows - 1, at + page)
            } else if (key === Qt.Key_PageUp) {
                const page = Math.max(1, favoriteTiles.shownLines) * columns
                next = Math.max(0, at - page)
            }
            if (next >= 0) {
                pointerKeys.keysMoved()
                selectionMoved()
                view.currentIndex = next
                revealCurrent()
                selectionAnchor = -1
                chooseCurrentRow()
                event.accepted = true
                return
            }
        }
        if (key === Qt.Key_Down || key === Qt.Key_Up || key === Qt.Key_PageDown || key === Qt.Key_PageUp) {
            pointerKeys.keysMoved() // the keys are for this row now, not one under a pointer left where it was
            if (((panel && launcher.gallery) || appsMode) && searchBar.composition.length === 0)
                galleryNavigation = true
        }
        switch (key) {
        case Qt.Key_Down: shift ? extendSelection(gridColumns) : moveSelection(gridColumns); break
        case Qt.Key_Up:
            if (!shift && homeHasApps && view.currentIndex <= 0)
                enterHome()
            else
                shift ? extendSelection(-gridColumns) : moveSelection(-gridColumns)
            break
        case Qt.Key_PageDown: shift ? extendSelection(panel || appsMode ? Math.max(1, Math.floor(view.height / viewRowHeight)) * gridColumns : fitRows) : moveSelection(panel || appsMode ? Math.max(1, Math.floor(view.height / viewRowHeight)) * gridColumns : fitRows); break
        case Qt.Key_PageUp: shift ? extendSelection(panel || appsMode ? -Math.max(1, Math.floor(view.height / viewRowHeight)) * gridColumns : -fitRows) : moveSelection(panel || appsMode ? -Math.max(1, Math.floor(view.height / viewRowHeight)) * gridColumns : -fitRows); break
        case Qt.Key_Left:
        case Qt.Key_Right: // In the gallery, arrows keep navigating its columns.
            // So do they among the apps' tiles, and there from the start while nothing is typed (no caret to move).
            if (((panel && launcher.gallery && galleryNavigation)
                 || (appsMode && searchBar.composition.length === 0 && (galleryNavigation || launcher.query.length === 0)))
                    && !ctrl && !(event.modifiers & Qt.AltModifier)) {
                const delta = event.key === Qt.Key_Right ? 1 : -1
                shift ? extendSelection(delta) : moveSelection(delta, true)
                break
            }
            // At the end of the query, Right enters the selected row's menu.
            // Holding Right to move the caret never opens it on a repeat.
            if (event.key === Qt.Key_Right && (event.modifiers & ~Qt.KeypadModifier) === Qt.NoModifier
                    && !searchBar.hasSelection && searchBar.field.cursorPosition === searchBar.field.length
                    && openKeyboardMenu(event.isAutoRepeat))
                break
            // Alt+← → still adjusts a system switch; other arrows edit the query.
            if ((event.modifiers & ~Qt.KeypadModifier) !== Qt.AltModifier || hintIndex >= 0
                    || searchBar.composition.length > 0
                    || !window.launcher.stepSwitch(view.currentIndex, event.key === Qt.Key_Right ? 1 : -1))
                return
            break
        case Qt.Key_Home:
        case Qt.Key_End:
            // Jump to the first or last item when no query text needs caret
            // movement, or while navigating the gallery/apps grid (GitHub #756).
            if (ctrl || (event.modifiers & Qt.AltModifier) !== 0 || searchBar.composition.length > 0
                    || view.count === 0
                    || (launcher.query.length > 0 && !(panel && launcher.gallery && galleryNavigation)
                        && !(appsMode && galleryNavigation)))
                return
            pointerKeys.keysMoved()
            if (((panel && launcher.gallery) || appsMode) && searchBar.composition.length === 0)
                galleryNavigation = true
            selectionMoved()
            hintIndex = -1
            if (shift && !appsMode) {
                selectTo(event.key === Qt.Key_Home ? 0 : view.count - 1, false)
            } else {
                view.currentIndex = event.key === Qt.Key_Home ? 0 : view.count - 1
                revealCurrent()
                selectionAnchor = -1
            }
            chooseCurrentRow()
            break
        case Qt.Key_Return:
        case Qt.Key_Enter: {
            const alt = (event.modifiers & Qt.AltModifier) !== 0
            // Alt+Enter: Windows' Properties sheet for the row (or selection).
            if (alt && !ctrl && !shift) {
                if (hintIndex >= 0 || event.isAutoRepeat)
                    break
                if (!window.launcher.holdUntilShown(Launcher.Properties, 0))
                    act(Launcher.Properties)
                break
            }
            // On a hint after the last row, or in the empty state with some:
            // that part is searched too (the first, with none chosen there).
            if (hintIndex >= 0 || (view.count === 0 && hints.length > 0)) {
                takeHint(Math.max(hintIndex, 0))
                break
            }
            // Held, a system switch's Enter is the first press only: the
            // repeats would switch it back and forth.
            if (event.isAutoRepeat && window.launcher.isSwitchRow(view.currentIndex))
                break
            // Shift+Enter: a plugin row's third action (Open on any other row).
            const action = ctrl && shift ? Launcher.RunAsAdmin : ctrl ? Launcher.Reveal
                         : shift ? Launcher.Alternate : Launcher.Open
            if (!window.launcher.holdUntilShown(action, 0)) // typed a moment ago: on the rows for it
                act(action)
            break
        }
        case Qt.Key_Escape:
            // In a plugin's keyword mode the words after the keyword go; in
            // 内容 in a folder chosen, the words (the folder stays); then the
            // window. A floating preview comes back when the launcher opens.
            if (window.launcher.panelPreviewOpen)
                window.launcher.closePanelPreview()
            else if (selectedCount > 0)
                window.launcher.clearSelection()
            else if (!window.launcher.clearToKeyword() && !window.launcher.clearContentWords())
                window.launcher.dismiss()
            break
        case Qt.Key_Tab:
            if (ctrl) { // Ctrl+Tab: along the strip under the box (GitHub #29)
                stepStrip(1)
                break
            }
            // In keyword mode the scopes mean nothing: Tab takes the row's
            // autocomplete instead. Outside it the hint row of a keyword
            // ("kill" typed alone, or "kil" that it begins with) takes it
            // too, from whichever row the keyboard is on (Launcher.completionRow).
            if (window.launcher.pluginKeyword.length > 0)
                window.launcher.autocomplete(view.currentIndex)
            else if (!window.launcher.autocomplete(view.currentIndex)) {
                // Always the scopes; the strip under the box is Ctrl+Tab's (GitHub #16, #29).
                window.launcher.cycleScope(1)
            }
            break
        case Qt.Key_S: // the footer's switch: the start list, or the order
            if (!ctrl || shift)
                return
            window.launcher.switchOrder()
            break
        case Qt.Key_E: // the search panel, and back (the button at the box's corner)
            if (!ctrl || shift)
                return
            window.launcher.togglePanel()
            break
        case Qt.Key_D: // Ctrl+Shift+D: current folder first, or alone; Ctrl+D pages down.
            if ((event.modifiers & ~Qt.KeypadModifier) !== (Qt.ControlModifier | Qt.ShiftModifier)
                    || searchBar.composition.length > 0 || !window.launcher.switchTypingFolder())
                return
            break
        case Qt.Key_O:
            if ((event.modifiers & ~Qt.KeypadModifier) !== Qt.ControlModifier || !openKeyboardMenu(event.isAutoRepeat, true))
                return
            break
        case Qt.Key_Menu: // Shift+Menu: swaps with Menu (system menu by default, or Win顺's when defaultSystemMenu is on)
            if (!shift || !openKeyboardContextMenu(true))
                return
            break
        case Qt.Key_F10: // Ctrl+Shift+F10 the same (Shift+F10 is the default menu, as the Menu key)
            if (!ctrl || !shift || !openKeyboardContextMenu(true))
                return
            break
        case Qt.Key_Backtab:
            // Back through the scopes, as Shift+Tab goes back in Windows;
            // Ctrl+Shift+Tab back along the strip. A keyword that has the
            // list, or leads it typed alone: the words looked for as names
            // instead (GitHub #411, #479).
            if (ctrl)
                stepStrip(-1)
            else if (!window.launcher.searchKeywordAsWords())
                window.launcher.cycleScope(-1)
            break
        case Qt.Key_Backspace:
            // Ctrl+Backspace at the end of a path: a level up, out of a folder
            // Tab went into back to what was there (GitHub #361); anywhere
            // else it deletes a word, as ever.
            if ((event.modifiers & ~Qt.KeypadModifier) !== Qt.ControlModifier || searchBar.composition.length > 0
                    || searchBar.hasSelection || searchBar.field.cursorPosition !== searchBar.field.length
                    || !window.launcher.stepOut())
                return
            break
        case Qt.Key_F2: // the row's file or folder under another name, in place
            if (ctrl || shift || view.currentIndex < 0)
                return
            takePointerRow(false)
            startRename(view.currentIndex)
            break
        case Qt.Key_Delete:
            // The screenshot history (jt): the row goes from it (Ctrl+Z puts it
            // back), unless the box has words after the caret, or selected.
            if (!window.launcher.screenshotMode || ctrl || shift || searchBar.hasSelection
                    || searchBar.field.cursorPosition < searchBar.field.length || view.currentIndex < 0)
                return
            if (event.isAutoRepeat)
                break
            act(Launcher.RemoveScreenshot)
            break
        case Qt.Key_Z:
            if (!ctrl || shift || !window.launcher.screenshotMode || !window.launcher.undoScreenshotRemoval())
                return
            break
        case Qt.Key_A:
            // When hovering or interacting with a text/Markdown preview, Ctrl+A
            // selects all of its text (GitHub #755).
            if (ctrl && !shift && (event.modifiers & Qt.AltModifier) === 0
                    && window.launcher.previewTakesSelectAll() && window.launcher.selectAllPreviewText())
                break
            // Ctrl+A: the words in the box first, as in any box; once they
            // are all selected (or there are none, or rows are picked
            // already), every row (website feedback ff46a6f0), as the
            // clipboard's list has it.
            if (!ctrl || shift || !rowsTakeSelectAll())
                return
            if (event.isAutoRepeat)
                break
            pointerKeys.keysMoved()
            window.launcher.selectAllRows()
            break
        case Qt.Key_X:
            // Ctrl+X cuts the text selected in the box; otherwise the file
            // or the rows picked, to be moved where they are pasted. A row
            // with nothing to cut (an app, a setting) leaves the key to the box.
            if (!ctrl || shift || boxTakesCopy())
                return
            takePointerRow(false)
            if (selectedCount === 0 && !window.launcher.canCutRow(view.currentIndex))
                return
            act(Launcher.CutItem)
            break
        case Qt.Key_C:
            // Ctrl+C copies the text selected in the box; otherwise the file
            // itself (always the files, once rows have been picked).
            if (!ctrl || (!shift && boxTakesCopy()))
                return
            if (!shift && detailEdit.selectedText.length > 0) { // picked in the long text under the rows
                detailEdit.copy()
                break
            }
            if (!shift && window.launcher.copyPreviewSelection()) // picked in the preview's text
                break
            act(shift ? Launcher.CopyPath : Launcher.CopyItem)
            break
        default:
            return
        }
        event.accepted = true
    }

    // Whether Ctrl+C is for the words selected in the box, and not for the
    // row's file. The words the user selected are (no rows picked); the
    // words the box came up with, all selected for them to type over
    // (SearchBar.selectionGiven), only when there is no row to copy: with
    // one, Ctrl+C copied the old words and no file (website feedback d2e51511).
    function boxTakesCopy(): bool {
        if (selectedCount > 0 || !searchBar.hasSelection)
            return false
        return searchBar.hasOwnSelection || view.count === 0 || view.currentIndex < 0
    }

    // Whether Ctrl+A is for the rows: not while the box has words that are
    // not all selected yet (the first Ctrl+A selects those), nor on the row
    // of apps or a hint, nor while an input method composes.
    function rowsTakeSelectAll(): bool {
        if (appsMode || view.count === 0 || homeIndex >= 0 || hintIndex >= 0 || searchBar.composition.length > 0)
            return false
        const field = searchBar.field
        return selectedCount > 0 || field.length === 0 || field.selectedText.length === field.length
    }

    // The keys for a row (Enter and its kin, Ctrl+C, F2, the menu keys,
    // Alt+P; not the arrows, which go from the keyboard's row) are for the
    // row under the pointer when the mouse moved there after the keyboard
    // last moved, else for the keyboard's: the row the hand is on. Either
    // way that row becomes the current one first, so the highlight says
    // which row the key took and the arrows go on from it.
    PointerAfterKeys {
        id: pointerKeys
        onKeysTookOver: window.launcher.pointRow(-1)
    }
    // The mouse moved on a result's row: the launcher hears which row the
    // keys are for now (takePointerRow's own conditions), so a folder typed
    // in shows that file as chosen while the mouse is there (Launcher.pointRow).
    function rowPointed(index) {
        const taken = pointerKeys.moved() !== undefined && homeIndex < 0 && hintIndex < 0 && selectedCount === 0
        window.launcher.pointRow(taken ? index : -1)
    }
    function rowUnpointed(index) {
        if (window.launcher.pointedRow === index)
            window.launcher.pointRow(-1)
    }
    // `single`: a key for one row (the preview), which takes the pointer's
    // row out of the picked ones; the others stay with the picked rows.
    function takePointerRow(single) {
        const pointer = pointerKeys.moved()
        pointerKeys.keysMoved() // pressed again where it is: the same row
        if (pointer === undefined || homeIndex >= 0 || hintIndex >= 0 || (selectedCount > 0 && !single))
            return
        const row = rowAtGlobal(pointer.x, pointer.y)
        if (row < 0 || row >= view.count)
            return
        if (selectedCount > 0)
            window.launcher.clearSelection()
        view.currentIndex = row
        chooseCurrentRow()
    }
    // The row under a point of the screen (logical): a result's, a favorite
    // tile's, the panel's row or picture; -1 for none.
    function rowAtGlobal(x, y) {
        if (tileRows > 0 && favoriteTiles.visible) {
            const tile = favoriteTiles.indexAtGlobal(x, y)
            if (tile >= 0)
                return tile
        }
        const p = view.mapFromGlobal(x, y)
        if (!view.visible || p.x < 0 || p.y < 0 || p.x >= view.width || p.y >= view.height)
            return -1
        return view.indexAt(p.x + view.contentX, p.y + view.contentY)
    }

    function togglePreview() {
        if (homeIndex >= 0 || hintIndex >= 0)
            return
        spaceTogglesPreview = true
        takePointerRow(true)
        window.launcher.togglePreview(view.currentIndex)
    }

    function selectFirst() {
        hintIndex = -1
        view.stopScrolling()
        favoriteTiles.resetScroll()
        if (view.count > 0 && homeIndex < 0)
            view.currentIndex = launcher.results.defaultRow() // not keep awake's row above the recent ones
        if (isTileRow(view.currentIndex))
            favoriteTiles.reveal(view.currentIndex)
        view.positionViewAtBeginning()
        // ListView may stop at originY, leaving the top margin scrolled
        // off. A later resultsReplaced would then move a view already at
        // the true top down by that margin (see ClipboardPage.selectFirst).
        view.contentY = view.originY - view.topMargin
        // Back out of a folder (GitHub #361): its row, maybe further down.
        const start = launcher.results.startRow()
        if (start > 0 && view.currentIndex === start) {
            view.positionViewAtIndex(start, ListView.Contain)
            // Opened again where it was left: as far down as it was then.
            if (leftPath !== "" && launcher.results.pathAt(start) === leftPath && view.currentItem && !isTileRow(start)) {
                const top = view.originY - view.topMargin
                const bottom = view.originY + view.contentHeight + view.bottomMargin - view.height
                view.contentY = Math.max(top, Math.min(bottom, view.currentItem.y - leftRowY))
            }
        }
    }

    Connections {
        target: window.launcher
        function onNumberPressed(number) { window.openNumber(number) }
        function onHeldKey(action, number) {
            if (number > 0)
                window.openNumber(number)
            else
                window.act(action)
        }
        function onShown() {
            nameTip.dismiss()
            // Still cloaked here (App::showLauncher): nobody sees the jump.
            pointerKeys.keysMoved() // the pointer is where it was, wherever the window came up
            window.homeIndex = -1
            window.selectFirst()
            searchBar.focusAndSelect()
            // Each opening, also one that comes back from on its way out or a
            // pinned window brought forward empty: none of them changes `visible`.
            numberHints.opened()
        }
        function onBroughtForward() { // pinned, back in front: the rows and the row as left
            nameTip.dismiss()
            searchBar.focusAndSelect()
        }
        function onResultsReplaced() {
            window.endRename(false) // another list: the row is not where the box is
            hotkeyBox.close()
            nameTip.dismiss() // another row under the pointer, maybe
            pointerKeys.keysMoved() // other rows under a pointer that did not move
            window.selectionAnchor = -1
            window.closeContextMenu(true) // a result menu's row now holds another result
            window.selectFirst()
        }
        function onStatusChanged() { Qt.callLater(window.settleRows) }
        function onBetterFirstRow() {
            if (window.homeIndex < 0 && view.count > 0) {
                view.currentIndex = window.launcher.results.defaultRow()
                window.revealCurrent()
            }
        }
        function onCurrentRowMoved(index) { // a plugin's list changed under the keyboard: it stays on its row
            window.closeContextMenu(true) // a result menu belonged to the row where it stood
            if (index >= 0 && index < view.count && window.homeIndex < 0 && window.hintIndex < 0) {
                view.currentIndex = index
                window.revealCurrent()
            }
        }
        function onContextMenuKeyPressed(system) { // Menu key, Shift+F10; Shift+Menu when an IME kept the key itself
            window.openKeyboardContextMenu(system)
        }
        function onQueryChanged() {
            window.galleryNavigation = false
            pointerKeys.keysMoved() // typed: Enter is for the rows it brings, not one under a pointer moved before
            nameTip.dismiss() // typed: the keys go to the field, not handleKey
            boxBar.syncQuery()
            if (window.panelPage)
                window.panelPage.searchBar.syncQuery()
        }
        function onPanelChanged() { // the other bar has the keyboard now, the words as they were
            Qt.callLater(window.refreshCopyTexts)
            if (window.launcher.panel) {
                window.makePanel()
                if (window.visible && window.panelPage)
                    window.panelPage.playFadeIn()
            }
            window.galleryNavigation = false
            nameTip.dismiss()
            window.closeContextMenu()
            window.searchBar.focusAtEnd()
        }
        function onClosingChanged() { // fading out: dismiss tooltips and popups at once
            if (!window.launcher.closing)
                return
            numberHints.cancelOpen() // no letters coming onto a window going away
            window.closeContextMenu()
            footer.sortMenuOpen = false
            nameTip.dismiss()
            uiSizeToast.dismiss()
            for (const child of window.contentItem.children) {
                if (child.shownText !== undefined && typeof child.dismiss === "function")
                    child.dismiss()
            }
        }
        function onUiSizeNotified(message, level) {
            if (window.pureEmpty)
                uiSizeToast.present(message, level, 4)
        }
    }

    Connections {
        target: window.launcher.results
        function onCountChanged() { Qt.callLater(window.settleRows) }
        // A refresh rewrites rows in place: the menu stays open only while
        // its row still holds the same file.
        function onDataChanged() { window.checkContextMenu() }
        function onRowsRemoved() { window.checkContextMenu() }
        function onRowsInserted() { window.checkContextMenu() } // a better content match above it
    }

    Connections {
        target: window.frame
        function onDoubleClicked() { window.launcher.togglePanel() } // the visible grip
        function onHandleClicked(button) {
            if (button === Qt.MiddleButton)
                window.launcher.togglePin()
            else if (button === Qt.RightButton)
                window.searchBar.activateLogoPosition()
            else if (button === Qt.LeftButton)
                window.launcher.openSettings()
        }
    }
    Connections {
        target: window.placement
        function onMovingChanged() { // the menu and the tip would stay behind
            if (window.placement.moving) {
                window.closeContextMenu()
                nameTip.dismiss()
            }
        }
        function onSizingChanged() { // widened: rows under the pointer change
            window.closeContextMenu()
            nameTip.dismiss()
        }
    }

    function checkContextMenu() {
        if (menuOpen && contextMenu.key !== homeMenuKey && launcher.results.pathAt(contextMenu.row) !== contextMenu.key)
            closeContextMenu()
    }

    // The full panel's filters and fields are only needed after expanding.
    // Keep it after its first use so subsequent switches retain their speed.
    // A preload still under way when the panel opens is finished at once.
    Loader {
        id: panelLoader
        anchors.fill: parent
        visible: window.panel
        active: false
        asynchronous: true // for a preload; makePanel() makes it at once
        Component.onCompleted: {
            if (window.panel)
                window.makePanel()
            else if (window.preloadPanel)
                active = true
        }
        onLoaded: item.searchBar.syncQuery()
        sourceComponent: Panel {
            showTypeKeywords: typeStrip.showKeywords
            fileChips: typeStrip.fileChips
            launcher: window.launcher
            placement: window.placement
            frame: window.frame
            dimmed: window.dimRows
            onKeyPressed: (event) => window.handleKey(event)
            onEditingRequested: window.galleryNavigation = false
            onRowClicked: (index, modifiers) => window.rowClicked(index, modifiers)
            onRowDoubleClicked: (index, modifiers) => window.rowDoubleClicked(index, modifiers)
            onRowMenuRequested: (index, globalPos, modifiers) => window.rowMenuRequested(index, globalPos, modifiers)
            onRowDragRequested: (index) => window.launcher.dragOut(index)
            onRowPreviewRequested: (index) => window.rowPreviewRequested(index)
            onRowHoverMoved: (index, globalPos) => window.rowHoverMoved(index, globalPos)
            nameTip: nameTip
            dpr: window.dpr
        }
    }

    // A row clicked (the box's or the panel's): Ctrl toggles it in the
    // selection, Shift takes the rows up to it, plain opens it; the right
    // button with Shift the system's menu, else Win顺's.
    // A click only selects and the double click opens: as set (#44), in the
    // panel's gallery, and in the panel's 内容 with its 内容详情 open, where a
    // click shows that file's matches beside the list (GitHub #354).
    readonly property bool clickSelects: launcher.doubleClickToOpen || (panel && launcher.gallery)
                                         || (panel && panelPage !== null && panelPage.detailsVisible)
    // F11 (GitHub #354): the panel over the whole screen to read a file's
    // content large, and back; wherever the focus is in it (内容详情 too).
    Shortcut {
        sequence: "F11"
        enabled: window.panel
        autoRepeat: false
        onActivated: window.placement.togglePanelFill()
    }
    // Ctrl++ / Ctrl+- / Ctrl+0 when focus is outside SearchBar (e.g. panel sidebar or ContentPaneView).
    Shortcut {
        sequences: SearchKeys.zoomInSequences
        enabled: window.visible && !window.searchBar.field.activeFocus && !renameBox.visible && !window.clipboardBelow
        autoRepeat: false
        onActivated: window.launcher.adjustUiSize(1)
    }
    Shortcut {
        sequences: SearchKeys.zoomOutSequences
        enabled: window.visible && !window.searchBar.field.activeFocus && !renameBox.visible && !window.clipboardBelow
        autoRepeat: false
        onActivated: window.launcher.adjustUiSize(-1)
    }
    Shortcut {
        sequences: SearchKeys.zoomResetSequences
        enabled: window.visible && !window.searchBar.field.activeFocus && !renameBox.visible && !window.clipboardBelow
        autoRepeat: false
        onActivated: window.launcher.adjustUiSize(0)
    }
    function rowClicked(index, modifiers) {
        spaceTogglesPreview = true
        window.launcher.chooseRow(index)
        const ctrl = (modifiers & Qt.ControlModifier) !== 0
        if (modifiers & Qt.ShiftModifier) {
            selectTo(index, ctrl)
        } else if (ctrl) {
            toggleRow(index)
        } else if (clickSelects) {
            // Only selected (#44); the double click opens. A row of a picked
            // set keeps the set, so the double click opens all of it.
            if (!launcher.results.isSelected(index))
                launcher.clearSelection()
            view.currentIndex = index
            revealCurrent()
            selectionAnchor = index
            if (launcher.doubleClickToOpen && launcher.clickPreviews)
                launcher.previewRow(index) // after the row: an open preview has come to it already
        } else {
            view.currentIndex = index
            revealCurrent()
            launcher.clickRow(index) // a selected row opens the selection
        }
        if (panel && launcher.gallery)
            galleryNavigation = true
    }
    // A double click opens, where a click only selects; with Ctrl or Shift it
    // is two selecting clicks and nothing more.
    function rowDoubleClicked(index, modifiers) {
        if (!clickSelects || (modifiers & (Qt.ControlModifier | Qt.ShiftModifier)))
            return
        view.currentIndex = index
        launcher.clickRow(index)
    }
    // A middle click: that row's preview (as Alt+P on it), the file stays shut.
    function rowPreviewRequested(index) {
        selectionMoved()
        if (panel && launcher.gallery)
            galleryNavigation = true
        window.launcher.clearSelection()
        // Before the row is selected: that brings an open preview to it
        // (followPreview), and the click then closed it as for the file shown.
        window.launcher.togglePreview(index)
        view.currentIndex = index
        revealCurrent()
        window.launcher.chooseRow(index)
        pointerKeys.keysMoved() // the pointer is on this row, as on the keyboard's
    }
    // An open preview shows the row the mouse rests on for a moment (as the
    // clipboard's, GitHub #47 and #186), the current row stays where it is.
    // It never opens or closes the preview. Moving the selection brings the
    // preview back to the current row (Launcher.followPreview). Off in the
    // settings (预览跟随: 选中的行), Launcher.previewHover does nothing.
    property point previewHoverPos: Qt.point(-1, -1) // the last real mouse move, global
    property int previewHoverRow: -1
    // The preview that follows the rows, on the screen; empty with none.
    function previewArea(): rect {
        if (window.launcher.panelPreviewOpen)
            return panelLoader.item?.previewArea() ?? Qt.rect(0, 0, 0, 0)
        return window.launcher.previewWindowArea()
    }
    PointerAim { id: previewAim }
    function rowHoverMoved(index, globalPos) {
        // A wheel moving rows under a still mouse sends the same position.
        if (globalPos.x === previewHoverPos.x && globalPos.y === previewHoverPos.y)
            return
        previewHoverPos = globalPos
        // On its way to the preview: the rows passed are left alone, one
        // it stops on is taken (GitHub #713).
        const passing = previewAim.heading(globalPos, previewArea())
        if (Qt.application.keyboardModifiers & (Qt.ControlModifier | Qt.ShiftModifier))
            return
        if (!passing && !previewHoverTimer.aiming && index === previewHoverRow && previewHoverTimer.running)
            return // dwell starts on entering the row, not on the last mouse movement
        if (index !== previewHoverRow)
            window.launcher.previewPointerMoved() // a Word file only passed over does not start Word
        previewHoverRow = index
        previewHoverTimer.aiming = passing
        previewHoverTimer.restart()
    }
    Timer {
        id: previewHoverTimer
        property bool aiming // the pointer heads for the preview
        interval: aiming ? 300 : 200 // resting on a row, not passing over it (GitHub #324)
        onTriggered: {
            if (!aiming || !previewAim.over(window.previewArea())) // else gone on into it
                window.launcher.previewHover(window.previewHoverRow)
        }
    }
    // A click on a system switch's own switch: it toggles, whatever the row asks.
    function rowSwitchClicked(index) {
        view.currentIndex = index
        launcher.clickRow(index, true)
    }
    function rowMenuRequested(index, globalPos, modifiers) {
        const shift = Boolean(modifiers & Qt.ShiftModifier)
        const wantSystem = window.launcher.defaultSystemMenu ? !shift : shift
        if (!wantSystem || !openSystemMenu(index))
            openContextMenu(index, globalPos)
    }

    Column {
        id: layout
        width: window.width
        visible: !window.panel

        // The chrome: the search row and the strip under it, a layer over the
        // window's base (Theme.layer), the rows on the base itself.
        Item {
            id: chrome
            z: 2
            width: parent.width
            height: boxBar.height + typeStrip.height

            Rectangle {
                anchors.fill: parent
                color: Theme.layer
            }

            SearchBar {
                id: boxBar
                z: 1
                minimal: window.pureEmpty
                keysOnly: numberHints.jumping || numberHints.picking
                width: parent.width
                launcher: window.launcher
                placement: window.placement
                frame: window.frame
                dpr: window.dpr
                onKeyPressed: (event) => window.handleKey(event)
                onFavoritesRequested: {
                    window.closeContextMenu()
                    nameTip.dismiss()
                    footer.sortMenuOpen = false
                }
            }

            TypeStrip {
                id: typeStrip
                objectName: "searchTypeStrip"
                y: boxBar.height
                width: parent.width
                launcher: window.launcher
                placement: window.placement
                frame: window.frame
                dpr: window.dpr
                shown: (window.launcher.mergeFileScope || window.launcher.scope === Launcher.Files || window.launcher.scope === Launcher.Folders
                        || window.launcher.scope === Launcher.Content || window.launcher.scope === Launcher.Apps)
                       && !window.pureEmpty && !window.clipboardBelow && !window.folderMode && window.launcher.pluginKeyword.length === 0
                       && !window.launcher.runTyped
            }
        }

        Rectangle { // where the chrome meets the rows
            width: parent.width
            height: Theme.edge(window.dpr)
            color: Theme.layerEdge
            visible: !window.pureEmpty && !window.clipboardBelow
                     && (window.listRows > 0 || window.showEmptyState || favoriteTiles.shown || favoriteListGroups.shown)
        }

        FavoriteTiles { // nothing typed, the favorites as icons (Settings::favoriteTiles)
            id: favoriteTiles
            objectName: "favoriteTiles"
            readonly property bool shown: !window.pureEmpty && !window.clipboardBelow && !window.appsMode && !window.folderMode
                                          && (count > 0 || (window.launcher.favoriteTilesOn && window.launcher.favoritesOnStart
                                                            && window.launcher.scope === Launcher.All && window.launcher.query.trim().length === 0
                                                            && window.launcher.pluginKeyword.length === 0 && hasGroups))
            width: parent.width
            height: shown ? implicitHeight : 0
            visible: shown
            launcher: window.launcher
            nameTip: nameTip
            dpr: window.dpr
            availableHeight: window.placement.room <= 0 ? -1
                : Math.max(0, window.placement.room - window.chromeBesideTiles - window.reservedRowsBelow * window.rowHeight)
            standalone: boxBar.favoritesAvailable && !window.fullHeight && window.launcher.results.count === window.tileRows
            viewY: layout.y + y
            currentRow: window.isTileRow(view.currentIndex) ? view.currentIndex : -1
            selectedCount: window.selectedCount
            onClicked: (index, modifiers) => window.rowClicked(index, modifiers)
            onDoubleClicked: (index, modifiers) => window.rowDoubleClicked(index, modifiers)
            onMenuRequested: (index, globalPos, modifiers) => window.rowMenuRequested(index, globalPos, modifiers)
            onPreviewRequested: (index) => window.rowPreviewRequested(index)
            onHoverMoved: (index, globalPos) => window.rowHoverMoved(index, globalPos)
            onAddRequested: window.launcher.openFavoritesSettings()
        }

        Item { // nothing typed, list mode: single-level favorite group pills (hidden when no groups exist)
            id: favoriteListGroups
            objectName: "favoriteListGroups"
            readonly property bool shown: !window.pureEmpty && !window.clipboardBelow && !window.appsMode && !window.folderMode
                                          && !favoriteTiles.shown && window.launcher.favoritesOnStart
                                          && window.launcher.query.trim().length === 0 && window.launcher.pluginKeyword.length === 0
                                          && (window.launcher.scope === Launcher.All || window.launcher.scope === Launcher.Files
                                              || window.launcher.scope === Launcher.Folders)
                                          && window.launcher.favoriteGroups.length > 0
            width: parent.width
            height: shown ? Theme.labelRowHeight + 4 : 0
            visible: shown

            FavoriteGroupStrip {
                id: listGroupStrip
                objectName: "favoriteListGroupStrip"
                x: 16
                y: 2
                width: Math.max(0, listGroupAddButton.x - 8 - x)
                height: Theme.labelRowHeight
                groups: window.launcher.favoriteGroups
                current: window.launcher.favoriteGroup
                dpr: window.dpr
                onSelected: (groupId) => window.launcher.favoriteGroup = groupId
            }
            Item {
                id: listGroupAddButton
                objectName: "favoriteListAddButton"
                anchors.right: parent.right
                anchors.rightMargin: 16
                y: Theme.snap(2 + (Theme.labelRowHeight - height) / 2, window.dpr)
                width: 24
                height: Math.min(24, Theme.labelRowHeight)
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("添加或管理收藏")
                Accessible.onPressAction: window.launcher.openFavoritesSettings()

                Hook {
                    id: listGroupAddKey
                    anchors.fill: parent
                    part: Theme.keySurface
                    hovered: listGroupAddArea.containsMouse
                    pressed: listGroupAddArea.pressed
                    flat: true
                    corner: Theme.chipRadius
                    role: "toolbar"
                    dpr: window.dpr
                }
                Glyph {
                    anchors.centerIn: parent
                    anchors.verticalCenterOffset: listGroupAddKey.out("contentOffsetY", 0)
                    inkScale: listGroupAddKey.out("contentScale", 1)
                    glyph: "ph:plus"
                    size: 14
                    color: listGroupAddKey.out("foreground", listGroupAddArea.containsMouse ? Theme.text : Theme.faint)
                }
                MouseArea {
                    id: listGroupAddArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: window.launcher.openFavoritesSettings()
                }
                HoverTip {
                    target: listGroupAddArea.containsMouse ? listGroupAddButton : null
                    dpr: window.dpr
                    text: qsTr("添加或管理收藏")
                }
            }
        }

        Item {
            id: listArea
            width: parent.width
            height: window.listRows > 0 ? window.rowsHeight + 8 + window.hintSpace + window.captionSpace
                                          + (window.fullHeight ? -typeStrip.height : window.headingHeight + window.detailSpace) : 0
            visible: !window.pureEmpty && window.listRows > 0 && !window.clipboardBelow

            Hook { // the style's tray under the rows (Theme.tray; none in fluent and brand)
                anchors.fill: parent
                part: Theme.tray
                dpr: window.dpr
            }

            Item { // nothing is named as typed: the rows are guesses (window.headingHeight). A note in the body's size and colour on a tag's fill, the answer with a colour under it: a gray caption was read past, the rows taken for hits
                id: readingHeading
                objectName: "launcherApproximateNote"
                width: parent.width
                height: window.headingHeight
                visible: height > 0
                Accessible.role: Accessible.StaticText
                Accessible.name: window.launcher.approximateHeading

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
                    id: readingLead
                    objectName: "launcherApproximateLead"
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.rowInset + 5
                    anchors.verticalCenter: parent.verticalCenter
                    width: readingLeadText.implicitWidth + 16
                    height: Math.min(parent.height - 8, readingLeadText.implicitHeight + 6)
                    radius: Theme.smallControlRadius
                    color: Theme.accentFill

                    Text {
                        id: readingLeadText
                        objectName: "launcherApproximateLeadText"
                        anchors.centerIn: parent
                        text: window.launcher.approximateLead
                        textFormat: Text.PlainText
                        color: Theme.accentText
                        font.pixelSize: Theme.uiBody
                        font.weight: Theme.fontStrong
                        Accessible.ignored: true
                    }
                }

                Text {
                    id: readingText
                    objectName: "launcherApproximateText"
                    anchors.left: readingLead.right
                    anchors.leftMargin: 8
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.rowInset + 10
                    anchors.verticalCenter: parent.verticalCenter
                    elide: Text.ElideMiddle // a long query keeps its start and its end
                    text: window.launcher.approximateRest
                    textFormat: Text.PlainText // holds what was typed
                    color: Theme.text
                    font.pixelSize: Theme.uiBody
                    Accessible.ignored: true
                }
            }

            MouseArea { // a right click on the row of apps, off the apps: the row's menu
                y: home.y
                width: home.width
                height: homeHeading.y + homeHeading.height + tiles.height + homeEmpty.height
                visible: home.visible
                acceptedButtons: Qt.RightButton
                onClicked: (mouse) => window.openHomeMenu(-1, mapToGlobal(mouse.x, mouse.y))
            }

            Column { // the row of apps (showHome), over the recent ones
                id: home
                width: parent.width
                visible: window.showHome
                topPadding: 4

                Item {
                    id: homeHeading
                    width: parent.width
                    height: Theme.labelRowHeight

                    Text {
                        objectName: "homeAppsHeading"
                        x: 20
                        height: parent.height
                        verticalAlignment: Text.AlignVCenter
                        text: window.launcher.homeApps === Launcher.FavoriteHome ? qsTr("收藏的应用") : qsTr("常用应用")
                        color: Theme.subtext
                        font.pixelSize: Theme.uiCaption
                    }
                    FlatButton { // which apps the row has, or none: the same menu as a right click's
                        id: homeMore
                        objectName: "homeAppsMore"
                        dpr: window.dpr
                        anchors.right: parent.right
                        anchors.rightMargin: 12
                        anchors.verticalCenter: parent.verticalCenter
                        width: height
                        height: Math.min(24, homeHeading.height) // the line is 20 high at the dense size
                        flat: true
                        keyboardActivation: false // the keys stay the search box's
                        glyph: "ph:dots-three"
                        glyphSize: 16
                        opacity: homeMoreHover.hovered ? 1 : 0.6
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("常用应用的选项")
                        onClicked: window.openHomeMenu(-1, homeMore.mapToGlobal(homeMore.width, homeMore.height + 2))
                        HoverHandler { id: homeMoreHover }
                    }
                }

                Text { // the favorite apps, and none yet: how one gets here
                    id: homeEmpty
                    objectName: "homeAppsEmpty"
                    x: 20
                    width: parent.width - 40
                    height: visible ? 44 : 0
                    visible: window.launcher.frequentApps.length === 0
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideRight
                    text: qsTr("还没有收藏应用：在搜到的应用上点右键，选“加入收藏夹”")
                    color: Theme.faint
                    font.pixelSize: Theme.uiBody
                }

                Row {
                    id: tiles
                    x: 20 // tiles, icons and text on multiples of 4 logical pixels: whole device pixels at 125–200 %

                    Repeater {
                        id: homeTiles
                        model: window.launcher.frequentApps

                        delegate: Item {
                            id: tile
                            objectName: "homeApp-" + index

                            required property int index
                            required property var modelData
                            readonly property bool current: window.homeIndex === index

                            width: 120
                            height: 96
                            // Vertically on whole device pixels too (see the rows').
                            transform: Translate {
                                y: {
                                    const dpr = window.dpr
                                    const deviceY = (layout.y + listArea.y + home.y + tiles.y) * dpr
                                    return (Math.round(deviceY) - deviceY) / dpr
                                }
                            }
                            Accessible.role: Accessible.Button
                            Accessible.name: modelData.name

                            Rectangle {
                                anchors.fill: parent
                                anchors.margins: 2
                                radius: Theme.largeControlRadius
                                color: tile.current ? Theme.selection : tileArea.containsMouse ? Theme.hover : "transparent"
                            }
                            Rectangle { // accent pill on the current one, as on the current row
                                visible: tile.current
                                anchors.horizontalCenter: parent.horizontalCenter
                                y: parent.height - 6
                                width: 18
                                height: 3
                                radius: Theme.pillRadius(height)
                                color: Theme.accentLine
                            }
                            Image { // as a row's icon (ResultRow.qml): its own pixels, unsmoothed
                                readonly property real dpr: window.dpr
                                readonly property int pixels: Math.round(32 * dpr)

                                x: 44 + 1 / 64
                                y: 16 + 1 / 64
                                width: pixels / dpr
                                height: pixels / dpr
                                source: tile.modelData.icon
                                sourceSize.width: pixels / dpr
                                sourceSize.height: pixels / dpr
                                smooth: false
                                asynchronous: true
                                fillMode: Image.PreserveAspectFit
                            }
                            Text {
                                x: 6
                                y: 56
                                width: parent.width - 12
                                horizontalAlignment: Text.AlignHCenter
                                text: tile.modelData.name
                                textFormat: Text.PlainText
                                color: Theme.text
                                font.pixelSize: Theme.uiCaption
                                elide: Text.ElideRight
                                wrapMode: Text.Wrap
                                maximumLineCount: 2
                                lineHeight: 0.95
                            }
                            MouseArea {
                                id: tileArea
                                anchors.fill: parent
                                hoverEnabled: true
                                acceptedButtons: Qt.LeftButton | Qt.RightButton
                                onClicked: (mouse) => {
                                    if (mouse.button === Qt.RightButton)
                                        window.openHomeMenu(tile.index, tileArea.mapToGlobal(mouse.x, mouse.y))
                                    else
                                        window.launcher.openFrequentApp(tile.index)
                                }
                            }
                        }
                    }
                }

                Text {
                    x: 20
                    height: Theme.labelRowHeight
                    verticalAlignment: Text.AlignVCenter
                    visible: view.count > window.tileRows
                    text: window.launcher.startList === Launcher.RecentlyModified && window.launcher.newestInFolders
                          ? window.launcher.hasFavorites && !favoriteTiles.shown ? qsTr("收藏和选定文件夹里最近修改的") : qsTr("选定文件夹里最近修改的")
                          : window.launcher.startList === Launcher.NoStartList ? qsTr("收藏")
                          : window.launcher.hasFavorites && !favoriteTiles.shown
                          ? (window.launcher.startList === Launcher.RecentlyModified ? qsTr("收藏和最近修改") : qsTr("收藏和最近"))
                          : (window.launcher.startList === Launcher.RecentlyModified ? qsTr("最近修改") : qsTr("最近"))
                    color: Theme.subtext
                    font.pixelSize: Theme.uiCaption
                }
            }

            // The rows' buttons: a few sets, lent to the rows that show them.
            RowActionsPool {
                id: resultActions
                width: boxList.width
                height: window.rowHeight
                bar: Component {
                    ResultActions {
                        dpr: window.dpr
                        order: window.launcher.rowActions
                        previewKey: window.launcher.previewHotkey
                        revealKey: window.launcher.revealHotkey
                    }
                }
            }

            Item { // 应用 › 收藏: favorite group strip synced with Favorites groups
                id: appFavoriteGroupsBar
                objectName: "appFavoriteGroupsBar"
                visible: window.appsGroupBarHeight > 0
                width: parent.width
                height: window.appsGroupBarHeight

                FavoriteGroupStrip {
                    id: appFavoriteGroupStrip
                    objectName: "appFavoriteGroupStrip"
                    x: 16
                    y: 0
                    width: Math.max(0, appFavoriteGroupAdd.x - 8 - x)
                    height: parent.height
                    groups: window.launcher.appFavoriteGroups
                    current: window.launcher.appFavoriteGroup
                    dropTargetId: appsGrid.dragGroupTarget
                    dpr: window.dpr
                    onSelected: (groupId) => {
                        appsGrid.contentY = appsGrid.originY - appsGrid.topMargin
                        window.launcher.appFavoriteGroup = groupId
                    }
                }
                Item {
                    id: appFavoriteGroupAdd
                    objectName: "appFavoriteGroupAddButton"
                    anchors.right: parent.right
                    anchors.rightMargin: 16
                    y: Theme.snap((parent.height - height) / 2, window.dpr)
                    width: 24
                    height: Math.min(24, parent.height)
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("添加或管理收藏")
                    Accessible.onPressAction: window.launcher.editFolderChips()

                    Hook {
                        id: appFavAddKey
                        anchors.fill: parent
                        part: Theme.keySurface
                        hovered: appFavAddArea.containsMouse
                        pressed: appFavAddArea.pressed
                        flat: true
                        corner: Theme.chipRadius
                        role: "toolbar"
                        dpr: window.dpr
                    }
                    Glyph {
                        anchors.centerIn: parent
                        anchors.verticalCenterOffset: appFavAddKey.out("contentOffsetY", 0)
                        inkScale: appFavAddKey.out("contentScale", 1)
                        glyph: "ph:plus"
                        size: 14
                        color: appFavAddKey.out("foreground", appFavAddArea.containsMouse ? Theme.text : Theme.faint)
                    }
                    MouseArea {
                        id: appFavAddArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: window.launcher.editFolderChips()
                    }
                    HoverTip {
                        target: appFavAddArea.containsMouse ? appFavoriteGroupAdd : null
                        dpr: window.dpr
                        text: qsTr("添加或管理收藏")
                    }
                }
            }

            AppsGrid { // 应用: the rows as tiles
                id: appsGrid
                objectName: "appsGrid"
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.rightMargin: appsLetterRail.visible ? appsLetterRail.width + 6 : 0
                y: appFavoriteGroupsBar.height
                // As high as it was while another scope is on: cut down with the rows' area, it would let its tiles go.
                // In taskbar fullHeight, clamp to whole tile rows so the last visible row's text is never clipped.
                Binding on height {
                    when: window.appsMode
                    value: {
                        const room = Math.max(0, listArea.height - appFavoriteGroupsBar.height)
                        if (!window.fullHeight || room <= appsGrid.tileHeight + 8)
                            return room
                        return Math.max(1, Math.floor((room - 8) / appsGrid.tileHeight)) * appsGrid.tileHeight + 8
                    }
                    restoreMode: Binding.RestoreNone
                }
                visible: window.appsMode
                model: window.launcher.appTiles
                launcher: window.launcher
                nameTip: nameTip
                dpr: window.dpr
                viewY: layout.y + listArea.y + y
                groupStrip: appFavoriteGroupStrip
                opacity: window.dimRows ? 0.45 : 1
                onOpenRequested: (index) => {
                    currentIndex = index
                    window.launcher.clickRow(index)
                }
                onMenuRequested: (index, globalPos) => window.openContextMenu(index, globalPos)
            }
            AppsLetterRail { // 应用 › 全部: A–Z / # index rail along the right edge
                id: appsLetterRail
                objectName: "appsLetterRail"
                visible: window.appsMode && window.launcher.appsView === Launcher.AllApps
                         && window.trimmedQuery.length === 0 && window.launcher.appLetters.length > 0
                anchors.right: parent.right
                anchors.rightMargin: 4
                y: appsGrid.y
                height: appsGrid.height
                letters: window.launcher.appLetters
                currentIndex: appsGrid.railIndex
                dpr: window.dpr
                onLetterSelected: (appIndex) => {
                    pointerKeys.keysMoved()
                    appsGrid.jumpToIndex(appIndex)
                    window.chooseCurrentRow()
                }
                Component.onCompleted: window.frame.addControl(appsLetterRail)
            }
            Text { // 应用 with no tile: why, or what brings one
                objectName: "appsEmptyText"
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.verticalCenter: appsGrid.verticalCenter
                width: parent.width - 80
                horizontalAlignment: Text.AlignHCenter
                visible: window.appsMode && appsGrid.count === 0
                // 运行 is the open windows and the programs kept in the tray
                // (GitHub #738): one that is not running is not here, so a name
                // that finds nothing says where to look.
                text: window.launcher.appsView === Launcher.RunningApps
                      ? (window.trimmedQuery.length > 0 ? qsTr("没有正在运行的程序叫这个名字。没打开的程序，到“全部”里找")
                                                        : qsTr("没有开着的窗口，托盘里也没有运行的程序"))
                    : window.trimmedQuery.length > 0 ? qsTr("没有找到应用")
                    : window.launcher.appsView === Launcher.FavoriteApps
                      ? (window.launcher.appFavoriteGroup.length > 0
                         ? qsTr("这个分组里还没有收藏的应用，可拖动应用图标到分组名")
                         : qsTr("点应用图标右上角的星标，它就留在这里"))
                    : window.launcher.appsView === Launcher.FrequentApps ? qsTr("打开过的应用会出现在这里")
                    : qsTr("没有找到应用")
                color: Theme.faint
                font.pixelSize: Theme.uiBody
                wrapMode: Text.Wrap
            }

            ListView {
                id: boxList
                objectName: "launcherResults"
                Accessible.role: Accessible.List
                Accessible.name: qsTr("搜索结果")
                RowAnnouncer {
                    objectName: "launcherRowAnnouncer"
                    view: boxList
                    listening: window.visible && window.active
                }
                HoverHandler { id: boxHover }
                anchors.fill: parent
                anchors.topMargin: (window.showHome ? home.height : 0) + window.headingHeight
                anchors.bottomMargin: window.detailSpace
                visible: !window.appsMode
                topMargin: 4
                bottomMargin: 4
                clip: true
                opacity: window.dimRows ? 0.45 : 1
                Behavior on opacity { enabled: SystemTheme.animations && window.visible; NumberAnimation { duration: 150 } }
                // A hidden ListView still builds rows and follows every dataChanged.
                // The panel has its own list, and 应用 has appsGrid.
                model: window.panel || window.launcher.rowsAreApps ? null : window.launcher.results
                boundsBehavior: Flickable.StopAtBounds
                // The current row's highlight, one for the whole list: it jumps,
                // or slides as the style says (Theme.rowSlide).
                highlightMoveDuration: Theme.rowSlide
                highlightMoveVelocity: -1
                highlightResizeDuration: 0
                highlightResizeVelocity: -1
                highlight: Item {
                    id: currentHighlight
                    width: boxList.width
                    visible: boxList.currentItem !== null && !window.isTileRow(boxList.currentIndex) // a tile shows itself
                    transform: ScrollPixelAlignment { // on whole device pixels, as the rows
                        view: boxList
                        viewY: layout.y + listArea.y + boxList.y
                        itemY: currentHighlight.y
                        dpr: window.dpr
                    }

                    Hook {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.rowInset
                        anchors.rightMargin: Theme.rowInset
                        anchors.topMargin: Theme.edge(window.dpr) // a device pixel apart: 1.5 at 150 % put its edges on half ones
                        anchors.bottomMargin: Theme.edge(window.dpr)
                        part: Theme.rowHighlight
                        current: true
                        // With rows picked, the current one is marked as picked only when it is.
                        selected: window.selectedCount === 0 || (boxList.currentItem !== null && boxList.currentItem.selected === true)
                        position: boxList.currentItem !== null ? boxList.currentItem.y : 0
                        role: "list"
                        dpr: window.dpr
                    }
                }
                reuseItems: true
                function stopScrolling() {
                    wheelScroll.cancel()
                    cancelFlick()
                }
                ListWheelScroll {
                    id: wheelScroll
                    objectName: "boxWheelScroll"
                    view: boxList
                    animate: SystemTheme.animations
                    snapRows: true
                    headingRow: window.elsewhereRow
                    headingHeight: window.captionHeight
                }
                // Typed in a folder's window, its own rows first (GitHub #110):
                // the rows found elsewhere under a caption, the way to the
                // folder alone at its end (as Ctrl+Shift+D).
                section.property: "elsewhere"
                section.delegate: ElsewhereCaption {
                    id: caption
                    width: boxList.width
                    folder: window.launcher.typingFolder
                    alone: window.elsewhereRow === 0
                    dpr: window.dpr
                    transform: ScrollPixelAlignment { // on whole device pixels, as the rows
                        view: boxList
                        viewY: layout.y + listArea.y + boxList.y
                        itemY: caption.y
                        dpr: window.dpr
                    }
                    onOnlyRequested: window.launcher.switchTypingFolder()
                }
                onContentYChanged: nameTip.dismiss() // scrolled: another row under the pointer
                function reveal(index: int) {
                    if (index < 0 || index >= count)
                        return
                    positionViewAtIndex(index, ListView.Contain)
                    // Rows can arrive while the opening list is still empty
                    // and zero-height; Contain then scrolls off the top margin.
                    if (index === 0)
                        contentY = originY - topMargin
                }
                onCurrentIndexChanged: {
                    if (currentIndex >= 0)
                        window.hintIndex = -1 // back on a row, however it got there
                }

                // After the last row: what the search passed over, a row each
                // with the offer to search it (window.hints). The keyboard
                // reaches them with ↓ past the last row (window.hintIndex).
                footer: Column {
                    id: hintRows
                    width: boxList.width
                    visible: window.showHints
                    transform: ScrollPixelAlignment {
                        view: boxList
                        viewY: layout.y + listArea.y + boxList.y
                        itemY: hintRows.y
                        dpr: window.dpr
                    }

                    Repeater {
                        model: window.showHints ? window.hints : []

                        delegate: Item {
                            id: hintRow

                            required property int index
                            required property var modelData
                            readonly property bool current: window.hintIndex === index

                            width: hintRows.width
                            height: window.hintHeight
                            Accessible.role: Accessible.Button
                            Accessible.name: modelData.text + " " + modelData.action

                            Hook { // as a row's: with the keyboard on it, or hovered
                                anchors.fill: parent
                                anchors.leftMargin: Theme.rowInset
                                anchors.rightMargin: Theme.rowInset
                                anchors.topMargin: Theme.edge(window.dpr)
                                anchors.bottomMargin: Theme.edge(window.dpr)
                                part: Theme.rowHighlight
                                selected: hintRow.current
                                hovered: hintArea.containsMouse
                                role: "list"
                                dpr: window.dpr
                            }
                            Text {
                                x: window.folderMode ? 16 : Theme.textStart // under the rows' text
                                width: hintAction.x - 16 - x // the leftmost link (the first, with two showing)
                                anchors.verticalCenter: parent.verticalCenter
                                text: hintRow.modelData.text
                                color: Theme.subtext
                                font.pixelSize: window.folderMode ? 12 : Theme.uiBody
                                elide: Text.ElideRight
                            }
                            Text { // the action: accent words on the plain background, as a link; right, as the rows' labels
                                id: hintAction
                                anchors.right: hintAction2.visible ? hintAction2.left : parent.right
                                anchors.rightMargin: hintAction2.visible ? 14 : 18
                                anchors.verticalCenter: parent.verticalCenter
                                text: hintRow.modelData.action
                                color: Theme.accent
                                font.pixelSize: window.folderMode ? 12 : Theme.uiBody
                            }
                            Text { // a second link on the row (a hint's kind2), the mouse's
                                id: hintAction2
                                visible: !!hintRow.modelData.action2
                                z: 1 // over hintArea
                                anchors.right: parent.right
                                anchors.rightMargin: 18
                                anchors.verticalCenter: parent.verticalCenter
                                text: hintRow.modelData.action2
                                color: Theme.accent
                                font.pixelSize: window.folderMode ? 12 : Theme.uiBody
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: window.takeHint2(hintRow.index)
                                }
                            }
                            MouseArea {
                                id: hintArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: window.takeHint(hintRow.index)
                            }
                        }
                    }
                }

                // Scrolled, or moved with the keys, to the end: a page more if
                // there is one (Launcher.loadMore), added after the rows. Asked
                // again once a search ends, in case it brought nothing new.
                function loadMoreAtEnd() {
                    if (atYEnd && count > 0 && window.launcher.moreAvailable && !window.launcher.searching)
                        window.launcher.loadMore()
                }
                // Later, not from within the launcher's own signal (a search inside a search).
                onAtYEndChanged: Qt.callLater(loadMoreAtEnd)
                Connections {
                    target: window.launcher
                    function onStatusChanged() { Qt.callLater(boxList.loadMoreAtEnd) }
                }

                delegate: ResultRow {
                    id: resultRow
                    compact: window.folderMode
                    width: boxList.width
                    height: window.isTileRow(index) ? 0 : heading ? structuredHeight
                        : structured && !dense ? Math.max(window.rowHeight, structuredHeight) : window.rowHeight
                    visible: !window.isTileRow(index)
                    showModified: window.launcher.showModified
                    showSize: window.launcher.showFileSize || window.launcher.sort === Launcher.LargestFirst || window.launcher.sort === Launcher.SmallestFirst
                    hint: window.numberOf(index)
                    hintLetter: window.letterOf(index)
                    hintArmed: numberHints.jumping
                    hintJumpKey: numberHints.jumpKeyName
                    actionLetters: numberHints.picking && index === view.currentIndex ? numberHints.letters : ""
                    reserveHintSpace: (window.numberKey >= 0 && window.launcher.numberHints !== "off") || window.launcher.letterJump
                    hintOpacity: numberHints.hintOpacity
                    hintOffsetY: window.hintOffsetY
                    hintModifier: window.numberModifier
                    hintTaken: resultRow.hint > 0 && !window.numberUsable(resultRow.hint)
                    // ListView's default delegate z is 1 (above highlightItem at z 0);
                    // raise active-hint rows to 2 during smooth gliding so hints stay on top.
                    z: window.hintOffsetY !== 0 && (resultRow.hint > 0 || resultRow.hintLetter.length > 0) ? 2 : 1
                    nameTip: nameTip
                    dpr: window.dpr
                    actionsPool: resultActions
                    // Drawn on whole device pixels, wherever the list has
                    // scrolled to (ResultRow puts its text on whole device
                    // pixels within). Between them (at 150 % most scroll
                    // positions are), text and icons round to the pixel grid
                    // each its own way, so while the list glides they take
                    // turns moving by a pixel and the rows shake. Align the
                    // picture without feeding rounding back into contentY;
                    // this also covers native dragging and touch gestures.
                    transform: ScrollPixelAlignment {
                        view: boxList
                        // Not mapToItem(): this also tracks layout changes.
                        viewY: layout.y + listArea.y + boxList.y
                        itemY: resultRow.y
                        dpr: window.dpr
                    }
                    onClicked: (index, modifiers) => window.rowClicked(index, modifiers)
                    onDoubleClicked: (index, modifiers) => window.rowDoubleClicked(index, modifiers)
                    onSwitchClicked: (index) => window.rowSwitchClicked(index)
                    onActionRequested: (index, action) => {
                        boxList.currentIndex = index
                        if (action === Launcher.Rename || action === Launcher.SetAlias)
                            window.startRename(index, action === Launcher.SetAlias)
                        else
                            window.launcher.trigger(index, action)
                    }
                    onMenuRequested: (index, globalPos, modifiers) => window.rowMenuRequested(index, globalPos, modifiers)
                    onDragRequested: (index) => window.launcher.dragOut(index)
                    onPreviewRequested: (index) => window.rowPreviewRequested(index)
                    onHoverMoved: (index, globalPos) => {
                        window.rowPointed(index)
                        window.rowHoverMoved(index, globalPos)
                    }
                    onHoverLeft: (index) => window.rowUnpointed(index)
                }
            }

            ListScrollBar {
                dpr: window.dpr
                id: boxScrollBar
                flickable: window.appsMode ? appsGrid : boxList
                visible: scrollable && !(window.appsMode && appsLetterRail.visible)
                anchors.right: parent.right
                anchors.top: window.appsMode ? appsGrid.top : boxList.top
                anchors.bottom: window.appsMode ? appsGrid.bottom : boxList.bottom
                // Its own at the window's right edge, not the edge that widens the window.
                Component.onCompleted: window.frame.addControl(boxScrollBar)
            }

            TextEdit { // measures the longest text at the area's width (detailBlock.wanted)
                id: detailMeasure
                visible: false
                width: listArea.width - 40
                text: window.detailLongest
                wrapMode: TextEdit.Wrap
                textFormat: TextEdit.PlainText
                font.pixelSize: Theme.uiTitle
            }

            Item { // detailText, all of it wrapped; scrolls beyond a few lines. Never takes the focus: the keys stay in the box.
                id: detailBlock
                readonly property int pad: 10
                readonly property int maxLines: 6
                readonly property real lineHeight: detailMeasure.lineCount > 0 ? detailMeasure.contentHeight / detailMeasure.lineCount : detailMeasure.font.pixelSize * 1.4
                // What the longest text wants, whole logical pixels: the divider, its padding and up to maxLines lines.
                readonly property int wanted: window.detailLongest.length === 0 ? 0
                                              : Math.ceil(Math.min(detailMeasure.contentHeight, maxLines * lineHeight)) + 2 * pad + 1
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: window.detailSpace
                visible: height > 0
                clip: true

                Hook { // the style's line between the rows and the text
                    width: parent.width
                    height: Theme.edge(window.dpr)
                    part: Theme.separator
                    dpr: window.dpr
                }

                Flickable {
                    id: detailFlick
                    x: 20
                    y: detailBlock.pad + 1
                    width: parent.width - 40
                    height: Math.max(0, parent.height - 2 * detailBlock.pad - 1)
                    contentWidth: width
                    contentHeight: detailEdit.contentHeight
                    boundsBehavior: Flickable.StopAtBounds
                    clip: true

                    TextEdit {
                        id: detailEdit
                        objectName: "detailText"
                        width: detailFlick.width
                        text: window.detailText
                        readOnly: true
                        selectByMouse: true
                        persistentSelection: true
                        activeFocusOnPress: false // a click selects; the box keeps the keys
                        activeFocusOnTab: false
                        wrapMode: TextEdit.Wrap
                        textFormat: TextEdit.PlainText
                        color: Theme.text
                        selectionColor: Theme.accentFill
                        selectedTextColor: Theme.accentText
                        font.pixelSize: Theme.uiTitle
                        onTextChanged: deselect()
                    }
                }
            }

            Text { // held open while file contents are still being searched, or a plugin answers
                readonly property bool keywordMode: window.launcher.pluginKeyword.length > 0
                anchors.centerIn: parent
                // A plugin's wait shows only once it has lasted a moment
                // (pluginWaiting is empty before that), fading in.
                visible: boxList.count === 0 && window.launcher.searching && !window.appsMode
                         && (!keywordMode || window.launcher.pluginWaiting.length > 0)
                opacity: visible ? 1 : 0
                Behavior on opacity { enabled: SystemTheme.animations && window.visible; NumberAnimation { duration: 100 } }
                text: keywordMode ? window.launcher.pluginWaiting : qsTr("正在搜索文件内容…")
                color: Theme.faint
                font.pixelSize: Theme.uiBody
            }

            EmptyState { // at full height, in the list area
                anchors.centerIn: parent
                width: parent.width - 80
                visible: window.fullHeight && window.showEmptyState
                title: window.emptyShownTitle
                hint: window.emptyShownHint
                opacity: window.dimEmpty ? 0.45 : 1
            }

            Text { // at full height, nothing typed and nothing opened yet (under the apps, if any)
                anchors.horizontalCenter: parent.horizontalCenter
                y: boxList.y + Math.round((boxList.height - height) / 2)
                width: parent.width - 80
                horizontalAlignment: Text.AlignHCenter
                visible: window.fullHeight && window.trimmedQuery.length === 0 && boxList.count === 0 && !window.appsMode
                text: qsTr("输入名称或拼音，搜索文件、应用和设置")
                color: Theme.faint
                font.pixelSize: Theme.uiBody
                wrapMode: Text.Wrap
            }
        }

        ScopeBar {
            id: scopeBar
            objectName: "scopeBar" // the --folder-typing probe reads it
            width: parent.width
            height: visible ? implicitHeight : 0
            visible: window.showScopeBar && listArea.visible
            launcher: window.launcher
            hints: window.scopeHints
            compact: window.folderMode
            dpr: window.dpr
        }

        Item {
            width: parent.width
            height: Math.max(80, emptyBelow.implicitHeight + 24) // taller with hints under it
            visible: window.showEmptyState && !window.clipboardBelow && !window.fullHeight

            EmptyState {
                id: emptyBelow
                anchors.centerIn: parent
                width: parent.width - 80
                title: window.emptyShownTitle
                hint: window.emptyShownHint
                opacity: window.dimEmpty ? 0.45 : 1
            }
        }

        Footer {
            id: footer
            compact: window.folderMode
            objectName: "launcherFooter" // the previews read sortMenuOpen
            width: parent.width
            visible: !window.pureEmpty && !window.clipboardBelow && implicitHeight > 0
            launcher: window.launcher
            frame: window.frame
            dpr: window.dpr
            positionText: window.scrollPositionText
            tipTop: layout.y + chrome.y + chrome.height
        }
    }

    // While the menu is open, a click anywhere in the launcher closes it
    // (a right click on a row then opens it again there).
    MouseArea {
        anchors.fill: parent
        enabled: window.menuOpen || window.columnMenuOpen || window.searchBar.menuOpen
        acceptedButtons: Qt.AllButtons
        onPressed: (mouse) => {
            // The columns menu is closed by any click, a right click on the header included
            const columns = window.columnMenuOpen
            window.closeContextMenu()
            mouse.accepted = columns || mouse.button !== Qt.RightButton
        }
        onWheel: (wheel) => window.closeContextMenu()
    }

    Loader {
        id: menuLoader
        active: false
        sourceComponent: ContextMenu {
            host: window.launcher
            onTriggered: (row, action) => {
                if (window.contextMenu.key === window.homeMenuKey) { // the row of apps' (openHomeMenu): a HomeAction
                    if (action === Launcher.HomeHotkey)
                        window.startHomeHotkey(window.homeMenuIndex)
                    else
                        window.launcher.triggerHomeMenu(window.homeMenuIndex, action)
                } else if (action === Launcher.SystemMenu) { // 更多选项: the system's menu where this one was
                    window.openSystemMenu(row, Qt.point(x, y))
                } else if (action === Launcher.Rename || action === Launcher.SetAlias) {
                    window.startRename(row, action === Launcher.SetAlias)
                } else if (action === Launcher.SetHotkey) {
                    window.startHotkey(row)
                } else {
                    window.launcher.trigger(row, action)
                }
            }
        }
    }

    // A file's or folder's name typed anew over its row (GitHub #285): F2,
    // or 重命名 in its menu. Enter takes it, Esc or a click elsewhere leaves
    // the name as it was; the search box has the keyboard again afterwards.
    // An app's name in Win顺 likewise (#505): F2 on its row, or 设置别名.
    InputBox {
        id: renameBox
        objectName: "renameBox"
        property bool alias: false
        property int row: -1 // the row it stands on
        parent: window.contentItem
        visible: false
        z: 900
        dpr: window.dpr
        implicitHeight: 32
        placeholder: alias ? qsTr("别名（不填就用原来的名字）") : ""
        Accessible.name: alias ? qsTr("别名") : qsTr("新名字")
        onAccepted: window.endRename(true)
        onInputFocusedChanged: { // the keyboard went elsewhere
            if (!inputFocused)
                window.endRename(false)
        }
        Keys.onEscapePressed: window.endRename(false)
    }
    function startRename(index, alias) {
        if (index < 0 || index >= view.count || !window.launcher.beginRename(index, alias ?? false))
            return
        view.currentIndex = index
        view.positionViewAtIndex(index, ListView.Contain)
        const item = isTileRow(index) ? favoriteTiles.tileAt(index) : view.currentItem // under a tile's name, as under a row's
        if (!item) {
            window.launcher.cancelRename()
            return
        }
        renameBox.row = index
        placeRenameBox(item)
        renameBox.alias = window.launcher.renameAlias()
        renameBox.maximumLength = window.launcher.renameMaxLength()
        renameBox.text = window.launcher.renameName()
        renameBox.visible = true
        renameBox.takeFocus()
        renameBox.select(0, window.launcher.renameStem())
    }
    function placeRenameBox(item) {
        // Its text where the name's is (a row says where), the whole width of a
        // tile; up to where the row's name may go, its end or the list's. Under
        // the name, so that it stays in sight (GitHub #335): over a row's folder
        // and a little of the next row; above it where the list ends first.
        const inset = item.nameLeft !== undefined ? item.nameLeft - renameBox.textInset : 4
        const at = item.mapToItem(window.contentItem, inset, 0)
        const list = view.mapToItem(window.contentItem, 0, 0)
        const nameTop = item.nameTop ?? 0 // a panel's row is its name's line
        const nameBottom = item.nameBottom ?? item.height
        const gap = 2
        const below = at.y + nameBottom + gap
        const above = at.y + nameTop - gap - renameBox.height
        if (item.nameRight === undefined) {
            // A tile (AppsGrid / FavoriteTiles) or panel row: give at least 240 px so
            // the user can read and edit the alias comfortably, centered on the tile
            // and clamped inside the view.
            const maxW = Math.max(80, view.width - 24)
            const boxW = Math.round(Math.min(maxW, Math.max(item.width - 8, 240)))
            const tileCenter = item.mapToItem(window.contentItem, item.width / 2, 0).x
            const clampedX = Math.max(list.x + 12, Math.min(list.x + view.width - 12 - boxW, tileCenter - boxW / 2))
            renameBox.x = Math.round(clampedX)
            renameBox.width = boxW
        } else {
            const right = Math.min(item.mapToItem(window.contentItem, item.nameRight, 0).x, list.x + view.width - 12)
            renameBox.x = Math.round(at.x)
            renameBox.width = Math.round(Math.max(right, Math.min(at.x + 240, list.x + view.width - 12)) - at.x)
        }
        renameBox.y = Math.round(below + renameBox.height <= list.y + view.height || above < list.y ? below : above)
    }
    // A refresh (files changed, the favorites) moves rows under a box open on
    // one: the box goes with its row, and away with a row that is gone.
    Connections {
        target: window.launcher.results
        function onRowsInserted() { Qt.callLater(window.followRows) }
        function onRowsRemoved() { Qt.callLater(window.followRows) }
        function onModelReset() { Qt.callLater(window.followRows) }
        function onDataChanged() { Qt.callLater(window.followRows) }
    }
    function rowItemAt(index) { return index < 0 ? null : isTileRow(index) ? favoriteTiles.tileAt(index) : view.itemAtIndex(index) }
    function followRows() {
        if (!renameBox.visible && !hotkeyBox.visible)
            return
        view.forceLayout()
        if (renameBox.visible) {
            const row = window.launcher.renameRow(renameBox.row)
            const item = rowItemAt(row)
            if (item) {
                renameBox.row = row
                placeRenameBox(item)
            } else {
                endRename(false)
            }
        }
        if (hotkeyBox.visible && hotkeyBox.row >= 0) {
            const row = window.launcher.hotkeyRow(hotkeyBox.row)
            const item = rowItemAt(row)
            if (item) {
                hotkeyBox.row = row
                hotkeyBox.placeOn(item)
            } else {
                hotkeyBox.close()
            }
        }
    }
    function endRename(take) {
        if (!renameBox.visible)
            return
        if (take && !window.launcher.finishRename(renameBox.text)) {
            renameBox.takeFocus() // the reason is in the footer; the name stays to be put right
            return
        }
        if (!take)
            window.launcher.cancelRename()
        renameBox.visible = false
        searchBar.field.forceActiveFocus()
    }

    // 设置全局快捷键 (GitHub #678): the box over a row or an app of the home
    // row (RowHotkeyBox); a press or the wheel elsewhere puts it away.
    MouseArea {
        anchors.fill: parent
        z: 899
        enabled: hotkeyBox.visible
        acceptedButtons: Qt.AllButtons
        onPressed: (mouse) => { hotkeyBox.close(); mouse.accepted = false }
        onWheel: (wheel) => { hotkeyBox.close(); wheel.accepted = false }
    }
    RowHotkeyBox {
        id: hotkeyBox
        objectName: "rowHotkeyBox"
        parent: window.contentItem
        dpr: window.dpr
        launcher: window.launcher
        onClosed: searchBar.field.forceActiveFocus()
    }
    function startHotkey(index) {
        if (index < 0 || index >= view.count || !window.launcher.beginHotkey(index))
            return
        view.currentIndex = index
        view.positionViewAtIndex(index, ListView.Contain)
        showHotkeyBox(index, rowItemAt(index))
    }
    function startHomeHotkey(index) {
        if (window.launcher.beginHomeHotkey(index))
            showHotkeyBox(-1, homeTiles.itemAt(index))
    }
    function showHotkeyBox(row, item) {
        if (!item) {
            window.launcher.cancelHotkey()
            return
        }
        endRename(false)
        hotkeyBox.openOn(row, item)
    }

    onPureEmptyChanged: if (!pureEmpty) uiSizeToast.dismiss()

    SeasonalOrnament {
        id: seasonalOrnament
        parent: window.contentItem
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.rightMargin: 4
        z: 50
        maxHeight: window.height < 64 ? 52 : 68
        dpr: window.dpr
    }

    SeasonalPrompt {
        id: seasonalPrompt
        launcher: window.launcher
        anchorWindow: window
    }

    UiSizeToast {
        id: uiSizeToast
        objectName: "launcherUiSizeToast"
        parent: window.contentItem
        anchors.right: parent.right
        anchors.rightMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        z: 800
        dpr: window.dpr
    }

    WindowEdge {
        id: windowEdge
        objectName: "windowEdge"
        fill: Theme.background
        contentHeight: window.panel ? 0 : layout.implicitHeight
        nativeEdge: window.panel ? SystemTheme.nativeWindowBorder : SystemTheme.searchNativeBorder // 搜索框阴影 (GitHub #412): the box's
    }
}
