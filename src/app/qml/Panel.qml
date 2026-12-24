pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQml.Models
import WinShun

// The launcher grown into the search panel (Launcher.panel; the forum's
// #209, as Listary has it): the search box on top with the button that
// collapses it again at the right, filters down the left (范围, 类型, 修改
// 时间, 大小, 位置: the engine applies them, see NameSearchOptions::filter),
// and the rows in columns on the right (名称, 路径, 大小, 修改时间), each
// header sorting the whole list. The same window, query, scope and rows as
// the box: Main.qml hands the keys and the rows' events over as it does
// for its own list (`view` here is that list while the panel shows).
Item {
    id: panel

    required property Launcher launcher
    required property WindowFrame frame
    required property Placement placement
    property NameTip nameTip: null // the window's, for a name or folder cut short (Main.qml)
    readonly property var view: launcher.gallery ? gallery : list
    // The pointer is on the rows: the list stays as it is under it (Launcher.pointerOnRows).
    readonly property bool pointerOnRows: launcher.gallery ? gallery.pointerOnRows : listHover.hovered
    readonly property alias searchBar: bar
    readonly property int rowHeight: launcher.gallery ? gallery.cellHeight : narrowList ? Math.max(Theme.panelRowHeight + 12, 46) : Theme.panelRowHeight
    readonly property int gridColumns: launcher.gallery ? gallery.columns : 1
    // The rows are the last query's while a slow search has found nothing yet (Main.qml's dimRows).
    property bool dimmed: false
    property bool showTypeKeywords: false

    // The filters: a list down the left, or a strip over the rows (the key beside 筛选 moves them).
    readonly property bool filtersOnTop: launcher.panelFiltersOnTop
    // The kinds of file as the strip under the box has them (TypeStrip.fileChips: 不限, 文件夹,
    // then the user's kinds, each with its icon); a host without the strip gets them plain.
    property var fileChips: []
    readonly property var typeChips: {
        if (fileChips.length > 0)
            return fileChips
        const list = [{ type: -1, name: qsTr("不限") }]
        const types = launcher.fileTypes
        for (let i = 0; i < types.length; ++i)
            list.push({ type: i, name: types[i].name, keyword: types[i].keyword })
        list.splice(1 + Math.min(launcher.folderChipAt, types.length), 0, { type: -2, name: qsTr("文件夹"), keyword: launcher.folderKeyword })
        return list
    }
    function typeActive(type) {
        if (launcher.scope === Launcher.Content) // the words in those kinds only (GitHub #447)
            return type === -1 ? launcher.contentFileTypes.length === 0 : launcher.contentFileTypes.includes(type)
        if (type === -1)
            return launcher.scope === Launcher.All || (launcher.scope !== Launcher.Folders && launcher.fileType < 0)
        if (type === -2)
            return launcher.scope === Launcher.Folders
        return launcher.scope === Launcher.Files && launcher.selectedFileTypes.includes(type)
    }
    // A kind clicked: that one alone; with Ctrl, one more or one less (Launcher.pickFileType).
    function chooseType(type, add) {
        launcher.pickFileType(type, add === true) // -1 不限, -2 Launcher.kFoldersChip: as chooseFileType
    }
    readonly property var dateLabels: [qsTr("不限"), qsTr("今天"), qsTr("最近 7 天"), qsTr("最近 30 天"), qsTr("今年"), qsTr("自定义")]
    readonly property var sizeLabels: [qsTr("不限"), qsTr("小于 1 MB"), qsTr("1 MB – 100 MB"), qsTr("100 MB – 1 GB"), qsTr("大于 1 GB"), qsTr("自定义")]
    // The folder the rows are kept to, by its favorite's name or its own; empty: anywhere.
    readonly property string folderLabel: {
        const folder = launcher.folderFilter
        if (folder.length === 0)
            return ""
        const favorite = launcher.favoriteFolders.find(f => f.path.toLowerCase() === folder.toLowerCase())
        if (favorite)
            return favorite.name
        const separator = c => c === 47 || c === 92 // a slash either way
        let end = folder.length
        while (end > 0 && separator(folder.charCodeAt(end - 1)))
            --end
        let start = end
        while (start > 0 && !separator(folder.charCodeAt(start - 1)))
            --start
        return start < end ? folder.substring(start, end) : folder
    }
    // The filter the mouse rests on, for the one tooltip they share.
    property Item tipItem: null
    function offerTip(item, wanted) {
        if (wanted)
            tipItem = item
        else if (tipItem === item)
            tipItem = null
    }
    // 自定义 was picked from a menu: the keyboard to its first box.
    signal customBoundsRequested(string kind)
    // 名称 (GitHub #457): its three boxes show once asked for, and for as long as one says something.
    property bool nameBoxesOpen: false
    readonly property bool nameBoxesShown: nameBoxesOpen || launcher.nameFilterSet
    readonly property string nameFilterTip: qsTr("按名字的开头、结尾筛选，或者去掉名字里带某些字的；不用记搜索语法")
    // How many of the three say something: the row's value (the boxes under it say what).
    readonly property int nameCount: launcher.nameFilterSet
        ? [launcher.nameStarts, launcher.nameEnds, launcher.nameLacks].filter(text => text.replace(/[!"]/g, "").trim().length > 0).length : 0
    function toggleNameBoxes() {
        if (nameBoxesShown && !launcher.nameFilterSet) {
            nameBoxesOpen = false
            return
        }
        nameBoxesOpen = true
        customBoundsRequested("name")
    }
    readonly property int pickFolderAction: -2
    // A filter's choices (时间, 大小, 位置), in the menu the columns use.
    // What the + of the quick filters is for (the example as an argument: lupdate loses "\\" in a QML string).
    readonly property string quickFilterTip: qsTr("把常用的搜索条件存起来，点一下就套用，例如 %1 排除回收站").arg("!$RECYCLE.BIN\\")

    // A quick filter's query, and the keyword that names it in the search box, when it has one.
    function quickFilterRowTip(filter) {
        return filter.keyword.length > 0 ? filter.query + "    :" + filter.keyword : filter.query
    }

    function openFilterMenu(kind, globalPos) {
        if (columnMenuOpen) {
            closeColumns()
            return
        }
        let entries = []
        if (kind === "date") {
            entries = dateLabels.map((text, i) => ({ text: text, checked: launcher.dateChoice === i, action: i }))
        } else if (kind === "size") {
            entries = sizeLabels.map((text, i) => ({ text: text, checked: launcher.sizeChoice === i, action: i }))
        } else {
            const current = launcher.folderFilter.toLowerCase()
            const favorites = launcher.favoriteFolders
            entries.push({ text: qsTr("不限"), checked: current.length === 0, action: 0 })
            for (let i = 0; i < favorites.length; ++i)
                entries.push({ text: favorites[i].name, checked: favorites[i].path.toLowerCase() === current, action: i + 1 })
            if (current.length > 0 && !favorites.some(f => f.path.toLowerCase() === current))
                entries.push({ text: launcher.folderFilter, checked: true, action: pickFolderAction })
            entries.push({ separator: true })
            entries.push({ text: qsTr("选择文件夹…"), action: pickFolderAction })
        }
        columnLoader.active = true
        columnMenu.popup(-1, kind, entries, globalPos, false)
    }
    function filterChosen(kind, action) {
        if (kind === "date") {
            launcher.setDateChoice(action)
            if (action === 5)
                customBoundsRequested(kind)
        } else if (kind === "size") {
            launcher.setSizeChoice(action)
            if (action === 5)
                customBoundsRequested(kind)
        } else if (action === pickFolderAction) {
            launcher.pickFolderFilter()
        } else {
            launcher.setFolderFilter(action === 0 ? "" : launcher.favoriteFolders[action - 1].path)
        }
    }
    // The window's device pixel ratio, read once there and passed down to
    // every row (GitHub #111).
    property real dpr: Screen.devicePixelRatio

    signal keyPressed(var event)
    signal editingRequested()
    signal rowClicked(int index, int modifiers)
    signal rowDoubleClicked(int index, int modifiers)
    signal rowMenuRequested(int index, point globalPos, int modifiers)
    signal rowDragRequested(int index)
    signal rowPreviewRequested(int index)
    signal rowHoverMoved(int index, point globalPos)

    readonly property bool contentMode: launcher.scope === Launcher.Content
    readonly property bool detailsVisible: contentMode && launcher.contentPane.opened
    readonly property bool paneVisible: detailsVisible || launcher.panelPreviewOpen
    readonly property int normalSidebarWidth: launcher.panelSidebarVisible && !filtersOnTop ? 176 : 0
    readonly property bool compactDetails: width - normalSidebarWidth < 720
    readonly property bool focusDetails: detailsVisible && !launcher.panelPreviewOpen && !compactDetails && launcher.contentPane.focused
    readonly property bool bottomDetails: detailsVisible && !launcher.panelPreviewOpen && !compactDetails && !focusDetails && launcher.contentPane.layout === "bottom"
    readonly property bool sideDetails: paneVisible && !compactDetails && !focusDetails && !bottomDetails
    readonly property int sidebarWidth: focusDetails ? 0 : normalSidebarWidth
    property real draggedPaneWidth: 0
    readonly property real paneWidth: compactDetails || focusDetails ? width
        : Math.min(Math.max(320, draggedPaneWidth > 0 ? draggedPaneWidth : launcher.contentPane.preferredWidth),
                   Math.max(320, width - sidebarWidth - 180))
    property real draggedPaneHeight: 0
    readonly property real verticalBudget: Math.max(300, footer.y - (filterTop.y + filterTop.height))
    readonly property real paneHeight: Math.min(
        Math.max(180, draggedPaneHeight > 0 ? draggedPaneHeight : launcher.contentPane.preferredHeight),
        Math.max(180, verticalBudget - 120))
    readonly property bool narrowList: contentMode && sideDetails && !launcher.gallery && list.width > 0 && list.width < 280
    function stepResult(delta) {
        const count = launcher.results.count
        if (count <= 0)
            return
        const current = view.currentIndex >= 0 ? view.currentIndex : 0
        const next = Math.max(0, Math.min(count - 1, current + delta))
        if (next !== view.currentIndex) {
            view.currentIndex = next
            view.reveal(next)
            launcher.chooseRow(next)
        }
    }
    function handleContentKey(event) {
        const digit = SearchKeys.shiftDigit(event)
        if (contentMode && digit > 0) {
            launcher.contentPane.opened = true
            launcher.contentPane.tab = digit - 1
            event.accepted = true
            return true
        }
        if (focusDetails && event.key === Qt.Key_Escape && (event.modifiers & ~Qt.KeypadModifier) === Qt.NoModifier) {
            launcher.contentPane.focused = false
            event.accepted = true
            return true
        }
        return detailsVisible && details.status === Loader.Ready ? details.item.handleKey(event) : false
    }
    Binding {
        target: panel.launcher.contentPane
        property: "active"
        value: panel.visible && panel.contentMode && !!panel.Window.window && panel.Window.window.visible
    }
    Item {
        id: resultsBoundary
        x: panel.sideDetails ? panel.width - panel.paneWidth - 6 : panel.width
    }
    Item {
        id: resultsBottomBoundary
        y: panel.bottomDetails ? footer.y - panel.paneHeight - 6 : footer.y
    }
    readonly property var columnSpecs: launcher.panelColumns.visibleColumns
    property string resizingColumn: ""
    property real resizingWidth: 0
    readonly property var columnLayout: {
        const layout = {}
        let x = 0
        for (const column of columnSpecs) {
            const width = column.id === resizingColumn ? resizingWidth : column.width
            layout[column.id] = { x: x, width: width }
            x += width
        }
        return layout
    }
    readonly property real columnsWidth: {
        let width = 0
        for (const column of columnSpecs)
            width += columnLayout[column.id] ? columnLayout[column.id].width : column.width
        return width
    }
    function columnX(id) { return columnLayout[id] ? columnLayout[id].x : 0 }
    function columnWidth(id) { return columnLayout[id] ? columnLayout[id].width : 0 }

    // The list has the columns it has in the scope showing: 匹配内容 only in 内容.
    Binding { target: panel.launcher.panelColumns; property: "contentScope"; value: panel.contentMode }

    // The width a column fits its rows at (a double click on its separator): the longest value among
    // the first rows, the heading (`headingWidth`) if that is longer, and the 24 the rows keep clear
    // of both its edges (PanelRow); no wider than the list, so that it is all in sight whatever it
    // was. The same fonts as the rows' (PanelRow).
    TextMetrics { id: bodyFont; font.pixelSize: Theme.uiBody }
    TextMetrics { id: titleFont; font.pixelSize: Theme.uiTitle }
    function fittedWidth(id, headingWidth) {
        const name = id === "name"
        const text = panel.launcher.results.widestText(id, name ? titleFont.font : bodyFont.font)
        const icon = name ? 28 : 0 // the file's icon before its name
        const slack = 4 // the matches' bold, rounding
        const wanted = Math.max(text > 0 ? text + icon + slack : 0, headingWidth) + 24
        return Math.ceil(Math.min(wanted, Math.max(list.width, 120)))
    }

    // The columns menu is the launcher's own ContextMenu (a topmost window of its
    // own): Controls' Menu with Popup.Window opened behind the topmost launcher.
    // Main.qml forwards the keys to it (handleKey) and closes it with the others.
    // Untyped: this file's QtQuick.Controls.Basic import has a ContextMenu of its own, so `as ContextMenu` fails here.
    readonly property var columnMenu: columnLoader.item
    readonly property bool columnMenuOpen: columnMenu !== null && columnMenu.opened
    readonly property int resetColumnsAction: -1 // the other actions are the column's index
    readonly property int resetSortAction: -2

    // A second call while it is open closes it (the opener toggles what it opened).
    // The pane beside the rows, on the screen (menu aim, Main.qml).
    function previewArea(): rect {
        if (!details.visible)
            return Qt.rect(0, 0, 0, 0)
        const at = details.mapToGlobal(0, 0)
        return Qt.rect(at.x, at.y, details.width, details.height)
    }
    function openColumns(globalPos, fromKeyboard) {
        if (columnMenuOpen) {
            closeColumns()
            return
        }
        const columns = launcher.panelColumns.availableColumns
        const entries = columns.map((column, i) => ({
            text: column.title, checked: column.visible, enabled: column.id !== "name", action: i
        }))
        entries.push({ separator: true })
        entries.push({ text: qsTr("恢复默认排序"), enabled: launcher.panelSortCustom, action: resetSortAction })
        entries.push({ text: qsTr("恢复默认列"), action: resetColumnsAction })
        columnLoader.active = true
        columnMenu.popup(-1, "columns", entries, globalPos, fromKeyboard === true)
    }
    function closeColumns() {
        if (columnMenu)
            columnMenu.dismiss()
    }

    Loader {
        id: columnLoader
        active: false
        sourceComponent: ContextMenu {
            id: panelMenu
            objectName: "panelColumnsMenu"
            host: panel.launcher
            // Like Explorer's header menu, one pick closes it.
            onTriggered: (row, action) => {
                if (panelMenu.key !== "columns")
                    panel.filterChosen(panelMenu.key, action)
                else if (action === panel.resetSortAction)
                    panel.launcher.resetPanelSort()
                else if (action === panel.resetColumnsAction)
                    panel.launcher.panelColumns.reset()
                else
                    panel.launcher.panelColumns.toggle(panel.launcher.panelColumns.availableColumns[action].id)
            }
        }
    }

    function onPixel(v) { return Math.round(v * panel.dpr) / panel.dpr }

    // Fades in when expanding an already-visible box into the panel (called
    // from Main.qml's onPanelChanged while the window is visible). Skipped when
    // opening straight into the panel, where Placement::slideIn fades the window.
    function playFadeIn() {
        if (SystemTheme.animations) {
            fadeIn.restart()
        } else {
            fadeIn.stop()
            panel.opacity = 1
        }
    }
    onVisibleChanged: {
        if (!visible) { // also free the menu window until it is needed again
            fadeIn.stop()
            panel.opacity = 1
            closeColumns()
            columnLoader.active = false
        }
    }
    NumberAnimation { id: fadeIn; target: panel; property: "opacity"; from: 0; to: 1; duration: 160; easing.type: Easing.OutCubic }

    Rectangle { // the search row's layer (Theme.layer), round at the window's corners
        width: parent.width
        height: bar.height
        color: Theme.layer
    }

    SearchBar {
        id: bar
        width: parent.width
        dpr: panel.dpr
        launcher: panel.launcher
        placement: panel.placement
        frame: panel.frame
        panelMode: true
        onKeyPressed: (event) => panel.keyPressed(event)
        onEditingRequested: panel.editingRequested()
    }

    Rectangle {
        id: topDivider
        anchors.top: bar.bottom
        width: parent.width
        height: Theme.edge(panel.dpr)
        color: Theme.layerEdge
    }

    // ---- the filters -----------------------------------------------------------------

    component Chip: Item {
        id: chip

        property string text
        property string keyword
        property string tip
        property bool active: false
        property bool multi: false
        property bool isAll: false // 不限: the resting choice, neutral when chosen (chipSurface isAll)
        property string glyph // an icon before the words
        property string iconName
        property bool menu: false // opens its choices: a chevron after the words
        readonly property bool hasIcon: glyph.length > 0 || iconName.length > 0
        readonly property bool tipWanted: chipArea.containsMouse && tip.length > 0
        onTipWantedChanged: panel.offerTip(chip, tipWanted)

        signal clicked(int modifiers) // the keys held (Ctrl: one more kind); none from the keyboard

        // Where the words start: after the lamp's room where the part has one (tactile's 不限), else 10. An icon's container (16) is as far from the chip's left edge as from its top and bottom, the words 6 after it.
        readonly property real lead: chipSurface.out("leadingInset", 0) > 0 ? chipSurface.out("leadingInset", 0) : 10
        readonly property real iconX: chipSurface.out("leadingInset", 0) > 0 ? lead : panel.onPixel((height - 16) / 2)
        readonly property real nameX: hasIcon ? iconX + 16 + 6 : lead
        // As wide as what it says now: in a line of them, room kept for the other word is a gap.
        width: Math.ceil(panel.showTypeKeywords && keyword.length > 0 ? prefixWidth.width : nameWidth.width) + nameX + 10 + (menu ? 16 : 0)
        TextMetrics { id: nameWidth; font: chipLabel.font; text: chip.text }
        TextMetrics { id: prefixWidth; font: chipLabel.font; text: chip.keyword.length > 0 ? ":" + chip.keyword : "" }
        height: Theme.chipHeight + 4
        Accessible.role: multi ? Accessible.CheckBox : Accessible.RadioButton
        Accessible.name: text
        Accessible.checked: active
        activeFocusOnTab: true
        Keys.onSpacePressed: chip.clicked(Qt.NoModifier)
        Keys.onReturnPressed: chip.clicked(Qt.NoModifier)

        Hook { // the style's chip (role "filter"); the words are drawn here
            id: chipSurface
            anchors.fill: parent
            part: Theme.chipSurface
            checked: chip.active
            isAll: chip.isAll
            hovered: chipArea.containsMouse
            pressed: chipArea.pressed
            focused: chip.activeFocus
            corner: Theme.chipRadius
            role: "filter"
            dpr: panel.dpr
        }
        Glyph {
            visible: chip.hasIcon
            x: chip.iconX
            y: panel.onPixel((chip.height - height) / 2 + chipSurface.out("contentOffsetY", 0))
            glyph: chip.glyph
            iconName: chip.iconName
            size: 16
            color: chipLabel.color
        }
        Glyph {
            visible: chip.menu
            x: chip.width - 20
            y: panel.onPixel((chip.height - height) / 2 + chipSurface.out("contentOffsetY", 0))
            iconName: "caret-down"
            size: 12
            color: chipLabel.color
        }
        Text {
            id: chipLabel
            x: chip.nameX
            y: panel.onPixel((chip.height - height) / 2 + chipSurface.out("contentOffsetY", 0))
            text: panel.showTypeKeywords && chip.keyword.length > 0 ? ":" + chip.keyword : chip.text
            color: chipSurface.out("foreground", chip.active && !chip.isAll ? Theme.accentText : chip.active || chipArea.containsMouse ? Theme.text : Theme.subtext)
            font.pixelSize: Theme.uiBody
            font.weight: chipSurface.out("fontWeight", chip.active ? Theme.fontStrong : Font.Normal)
        }
        MouseArea {
            id: chipArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: (mouse) => chip.clicked(mouse.modifiers)
        }
    }

    // A small field for a bound typed by hand (a date, a size in MB). Enter
    // and Esc give the keyboard back to the search field (what it typed
    // is taken on either); Tab goes to the box beside it.
    component BoundBox: InputBox {
        id: bound
        property Item next
        implicitHeight: Theme.chipHeight + 4
        implicitWidth: 110
        tabFocus: false // taken below
        onAccepted: panel.searchBar.focusAtEnd()
        Keys.onEscapePressed: panel.searchBar.focusAtEnd()
        Keys.onTabPressed: if (next) next.takeFocus(); else panel.searchBar.focusAtEnd()
    }

    // One line of the list down the left: a kind of file (its icon, its name), or a filter
    // with what it is set to at the right (时间 · 最近 7 天), which opens its choices.
    component FilterRow: Item {
        id: row

        property string text
        property string glyph
        property string iconName
        property string value
        property string tip
        property bool active: false // chosen: the row's highlight
        property bool marked: false // set to something: the value in the accent colour
        property bool multi: false
        readonly property bool tipWanted: rowArea.containsMouse && tip.length > 0

        signal clicked(int modifiers) // as a Chip's

        width: parent ? parent.width : 176
        height: Theme.labelRowHeight + 6
        Accessible.role: multi ? Accessible.CheckBox : Accessible.Button
        Accessible.name: value.length > 0 ? text + " " + value : text
        Accessible.checkable: multi
        Accessible.checked: active
        onTipWantedChanged: panel.offerTip(row, tipWanted)

        Hook { // chosen as the current row is: the style's row highlight
            id: rowHighlight
            anchors.fill: parent
            anchors.leftMargin: 8
            anchors.rightMargin: 8
            part: Theme.rowHighlight
            selected: row.active
            hovered: rowArea.containsMouse
            role: "panel"
            dpr: panel.dpr
        }
        Glyph {
            id: rowIcon
            x: 8 + rowHighlight.out("contentInset", 12)
            y: panel.onPixel((row.height - height) / 2)
            glyph: row.glyph
            iconName: row.iconName
            size: 18
            color: row.active ? Theme.accent : rowArea.containsMouse ? Theme.text : Theme.subtext
        }
        Text {
            id: rowValue
            visible: row.value.length > 0
            anchors.right: parent.right
            anchors.rightMargin: 18
            y: panel.onPixel((row.height - height) / 2)
            width: Math.min(implicitWidth, 86)
            text: row.value
            textFormat: Text.PlainText
            elide: Text.ElideMiddle
            color: row.marked ? Theme.accent : Theme.faint
            font.pixelSize: Theme.uiBody
        }
        Text {
            x: rowIcon.x + 24
            width: (rowValue.visible ? rowValue.x - 8 : row.width - 18) - x
            y: panel.onPixel((row.height - height) / 2)
            text: row.text
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: row.active || rowArea.containsMouse ? Theme.text : Theme.subtext
            font.pixelSize: Theme.uiBody
            font.weight: row.active ? Theme.fontStrong : Font.Normal
        }
        MouseArea {
            id: rowArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: (mouse) => row.clicked(mouse.modifiers)
        }
    }

    // 清除全部: every filter off, shown while one is on.
    component ClearLink: Text {
        id: clear
        objectName: "panelFilterClear"
        height: Theme.labelRowHeight
        verticalAlignment: Text.AlignVCenter
        visible: panel.launcher.filtersActive
        text: qsTr("清除全部")
        color: Theme.accent
        font.pixelSize: Theme.uiBody
        font.underline: clearArea.containsMouse
        Accessible.role: Accessible.Button
        Accessible.name: text

        MouseArea {
            id: clearArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: panel.launcher.clearFilters()
        }
    }

    // Moves the filters: the list down the left, or the strip over the rows.
    component LayoutKey: FlatButton {
        id: layoutKey
        readonly property string tip: panel.filtersOnTop ? qsTr("筛选放到左侧") : qsTr("筛选放到顶部")
        readonly property bool tipWanted: layoutHover.hovered
        objectName: "panelFilterLayoutKey"
        width: 28
        height: Theme.labelRowHeight
        dpr: panel.dpr
        flat: true
        keyboardActivation: false
        glyph: panel.filtersOnTop ? "ph:sidebar-simple" : "ph:rows"
        Accessible.role: Accessible.Button
        Accessible.name: tip
        onTipWantedChanged: panel.offerTip(layoutKey, tipWanted)
        onClicked: {
            panel.offerTip(layoutKey, false)
            panel.launcher.panelFiltersOnTop = !panel.launcher.panelFiltersOnTop
            panel.searchBar.focusAtEnd()
        }
        HoverHandler { id: layoutHover }
    }

    Item { // the filters over the rows (Launcher.panelFiltersOnTop)
        id: filterTop
        objectName: "panelFilterBar"
        visible: panel.launcher.panelSidebarVisible && panel.filtersOnTop
        anchors.top: topDivider.bottom
        width: parent.width
        height: visible && stripLoader.status === Loader.Ready ? stripLoader.item.implicitHeight + Theme.edge(panel.dpr) : 0

        Loader {
            id: stripLoader
            active: filterTop.visible
            width: parent.width
            sourceComponent: filterStrip
        }
        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: Theme.edge(panel.dpr)
            color: Theme.divider
        }
    }

    Component {
        id: filterStrip

        Item {
            id: strip
            implicitHeight: stripFlow.height + 12

            // In a narrow window the boxes a chip just showed may lie past the
            // line's end: the line moves to show them, once they are laid out.
            property Item revealFirst: null
            property Item revealLast: null
            function reveal() {
                if (!revealLast || !revealLast.visible || revealLast.x <= 0)
                    return
                const most = Math.max(0, stripFlow.width - stripView.width)
                const wanted = revealLast.x + revealLast.width - stripView.width
                if (wanted > stripView.contentX)
                    stripView.contentX = Math.min(most, Math.min(wanted, revealFirst.x))
            }

            // The kinds one click each; 时间, 大小 and 位置 open their choices. One line: what a narrow
            // window has no room for is a wheel turn or a drag away.
            Flickable {
                id: stripView
                x: 12
                y: 6
                width: strip.width - 24 - stripTools.width - 8
                height: stripFlow.height
                contentWidth: stripFlow.width
                contentHeight: height
                clip: contentWidth > width
                boundsBehavior: Flickable.StopAtBounds
                flickableDirection: Flickable.HorizontalFlick

                WheelHandler {
                    onWheel: (event) => {
                        const turned = event.angleDelta.y !== 0 ? event.angleDelta.y : event.angleDelta.x
                        stripView.contentX = Math.max(0, Math.min(stripView.contentWidth - stripView.width, stripView.contentX - turned))
                    }
                }

                Row {
                    id: stripFlow
                    spacing: 6

                    Repeater {
                        model: panel.typeChips

                        delegate: Chip {
                            required property var modelData
                            multi: modelData.type >= 0
                            isAll: modelData.type === -1
                            text: modelData.type === -1 ? qsTr("全部类型") : modelData.name
                            keyword: modelData.keyword || ""
                            glyph: modelData.glyph || ""
                            tip: modelData.tip || ""
                            active: panel.typeActive(modelData.type)
                            onClicked: (modifiers) => panel.chooseType(modelData.type, (modifiers & Qt.ControlModifier) !== 0)
                        }
                    }
                    Item {
                        width: 7
                        height: Theme.chipHeight + 4
                        Rectangle {
                            anchors.centerIn: parent
                            width: Theme.edge(panel.dpr)
                            height: 16
                            color: Theme.divider
                        }
                    }
                    Chip {
                        id: dateChip
                        objectName: "panelFilterDate"
                        iconName: "clock"
                        menu: true
                        text: panel.launcher.dateChoice > 0 ? panel.dateLabels[panel.launcher.dateChoice] : qsTr("修改时间")
                        active: panel.launcher.dateChoice > 0
                        onClicked: panel.openFilterMenu("date", dateChip.mapToGlobal(0, dateChip.height + 2))
                    }
                    BoundBox { // 自定义: from and to, "yyyy-MM-dd"
                        id: dateFrom
                        visible: panel.launcher.dateChoice === 5
                        implicitWidth: 126
                        next: dateTo
                        placeholder: qsTr("起 2026-01-01")
                        text: panel.launcher.dateFrom
                        error: !panel.launcher.readsAsDate(text) // not taken: marked (GitHub #394)
                        onEditingFinished: panel.launcher.setDateRange(text, dateTo.text)
                        Component.onCompleted: panel.frame.addControl(dateFrom)
                    }
                    BoundBox {
                        id: dateTo
                        visible: panel.launcher.dateChoice === 5
                        implicitWidth: 126
                        placeholder: qsTr("止")
                        text: panel.launcher.dateTo
                        error: !panel.launcher.readsAsDate(text) // not taken: marked (GitHub #394)
                        onEditingFinished: panel.launcher.setDateRange(dateFrom.text, text)
                        Component.onCompleted: panel.frame.addControl(dateTo)
                    }
                    Chip {
                        id: sizeChip
                        objectName: "panelFilterSize"
                        iconName: "ruler"
                        menu: true
                        text: panel.launcher.sizeChoice > 0 ? panel.sizeLabels[panel.launcher.sizeChoice] : qsTr("大小")
                        active: panel.launcher.sizeChoice > 0
                        onClicked: panel.openFilterMenu("size", sizeChip.mapToGlobal(0, sizeChip.height + 2))
                    }
                    BoundBox { // 自定义: the least and the most, in MB
                        id: sizeMin
                        visible: panel.launcher.sizeChoice === 5
                        next: sizeMax
                        placeholder: qsTr("最小 MB")
                        text: panel.launcher.sizeMin
                        error: !panel.launcher.readsAsSize(text) // "40 KB" as well as MB
                        onEditingFinished: panel.launcher.setSizeRange(text, sizeMax.text)
                        Component.onCompleted: panel.frame.addControl(sizeMin)
                    }
                    BoundBox {
                        id: sizeMax
                        visible: panel.launcher.sizeChoice === 5
                        placeholder: qsTr("最大 MB")
                        text: panel.launcher.sizeMax
                        error: !panel.launcher.readsAsSize(text) // "40 KB" as well as MB
                        onEditingFinished: panel.launcher.setSizeRange(sizeMin.text, text)
                        Component.onCompleted: panel.frame.addControl(sizeMax)
                    }
                    Chip {
                        id: folderChip
                        objectName: "panelFilterFolder"
                        iconName: "map-pin"
                        menu: true
                        text: panel.folderLabel.length > 0 ? panel.folderLabel : qsTr("位置")
                        tip: panel.launcher.folderFilter
                        active: panel.folderLabel.length > 0
                        onClicked: panel.openFilterMenu("folder", folderChip.mapToGlobal(0, folderChip.height + 2))
                    }
                    Chip {
                        objectName: "panelFilterName"
                        iconName: "textbox"
                        text: qsTr("名称")
                        tip: panel.nameBoxesShown ? "" : panel.nameFilterTip // not over the boxes being typed in
                        active: panel.launcher.nameFilterSet
                        onClicked: panel.toggleNameBoxes()
                    }
                    BoundBox { // 名称: how it begins, how it ends, what it must not have
                        id: nameStarts
                        objectName: "panelNameStarts"
                        visible: panel.nameBoxesShown
                        next: nameEnds
                        placeholder: qsTr("开头是")
                        text: panel.launcher.nameStarts
                        onEditingFinished: panel.launcher.setNameFilter(text, nameEnds.text, nameLacks.text)
                        Component.onCompleted: panel.frame.addControl(nameStarts)
                    }
                    BoundBox {
                        id: nameEnds
                        objectName: "panelNameEnds"
                        visible: panel.nameBoxesShown
                        next: nameLacks
                        placeholder: qsTr("结尾是")
                        text: panel.launcher.nameEnds
                        onEditingFinished: panel.launcher.setNameFilter(nameStarts.text, text, nameLacks.text)
                        Component.onCompleted: panel.frame.addControl(nameEnds)
                    }
                    BoundBox {
                        id: nameLacks
                        objectName: "panelNameLacks"
                        visible: panel.nameBoxesShown
                        implicitWidth: 150
                        placeholder: qsTr("不包含，空格隔开")
                        text: panel.launcher.nameLacks
                        onEditingFinished: panel.launcher.setNameFilter(nameStarts.text, nameEnds.text, text)
                        Component.onCompleted: panel.frame.addControl(nameLacks)
                    }
                    // The quick filters: queries saved under a name (Settings' [QuickFilters]),
                    // any number on at once, and all of them apply. The + is always there.
                    Item {
                        width: 7
                        height: Theme.chipHeight + 4
                        Rectangle {
                            anchors.centerIn: parent
                            width: Theme.edge(panel.dpr)
                            height: 16
                            color: Theme.divider
                        }
                    }
                    Repeater {
                        model: panel.launcher.quickFilters

                        delegate: Chip {
                            required property int index
                            required property var modelData
                            objectName: "panelQuickFilter_" + index
                            multi: true
                            iconName: "funnel"
                            text: modelData.name
                            keyword: modelData.keyword
                            tip: panel.quickFilterRowTip(modelData)
                            active: panel.launcher.activeQuickFilters.includes(modelData.name)
                            onClicked: panel.launcher.toggleQuickFilter(index)
                        }
                    }
                    Chip {
                        objectName: "panelQuickFilterAdd"
                        iconName: "plus"
                        text: qsTr("快捷筛选")
                        tip: panel.quickFilterTip
                        Accessible.name: qsTr("新建快捷筛选")
                        onClicked: panel.launcher.editQuickFilters()
                    }
                    Chip {
                        visible: panel.contentMode
                        iconName: "sidebar-simple"
                        text: panel.launcher.contentPane.opened ? qsTr("收起内容详情") : qsTr("显示内容详情")
                        onClicked: panel.launcher.contentPane.opened = !panel.launcher.contentPane.opened
                    }
                }
            }

            Row {
                id: stripTools
                anchors.right: parent.right
                anchors.rightMargin: 12
                y: 6 + panel.onPixel((Theme.chipHeight + 4 - Theme.labelRowHeight) / 2)
                spacing: 6

                ClearLink {}
                LayoutKey {}
            }

            Connections {
                target: panel
                function onCustomBoundsRequested(kind) {
                    const first = kind === "date" ? dateFrom : kind === "name" ? nameStarts : sizeMin
                    const last = kind === "date" ? dateTo : kind === "name" ? nameLacks : sizeMax
                    first.takeFocus()
                    strip.revealFirst = first
                    strip.revealLast = last
                    Qt.callLater(strip.reveal) // shown already: nothing is laid out again
                }
            }
            Connections { // the boxes just shown took their place in the line
                target: stripFlow
                function onWidthChanged() { strip.reveal() }
            }
            Connections { // 清除全部 came beside the line: it is shorter
                target: stripView
                function onWidthChanged() { strip.reveal() }
            }
        }
    }

    Item {
        id: sidebar
        objectName: "panelSidebar"
        visible: panel.launcher.panelSidebarVisible && !panel.filtersOnTop && !(panel.paneVisible && panel.compactDetails) && !panel.focusDetails
        anchors.top: topDivider.bottom
        anchors.bottom: footer.top
        width: panel.sidebarWidth

        Loader {
            anchors.fill: parent
            active: panel.launcher.panelSidebarVisible && !panel.filtersOnTop
            sourceComponent: filterList
        }
    }

    Component {
        id: filterList

        Item {
            // Everything fits a window of the usual height; a short one scrolls.
            Flickable {
                id: filters
                anchors.fill: parent
                anchors.topMargin: panel.contentMode ? 42 : 0
                contentWidth: width
                contentHeight: filterColumn.height + 12
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                flickableDirection: Flickable.VerticalFlick

                Column {
                    id: filterColumn
                    width: filters.width

                    Item { // "筛选", the link that clears them all, and the key that moves them to the top
                        width: parent.width
                        height: Theme.labelRowHeight + 8 // matches the table header's height and baseline

                        Text {
                            x: 20
                            y: panel.onPixel((parent.height - height) / 2)
                            height: Theme.labelRowHeight
                            verticalAlignment: Text.AlignVCenter
                            text: qsTr("筛选")
                            color: Theme.subtext
                            font.pixelSize: Theme.uiBody
                            font.weight: Theme.fontStrong
                        }
                        ClearLink {
                            anchors.right: sideLayoutKey.left
                            anchors.rightMargin: 4
                            y: panel.onPixel((parent.height - height) / 2)
                        }
                        LayoutKey {
                            id: sideLayoutKey
                            anchors.right: parent.right
                            anchors.rightMargin: 10
                            y: panel.onPixel((parent.height - height) / 2)
                        }
                    }

                    Item { // aligns the first filter row with the result list's topMargin
                        width: parent.width
                        height: 4
                    }

                    Repeater { // the kinds of file: one click each, several at once
                        model: panel.typeChips

                        delegate: FilterRow {
                            required property var modelData
                            readonly property string keyword: modelData.keyword || ""
                            multi: modelData.type >= 0
                            text: panel.showTypeKeywords && keyword.length > 0 ? ":" + keyword
                                : modelData.type === -1 ? qsTr("全部类型") : modelData.name
                            glyph: modelData.glyph || ""
                            iconName: glyph.length > 0 ? "" : modelData.type === -1 ? "squares-four" : modelData.type === -2 ? "folder" : "file"
                            tip: modelData.tip || ""
                            active: panel.typeActive(modelData.type)
                            onClicked: (modifiers) => panel.chooseType(modelData.type, (modifiers & Qt.ControlModifier) !== 0)
                        }
                    }

                    Item {
                        width: parent.width
                        height: 9
                        Rectangle {
                            x: 16
                            y: 4
                            width: parent.width - 32
                            height: Theme.edge(panel.dpr)
                            color: Theme.divider
                        }
                    }

                    FilterRow {
                        id: dateRow
                        objectName: "panelFilterDate"
                        iconName: "clock"
                        text: qsTr("时间")
                        value: panel.dateLabels[panel.launcher.dateChoice]
                        marked: panel.launcher.dateChoice > 0
                        onClicked: panel.openFilterMenu("date", dateRow.mapToGlobal(dateRow.width - 4, 0))
                    }
                    Column { // 自定义: from and to, "yyyy-MM-dd"
                        x: 12
                        visible: panel.launcher.dateChoice === 5
                        spacing: 4
                        topPadding: 2
                        bottomPadding: 6

                        BoundBox {
                            id: dateFrom
                            width: filterColumn.width - 24
                            next: dateTo
                            placeholder: qsTr("起 2026-01-01")
                            text: panel.launcher.dateFrom
                            error: !panel.launcher.readsAsDate(text) // not taken: marked (GitHub #394)
                            onEditingFinished: panel.launcher.setDateRange(text, dateTo.text)
                            Component.onCompleted: panel.frame.addControl(dateFrom)
                        }
                        BoundBox {
                            id: dateTo
                            width: filterColumn.width - 24
                            placeholder: qsTr("止")
                            text: panel.launcher.dateTo
                            error: !panel.launcher.readsAsDate(text) // not taken: marked (GitHub #394)
                            onEditingFinished: panel.launcher.setDateRange(dateFrom.text, text)
                            Component.onCompleted: panel.frame.addControl(dateTo)
                        }
                    }

                    FilterRow {
                        id: sizeRow
                        objectName: "panelFilterSize"
                        iconName: "ruler"
                        text: qsTr("大小")
                        value: panel.sizeLabels[panel.launcher.sizeChoice]
                        marked: panel.launcher.sizeChoice > 0
                        onClicked: panel.openFilterMenu("size", sizeRow.mapToGlobal(sizeRow.width - 4, 0))
                    }
                    Column { // 自定义: the least and the most, in MB
                        x: 12
                        visible: panel.launcher.sizeChoice === 5
                        spacing: 4
                        topPadding: 2
                        bottomPadding: 6

                        BoundBox {
                            id: sizeMin
                            width: filterColumn.width - 24
                            next: sizeMax
                            placeholder: qsTr("最小 MB")
                            text: panel.launcher.sizeMin
                            error: !panel.launcher.readsAsSize(text) // "40 KB" as well as MB
                            onEditingFinished: panel.launcher.setSizeRange(text, sizeMax.text)
                            Component.onCompleted: panel.frame.addControl(sizeMin)
                        }
                        BoundBox {
                            id: sizeMax
                            width: filterColumn.width - 24
                            placeholder: qsTr("最大 MB")
                            text: panel.launcher.sizeMax
                            error: !panel.launcher.readsAsSize(text) // "40 KB" as well as MB
                            onEditingFinished: panel.launcher.setSizeRange(sizeMin.text, text)
                            Component.onCompleted: panel.frame.addControl(sizeMax)
                        }
                    }

                    FilterRow {
                        id: folderRow
                        objectName: "panelFilterFolder"
                        iconName: "map-pin"
                        text: qsTr("位置")
                        value: panel.folderLabel.length > 0 ? panel.folderLabel : qsTr("不限")
                        tip: panel.launcher.folderFilter
                        marked: panel.folderLabel.length > 0
                        onClicked: panel.openFilterMenu("folder", folderRow.mapToGlobal(folderRow.width - 4, 0))
                    }
                    FilterRow {
                        objectName: "panelFilterName"
                        iconName: "textbox"
                        text: qsTr("名称")
                        value: panel.nameCount > 0 ? qsTr("%1 项").arg(panel.nameCount) : qsTr("不限")
                        tip: panel.nameBoxesShown ? "" : panel.nameFilterTip // not over the boxes being typed in
                        marked: panel.launcher.nameFilterSet
                        onClicked: panel.toggleNameBoxes()
                    }
                    Column { // 名称: how it begins, how it ends, what it must not have
                        x: 12
                        visible: panel.nameBoxesShown
                        spacing: 4
                        topPadding: 2
                        bottomPadding: 6

                        BoundBox {
                            id: nameStarts
                            objectName: "panelNameStarts"
                            width: filterColumn.width - 24
                            next: nameEnds
                            placeholder: qsTr("开头是")
                            text: panel.launcher.nameStarts
                            onEditingFinished: panel.launcher.setNameFilter(text, nameEnds.text, nameLacks.text)
                            Component.onCompleted: panel.frame.addControl(nameStarts)
                        }
                        BoundBox {
                            id: nameEnds
                            objectName: "panelNameEnds"
                            width: filterColumn.width - 24
                            next: nameLacks
                            placeholder: qsTr("结尾是")
                            text: panel.launcher.nameEnds
                            onEditingFinished: panel.launcher.setNameFilter(nameStarts.text, text, nameLacks.text)
                            Component.onCompleted: panel.frame.addControl(nameEnds)
                        }
                        BoundBox {
                            id: nameLacks
                            objectName: "panelNameLacks"
                            width: filterColumn.width - 24
                            placeholder: qsTr("不包含，空格隔开")
                            text: panel.launcher.nameLacks
                            onEditingFinished: panel.launcher.setNameFilter(nameStarts.text, nameEnds.text, text)
                            Component.onCompleted: panel.frame.addControl(nameLacks)
                        }
                    }

                    // The quick filters: queries saved under a name (Settings' [QuickFilters]),
                    // any number on at once, and all of them apply. The + is always there.
                    Item {
                        width: parent.width
                        height: 9
                        Rectangle {
                            x: 16
                            y: 4
                            width: parent.width - 32
                            height: Theme.edge(panel.dpr)
                            color: Theme.divider
                        }
                    }
                    Repeater {
                        model: panel.launcher.quickFilters

                        delegate: FilterRow {
                            required property int index
                            required property var modelData
                            objectName: "panelQuickFilter_" + index
                            multi: true
                            iconName: "funnel"
                            text: panel.showTypeKeywords && modelData.keyword.length > 0 ? ":" + modelData.keyword : modelData.name
                            tip: panel.quickFilterRowTip(modelData)
                            active: panel.launcher.activeQuickFilters.includes(modelData.name)
                            onClicked: panel.launcher.toggleQuickFilter(index)
                        }
                    }
                    FilterRow {
                        objectName: "panelQuickFilterAdd"
                        iconName: "plus"
                        text: qsTr("快捷筛选")
                        tip: panel.quickFilterTip
                        Accessible.name: qsTr("新建快捷筛选")
                        onClicked: panel.launcher.editQuickFilters()
                    }
                }
            }

            ListScrollBar {
                dpr: panel.dpr
                flickable: filters
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: parent.bottom
            }

            Connections {
                target: panel
                function onCustomBoundsRequested(kind) {
                    if (kind === "date")
                        dateFrom.takeFocus()
                    else if (kind === "name")
                        nameStarts.takeFocus()
                    else
                        sizeMin.takeFocus()
                }
            }
        }
    }

    HoverTip { // one for every filter: the row or chip the mouse rests on (offerTip)
        target: panel.tipItem
        text: panel.tipItem ? panel.tipItem.tip : ""
    }

    Rectangle { // between the filters and the rows
        visible: sidebar.visible
        anchors.left: sidebar.right
        anchors.top: topDivider.bottom
        anchors.bottom: footer.top
        width: Theme.edge(panel.dpr)
        color: Theme.divider
    }

    // ---- the rows --------------------------------------------------------------------

    // A column's header: sorts by it, the arrow on the one in charge.
    component Header: Item {
        id: header

        property string text
        property int key // ws::SortKey; 0: the column has no order of its own (匹配内容)
        property string columnId
        property int columnIndex
        property int minimumWidth: 72
        property bool alignRight: false
        property bool showSeparator: true
        readonly property bool sortable: key > 0
        readonly property bool active: sortable && panel.launcher.panelSortKey === key

        height: parent.height
        Accessible.role: Accessible.Button
        Accessible.name: text
        activeFocusOnTab: true
        // These run before onPressed: with the menu open the key belongs to the menu.
        Keys.onSpacePressed: (event) => header.activate(event)
        Keys.onReturnPressed: (event) => header.activate(event)
        function activate(event) {
            if (panel.columnMenuOpen)
                panel.keyPressed(event)
            else if (sortable)
                panel.launcher.sortBy(key)
        }
        Keys.onMenuPressed: panel.openColumns(mapToGlobal(0, height), true)
        Keys.onPressed: (event) => {
            if (panel.columnMenuOpen) { // the menu never takes the focus: Main.qml hands its keys over
                panel.keyPressed(event)
                return
            }
            if (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier)) {
                panel.openColumns(mapToGlobal(0, height), true)
                event.accepted = true
            }
        }

        Rectangle {
            anchors.fill: parent
            anchors.topMargin: 2
            anchors.bottomMargin: 2
            anchors.leftMargin: -4 // the text sits on the column line, as the rows' text; the hover reaches past it
            anchors.rightMargin: -4
            radius: Theme.controlRadius
            color: headerArea.dragging ? Theme.selection : headerArea.containsMouse ? Theme.hover : "transparent"
            border.width: header.activeFocus ? 1 : 0
            border.color: Theme.accent
        }
        Text {
            id: headerText
            x: header.alignRight ? Math.max(0, header.width - width - (arrow.visible ? 14 : 0)) : 0
            y: panel.onPixel((header.height - height) / 2)
            width: Math.min(implicitWidth, header.width - (arrow.visible ? 14 : 0))
            text: header.text
            elide: Text.ElideRight
            color: header.active ? Theme.text : Theme.subtext
            font.pixelSize: Theme.uiBody
            font.weight: header.active ? Theme.fontStrong : Font.Normal
        }
        Glyph {
            id: arrow
            visible: header.active
            x: headerText.x + headerText.width + 4
            y: panel.onPixel((header.height - height) / 2)
            glyph: panel.launcher.panelSortDescending ? "" : "" // ChevronDown, ChevronUp
            size: 10
            color: Theme.accent
        }
        MouseArea {
            id: headerArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: header.sortable ? Qt.PointingHandCursor : Qt.ArrowCursor
            acceptedButtons: Qt.LeftButton | Qt.RightButton
            property real pressedX: 0
            property bool dragging: false
            property int moveTo: -1
            onPressed: (mouse) => {
                pressedX = mapToGlobal(mouse.x, mouse.y).x
                dragging = false
                moveTo = header.columnIndex
            }
            onPositionChanged: (mouse) => {
                if (!pressed || !(mouse.buttons & Qt.LeftButton))
                    return
                if (Math.abs(mapToGlobal(mouse.x, mouse.y).x - pressedX) > Application.styleHints.startDragDistance)
                    dragging = true
                if (dragging) {
                    const at = mapToItem(columns, mouse.x, mouse.y).x + list.contentX
                    let target = 0
                    for (let i = 0; i < panel.columnSpecs.length; ++i) {
                        const column = panel.columnSpecs[i]
                        if (at >= panel.columnX(column.id) + panel.columnWidth(column.id) / 2)
                            target = i
                    }
                    moveTo = target
                }
            }
            onReleased: {
                if (dragging)
                    panel.launcher.panelColumns.move(header.columnIndex, moveTo)
            }
            onClicked: (mouse) => {
                if (mouse.button === Qt.RightButton)
                    panel.openColumns(mapToGlobal(mouse.x, mouse.y))
                else if (!dragging && header.sortable)
                    panel.launcher.sortBy(header.key)
            }
        }
        HoverTip {
            target: headerArea.containsMouse && !headerArea.pressed ? header : null
            delay: 900
            text: header.columnId === "size"
                ? qsTr("文件夹大小按索引估算，不包含未索引内容；拖动分隔线调整宽度，双击适合内容")
                : qsTr("右键选择列；拖动表头调整顺序，拖动分隔线调整宽度，双击适合内容")
        }
        MouseArea {
            id: resizeArea
            objectName: "columnResize-" + header.columnId
            x: parent.width + 4
            width: 16
            height: parent.height
            hoverEnabled: true
            preventStealing: true
            cursorShape: Qt.SizeHorCursor
            property real startX: 0
            property real startWidth: 0
            property bool fitted: false // the double click fitted it: the release after it keeps that
            onPressed: (mouse) => {
                fitted = false
                startX = mapToGlobal(mouse.x, mouse.y).x
                startWidth = panel.columnWidth(header.columnId)
                panel.resizingWidth = startWidth
                panel.resizingColumn = header.columnId
            }
            onPositionChanged: (mouse) => {
                if (pressed)
                    panel.resizingWidth = Math.max(header.minimumWidth, Math.min(2000, startWidth + mapToGlobal(mouse.x, mouse.y).x - startX))
            }
            onReleased: {
                const width = panel.resizingWidth
                panel.resizingColumn = ""
                if (!fitted)
                    panel.launcher.panelColumns.resize(header.columnId, width)
            }
            onCanceled: panel.resizingColumn = ""
            // As wide as its longest value, the heading too (its arrow with it): Explorer's and Excel's way.
            onDoubleClicked: {
                fitted = true
                panel.resizingColumn = ""
                panel.launcher.panelColumns.resize(header.columnId, panel.fittedWidth(header.columnId, headerText.implicitWidth + 14))
            }

            Rectangle {
                readonly property bool highlighted: resizeArea.containsMouse || resizeArea.pressed
                visible: highlighted || header.showSeparator
                anchors.centerIn: parent
                width: highlighted ? 2 : Theme.edge(panel.dpr)
                height: parent.height - 16
                radius: Theme.pillRadius(width)
                color: highlighted ? Theme.accent : Theme.divider
                Accessible.ignored: true
            }
            HoverTip {
                target: resizeArea.containsMouse && !resizeArea.pressed ? resizeArea : null
                text: qsTr("拖动调整列宽，双击适合内容")
            }
        }
    }

    Item {
        id: columns
        anchors.left: sidebar.right
        anchors.leftMargin: Theme.edge(panel.dpr) // past the divider: 1 logical pixel put the rows on half device ones at 150 %
        anchors.right: resultsBoundary.left
        anchors.top: filterTop.bottom
        height: panel.launcher.gallery ? 0 : Theme.labelRowHeight + 8
        visible: !panel.launcher.gallery
        clip: true

        Repeater {
            model: panel.narrowList ? [] : panel.columnSpecs
            delegate: Header {
                required property var modelData
                required property int index
                objectName: "columnHeader-" + modelData.id
                x: panel.columnX(modelData.id) + 12 - list.contentX
                width: panel.columnWidth(modelData.id) - 24
                text: modelData.title
                key: modelData.sort
                columnId: modelData.id
                columnIndex: index
                minimumWidth: modelData.minimum
                alignRight: modelData.id === "size"
                showSeparator: index < panel.columnSpecs.length - 1 || horizontalScroll.visible
            }
        }
        Text {
            objectName: "narrowListHeader"
            visible: panel.narrowList
            x: 12
            width: Math.max(0, parent.width - 24)
            y: panel.onPixel((parent.height - height) / 2)
            text: qsTr("命中文件 (%1)").arg(panel.launcher.results.count)
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: Theme.subtext
            font.pixelSize: Theme.uiBody
            font.weight: Theme.fontStrong
        }

        Rectangle {
            anchors.bottom: parent.bottom
            x: 0
            width: parent.width
            height: Theme.edge(panel.dpr)
            color: Theme.divider
        }
    }

    ListView {
        id: list
        visible: !panel.launcher.gallery
        objectName: "panelResultList"
        anchors.left: sidebar.right
        anchors.leftMargin: Theme.edge(panel.dpr) // past the divider: 1 logical pixel put the rows on half device ones at 150 %
        anchors.right: resultsBoundary.left
        anchors.top: columns.bottom
        anchors.bottom: contentOffer.top
        topMargin: 4
        bottomMargin: horizontalScroll.visible ? 14 : 4
        clip: true
        opacity: panel.dimmed ? 0.45 : 1
        Behavior on opacity { enabled: SystemTheme.animations && (panel.Window.window?.visible ?? false); NumberAnimation { duration: 150 } }
        model: visible ? panel.launcher.results : null
        boundsBehavior: Flickable.StopAtBounds
        HoverHandler { id: listHover }
        // One highlight for the current row, the list's own (the others the
        // mouse is on or that are chosen draw theirs, PanelRow.qml); it
        // slides as long as the style says (Theme.rowSlide, 0: it jumps).
        highlightMoveDuration: Theme.rowSlide
        highlightMoveVelocity: -1
        highlightResizeDuration: 0
        highlightResizeVelocity: -1
        highlightFollowsCurrentItem: true
        highlight: Item {
            id: panelHighlight
            width: list.contentWidth
            visible: list.currentItem !== null
            transform: ScrollPixelAlignment {
                view: list
                viewY: list.y
                itemY: panelHighlight.y
                dpr: panel.dpr
            }
            Hook {
                anchors.fill: parent
                anchors.leftMargin: Theme.rowInset
                anchors.rightMargin: Theme.rowInset
                part: Theme.rowHighlight
                current: true
                selected: list.currentItem !== null && (list.currentItem.selectedCount === 0 || list.currentItem.selected === true)
                position: list.currentItem !== null ? list.currentItem.y : 0
                role: "panel"
                dpr: panel.dpr
            }
        }
        reuseItems: true
        contentWidth: panel.narrowList ? width : Math.max(width, panel.columnsWidth)
        flickableDirection: Flickable.AutoFlickIfNeeded
        // Shown only while the columns are wider than the list. Not left to
        // the policy: Controls keeps the bar itself visible and fades its own
        // contentItem instead, which the one below replaces (GitHub #310).
        ScrollBar.horizontal: ScrollBar {
            id: horizontalScroll
            objectName: "panelColumnsScrollBar"
            visible: !panel.narrowList && panel.columnsWidth > list.width
            height: 8
            contentItem: Rectangle { implicitHeight: 6; radius: Theme.pillRadius(height); color: Theme.faint }
        }
        function stopScrolling() {
            wheelScroll.cancel()
            cancelFlick()
        }
        ListWheelScroll {
            id: wheelScroll
            view: list
            animate: SystemTheme.animations
        }
        function reveal(index: int) {
            if (index < 0 || index >= count)
                return
            positionViewAtIndex(index, ListView.Contain)
            if (index === 0)
                contentY = originY - topMargin
        }
        onContentYChanged: if (panel.nameTip) panel.nameTip.dismiss() // scrolled: another row under the pointer

        // Scrolled to the end: a page more (Launcher.loadMore), as the box's list.
        function loadMoreAtEnd() {
            if (visible && atYEnd && count > 0 && panel.launcher.moreAvailable && !panel.launcher.searching)
                panel.launcher.loadMore()
        }
        onAtYEndChanged: Qt.callLater(loadMoreAtEnd)
        Connections {
            target: panel.launcher
            function onStatusChanged() { Qt.callLater(list.loadMoreAtEnd) }
            function onPanelRowRestored(index) {
                if (index >= 0) {
                    list.currentIndex = index
                    list.reveal(index)
                }
            }
        }

        delegate: PanelRow {
            id: panelRow
            width: list.contentWidth
            height: panel.narrowList ? Math.max(Theme.panelRowHeight + 12, 46) : Theme.panelRowHeight
            narrowMode: panel.narrowList
            columns: panel.columnSpecs
            columnLayout: panel.columnLayout
            nameTip: panel.nameTip
            dpr: panel.dpr
            // On whole device pixels, as the box's rows (see Main.qml).
            transform: ScrollPixelAlignment {
                view: list
                viewY: list.y
                itemY: panelRow.y
                dpr: panel.dpr
            }
            onClicked: (index, modifiers) => panel.rowClicked(index, modifiers)
            onDoubleClicked: (index, modifiers) => panel.rowDoubleClicked(index, modifiers)
            onMenuRequested: (index, globalPos, modifiers) => panel.rowMenuRequested(index, globalPos, modifiers)
            onDragRequested: (index) => panel.rowDragRequested(index)
            onPreviewRequested: (index) => panel.rowPreviewRequested(index)
            onHoverMoved: (index, globalPos) => panel.rowHoverMoved(index, globalPos)
        }
    }

    ListScrollBar {
        dpr: panel.dpr
        id: listScrollBar
        objectName: "panelResultScrollBar"
        flickable: panel.view
        anchors.right: resultsBoundary.left
        anchors.rightMargin: panel.frame.resizeMargin(panel.dpr)
        anchors.top: list.top
        anchors.bottom: list.bottom
        // Leave the native resize border outside the scroll bar's hit area.
        Component.onCompleted: panel.frame.addControl(listScrollBar)
    }

    Gallery {
        id: gallery
        objectName: "panelGallery"
        visible: panel.launcher.gallery
        anchors.left: sidebar.right
        anchors.leftMargin: 8
        anchors.right: resultsBoundary.left
        anchors.rightMargin: 12
        anchors.top: columns.bottom
        anchors.topMargin: 8
        anchors.bottom: contentOffer.top
        launcher: panel.launcher
        nameTip: panel.nameTip
        dpr: panel.dpr
        opacity: panel.dimmed ? 0.45 : 1
        onRowClicked: (index, modifiers) => panel.rowClicked(index, modifiers)
        onRowDoubleClicked: (index, modifiers) => panel.rowDoubleClicked(index, modifiers)
        onRowMenuRequested: (index, globalPos, modifiers) => panel.rowMenuRequested(index, globalPos, modifiers)
        onRowDragRequested: index => panel.rowDragRequested(index)
        onRowPreviewRequested: index => panel.rowPreviewRequested(index)
        onRowHoverMoved: (index, globalPos) => panel.rowHoverMoved(index, globalPos)
    }

    Column { // nothing to list, or not yet, with recovery hints underneath
        id: panelEmpty
        readonly property string query: panel.launcher.query.trim().replace(/\s+/g, " ")
        readonly property var hints: query.length > 0 && !panel.launcher.searching
            ? panel.launcher.leftOutHints.filter(h => h.kind !== "deferred")
            : []
        anchors.centerIn: panel.view
        width: Math.max(0, panel.view.width - 48)
        spacing: 6
        visible: panel.view.count === 0

        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: panel.launcher.queryError.length > 0 ? panel.launcher.queryError
                : panel.launcher.searching ? (panel.launcher.scope === Launcher.Content ? qsTr("正在搜索文件内容…") : qsTr("正在搜索…"))
                : panelEmpty.query.length > 0 ? qsTr("没有找到“%1”").arg(panelEmpty.query)
                : panel.launcher.filtersActive ? qsTr("没有符合筛选条件的文件")
                : qsTr("输入名称或拼音，或加筛选条件")
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: Theme.faint
            font.pixelSize: Theme.uiBody
        }

        Repeater {
            model: panelEmpty.hints

            delegate: Item {
                id: panelEmptyHint

                required property var modelData

                anchors.horizontalCenter: parent.horizontalCenter
                width: Math.min(parent.width, panelHintLine.implicitWidth + 24)
                height: Theme.labelRowHeight
                Accessible.role: Accessible.Button
                Accessible.name: modelData.text + " " + modelData.action

                Hook {
                    anchors.fill: parent
                    part: Theme.rowHighlight
                    hovered: panelHintArea.containsMouse
                    role: "list"
                    dpr: panel.dpr
                }
                Row {
                    id: panelHintLine
                    z: 1
                    anchors.centerIn: parent

                    Text {
                        text: panelEmptyHint.modelData.text
                        textFormat: Text.PlainText
                        color: Theme.faint
                        font.pixelSize: Theme.uiBody
                        elide: Text.ElideRight
                        width: Math.min(implicitWidth, Math.max(0, panelEmpty.width - 24
                            - panelHintSep.implicitWidth - panelHintAct.implicitWidth
                            - (panelHintAct2.visible ? panelHintGap.implicitWidth + panelHintAct2.implicitWidth : 0)))
                    }
                    Text {
                        id: panelHintSep
                        text: " · "
                        color: Theme.faint
                        font.pixelSize: Theme.uiBody
                    }
                    Text {
                        id: panelHintAct
                        text: panelEmptyHint.modelData.action
                        color: Theme.accent
                        font.pixelSize: Theme.uiBody
                    }
                    Text {
                        id: panelHintGap
                        visible: !!panelEmptyHint.modelData.action2
                        text: "  "
                        font.pixelSize: Theme.uiBody
                    }
                    Text {
                        id: panelHintAct2
                        visible: !!panelEmptyHint.modelData.action2
                        text: panelEmptyHint.modelData.action2
                        color: Theme.accent
                        font.pixelSize: Theme.uiBody
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                panel.launcher.searchLeftOut(panelEmptyHint.modelData.kind2)
                                panel.searchBar.focusAtEnd()
                            }
                        }
                    }
                }
                MouseArea {
                    id: panelHintArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        if (panelEmptyHint.modelData.running)
                            panel.launcher.stopLeftOut()
                        else
                            panel.launcher.searchLeftOut(panelEmptyHint.modelData.kind)
                        panel.searchBar.focusAtEnd()
                    }
                }
            }
        }
    }

    // Automatic 全部 searches can leave contents unread (#153). Keep the
    // continuation reachable in both the table and gallery, even with rows,
    // and surface active one-off walks or in-memory hidden matches there too.
    Item {
        id: contentOffer
        readonly property var hint: panel.launcher.leftOutHints.find(h => h.kind === "deferred")
            ?? (panel.view.count > 0
                ? panel.launcher.leftOutHints.find(h => h.running || h.kind === "excluded-now" || h.kind === "own-data" || h.kind === "hidden-folders" || h.kind === "excluded-files")
                : null)
        visible: !!hint
        height: visible ? Theme.hintRowHeight : 0
        anchors.left: sidebar.right
        anchors.leftMargin: 12
        anchors.right: resultsBoundary.left
        anchors.rightMargin: 12
        anchors.bottom: resultsBottomBoundary.top

        Text {
            anchors.left: parent.left
            anchors.right: contentAction.left
            anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            text: contentOffer.hint ? contentOffer.hint.text : ""
            textFormat: Text.PlainText
            color: Theme.subtext
            font.pixelSize: Theme.uiBody
            elide: Text.ElideRight
        }
        FlatButton {
            dpr: panel.dpr
            id: contentAction
            objectName: "panelContentSearch"
            anchors.right: contentAction2.visible ? contentAction2.left : parent.right
            anchors.rightMargin: contentAction2.visible ? 4 : 0
            anchors.verticalCenter: parent.verticalCenter
            height: Theme.hintRowHeight - 4
            text: contentOffer.hint ? contentOffer.hint.action : ""
            flat: true
            visible: contentOffer.visible
            Accessible.role: Accessible.Button
            Accessible.name: text
            onClicked: {
                if (contentOffer.hint.running)
                    panel.launcher.stopLeftOut()
                else
                    panel.launcher.searchLeftOut(contentOffer.hint.kind)
                panel.searchBar.focusAtEnd()
            }
        }
        FlatButton {
            dpr: panel.dpr
            id: contentAction2
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            height: Theme.hintRowHeight - 4
            text: contentOffer.hint && contentOffer.hint.action2 ? contentOffer.hint.action2 : ""
            flat: true
            visible: contentOffer.visible && !!contentOffer.hint && !!contentOffer.hint.action2
            Accessible.role: Accessible.Button
            Accessible.name: text
            onClicked: {
                panel.launcher.searchLeftOut(contentOffer.hint.kind2)
                panel.searchBar.focusAtEnd()
            }
        }
    }

    FlatButton {
        dpr: panel.dpr
        x: 12
        y: topDivider.y + topDivider.height + 6
        width: Math.max(0, panel.sidebarWidth - 24)
        height: 32
        visible: panel.contentMode && sidebar.visible
        text: panel.launcher.contentPane.opened ? qsTr("收起内容详情") : qsTr("显示内容详情")
        flat: true
        onClicked: panel.launcher.contentPane.opened = !panel.launcher.contentPane.opened
        Accessible.role: Accessible.Button
        Accessible.name: text
    }
    MouseArea {
        id: paneResize
        objectName: "contentPaneResize"
        x: resultsBoundary.x
        width: 6
        anchors.top: filterTop.bottom
        anchors.bottom: footer.top
        visible: panel.sideDetails
        cursorShape: Qt.SizeHorCursor
        hoverEnabled: true
        preventStealing: true
        activeFocusOnTab: true
        Accessible.role: Accessible.Separator
        Accessible.name: qsTr("内容详情宽度，左右方向键调整，双击快速切换宽视野")
        property real startX: 0
        property real startWidth: 0
        onPressed: mouse => { startX = mapToGlobal(mouse.x, mouse.y).x; startWidth = panel.paneWidth }
        onPositionChanged: mouse => {
            if (pressed) {
                const most = Math.max(320, panel.width - panel.sidebarWidth - 180)
                panel.draggedPaneWidth = Math.max(320, Math.min(most, startWidth + startX - mapToGlobal(mouse.x, mouse.y).x))
            }
        }
        onReleased: { panel.launcher.contentPane.preferredWidth = panel.paneWidth; panel.draggedPaneWidth = 0 }
        onCanceled: panel.draggedPaneWidth = 0
        onDoubleClicked: {
            const avail = Math.max(320, panel.width - panel.sidebarWidth - 180)
            const wide = Math.round(avail * 0.92)
            panel.launcher.contentPane.preferredWidth = panel.paneWidth >= wide - 24 ? 420 : wide
            panel.draggedPaneWidth = 0
        }
        Keys.onLeftPressed: panel.launcher.contentPane.preferredWidth = panel.paneWidth + 24
        Keys.onRightPressed: panel.launcher.contentPane.preferredWidth = panel.paneWidth - 24
        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            width: paneResize.containsMouse || paneResize.pressed || paneResize.activeFocus ? 2 : Theme.edge(panel.dpr)
            height: parent.height
            color: paneResize.containsMouse || paneResize.pressed || paneResize.activeFocus ? Theme.accent : Theme.divider
        }
    }
    MouseArea {
        id: paneResizeBottom
        objectName: "contentPaneResizeBottom"
        x: sidebar.visible ? sidebar.width + Theme.edge(panel.dpr) : 0
        width: Math.max(0, panel.width - x)
        y: resultsBottomBoundary.y
        height: 6
        visible: panel.bottomDetails
        cursorShape: Qt.SizeVerCursor
        hoverEnabled: true
        preventStealing: true
        activeFocusOnTab: true
        Accessible.role: Accessible.Separator
        Accessible.name: qsTr("内容详情高度，上下方向键调整")
        property real startY: 0
        property real startHeight: 0
        onPressed: mouse => { startY = mapToGlobal(mouse.x, mouse.y).y; startHeight = panel.paneHeight }
        onPositionChanged: mouse => {
            if (pressed) {
                const most = Math.max(180, panel.verticalBudget - 120)
                panel.draggedPaneHeight = Math.max(180, Math.min(most, startHeight + startY - mapToGlobal(mouse.x, mouse.y).y))
            }
        }
        onReleased: { panel.launcher.contentPane.preferredHeight = panel.paneHeight; panel.draggedPaneHeight = 0 }
        onCanceled: panel.draggedPaneHeight = 0
        onDoubleClicked: {
            const tall = Math.round(Math.max(180, panel.verticalBudget * 0.65))
            panel.launcher.contentPane.preferredHeight = panel.paneHeight >= tall - 24 ? 320 : tall
            panel.draggedPaneHeight = 0
        }
        Keys.onUpPressed: panel.launcher.contentPane.preferredHeight = panel.paneHeight + 24
        Keys.onDownPressed: panel.launcher.contentPane.preferredHeight = panel.paneHeight - 24
        Rectangle {
            anchors.verticalCenter: parent.verticalCenter
            width: parent.width
            height: paneResizeBottom.containsMouse || paneResizeBottom.pressed || paneResizeBottom.activeFocus ? 2 : Theme.edge(panel.dpr)
            color: paneResizeBottom.containsMouse || paneResizeBottom.pressed || paneResizeBottom.activeFocus ? Theme.accent : Theme.divider
        }
    }
    Loader {
        id: details
        x: panel.compactDetails || panel.focusDetails ? 0
            : panel.bottomDetails ? (sidebar.visible ? sidebar.width + Theme.edge(panel.dpr) : 0)
            : panel.width - panel.paneWidth
        y: panel.bottomDetails ? resultsBottomBoundary.y + 6 : filterTop.y + filterTop.height
        width: panel.compactDetails || panel.focusDetails ? panel.width
            : panel.bottomDetails ? Math.max(0, panel.width - x)
            : panel.paneWidth
        height: panel.bottomDetails ? panel.paneHeight : Math.max(0, footer.y - y)
        active: panel.paneVisible
        visible: active
        onXChanged: panel.launcher.contentPane.movePreview()
        onYChanged: panel.launcher.contentPane.movePreview()
        onWidthChanged: panel.launcher.contentPane.movePreview()
        onHeightChanged: panel.launcher.contentPane.movePreview()
        sourceComponent: ContentPaneView {
            dpr: panel.dpr
            pane: panel.launcher.contentPane
            launcher: panel.launcher
            compact: panel.compactDetails
            focused: panel.focusDetails
            previewOnly: panel.launcher.panelPreviewOpen
            resultIndex: panel.view.currentIndex
            resultCount: panel.launcher.results.count
            onSearchFocusRequested: panel.searchBar.focusAtEnd()
            onStepResultRequested: delta => panel.stepResult(delta)
        }
    }
    Footer {
        id: footer
        anchors.bottom: parent.bottom
        width: parent.width
        launcher: panel.launcher
        frame: panel.frame
        dpr: panel.dpr
        // The other view, on the same file where there is one.
        onGalleryRequested: gallery => {
            const path = panel.launcher.results.pathAt(panel.view.currentIndex)
            panel.launcher.gallery = gallery
            Qt.callLater(() => {
                const index = panel.launcher.results.indexOf(path)
                panel.view.currentIndex = index >= 0 ? index : panel.launcher.results.defaultRow()
                panel.view.reveal(panel.view.currentIndex)
                panel.searchBar.focusAtEnd()
            })
        }
    }
}
