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
// (FavoriteForm). Added with the buttons, by dropping files or folders on
// the page (SettingsWindow's FileDropTarget), or from the launcher's rows.
SettingsSection {
    id: section
    objectName: "favoritesSection"

    required property FavoritesSettings favorites
    required property SettingsEditor editor
    signal revealChoices(Item choices)
    readonly property alias dropPieRow: dropPieRow
    property int editing: -1 // the row whose form is open; -1: none
    // What was typed in the open form and not saved, {path, name, keyword}:
    // kept while the form is made again (moved, the list redone).
    property var draft: null
    property bool addingApps: false
    property bool addingCommand: false
    property bool addingKeys: false // a shortcut: keys pressed by its keyword
    property bool addingSystemLocation: false
    // A shortcut's keys being recorded (FavoriteForm): the settings window
    // takes the keyboard's keys, Win+… too (SettingsEditor.recordingHotkey).
    readonly property bool recordingKeys: Window.activeFocusItem?.objectName === "favoriteKeysRecorder"
    // While a row is dragged by its grip: from where, to where it would go.
    property int dragFrom: -1
    property int dragTo: -1
    readonly property int rowHeight: 58

    // The page opened for a favorite (a row's 编辑收藏 in the launcher): its form open.
    function edit(path) {
        draft = null
        addingApps = false
        addingCommand = false
        addingKeys = false
        addingSystemLocation = false
        editing = favorites.indexOf(path)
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

    note: qsTr("什么都不输入时，收藏排在最前（可切换为图标平铺）；只输入关键词再按 Enter 就打开。支持应用、文件、文件夹、命令和系统位置，也可以把文件或文件夹拖到这里。")

    onVisibleChanged: if (!visible) {
        editing = -1
        addingApps = false
        addingCommand = false
        addingKeys = false
        addingSystemLocation = false
        draft = null
        favorites.clearMessage()
    }

    // The drop pie (DropPie): the key under Esc, with files held or dragged,
    // brings up the folders here round the pointer, eight to a page.
    SettingRow {
        id: dropPieRow

        readonly property string how: qsTr("在文件上按住左键（不用拖动），再按数字 1 左边那个键（一般是 `，中文输入法下是 ·）。朝文件夹的方向拖，松开就放进去：同一个盘里移动，到别的盘复制，按住 Ctrl 复制、按住 Shift 移动。拖到“收藏”上，就把它们加进收藏（都已收藏时是取消收藏）")

        title: qsTr("拖文件时按 ` 键，弹出收藏圆盘")
        keywords: qsTr("拖放;拖动;拖拽;圆盘;按键;移动;复制;收藏;drag;drop;pie;key;favorite").split(";")
        description: section.editor.dropPie && DropPieText.folderCount > DropPieText.pageSize
                     ? qsTr("%1。文件夹收藏每 8 个一页（现有 %2 个）：按 Tab 翻到下一页，Shift+Tab 翻回上一页").arg(how).arg(DropPieText.folderCount)
                   : how

        ToggleSwitch {
            checked: section.editor.dropPie
            onToggled: (on) => section.editor.dropPie = on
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
            if (section.editor.folderMenuFavoriteCommands) kinds.push(qsTr("命令和插件功能"))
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
                        ? qsTr("不输入时以图标平铺显示（最多 %1 行）· 选中收藏文件夹按 Tab %2")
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
        keywords: qsTr("收藏;常用;书签;固定;关键词;自定义命令;命令;参数;命令图标;自定义图标;快捷键;组合键;按键;command;favorites;bookmark;pin;icon;shortcut;keys").split(";")
        values: {
            const words = []
            for (const f of section.favorites.items)
                words.push(f.name, f.keyword, f.shownPath)
            return words
        }
        description: section.favorites.items.length > 0
                     ? qsTr("%n 项，拖动把手或点列头排序", "", section.favorites.items.length)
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
                    section.addingCommand = false
                    section.addingKeys = false
                    section.addingSystemLocation = false
                    section.addingApps = !section.addingApps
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
                    section.addingKeys = false
                    section.addingSystemLocation = false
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
                    section.addingCommand = false
                    section.addingSystemLocation = false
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
                    section.addingCommand = false
                    section.addingKeys = false
                    section.addingSystemLocation = !section.addingSystemLocation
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
            active: section.addingCommand || section.addingKeys
            visible: active
            width: parent.width
            sourceComponent: FavoriteForm {
                dpr: section.dpr
                favorites: section.favorites
                index: -1
                count: section.favorites.items.length
                favorite: ({kind: "command", pressesKeys: section.addingKeys, name: "", keyword: "", ownName: "", shownPath: ""})
                onFinished: {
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
                visible: section.favorites.items.length === 0
                anchors.centerIn: parent
                width: parent.width - 32
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("在搜索结果上右键“加入收藏夹”，或点“添加应用”“添加文件夹”，或把文件、文件夹拖到这里")
                color: Theme.faint
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.Wrap
            }

            Column {
                id: favoriteList
                width: parent.width

                Item { // the column headers, and 恢复默认 while an order from before is kept
                    id: sortHeader
                    visible: section.favorites.items.length > 1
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

                Repeater {
                    model: section.favorites.items

                    delegate: Item {
                        id: favRow

                        required property int index
                        required property var modelData
                        readonly property bool editing: section.editing === index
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
                                enabled: section.editing < 0 && section.favorites.items.length > 1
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
                                    if (from >= 0 && to >= 0 && to !== from)
                                        section.favorites.move(from, to)
                                }
                                onActiveTranslationChanged: {
                                    if (!active)
                                        return
                                    const steps = Math.round(activeTranslation.y / section.rowHeight)
                                    section.dragTo = Math.max(0, Math.min(section.favorites.items.length - 1, favRow.index + steps))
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
                        Column {
                            visible: !favRow.editing
                            opacity: favRow.modelData.missing ? 0.6 : 1
                            anchors.left: favIcon.right
                            anchors.leftMargin: 10
                            anchors.right: keycap.visible ? keycap.left : favButtons.left
                            anchors.rightMargin: keycap.visible ? 12 : 8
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
                                onClicked: section.favorites.repick(favRow.index)
                            }
                            FlatButton {
                                dpr: section.dpr
                                // Keys pressed here would go to this window, a plugin's 截图翻译 be done over it.
                                visible: !favRow.modelData.missing && !favRow.modelData.pressesKeys && favRow.modelData.kind !== "plugin"
                                implicitHeight: 32
                                flat: true
                                text: qsTr("打开")
                                onClicked: section.favorites.open(favRow.index)
                            }
                            FlatButton {
                                dpr: section.dpr
                                implicitHeight: 32
                                flat: true
                                text: qsTr("编辑")
                                onClicked: {
                                    section.addingApps = false
                                    section.addingCommand = false
                                    section.addingKeys = false
                                    section.addingSystemLocation = false
                                    section.draft = null
                                    section.editing = favRow.index
                                }
                            }
                            FlatButton {
                                dpr: section.dpr
                                implicitHeight: 32
                                flat: true
                                text: qsTr("移除")
                                onClicked: {
                                    const removed = favRow.index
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
                                index: favRow.index
                                favorite: favRow.modelData
                                count: section.favorites.items.length
                                dropPie: section.editor.dropPie
                                draft: section.draft && section.draft.path === favRow.modelData.path ? section.draft : null
                                onFinished: {
                                    section.draft = null
                                    section.editing = -1
                                }
                                onEdited: (name, keyword, commandLine, directory, icon, silent, administrator, searchFiles, fileMenu, keys) => section.draft = {
                                    path: favRow.modelData.path, name: name, keyword: keyword,
                                    commandLine: commandLine, directory: directory, icon: icon,
                                    silent: silent, administrator: administrator, searchFiles: searchFiles, fileMenu: fileMenu,
                                    keys: keys
                                }
                                onMoveRequested: (to) => {
                                    const from = favRow.index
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
