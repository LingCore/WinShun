pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// The favorites as tiles (Settings::favoriteTiles, feedback 2026-11-12 and
// -15): with nothing typed in 全部, an icon each with its name under it, as
// many to a line as fit, over the recent rows. Each tile is a row of the
// list (the first Launcher.tileRows ones, which the list leaves out), so the
// mouse here does what it does on a row (the window's rowClicked and the
// rest), the keyboard's current row and the picked ones show on them, and
// ← → ↑ ↓ go along the grid (Main.qml). Held a moment, a tile comes off and
// goes where it is dragged, the others making room; let go there, the
// favorites keep that order (Favorites::move). More lines than fit (the
// user's 收藏图标最多显示行数, fewer where the screen has no room: Main.qml): the
// wheel moves them by whole lines, and the caption says how many are out of view.
Item {
    id: block

    required property Launcher launcher
    property NameTip nameTip: null
    property real dpr: 1 // the window's, passed by the launcher (GitHub #111)
    // Where the block's top is in the window, for tiles on whole device pixels.
    property real viewY: 0
    property int currentRow: -1 // the list's current row: a tile when one of them
    property int selectedCount: 0 // changes as rows are picked: the tiles ask again
    required property int availableHeight // after the search bar, footer and rows below, -1 before placement
    required property bool standalone // the only results, with the star menu available

    signal clicked(int index, int modifiers)
    signal doubleClicked(int index, int modifiers)
    signal menuRequested(int index, point globalPos, int modifiers)
    signal previewRequested(int index)
    signal hoverMoved(int index, point globalPos)
    signal addRequested()

    // Tiles, icons and words on multiples of 4 logical pixels: whole device
    // pixels at 125-200 % (as the 应用 grid's). Taller at larger UI sizes so
    // the caption never crowds the current tile's accent pill. In icons-only
    // mode the bottom label is hidden and each tile shrinks to a compact cell.
    readonly property bool iconsOnly: launcher.favoriteIconsOnly
    readonly property int tileHeight: iconsOnly ? 56 : [76, 76, 80, 84][Theme.metrics.level]
    readonly property int iconSize: 32
    readonly property int count: tiles.count
    readonly property bool hasGroups: launcher.favoriteGroups.length > 0
    readonly property int columns: Math.max(1, Math.floor((width - 32) / (iconsOnly ? 60 : 88)))
    readonly property int tileWidth: Math.max(8, Math.floor((width - 32) / columns / 8) * 8)
    readonly property int sideMargin: Math.max(0, Math.floor((width - columns * tileWidth) / 8) * 4)
    readonly property int lines: Math.ceil(count / columns)
    readonly property int padding: 4
    // Try the grid without a heading first. Basing this on shownLines would
    // make the last line depend on the heading it could free space for.
    readonly property bool showHeading: !standalone || hasGroups || lines > linesThatFit(padding)
    readonly property int topInset: showHeading ? Theme.labelRowHeight : padding
    readonly property int shownLines: Math.min(lines, linesThatFit(topInset))
    function linesThatFit(top: int): int {
        if (availableHeight < 0)
            return launcher.favoriteTileLines
        return Math.max(1, Math.min(launcher.favoriteTileLines, Math.floor((availableHeight - top - padding) / tileHeight)))
    }
    // Tiles on the lines out of view, above and below.
    readonly property int outOfView: lines > shownLines
                                     ? count - Math.min(count, (firstLine + shownLines) * columns) + firstLine * columns : 0

    implicitHeight: count > 0 ? topInset + shownLines * tileHeight + padding
                  : hasGroups ? topInset + 44 : 0

    // Dragging: the tile held, and the place it would go to (or a group pill hovered).
    property int dragFrom: -1
    property int dropAt: -1
    property string dragGroupTarget: ""
    property point dragPoint // the held tile's top left, in the tiles' area
    property point dragGrip // where inside the tile it was held
    property point dragInArea: Qt.point(-1, -1) // latest pointer position inside `area`, for edge scrolling
    property int firstLine: 0 // scrolled by whole lines
    onLinesChanged: firstLine = Math.max(0, Math.min(firstLine, lines - shownLines))
    onShownLinesChanged: firstLine = Math.max(0, Math.min(firstLine, Math.max(0, lines - shownLines)))
    onCurrentRowChanged: reveal(currentRow)
    onFirstLineChanged: if (nameTip && nameTip.source && nameTip.source.parent === content) nameTip.dismiss()
    onIconsOnlyChanged: if (nameTip && nameTip.source && nameTip.source.parent === content) nameTip.dismiss()

    function resetScroll() {
        firstLine = 0
        area.wheelRest = 0
    }
    function reveal(index) { // its line in view
        if (index < 0 || index >= count)
            return
        const line = Math.floor(index / columns)
        if (line < firstLine)
            firstLine = line
        else if (line >= firstLine + shownLines)
            firstLine = line - shownLines + 1
    }
    function tileAt(index) { // the tile of a row, for what is put over it (renaming)
        return tiles.itemAt(index)
    }
    // The row of the tile under a point of the screen (logical), -1 for none:
    // the keys go to it when the pointer moved there last (Main.qml takePointerRow).
    function indexAtGlobal(x, y) {
        const p = area.mapFromGlobal(x, y)
        if (!visible || p.x < 0 || p.y < 0 || p.x >= area.width || p.y >= area.height)
            return -1
        for (let i = 0; i < tiles.count; ++i) {
            const tile = tiles.itemAt(i)
            if (tile && tile.contains(tile.mapFromGlobal(x, y)))
                return i
        }
        return -1
    }
    function slotAt(x, y) { // the place under a point of the tiles' area
        const column = Math.max(0, Math.min(columns - 1, Math.floor((x - sideMargin) / tileWidth)))
        const line = Math.max(0, Math.floor(y / tileHeight))
        return Math.max(0, Math.min(count - 1, line * columns + column))
    }
    function slotOf(index) { // where a tile stands, the others making room for the one dragged
        if (dragFrom < 0 || dropAt < 0)
            return index
        if (dragFrom < dropAt && index > dragFrom && index <= dropAt)
            return index - 1
        if (dragFrom > dropAt && index >= dropAt && index < dragFrom)
            return index + 1
        return index
    }

    Text {
        visible: block.showHeading && !block.hasGroups
        x: 20
        height: Theme.labelRowHeight
        verticalAlignment: Text.AlignVCenter
        text: qsTr("收藏")
        color: Theme.subtext
        font.pixelSize: Theme.uiCaption
    }
    FavoriteGroupStrip {
        id: groupStrip
        objectName: "favoriteTilesGroupStrip"
        visible: block.hasGroups
        x: 16
        y: 0
        width: Math.max(0, (moreLabel.visible ? moreLabel.x - 8 : addButton.x - 8) - x)
        height: Theme.labelRowHeight
        groups: block.launcher.favoriteGroups
        current: block.launcher.favoriteGroup
        dropTargetId: block.dragGroupTarget
        dpr: block.dpr
        onSelected: (groupId) => {
            block.resetScroll()
            block.launcher.favoriteGroup = groupId
        }
    }
    Text { // some on lines out of view: how many, and how to get to them
        id: moreLabel
        objectName: "favoriteTilesMore"
        anchors.right: addButton.left
        anchors.rightMargin: 8
        height: Theme.labelRowHeight
        verticalAlignment: Text.AlignVCenter
        visible: block.outOfView > 0
        text: qsTr("另有 %1 个，滚轮翻看").arg(block.outOfView)
        textFormat: Text.PlainText
        color: Theme.faint
        font.pixelSize: Theme.uiCaption
    }
    Item { // quick entry to Settings › 收藏夹 to add apps, files or folders
        id: addButton
        objectName: "favoriteTilesAddButton"
        visible: block.showHeading
        anchors.right: parent.right
        anchors.rightMargin: 16
        y: Theme.snap((Theme.labelRowHeight - height) / 2, block.dpr)
        width: 24
        height: Math.min(24, Theme.labelRowHeight)
        Accessible.role: Accessible.Button
        Accessible.name: qsTr("添加或管理收藏")
        Accessible.onPressAction: block.addRequested()

        Hook {
            id: addKey
            anchors.fill: parent
            part: Theme.keySurface
            hovered: addArea.containsMouse
            pressed: addArea.pressed
            flat: true
            corner: Theme.chipRadius
            role: "toolbar"
            dpr: block.dpr
        }
        Glyph {
            anchors.centerIn: parent
            anchors.verticalCenterOffset: addKey.out("contentOffsetY", 0)
            inkScale: addKey.out("contentScale", 1)
            glyph: "ph:plus"
            size: 14
            color: addKey.out("foreground", addArea.containsMouse ? Theme.text : Theme.faint)
        }
        MouseArea {
            id: addArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: block.addRequested()
        }
        HoverTip {
            target: addArea.containsMouse ? addButton : null
            dpr: block.dpr
            text: qsTr("添加或管理收藏")
        }
    }

    Timer { // while dragging a tile near the top or bottom edge, scroll one line at a time
        id: dragScrollTimer
        interval: 260
        repeat: true
        readonly property int direction: block.dragFrom < 0 || block.lines <= block.shownLines || block.dragInArea.y < 0 ? 0
            : block.dragInArea.y < 24 && block.firstLine > 0 ? -1
            : block.dragInArea.y > area.height - 24 && block.firstLine < block.lines - block.shownLines ? 1 : 0
        running: direction !== 0
        onTriggered: {
            const nextLine = Math.max(0, Math.min(block.lines - block.shownLines, block.firstLine + direction))
            if (nextLine === block.firstLine)
                return
            block.firstLine = nextLine
            const contentY = block.dragInArea.y + block.firstLine * block.tileHeight
            block.dragPoint = Qt.point(block.dragInArea.x - block.dragGrip.x, contentY - block.dragGrip.y)
            block.dropAt = block.slotAt(block.dragInArea.x, contentY)
        }
    }

    Item { // friendly empty-group note so switching to an empty group never traps the user
        visible: block.hasGroups && block.count === 0
        y: block.topInset
        width: parent.width
        height: visible ? 44 : 0

        Text {
            anchors.centerIn: parent
            width: parent.width - 40
            horizontalAlignment: Text.AlignHCenter
            text: qsTr("这个分组还没有收藏，可拖动图标到分组名，或点右侧 + 添加")
            textFormat: Text.PlainText
            color: Theme.faint
            font.pixelSize: Theme.uiCaption
            elide: Text.ElideRight
        }
    }

    Item {
        id: area
        y: block.topInset
        width: parent.width
        height: block.shownLines * block.tileHeight
        visible: block.count > 0
        clip: block.lines > block.shownLines

        property real wheelRest: 0
        WheelHandler {
            target: null
            enabled: block.lines > block.shownLines
            acceptedModifiers: Qt.NoModifier
            onWheel: (event) => {
                if (block.nameTip)
                    block.nameTip.dismiss()
                area.wheelRest += event.angleDelta.y
                const steps = area.wheelRest > 0 ? Math.floor(area.wheelRest / 120) : Math.ceil(area.wheelRest / 120)
                if (steps === 0)
                    return
                area.wheelRest -= steps * 120
                block.firstLine = Math.max(0, Math.min(block.lines - block.shownLines, block.firstLine - steps))
            }
        }

        Item {
            id: content
            y: -block.firstLine * block.tileHeight
            width: parent.width
            height: block.lines * block.tileHeight

            Repeater {
                id: tiles
                model: block.launcher.favoriteTiles

                delegate: Item {
                    id: tile

                    required property int index
                    required property string name
                    required property string folder
                    required property string path
                    required property string icon
                    required property string size
                    required property string modifiedDate
                    required property string favoriteKeyword
                    required property string favoriteGroup
                    required property bool isApp
                    required property bool offline
                    required property bool missing
                    readonly property bool held: block.dragFrom === index
                    readonly property bool current: block.currentRow === index
                    readonly property bool picked: block.selectedCount > 0 && block.launcher.results.isSelected(index)
                    readonly property int slot: block.slotOf(index)
                    readonly property bool wantsTip: tileArea.containsMouse && !tileArea.pressed && block.dragFrom < 0
                    readonly property string tipFolder: {
                        const parts = []
                        if (favoriteGroup.length > 0)
                            parts.push(favoriteGroup)
                        if (folder.length > 0)
                            parts.push(folder)
                        if (favoriteKeyword.length > 0)
                            parts.push(qsTr("关键词 %1").arg(favoriteKeyword))
                        return parts.join("  ·  ")
                    }

                    function dropTip() {
                        if (block.nameTip && block.nameTip.source === tile)
                            block.nameTip.dismiss()
                    }
                    function offerTip() {
                        if (!block.nameTip)
                            return
                        if (!wantsTip) {
                            block.nameTip.withdraw(tile)
                            return
                        }
                        block.nameTip.offer(tile, block.iconsOnly ? tileIcon : tileLabel, {
                            name: name, folder: tipFolder, path: path, size: size, modified: modifiedDate,
                            onDisk: !isApp && !offline && !missing, essential: block.iconsOnly || tileLabel.truncated,
                            at: tileArea.mapToGlobal(tileArea.mouseX, tileArea.mouseY)
                        })
                    }
                    onWantsTipChanged: offerTip()
                    onPathChanged: dropTip()
                    Component.onDestruction: dropTip()

                    width: block.tileWidth
                    height: block.tileHeight
                    opacity: tile.held && block.dragGroupTarget.length > 0 ? 0.65 : 1
                    x: held ? block.dragPoint.x : block.sideMargin + (slot % block.columns) * block.tileWidth
                    y: held ? block.dragPoint.y : Math.floor(slot / block.columns) * block.tileHeight
                    z: held ? 1 : 0
                    Behavior on x { enabled: block.dragFrom >= 0 && !tile.held; NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
                    Behavior on y { enabled: block.dragFrom >= 0 && !tile.held; NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
                    // Vertically on whole device pixels too (see the rows').
                    transform: Translate {
                        y: {
                            if (tile.held)
                                return 0
                            const deviceY = (block.viewY + area.y + content.y + tile.y) * block.dpr
                            return (Math.round(deviceY) - deviceY) / block.dpr
                        }
                    }
                    Accessible.role: Accessible.Button
                    Accessible.name: tile.name
                    Accessible.description: tile.path
                    Accessible.onPressAction: block.clicked(tile.index, Qt.NoModifier)

                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: 2
                        radius: Theme.largeControlRadius
                        color: tile.held || tile.current || tile.picked ? Theme.selection
                             : tileArea.containsMouse && block.dragFrom < 0 ? Theme.hover : "transparent"
                        border.width: tile.held ? Theme.edge(block.dpr) : 0
                        border.color: Theme.windowEdge
                    }
                    Rectangle { // accent pill on the current one, as on the current row
                        visible: tile.current && !tile.held
                        anchors.horizontalCenter: parent.horizontalCenter
                        y: parent.height - 6
                        width: 18
                        height: 3
                        radius: Theme.pillRadius(height)
                        color: Theme.accentLine
                    }
                    Image { // as a row's icon (ResultRow.qml): its own pixels, unsmoothed
                        id: tileIcon
                        readonly property int pixels: Math.round(block.iconSize * block.dpr)

                        x: (tile.width - block.iconSize) / 2 + 1 / 64
                        y: (block.iconsOnly ? (tile.height - block.iconSize) / 2 : 10) + 1 / 64
                        width: pixels / block.dpr
                        height: pixels / block.dpr
                        source: tile.icon
                        sourceSize.width: pixels / block.dpr
                        sourceSize.height: pixels / block.dpr
                        smooth: false
                        asynchronous: true
                        fillMode: Image.PreserveAspectFit
                        opacity: tile.missing ? 0.45 : 1
                    }
                    Text {
                        id: tileLabel
                        visible: !block.iconsOnly
                        x: 6
                        y: 48
                        width: parent.width - 12
                        horizontalAlignment: Text.AlignHCenter
                        text: tile.name
                        textFormat: Text.PlainText
                        color: tile.missing ? Theme.faint : Theme.text
                        font.pixelSize: Theme.uiCaption
                        font.preferTypoLineMetrics: true
                        elide: Text.ElideRight
                        maximumLineCount: 1
                    }
                    MouseArea {
                        id: tileArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: tile.held ? Qt.ClosedHandCursor : Qt.ArrowCursor
                        acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
                        pressAndHoldInterval: 350
                        property bool wasHeld // the release ends a drag, it opens nothing
                        onPressed: {
                            tile.dropTip()
                            wasHeld = false
                        }
                        onWheel: (wheel) => {
                            tile.dropTip()
                            wheel.accepted = false
                        }
                        onPressAndHold: (mouse) => {
                            if (mouse.button !== Qt.LeftButton || (block.count < 2 && !block.hasGroups))
                                return
                            tile.dropTip()
                            wasHeld = true
                            block.dragGrip = Qt.point(mouse.x, mouse.y)
                            block.dragInArea = mapToItem(area, mouse.x, mouse.y)
                            block.dragPoint = Qt.point(tile.x, tile.y)
                            block.dragGroupTarget = ""
                            block.dropAt = tile.index
                            block.dragFrom = tile.index
                        }
                        onPositionChanged: (mouse) => {
                            if (!tile.held) {
                                if (!pressed) {
                                    tile.offerTip()
                                    block.hoverMoved(tile.index, mapToGlobal(mouse.x, mouse.y))
                                }
                                return
                            }
                            const globalPt = mapToGlobal(mouse.x, mouse.y)
                            const hit = block.hasGroups ? groupStrip.groupAtGlobal(globalPt.x, globalPt.y) : null
                            if (hit !== null && hit.id.length > 0 && hit.id !== block.launcher.favoriteGroup) {
                                block.dragGroupTarget = hit.id
                                block.dropAt = -1
                                block.dragInArea = Qt.point(-1, -1)
                            } else {
                                block.dragGroupTarget = ""
                                block.dragInArea = mapToItem(area, mouse.x, mouse.y)
                                const p = mapToItem(content, mouse.x, mouse.y)
                                block.dragPoint = Qt.point(p.x - block.dragGrip.x, p.y - block.dragGrip.y)
                                block.dropAt = block.count > 1 ? block.slotAt(p.x, p.y) : -1
                            }
                        }
                        onReleased: {
                            if (!tile.held)
                                return
                            const from = block.dragFrom
                            const to = block.dropAt
                            const targetGroup = block.dragGroupTarget
                            block.dragFrom = -1
                            block.dropAt = -1
                            block.dragGroupTarget = ""
                            block.dragInArea = Qt.point(-1, -1)
                            if (targetGroup.length > 0)
                                block.launcher.assignFavoriteGroup(tile.path, targetGroup)
                            else if (to >= 0 && to !== from)
                                block.launcher.moveFavoriteTile(from, to)
                        }
                        onCanceled: {
                            block.dragFrom = -1
                            block.dropAt = -1
                            block.dragGroupTarget = ""
                            block.dragInArea = Qt.point(-1, -1)
                        }
                        onClicked: (mouse) => {
                            if (wasHeld)
                                return
                            if (mouse.button === Qt.RightButton)
                                block.menuRequested(tile.index, mapToGlobal(mouse.x, mouse.y), mouse.modifiers)
                            else if (mouse.button === Qt.MiddleButton)
                                block.previewRequested(tile.index)
                            else
                                block.clicked(tile.index, mouse.modifiers)
                        }
                        onDoubleClicked: (mouse) => {
                            if (mouse.button === Qt.LeftButton && !wasHeld)
                                block.doubleClicked(tile.index, mouse.modifiers)
                        }
                    }
                }
            }
        }
    }
}
