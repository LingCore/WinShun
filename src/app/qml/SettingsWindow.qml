pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as Controls
import QtQuick.Layouts
import WinShun

// The settings window: categories on the left, the chosen one's options on the
// right. Changes are saved and applied as soon as they are made.
Window {
    id: window

    required property SettingsEditor editor
    required property WindowFrame frame
    required property Updater updater
    required property Backup backup

    // Read by the items, sections and rows here instead of a Screen attached
    // object each: every one of those joins and leaves the QScreen on each move
    // to another monitor, a hitch with thousands (GitHub #111; docs/pitfalls.md).
    readonly property real dpr: Screen.devicePixelRatio

    readonly property var renderers: ["software", "d3d11"]
    readonly property var languages: ["system", "zh", "en", "ru"]
    readonly property var transparencies: ["off", "on"]
    readonly property var dialogBarPlaces: ["auto", "below", "left", "right"]
    // The categories, in the order listed. Each one's place is its index
    // (generalPage …); its id names it where a number would go stale as the
    // order changes (Shortcuts' 去设置, AiSettings, --settings-at: pageIndex).
    // `group`: the first of a group, set a little apart from the one above.
    readonly property var pages: [
        { id: "general", title: qsTr("常规"), glyph: "" }, // Settings
        { id: "keys", title: qsTr("快捷键", "settings page"), glyph: "" }, // Keyboard
        { id: "appearance", title: qsTr("外观"), glyph: "\uE771" }, // Personalize
        { id: "scope", title: qsTr("搜索范围"), glyph: "", group: true }, // Folder
        { id: "results", title: qsTr("结果列表"), glyph: "\uE8FD" }, // BulletedList
        { id: "integration", title: qsTr("系统整合"), glyph: "ph:app-window", group: true }, // the taskbar, file managers, file dialogs
        { id: "favorites", title: qsTr("收藏夹和命令"), glyph: "\uE734" }, // FavoriteStar
        { id: "clipboard", title: qsTr("剪贴板"), glyph: "\uE77F" }, // Paste
        { id: "plugins", title: qsTr("插件"), glyph: "" }, // Puzzle
        { id: "ai", title: qsTr("AI 助手"), glyph: "" }, // Robot
        { id: "guide", title: qsTr("功能一览"), glyph: "ph:lightbulb", group: true }, // what Win顺 does and how (GuidePage)
        { id: "health", title: qsTr("运行状况"), glyph: "\uE9D9" }, // Diagnostic: pulse
        { id: "gleaning", title: Gleaning.title, gleaning: true } // the author's works, set apart at the bottom of the list
    ]
    // Other names of each page, for the search; ";" between them. A word
    // here brings up the whole page, so never one of its options' words.
    readonly property var pageKeywords: [
        qsTr("通用;基本;关于;其他;更多;高级;general;advanced;about"),
        qsTr("热键;唤出;呼出;打开方式;hotkey;keyboard"),
        qsTr("皮肤;颜色;界面;appearance"),
        qsTr("搜索位置;磁盘;scope"),
        qsTr("搜索结果;结果;列表;results"),
        qsTr("集成;系统;integration"),
        qsTr("快捷访问;常去;quick access"),
        qsTr("剪切板;粘贴板;复制;粘贴;clipboard"),
        qsTr("扩展;脚本;PowerShell;Python;内置功能;模块;网页搜索;搜索引擎;网址;web;plugin;extension;module"),
        qsTr("MCP;人工智能;大模型;Claude;Cursor;ai"),
        qsTr("帮助;怎么用;使用说明;教程;上手;help;guide;tutorial"),
        qsTr("资源;性能;走势;图表;进程;health;performance"),
        ""
    ]
    // The tabs of the pages too long for one screen, each a few sections
    // (SettingsSection.tab); [] for a page without tabs.
    readonly property var pageTabs: [
        [],
        [qsTr("打开 Win顺", "settings tab"), qsTr("按键一览"), qsTr("搜索语法")],
        [],
        [qsTr("文件夹"), qsTr("名称和类型"), qsTr("磁盘"), qsTr("网络与 WSL"), qsTr("文件内容"), qsTr("应用", "settings tab")],
        [qsTr("排序"), qsTr("显示与预览"), qsTr("操作习惯"), qsTr("类型与筛选")],
        [qsTr("任务栏"), qsTr("文件管理器"), qsTr("文件夹菜单"), qsTr("对话框")],
        [],
        [qsTr("记录"), qsTr("快捷键", "settings tab"), qsTr("保留")],
        window.editor.plugins.developerMode ? [qsTr("已安装"), qsTr("插件库"), qsTr("开发者")] : [qsTr("已安装"), qsTr("插件库")], // 开发者: in developer mode only
        window.editor.mcp ? [qsTr("权限"), qsTr("连接客户端"), qsTr("隐私与记录")] : [], // the others: nothing while off
        [],
        [],
        []
    ]
    readonly property int keysListTab: 1 // 快捷键 › 按键一览
    readonly property int keysSyntaxTab: 2 // 快捷键 › 搜索语法 (GitHub #516): made as 按键一览's sections, after them
    // What opens the search box and the clipboard now, "" for nothing set (按键一览, 功能一览).
    readonly property string openKeys: [editor.doubleCtrl && editor.doubleTapAction === "launcher" ? qsTr("双击 %1").arg(tapKey) : "", editor.hotkey, editor.taskbarWinS ? "Win+S" : ""].filter(keys => keys.length > 0).join(" / ")
    readonly property string clipboardOpenKeys: [editor.doubleCtrl && editor.doubleTapAction === "clipboard" ? qsTr("双击 %1").arg(tapKey) : "", editor.clipboardTapInForce ? qsTr("双击 %1").arg(editor.clipboardTapInForce) : "", editor.clipboardWinV ? "Win+V" : "", editor.clipboardHotkey].filter(keys => keys.length > 0).join(" / ")
    // 按键一览: every shortcut of the search box and the clipboard (Shortcuts),
    // in sections [{title, note, rows: [{keys, text, setting}]}].
    // Skipped until the Keys page or search needs it, avoiding ~150 JS object
    // allocations on Settings open and on every unrelated editor.changed().
    readonly property var shortcutSections: {
        if (!keysSlot.item && !shortcutsWanted)
            return []
        const context = {
            all: true,
            openKeys: window.openKeys,
            clipboardHotkey: window.clipboardOpenKeys,
            folderMenuHotkey: window.editor.folderMenuHotkey,
            panelHotkey: window.editor.panelHotkey,
            settingsHotkey: window.editor.settingsHotkey,
            dropPieHotkey: window.editor.dropPie ? window.editor.dropPieHotkey : "",
            pastePlainHotkey: window.editor.pastePlainHotkey,
            previewKey: window.editor.previewHotkey,
            openKey: window.editor.openHotkey,
            historyModifier: !window.editor.recordHistory || window.editor.queryHistoryKeys === "off" ? "" : window.editor.queryHistoryKeys === "alt" ? "Alt" : "Ctrl",
            numberModifier: window.editor.numberKeys === "alt" ? "Alt" : window.editor.numberKeys === "ctrl" ? "Ctrl" : "",
            holdKey: window.editor.clipboardHotkey,
            captureKeys: window.editor.screenshotHotkeys.join(" / "),
            spacePreviewKey: window.editor.spacePreview ? qsTr("空格") : "",
            folderTyping: true,
            intoField: false,
            plainByDefault: window.editor.clipboardPlainByDefault,
            clipKeys: window.editor.clipboardKeys
        }
        const sections = []
        for (const where of ["global", "launcher", "clipboard"]) {
            const clipboard = where === "clipboard"
            if (clipboard)
                context.numberModifier = window.editor.clipboardNumberKeys === "alt" ? "Alt" : window.editor.clipboardNumberKeys === "ctrl" ? "Ctrl" : ""
            for (const entry of Shortcuts.entries(where, context, false)) {
                const title = where === "global" ? qsTr("打开 Win顺")
                              : clipboard ? qsTr("剪贴板 · %1").arg(entry.group) : qsTr("搜索框 · %1").arg(entry.group)
                let section = sections.find(candidate => candidate.title === title)
                if (!section) {
                    section = { title: title, rows: [] }
                    sections.push(section)
                }
                section.rows.push(entry)
            }
            if (where === "global") {
                const rows = window.editor.clipboardEntryHotkeys
                    .filter(row => row.hotkey.length > 0)
                    .map(row => ({ keys: row.hotkey, text: qsTr("粘贴“%1”").arg(row.title),
                                   setting: { page: "clipboard", tab: 1, part: "clipEntryHotkeysSection" } }))
                if (rows.length > 0)
                    sections.push({ title: qsTr("剪贴板 · 单条内容"), rows: rows })
            }
        }
        sections[0].note = qsTr("所有快捷键都在这里；带“去设置”的可以自己改。")
        // 搜索语法: what can be typed, each example as the keys are shown (SearchSyntax).
        const typed = window.editor.fileTypes.find(type => (type.keyword ?? "").length > 0)
        const syntax = SearchSyntax.groups({ typeKeyword: typed?.keyword ?? "", typeName: typed?.name ?? "" })
        for (const group of syntax)
            sections.push({ title: qsTr("搜索语法 · %1").arg(group.title), tab: keysSyntaxTab,
                            rows: group.rows.map(row => ({ keys: row.example, text: row.text })) })
        sections[sections.length - syntax.length].note =
            qsTr("搜索框、搜索面板和快捷筛选里都能这样写，几种条件可以写在一起，比如 %1。搜索框底栏的 ⓘ 里也有这张表，点一下例子就加到搜索框里。")
                .arg(qsTr("报告 ext:docx dm:7d", "search syntax example"))
        return sections
    }
    // A page by its id ("scope") or its place; -1: no such page.
    function pageIndex(which): int {
        if (typeof which === "number")
            return Number.isInteger(which) && which >= 0 && which < pages.length ? which : -1
        return pages.findIndex(page => page.id === which)
    }
    readonly property int generalPage: pageIndex("general") // 常规: updates, starting with Windows, backups, diagnostics; where the updates are
    readonly property int keysPage: pageIndex("keys") // 快捷键: opening Win顺, 按键一览
    readonly property int appearancePage: pageIndex("appearance")
    readonly property int scopePage: pageIndex("scope") // 搜索范围, file contents too
    readonly property int resultsPage: pageIndex("results") // 结果列表, the usage history too
    readonly property int integrationPage: pageIndex("integration") // 系统整合: the taskbar, file managers, folder menu, file dialogs
    readonly property int favoritesPage: pageIndex("favorites") // 收藏夹 (FavoritesSection)
    readonly property int clipboardPage: pageIndex("clipboard")
    readonly property int pluginsPage: pageIndex("plugins") // 插件: 已安装 (PluginsSection), 插件库 (PluginGallerySection), 开发者 (PluginDevSection)
    readonly property int aiPage: pageIndex("ai") // AI 助手: the MCP server and the command line (AiAccessSection, AiCommandLineSection, AiClientsSection, AiPrivacySection)
    readonly property int guidePage: pageIndex("guide") // 功能一览 (GuidePage)
    readonly property int healthPage: pageIndex("health") // 运行状况 (HealthPage)
    readonly property int gleaningPage: pageIndex("gleaning")
    readonly property int advancedPage: generalPage // compatibility for preview clients: where the updates are
    readonly property int webPage: pluginsPage // compatibility for preview clients
    function keyName(key) { return key === "alt" ? "Alt" : key === "shift" ? "Shift" : "Ctrl" }
    readonly property string tapKey: keyName(editor.doubleTapKey) // the key tapped twice to open Win顺
    // Every key double tapped, the clipboard's own too: what the pauses are for.
    readonly property bool anyDoubleTap: editor.doubleCtrl || editor.clipboardTapInForce.length > 0
    readonly property string tapKeys: [editor.doubleCtrl ? tapKey : "", editor.clipboardTapInForce].filter(key => key.length > 0).join(" / ")
    property int webEditing: -2
    property Item webReturnFocus: null
    function editWebShortcut(index, button) {
        webReturnFocus = button
        webEditing = index
    }
    function closeWebForm() {
        webEditing = -2
        const parts = pageItem(pluginsPage)?.parts
        const card = currentTab === 1
            ? parts?.pluginGallerySection?.cardOf("winshun.web")
            : parts?.pluginsSection?.cardOf("winshun.web") // the form opens from either 插件 tab
        const button = webReturnFocus || card?.webOptions?.addButton
        if (button && button.visible)
            button.forceActiveFocus()
        webReturnFocus = null
    }
    Connections {
        target: window.editor.plugins
        function onWebSettingsRequested() { window.showWebPage() }
    }
    property int currentPage: 0
    // A category chosen in the list whose page is not made yet: the list
    // shows the choice at once, the page follows a frame later (navigate). -1: none.
    property int navPending: -1
    readonly property int navPage: navPending >= 0 ? navPending : currentPage
    property int navHovered: -1 // the category under the pointer (hoverNav)
    property int currentTab: 0
    property var lastTabs: [] // by page: the tab it was left on, to come back to
    // A tab gone from the page on show (its switch turned off): the last one left.
    onPageTabsChanged: {
        const clamped = Math.min(currentTab, Math.max(0, (pageTabs[currentPage]?.length ?? 0) - 1))
        if (clamped !== currentTab) {
            currentTab = clamped
            if (!navHistory.restoring && navHistory.count > 0 && !searching)
                navHistory.replaceCurrent(pages[currentPage].id, currentTab, activePluginDetailId(), "", currentScrollY())
        }
    }
    // On the 拾穗计划 page the whole window, sidebar included, is a warm scene.
    // Not while searching: the results are on the usual page.
    readonly property bool warm: currentPage === gleaningPage && !searching
    readonly property bool searching: settingsSearch.active
    readonly property bool modalOpen: updateDialog.open || readmeDialog.open || notesDialog.open
                                      || pluginDialog.open || donateDialog.open || newWorkDialog.open || webDialog.active
    readonly property bool pluginDetailActive: !searching && currentPage === pluginsPage
                                               && ((currentTab === 0 && (pluginsSlot.item?.parts.pluginsSection.detailOpen ?? false))
                                                   || (currentTab === 1 && (pluginsSlot.item?.parts.pluginGallerySection.detailOpen ?? false)))
    readonly property bool canNavigateBack: navHistory.canBack || searching
    readonly property bool canNavigateForward: navHistory.canForward
    readonly property string backTargetLabel: searching ? placeLabel(navHistory.currentEntry)
                                                        : placeLabel(navHistory.backEntry)
    readonly property string forwardTargetLabel: placeLabel(navHistory.forwardEntry)
    property var beforeSearch: null // {page, tab, y}: where the search started, to go back to when the box is cleared
    property bool leavingSearch: false // for another page: no going back
    property bool programmaticSearch: false // showSetting's internal lookup: not a user search history step
    property bool scrollToBottomAfterFrame: false // upward edge-overscroll into a freshly loaded page

    width: 920
    height: 720
    minimumWidth: 760
    minimumHeight: 420
    // Mica follows activation; liquid Acrylic keeps its background when inactive.
    // Use transparent rather than a translucent clear colour (Qt clears it
    // unpremultiplied, which makes a light colour appear white).
    // Opened to be put in front (App::showSettings): drawn as an active window
    // from its first frame, not one frame as an inactive one and then changed.
    // Until it is active, or for a second should it never be (another window kept the front).
    property bool arriving: false
    Timer { interval: 1000; running: window.arriving; onTriggered: window.arriving = false }
    color: Theme.backdrop && SystemTheme.materials && (window.active || window.arriving || SystemTheme.uiStyle === "liquid") ? "transparent" : Theme.page
    title: qsTr("设置") // shown as "设置 - Win顺"
    flags: Qt.Window | Qt.FramelessWindowHint // the title bar is ours (see WindowFrame)

    // Forcing it onto contentItem would hand it straight back to the item
    // inside that has it (a hotkey recorder would go on recording).
    function clearFocus() {
        if (window.activeFocusItem && window.activeFocusItem !== window.contentItem)
            window.activeFocusItem.focus = false
    }

    // The taskbar button is pinned, Windows' search hidden, a file manager
    // installed, outside Win顺: looked at again when the user comes back
    // (SettingsEditor::windowActivated; on opening, after the first frame).
    onActiveChanged: {
        if (!active)
            return
        arriving = false
        editor.windowActivated()
    }

    // Closed (the title bar, Alt+F4, the taskbar): hidden and kept, not
    // destroyed; App::showSettings shows the same window again, at once.
    onClosing: (close) => {
        close.accepted = false
        window.hide()
    }

    function closePopups() {
        // Dropped menus and hover tips live on the content item (DropMenu, HoverTip).
        for (const child of contentItem.children) {
            if (child.open === true && child.entries !== undefined && child.anchor !== undefined)
                child.open = false
            else if (child.shown === true && child.shownText !== undefined)
                child.shown = false
        }
    }

    // Hidden: back as a window made anew would be, nothing left running or
    // half done (the hotkey recorders above all: one recording keeps the
    // global hotkeys suspended).
    function resetForReopen() {
        clearFocus()
        refreshedSinceOpen = false
        fillTimer.stop()
        editor.hurryIncubation(window, false)
        navPrefetch.stop()
        navPending = -1
        navHovered = -1
        pointedPage = -1
        edgeGate.cancel()
        navHistory.clear()
        // Each page made so far its own (its recorders stopped, its fields cleared, …).
        for (let i = 0; i < pageSlots.length; ++i)
            pageSlots[i].item?.resetForReopen()
        editor.plugins.recordingHotkey = false
        updateDialog.close()
        readmeDialog.close()
        notesDialog.close()
        if (pluginDialog.open)
            pluginDialog.reject()
        donateDialog.close()
        donateWays.close()
        donateDialog.release() // their cards: made again when next pointed at
        donateWays.release()
        newWorkWait.stop()
        newWorkDialog.close()
        webEditing = -2
        webReturnFocus = null
        closePopups()
        uiSizeToast.dismiss()
        editor.plugins.gallery.filter = ""
        editor.plugins.gallery.updatesOnly = false
        editor.forgetMessages()

        leavingSearch = true
        searchBox.clear()
        leavingSearch = false
        programmaticSearch = false
        beforeSearch = null
        settingsSearch.current = null
        activatePending = false
        // To the first page as showPage would go, but without making it now:
        // it is made when the window is shown again (onVisibleChanged), unless
        // that opening goes elsewhere.
        currentPage = 0
        currentTab = 0
        recentPages = [0]
        dropWait.stop()
        settingsSearch.forgetAll()
        flick.stopScrolling()
        flick.contentY = 0
        lastTabs = []
        heldTimer.stop()
        heldItem = null
        revealAfterFrame = ""
        scrollAfterFrame = null
        scrollToBottomAfterFrame = false
        oldLook.drop()
        pluginGridY = 0
        galleryGridY = 0
        navFlick.contentY = 0
        gleaningView.contentY = 0
    }

    // App::showSettings, after the first frame of each opening: what may have
    // changed while the window was hidden, read again.
    property bool refreshedSinceOpen: false // this opening's first frame is on the screen
    function refreshAfterOpen() {
        refreshedSinceOpen = true
        for (let i = 0; i < pageSlots.length; ++i)
            pageSlots[i].item?.opened()
        // Pages are built strictly on demand (hover prefetch, edge overscroll,
        // click, a search's results), never eagerly in the background on every
        // open: keeps opening Settings lean (~20-40 MB instead of 220-280 MB
        // for all ten pages).
    }

    // ---- The pages, made when needed (PageSlot) -----------------------------
    // Opening makes only the page shown (onVisibleChanged). Whatever needs a
    // page not made yet makes it at once: going to it (showPage), one of its
    // parts (part). The search makes only the pages whose results come into
    // view (lookUp, moreResults). The last pagesKept pages gone to stay; the
    // others are put away soon after they are left (dropPages).
    readonly property list<PageSlot> pageSlots: [generalSlot, keysSlot, appearanceSlot, scopeSlot, resultsSlot, integrationSlot,
        favoritesSlot, clipboardSlot, pluginsSlot, aiSlot, guideSlot, healthSlot] // in the order of `pages`
    // 按键一览's sections made so far (its Repeater's model, one element each).
    ListModel { id: shortcutModel }
    function makeShortcuts(count: int): void {
        const wanted = Math.min(count, shortcutSections.length)
        while (shortcutModel.count < wanted)
            shortcutModel.append({ made: true })
    }
    onShortcutSectionsChanged: {
        if (shortcutModel.count > shortcutSections.length)
            shortcutModel.remove(shortcutSections.length, shortcutModel.count - shortcutSections.length)
        else if (shortcutsWanted)
            makeShortcuts(shortcutSections.length)
    }
    // 按键一览 shown, or some of the search's results in it: its sections made.
    property bool shortcutsWanted: false
    onShortcutsWantedChanged: if (shortcutsWanted) makeShortcuts(shortcutSections.length)
    onCurrentPageChanged: {
        if (currentPage === keysPage && currentTab >= keysListTab)
            shortcutsWanted = true
        recentPages = [currentPage, ...recentPages.filter(index => index !== currentPage)].slice(0, pagesKept)
        dropWait.restart()
        if (leftPagesIdle)
            leftPages.restart() // half a minute from the last move
    }
    onCurrentTabChanged: {
        if (currentPage === keysPage && currentTab >= keysListTab)
            shortcutsWanted = true
        if (leftPagesIdle)
            leftPages.restart()
    }

    // The pages put away, each ~10 to 25 MB. Every page looked at stayed for
    // half a minute after the last move, and all of them while the search was
    // on: ~120 MB more (GitHub #807). Going back to one of the last few finds
    // it there; one further back is made again (40 to 150 ms, most of it
    // while the pointer rests on its category: hoverNav).
    property int pagesKept: 3 // the previews keep them all
    property var recentPages: [0] // the pages gone to, the last first, pagesKept at most
    property int pointedPage: -1 // the last one made ahead (hoverNav, edgeGate)
    property bool pagesDropped: false // some were put away since their memory was last given back
    function keepsPage(index: int): bool {
        return index === currentPage || index === navHovered || index === navPending || index === pointedPage
               || pagesKept >= pageSlots.length || recentPages.indexOf(index) >= 0 || beforeSearch?.page === index
               || (searching && settingsSearch.counts[index] > 0 && page.y + pageSlots[index].y < resultsEnd
                   && (settingsSearch.waiting < 0 || index < settingsSearch.waiting)) // results on show, or nearly
               || settingsSearch.wanted(index, searchBox.query, resultsInView)
               || settingsSearch.current?.section?.page === index // what Enter goes to, wherever it is
    }
    function putAway(index: int): void {
        if (settingsSearch.knows(index))
            readPage(index) // as its options are now
        leavePage(index)
    }
    function leavePage(index: int): void {
        pageSlots[index].unload()
        if (index === keysPage) { // 按键一览's sections went with it: made again as on a first opening
            shortcutsWanted = false
            shortcutModel.clear()
        }
        pagesDropped = true
    }
    // One page per turn of the event loop.
    function dropPages(): void {
        if (!visible || modalOpen || editor.recordingHotkey)
            return
        for (let i = pageSlots.length - 1; i >= 0; --i) {
            if (pageSlots[i].item !== null && !keepsPage(i)) {
                putAway(i)
                Qt.callLater(window.dropPages)
                return
            }
        }
        // Their memory back now, not when the window is next left; the
        // JavaScript side by the App, once the objects are gone (a deleteLater).
        if (pagesDropped) {
            pagesDropped = false
            editor.pagesPutAway()
        }
    }
    Timer { // not in the frame that shows the next page, nor between two letters typed
        id: dropWait
        interval: window.searching ? 1000 : 400
        onTriggered: window.dropPages()
    }
    // Open and left alone for a while, even while focused: only the page on
    // show stays, and what the search knew of the others is read anew next
    // time. Never during search, modals, or hotkey recording.
    property int leftPagesMs: 30000
    readonly property bool leftPagesIdle: visible && !searching && !fillFast && navPending < 0 && !modalOpen
                                          && !editor.recordingHotkey
    onLeftPagesIdleChanged: leftPagesIdle ? leftPages.restart() : leftPages.stop()
    Timer {
        id: leftPages
        interval: window.leftPagesMs
        onTriggered: window.trimUnusedPagesNow()
    }
    function trimUnusedPagesNow(): void { // also 〔现在就归还〕 on 运行状况 (App::giveMemoryBack)
        if (!leftPagesIdle)
            return
        leftPages.stop()
        recentPages = [currentPage]
        pointedPage = -1
        if (!searchBox.editing) // else it would all be read again at once
            settingsSearch.forgetAll()
        dropPages()
    }

    // The page if it has been made; null if not (or no such page).
    function pageItem(index: int): Item {
        return index >= 0 && index < pageSlots.length ? pageSlots[index].item : null
    }
    // The page, made now if it is not yet; null for 拾穗计划 (GleaningPage), no slot.
    function loadPage(index: int): Item {
        return index >= 0 && index < pageSlots.length ? pageSlots[index].load() : null
    }
    // Every page made, for the previews and probes.
    function loadAllPages() {
        for (let i = 0; i < pageSlots.length; ++i)
            makeNow(i)
        shortcutsWanted = true
    }
    // A row or section of a page (its index or id) by name (SettingsPage.parts), its page made if need be.
    function part(which, name) {
        const index = pageIndex(which)
        const made = loadPage(index)
        const found = made ? made.parts[name] : undefined
        if (!found)
            console.warn("settings: no part", name, "on page", index)
        return found ?? null
    }

    // ---- The pages and the search (SettingsSearch) --------------------------
    // The search knows every page's options without the pages: once the box
    // takes the keyboard each is made in the background, read, and put away
    // unless it is to stay (fillStep; a page per turn when something typed
    // waits for it, fillNow). Then what is typed is looked up at once, and
    // only the pages with the results in view are made before they are shown
    // (lookUp); those further down as the results are scrolled (moreResults).
    readonly property bool searchReady: settingsSearch.known === pageSlots.length
    // As many results as the page column can show at least (a row is some 65 high).
    readonly property int resultsInView: Math.ceil(flick.height / 56)
    // How far down the results' pages are made, and kept: a view below the one on show.
    readonly property real resultsEnd: flick.contentY + 2 * flick.height
    onResultsEndChanged: Qt.callLater(window.moreResults)
    // What is searched for: the box's, once its first results can be shown.
    // Until then what was on show stays (no 没有找到 meanwhile).
    property string appliedQuery: ""

    // What the page's rows can be found by, read from it (SettingRow.words).
    // 按键一览's are not made with their page: theirs from what they show.
    function readPage(index: int): void {
        const shortcuts = []
        if (index === keysPage && !keysSlot.whole) {
            const page = [pages[index].title].concat(pageKeywords[index].split(";"))
            for (const section of shortcutSections) {
                for (const row of section.rows)
                    shortcuts.push({ title: row.text, keywords: [row.keys], values: [row.keys],
                                     options: [qsTr("去设置")], context: page.concat(section.title) })
            }
        }
        settingsSearch.learn(index, pageItem(index), shortcuts)
    }
    function readAndLeave(index: int): void {
        readPage(index)
        if (pageItem(index) !== null && !keepsPage(index))
            leavePage(index)
    }
    // The next page to read, -1 for none: first one being made already.
    function nextToRead(): int {
        let next = -1
        for (let i = pageSlots.length - 1; i >= 0; --i) { // a list property: no Array.prototype.find
            if (!settingsSearch.knows(i) && (next < 0 || pageSlots[next].incubator === null || pageSlots[i].incubator !== null))
                next = i
        }
        return next
    }
    // The box has the keyboard: the reading as fast as it goes in the background
    // (the next page as soon as one is read).
    readonly property bool fillFast: !searchReady && (searchBox.editing || searchBox.query.length > 0)
    onFillFastChanged: {
        if (fillFast && visible) {
            fillInBackground()
            Qt.callLater(window.fillStep)
        }
    }
    // The pages not read yet, one after another in the background (fillTimer;
    // it stops once all are, or the window is hidden).
    function fillInBackground(): void {
        if (visible && !searchReady)
            fillTimer.start()
    }
    Timer {
        id: fillTimer
        interval: 16
        repeat: true
        onTriggered: window.fillStep()
    }
    // One page at a time, made in the background 8 ms at a time whenever the
    // event loop is idle (PageSlot.prefetch: the engine's incubation, hurried:
    // SettingsEditor.hurryIncubation), frames and input in between, not 40 to
    // 150 ms at once; the next as soon as one is made (pageMade). None started
    // while the page is being scrolled.
    function fillStep(): void {
        if (!visible || searchReady) {
            fillTimer.stop()
            return
        }
        if (fillWaited) // fillNow's
            return
        const next = nextToRead()
        if (pageItem(next) !== null) {
            readAndLeave(next)
            Qt.callLater(window.fillStep)
            return
        }
        for (let i = 0; i < pageSlots.length; ++i) {
            if (pageSlots[i].incubator !== null)
                return
        }
        if (!flick.moving && !flick.flicking && !wheelScroll.running) {
            pageSlots[next].prefetch()
            editor.hurryIncubation(window, true) // stops by itself once the page is made
        }
    }
    // Something typed waits for searchReady: the rest made and read now, a page
    // per turn of the event loop, keys and frames in between; sooner than the
    // background's few ms per frame.
    readonly property bool fillWaited: !searchReady && searchBox.query.length > 0
    onFillWaitedChanged: if (fillWaited && visible) Qt.callLater(window.fillNow)
    function fillNow(): void {
        if (!fillWaited || !visible)
            return
        const next = nextToRead()
        loadPage(next)
        readAndLeave(next)
        Qt.callLater(window.fillNow)
    }
    onSearchReadyChanged: {
        if (!searchReady)
            return
        fillTimer.stop()
        dropWait.restart() // and gives back what those read held
        lookUp()
    }
    Connections { // a page is made: whatever waits for it goes on
        target: settingsContext
        function onPageMade(index) { Qt.callLater(window.pageMade) }
    }
    function pageMade(): void {
        if (!visible)
            return
        if (fillTimer.running && !fillWaited)
            fillStep()
        lookUp()
        moreResults()
    }
    // The next page of the search's: in the background, or at once.
    function makeForSearch(index: int): void {
        if (index === keysPage)
            shortcutsWanted = true
        if (pageItem(index) === null) {
            pageSlots[index].prefetch()
            editor.hurryIncubation(window, true)
        } else {
            makeShortcuts(shortcutSections.length) // all that was missing
            Qt.callLater(window.pageMade)
        }
    }
    function makeNow(index: int): bool {
        if (index === keysPage)
            shortcutsWanted = true
        const made = loadPage(index)
        makeShortcuts(shortcutSections.length)
        return made !== null
    }
    // What is typed, looked up: shown once the pages of its first results, and
    // of the best one, are there; each made, this is called again (pageMade).
    function lookUp(): void {
        const query = searchBox.query
        if (query.length === 0) {
            appliedQuery = ""
            return
        }
        if (!searchReady || query === appliedQuery)
            return
        if (!searching) { // the pages there may have changed since they were read
            for (let i = 0; i < pageSlots.length; ++i) {
                if (pageItem(i) !== null)
                    readPage(i)
            }
        }
        const next = settingsSearch.toMake(query, resultsInView)
        if (next >= 0)
            makeForSearch(next)
        else
            appliedQuery = query
        dropWait.restart()
    }
    // The same, done when this returns (showSetting, restorePlace).
    function lookUpNow(): void {
        for (let next = nextToRead(); next >= 0; next = nextToRead()) {
            loadPage(next)
            readAndLeave(next)
        }
        for (;;) {
            const next = settingsSearch.toMake(searchBox.query, resultsInView)
            if (next < 0 || !makeNow(next))
                break
        }
        appliedQuery = searchBox.query
    }
    // The results' next page, once the end of those made comes near.
    function moreResults(): void {
        const next = settingsSearch.waiting
        if (searching && next >= 0 && appliedQuery === searchBox.query && pageSlots[next].incubator === null
                && flick.contentHeight < resultsEnd)
            makeForSearch(next)
    }
    // Enter pressed before the results are there: done once they are.
    property bool activatePending: false

    // Settings::fileManager's names, as the user knows them.
    function fileManagerName(name: string): string {
        switch (name) {
        case "totalcmd": return "Total Commander"
        case "dopus": return "Directory Opus"
        case "xyplorer": return "XYplorer"
        case "pulse": return "Pulse"
        case "onecommander": return "OneCommander"
        case "arke": return "Arke"
        case "rustyfiles": return "Rustyfiles"
        case "custom": return qsTr("其他（自定义）")
        default: return qsTr("资源管理器")
        }
    }

    // ---- Navigation history & edge overscroll -------------------------------
    SettingsHistory {
        id: navHistory
        objectName: "settingsHistory"
    }

    EdgeScrollGate {
        id: edgeGate
        objectName: "settingsEdgeScrollGate"
        sensitivity: window.editor.settingsEdgeScroll
        enabled: window.visible && window.editor.settingsEdgeScroll !== "off" && !window.searching && !window.modalOpen
                 && !window.editor.recordingHotkey && !window.pluginDetailActive
        canPrevious: window.adjacentView(-1) !== null
        canNext: window.adjacentView(1) !== null
        onArmedDirectionChanged: (dir) => {
            if (dir === 0)
                return
            const target = window.adjacentView(dir)
            if (target && target.page !== window.currentPage && target.page < window.pageSlots.length) {
                window.pointedPage = target.page
                window.pageSlots[target.page].prefetch()
            }
        }
        onTriggered: (dir) => window.stepAdjacentView(dir)
    }
    // Subtle elastic pull on the scrolled content while pushing past a boundary;
    // strictly 0 at rest so ScrollPixelAlignment keeps resting text razor-sharp.
    readonly property real edgePullY: edgeGate.direction !== 0
                                      ? -edgeGate.direction * Theme.snap(7 * (1 - Math.pow(1 - edgeGate.progress, 2)), window.dpr)
                                      : 0

    Connections {
        target: window.frame
        function onNavigateBack() { window.navigateBack() }
        function onNavigateForward() { window.navigateForward() }
    }
    Component.onCompleted: window.frame.browserNavigation = true

    function currentScrollY() {
        return currentPage === gleaningPage && !searching ? gleaningView.contentY : flick.contentY
    }

    function activePluginDetailId() {
        if (searching || currentPage !== pluginsPage)
            return ""
        if (currentTab === 0) {
            const section = pageItem(pluginsPage)?.parts.pluginsSection
            return section && section.detailOpen && section.expandedIds.length > 0 ? section.expandedIds[0] : ""
        }
        if (currentTab === 1) {
            const section = pageItem(pluginsPage)?.parts.pluginGallerySection
            return section && section.detailOpen ? section.detailPluginId : ""
        }
        return ""
    }

    function recordPlace(scrollY) {
        if (navHistory.restoring)
            return
        const pid = pages[currentPage]?.id ?? "general"
        const y = scrollY !== undefined ? scrollY : currentScrollY()
        if (!visible)
            navHistory.reset(pid, currentTab, activePluginDetailId(), "", y)
        else
            navHistory.push(pid, currentTab, activePluginDetailId(), "", y)
    }

    function placeLabel(entry) {
        if (!entry)
            return ""
        const q = entry.query ?? ""
        if (q.length > 0)
            return qsTr("搜索“%1”").arg(q.replace(/\s+/g, " ").trim())
        const index = pageIndex(entry.pageId ?? "")
        if (index < 0)
            return ""
        const title = pages[index].title
        const pid = entry.pluginId ?? ""
        if (index === pluginsPage && ((entry.tab ?? 0) === 0 || (entry.tab ?? 0) === 1) && pid.length > 0)
            return title + " › " + editor.plugins.pluginName(pid)
        const tabs = pageTabs[index] ?? []
        const tabIdx = entry.tab ?? 0
        if (tabs.length > 0 && tabIdx >= 0 && tabIdx < tabs.length)
            return title + " › " + tabs[tabIdx]
        return title
    }

    function placeIcon(entry) {
        if (!entry)
            return { iconName: "", glyph: "" }
        if ((entry.query ?? "").length > 0)
            return { iconName: "magnifying-glass", glyph: "" }
        const index = pageIndex(entry.pageId ?? "")
        if (index < 0)
            return { iconName: "", glyph: "" }
        if (pages[index].gleaning === true)
            return { iconName: "sparkle", glyph: "" }
        return { iconName: "", glyph: pages[index].glyph ?? "" }
    }

    function backMenuEntries() {
        const list = navHistory.backEntries
        if (searching && navHistory.count > 0)
            return [navHistory.currentEntry].concat(list)
        return list
    }

    function openHistoryMenu(anchorButton, rawEntries) {
        if (!rawEntries || rawEntries.length === 0)
            return
        if (historyMenu.open && historyMenu.anchor === anchorButton) {
            historyMenu.open = false
            return
        }
        const items = []
        const indices = []
        for (const entry of rawEntries) {
            const icon = placeIcon(entry)
            items.push({ text: placeLabel(entry), iconName: icon.iconName, glyph: icon.glyph })
            indices.push(entry.historyIndex)
        }
        historyMenu.anchor = anchorButton
        historyMenu.entries = items
        historyMenu.historyIndices = indices
        historyMenu.open = true
    }

    function restorePlace(entry) {
        if (!entry || (!entry.pageId && !entry.query))
            return
        clearFocus()
        closePopups()
        navPrefetch.stop()
        navPending = -1
        edgeGate.cancel()
        scrollAfterFrame = null
        scrollToBottomAfterFrame = false
        navHistory.setRestoring(true)
        try {
            const targetQuery = entry.query ?? ""
            if (targetQuery.length > 0) {
                const originIndex = pageIndex(entry.pageId ?? "")
                beforeSearch = originIndex >= 0
                    ? { page: originIndex, tab: entry.tab ?? 0, y: 0 }
                    : null
                searchBox.setText(targetQuery)
                lookUpNow()
                layoutNow()
                while (settingsSearch.waiting >= 0 && flick.contentHeight - flick.height < (entry.scrollY ?? 0)
                        && makeNow(settingsSearch.waiting))
                    layoutNow()
                flick.stopScrolling()
                const maxY = Math.max(0, flick.contentHeight - flick.height)
                flick.contentY = Math.max(0, Math.min(maxY, entry.scrollY ?? 0))
                edgeGate.noteSwitched(0)
                return
            }
            if (searching) {
                leavingSearch = true
                searchBox.clear()
                leavingSearch = false
            }
            beforeSearch = null
            const index = pageIndex(entry.pageId)
            if (index < 0)
                return
            if (index !== gleaningPage)
                loadPage(index)
            lastTabs[currentPage] = currentTab
            currentPage = index
            const maxTab = Math.max(0, (pageTabs[index]?.length ?? 0) - 1)
            currentTab = Math.max(0, Math.min(entry.tab ?? 0, maxTab))
            if (index === pluginsPage && currentTab === 0) {
                const section = pageItem(pluginsPage)?.parts.pluginsSection
                if (section) {
                    const targetPlugin = entry.pluginId ?? ""
                    if (targetPlugin.length > 0 && window.editor.plugins.hasPlugin(targetPlugin))
                        section.open(targetPlugin)
                    else
                        section.expandedIds = []
                }
            } else if (index === pluginsPage && currentTab === 1) {
                const section = pageItem(pluginsPage)?.parts.pluginGallerySection
                if (section) {
                    const targetPlugin = entry.pluginId ?? ""
                    if (targetPlugin.length > 0 && window.editor.plugins.hasPlugin(targetPlugin))
                        section.open(targetPlugin)
                    else
                        section.closeDetail()
                }
            }
            if (index === gleaningPage) {
                gleaningView.cancelFlick()
                const maxGY = Math.max(0, gleaningView.contentHeight - gleaningView.height)
                gleaningView.contentY = Math.max(0, Math.min(maxGY, entry.scrollY ?? 0))
            } else {
                flick.stopScrolling()
                layoutNow()
                const maxY = Math.max(0, flick.contentHeight - flick.height)
                flick.contentY = Math.max(0, Math.min(maxY, entry.scrollY ?? 0))
            }
            const item = navItemAt(currentPage)
            if (item)
                revealNavItem(item)
            edgeGate.noteSwitched(0)
        } finally {
            navHistory.setRestoring(false)
        }
    }

    function navigateBack() {
        if (modalOpen || editor.recordingHotkey)
            return
        if (searching) {
            const activeQuery = searchBox.query
            const searchY = flick.contentY
            const originPage = beforeSearch ? beforeSearch.page : currentPage
            const originTab = beforeSearch ? beforeSearch.tab : currentTab
            if (beforeSearch)
                navHistory.updateScroll(beforeSearch.y)
            if (activeQuery.trim().length > 0) {
                navHistory.push(pages[originPage]?.id ?? "general", originTab, "", activeQuery, searchY)
                restorePlace(navHistory.back())
            } else {
                restorePlace(navHistory.currentEntry)
            }
            return
        }
        if (!navHistory.canBack)
            return
        navHistory.updateScroll(currentScrollY())
        restorePlace(navHistory.back())
    }

    function navigateForward() {
        if (modalOpen || editor.recordingHotkey || !navHistory.canForward)
            return
        if (!searching)
            navHistory.updateScroll(currentScrollY())
        else if (beforeSearch)
            navHistory.updateScroll(beforeSearch.y)
        restorePlace(navHistory.forward())
    }

    function navigateToHistory(historyIndex) {
        if (modalOpen || editor.recordingHotkey)
            return
        if (searching && historyIndex === navHistory.currentIndex) {
            navigateBack()
            return
        }
        if (!searching)
            navHistory.updateScroll(currentScrollY())
        else if (beforeSearch)
            navHistory.updateScroll(beforeSearch.y)
        const target = navHistory.jumpTo(historyIndex)
        if (target && (target.pageId || target.query))
            restorePlace(target)
    }

    // Linear adjacent view for boundary-overscroll navigation: steps through
    // each page's sub-tabs in order, then moves to the neighbouring category.
    function adjacentView(direction) {
        if (searching || modalOpen || editor.recordingHotkey || pluginDetailActive)
            return null
        const tabs = pageTabs[currentPage]?.length ?? 0
        if (direction > 0) {
            if (tabs > 1 && currentTab + 1 < tabs)
                return { page: currentPage, tab: currentTab + 1 }
            if (currentPage + 1 < pages.length)
                return { page: currentPage + 1, tab: 0 }
            return null
        }
        if (tabs > 1 && currentTab > 0)
            return { page: currentPage, tab: currentTab - 1 }
        if (currentPage > 0) {
            const prev = currentPage - 1
            const prevTabs = pageTabs[prev]?.length ?? 0
            return { page: prev, tab: Math.max(0, prevTabs - 1) }
        }
        return null
    }

    function adjacentLabel(target) {
        if (!target)
            return ""
        const tabs = pageTabs[target.page] ?? []
        if (target.page === currentPage && target.tab >= 0 && target.tab < tabs.length)
            return tabs[target.tab]
        const base = pages[target.page]?.title ?? ""
        if (tabs.length > 0 && target.tab >= 0 && target.tab < tabs.length)
            return base + " › " + tabs[target.tab]
        return base
    }

    function stepAdjacentView(direction) {
        const target = adjacentView(direction)
        if (!target)
            return
        clearFocus()
        closePopups()
        const wasLoaded = target.page === gleaningPage || pageItem(target.page) !== null
        if (target.page === currentPage)
            showTab(target.tab)
        else
            showPage(target.page, target.tab)
        if (direction < 0) {
            // Crossing upward past the top lands at the bottom of the previous view.
            if (currentPage === gleaningPage) {
                gleaningView.cancelFlick()
                gleaningView.contentY = Math.max(0, gleaningView.contentHeight - gleaningView.height)
            } else {
                flick.stopScrolling()
                layoutNow()
                flick.contentY = Math.max(0, flick.contentHeight - flick.height)
                if (!wasLoaded)
                    scrollToBottomAfterFrame = true
            }
            navHistory.updateScroll(currentScrollY())
        }
        const item = navItemAt(currentPage)
        if (item)
            revealNavItem(item)
        edgeGate.noteSwitched(direction)
    }

    // To a page (its index or id), on `tab` if given; else on the tab it was left on.
    function showPage(which, tab) {
        const index = pageIndex(which)
        if (index < 0) {
            console.warn("settings: no page", which)
            return
        }
        navPending = -1
        edgeGate.cancel()
        scrollToBottomAfterFrame = false
        const wasSearching = searching
        if (!navHistory.restoring && visible) {
            if (wasSearching && beforeSearch)
                navHistory.updateScroll(beforeSearch.y)
            else if (!wasSearching)
                navHistory.updateScroll(currentScrollY())
        }
        if (index !== gleaningPage)
            loadPage(index) // made now if it is not yet: in this frame, not after it
        if (searching) {
            leavingSearch = true
            searchBox.clear()
            leavingSearch = false
        }
        lastTabs[currentPage] = currentTab
        currentPage = index
        // A tab that has gone since (大小上限 with content search off): the first.
        currentTab = Math.min(tab ?? lastTabs[index] ?? 0, Math.max(0, (pageTabs[index]?.length ?? 0) - 1))
        if (index === gleaningPage) {
            gleaningView.cancelFlick()
            gleaningView.contentY = 0
        } else {
            flick.stopScrolling()
            flick.contentY = 0
        }
        recordPlace(0)
        if (visible && !navHistory.restoring)
            edgeGate.noteSwitched(0)
    }

    // A category chosen in the list (a press, ↑ ↓, Enter). Its page at once
    // if it is made. If not (20–120 ms to make one never shown, measured
    // 2026-11-19), the list shows the choice in the next frame and the page
    // is made right after, instead of nothing moving until it is there.
    function navigate(index: int): void {
        navPrefetch.stop()
        if (index === gleaningPage || searching || pageItem(index) !== null) {
            showPage(index)
            return
        }
        navPending = index
        navFrames.frames = 0
    }
    FrameAnimation { // navPending's page made on the second tick: a frame with the choice has been synced in between
        id: navFrames
        property int frames: 0
        running: window.navPending >= 0
        onTriggered: {
            if (++frames < 2)
                return
            const index = window.navPending
            window.navPending = -1
            if (!window.searching) // typed into the box meanwhile: the search's
                window.showPage(index)
        }
    }
    // The pointer resting on a category whose page is not made: the page made
    // meanwhile in the background (PageSlot.prefetch, a few ms a frame), so
    // that the press finds it made, or nearly. Not while the pointer only
    // passes over the list; only the pages pointed at (each ~20 MB).
    function hoverNav(index: int, on: bool): void {
        if (!on) {
            if (navHovered === index) {
                navHovered = -1
                navPrefetch.stop()
            }
            return
        }
        navHovered = index
        const slot = index < pageSlots.length ? pageSlots[index] : null
        if (slot && !slot.item && !slot.incubator && index !== navPending)
            navPrefetch.restart()
        else
            navPrefetch.stop()
    }
    Timer {
        id: navPrefetch
        interval: 60
        onTriggered: {
            const index = window.navHovered
            if (window.visible && index >= 0 && index < window.pageSlots.length && index !== window.navPending) {
                window.pointedPage = index
                window.pageSlots[index].prefetch()
                dropWait.restart() // the one pointed at before
            }
        }
    }
    // That page made faster than the window's own pace meanwhile.
    readonly property bool navHurry: visible && navHovered >= 0 && navHovered < pageSlots.length
                                     && pageSlots[navHovered].incubator !== null
    onNavHurryChanged: if (navHurry) editor.hurryIncubation(window, true) // off by itself; the filling hurries too (fillStep)

    function showTab(tab) {
        if (tab === currentTab)
            return
        edgeGate.cancel()
        scrollToBottomAfterFrame = false
        if (!navHistory.restoring && visible && !searching)
            navHistory.updateScroll(currentScrollY())
        currentTab = tab
        flick.stopScrolling()
        flick.contentY = 0
        recordPlace(0)
        if (visible && !navHistory.restoring)
            edgeGate.noteSwitched(0)
    }

    // Ctrl+Tab and Ctrl+Shift+Tab: the next or previous tab, round.
    function cycleTab(delta) {
        const count = pageTabs[currentPage]?.length ?? 0
        if (count > 1)
            showTab((currentTab + delta + count) % count)
    }

    // The settings, searched: the box above the categories, the options on
    // the right narrowed down to those that fit (SettingRow, SettingsSection).
    SettingsSearch {
        id: settingsSearch
        query: window.appliedQuery
        highlightColor: Theme.matchColor
        onWaitingChanged: Qt.callLater(window.moreResults)
        onQueryChanged: {
            if (active && !window.beforeSearch)
                window.beforeSearch = { page: window.currentPage, tab: window.currentTab, y: window.currentScrollY() }
        }
        onQueryApplied: (wasActive) => window.searchChanged(wasActive)
    }

    // What was read of the pages not made, no longer so: another language (the
    // pages' names tell), a plugin installed or removed, a setting changed.
    onPagesChanged: settingsSearch.forgetAll()
    Connections {
        target: window.editor.plugins
        function onListChanged() { settingsSearch.forget(window.pluginsPage) }
    }
    Connections {
        target: window.editor
        function onChanged() { settingsSearch.doubt() }
    }

    // What the pages read from the window (SettingsPage), and ask of it.
    SettingsContext {
        id: settingsContext
        search: settingsSearch
        dpr: window.dpr
        currentPage: window.currentPage
        currentTab: window.currentTab
        pages: window.pages
        pageKeywords: window.pageKeywords
        onOpenRequested: (which, tab) => window.showPage(which, tab)
        onPartRequested: (which, name) => window.showPart(which, name)
        onHoldRequested: (item, change) => window.holdInView(item, change)
    }

    function searchChanged(wasActive) {
        if (searching) {
            edgeGate.cancel()
            flick.stopScrolling()
            flick.contentY = 0
            pickBest()
            if (activatePending) {
                activatePending = false
                Qt.callLater(window.goToCurrent) // not inside the search's own signal
            }
            return
        }
        settingsSearch.current = null
        dropWait.restart() // the pages of the results
        const before = beforeSearch
        beforeSearch = null
        if (!wasActive || leavingSearch || !before)
            return
        // Cleared: back where it started.
        flick.stopScrolling()
        currentPage = before.page
        currentTab = before.tab
        if (currentPage === gleaningPage) {
            gleaningView.cancelFlick()
            gleaningView.contentY = Math.max(0, Math.min(gleaningView.contentHeight - gleaningView.height, before.y))
        } else {
            layoutNow()
            flick.contentY = Math.max(0, Math.min(flick.contentHeight - flick.height, before.y))
        }
        edgeGate.noteSwitched(0)
    }

    // The rows on show, in the order they stand, with their scores.
    function results() {
        const list = []
        for (const result of settingsSearch.results())
            list.push({ row: result.row, score: result.score, key: (result.row.section?.page ?? 0) * 1000000 + result.row.orderKey() }) // orderKey: within its page
        list.sort((a, b) => a.key - b.key)
        return list
    }

    // The row that fits best is the one Enter goes to.
    function pickBest() {
        let best = null
        for (const result of results()) {
            if (!best || result.score > best.score)
                best = result
        }
        settingsSearch.current = best ? best.row : null
    }

    // ↑ and ↓ in the search box: through the results; with nothing typed,
    // ↓ goes to the categories.
    function moveCurrent(delta) {
        if (!searching) {
            if (delta > 0 && searchBox.query.length === 0) // typed, not searched yet (searchReady): nothing
                navItemAt(currentPage).forceActiveFocus()
            return
        }
        for (let made = false;; made = true) {
            const list = results()
            const at = list.findIndex(result => result.row === settingsSearch.current)
            const to = at < 0 ? 0 : Math.max(0, Math.min(list.length - 1, at + delta))
            // Past the last one made, or with a page between that is not: that page first.
            const waiting = settingsSearch.waiting
            if (waiting >= 0 && (list.length === 0 || at + delta >= list.length || list[to].row.section.page > waiting) && makeNow(waiting))
                continue
            if (list.length === 0)
                return
            if (made)
                layoutNow() // its rows have no place yet
            settingsSearch.current = list[to].row
            revealRow(list[to].row)
            return
        }
    }

    function goToCurrent() {
        if (searching && settingsSearch.current)
            goTo(settingsSearch.current)
    }

    // Leaves the search for the row's page, the row in view and its switch,
    // if it has one, given the keyboard.
    function goTo(row) {
        const wasSearching = searching
        const activeQuery = wasSearching ? searchBox.query : ""
        const searchY = flick.contentY
        const originPage = beforeSearch ? beforeSearch.page : currentPage
        const originTab = beforeSearch ? beforeSearch.tab : currentTab
        const originY = beforeSearch ? beforeSearch.y : currentScrollY()
        if (!navHistory.restoring && visible) {
            if (wasSearching && !programmaticSearch && activeQuery.trim().length > 0) {
                navHistory.updateScroll(originY)
                navHistory.push(pages[originPage]?.id ?? "general", originTab, "", activeQuery, searchY)
            } else if (!wasSearching) {
                navHistory.updateScroll(currentScrollY())
            }
        }
        row.revealRequested()
        navHistory.setRestoring(true)
        try {
            showPage(row.section.page, row.section.tab)
            layoutNow()
            scrollToRow(row)
        } finally {
            navHistory.setRestoring(false)
        }
        recordPlace(flick.contentY)
        if (visible)
            edgeGate.noteSwitched(0)
        row.focusControl() // a switch; else the box keeps the keyboard, for the next search
        row.flash()
    }

    // Jumps to a named row or section on a page (SettingsPage.parts): switches
    // page and tab, scrolls it into view (again after a frame if the page was
    // just made so wrapped heights have settled), and flashes it.
    function showPart(which, name) {
        const index = pageIndex(which)
        const wasLoaded = pageItem(index) !== null
        const target = part(which, name)
        if (!target) {
            if (index >= 0)
                showPage(index)
            return
        }
        if (target.section) {
            goTo(target)
        } else {
            if (!navHistory.restoring && visible) {
                if (searching && beforeSearch)
                    navHistory.updateScroll(beforeSearch.y)
                else if (!searching)
                    navHistory.updateScroll(currentScrollY())
            }
            navHistory.setRestoring(true)
            try {
                showPage(target.page ?? index, target.tab)
                layoutNow()
                scrollToRow(target)
            } finally {
                navHistory.setRestoring(false)
            }
            recordPlace(flick.contentY)
            if (visible)
                edgeGate.noteSwitched(0)
        }
        if (!wasLoaded)
            scrollAfterFrame = target
    }

    // From the top of the page while the row shows there whole; else with
    // the row near the top.
    function scrollToRow(row) {
        const top = row.mapToItem(flick.contentItem, 0, 0).y
        flick.contentY = top + row.height + 24 <= flick.height
                         ? 0 : Math.max(0, Math.min(flick.contentHeight - flick.height, top - 24))
    }

    // Tab (or a click) to a control that is not all in view: the page follows it.
    onActiveFocusItemChanged: {
        for (let at = activeFocusItem; at; at = at.parent) {
            if (at === page) {
                revealRow(activeFocusItem)
                return
            }
        }
    }

    // Scrolls the page just enough for the row to be in view.
    function revealRow(row) {
        flick.stopScrolling()
        const top = row.mapToItem(flick.contentItem, 0, 0).y
        const bottom = top + row.height
        if (row.height > flick.height - 72) {
            flick.contentY = Math.max(0, Math.min(flick.contentHeight - flick.height, top - 12))
            return
        }
        if (top - 12 < flick.contentY) // the page's name and tabs are above the view (pageHeader), not in it
            flick.contentY = Math.max(0, top - 12)
        else if (bottom + 24 > flick.contentY + flick.height)
            flick.contentY = Math.min(flick.contentHeight - flick.height, bottom + 24 - flick.height)
    }

    // Keeps `item` where it stands on screen while `change` rearranges what is above it
    // (a switch turned on shows rows, and the page tabs), rather than letting the page
    // push it out of the window from under the pointer. The rows come in with an
    // animation, so it holds for a moment after (heldItem), not just at the change;
    // scrolling by hand lets go.
    property Item heldItem: null
    property real heldTop: 0
    function holdInView(item, change) {
        flick.stopScrolling()
        heldItem = item
        heldTop = item.mapToItem(flick, 0, 0).y
        change()
        layoutNow()
        keepHeld()
        heldTimer.restart()
    }
    function keepHeld() {
        if (!heldItem)
            return
        const shift = heldItem.mapToItem(flick, 0, 0).y - heldTop
        if (Math.abs(shift) >= 0.5)
            flick.contentY = Math.max(0, Math.min(flick.contentHeight - flick.height, flick.contentY + shift))
    }
    Timer {
        id: heldTimer
        interval: 800
        onTriggered: window.heldItem = null
    }
    Connections {
        target: page
        enabled: window.heldItem !== null
        function onImplicitHeightChanged() { window.keepHeld() }
    }
    Connections {
        target: flick
        enabled: window.heldItem !== null
        function onMovementStarted() { window.heldItem = null }
    }

    // Positions the sections and rows now, rather than before the next frame.
    function layoutNow() {
        for (let i = 0; i < page.children.length; ++i) {
            const child = page.children[i]
            if (!child.visible || !child.layoutNow)
                continue
            if (!searching && child.index !== undefined && child.index !== currentPage && child.implicitHeight <= 0)
                continue
            child.layoutNow()
        }
        page.forceLayout()
    }

    // Scrolls the categories, when they do not all fit, to show `item`.
    function revealNavItem(item) {
        if (!navFlick.interactive)
            return
        const top = item.mapToItem(navContent, 0, 0).y
        const bottom = top + item.height
        if (top - 8 < navFlick.contentY)
            navFlick.contentY = Math.max(0, top - 8)
        else if (bottom + 8 > navFlick.contentY + navFlick.height)
            navFlick.contentY = Math.min(navFlick.contentHeight - navFlick.height, bottom + 8 - navFlick.height)
    }

    Shortcut { // Ctrl+F: to the search box
        sequences: [StandardKey.Find]
        enabled: !window.editor.recordingHotkey && !window.modalOpen
        onActivated: searchBox.focusAll()
    }
    Shortcut { // Alt+Left / browser Back key: step back in navigation history
        sequences: ["Alt+Left", "Back"]
        enabled: !window.editor.recordingHotkey && !window.modalOpen && window.canNavigateBack
        onActivated: window.navigateBack()
    }
    Shortcut { // Alt+Right / browser Forward key: step forward in navigation history
        sequences: ["Alt+Right", "Forward"]
        enabled: !window.editor.recordingHotkey && !window.modalOpen && window.canNavigateForward
        onActivated: window.navigateForward()
    }
    Shortcut { // Ctrl+Tab, Ctrl+Shift+Tab: through the page's tabs
        sequences: [StandardKey.NextChild]
        enabled: !window.searching && !window.warm && !window.editor.recordingHotkey && !window.modalOpen
        onActivated: window.cycleTab(1)
    }
    Shortcut {
        // Not StandardKey.PreviousChild: its Ctrl+Shift+Backtab never matches
        // on Windows (Qt 6.12), the written-out keys do.
        sequences: ["Ctrl+Shift+Tab"]
        enabled: !window.searching && !window.warm && !window.editor.recordingHotkey && !window.modalOpen
        onActivated: window.cycleTab(-1)
    }

    function stepUiSize(delta) {
        const result = window.editor.stepUiSize(delta)
        uiSizeToast.present(result.message, result.level, result.count)
    }
    Shortcut { // Ctrl++ / Ctrl+=: larger interface size
        sequences: SearchKeys.zoomInSequences
        enabled: !window.editor.recordingHotkey && !window.modalOpen
        autoRepeat: false
        onActivated: window.stepUiSize(1)
    }
    Shortcut { // Ctrl+-: smaller interface size
        sequences: SearchKeys.zoomOutSequences
        enabled: !window.editor.recordingHotkey && !window.modalOpen
        autoRepeat: false
        onActivated: window.stepUiSize(-1)
    }
    Shortcut { // Ctrl+0: restore default interface size
        sequences: SearchKeys.zoomResetSequences
        enabled: !window.editor.recordingHotkey && !window.modalOpen
        autoRepeat: false
        onActivated: window.stepUiSize(0)
    }

    function showUpdateDialog() { updateDialog.show() } // App::showUpdate
    function showClipboardPage() { showPage(clipboardPage) } // App::showClipboardSettings
    // App::showEntryHotkeySettings: that entry's row in 单条内容的快捷键, recording its keys.
    function showClipboardEntryHotkey(id) {
        const wasLoaded = pageItem(clipboardPage) !== null
        const section = part(clipboardPage, "clipEntryHotkeysSection")
        const row = section ? section.rowOf(id) : null
        if (!row) {
            showPart(clipboardPage, "clipEntryHotkeysSection")
            return
        }
        goTo(row)
        if (!wasLoaded)
            scrollAfterFrame = row
        row.recorder.forceActiveFocus()
    }
    function showWebPage() { showPluginPage("winshun.web") } // App::showWebSettings
    function showShortcutsPage() { showPage(keysPage, keysListTab) } // App::showShortcutSettings: the shortcut panels' last row
    // App::showQuickFilterSettings: the + of the search panel's quick filters, what was typed there as a new one's query
    function showQuickFiltersPage(draft) {
        const section = part(resultsPage, "quickFiltersSection")
        section.draft(draft)
        goTo(section.filtersRow)
    }
    function showFileTypesPage() { goTo(part(resultsPage, "fileTypesSection").typesRow) } // App::showFileTypeSettings: the launcher strip's +
    // Win顺 restarted from here (App::restart, --settings-at): back where it
    // was, "page,tab" (the page by its id; a number too, as older versions
    // wrote it); after 索引方式 changed the rights it runs with, that row.
    function place() { return pages[currentPage].id + "," + currentTab }
    function showPlace(where) {
        if (where === "indexAccess") {
            goTo(part(scopePage, "indexAccessRow"))
            return
        }
        if (where === "indexService") { // the portable copy's install button (App::adminTapCheck)
            const service = part(scopePage, "indexServiceRow")
            const row = service && service.shown ? service : part(scopePage, "indexAccessRow")
            goTo(row)
            // Opened just now, the page is not laid out to its full height
            // yet: scrolled there once more after a frame.
            scrollAfterFrame = row
            return
        }
        const at = String(where).split(",")
        const index = pageIndex(/^\d+$/.test(at[0]) ? Number(at[0]) : at[0])
        if (at.length === 2 && index >= 0 && /^\d+$/.test(at[1]))
            showPage(index, Number(at[1]))
    }
    // open_settings (App::openAiSettings): that page and tab, then the row
    // whose title is given, found with the search box and gone to (its page,
    // the row in view and flashed). No row by that title: the page it is.
    function showSetting(page, tab, title) { // page: its index or id; none (""): the page on show
        if (pageIndex(page) >= 0)
            showPage(page, tab >= 0 ? tab : undefined)
        if (!title)
            return
        programmaticSearch = true
        searchBox.setText(title)
        lookUpNow()
        Qt.callLater(() => {
            try {
                if (settingsSearch.current) {
                    const row = settingsSearch.current
                    goTo(row)
                    // When the window was just created/shown, the target page may finish
                    // laying out its full height on the next frame; re-scroll once there.
                    scrollAfterFrame = row
                } else {
                    searchBox.clear()
                }
            } finally {
                programmaticSearch = false
            }
        })
    }
    function showFavoritesPage(path) { // App::showFavoriteSettings: that favorite's form open
        showPage(favoritesPage)
        part(favoritesPage, "favoritesSection").edit(path)
    }
    function showNewCommand() { // GuidePage's row: the 收藏夹和命令 page, the 添加命令 form open
        showPage(favoritesPage)
        part(favoritesPage, "favoritesSection").newCommand()
    }
    // The 插件 page, scrolled to the plugin's card, which is marked for a
    // moment (a plugin's row opening "winshun:settings": Launcher.pluginSettingsRequested).
    function showPluginPage(pluginId) {
        const wasSearching = searching
        if (!navHistory.restoring && visible) {
            if (wasSearching && beforeSearch)
                navHistory.updateScroll(beforeSearch.y)
            else if (!wasSearching)
                navHistory.updateScroll(currentScrollY())
        }
        navHistory.setRestoring(true)
        let openedCard = false
        try {
            showPage(pluginsPage, 0) // the cards' tab, whichever was left on
            const plugins = part(pluginsPage, "pluginsSection")
            const card = plugins.cardOf(pluginId)
            if (!card) {
                navHistory.setRestoring(false)
                showPluginLibrary(pluginId)
                return
            }
            plugins.expand(pluginId) // its settings are what was asked for
            pluginGridY = 0
            layoutNow()
            revealRow(card)
            plugins.reveal(pluginId)
            // A window opened just now has not laid out the cards' column yet (layoutNow
            // places only the sections): every card is still at y 0. Once more after a frame.
            revealAfterFrame = pluginId
            openedCard = true
        } finally {
            navHistory.setRestoring(false)
        }
        if (openedCard) {
            recordPlace(flick.contentY)
            if (visible)
                edgeGate.noteSwitched(0)
        }
    }
    // 已安装的插件 / 插件库: a plugin opened in place of the grid shows from the top;
    // back, the grid is where it was left.
    property real pluginGridY: 0
    property real galleryGridY: 0
    function pluginDetailToggled(open, tab) {
        if (navHistory.restoring || !visible)
            return
        const targetTab = tab ?? 0
        const previousY = flick.contentY
        const onTarget = !searching && currentPage === pluginsPage && currentTab === targetTab
        flick.stopScrolling()
        edgeGate.cancel()
        if (open) {
            if (targetTab === 1) galleryGridY = previousY; else pluginGridY = previousY
            flick.contentY = 0
            if (onTarget) { navHistory.updateScroll(previousY); recordPlace(0); edgeGate.noteSwitched(0) }
            return
        }
        const savedY = targetTab === 1 ? galleryGridY : pluginGridY
        if (onTarget) { navHistory.updateScroll(previousY); recordPlace(savedY); edgeGate.noteSwitched(0) }
        Qt.callLater(() => {
            if (searching || currentPage !== pluginsPage || currentTab !== targetTab || pluginDetailActive) return
            layoutNow()
            flick.contentY = Math.max(0, Math.min(savedY, flick.contentHeight - flick.height))
            navHistory.updateScroll(flick.contentY)
        })
    }
    function showPluginLibrary(pluginId) {
        pageItem(pluginsPage)?.parts.pluginGallerySection?.closeDetail()
        window.editor.plugins.gallery.updatesOnly = false
        window.editor.plugins.gallery.filter = pluginId
        showPage(pluginsPage, 1)
    }
    function showPluginUpdates() {
        pageItem(pluginsPage)?.parts.pluginGallerySection?.closeDetail()
        window.editor.plugins.gallery.filter = ""
        window.editor.plugins.gallery.updatesOnly = true
        showPage(pluginsPage, 1)
    }
    property string revealAfterFrame
    property Item scrollAfterFrame: null // showPlace
    Connections {
        target: window
        enabled: window.scrollAfterFrame !== null
        function onFrameSwapped() {
            const row = window.scrollAfterFrame
            window.scrollAfterFrame = null
            window.scrollToRow(row)
            navHistory.updateScroll(flick.contentY)
        }
    }
    Connections {
        target: window
        enabled: window.scrollToBottomAfterFrame
        function onFrameSwapped() {
            window.scrollToBottomAfterFrame = false
            if (!window.searching && window.currentPage !== window.gleaningPage) {
                flick.stopScrolling()
                flick.contentY = Math.max(0, flick.contentHeight - flick.height)
                navHistory.updateScroll(flick.contentY)
            }
        }
    }
    // The capture's card, unfolded at its hotkeys (快捷键 › 打开 Win顺's 截图的快捷键 row); its library entry when it is not installed.
    function showCaptureCard() {
        showPluginPage("winshun.capture")
    }
    Connections {
        target: window
        enabled: window.revealAfterFrame.length > 0
        function onFrameSwapped() {
            const card = window.part(window.pluginsPage, "pluginsSection").cardOf(window.revealAfterFrame)
            if (card) {
                window.revealRow(card)
                if (card.detailsSettled)
                    window.revealAfterFrame = ""
            } else {
                window.revealAfterFrame = ""
            }
        }
    }

    // Files dropped from File Explorer (which a DropArea never hears of: see
    // FileDropTarget): on 收藏夹 added, on 插件 installed, on 搜索范围 › 文件夹
    // indexed (GitHub #52; the first problem stays shown).
    FileDropTarget {
        id: fileDrop
        window: window
        // A browser's link: taken on 收藏夹 (FavoritesSettings.addLink).
        acceptsLinks: window.currentPage === window.favoritesPage && !window.searching
        onLinkDropped: (url, title) => window.part(window.favoritesPage, "favoritesSection").favorites.addLink(url, title)
        onDropped: (urls) => {
            if (window.searching)
                return
            // The page on show: made already.
            if (window.currentPage === window.favoritesPage) {
                window.part(window.favoritesPage, "favoritesSection").favorites.addPaths(urls)
            } else if (window.currentPage === window.pluginsPage) {
                const pluginsSection = window.part(window.pluginsPage, "pluginsSection")
                for (const url of urls)
                    pluginsSection.plugins.install(String(url))
            } else if (window.currentPage === window.scopePage && window.currentTab === 0) {
                const foldersRow = window.part(window.scopePage, "foldersRow")
                let problem = ""
                let networkPath = ""
                for (const url of urls) {
                    if (!foldersRow.add(String(url)) && problem.length === 0) {
                        problem = foldersRow.problem
                        networkPath = foldersRow.networkPath
                    }
                }
                foldersRow.problem = problem
                foldersRow.networkPath = networkPath
            }
        }
    }

    // "刚刚", "5 分钟前": when the last update check was.
    property date now: new Date()
    Timer {
        interval: 60000
        repeat: true
        running: window.visible
        onTriggered: window.now = new Date()
    }
    function sinceText(date: date): string {
        const minutes = Math.floor((window.now - date) / 60000)
        if (minutes < 1)
            return qsTr("刚刚")
        if (minutes < 60)
            return qsTr("%n 分钟前", "", minutes)
        if (minutes < 24 * 60)
            return qsTr("%n 小时前", "", Math.floor(minutes / 60))
        return qsTr("%n 天前", "", Math.floor(minutes / (24 * 60)))
    }

    function navItemAt(index) {
        return index === gleaningPage ? gleaningNav : navItems.itemAt(index)?.item ?? null
    }

    onVisibleChanged: {
        if (visible) {
            // Emitted before the native window shows (QWindow::setVisible): the
            // page on show is there for the first frame, laid out at the final size.
            if (currentPage !== gleaningPage)
                loadPage(currentPage)
            if (navHistory.count === 0)
                navHistory.reset(pages[currentPage].id, currentTab, activePluginDetailId(), "", currentScrollY())
            edgeGate.noteSwitched(0)
            now = new Date()
            if (warm)
                AuthorClock.play()
            // The first opening: the works on the 拾穗计划 page now are not new
            // (a new install, or an update to this release); only those added later are,
            // told of once by NewWorkDialog when the window has settled.
            if (editor.gleaningSeenWorks.length === 0)
                Qt.callLater(() => editor.markGleaningSeen(Gleaning.works.map(w => w.id)))
            else if (Gleaning.unseen(editor.gleaningSeenWorks).length > 0)
                newWorkWait.restart()
        } else {
            resetForReopen()
        }
    }

    Loader { // under the title bar too: the sky reaches the top of the window; made only when 拾穗计划 is open
        anchors.fill: parent
        active: window.warm
        sourceComponent: Component {
            GleaningBackdrop {
                anchors.fill: parent
                visible: window.warm
                // Painted on the CPU: only while someone is looking at it.
                running: window.visible && window.active && window.visibility !== Window.Minimized && SystemTheme.animations
                leadingInset: nav.width
            }
        }
    }

    Binding { // suspends the global hotkey and hands the recorder the keyboard (see ShortcutCapture)
        target: window.editor
        property: "recordingHotkey"
        value: (keysSlot.item?.recordingHotkey ?? false) || (resultsSlot.item?.recordingHotkey ?? false)
               || (integrationSlot.item?.recordingHotkey ?? false) || (clipboardSlot.item?.recordingHotkey ?? false)
               || (favoritesSlot.item?.recordingHotkey ?? false) || window.editor.plugins.recordingHotkey
    }
    Binding { // the plugin cards read their processes' memory only while on show
        target: window.editor.plugins
        property: "active"
        value: window.visible && !window.searching && window.currentPage === window.pluginsPage && window.currentTab === 0
    }
    Binding { // the 插件库 fetches its list while its tab is on show (never for the settings search)
        target: window.editor.plugins.gallery
        property: "active"
        value: window.visible && !window.searching && window.currentPage === window.pluginsPage && window.currentTab === 1
    }
    Timer { // the 插件库's entries made from the kept list while 已安装 is looked at, a few at a time between
        // frames (PluginGallerySection): the first click on its tab held the window some 150 ms making them all,
        // its line not moving meanwhile. After the page's own motion; once a run; nothing fetched (that waits for the tab).
        interval: 300
        running: window.visible && !window.searching && window.currentPage === window.pluginsPage && window.currentTab === 0
        onTriggered: window.editor.plugins.gallery.readList()
    }

    TitleBar {
        id: titleBar
        z: 1
        width: parent.width
        frame: window.frame
        title: window.title + " - " + Qt.application.displayName
        iconX: navList.x + 16 // over the categories' icons, the title over their names
        iconKeyComponent: TitleNavButton { // the logo: to the search box
            objectName: "titleBarIconKey"
            implicitWidth: 28
            menu: false
            warm: window.warm
            dpr: window.dpr
            accessibleName: qsTr("打开搜索框")
            onClicked: {
                titleKeyTip.dismiss()
                window.close()
                window.editor.tryFeature("search")
            }
        }
        foreground: window.warm ? WarmPalette.ink : Theme.text
        leadingToolsX: nav.width // icon ink sits at nav.width + 8, lined up with the page title and cards below
        leadingTools: [
            TitleNavButton {
                id: backButton
                objectName: "settingsBackButton"
                anchors.verticalCenter: parent.verticalCenter
                iconName: "arrow-left"
                active: window.canNavigateBack
                warm: window.warm
                ink: titleBar.ink
                strongInk: window.warm ? WarmPalette.ink : Theme.text
                dpr: window.dpr
                accessibleName: window.backTargetLabel.length > 0
                                ? qsTr("返回「%1」").arg(window.backTargetLabel)
                                : qsTr("后退")
                onClicked: window.navigateBack()
                onMenuRequested: window.openHistoryMenu(backButton, window.backMenuEntries())
            },
            TitleNavButton {
                id: forwardButton
                objectName: "settingsForwardButton"
                anchors.verticalCenter: parent.verticalCenter
                iconName: "arrow-right"
                active: window.canNavigateForward
                warm: window.warm
                ink: titleBar.ink
                strongInk: window.warm ? WarmPalette.ink : Theme.text
                dpr: window.dpr
                accessibleName: window.forwardTargetLabel.length > 0
                                ? qsTr("前进到「%1」").arg(window.forwardTargetLabel)
                                : qsTr("前进")
                onClicked: window.navigateForward()
                onMenuRequested: window.openHistoryMenu(forwardButton, navHistory.forwardEntries)
            }
        ]
        tools: Row { // 捐赠, and the × that asks to move it to the 拾穗计划 page (GitHub #402)
            objectName: "titleDonateButton"
            visible: Gleaning.donateUrl.length > 0 && !window.editor.donateOnGleaningPage
            spacing: 2

            DonateButton {
                anchors.verticalCenter: parent.verticalCenter
                dpr: window.dpr
                onHoveredChanged: if (hovered) donateWays.prepare()
                onClicked: donateWays.show()
            }
            DonateSideKey {
                objectName: "titleDonateTuck"
                anchors.verticalCenter: parent.verticalCenter
                iconName: "x"
                tip: qsTr("挪到%1页").arg(Gleaning.title)
                dpr: window.dpr
                onHoveredChanged: if (hovered) donateDialog.prepare()
                onClicked: donateDialog.ask()
            }
        }
    }

    HoverTip { // shared gliding tooltip for the title bar's logo and Back / Forward keys
        id: titleKeyTip
        target: historyMenu.open ? null
                : titleBar.iconKey?.hovered ? titleBar.iconKey
                : backButton.hovered ? backButton
                : forwardButton.hovered ? forwardButton
                : null
        text: titleBar.iconKey?.hovered ? titleBar.iconKey.accessibleName
              : backButton.hovered ? backButton.accessibleName : forwardButton.accessibleName
        shortcut: titleBar.iconKey?.hovered ? window.openKeys : backButton.hovered ? "Alt+←" : "Alt+→"
        dpr: window.dpr
    }

    DropMenu { // right-click or press-and-hold on Back / Forward: jump multiple steps
        id: historyMenu
        objectName: "settingsHistoryMenu"
        property var historyIndices: []
        anchor: backButton
        alignLeft: true
        menuWidth: 230
        onActivated: (index) => {
            if (index >= 0 && index < historyIndices.length)
                window.navigateToHistory(historyIndices[index])
        }
    }

    Item { // category list
        id: nav
        y: titleBar.height
        width: [236, 248, 268][Theme.step]
        height: parent.height - y
        // The window's parts each one element for UI Automation, so that a
        // client (screen reader, input method, assistant) finds a handful
        // under the window, not every text of every page (see SettingsSection).
        Accessible.role: Accessible.Pane

        MouseArea { // clicking empty space finishes editing a field
            anchors.fill: parent
            onClicked: window.clearFocus()
        }

        component NavItem: Rectangle {
            id: navItem

            required property int index
            required property var modelData
            readonly property bool selected: index === window.navPage && !window.searching
            // While searching: its options on show.
            readonly property int found: window.searching ? settingsSearch.counts[index] ?? 0 : -1
            readonly property bool gleaning: modelData.gleaning === true
            // 插件: how many plugins have a newer version waiting (not while searching, which shows the counts)
            readonly property int updates: index === window.pluginsPage && !window.searching ? window.editor.plugins.gallery.updateCount : 0
            // 拾穗计划: how many works it has not shown yet. Not before the first opening of the settings
            // has put the works then there into the seen ones (Settings::gleaningSeenWorks).
            readonly property int fresh: gleaning && !window.searching && window.editor.gleaningSeenWorks.length > 0
                ? Gleaning.unseen(window.editor.gleaningSeenWorks).length : 0
            readonly property color foreground: window.warm ? (selected ? Theme.accentText : WarmPalette.ink)
                                              : navArea.pressed ? Theme.subtext : Theme.text

            function select(to) {
                window.navigate(to)
                window.navItemAt(to).forceActiveFocus()
            }

            objectName: "navItem_" + modelData.id
            width: navList.width
            height: navList.itemHeight
            radius: Theme.controlRadius
            opacity: found === 0 ? 0.45 : 1
            // On the warm scene the item itself is drawn; else the style's row highlight (below).
            color: window.warm && navArea.containsMouse && !selected ? WarmPalette.chip : "transparent"
            activeFocusOnTab: true

            Keys.onSpacePressed: window.navigate(navItem.index)
            Keys.onReturnPressed: window.navigate(navItem.index)
            Keys.onEnterPressed: window.navigate(navItem.index)
            Keys.onUpPressed: {
                if (navItem.index === 0)
                    searchBox.focusAll()
                else
                    select(navItem.index - 1)
            }
            Keys.onDownPressed: select(Math.min(window.pages.length - 1, navItem.index + 1))
            onActiveFocusChanged: if (activeFocus) window.revealNavItem(navItem)

            Hook { // the style's highlight (Theme.rowHighlight): the chosen category, or the one under the mouse
                anchors.fill: parent
                visible: !window.warm
                part: window.warm ? null : Theme.rowHighlight
                selected: navItem.selected
                hovered: navArea.containsMouse
                role: "panel"
                dpr: window.dpr
            }

            Rectangle { // the selected item on the warm scene
                visible: window.warm && navItem.selected
                anchors.fill: parent
                radius: Theme.largeControlRadius
                gradient: Gradient {
                    GradientStop { position: 0; color: WarmPalette.accentLight }
                    GradientStop { position: 1; color: WarmPalette.accent }
                }
            }

            Glyph {
                visible: !navItem.gleaning
                x: 15 // its centre on the author's mark's below (24)
                anchors.verticalCenter: parent.verticalCenter
                glyph: navItem.modelData.glyph ?? ""
                size: 18
                color: navItem.foreground
            }
            Loader { // 拾穗计划: the author's mark, which plays when the page opens
                active: navItem.gleaning
                x: 13
                width: 22
                height: 22
                anchors.verticalCenter: parent.verticalCenter
                sourceComponent: Item {
                    AuthorMark {
                        anchors.centerIn: parent
                        width: parent.width * (48 + 2 * margin) / 48
                        height: width
                        time: AuthorClock.elapsed
                        startInk: WarmPalette.ink
                    }
                }
            }
            Text {
                x: 48
                width: parent.width - x - 12 - (count.visible ? count.width + 8 : badge.visible ? badge.width + 8 : 0)
                anchors.verticalCenter: parent.verticalCenter
                text: navItem.modelData.title
                color: navItem.foreground
                font.pixelSize: Theme.fontBody
                elide: Text.ElideRight
            }
            Text { // how many of its options fit the words typed
                id: count
                visible: navItem.found > 0
                anchors.right: parent.right
                anchors.rightMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                text: navItem.found
                color: window.warm ? WarmPalette.inkSoft : Theme.subtext
                font.pixelSize: Theme.fontCaption
            }

            Rectangle { // keyboard focus
                visible: navItem.activeFocus
                anchors.fill: parent
                radius: Theme.controlRadius
                color: "transparent"
                border.width: 2
                border.color: window.warm ? WarmPalette.ink : Theme.text
            }

            MouseArea {
                id: navArea
                anchors.fill: parent
                hoverEnabled: true
                // Chosen on the press, as Windows' lists and Explorer's
                // navigation pane choose: a click's ~100 ms sooner than on release.
                onPressed: {
                    window.clearFocus()
                    window.navigate(navItem.index)
                }
                onContainsMouseChanged: window.hoverNav(navItem.index, containsMouse)
            }

            HoverTip { // what the badge says
                target: (navItem.updates > 0 || navItem.fresh > 0) && navArea.containsMouse ? navItem : null
                text: navItem.fresh > 0 ? qsTr("有 %n 个新作品，点击查看", "", navItem.fresh)
                                        : qsTr("%n 个插件有新版本，点击查看", "", navItem.updates)
            }

            Rectangle { // 插件: the updates waiting, a click leads to them; 拾穗计划: 新, for works it has not shown yet
                id: badge
                objectName: "navBadge"
                visible: navItem.updates > 0 || navItem.fresh > 0
                anchors.right: parent.right
                anchors.rightMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                width: Math.max(height, badgeText.implicitWidth + 10)
                height: [18, 18, 22][Theme.step]
                radius: Theme.pillRadius(height)
                color: Theme.accentFill
                Accessible.role: Accessible.Button
                Accessible.name: navItem.fresh > 0 ? qsTr("有 %n 个新作品", "", navItem.fresh)
                                                   : qsTr("%n 个插件有新版本", "", navItem.updates)

                Text {
                    id: badgeText
                    anchors.centerIn: parent
                    text: navItem.fresh > 0 ? qsTr("新") : navItem.updates
                    color: Theme.accentText
                    font.pixelSize: Theme.fontCaption
                }
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        window.clearFocus()
                        if (navItem.fresh > 0)
                            window.navigate(navItem.index)
                        else
                            window.showPluginUpdates()
                    }
                }
            }
        }

        SettingsSearchBox {
            id: searchBox
            objectName: "settingsSearchBox"
            x: 12
            y: 8
            width: parent.width - 24
            warm: window.warm
            onMoved: (delta) => window.moveCurrent(delta)
            onActivated: {
                if (query !== window.appliedQuery)
                    window.activatePending = true // gone to once looked up
                else
                    window.goToCurrent()
            }
            onEscaped: window.clearFocus()
            onQueryChanged: {
                if (query.length === 0)
                    window.activatePending = false
                window.lookUp()
            }
        }

        Flickable { // scrolls when the window is too low for all the categories
            id: navFlick
            y: searchBox.y + searchBox.height + 4
            width: parent.width
            height: (navNote.visible ? navNote.y : versionLink.y) - 8 - y
            contentWidth: width
            contentHeight: navContent.height
            interactive: contentHeight > height
            boundsBehavior: Flickable.StopAtBounds
            pixelAligned: true
            clip: interactive

            // The wheel sets contentY itself: a Flickable scrolled by its own
            // takes a press while it moves, and a category clicked right after
            // the wheel was not chosen.
            ListWheelScroll {
                view: navFlick
                animate: SystemTheme.animations
            }

            Item {
                id: navContent
                width: navFlick.width
                height: navList.y + navList.height + 8

                Column {
                    id: navList

                    readonly property int itemHeight: [36, 38, 44][Theme.step]

                    x: 12
                    y: 8
                    width: parent.width - 24
                    spacing: 2

                    Repeater {
                        id: navItems
                        model: window.pages.slice(0, window.gleaningPage)
                        // The first of a group (pages' `group`) a little apart from the one above.
                        delegate: Item {
                            id: navSlot

                            required property int index
                            required property var modelData
                            readonly property alias item: slotItem

                            width: navList.width
                            // All of them fit the window's first height (720) unscrolled, gaps included
                            // (the standard size; --lazy-pages checks it).
                            height: slotItem.height + (modelData.group === true ? 6 : 0)

                            NavItem {
                                id: slotItem
                                anchors.bottom: parent.bottom
                                index: navSlot.index
                                modelData: navSlot.modelData
                            }
                        }
                    }

                    Item { // sets 拾穗计划 apart from the settings, a little more than a group
                        width: 1
                        height: 8
                    }

                    NavItem {
                        id: gleaningNav
                        index: window.gleaningPage
                        modelData: window.pages[window.gleaningPage]
                    }
                }
            }
        }

        Rectangle { // the version; with a newer one, says so. A click goes to the updates
            id: versionLink
            x: 16
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 14
            width: versionRow.implicitWidth + 16
            height: versionRow.implicitHeight + 8
            radius: Theme.controlRadius
            color: window.warm && versionArea.containsMouse ? WarmPalette.chip : "transparent"

            Hook { // the style's hover (Theme.rowHighlight)
                anchors.fill: parent
                part: window.warm || !versionArea.containsMouse ? null : Theme.rowHighlight
                hovered: true
                role: "panel"
                dpr: window.dpr
            }

            Row {
                id: versionRow
                anchors.centerIn: parent
                spacing: 5

                Text {
                    text: qsTr("Win顺 %1").arg(window.updater.currentVersion)
                    color: window.warm ? WarmPalette.inkSoft : Theme.faint
                    font.pixelSize: Theme.fontCaption
                }
                Text {
                    visible: window.updater.available
                    text: qsTr("· 有新版本 %1").arg(window.updater.availableVersion)
                    color: window.warm ? WarmPalette.ink : Theme.accent
                    font.pixelSize: Theme.fontCaption
                }
            }
            MouseArea {
                id: versionArea
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: {
                    window.clearFocus()
                    window.showPage(window.generalPage)
                }
            }
        }

        Text {
            id: navNote
            // Only where there is room for it below the categories.
            visible: !window.warm && navFlick.y + navContent.height + 8 <= y
            x: 24
            width: parent.width - 48
            anchors.bottom: versionLink.top
            anchors.bottomMargin: 8
            text: qsTr("修改会自动保存，立即生效")
            color: Theme.faint
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
        }
    }

    GleaningPage {
        id: gleaningView
        onDonate: donateWays.show()
        onDonateNear: donateWays.prepare()
        visible: window.warm
        Accessible.role: Accessible.Pane // hidden: one element skipped whole (see nav)
        Accessible.name: Gleaning.title
        anchors.left: nav.right
        anchors.right: parent.right
        anchors.top: titleBar.bottom
        anchors.bottom: parent.bottom
        editor: window.editor
        updater: window.updater
        holdNew: newWorkWait.running || newWorkDialog.open
        edgePullY: window.warm ? window.edgePullY : 0
        onContentYChanged: {
            if (gleaningWheelScroll.writing || !visible)
                return
            const maxY = Math.max(0, contentHeight - height)
            if (maxY > 0.5 && (contentY <= 0.5 || contentY >= maxY - 0.5))
                edgeGate.noteBoundaryReached()
            else
                edgeGate.cancel()
        }
        ListWheelScroll {
            id: gleaningWheelScroll
            view: gleaningView
            animate: SystemTheme.animations
            consumeWheel: (dir) => edgeGate.shouldConsumeWheel(dir)
            onRunningChanged: if (running) edgeGate.cancel()
            onBoundaryReached: edgeGate.noteBoundaryReached()
            onOverscrolled: (dir, delta) => edgeGate.overscroll(dir, delta)
        }
    }

    Item {
        id: pageHeader
        visible: !window.warm
        Accessible.role: Accessible.Pane // see nav
        anchors.left: nav.right
        anchors.right: parent.right
        anchors.top: titleBar.bottom
        height: Theme.snap(pageHeaderColumn.implicitHeight + 16, window.dpr)

        Column {
            id: pageHeaderColumn
            x: 8
            y: 8
            width: parent.width - 36
            spacing: 6

            Row {
                spacing: 12

                Text {
                    id: pageTitle
                    text: window.searching ? qsTr("搜索结果") : window.pages[window.currentPage].title
                    color: Theme.text
                    font.pixelSize: Theme.fontDisplay
                    font.weight: Theme.fontStrong
                }
                Text {
                    visible: window.searching && settingsSearch.total > 0
                    anchors.baseline: pageTitle.baseline
                    text: qsTr("%n 项", "", settingsSearch.total)
                    color: Theme.subtext
                    font.pixelSize: Theme.fontBody
                }
            }

            PageTabs { // while searching, the rows that fit are shown from all of them
                width: Math.min(implicitWidth, parent.width) // narrower than them: more lines
                visible: !window.searching && labels.length > 0
                labels: window.pageTabs[window.currentPage] ?? []
                current: window.currentTab
                onActivated: (index) => {
                    window.clearFocus()
                    window.showTab(index)
                }
            }
        }

        Rectangle {
            x: 8
            width: parent.width - 36
            anchors.bottom: parent.bottom
            height: Theme.edge(window.dpr)
            color: Theme.divider
            opacity: flick.contentY > 2 ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: 120 } }
        }
    }

    Flickable {
        id: flick
        visible: !window.warm
        Accessible.role: Accessible.Pane // see nav; the pages under it (PageSlot)
        Accessible.name: pageTitle.text
        anchors.left: nav.right
        anchors.right: parent.right
        anchors.top: pageHeader.bottom
        anchors.bottom: parent.bottom
        contentWidth: width
        contentHeight: page.implicitHeight + 48
        boundsBehavior: Flickable.StopAtBounds
        // The wheel, the touchpad, the bar and a finger scroll it; the mouse dragged does not:
        // a key of 结果行按钮 dragged with the hand wandering a little up or down was taken
        // over, the page scrolled and the key stayed. As Windows' own pages (and Qt's advice).
        acceptedButtons: Qt.NoButton
        clip: true
        function stopScrolling() {
            wheelScroll.cancel()
            cancelFlick()
        }
        onContentHeightChanged: Qt.callLater(window.moreResults)
        onContentYChanged: {
            if (wheelScroll.writing || !visible)
                return
            const maxY = Math.max(0, contentHeight - height)
            if (maxY > 0.5 && (contentY <= 0.5 || contentY >= maxY - 0.5))
                edgeGate.noteBoundaryReached()
            else
                edgeGate.cancel()
        }
        ListWheelScroll {
            id: wheelScroll
            view: flick
            animate: SystemTheme.animations
            consumeWheel: (dir) => edgeGate.shouldConsumeWheel(dir)
            onRunningChanged: if (running) edgeGate.cancel()
            onBoundaryReached: edgeGate.noteBoundaryReached()
            onOverscrolled: (dir, delta) => edgeGate.overscroll(dir, delta)
        }

        MouseArea { // clicking empty space finishes editing a field
            width: flick.width
            height: Math.max(flick.height, flick.contentHeight)
            onClicked: window.clearFocus()
        }

        Column { // the current category's options; the other sections are hidden
            id: page

            // Each category a PageSlot below: its SettingsPage, the column its
            // sections read (search, currentPage, … from settingsContext).
            x: 8
            y: 12
            width: flick.width - 36
            spacing: 20
            // Drawn on whole device pixels wherever it has scrolled to (see
            // Main.qml), plus a fiftieth of one: much of the text inside sits
            // on half pixels (odd logical pixels at 150 %), where the text
            // shader's rounding would go either way with float error from one
            // scroll position to the next. A hair past the half, it always
            // goes the same way.
            transform: [
                ScrollPixelAlignment {
                    view: flick
                    viewY: flick.y
                    itemY: page.y
                    dpr: window.dpr
                    pixelBias: 0.02
                },
                Translate {
                    y: !window.warm ? window.edgePullY : 0
                    Behavior on y {
                        enabled: SystemTheme.animations
                        NumberAnimation { duration: 140; easing.type: Easing.OutCubic }
                    }
                }
            ]

            SettingsNoResults {
                visible: window.searching && settingsSearch.total === 0
                width: parent.width
                query: window.appliedQuery
                editor: window.editor
                dpr: window.dpr
            }

            PageSlot {
                id: generalSlot
                index: window.generalPage
                host: settingsContext
                content: Component { SettingsPage {
                    host: settingsContext
                    parts: ({ proxyRow: proxyRow, rendererRow: rendererRow, indexFolderRow: indexFolderRow })
                    onResetForReopen: resetButton.confirming = false
            // <page general>
            SettingsSection {
                page: window.generalPage
                width: parent.width
                title: qsTr("更新")
                glyph: "\uE895"
                note: qsTr("检查更新和匿名统计都不发送文件、剪贴板或任何个人信息。")

                SettingRow {
                    title: qsTr("版本 %1").arg(window.updater.currentVersion)
                    keywords: qsTr("升级;新版本;version;update").split(";")
                    description: window.updater.checking ? qsTr("正在检查更新…")
                               : window.updater.available ? qsTr("有新版本 %1").arg(window.updater.availableVersion)
                               : window.updater.problem.length > 0 ? window.updater.problem
                               : !isNaN(window.updater.lastChecked.getTime())
                                 ? qsTr("已是最新版本 · %1检查").arg(window.sinceText(window.updater.lastChecked))
                               : ""

                    FlatButton {
                        dpr: window.dpr
                        visible: !window.updater.available
                        enabled: !window.updater.checking
                        text: qsTr("检查更新")
                        glyph: "\uE895" // Sync
                        onClicked: window.updater.check(true)
                    }
                    FlatButton {
                        dpr: window.dpr
                        visible: window.updater.available
                        highlighted: true
                        text: qsTr("查看 %1").arg(window.updater.availableVersion)
                        onClicked: window.showUpdateDialog()
                    }
                }

                SettingRow {
                    title: qsTr("自动检查更新")
                    tip: qsTr("检查 Win顺 更新访问 lcstp.com，只发送 Windows 版本和安装方式；检查插件更新从 GitHub 或镜像下载插件库列表。")
                    keywords: qsTr("自动更新;升级;新版本;提醒;update").split(";")
                    description: qsTr("启动后和每隔 10 分钟检查 Win顺 新版本，在托盘和搜索框底部提示")
                    unlocks: [updateNotifyRow]

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.autoUpdate
                        onToggled: (on) => window.editor.autoUpdate = on
                    }
                }

                SettingRow { // GitHub #722
                    id: updateNotifyRow
                    sub: true
                    shown: window.editor.autoUpdate
                    title: qsTr("有新版本时弹出通知")
                    keywords: qsTr("通知;弹窗;提醒;频繁;打扰;更新;新版本;notification;update").split(";")
                    description: qsTr("打开后最多 3 天弹一次；关着时只在托盘图标和搜索框底部提示")
                    tip: qsTr("重要更新不受这个开关限制，照样弹出通知")

                    ToggleSwitch {
                        dpr: window.dpr
                        objectName: "updateNotifyToggle"
                        checked: window.editor.updateNotify
                        Accessible.name: qsTr("有新版本时弹出通知")
                        onToggled: (on) => window.editor.updateNotify = on
                    }
                }

                SettingRow {
                    objectName: "pluginAutoUpdateRow"
                    title: qsTr("自动更新插件")
                    keywords: qsTr("自动更新;升级;新版本;插件;update;plugin").split(";")
                    description: qsTr("不要新权限的插件更新自动装上，Win顺 更新时一起更新；正在用的插件，等你离开电脑时再换")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.pluginAutoUpdate
                        onToggled: (on) => window.editor.pluginAutoUpdate = on
                    }
                }

                SettingRow {
                    title: qsTr("发送匿名统计")
                    tip: qsTr("每天最多一次，只发送电脑标识的单向哈希（不能还原）、版本号和 Windows 版本。")
                    keywords: qsTr("统计;用户数;隐私;联网;usage;statistics;privacy;telemetry").split(";")
                    description: qsTr("每天最多一次告诉 lcstp.com 这台电脑在用 Win顺，用来统计用户数")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.usageReport
                        onToggled: (on) => window.editor.usageReport = on
                    }
                }
            }

            SettingsSection {
                page: window.generalPage
                width: parent.width
                title: qsTr("开机启动")
                glyph: "\uE7E8"

                SettingRow {
                    title: qsTr("开机时自动启动")
                    keywords: qsTr("自启;开机启动;启动;autostart;startup").split(";")
                    description: qsTr("登录 Windows 后在后台运行")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.autostart
                        onToggled: (on) => window.editor.autostart = on
                    }
                }
            }

            SettingsSection {
                page: window.generalPage
                width: parent.width
                title: qsTr("备份")
                glyph: "\uE8F1"
                note: qsTr("备份设置、收藏夹和添加的插件，不含索引和历史记录。")

                SettingRow {
                    objectName: "backupExportRow"
                    title: qsTr("导出设置")
                    keywords: qsTr("备份;导出;迁移;换电脑;ZIP;backup;export;transfer").split(";")
                    description: qsTr("导出一份 ZIP，带到新电脑后从备份恢复；不用开启自动备份。插件的密码和密钥要设了备份密码才会一起带上。")
                    bodyShown: window.backup.busy || window.backup.problem.length > 0 || window.backup.message.length > 0

                    FlatButton {
                        dpr: window.dpr
                        objectName: "backupExportButton"
                        enabled: !window.backup.busy
                        text: qsTr("导出备份…")
                        onClicked: window.backup.exportBackup(window)
                    }
                    body: Text {
                        objectName: "backupOperationStatus"
                        width: parent.width
                        text: window.backup.busy ? qsTr("正在处理备份…")
                            : window.backup.problem.length > 0 ? qsTr("备份操作失败：%1").arg(window.backup.problem)
                            : window.backup.message
                        textFormat: Text.PlainText
                        color: Theme.subtext
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                    }
                }

                SettingRow {
                    id: backupRow

                    readonly property bool on: window.editor.backupFolder.length > 0

                    title: qsTr("自动备份设置")
                    tip: qsTr("选同步盘里的文件夹（OneDrive、坚果云等），备份会跟着同步到云上；要直连 WebDAV 或 GitHub 私有仓库，请用下方的“云备份”插件。")
                    keywords: qsTr("备份;同步;云;WebDAV;坚果云;OneDrive;网盘;导出;backup;sync").split(";")
                    unlocks: [backupKeepRow]
                    description: !on ? qsTr("设置有变化时自动备份到你选的文件夹")
                               : (window.backup.busy ? qsTr("正在备份…")
                                  : window.backup.problem.length > 0 ? qsTr("没有备份成功：%1").arg(window.backup.problem)
                                  : !isNaN(window.backup.last.getTime()) ? qsTr("上次备份：%1").arg(window.sinceText(window.backup.last))
                                  : qsTr("还没有备份"))
                                 + "\n" + window.editor.backupFolder

                    FlatButton {
                        dpr: window.dpr
                        visible: backupRow.on
                        text: qsTr("打开")
                        glyph: "" // FolderOpen
                        onClicked: window.backup.openFolder()
                    }
                    FlatButton {
                        dpr: window.dpr
                        visible: backupRow.on
                        text: qsTr("更改")
                        onClicked: window.editor.chooseBackupFolder()
                    }
                    ToggleSwitch {
                        dpr: window.dpr
                        checked: backupRow.on
                        onToggled: (on) => {
                            if (on)
                                window.editor.chooseBackupFolder()
                            else
                                window.editor.stopBackups()
                        }
                    }
                }

                SettingRow {
                    id: backupKeepRow
                    objectName: "backupKeepRow"
                    sub: true
                    shown: backupRow.on
                    title: qsTr("保留几份")
                    description: qsTr("每台电脑各留最新的几份，多出来的在下次备份时删掉。一小时内改了好几次，只留这一小时的第一份和最后一份")
                    keywords: qsTr("备份;份数;数量;保留;backup;keep;copies").split(";")

                    ScopeTabs {
                        readonly property var counts: [3, 5, 10]
                        labels: counts.map(count => qsTr("%1 份").arg(count))
                        current: counts.indexOf(window.editor.backupKeep)
                        onActivated: (index) => window.editor.backupKeep = counts[index]
                    }
                }

                SettingRow {
                    objectName: "cloudBackupRow"
                    title: qsTr("云备份（WebDAV / GitHub）")
                    keywords: qsTr("云备份;WebDAV;坚果云;Nextcloud;NAS;alist;GitHub;云端;备份;同步;cloud;backup;sync").split(";")
                    description: !window.backup.cloud.installed ? qsTr("安装官方“云备份”插件，可将设置和收藏自动备份并同步到 WebDAV（坚果云、NAS 等）或 GitHub 私有仓库")
                               : !window.backup.cloud.enabled ? qsTr("“云备份”插件未开启：在插件卡片上打开并填好 WebDAV 或 GitHub 私有仓库地址即可使用")
                               : window.backup.cloud.ready ? qsTr("已配置 WebDAV / GitHub：在“云备份”插件卡片上可查看状态、立即备份或修改地址")
                               : qsTr("已安装“云备份”插件：填上 WebDAV（坚果云、NAS 等）或 GitHub 私有仓库地址即可使用")
                    FlatButton {
                        dpr: window.dpr
                        objectName: "cloudBackupButton"
                        text: window.backup.cloud.installed ? qsTr("去设置") : qsTr("去插件库")
                        onClicked: window.showPluginPage("winshun.cloudbackup")
                    }
                }
                SettingRow {
                    id: syncRow
                    objectName: "settingsSyncRow"
                    readonly property var sync: window.backup.sync
                    readonly property var others: sync.others ?? []
                    title: qsTr("多台电脑同步")
                    tip: qsTr("同步收藏、快捷键、外观等设置和插件里的选项。不同步：搜哪些盘和文件夹、代理、界面大小、剪贴板历史、装了哪些插件和开没开、截图插件自己的设置。别的电脑的改动合进来之前，这台电脑原来的设置先存一份到数据文件夹的 backups 里。")
                    keywords: qsTr("同步;多台电脑;公司电脑;家里;换电脑;云;WebDAV;GitHub;坚果云;云备份;sync;cloud").split(";")
                    description: {
                        if (!window.editor.settingsSync)
                            return qsTr("几台电脑的收藏和设置保持一致，改一台，另一台几分钟内跟着变；可用同步盘文件夹，或通过上方“云备份”插件走 WebDAV / GitHub")
                        if ((sync.problem ?? "").length > 0)
                            return qsTr("没有同步成功：%1").arg(sync.problem)
                        if (!sync.place)
                            return qsTr("还没有能同步的地方：打开“自动备份设置”选一个同步盘里的文件夹，或在“云备份”插件里填 GitHub / WebDAV")
                        if (others.length === 0)
                            return qsTr("已开启。在另一台电脑上连到同一个文件夹或云端，打开这个开关")
                        const names = others.join(qsTr("、"))
                        const received = sync.received
                        return received && !isNaN(received.getTime())
                               ? qsTr("和 %1 同步中 · 上次收到改动：%2").arg(names).arg(window.sinceText(received))
                               : qsTr("和 %1 同步中").arg(names)
                    }

                    ToggleSwitch {
                        objectName: "settingsSyncSwitch"
                        dpr: window.dpr
                        checked: window.editor.settingsSync
                        // With nowhere to sync through yet, a folder is asked for first.
                        onToggled: (on) => {
                            if (!on || syncRow.sync.place || window.editor.chooseBackupFolder())
                                window.editor.settingsSync = on
                        }
                    }
                }

                SettingRow {
                    objectName: "settingsSyncFavoritesRow"
                    sub: true
                    shown: window.editor.settingsSync
                    title: qsTr("收藏也同步")
                    keywords: qsTr("收藏夹独立;两台电脑收藏不一样;favorites sync").split(";")
                    description: window.editor.settingsSyncFavorites
                        ? qsTr("几台电脑的收藏和分组保持一致：这台删掉一项，别的电脑上也删掉")
                        : qsTr("这台电脑的收藏和分组自己管：不发给别的电脑，也不收它们的")

                    ToggleSwitch {
                        objectName: "settingsSyncFavoritesSwitch"
                        dpr: window.dpr
                        checked: window.editor.settingsSyncFavorites
                        onToggled: (on) => window.editor.settingsSyncFavorites = on
                    }
                }

                SettingRow {
                    id: restoreRow
                    objectName: "backupRestoreRow"

                    // The backup chosen to restore, waiting for the word
                    // (Backup.pending: a file picked here, or one the cloud
                    // backup plugin fetched), and the parts of it ticked.
                    readonly property var pending: window.backup.pending
                    readonly property bool asking: pending.parts !== undefined
                    readonly property string pendingKey: asking ? pending.from + "|" + pending.when : ""
                    property var chosen: []
                    readonly property bool needsPassword: chosen.indexOf("secrets") >= 0 && !pending.unlocked

                    function has(part: string): bool { return asking && pending.parts.indexOf(part) >= 0 }
                    function choose(part: string, on: bool) {
                        chosen = on ? chosen.concat(part) : chosen.filter(p => p !== part)
                    }
                    // Everything it has, but where another computer searched:
                    // its drives and folders are seldom this one's.
                    function reset() {
                        chosen = asking ? pending.parts.filter(p => p !== "places" || pending.thisComputer) : []
                        restorePassword.clear()
                    }
                    onPendingKeyChanged: reset()
                    Component.onCompleted: reset()

                    title: qsTr("恢复设置")
                    keywords: qsTr("恢复;还原;导入;换电脑;restore;import").split(";")
                    description: qsTr("选一份 ZIP 备份，再选恢复哪些内容；现在的设置先存到本机数据文件夹的 backups 里，然后 Win顺 重启。")

                    FlatButton {
                        dpr: window.dpr
                        visible: window.editor.backupFolder.length > 0
                        enabled: !window.backup.busy
                        text: qsTr("立即备份")
                        onClicked: window.backup.backUpNow()
                    }
                    FlatButton {
                        dpr: window.dpr
                        enabled: !window.backup.busy
                        text: qsTr("从备份恢复…")
                        onClicked: window.backup.restore(window)
                    }
                }

                SettingRow {
                    objectName: "backupRestoreAsk"
                    sub: true
                    shown: restoreRow.asking
                    title: qsTr("恢复这份备份？")
                    description: {
                        const p = restoreRow.pending
                        if (!restoreRow.asking)
                            return ""
                        return [qsTr("%1 的备份").arg(Qt.formatDateTime(p.when, "yyyy-MM-dd HH:mm")),
                                p.computer.length === 0 ? "" : p.thisComputer ? qsTr("来自这台电脑") : qsTr("来自 %1").arg(p.computer),
                                p.version.length > 0 ? qsTr("Win顺 %1").arg(p.version) : "",
                                p.from].filter(s => s.length > 0).join(" · ")
                    }
                    bodyShown: (restoreRow.pending.problem ?? "").length > 0

                    FlatButton {
                        dpr: window.dpr
                        flat: true
                        enabled: !window.backup.busy
                        text: qsTr("取消")
                        onClicked: window.backup.cancelRestore()
                    }
                    FlatButton {
                        objectName: "backupRestoreConfirm"
                        dpr: window.dpr
                        highlighted: true
                        enabled: !window.backup.busy && restoreRow.chosen.length > 0
                                 && (!restoreRow.needsPassword || restorePassword.text.length > 0)
                        text: window.backup.busy ? qsTr("正在恢复…") : qsTr("恢复并重启")
                        onClicked: window.backup.confirmRestore(restoreRow.chosen, restoreRow.needsPassword ? restorePassword.text : "")
                    }
                    body: Text {
                        width: parent.width
                        text: restoreRow.pending.problem ?? ""
                        textFormat: Text.PlainText
                        color: Theme.danger
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                    }
                }

                // One part of the backup waiting: taken or left.
                component RestorePart: SettingRow {
                    id: partRow

                    required property string part

                    objectName: "backupRestorePart-" + part
                    sub: true
                    shown: restoreRow.has(part)

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: restoreRow.chosen.indexOf(partRow.part) >= 0
                        onToggled: (on) => restoreRow.choose(partRow.part, on)
                    }
                }

                RestorePart {
                    part: "settings"
                    title: qsTr("设置")
                    description: qsTr("外观、快捷键、搜索和剪贴板等选项，还有网页快捷方式")
                }
                RestorePart {
                    part: "places"
                    title: qsTr("搜索的位置")
                    description: restoreRow.pending.thisComputer !== false
                                 ? qsTr("要搜的盘、文件夹和网络共享，排除的文件夹")
                                 : qsTr("要搜的盘、文件夹和网络共享，排除的文件夹。这份备份来自另一台电脑，路径可能对不上，默认不恢复")
                }
                RestorePart {
                    part: "favorites"
                    title: qsTr("收藏")
                    description: qsTr("收藏夹，和“打开/另存为”对话框里固定的文件夹")
                }
                RestorePart {
                    part: "plugins"
                    title: qsTr("插件")
                    description: qsTr("添加的插件，和各插件、内置功能的关键字与设置")
                }
                RestorePart {
                    part: "secrets"
                    title: qsTr("密码和密钥")
                    description: restoreRow.pending.unlocked
                                 ? qsTr("插件里填的密码和 API 密钥，已用这台电脑的备份密码解开")
                                 : qsTr("插件里填的密码和 API 密钥，用备份密码加密着：输入那个密码才能恢复")
                    bodyShown: restoreRow.needsPassword

                    body: InputBox {
                        id: restorePassword
                        objectName: "backupRestorePassword"
                        dpr: window.dpr
                        implicitWidth: 260
                        echoMode: TextInput.Password
                        placeholder: qsTr("这份备份的备份密码")
                        onAccepted: if (text.length > 0) window.backup.confirmRestore(restoreRow.chosen, text)
                    }
                }

                SettingRow {
                    id: sealRow
                    objectName: "backupSealRow"

                    // A new backup password being typed (the row below), and why one was not taken.
                    property bool editing: false
                    property string problem

                    function stop() {
                        editing = false
                        newPassword.clear()
                        againPassword.clear()
                    }

                    title: qsTr("备份插件的密码和密钥")
                    keywords: qsTr("备份密码;加密;API 密钥;令牌;password;key;token;secret;encrypt").split(";")
                    description: window.backup.sealing
                                 ? qsTr("插件里填的密码和 API 密钥用备份密码加密后放进每份备份，恢复时输入这个密码就能带回。忘了密码，其余内容照样能恢复")
                                 : qsTr("插件里填的密码和 API 密钥默认不进备份。设一个备份密码，它们就加密后一起备份，换电脑时不用重填")
                    bodyShown: problem.length > 0

                    FlatButton {
                        dpr: window.dpr
                        visible: window.backup.sealing && !sealRow.editing
                        text: qsTr("更改密码")
                        onClicked: {
                            sealRow.problem = ""
                            sealRow.editing = true
                            newPassword.takeFocus()
                        }
                    }
                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.backup.sealing || sealRow.editing
                        onToggled: (on) => {
                            sealRow.problem = ""
                            if (on) {
                                sealRow.editing = true
                                newPassword.takeFocus()
                            } else if (sealRow.editing) {
                                sealRow.stop()
                            } else {
                                sealRow.problem = window.backup.setPassword("")
                            }
                        }
                    }
                    body: Text {
                        width: parent.width
                        text: sealRow.problem
                        textFormat: Text.PlainText
                        color: Theme.danger
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                    }
                }

                SettingRow {
                    id: newPasswordRow
                    objectName: "backupNewPasswordRow"

                    readonly property bool longEnough: newPassword.text.length >= 8 // backupsecrets::kShortest
                    readonly property bool same: newPassword.text === againPassword.text

                    function save() {
                        if (!longEnough || !same)
                            return
                        sealRow.problem = window.backup.setPassword(newPassword.text)
                        if (sealRow.problem.length === 0)
                            sealRow.stop()
                    }

                    sub: true
                    shown: sealRow.editing
                    title: window.backup.sealing ? qsTr("新的备份密码") : qsTr("设置备份密码")
                    description: againPassword.text.length > 0 && !same
                                 ? qsTr("两次输入的不一样")
                                 : qsTr("至少 8 个字符。只存在这台电脑的 Windows 凭据管理器里；在别的电脑上恢复时要输入它，请记好")

                    FlatButton {
                        dpr: window.dpr
                        flat: true
                        text: qsTr("取消")
                        onClicked: sealRow.stop()
                    }
                    FlatButton {
                        dpr: window.dpr
                        highlighted: true
                        enabled: newPasswordRow.longEnough && newPasswordRow.same
                        text: qsTr("保存")
                        onClicked: newPasswordRow.save()
                    }
                    body: Row {
                        spacing: 8

                        InputBox {
                            id: newPassword
                            objectName: "backupNewPassword"
                            dpr: window.dpr
                            implicitWidth: 260
                            echoMode: TextInput.Password
                            placeholder: qsTr("备份密码")
                            onAccepted: againPassword.takeFocus()
                        }
                        InputBox {
                            id: againPassword
                            objectName: "backupAgainPassword"
                            dpr: window.dpr
                            implicitWidth: 260
                            error: text.length > 0 && !newPasswordRow.same
                            echoMode: TextInput.Password
                            placeholder: qsTr("再输入一次")
                            onAccepted: newPasswordRow.save()
                        }
                    }
                }
            }

            SettingsSection {
                page: window.generalPage
                width: parent.width
                title: qsTr("网络、存储与诊断")
                glyph: "\uE713"

                SettingRow {
                    id: proxyRow

                    // The address as typed and kept: its problem shows under it
                    // while manual is chosen. The system's proxy is followed
                    // while it is not a good one (App::applySettings).
                    readonly property bool manual: window.editor.proxyMode === "manual"
                    readonly property string problem: manual ? window.editor.proxyProblem(proxyBox.text) : ""
                    readonly property var modes: ["system", "none", "manual"]

                    title: qsTr("网络代理")
                    keywords: qsTr("代理;翻墙;梯子;科学上网;Clash;v2ray;GitHub;连不上;超时;插件库;更新;网络;proxy;vpn;timeout").split(";")
                    tip: qsTr("“跟随系统”用 Windows 设置里的代理（包括自动检测和 PAC 脚本）；用代理软件时，打开它的“系统代理”就行，或者手动填地址")
                    description: qsTr("插件库、检查更新等联网都走这里，一般选“跟随系统”就行")
                    bodyShown: manual

                    ScopeTabs {
                        labels: [qsTr("跟随系统"), qsTr("不使用代理"), qsTr("手动")]
                        current: Math.max(0, proxyRow.modes.indexOf(window.editor.proxyMode))
                        onActivated: (index) => window.editor.proxyMode = proxyRow.modes[index]
                    }

                    body: [
                        InputBox {
                            dpr: window.dpr
                            id: proxyBox
                            width: Math.min(parent.width, 320)
                            text: window.editor.proxyAddress
                            placeholder: qsTr("代理地址，例如 %1").arg("127.0.0.1:7890")
                            onEditingFinished: window.editor.proxyAddress = text
                        },
                        Text {
                            visible: proxyRow.problem.length > 0
                            width: parent.width
                            text: proxyRow.problem
                            textFormat: Text.PlainText
                            color: Theme.danger
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        },
                        Text {
                            visible: proxyRow.problem.length === 0
                            width: parent.width
                            text: qsTr("HTTP 代理，地址写 127.0.0.1:7890 或 http://127.0.0.1:7890。改完马上生效，不用重启")
                            color: Theme.subtext
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        }
                    ]
                }

                SettingRow {
                    id: rendererRow
                    title: qsTr("界面绘制方式")
                    keywords: qsTr("渲染;GPU;显卡;内存;模糊;清晰;renderer").split(";")
                    description: window.editor.restartRequired
                                 ? qsTr("重启 Win顺后生效")
                                 : qsTr("“省内存”少占约 50 MB，但文字偏模糊")

                    FlatButton { // sized like one of the tabs next to it
                        dpr: window.dpr
                        anchors.verticalCenter: parent.verticalCenter
                        implicitHeight: 32
                        radius: Theme.largeControlRadius
                        visible: window.editor.restartRequired
                        text: qsTr("立即重启")
                        highlighted: true
                        onClicked: window.editor.restart()
                    }
                    ScopeTabs {
                        labels: [qsTr("省内存"), qsTr("显卡加速")]
                        current: Math.max(0, window.renderers.indexOf(window.editor.renderer))
                        onActivated: (index) => window.editor.renderer = window.renderers[index]
                    }
                }

                SettingRow {
                    id: indexFolderRow

                    readonly property bool moving: window.editor.indexMoveProgress >= 0

                    title: qsTr("索引位置")
                    keywords: qsTr("移动索引;磁盘空间;C盘;D盘;index").split(";")
                    description: (window.editor.indexSize.length > 0
                                  ? qsTr("文件索引和内容索引，共 %1；可以移到其他内置硬盘").arg(window.editor.indexSize)
                                  : qsTr("文件索引和内容索引；可以移到其他内置硬盘"))
                                 + "\n" + window.editor.indexFolder
                    bodyShown: moving || window.editor.indexFolderProblem.length > 0 || window.editor.indexFolderNote.length > 0

                    FlatButton {
                        dpr: window.dpr
                        text: qsTr("打开")
                        glyph: "" // FolderOpen
                        enabled: !indexFolderRow.moving
                        onClicked: window.editor.openIndexFolder()
                    }
                    FlatButton {
                        dpr: window.dpr
                        text: qsTr("更改")
                        glyph: "" // MoveToFolder
                        enabled: !indexFolderRow.moving
                        onClicked: window.editor.chooseIndexFolder()
                    }
                    FlatButton {
                        dpr: window.dpr
                        visible: !window.editor.indexFolderIsDefault
                        text: qsTr("恢复默认")
                        enabled: !indexFolderRow.moving
                        onClicked: window.editor.resetIndexFolder()
                    }

                    body: [
                        Column {
                            visible: indexFolderRow.moving
                            width: parent.width
                            spacing: 6

                            Text {
                                text: qsTr("正在移动… %1%，期间可以照常搜索").arg(Math.max(0, window.editor.indexMoveProgress))
                                color: Theme.subtext
                                font.pixelSize: Theme.fontCaption
                            }
                            Rectangle { // how far
                                width: parent.width
                                height: 4
                                radius: Theme.progressRadius
                                color: Theme.track

                                Rectangle {
                                    width: parent.width * Math.max(0, window.editor.indexMoveProgress) / 100
                                    height: parent.height
                                    radius: Theme.progressRadius
                                    color: Theme.accent

                                    Behavior on width { NumberAnimation { duration: 150 } }
                                }
                            }
                        },
                        Text {
                            visible: !indexFolderRow.moving && window.editor.indexFolderProblem.length > 0
                            width: parent.width
                            text: window.editor.indexFolderProblem
                            textFormat: Text.PlainText
                            color: Theme.danger
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        },
                        Text { // a hint, not a warning
                            visible: !indexFolderRow.moving && window.editor.indexFolderNote.length > 0
                            width: parent.width
                            text: window.editor.indexFolderNote
                            textFormat: Text.PlainText
                            color: Theme.subtext
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        }
                    ]
                }

                SettingRow {
                    title: qsTr("数据文件夹")
                    keywords: qsTr("日志;记录;log;AppData").split(";")
                    description: qsTr("搜索记录、剪贴板历史和日志") + "\n" + window.editor.dataFolder

                    FlatButton {
                        dpr: window.dpr
                        text: qsTr("打开")
                        glyph: "" // FolderOpen
                        onClicked: window.editor.openDataFolder()
                    }
                }

                SettingRow {
                    title: qsTr("诊断日志")
                    keywords: qsTr("诊断;日志;索引慢;排查;反馈;显示;字体;错字;乱码;截图;光标;指针;卡顿;diagnostics;log;capture;cursor").split(";")
                    tip: qsTr("导出后会打开文件夹，把 WinShun-diagnostics.zip 发给开发者即可。包含索引耗时和错误、截图的耗时和卡顿、鼠标指针设置、界面显示和字体的状态，可能含文件路径；不含设置、剪贴板或文档正文。界面显示不对时先导出再重启，重启后就查不到了。诊断记录最多 3 MB，过期自动清理；诊断包只保留一份")
                    description: qsTr("导出一个压缩包发给开发者，用来查问题")
                                 + (window.editor.diagnosticsStatus.length > 0 ? "\n" + window.editor.diagnosticsStatus : "")

                    FlatButton {
                        dpr: window.dpr
                        text: window.editor.diagnosticsBusy ? qsTr("正在导出…") : qsTr("导出诊断日志")
                        enabled: !window.editor.diagnosticsBusy
                        glyph: ""
                        onClicked: window.editor.exportDiagnostics()
                    }
                }

                SettingRow { // GitHub #643
                    objectName: "removePortableRow"
                    shown: window.editor.removedByDeleting
                    title: qsTr("删除便携版")
                    keywords: qsTr("卸载;删除;清理;残留;注册表;右键菜单;绿色版;uninstall;remove;clean;registry;context menu;portable").split(";")
                    description: qsTr("删掉文件夹之前点一下，把右键菜单、开机启动等从系统里清掉")

                    FlatButton {
                        dpr: window.dpr
                        id: removePortableButton

                        property bool confirming: false

                        objectName: "removePortableButton"
                        text: confirming ? qsTr("会退出 Win顺，再点一次") : qsTr("清理并退出")
                        onClicked: {
                            if (confirming) {
                                confirming = false
                                window.editor.cleanUpAndQuit()
                            } else {
                                confirming = true
                                removePortableTimer.restart()
                            }
                        }

                        Timer {
                            id: removePortableTimer
                            interval: 4000
                            onTriggered: removePortableButton.confirming = false
                        }
                    }
                }

                SettingRow {
                    title: qsTr("恢复默认设置")
                    keywords: qsTr("重置;默认;reset").split(";")
                    description: qsTr("所有设置回到刚安装时的样子")

                    FlatButton {
                        dpr: window.dpr
                        id: resetButton

                        property bool confirming: false

                        text: confirming ? qsTr("确定要恢复吗？再点一次") : qsTr("恢复默认")
                        enabled: !window.editor.isDefault
                        onClicked: {
                            if (confirming) {
                                window.editor.restoreDefaults()
                                confirming = false
                            } else {
                                confirming = true
                                resetTimer.restart()
                            }
                        }

                        Timer {
                            id: resetTimer
                            interval: 4000
                            onTriggered: resetButton.confirming = false
                        }
                    }
                }
            }
            // </page general>
                } }
            }

            PageSlot {
                id: keysSlot
                index: window.keysPage
                host: settingsContext
                whole: item !== null && shortcutModel.count >= window.shortcutSections.length
                content: Component { SettingsPage {
                    host: settingsContext
                    parts: ({ hotkeyRow: hotkeyRow, panelHotkeyRow: panelHotkeyRow, settingsHotkeyRow: settingsHotkeyRow })
                    recordingHotkey: hotkeyRecorder.recording || panelHotkeyRecorder.recording || settingsHotkeyRecorder.recording
                    onResetForReopen: {
                        hotkeyRecorder.stop()
                        panelHotkeyRecorder.stop()
                        settingsHotkeyRecorder.stop()
                        doubleCtrlAppInput.clear()
                    }
            // <page keys>
            SettingsSection {
                page: window.keysPage
                tab: 0
                width: parent.width
                title: qsTr("双击修饰键呼出")
                glyph: "\uE765"

                SettingRow {
                    title: qsTr("双击 Ctrl、Alt 或 Shift 打开")
                    keywords: qsTr("双击;连按;呼出;唤出;double ctrl;double alt;double shift").split(";")
                    unlocks: [doubleTapActionRow, doubleCtrlKeyRow, gamesRow, fullScreenRow, doubleCtrlAppsRow]
                    description: qsTr("连按两下 %1，执行下方选择的动作").arg(window.tapKey)
                    tip: window.tapKey === "Shift"
                         ? qsTr("输入法用 Shift 切换中英文时，双击会切换两次并回到原状态。管理员或部分输入法窗口中需要 Win顺 服务支持")
                         : qsTr("管理员或部分输入法窗口中需要 Win顺 服务支持")

                    ScopeTabs {
                        labels: ["Ctrl", "Alt", "Shift", qsTr("关闭")]
                        current: !window.editor.doubleCtrl ? 3 : Math.max(0, ["ctrl", "alt", "shift"].indexOf(window.editor.doubleTapKey))
                        onActivated: (index) => {
                            if (index < 3)
                                window.editor.doubleTapKey = ["ctrl", "alt", "shift"][index]
                            window.editor.doubleCtrl = index < 3
                        }
                    }
                }

                SettingRow { // GitHub #695: said only while it is so
                    id: doubleTapNoteRow
                    objectName: "doubleTapNoteRow"
                    sub: true
                    shown: window.editor.doubleTapNote.length > 0
                    title: qsTr("管理员窗口里双击没反应")
                    description: window.editor.doubleTapNote
                    keywords: qsTr("管理员;任务管理器;注册表;没反应;提权;索引服务;admin;task manager;registry").split(";")

                    FlatButton {
                        dpr: window.dpr
                        text: qsTr("查看索引服务")
                        onClicked: window.showPlace("indexService")
                    }
                }

                SettingRow {
                    id: doubleTapActionRow
                    sub: true
                    shown: window.editor.doubleCtrl
                    title: qsTr("双击后做什么")
                    description: qsTr("每个双击键只执行一个动作。列表只显示支持此功能的已启用插件；原组合键仍可使用")
                    keywords: qsTr("剪贴板;截图;插件;双击;动作;clipboard;plugin;double tap").split(";")

                    ChoiceBox {
                        id: doubleTapActionPicker
                        objectName: "doubleTapActionPicker"
                        implicitWidth: 280
                        implicitHeight: 36
                        model: window.editor.doubleTapActions
                        textRole: "text"
                        valueRole: "value"
                        currentIndex: window.editor.doubleTapActions.findIndex(action => action.value === window.editor.doubleTapAction)
                        onActivated: window.editor.doubleTapAction = currentValue
                        Accessible.name: qsTr("双击后做什么")
                        dpr: window.dpr
                        leftPadding: 12
                        contentItem: Text {
                            text: doubleTapActionPicker.displayText
                            font: doubleTapActionPicker.font
                            color: doubleTapActionPicker.palette.buttonText
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                        }
                        Connections {
                            target: doubleTapActionPicker.popup
                            function onOpened() { window.frame.addPopup(doubleTapActionPicker.popup.background) }
                        }
                    }
                }

                SettingRow {
                    id: doubleCtrlKeyRow
                    sub: true
                    shown: window.editor.doubleCtrl
                    title: qsTr("用哪个 %1").arg(window.tapKey)
                    keywords: qsTr("左 Ctrl;右 Ctrl;左 Alt;右 Alt;左 Shift;右 Shift;左边;右边;冲突;PowerToys;查找鼠标;left ctrl;right ctrl;left alt;right alt;left shift;right shift").split(";").concat("Pulse")
                    description: qsTr("同一个 %1 连按两下才算。和别的软件撞了时，可以只用一边").arg(window.tapKey)
                    bodyShown: window.editor.doubleCtrlClash.length > 0 || window.editor.pulseCtrlClash

                    ScopeTabs {
                        labels: [qsTr("左右都行"), qsTr("左 %1").arg(window.tapKey), qsTr("右 %1").arg(window.tapKey)]
                        current: Math.max(0, ["both", "left", "right"].indexOf(window.editor.doubleCtrlKey))
                        onActivated: (index) => window.editor.doubleCtrlKey = ["both", "left", "right"][index]
                    }

                    body: [
                        // PowerToys' Find My Mouse comes on the same double tap: say so, one click away from the other side.
                        Grid {
                            readonly property string other: window.editor.doubleCtrlClash === "left" ? "right" : "left"
                            // Beside a long button (Russian, the window narrow) the words had a sliver: under them then.
                            readonly property real beside: width - clashButton.width - columnSpacing
                            visible: window.editor.doubleCtrlClash.length > 0
                            width: parent.width
                            columns: beside >= 220 ? 2 : 1
                            columnSpacing: 8
                            rowSpacing: 6
                            verticalItemAlignment: Grid.AlignVCenter

                            Text {
                                width: Math.min(implicitWidth, parent.columns === 2 ? parent.beside : parent.width)
                                text: window.editor.doubleCtrlClash === "left"
                                      ? qsTr("PowerToys 的“查找鼠标”也是双击左 Ctrl，两边会一起出来。")
                                      : qsTr("PowerToys 的“查找鼠标”也是双击右 Ctrl，两边会一起出来。")
                                color: Theme.subtext
                                font.pixelSize: Theme.fontCaption
                                wrapMode: Text.Wrap
                            }
                            FlatButton {
                                dpr: window.dpr
                                id: clashButton
                                text: parent.other === "right" ? qsTr("Win顺 改用右 Ctrl") : qsTr("Win顺 改用左 Ctrl")
                                onClicked: window.editor.doubleCtrlKey = parent.other
                            }
                        },
                        // Pulse's quick search comes on either Ctrl: no side of ours keeps clear of it.
                        Text {
                            objectName: "pulseCtrlClash"
                            visible: window.editor.pulseCtrlClash
                            width: parent.width
                            text: qsTr("Pulse 的全局搜索也是双击 Ctrl，两边会一起出来。可在 Pulse 设置里关掉“连按两次 Ctrl 呼出”，或给 Win顺 换个键。")
                            color: Theme.subtext
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        }
                    ]
                }

                SettingRow {
                    id: gamesRow
                    sub: true
                    shown: window.anyDoubleTap
                    title: qsTr("玩游戏时不响应双击 %1").arg(window.tapKeys)
                    keywords: qsTr("游戏;蹲下;误触;game").split(";")
                    description: window.tapKeys.indexOf("Ctrl") < 0 ? qsTr("游戏全屏或藏起鼠标时不打开，免得误触")
                                                                    : qsTr("游戏全屏或藏起鼠标时不打开，免得蹲下时误触")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.doubleCtrlPauseInGames
                        onToggled: (on) => window.editor.doubleCtrlPauseInGames = on
                    }
                }

                SettingRow {
                    id: fullScreenRow
                    sub: true
                    shown: window.anyDoubleTap
                    title: qsTr("任何程序全屏时都不响应双击 %1").arg(window.tapKeys)
                    keywords: qsTr("全屏;视频;幻灯片;误触;fullscreen").split(";")
                    description: qsTr("看视频、放幻灯片时也不打开")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.doubleCtrlPauseInFullScreen
                        onToggled: (on) => window.editor.doubleCtrlPauseInFullScreen = on
                    }
                }

                SettingRow {
                    id: doubleCtrlAppsRow
                    sub: true
                    shown: window.anyDoubleTap
                    title: qsTr("在这些程序里不响应双击 %1").arg(window.tapKeys)
                    keywords: qsTr("排除;程序;游戏;exe").split(";")
                    values: window.editor.doubleCtrlExcludedApps
                    description: qsTr("没被认出来的游戏，可以加在这里")

                    body: [
                        Flow {
                            width: parent.width
                            spacing: 6

                            Repeater {
                                model: window.editor.doubleCtrlExcludedApps

                                delegate: Chip {
                                    required property int index
                                    required property string modelData
                                    text: modelData
                                    marked: doubleCtrlAppsRow.valueFound(modelData)
                                    onRemoveClicked: window.editor.removeDoubleCtrlExcludedApp(index)
                                }
                            }
                        },
                        Row {
                            spacing: 8

                            InputBox {
                                dpr: window.dpr
                                id: doubleCtrlAppInput
                                width: 300
                                placeholder: qsTr("输入程序文件名，例如 TheFinals.exe")
                                onAccepted: if (window.editor.addDoubleCtrlExcludedApp(text)) clear()
                            }
                            FlatButton {
                                dpr: window.dpr
                                text: qsTr("添加")
                                enabled: doubleCtrlAppInput.text.trim().length > 0
                                onClicked: if (window.editor.addDoubleCtrlExcludedApp(doubleCtrlAppInput.text))
                                               doubleCtrlAppInput.clear()
                            }
                        }
                    ]
                }
            }

            SettingsSection {
                page: window.keysPage
                tab: 0
                width: parent.width
                title: qsTr("全局组合键与连按行为")
                glyph: "\uE92E"

                SettingRow {
                    id: hotkeyRow
                    title: qsTr("快捷键")
                    keywords: qsTr("热键;组合键;hotkey;shortcut").split(";")
                    values: [window.editor.hotkey]
                    description: qsTr("另设一个组合键打开搜索框，例如 Alt+Space")

                    FlatButton {
                        dpr: window.dpr
                        visible: window.editor.hotkey.length > 0 && !hotkeyRecorder.recording
                        flat: true
                        text: qsTr("清除")
                        onClicked: window.editor.hotkey = ""
                    }
                    HotkeyRecorder {
                        id: hotkeyRecorder
                        hotkey: window.editor.hotkey
                        onRecorded: (hotkey) => window.editor.hotkey = hotkey
                    }

                    body: Text {
                        visible: window.editor.hotkeyError.length > 0
                        width: parent.width
                        text: window.editor.hotkeyError
                        color: Theme.danger
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                    }
                }

                SettingRow {
                    id: panelHotkeyRow
                    title: qsTr("直接打开搜索面板")
                    description: qsTr("一个组合键打开完整搜索面板并聚焦搜索框，例如 Ctrl+Alt+F")
                    keywords: qsTr("完整窗口;面板;全局;热键;快捷键;full search;panel;hotkey").split(";")
                    values: [window.editor.panelHotkey]
                    FlatButton {
                        dpr: window.dpr
                        visible: window.editor.panelHotkey.length > 0 && !panelHotkeyRecorder.recording
                        flat: true
                        text: qsTr("清除")
                        onClicked: window.editor.panelHotkey = ""
                    }
                    HotkeyRecorder {
                        id: panelHotkeyRecorder
                        objectName: "panelHotkeyRecorder"
                        hotkey: window.editor.panelHotkey
                        onRecorded: hotkey => window.editor.panelHotkey = hotkey
                    }
                    body: Text {
                        visible: window.editor.panelHotkeyError.length > 0
                        width: parent.width
                        text: window.editor.panelHotkeyError
                        color: Theme.danger
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                    }
                }

                SettingRow {
                    id: settingsHotkeyRow
                    title: qsTr("打开设置")
                    description: qsTr("一个组合键打开 Win顺 设置，再次按下可关闭，例如 Alt+X")
                    keywords: qsTr("设置;偏好;全局;热键;快捷键;settings;preferences;hotkey").split(";")
                    values: [window.editor.settingsHotkey]
                    FlatButton {
                        dpr: window.dpr
                        visible: window.editor.settingsHotkey.length > 0 && !settingsHotkeyRecorder.recording
                        flat: true
                        text: qsTr("清除")
                        onClicked: window.editor.settingsHotkey = ""
                    }
                    HotkeyRecorder {
                        id: settingsHotkeyRecorder
                        objectName: "settingsHotkeyRecorder"
                        hotkey: window.editor.settingsHotkey
                        onRecorded: hotkey => window.editor.settingsHotkey = hotkey
                    }
                    body: Text {
                        visible: window.editor.settingsHotkeyError.length > 0
                        width: parent.width
                        text: window.editor.settingsHotkeyError
                        color: Theme.danger
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                    }
                }

                // The capture's own hotkey is recorded on its card (插件 › 截图);
                // here so that whoever looks among the hotkeys finds it.
                SettingRow {
                    objectName: "captureHotkeyRow"
                    title: qsTr("截图的快捷键")
                    keywords: qsTr("截图;截屏;快捷键;热键;F1;PrtScn;PixPin;Snipaste;screenshot").split(";")
                    values: window.editor.screenshotHotkeys
                    description: !window.editor.screenshotInstalled ? qsTr("截图是可选插件：在“插件”的插件库里安装，再录一个快捷键，例如 F1")
                               : !window.editor.screenshotHistory ? qsTr("截图插件还没打开：在“插件”的截图卡片上打开，再录一个快捷键，例如 F1")
                               : window.editor.screenshotHotkeys.length > 0 ? qsTr("现在是 %1，在“插件”的截图卡片上改；贴图等其他快捷键也在那里").arg(window.editor.screenshotHotkeys.join(" / "))
                               : qsTr("还没设，在“插件”的截图卡片上录一个，例如 F1；贴图等其他快捷键也在那里")

                    FlatButton {
                        dpr: window.dpr
                        objectName: "captureHotkeyButton"
                        text: window.editor.screenshotInstalled ? qsTr("去设置") : qsTr("去插件库")
                        onClicked: window.showCaptureCard()
                    }
                }

                SettingRow {
                    title: qsTr("再次按下快捷键时")
                    keywords: qsTr("再次;两次;再按;搜索面板;展开;Ctrl+E;面板;关闭;panel;again;expand").split(";")
                    description: qsTr("搜索框已打开时再按一次呼出键的动作")
                    tip: qsTr("包括自己设的组合键，或双击 Ctrl、Alt、Shift：可直接关闭，或展开为搜索面板并保留已输入的字；面板里再按一次才关闭")

                    ScopeTabs {
                        labels: [qsTr("关闭 Win顺"), qsTr("展开为搜索面板")]
                        current: window.editor.shortcutAgain === "panel" ? 1 : 0
                        onActivated: (index) => window.editor.shortcutAgain = index === 1 ? "panel" : "close"
                    }
                }
            }

            SettingsSection {
                page: window.keysPage
                tab: 0
                width: parent.width
                title: qsTr("其他功能的快捷键")
                glyph: "ph:arrow-square-out"

                SettingsLinkRow {
                    objectName: "keysClipboardLink"
                    iconName: "clipboard-text"
                    title: qsTr("剪贴板快捷键")
                    description: {
                        const openKeys = window.clipboardOpenKeys
                        const plain = window.editor.pastePlainHotkey
                        if (openKeys.length > 0 && plain.length > 0)
                            return qsTr("打开剪贴板：%1 · 粘贴为纯文本：%2").arg(openKeys).arg(plain)
                        if (openKeys.length > 0)
                            return qsTr("打开剪贴板：%1 · 可另设粘贴为纯文本和数字键粘贴").arg(openKeys)
                        if (plain.length > 0)
                            return qsTr("粘贴为纯文本：%1 · 尚未设置剪贴板呼出键").arg(plain)
                        return qsTr("可开启 Win+V、另设组合键，或配置粘贴为纯文本与数字键")
                    }
                    destination: qsTr("剪贴板 › 快捷键")
                    targetPage: "clipboard"
                    targetPart: "clipboardWinVRow"
                }

                SettingsLinkRow {
                    objectName: "keysFolderMenuLink"
                    iconName: "folder-open"
                    title: qsTr("文件夹菜单快捷键")
                    description: window.editor.folderMenuHotkey.length > 0
                                 ? qsTr("当前为 %1 · 在文件管理器或对话框中弹出常用文件夹菜单").arg(window.editor.folderMenuHotkey)
                                 : qsTr("未设置；也可在资源管理器或桌面空白处双击或按中键弹出")
                    destination: qsTr("系统整合 › 文件夹菜单")
                    targetPage: "integration"
                    targetPart: "folderMenuHotkeyRow"
                }

                SettingsLinkRow {
                    objectName: "keysWinSLink"
                    iconName: "magnifying-glass"
                    title: qsTr("用 Win+S 打开 Win顺")
                    description: window.editor.taskbarWinS
                                 ? qsTr("已开启 · 用 Win+S 代替 Windows 自带搜索")
                                 : qsTr("未开启 · 也可在开始菜单里直接打字搜索")
                    destination: qsTr("系统整合 › 任务栏")
                    targetPage: "integration"
                    targetPart: "taskbarWinSRow"
                }
            }

            Repeater { // 按键一览: the shortcuts, a section for each group of them
                // Not made with the page: some 70 rows, when that tab is shown or
                // the search finds some of them (shortcutsWanted).
                model: shortcutModel

                delegate: SettingsSection {
                    id: shortcutSection

                    required property int index
                    readonly property var group: window.shortcutSections[index] ?? null

                    page: window.keysPage
                    tab: group?.tab ?? window.keysListTab
                    width: parent.width
                    title: group?.title ?? ""
                    note: group?.note ?? ""

                    Repeater {
                        model: shortcutSection.group?.rows ?? []

                        delegate: SettingRow {
                            id: shortcutRow

                            required property var modelData

                            title: modelData?.text ?? ""
                            keywords: [modelData?.keys ?? ""]
                            values: [modelData?.keys ?? ""]

                            Item { // the keys, as a key cap
                                anchors.verticalCenter: parent.verticalCenter
                                visible: (shortcutRow.modelData?.keys.length ?? 0) > 0
                                implicitWidth: capText.implicitWidth + 14
                                implicitHeight: Theme.keycapHeight + 4

                                Hook { // the style's key cap (Theme.keyHint): it only tells
                                    id: capPart
                                    anchors.fill: parent
                                    part: Theme.keyHint
                                    dpr: window.dpr
                                }
                                Text {
                                    id: capText
                                    anchors.centerIn: parent
                                    anchors.verticalCenterOffset: capPart.out("contentOffsetY", 0)
                                    text: shortcutRow.modelData?.keys ?? ""
                                    color: capPart.out("foreground", Theme.subtext)
                                    font.pixelSize: Theme.fontCaption
                                }
                            }
                            Text { // nothing to press: off, or not set yet
                                anchors.verticalCenter: parent.verticalCenter
                                visible: shortcutRow.modelData?.keys.length === 0
                                text: qsTr("未设置")
                                color: Theme.faint
                                font.pixelSize: Theme.fontCaption
                            }
                            FlatButton {
                                dpr: window.dpr
                                anchors.verticalCenter: parent.verticalCenter
                                visible: (shortcutRow.modelData?.setting ?? null) !== null
                                text: qsTr("去设置")
                                onClicked: {
                                    const target = shortcutRow.modelData.setting
                                    if (target.capture)
                                        window.showCaptureCard()
                                    else if (target.part)
                                        window.showPart(target.page, target.part)
                                    else
                                        window.showSetting(target.page, target.tab)
                                }
                            }
                        }
                    }
                }
            }
            // </page keys>
                } }
            }

            PageSlot {
                id: appearanceSlot
                index: window.appearancePage
                host: settingsContext
                content: Component { SettingsPage {
                    host: settingsContext
                    parts: ({ uiSizeRow: uiSizeRow })
            // <page appearance>
            SettingsSection {
                page: window.appearancePage
                width: parent.width
                title: qsTr("主题与窗口质感")
                glyph: "\uE790"

                SettingRow {
                    title: qsTr("主题")
                    keywords: qsTr("跟随系统;浅色;深色;暗色;暗黑;夜间;黑色;白色;dark;light").split(";")
                    description: qsTr("“跟随系统”时随 Windows 的浅色、深色模式切换")

                    body: Row {
                        id: themeCards

                        readonly property var modes: ["system", "light", "dark"]
                        readonly property var labels: [qsTr("跟随系统"), qsTr("浅色"), qsTr("深色")]

                        width: parent.width
                        spacing: 14

                        Repeater {
                            id: themeRepeater
                            model: themeCards.modes

                            delegate: ThemeCard {
                                required property int index
                                required property string modelData

                                width: Math.min(196, (themeCards.width - themeCards.spacing * 2) / 3)
                                dpr: window.dpr
                                mode: modelData
                                label: themeCards.labels[index]
                                selected: window.editor.theme === modelData
                                onActivated: if (!selected) oldLook.change(() => window.editor.theme = modelData)
                                Keys.onLeftPressed: themeRepeater.itemAt(Math.max(0, index - 1)).forceActiveFocus()
                                Keys.onRightPressed: themeRepeater.itemAt(Math.min(2, index + 1)).forceActiveFocus()
                            }
                        }
                    }
                }

                SettingRow {
                    title: qsTr("界面风格")
                    keywords: qsTr("风格;外观;样式;皮肤;精修原生;品牌色彩;轻拟物;拟物;质感;液态玻璃;玻璃;Fluent;Liquid Glass;style;skin;look").split(";")
                    description: qsTr("所有窗口的样子；浅色、深色仍按上面的主题")

                    body: Flow {
                        id: styleCards

                        readonly property var styles: ["fluent", "brand", "tactile", "liquid"]
                        readonly property var labels: [qsTr("精修原生"), qsTr("品牌色彩"), qsTr("轻拟物质感"), qsTr("液态玻璃")]
                        readonly property int columns: width >= 586 ? 4 : 2

                        width: parent.width
                        spacing: 14

                        Repeater {
                            id: styleRepeater
                            model: styleCards.styles

                            delegate: ThemeCard {
                                required property int index
                                required property string modelData

                                objectName: "styleCard_" + modelData
                                width: Math.min(196, (styleCards.width - styleCards.spacing * (styleCards.columns - 1)) / styleCards.columns)
                                dpr: window.dpr
                                look: Theme.lookFor(modelData)
                                label: styleCards.labels[index]
                                selected: window.editor.uiStyle === modelData
                                onActivated: if (!selected) oldLook.change(() => window.editor.uiStyle = modelData)
                                Keys.onLeftPressed: styleRepeater.itemAt(Math.max(0, index - 1)).forceActiveFocus()
                                Keys.onRightPressed: styleRepeater.itemAt(Math.min(styleCards.styles.length - 1, index + 1)).forceActiveFocus()
                                Keys.onUpPressed: styleRepeater.itemAt(Math.max(0, index - styleCards.columns)).forceActiveFocus()
                                Keys.onDownPressed: styleRepeater.itemAt(Math.min(styleCards.styles.length - 1, index + styleCards.columns)).forceActiveFocus()
                            }
                        }
                    }
                }

                SettingRow {
                    id: seasonalThemeRow
                    objectName: "seasonalThemeRow"
                    shown: SystemTheme.seasonalCalendarHoliday.length > 0
                    title: qsTr("节日装饰")
                    unlocks: [seasonalFullThemeRow]
                    description: SystemTheme.seasonalCalendarHoliday === "spring" ? qsTr("春节期间在搜索框展示瑞羊帽 Logo、宫灯、丝绸与小瑞羊，过节自动隐藏") : qsTr("圣诞节期间在搜索框展示圣诞帽 Logo、挂饰、彩带与麋鹿，过节自动隐藏")
                    keywords: qsTr("节日;圣诞;春节;羊年;萌宠;小羊;麋鹿;装饰;主题;holiday;seasonal;christmas;spring").split(";")
                    ToggleSwitch {
                        dpr: window.dpr; objectName: "seasonalThemeToggle"
                        checked: window.editor.seasonalTheme !== "off"
                        onToggled: (on) => oldLook.change(() => window.editor.seasonalTheme = on ? "auto" : "off")
                    }
                }
                SettingRow {
                    id: seasonalFullThemeRow
                    objectName: "seasonalFullThemeRow"
                    sub: true
                    shown: SystemTheme.seasonalCalendarHoliday.length > 0 && window.editor.seasonalTheme !== "off"
                    title: qsTr("完整节日主题")
                    description: SystemTheme.seasonalCalendarHoliday === "spring" ? qsTr("同时切换为暖色春节瑞金主题，过节自动恢复原界面风格") : qsTr("同时切换为暖色圣诞暖冬主题，过节自动恢复原界面风格")
                    keywords: qsTr("完整主题;圣诞主题;春节主题;暖色;节日配色;seasonal;theme;christmas;spring").split(";")
                    ToggleSwitch {
                        dpr: window.dpr; objectName: "seasonalFullThemeToggle"
                        checked: window.editor.seasonalFullTheme
                        onToggled: (on) => oldLook.change(() => window.editor.seasonalFullTheme = on)
                    }
                }

                SettingRow {
                    id: transparencyRow
                    shown: SystemTheme.backdropSystem // not on Windows 10
                    title: qsTr("透明效果")
                    unlocks: [glassTransparencyRow, glassClarityRow]
                    keywords: qsTr("云母;Mica;毛玻璃;亚克力;半透明;壁纸;transparency").split(";")
                    description: !Theme.backdropCapable
                                 ? qsTr("当前界面风格的窗口不透明；可切换到精修原生、品牌色彩或液态玻璃")
                                 : !SystemTheme.backdropAvailable
                                 ? qsTr("需要把“常规”里的界面绘制方式设为“显卡加速”")
                                 : !SystemTheme.materials
                                 ? qsTr("要先打开 Windows 设置里的“透明效果”")
                                 : SystemTheme.energySaver // #690
                                 ? qsTr("节能模式开着，Windows 可能暂时不画透明效果，关掉节能模式后恢复")
                                 : Theme.style === "liquid"
                                 ? qsTr("使用系统亚克力模糊窗口背后的内容；关闭后保留实色玻璃质感")
                                 : qsTr("窗口背景透出桌面壁纸的颜色（云母效果）")

                    FlatButton {
                        objectName: "appearanceRendererButton"
                        dpr: window.dpr
                        visible: Theme.backdropCapable && !SystemTheme.backdropAvailable
                        flat: true
                        text: qsTr("去设置")
                        trailingGlyph: "\uE76C"
                        onClicked: window.showPart(window.generalPage, "rendererRow")
                    }
                    ScopeTabs {
                        enabled: SystemTheme.backdropAvailable && Theme.backdropCapable
                        opacity: enabled ? 1 : 0.4
                        labels: [qsTr("关"), qsTr("开")]
                        current: Math.max(0, window.transparencies.indexOf(window.editor.transparency))
                        onActivated: (index) => window.editor.transparency = window.transparencies[index]
                    }
                    FlatButton {
                        visible: window.editor.uiStyle === "liquid" && window.editor.transparency === "on"
                        enabled: window.editor.glassTransparency !== 50 || window.editor.glassClarity !== 50
                        text: qsTr("恢复默认")
                        onClicked: window.editor.resetGlassAppearance()
                    }
                }

                SettingRow {
                    id: glassTransparencyRow
                    objectName: "glassTransparencyRow"
                    sub: true
                    shown: SystemTheme.backdropSystem && window.editor.uiStyle === "liquid" && window.editor.transparency === "on"
                    title: qsTr("透明程度")
                    description: qsTr("越高越通透，搜索栏、状态栏和结果一起变")
                    keywords: qsTr("透明度;通透;玻璃;搜索栏;状态栏;顶栏;底栏;白色;opacity;transparency;glass").split(";")
                    SettingSlider {
                        objectName: "glassTransparencyControl"
                        label: glassTransparencyRow.title
                        enabled: SystemTheme.backdropAvailable && SystemTheme.materials
                        value: window.editor.glassTransparency
                        onPreviewed: (value) => window.editor.previewGlassAppearance(value, window.editor.glassClarity)
                        onCommitted: (value) => window.editor.glassTransparency = value
                    }
                }

                SettingRow {
                    id: glassClarityRow
                    objectName: "glassClarityRow"
                    sub: true
                    shown: glassTransparencyRow.shown
                    title: qsTr("卡片清晰度")
                    description: qsTr("越高，卡片的底色越实，更容易阅读")
                    keywords: qsTr("清晰度;卡片;玻璃;clarity;surface;glass").split(";")
                    SettingSlider {
                        objectName: "glassClarityControl"
                        label: glassClarityRow.title
                        enabled: SystemTheme.backdropAvailable && SystemTheme.materials
                        value: window.editor.glassClarity
                        onPreviewed: (value) => window.editor.previewGlassAppearance(window.editor.glassTransparency, value)
                        onCommitted: (value) => window.editor.glassClarity = value
                    }
                }

                SettingRow {
                    title: qsTr("圆角", "appearance setting")
                    keywords: qsTr("圆角;直角;方角;尖角;Win10;Windows 10;win10风格;经典;corner;rounded;square").split(";")
                    description: SystemTheme.nativeWindowBorder
                        ? qsTr("直角时窗口、菜单、按钮和输入框都不带圆角，和 Windows 10 一样")
                        : qsTr("只影响按钮、输入框和卡片；Windows 10 上窗口和菜单外框固定为直角")

                    ScopeTabs {
                        readonly property var corners: ["round", "square"]
                        labels: [qsTr("圆角"), qsTr("直角")]
                        current: Math.max(0, corners.indexOf(window.editor.corners))
                        onActivated: (index) => window.editor.corners = corners[index]
                    }
                }

                SettingRow { // GitHub #412
                    id: searchShadowRow
                    // 浅 is a rounded window's lighter shadow: a square one has none at all.
                    readonly property bool light: SystemTheme.nativeWindowBorder && window.editor.corners === "round"
                    title: qsTr("搜索框阴影")
                    description: light ? qsTr("“浅”阴影更小更淡；“无”不显示阴影，搜索框随之变成直角")
                                       : qsTr("“无”时搜索框周围不显示阴影")
                    tip: light ? qsTr("Windows 只给带阴影的窗口画圆角。搜索面板和其他窗口照常有阴影") : qsTr("搜索面板和其他窗口照常有阴影")
                    keywords: qsTr("阴影;投影;影子;黑边;发黑;搜索框;搜索窗口;shadow;drop shadow").split(";")

                    ScopeTabs {
                        objectName: "searchShadowTabs"
                        readonly property var shadows: searchShadowRow.light ? ["standard", "light", "none"] : ["standard", "none"]
                        readonly property string shown: window.editor.searchShadow === "light" && !searchShadowRow.light
                            ? "none" : window.editor.searchShadow // the same as none here
                        labels: searchShadowRow.light ? [qsTr("标准"), qsTr("浅"), qsTr("无")] : [qsTr("标准"), qsTr("无")]
                        current: Math.max(0, shadows.indexOf(shown))
                        onActivated: (index) => window.editor.searchShadow = shadows[index]
                    }
                }
            }

            SettingsSection {
                page: window.appearancePage
                width: parent.width
                title: qsTr("尺寸与布局")
                glyph: "\uE740"

                SettingRow {
                    title: qsTr("界面字体")
                    stackControl: width < 600
                    keywords: qsTr("字体;雅黑;普惠体;清晰;font;typeface;YaHei").split(";")
                    values: [window.editor.uiFont]
                    description: window.editor.uiFontAvailable
                        ? qsTr("可在列表里查找名称，示例即时预览；重启后应用")
                        : qsTr("此电脑未安装“%1”，暂用默认字体").arg(window.editor.uiFont)
                    FontPicker {
                        frame: window.frame
                        families: window.editor.uiFonts
                        selectedFamily: window.editor.uiFont
                        onChosen: family => window.editor.uiFont = family
                    }
                    body: Item {
                        width: parent.width
                        height: Math.max(fontSample.implicitHeight, fontRestart.visible ? fontRestart.height : 0)
                        Text {
                            id: fontSample
                            objectName: "uiFontSample"
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - (fontRestart.visible ? fontRestart.width + 16 : 0)
                            text: qsTr("文件搜索 · 剪贴板 · 设置  WinShun 0123456789")
                            color: Theme.text
                            font.pixelSize: Theme.fontBody
                            font.family: window.editor.uiFontPreview
                            wrapMode: Text.Wrap
                        }
                        FlatButton {
                            id: fontRestart
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            visible: window.editor.fontRestartRequired
                            text: qsTr("重启后应用")
                            onClicked: window.editor.restart()
                        }
                    }
                }

                SettingRow {
                    id: uiSizeRow
                    title: qsTr("界面大小")
                    keywords: qsTr("缩放;大小;字号;字体大小;行高;密集;紧凑;宽松;一行;小字;Ctrl++;Ctrl+-;Ctrl+0;scale;size;zoom;font;dense;compact").split(";")
                    description: qsTr("搜索框、搜索面板、设置窗口、剪贴板和对话框旁搜索框的文字与行高；也可按 Ctrl++ / Ctrl+- / Ctrl+0 快速切换。密集是每条结果一行的小字")

                    ScopeTabs {
                        readonly property var sizes: ["dense", "compact", "standard", "roomy"]
                        labels: [qsTr("密集"), qsTr("紧凑"), qsTr("标准"), qsTr("宽松")]
                        current: Math.max(0, sizes.indexOf(window.editor.uiSize))
                        onActivated: (index) => window.editor.uiSize = sizes[index]
                    }

                    body: AppearancePreview { width: parent.width }
                }

                SettingsLinkRow {
                    objectName: "appearanceClipboardSizeLink"
                    sub: true
                    iconName: "clipboard-text"
                    title: qsTr("剪贴板可单独设置大小")
                    description: {
                        const labels = {
                            follow: qsTr("跟随界面大小"),
                            dense: qsTr("密集"),
                            compact: qsTr("紧凑"),
                            standard: qsTr("标准"),
                            roomy: qsTr("宽松")
                        }
                        return qsTr("当前：%1").arg(labels[window.editor.clipboardUiSize] ?? qsTr("跟随界面大小"))
                    }
                    destination: qsTr("剪贴板 › 剪贴板大小")
                    targetPage: "clipboard"
                    targetPart: "clipboardUiSizeRow"
                }

                SettingRow {
                    title: qsTr("搜索框宽度")
                    keywords: qsTr("宽度;加宽;拉宽;调宽;变宽;窄;文件名太长;显示不全;width;wide").split(";")
                    description: qsTr("可拖动搜索框左右边缘调宽，双击边缘恢复默认")
                    tip: qsTr("文件名仍显示不全时，鼠标悬停在该行上会显示完整名称和路径")

                    FlatButton {
                        dpr: window.dpr
                        text: qsTr("恢复默认宽度")
                        enabled: window.editor.launcherWidthSet
                        onClicked: window.editor.resetLauncherWidth()
                    }
                }

                SettingRow {
                    title: qsTr("搜索框显示行数")
                    keywords: qsTr("行数;高度;加高;变高;结果数;条数;显示更多;rows;height;results").split(";")
                    description: qsTr("结果超过这个行数时滚动查看，可填 4–20 行，默认 8 行；屏幕下方放不下时自动减少")

                    InputBox {
                        objectName: "maxRowsInput"
                        dpr: window.dpr
                        anchors.verticalCenter: parent.verticalCenter
                        width: 80
                        horizontalAlignment: TextInput.AlignHCenter
                        text: String(window.editor.maxRows)
                        Accessible.name: qsTr("搜索框显示行数")
                        validator: IntValidator { bottom: 1; top: 20 }
                        onEditingFinished: {
                            const rows = parseInt(text, 10)
                            if (rows > 0)
                                window.editor.maxRows = rows
                            text = Qt.binding(() => String(window.editor.maxRows))
                        }
                    }
                }

                SettingRow { // GitHub #401
                    title: qsTr("记住辅助窗口大小")
                    description: qsTr("设置、截图设置和图片文字搜索窗口按你上次拖出的大小打开，上次最大化的仍然最大化。关掉后每次启动都用默认大小，已记住的大小会清除")
                    tip: qsTr("双击这些窗口的边框，随时恢复默认大小；搜索框默认以小窗、面板或全屏打开，请在“结果列表 › 操作习惯 › 默认打开形态”里选择")
                    keywords: qsTr("记住;记住窗口大小;窗口大小;尺寸;大小;最大化;默认大小;设置窗口;搜索面板;remember;window size;size;maximize").split(";")
                    ToggleSwitch {
                        objectName: "rememberWindowSizeToggle"
                        dpr: window.dpr
                        checked: window.editor.rememberWindowSize
                        Accessible.name: qsTr("记住辅助窗口大小")
                        onToggled: (on) => window.editor.rememberWindowSize = on
                    }
                }

                SettingRow { // GitHub #445
                    id: settingsEdgeScrollRow
                    objectName: "settingsEdgeScrollRow"
                    readonly property var modes: ["off", "light", "standard", "steady"]
                    title: qsTr("设置页滚轮触边翻页")
                    keywords: qsTr("翻页;自动翻页;滚轮;触底;触顶;切页;灵敏度;误触;后退;前进;edge;scroll;page;sensitivity").split(";")
                    description: {
                        switch (window.editor.settingsEdgeScroll) {
                        case "off":
                            return qsTr("滚到顶部或底部时停在本页，不自动切到上一页或下一页")
                        case "light":
                            return qsTr("滚到头略停后继续滚约 2 格即可切页，反应更轻快")
                        case "steady":
                            return qsTr("滚到头停顿更久并继续滚约 5 格才切页，最大限度防误触")
                        default:
                            return qsTr("滚到头停顿后继续滚约 3 格切页，快速连滚不会误触发")
                        }
                    }

                    ScopeTabs {
                        objectName: "settingsEdgeScrollTabs"
                        labels: [qsTr("关闭"), qsTr("轻快"), qsTr("标准"), qsTr("稳重")]
                        current: Math.max(0, settingsEdgeScrollRow.modes.indexOf(window.editor.settingsEdgeScroll))
                        onActivated: (index) => window.editor.settingsEdgeScroll = settingsEdgeScrollRow.modes[index]
                    }
                }

                SettingRow { // GitHub #365, #377
                    title: qsTr("弹出动画")
                    description: qsTr("搜索框和剪贴板打开时轻轻滑入并淡入，关闭时淡出。关掉后立即出现、立即消失")
                    tip: qsTr("Windows 设置里关掉了“动画效果”时，始终没有动画")
                    keywords: qsTr("动画;动效;淡入;淡出;弹出;升起;过渡;拖沓;立即显示;animation;motion;fade").split(";")
                    ToggleSwitch {
                        objectName: "openAnimationToggle"
                        dpr: window.dpr
                        checked: window.editor.openAnimation
                        Accessible.name: qsTr("弹出动画")
                        onToggled: (on) => window.editor.openAnimation = on
                    }
                }

                SettingRow { // GitHub #368, #440
                    id: hoverTipsRow
                    title: qsTr("悬停提示")
                    description: qsTr("鼠标停在按钮、图标或文件夹菜单上时弹出说明；开启后可在下方按类别细分")
                    tip: qsTr("关掉后，设置里带“i”的说明照常显示；名字太长被截断时，停在上面仍会显示完整名字")
                    keywords: qsTr("悬停;提示;气泡;工具提示;说明;遮挡;tooltip;hover;tip").split(";")
                    unlocks: [hoverTipKindsRow]
                    ToggleSwitch {
                        objectName: "hoverTipsToggle"
                        dpr: window.dpr
                        checked: window.editor.hoverTips
                        Accessible.name: qsTr("悬停提示")
                        onToggled: (on) => window.editor.hoverTips = on
                    }
                }

                SettingRow { // GitHub #440
                    id: hoverTipKindsRow
                    sub: true
                    shown: window.editor.hoverTips
                    stackControl: true
                    title: qsTr("显示哪些悬停提示")
                    description: qsTr("至少保留一项；未勾选的不再弹出。截断的完整名称和设置里的“i”说明不受影响")
                    keywords: qsTr("悬停;提示;分类;界面;按钮;类型条;结果行;操作;剪贴板;文件夹菜单;路径;tooltip;hover;actions;paths").split(";")

                    ScopeTabs {
                        objectName: "hoverTipKindsTabs"
                        multiSelect: true
                        dpr: window.dpr
                        labels: [qsTr("界面与按钮"), qsTr("结果行操作"), qsTr("路径与详情")]
                        checkedIndices: {
                            const list = []
                            if (window.editor.hoverTipsInterface) list.push(0)
                            if (window.editor.hoverTipsActions) list.push(1)
                            if (window.editor.hoverTipsPaths) list.push(2)
                            return list
                        }
                        onToggled: (index, on) => {
                            if (index === 0) window.editor.hoverTipsInterface = on
                            else if (index === 1) window.editor.hoverTipsActions = on
                            else if (index === 2) window.editor.hoverTipsPaths = on
                        }
                    }
                }

                SettingRow { // with what the box looks like, where it is looked for (GitHub #185)
                    title: qsTr("纯净搜索模式")
                    description: qsTr("搜索框空着时只保留输入栏，输入后恢复结果和范围标签；右上角的搜索历史和展开按钮一直隐藏，快捷键照常可用。完整搜索窗口、文件夹内搜索和任务栏搜索不受影响")
                    keywords: qsTr("纯净;极简;空白;底栏;最近;收藏;pure;minimal").split(";")
                    ToggleSwitch {
                        objectName: "pureSearchToggle"
                        dpr: window.dpr
                        checked: window.editor.pureSearch
                        Accessible.name: qsTr("纯净搜索模式")
                        onToggled: (on) => window.editor.pureSearch = on
                    }
                }

                SettingRow { // GitHub #321
                    title: qsTr("搜索面板空着时列出全部文件")
                    description: qsTr("关掉后，搜索面板里没输入文字、也没选筛选条件时不列任何文件，输入后才显示结果")
                    keywords: qsTr("面板;完整搜索窗口;空白;默认;全部文件;不显示结果;panel;empty;everything").split(";")
                    ToggleSwitch {
                        objectName: "panelListsAllToggle"
                        dpr: window.dpr
                        checked: window.editor.panelListsAll
                        Accessible.name: qsTr("搜索面板空着时列出全部文件")
                        onToggled: (on) => window.editor.panelListsAll = on
                    }
                }

                SettingRow { // GitHub #185, #244
                    title: qsTr("范围标签")
                    keywords: qsTr("范围;全部;文件;内容;标签;合并;三合一;按钮;极简;scope;tabs").split(";")
                    description: qsTr("搜索框右边的“全部 / 文件 / 内容”：拆分成几个标签，或合并成一个按钮，点一下切到下一个")
                    tip: qsTr("两种样式下 Tab / Shift+Tab 都能切换；展开的搜索面板始终拆分显示")

                    ScopeTabs {
                        objectName: "scopeButtonChoice"
                        labels: [qsTr("拆分"), qsTr("合并")]
                        current: window.editor.scopeButton ? 1 : 0
                        onActivated: (index) => window.editor.scopeButton = index === 1
                    }
                }
            }

            SettingsSection {
                page: window.appearancePage
                width: parent.width
                title: qsTr("图标与语言")
                glyph: "\uE774"

                SettingRow {
                    title: qsTr("任务栏图标")
                    keywords: qsTr("托盘;通知区域;单色;黑白;彩色;图标;tray;icon").split(";")
                    description: qsTr("通知区域和任务栏搜索框里的图标。单色随任务栏的浅色、深色变成黑或白，和系统图标一致")

                    ScopeTabs {
                        labels: [qsTr("彩色"), qsTr("单色")]
                        current: window.editor.taskbarIcon === "mono" ? 1 : 0
                        onActivated: (index) => window.editor.taskbarIcon = index === 1 ? "mono" : "color"
                    }
                }

                SettingRow {
                    title: qsTr("语言")
                    keywords: qsTr("中文;英文;简体;language").split(";").concat(["俄文", "俄语", "Russian", "Русский"])
                    description: qsTr("跟随 Windows 显示语言，暂不支持的语言使用英文")

                    ScopeTabs { // each language in its own words
                        labels: [qsTr("跟随系统"), "简体中文", "English", "Русский"]
                        current: Math.max(0, window.languages.indexOf(window.editor.language))
                        onActivated: (index) => {
                            if (index !== current)
                                oldLook.change(() => window.editor.language = window.languages[index])
                        }
                    }
                }
            }
            // </page appearance>
                } }
            }

            PageSlot {
                id: scopeSlot
                index: window.scopePage
                host: settingsContext
                content: Component { SettingsPage {
                    host: settingsContext
                    parts: ({ foldersRow: foldersRow, networkScanRow: networkScanRow, sharesRow: sharesRow, indexAccessRow: indexAccessRow, indexServiceRow: indexServiceRow, nameInput: nameInput, userAppsSection: userAppsSection })
                    onResetForReopen: {
                        userAppsSection.resetForReopen()
                        for (const field of [nameInput, typeInput, fileNameInput, shareInput, extensionInput])
                            field.clear()
                        foldersRow.problem = ""
                        foldersRow.networkPath = ""
                        sharesRow.listedServer = ""
                        sharesRow.listedShares = []
                        sharesRow.listProblem = ""
                        sharesRow.listSignIn = false
                        sharesRow.listing = false
                        shareProblem.text = ""
                    }
            // <page scope>
            SettingsSection {
                page: window.scopePage
                tab: 0
                width: parent.width
                title: qsTr("索引范围与包含目录")
                glyph: "\uE8B7"
                note: qsTr("修改后在后台重新整理，不影响搜索。")

                SettingRow {
                    id: indexScopeRow

                    // 索引哪些地方 (GitHub #52): the chosen folders only while the
                    // disks are walked; with the index service or 管理员直读 they
                    // are read whole, and the third choice waits.
                    readonly property var scopes: ["auto", "drives", "folders"]

                    title: qsTr("索引哪些地方")
                    stackControl: width - 52 - indexScopeTabs.implicitWidth < 240
                    keywords: qsTr("索引范围;范围;整个磁盘;选中的文件夹;工作文件夹;普通用户;没有管理员权限;scope").split(";")
                    description: {
                        let what
                        switch (window.editor.indexScope) {
                        case "drives":
                            what = qsTr("索引所有固定磁盘上的文件")
                            break
                        case "folders":
                            what = qsTr("只索引下面选中的文件夹，建索引和核对都快得多")
                            break
                        default:
                            what = qsTr("没有索引服务、也没有以管理员身份运行时只索引选中的文件夹，否则索引整个磁盘")
                        }
                        return what + "\n" + window.editor.indexScopeStatus
                    }

                    ScopeTabs {
                        id: indexScopeTabs
                        labels: [qsTr("自动"), qsTr("整个磁盘"), qsTr("只索引选中的文件夹")]
                        current: Math.max(0, indexScopeRow.scopes.indexOf(window.editor.indexScope))
                        disabled: window.editor.foldersPossible ? [] : [2]
                        onActivated: (index) => window.editor.indexScope = indexScopeRow.scopes[index]
                    }
                }

                SettingRow {
                    id: foldersRow

                    // Why the last one could not be added, and the network place
                    // it was (offered for 网络共享 instead).
                    property string problem
                    property string networkPath

                    function add(text) {
                        const path = window.editor.localPath(text)
                        const problem = window.editor.addFolder(path)
                        foldersRow.problem = problem
                        foldersRow.networkPath = problem.length > 0 && window.editor.isNetworkFolder(path) ? path : ""
                        return problem.length === 0
                    }
                    function addShare(path) {
                        const problem = window.editor.addShare(path)
                        foldersRow.problem = problem
                        foldersRow.networkPath = ""
                        if (problem.length === 0)
                            window.showPage(window.scopePage, 3) // 网络共享, where it is now
                    }

                    title: qsTr("索引的文件夹")
                    keywords: qsTr("文件夹;添加文件夹;手动输入;环境变量;工作文件夹;桌面;文档;下载;立即核对;folders").split(";")
                    values: window.editor.folders.map(folder => folder.path)
                    description: window.editor.foldersInEffect
                                 ? qsTr("只有这些文件夹里的文件能搜到；可手动输入（支持 %USERPROFILE% 等环境变量）或拖入文件夹")
                                 : qsTr("普通文件夹已包含在整盘索引中；mklink 创建的链接文件夹可在这里额外添加，管理员和索引服务模式也能用。")

                    FlatButton {
                        dpr: window.dpr
                        text: qsTr("选择文件夹…")
                        glyph: "" // Add
                        onClicked: {
                            const path = window.editor.pickFolder(qsTr("选择要索引的文件夹"))
                            if (path.length > 0)
                                foldersRow.add(path)
                        }
                    }

                    body: [
                        Row {
                            width: parent.width
                            spacing: 8

                            InputBox {
                                id: indexFolderInput
                                objectName: "indexFolderInput"
                                dpr: window.dpr
                                width: parent.width - addIndexFolderButton.width - 8
                                // The paths go in as %1 and %2: lupdate drops a backslash from a QML string, and the entry would never match.
                                placeholder: qsTr("输入或粘贴文件夹路径，例如 %1 或 %2").arg("D:\\Work").arg("%USERPROFILE%\\Documents")
                                onTextChanged: if (foldersRow.problem.length > 0) { foldersRow.problem = ""; foldersRow.networkPath = "" }
                                onAccepted: if (foldersRow.add(text)) clear()
                            }
                            FlatButton {
                                id: addIndexFolderButton
                                dpr: window.dpr
                                text: qsTr("添加")
                                enabled: indexFolderInput.text.trim().length > 0
                                onClicked: if (foldersRow.add(indexFolderInput.text)) indexFolderInput.clear()
                            }
                        },
                        Text {
                            visible: window.editor.foldersInEffect && window.editor.folders.length === 0
                            width: parent.width
                            text: qsTr("还没有选文件夹：本机磁盘上的文件都搜不到")
                            color: Theme.caution
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        },
                        Row {
                            visible: foldersRow.problem.length > 0
                            width: parent.width
                            spacing: 8

                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                width: Math.min(implicitWidth, parent.width - (toShares.visible ? toShares.width + 8 : 0))
                                text: foldersRow.problem
                                textFormat: Text.PlainText
                                color: Theme.danger
                                font.pixelSize: Theme.fontCaption
                                wrapMode: Text.Wrap
                            }
                            FlatButton {
                                dpr: window.dpr
                                id: toShares
                                visible: foldersRow.networkPath.length > 0
                                text: qsTr("加到网络共享")
                                onClicked: foldersRow.addShare(foldersRow.networkPath)
                            }
                        },
                        Column { // the known folders not chosen yet, a click away
                            visible: window.editor.foldersInEffect && window.editor.commonFolders.length > 0
                            width: parent.width
                            spacing: 6

                            Text {
                                text: qsTr("常用位置，点一下添加：")
                                color: Theme.subtext
                                font.pixelSize: Theme.fontCaption
                            }
                            Flow {
                                width: parent.width
                                spacing: 6

                                Repeater {
                                    model: window.editor.commonFolders

                                    delegate: FlatButton {
                                        dpr: window.dpr
                                        required property var modelData
                                        glyph: "" // Add
                                        // Redirected to a server, as companies do: 网络共享's.
                                        text: modelData.network ? qsTr("%1（在服务器上：加到网络共享）").arg(modelData.name) : modelData.name
                                        onClicked: modelData.network ? foldersRow.addShare(modelData.path) : foldersRow.add(modelData.path)
                                    }
                                }
                            }
                        },
                        Column {
                            width: parent.width
                            spacing: 8

                            Repeater {
                                // By count: a card stays as its words change, while it is walked.
                                model: window.editor.folders.length

                                delegate: ShareCard {
                                    required property int index
                                    width: parent.width
                                    kind: "folder"
                                    share: window.editor.folders[index] ?? blank // gone, before the card goes
                                    marked: foldersRow.valueFound(share.path)
                                    onVerifyClicked: window.editor.verifyFolder(index)
                                    onRemoveClicked: {
                                        foldersRow.problem = ""
                                        window.editor.removeFolder(index)
                                    }
                                }
                            }
                        }
                    ]
                }

                SettingRow { // GitHub #532
                    id: followIndexedLinksRow
                    shown: !window.editor.foldersInEffect
                    title: qsTr("自动收录指向已索引磁盘的目录链接")
                    description: qsTr("默认只按真实位置收录，不重复显示别名路径；指向未索引磁盘或共享的链接仍会自动收录。需要个别别名路径时，在上方“索引的文件夹”单独添加即可")
                    tip: qsTr("打开后，mklink 等创建的目录联接和符号链接会同时按链接路径收录（不含系统隐藏链接、循环链接和 node_modules 等工具目录）；不额外占用目标目录句柄")
                    keywords: qsTr("链接;联接;目录链接;符号链接;别名;重复;mklink;junction;symlink;reparse").split(";")

                    ToggleSwitch {
                        objectName: "followIndexedLinksToggle"
                        dpr: window.dpr
                        checked: window.editor.followIndexedLinks
                        Accessible.name: qsTr("自动收录指向已索引磁盘的目录链接")
                        onToggled: (on) => window.editor.followIndexedLinks = on
                    }
                }

                SettingRow {
                    id: folderVerifyRow
                    sub: true

                    readonly property var hours: [1, 4, 24, 0]

                    shown: window.editor.foldersInEffect || window.editor.folders.some(folder => folder.linked)
                    title: qsTr("定时核对")
                    keywords: qsTr("核对;重新扫描;每天;每小时;定时;verify;rescan").split(";")
                    description: qsTr("把选中的文件夹重新走一遍，补上没跟上的改动；到时间后等你离开电脑一会儿再核对")
                    bodyShown: folderVerifyRow.hours.indexOf(window.editor.folderVerifyHours) < 0

                    ScopeTabs {
                        labels: [qsTr("每小时"), qsTr("每 4 小时"), qsTr("每天"), qsTr("只在启动时")]
                        current: folderVerifyRow.hours.indexOf(window.editor.folderVerifyHours)
                        onActivated: (index) => window.editor.folderVerifyHours = folderVerifyRow.hours[index]
                    }

                    body: Text { // another number, written in the file (or by AI)
                        width: parent.width
                        text: qsTr("现在是每 %n 小时一次", "", window.editor.folderVerifyHours)
                        color: Theme.subtext
                        font.pixelSize: Theme.fontCaption
                    }
                }
            }

            SettingsSection {
                page: window.scopePage
                tab: 0
                width: parent.width
                title: qsTr("排除目录")
                glyph: "\uE8F8"

                SettingRow { // GitHub #714
                    objectName: "searchOwnDataRow"
                    title: qsTr("也搜索 Win顺 自己的数据文件夹")
                    keywords: qsTr("数据目录;data;日志;剪贴板;设置文件").split(";")
                    description: qsTr("剪贴板图片、日志、设置和索引都在里面。打开后按名称能搜到，排在后面；不按内容搜，什么都没输入时的列表里也不出现")

                    ToggleSwitch {
                        objectName: "searchOwnDataSwitch"
                        dpr: window.dpr
                        checked: window.editor.searchOwnData
                        onToggled: (on) => window.editor.searchOwnData = on
                    }
                }

                SettingRow {
                    id: excludedFoldersRow
                    property string problem
                    function add(text) {
                        const problem = window.editor.addExcludedPath(text)
                        excludedFoldersRow.problem = problem
                        return problem.length === 0
                    }

                    title: qsTr("不搜索的文件夹")
                    keywords: qsTr("排除;忽略;隐藏;黑名单;手动输入;环境变量;exclude").split(";")
                    tip: qsTr("Win顺 自己的数据文件夹默认不收录：可以打开上面的开关，或在搜索框里输入它的路径临时搜一次")
                    values: window.editor.excludedPaths
                    // GitHub #351: indexed all the same for the programs asking over the Everything interface.
                    description: window.editor.everythingCompat
                        ? qsTr("这些文件夹里的内容都不出现在结果里，支持 %TEMP% 等环境变量。“让其他软件把 Win顺 当作 Everything 搜索”开着时仍建索引，其他软件照样查得到（如 Total Commander 的文件夹大小）")
                        : qsTr("这些文件夹里的内容都不出现在结果里，支持手动输入和 %TEMP% 等环境变量")

                    FlatButton {
                        dpr: window.dpr
                        text: qsTr("选择文件夹…")
                        glyph: "" // Add
                        onClicked: {
                            const path = window.editor.pickFolder(qsTr("选择不需要搜索的文件夹"))
                            if (path.length > 0)
                                excludedFoldersRow.add(path)
                        }
                    }

                    body: [
                        Row {
                            width: parent.width
                            spacing: 8

                            InputBox {
                                id: excludedFolderInput
                                objectName: "excludedFolderInput"
                                dpr: window.dpr
                                width: parent.width - addExcludedFolderButton.width - 8
                                placeholder: qsTr("输入或粘贴文件夹路径，例如 %1 或 %2").arg("D:\\Cache").arg("%TEMP%")
                                onTextChanged: if (excludedFoldersRow.problem.length > 0) excludedFoldersRow.problem = ""
                                onAccepted: if (excludedFoldersRow.add(text)) clear()
                            }
                            FlatButton {
                                id: addExcludedFolderButton
                                dpr: window.dpr
                                text: qsTr("添加")
                                enabled: excludedFolderInput.text.trim().length > 0
                                onClicked: if (excludedFoldersRow.add(excludedFolderInput.text)) excludedFolderInput.clear()
                            }
                        },
                        Text {
                            visible: excludedFoldersRow.problem.length > 0
                            width: parent.width
                            text: excludedFoldersRow.problem
                            textFormat: Text.PlainText
                            color: Theme.danger
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        },
                        Rectangle {
                        width: parent.width
                        height: Math.max(pathList.implicitHeight, 40)
                        radius: Theme.controlRadius
                        color: "transparent"
                        border.width: 1
                        border.color: Theme.cardBorder

                        Text {
                            visible: window.editor.excludedPaths.length === 0
                            anchors.centerIn: parent
                            text: qsTr("没有排除任何文件夹")
                            color: Theme.faint
                            font.pixelSize: Theme.fontCaption
                        }

                        Column {
                            id: pathList
                            width: parent.width

                            Repeater {
                                model: window.editor.excludedPaths

                                delegate: Item {
                                    id: pathRow

                                    required property int index
                                    required property string modelData
                                    readonly property string resolvedPath: window.editor.resolveEnvPath(modelData)

                                    width: pathList.width
                                    height: 42

                                    Rectangle {
                                        visible: pathRow.index > 0
                                        x: 12
                                        width: parent.width - 24
                                        height: Theme.edge(window.dpr)
                                        color: Theme.divider
                                    }
                                    Glyph {
                                        id: folderIcon
                                        x: 12
                                        anchors.verticalCenter: parent.verticalCenter
                                        glyph: "" // Folder
                                        size: 18
                                    }
                                    Text {
                                        id: excludedPathLabel
                                        anchors.left: folderIcon.right
                                        anchors.leftMargin: 10
                                        anchors.right: removePath.left
                                        anchors.rightMargin: 8
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: pathRow.modelData
                                        textFormat: Text.PlainText
                                        color: Theme.text
                                        font.pixelSize: Theme.fontBody
                                        elide: Text.ElideMiddle

                                        HoverHandler { id: excludedPathHover }
                                        HoverTip {
                                            target: excludedPathHover.hovered && pathRow.resolvedPath.length > 0 ? excludedPathLabel : null
                                            text: qsTr("当前展开为：%1").arg(pathRow.resolvedPath)
                                        }
                                    }
                                    FlatButton {
                                        dpr: window.dpr
                                        id: removePath
                                        anchors.right: parent.right
                                        anchors.rightMargin: 6
                                        anchors.verticalCenter: parent.verticalCenter
                                        implicitHeight: 32
                                        flat: true
                                        text: qsTr("移除")
                                        onClicked: {
                                            excludedFoldersRow.problem = ""
                                            window.editor.removeExcludedPath(pathRow.index)
                                        }
                                    }
                                }
                            }
                        }
                    }, Text { // some files only: by name, on the next tab (GitHub #374)
                        width: parent.width
                        wrapMode: Text.WordWrap
                        text: qsTr("只想跳过某些文件？到“名称和类型”里按文件名（可用 *）或扩展名跳过") + "  ›"
                        color: filesLink.pressed ? Theme.subtext : Theme.accent
                        font.pixelSize: Theme.fontCaption
                        font.underline: filesLink.containsMouse
                        Accessible.role: Accessible.Link
                        Accessible.name: text

                        MouseArea {
                            id: filesLink
                            anchors.fill: parent
                            anchors.margins: -4
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: window.showTab(1)
                        }
                    }]
                }
            }

            SettingsSection {
                page: window.scopePage
                tab: 1
                width: parent.width
                title: qsTr("按名称与扩展名跳过")
                glyph: "\uE71C"
                note: qsTr("修改后在后台重新整理，不影响搜索。")

                SettingRow {
                    id: excludedNamesRow
                    title: qsTr("跳过的文件夹名称")
                    keywords: qsTr("排除;忽略;文件夹名;exclude").split(";")
                    values: window.editor.excludedNames
                    description: qsTr("任何位置的同名文件夹都跳过，例如 node_modules")

                    body: [
                        Flow {
                            width: parent.width
                            spacing: 6

                            Repeater {
                                model: window.editor.excludedNames

                                delegate: Chip {
                                    required property int index
                                    required property string modelData
                                    text: modelData
                                    marked: excludedNamesRow.valueFound(modelData)
                                    onRemoveClicked: window.editor.removeExcludedName(index)
                                }
                            }
                        },
                        Row {
                            spacing: 8

                            InputBox {
                                dpr: window.dpr
                                id: nameInput
                                width: 240
                                placeholder: qsTr("输入文件夹名称，例如 build")
                                onAccepted: if (window.editor.addExcludedName(text)) clear()
                            }
                            FlatButton {
                                dpr: window.dpr
                                text: qsTr("添加")
                                enabled: nameInput.text.trim().length > 0
                                onClicked: if (window.editor.addExcludedName(nameInput.text)) nameInput.clear()
                            }
                        }
                    ]
                }
            }

            SettingsSection {
                page: window.scopePage
                tab: 1
                width: parent.width
                note: qsTr("立即生效，不用重新整理。")

                SettingRow {
                    id: excludedTypesRow
                    title: qsTr("跳过的文件类型")
                    keywords: qsTr("排除;忽略;扩展名;后缀;格式;exclude").split(";")
                    values: window.editor.excludedTypes
                    description: qsTr("这些扩展名的文件不出现在搜索结果里，例如 wbk、bak")

                    body: [
                        Flow {
                            width: parent.width
                            spacing: 6

                            Repeater {
                                model: window.editor.excludedTypes

                                delegate: Chip {
                                    required property int index
                                    required property string modelData
                                    text: modelData
                                    marked: excludedTypesRow.valueFound(modelData)
                                    onRemoveClicked: window.editor.removeExcludedType(index)
                                }
                            }
                        },
                        Row {
                            spacing: 8

                            InputBox {
                                dpr: window.dpr
                                id: typeInput
                                width: 240
                                placeholder: qsTr("例如 wbk, bak")
                                onAccepted: if (window.editor.addExcludedTypes(text)) clear()
                            }
                            FlatButton {
                                dpr: window.dpr
                                text: qsTr("添加")
                                enabled: typeInput.text.trim().length > 0
                                onClicked: if (window.editor.addExcludedTypes(typeInput.text)) typeInput.clear()
                            }
                        }
                    ]
                }

                SettingRow {
                    id: excludedFileNamesRow
                    title: qsTr("跳过的文件名")
                    keywords: qsTr("排除;忽略;文件名;通配符;临时文件;~$;exclude").split(";")
                    values: window.editor.excludedFileNames
                    description: qsTr("这些名字的文件不出现在结果里，* 代表任意几个字，例如 ~$*（Office、WPS 临时文件）")

                    body: [
                        Flow {
                            width: parent.width
                            spacing: 6

                            Repeater {
                                model: window.editor.excludedFileNames

                                delegate: Chip {
                                    required property int index
                                    required property string modelData
                                    text: modelData
                                    marked: excludedFileNamesRow.valueFound(modelData)
                                    onRemoveClicked: window.editor.removeExcludedFileName(index)
                                }
                            }
                        },
                        Row {
                            spacing: 8

                            InputBox {
                                dpr: window.dpr
                                id: fileNameInput
                                width: 240
                                placeholder: qsTr("例如 ~$*, Thumbs.db")
                                onAccepted: if (window.editor.addExcludedFileNames(text)) clear()
                            }
                            FlatButton {
                                dpr: window.dpr
                                text: qsTr("添加")
                                enabled: fileNameInput.text.trim().length > 0
                                onClicked: if (window.editor.addExcludedFileNames(fileNameInput.text)) fileNameInput.clear()
                            }
                        }
                    ]
                }
            }

            SettingsSection {
                page: window.scopePage
                tab: 2
                width: parent.width
                title: qsTr("磁盘范围")
                glyph: "\uEDA2"
                note: qsTr("修改后在后台重新整理，不影响搜索。")

                SettingRow {
                    id: drivesRow
                    title: qsTr("索引哪些磁盘")
                    stackControl: width - 52 - driveScopeTabs.implicitWidth < 240
                    keywords: qsTr("磁盘;硬盘;盘符;选择磁盘;索引范围;drive;disk;volume").split(";")
                    description: window.editor.allDrives
                                 ? qsTr("自动索引所有符合条件的本机磁盘")
                                 : qsTr("只索引勾选的磁盘；取消勾选后，该盘的文件会从结果中移除。新接入的磁盘需要手动勾选。")
                    bodyShown: !window.editor.allDrives
                    ScopeTabs {
                        id: driveScopeTabs
                        labels: [qsTr("全部磁盘"), qsTr("自己选择")]
                        current: window.editor.allDrives ? 0 : 1
                        onActivated: index => window.editor.allDrives = index === 0
                    }
                    body: [
                        Column {
                            width: parent.width
                            spacing: 6
                            Repeater {
                                model: window.editor.drives
                                delegate: Row {
                                    id: driveRow
                                    required property var modelData
                                    width: parent.width
                                    spacing: 12
                                    ToggleSwitch {
                                        dpr: window.dpr
                                        id: driveToggle
                                        word: false
                                        checked: driveRow.modelData.selected
                                        enabled: driveRow.modelData.enabled
                                        Accessible.name: qsTr("索引 %1 盘").arg(driveRow.modelData.root)
                                        onToggled: on => window.editor.setDriveSelected(driveRow.modelData.root, on)
                                    }
                                    Text {
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: Math.max(0, driveRow.width - driveToggle.width - driveRow.spacing)
                                        wrapMode: Text.Wrap
                                        text: driveRow.modelData.root + (driveRow.modelData.status.length > 0 ? "  ·  " + driveRow.modelData.status : "")
                                        font.pixelSize: Theme.fontBody
                                        color: driveRow.modelData.enabled ? Theme.text : Theme.subtext
                                    }
                                }
                            }
                            Text {
                                visible: !window.editor.drives.some(drive => drive.selected && drive.enabled)
                                width: parent.width
                                text: qsTr("没有选择本机磁盘，只搜索你添加的网络和 WSL 位置")
                                wrapMode: Text.Wrap
                                color: Theme.caution
                                font.pixelSize: Theme.fontCaption
                            }
                        },
                        FlatButton {
                            dpr: window.dpr
                            text: qsTr("刷新磁盘列表")
                            onClicked: window.editor.refreshDrives()
                        }
                    ]
                }

                SettingRow {
                    title: qsTr("包括 U 盘和移动硬盘")
                    keywords: qsTr("U盘;移动硬盘;外接;USB;removable").split(";")
                    description: qsTr("默认只搜索电脑自带的硬盘")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.includeRemovableDrives
                        onToggled: (on) => window.editor.includeRemovableDrives = on
                    }
                }

                SettingRow {
                    title: qsTr("启动时检查文件变化")
                    keywords: qsTr("重新扫描;扫描;rescan").split(";")
                    description: qsTr("补上 U 盘等非 NTFS 磁盘在 Win顺 关闭期间的改动")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.rescanOnStartup
                        onToggled: (on) => window.editor.rescanOnStartup = on
                    }
                }
            }

            SettingsSection {
                page: window.scopePage
                tab: 2
                width: parent.width
                title: qsTr("索引引擎与服务")
                glyph: "\uE950"

                SettingRow {
                    id: indexAccessRow

                    // How NTFS disks are read (GitHub #21): the choices, 管理员直读
                    // only on an administrator's account (it means nothing elsewhere).
                    readonly property var modes: window.editor.isAdministrator
                                                 ? ["auto", "service", "direct", "walk"]
                                                 : ["auto", "service", "walk"]
                    readonly property var modeLabels: ({
                        "auto": qsTr("自动（推荐）"),
                        "service": qsTr("索引服务"),
                        "direct": qsTr("管理员直读"),
                        "walk": qsTr("遍历")
                    })
                    readonly property string chosen: window.editor.indexAccess

                    title: qsTr("索引方式")
                    keywords: qsTr("索引服务;管理员;权限;UAC;MFT;主文件表;遍历;服务;index service;administrator").split(";")
                    description: {
                        let what
                        switch (chosen) {
                        case "service":
                            what = qsTr("通过索引服务读取磁盘的主文件表和变更日志，Win顺 以普通权限运行")
                            break
                        case "direct":
                            what = qsTr("启动时请求管理员权限，直接读取主文件表和变更日志；取消后本次用普通权限，保留选择。开机自启也以管理员身份")
                            break
                        case "walk":
                            what = qsTr("不需要任何权限，逐个文件夹遍历，建索引慢一些")
                            break
                        default:
                            what = qsTr("以管理员身份运行时直接读取，否则通过索引服务；没有服务就遍历文件夹")
                        }
                        return what + "\n" + window.editor.indexAccessStatus
                    }

                    FlatButton {
                        dpr: window.dpr
                        // 管理员直读 asked for while running with normal rights, or a
                        // portable copy wanting the MFT read this once: UAC asks once.
                        visible: window.editor.isAdministrator && !window.editor.isElevated
                                 && (window.editor.isPortable || indexAccessRow.chosen === "direct")
                        text: qsTr("以管理员身份重新启动")
                        onClicked: window.editor.restartAsAdministrator()
                    }

                    body: [
                        ScopeTabs {
                            labels: indexAccessRow.modes.map(mode => indexAccessRow.modeLabels[mode])
                            current: Math.max(0, indexAccessRow.modes.indexOf(indexAccessRow.chosen))
                            onActivated: (index) => window.editor.indexAccess = indexAccessRow.modes[index]
                        },
                        Text { // worth reading, nothing wrong
                            visible: window.editor.indexAccessNote.length > 0
                            width: parent.width
                            text: window.editor.indexAccessNote
                            textFormat: Text.PlainText
                            color: Theme.subtext
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        }
                    ]
                }

                SettingRow {
                    id: indexServiceRow
                    objectName: "indexServiceRow"
                    sub: true

                    // Always shown under 索引方式 so every install mode sees
                    // whether the Windows index service is installed, running,
                    // stopped, disabled, unreachable, outdated or absent, with
                    // one-click recovery whenever WinShunService.exe ships here
                    // and the account is an administrator (GitHub #21, #52, #504).
                    readonly property bool installed: window.editor.indexServiceInstalled
                    readonly property bool shipped: window.editor.indexServiceShipped
                    readonly property bool canManage: window.editor.indexServiceInstallable && shipped
                    readonly property bool unsafe: installed && window.editor.indexServiceUnsafeLocation
                    readonly property bool disabled: installed && !unsafe && window.editor.indexServiceState === "disabled"
                    readonly property bool stopped: installed && !unsafe && window.editor.indexServiceState === "stopped"
                    readonly property bool starting: installed && !unsafe && window.editor.indexServiceState === "starting"
                    readonly property bool unreachable: installed && !unsafe && !disabled && !stopped && !starting
                                                        && window.editor.indexServiceUnreachable
                    readonly property bool updatable: installed && !unsafe && !disabled && !stopped && !starting
                                                      && !unreachable && window.editor.indexServiceUpdatable
                    readonly property bool healthy: installed && !unsafe && !disabled && !stopped && !starting
                                                    && !unreachable && !updatable
                    readonly property bool active: healthy && window.editor.indexAccessEffective === "service"
                    readonly property string ver: window.editor.indexServiceVersion

                    readonly property string statusTone: window.editor.indexServiceBusy || starting || updatable ? "busy"
                                                       : unsafe || disabled || stopped || unreachable ? "warn"
                                                       : installed ? "ok"
                                                       : "idle"
                    readonly property string statusLabel: window.editor.indexServiceBusy ? qsTr("处理中…")
                                                        : unsafe ? qsTr("位置不安全")
                                                        : disabled ? qsTr("已停用")
                                                        : stopped ? qsTr("未运行")
                                                        : starting ? qsTr("正在启动…")
                                                        : unreachable ? qsTr("连接异常")
                                                        : updatable ? qsTr("有新版本")
                                                        : installed ? qsTr("已安装 · 运行中")
                                                        : qsTr("未安装")
                    readonly property color statusDotColor: statusTone === "ok" ? Theme.success
                                                          : statusTone === "warn" ? Theme.caution
                                                          : statusTone === "busy" ? Theme.accent
                                                          : Theme.faint
                    readonly property color statusTextColor: statusTone === "ok" ? Theme.success
                                                           : statusTone === "warn" ? Theme.caution
                                                           : statusTone === "busy" ? Theme.accent
                                                           : Theme.subtext

                    readonly property string primaryActionText: !canManage ? ""
                                                              : unsafe ? qsTr("修复")
                                                              : disabled ? qsTr("启用并启动")
                                                              : stopped ? qsTr("启动服务")
                                                              : unreachable ? qsTr("修复并重启")
                                                              : updatable ? qsTr("更新索引服务")
                                                              : !installed ? qsTr("安装索引服务…")
                                                              : ""
                    readonly property bool showPrimaryAction: primaryActionText.length > 0
                    // An installed copy's service goes with Win顺 when uninstalled.
                    readonly property bool showUninstallAction: window.editor.isPortable && canManage
                                                                && installed && !unsafe
                    readonly property bool hasActionButton: showPrimaryAction || showUninstallAction

                    title: qsTr("索引服务")
                    keywords: qsTr("便携;安装服务;更新服务;卸载服务;索引服务;启动服务;停用;修复;服务状态;运行中;只为我安装;没有管理员权限;装不了;portable;service").split(";")
                    values: {
                        const list = [statusLabel]
                        if (showPrimaryAction)
                            list.push(primaryActionText)
                        if (showUninstallAction)
                            list.push(qsTr("卸载索引服务"))
                        return list
                    }
                    description: {
                        if (unsafe) {
                            if (canManage)
                                return qsTr("索引服务装在一个别的程序能改动的位置，有安全风险。点“修复”把它移到受保护的位置（需要管理员权限一次）")
                            if (window.editor.indexServiceInstallable)
                                return qsTr("索引服务装在一个别的程序能改动的位置，有安全风险。请从安装该服务的 Win顺 点“修复”，或改用为所有用户安装")
                            return qsTr("索引服务装在一个别的程序能改动的位置，有安全风险。请让管理员打开 Win顺 的设置，点“修复”。")
                        }
                        if (disabled) {
                            if (canManage)
                                return qsTr("“Win顺 索引服务”已被停用（可能被优化或安全软件关闭）。点“启用并启动”恢复它（需要管理员权限一次）")
                            if (window.editor.indexServiceInstallable)
                                return qsTr("“Win顺 索引服务”已被停用。可在 Windows“服务”里改回自动启动并启动它")
                            return qsTr("“Win顺 索引服务”已被停用。需要管理员重新启用它")
                        }
                        if (stopped) {
                            if (canManage)
                                return qsTr("已安装“Win顺 索引服务”，但当前未运行。点“启动服务”重新启动（需要管理员权限一次）")
                            if (window.editor.indexServiceInstallable)
                                return qsTr("已安装“Win顺 索引服务”，但当前未运行。可在 Windows“服务”里启动它")
                            return qsTr("已安装“Win顺 索引服务”，但当前未运行。需要管理员启动它")
                        }
                        if (starting)
                            return qsTr("“Win顺 索引服务”正在启动，就绪后自动接管磁盘索引")
                        if (unreachable) {
                            if (canManage)
                                return qsTr("“Win顺 索引服务”正在运行，但无法连接或版本不匹配。点“修复并重启”重新注册并启动（需要管理员权限一次）")
                            if (window.editor.indexServiceInstallable)
                                return qsTr("“Win顺 索引服务”正在运行，但无法连接或版本不匹配。请重新运行安装程序修复")
                            return qsTr("“Win顺 索引服务”正在运行，但无法连接或版本不匹配。请让管理员修复或重装 Win顺")
                        }
                        if (updatable)
                            return qsTr("索引服务还是 %1 版，比这份 Win顺 旧，有些功能用不上。点“更新索引服务”，Windows 会请你确认一次").arg(ver)
                        if (installed) {
                            if (!window.editor.isPortable && shipped) {
                                if (!active)
                                    return qsTr("已随安装版装好并运行，无需手动安装；上方选“自动”或“索引服务”时生效")
                                return ver.length > 0
                                    ? qsTr("已随安装版装好并运行（%1），无需手动安装；随 Win顺 卸载时一并移除").arg(ver)
                                    : qsTr("已随安装版装好并运行，无需手动安装；随 Win顺 卸载时一并移除")
                            }
                            if (window.editor.isPortable && !window.editor.indexServiceInstallable)
                                return qsTr("已安装 Windows 服务“Win顺 索引服务”，它替普通权限的 Win顺 读取主文件表。这个账户不是管理员，不能卸载它")
                            return qsTr("已安装 Windows 服务“Win顺 索引服务”，它替普通权限的 Win顺 读取主文件表")
                        }
                        if (!window.editor.indexServiceInstallable) {
                            return window.editor.foldersInEffect
                                ? qsTr("你在这台电脑上没有管理员权限，装不了索引服务。Win顺 会索引你选的文件夹，并定时核对")
                                : qsTr("你在这台电脑上没有管理员权限，装不了索引服务。Win顺 按文件夹遍历整个磁盘")
                        }
                        if (!shipped) {
                            return window.editor.isPortable
                                ? qsTr("当前目录缺少 WinShunService.exe，无法安装索引服务，请重新解压完整便携版")
                                : qsTr("当前为“只为我安装”，不含索引服务。如需全盘高速索引，请先卸载此份 Win顺，再重装并选“为所有用户安装”")
                        }
                        return qsTr("安装一个 Windows 服务，替普通权限的 Win顺 读取主文件表，建索引快得多；需要管理员权限一次")
                    }
                    bodyShown: indexServiceRow.hasActionButton || window.editor.indexServiceMessage.length > 0

                    Item {
                        id: indexServiceStatus
                        objectName: "indexServiceStatus"
                        readonly property string label: indexServiceRow.statusLabel
                        readonly property string tone: indexServiceRow.statusTone
                        anchors.verticalCenter: parent.verticalCenter
                        visible: indexServiceRow.statusLabel.length > 0
                        width: Theme.snapUp(serviceStatusRow.implicitWidth, window.dpr)
                        height: Theme.snapUp(serviceStatusRow.implicitHeight, window.dpr)

                        Row {
                            id: serviceStatusRow
                            spacing: 6

                            Rectangle {
                                y: Theme.snap((serviceStatusText.implicitHeight - height) / 2, window.dpr)
                                width: 8
                                height: 8
                                radius: Theme.pillRadius(width)
                                color: indexServiceRow.statusDotColor

                                SequentialAnimation on opacity {
                                    running: (window.editor.indexServiceBusy || indexServiceRow.starting)
                                             && SystemTheme.animations && window.visible
                                    loops: Animation.Infinite
                                    alwaysRunToEnd: true
                                    NumberAnimation { to: 0.3; duration: 600; easing.type: Easing.InOutSine }
                                    NumberAnimation { to: 1; duration: 600; easing.type: Easing.InOutSine }
                                }
                            }
                            Text {
                                id: serviceStatusText
                                text: indexServiceRow.statusLabel
                                textFormat: Text.PlainText
                                color: indexServiceRow.statusTextColor
                                font.pixelSize: Theme.fontCaption
                            }
                        }
                    }

                    body: [
                        Flow {
                            visible: indexServiceRow.hasActionButton
                            width: parent.width
                            spacing: 8

                            FlatButton {
                                dpr: window.dpr
                                objectName: "indexServicePrimaryButton"
                                visible: indexServiceRow.showPrimaryAction
                                text: indexServiceRow.primaryActionText
                                enabled: !window.editor.indexServiceBusy
                                onClicked: window.editor.installIndexService()
                            }
                            FlatButton {
                                dpr: window.dpr
                                objectName: "indexServiceUninstallButton"
                                visible: indexServiceRow.showUninstallAction
                                text: qsTr("卸载索引服务")
                                enabled: !window.editor.indexServiceBusy
                                onClicked: window.editor.uninstallIndexService()
                            }
                        },
                        Text {
                            visible: window.editor.indexServiceMessage.length > 0
                            width: parent.width
                            text: window.editor.indexServiceMessage
                            textFormat: Text.PlainText
                            color: Theme.subtext
                            font.pixelSize: Theme.fontCaption
                            lineHeight: 1.3
                            wrapMode: Text.Wrap
                        }
                    ]
                }

                SettingsLinkRow {
                    objectName: "scopeIndexFolderLink"
                    iconName: "folder-open"
                    title: qsTr("索引位置")
                    description: window.editor.indexSize.length > 0
                                 ? qsTr("当前 %1 · %2").arg(window.editor.indexSize).arg(window.editor.indexFolder)
                                 : window.editor.indexFolder
                    destination: qsTr("常规 › 存储")
                    targetPage: "general"
                    targetPart: "indexFolderRow"
                }
            }

            SettingsSection {
                page: window.scopePage
                tab: 3
                width: parent.width
                note: qsTr("默认只收录文件名和文件夹名；打开“搜索文件内容”的，会在电脑空闲时读取文件内容。服务器离线或 WSL 停止时，收录过的照样能搜到；恢复后自动更新。")

                SettingRow {
                    id: networkScanRow
                    objectName: "networkScanRow"
                    title: qsTr("全局自动扫描时段")
                    keywords: qsTr("网络;共享;扫描;时段;时间;全局;计划;定时;夜间;自动;network;share;schedule;window;global").split(";")
                    description: qsTr("统一限制所有网络与 WSL 位置的自动扫描时段；时段外暂停后台核对与内容读取，已有结果照常可搜，下方各位置也可单独覆盖")
                    bodyShown: window.editor.networkScanScheduled || window.editor.customShareScheduleCount > 0

                    ToggleSwitch {
                        dpr: window.dpr
                        objectName: "globalScanSwitch"
                        checked: window.editor.networkScanScheduled
                        Accessible.name: networkScanRow.title
                        onToggled: (on) => window.editor.setNetworkScanSchedule(on, window.editor.networkScanFrom, window.editor.networkScanUntil)
                    }

                    body: [
                        Flow {
                            visible: window.editor.networkScanScheduled
                            width: parent.width
                            spacing: 8

                            InputBox {
                                dpr: window.dpr
                                id: globalScanStart
                                objectName: "globalScanFrom"
                                width: 82
                                text: window.editor.networkScanFrom
                                maximumLength: 5
                                horizontalAlignment: TextInput.AlignHCenter
                                Accessible.name: qsTr("全局扫描开始时间，24 小时制")
                                validator: RegularExpressionValidator { regularExpression: /([01]\d|2[0-3]):[0-5]\d/ }
                                onEditingFinished: {
                                    window.editor.setNetworkScanSchedule(window.editor.networkScanScheduled, text, window.editor.networkScanUntil)
                                    text = Qt.binding(() => window.editor.networkScanFrom)
                                }
                            }
                            Text {
                                text: "–"
                                height: 36
                                verticalAlignment: Text.AlignVCenter
                                color: Theme.subtext
                                font.pixelSize: Theme.fontBody
                            }
                            InputBox {
                                dpr: window.dpr
                                id: globalScanEnd
                                objectName: "globalScanUntil"
                                width: 82
                                text: window.editor.networkScanUntil
                                maximumLength: 5
                                horizontalAlignment: TextInput.AlignHCenter
                                Accessible.name: qsTr("全局扫描结束时间，24 小时制")
                                validator: RegularExpressionValidator { regularExpression: /([01]\d|2[0-3]):[0-5]\d/ }
                                onEditingFinished: {
                                    window.editor.setNetworkScanSchedule(window.editor.networkScanScheduled, window.editor.networkScanFrom, text)
                                    text = Qt.binding(() => window.editor.networkScanUntil)
                                }
                            }
                            Text {
                                text: qsTr("本地时间，可跨午夜；相同时间表示全天")
                                width: Math.min(implicitWidth, parent.width)
                                height: Math.max(36, implicitHeight)
                                verticalAlignment: Text.AlignVCenter
                                color: Theme.subtext
                                font.pixelSize: Theme.fontCaption
                                wrapMode: Text.Wrap
                            }
                        },
                        Text {
                            readonly property bool invalidTime: window.editor.networkScanScheduled
                                && (!/^([01]\d|2[0-3]):[0-5]\d$/.test(globalScanStart.text)
                                    || !/^([01]\d|2[0-3]):[0-5]\d$/.test(globalScanEnd.text))
                            visible: invalidTime
                            width: parent.width
                            text: qsTr("请输入 00:00–23:59 之间的时间")
                            color: Theme.danger
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        },
                        Flow {
                            visible: window.editor.customShareScheduleCount > 0
                            width: parent.width
                            spacing: 8

                            Text {
                                text: qsTr("当前有 %n 个位置使用单独时段，不受全局设置控制", "", window.editor.customShareScheduleCount)
                                width: Math.min(implicitWidth, parent.width)
                                height: Math.max(32, implicitHeight)
                                verticalAlignment: Text.AlignVCenter
                                color: Theme.subtext
                                font.pixelSize: Theme.fontCaption
                                wrapMode: Text.Wrap
                            }
                            FlatButton {
                                dpr: window.dpr
                                objectName: "resetAllShareSchedules"
                                flat: true
                                implicitHeight: 32
                                text: qsTr("全部改为跟随全局")
                                onClicked: window.editor.resetAllShareSchedules()
                            }
                        }
                    ]
                }

                SettingRow {
                    id: sharesRow
                    title: qsTr("网络与 WSL 文件夹")
                    keywords: qsTr("网络;共享;局域网;内网;NAS;服务器;SMB;映射;网络驱动器;WSL;Linux;Ubuntu;子系统;WebDAV;内容;全文;搜索文件内容;扫描;时段;时间;层数;深度;network;share;content;schedule;depth").split(";")
                    values: window.editor.shares.map(share => share.path + " " + share.name)
                    description: qsTr("添加整台服务器（如 %1）、共享文件夹或 WSL 目录，和本机文件一起搜索").arg("\\\\192.168.1.10")

                    // The shares of the server typed ("\\192.168.1.10"), once asked for.
                    property string listedServer
                    property var listedShares: []
                    property string listProblem
                    property bool listSignIn: false
                    property bool listing: false
                    readonly property string typedServer: window.editor.serverOf(shareInput.text)
                    readonly property bool typedWsl: window.editor.isWslPath(shareInput.text)
                    readonly property bool typedSmbServer: typedServer.length > 0 && !typedWsl

                    function add(text) {
                        const problem = window.editor.addShare(text)
                        shareProblem.text = problem
                        if (problem.length === 0 && text === shareInput.text)
                            shareInput.clear()
                        return problem.length === 0
                    }
                    function listShares(server) {
                        listedServer = server
                        listedShares = []
                        listProblem = ""
                        listSignIn = false
                        listing = true
                        window.editor.listServerShares(server)
                    }

                    Connections {
                        target: window.editor
                        function onServerSharesListed(server, shares, problem, signIn) {
                            if (server.toLowerCase() !== sharesRow.listedServer.toLowerCase())
                                return
                            sharesRow.listing = false
                            sharesRow.listedShares = shares
                            sharesRow.listProblem = problem
                            sharesRow.listSignIn = signIn
                        }
                        function onSignedIn(path, problem) {
                            if (problem.length > 0) {
                                shareProblem.text = problem
                                return
                            }
                            shareProblem.text = ""
                            if (sharesRow.listSignIn && path.toLowerCase() === "\\\\" + sharesRow.listedServer.toLowerCase())
                                sharesRow.listShares(sharesRow.listedServer) // signed in: now its shares show
                        }
                    }

                    body: [
                        Flow {
                            width: parent.width
                            spacing: 8

                            InputBox {
                                dpr: window.dpr
                                id: shareInput
                                width: Math.min(360, parent.width) // room for the placeholder
                                placeholder: qsTr("粘贴服务器、共享路径、WebDAV 或 WSL 路径")
                                onAccepted: {
                                    if (sharesRow.typedWsl)
                                        sharesRow.listShares(sharesRow.typedServer)
                                    else
                                        sharesRow.add(text)
                                }
                                onTextChanged: shareProblem.text = ""
                            }
                            FlatButton {
                                dpr: window.dpr
                                objectName: "shareAddButton"
                                visible: !sharesRow.typedWsl
                                text: sharesRow.typedSmbServer ? qsTr("添加整台服务器") : qsTr("添加")
                                enabled: shareInput.text.trim().length > 0
                                onClicked: sharesRow.add(shareInput.text)
                            }
                            FlatButton {
                                dpr: window.dpr
                                objectName: "shareListButton"
                                visible: sharesRow.typedServer.length > 0
                                text: sharesRow.typedWsl ? qsTr("查看 WSL 发行版") : qsTr("选择共享文件夹")
                                onClicked: sharesRow.listShares(sharesRow.typedServer)
                            }
                            FlatButton {
                                dpr: window.dpr
                                text: qsTr("选择文件夹…")
                                onClicked: {
                                    const path = window.editor.pickFolder(qsTr("选择要搜索的网络或 WSL 文件夹"))
                                    if (path.length > 0)
                                        sharesRow.add(path)
                                }
                            }
                        },
                        Text {
                            id: shareProblem
                            visible: text.length > 0
                            width: parent.width
                            color: Theme.danger
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        },
                        Column { // what the server listed shares, to add with a click
                            visible: sharesRow.listedServer.length > 0
                            width: parent.width
                            spacing: 6

                            Text {
                                width: parent.width
                                text: sharesRow.listing ? qsTr("正在连接 %1…").arg(sharesRow.listedServer)
                                    : sharesRow.listProblem.length > 0 ? sharesRow.listProblem
                                    : window.editor.isWslPath("\\\\" + sharesRow.listedServer)
                                      ? qsTr("已安装的 WSL 发行版，点一下收录 Linux 文件：")
                                      : qsTr("%1 上共享的文件夹，点一下单独添加，或直接添加整台服务器：").arg(sharesRow.listedServer)
                                color: Theme.subtext
                                font.pixelSize: Theme.fontCaption
                                wrapMode: Text.Wrap
                            }
                            Flow {
                                width: parent.width
                                spacing: 6

                                FlatButton {
                                    dpr: window.dpr
                                    visible: sharesRow.listSignIn
                                    highlighted: true
                                    text: qsTr("登录")
                                    onClicked: window.editor.signInToServer(sharesRow.listedServer)
                                }
                                FlatButton {
                                    dpr: window.dpr
                                    objectName: "addListedServer"
                                    readonly property string serverPath: "\\\\" + sharesRow.listedServer
                                    readonly property bool added: window.editor.shares.length >= 0 && window.editor.shareCovered(serverPath)
                                    visible: !sharesRow.listing && sharesRow.listedShares.length > 0
                                             && !window.editor.isWslPath(serverPath)
                                    highlighted: !added
                                    glyph: added ? "\uE73E" : "\uE710" // CheckMark, Add
                                    text: added ? qsTr("已添加整台服务器") : qsTr("添加整台服务器")
                                    enabled: !added
                                    onClicked: sharesRow.add(serverPath)
                                }
                                Repeater {
                                    model: sharesRow.listedShares

                                    delegate: FlatButton {
                                        dpr: window.dpr
                                        required property string modelData
                                        readonly property string path: "\\\\" + sharesRow.listedServer + "\\" + modelData
                                        readonly property bool added: window.editor.shares.length >= 0 && window.editor.shareCovered(path)
                                        glyph: added ? "\uE73E" : "\uE710" // CheckMark, Add
                                        text: modelData
                                        enabled: !added
                                        onClicked: sharesRow.add(path)
                                    }
                                }
                            }
                        },
                        Column {
                            visible: window.editor.wslFolders.length > 0
                            width: parent.width
                            spacing: 6

                            Text {
                                width: parent.width
                                text: qsTr("检测到 WSL，点一下添加用户目录；也可以选择具体的项目文件夹：")
                                color: Theme.subtext
                                font.pixelSize: Theme.fontCaption
                                wrapMode: Text.Wrap
                            }
                            Flow {
                                width: parent.width
                                spacing: 6

                                Repeater {
                                    model: window.editor.wslFolders

                                    delegate: FlatButton {
                                        dpr: window.dpr
                                        required property var modelData
                                        glyph: "\uE710"
                                        text: modelData.name
                                        onClicked: sharesRow.add(modelData.path)
                                    }
                                }
                            }
                        },
                        Column { // opened in File Explorer or mapped before: a click away
                            visible: window.editor.knownShares.length > 0 && sharesRow.listedServer.length === 0
                            width: parent.width
                            spacing: 6

                            Text {
                                text: qsTr("这台电脑访问过的：")
                                color: Theme.subtext
                                font.pixelSize: Theme.fontCaption
                            }
                            Flow {
                                width: parent.width
                                spacing: 6

                                Repeater {
                                    model: window.editor.knownShares

                                    delegate: FlatButton {
                                        dpr: window.dpr
                                        required property var modelData
                                        glyph: "\uE710" // Add
                                        text: modelData.drive.length > 0 ? modelData.path + " (" + modelData.drive + ")" : modelData.path
                                        onClicked: sharesRow.add(modelData.path)
                                    }
                                }
                            }
                        },
                        Column {
                            width: parent.width
                            spacing: 8

                            Repeater {
                                // By count: a card stays as its words change, every few seconds while it is read.
                                model: window.editor.shares.length

                                delegate: ShareCard {
                                    required property int index
                                    width: parent.width
                                    share: window.editor.shares[index] ?? blank // gone, before the card goes
                                    marked: sharesRow.valueFound(share.path)
                                    onVerifyClicked: window.editor.verifyShare(index)
                                    onStartClicked: window.editor.startWslShare(index)
                                    onSignInClicked: window.editor.signInToShare(index)
                                    onAcceptClicked: window.editor.acceptShareMissing(index)
                                    onRemoveClicked: window.editor.removeShare(index)
                                    onContentToggled: (on) => window.editor.setShareContent(index, on)
                                    onScanEdited: (mode, from, until, depth) => window.editor.setShareScanMode(index, mode, from, until, depth)
                                }
                            }
                        }
                    ]
                }
            }

            SettingsSection {
                page: window.scopePage
                tab: 4
                width: parent.width
                title: qsTr("全文搜索与内容索引")
                glyph: "\uE8A5"
                note: qsTr("在搜索框按 Tab 切换到“内容”，可以查找文件里的文字。")

                SettingRow {
                    title: qsTr("文件内容搜索")
                    keywords: qsTr("内容;全文;文字;开关;关闭;content").split(";")
                    // The rows below while it is off (while it is on, 建立内容索引 brings up its own).
                    unlocks: window.editor.contentSearch ? []
                             : [contentFoldersRow, documentsRow, extensionsRow, lowPriorityRow, contentIndexRow, idleIndexRow]
                    description: qsTr("关掉后搜索框里不再有“内容”，“全部”只按名字找；Win顺 不读取文件里的文字，内容索引也会清空")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.contentSearch
                        onToggled: (on) => window.editor.contentSearch = on
                    }
                }

                SettingRow {
                    id: contentFoldersRow
                    objectName: "contentFoldersRow"
                    property string problem: ""

                    sub: true
                    shown: window.editor.contentSearch
                    title: qsTr("本地内容搜索范围")
                    keywords: qsTr("目录;文件夹;全文;索引范围;folders").split(";")
                    values: window.editor.contentFolders
                    description: qsTr("添加文件夹后，只在列出的本地文件夹及其子文件夹中搜索正文和建立内容索引。留空时，沿用文件名搜索的本地范围")
                    bodyShown: window.editor.contentFolders.length > 0 || problem.length > 0

                    FlatButton {
                        dpr: window.dpr
                        text: qsTr("选择文件夹…")
                        onClicked: contentFoldersRow.problem = window.editor.addContentFolder()
                    }

                    body: [
                        Text {
                            visible: contentFoldersRow.problem.length > 0
                            width: parent.width
                            text: contentFoldersRow.problem
                            textFormat: Text.PlainText
                            wrapMode: Text.Wrap
                            color: Theme.danger
                            font.pixelSize: Theme.fontCaption
                        },
                        FolderRows {
                            row: contentFoldersRow
                            folders: window.editor.contentFolders
                            onRemoveClicked: (index) => {
                                contentFoldersRow.problem = ""
                                window.editor.removeContentFolder(index)
                            }
                        }
                    ]
                }

                SettingRow {
                    id: documentsRow
                    sub: true
                    shown: window.editor.contentSearch
                    title: qsTr("搜索文档")
                    keywords: qsTr("Word;Excel;PowerPoint;PPT;PDF;WPS;RTF;epub;电子书;docx;xlsx").split(";")
                    unlocks: sizeRows.count > 3 ? [sizeRows.itemAt(3)] : []
                    description: qsTr("Word、Excel、PowerPoint、PDF、WPS、RTF 和 epub，图片里的文字除外")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.contentDocuments
                        onToggled: (on) => window.editor.contentDocuments = on
                    }
                }

                SettingRow {
                    id: extensionsRow
                    sub: true
                    shown: window.editor.contentSearch
                    title: qsTr("搜索这些类型的文本文件")
                    keywords: qsTr("扩展名;后缀;文件类型;txt;md;extension").split(";")
                    values: window.editor.contentExtensions
                    description: qsTr("按扩展名列出；Word、PDF 等文档由“搜索文档”负责")

                    body: [
                        Flow {
                            width: parent.width
                            spacing: 6

                            Repeater {
                                model: window.editor.contentExtensions

                                delegate: Chip {
                                    required property int index
                                    required property string modelData
                                    text: "." + modelData
                                    marked: extensionsRow.valueFound(modelData)
                                    onRemoveClicked: window.editor.removeContentExtension(index)
                                }
                            }
                        },
                        Text {
                            visible: window.editor.contentExtensions.length === 0
                            text: qsTr("还没有选择任何类型，内容搜索将找不到结果")
                            color: Theme.danger
                            font.pixelSize: Theme.fontCaption
                        },
                        Row {
                            spacing: 8

                            InputBox {
                                dpr: window.dpr
                                id: extensionInput
                                width: 240
                                placeholder: qsTr("例如 md, log")
                                onAccepted: if (window.editor.addContentExtensions(text)) clear()
                            }
                            FlatButton {
                                dpr: window.dpr
                                text: qsTr("添加")
                                enabled: extensionInput.text.trim().length > 0
                                onClicked: if (window.editor.addContentExtensions(extensionInput.text)) extensionInput.clear()
                            }
                        }
                    ]
                }

                SettingRow {
                    id: lowPriorityRow
                    sub: true
                    shown: window.editor.contentSearch
                    title: qsTr("也搜索系统和程序文件夹")
                    keywords: qsTr("系统文件夹;Program Files;AppData;Windows;node_modules").split(";")
                    description: qsTr("Windows、Program Files、AppData 等；文件很多，搜索会变慢")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.contentInLowPriority
                        onToggled: (on) => window.editor.contentInLowPriority = on
                    }
                }

                SettingRow {
                    id: contentIndexRow
                    sub: true
                    shown: window.editor.contentSearch
                    title: qsTr("建立内容索引")
                    keywords: qsTr("索引;加速;暂停;继续;发热;index;pause").split(";")
                    unlocks: [idleIndexRow]
                    description: qsTr("在后台记下文件里的文字，搜索快得多，约占一两百 MB。关掉会清空索引；建立时可以暂停，之后接着读")
                    bodyShown: window.editor.contentIndex && window.editor.contentIndexStatus.length > 0

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.contentIndex
                        onToggled: (on) => window.editor.contentIndex = on
                    }

                    body: [
                        // How far it is, and 暂停 / 继续 while it is read: what
                        // was read stays, and 继续 goes on from there.
                        PluginReport {
                            objectName: "contentIndexReport"
                            width: parent.width
                            dpr: window.dpr
                            text: window.editor.contentIndexStatus
                            tone: window.editor.contentIndexTone
                            progress: window.editor.contentIndexProgress
                            actions: window.editor.contentIndexPaused ? [{ id: "resume", title: qsTr("继续") }]
                                   : window.editor.contentIndexTone === "busy" ? [{ id: "pause", title: qsTr("暂停") }]
                                   : []
                            onActionRequested: (action) => window.editor.contentIndexPaused = action === "pause"
                        }
                    ]
                }

                SettingRow {
                    id: idleIndexRow
                    sub: true
                    shown: window.editor.contentSearch && window.editor.contentIndex
                    title: qsTr("只在电脑空闲时建立索引")
                    keywords: qsTr("空闲;闲时;发热;风扇;笔记本;卡顿;idle").split(";")
                    description: qsTr("大批文件留到几分钟没用电脑、接着电源时再读，一用电脑就停下；改过的少量文件照常更新。适合容易发热的笔记本")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.contentIndexWhenIdle
                        onToggled: (on) => window.editor.contentIndexWhenIdle = on
                    }
                }
            }

            SettingsSection {
                page: window.scopePage
                tab: 4
                shown: window.editor.contentSearch
                width: parent.width
                title: qsTr("单文件读取上限")
                glyph: "\uE74C"
                note: qsTr("比上限大的文件不查找内容。")

                // A size limit for each kind of file (ContentSizeLimits::Kind:
                // text, code, data, documents).
                Repeater {
                    id: sizeRows
                    model: [
                        { title: qsTr("文本和日志的大小上限") },
                        { title: qsTr("源代码的大小上限") },
                        { title: qsTr("数据和网页的大小上限") },
                        { title: qsTr("文档的大小上限"),
                          files: qsTr("Word、Excel、PowerPoint、PDF、WPS、RTF 和 epub 文件") }
                    ]

                    delegate: SettingRow {
                        id: sizeRow

                        required property int index
                        required property var modelData
                        readonly property real mb: window.editor.contentMaxSizeMB[index]
                        // Under 1 MB in whole KB (Settings: roundedSizeMB), else MB to a hundredth.
                        readonly property bool inKB: mb < 1
                        readonly property real kb: Math.round(mb * 1024)
                        readonly property string shownText: String(inKB ? kb : Math.round(mb * 100) / 100) // 512, 16, 1.25
                        // − and +: halving and doubling under 1 MB (…, 256, 512 KB, 1 MB), by 1 under 16, by 16 above
                        readonly property real down: mb > 16 ? Math.max(16, mb - 16) : mb > 1 ? Math.max(1, mb - 1)
                                                   : Math.pow(2, Math.ceil(Math.log2(kb)) - 1) / 1024
                        readonly property real up: mb >= 16 ? mb + 16 : mb >= 1 ? Math.min(16, Math.floor(mb) + 1)
                                                 : Math.pow(2, Math.floor(Math.log2(kb)) + 1) / 1024

                        // What was typed: a number in the unit shown, or with its own ("50k", "1.5 MB", "2g").
                        function typedMB(text) {
                            const m = /^\s*(\d*(?:\.\d*)?)\s*([kmg]?)b?\s*$/i.exec(text.replace("。", "."))
                            const n = m ? parseFloat(m[1]) : NaN
                            if (isNaN(n))
                                return NaN
                            const unit = m[2].toLowerCase() || (inKB ? "k" : "m")
                            return unit === "k" ? n / 1024 : unit === "g" ? n * 1024 : n
                        }
                        readonly property string extensions: window.editor.contentKindExtensions[index]

                        shown: window.editor.contentSearch && (modelData.files === undefined || window.editor.contentDocuments)
                        title: modelData.title
                        keywords: qsTr("大小;上限;文件大小;size").split(";")
                        description: modelData.files ?? (extensions.length > 0 ? extensions : qsTr("列表里没有这类文件"))

                        FlatButton {
                            dpr: window.dpr
                            glyph: "" // Remove (minus)
                            enabled: !sizeRow.inKB || sizeRow.kb > 1
                            onClicked: window.editor.setContentMaxSizeMB(sizeRow.index, sizeRow.down)
                        }
                        InputBox {
                            dpr: window.dpr
                            width: 80
                            horizontalAlignment: TextInput.AlignHCenter
                            text: sizeRow.shownText
                            validator: RegularExpressionValidator { regularExpression: /\s*\d{0,4}([.。]\d{0,3})?\s*([kKmMgG][bB]?)?/ }
                            onEditingFinished: {
                                const mb = sizeRow.typedMB(text)
                                if (!isNaN(mb) && mb > 0)
                                    window.editor.setContentMaxSizeMB(sizeRow.index, mb)
                                text = Qt.binding(() => sizeRow.shownText)
                            }
                        }
                        FlatButton {
                            dpr: window.dpr
                            glyph: "" // Add
                            enabled: sizeRow.mb < 4096
                            onClicked: window.editor.setContentMaxSizeMB(sizeRow.index, sizeRow.up)
                        }
                        Text {
                            id: unitText
                            anchors.verticalCenter: parent.verticalCenter
                            width: unitMetrics.advanceWidth("MB") // KB takes the same room: the row stays put
                            text: sizeRow.inKB ? "KB" : "MB"
                            color: Theme.subtext
                            font.pixelSize: Theme.fontBody

                            FontMetrics { id: unitMetrics; font: unitText.font }
                        }
                    }
                }
            }

            UserAppsSection { // 应用: portable programs and the names given to apps (#505)
                id: userAppsSection
                page: window.scopePage
                tab: 5
                width: parent.width
                editor: window.editor
            }
            // </page scope>
                } }
            }

            PageSlot {
                id: resultsSlot
                index: window.resultsPage
                host: settingsContext
                content: Component { SettingsPage {
                    host: settingsContext
                    parts: ({
                        fileTypesSection: fileTypesSection,
                        quickFiltersSection: quickFiltersSection,
                        favoritesOnStartRow: favoritesOnStartRow,
                        favoriteFolderTabRow: favoriteFolderTabRow,
                        previewHotkeyRow: previewHotkeyRow,
                        openHotkeyRow: openHotkeyRow,
                        resultNumberKeysRow: resultNumberKeysRow,
                        letterJumpRow: letterJumpRow,
                        queryHistoryKeysRow: queryHistoryKeysRow
                    })
                    recordingHotkey: previewHotkeyRecorder.recording || openHotkeyRecorder.recording
                                     || terminalRecorder.recording || programsRow.activeRecorder !== null
                    onResetForReopen: {
                        previewHotkeyRecorder.stop()
                        openHotkeyRecorder.stop()
                        terminalRecorder.stop()
                        programsRow.activeRecorder?.stop()
                        fileTypesSection.resetForReopen()
                        quickFiltersSection.resetForReopen()
                        clearHistoryButton.confirming = false
                    }
            // <page results>
            SettingsSection {
                page: window.resultsPage
                tab: 0
                width: parent.width
                title: qsTr("排序与优先级")
                glyph: "\uE8CB"

                SettingRow {
                    title: qsTr("文件和文件夹的顺序")
                    keywords: qsTr("排序;顺序;文件夹在前;混合;混排;一起排;目录;sort;folder;mixed").split(";")
                    description: qsTr("分两组排时选哪组在前；“混合”不分组，文件夹和文件一起按下面的排序排")

                    ScopeTabs {
                        labels: [qsTr("文件在前"), qsTr("文件夹在前"), qsTr("混合")]
                        current: window.editor.kindOrder
                        onActivated: (index) => window.editor.kindOrder = index
                    }
                }

                SettingRow {
                    id: sortRow
                    title: qsTr("排序")
                    keywords: qsTr("排序;修改时间;修改日期;最新;最早;名称;文件名;所在文件夹;目录;类型;扩展名;大小;升序;降序;次数;打开次数;运行次数;最常用;sort;date;size;type;count").split(";")
                    description: qsTr("文件和文件夹怎么排（“全部”里应用和设置仍在前面）；底栏左边也能切换（Ctrl+S 在前三种里轮换）")

                    readonly property var sorts: ["match", "newest", "oldest", "name", "folder", "type", "largest", "smallest", "opened"]
                    readonly property int chosen: sorts.indexOf(window.editor.sort)

                    ScopeTabs {
                        labels: [qsTr("最匹配"), qsTr("最新在前"), qsTr("最早在前")]
                        current: sortRow.chosen < 3 ? Math.max(0, sortRow.chosen) : -1
                        onActivated: (index) => window.editor.sort = sortRow.sorts[index]
                    }

                    // Too many for one line (#44): the other orders under the first.
                    body: [
                        ScopeTabs {
                            labels: [qsTr("名称"), qsTr("所在文件夹"), qsTr("类型"), qsTr("大的在前"), qsTr("小的在前"), qsTr("打开最多")]
                            current: sortRow.chosen - 3 // below 0 while one of the three above is in force
                            onActivated: (index) => window.editor.sort = sortRow.sorts[index + 3]
                        }
                    ]
                }

                SettingRow {
                    title: qsTr("优先显示的文件类型")
                    keywords: qsTr("可执行;程序;脚本;优先;排在前面;扩展名;exe;bat;cmd;ps1;msi;Listary").split(";")
                    values: [window.editor.preferredTypes]
                    tip: qsTr("按“最匹配”排序时生效，例如搜 curl 时 curl.exe 排在文件夹 curl 和 curl.h 前面。用分号或逗号隔开，留空就不优先")
                    description: qsTr("名字差不多时，这些类型排在前面，比如 curl.exe 排在同名文件夹前")

                    FlatButton {
                        dpr: window.dpr
                        visible: !window.editor.preferredTypesDefault
                        text: qsTr("恢复默认")
                        onClicked: window.editor.resetPreferredTypes()
                    }

                    body: [
                        InputBox {
                            dpr: window.dpr
                            width: Math.min(parent.width, 360)
                            text: window.editor.preferredTypes
                            placeholder: qsTr("例如 exe; bat; cmd")
                            onEditingFinished: {
                                window.editor.preferredTypes = text
                                text = Qt.binding(() => window.editor.preferredTypes) // as kept: "EXE,.bat" shows "exe; bat"
                            }
                        }
                    ]
                }

                SettingRow { // GitHub #784
                    id: preferredFoldersRow
                    property string problem: ""

                    objectName: "preferredFoldersRow"
                    title: qsTr("优先显示的文件夹")
                    keywords: qsTr("收藏;常用;优先;排在前面;目录;路径;folder;Listary").split(";")
                    values: window.editor.preferredFolders
                    tip: qsTr("按“最匹配”排序时生效，搜索框和“打开/另存为”窗口里都一样。名字和输入的一模一样的，和以前搜同样的字打开过的，仍在最前面。在某个文件夹窗口里打字时，先列那个文件夹里的，再列这些文件夹里的")
                    description: qsTr("搜到的文件里，这些文件夹（包括子文件夹）里的排在前面")
                    bodyShown: window.editor.preferredFolders.length > 0 || problem.length > 0

                    FlatButton {
                        dpr: window.dpr
                        text: qsTr("选择文件夹…")
                        onClicked: preferredFoldersRow.problem = window.editor.addPreferredFolder()
                    }

                    body: [
                        Text {
                            visible: preferredFoldersRow.problem.length > 0
                            width: parent.width
                            text: preferredFoldersRow.problem
                            textFormat: Text.PlainText
                            wrapMode: Text.Wrap
                            color: Theme.danger
                            font.pixelSize: Theme.fontCaption
                        },
                        FolderRows {
                            row: preferredFoldersRow
                            folders: window.editor.preferredFolders
                            idle: window.editor.idlePreferredFolders
                            idleNote: qsTr("不在索引里，暂时不起作用：文件夹不存在、被排除了，或它所在的磁盘没有收录")
                            onRemoveClicked: (index) => {
                                preferredFoldersRow.problem = ""
                                window.editor.removePreferredFolder(index)
                            }
                        }
                    ]
                }
            }

            SettingsSection {
                page: window.resultsPage
                tab: 1
                width: parent.width
                title: qsTr("附加搜索源与匹配模式")
                glyph: "\uE721"

                SettingRow {
                    title: qsTr("搜索应用")
                    keywords: qsTr("应用;程序;软件;开始菜单;启动;全部;关闭;app").split(";")
                    description: qsTr("在“全部”里列出开始菜单里的程序和应用；关掉后只找文件和内容（收藏的应用仍会列出，在开始菜单里打字也一样）")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.searchApps
                        Accessible.name: qsTr("搜索应用")
                        onToggled: (on) => window.editor.searchApps = on
                    }
                }

                SettingRow { // the open windows among the rows, to switch to (GitHub #591)
                    sub: true
                    shown: window.editor.searchApps
                    title: qsTr("列出已打开的窗口")
                    keywords: qsTr("窗口;已打开;切换;切换到窗口;标签;浏览器;应用;window;switch").split(";")
                    description: window.editor.searchWindows
                                 ? qsTr("开着的窗口也会列出（标着“已打开”），Enter 切换过去。按程序名找到的排最前，只是标题里碰巧有这几个字的排在应用后面")
                                 : qsTr("不列出开着的窗口：输入程序名总是启动这个程序")

                    ToggleSwitch {
                        objectName: "searchWindowsSwitch"
                        dpr: window.dpr
                        checked: window.editor.searchWindows
                        Accessible.name: qsTr("列出已打开的窗口")
                        onToggled: (on) => window.editor.searchWindows = on
                    }
                }

                SettingRow {
                    title: qsTr("搜索系统设置")
                    keywords: qsTr("设置;系统设置;控制面板;系统开关;蓝牙;音量;全部;关闭;settings").split(";")
                    description: qsTr("在“全部”里列出 Windows 设置页、控制面板和系统开关（如“关蓝牙”“音量 30”）；关掉后只找文件和内容")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.searchSystem
                        Accessible.name: qsTr("搜索系统设置")
                        onToggled: (on) => window.editor.searchSystem = on
                    }
                }

                SettingRow {
                    title: qsTr("正则模式（Ctrl+R）")
                    keywords: qsTr("正则;正则表达式;regex;Everything;Ctrl+R;匹配").split(";")
                    description: qsTr("每个词都按正则表达式匹配：“全部”和“文件”里匹配名字，“内容”里匹配文件里的文字")
                    tip: qsTr("如 %1；ext:、!排除、“ | ”照常可用。在搜索框里按 Ctrl+R 开关，开着时搜索框旁显示 .*。不开时也可在单个词前加 regex:").arg("^IMG_\\d{4}")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.regexMode
                        Accessible.name: qsTr("正则模式")
                        onToggled: (on) => window.editor.regexMode = on
                    }
                }

                SettingRow {
                    title: qsTr("模糊匹配（FZF）")
                    keywords: qsTr("模糊;跳字;fzf;fuzzy;subsequence;缩写;匹配;关闭").split(";")
                    description: qsTr("按字符顺序跳字查找（如 nsrch 找 NameSearch.cpp、vcode 找 Visual Studio Code）；与现有搜索语法独立，可随时关闭")
                    tip: qsTr("无结果时：常规搜索完全不变，仅在无匹配时自动兜底（≥3 字符），零额外开销；始终开启：常规结果优先，模糊结果排后，搜索框旁显示 fz。关闭后仍可用 fz: 前缀按需触发（如 fz:rpt）")

                    ScopeTabs {
                        objectName: "fuzzyModeTabs"
                        readonly property var modes: ["off", "fallback", "on"]
                        labels: [qsTr("关闭"), qsTr("无结果时"), qsTr("始终开启")]
                        current: Math.max(0, modes.indexOf(window.editor.fuzzyMode))
                        onActivated: (index) => window.editor.fuzzyMode = modes[index]
                    }
                }
            }

            SettingsSection {
                page: window.resultsPage
                tab: 1
                width: parent.width
                title: qsTr("未输入时的初始列表")
                glyph: "\uE81C"

                SettingRow {
                    title: qsTr("合并“全部”和“文件”")
                    description: qsTr("在“全部”下常驻文件类型筛选，应用仍优先显示；按住 Ctrl 查看类型关键词")
                    keywords: qsTr("合并;全部;文件;类型;筛选;merge;scope").split(";")
                    ToggleSwitch {
                        objectName: "mergeFileScopeToggle"
                        dpr: window.dpr
                        checked: window.editor.mergeFileScope
                        onToggled: (on) => window.editor.mergeFileScope = on
                    }
                }

                SettingRow {
                    title: qsTr("显示“应用”标签")
                    description: qsTr("在范围标签的最后加一个“应用”：应用排成图标网格，可看常用的、收藏的或全部，点星标收藏")
                    keywords: qsTr("程序;应用;图标;网格;启动台;apps;grid;launchpad").split(";")
                    ToggleSwitch {
                        objectName: "appsTabToggle"
                        dpr: window.dpr
                        checked: window.editor.appsTab
                        onToggled: (on) => window.editor.appsTab = on
                    }
                }

                SettingRow {
                    title: qsTr("不输入时显示")
                    unlocks: [recentItemsRow, newestFoldersRow]
                    keywords: qsTr("最近;最近打开;最近修改;最近使用;历史;recent").split(";")
                    description: qsTr("打开搜索框还没输入时列出最近打开或最近修改的项目；底栏也能切换（Ctrl+S）。收藏由下面的开关单独控制")

                    ScopeTabs {
                        readonly property var lists: ["opened", "modified", "none"]
                        labels: [qsTr("最近打开"), qsTr("最近修改"), qsTr("不显示")]
                        current: Math.max(0, lists.indexOf(window.editor.startList))
                        onActivated: (index) => window.editor.startList = lists[index]
                    }
                }

                SettingRow {
                    id: recentItemsRow
                    sub: true
                    shown: window.editor.startList === "opened"
                    title: qsTr("最近打开的数量")
                    keywords: qsTr("最近;历史;数量;条数;上限;自定义;recent").split(";")
                    description: qsTr("可填 1–200 项，按最近打开的顺序显示；仅在上面选择“最近打开”时生效")

                    InputBox {
                        dpr: window.dpr
                        anchors.verticalCenter: parent.verticalCenter
                        width: 80
                        enabled: window.editor.startList === "opened"
                        horizontalAlignment: TextInput.AlignHCenter
                        text: String(window.editor.recentItems)
                        Accessible.name: qsTr("最近打开的数量")
                        validator: IntValidator { bottom: 1; top: 200 }
                        onEditingFinished: {
                            const count = parseInt(text, 10)
                            if (count > 0)
                                window.editor.recentItems = Math.min(200, count)
                            text = Qt.binding(() => String(window.editor.recentItems))
                        }
                    }
                }

                NewestFoldersRow {
                    id: newestFoldersRow
                    shown: window.editor.startList === "modified"
                    editor: window.editor
                }

                SettingRow {
                    title: qsTr("任务栏搜索框里的常用应用")
                    keywords: qsTr("常用;常用应用;应用;图标;任务栏;搜索框;收藏;隐藏;关闭;自定义;frequent;apps;taskbar").split(";")
                    description: window.editor.homeApps === "favorites"
                                 ? qsTr("从任务栏打开搜索框还没输入时，最上面一行是你收藏的应用（前 6 个，按收藏夹里的顺序）")
                                 : window.editor.homeApps === "none"
                                 ? qsTr("从任务栏打开搜索框还没输入时，不显示应用图标这一行")
                                 : qsTr("从任务栏打开搜索框还没输入时，最上面一行是打开最多的应用；在图标上点右键可以让某个应用不再出现")

                    ScopeTabs {
                        objectName: "homeAppsChoice"
                        readonly property var choices: ["frequent", "favorites", "none"]
                        labels: [qsTr("打开最多的"), qsTr("收藏的应用"), qsTr("不显示")]
                        current: Math.max(0, choices.indexOf(window.editor.homeApps))
                        onActivated: (index) => window.editor.homeApps = choices[index]
                    }
                }

                SettingRow {
                    sub: true
                    shown: window.editor.homeAppsHidden > 0
                    title: qsTr("已不在常用应用里显示的应用：%1 个").arg(window.editor.homeAppsHidden)
                    keywords: qsTr("常用;常用应用;恢复;隐藏;移除;frequent;apps;restore").split(";")
                    description: qsTr("恢复后，它们打开得多时又会排进常用应用")

                    FlatButton {
                        objectName: "homeAppsRestore"
                        dpr: window.dpr
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("全部恢复")
                        onClicked: window.editor.restoreHomeApps()
                    }
                }

                SettingRow {
                    id: favoritesOnStartRow
                    title: qsTr("不输入时显示收藏")
                    keywords: qsTr("收藏;命令;显示;隐藏;关键词;空白;启动;favorite").split(";")
                    description: qsTr("关闭后，收藏和自定义命令仍可通过名称或关键词找到")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.favoritesOnStart
                        onToggled: (on) => window.editor.favoritesOnStart = on
                    }
                }

                SettingRow {
                    title: qsTr("收藏的样式")
                    keywords: qsTr("收藏;图标;平铺;网格;多行;排序;拖动;favorite;icon;grid").split(";")
                    description: window.editor.favoriteTiles
                                 ? qsTr("不输入时，收藏排成一格格图标，名称在下面，一屏放得更多；按住一个图标稍等再拖动，可以换位置")
                                 : qsTr("不输入时，收藏和最近打开的一样一行一个")

                    ScopeTabs {
                        objectName: "favoriteTilesChoice"
                        enabled: window.editor.favoritesOnStart
                        labels: [qsTr("列表"), qsTr("图标")]
                        current: window.editor.favoriteTiles ? 1 : 0
                        onActivated: (index) => window.editor.favoriteTiles = index === 1
                    }
                }

                SettingRow { // feedback 2026-11-28: more than three lines of icons
                    shown: window.editor.favoriteTiles // only the icons have lines
                    title: qsTr("收藏图标最多显示行数")
                    keywords: qsTr("收藏;图标;行数;多行;显示更多;滚轮;favorite;icon;rows").split(";")
                    description: qsTr("超出的收藏用滚轮翻看，可填 1–10 行，默认 3 行；屏幕放不下时自动减少")

                    InputBox {
                        objectName: "favoriteTileLinesInput"
                        dpr: window.dpr
                        enabled: window.editor.favoritesOnStart
                        anchors.verticalCenter: parent.verticalCenter
                        width: 80
                        horizontalAlignment: TextInput.AlignHCenter
                        text: String(window.editor.favoriteTileLines)
                        Accessible.name: qsTr("收藏图标最多显示行数")
                        validator: IntValidator { bottom: 1; top: 10 }
                        onEditingFinished: {
                            const lines = parseInt(text, 10)
                            if (lines > 0)
                                window.editor.favoriteTileLines = lines
                            text = Qt.binding(() => String(window.editor.favoriteTileLines))
                        }
                    }
                }
            }

            SettingsSection {
                page: window.resultsPage
                tab: 1
                width: parent.width
                title: qsTr("键盘提示")

                SettingRow {
                    title: qsTr("显示快捷键帮助按钮")
                    description: qsTr("在搜索框右下角显示入口，点击查看常用快捷键")
                    keywords: qsTr("快捷键;帮助;提示;隐藏;极简").split(";")

                    ToggleSwitch {
                        dpr: window.dpr
                        objectName: "shortcutHelpToggle"
                        checked: window.editor.shortcutHelp
                        Accessible.name: qsTr("显示快捷键帮助按钮")
                        onToggled: (on) => window.editor.shortcutHelp = on
                    }
                }

                SettingRow {
                    title: qsTr("显示底栏按键提示")
                    description: qsTr("显示 Enter、Ctrl+Enter 和 Tab 补全、进入文件夹等操作提示")
                    keywords: qsTr("快捷键;底栏;提示;隐藏;Tab;极简").split(";")

                    ToggleSwitch {
                        dpr: window.dpr
                        objectName: "footerHintsToggle"
                        checked: window.editor.footerHints
                        Accessible.name: qsTr("显示底栏按键提示")
                        onToggled: (on) => window.editor.footerHints = on
                    }
                }
            }

            SettingsSection {
                page: window.resultsPage
                tab: 1
                width: parent.width
                title: qsTr("列表信息与交互")
                glyph: "\uE8FD"

                SettingRow {
                    title: qsTr("显示修改日期")
                    keywords: qsTr("修改时间;修改日期;日期;时间;date").split(";")
                    description: qsTr("在搜索结果右侧显示修改日期；可与文件大小同时显示")
                    unlocks: [showModifiedTimeRow]

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.showModified
                        onToggled: (on) => window.editor.showModified = on
                    }
                }

                SettingRow {
                    id: showModifiedTimeRow
                    sub: true
                    shown: window.editor.showModified
                    title: qsTr("较早的日期也显示具体时间")
                    keywords: qsTr("修改时间;修改日期;具体时间;时分;time").split(";")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.showModifiedTime
                        Accessible.name: qsTr("较早的日期也显示时间")
                        onToggled: (on) => window.editor.showModifiedTime = on
                    }
                }

                SettingRow {
                    title: qsTr("显示文件大小")
                    keywords: qsTr("文件大小;体积;精简;双击Ctrl;KB;MB;GB;size").split(";")
                    description: qsTr("无需展开窗口，在搜索结果右侧显示文件大小；按大小排序时始终显示。文件夹不统计大小。")

                    ToggleSwitch {
                        dpr: window.dpr
                        objectName: "showFileSizeToggle"
                        checked: window.editor.showFileSize
                        Accessible.name: qsTr("显示文件大小")
                        onToggled: (on) => window.editor.showFileSize = on
                    }
                }

                SettingRow {
                    title: qsTr("显示图片缩略图")
                    keywords: qsTr("缩略图;预览;图片;照片;视频;PDF;thumbnail;preview").split(";")
                    description: qsTr("图片、视频、PDF 等显示缩略图，代替类型图标")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.thumbnails
                        onToggled: (on) => window.editor.thumbnails = on
                    }
                }

                SettingRow {
                    objectName: "rowActionsRow"
                    title: qsTr("结果行按钮")
                    keywords: qsTr("按钮;快捷命令;快捷按钮;自定义;顺序;删除;垃圾桶;回收站;误删;复制;路径;终端;预览;收藏;管理员;delete;trash;copy;terminal;button;action").split(";")
                    description: qsTr("鼠标停在结果上或选中它时，行末尾出现的按钮：选要哪些，排成什么顺序。按钮只在用得上的结果上出现；不显示的，右键菜单里都还有")

                    FlatButton {
                        objectName: "rowActionsReset"
                        dpr: window.dpr
                        visible: !window.editor.rowActionsDefault
                        text: qsTr("恢复默认")
                        onClicked: window.editor.resetRowActions()
                    }

                    body: RowActionsEditor {
                        width: parent.width
                        settings: window.editor
                        dpr: window.dpr
                    }
                }

                SettingRow {
                    objectName: "defaultSystemMenuRow"
                    title: qsTr("默认使用系统右键菜单")
                    keywords: qsTr("右键;系统菜单;右键菜单;比较文件;更多选项;Shift;context menu;shell").split(";")
                    description: window.editor.defaultSystemMenu
                                 ? qsTr("在文件或文件夹上右键直接打开系统菜单，Shift+右键 打开 Win顺 菜单；应用、插件等仍打开 Win顺 菜单")
                                 : qsTr("在文件或文件夹上右键打开 Win顺 菜单，Shift+右键 打开系统菜单；开启后互换")

                    ToggleSwitch {
                        objectName: "defaultSystemMenuToggle"
                        dpr: window.dpr
                        checked: window.editor.defaultSystemMenu
                        onToggled: (on) => window.editor.defaultSystemMenu = on
                    }
                }

                SettingRow {
                    id: favoriteFolderTabRow
                    objectName: "favoriteFolderTab"
                    title: qsTr("选中收藏文件夹时按 Tab")
                    keywords: qsTr("Tab;Shift+Tab;收藏;文件夹;范围;键盘;favorite;keyboard").split(";")
                    tip: qsTr("只管“全部”范围里列表自动选中的收藏文件夹（如第一行）。用 ↑ ↓ 或单击选中的文件夹，按 Tab 都会进入。Shift+Tab 仍反向切换范围。")
                    description: qsTr("收藏的文件夹排在第一行时按 Tab：切换搜索范围，还是进到文件夹里搜")

                    ScopeTabs {
                        objectName: "favoriteFolderTabChoice"
                        labels: [qsTr("切换范围"), qsTr("进入文件夹")]
                        current: window.editor.tabEntersFavoriteFolder ? 1 : 0
                        onActivated: (index) => window.editor.tabEntersFavoriteFolder = index === 1
                    }
                }

                SettingRow {
                    objectName: "liveRefreshRow"
                    title: qsTr("窗口开着时自动刷新结果")
                    keywords: qsTr("刷新;实时;自动更新;新文件;新增;最新;监视;不重新打开;live;refresh;realtime;Everything;watch").split(";")
                    description: qsTr("窗口开着时，文件有新增、改名或删除，列表自己重新搜一遍，选中的那一行不动。不用再重新打开窗口；“内容”页不刷新")

                    ToggleSwitch {
                        objectName: "liveRefreshToggle"
                        dpr: window.dpr
                        checked: window.editor.liveRefresh
                        onToggled: (on) => window.editor.liveRefresh = on
                    }
                }
            }

            SettingsSection {
                page: window.resultsPage
                tab: 1
                width: parent.width
                title: qsTr("文件快速预览")
                glyph: "\uE890"

                SettingRow {
                    title: qsTr("预览文件")
                    keywords: qsTr("预览;快速查看;看一眼;QuickLook;Seer;空格;Alt+P;preview").split(";")
                    description: window.editor.previewWith === "builtin"
                                 ? qsTr("用 Win顺 自己的预览窗口看一眼")
                                 : qsTr("QuickLook 或 Seer 在后台运行时交给它，否则用 Win顺 自己的预览")

                    ScopeTabs {
                        labels: [qsTr("自动"), qsTr("内置")]
                        current: window.editor.previewWith === "builtin" ? 1 : 0
                        onActivated: (index) => window.editor.previewWith = ["auto", "builtin"][index]
                    }
                }

                SettingRow {
                    title: qsTr("预览跟随")
                    keywords: qsTr("预览;跟随;鼠标;悬停;指向;划过;选中;大文件;卡;hover;preview").split(";")
                    description: window.editor.previewFollowsPointer
                                 ? qsTr("预览开着时，鼠标停在哪一行就预览哪一行；Word、PPT、PDF 这类文件要停稳一下才打开")
                                 : window.editor.doubleClickToOpen
                                   ? qsTr("只预览选中的行：单击或用方向键选中。鼠标划过时不切换，大文件不会被一个个打开")
                                   : qsTr("只预览选中的行：用方向键选中，或用鼠标中键点一行。鼠标划过时不切换，大文件不会被一个个打开")

                    ScopeTabs {
                        objectName: "previewFollowChoice"
                        labels: [qsTr("鼠标所指"), qsTr("选中的行")]
                        current: window.editor.previewFollowsPointer ? 0 : 1
                        onActivated: (index) => window.editor.previewFollowsPointer = index === 0
                    }
                }

                SettingRow { // whether a preview left open comes back with the launcher (GitHub #258: some want it gone)
                    title: qsTr("再次打开时恢复预览")
                    keywords: qsTr("预览;恢复;记住;保留;关闭;下次;再次;restore;preview").split(";")
                    description: window.editor.previewRestore
                                 ? qsTr("预览开着时收起搜索框，下次打开搜索框预览也跟着回来")
                                 : qsTr("搜索框收起，预览就一起关掉；下次要看再按预览快捷键")

                    ToggleSwitch {
                        objectName: "previewRestoreSwitch"
                        checked: window.editor.previewRestore
                        onToggled: (on) => window.editor.previewRestore = on
                    }
                }

                SettingRow {
                    id: previewHotkeyRow
                    title: qsTr("预览快捷键")
                    keywords: qsTr("预览;快捷键;空格;Space;Alt+P;QuickLook;preview;shortcut").split(";")
                    values: [window.editor.previewHotkey]
                    tip: qsTr("鼠标中键点一行也行，对话框旁的搜索框同样生效（空框时也可直接按空格）。可直接录制空格：刚输入完时空格照常输入，空框、选过结果或打开预览后才开关预览；Shift+空格始终输入空格。Backspace 清除，Esc 取消。")
                    description: qsTr("在搜索结果和对话框搜索框里按它预览选中的文件，再按一次关闭")

                    FlatButton {
                        dpr: window.dpr
                        text: qsTr("恢复默认")
                        enabled: window.editor.previewHotkey !== "Alt+P"
                        onClicked: window.editor.previewHotkey = "Alt+P"
                    }
                    HotkeyRecorder {
                        id: previewHotkeyRecorder
                        objectName: "previewHotkeyRecorder"
                        hotkey: window.editor.previewHotkey
                        previewShortcut: true
                        onRecorded: (hotkey) => window.editor.previewHotkey = hotkey
                    }

                    bodyShown: window.editor.previewHotkeyError.length > 0
                    body: Text {
                        width: parent.width
                        text: window.editor.previewHotkeyError
                        color: Theme.danger
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                    }
                }

                SettingsLinkRow { // GitHub #637
                    title: qsTr("在资源管理器里按空格预览")
                    description: qsTr("不用打开搜索框：在资源管理器、Directory Opus、桌面或打开/另存为对话框选中文件按空格")
                    destination: window.editor.spacePreview ? qsTr("已开启") : qsTr("去开启")
                    targetPage: "integration"
                    targetPart: "spacePreviewRow"
                }
            }

            SettingsSection {
                page: window.resultsPage
                tab: 2
                width: parent.width
                title: qsTr("搜索框与数字快捷键")
                glyph: "\uE765"
                note: qsTr("在搜索框按 Tab、Shift+Tab 切换“全部”“文件”“内容”；Ctrl+Tab 在“文件”里切换文件类型，在“内容”里切换文件夹。")

                SettingRow {
                    objectName: "searchLogoRow"
                    title: qsTr("搜索框显示 Logo")
                    description: qsTr("关掉后搜索框更简洁，剪贴板和对话框旁的搜索框也一样：拖顶部的小横条移动窗口，按 Ctrl+, 或点托盘图标打开设置，钉住时搜索框右边显示图钉")
                    keywords: qsTr("Logo;图标;简洁;隐藏;搜索框;logo;icon;hide;minimal").split(";")

                    ToggleSwitch {
                        objectName: "searchLogoSwitch"
                        dpr: window.dpr
                        checked: window.editor.searchLogo
                        onToggled: (on) => window.editor.searchLogo = on
                    }
                }

                SettingRow {
                    objectName: "logoRightClickRow"
                    shown: window.editor.searchLogo // nothing to click without it
                    title: qsTr("右键 Logo 的行为")
                    description: qsTr("“靠上”模式下，展开的搜索面板会居中")
                    keywords: qsTr("右键;Logo;位置;归位;靠上;居中;拖动;logo;position").split(";")

                    ScopeTabs {
                        objectName: "logoRightClickChoice"
                        readonly property var choices: ["menu", "top", "center", "restore"]
                        labels: [qsTr("位置菜单"), qsTr("靠上"), qsTr("居中"), qsTr("上次拖动位置")]
                        current: Math.max(0, choices.indexOf(window.editor.logoRightClick))
                        onActivated: (index) => window.editor.logoRightClick = choices[index]
                    }
                }

                SettingRow {
                    title: qsTr("点击结果")
                    keywords: qsTr("单击;双击;点击;鼠标;误触;打开;选中;预览;看内容;click;double;preview").split(";")
                    description: !window.editor.doubleClickToOpen
                                 ? qsTr("单击就打开；也可以单击只选中，双击或按 Enter 才打开，结果多时不怕点错")
                                 : window.editor.clickPreviews
                                   ? qsTr("单击选中并预览，不用打开就能看内容；双击或按 Enter 打开")
                                   : qsTr("单击只选中（高亮），双击或按 Enter 才打开，结果多时不怕点错")

                    ScopeTabs {
                        objectName: "clickActionChoice"
                        labels: [qsTr("单击打开"), qsTr("双击打开"), qsTr("单击预览")]
                        current: !window.editor.doubleClickToOpen ? 0 : window.editor.clickPreviews ? 2 : 1
                        onActivated: (index) => {
                            window.editor.clickPreviews = index === 2
                            window.editor.doubleClickToOpen = index !== 0
                        }
                    }
                }

                SettingRow {
                    title: qsTr("默认打开形态")
                    keywords: qsTr("全屏;默认全屏;最大化;铺满;搜索面板;小窗;打开方式;fullscreen;panel;maximized").split(";")
                    description: qsTr("呼出 Win顺 时的默认界面：小搜索框轻量快捷，搜索面板适合筛选和预览，全屏面板直接铺满整个屏幕工作区")

                    ScopeTabs {
                        objectName: "openModeChoice"
                        readonly property var choices: ["box", "panel", "fullscreen"]
                        labels: [qsTr("小搜索框"), qsTr("搜索面板"), qsTr("全屏面板")]
                        current: Math.max(0, choices.indexOf(window.editor.openMode))
                        onActivated: (index) => window.editor.openMode = choices[index]
                    }
                }

                SettingRow {
                    title: qsTr("内容与文件夹搜索自动展开面板")
                    keywords: qsTr("内容搜索;文件夹搜索;自动展开;搜索面板;右键;预览;content;folder;panel").split(";")
                    description: qsTr("在资源管理器右键“在此搜索”，或在搜索框切到“内容”时，自动展开为搜索面板（沿用上次是否铺满屏幕）")

                    ToggleSwitch {
                        objectName: "autoPanelForContentSwitch"
                        dpr: window.dpr
                        enabled: window.editor.openMode === "box"
                        checked: window.editor.autoPanelForContent
                        onToggled: (on) => window.editor.autoPanelForContent = on
                    }
                }

                SettingRow {
                    title: qsTr("每次打开时清空搜索")
                    keywords: qsTr("清空;清除;上次;保留;隐私;搜索框;clear;privacy").split(";")
                    description: qsTr("打开时搜索框是空的，回到“全部”；关掉时保留上次的文字并选中，直接输入就会替换")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.clearOnOpen
                        onToggled: (on) => window.editor.clearOnOpen = on
                    }
                }

                SettingRow {
                    title: qsTr("回到上次的位置")
                    keywords: qsTr("上次;位置;滚动;记住;选中;恢复;scroll;position;remember").split(";")
                    description: qsTr("再打开时停在上次选中的那一行，列表也滚到那里；关掉时从第一行开始。开着“每次打开时清空搜索”时不起作用")

                    ToggleSwitch {
                        objectName: "reopenWhereLeftSwitch"
                        dpr: window.dpr
                        enabled: !window.editor.clearOnOpen
                        checked: window.editor.reopenWhereLeft
                        onToggled: (on) => window.editor.reopenWhereLeft = on
                    }
                }

                SettingRow { // feedback 2026-11-26: results gone through one after another; 官网 9259c3d1: gone once one is opened
                    id: pinRow
                    readonly property int choice: !window.editor.keepPinned ? 0 : window.editor.pinnedCloses ? 2 : 1
                    title: qsTr("钉住搜索框")
                    keywords: qsTr("钉住;一直;保持;不消失;不收起;不关闭;连续打开;Ctrl+T;pin;keep open;stay open").split(";")
                    description: [qsTr("点别的窗口或打开结果后自动收起；这一次想留住它，按 Ctrl+T"), qsTr("不用每次按 Ctrl+T：打开结果、点别的窗口，搜索框都不收起，按 Esc 才关。适合连着查看好几个结果；Ctrl+T 可以临时取消，Win顺 重新启动后又是钉住的"), qsTr("点别的窗口不收起，从它打开了东西才收起，按 Esc 也能关。想先看看别的窗口再选、选好就不用它了，选这个")][choice]

                    ScopeTabs {
                        labels: [qsTr("不钉住"), qsTr("一直钉住"), qsTr("打开后收起")]
                        current: pinRow.choice
                        onActivated: (index) => {
                            window.editor.pinnedCloses = index === 2
                            window.editor.keepPinned = index !== 0
                        }
                    }
                }

                SettingRow { // feedback 2026-11-16
                    title: qsTr("钉住时在最前")
                    keywords: qsTr("钉住;置顶;最前;盖住;遮挡;Ctrl+T;pin;topmost;always on top").split(";")
                    description: qsTr("按 Ctrl+T 钉住后，搜索框盖在别的窗口上面，从它打开的文件和程序除外；关掉时点别的窗口会把它盖住，按打开 Win顺 的快捷键再回到前面")

                    ToggleSwitch {
                        objectName: "pinnedOnTopSwitch"
                        dpr: window.dpr
                        checked: window.editor.pinnedOnTop
                        onToggled: (on) => window.editor.pinnedOnTop = on
                    }
                }

                SettingRow {
                    title: qsTr("打开时切换为英文输入")
                    keywords: qsTr("输入法;英文;字母;中文;拼音首字母;IME;English").split(";")
                    description: qsTr("中文输入法在搜索框里先用英文，直接打字母和拼音首字母；在框里切回中文照常可用，关掉后恢复原样；个别输入法不认这个切换，中文状态下直接打拼音字母也能搜")

                    ToggleSwitch {
                        checked: window.editor.englishOnOpen
                        onToggled: (on) => window.editor.englishOnOpen = on
                    }
                }

                SettingRow {
                    title: qsTr("打开时填入刚复制的文字")
                    keywords: qsTr("剪贴板;复制;自动;填入;粘贴;网址;clipboard;paste").split(";")
                    tip: qsTr("在这么多秒内打开才填（全选着，打字即替换）；超过时间、复制的是多行或文件时不填。装了“网页搜索”插件，复制的是网址时第一行就是打开它")
                    description: qsTr("刚复制了一行文字就打开搜索框时，直接搜它")

                    ScopeTabs {
                        labels: [qsTr("关闭"), qsTr("3 秒"), qsTr("5 秒"), qsTr("10 秒")]
                        current: [0, 3, 5, 10].indexOf(window.editor.clipboardFillSeconds) // another number of seconds (set in the file): none of them
                        onActivated: (index) => window.editor.clipboardFillSeconds = [0, 3, 5, 10][index]
                    }
                }

                SettingRow {
                    id: openHotkeyRow
                    title: qsTr("打开结果的备用键")
                    keywords: qsTr("打开;回车;Enter;备用;左手;快捷键;空格;open;shortcut").split(";")
                    values: [window.editor.openHotkey]
                    tip: qsTr("和 Enter 一样打开选中的结果，Enter 照常可用。比如 Alt+Q 或 F1；空格不行，它要用来分开几个词。Backspace 清除，Esc 取消。")
                    description: qsTr("除了 Enter，再设一个打开结果的键，比如左手够得着的 Alt+Q")

                    HotkeyRecorder {
                        id: openHotkeyRecorder
                        objectName: "openHotkeyRecorder"
                        hotkey: window.editor.openHotkey
                        previewShortcut: true
                        placeholder: qsTr("未设置")
                        onRecorded: (hotkey) => window.editor.openHotkey = hotkey
                    }

                    bodyShown: window.editor.openHotkeyError.length > 0
                    body: Text {
                        width: parent.width
                        text: window.editor.openHotkeyError
                        color: Theme.danger
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                    }
                }

                SettingRow {
                    // What a folder's or file's 在终端中打开 starts (GitHub #386):
                    // only what is found here, then a command of the user's own.
                    id: terminalRow
                    objectName: "terminalRow"
                    readonly property bool custom: window.editor.terminal === "custom"
                    title: qsTr("在终端中打开")
                    keywords: qsTr("终端;命令行;命令提示符;PowerShell;pwsh;Windows Terminal;Git Bash;WSL;MSYS2;bash;shell;terminal").split(";")
                    description: qsTr("结果上的“在终端中打开”用哪个。选“Windows 终端”就用它里面设的默认配置")
                    bodyShown: custom

                    ChoiceBox {
                        id: terminalPicker
                        objectName: "terminalPicker"
                        implicitWidth: 240
                        implicitHeight: 36
                        model: window.editor.terminals
                        textRole: "text"
                        valueRole: "value"
                        currentIndex: window.editor.terminals.findIndex(t => t.value === window.editor.terminal)
                        onActivated: window.editor.terminal = currentValue
                        Accessible.name: qsTr("在终端中打开")
                        dpr: window.dpr
                        leftPadding: 12
                        contentItem: Text {
                            text: terminalPicker.displayText
                            font: terminalPicker.font
                            color: terminalPicker.palette.buttonText
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                        }
                        Connections {
                            target: terminalPicker.popup
                            function onOpened() { window.frame.addPopup(terminalPicker.popup.background) }
                        }
                    }

                    body: [
                        InputBox {
                            dpr: window.dpr
                            objectName: "terminalCommandBox"
                            width: Math.min(parent.width, 420)
                            text: window.editor.terminalCommand
                            placeholder: qsTr("例如 %1").arg("C:\\msys64\\msys2_shell.cmd -ucrt64 -here")
                            onEditingFinished: window.editor.terminalCommand = text
                        },
                        Text {
                            width: parent.width
                            text: qsTr("在那个文件夹里运行；要把文件夹路径当参数时写 {query}。没填命令时开命令提示符")
                            color: Theme.subtext
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        }
                    ]
                }

                SettingRow {
                    title: qsTr("打开终端的快捷键")
                    keywords: ["terminal", "hotkey"]
                    values: [window.editor.terminalHotkey]
                    description: qsTr("选中文件时在它所在的文件夹打开，选中文件夹时直接在里面打开")
                    HotkeyRecorder {
                        id: terminalRecorder
                        objectName: "terminalRecorder"
                        hotkey: window.editor.terminalHotkey
                        previewShortcut: true
                        placeholder: qsTr("未设置")
                        onRecorded: key => window.editor.setFileActionKey(-1, key)
                    }
                }

                SettingRow {
                    id: programsRow
                    property HotkeyRecorder activeRecorder: null
                    readonly property var programs: window.editor.resultPrograms
                    title: qsTr("用指定程序打开")
                    description: qsTr("在搜索结果上按快捷键或点右键，把文件或文件夹交给指定程序。系统默认打开方式不变")
                    keywords: qsTr("自定义操作;快捷键;编辑器;打开方式;action;open with").split(";")
                    values: programs.map(p => p.name + " " + p.hotkey)
                    FlatButton {
                        dpr: window.dpr
                        text: qsTr("添加程序…")
                        glyph: "ph:plus"
                        onClicked: window.editor.addResultProgram()
                    }
                    bodyShown: programs.length > 0 || window.editor.fileActionError.length > 0
                    body: [
                        Repeater {
                            model: programsRow.programs.length
                            delegate: Row {
                                id: programRow
                                required property int index
                                readonly property var program: programsRow.programs[index]
                                width: parent.width
                                spacing: 8
                                Column {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: Math.max(0, parent.width - programRecorder.width - removeButton.width - 16)
                                    Text {
                                        width: parent.width
                                        text: programRow.program?.name ?? ""
                                        elide: Text.ElideRight
                                        color: Theme.text
                                        font.pixelSize: Theme.fontBody
                                    }
                                    Text {
                                        width: parent.width
                                        text: programRow.program?.path ?? ""
                                        elide: Text.ElideMiddle
                                        color: Theme.subtext
                                        font.pixelSize: Theme.fontCaption
                                    }
                                }
                                HotkeyRecorder {
                                    id: programRecorder
                                    objectName: "programRecorder"
                                    anchors.verticalCenter: parent.verticalCenter
                                    hotkey: programRow.program?.hotkey ?? ""
                                    previewShortcut: true
                                    placeholder: qsTr("未设置")
                                    onRecorded: key => window.editor.setFileActionKey(programRow.index, key)
                                    onRecordingChanged: {
                                        if (recording)
                                            programsRow.activeRecorder = programRecorder
                                        else if (programsRow.activeRecorder === programRecorder)
                                            programsRow.activeRecorder = null
                                    }
                                }
                                FlatButton {
                                    id: removeButton
                                    dpr: window.dpr
                                    anchors.verticalCenter: parent.verticalCenter
                                    flat: true
                                    glyph: "ph:trash"
                                    Accessible.name: qsTr("移除 %1").arg(programRow.program?.name ?? "")
                                    onClicked: window.editor.removeResultProgram(programRow.index)
                                }
                            }
                        },
                        Text {
                            id: errorText
                            width: parent.width
                            visible: text.length > 0
                            text: window.editor.fileActionError
                            color: Theme.danger
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        }
                    ]
                }

                SettingRow {
                    id: resultNumberKeysRow
                    title: qsTr("用数字键直接打开")
                    unlocks: [resultNumberHintsRow]
                    keywords: qsTr("快捷键;数字键;序号;Ctrl+1;Alt+1;冲突;hotkey").split(";")
                    description: qsTr("按 %1+1 打开当前可见的第 1 行，依此类推到第 9 行（随列表滚动更新）")
                                 .arg(window.editor.numberKeys === "alt" ? "Alt" : "Ctrl")

                    ScopeTabs {
                        labels: ["Ctrl+1–9", "Alt+1–9", qsTr("关闭")]
                        current: Math.max(0, ["ctrl", "alt", "off"].indexOf(window.editor.numberKeys))
                        onActivated: (index) => window.editor.numberKeys = ["ctrl", "alt", "off"][index]
                    }

                    body: Text {
                        visible: window.editor.numberKeysNote.length > 0
                        width: parent.width
                        text: window.editor.numberKeysNote
                        color: Theme.subtext
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                    }
                }

                SettingRow {
                    id: letterJumpRow
                    title: qsTr("字母直达")
                    unlocks: [letterJumpKeyRow, letterJumpKeysRow, letterJumpLauncherOnOpenRow, letterJumpClipboardOnOpenRow,
                        letterJumpDialogBarOnOpenRow, letterJumpOnOpenDelayRow, resultNumberHintsRow]
                    tip: qsTr("剪贴板里按字母是粘贴，第九行以后也有字母。搜索框里按 Shift+字母是选中这一行，它的按钮（打开所在位置、在终端中打开、复制、复制路径、删除）上再出现字母，按字母就是点那个按钮，删除要按两次；剪贴板和对话框旁的搜索栏里 Shift+字母是选中那一条，剪贴板里可以选几条一起粘贴。再按一下那个键或按 Esc 退出。启动器和剪贴板共用")
                    description: qsTr("轻按一下下面选的键，每行前面出现一个字母，按字母直接打开那一行")
                    keywords: qsTr("快捷键;字母;单手;vim;vi;提示;跳转;直达;hint").split(";")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.letterJump
                        onToggled: (on) => window.editor.letterJump = on
                    }
                }

                SettingRow {
                    id: letterJumpKeyRow
                    sub: true
                    shown: window.editor.letterJump
                    title: qsTr("字母直达用的键")
                    description: window.editor.letterJumpKey === "shift"
                                 ? qsTr("搜索框里用中文输入法时，轻按 Shift 也会切换中英文")
                                 : qsTr("跟数字键一样：搜索框和剪贴板各用数字键设置里的那个键；关闭数字键时默认用 Ctrl")
                    keywords: qsTr("字母直达;修饰键;Ctrl;Alt;Shift").split(";")

                    ScopeTabs {
                        labels: [qsTr("跟数字键一样"), "Ctrl", "Alt", "Shift"]
                        current: Math.max(0, ["auto", "ctrl", "alt", "shift"].indexOf(window.editor.letterJumpKey))
                        onActivated: (index) => window.editor.letterJumpKey = ["auto", "ctrl", "alt", "shift"][index]
                    }
                }

                SettingRow {
                    id: letterJumpKeysRow
                    sub: true
                    shown: window.editor.letterJump
                    title: qsTr("用哪些字母")
                    description: qsTr("按顺序给第一行、第二行……，可以有数字，例如左手用的 QWERTASDFGZXCVB12345")
                    keywords: qsTr("字母直达;字母;数字;顺序;左手;单手").split(";")

                    Row {
                        spacing: 8

                        InputBox {
                            id: letterJumpKeysBox
                            dpr: window.dpr
                            width: 230
                            text: window.editor.letterJumpKeys
                            placeholder: window.editor.defaultLetterJumpKeys
                            // Taken as cleaned up (upper case, A-Z and 0-9 once each): the box shows that.
                            // Anything else in it (an input method's 汉字 for the letters typed) is not
                            // taken: cleaned up, "阿斯顿a" would be the one letter A.
                            function take() {
                                error = !/^[A-Za-z0-9\s,;，；]*$/.test(text)
                                if (error)
                                    return
                                window.editor.letterJumpKeys = text
                                text = Qt.binding(() => window.editor.letterJumpKeys)
                                showStart()
                            }
                            onEditingFinished: take()
                            onAccepted: take()
                            onTextChanged: if (error && /^[A-Za-z0-9\s,;，；]*$/.test(text)) error = false
                        }
                        FlatButton {
                            dpr: window.dpr
                            visible: window.editor.letterJumpKeys !== window.editor.defaultLetterJumpKeys
                            text: qsTr("恢复默认")
                            onClicked: {
                                window.editor.letterJumpKeys = window.editor.defaultLetterJumpKeys
                                letterJumpKeysBox.error = false
                                letterJumpKeysBox.text = Qt.binding(() => window.editor.letterJumpKeys)
                                letterJumpKeysBox.showStart()
                            }
                        }
                    }
                }

                // 打开即直达 (GitHub #494, #508): per window, all off by default.
                SettingRow {
                    id: letterJumpLauncherOnOpenRow
                    objectName: "letterJumpLauncherOnOpenRow"
                    unlocks: [letterJumpOnOpenDelayRow]
                    sub: true
                    shown: window.editor.letterJump
                    title: qsTr("启动器打开即直达")
                    description: qsTr("搜索框空着打开时就有字母，按字母打开那一行，Esc 关掉；要打字先轻按一下直达键")
                    keywords: qsTr("字母直达;打开;默认;直接;启动器;搜索框").split(";")

                    ToggleSwitch {
                        objectName: "letterJumpLauncherOnOpenSwitch"
                        dpr: window.dpr
                        checked: window.editor.letterJumpLauncherOnOpen
                        onToggled: (on) => window.editor.letterJumpLauncherOnOpen = on
                    }
                }

                SettingRow {
                    id: letterJumpClipboardOnOpenRow
                    objectName: "letterJumpClipboardOnOpenRow"
                    unlocks: [letterJumpOnOpenDelayRow]
                    sub: true
                    shown: window.editor.letterJump
                    title: qsTr("剪贴板打开即直达")
                    description: qsTr("打开就有字母，按字母粘贴那一条，Esc 关掉；要搜索先轻按一下直达键")
                    keywords: qsTr("字母直达;打开;默认;直接;剪贴板;粘贴").split(";")

                    ToggleSwitch {
                        objectName: "letterJumpClipboardOnOpenSwitch"
                        dpr: window.dpr
                        checked: window.editor.letterJumpClipboardOnOpen
                        onToggled: (on) => window.editor.letterJumpClipboardOnOpen = on
                    }
                }

                SettingRow {
                    id: letterJumpDialogBarOnOpenRow
                    objectName: "letterJumpDialogBarOnOpenRow"
                    unlocks: [letterJumpOnOpenDelayRow]
                    sub: true
                    shown: window.editor.letterJump
                    title: qsTr("对话框搜索栏进入即直达")
                    // Only the keyboard's way in (DialogBar::enteredByKey): the bar comes with each dialog.
                    description: window.editor.doubleCtrl
                                 ? qsTr("双击 %1 进到“打开”“另存为”窗口下的搜索栏时就有字母，按字母转到那一行；用鼠标点进去照常打字").arg(window.tapKey)
                                 : qsTr("用双击修饰键进到“打开”“另存为”窗口下的搜索栏时才有；双击修饰键现在关着")
                    keywords: qsTr("字母直达;打开;默认;直接;对话框;另存为;双击").split(";")

                    ToggleSwitch {
                        objectName: "letterJumpDialogBarOnOpenSwitch"
                        dpr: window.dpr
                        checked: window.editor.letterJumpDialogBarOnOpen
                        onToggled: (on) => window.editor.letterJumpDialogBarOnOpen = on
                    }
                }

                SettingRow {
                    id: letterJumpOnOpenDelayRow
                    objectName: "letterJumpOnOpenDelayRow"
                    sub: true
                    shown: window.editor.letterJump && (window.editor.letterJumpLauncherOnOpen
                        || window.editor.letterJumpClipboardOnOpen || window.editor.letterJumpDialogBarOnOpen)
                    title: qsTr("自动直达延迟（毫秒）")
                    description: qsTr("窗口出来后等这么久才出字母；这期间先打了字或点了鼠标，这次就照常搜索。0 是立即，最多 5000（1000 是 1 秒），上面三项共用")
                    keywords: qsTr("字母直达;打开;自动;延迟;等待;毫秒;delay").split(";")

                    InputBox {
                        objectName: "letterJumpOnOpenDelayInput"
                        dpr: window.dpr
                        anchors.verticalCenter: parent.verticalCenter
                        width: 80
                        horizontalAlignment: TextInput.AlignHCenter
                        text: String(window.editor.letterJumpOnOpenDelayMs)
                        Accessible.name: qsTr("自动直达延迟（毫秒）")
                        validator: IntValidator { bottom: 0; top: 5000 }
                        onEditingFinished: {
                            const delay = Number(text)
                            if (text.length > 0 && Number.isInteger(delay) && delay >= 0 && delay <= 5000)
                                window.editor.letterJumpOnOpenDelayMs = delay
                            text = Qt.binding(() => String(window.editor.letterJumpOnOpenDelayMs))
                        }
                    }
                }

                SettingRow {
                    id: resultNumberHintsRow
                    objectName: "resultNumberHintsRow"
                    shown: window.editor.numberKeys !== "off" || window.editor.letterJump
                    title: qsTr("序号提示")
                    description: window.editor.numberKeys === "off"
                                 ? qsTr("启动器、剪贴板和对话框搜索栏共用；关闭数字键时提前预览各行字母，轻按直达键后高亮触发")
                                 : qsTr("启动器、剪贴板和对话框搜索栏共用；隐藏提示不影响数字快捷键，关闭数字键时也用于预览字母直达")
                    keywords: qsTr("快捷键;数字键;字母;字母直达;图标;按住;显示;隐藏").split(";")

                    ScopeTabs {
                        labels: [qsTr("按住时显示"), qsTr("一直显示"), qsTr("不显示", "number hints")]
                        current: Math.max(0, ["held", "always", "off"].indexOf(window.editor.numberHints))
                        onActivated: (index) => window.editor.numberHints = ["held", "always", "off"][index]
                    }
                }
            }

            SettingsSection {
                page: window.resultsPage
                tab: 2
                width: parent.width
                title: qsTr("使用记录")
                glyph: "\uE81C"

                SettingRow {
                    title: qsTr("记住搜索和打开过的项目")
                    keywords: qsTr("历史;最近;记录;history;recent").split(";")
                    description: qsTr("记住打开过的项目和最近 100 条搜索词；同样的字常打开的项目排在前面")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.recordHistory
                        onToggled: (on) => window.editor.recordHistory = on
                    }
                }

                SettingRow {
                    title: qsTr("记住以管理员身份运行")
                    keywords: qsTr("管理员;提权;权限;admin;administrator;elevate").split(";")
                    description: qsTr("用 Ctrl+Shift+Enter 以管理员身份运行过的程序，之后按 Enter 也以管理员身份运行；右键选“以普通权限运行”可改回")

                    ToggleSwitch {
                        dpr: window.dpr
                        enabled: window.editor.recordHistory
                        checked: window.editor.rememberAdmin
                        onToggled: (on) => window.editor.rememberAdmin = on
                    }
                }

                SettingRow {
                    id: queryHistoryKeysRow
                    title: qsTr("搜索历史快捷键")
                    description: qsTr("在搜索框中翻阅；回到最新位置时恢复未完成的输入，也可点时钟图标浏览和删除")
                    keywords: qsTr("历史;上一个;下一个;history;Ctrl;Alt").split(";")
                    ScopeTabs {
                        objectName: "queryHistoryKeys"
                        enabled: window.editor.recordHistory
                        readonly property var choices: ["ctrl", "alt", "off"]
                        labels: ["Ctrl+↑/↓", "Alt+↑/↓", qsTr("关闭")]
                        current: choices.indexOf(window.editor.queryHistoryKeys)
                        onActivated: (index) => window.editor.queryHistoryKeys = choices[index]
                    }
                }

                SettingRow { // GitHub #686
                    sub: true
                    title: qsTr("鼠标停在历史按钮上就展开")
                    keywords: qsTr("悬停;鼠标;停留;自动展开;历史;history;hover").split(";")
                    description: qsTr("停在搜索框右上角的时钟图标上列出搜索历史，移开就收起；点一下图标则一直开着")

                    ToggleSwitch {
                        objectName: "queryHistoryHoverToggle"
                        dpr: window.dpr
                        enabled: window.editor.recordHistory
                        checked: window.editor.queryHistoryHover
                        Accessible.name: qsTr("鼠标停在历史按钮上就展开")
                        onToggled: (on) => window.editor.queryHistoryHover = on
                    }
                }

                SettingRow {
                    title: qsTr("清除搜索和最近使用记录")
                    keywords: qsTr("历史;最近;删除;清空;history").split(";")
                    description: window.editor.historyCount > 0
                                 ? qsTr("共 %1 项；搜索词可在搜索历史中单独删除，打开记录可右键移除").arg(window.editor.historyCount)
                                 : qsTr("没有记录")

                    FlatButton {
                        dpr: window.dpr
                        id: clearHistoryButton

                        property bool confirming: false

                        text: confirming ? qsTr("确定清除？再点一次") : qsTr("清除")
                        glyph: confirming ? "" : "\uE74D" // Delete
                        enabled: window.editor.historyCount > 0
                        onClicked: {
                            if (confirming) {
                                window.editor.clearHistory()
                                confirming = false
                            } else {
                                confirming = true
                                clearHistoryTimer.restart()
                            }
                        }

                        Timer {
                            id: clearHistoryTimer
                            interval: 4000
                            onTriggered: clearHistoryButton.confirming = false
                        }
                    }
                }
            }

            FileTypesSection {
                id: fileTypesSection
                page: window.resultsPage
                tab: 3
                width: parent.width
                editor: window.editor
            }

            QuickFiltersSection {
                id: quickFiltersSection
                page: window.resultsPage
                tab: 3
                width: parent.width
                editor: window.editor
            }
            // </page results>
                } }
            }

            PageSlot {
                id: integrationSlot
                index: window.integrationPage
                host: settingsContext
                content: Component { SettingsPage {
                    host: settingsContext
                    parts: ({
                        taskbarWinSRow: taskbarWinSRow,
                        spacePreviewRow: spacePreviewRow,
                        explorerTypingRow: explorerTypingRow,
                        opusTypingRow: opusTypingRow,
                        oneCommanderTypingRow: oneCommanderTypingRow,
                        arkeTypingRow: arkeTypingRow,
                        folderMenuRow: folderMenuRow,
                        folderMenuGroupsRow: folderMenuGroupsRow,
                        folderMenuFavoriteKindsRow: folderMenuFavoriteKindsRow,
                        folderMenuHotkeyRow: folderMenuHotkeyRow,
                        dialogBarRow: dialogBarRow,
                        trayLeftActionRow: trayLeftActionRow,
                        trayMiddleActionRow: trayMiddleActionRow
                    })
                    recordingHotkey: folderMenuHotkeyRecorder.recording
                    onResetForReopen: {
                        folderMenuHotkeyRecorder.stop()
                        taskbarButtonRow.chosen = -1
                        opusMenuRow.confirming = false
                        opusMenuRow.copied = false
                    }
            // <page integration>
            SettingsSection {
                page: window.integrationPage
                tab: 0
                width: parent.width
                title: qsTr("任务栏入口")
                glyph: "\uE75B"
                note: qsTr("任务栏搜索框可单独使用，也可与 Windows 搜索并存。")

                SettingRow {
                    id: taskbarButtonRow
                    unlocks: window.editor.searchBoxCanChooseSide ? [taskbarStyleRow, taskbarSideRow] : [taskbarStyleRow]

                    property bool missing: false // no WinShunSearch.exe next to Win顺
                    // The tab last clicked here, while Windows does not show it
                    // yet: the button's pinning asked for (1), or off with the
                    // button still pinned (2). Win顺 can ask Windows to pin its
                    // button; unpinning is left to the user.
                    property int chosen: -1
                    readonly property bool boxes: window.editor.searchBoxSupported // Windows 10 (1809+) and 11; else the button alone
                    readonly property bool boxOn: window.editor.taskbarSearchBox
                    readonly property bool pinned: window.editor.taskbarButtonPinned
                    // 0 the box, 1 the pinned button, 2 neither.
                    readonly property int way: boxOn ? 0 : chosen === 2 ? 2 : pinned || chosen === 1 ? 1 : 2
                    // The box can't be put on this taskbar: the pinned button instead.
                    readonly property bool unreadable: boxes && boxOn && window.editor.searchBoxHidden === "unreadable"
                    // Pinned, but the box or nothing chosen: only the user can take it off.
                    readonly property bool unpinNeeded: boxes && pinned && !unreadable && way !== 1

                    // Clicked again, 固定图标 asks again (its prompt turned down or missed).
                    function choose(index) {
                        chosen = index
                        window.editor.taskbarSearchBox = index === 0
                        if (index === 1 && !pinned)
                            missing = !window.editor.pinTaskbarButton()
                    }

                    title: boxes ? qsTr("任务栏上的 Win顺") : qsTr("把 Win顺 按钮固定到任务栏")
                    keywords: qsTr("固定;任务栏;按钮;图标;搜索框;取消固定;pin;taskbar").split(";")
                    description: {
                        if (!boxes || way === 1)
                            return pinned ? qsTr("已固定，点它就能打开 Win顺")
                                 : boxes ? qsTr("在 Windows 的提示里选“是”；没看到提示，再点一次“固定图标”")
                                 : qsTr("点“固定”后选“是”；打开的若是文件夹，右键其中的图标选“固定到任务栏”")
                        if (way === 2)
                            return qsTr("任务栏上不放 Win顺，用快捷键打开")
                        switch (window.editor.searchBoxHidden) {
                        case "":
                            if (window.editor.searchBoxForm === "box")
                                return taskbarSideRow.shown && window.editor.taskbarSearchBoxSide === "tray"
                                    ? qsTr("已放到托盘图标左边，点它直接打字")
                                    : qsTr("已放到任务栏上，点它直接打字")
                            return taskbarSideRow.shown && window.editor.taskbarSearchBoxSide === "tray"
                                ? qsTr("已放到托盘图标左边，点它打开搜索")
                                : qsTr("已放到任务栏上，点它打开搜索")
                        case "noroom":
                            return qsTr("任务栏太挤，放不下：取消固定几个图标，或改用“固定图标”")
                        case "unreadable":
                            return pinned ? qsTr("这个任务栏放不了搜索框；Win顺 的图标已固定，可改选“固定图标”")
                                          : qsTr("这个任务栏读不到图标，放不了搜索框；可以改用“固定图标”（原因在 WinShun.log）")
                        case "notaskbar":
                            return qsTr("没找到任务栏；重启资源管理器后会再放")
                        case "offscreen":
                            return qsTr("任务栏收起来了，显示出来时就会放上")
                        case "vertical":
                            return qsTr("任务栏在屏幕侧边，放不下搜索框；可以改用“固定图标”")
                        default:
                            return qsTr("正在放到任务栏上…")
                        }
                    }
                    bodyShown: unpinNeeded || (missing && !pinned && (!boxes || way === 1))
                    ScopeTabs {
                        visible: taskbarButtonRow.boxes
                        labels: [qsTr("搜索框"), qsTr("固定图标"), qsTr("关闭")]
                        current: taskbarButtonRow.way
                        onActivated: (index) => taskbarButtonRow.choose(index)
                    }
                    FlatButton {
                        dpr: window.dpr
                        visible: !taskbarButtonRow.boxes && !taskbarButtonRow.pinned
                        text: qsTr("固定")
                        glyph: "" // Pin
                        onClicked: taskbarButtonRow.missing = !window.editor.pinTaskbarButton()
                    }

                    body: Text {
                        width: parent.width
                        text: taskbarButtonRow.unpinNeeded
                              ? qsTr("Win顺 的图标还固定在任务栏上，Win顺 取消不了：右键那个图标，选“从任务栏取消固定”")
                              : qsTr("没找到 WinShunSearch.exe，重新安装 Win顺 就有了")
                        color: taskbarButtonRow.unpinNeeded ? Theme.subtext : Theme.danger
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                    }
                }

                SettingRow {
                    id: taskbarStyleRow
                    sub: true
                    // Under 搜索框 chosen above: how wide it may be, as
                    // Windows' own search has it (Settings › Taskbar ›
                    // Search). Narrower ones still where that does not fit.
                    readonly property var styles: ["box", "label", "icon"]
                    readonly property int chosenRank: Math.max(0, styles.indexOf(window.editor.taskbarSearchBoxStyle))
                    readonly property int actualRank: styles.indexOf(window.editor.searchBoxForm)
                    readonly property bool narrowed: window.editor.searchBoxShown && actualRank > chosenRank
                    shown: taskbarButtonRow.boxes && taskbarButtonRow.boxOn
                    title: qsTr("搜索框样式")
                    keywords: qsTr("样式;仅图标;只显示图标;图标和标签;标签;放大镜;按钮;搜索框;icon;label").split(";")
                    description: {
                        if (narrowed) {
                            const shownName = window.editor.searchBoxForm === "icon" ? qsTr("仅图标") : qsTr("图标和标签")
                            return taskbarSideRow.shown && window.editor.taskbarSearchBoxSide === "tray"
                                ? qsTr("当前托盘旁空隙不够，已自动收窄为“%1”；可改选“自动”位置或减少任务栏图标").arg(shownName)
                                : qsTr("当前任务栏空隙不够，已自动收窄为“%1”；减少几个任务栏图标后会自动展开").arg(shownName)
                        }
                        return window.editor.taskbarSearchBoxStyle === "icon"
                               ? qsTr("一个搜索图标，像任务栏上的按钮")
                               : window.editor.taskbarSearchBoxStyle === "label"
                                 ? qsTr("图标加“搜索”两个字，点它打开搜索")
                                 : qsTr("点它直接打字；任务栏挤时自动变窄")
                    }

                    ScopeTabs {
                        dpr: window.dpr
                        labels: [qsTr("搜索框"), qsTr("图标和标签"), qsTr("仅图标")]
                        current: taskbarStyleRow.chosenRank
                        onActivated: (index) => window.editor.taskbarSearchBoxStyle = taskbarStyleRow.styles[index]
                    }
                }

                SettingRow {
                    id: taskbarSideRow
                    sub: true
                    // Which end of the taskbar (GitHub #271): Windows lays
                    // its icons out centred or at the left, and 自动 keeps
                    // out of their way; 托盘旁 for a pointer that lives at
                    // that end, with centred icons too. Hidden on native
                    // Windows 10 where icons are always at the left.
                    shown: taskbarStyleRow.shown && window.editor.searchBoxCanChooseSide
                    title: qsTr("搜索框位置")
                    keywords: qsTr("位置;停靠;左侧;最左;托盘;右侧;居中;任务栏对齐;position;tray").split(";")
                    description: window.editor.taskbarSearchBoxSide === "tray"
                                 ? qsTr("始终在托盘图标左边，任务栏图标居中时也是")
                                 : qsTr("任务栏图标居中时在任务栏最左边，靠左时在托盘图标左边")

                    ScopeTabs {
                        dpr: window.dpr
                        readonly property var sides: ["auto", "tray"]
                        labels: [qsTr("自动"), qsTr("托盘旁")]
                        current: Math.max(0, sides.indexOf(window.editor.taskbarSearchBoxSide))
                        onActivated: (index) => window.editor.taskbarSearchBoxSide = sides[index]
                    }
                }

                SettingRow {
                    title: qsTr("隐藏任务栏上的 Windows 搜索")
                    keywords: qsTr("隐藏;任务栏;搜索框;taskbar").split(";")
                    description: window.editor.windowsTaskbarSearchInSettings
                                 ? (window.editor.windowsSearchShown
                                    ? qsTr("可在任务栏设置里把“搜索”选成“隐藏”")
                                    : qsTr("已隐藏；可在任务栏设置中恢复"))
                                 : (window.editor.windowsSearchShown
                                    ? qsTr("右键任务栏空白处，在“搜索”里选“隐藏”")
                                    : qsTr("已隐藏；右键任务栏空白处，在“搜索”里可恢复"))

                    FlatButton {
                        dpr: window.dpr
                        visible: window.editor.windowsTaskbarSearchInSettings
                        text: qsTr("打开任务栏设置")
                        onClicked: window.editor.openUrl("ms-settings:taskbar")
                    }
                }
            }

            SettingsSection {
                page: window.integrationPage
                tab: 0
                width: parent.width
                title: qsTr("系统搜索接管")
                glyph: "\uE721"

                SettingRow {
                    id: taskbarWinSRow
                    title: qsTr("用 Win+S 打开 Win顺")
                    keywords: qsTr("Win+S;Windows 搜索;截图;Win+Shift+S").split(";")
                    description: qsTr("切换时资源管理器会重启，打开的文件夹窗口会关闭")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.taskbarWinS
                        onToggled: (on) => {
                            // Explorer takes the change when it starts again: at once.
                            window.editor.taskbarWinS = on
                            if (window.editor.canRestartExplorer && !window.editor.winShiftS)
                                window.editor.restartExplorer()
                        }
                    }

                    body: Column {
                        readonly property string winS: window.editor.winSState
                        readonly property bool restartable: (winS === "waiting" || winS === "releasing")
                                                            && window.editor.canRestartExplorer

                        visible: winSStatus.text.length > 0
                        width: parent.width
                        spacing: 10

                        Text {
                            id: winSStatus
                            width: parent.width
                            text: {
                                switch (window.editor.winSState) {
                                case "waiting": return qsTr("资源管理器重启后生效，下次登录 Windows 时也会自动生效")
                                case "releasing": return qsTr("资源管理器重启后，Win+S 和 Win+Shift+S 回到 Windows 自带的")
                                case "lent": return qsTr("截图用着 Win+Shift+S，Win+S 由 Win顺 转给 Windows 搜索。还给 Windows 时资源管理器会重启")
                                case "failed": return window.editor.taskbarWinS || window.editor.winShiftS
                                                      ? qsTr("没能修改 Windows 的设置，Win+S 仍是 Windows 搜索")
                                                      : qsTr("没能修改 Windows 的设置，Win+S 和 Win+Shift+S 仍被禁用")
                                case "blocked": return qsTr("Windows 的 Win+S 和 Win+Shift+S 仍被禁用（可能是旧版 Win顺 或其他软件设置的）")
                                default: return ""
                                }
                            }
                            color: window.editor.winSState === "failed" ? Theme.danger : Theme.text
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        }
                        FlatButton {
                            dpr: window.dpr
                            visible: window.editor.winSState === "blocked" || window.editor.winSState === "lent"
                                     || (window.editor.winSState === "failed" && !window.editor.taskbarWinS)
                            text: qsTr("还给 Windows")
                            onClicked: window.editor.giveBackToWindows("S")
                        }
                        FlatButton {
                            dpr: window.dpr
                            visible: parent.restartable
                            text: qsTr("现在重启资源管理器")
                            glyph: "" // Sync
                            onClicked: window.editor.restartExplorer()
                        }
                    }
                }

                SettingRow {
                    title: qsTr("在开始菜单里打字，也用 Win顺 搜索")
                    keywords: qsTr("开始菜单;打字;Win;start menu").split(";")
                    description: qsTr("想用 Windows 自带的搜索时，先按一下左 Alt 再打字")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.taskbarStartTyping
                        onToggled: (on) => window.editor.taskbarStartTyping = on
                    }
                }
            }

            SettingsSection {
                page: window.integrationPage
                tab: 0
                width: parent.width
                title: qsTr("托盘图标")
                glyph: "ph:cursor-click"
                note: qsTr("右键托盘图标始终打开托盘菜单；可为左键和中键分别指定快捷动作。")

                SettingRow {
                    id: trayLeftActionRow
                    title: qsTr("左键单击托盘图标")
                    keywords: qsTr("托盘;通知区域;左键;单击;点击;图标;tray;left click").split(";")
                    description: qsTr("默认打开搜索框；也可设为完整搜索面板、剪贴板、设置或已启用插件的动作")

                    ChoiceBox {
                        id: trayLeftActionPicker
                        objectName: "trayLeftActionPicker"
                        implicitWidth: 260
                        implicitHeight: 36
                        model: window.editor.trayLeftActions
                        textRole: "text"
                        valueRole: "value"
                        currentIndex: window.editor.trayLeftActions.findIndex(action => action.value === window.editor.trayLeftAction)
                        onActivated: window.editor.trayLeftAction = currentValue
                        Accessible.name: qsTr("左键单击托盘图标")
                        dpr: window.dpr
                        leftPadding: 12
                        contentItem: Text {
                            text: trayLeftActionPicker.displayText
                            font: trayLeftActionPicker.font
                            color: trayLeftActionPicker.palette.buttonText
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                        }
                        Connections {
                            target: trayLeftActionPicker.popup
                            function onOpened() { window.frame.addPopup(trayLeftActionPicker.popup.background) }
                        }
                    }
                }

                SettingRow {
                    id: trayMiddleActionRow
                    title: qsTr("中键单击托盘图标")
                    keywords: qsTr("托盘;通知区域;中键;滚轮;单击;点击;设置;截图历史;tray;middle click").split(";")
                    description: qsTr("默认直接打开设置；安装截图插件后也可选打开截图历史或触发插件动作")

                    ChoiceBox {
                        id: trayMiddleActionPicker
                        objectName: "trayMiddleActionPicker"
                        implicitWidth: 260
                        implicitHeight: 36
                        model: window.editor.trayMiddleActions
                        textRole: "text"
                        valueRole: "value"
                        currentIndex: window.editor.trayMiddleActions.findIndex(action => action.value === window.editor.trayMiddleAction)
                        onActivated: window.editor.trayMiddleAction = currentValue
                        Accessible.name: qsTr("中键单击托盘图标")
                        dpr: window.dpr
                        leftPadding: 12
                        contentItem: Text {
                            text: trayMiddleActionPicker.displayText
                            font: trayMiddleActionPicker.font
                            color: trayMiddleActionPicker.palette.buttonText
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                        }
                        Connections {
                            target: trayMiddleActionPicker.popup
                            function onOpened() { window.frame.addPopup(trayMiddleActionPicker.popup.background) }
                        }
                    }
                }
            }

            SettingsSection {
                page: window.integrationPage
                tab: 1
                width: parent.width
                title: qsTr("文件管理器整合")
                glyph: "\uEC50"

                SettingRow {
                    shown: window.editor.fileManagers.length > 1
                    title: qsTr("用哪个文件管理器打开文件夹")
                    keywords: qsTr("文件管理器;资源管理器;文件浏览器;默认文件管理器;打开文件夹;打开所在位置;Total Commander;Directory Opus;TC;Opus;XYplorer;Pulse;OneCommander;Arke;Rustyfiles;Q-Dir;QDir;自定义;其他;Tessoa;custom").split(";")
                    description: qsTr("打开文件夹、打开文件所在位置时用它；没装的不列")
                    unlocks: [customManagerRow]

                    body: Flow { // keep full names inside the card, even with every manager installed
                        width: parent.width
                        spacing: 6

                        Repeater {
                            model: window.editor.fileManagers

                            delegate: ScopeTabs {
                                required property string modelData
                                labels: [window.fileManagerName(modelData)]
                                current: window.editor.fileManager === modelData ? 0 : -1
                                onActivated: window.editor.fileManager = modelData
                            }
                        }
                    }
                }

                SettingRow {
                    id: customManagerRow
                    sub: true
                    shown: window.editor.fileManager === "custom"
                    title: qsTr("其他文件管理器的命令")
                    keywords: qsTr("文件管理器;自定义;命令;命令行;其他;Tessoa;custom;command").split(";")
                    description: qsTr("命令里的 {path} 会替换为完整路径（自动加引号）")
                    tip: qsTr("自定义文件管理器不支持读取当前正在显示的文件夹：对话框 Ctrl+G 与搜索框建议仅支持资源管理器、Total Commander、Directory Opus、XYplorer、Pulse、OneCommander、Arke、Tessoa 和 Rustyfiles")
                    values: [window.editor.fileManagerOpenCommand, window.editor.fileManagerRevealCommand]

                    body: [
                        Text {
                            text: qsTr("打开文件夹")
                            color: Theme.text
                            font.pixelSize: Theme.fontCaption
                        },
                        Row {
                            width: parent.width
                            spacing: 8

                            InputBox {
                                dpr: window.dpr
                                id: openCommandBox
                                width: parent.width - browseOpen.width - parent.spacing
                                text: window.editor.fileManagerOpenCommand
                                // The path outside qsTr(): lupdate reads backslashes in QML strings wrongly.
                                placeholder: qsTr("例如 %1").arg("\"C:\\Program Files\\Tessoa\\tessoa.exe\" {path}")
                                onEditingFinished: window.editor.fileManagerOpenCommand = text
                            }
                            FlatButton {
                                dpr: window.dpr
                                id: browseOpen
                                text: qsTr("浏览…")
                                onClicked: {
                                    const command = window.editor.pickFileManagerProgram()
                                    if (command.length > 0) {
                                        window.editor.fileManagerOpenCommand = command
                                        openCommandBox.text = Qt.binding(() => window.editor.fileManagerOpenCommand) // the setting's again, not a copy
                                    }
                                }
                            }
                        },
                        Text {
                            text: qsTr("打开所在位置（选中文件）")
                            color: Theme.text
                            font.pixelSize: Theme.fontCaption
                        },
                        Row {
                            width: parent.width
                            spacing: 8

                            InputBox {
                                dpr: window.dpr
                                id: revealCommandBox
                                width: parent.width - browseReveal.width - parent.spacing
                                text: window.editor.fileManagerRevealCommand
                                placeholder: qsTr("可不填：就打开文件所在的文件夹")
                                onEditingFinished: window.editor.fileManagerRevealCommand = text
                            }
                            FlatButton {
                                dpr: window.dpr
                                id: browseReveal
                                text: qsTr("浏览…")
                                onClicked: {
                                    const command = window.editor.pickFileManagerProgram()
                                    if (command.length > 0) {
                                        window.editor.fileManagerRevealCommand = command
                                        revealCommandBox.text = Qt.binding(() => window.editor.fileManagerRevealCommand)
                                    }
                                }
                            }
                        },
                        Text {
                            visible: window.editor.fileManagerProblem.length > 0
                            width: parent.width
                            text: window.editor.fileManagerProblem
                            textFormat: Text.PlainText
                            color: Theme.danger
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        }
                    ]
                }

                SettingRow {
                    title: qsTr("资源管理器右键“用 Win顺 搜索此处”")
                    keywords: qsTr("右键;右键菜单;上下文菜单;搜索此文件夹;在此搜索;资源管理器;context menu").split(";")
                    description: qsTr("右键文件夹、文件夹空白处或磁盘，只在那里面搜；Windows 11 在“显示更多选项”里")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.explorerMenu
                        onToggled: (on) => window.editor.explorerMenu = on
                    }
                }

                SettingRow {
                    title: qsTr("资源管理器右键“贴到屏幕（Win顺）”")
                    keywords: qsTr("贴到屏幕;贴图;图片;右键;右键菜单;上下文菜单;资源管理器;截图;pin;picture;context menu").split(";")
                    description: window.editor.screenshotHistory
                        ? qsTr("右键图片文件（PNG、JPG、WebP 等）直接贴到屏幕上置顶；Windows 11 在“显示更多选项”里")
                        : qsTr("右键图片文件直接贴到屏幕上置顶；需先在“插件”里启用“截图”插件才会显示")

                    ToggleSwitch {
                        objectName: "explorerPinPictureSwitch"
                        dpr: window.dpr
                        checked: window.editor.explorerPinPicture
                        onToggled: (on) => window.editor.explorerPinPicture = on
                    }
                }

                SettingRow {
                    title: qsTr("资源管理器右键“挂到晾衣绳（Win顺）”")
                    keywords: qsTr("挂到晾衣绳;晾衣绳;晾衣架;图片;右键;右键菜单;上下文菜单;资源管理器;截图;clothesline;hang;picture;context menu").split(";")
                    description: window.editor.screenshotHistory
                        ? qsTr("右键图片文件，把它挂到屏幕顶部的截图晾衣绳上，之后随手复制或拖出去；排在“贴到屏幕”下面")
                        : qsTr("右键图片文件，把它挂到屏幕顶部的截图晾衣绳上；需先在“插件”里启用“截图”插件才会显示")

                    ToggleSwitch {
                        objectName: "explorerHangPictureSwitch"
                        dpr: window.dpr
                        checked: window.editor.explorerHangPicture
                        onToggled: (on) => window.editor.explorerHangPicture = on
                    }
                }

                SettingRow { // GitHub #358
                    title: qsTr("winshun:// 链接")
                    keywords: qsTr("链接;协议;网址;URL;网页;笔记;Obsidian;scheme;protocol;winshun").split(";")
                    description: qsTr("网页、笔记软件里的 winshun://search/关键词 链接点一下就用 Win顺 搜索")
                    tip: qsTr("winshun://search/合同 打开搜索框并填好“合同”；winshun://settings 打开设置。链接只会打字或打开设置，不会打开或运行文件")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.uriProtocol
                        onToggled: (on) => window.editor.uriProtocol = on
                    }
                }

                SettingRow { // GitHub #637
                    id: spacePreviewRow
                    title: qsTr("按空格预览文件")
                    keywords: qsTr("空格;预览;快速预览;预览窗格;固定;看一眼;资源管理器;桌面;对话框;打开;另存为;Directory Opus;DOpus;QuickLook;Seer;Quick Look;preview;space;peek;dialog").split(";")
                    description: qsTr("在资源管理器、Directory Opus、桌面或打开/另存为对话框选中文件按空格，不打开就能看内容")
                    tip: qsTr("再按空格或 Esc 关闭，方向键换下一个；按住空格看，松开就关。点标题栏的图钉，它固定在文件夹窗口旁边。重命名、地址栏、文件名框、打字定位文件时空格照常；开着 QuickLook 或 Seer 时由它们来预览")
                    unlocks: [spacePreviewFoldersRow, spacePreviewSkipRow]

                    ToggleSwitch {
                        dpr: window.dpr
                        objectName: "spacePreviewToggle"
                        checked: window.editor.spacePreview
                        Accessible.name: qsTr("按空格预览文件")
                        onToggled: (on) => window.editor.spacePreview = on
                    }
                }

                SettingRow { // GitHub #691
                    id: spacePreviewFoldersRow
                    sub: true
                    shown: window.editor.spacePreview
                    title: qsTr("文件夹也预览")
                    keywords: qsTr("文件夹;目录;空格;预览;不弹;folder;preview").split(";")
                    description: qsTr("关掉后，选中文件夹按空格不弹预览")
                    tip: qsTr("只管按空格打开：预览已经开着时，方向键换到文件夹上照样显示")

                    ToggleSwitch {
                        dpr: window.dpr
                        objectName: "spacePreviewFoldersToggle"
                        checked: window.editor.spacePreviewFolders
                        Accessible.name: qsTr("文件夹也预览")
                        onToggled: (on) => window.editor.spacePreviewFolders = on
                    }
                }

                SettingRow { // GitHub #691
                    id: spacePreviewSkipRow
                    sub: true
                    shown: window.editor.spacePreview
                    title: qsTr("不预览的文件类型")
                    keywords: qsTr("类型;扩展名;后缀;格式;排除;空格;预览;不弹;type;extension;preview").split(";")
                    values: window.editor.spacePreviewSkipTypes
                    description: qsTr("这些扩展名的文件按空格不弹预览，例如 exe、lnk")
                    tip: qsTr("只管按空格打开：预览已经开着时，方向键换到这些文件上照样显示")

                    body: [
                        Flow {
                            width: parent.width
                            spacing: 6
                            visible: window.editor.spacePreviewSkipTypes.length > 0

                            Repeater {
                                model: window.editor.spacePreviewSkipTypes

                                delegate: Chip {
                                    required property int index
                                    required property string modelData
                                    text: modelData
                                    marked: spacePreviewSkipRow.valueFound(modelData)
                                    onRemoveClicked: window.editor.removeSpacePreviewSkipType(index)
                                }
                            }
                        },
                        Row {
                            spacing: 8

                            InputBox {
                                dpr: window.dpr
                                id: previewSkipInput
                                objectName: "spacePreviewSkipInput"
                                width: 240
                                placeholder: qsTr("例如 exe, lnk")
                                onAccepted: if (window.editor.addSpacePreviewSkipTypes(text)) clear()
                            }
                            FlatButton {
                                dpr: window.dpr
                                text: qsTr("添加")
                                enabled: previewSkipInput.text.trim().length > 0
                                onClicked: if (window.editor.addSpacePreviewSkipTypes(previewSkipInput.text)) previewSkipInput.clear()
                            }
                        }
                    ]
                }

                SettingRow { // GitHub #669
                    id: arkePreviewRow
                    objectName: "arkePreviewRow"
                    property bool connected: window.editor.arkePreviewConnected
                    property string problem
                    onConnectedChanged: problem = ""
                    shown: window.editor.fileManagers.indexOf("arke") >= 0
                    title: qsTr("Arke 空格预览")
                    stackControl: width - 52 - arkePreviewButton.implicitWidth < 260
                    keywords: qsTr("Arke;空格预览;空格;预览;快速预览;预览窗格;固定;preview;space;Quick Look").split(";")
                    description: problem || (connected
                        ? qsTr("已连接。在 Arke 按空格预览，点图钉可固定在窗口旁")
                        : qsTr("在 Arke 设置的“集成”里，粘贴到“空格键用的预览程序”并按回车。此项独立生效"))
                    tip: qsTr("预览跟随当前 Arke 窗口的选中项。固定后切到其他软件也能看，回到 Arke 按空格或 Esc 关闭。清空预览程序一栏可恢复 Arke 自带预览")

                    FlatButton {
                        id: arkePreviewButton
                        objectName: "arkePreviewButton"
                        dpr: window.dpr
                        text: arkePreviewRow.connected ? qsTr("重新复制") : qsTr("复制并打开 Arke 设置")
                        onClicked: arkePreviewRow.problem = window.editor.connectArkePreview()
                    }
                }

                SettingRow {
                    id: explorerTypingRow
                    title: qsTr("在资源管理器里直接打字搜索")
                    keywords: qsTr("打字;输入;直接搜索;当前文件夹;资源管理器;Listary;type to search;explorer").split(";")
                    description: qsTr("文件列表有焦点时直接打字即可用 Win顺 搜索")
                    tip: qsTr("和 Listary 一样，代替资源管理器自带的“按首字母跳到文件”")
                    unlocks: [explorerTypingFrameRow, folderTypingRow]

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.explorerTyping
                        onToggled: (on) => window.editor.explorerTyping = on
                    }
                }

                SettingRow { // GitHub #548, #556
                    id: explorerTypingFrameRow
                    sub: true
                    shown: window.editor.explorerTyping
                    title: qsTr("给选中的文件加框")
                    keywords: qsTr("框;边框;选中;高亮;强调色;细线;资源管理器;frame;highlight;selection").split(";")
                    description: qsTr("用上下键挑结果时，资源管理器里对应的文件加一圈强调色细线")
                    tip: qsTr("资源管理器在搜索框后面时，它自己的选中只是一层很淡的灰色；关掉后就只有资源管理器自己的选中样子")

                    ToggleSwitch {
                        dpr: window.dpr
                        objectName: "explorerTypingFrameToggle"
                        checked: window.editor.explorerTypingFrame
                        Accessible.name: qsTr("给选中的文件加框")
                        onToggled: (on) => window.editor.explorerTypingFrame = on
                    }
                }

                SettingRow { // GitHub #314
                    id: desktopTypingRow
                    title: qsTr("在桌面上直接打字搜索")
                    keywords: qsTr("桌面;打字;输入;直接搜索;图标;desktop;type to search").split(";")
                    description: qsTr("点一下桌面后直接打字，即可用 Win顺 搜索整台电脑")
                    tip: qsTr("代替桌面自带的“按首字母跳到图标”；重命名图标时不受影响")

                    ToggleSwitch {
                        dpr: window.dpr
                        objectName: "desktopTypingToggle"
                        checked: window.editor.desktopTyping
                        onToggled: (on) => window.editor.desktopTyping = on
                    }
                }

                SettingRow {
                    id: opusTypingRow
                    title: qsTr("在 Directory Opus 里直接打字搜索")
                    keywords: qsTr("Opus;DOpus;直接打字;输入;当前文件夹;双栏;type to search").split(";")
                    description: qsTr("文件列表有焦点时，输入字母或数字即可搜索当前文件夹")
                    tip: qsTr("符号键保留给 Opus，重命名和地址栏输入不受影响")
                    unlocks: [opusScopeRow, folderTypingRow]

                    ToggleSwitch {
                        dpr: window.dpr
                        objectName: "opusTypingToggle"
                        checked: window.editor.opusTyping
                        Accessible.name: qsTr("在 Directory Opus 里直接打字搜索")
                        onToggled: (on) => window.editor.opusTyping = on
                    }
                }

                SettingRow {
                    id: oneCommanderTypingRow
                    title: qsTr("在 OneCommander 里直接打字搜索")
                    keywords: qsTr("OneCommander;One Commander;直接打字;输入;当前文件夹;双栏;type to search").split(";")
                    description: qsTr("文件列表有焦点时，输入字母或数字即可搜索当前文件夹")
                    tip: qsTr("代替 OneCommander 自带的“按首字母筛选”；符号键、侧栏、重命名和地址栏输入不受影响")
                    unlocks: [folderTypingRow]

                    ToggleSwitch {
                        dpr: window.dpr
                        objectName: "oneCommanderTypingToggle"
                        checked: window.editor.oneCommanderTyping
                        Accessible.name: qsTr("在 OneCommander 里直接打字搜索")
                        onToggled: (on) => window.editor.oneCommanderTyping = on
                    }
                }

                SettingRow {
                    id: arkeTypingRow
                    title: qsTr("在 Arke 里直接打字搜索")
                    keywords: qsTr("Arke;直接打字;输入;当前文件夹;双栏;type to search").split(";")
                    description: qsTr("文件列表有焦点时，输入字母或数字即可搜索当前文件夹")
                    tip: qsTr("仅在 Arke 能识别当前文件夹和列表焦点时生效，重命名、地址栏和侧栏保留原有输入方式")
                    unlocks: [folderTypingRow]

                    ToggleSwitch {
                        dpr: window.dpr
                        objectName: "arkeTypingToggle"
                        checked: window.editor.arkeTyping
                        Accessible.name: qsTr("在 Arke 里直接打字搜索")
                        onToggled: (on) => window.editor.arkeTyping = on
                    }
                }

                SettingRow { // GitHub #82
                    id: opusScopeRow
                    sub: true
                    shown: window.editor.opusTyping
                    title: qsTr("在 Directory Opus 里搜索的范围")
                    keywords: qsTr("Opus;DOpus;打字;范围;整个电脑;全盘;当前文件夹;type to search;scope").split(";")
                    description: qsTr("搜索框出现在文件列表的右下角")
                    tip: qsTr("整个电脑：搜索框里不带当前路径，直接全盘搜索")

                    ScopeTabs {
                        labels: [qsTr("当前文件夹"), qsTr("整个电脑")]
                        current: window.editor.opusTypingScope === "all" ? 1 : 0
                        onActivated: (index) => window.editor.opusTypingScope = index === 1 ? "all" : "folder"
                    }
                }

                SettingRow { // GitHub #110
                    id: folderTypingRow
                    sub: true
                    shown: window.editor.explorerTyping || window.editor.opusTyping || window.editor.oneCommanderTyping || window.editor.arkeTyping
                    title: qsTr("在文件夹里打字时")
                    keywords: qsTr("打字;当前文件夹;优先;只搜;其他位置;子文件夹;Listary;Ctrl+Shift+D;current folder;type to search").split(";")
                    description: qsTr("搜索时可按 Ctrl+Shift+D 临时切换范围")
                    tip: qsTr("当前文件夹优先：先列出当前文件夹及子文件夹的结果，再列出其他位置的结果，与 Listary 一致。只搜这一层：只列当前文件夹里直接放着的，不含子文件夹")

                    ScopeTabs {
                        labels: [qsTr("当前文件夹优先"), qsTr("只搜当前文件夹"), qsTr("只搜这一层")]
                        current: window.editor.folderTyping === "level" ? 2 : window.editor.folderTyping === "only" ? 1 : 0
                        onActivated: (index) => window.editor.folderTyping = index === 2 ? "level" : index === 1 ? "only" : "first"
                    }
                }

                SettingRow { // GitHub #40
                    title: qsTr("让其他软件把 Win顺 当作 Everything 搜索")
                    keywords: qsTr("Everything;兼容;Directory Opus;DOpus;Total Commander;TC;es.exe;SDK;IPC").split(";")
                    description: qsTr("Directory Opus、Total Commander 等软件里的 Everything 搜索由 Win顺 回答，不用再装 Everything")
                    tip: qsTr("Everything 自己在运行时仍由它回答。打开后，本机的程序都可以通过这个接口查到索引里的文件名；“不搜索的文件夹”也会建索引给它们查，只是不出现在 Win顺 自己的结果里")

                    ToggleSwitch {
                        dpr: window.dpr
                        objectName: "everythingCompatToggle"
                        checked: window.editor.everythingCompat
                        Accessible.name: qsTr("让其他软件把 Win顺 当作 Everything 搜索")
                        onToggled: (on) => window.editor.everythingCompat = on
                    }
                }
            }

            SettingsSection {
                page: window.integrationPage
                tab: 2
                width: parent.width
                title: qsTr("文件夹快捷菜单")
                glyph: "\uE8B7"

                SettingRow {
                    id: folderMenuRow
                    title: qsTr("在空白处弹出文件夹快捷菜单")
                    keywords: qsTr("双击;空白;空白处;收藏;收藏夹;最近;文件夹菜单;文件夹快捷菜单;资源管理器;桌面;Listary;double-click;folder menu").split(";")
                    // Off: its rows go, as under every other switch (GitHub #493).
                    unlocks: {
                        const rows = [folderMenuHowRow, folderMenuWhereRow, folderMenuGroupsRow, folderMenuFilesRow,
                                      folderMenuActionsRow, opusMenuRow]
                        for (let i = 0; i < folderMenuGroupsRow.unlocks.length; ++i) // a list property: no concat
                            rows.push(folderMenuGroupsRow.unlocks[i])
                        return rows
                    }
                    description: qsTr("在空白处双击或按中键弹出常用文件夹菜单，选中后直接在当前窗口打开")
                    tip: qsTr("Listary 正在运行时会自动交给 Listary 处理，避免弹出两个菜单。Total Commander 等别的文件管理器里认不出空白处，用下面的快捷键弹出")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.folderMenu
                        onToggled: (on) => window.editor.folderMenu = on
                    }
                }

                SettingRow {
                    id: folderMenuHowRow
                    sub: true
                    shown: window.editor.folderMenu
                    title: qsTr("触发方式")
                    description: qsTr("至少保留一项")
                    keywords: qsTr("双击;左键;中键;鼠标;滚轮;空白;文件夹菜单;Listary;double-click;middle").split(";")

                    ScopeTabs {
                        multiSelect: true
                        labels: [qsTr("双击鼠标左键"), qsTr("鼠标中键")]
                        checkedIndices: {
                            const list = []
                            if (window.editor.folderMenuDouble) list.push(0)
                            if (window.editor.folderMenuMiddle) list.push(1)
                            return list
                        }
                        onToggled: (index, on) => {
                            if (index === 0) window.editor.folderMenuDouble = on
                            else if (index === 1) window.editor.folderMenuMiddle = on
                        }
                    }
                }

                SettingRow {
                    id: folderMenuWhereRow
                    sub: true
                    shown: window.editor.folderMenu
                    title: qsTr("触发位置")
                    // Opus shows nothing of its rows from outside: it runs the
                    // menu itself once set up, in the row right below (#685).
                    description: opusMenuRow.shown ? qsTr("至少保留一项；Directory Opus 见下一行") : qsTr("至少保留一项")
                    keywords: qsTr("空白;文件夹菜单;资源管理器;桌面;位置;Listary").split(";")

                    ScopeTabs {
                        readonly property bool arke: window.editor.fileManagers.indexOf("arke") >= 0
                        multiSelect: true
                        labels: arke ? [qsTr("资源管理器"), qsTr("桌面"), "Arke"] : [qsTr("资源管理器"), qsTr("桌面")]
                        checkedIndices: {
                            const list = []
                            if (window.editor.folderMenuExplorer) list.push(0)
                            if (window.editor.folderMenuDesktop) list.push(1)
                            if (arke && window.editor.folderMenuArke) list.push(2)
                            return list
                        }
                        onToggled: (index, on) => {
                            if (index === 0) window.editor.folderMenuExplorer = on
                            else if (index === 1) window.editor.folderMenuDesktop = on
                            else if (index === 2) window.editor.folderMenuArke = on
                        }
                    }
                }

                SettingRow {
                    id: opusMenuRow
                    sub: true
                    // on | stale | off | taken | manual | busy (SettingsEditor::opusFolderMenu)
                    readonly property string setup: window.editor.opusFolderMenu
                    property bool copied: false
                    property bool confirming: false // Opus runs: it restarts after a second click
                    shown: window.editor.folderMenu && window.editor.fileManagers.indexOf("dopus") >= 0
                    title: qsTr("在 Directory Opus 的空白处也弹出")
                    keywords: qsTr("双击;中键;空白;此电脑;文件夹菜单;Directory Opus;Opus;dopus").split(";")
                    description: {
                        let text
                        switch (setup) {
                        case "on":
                            text = qsTr("已在 Opus 的设置里加好，按“触发方式”弹出")
                            break
                        case "stale":
                            text = qsTr("Opus 里设的是别处或旧版 Win顺 的命令（旧版的不支持中键，在“此电脑”里也不弹），更新一下就好")
                            break
                        case "off":
                            text = qsTr("要在 Opus 的设置里加一条命令，Win顺 可以替你加")
                            break
                        case "taken":
                            text = qsTr("Opus 里双击空白处已设成“%1”；换成 Win顺 的菜单后，点“取消设置”能换回来")
                                .arg(window.editor.opusFolderMenuTaken)
                            break
                        case "busy":
                            text = qsTr("正在设置 Opus…")
                            break
                        default:
                            text = qsTr("Opus 还没有设置文件（运行一次 Opus 就有了），或 Win顺 认不出它：照下面的步骤在 Opus 里设一次")
                        }
                        const problem = window.editor.opusFolderMenuProblem
                        return problem ? text + "\n" + problem : text
                    }
                    // By hand: when Win顺 cannot do it, or could not this time.
                    readonly property bool byHand: setup === "manual"
                        || (setup !== "busy" && window.editor.opusFolderMenuProblem !== "")
                    bodyShown: byHand

                    FlatButton {
                        dpr: window.dpr
                        visible: opusMenuRow.setup !== "manual"
                        enabled: opusMenuRow.setup !== "busy"
                        flat: opusMenuRow.setup === "on" && !opusMenuRow.confirming
                        text: opusMenuRow.confirming ? qsTr("会重启 Opus，再点一次")
                            : opusMenuRow.setup === "on" ? qsTr("取消设置")
                            : opusMenuRow.setup === "stale" ? qsTr("更新", "动词：把 Opus 里的命令换成这一份 Win顺 的")
                            : opusMenuRow.setup === "taken" ? qsTr("换成 Win顺 的菜单")
                            : opusMenuRow.setup === "busy" ? qsTr("正在设置…")
                            : qsTr("自动设置")
                        onClicked: {
                            window.editor.refreshOpusFolderMenu()
                            if (window.editor.opusRunning && !opusMenuRow.confirming) {
                                opusMenuRow.confirming = true
                                opusConfirmReset.restart()
                                return
                            }
                            opusMenuRow.confirming = false
                            window.editor.setOpusFolderMenu(opusMenuRow.setup !== "on")
                        }
                    }
                    FlatButton { // one button on the right: after a failed try it goes under the steps
                        dpr: window.dpr
                        visible: opusMenuRow.setup === "manual"
                        flat: true
                        text: qsTr("打开 Opus 设置")
                        onClicked: window.editor.openOpusPreferences()
                    }

                    Timer {
                        id: opusConfirmReset
                        interval: 4000
                        onTriggered: opusMenuRow.confirming = false
                    }

                    body: Column {
                        width: parent.width
                        spacing: 8

                        Text {
                            width: parent.width
                            text: qsTr("1. 打开 Opus 的“首选项 › 文件显示栏 › 鼠标 › 背景事件”（英文版：Preferences › File Displays › Mouse › Background Events），勾上“左键双击”下的“默认”\n2. 把它右边的命令（预填的 Go UP BACK 是回上一级）换成下面这条，点“确定”")
                            color: Theme.subtext
                            font.pixelSize: Theme.fontCaption
                            lineHeight: 1.3
                            wrapMode: Text.Wrap
                        }
                        Row {
                            width: parent.width
                            spacing: 8

                            InputBox {
                                dpr: window.dpr
                                id: opusCommand
                                width: parent.width - copyOpusCommand.width - parent.spacing
                                    - (openOpusPrefs.visible ? openOpusPrefs.width + parent.spacing : 0)
                                text: window.editor.opusFolderMenuCommand()
                                readOnly: true
                            }
                            FlatButton {
                                dpr: window.dpr
                                id: copyOpusCommand
                                text: opusMenuRow.copied ? qsTr("已复制") : qsTr("复制")
                                onClicked: {
                                    window.editor.copyText(opusCommand.text)
                                    opusMenuRow.copied = true
                                    copiedReset.restart()
                                }
                            }
                            FlatButton {
                                dpr: window.dpr
                                id: openOpusPrefs
                                visible: opusMenuRow.setup !== "manual" // there it is on the right
                                text: qsTr("打开 Opus 设置")
                                onClicked: window.editor.openOpusPreferences()
                            }
                        }
                    }

                    Timer {
                        id: copiedReset
                        interval: 2000
                        onTriggered: opusMenuRow.copied = false
                    }
                }

                SettingRow {
                    id: folderMenuGroupsRow
                    sub: true
                    shown: window.editor.folderMenu
                    // Each group's own rows show while the group is listed.
                    unlocks: {
                        const rows = [folderMenuFavoriteKindsRow]
                        for (let i = 0; i < folderMenuInlineRows.count; ++i)
                            rows.push(folderMenuInlineRows.itemAt(i))
                        return rows
                    }
                    title: qsTr("菜单里列出的内容")
                    description: qsTr("至少保留一项")
                    tip: qsTr("收藏夹中包含收藏的文件夹、文件、应用和自定义命令。最近文件夹取自 Windows 的“最近使用”记录和 Win顺 自己的历史（打开的是文件就算它所在的文件夹），新的在前，不含网络盘；关掉“记住搜索和打开过的项目”后不列")
                    keywords: qsTr("双击;文件夹菜单;收藏;收藏夹;自定义命令;最近;最近打开;其他窗口;别的窗口;已打开").split(";")

                    ScopeTabs {
                        multiSelect: true
                        labels: [qsTr("收藏夹"), qsTr("最近文件夹"), qsTr("其他窗口")]
                        checkedIndices: {
                            const list = []
                            if (window.editor.folderMenuFavorites) list.push(0)
                            if (window.editor.folderMenuRecent) list.push(1)
                            if (window.editor.folderMenuWindows) list.push(2)
                            return list
                        }
                        onToggled: (index, on) => {
                            if (index === 0) window.editor.folderMenuFavorites = on
                            else if (index === 1) window.editor.folderMenuRecent = on
                            else if (index === 2) window.editor.folderMenuWindows = on
                        }
                    }
                }

                SettingRow {
                    id: folderMenuFavoriteKindsRow
                    sub: true
                    shown: window.editor.folderMenu && window.editor.folderMenuFavorites
                    title: qsTr("收藏夹里显示的类型")
                    description: qsTr("至少保留一项；未勾选的类型不再出现，应用也可在菜单里直接展开或折叠")
                    keywords: qsTr("文件夹菜单;收藏夹;收藏;类型;隐藏;过滤;文件夹;文件;应用;系统设置;自定义命令;插件功能;折叠;展开;favorites;apps;plugins;hide;fold;collapse").split(";")

                    FlatButton {
                        objectName: "folderMenuManageFavoritesButton"
                        dpr: window.dpr
                        flat: true
                        text: qsTr("管理收藏夹")
                        trailingGlyph: "\uE76C"
                        onClicked: window.showPage(window.favoritesPage)
                    }

                    body: Flow {
                        objectName: "folderMenuFavoriteKindChoices"
                        width: parent.width
                        spacing: 4
                        Repeater {
                            model: [
                                { title: qsTr("文件夹"), setting: "folderMenuFavoriteFolders" },
                                { title: qsTr("文件"), setting: "folderMenuFavoriteFiles" },
                                { title: qsTr("应用"), setting: "folderMenuFavoriteApps" },
                                { title: qsTr("系统位置"), setting: "folderMenuFavoritePlaces" },
                                { title: qsTr("命令、网址和插件功能"), setting: "folderMenuFavoriteCommands" }
                            ]
                            delegate: ScopeTabs {
                                required property var modelData
                                required property int index
                                objectName: "folderMenuFavoriteKind" + index
                                dpr: window.dpr
                                multiSelect: true
                                labels: [modelData.title]
                                checkedIndices: window.editor[modelData.setting] ? [0] : []
                                onToggled: (index, on) => window.editor[modelData.setting] = on
                            }
                        }
                    }
                }

                Repeater { // the menu's order: favorites, recent, open
                    id: folderMenuInlineRows
                    model: [
                        { title: qsTr("收藏夹显示方式"), words: qsTr("文件夹菜单;直接显示收藏夹;直接显示;收藏;收藏夹;一级;二级;平铺;全部;数量;更多;展开;折叠;Listary;inline;favorites"),
                          group: "folderMenuFavorites", setting: "folderMenuFavoritesInline" },
                        { title: qsTr("最近的文件夹显示方式"), words: qsTr("文件夹菜单;直接显示最近的文件夹;直接显示;最近;一级;二级;平铺;全部;数量;更多;展开;折叠;Listary;inline;recent;folders"),
                          group: "folderMenuRecent", setting: "folderMenuRecentInline" },
                        { title: qsTr("已打开的文件夹显示方式"), words: qsTr("文件夹菜单;直接显示已打开的文件夹;直接显示;已打开;其他窗口;一级;二级;平铺;全部;数量;更多;展开;折叠;Listary;inline;open;windows;folders"),
                          group: "folderMenuWindows", setting: "folderMenuWindowsInline" }
                    ]
                    delegate: SettingRow {
                        id: inlineFoldersRow
                        required property var modelData
                        readonly property int count: window.editor[modelData.setting]
                        property int lastLimit: count > 0 ? count : 5
                        onCountChanged: if (count > 0) lastLimit = count
                        sub: true
                        shown: window.editor.folderMenu && window.editor[modelData.group]
                        title: modelData.title
                        description: count === 0
                                     ? qsTr("收进二级菜单，保持顶层菜单紧凑")
                                     : count < 0
                                       ? qsTr("全部直接列在顶层菜单，过多时可滚动")
                                       : qsTr("顶层直接显示前 %1 个，其余收进“更多…”").arg(count)
                        keywords: modelData.words.split(";")
                        ScopeTabs {
                            objectName: inlineFoldersRow.modelData.setting + "Mode"
                            anchors.verticalCenter: parent.verticalCenter
                            dpr: window.dpr
                            labels: [qsTr("二级菜单"), qsTr("前几个"), qsTr("全部")]
                            current: inlineFoldersRow.count === 0 ? 0 : inlineFoldersRow.count < 0 ? 2 : 1
                            onActivated: (index) => {
                                if (index === 0) window.editor[inlineFoldersRow.modelData.setting] = 0
                                else if (index === 2) window.editor[inlineFoldersRow.modelData.setting] = -1
                                else window.editor[inlineFoldersRow.modelData.setting] = inlineFoldersRow.lastLimit
                            }
                        }
                        InputBox {
                            objectName: inlineFoldersRow.modelData.setting
                            anchors.verticalCenter: parent.verticalCenter
                            visible: inlineFoldersRow.count > 0
                            width: 56
                            dpr: window.dpr
                            horizontalAlignment: TextInput.AlignHCenter
                            text: String(Math.max(1, inlineFoldersRow.count))
                            validator: IntValidator { bottom: 1; top: 20 }
                            onEditingFinished: {
                                const count = parseInt(text, 10)
                                if (!isNaN(count) && count >= 1 && count <= 20)
                                    window.editor[inlineFoldersRow.modelData.setting] = count
                                text = Qt.binding(() => String(Math.max(1, inlineFoldersRow.count)))
                            }
                        }
                    }
                }

                SettingRow { // GitHub #384
                    id: folderMenuFilesRow
                    sub: true
                    shown: window.editor.folderMenu
                    title: qsTr("文件夹的子列也列出文件")
                    description: qsTr("文件夹在前、文件在后，点一下文件就打开；打开、保存对话框里仍只列文件夹")
                    keywords: qsTr("文件夹菜单;文件;子列;子菜单;列出文件;打开文件;Listary;files").split(";")

                    ToggleSwitch {
                        objectName: "folderMenuFilesSwitch"
                        dpr: window.dpr
                        checked: window.editor.folderMenuFiles
                        onToggled: (on) => window.editor.folderMenuFiles = on
                    }
                }

                SettingRow { // GitHub #200
                    id: folderMenuActionsRow
                    sub: true
                    shown: window.editor.folderMenu
                    title: qsTr("菜单里的操作")
                    description: qsTr("菜单末尾的“在此搜索”“复制路径”“收藏这个文件夹”等；没勾选的不再出现")
                    keywords: qsTr("文件夹菜单;搜索;复制路径;复制地址;copy path;命令提示符;cmd;PowerShell;收藏;设置;隐藏;search;command prompt;favorites;settings").split(";")

                    body: Flow {
                        objectName: "folderMenuActionChoices"
                        width: parent.width
                        spacing: 4
                        Repeater {
                            model: [
                                { title: qsTr("搜索"), setting: "folderMenuItemSearch" },
                                { title: qsTr("复制路径"), setting: "folderMenuItemCopyPath" },
                                { title: qsTr("命令提示符"), setting: "folderMenuItemCmd" },
                                { title: qsTr("PowerShell"), setting: "folderMenuItemPowerShell" },
                                { title: qsTr("收藏"), setting: "folderMenuItemFavorite" },
                                { title: qsTr("设置"), setting: "folderMenuItemSettings" }
                            ]
                            delegate: ScopeTabs {
                                required property var modelData
                                required property int index
                                objectName: "folderMenuAction" + index
                                dpr: window.dpr
                                multiSelect: true
                                labels: [modelData.title]
                                checkedIndices: window.editor[modelData.setting] ? [0] : []
                                onToggled: (index, on) => window.editor[modelData.setting] = on
                            }
                        }
                    }
                }

                SettingRow {
                    id: folderMenuHotkeyRow
                    // Shown with the double click off too: the hotkey alone
                    // brings the menu (GitHub #25).
                    title: qsTr("用快捷键弹出文件夹菜单")
                    keywords: qsTr("快捷键;热键;组合键;文件夹菜单;收藏;最近;对话框;Directory Opus;Total Commander;XYplorer;Pulse;OneCommander;Arke;hotkey;folder menu").split(";")
                    values: [window.editor.folderMenuHotkey]
                    description: qsTr("双击被占用时使用，在文件管理器或对话框中按下即可弹出菜单")
                    tip: qsTr("支持资源管理器、桌面、Directory Opus、Total Commander、XYplorer、OneCommander、Arke 及“打开/另存为”对话框（在当前窗口跳转）；在 Pulse 中交给 Pulse 处理；在其他窗口中用默认文件管理器打开。再按一次关闭")

                    FlatButton {
                        dpr: window.dpr
                        visible: window.editor.folderMenuHotkey.length > 0 && !folderMenuHotkeyRecorder.recording
                        flat: true
                        text: qsTr("清除")
                        onClicked: window.editor.folderMenuHotkey = ""
                    }
                    HotkeyRecorder {
                        id: folderMenuHotkeyRecorder
                        hotkey: window.editor.folderMenuHotkey
                        onRecorded: (hotkey) => window.editor.folderMenuHotkey = hotkey
                    }

                    body: Text {
                        visible: window.editor.folderMenuHotkeyError.length > 0
                        width: parent.width
                        text: window.editor.folderMenuHotkeyError
                        color: Theme.danger
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                    }
                }
            }

            SettingsSection {
                page: window.integrationPage
                tab: 3
                width: parent.width
                title: qsTr("对话框联动")
                glyph: "\uE8E5"

                SettingRow {
                    title: qsTr("Ctrl+G 转到文件管理器的文件夹")
                    keywords: qsTr("跳转;转到;对话框;另存为;打开文件;资源管理器;Total Commander;Directory Opus;XYplorer;Pulse;OneCommander;Arke;Tessoa;Rustyfiles;jump").split(";")
                    description: qsTr("在“打开”“另存为”里按 Ctrl+G，转到文件管理器当前的文件夹")
                    tip: qsTr("支持资源管理器、Total Commander、Directory Opus、XYplorer、Pulse、OneCommander、Arke（0.11 及以上）、Tessoa（0.22 及以上）和 Rustyfiles；开着多个窗口或标签时，连续按 Ctrl+G 依次切换")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.dialogJump
                        onToggled: (on) => window.editor.dialogJump = on
                    }
                }

                SettingRow {
                    id: dialogBarRow
                    title: qsTr("对话框旁的搜索框")
                    keywords: qsTr("对话框;另存为;打开文件;保存").split(";")
                    unlocks: [dialogTypingRow, dialogBarPlaceRow, dialogBarScopeRow, dialogBarSuggestionsRow, dialogBarHoverRow,
                              dialogBarSuggestionSourcesRow]
                    description: qsTr("在“打开”“另存为”旁搜文件夹和文件，选中后直接转过去")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.dialogBar
                        onToggled: (on) => window.editor.dialogBar = on
                    }
                }

                SettingRow { // GitHub #686
                    id: dialogTypingRow
                    sub: true
                    shown: window.editor.dialogBar
                    title: qsTr("在文件列表里直接打字搜索")
                    keywords: qsTr("打字;直接打字;输入;对话框;文件列表;当前文件夹;Listary;type to search").split(";")
                    description: qsTr("点到文件列表里打字，直接进搜索框")
                    tip: qsTr("当前文件夹里的结果排在前面；按 Esc 回到文件列表。改名、文件名框、地址栏里的输入不受影响；以管理员身份运行的程序的窗口里不生效")

                    ToggleSwitch {
                        objectName: "dialogTypingToggle"
                        dpr: window.dpr
                        checked: window.editor.dialogTyping
                        Accessible.name: qsTr("在文件列表里直接打字搜索")
                        onToggled: (on) => window.editor.dialogTyping = on
                    }
                }

                SettingRow {
                    id: dialogBarPlaceRow
                    sub: true
                    shown: window.editor.dialogBar
                    title: qsTr("搜索框的位置")
                    keywords: qsTr("位置;下方;左边;右边;对话框").split(";")
                    description: qsTr("“自动”时放在下方，放不下就换到旁边")

                    ScopeTabs {
                        dpr: window.dpr
                        labels: [qsTr("自动"), qsTr("下方"), qsTr("左边"), qsTr("右边")]
                        current: Math.max(0, window.dialogBarPlaces.indexOf(window.editor.dialogBarPlace))
                        onActivated: (index) => window.editor.dialogBarPlace = window.dialogBarPlaces[index]
                    }
                }

                SettingRow { // GitHub #286, #507: the whole PC unless chosen otherwise
                    id: dialogBarScopeRow
                    sub: true
                    shown: window.editor.dialogBar
                    title: qsTr("搜索的范围")
                    keywords: qsTr("范围;整个电脑;当前文件夹;优先;只搜;其他位置;子文件夹;Ctrl+Shift+D;current folder;scope").split(";")
                    description: qsTr("搜索时可按 Ctrl+Shift+D 切换")
                    tip: qsTr("整个电脑：和搜索框一样，按匹配程度排。当前文件夹优先：先列出对话框所在文件夹及子文件夹里的结果，再列出其他位置的；收藏的仍在最前。只搜当前文件夹：只列那个文件夹及子文件夹里的")

                    ScopeTabs {
                        objectName: "dialogBarScopeTabs"
                        dpr: window.dpr
                        labels: [qsTr("整个电脑"), qsTr("当前文件夹优先"), qsTr("只搜当前文件夹")]
                        current: ["all", "first", "only"].indexOf(window.editor.dialogBarScope)
                        onActivated: (index) => window.editor.dialogBarScope = ["all", "first", "only"][index]
                    }
                }

                SettingRow {
                    id: dialogBarSuggestionsRow
                    sub: true
                    shown: window.editor.dialogBar
                    readonly property bool anySource: window.editor.dialogBarSuggestOpen
                                                   || window.editor.dialogBarSuggestClipboard
                                                   || window.editor.dialogBarSuggestFavorites
                                                   || window.editor.dialogBarSuggestRecent
                    title: qsTr("点进来就列出常用位置")
                    keywords: qsTr("最近;常用;隐私;建议;列表;对话框").split(";")
                    description: anySource
                                 ? qsTr("点进空白搜索框立即列出下方勾选的位置；关掉后打字才出结果，按 ↓ 仍可展开")
                                 : qsTr("下方未勾选任何常用位置来源；勾选后生效")

                    ToggleSwitch {
                        objectName: "dialogBarSuggestionsToggle"
                        dpr: window.dpr
                        checked: window.editor.dialogBarSuggestions
                        Accessible.name: qsTr("点进来就列出常用位置")
                        onToggled: (on) => window.editor.dialogBarSuggestions = on
                    }
                }

                SettingRow { // GitHub #686
                    id: dialogBarHoverRow
                    sub: true
                    shown: window.editor.dialogBar
                    title: qsTr("鼠标停上去就展开列表")
                    keywords: qsTr("悬停;鼠标;停留;自动展开;收藏;最近;对话框;hover").split(";")
                    description: qsTr("停在搜索框或收藏、最近按钮上展开，移开就收起")
                    tip: qsTr("展开时不抢对话框的输入；停在搜索框上展开的是常用位置，需要上面的“点进来就列出常用位置”开着")

                    ToggleSwitch {
                        objectName: "dialogBarHoverToggle"
                        dpr: window.dpr
                        checked: window.editor.dialogBarHover
                        Accessible.name: qsTr("鼠标停上去就展开列表")
                        onToggled: (on) => window.editor.dialogBarHover = on
                    }
                }

                SettingRow {
                    id: dialogBarSuggestionSourcesRow
                    sub: true
                    shown: window.editor.dialogBar
                    stackControl: true
                    title: qsTr("常用位置里列出的内容")
                    keywords: qsTr("常用位置;弹出;已打开;目录;文件夹;剪贴板;收藏夹;最近;隐私;对话框;open;clipboard;favorites;recent;privacy").split(";")
                    description: qsTr("未勾选的不会列出，按 ↓ 也不会显示，不影响搜索；全部取消则只保留搜索")
                    tip: qsTr("“最近使用”取自 Windows 的“最近使用”记录和 Win顺 自己的历史，新的在前，不含网络盘；关掉“记住搜索和打开过的项目”后不列。打开文件的窗口里列最近打开过的文件（只列它能打开的类型），别的窗口里列文件夹")

                    ScopeTabs {
                        objectName: "dialogBarSuggestionSourcesTabs"
                        multiSelect: true
                        dpr: window.dpr
                        labels: [qsTr("已打开文件夹"), qsTr("剪贴板"), qsTr("收藏夹"), qsTr("最近使用")]
                        checkedIndices: {
                            const list = []
                            if (window.editor.dialogBarSuggestOpen) list.push(0)
                            if (window.editor.dialogBarSuggestClipboard) list.push(1)
                            if (window.editor.dialogBarSuggestFavorites) list.push(2)
                            if (window.editor.dialogBarSuggestRecent) list.push(3)
                            return list
                        }
                        onToggled: (index, on) => {
                            if (index === 0) window.editor.dialogBarSuggestOpen = on
                            else if (index === 1) window.editor.dialogBarSuggestClipboard = on
                            else if (index === 2) window.editor.dialogBarSuggestFavorites = on
                            else if (index === 3) window.editor.dialogBarSuggestRecent = on
                        }
                    }
                }

                SettingRow {
                    title: qsTr("对话框自动转到文件管理器的文件夹")
                    keywords: qsTr("自动跳转;跟随;对话框;另存为;资源管理器;Total Commander;Directory Opus;XYplorer;Pulse;OneCommander;Arke;Tessoa;Rustyfiles").split(";")
                    unlocks: [dialogAutoJumpWhenRow]
                    description: qsTr("不用按 Ctrl+G，对话框自己转到文件管理器当前的文件夹")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.dialogAutoJump
                        onToggled: (on) => window.editor.dialogAutoJump = on
                    }
                }

                SettingRow {
                    id: dialogAutoJumpWhenRow
                    sub: true
                    shown: window.editor.dialogAutoJump
                    title: qsTr("什么时候转")
                    keywords: qsTr("自动跳转;切回来;上次保存的位置;对话框").split(";")
                    description: window.editor.dialogAutoJumpWhen === "back"
                                 ? qsTr("对话框先停在程序或 Windows 原本选的位置，从文件管理器切回来时再转过去")
                                 : qsTr("对话框一出现就转过去，不停在程序或 Windows 原本选的位置；想回去，点对话框搜索框上的“回到…”")

                    ScopeTabs {
                        labels: [qsTr("打开时"), qsTr("切回来时")]
                        current: window.editor.dialogAutoJumpWhen === "back" ? 1 : 0
                        onActivated: (index) => window.editor.dialogAutoJumpWhen = index === 1 ? "back" : "open"
                    }
                }

                SettingRow {
                    id: dialogBarAppsRow
                    shown: window.editor.dialogBarExcludedApps.length > 0
                    title: qsTr("在这些程序的对话框里停用")
                    keywords: qsTr("排除;黑名单;程序;对话框;exe").split(";")
                    values: window.editor.dialogBarExcludedApps
                    description: qsTr("不显示搜索框，也不自动转过去；Ctrl+G 照常可用。在搜索框的“更多”菜单里添加")

                    body: Flow {
                        width: parent.width
                        spacing: 6

                        Repeater {
                            model: window.editor.dialogBarExcludedApps

                            delegate: Chip {
                                required property int index
                                required property string modelData
                                text: modelData
                                marked: dialogBarAppsRow.valueFound(modelData)
                                onRemoveClicked: window.editor.removeDialogBarExcludedApp(index)
                            }
                        }
                    }
                }

                SettingRow {
                    id: dialogRulesRow
                    objectName: "dialogRulesRow"
                    title: qsTr("程序自己的选文件窗口")
                    keywords: qsTr("规则;自定义;对话框;识别;添加数据;ArcGIS;CAD;dialogs.json").split(";")
                    description: qsTr("有的程序用自己画的窗口选文件，上面几项认不出它。打开那个窗口，回来点“识别窗口”，它就也能搜、能转")
                                 + (window.editor.dialogRuleStatus.length > 0 ? "\n" + window.editor.dialogRuleStatus : "")

                    FlatButton {
                        objectName: "dialogRuleLearnButton"
                        dpr: window.dpr
                        text: window.editor.dialogRuleLearning ? qsTr("等待中…") : qsTr("识别窗口")
                        enabled: !window.editor.dialogRuleLearning
                        onClicked: window.editor.learnDialogRule()
                    }

                    FlatButton {
                        objectName: "dialogRuleFileButton"
                        dpr: window.dpr
                        text: qsTr("规则文件")
                        onClicked: window.editor.openDialogRules()
                    }
                }
            }
            // </page integration>
                } }
            }

            PageSlot {
                id: favoritesSlot
                index: window.favoritesPage
                host: settingsContext
                content: Component { SettingsPage {
                    host: settingsContext
                    parts: ({ favoritesSection: favoritesSection, dropPieRow: favoritesSection.dropPieRow,
                              dropPieHotkeyRow: favoritesSection.dropPieHotkeyRow })
                    recordingHotkey: favoritesSection.recordingKeys // a favorite shortcut's keys
            // <page favorites>
            FavoritesSection {
                id: favoritesSection
                page: window.favoritesPage
                width: parent.width
                favorites: window.editor.favorites
                editor: window.editor
                linksDroppable: fileDrop.linksSupported
                onRevealChoices: (choices) => {
                    window.layoutNow()
                    window.revealRow(choices)
                }
            }
            // </page favorites>
                } }
            }

            PageSlot {
                id: clipboardSlot
                index: window.clipboardPage
                host: settingsContext
                content: Component { SettingsPage {
                    host: settingsContext
                    parts: ({
                        captureKeywordError: captureKeywordError, // the probe's (--settings-reopen-check)
                        clipboardUiSizeRow: clipboardUiSizeRow,
                        clipboardOpenAtRow: clipboardOpenAtRow,
                        clipboardWinVRow: clipboardWinVRow,
                        clipboardHotkeyRow: clipboardHotkeyRow,
                        pastePlainHotkeyRow: pastePlainHotkeyRow,
                        clipboardHoldRow: clipboardHoldRow,
                        clipboardNumberKeysRow: clipboardNumberKeysRow,
                        clipboardDuplicatesRow: clipboardDuplicatesRow,
                        clipboardKeysSection: clipboardKeysSection,
                        clipEntryHotkeysSection: clipEntryHotkeysSection
                    })
                    recordingHotkey: clipHotkeyRecorder.recording || pastePlainHotkeyRecorder.recording
                                     || clipTapRecorder.recording || clipboardKeysSection.recording
                                     || clipEntryHotkeysSection.recordingId !== 0
                    onResetForReopen: {
                        clipHotkeyRecorder.stop()
                        pastePlainHotkeyRecorder.stop()
                        clipTapRecorder.stop()
                        clipboardDoubleTapRow.refused = ""
                        clipboardKeysSection.stopRecording()
                        clipEntryHotkeysSection.stopRecording()
                        appInput.clear()
                        captureKeywordBox.text = Qt.binding(() => window.editor.captureKeyword)
                        captureKeywordError.text = ""
                        clipImport.path = ""
                        clipImport.split = 1
                        clearClipboardButton.confirming = false
                    }
                    onOpened: {
                        clipImport.ditto = window.editor.dittoDatabase()
                        clipImport.copyq = window.editor.copyqData()
                    }
            // <page clipboard>
            SettingsSection {
                page: window.clipboardPage
                tab: 0
                width: parent.width
                title: qsTr("记录范围与图文识别")
                glyph: "\uE77F"
                note: qsTr("只存在这台电脑上，不会上传。按住 Ctrl 或 Shift 点击可以多选，合在一起粘贴。")

                SettingRow {
                    title: qsTr("记录剪贴板历史")
                    keywords: qsTr("剪切板;复制;历史;clipboard").split(";")
                    description: qsTr("关闭后停止监听并释放历史缓存，已有记录保留在本机。密码管理器复制的密码不会被记录")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.clipboard
                        onToggled: (on) => window.editor.clipboard = on
                    }
                }

                SettingRow {
                    objectName: "clipboardCopySoundRow"
                    sub: true
                    shown: window.editor.clipboard
                    title: qsTr("复制提示音")
                    keywords: qsTr("声音;音效;提示音;复制音;响一声;sound;beep").split(";")
                    description: qsTr("记下一次复制时轻响一声，按了 Ctrl+C 不用再猜有没有复制上")
                    tip: qsTr("打开时先响一声。密码管理器等不记录的复制不响；音量跟着 Windows 的“系统声音”")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.clipboardCopySound
                        onToggled: (on) => window.editor.clipboardCopySound = on
                    }
                }

                SettingRow {
                    sub: true
                    shown: window.editor.clipboard
                    title: qsTr("记录图片")
                    keywords: qsTr("截图;图片;照片;image").split(";")
                    description: window.editor.screenshotHistory
                                 ? qsTr("复制的图片也记下来；Win顺 截图在下方单独控制")
                                 : qsTr("截图和复制的图片也记下来")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.clipboardImages
                        onToggled: (on) => window.editor.clipboardImages = on
                    }
                }

                SettingRow {
                    sub: true
                    objectName: "clipboardScreenshotsRow"
                    title: qsTr("记录截图")
                    keywords: qsTr("截图;截屏;贴图;保存;复制;历史;screenshot;pin").split(";")
                    description: window.editor.clipboardScreenshots === "all"
                                 ? qsTr("复制、贴图、保存的 Win顺 截图都记进剪贴板历史")
                                 : window.editor.clipboardScreenshots === "copied"
                                 ? qsTr("只有点“复制”的 Win顺 截图记进剪贴板历史，只贴图或保存的不记")
                                 : qsTr("Win顺 截图不记进剪贴板历史；复制仍写入系统剪贴板，可直接粘贴")
                    shown: window.editor.screenshotHistory

                    ScopeTabs {
                        objectName: "clipboardScreenshotsTabs"
                        readonly property var modes: ["all", "copied", "off"]
                        labels: [qsTr("全部"), qsTr("仅复制时"), qsTr("不记录")]
                        current: Math.max(0, modes.indexOf(window.editor.clipboardScreenshots))
                        onActivated: (index) => window.editor.clipboardScreenshots = modes[index]
                    }
                }

                OcrPackageRow {
                    ocrPackage: window.editor.ocrPackage
                    onCopyRequested: (text) => window.editor.copyText(text)
                }

                OcrModelRow {
                    ready: window.editor.ocrPackage.available
                    ocrModel: window.editor.ocrPackage.preciseModel
                    onCopyRequested: (text) => window.editor.copyText(text)
                }

                OcrLanguageRow {
                    ready: window.editor.ocrPackage.available
                    ocrModel: window.editor.ocrPackage.preciseModel
                    onCopyRequested: (text) => window.editor.copyText(text)
                }

                FormulaModelRow {
                    shown: window.editor.screenshotInstalled || formulaModel.installed
                    formulaModel: window.editor.ocrPackage.formulaModel
                    onCopyRequested: (text) => window.editor.copyText(text)
                }

                SettingRow {
                    // The screenshots the screenshot plugin (winshun.capture)
                    // put in the history, listed by a word in the search box
                    // (App::screenshotKeyword); while the plugin is on.
                    sub: true
                    title: qsTr("截图历史关键词")
                    keywords: qsTr("截图;截图历史;截屏;关键词;screenshot").split(";")
                    values: [window.editor.captureKeyword]
                    description: window.editor.clipboardScreenshots === "off"
                                 ? qsTr("在搜索框输入“%1”加空格，列出已有截图（“记录截图”已关闭，新截图不再加入）；Enter 复制并粘贴，Ctrl+Enter 贴到屏幕，Delete 删除").arg(window.editor.captureKeyword)
                                 : qsTr("在搜索框输入“%1”加空格，列出截过的图，再输入文字按图里识别出的文字筛选；Enter 复制并粘贴，Ctrl+Enter 贴到屏幕，Delete 删除").arg(window.editor.captureKeyword)
                    shown: window.editor.screenshotHistory
                    bodyShown: captureKeywordError.text.length > 0

                    InputBox {
                        dpr: window.dpr
                        id: captureKeywordBox
                        width: 96
                        text: window.editor.captureKeyword
                        maximumLength: 16
                        function commit() {
                            captureKeywordError.text = window.editor.saveCaptureKeyword(text)
                            if (captureKeywordError.text.length === 0)
                                text = Qt.binding(() => window.editor.captureKeyword)
                        }
                        onAccepted: commit()
                        onEditingFinished: commit()
                    }

                    body: Text {
                        id: captureKeywordError
                        width: parent.width
                        color: Theme.danger
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                    }
                }

                SettingRow {
                    id: clipboardDuplicatesRow
                    objectName: "clipboardDuplicatesRow"
                    title: qsTr("保留重复项")
                    keywords: qsTr("重复;去重;合并;多次复制;再次复制;允许重复;Ditto;duplicate").split(";")
                    description: qsTr("同样的内容再复制一次，也记成新的一条；关闭时只留一条，移到最前")
                    tip: qsTr("连着复制同样的内容也各记一条。只有半秒内的重复才算同一次复制（有的程序复制一次会写两遍剪贴板）。从剪贴板里粘贴出去不算复制，不会多出一条")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.clipboardDuplicates
                        onToggled: (on) => window.editor.clipboardDuplicates = on
                    }
                }

                SettingRow { // GitHub #789
                    objectName: "clipboardPrivateWindowsRow"
                    title: qsTr("记录浏览器无痕窗口里的复制")
                    keywords: qsTr("无痕;隐私;隐身;无痕模式;隐私窗口;浏览器;Chrome;Edge;InPrivate;incognito;private").split(";")
                    description: window.editor.clipboardPrivateWindows
                                 ? qsTr("Chrome、Edge 等浏览器的无痕窗口里复制的内容也记进历史；密码管理器里的密码仍然不记")
                                 : qsTr("现在不记，和 Win+V 一样；打开后，密码管理器里的密码仍然不记")
                    tip: qsTr("Firefox 的隐私窗口除外：它的复制和密码在剪贴板上一模一样，分不出来，所以一直不记")

                    ToggleSwitch {
                        objectName: "clipboardPrivateWindowsSwitch"
                        dpr: window.dpr
                        checked: window.editor.clipboardPrivateWindows
                        onToggled: (on) => window.editor.clipboardPrivateWindows = on
                    }
                }

                SettingRow {
                    id: clipboardAppsRow
                    title: qsTr("不记录这些程序复制的内容")
                    keywords: qsTr("密码;隐私;排除;程序;截图;exe;KeePass").split(";")
                    values: window.editor.clipboardExcludedApps
                    description: qsTr("给密码管理器、外部截图工具等再加一层保险")

                    body: [
                        Flow {
                            width: parent.width
                            spacing: 6

                            Repeater {
                                model: window.editor.clipboardExcludedApps

                                delegate: Chip {
                                    required property int index
                                    required property string modelData
                                    text: modelData
                                    marked: clipboardAppsRow.valueFound(modelData)
                                    onRemoveClicked: window.editor.removeClipboardExcludedApp(index)
                                }
                            }
                        },
                        Row {
                            spacing: 8

                            InputBox {
                                dpr: window.dpr
                                id: appInput
                                width: 240
                                placeholder: qsTr("输入程序文件名，例如 KeePass.exe")
                                onAccepted: if (window.editor.addClipboardExcludedApp(text)) clear()
                            }
                            FlatButton {
                                dpr: window.dpr
                                text: qsTr("添加")
                                enabled: appInput.text.trim().length > 0
                                onClicked: if (window.editor.addClipboardExcludedApp(appInput.text)) appInput.clear()
                            }
                        }
                    ]
                }
            }

            SettingsSection {
                page: window.clipboardPage
                tab: 0
                width: parent.width
                title: qsTr("粘贴动作与列表显示")
                glyph: "\uE8C8"

                SettingRow {
                    title: qsTr("单击一条时")
                    keywords: qsTr("单击;点击;点一下;仅选中;不预览;关闭;off;单击复制;单击粘贴;只复制;直接粘贴;双击;远程;手机;触屏").split(";")
                    description: window.editor.clipboardClickAction === "none"
                                 ? qsTr("点一下只选中这一条，不打开预览，双击或按 Enter 粘贴。按住 Ctrl 或 Shift 点击是多选")
                                 : window.editor.clipboardClickAction === "copy"
                                   ? qsTr("点一下就复制并收起剪贴板，到要用的地方按 Ctrl+V。按住 Ctrl 或 Shift 点击是多选")
                                   : window.editor.clipboardClickAction === "paste"
                                     ? qsTr("点一下就粘贴，和 Windows 自带的剪贴板一样，手机远程操作时也方便。按住 Ctrl 或 Shift 点击是多选")
                                     : qsTr("点一下预览，双击或按 Enter 粘贴。按住 Ctrl 或 Shift 点击是多选")

                    ScopeTabs {
                        objectName: "clipboardClickChoice"
                        readonly property var actions: ["none", "select", "copy", "paste"]
                        labels: [qsTr("仅选中"), qsTr("预览"), qsTr("复制"), qsTr("粘贴")]
                        current: Math.max(0, actions.indexOf(window.editor.clipboardClickAction))
                        onActivated: (index) => window.editor.clipboardClickAction = actions[index]
                    }
                }

                SettingRow {
                    title: qsTr("默认粘贴为纯文本")
                    keywords: qsTr("纯文本;格式;去格式;无格式;去掉格式;富文本;样式;字体;保留格式;Word;WPS").split(";")
                    description: qsTr("粘贴文字时去掉字体、颜色、链接等格式，贴进 Word、WPS 也和打字一样。要保留格式时按 Shift+Enter，或在右键菜单里选“保留格式粘贴”")
                    tip: qsTr("单击、双击、Enter、Alt+数字和快速粘贴快捷键都按纯文本粘贴；文件和图片照常粘贴")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.clipboardPlainByDefault
                        onToggled: (on) => window.editor.clipboardPlainByDefault = on
                    }
                }

                SettingRow {
                    title: qsTr("用模拟键盘逐字输入粘贴文字")
                    keywords: qsTr("逐字输入;模拟键盘;打字;禁用粘贴;无法粘贴;密码框;远程桌面;虚拟机;type;keyboard").split(";")
                    description: qsTr("适合禁止 Ctrl+V 的密码框、远程桌面或虚拟机；只对 2000 字以内的纯文本生效，更长文字、图片和文件仍用常规粘贴。不开启时也可在列表右键菜单选“逐字输入”")
                    tip: qsTr("输入中途按 Esc 或切换窗口会立即停止，且不会覆盖系统剪贴板；管理员身份运行的程序里无法模拟输入")

                    ToggleSwitch {
                        objectName: "clipboardTypeTextPasteSwitch"
                        dpr: window.dpr
                        checked: window.editor.clipboardTypeTextPaste
                        onToggled: (on) => window.editor.clipboardTypeTextPaste = on
                    }
                }

                SettingRow { // a chat request, 2026-11-27: several entries pasted one after another
                    title: qsTr("打开时钉住")
                    keywords: qsTr("钉住;一直;保持;不收起;不关闭;连续粘贴;粘贴多条;Ctrl+T;pin;keep open;stay open").split(";")
                    description: qsTr("不用每次按 Ctrl+T：剪贴板打开就是钉住的，粘贴后不收起，适合连着粘贴好几条；按 Esc 关闭，Ctrl+T 可以临时取消")

                    ToggleSwitch {
                        objectName: "clipboardKeepPinnedSwitch"
                        dpr: window.dpr
                        checked: window.editor.clipboardKeepPinned
                        onToggled: (on) => window.editor.clipboardKeepPinned = on
                    }
                }

                SettingRow {
                    title: qsTr("粘贴后保持位置")
                    keywords: qsTr("位置;顺序;排序;跳到最前;置顶;不动;固定顺序;粘贴后").split(";")
                    description: qsTr("从列表里粘贴一条后留在原来的位置，不跳到最前面")
                    tip: qsTr("重新复制同样的内容仍会排到最前（开着“保留重复项”时是在最前新记一条）。粘贴过的条目右下角带蓝色对勾，也不会因“保留天数”到期而被删")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.clipboardKeepPlace
                        onToggled: (on) => window.editor.clipboardKeepPlace = on
                    }
                }

                SettingRow { // a side preview left open comes back with the window (GitHub #9; off since #174)
                    title: qsTr("再次打开时恢复预览")
                    keywords: qsTr("预览;恢复;记住;保留;保持;下次;再次;侧边;restore;preview").split(";")
                    description: window.editor.clipboardPreviewRestore
                                 ? qsTr("预览开着时关闭剪贴板，下次打开预览也跟着回来")
                                 : qsTr("关闭剪贴板时预览一起收起，下次打开从列表开始")

                    ToggleSwitch {
                        objectName: "clipboardPreviewRestoreSwitch"
                        dpr: window.dpr
                        checked: window.editor.clipboardPreviewRestore
                        onToggled: (on) => window.editor.clipboardPreviewRestore = on
                    }
                }

                SettingRow { // a key or a token copied comes in kept from view (GitHub #590)
                    title: qsTr("自动遮住密钥和令牌")
                    keywords: qsTr("密钥;令牌;Token;API Key;密码;脱敏;遮住;隐藏;打码;直播;录屏;共享屏幕;会议;secret;mask").split(";")
                    description: window.editor.clipboardMaskSecrets
                                 ? qsTr("复制到密钥、令牌时，列表和预览只显示它的头 4 位和尾 4 位，中间用圆点代替；粘贴出去仍是完整内容")
                                 : qsTr("复制的密钥、令牌和其他文字一样照常显示")
                    tip: qsTr("适合直播、录屏、共享屏幕时用。只认格式明确的：sk-、ghp_、AKIA 这类开头的密钥，JWT，私钥，以及 API_KEY=、token: 后面的值。想看某一条的完整内容，右键选“显示内容”；只对打开之后复制的内容生效")

                    ToggleSwitch {
                        objectName: "clipboardMaskSecretsSwitch"
                        dpr: window.dpr
                        checked: window.editor.clipboardMaskSecrets
                        Accessible.name: qsTr("自动遮住密钥和令牌")
                        onToggled: (on) => window.editor.clipboardMaskSecrets = on
                    }
                }

                SettingRow { // links by their page's title, which the preview reads (GitHub #573, #804)
                    title: qsTr("链接显示网页标题")
                    keywords: qsTr("链接;网址;网页;标题;摘要;简介;联网;预览;link;url;title;summary").split(";")
                    description: window.editor.clipboardLinkTitles
                                 ? qsTr("列表里显示网页标题和网址；看预览时访问这个网址，读出标题和简介")
                                 : qsTr("不访问链接的网址，列表和预览只显示网址")
                    tip: qsTr("只在你看某条链接的预览时才访问它，复制时不会。读到的标题也能被搜索找到")

                    ToggleSwitch {
                        objectName: "clipboardLinkTitlesSwitch"
                        dpr: window.dpr
                        checked: window.editor.clipboardLinkTitles
                        onToggled: (on) => window.editor.clipboardLinkTitles = on
                    }
                }

                SettingRow { // the tab it opens on (GitHub #404); also a tab's own menu, 打开时显示这里
                    title: qsTr("打开时显示")
                    keywords: qsTr("分组;默认;打开;标签;记住;上次;固定;文本;链接;图片;文件;tab;group").split(";")
                    description: qsTr("每次打开剪贴板先显示哪一栏；在分组上点右键也能设")

                    ChoiceBox {
                        id: clipboardOpenTabPicker
                        objectName: "clipboardOpenTabPicker"
                        implicitWidth: 180
                        implicitHeight: 36
                        model: window.editor.clipboardOpenTabs
                        textRole: "text"
                        valueRole: "value"
                        // A group since removed opens on 全部, the first.
                        currentIndex: Math.max(0, window.editor.clipboardOpenTabs.findIndex(t => t.value === window.editor.clipboardOpenTab))
                        onActivated: window.editor.clipboardOpenTab = currentValue
                        Accessible.name: qsTr("打开时显示")
                        dpr: window.dpr
                        leftPadding: 12
                        contentItem: Text {
                            text: clipboardOpenTabPicker.displayText
                            font: clipboardOpenTabPicker.font
                            color: clipboardOpenTabPicker.palette.buttonText
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                        }
                        Connections {
                            target: clipboardOpenTabPicker.popup
                            function onOpened() { window.frame.addPopup(clipboardOpenTabPicker.popup.background) }
                        }
                    }
                }

                SettingRow { // as Windows' own history (feedback 2026-11-30): Clipboard.simple
                    title: qsTr("简洁样式")
                    keywords: qsTr("简洁;简单;干净;精简;极简;隐藏;按钮;图标;来源;时间;底部;提示栏;文件名;Windows 11;Win11;minimal;clean").split(";")
                    description: qsTr("像 Windows 自带的剪贴板，每条只显示复制的内容：不显示类型图标、来源和时间、截图标记和图片的名字，收起窗口顶上的按钮和底部提示栏")
                    tip: qsTr("钉住 Ctrl+T、预览 Alt+P、查找分组 Ctrl+G 照常能用；有提示或选了多条时底部栏才出现。想让图片和文字一样高，把“图片缩略图”设为“小”")

                    ToggleSwitch {
                        objectName: "clipboardSimpleSwitch"
                        dpr: window.dpr
                        checked: window.editor.clipboardSimple
                        onToggled: (on) => window.editor.clipboardSimple = on
                    }
                }

                SettingRow {
                    title: qsTr("悬停预览")
                    description: qsTr("鼠标停在一条记录上时弹出预览。关掉后仍可用中键或快捷键打开侧边预览")

                    ToggleSwitch {
                        objectName: "clipboardHoverPreviewSwitch"
                        dpr: window.dpr
                        checked: window.editor.clipboardHoverPreview
                        onToggled: (on) => window.editor.clipboardHoverPreview = on
                    }
                }

                SettingRow {
                    title: qsTr("显示行内按钮")
                    description: qsTr("在选中或指向的记录上显示操作按钮。关掉后仍可用右键菜单和快捷键")

                    ToggleSwitch {
                        objectName: "clipboardRowButtonsSwitch"
                        dpr: window.dpr
                        checked: window.editor.clipboardRowButtons
                        onToggled: (on) => window.editor.clipboardRowButtons = on
                    }
                }

                SettingRow {
                    id: clipboardUiSizeRow
                    title: qsTr("剪贴板大小")
                    keywords: qsTr("字体;字号;文字大小;行高;密集;紧凑;宽松;ditto;Ctrl++;Ctrl+-;Ctrl+0;zoom;font size;dense").split(";")
                    description: qsTr("剪贴板文字和行高，可以和搜索框不同；在剪贴板里按 Ctrl++ / Ctrl+- 可快速调整，Ctrl+0 恢复跟随。密集是每条一行的小字")

                    body: PageTabs {
                        objectName: "clipboardSizeChoices"
                        width: parent.width
                        readonly property var sizes: ["follow", "dense", "compact", "standard", "roomy"]
                        labels: [qsTr("跟随界面大小"), qsTr("密集"), qsTr("紧凑"), qsTr("标准"), qsTr("宽松")]
                        current: Math.max(0, sizes.indexOf(window.editor.clipboardUiSize))
                        onActivated: (index) => window.editor.clipboardUiSize = sizes[index]
                    }
                }

                SettingRow {
                    title: qsTr("图片缩略图")
                    keywords: qsTr("缩略图;图片;截图;放大;看清;细节;等高;一样高;行高;整齐").split(";")
                    description: qsTr("小：图片那一行和别的一样高；大：缩略图能看清细节，不用打开预览")

                    ScopeTabs {
                        readonly property var sizes: ["small", "standard", "large"]
                        labels: [qsTr("小"), qsTr("标准"), qsTr("大")]
                        current: Math.max(0, sizes.indexOf(window.editor.clipboardPictureSize))
                        onActivated: (index) => window.editor.clipboardPictureSize = sizes[index]
                    }
                }
            }

            SettingsSection {
                page: window.clipboardPage
                tab: 0
                width: parent.width
                title: qsTr("弹出位置与窗口布局")
                glyph: "\uE740"

                SettingRow {
                    title: qsTr("剪贴板打开位置")
                    id: clipboardOpenAtRow
                    readonly property var places: ["caret", "pointer", "last"]
                    keywords: qsTr("位置;鼠标;指针;光标;跟随;弹出;输入框;固定;上次;记住;居中;中间").split(";")
                    description: window.editor.clipboardOpenAt === "last"
                                 ? qsTr("每次都开在同一处，大小不变：没拖过时在屏幕中间偏上，拖到别处就记住那里；有鼠标的那块屏幕上")
                                 : qsTr("每次打开时放在所选位置旁边，空间不足时自动调整到屏幕内")

                    ScopeTabs {
                        labels: [qsTr("输入光标旁"), qsTr("鼠标指针旁"), qsTr("上次的位置")]
                        current: Math.max(0, clipboardOpenAtRow.places.indexOf(window.editor.clipboardOpenAt))
                        onActivated: (index) => window.editor.clipboardOpenAt = clipboardOpenAtRow.places[index]
                    }
                }

                SettingRow {
                    // By the caret it opens under it, or over it where more
                    // rows fit there (GitHub #38, Placement.above). Never
                    // where it was last put.
                    sub: true
                    shown: window.editor.clipboardOpenAt !== "last"
                    title: qsTr("开在光标上方时翻转")
                    keywords: qsTr("布局;上方;下方;翻转;颠倒;倒序;顺序;搜索栏;搜索框;顶部;底部;固定").split(";")
                    // Off: laid out as under the caret, so the search box stays
                    // at the top (or under the entries with 搜索框位置 "far").
                    description: window.editor.clipboardFlipAbove
                                 ? (window.editor.clipboardSearchBoxSide === "far"
                                    ? qsTr("开在光标上方时上下翻过来：最新的条目挨着光标，越往上越早。关掉后，始终从上往下排")
                                    : qsTr("开在光标上方时上下翻过来：搜索框和最新的条目挨着光标，越往上越早。关掉后，搜索框始终在窗口顶部"))
                                 : (window.editor.clipboardSearchBoxSide === "far"
                                    ? qsTr("始终从上往下排，搜索框在条目下面")
                                    : qsTr("搜索框始终在窗口顶部，最新的条目在最上面"))

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.clipboardFlipAbove
                        onToggled: (on) => window.editor.clipboardFlipAbove = on
                    }
                }

                SettingRow {
                    // Off: the row keeps its buttons (搜索框位置 still places
                    // them); typed letters search nothing (ClipboardPage.fieldShown).
                    sub: true
                    title: qsTr("显示搜索框")
                    keywords: qsTr("搜索框;搜索;隐藏;关闭;输入框;打字").split(";")
                    description: window.editor.clipboardSimple // 简洁样式 has no buttons up there either
                                 ? qsTr("关掉后打字不再搜索；方向键、Enter 和快捷键照常")
                                 : qsTr("关掉后窗口顶上只留按钮，打字不再搜索；方向键、Enter 和快捷键照常")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.clipboardSearchBox
                        onToggled: (on) => window.editor.clipboardSearchBox = on
                    }
                }

                SettingRow {
                    // Not flipped, the window over the caret is laid out as
                    // under it, so "away" is then only "under the entries".
                    sub: true
                    title: qsTr("搜索框位置")
                    keywords: qsTr("布局;上方;下方;搜索框;位置;输入框;顶部;底部").split(";")
                    description: window.editor.clipboardFlipAbove
                                 ? qsTr("远离光标时，条目挨着光标，搜索框在窗口另一头")
                                 : qsTr("远离光标时，搜索框放到条目下面")

                    ScopeTabs {
                        labels: [qsTr("靠近光标"), qsTr("远离光标")]
                        current: window.editor.clipboardSearchBoxSide === "far" ? 1 : 0
                        onActivated: (index) => window.editor.clipboardSearchBoxSide = ["near", "far"][index]
                    }
                }

                SettingRow {
                    title: qsTr("全屏时不响应剪贴板快捷键")
                    keywords: qsTr("全屏;游戏;快捷键;屏蔽;暂停;clipboard;fullscreen").split(";")
                    description: qsTr("其他程序全屏时，快捷键不弹出剪贴板；仍然记录复制内容，也能从菜单手动打开")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.clipboardPauseInFullScreen
                        onToggled: (on) => window.editor.clipboardPauseInFullScreen = on
                    }
                }
            }

            SettingsSection {
                page: window.clipboardPage
                tab: 1
                width: parent.width
                title: qsTr("呼出剪贴板")
                glyph: "\uE765"

                SettingRow {
                    id: clipboardWinVRow
                    title: qsTr("用 Win+V 打开，代替 Windows 自带的剪贴板")
                    keywords: qsTr("Win+V;剪切板;代替;替换").split(";")
                    description: qsTr("Windows 的表情面板改用 Win+. 打开")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.clipboardWinV
                        onToggled: (on) => window.editor.clipboardWinV = on
                    }

                    body: Column {
                        readonly property string winV: window.editor.winVState
                        readonly property bool restartable: (winV === "waiting" || winV === "releasing")
                                                            && window.editor.canRestartExplorer

                        visible: statusText.text.length > 0
                        width: parent.width
                        spacing: 10

                        Text {
                            id: statusText
                            width: parent.width
                            text: {
                                switch (window.editor.winVState) {
                                case "on": return qsTr("已生效：Win+V 打开 Win顺的剪贴板")
                                case "waiting": return qsTr("资源管理器重启后生效，下次登录 Windows 时也会自动生效")
                                case "releasing": return qsTr("资源管理器重启后，Win+V 回到 Windows 自带的剪贴板")
                                case "failed": return window.editor.clipboardWinV
                                                      ? qsTr("没能修改 Windows 的设置，Win+V 仍是 Windows 自带的剪贴板")
                                                      : qsTr("没能修改 Windows 的设置，Win+V 仍被禁用")
                                case "blocked": return qsTr("Windows 的 Win+V 仍被禁用（可能是旧版 Win顺 或其他软件设置的）")
                                default: return ""
                                }
                            }
                            color: window.editor.winVState === "failed" ? Theme.danger
                                 : window.editor.winVState === "on" ? Theme.subtext : Theme.text
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        }
                        Row {
                            visible: parent.restartable
                            spacing: 12

                            FlatButton {
                                dpr: window.dpr
                                text: qsTr("现在重启资源管理器")
                                glyph: "" // Sync
                                onClicked: window.editor.restartExplorer()
                            }
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("任务栏会闪一下，打开的文件夹窗口会关闭")
                                color: Theme.faint
                                font.pixelSize: Theme.fontCaption
                            }
                        }
                        Row {
                            visible: window.editor.winVState === "blocked"
                                     || (window.editor.winVState === "failed" && !window.editor.clipboardWinV)
                            spacing: 12

                            FlatButton {
                                dpr: window.dpr
                                text: qsTr("还给 Windows")
                                onClicked: window.editor.giveBackToWindows("V")
                            }
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("任务栏会闪一下，打开的文件夹窗口会关闭")
                                color: Theme.faint
                                font.pixelSize: Theme.fontCaption
                            }
                        }
                    }
                }

                SettingRow {
                    id: clipboardHotkeyRow
                    title: qsTr("另设快捷键")
                    keywords: qsTr("快捷键;热键;组合键;hotkey").split(";")
                    values: [window.editor.clipboardHotkey]
                    description: qsTr("不想换掉 Win+V 时用，例如 Win+Alt+V")

                    FlatButton {
                        dpr: window.dpr
                        visible: window.editor.clipboardHotkey.length > 0 && !clipHotkeyRecorder.recording
                        flat: true
                        text: qsTr("清除")
                        onClicked: window.editor.clipboardHotkey = ""
                    }
                    HotkeyRecorder {
                        id: clipHotkeyRecorder
                        hotkey: window.editor.clipboardHotkey
                        onRecorded: (hotkey) => window.editor.clipboardHotkey = hotkey
                    }

                    body: Text {
                        visible: window.editor.clipboardHotkeyError.length > 0
                        width: parent.width
                        text: window.editor.clipboardHotkeyError
                        color: Theme.danger
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                    }
                }

                SettingRow {
                    id: clipboardDoubleTapRow
                    property string refused // why the key just pressed cannot be it
                    objectName: "clipboardDoubleTapRow"
                    title: qsTr("双击按键打开")
                    keywords: qsTr("双击;连按;呼出;剪切板;自定义;double tap;double ctrl;double alt;double shift;caps lock").split(";")
                    values: [window.editor.clipboardDoubleTapName]
                    description: window.editor.doubleCtrl && window.editor.doubleTapAction === "clipboard"
                                 ? qsTr("双击 %1 已经能打开（在“快捷键”里设的），这里可以再加一个键").arg(window.tapKey)
                                 : qsTr("连按两下打开，再连按两下收起。可以用左右 Ctrl、Alt、Shift，Caps Lock 或 F 键")

                    FlatButton {
                        dpr: window.dpr
                        visible: window.editor.clipboardDoubleTap.length > 0 && !clipTapRecorder.recording
                        flat: true
                        text: qsTr("清除")
                        onClicked: window.editor.clipboardDoubleTap = ""
                    }
                    HotkeyRecorder {
                        id: clipTapRecorder
                        objectName: "clipboardDoubleTapRecorder"
                        tapMode: true
                        hotkey: window.editor.clipboardDoubleTapName
                        prompt: qsTr("按一下想双击的键…")
                        placeholder: qsTr("点击设置按键")
                        onRecordingChanged: if (recording) clipboardDoubleTapRow.refused = ""
                        onRecorded: window.editor.clipboardDoubleTap = "" // Backspace
                        onKeyPressed: (key, modifiers, scanCode) => {
                            clipboardDoubleTapRow.refused = window.editor.recordClipboardDoubleTap(key, scanCode)
                            if (clipboardDoubleTapRow.refused.length === 0)
                                stop()
                        }
                    }

                    body: Text {
                        objectName: "clipboardDoubleTapProblem"
                        visible: text.length > 0
                        width: parent.width
                        text: clipboardDoubleTapRow.refused.length > 0 ? clipboardDoubleTapRow.refused : window.editor.clipboardDoubleTapProblem
                        color: Theme.danger
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                    }
                }

                SettingRow { // GitHub #408
                    id: pastePlainHotkeyRow
                    title: qsTr("粘贴为纯文本的快捷键")
                    keywords: qsTr("纯文本;去格式;无格式;清除格式;去掉格式;PureText;快捷键;热键;plain text;paste;hotkey").split(";")
                    values: [window.editor.pastePlainHotkey]
                    description: qsTr("在任何程序里按下，把剪贴板里的文字去掉字体、颜色和链接后粘贴，例如 Ctrl+Alt+V")
                    tip: qsTr("剪贴板里也换成纯文本。不记录剪贴板历史时也能用")

                    FlatButton {
                        dpr: window.dpr
                        visible: window.editor.pastePlainHotkey.length > 0 && !pastePlainHotkeyRecorder.recording
                        flat: true
                        text: qsTr("清除")
                        onClicked: window.editor.pastePlainHotkey = ""
                    }
                    HotkeyRecorder {
                        id: pastePlainHotkeyRecorder
                        objectName: "pastePlainHotkeyRecorder"
                        hotkey: window.editor.pastePlainHotkey
                        onRecorded: (hotkey) => window.editor.pastePlainHotkey = hotkey
                    }

                    body: Text {
                        visible: window.editor.pastePlainHotkeyError.length > 0
                        width: parent.width
                        text: window.editor.pastePlainHotkeyError
                        color: Theme.danger
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                    }
                }

                SettingRow {
                    id: clipboardHoldRow
                    title: qsTr("按住连按快捷键，松开粘贴")
                    keywords: qsTr("快捷键;按住;连按;松开;选择;Ditto;hotkey").split(";")
                    description: qsTr("按住修饰键每按一次往下选一条，松开粘贴")
                    tip: qsTr("按住快捷键里的 Ctrl、Alt、Shift 或 Win，每再按一下就往下选一条，松开就粘贴；按住约一秒再松开，粘贴第一条；按住时按 Esc 不粘贴。开启后按住再按快捷键不再关闭窗口")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.clipboardHoldToStep
                        onToggled: (on) => window.editor.clipboardHoldToStep = on
                    }
                }

                SettingRow {
                    title: qsTr("粘贴到以管理员身份运行的程序")
                    keywords: qsTr("管理员;权限;提权;粘贴不上;索引服务;admin;elevated").split(";")
                    description: qsTr("由索引服务代按粘贴键；关闭后只复制，要自己按 Ctrl+V")
                    tip: qsTr("Win顺 以普通权限运行，Windows 不让它向管理员程序发按键。开启后，选中的内容先放上剪贴板，再由索引服务在那个窗口里按一次 Ctrl+V（终端里是 Shift+Insert）；它只按这一组键，只对正在最前面的管理员窗口。没有安装索引服务时，仍然要自己按 Ctrl+V")

                    ToggleSwitch {
                        dpr: window.dpr
                        checked: window.editor.clipboardPasteElevated
                        onToggled: (on) => window.editor.clipboardPasteElevated = on
                    }
                }

                SettingRow {
                    id: clipboardShiftInsertRow
                    title: qsTr("用 Shift+Insert 粘贴的程序")
                    keywords: qsTr("终端;Shift+Insert;Ctrl+V;乱码;Xshell;MoTTY;MobaXterm;PuTTY;SSH;terminal").split(";")
                    values: window.editor.clipboardShiftInsertApps
                    description: qsTr("已内置支持 Xshell、MobaXterm / MoTTY、PuTTY、mintty 等终端；其他在粘贴时出现乱码的终端可添在这里")

                    body: [
                        Flow {
                            width: parent.width
                            spacing: 6

                            Repeater {
                                model: window.editor.clipboardShiftInsertApps

                                delegate: Chip {
                                    required property int index
                                    required property string modelData
                                    text: modelData
                                    marked: clipboardShiftInsertRow.valueFound(modelData)
                                    onRemoveClicked: window.editor.removeClipboardShiftInsertApp(index)
                                }
                            }
                        },
                        Row {
                            spacing: 8

                            InputBox {
                                dpr: window.dpr
                                id: shiftInsertAppInput
                                width: 240
                                placeholder: qsTr("输入程序文件名，例如 Xshell.exe")
                                onAccepted: if (window.editor.addClipboardShiftInsertApp(text)) clear()
                            }
                            FlatButton {
                                dpr: window.dpr
                                text: qsTr("添加")
                                enabled: shiftInsertAppInput.text.trim().length > 0
                                onClicked: if (window.editor.addClipboardShiftInsertApp(shiftInsertAppInput.text)) shiftInsertAppInput.clear()
                            }
                        }
                    ]
                }
            }

            SettingsSection {
                page: window.clipboardPage
                tab: 1
                width: parent.width
                title: qsTr("数字键快速粘贴")
                glyph: "\uE92E"

                SettingRow {
                    id: clipboardNumberKeysRow
                    title: qsTr("面板内数字键粘贴")
                    unlocks: [clipNumberHintsRow]
                    keywords: qsTr("快捷键;数字键;序号;Alt+1;Ctrl+1;冲突;hotkey").split(";")
                    description: (window.editor.clipboardPlainByDefault
                                  ? qsTr("打开剪贴板面板后，按 %1+1 粘贴当前可见的第 1 条，依此类推到第 9 条（随列表滚动更新）；加按 Shift 保留格式粘贴")
                                  : qsTr("打开剪贴板面板后，按 %1+1 粘贴当前可见的第 1 条，依此类推到第 9 条（随列表滚动更新）；加按 Shift 粘贴为纯文本"))
                                 .arg(window.editor.clipboardNumberKeys === "ctrl" ? "Ctrl" : "Alt")

                    ScopeTabs {
                        labels: ["Alt+1–9", "Ctrl+1–9", qsTr("关闭")]
                        current: Math.max(0, ["alt", "ctrl", "off"].indexOf(window.editor.clipboardNumberKeys))
                        onActivated: (index) => window.editor.clipboardNumberKeys = ["alt", "ctrl", "off"][index]
                    }

                    body: Text {
                        visible: window.editor.clipboardNumberKeysNote.length > 0
                        width: parent.width
                        text: window.editor.clipboardNumberKeysNote
                        color: Theme.subtext
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                    }
                }

                SettingRow {
                    id: clipNumberHintsRow
                    objectName: "clipNumberHintsRow"
                    sub: window.editor.clipboardNumberKeys !== "off"
                    shown: window.editor.clipboardNumberKeys !== "off" || window.editor.letterJump
                    title: qsTr("序号提示")
                    description: window.editor.clipboardNumberKeys === "off"
                                 ? qsTr("启动器、剪贴板和对话框搜索栏共用；关闭数字键时提前预览各行字母，轻按直达键后高亮触发")
                                 : qsTr("启动器、剪贴板和对话框搜索栏共用；隐藏提示不影响数字快捷键，关闭数字键时也用于预览字母直达")
                    keywords: qsTr("快捷键;数字键;字母;字母直达;图标;按住;显示;隐藏").split(";")

                    ScopeTabs {
                        labels: [qsTr("按住时显示"), qsTr("一直显示"), qsTr("不显示", "number hints")]
                        current: Math.max(0, ["held", "always", "off"].indexOf(window.editor.numberHints))
                        onActivated: (index) => window.editor.numberHints = ["held", "always", "off"][index]
                    }
                }

                SettingRow {
                    title: qsTr("不打开面板直接粘贴")
                    keywords: qsTr("全局;快捷键;数字键;直接粘贴;无需面板;Ctrl+1;Alt+1;Ditto;QuickClipboard").split(";")
                    description: qsTr("按“全部”列表的前九条粘贴，沿用“固定优先”顺序，不受搜索和分组影响。启用后会占用其他程序的同名快捷键，例如浏览器切换标签页。")

                    ScopeTabs {
                        labels: [qsTr("关闭"), "Ctrl+1–9", "Alt+1–9"]
                        current: Math.max(0, ["off", "ctrl", "alt"].indexOf(window.editor.clipboardQuickPaste))
                        onActivated: (index) => window.editor.clipboardQuickPaste = ["off", "ctrl", "alt"][index]
                    }

                    body: Text {
                        visible: window.editor.clipboardQuickPasteError.length > 0
                        width: parent.width
                        text: window.editor.clipboardQuickPasteError
                        color: Theme.danger
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                    }
                }

                SettingsLinkRow {
                    objectName: "clipboardLetterJumpLink"
                    iconName: "keyboard"
                    title: qsTr("字母直达")
                    description: {
                        if (!window.editor.letterJump)
                            return qsTr("未开启 · 轻按修饰键后按字母直接粘贴（含第九条以后），启动器和剪贴板共用")
                        const key = window.editor.letterJumpKey === "ctrl" ? "Ctrl"
                                  : window.editor.letterJumpKey === "alt" ? "Alt"
                                  : window.editor.letterJumpKey === "shift" ? "Shift"
                                  : window.editor.clipboardNumberKeys === "off" ? "Ctrl"
                                  : qsTr("跟随数字键")
                        return qsTr("已开启（%1）· 启动器和剪贴板共用").arg(key)
                    }
                    destination: qsTr("结果列表 › 操作习惯")
                    targetPage: "results"
                    targetPart: "letterJumpRow"
                }
            }

            SettingsSection {
                id: clipboardKeysSection
                objectName: "clipboardKeysSection"
                page: window.clipboardPage
                tab: 1
                width: parent.width
                title: qsTr("面板内快捷键")
                glyph: "\uE765" // Keyboard
                note: qsTr("打开剪贴板面板后使用。支持带 Ctrl 或 Alt 的组合键，或 F1–F24 功能键；清除后仍可从窗口按钮或右键菜单操作。")

                property Item recordingRow: null
                readonly property bool recording: recordingRow !== null
                readonly property list<string> words: qsTr("快捷键;按键;自定义;贴图;贴到屏幕;F3;钉住;Ctrl+T;预览;Alt+P;分组;Ctrl+G;固定;Ctrl+P;编辑;Ctrl+E;保存;Ctrl+S;备注;遮住;clipboard;shortcut;hotkey").split(";")

                function stopRecording() {
                    if (recordingRow)
                        recordingRow.stop()
                    recordingRow = null
                    for (let i = 0; i < clipActionKeyRows.count; ++i) {
                        const r = clipActionKeyRows.itemAt(i)
                        if (r)
                            r.error = ""
                    }
                }

                Repeater {
                    id: clipActionKeyRows
                    model: [
                        { id: "ToggleWindowPin", title: qsTranslate("ws::ClipboardKeys", "钉住窗口"),
                          desc: qsTr("一直显示在最上面，粘贴后也不收起") },
                        { id: "TogglePreview", title: qsTranslate("ws::ClipboardKeys", "打开 / 关闭预览"),
                          desc: qsTr("光标在搜索框末尾时，按 → 也能打开预览") },
                        { id: "FindGroup", title: qsTranslate("ws::ClipboardKeys", "查找分组"),
                          desc: qsTr("输入分组名称，回车进入") },
                        { id: "PinImage", title: qsTranslate("ws::ClipboardKeys", "贴到屏幕"),
                          desc: qsTr("把选中的图片或文字贴到屏幕（需安装截图插件）") },
                        { id: "Pin", title: qsTranslate("ws::ClipboardKeys", "固定 / 取消固定"),
                          desc: qsTr("固定后的条目不会过期") },
                        { id: "Edit", title: qsTranslate("ws::ClipboardKeys", "编辑图片 / 修改文字"),
                          desc: qsTr("图片打开编辑器，文字在预览区直接修改") },
                        { id: "SaveFiles", title: qsTranslate("ws::ClipboardKeys", "保存为文件"),
                          desc: qsTr("把选中的条目导出为文件") },
                        { id: "EditNote", title: qsTranslate("ws::ClipboardKeys", "加备注 / 改备注"),
                          desc: qsTr("给当前条目添加或修改备注，搜索备注也能找到") },
                        { id: "Mask", title: qsTranslate("ws::ClipboardKeys", "遮住 / 显示内容"),
                          desc: qsTr("在列表和预览里用圆点隐藏敏感内容") }
                    ]

                    delegate: SettingRow {
                        id: clipKeyRow

                        required property var modelData
                        readonly property var info: window.editor.clipboardKeys[modelData.id]
                                                    ?? ({ text: "", changed: false, defaultText: "", conflict: "" })
                        property string error

                        function stop() { clipKeyRecorder.stop() }

                        title: modelData.title
                        description: modelData.desc
                        keywords: clipboardKeysSection.words
                        values: [info.text]

                        FlatButton {
                            dpr: window.dpr
                            visible: clipKeyRow.info.text.length > 0 && (clipKeyRow.hovered || clipKeyRecorder.recording || activeFocus)
                            flat: true
                            text: qsTr("清除")
                            onClicked: {
                                clipKeyRecorder.stop()
                                clipKeyRow.error = ""
                                window.editor.clearClipboardKey(clipKeyRow.modelData.id)
                            }
                        }
                        FlatButton {
                            dpr: window.dpr
                            visible: clipKeyRow.info.changed
                            flat: true
                            text: qsTr("恢复默认")
                            onClicked: {
                                clipKeyRecorder.stop()
                                clipKeyRow.error = ""
                                window.editor.resetClipboardKey(clipKeyRow.modelData.id)
                            }
                        }
                        HotkeyRecorder {
                            id: clipKeyRecorder
                            objectName: "clipboardKey" + clipKeyRow.modelData.id
                            dpr: window.dpr
                            keyMode: true
                            keyMinimumWidth: 180
                            hotkey: clipKeyRow.info.text
                            prompt: qsTr("请按下按键…")
                            placeholder: qsTr("未设置")
                            onKeyPressed: (key, modifiers, scanCode) => {
                                if (key === Qt.Key_Escape && modifiers === Qt.NoModifier) {
                                    clipKeyRow.error = ""
                                    stop()
                                    return
                                }
                                clipKeyRow.error = window.editor.setClipboardKey(clipKeyRow.modelData.id, key, modifiers, scanCode)
                                if (clipKeyRow.error.length === 0)
                                    stop()
                            }
                            onRecordingChanged: {
                                if (recording) {
                                    clipKeyRow.error = ""
                                    clipboardKeysSection.recordingRow = clipKeyRow
                                } else if (clipboardKeysSection.recordingRow === clipKeyRow) {
                                    clipboardKeysSection.recordingRow = null
                                }
                            }
                        }

                        bodyShown: clipKeyRow.error.length > 0 || clipKeyRow.info.conflict.length > 0
                        body: Text {
                            width: parent.width
                            text: clipKeyRow.error.length > 0 ? clipKeyRow.error : clipKeyRow.info.conflict
                            color: Theme.danger
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        }

                        Component.onDestruction: {
                            if (clipboardKeysSection.recordingRow === clipKeyRow)
                                clipboardKeysSection.recordingRow = null
                        }
                    }
                }

                SettingRow {
                    shown: window.editor.clipboardKeysCustomized
                    title: qsTr("恢复所有面板内快捷键")
                    description: qsTr("将上方按键全部恢复为默认设置")
                    keywords: clipboardKeysSection.words

                    FlatButton {
                        dpr: window.dpr
                        flat: true
                        text: qsTr("全部恢复默认")
                        onClicked: {
                            clipboardKeysSection.stopRecording()
                            window.editor.resetAllClipboardKeys()
                        }
                    }
                }
            }

            SettingsSection {
                id: clipEntryHotkeysSection
                objectName: "clipEntryHotkeysSection"
                page: window.clipboardPage
                tab: 1
                width: parent.width
                title: qsTr("单条内容的快捷键")
                glyph: "\uE765" // Keyboard
                note: qsTr("给常用的一条设一个快捷键，在任何程序里按下就直接粘贴它。设了快捷键的会放进“固定”，不会过期。")

                // The entry whose keys are being recorded, 0 for none (the page's recordingHotkey).
                property real recordingId: 0
                readonly property list<string> words: qsTr("快捷键;热键;单条;条目;一键粘贴;常用语;片段;Ditto;hotkey;snippet").split(";")
                // Its row, to show it and record its keys (showClipboardEntryHotkey); null if not listed.
                function rowOf(id) {
                    for (let i = 0; i < entryHotkeyRows.count; ++i) {
                        const row = entryHotkeyRows.itemAt(i)
                        if (row && row.clipId === id)
                            return row
                    }
                    return null
                }
                function stopRecording() {
                    for (let i = 0; i < entryHotkeyRows.count; ++i)
                        entryHotkeyRows.itemAt(i)?.recorder.stop()
                    recordingId = 0
                }

                SettingRow {
                    shown: window.editor.clipboardEntryHotkeys.length === 0
                    title: qsTr("还没有设置")
                    description: qsTr("打开剪贴板，在常用的一条上点右键，选“设置快捷键…”")
                    keywords: clipEntryHotkeysSection.words
                }

                Repeater {
                    id: entryHotkeyRows
                    model: window.editor.clipboardEntryHotkeys

                    delegate: SettingRow {
                        id: entryRow

                        required property var modelData
                        readonly property real clipId: modelData.id
                        readonly property HotkeyRecorder recorder: entryRecorder

                        title: modelData.title
                        description: modelData.detail
                        keywords: clipEntryHotkeysSection.words
                        values: [modelData.hotkey, modelData.title]

                        FlatButton {
                            dpr: window.dpr
                            visible: entryRow.modelData.hotkey.length > 0 && !entryRecorder.recording
                            flat: true
                            text: qsTr("清除")
                            onClicked: window.editor.setClipboardEntryHotkey(entryRow.clipId, "")
                        }
                        HotkeyRecorder {
                            id: entryRecorder
                            objectName: "entryHotkeyRecorder"
                            hotkey: entryRow.modelData.hotkey
                            onRecorded: (hotkey) => window.editor.setClipboardEntryHotkey(entryRow.clipId, hotkey)
                            onRecordingChanged: {
                                if (recording)
                                    clipEntryHotkeysSection.recordingId = entryRow.clipId
                                else if (clipEntryHotkeysSection.recordingId === entryRow.clipId)
                                    clipEntryHotkeysSection.recordingId = 0
                            }
                        }

                        body: Text {
                            visible: entryRow.modelData.error.length > 0
                            width: parent.width
                            text: entryRow.modelData.error
                            color: Theme.danger
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        }

                        // Made again with the list (keys set, another entry's
                        // changed): not left recording on the way out.
                        Component.onDestruction: {
                            if (clipEntryHotkeysSection.recordingId === clipId)
                                clipEntryHotkeysSection.recordingId = 0
                        }
                    }
                }
            }

            SettingsSection {
                page: window.clipboardPage
                tab: 2
                width: parent.width
                title: qsTr("保留容量与自动清理")
                glyph: "\uE74D"

                SettingRow {
                    id: clipMaxRow

                    // Three choices, or any number typed in (GitHub #32); 0 = no limit.
                    readonly property var presets: [300, 500, 0]
                    readonly property int maxItems: window.editor.clipboardMaxItems
                    readonly property string typedText: presets.includes(maxItems) ? "" : String(maxItems)

                    title: qsTr("最多保留")
                    keywords: qsTr("数量;条数;上限;自定义").split(";")
                    description: maxItems === 0
                                 ? qsTr("不限条数，只按下面的保留时间删除；“固定”和分组里的一直保留")
                                 : qsTr("“固定”和分组里的不算，一直保留")

                    ScopeTabs {
                        labels: [qsTr("%1 条").arg(300), qsTr("%1 条").arg(500), qsTr("无限", "clipboard items")]
                        current: clipMaxRow.presets.indexOf(clipMaxRow.maxItems)
                        onActivated: (index) => window.editor.clipboardMaxItems = clipMaxRow.presets[index]
                    }
                    InputBox {
                        dpr: window.dpr
                        anchors.verticalCenter: parent.verticalCenter
                        width: 80
                        horizontalAlignment: TextInput.AlignHCenter
                        placeholder: qsTr("自定义")
                        text: clipMaxRow.typedText
                        validator: RegularExpressionValidator { regularExpression: /\s*\d{0,6}\s*/ }
                        onEditingFinished: {
                            const n = parseInt(text, 10)
                            if (n > 0)
                                window.editor.clipboardMaxItems = Math.min(100000, Math.max(10, n))
                            text = Qt.binding(() => clipMaxRow.typedText)
                        }
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("条", "clipboard items")
                        color: Theme.subtext
                        font.pixelSize: Theme.fontBody
                    }
                }

                SettingRow {
                    id: clipDaysRow

                    // Four choices, or any number of days typed in (GitHub #772); 0 = no limit.
                    readonly property var presets: [7, 30, 90, 0]
                    readonly property int maxDays: window.editor.clipboardMaxDays
                    readonly property string typedText: presets.includes(maxDays) ? "" : String(maxDays)

                    title: qsTr("保留时间")
                    keywords: qsTr("过期;天数;自动删除;自定义;一直保留").split(";")
                    description: qsTr("这么久没用过的自动删除，分组里的除外")

                    body: Flow {
                        width: parent.width
                        spacing: 8

                        ScopeTabs {
                            labels: [qsTr("%n 天", "", 7), qsTr("%n 天", "", 30), qsTr("%n 天", "", 90), qsTr("一直保留")]
                            current: clipDaysRow.presets.indexOf(clipDaysRow.maxDays)
                            onActivated: (index) => window.editor.clipboardMaxDays = clipDaysRow.presets[index]
                        }
                        Row {
                            spacing: 8
                            height: clipDaysInput.implicitHeight

                            InputBox {
                                id: clipDaysInput
                                objectName: "clipDaysInput"
                                dpr: window.dpr
                                anchors.verticalCenter: parent.verticalCenter
                                width: 80
                                horizontalAlignment: TextInput.AlignHCenter
                                placeholder: qsTr("自定义")
                                text: clipDaysRow.typedText
                                validator: RegularExpressionValidator { regularExpression: /\s*\d{0,4}\s*/ }
                                onEditingFinished: {
                                    const n = parseInt(text, 10)
                                    if (n > 0)
                                        window.editor.clipboardMaxDays = Math.min(3650, Math.max(1, n))
                                    text = Qt.binding(() => clipDaysRow.typedText)
                                }
                            }
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("天", "clipboard days")
                                color: Theme.subtext
                                font.pixelSize: Theme.fontBody
                            }
                        }
                    }
                }

                SettingRow {
                    // Copied files deleted or moved since (GitHub #54); "固定"
                    // and groups are left alone.
                    title: qsTr("已不存在的文件记录")
                    keywords: qsTr("删除;移走;失效;找不到;missing").split(";")
                    description: qsTr("隐藏的不显示，搜索还能找到，仍占条数上限；清理的会删掉，不占条数。U 盘拔了、网络盘断了不算")

                    ScopeTabs {
                        labels: [qsTr("不处理"), qsTr("自动隐藏"), qsTr("自动清理")]
                        current: Math.max(0, ["keep", "hide", "clean"].indexOf(window.editor.clipboardMissingFiles))
                        onActivated: (index) => window.editor.clipboardMissingFiles = ["keep", "hide", "clean"][index]
                    }
                }
            }

            SettingsSection {
                page: window.clipboardPage
                tab: 2
                width: parent.width
                title: qsTr("数据导入、备份与清空")
                glyph: "\uE8B5"

                QtObject {
                    id: clipImport

                    // A text file picked, waiting for how to cut it into entries.
                    property string path
                    property int split: 1 // 0 a line each, 1 paragraphs, 2 the whole file
                    property string ditto: ""
                    property string copyq: "" // the folder of CopyQ's tabs

                    function pick() {
                        const picked = window.editor.pickClipboardImportFile()
                        if (picked.length === 0)
                            return
                        if (window.editor.clipboardImportAsksSplit(picked)) {
                            path = picked
                        } else {
                            path = ""
                            window.editor.importClipboard(picked, 1)
                        }
                    }
                    function start() {
                        const picked = path
                        path = ""
                        window.editor.importClipboard(picked, split)
                    }

                    Component.onCompleted: {
                        ditto = window.editor.dittoDatabase()
                        copyq = window.editor.copyqData()
                    }
                }

                SettingRow {
                    objectName: "clipboardImportRow"
                    title: qsTr("导入剪贴板历史")
                    keywords: qsTr("CopyQ;Ditto;导入;迁移;分组;文本;表格;txt;csv;import").split(";")
                    description: window.editor.clipboardImportMessage.length > 0
                                 ? window.editor.clipboardImportMessage
                                 : qsTr("从 CopyQ、Ditto、文本文件（.txt）或表格文件（.csv）导入，放进分组里，不会被自动删除")

                    FlatButton {
                        objectName: "clipboardImportCopyQButton"
                        dpr: window.dpr
                        visible: clipImport.copyq.length > 0
                        enabled: !window.editor.clipboardImporting && !window.editor.clipboardBackupBusy
                        text: qsTr("从 CopyQ 导入")
                        glyph: "\uE8B5" // Import
                        onClicked: {
                            clipImport.path = ""
                            window.editor.importClipboard(clipImport.copyq, 1)
                        }
                    }
                    FlatButton {
                        dpr: window.dpr
                        visible: clipImport.ditto.length > 0
                        enabled: !window.editor.clipboardImporting && !window.editor.clipboardBackupBusy
                        text: qsTr("从 Ditto 导入")
                        glyph: "\uE8B5" // Import
                        onClicked: {
                            clipImport.path = ""
                            window.editor.importClipboard(clipImport.ditto, 1)
                        }
                    }
                    FlatButton {
                        dpr: window.dpr
                        enabled: !window.editor.clipboardBackupBusy
                        text: window.editor.clipboardImporting ? qsTr("取消") : qsTr("导入…")
                        glyph: window.editor.clipboardImporting ? "\uE711" : "\uE8B5" // Cancel, Import
                        onClicked: window.editor.clipboardImporting ? window.editor.cancelClipboardImport() : clipImport.pick()
                    }
                }

                SettingRow {
                    sub: true
                    shown: clipImport.path.length > 0 && !window.editor.clipboardImporting
                    title: qsTr("拆分方式")
                    description: clipImport.path.split(/[\\/]/).pop()

                    ScopeTabs {
                        labels: [qsTr("每行一条"), qsTr("空行分段"), qsTr("整个文件一条")]
                        current: clipImport.split
                        onActivated: (index) => clipImport.split = index
                    }
                    FlatButton {
                        dpr: window.dpr
                        text: qsTr("取消")
                        flat: true
                        onClicked: clipImport.path = ""
                    }
                    FlatButton {
                        dpr: window.dpr
                        text: qsTr("开始导入")
                        highlighted: true
                        onClicked: clipImport.start()
                    }
                }

                SettingRow {
                    id: clipBackupRow

                    // A backup picked, waiting for the word to replace the history with it.
                    property string picked

                    readonly property bool busy: window.editor.clipboardBackupBusy || window.editor.clipboardImporting

                    title: qsTr("备份与还原")
                    keywords: qsTr("备份;还原;恢复;导出;迁移;换电脑;重装;ZIP;backup;restore;export").split(";")
                    description: window.editor.clipboardBackupMessage.length > 0
                                 ? window.editor.clipboardBackupMessage
                                 : qsTr("把全部历史、分组、备注和图片存成一个 ZIP 文件；换电脑或重装系统后从它还原")

                    FlatButton {
                        objectName: "clipboardBackupButton"
                        dpr: window.dpr
                        enabled: !clipBackupRow.busy
                        text: qsTr("备份…")
                        glyph: "\uEDE1" // Export
                        onClicked: {
                            clipBackupRow.picked = ""
                            window.editor.backUpClipboard()
                        }
                    }
                    FlatButton {
                        objectName: "clipboardRestoreButton"
                        dpr: window.dpr
                        enabled: !clipBackupRow.busy
                        text: qsTr("还原…")
                        glyph: "\uE81C" // History
                        onClicked: clipBackupRow.picked = window.editor.pickClipboardBackup()
                    }
                }

                SettingRow {
                    objectName: "clipboardRestoreConfirmRow"
                    sub: true
                    shown: clipBackupRow.picked.length > 0 && !clipBackupRow.busy
                    title: qsTr("用这份备份替换现在的剪贴板历史？")
                    description: qsTr("%1。现在的历史和分组会被它替换，Win顺 会重启一次").arg(clipBackupRow.picked.split(/[\\/]/).pop())

                    FlatButton {
                        dpr: window.dpr
                        text: qsTr("取消")
                        flat: true
                        onClicked: clipBackupRow.picked = ""
                    }
                    FlatButton {
                        dpr: window.dpr
                        text: qsTr("还原并重启")
                        highlighted: true
                        onClicked: {
                            const picked = clipBackupRow.picked
                            clipBackupRow.picked = ""
                            window.editor.restoreClipboard(picked)
                        }
                    }
                }

                SettingRow {
                    title: qsTr("清除剪贴板历史")
                    keywords: qsTr("删除;清空").split(";")
                    description: window.editor.clipboardCount > 0
                                 ? qsTr("共 %1 条，“固定”和分组里的会保留").arg(window.editor.clipboardCount)
                                 : window.editor.clipboardCount < 0
                                   ? qsTr("已关闭，历史记录保留在本机；开启后显示条数")
                                   : qsTr("没有记录")

                    FlatButton {
                        dpr: window.dpr
                        id: clearClipboardButton

                        property bool confirming: false

                        text: confirming ? qsTr("确定清除？再点一次") : qsTr("清除")
                        glyph: confirming ? "" : "" // Delete
                        enabled: window.editor.clipboardCount !== 0 && !window.editor.clipboardImporting && !window.editor.clipboardBackupBusy
                        onClicked: {
                            if (confirming) {
                                window.editor.clearClipboard()
                                confirming = false
                            } else {
                                confirming = true
                                clearClipboardTimer.restart()
                            }
                        }

                        Timer {
                            id: clearClipboardTimer
                            interval: 4000
                            onTriggered: clearClipboardButton.confirming = false
                        }
                    }
                }
            }
            // </page clipboard>
                } }
            }

            PageSlot {
                id: pluginsSlot
                index: window.pluginsPage
                host: settingsContext
                content: Component { SettingsPage {
                    host: settingsContext
                    parts: ({ pluginsSection: pluginsSection, pluginGallerySection: pluginGallerySection, pluginDevSection: pluginDevSection })
                    onResetForReopen: {
                        pluginsSection.resetForReopen()
                        pluginGallerySection.resetForReopen()
                        pluginDevSection.resetForReopen()
                    }
            // <page plugins>
            PluginsSection {
                id: pluginsSection
                onEditWebShortcut: (index, button) => window.editWebShortcut(index, button)
                page: window.pluginsPage
                width: parent.width
                plugins: window.editor.plugins
                editor: window.editor
                lockedElsewhere: pluginDevSection.lockedRows
                onDetailToggled: (open) => window.pluginDetailToggled(open, 0)
                onSettingRequested: (which) => {
                    if (which === "dropPie")
                        window.showPart(window.favoritesPage, "dropPieRow")
                    else
                        window.showPart(window.integrationPage, which === "folderMenu" ? "folderMenuRow"
                                        : which === "dialogBar" ? "dialogBarRow"
                                        : which === "opusTyping" ? "opusTypingRow"
                                        : which === "oneCommanderTyping" ? "oneCommanderTypingRow"
                                        : which === "arkeTyping" ? "arkeTypingRow"
                                        : "explorerTypingRow")
                }
            }

            PluginGallerySection {
                id: pluginGallerySection
                page: window.pluginsPage
                tab: 1
                width: parent.width
                plugins: window.editor.plugins
                editor: window.editor
                onEditWebShortcut: (index, button) => window.editWebShortcut(index, button)
                onDetailToggled: (open) => window.pluginDetailToggled(open, 1)
                onShowProxySettings: window.goTo(window.part(window.generalPage, "proxyRow"))
                onShowDeveloper: {
                    window.editor.plugins.developerMode = true
                    window.showTab(2)
                }
            }

            PluginDevSection {
                id: pluginDevSection
                page: window.pluginsPage
                tab: 2
                width: parent.width
                plugins: window.editor.plugins
            }
            // </page plugins>
                } }
            }

            PageSlot {
                id: aiSlot
                index: window.aiPage
                host: settingsContext
                content: Component { SettingsPage {
                    host: settingsContext
                    parts: ({ cliRow: aiCommandLineSection.cliRow })
            // <page ai>
            AiAccessSection {
                page: window.aiPage
                width: parent.width
                editor: window.editor
                lockedElsewhere: aiPrivacySection.lockedRows
            }

            AiCommandLineSection {
                id: aiCommandLineSection
                page: window.aiPage
                width: parent.width
                editor: window.editor
            }

            AiClientsSection {
                page: window.aiPage
                tab: 1
                width: parent.width
                editor: window.editor
            }

            AiPrivacySection {
                id: aiPrivacySection
                page: window.aiPage
                tab: 2
                width: parent.width
                editor: window.editor
            }
            // </page ai>
                } }
            }

            PageSlot {
                id: guideSlot
                index: window.guidePage
                host: settingsContext
                content: Component { GuidePage {
                    host: settingsContext
                    editor: window.editor
                    pageIndex: window.guidePage
                    searchKeys: window.openKeys
                    clipboardKeys: window.clipboardOpenKeys
                    onCaptureCardRequested: window.showCaptureCard()
                    onNewCommandRequested: window.showNewCommand()
                } }
            }

            PageSlot {
                id: healthSlot
                index: window.healthPage
                host: settingsContext
                content: Component { HealthPage {
                    host: settingsContext
                    editor: window.editor
                    pageIndex: window.healthPage
                    // Minimized it is still "visible": no readings then.
                    shown: window.visible && window.visibility !== Window.Minimized
                        && window.currentPage === window.healthPage && !window.searching
                } }
            }

        }
    }

    ListScrollBar { // the page's: widens under the mouse, drag the thumb or click the track (GitHub #229)
        objectName: "settingsScrollBar"
        dpr: window.dpr
        flickable: flick
        visible: flick.visible && flick.contentHeight > flick.height
        anchors.right: flick.right
        anchors.rightMargin: window.frame.resizeMargin(window.dpr) // clear of the resize edge, where a press sizes the window
        anchors.top: flick.top
        anchors.bottom: flick.bottom
    }

    Item { // bounds the edge-overscroll cue to the right-hand content pane
        anchors.left: nav.right
        anchors.right: parent.right
        anchors.top: window.warm ? titleBar.bottom : pageHeader.bottom
        anchors.bottom: parent.bottom
        z: 0.5
        Accessible.role: Accessible.Pane
        Accessible.ignored: !edgeScrollHint.visible

        EdgeScrollHint {
            id: edgeScrollHint
            objectName: "settingsEdgeScrollHint"
            anchors.fill: parent
            direction: edgeGate.direction
            progress: edgeGate.progress
            ready: edgeGate.readyToSwitch
            targetLabel: window.adjacentLabel(window.adjacentView(edgeGate.direction))
            warm: window.warm
            dpr: window.dpr
            onClicked: {
                const dir = edgeGate.direction
                if (dir !== 0)
                    window.stepAdjacentView(dir)
            }
        }
    }

    Loader { // outside the page's Flickable: always in the visible window
        id: webDialog
        z: 1
        anchors.fill: parent
        active: window.webEditing >= -1
        visible: active
        Component.onCompleted: window.frame.addPopup(webDialog)
        sourceComponent: WebShortcutForm {
            dpr: window.dpr
            editor: window.editor
            index: window.webEditing
            // Copy the draft once. Saving rebuilds the list and its delegates.
            Component.onCompleted: {
                if (index >= 0)
                    shortcut = window.editor.webShortcuts[index]
            }
            onFinished: window.closeWebForm()
        }
    }

    UpdateDialog {
        id: updateDialog
        z: 1
        Accessible.role: Accessible.Dialog // closed: one element skipped whole (see nav)
        anchors.fill: parent
        updater: window.updater
        icon: window.frame.icon
        Component.onCompleted: window.frame.addPopup(updateDialog)
    }

    PluginReadmeDialog {
        id: readmeDialog
        z: 1
        Accessible.role: Accessible.Dialog
        anchors.fill: parent
        plugins: window.editor.plugins
        frame: window.frame
    }

    PluginNotesDialog {
        id: notesDialog
        z: 1
        Accessible.role: Accessible.Dialog
        anchors.fill: parent
        plugins: window.editor.plugins
        frame: window.frame
    }

    PluginDialog { // the 插件 page's questions: permissions, versions, removal
        id: pluginDialog
        z: 1
        Accessible.role: Accessible.Dialog
        anchors.fill: parent
        plugins: window.editor.plugins
        Component.onCompleted: window.frame.addPopup(pluginDialog)
    }

    DonateMoveDialog { // before the 捐赠 button goes to the 拾穗计划 page (GitHub #402)
        id: donateDialog
        z: 1
        Accessible.role: Accessible.Dialog
        anchors.fill: parent
        onDonate: donateWays.show()
        onDonateNear: donateWays.prepare()
        onMaking: window.editor.hurryIncubation(window, true) // stops by itself once the card is made
        onVisitSite: window.editor.openUrl(Gleaning.siteUrl)
        onConfirmed: window.editor.donateOnGleaningPage = true
        Component.onCompleted: window.frame.addPopup(donateDialog)
    }

    DonateDialog { // what 捐赠 opens: the WeChat code first, then 爱发电; over the question above
        id: donateWays
        z: 1
        Accessible.role: Accessible.Dialog
        anchors.fill: parent
        onVisitPage: window.editor.openUrl(Gleaning.donateUrl)
        onMaking: window.editor.hurryIncubation(window, true)
        onOpenChanged: if (!open && donateDialog.open) donateDialog.refocus()
        Component.onCompleted: window.frame.addPopup(donateWays)
    }

    // A work new on the 拾穗计划 page, told of once (NewWorkDialog): a moment
    // after the window opens, when it has settled and what opened it (the
    // update dialog, a page asked for) has had its turn. With another dialog
    // up by then it waits for the next opening, nothing noted; otherwise the
    // works are noted as shown before it comes up, so that closing the window,
    // or the program ending, never brings it again.
    Timer {
        id: newWorkWait
        interval: 600
        onTriggered: window.announceNewWorks()
    }
    function announceNewWorks() {
        const seen = editor.gleaningSeenWorks
        const fresh = seen.length > 0 ? Gleaning.unseen(seen) : []
        if (!visible || fresh.length === 0)
            return
        if (updateDialog.open || pluginDialog.open || readmeDialog.open || notesDialog.open
                || donateDialog.open || donateWays.open || webEditing >= -1)
            return
        editor.markGleaningSeen(Gleaning.works.map(w => w.id))
        newWorkDialog.ask(Gleaning.works.filter(w => fresh.includes(w.id)))
    }

    NewWorkDialog {
        id: newWorkDialog
        z: 1
        Accessible.role: Accessible.Dialog
        anchors.fill: parent
        onVisit: (url) => window.editor.openUrl(url)
        onMaking: window.editor.hurryIncubation(window, true)
        Component.onCompleted: window.frame.addPopup(newWorkDialog)
    }

    FadingLook { // the window as it looked before a theme or language change
        id: oldLook
        z: 2
        anchors.fill: parent
        content: window.contentItem
    }

    UiSizeToast {
        id: uiSizeToast
        objectName: "settingsUiSizeToast"
        x: Theme.snap(nav.width + (window.width - nav.width - width) / 2, window.dpr)
        y: Theme.snap(window.height - height - 20, window.dpr)
        z: 500
        dpr: window.dpr
    }

    WindowEdge {
        id: windowEdge
        fill: Theme.page
    }
}
