pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// 程序 (GitHub #296): the launcher's rows as a grid of app icons, each with
// its name under it. Which apps, the strip under the box chooses (TypeStrip);
// words typed narrow them (Launcher::showApps). The rows are the result
// model's, so Enter, the menu and the actions are a row's. A click opens the
// app, a right click asks for the row's menu; the star at a tile's corner
// (there while the mouse is on the tile, and kept on a favorite) puts the app
// into the favorites or takes it out.
//
// Some forty tiles are made at once as 应用 comes up, so a tile is its icon
// and its name. What only the tile under the mouse or the keyboard shows or
// takes (its fill, the pill, the star, the clicks) the grid has once.
GridView {
    id: grid

    required property Launcher launcher
    property NameTip nameTip: null
    property real dpr: 1 // the window's, passed by the launcher (GitHub #111)
    // Where the grid's top is in the window, for tiles on whole device pixels.
    property real viewY: 0
    // Optional FavoriteGroupStrip above the grid (in 收藏) for drag-to-group.
    property var groupStrip: null
    property string dragGroupTarget: ""

    signal openRequested(int index)
    signal menuRequested(int index, point globalPos)

    // Tiles, icons and words on multiples of 4 logical pixels: whole device
    // pixels at 125-200 %. Scaled with UI size so two-line names never crowd
    // the current tile's bottom accent pill.
    readonly property int tileHeight: [96, 96, 104, 112][Theme.metrics.level]
    readonly property int iconSize: 40
    readonly property int columns: Math.max(1, Math.floor((width - 32) / 104))
    readonly property int tileWidth: Math.max(8, Math.floor((width - 32) / columns / 8) * 8)
    readonly property int sideMargin: Math.max(0, Math.floor((width - columns * tileWidth) / 8) * 4)
    readonly property bool canReorder: launcher.appsView === Launcher.FavoriteApps
                                       && launcher.query.trim().length === 0
                                       && (count > 1 || launcher.appFavoriteGroups.length > 0)
    // First tile index on the top visible row, and the focused index for syncing
    // the A–Z rail (keeps the clicked/focused tile's own letter lit while in view).
    readonly property int firstVisibleIndex: count <= 0 ? 0
        : Math.max(0, Math.min(count - 1, Math.max(0, Math.round((contentY - originY + topMargin) / tileHeight)) * columns))
    readonly property int railIndex: {
        if (count <= 0)
            return 0
        const firstRow = Math.max(0, Math.round((contentY - originY + topMargin) / tileHeight))
        const wholeRows = Math.max(1, Math.floor((height - topMargin - bottomMargin) / tileHeight))
        if (currentIndex >= 0 && currentIndex < count) {
            const curRow = Math.floor(currentIndex / columns)
            if (curRow >= firstRow && curRow < firstRow + wholeRows)
                return currentIndex
        }
        return firstVisibleIndex
    }

    Accessible.role: Accessible.List
    Accessible.name: qsTr("应用")

    clip: true
    cellWidth: tileWidth
    cellHeight: tileHeight
    leftMargin: sideMargin
    rightMargin: Math.max(0, width - sideMargin - columns * tileWidth)
    topMargin: 4
    bottomMargin: 4
    boundsBehavior: Flickable.StopAtBounds
    interactive: false // the wheel moves it, by whole rows of tiles
    highlightFollowsCurrentItem: false
    keyNavigationEnabled: false
    reuseItems: true
    // The current tile in view, by whole rows of tiles: none cut off at the top.
    function reveal(index) {
        if (index < 0 || index >= count)
            return
        const row = Math.floor(index / columns)
        const first = Math.round((contentY - originY + topMargin) / tileHeight)
        const whole = Math.max(1, Math.floor((height - topMargin - bottomMargin) / tileHeight))
        if (row < first)
            contentY = originY + row * tileHeight - topMargin
        else if (row >= first + whole)
            contentY = originY + (row - whole + 1) * tileHeight - topMargin
    }
    // Jump directly to `index` (from the A–Z rail), placing its row at the top.
    function jumpToIndex(index) {
        if (index < 0 || index >= count)
            return
        currentIndex = index
        const row = Math.floor(index / columns)
        const top = originY - topMargin
        const end = Math.max(top, originY + contentHeight + bottomMargin - height)
        contentY = Math.max(top, Math.min(end, originY + row * tileHeight - topMargin))
    }
    onCurrentIndexChanged: reveal(currentIndex)
    onCountChanged: {
        cancelDrag()
        if (count > 0 && currentIndex < 0)
            currentIndex = 0
    }

    // Drag-to-reorder / drag-to-group state (in 应用 › 收藏 with no query).
    property int dragFrom: -1
    property int dropAt: -1
    property point dragPoint: Qt.point(0, 0)
    property point dragGrip: Qt.point(0, 0)
    property point dragInView: Qt.point(-1, -1)
    function cancelDrag() {
        dragFrom = -1
        dropAt = -1
        dragGroupTarget = ""
        dragInView = Qt.point(-1, -1)
    }
    function slotAtPoint(vx, vy) {
        const col = Math.max(0, Math.min(columns - 1, Math.floor((vx - sideMargin) / tileWidth)))
        const row = Math.max(0, Math.floor((vy + contentY - originY) / tileHeight))
        return Math.max(0, Math.min(count - 1, row * columns + col))
    }
    Timer {
        id: dragScrollTimer
        interval: 260
        repeat: true
        readonly property real topY: grid.originY - grid.topMargin
        readonly property real endY: Math.max(topY, grid.originY + grid.contentHeight + grid.bottomMargin - grid.height)
        readonly property int direction: grid.dragFrom < 0 || grid.dragInView.y < 0 ? 0
            : grid.dragInView.y < 24 && grid.contentY > topY + 0.5 ? -1
            : grid.dragInView.y > grid.height - 24 && grid.contentY < endY - 0.5 ? 1 : 0
        running: direction !== 0
        onTriggered: {
            grid.contentY = Math.max(topY, Math.min(endY, grid.contentY + direction * grid.tileHeight))
            grid.dropAt = grid.slotAtPoint(grid.dragInView.x, grid.dragInView.y)
        }
    }

    function stopScrolling() { // as the rows' list has it (Main.qml): nothing here keeps moving
        wheelRest = 0
    }
    property real wheelRest: 0
    WheelHandler {
        target: null
        acceptedModifiers: Qt.NoModifier
        onWheel: (event) => {
            if (grid.nameTip)
                grid.nameTip.dismiss()
            grid.wheelRest += event.angleDelta.y
            const steps = grid.wheelRest > 0 ? Math.floor(grid.wheelRest / 120) : Math.ceil(grid.wheelRest / 120)
            if (steps === 0)
                return
            grid.wheelRest -= steps * 120
            const top = grid.originY - grid.topMargin
            const end = Math.max(top, grid.originY + grid.contentHeight + grid.bottomMargin - grid.height)
            grid.contentY = Math.max(top, Math.min(end, grid.contentY - steps * grid.tileHeight))
        }
    }

    // The tile under the mouse; asked again as the tiles move under it.
    readonly property AppTile pointed: area.containsMouse && count > 0 && dragFrom < 0
        ? itemAt(area.mouseX + contentX, area.mouseY + contentY) : null
    onPointedChanged: offerTip()

    // The whole name of the tile under the mouse, where it is cut off.
    property AppTile tipped: null
    function offerTip() {
        if (!nameTip)
            return
        const tile = pointed
        if (tile && tile.label.truncated && !area.pressed && !area.overStar && dragFrom < 0) {
            tipped = tile
            nameTip.offer(tile, tile.label, {
                name: tile.name, folder: tile.folder, path: tile.path, onDisk: false,
                at: area.mapToGlobal(area.mouseX, area.mouseY)
            })
        } else if (tipped) {
            nameTip.withdraw(tipped)
            tipped = null
        }
    }
    function dropTip(tile) {
        if (nameTip && tile && nameTip.source === tile)
            nameTip.dismiss()
    }

    // Vertically on whole device pixels (see the rows'): what to add to a `y` of the tiles.
    function offPixel(y) {
        const deviceY = (viewY + y - contentY) * dpr
        return (Math.round(deviceY) - deviceY) / dpr
    }

    Rectangle { // the tile under the mouse
        readonly property AppTile tile: grid.pointed !== grid.currentItem ? grid.pointed : null
        objectName: "appsGridHover"
        parent: grid.contentItem // scrolls with the tiles, under them (the view gives those a z of 1)
        visible: tile !== null
        x: (tile?.x ?? 0) + 2
        y: (tile ? tile.y + tile.offPixel : 0) + 2
        width: grid.tileWidth - 4
        height: grid.tileHeight - 4
        radius: Theme.largeControlRadius
        color: Theme.hover
    }
    Rectangle { // the current one
        readonly property AppTile tile: grid.currentItem
        objectName: "appsGridCurrent"
        parent: grid.contentItem
        visible: tile !== null
        x: (tile?.x ?? 0) + 2
        y: (tile ? tile.y + tile.offPixel : 0) + 2
        width: grid.tileWidth - 4
        height: grid.tileHeight - 4
        radius: Theme.largeControlRadius
        color: Theme.selection

        Rectangle { // accent pill, as on the current row
            anchors.horizontalCenter: parent.horizontalCenter
            y: parent.height - 4
            width: 18
            height: 3
            radius: Theme.pillRadius(height)
            color: Theme.accentLine
        }
    }
    Rectangle { // drop target outline while dragging a favorite app tile
        readonly property AppTile targetTile: grid.dragFrom >= 0 && grid.dropAt >= 0 && grid.dropAt !== grid.dragFrom
            ? grid.itemAtIndex(grid.dropAt) : null
        objectName: "appsGridDropTarget"
        parent: grid.contentItem
        visible: targetTile !== null && grid.dragGroupTarget.length === 0
        x: (targetTile?.x ?? 0) + 2
        y: (targetTile ? targetTile.y + targetTile.offPixel : 0) + 2
        width: grid.tileWidth - 4
        height: grid.tileHeight - 4
        radius: Theme.largeControlRadius
        color: Theme.hover
        border.width: Theme.edge(grid.dpr)
        border.color: Theme.accent
    }

    MouseArea {
        id: area
        objectName: "appsGridArea"
        anchors.fill: parent // of the grid, not of what it scrolls: in front of the tiles
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        pressAndHoldInterval: 320
        cursorShape: grid.dragFrom >= 0 ? Qt.ClosedHandCursor : overStar ? Qt.PointingHandCursor : Qt.ArrowCursor
        readonly property bool overStar: grid.pointed !== null && onStar(Qt.point(mouseX, mouseY))
        property int from: -1 // the tile pressed
        property bool fromStar: false // ... on its star
        property bool wasHeld: false
        function tileAt(mouse) { return grid.indexAt(mouse.x + grid.contentX, mouse.y + grid.contentY) }
        // On a star that shows: a favorite's is there with no mouse over it too (a finger, a pen).
        function onStar(mouse): bool {
            const tile = grid.itemAtIndex(tileAt(mouse))
            if (!tile || tile.windowResult || !(tile.favorite || tile === grid.pointed))
                return false
            const x = mouse.x + grid.contentX - tile.x - grid.starX
            const y = mouse.y + grid.contentY - tile.y - tile.offPixel - grid.starY
            return x >= 0 && x < grid.starSize && y >= 0 && y < grid.starSize
        }
        onPositionChanged: (mouse) => {
            if (grid.dragFrom < 0) {
                grid.offerTip()
                return
            }
            const globalPt = mapToGlobal(mouse.x, mouse.y)
            const hit = grid.groupStrip && grid.groupStrip.visible ? grid.groupStrip.groupAtGlobal(globalPt.x, globalPt.y) : null
            if (hit !== null && hit.id.length > 0 && hit.id !== grid.launcher.appFavoriteGroup) {
                grid.dragGroupTarget = hit.id
                grid.dropAt = -1
                grid.dragInView = Qt.point(-1, -1)
            } else {
                grid.dragGroupTarget = ""
                grid.dragInView = Qt.point(mouse.x, mouse.y)
                grid.dropAt = grid.count > 1 ? grid.slotAtPoint(mouse.x, mouse.y) : -1
            }
            grid.dragPoint = Qt.point(mouse.x - grid.dragGrip.x, mouse.y - grid.dragGrip.y)
        }
        onPressed: (mouse) => {
            grid.dropTip(grid.tipped)
            wasHeld = false
            from = tileAt(mouse)
            fromStar = mouse.button === Qt.LeftButton && onStar(mouse)
            mouse.accepted = from >= 0
        }
        onPressAndHold: (mouse) => {
            if (mouse.button !== Qt.LeftButton || fromStar || from < 0 || !grid.canReorder)
                return
            const tile = grid.itemAtIndex(from)
            if (!tile)
                return
            grid.dropTip(grid.tipped)
            wasHeld = true
            grid.currentIndex = from
            grid.dragGrip = Qt.point(mouse.x - (tile.x - grid.contentX), mouse.y - (tile.y - grid.contentY))
            grid.dragPoint = Qt.point(tile.x - grid.contentX, tile.y - grid.contentY)
            grid.dragInView = Qt.point(mouse.x, mouse.y)
            grid.dragGroupTarget = ""
            grid.dropAt = from
            grid.dragFrom = from
        }
        onReleased: {
            if (grid.dragFrom < 0)
                return
            const dragIdx = grid.dragFrom
            const toIdx = grid.dropAt
            const targetGroup = grid.dragGroupTarget
            const tile = grid.itemAtIndex(dragIdx)
            const path = tile ? tile.path : ""
            grid.cancelDrag()
            if (targetGroup.length > 0 && path.length > 0) {
                grid.launcher.assignFavoriteGroup(path, targetGroup)
            } else if (toIdx >= 0 && toIdx !== dragIdx) {
                if (grid.launcher.moveAppFavorite(dragIdx, toIdx)) {
                    grid.currentIndex = toIdx
                    grid.reveal(toIdx)
                }
            }
        }
        onCanceled: grid.cancelDrag()
        onClicked: (mouse) => {
            if (wasHeld)
                return
            if (tileAt(mouse) !== from)
                return
            if (mouse.button === Qt.RightButton)
                grid.menuRequested(from, mapToGlobal(mouse.x, mouse.y))
            else if (!fromStar)
                grid.openRequested(from)
            else if (onStar(mouse))
                grid.toggleFavorite(grid.itemAtIndex(from))
        }
    }

    // Floating visual ghost of the dragged tile.
    Rectangle {
        id: dragGhost
        readonly property AppTile sourceTile: grid.dragFrom >= 0 ? grid.itemAtIndex(grid.dragFrom) : null
        visible: sourceTile !== null
        z: 10
        x: grid.dragPoint.x + 2
        y: grid.dragPoint.y + 2
        width: grid.tileWidth - 4
        height: grid.tileHeight - 4
        radius: Theme.largeControlRadius
        color: Theme.selection
        border.width: Theme.edge(grid.dpr)
        border.color: Theme.windowEdge
        opacity: grid.dragGroupTarget.length > 0 ? 0.65 : 0.92

        Image {
            readonly property real side: Math.round(grid.iconSize * grid.dpr) / grid.dpr
            x: (parent.width - grid.iconSize) / 2 + 1 / 64
            y: (Theme.metrics.level < 2 ? 8 : 10) + 1 / 64
            width: side
            height: side
            source: dragGhost.sourceTile ? dragGhost.sourceTile.icon : ""
            sourceSize.width: side
            sourceSize.height: side
            smooth: false
            asynchronous: true
            fillMode: Image.PreserveAspectFit
        }
        Text {
            x: 4
            y: Theme.metrics.level < 2 ? 52 : 56
            width: parent.width - 8
            horizontalAlignment: Text.AlignHCenter
            text: dragGhost.sourceTile ? dragGhost.sourceTile.name : ""
            textFormat: Text.PlainText
            color: Theme.text
            font.pixelSize: Theme.uiCaption
            font.preferTypoLineMetrics: true
            elide: Text.ElideRight
            wrapMode: Text.Wrap
            maximumLineCount: 2
        }
    }

    // The star's place in a tile.
    readonly property int starSize: 24
    readonly property int starX: tileWidth - starSize - 4
    readonly property int starY: 4

    function toggleFavorite(tile) {
        launcher.trigger(tile.index, tile.favorite ? Launcher.RemoveFavorite : Launcher.AddFavorite)
    }
    Item { // the star of the tile under the mouse: a favorite, or one click from it (`area` has its clicks)
        id: star
        readonly property AppTile tile: grid.pointed
        objectName: "appsGridStar"
        visible: tile !== null && !tile.windowResult
        x: tile ? tile.x - grid.contentX + grid.starX : 0
        y: tile ? tile.y + tile.offPixel - grid.contentY + grid.starY : 0
        width: grid.starSize
        height: grid.starSize
        Accessible.role: Accessible.Button
        Accessible.name: tile?.favorite ? qsTr("从收藏夹移除") : qsTr("加入收藏夹")
        Accessible.onPressAction: grid.toggleFavorite(tile)

        Glyph {
            anchors.centerIn: parent
            iconName: "star"
            filled: star.tile?.favorite ?? false
            size: 16
            color: filled ? Theme.accent : area.overStar ? Theme.text : Theme.subtext
        }
    }

    delegate: AppTile {
        id: tile
        width: grid.tileWidth
        height: grid.tileHeight
        dpr: grid.dpr
        iconSize: grid.iconSize
        offPixel: grid.offPixel(y)
        starShown: grid.pointed !== tile
        held: grid.dragFrom === index
        tileOpacity: held ? 0.3 : 1
        onOpened: grid.openRequested(index)
        onUnstarred: grid.toggleFavorite(tile)
        onPathChanged: grid.dropTip(tile)
        GridView.onPooled: {
            visible = false
            grid.dropTip(tile)
        }
        GridView.onReused: visible = true
        Component.onDestruction: grid.dropTip(tile)
    }
}
