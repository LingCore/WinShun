pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// Settings → 插件 › 已安装: the plugins installed, each a tile of a grid
// (PluginTile in a TileFlow); one opened (a click on it, SettingsWindow's
// showPluginPage) shows alone as its whole card (PluginCard) in place of the
// grid and of the other rows, with 全部插件 to go back; while the settings
// are searched, the cards one under another as before. How to add one (a folder or
// an archive picked, or dropped on the page; or the 插件库 tab,
// PluginGallerySection), where they are, and the switch of developer
// mode, whose rows are on the 开发者 tab (PluginDevSection, which
// `lockedElsewhere` comes from). What the view-model says of the last
// install or removal shows over the cards.
SettingsSection {
    id: pluginsSection
    objectName: "pluginsSection"

    required property PluginSettings plugins
    // Rows on the 开发者 tab shown only in developer mode (PluginDevSection.lockedRows).
    property var lockedElsewhere: []
    // The built-in features drawn as cards here (PasteFileCard, BuiltinCard);
    // null in a preview without one.
    property SettingsEditor editor: null
    property bool builtinRevealed: false // search navigation may reveal a card without changing the saved preference

    // The cards unfolded, by plugin id: here, not in the cards, for the list
    // is reset (the cards made again) when a plugin comes or goes. Until the
    // window is closed (resetForReopen); not saved. Assigned whole, for the bindings.
    property var expandedIds: []
    function setExpanded(pluginId, on) {
        const ids = expandedIds.filter(id => id !== pluginId)
        if (on)
            ids.push(pluginId)
        expandedIds = ids
    }
    // Unfolds a plugin's card (SettingsWindow.showPluginPage), which the filter must not hide.
    function expand(pluginId) {
        installedFilter = ""
        setExpanded(pluginId, true)
    }
    // Unfolds the card at `index` (the offscreen previews).
    function expandAt(index) {
        const slot = cardsRepeater.itemAt(index)
        if (slot)
            setExpanded(slot.pluginId, true)
    }
    // A tile clicked: that plugin alone, its card open.
    function open(pluginId) {
        expandedIds = [pluginId]
    }
    // A key pressed on a tile: opened, the cursor in that command's keyword box.
    function openAtKeyword(pluginId, command) {
        open(pluginId)
        cardOf(pluginId)?.focusKeyword(command)
    }
    // A plugin opened in place of the grid (not while searching, which shows every card).
    readonly property bool detailOpen: !listRow.searching && expandedIds.length > 0
    signal detailToggled(bool open) // SettingsWindow: to the top, and back where the grid was
    onDetailOpenChanged: detailToggled(detailOpen)
    // A plugin removed while open: the grid again.
    function pruneExpanded() {
        const kept = expandedIds.filter(id => plugins.hasPlugin(id))
        if (kept.length !== expandedIds.length)
            expandedIds = kept
    }

    // The card of a plugin, or null (SettingsWindow.showPluginPage).
    // Forces that single slot's Loader active on demand so hidden cards stay unloaded.
    function cardOf(pluginId) {
        for (let i = 0; i < cardsRepeater.count; ++i) {
            const slot = cardsRepeater.itemAt(i)
            if (slot && slot.pluginId === pluginId) {
                slot.forced = true
                return slot.cardItem
            }
        }
        return null
    }
    // Marks the plugin's card for a few seconds, as the settings search
    // marks what it found: the page was opened for it.
    property string revealed
    function reveal(pluginId) {
        revealed = pluginId
        revealTimer.restart()
    }
    Timer {
        id: revealTimer
        interval: 3000
        onTriggered: pluginsSection.revealed = ""
    }

    // The settings window hidden (SettingsWindow.resetForReopen): every card
    // folded, as in a window made anew; the menus are closed by the window.
    function resetForReopen() {
        builtinRevealed = false
        expandedIds = []
        revealTimer.stop()
        revealed = ""
        for (let i = 0; i < cardsRepeater.count; ++i) {
            const slot = cardsRepeater.itemAt(i)
            if (slot)
                slot.forced = false
        }
        for (const loader of pasteCard.parent.children) {
            if (loader.item && loader.item.expanded === true)
                loader.item.expanded = false
        }
    }

    // Counts the cards' changes (a keyword changed, a plugin added), for
    // what the search reads of them to be read again.
    property int listRevision: 0
    Connections {
        target: pluginsSection.plugins.list
        function onModelReset() { pluginsSection.listRevision++; Qt.callLater(pluginsSection.pruneExpanded) }
        function onRowsInserted() { pluginsSection.listRevision++ }
        function onRowsRemoved() { pluginsSection.listRevision++; Qt.callLater(pluginsSection.pruneExpanded) }
        function onDataChanged() { pluginsSection.listRevision++ }
    }

    // What the settings search finds the cards by (listRow): the titles they
    // hold (`titles`, PluginSettings.searchTitles), or what the user filled in.
    function cardTerms(titles: bool): list<string> {
        listRevision // read again as the cards change
        if (editor)
            editor.webShortcuts // the editable sites are among them
        const found = []
        for (let i = 0; i < plugins.count; ++i) {
            for (const term of titles ? plugins.searchTitles(i) : plugins.searchValues(i)) {
                if (found.indexOf(term) < 0)
                    found.push(term)
            }
        }
        return found
    }

    // The filter over the cards, from `filterFrom` plugins on: fewer are seen
    // at a glance. Matched as the 插件库's is (PluginSettings.fitsFilter).
    // Applied only while its box shows, so a list that shrank is not left
    // filtered unseen; and not while the settings are searched, which finds
    // its own cards.
    property int filterFrom: 8
    readonly property bool filterShown: plugins.count >= filterFrom
    property string installedFilter
    readonly property bool filtering: filterShown && installedFilter.trim().length > 0 && !listRow.searching
    function filterFits(row) {
        if (!filtering)
            return true
        listRevision // read again as the cards change
        if (editor)
            editor.webShortcuts // the editable sites are among the search terms
        return plugins.fitsFilter(row, installedFilter)
    }
    // How many cards the filter leaves, from the cards' own verdicts (one not made yet is not counted).
    readonly property int installedShown: {
        if (!filtering)
            return plugins.count
        listRevision
        let shown = 0
        for (let i = 0; i < cardsRepeater.count; ++i) {
            if (cardsRepeater.itemAt(i)?.filterHit)
                ++shown
        }
        return shown
    }

    SettingRow { // what the number beside 插件 in the list on the left counts: newer versions waiting for a yes
        objectName: "pluginUpdatesRow"
        // While 全部更新 runs the count drops one by one (down to 0 before the last one is done): no number then.
        readonly property bool updating: pluginsSection.plugins.gallery.updatingAll
        readonly property string explanation: updating || pluginsSection.plugins.gallery.updateStatus.length > 0
            ? pluginsSection.plugins.gallery.updateStatus
            : pluginsSection.plugins.gallery.automaticUpdates ? qsTr("需要新权限的更新，会先请你确认。")
                                                              : qsTr("自动更新插件已关，新版本等你点更新。")
        title: updating ? qsTr("正在更新插件…") : qsTr("%n 个插件有新版本", "", pluginsSection.plugins.gallery.updateCount)
        description: explanation
        shown: (pluginsSection.plugins.gallery.updateCount > 0 || pluginsSection.plugins.gallery.updatingAll) && !pluginsSection.detailOpen
        onShownChanged: if (shown) pluginsSection.plugins.gallery.readList()
        Component.onCompleted: if (shown) pluginsSection.plugins.gallery.readList()

        FlatButton {
            dpr: pluginsSection.dpr
            objectName: "viewPluginUpdates"
            text: qsTr("查看")
            onClicked: {
                pluginsSection.plugins.gallery.filter = ""
                pluginsSection.plugins.gallery.updatesOnly = true
                pluginsSection.column.openPage(pluginsSection.page, 1) // 插件库
            }
        }
        FlatButton {
            dpr: pluginsSection.dpr
            objectName: "updateAllFromNotice"
            visible: pluginsSection.plugins.gallery.updatableCount > 0 || pluginsSection.plugins.gallery.updatingAll
            highlighted: true
            text: qsTr("全部更新")
            enabled: !pluginsSection.plugins.gallery.downloading && !pluginsSection.plugins.gallery.updatingAll
            onClicked: pluginsSection.plugins.gallery.updateAll()
        }
    }

    SettingRow {
        objectName: "pluginRecoveryRow"
        title: qsTr("从插件库恢复插件")
        keywords: qsTr("升级;迁移;恢复;重试;离线;upgrade;restore;retry;offline").split(";")
        description: pluginsSection.plugins.recoveryMessage
        shown: pluginsSection.plugins.recoveryMessage.length > 0 && !pluginsSection.detailOpen

        FlatButton {
            dpr: pluginsSection.dpr
            objectName: "retryPluginRecovery"
            text: pluginsSection.plugins.recovering ? qsTr("正在恢复…") : qsTr("重试恢复")
            enabled: !pluginsSection.plugins.recovering
            onClicked: pluginsSection.plugins.retryRecovery()
        }

        body: Flow {
            width: parent.width
            spacing: 8

            FlatButton {
                dpr: pluginsSection.dpr
                objectName: "installRecoveryArchive"
                text: qsTr("从本地安装插件包…")
                enabled: !pluginsSection.plugins.recovering
                onClicked: pluginsSection.plugins.installFromArchive()
            }
        }
    }

    SettingRow { // the plugins cannot see what Explorer signed in to (Runner::TokenSource::Restricted)
        title: qsTr("插件看不到你在资源管理器里登录的网络位置")
        keywords: qsTr("网络;共享;NAS;登录;令牌;plugin;network").split(";")
        description: pluginsSection.plugins.restrictedNote
        shown: pluginsSection.plugins.restrictedNote.length > 0 && !pluginsSection.detailOpen

        Glyph {
            anchors.verticalCenter: parent.verticalCenter
            glyph: "" // Warning
            size: 22
            color: Theme.caution
        }
    }

    SettingRow { // over the cards: in sight of 添加插件 and of a file dropped
        title: qsTr("刚才的结果")
        description: pluginsSection.plugins.message
        shown: pluginsSection.plugins.message.length > 0

        FlatButton {
            dpr: pluginsSection.dpr
            text: qsTr("知道了")
            flat: true
            onClicked: pluginsSection.plugins.clearMessage()
        }
    }

    // 内置功能 asks for one of the settings of a feature drawn here whose
    // options are on another page: SettingsWindow goes to that row.
    signal settingRequested(string which)
    signal editWebShortcut(int index, Item button)

    // What comes with Win顺 and stays out of the way until wanted, each a
    // card: 粘贴为文件, and features of other pages
    // whose switch is here too (the same setting). The search finds the
    // row by any card's words, marks the cards they fit and leaves the
    // others out meanwhile (all stay when only the row's own words fit).
    // A card's full name is not among the row's words: searched for (as
    // open_settings does), the row on the feature's own page comes first.
    // 粘贴为文件's own page is this one: its name counts as a title here
    // (inner), above an option elsewhere that has its words.
    SettingRow {
        id: builtinRow
        objectName: "pluginBuiltinsRow"
        readonly property bool expanded: searching || pluginsSection.builtinRevealed || (pluginsSection.editor?.pluginBuiltinsExpanded ?? false)
        bodyShown: expanded

        // The names and words of the cards, and whether the words searched fit each.
        // Declared here rather than read off pasteCard.item so all 8 built-in cards stay unloaded while collapsed.
        readonly property var pasteTerms: qsTr("粘贴为文件;PasteEx;Paste As File;剪贴板;新建文本文档;保存图片;另存为文件;txt;png;Ctrl+V;右键菜单").split(";")
        readonly property string folderMenuTitle: qsTr("文件夹菜单")
        readonly property var folderMenuTerms: qsTr("双击空白处;收藏的文件夹;最近的文件夹;Listary;folder menu").split(";")
        readonly property string dialogBarTitle: qsTr("对话框搜索框")
        readonly property var dialogBarTerms: qsTr("对话框;另存为;打开文件;dialog").split(";")
        readonly property string explorerTypingTitle: qsTr("资源管理器里打字搜索")
        readonly property var explorerTypingTerms: qsTr("直接打字;type to search").split(";")
        readonly property string opusTypingTitle: qsTr("Directory Opus 里打字搜索")
        readonly property var opusTypingTerms: qsTr("Opus;DOpus;直接打字;双栏;type to search").split(";")
        readonly property string oneCommanderTypingTitle: qsTr("OneCommander 里打字搜索")
        readonly property string arkeTypingTitle: qsTr("Arke 里打字搜索")
        readonly property var oneCommanderTypingTerms: qsTr("OneCommander;One Commander;直接打字;双栏;type to search").split(";")
        readonly property var arkeTypingTerms: qsTr("Arke;直接打字;双栏;type to search").split(";")
        readonly property string dropPieTitle: qsTr("收藏圆盘")
        readonly property var dropPieTerms: qsTr("拖放;拖文件;drag;drop;pie").split(";")
        readonly property bool pasteFound: fits(qsTr("粘贴为文件"), pasteTerms)
        readonly property bool folderMenuFound: fits(folderMenuTitle, folderMenuTerms)
        readonly property bool dialogBarFound: fits(dialogBarTitle, dialogBarTerms)
        readonly property bool explorerTypingFound: fits(explorerTypingTitle, explorerTypingTerms)
        readonly property bool opusTypingFound: fits(opusTypingTitle, opusTypingTerms)
        readonly property bool oneCommanderTypingFound: fits(oneCommanderTypingTitle, oneCommanderTypingTerms)
        readonly property bool arkeTypingFound: fits(arkeTypingTitle, arkeTypingTerms)
        readonly property bool dropPieFound: fits(dropPieTitle, dropPieTerms)
        readonly property bool anyFound: pasteFound || folderMenuFound || dialogBarFound
                                         || explorerTypingFound || opusTypingFound || oneCommanderTypingFound || arkeTypingFound || dropPieFound
        function fits(name, terms) {
            return searching && !!search.match(search.revision, { title: name, keywords: terms })
        }
        // While searching, a card the words do not fit steps aside, unless none fits.
        function kept(found) { return !searching || found || !anyFound }
        // Room for the widest of the cards' buttons (BuiltinCard.buttonSlot), measured on unseen ones.
        readonly property real buttonSlot: Math.max(foldMeasure.implicitWidth, linkMeasure.implicitWidth)

        title: qsTr("内置功能")
        tip: qsTr("随 Win顺 一起提供；关闭后停止对应功能，暂不支持单独卸载")
        inner: [qsTr("粘贴为文件")]
        keywords: pasteTerms.concat([folderMenuTitle, dialogBarTitle, explorerTypingTitle, opusTypingTitle, oneCommanderTypingTitle, arkeTypingTitle,
                                       dropPieTitle],
                                      folderMenuTerms, dialogBarTerms, explorerTypingTerms, opusTypingTerms, oneCommanderTypingTerms, arkeTypingTerms,
                                      dropPieTerms)
        description: qsTr("用到哪个开哪个")
        shown: pluginsSection.editor !== null && !pluginsSection.detailOpen
        onRevealRequested: {
            pluginsSection.builtinRevealed = true
            if (pasteFound && pasteCard.item && pluginsSection.editor.pasteFileEnabled)
                pasteCard.item.expanded = true
        }

        FlatButton {
            objectName: "pluginBuiltinsToggle"
            dpr: pluginsSection.dpr
            flat: true
            text: builtinRow.expanded ? qsTr("收起") : qsTr("展开")
            trailingGlyph: builtinRow.expanded ? "\uE70E" : "\uE70D"
            enabled: !builtinRow.searching
            Accessible.name: builtinRow.expanded ? qsTr("收起内置功能") : qsTr("展开内置功能")
            onClicked: {
                const expand = !builtinRow.expanded
                pluginsSection.builtinRevealed = false
                pluginsSection.editor.pluginBuiltinsExpanded = expand
            }
        }

        // Tiles across (TileFlow); 粘贴为文件 unfolded to its 设置 takes the
        // whole width, first in the list, the others go on below it.
        body: TileFlow {
            id: builtinTiles
            objectName: "pluginBuiltinCards"
            visible: builtinRow.expanded
            width: parent.width
            dpr: pluginsSection.dpr

            FlatButton {
                dpr: pluginsSection.dpr
                id: foldMeasure
                visible: false
                text: qsTr("收起设置")
                trailingGlyph: String.fromCharCode(0xE70E)
            }
            FlatButton {
                dpr: pluginsSection.dpr
                id: linkMeasure
                visible: false
                text: qsTr("更多设置")
                trailingGlyph: String.fromCharCode(0xE76C)
            }

            Loader {
                id: pasteCard
                active: pluginsSection.editor !== null && builtinRow.expanded
                visible: builtinRow.kept(builtinRow.pasteFound)
                sourceComponent: PasteFileCard {
                    editor: pluginsSection.editor
                    marked: builtinRow.pasteFound
                    tile: true
                    buttonSlot: builtinRow.buttonSlot
                }
            }

            // The others: their switch here, the rest of their settings on their own page.
            Loader {
                active: pluginsSection.editor !== null && builtinRow.expanded
                visible: builtinRow.kept(builtinRow.folderMenuFound)
                sourceComponent: BuiltinCard {
                    tile: true
                    buttonSlot: builtinRow.buttonSlot
                    glyph: String.fromCharCode(0xE838) // FolderOpen
                    title: builtinRow.folderMenuTitle
                    description: qsTr("在资源管理器或桌面的空白处双击，弹出收藏的、最近的和别的窗口里的文件夹")
                    checked: pluginsSection.editor.folderMenu
                    linkText: qsTr("更多设置")
                    marked: builtinRow.folderMenuFound
                    onToggled: (on) => pluginsSection.editor.folderMenu = on
                    onLinkActivated: pluginsSection.settingRequested("folderMenu")
                }
            }
            Loader {
                active: pluginsSection.editor !== null && builtinRow.expanded
                visible: builtinRow.kept(builtinRow.dialogBarFound)
                sourceComponent: BuiltinCard {
                    tile: true
                    buttonSlot: builtinRow.buttonSlot
                    glyph: String.fromCharCode(0xE721) // Search
                    title: builtinRow.dialogBarTitle
                    description: qsTr("在“打开”“另存为”对话框旁搜文件夹和文件，选中后直接转过去")
                    checked: pluginsSection.editor.dialogBar
                    linkText: qsTr("更多设置")
                    marked: builtinRow.dialogBarFound
                    onToggled: (on) => pluginsSection.editor.dialogBar = on
                    onLinkActivated: pluginsSection.settingRequested("dialogBar")
                }
            }
            Loader {
                active: pluginsSection.editor !== null && builtinRow.expanded
                visible: builtinRow.kept(builtinRow.explorerTypingFound)
                sourceComponent: BuiltinCard {
                    tile: true
                    buttonSlot: builtinRow.buttonSlot
                    glyph: String.fromCharCode(0xE765) // KeyboardClassic
                    title: builtinRow.explorerTypingTitle
                    description: qsTr("文件列表有焦点时直接打字就用 Win顺 搜，代替资源管理器的“按首字母跳到文件”")
                    checked: pluginsSection.editor.explorerTyping
                    linkText: qsTr("更多设置") // to its switch; where it searches first (GitHub #110) is just below
                    marked: builtinRow.explorerTypingFound
                    onToggled: (on) => pluginsSection.editor.explorerTyping = on
                    onLinkActivated: pluginsSection.settingRequested("explorerTyping")
                }
            }
            Loader {
                active: pluginsSection.editor !== null && builtinRow.expanded
                visible: builtinRow.kept(builtinRow.opusTypingFound)
                sourceComponent: BuiltinCard {
                    tile: true
                    buttonSlot: builtinRow.buttonSlot
                    glyph: String.fromCharCode(0xE765)
                    title: builtinRow.opusTypingTitle
                    description: qsTr("在文件列表中输入字母或数字，用 Win顺 搜索当前标签的文件夹；保留 Opus 的符号键、改名和地址栏输入")
                    checked: pluginsSection.editor.opusTyping
                    linkText: qsTr("更多设置")
                    marked: builtinRow.opusTypingFound
                    onToggled: (on) => pluginsSection.editor.opusTyping = on
                    onLinkActivated: pluginsSection.settingRequested("opusTyping")
                }
            }
            Loader {
                active: pluginsSection.editor !== null && builtinRow.expanded
                visible: builtinRow.kept(builtinRow.oneCommanderTypingFound)
                sourceComponent: BuiltinCard {
                    tile: true
                    buttonSlot: builtinRow.buttonSlot
                    glyph: String.fromCharCode(0xE765)
                    title: builtinRow.oneCommanderTypingTitle
                    description: qsTr("在文件列表中输入字母或数字，用 Win顺 搜索这一栏的文件夹，代替 OneCommander 的按首字母筛选")
                    checked: pluginsSection.editor.oneCommanderTyping
                    linkText: qsTr("更多设置")
                    marked: builtinRow.oneCommanderTypingFound
                    onToggled: (on) => pluginsSection.editor.oneCommanderTyping = on
                    onLinkActivated: pluginsSection.settingRequested("oneCommanderTyping")
                }
            }
            Loader {
                active: pluginsSection.editor !== null && builtinRow.expanded
                visible: builtinRow.kept(builtinRow.arkeTypingFound)
                sourceComponent: BuiltinCard {
                    tile: true
                    buttonSlot: builtinRow.buttonSlot
                    glyph: "ph:keyboard"
                    title: builtinRow.arkeTypingTitle
                    description: qsTr("在 Arke 文件列表中输入字母或数字，搜索当前分栏的文件夹")
                    checked: pluginsSection.editor.arkeTyping
                    linkText: qsTr("更多设置")
                    marked: builtinRow.arkeTypingFound
                    onToggled: (on) => pluginsSection.editor.arkeTyping = on
                    onLinkActivated: pluginsSection.settingRequested("arkeTyping")
                }
            }
            Loader {
                active: pluginsSection.editor !== null && builtinRow.expanded
                visible: builtinRow.kept(builtinRow.dropPieFound)
                sourceComponent: BuiltinCard {
                    tile: true
                    buttonSlot: builtinRow.buttonSlot
                    glyph: String.fromCharCode(0xE734) // FavoriteStar
                    title: builtinRow.dropPieTitle
                    description: qsTr("按住文件时按数字 1 左边那个键或点鼠标中键，收藏的文件夹围着指针弹出，朝哪个拖就放进哪个")
                    checked: pluginsSection.editor.dropPie
                    linkText: qsTr("更多设置")
                    marked: builtinRow.dropPieFound
                    onToggled: (on) => pluginsSection.editor.dropPie = on
                    onLinkActivated: pluginsSection.settingRequested("dropPie")
                }
            }
        }
    }

    SettingRow {
        id: listRow
        objectName: "installedPluginsRow"

        title: qsTr("已安装的插件")
        tip: qsTr("插件给搜索框加关键字命令，结果混进列表。它们用你的普通权限（要跟随 Win顺 管理员权限的，权限里会写明）；启用前会先列出权限，由你决定是否开启。") + "\n\n" + qsTr("标有“随包”的插件随 Win顺 一起提供，关闭后停止对应功能，暂不支持单独卸载。") + "\n\n" + qsTr("把插件文件夹或 .zip / .wsplugin 拖到这一页也能安装。")
        keywords: qsTr("插件;扩展;关键字;命令;安装;位置;路径;文件夹;plugin;extension;folder;path").split(";")
        // What the cards hold, to be found by: the titles there (the names, the
        // commands, the plugins' settings, 给 AI 用) nearly as this row's own,
        // so that a plugin's API 密钥 comes before an option that only has the
        // words as a keyword; what the user filled in (the commands' keywords,
        // the sites) as values.
        inner: pluginsSection.cardTerms(true)
        values: pluginsSection.cardTerms(false)
        description: pluginsSection.plugins.count > 0
                     ? (pluginsSection.filtering
                        ? qsTr("%1 个中的 %2 个").arg(pluginsSection.plugins.count).arg(pluginsSection.installedShown)
                        : qsTr("%n 个", "", pluginsSection.plugins.count))
                     : qsTr("还没有插件：点“添加插件”，或把插件文件夹、.zip / .wsplugin 拖到这里")

        FlatButton {
            dpr: pluginsSection.dpr
            id: addButton
            text: qsTr("添加插件")
            glyph: "" // Add
            onClicked: addMenu.open = !addMenu.open

            DropMenu { // 文件夹… / 压缩包… / the 插件库 tab
                id: addMenu
                anchor: addButton
                entries: [
                    { text: qsTr("插件文件夹"), glyph: "" }, // Folder
                    { text: qsTr("压缩包（.zip / .wsplugin）"), glyph: "" }, // ZipFolder
                    { text: qsTr("从插件库挑选"), glyph: "" }, // Shop
                    { text: qsTr("插件存储位置"), glyph: "" },
                    { text: qsTr("打开插件所在的文件夹"), glyph: "" } // FolderOpen
                ]
                onActivated: (index) => {
                    if (index === 4)
                        pluginsSection.plugins.openUserDir()
                    else if (index === 3)
                        pluginsSection.settingRequested("pluginStorage")
                    else if (index === 2)
                        pluginsSection.column.openPage(pluginsSection.page, 1)
                    else if (index === 1)
                        pluginsSection.plugins.installFromArchive()
                    else
                        pluginsSection.plugins.installFromFolder()
                }
            }
        }

        body: [
            FlatButton { // back from a plugin opened to the grid
                objectName: "installedPluginsBack"
                visible: pluginsSection.detailOpen
                dpr: pluginsSection.dpr
                flat: true
                glyph: String.fromCharCode(0xE76B) // ChevronLeft
                text: qsTr("全部插件")
                onClicked: pluginsSection.expandedIds = []
            },
            InputBox { // as the 插件库's (PluginGallerySection)
                objectName: "installedPluginFilter"
                visible: pluginsSection.filterShown && !pluginsSection.detailOpen
                width: Math.min(parent.width, 320)
                implicitHeight: 32
                clearable: true
                placeholder: qsTr("筛选：名称、关键字、说明")
                text: pluginsSection.installedFilter
                onTextChanged: pluginsSection.installedFilter = text
            },
            Item {
                id: dropZone

                width: parent.width
                height: pluginTiles.height + cards.implicitHeight + (dropHint.visible ? dropHint.height + 8 : 0)
                function layoutNow() {
                    if (pluginTiles.visible)
                        pluginTiles.forceLayout()
                    cards.forceLayout()
                }

                TileFlow { // the plugins at a glance: a click opens one
                    id: pluginTiles
                    objectName: "installedPluginTiles"
                    visible: !listRow.searching && !pluginsSection.detailOpen
                    height: visible ? implicitHeight : 0
                    width: parent.width
                    dpr: pluginsSection.dpr

                    Repeater {
                        model: pluginsSection.plugins.list

                        delegate: PluginTile {
                            required property int index
                            readonly property bool filterHit: pluginsSection.filterFits(index)

                            visible: filterHit
                            dpr: pluginsSection.dpr
                            plugins: pluginsSection.plugins
                            marked: pluginsSection.revealed.length > 0 && pluginId === pluginsSection.revealed
                            onOpenRequested: pluginsSection.open(pluginId)
                            onKeywordRequested: (command) => pluginsSection.openAtKeyword(pluginId, command)
                        }
                    }
                }

                Column { // every card while searching; the one opened otherwise
                    id: cards
                    y: pluginTiles.height
                    width: parent.width
                    spacing: 8

                    Repeater {
                        id: cardsRepeater
                        model: pluginsSection.plugins.list

                        // Lightweight slot: the heavy PluginCard is only instantiated while
                        // opened, matched during settings search, or requested via cardOf().
                        delegate: Item {
                            id: cardSlot

                            required property int index
                            required property string pluginId
                            required property string name
                            required property string version
                            required property string author
                            required property string homepage
                            required property string feedback
                            required property string purchaseUrl
                            required property string sponsorUrl
                            required property string description
                            required property bool bundled
                            required property bool official
                            required property string icon
                            required property bool pluginEnabled
                            required property bool usable
                            required property string status
                            required property string tone
                            required property string error
                            required property bool crashed
                            required property bool resident
                            required property var keywords
                            required property var permissions
                            required property var settings
                            required property bool hasReadme
                            required property bool settingsWindow
                            required property bool webSearch
                            required property bool hasData
                            required property bool aiExpose
                            required property bool aiEnabled
                            required property string aiNote
                            required property string elevation
                            required property string elevationNote
                            required property string staged
                            required property string report
                            required property string reportTone
                            required property real progress
                            required property var reportActions

                            property bool forced: false
                            readonly property Item cardItem: cardLoader.item
                            // The filter's verdict; a card it leaves out keeps its place in the list (and what is unfolded).
                            readonly property bool filterHit: pluginsSection.filterFits(index)
                            // The search found something inside it, not only its name: unfolded while it searches.
                            readonly property bool foundInside: listRow.searching
                                && (keywords.some(k => listRow.valueFound(k.title) || listRow.valueFound(k.keyword) || listRow.valueFound(k.hotkey))
                                    || settings.some(s => listRow.valueFound(s.title))
                                    || (webSearch && pluginsSection.editor && pluginsSection.editor.webShortcuts.some(
                                        site => listRow.valueFound(site.name) || listRow.valueFound(site.keyword) || listRow.valueFound(site.shownUrl)))
                                    || (aiExpose && listRow.valueFound(qsTr("给 AI 用"))))
                            readonly property bool expanded: pluginsSection.expandedIds.indexOf(pluginId) >= 0 || foundInside
                            readonly property bool shownCard: filterHit && (listRow.searching || expanded)

                            visible: shownCard
                            width: cards.width
                            height: shownCard && cardLoader.item ? cardLoader.item.implicitHeight : 0

                            Loader {
                                id: cardLoader
                                width: cardSlot.width
                                active: cardSlot.shownCard || cardSlot.forced

                                sourceComponent: PluginCard {
                                    width: cardLoader.width
                                    dpr: pluginsSection.dpr
                                    editor: pluginsSection.editor
                                    plugins: pluginsSection.plugins
                                    animated: !pluginsSection.plugins.preview
                                    expanded: cardSlot.expanded
                                    marked: listRow.valueFound(cardSlot.name)
                                            || listRow.valueFound(cardSlot.description)
                                            || cardSlot.keywords.some(k => listRow.valueFound(k.description ?? ""))
                                            || cardSlot.foundInside
                                            || (pluginsSection.revealed.length > 0 && cardSlot.pluginId === pluginsSection.revealed)
                                    pluginId: cardSlot.pluginId
                                    name: cardSlot.name
                                    version: cardSlot.version
                                    author: cardSlot.author
                                    homepage: cardSlot.homepage
                                    feedback: cardSlot.feedback
                                    purchaseUrl: cardSlot.purchaseUrl
                                    sponsorUrl: cardSlot.sponsorUrl
                                    description: cardSlot.description
                                    bundled: cardSlot.bundled
                                    official: cardSlot.official
                                    icon: cardSlot.icon
                                    pluginEnabled: cardSlot.pluginEnabled
                                    usable: cardSlot.usable
                                    status: cardSlot.status
                                    tone: cardSlot.tone
                                    error: cardSlot.error
                                    crashed: cardSlot.crashed
                                    resident: cardSlot.resident
                                    keywords: cardSlot.keywords
                                    permissions: cardSlot.permissions
                                    settings: cardSlot.settings
                                    hasReadme: cardSlot.hasReadme
                                    settingsWindow: cardSlot.settingsWindow
                                    webSearch: cardSlot.webSearch
                                    hasData: cardSlot.hasData
                                    aiExpose: cardSlot.aiExpose
                                    aiEnabled: cardSlot.aiEnabled
                                    aiNote: cardSlot.aiNote
                                    elevation: cardSlot.elevation
                                    elevationNote: cardSlot.elevationNote
                                    staged: cardSlot.staged
                                    report: cardSlot.report
                                    reportTone: cardSlot.reportTone
                                    progress: cardSlot.progress
                                    reportActions: cardSlot.reportActions
                                    onEditWebShortcut: (index, button) => pluginsSection.editWebShortcut(index, button)
                                    onExpandRequested: (on) => pluginsSection.setExpanded(cardSlot.pluginId, on)
                                }
                            }
                        }
                    }
                }

                Rectangle { // where a dragged folder or archive may be let go of
                    id: dropHint
                    visible: dropArea.containsDrag
                    anchors.bottom: parent.bottom
                    width: parent.width
                    height: 48
                    radius: Theme.controlRadius
                    color: Theme.selection
                    border.width: 1
                    border.color: Theme.cardBorder

                    Text {
                        anchors.centerIn: parent
                        text: qsTr("松开就安装")
                        color: Theme.text
                        font.pixelSize: Theme.fontBody
                    }
                }

                DropArea {
                    id: dropArea
                    anchors.fill: parent
                    anchors.margins: -12
                    keys: ["text/uri-list"]
                    onDropped: (drop) => {
                        for (const url of drop.urls)
                            pluginsSection.plugins.install(String(url))
                        drop.accept()
                    }
                }
            },
            Text {
                objectName: "installedPluginNoMatch"
                visible: pluginsSection.filtering && pluginsSection.installedShown === 0
                width: parent.width
                text: qsTr("没有找到“%1”").arg(pluginsSection.installedFilter.trim())
                textFormat: Text.PlainText
                color: Theme.subtext
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.Wrap
            }
        ]
    }

    SettingRow { // the cap on resident plugins, for those who keep many (GitHub #252)
        shown: !pluginsSection.detailOpen
        title: qsTr("同时常驻的插件")
        keywords: qsTr("常驻;退出;上限;个数;内存;LRU;resident;limit").split(";")
        description: pluginsSection.plugins.residentLimit > 0
                     ? qsTr("超出上限时最久未用的先退出，再用时自动重启")
                     : qsTr("全部保持常驻，开启越多占内存越多")

        ScopeTabs {
            objectName: "residentLimitChoice"
            readonly property var choices: [4, 8, 16, 0]
            labels: [qsTr("4 个"), qsTr("8 个"), qsTr("16 个"), qsTr("不限")]
            current: Math.max(0, choices.indexOf(pluginsSection.plugins.residentLimit))
            onActivated: (index) => pluginsSection.plugins.residentLimit = choices[index]
        }
    }

    SettingRow {
        shown: !pluginsSection.detailOpen
        title: qsTr("开发者模式")
        keywords: qsTr("开发;调试;日志;协议;模板;developer;debug;log").split(";")
        description: qsTr("记录插件通信消息并自动重载脚本，显示“开发者”标签")
        unlocks: [...pluginsSection.lockedElsewhere]

        ToggleSwitch {
            checked: pluginsSection.plugins.developerMode
            onToggled: (on) => pluginsSection.plugins.developerMode = on
        }
    }
}
