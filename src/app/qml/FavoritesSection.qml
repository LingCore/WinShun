pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import WinShun

// Settings → 收藏夹: the favorites (FavoritesSettings), in the order the
// launcher lists them with nothing typed: each with its icon, its keyword as
// keys to press, its name and where it is; dragged by the grip into another
// place, or put in order by a column header (GitHub #397: 名称, 修改日期,
// 类型, 大小; again the other way, a third time as before; 恢复默认 brings
// back the order from before the first sort), changed in its row
// (FavoriteForm). Added with the buttons, by dropping files, folders or a
// browser's links on the page (SettingsWindow's FileDropTarget), or from
// the launcher's rows.
SettingsSection {
    id: section
    objectName: "favoritesSection"

    required property FavoritesSettings favorites
    required property SettingsEditor editor
    signal revealChoices(Item choices)
    readonly property alias dropPieRow: dropPieRow
    readonly property alias dropPieHotkeyRow: dropPieHotkeyRow
    property int editing: -1 // the row whose form is open; -1: none
    // What was typed in the open form and not saved, {path, name, keyword}:
    // kept while the form is made again (moved, the list redone).
    property var draft: null
    property bool addingApps: false
    property bool addingCommand: false
    property bool addingKeys: false // a shortcut: keys pressed by its keyword
    property bool addingAddress: false // a web page
    // A browser's link cannot be dragged in while Win顺 runs as administrator
    // (FileDropTarget.linksSupported): said where dragging is spoken of.
    property bool linksDroppable: true
    property bool addingSystemLocation: false
    property bool addingGroup: false
    property string newGroupError
    property bool renamingGroup: false
    property string renameGroupError
    // A shortcut's keys being recorded (FavoriteForm): the settings window
    // takes the keyboard's keys, Win+… too (SettingsEditor.recordingHotkey).
    // Or a favorite's own shortcut that works anywhere (#619).
    readonly property bool recordingKeys: ["favoriteKeysRecorder", "favoriteHotkeyRecorder", "dropPieHotkeyRecorder"].includes(Window.activeFocusItem?.objectName ?? "")
    // While a row is dragged by its grip: from where, to where it would go (in visibleItems).
    property int dragFrom: -1
    property int dragTo: -1
    readonly property int rowHeight: 58
    // A row's buttons are their icons, with tips, where their words would
    // squeeze the name away (a narrow window, long words). Measured from the
    // words, not from the buttons, whose width it decides.
    readonly property bool compactRows: listBox.width > 0 && listBox.width - 76
        - buttonText.advanceWidth(qsTr("打开")) - buttonText.advanceWidth(qsTr("编辑"))
        - buttonText.advanceWidth(qsTr("移除")) < 250

    FontMetrics {
        id: buttonText
        font.pixelSize: Theme.fontBody
    }
    readonly property int selectedGroupIndex: {
        const id = favorites ? favorites.selectedGroup : ""
        if (id.length === 0 || id === favorites.ungroupedKey)
            return -1
        for (let i = 0; i < favorites.groups.length; ++i) {
            if (favorites.groups[i].id === id)
                return i
        }
        return -1
    }
    readonly property var selectedGroupObj: selectedGroupIndex >= 0 ? favorites.groups[selectedGroupIndex] : null

    // The page opened for a favorite (a row's 编辑收藏 in the launcher): its form open.
    function edit(path) {
        draft = null
        addingApps = false
        addingAddress = false
        addingCommand = false
        addingKeys = false
        addingSystemLocation = false
        addingGroup = false
        renamingGroup = false
        const storeIdx = favorites.indexOf(path)
        if (storeIdx >= 0 && favorites.selectedGroup.length > 0) {
            const item = favorites.items[storeIdx]
            const sel = favorites.selectedGroup
            const matches = sel === favorites.ungroupedKey ? item.group.length === 0 : item.group === sel
            if (!matches)
                favorites.selectedGroup = ""
        }
        editing = storeIdx
    }

    // The page opened to add a command (功能一览's row): the 添加命令 form open, empty.
    function newCommand() {
        draft = null
        editing = -1
        addingApps = false
        addingAddress = false
        addingKeys = false
        addingSystemLocation = false
        addingGroup = false
        renamingGroup = false
        addingCommand = true
    }

    // A column header over the list (GitHub #397), as Explorer's: its name,
    // a caret while the list is in its order (up: A to Z, oldest, smallest).
    component SortColumn: Item {
        id: column

        required property string key
        required property string label
        readonly property bool active: section.favorites.sort === key

        objectName: "sortColumn-" + key
        implicitWidth: columnLabel.implicitWidth + 34 // the caret's room kept: the headers never shift
        implicitHeight: 28
        activeFocusOnTab: true
        Accessible.role: Accessible.ColumnHeader
        Accessible.name: label
        Keys.onSpacePressed: section.favorites.sortBy(key)
        Keys.onReturnPressed: section.favorites.sortBy(key)
        Keys.onEnterPressed: section.favorites.sortBy(key)

        Hook { // the style's key, flat: tinted under the pointer only
            anchors.fill: parent
            part: Theme.keySurface
            hovered: columnArea.containsMouse
            pressed: columnArea.pressed
            flat: true
            dpr: section.dpr
        }
        Text {
            id: columnLabel
            x: 10
            anchors.verticalCenter: parent.verticalCenter
            text: column.label
            color: column.active ? Theme.text : Theme.subtext
            font.pixelSize: Theme.fontCaption
        }
        Glyph {
            visible: column.active
            anchors.left: columnLabel.right
            anchors.leftMargin: 5
            anchors.verticalCenter: parent.verticalCenter
            glyph: section.favorites.sortDescending ? "\uE70D" : "\uE70E" // caret-down : caret-up
            size: 12
            color: Theme.text
        }
        Rectangle { // keyboard focus
            visible: column.activeFocus
            anchors.fill: parent
            anchors.margins: -3
            radius: Theme.largeControlRadius
            color: "transparent"
            border.width: 2
            border.color: Theme.text
        }
        MouseArea {
            id: columnArea
            anchors.fill: parent
            hoverEnabled: true
            onClicked: section.favorites.sortBy(column.key)
        }
    }

    component GroupPill: Item {
        id: pill

        required property string label
        required property int count
        required property bool active
        property bool isAll: false
        signal activated()

        readonly property real lead: surface.out("leadingInset", 0) > 0 ? surface.out("leadingInset", 0) : 10
        implicitWidth: Theme.snapUp(lead + pillRow.implicitWidth + 10, section.dpr)
        implicitHeight: 28
        activeFocusOnTab: true
        Accessible.role: Accessible.RadioButton
        Accessible.name: qsTr("%1，%2 项").arg(label).arg(count)
        Accessible.checked: active
        Accessible.onPressAction: activated()
        Keys.onSpacePressed: activated()
        Keys.onReturnPressed: activated()
        Keys.onEnterPressed: activated()

        Hook {
            id: surface
            anchors.fill: parent
            part: Theme.chipSurface
            checked: pill.active
            hovered: pillArea.containsMouse
            pressed: pillArea.pressed
            isAll: pill.isAll
            role: "group"
            dpr: section.dpr
        }
        Row {
            id: pillRow
            x: pill.lead
            anchors.verticalCenter: parent.verticalCenter
            anchors.verticalCenterOffset: surface.out("contentOffsetY", 0)
            spacing: 5

            Text {
                id: pillLabel
                text: pill.label
                textFormat: Text.PlainText
                color: surface.out("foreground", pill.active && !pill.isAll ? Theme.accentText
                                                : pill.active || pillArea.containsMouse ? Theme.text : Theme.subtext)
                font.pixelSize: Theme.fontCaption
                font.weight: surface.out("fontWeight", pill.active ? Theme.fontStrong : Font.Normal)
            }
            Text {
                text: pill.count
                textFormat: Text.PlainText
                color: pill.active ? pillLabel.color : Theme.faint
                opacity: pill.active ? 0.8 : 1
                font.pixelSize: Theme.fontCaption
            }
        }
        Rectangle {
            visible: pill.activeFocus
            anchors.fill: parent
            anchors.margins: -2
            radius: Theme.chipRadius + 2
            color: "transparent"
            border.width: 2
            border.color: Theme.text
        }
        MouseArea {
            id: pillArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: pill.activated()
        }
    }

    note: linksDroppable ? qsTr("支持拖入文件、文件夹和浏览器链接；点“编辑”可为任意收藏设关键词，输入关键词回车即开。")
                         : qsTr("支持拖入文件和文件夹；管理员模式下请用“添加网址”粘贴链接。点“编辑”可为任意收藏设关键词，输入关键词回车即开。")

    onVisibleChanged: if (!visible) {
        editing = -1
        addingApps = false
        addingAddress = false
        addingCommand = false
        addingKeys = false
        addingSystemLocation = false
        addingGroup = false
        newGroupError = ""
        renamingGroup = false
        renameGroupError = ""
        draft = null
        favorites.clearMessage()
    }

    Connections {
        target: section.favorites
        function onSelectedGroupChanged() {
            section.renamingGroup = false
            section.renameGroupError = ""
        }
    }

    // The drop pie (DropPie): the key under Esc, with files held or dragged,
    // brings up the folders here round the pointer, eight to a page.
    SettingRow {
        id: dropPieRow

        readonly property string how: qsTr("在文件上按住左键（不用拖动），再按数字 1 左边那个键（一般是 `，中文输入法下是 ·），或点一下鼠标中键。朝文件夹的方向拖，松开就放进去：同一个盘里移动，到别的盘复制，按住 Ctrl 复制、按住 Shift 移动。拖到“收藏”上，就把它们加进收藏（都已收藏时是取消收藏）")

        title: qsTr("拖文件时按 ` 键或点中键，弹出收藏圆盘")
        keywords: qsTr("拖放;拖动;拖拽;圆盘;按键;中键;移动;复制;收藏;drag;drop;pie;key;middle;favorite").split(";")
        description: section.editor.dropPie && DropPieText.folderCount > DropPieText.pageSize
                     ? qsTr("文件夹收藏每 8 个一页（现有 %1 个），按 Tab 翻页").arg(DropPieText.folderCount)
                     : ""
        tip: section.editor.dropPie && DropPieText.folderCount > DropPieText.pageSize
             ? qsTr("%1。文件夹收藏每 8 个一页（现有 %2 个）：按 Tab 翻到下一页，Shift+Tab 翻回上一页").arg(how).arg(DropPieText.folderCount)
             : how

        unlocks: [dropPieHotkeyRow]

        ToggleSwitch {
            checked: section.editor.dropPie
            onToggled: (on) => section.editor.dropPie = on
        }
    }

    SettingRow { // GitHub #687: for a mouse gesture, which cannot hold a file
        id: dropPieHotkeyRow
        objectName: "dropPieHotkeyRow"
        sub: true
        shown: section.editor.dropPie
        title: qsTr("对选中的文件弹出圆盘")
        tip: qsTr("在资源管理器或桌面选中文件后按它，点文件夹就移过去（按住 Ctrl 复制）。鼠标手势软件里把手势设成发送这个键就行")
        keywords: qsTr("圆盘;收藏;快捷键;热键;手势;鼠标手势;移动;复制;gesture;pie;hotkey;shortcut;favorite").split(";")
        values: [section.editor.dropPieHotkey]

        FlatButton {
            visible: section.editor.dropPieHotkey.length > 0 && !dropPieHotkeyRecorder.recording
            flat: true
            text: qsTr("清除")
            onClicked: section.editor.dropPieHotkey = ""
        }
        HotkeyRecorder {
            id: dropPieHotkeyRecorder
            objectName: "dropPieHotkeyRecorder"
            // No wider than the row, under its words in a narrow window.
            width: Math.min(implicitWidth, dropPieHotkeyRow.width - dropPieHotkeyRow.leftInset - 18)
            hotkey: section.editor.dropPieHotkey
            onRecorded: (hotkey) => section.editor.dropPieHotkey = hotkey
        }
        body: Text {
            visible: section.editor.dropPieHotkeyError.length > 0
            width: parent.width
            text: section.editor.dropPieHotkeyError
            color: Theme.danger
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
        }
    }

    SettingsLinkRow {
        objectName: "favoritesFolderMenuLink"
        iconName: "folder-open"
        title: qsTr("文件夹快捷菜单中的收藏")
        description: {
            if (!section.editor.folderMenu)
                return qsTr("文件夹快捷菜单未开启；开启后在资源管理器或桌面空白处弹出")
            if (!section.editor.folderMenuFavorites)
                return qsTr("菜单里未勾选“收藏夹”；可在此设置显示类型、展开方式与菜单操作")
            const count = section.editor.folderMenuFavoritesInline
            const mode = count === 0 ? qsTr("二级菜单")
                       : count < 0 ? qsTr("顶层显示全部")
                       : qsTr("顶层显示前 %1 个").arg(count)
            const kinds = []
            if (section.editor.folderMenuFavoriteFolders) kinds.push(qsTr("文件夹"))
            if (section.editor.folderMenuFavoriteFiles) kinds.push(qsTr("文件"))
            if (section.editor.folderMenuFavoriteApps) kinds.push(qsTr("应用"))
            if (section.editor.folderMenuFavoritePlaces) kinds.push(qsTr("系统位置"))
            if (section.editor.folderMenuFavoriteCommands) kinds.push(qsTr("命令、网址和插件功能"))
            const shown = kinds.length === 5 ? qsTr("全部类型") : kinds.join(qsTr("、"))
            return qsTr("%1 · 显示：%2").arg(mode).arg(shown)
        }
        destination: qsTr("系统整合 › 文件夹菜单")
        targetPage: "integration"
        targetPart: !section.editor.folderMenu ? "folderMenuRow"
                  : !section.editor.folderMenuFavorites ? "folderMenuGroupsRow"
                  : "folderMenuFavoriteKindsRow"
    }

    SettingsLinkRow {
        objectName: "favoritesLauncherLink"
        iconName: "magnifying-glass"
        title: qsTr("搜索框中的收藏显示")
        description: section.editor.favoritesOnStart
                     ? (section.editor.favoriteTiles
                        ? (section.editor.favoriteIconsOnly
                           ? qsTr("不输入时仅显示图标（最多 %1 行）· 选中收藏文件夹按 Tab %2")
                           : qsTr("不输入时以图标平铺显示（最多 %1 行）· 选中收藏文件夹按 Tab %2"))
                              .arg(section.editor.favoriteTileLines)
                              .arg(section.editor.tabEntersFavoriteFolder ? qsTr("进入文件夹") : qsTr("切换范围"))
                        : qsTr("不输入时以列表显示（可切换为图标平铺）· 选中收藏文件夹按 Tab %1")
                              .arg(section.editor.tabEntersFavoriteFolder ? qsTr("进入文件夹") : qsTr("切换范围")))
                     : qsTr("不输入时不显示收藏（开启后可切换为列表或图标平铺）；仍可用名称或关键词搜到")
        destination: qsTr("结果列表 › 显示与预览")
        targetPage: "results"
        targetPart: "favoritesOnStartRow"
    }

    SettingRow {
        id: listRow

        title: qsTr("收藏")
        keywords: qsTr("收藏;常用;书签;网址;链接;网站;固定;分组;分类;关键词;关键字;目录;文件夹;快捷打开;Listary;自定义命令;命令;参数;命令图标;自定义图标;快捷键;组合键;按键;command;favorites;bookmark;url;link;website;pin;group;category;keyword;folder;directory;icon;shortcut;keys").split(";")
        values: {
            const words = []
            for (const g of section.favorites.groups)
                words.push(g.name)
            for (const f of section.favorites.items)
                words.push(f.name, f.keyword, f.shownPath)
            return words
        }
        description: section.favorites.items.length > 0
                     ? (section.favorites.groups.length > 0
                        ? qsTr("%1 项，%2 个分组，拖动把手或点列头排序").arg(section.favorites.items.length).arg(section.favorites.groups.length)
                        : qsTr("%n 项，拖动把手或点列头排序", "", section.favorites.items.length))
                     : qsTr("还没有收藏")

        FlatButton {
            dpr: section.dpr
            flat: true
            text: qsTr("导入")
            glyph: "\uE8B5" // Import
            onClicked: section.favorites.importFile()
        }
        FlatButton {
            dpr: section.dpr
            flat: true
            text: qsTr("导出")
            glyph: "\uEDE1" // Export
            onClicked: section.favorites.exportFile()
        }
        body: [Flow {
            width: parent.width
            spacing: 8
            bottomPadding: 8
            FlatButton {
                dpr: section.dpr
                text: qsTr("添加文件夹")
                glyph: "\uE8B7"
                onClicked: section.favorites.addFolder()
            }
            FlatButton {
                dpr: section.dpr
                text: qsTr("添加文件")
                glyph: "\uE8A5"
                onClicked: section.favorites.addFile()
            }
            FlatButton {
                objectName: "addFavoriteApps"
                dpr: section.dpr
                text: qsTr("添加应用")
                glyph: "ph:app-window"
                trailingGlyph: section.addingApps ? "\uE70E" : "\uE70D"
                onClicked: {
                    section.editing = -1
                    section.draft = null
                    section.addingAddress = false
                    section.addingCommand = false
                    section.addingKeys = false
                    section.addingSystemLocation = false
                    section.addingGroup = false
                    section.addingApps = !section.addingApps
                }
            }
            FlatButton {
                objectName: "addFavoriteAddress"
                dpr: section.dpr
                text: qsTr("添加网址")
                glyph: "ph:globe"
                onClicked: {
                    section.editing = -1
                    section.draft = null
                    section.addingApps = false
                    section.addingCommand = false
                    section.addingKeys = false
                    section.addingSystemLocation = false
                    section.addingGroup = false
                    section.addingAddress = !section.addingAddress
                }
            }
            FlatButton {
                dpr: section.dpr
                text: qsTr("添加命令")
                glyph: "\uE756"
                onClicked: {
                    section.editing = -1
                    section.draft = null
                    section.addingApps = false
                    section.addingAddress = false
                    section.addingKeys = false
                    section.addingSystemLocation = false
                    section.addingGroup = false
                    section.addingCommand = !section.addingCommand
                }
            }
            FlatButton {
                dpr: section.dpr
                objectName: "addFavoriteKeys"
                text: qsTr("添加快捷键")
                glyph: "\uE765" // Keyboard
                onClicked: {
                    section.editing = -1
                    section.draft = null
                    section.addingApps = false
                    section.addingAddress = false
                    section.addingCommand = false
                    section.addingSystemLocation = false
                    section.addingGroup = false
                    section.addingKeys = !section.addingKeys
                }
            }
            FlatButton {
                objectName: "addFavoriteSystemLocation"
                dpr: section.dpr
                text: qsTr("添加系统位置")
                glyph: "ph:desktop"
                trailingGlyph: section.addingSystemLocation ? "\uE70E" : "\uE70D"
                onClicked: {
                    section.editing = -1
                    section.draft = null
                    section.addingApps = false
                    section.addingAddress = false
                    section.addingCommand = false
                    section.addingKeys = false
                    section.addingGroup = false
                    section.addingSystemLocation = !section.addingSystemLocation
                }
            }
            FlatButton {
                objectName: "addFavoriteGroup"
                dpr: section.dpr
                text: qsTr("新建分组")
                glyph: "ph:folder-plus"
                enabled: section.favorites.groups.length < section.favorites.maxGroups
                onClicked: {
                    section.editing = -1
                    section.draft = null
                    section.addingApps = false
                    section.addingAddress = false
                    section.addingCommand = false
                    section.addingKeys = false
                    section.addingSystemLocation = false
                    section.newGroupError = ""
                    section.addingGroup = !section.addingGroup
                }
            }
        }, Loader {
            id: newGroupLoader
            objectName: "favoriteNewGroupLoader"
            active: section.addingGroup
            visible: active
            width: parent.width
            sourceComponent: Item {
                width: newGroupLoader.width
                implicitHeight: newGroupBox.implicitHeight + 8

                Rectangle {
                    id: newGroupBox
                    width: parent.width
                    implicitHeight: newGroupCol.implicitHeight + 24
                    radius: Theme.controlRadius
                    color: Theme.navHover
                    border.width: Theme.edge(section.dpr)
                    border.color: Theme.cardBorder

                    Column {
                        id: newGroupCol
                        x: 12
                        y: 12
                        width: parent.width - 24
                        spacing: 8

                        Row {
                            width: parent.width
                            spacing: 8

                            InputBox {
                                id: createGroupInput
                                objectName: "favoriteNewGroupInput"
                                dpr: section.dpr
                                width: Math.min(260, parent.width - createBtn.width - cancelCreateBtn.width - 16)
                                placeholder: qsTr("分组名称，如：工作、常用工具")
                                Component.onCompleted: Qt.callLater(() => takeFocus())
                                onTextChanged: section.newGroupError = ""
                                onAccepted: createBtn.clicked()
                                Keys.onEscapePressed: (event) => {
                                    section.addingGroup = false
                                    section.newGroupError = ""
                                    event.accepted = true
                                }
                            }
                            FlatButton {
                                id: createBtn
                                objectName: "favoriteNewGroupConfirm"
                                dpr: section.dpr
                                highlighted: true
                                text: qsTr("创建")
                                onClicked: {
                                    const err = section.favorites.createGroup(createGroupInput.text, true)
                                    if (err.length > 0) {
                                        section.newGroupError = err
                                    } else {
                                        section.newGroupError = ""
                                        section.addingGroup = false
                                    }
                                }
                            }
                            FlatButton {
                                id: cancelCreateBtn
                                dpr: section.dpr
                                flat: true
                                text: qsTr("取消")
                                onClicked: {
                                    section.newGroupError = ""
                                    section.addingGroup = false
                                }
                            }
                        }
                        Text {
                            visible: section.newGroupError.length > 0
                            width: parent.width
                            text: section.newGroupError
                            textFormat: Text.PlainText
                            color: Theme.danger
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        }
                        Text {
                            width: parent.width
                            text: qsTr("单层轻分组：删除分组时里面的收藏会回到未分组，不会丢失；在搜索框打字始终搜全部收藏")
                            color: Theme.subtext
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        }
                    }
                }
            }
        }, Loader {
            id: appPickerLoader
            objectName: "favoriteAppPickerLoader"
            active: section.addingApps
            visible: active
            width: parent.width
            onLoaded: Qt.callLater(section.revealAppPicker)
            sourceComponent: Item {
                id: appPicker
                objectName: "favoriteAppPicker"
                width: appPickerLoader.width
                implicitHeight: pickerBox.implicitHeight + 8
                Accessible.role: Accessible.Grouping
                Accessible.name: qsTr("添加应用")

                readonly property var matchedApps: section.favorites.availableAppCount >= 0
                                                   ? section.favorites.filterApps(appFilter.text) : []

                Rectangle {
                    id: pickerBox
                    width: parent.width
                    implicitHeight: pickerBody.implicitHeight + 24
                    radius: Theme.controlRadius
                    color: Theme.navHover
                    border.width: Theme.edge(section.dpr)
                    border.color: Theme.cardBorder

                    Column {
                        id: pickerBody
                        x: 12
                        y: 12
                        width: parent.width - 24
                        spacing: 8

                        RowLayout {
                            width: parent.width
                            spacing: 8

                            InputBox {
                                id: appFilter
                                objectName: "favoriteAppFilter"
                                Layout.fillWidth: true
                                dpr: section.dpr
                                clearable: true
                                placeholder: qsTr("按名称、拼音或缩写筛选应用")
                                Accessible.name: placeholder
                                Component.onCompleted: takeFocus()
                            }

                            FlatButton {
                                objectName: "pickFavoriteAppFile"
                                dpr: section.dpr
                                Layout.preferredWidth: implicitWidth
                                text: qsTr("选择程序…")
                                glyph: "ph:folder-open"
                                onClicked: section.favorites.addAppFile()
                            }
                        }

                        Text {
                            width: parent.width
                            text: appFilter.text.trim().length > 0
                                  ? qsTr("找到 %1 个应用，收藏夹已有 %2 个应用；点击加入或移出")
                                        .arg(appPicker.matchedApps.length).arg(section.favorites.favoriteAppCount)
                                  : qsTr("共 %1 个应用，收藏夹已有 %2 个应用；点击加入或移出")
                                        .arg(section.favorites.availableAppCount).arg(section.favorites.favoriteAppCount)
                            textFormat: Text.PlainText
                            color: Theme.subtext
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        }

                        Rectangle {
                            readonly property real borderEdge: Theme.edge(section.dpr)
                            readonly property int choiceHeight: 50

                            width: parent.width
                            height: Theme.snapUp((appPicker.matchedApps.length > 0
                                    ? Math.min(appPicker.matchedApps.length * choiceHeight, choiceHeight * 5) : 44)
                                    + 2 * borderEdge, section.dpr)
                            radius: Theme.smallControlRadius
                            color: Theme.card
                            border.width: borderEdge
                            border.color: Theme.cardBorder

                            Text {
                                visible: appPicker.matchedApps.length === 0
                                anchors.centerIn: parent
                                width: parent.width - 24
                                horizontalAlignment: Text.AlignHCenter
                                text: appFilter.text.trim().length > 0
                                      ? qsTr("没有匹配的应用；绿色软件可点右上角“选择程序…”添加")
                                      : qsTr("正在读取应用列表…")
                                color: Theme.faint
                                font.pixelSize: Theme.fontCaption
                                wrapMode: Text.Wrap
                            }

                            ListView {
                                id: appPickerList
                                objectName: "favoriteAppPickerList"
                                anchors.fill: parent
                                anchors.margins: parent.borderEdge
                                visible: appPicker.matchedApps.length > 0
                                clip: true
                                reuseItems: true
                                boundsBehavior: Flickable.StopAtBounds
                                interactive: contentHeight > height + 0.5
                                model: appPicker.matchedApps

                                ListWheelScroll {
                                    view: appPickerList
                                    animate: SystemTheme.animations
                                }

                                delegate: Item {
                                    id: appChoice

                                    required property int index
                                    required property var modelData
                                    readonly property bool added: section.favorites.items.length >= 0
                                                                  && section.favorites.contains(modelData.path)

                                    objectName: "favoriteAppChoice-" + index
                                    width: appPickerList.width
                                    height: 50
                                    Accessible.role: Accessible.ListItem
                                    Accessible.name: modelData.name

                                    Rectangle {
                                        visible: appChoice.index > 0
                                        x: 10
                                        width: parent.width - 20
                                        height: Theme.edge(section.dpr)
                                        color: Theme.divider
                                    }

                                    Item {
                                        id: choiceIcon
                                        x: 10
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: 24
                                        height: 24

                                        Image {
                                            readonly property int pixels: Math.round(choiceIcon.width * section.dpr)

                                            x: 1 / 64
                                            y: 1 / 64
                                            width: pixels / section.dpr
                                            height: pixels / section.dpr
                                            sourceSize.width: pixels / section.dpr
                                            sourceSize.height: pixels / section.dpr
                                            smooth: false
                                            asynchronous: true
                                            fillMode: Image.PreserveAspectFit
                                            source: appChoice.modelData.icon
                                        }
                                    }

                                    Column {
                                        anchors.left: choiceIcon.right
                                        anchors.leftMargin: 10
                                        anchors.right: choiceToggle.left
                                        anchors.rightMargin: 8
                                        anchors.verticalCenter: parent.verticalCenter
                                        spacing: 1

                                        Text {
                                            width: parent.width
                                            text: appChoice.modelData.name
                                            textFormat: Text.PlainText
                                            color: Theme.text
                                            font.pixelSize: Theme.fontBody
                                            elide: Text.ElideRight
                                        }
                                        Text {
                                            width: parent.width
                                            text: appChoice.modelData.subtitle
                                            textFormat: Text.PlainText
                                            color: Theme.subtext
                                            font.pixelSize: Theme.fontCaption
                                            elide: Text.ElideMiddle
                                        }
                                    }

                                    FlatButton {
                                        id: choiceToggle
                                        objectName: "favoriteAppToggle-" + appChoice.index
                                        dpr: section.dpr
                                        anchors.right: parent.right
                                        anchors.rightMargin: appPickerList.interactive ? 14 : 10
                                        anchors.verticalCenter: parent.verticalCenter
                                        implicitHeight: 30
                                        flat: true
                                        glyph: appChoice.added ? "ph-fill:star" : "ph:plus"
                                        text: appChoice.added ? qsTr("已收藏") : qsTr("添加")
                                        Accessible.name: appChoice.added
                                            ? qsTr("从收藏夹移除 %1").arg(appChoice.modelData.name)
                                            : qsTr("将 %1 加入收藏夹").arg(appChoice.modelData.name)
                                        onClicked: section.favorites.toggleApp(appChoice.modelData.path)
                                    }
                                }
                            }

                            ListScrollBar {
                                flickable: appPickerList
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.bottom: parent.bottom
                                dpr: section.dpr
                            }
                        }
                    }
                }
            }
        }, Flow {
            id: locationChoices
            visible: section.addingSystemLocation
            width: parent.width
            spacing: 8
            bottomPadding: 8
            onPositioningComplete: if (visible) Qt.callLater(section.revealLocationChoices)

            Repeater {
                model: section.addingSystemLocation ? section.favorites.systemLocations.length : 0
                delegate: FlatButton {
                    required property int index
                    readonly property var location: section.favorites.systemLocations[index]
                    objectName: "favoriteSystemLocation-" + location.key
                    dpr: section.dpr
                    text: location.added ? qsTr("%1（已收藏）").arg(location.name) : location.name
                    glyph: location.glyph
                    enabled: !location.added
                    onClicked: section.favorites.addSystemLocation(location.key)
                }
            }
        }, Loader {
            active: section.addingCommand || section.addingKeys || section.addingAddress
            visible: active
            width: parent.width
            sourceComponent: FavoriteForm {
                dpr: section.dpr
                favorites: section.favorites
                index: -1
                count: section.favorites.items.length
                favorite: ({kind: "command", pressesKeys: section.addingKeys, web: section.addingAddress, name: "",
                            keyword: "", ownName: "", shownPath: ""})
                onFinished: {
                    section.addingAddress = false
                    section.addingCommand = false
                    section.addingKeys = false
                }
            }
        }, Text {
            visible: section.favorites.message.length > 0
            width: parent.width
            bottomPadding: 8
            text: section.favorites.message
            textFormat: Text.PlainText
            color: Theme.subtext
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
        }, Rectangle {
            id: listBox

            width: parent.width
            height: Math.max(favoriteList.implicitHeight, 48)
            radius: Theme.controlRadius
            color: "transparent"
            border.width: 1
            border.color: Theme.cardBorder

            Text {
                visible: section.favorites.items.length === 0 && section.favorites.groups.length === 0
                anchors.centerIn: parent
                width: parent.width - 32
                horizontalAlignment: Text.AlignHCenter
                text: section.linksDroppable ? qsTr("在搜索结果上右键“加入收藏夹”，或点“添加应用”“添加网址”，或把文件、文件夹、浏览器里的链接拖到这里")
                                             : qsTr("在搜索结果上右键“加入收藏夹”，或点“添加应用”“添加网址”，或把文件、文件夹拖到这里")
                color: Theme.faint
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.Wrap
            }

            Column {
                id: favoriteList
                width: parent.width

                Item { // group tabs and selected group actions (hidden until at least one group exists)
                    id: groupBar
                    objectName: "favoriteGroupBar"
                    visible: section.favorites.groups.length > 0
                    width: favoriteList.width
                    height: visible ? groupBarCol.implicitHeight : 0

                    Column {
                        id: groupBarCol
                        width: parent.width

                        Flow {
                            id: groupPillsFlow
                            x: 10
                            width: parent.width - 20
                            topPadding: 8
                            bottomPadding: 8
                            spacing: 6

                            GroupPill {
                                objectName: "favoriteGroupTab-all"
                                label: qsTr("全部")
                                count: section.favorites.items.length
                                active: section.favorites.selectedGroup.length === 0
                                isAll: true
                                onActivated: {
                                    section.editing = -1
                                    section.draft = null
                                    section.favorites.selectedGroup = ""
                                }
                            }
                            Repeater {
                                model: section.favorites.groups

                                delegate: GroupPill {
                                    required property int index
                                    required property var modelData
                                    objectName: "favoriteGroupTab-" + modelData.id
                                    label: modelData.name
                                    count: modelData.count
                                    active: section.favorites.selectedGroup === modelData.id
                                    onActivated: {
                                        section.editing = -1
                                        section.draft = null
                                        section.favorites.selectedGroup = modelData.id
                                    }
                                }
                            }
                            GroupPill {
                                objectName: "favoriteGroupTab-ungrouped"
                                visible: section.favorites.ungroupedCount > 0
                                label: qsTr("未分组")
                                count: section.favorites.ungroupedCount
                                active: section.favorites.selectedGroup === section.favorites.ungroupedKey
                                onActivated: {
                                    section.editing = -1
                                    section.draft = null
                                    section.favorites.selectedGroup = section.favorites.ungroupedKey
                                }
                            }
                        }

                        Item { // selected custom group management bar
                            id: groupManageRow
                            objectName: "favoriteGroupManageRow"
                            visible: section.selectedGroupObj !== null
                            width: parent.width
                            height: visible ? Math.max(36, renameCol.implicitHeight + 12) : 0

                            Rectangle {
                                anchors.top: parent.top
                                x: 12
                                width: parent.width - 24
                                height: Theme.edge(section.dpr)
                                color: Theme.divider
                            }

                            Column {
                                id: renameCol
                                x: 12
                                anchors.verticalCenter: parent.verticalCenter
                                width: section.renamingGroup ? parent.width - 24 : Math.max(0, parent.width - groupActionButtons.width - 28)
                                spacing: 4

                                Text {
                                    visible: !section.renamingGroup
                                    width: parent.width
                                    text: section.selectedGroupObj
                                          ? qsTr("添加或拖入的收藏将自动归入“%1”").arg(section.selectedGroupObj.name)
                                          : ""
                                    textFormat: Text.PlainText
                                    color: Theme.subtext
                                    font.pixelSize: Theme.fontCaption
                                    elide: Text.ElideRight
                                }
                                Row {
                                    visible: section.renamingGroup
                                    spacing: 6

                                    InputBox {
                                        id: renameGroupInput
                                        objectName: "favoriteRenameGroupInput"
                                        dpr: section.dpr
                                        width: Math.min(240, Math.max(120, renameCol.width - saveRenameBtn.width - cancelRenameBtn.width - 12))
                                        placeholder: qsTr("分组名称")
                                        onTextChanged: section.renameGroupError = ""
                                        onAccepted: saveRenameBtn.clicked()
                                        Keys.onEscapePressed: (event) => {
                                            section.renamingGroup = false
                                            section.renameGroupError = ""
                                            event.accepted = true
                                        }
                                    }
                                    FlatButton {
                                        id: saveRenameBtn
                                        objectName: "favoriteRenameGroupConfirm"
                                        dpr: section.dpr
                                        highlighted: true
                                        text: qsTr("保存")
                                        onClicked: {
                                            if (!section.selectedGroupObj)
                                                return
                                            const err = section.favorites.renameGroup(section.selectedGroupObj.id, renameGroupInput.text)
                                            if (err.length > 0) {
                                                section.renameGroupError = err
                                            } else {
                                                section.renameGroupError = ""
                                                section.renamingGroup = false
                                            }
                                        }
                                    }
                                    FlatButton {
                                        id: cancelRenameBtn
                                        dpr: section.dpr
                                        flat: true
                                        text: qsTr("取消")
                                        onClicked: {
                                            section.renamingGroup = false
                                            section.renameGroupError = ""
                                        }
                                    }
                                }
                                Text {
                                    visible: section.renamingGroup && section.renameGroupError.length > 0
                                    width: parent.width
                                    text: section.renameGroupError
                                    textFormat: Text.PlainText
                                    color: Theme.danger
                                    font.pixelSize: Theme.fontCaption
                                    wrapMode: Text.Wrap
                                }
                            }

                            Row {
                                id: groupActionButtons
                                visible: !section.renamingGroup
                                anchors.right: parent.right
                                anchors.rightMargin: 6
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 2

                                FlatButton {
                                    id: moveLeftBtn
                                    objectName: "favoriteGroupMoveLeft"
                                    dpr: section.dpr
                                    implicitHeight: 28
                                    flat: true
                                    glyph: "ph:arrow-left"
                                    enabled: section.selectedGroupIndex > 0
                                    Accessible.name: qsTr("前移分组")
                                    onClicked: section.favorites.moveGroup(section.selectedGroupIndex, section.selectedGroupIndex - 1)
                                    HoverHandler { id: leftHover }
                                    HoverTip { target: leftHover.hovered ? moveLeftBtn : null; dpr: section.dpr; text: qsTr("前移分组") }
                                }
                                FlatButton {
                                    id: moveRightBtn
                                    objectName: "favoriteGroupMoveRight"
                                    dpr: section.dpr
                                    implicitHeight: 28
                                    flat: true
                                    glyph: "ph:arrow-right"
                                    enabled: section.selectedGroupIndex >= 0 && section.selectedGroupIndex < section.favorites.groups.length - 1
                                    Accessible.name: qsTr("后移分组")
                                    onClicked: section.favorites.moveGroup(section.selectedGroupIndex, section.selectedGroupIndex + 1)
                                    HoverHandler { id: rightHover }
                                    HoverTip { target: rightHover.hovered ? moveRightBtn : null; dpr: section.dpr; text: qsTr("后移分组") }
                                }
                                FlatButton {
                                    objectName: "favoriteGroupRename"
                                    dpr: section.dpr
                                    implicitHeight: 28
                                    flat: true
                                    glyph: "ph:pencil-simple"
                                    text: qsTr("重命名")
                                    onClicked: {
                                        if (!section.selectedGroupObj)
                                            return
                                        section.renameGroupError = ""
                                        section.renamingGroup = true
                                        renameGroupInput.text = section.selectedGroupObj.name
                                        Qt.callLater(() => renameGroupInput.takeFocus())
                                    }
                                }
                                FlatButton {
                                    id: deleteGroupBtn
                                    objectName: "favoriteGroupDelete"
                                    dpr: section.dpr
                                    implicitHeight: 28
                                    flat: true
                                    glyph: "ph:trash"
                                    text: qsTr("删除分组")
                                    onClicked: {
                                        if (section.selectedGroupObj)
                                            section.favorites.removeGroup(section.selectedGroupObj.id)
                                    }
                                    HoverHandler { id: delGroupHover }
                                    HoverTip {
                                        target: delGroupHover.hovered ? deleteGroupBtn : null
                                        dpr: section.dpr
                                        maxWidth: 280
                                        text: qsTr("仅删除这个分组，里面的收藏会保留在未分组中")
                                    }
                                }
                            }
                        }

                        Rectangle {
                            x: 12
                            width: parent.width - 24
                            height: Theme.edge(section.dpr)
                            color: Theme.divider
                        }
                    }
                }

                Item { // the column headers, and 恢复默认 while an order from before is kept
                    id: sortHeader
                    visible: section.favorites.visibleItems.length > 1 || (section.favorites.visibleItems.length > 0 && section.favorites.canRestoreOrder)
                    width: favoriteList.width
                    height: visible ? 36 : 0

                    Row {
                        // The first header's words over the names (grip 4 + 24, icon 4 + 24, 10).
                        x: 66 - 10
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 2

                        SortColumn { key: "name"; label: qsTr("名称") }
                        SortColumn { key: "modified"; label: qsTr("修改日期") }
                        SortColumn { key: "type"; label: qsTr("类型") }
                        SortColumn { key: "size"; label: qsTr("大小") }
                    }
                    FlatButton {
                        id: restoreButton
                        objectName: "restoreOrderButton"
                        visible: section.favorites.canRestoreOrder
                        anchors.right: parent.right
                        anchors.rightMargin: 6
                        anchors.verticalCenter: parent.verticalCenter
                        dpr: section.dpr
                        implicitHeight: 28
                        flat: true
                        glyph: "\uE777" // arrow-counter-clockwise
                        text: qsTr("恢复默认")
                        onClicked: section.favorites.restoreOrder()

                        HoverHandler { id: restoreHover }
                    }
                    HoverTip {
                        target: restoreHover.hovered ? restoreButton : null
                        dpr: section.dpr
                        maxWidth: 320
                        text: qsTr("回到第一次点列头排序之前的顺序，之后新加的收藏排在后面")
                    }
                    Rectangle {
                        anchors.bottom: parent.bottom
                        x: 12
                        width: parent.width - 24
                        height: Theme.edge(section.dpr)
                        color: Theme.divider
                    }
                }

                Item {
                    visible: section.favorites.visibleItems.length === 0 && section.favorites.groups.length > 0
                    width: favoriteList.width
                    height: visible ? Math.max(56, emptyGroupHint.implicitHeight + 24) : 0

                    Text {
                        id: emptyGroupHint
                        anchors.centerIn: parent
                        width: parent.width - 32
                        horizontalAlignment: Text.AlignHCenter
                        text: section.selectedGroupObj
                              ? qsTr("“%1”分组里还没有收藏。点上方按钮添加或拖入文件会自动归入此分组，也可在“全部”中编辑已有收藏并选择分组").arg(section.selectedGroupObj.name)
                              : section.linksDroppable ? qsTr("在搜索结果上右键“加入收藏夹”，或点“添加应用”“添加网址”，或把文件、文件夹、浏览器里的链接拖到这里")
                                                        : qsTr("在搜索结果上右键“加入收藏夹”，或点“添加应用”“添加网址”，或把文件、文件夹拖到这里")
                        color: Theme.faint
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                    }
                }

                Repeater {
                    model: section.favorites.visibleItems

                    delegate: Item {
                        id: favRow

                        required property int index
                        required property var modelData
                        readonly property int storeIndex: modelData.storeIndex
                        readonly property bool editing: section.editing === storeIndex
                        readonly property bool dragged: section.dragFrom === index
                        // Making way for the row dragged: a row's height up or down.
                        readonly property real shift: {
                            const from = section.dragFrom
                            const to = section.dragTo
                            if (from < 0 || dragged)
                                return 0
                            if (from < to && index > from && index <= to)
                                return -section.rowHeight
                            if (from > to && index >= to && index < from)
                                return section.rowHeight
                            return 0
                        }
                        property real offset: shift

                        Behavior on offset {
                            enabled: !favRow.dragged
                            NumberAnimation { duration: 120; easing.type: Easing.OutCubic }
                        }

                        width: favoriteList.width
                        height: editing ? favForm.implicitHeight : section.rowHeight
                        z: dragged ? 2 : 0
                        transform: Translate { y: favRow.dragged ? grip.drag.activeTranslation.y : favRow.offset }

                        Rectangle { // lifted while dragged; no tint under the pointer: the row is no button
                            visible: favRow.dragged
                            anchors.fill: parent
                            anchors.margins: 1
                            radius: Theme.smallControlRadius
                            color: Theme.card
                            border.width: 1
                            border.color: Theme.cardBorder
                        }
                        Rectangle {
                            visible: favRow.index > 0 && !favRow.dragged
                            x: 12
                            width: parent.width - 24
                            height: Theme.edge(section.dpr)
                            color: Theme.divider
                        }

                        Item { // the grip: dragged into another place
                            id: grip

                            readonly property alias drag: dragger

                            visible: !favRow.editing
                            x: 4
                            width: 24
                            height: parent.height

                            Glyph {
                                anchors.centerIn: parent
                                glyph: "\uE76F" // GripperBarHorizontal
                                size: 16
                                color: gripHover.hovered || dragger.active ? Theme.text : Theme.faint
                            }
                            HoverHandler {
                                id: gripHover
                                cursorShape: dragger.active ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                            }
                            DragHandler {
                                id: dragger
                                target: null
                                xAxis.enabled: false
                                enabled: section.editing < 0 && section.favorites.visibleItems.length > 1
                                onActiveChanged: {
                                    if (active) {
                                        section.dragFrom = favRow.index
                                        section.dragTo = favRow.index
                                        return
                                    }
                                    const from = section.dragFrom
                                    const to = section.dragTo
                                    section.dragFrom = -1
                                    section.dragTo = -1
                                    const vis = section.favorites.visibleItems
                                    if (from >= 0 && to >= 0 && to !== from && from < vis.length && to < vis.length)
                                        section.favorites.move(vis[from].storeIndex, vis[to].storeIndex)
                                }
                                onActiveTranslationChanged: {
                                    if (!active)
                                        return
                                    const steps = Math.round(activeTranslation.y / section.rowHeight)
                                    section.dragTo = Math.max(0, Math.min(section.favorites.visibleItems.length - 1, favRow.index + steps))
                                }
                            }
                        }

                        Item { // as its row shows it in the launcher
                            id: favIcon
                            visible: !favRow.editing
                            opacity: favRow.modelData.missing ? 0.6 : 1
                            anchors.left: grip.right
                            anchors.leftMargin: 4
                            anchors.verticalCenter: parent.verticalCenter
                            width: 24
                            height: 24

                            Image {
                                readonly property real dpr: section.dpr
                                readonly property int pixels: Math.round(favIcon.width * dpr)

                                // Exactly its device pixels, unsmoothed (as in ResultRow).
                                x: 1 / 64
                                y: 1 / 64
                                width: pixels / dpr
                                height: pixels / dpr
                                sourceSize.width: pixels / dpr
                                sourceSize.height: pixels / dpr
                                smooth: false
                                asynchronous: true
                                source: favRow.modelData.icon
                            }
                        }
                        Item { // the keyword, as keys to press; on the right, so the names line up
                            id: keycap
                            visible: !favRow.editing && favRow.modelData.keyword.length > 0
                            anchors.right: favButtons.left
                            anchors.rightMargin: 10
                            anchors.verticalCenter: parent.verticalCenter
                            width: visible ? Math.max(36, keywordText.implicitWidth + 16) : 0
                            height: 26

                            Hook { // the style's key cap (Theme.keyHint): it only tells
                                id: keycapPart
                                anchors.fill: parent
                                part: keycap.visible ? Theme.keyHint : null
                                dpr: section.dpr
                            }
                            Text {
                                id: keywordText
                                anchors.centerIn: parent
                                anchors.verticalCenterOffset: keycapPart.out("contentOffsetY", 0)
                                text: favRow.modelData.keyword
                                textFormat: Text.PlainText
                                color: keycapPart.out("foreground", Theme.text)
                                font.pixelSize: Theme.fontCaption
                            }
                        }
                        Item { // its own shortcut that works anywhere (#619), as keys too; red when it does not work
                            id: hotkeyCap
                            objectName: "favoriteHotkeyCap"
                            visible: !favRow.editing && (favRow.modelData.hotkey ?? "").length > 0
                            anchors.right: keycap.visible ? keycap.left : favButtons.left
                            anchors.rightMargin: keycap.visible ? 8 : 10
                            anchors.verticalCenter: parent.verticalCenter
                            width: visible ? Math.max(36, hotkeyText.implicitWidth + 16) : 0
                            height: 26

                            Hook {
                                id: hotkeyCapPart
                                anchors.fill: parent
                                part: hotkeyCap.visible ? Theme.keyHint : null
                                dpr: section.dpr
                            }
                            Text {
                                id: hotkeyText
                                anchors.centerIn: parent
                                anchors.verticalCenterOffset: hotkeyCapPart.out("contentOffsetY", 0)
                                text: favRow.modelData.hotkey ?? ""
                                textFormat: Text.PlainText
                                color: (favRow.modelData.hotkeyError ?? "").length > 0 ? Theme.danger : hotkeyCapPart.out("foreground", Theme.text)
                                font.pixelSize: Theme.fontCaption
                            }
                        }
                        Tag { // shown in 全部 when the favorite belongs to a group
                            id: groupTag
                            readonly property Item before: hotkeyCap.visible ? hotkeyCap : keycap.visible ? keycap : null
                            visible: !favRow.editing && section.favorites.selectedGroup.length === 0 && favRow.modelData.groupName.length > 0
                            anchors.right: before ? before.left : favButtons.left
                            anchors.rightMargin: before ? 8 : 10
                            anchors.verticalCenter: parent.verticalCenter
                            text: favRow.modelData.groupName
                            dpr: section.dpr
                        }
                        Column {
                            visible: !favRow.editing
                            opacity: favRow.modelData.missing ? 0.6 : 1
                            anchors.left: favIcon.right
                            anchors.leftMargin: 10
                            anchors.right: groupTag.visible ? groupTag.left : hotkeyCap.visible ? hotkeyCap.left
                                           : keycap.visible ? keycap.left : favButtons.left
                            anchors.rightMargin: groupTag.visible || hotkeyCap.visible || keycap.visible ? 12 : 8
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 2

                            Text {
                                width: parent.width
                                text: favRow.modelData.name
                                textFormat: Text.PlainText
                                color: Theme.text
                                font.pixelSize: Theme.fontBody
                                elide: Text.ElideRight
                            }
                            Item {
                                // Sorted by date or size: that too, before where it is; whole,
                                // the path shortened in its middle as ever.
                                readonly property string fact: favRow.modelData.missing ? ""
                                    : section.favorites.sort === "modified" ? favRow.modelData.modifiedText
                                    : section.favorites.sort === "size" ? favRow.modelData.sizeText : ""

                                width: parent.width
                                height: pathText.implicitHeight

                                Text {
                                    id: factText
                                    visible: parent.fact.length > 0
                                    text: parent.fact + " · "
                                    textFormat: Text.PlainText
                                    color: Theme.subtext
                                    font.pixelSize: Theme.fontCaption
                                }
                                Text {
                                    id: pathText
                                    x: factText.visible ? factText.implicitWidth : 0
                                    width: parent.width - x
                                    text: favRow.modelData.missing ? qsTr("已不存在 · %1").arg(favRow.modelData.shownPath)
                                                                   : favRow.modelData.shownPath
                                    textFormat: Text.PlainText
                                    color: favRow.modelData.missing ? Theme.danger : Theme.subtext
                                    font.pixelSize: Theme.fontCaption
                                    elide: Text.ElideMiddle
                                }
                            }
                        }
                        Row {
                            id: favButtons
                            visible: !favRow.editing
                            anchors.right: parent.right
                            anchors.rightMargin: 6
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 2

                            FlatButton {
                                dpr: section.dpr
                                visible: favRow.modelData.missing && favRow.modelData.repickable
                                implicitHeight: 32
                                flat: true
                                text: qsTr("重新选择")
                                onClicked: section.favorites.repick(favRow.storeIndex)
                            }
                            FlatButton {
                                id: openButton
                                dpr: section.dpr
                                // Keys pressed here would go to this window, a plugin's 截图翻译 be done over it.
                                visible: !favRow.modelData.missing && !favRow.modelData.pressesKeys && favRow.modelData.kind !== "plugin"
                                implicitHeight: 32
                                flat: true
                                text: section.compactRows ? "" : qsTr("打开")
                                glyph: section.compactRows ? "ph:arrow-square-out" : ""
                                Accessible.role: Accessible.Button
                                Accessible.name: qsTr("打开")
                                onClicked: section.favorites.open(favRow.storeIndex)
                                HoverTip { target: section.compactRows && openButton.hovered ? openButton : null; dpr: section.dpr; text: qsTr("打开") }
                            }
                            FlatButton {
                                id: editButton
                                dpr: section.dpr
                                implicitHeight: 32
                                flat: true
                                text: section.compactRows ? "" : qsTr("编辑")
                                glyph: section.compactRows ? "\uE70F" : "" // pencil
                                Accessible.role: Accessible.Button
                                Accessible.name: qsTr("编辑")
                                HoverTip { target: section.compactRows && editButton.hovered ? editButton : null; dpr: section.dpr; text: qsTr("编辑") }
                                onClicked: {
                                    section.addingApps = false
                                    section.addingAddress = false
                                    section.addingCommand = false
                                    section.addingKeys = false
                                    section.addingSystemLocation = false
                                    section.addingGroup = false
                                    section.draft = null
                                    section.editing = favRow.storeIndex
                                }
                            }
                            FlatButton {
                                id: removeButton
                                dpr: section.dpr
                                implicitHeight: 32
                                flat: true
                                text: section.compactRows ? "" : qsTr("移除")
                                glyph: section.compactRows ? "\uE711" : "" // a cross: off the list, the file stays
                                Accessible.role: Accessible.Button
                                Accessible.name: qsTr("移除")
                                HoverTip { target: section.compactRows && removeButton.hovered ? removeButton : null; dpr: section.dpr; text: qsTr("移除") }
                                onClicked: {
                                    const removed = favRow.storeIndex
                                    if (section.editing === removed)
                                        section.editing = -1
                                    else if (section.editing > removed)
                                        section.editing -= 1 // the one being changed moves up
                                    section.favorites.remove(removed)
                                }
                            }
                        }

                        Loader {
                            id: favForm
                            active: favRow.editing
                            width: parent.width
                            sourceComponent: FavoriteForm {
                                dpr: section.dpr
                                favorites: section.favorites
                                index: favRow.storeIndex
                                count: section.favorites.items.length
                                prevTarget: favRow.index > 0 ? section.favorites.visibleItems[favRow.index - 1].storeIndex : -1
                                nextTarget: favRow.index + 1 < section.favorites.visibleItems.length ? section.favorites.visibleItems[favRow.index + 1].storeIndex : -1
                                favorite: favRow.modelData
                                dropPie: section.editor.dropPie
                                draft: section.draft && section.draft.path === favRow.modelData.path ? section.draft : null
                                onFinished: {
                                    section.draft = null
                                    section.editing = -1
                                }
                                onEdited: (name, keyword, commandLine, directory, icon, silent, administrator, searchFiles, fileMenu, keys, groupId) => section.draft = {
                                    path: favRow.modelData.path, name: name, keyword: keyword,
                                    commandLine: commandLine, directory: directory, icon: icon,
                                    silent: silent, administrator: administrator, searchFiles: searchFiles, fileMenu: fileMenu,
                                    keys: keys, groupId: groupId
                                }
                                onMoveRequested: (to) => {
                                    const from = favRow.storeIndex
                                    if (section.favorites.move(from, to))
                                        section.editing = to // the draft goes with it: it is by path
                                }
                            }
                        }
                    }
                }
            }
        }]
    }

    function revealLocationChoices() {
        if (locationChoices.visible) {
            locationChoices.parent.forceLayout()
            revealChoices(locationChoices)
        }
    }

    function revealAppPicker() {
        if (appPickerLoader.visible) {
            appPickerLoader.parent.forceLayout()
            revealChoices(appPickerLoader)
        }
    }
}
