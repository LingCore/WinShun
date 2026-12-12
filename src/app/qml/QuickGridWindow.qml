pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import WinShun

// Detached non-activating N×N Quick Grid panel beside the main launcher.
// Reuses WinShun's native Theme, Backdrop/Mica, NameTip, and ContextMenu
// without ever taking keyboard focus away from the search box.
Window {
    id: window

    required property QuickGridController grid
    required property Launcher launcher
    required property WindowFrame frame

    readonly property real dpr: Screen.devicePixelRatio
    readonly property int pad: 10
    readonly property int gap: 6

    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.WindowDoesNotAcceptFocus
    color: Theme.backdrop && SystemTheme.materials ? "transparent" : Theme.background
    title: qsTr("九宫格")
    visible: false

    onVisibleChanged: {
        if (!visible)
            tileTip.dismiss()
    }

    Connections {
        target: window.grid
        function onTooltipDismissRequested() {
            tileTip.dismiss()
        }
    }

    NameTip {
        id: tileTip
        host: window.launcher

        function ensureRaised() {
            if (tileTip.visible && window.visible)
                window.grid.raiseTooltip(tileTip)
        }

        onVisibleChanged: {
            if (visible)
                ensureRaised()
        }
        onSourceChanged: {
            if (visible && source !== null)
                Qt.callLater(ensureRaised)
        }
    }

    GridLayout {
        id: gridLayout
        anchors.fill: parent
        anchors.margins: window.pad
        columns: window.grid.model.columns
        rows: window.grid.model.rows
        columnSpacing: window.gap
        rowSpacing: window.gap
        uniformCellWidths: true
        uniformCellHeights: true

        Repeater {
            model: window.grid.model

            delegate: Item {
                id: tile

                required property int slot
                required property string itemKey
                required property string name
                required property string path
                required property string target
                required property string iconUrl
                required property string kind
                required property bool pinned
                required property bool available
                required property bool empty
                required property int useCount

                readonly property int tileSide: Math.max(1, Math.floor(Math.min(width, height)))
                // Apps have distinct logos (icon-only by default); folders and files need names to tell apart.
                readonly property bool isAppKind: tile.kind === "desktopApp" || tile.kind === "packagedApp" || tile.kind === "shortcut"
                readonly property bool showLabel: (window.grid.store.showNames || !isAppKind) && tileSide >= 44
                // Uniform 4-DIP-aligned icon size across ALL tiles (40 DIP at standard 68x68)
                // so folders stay dead-centered and perfectly aligned with neighboring app logos.
                readonly property int iconSize: Math.max(20, Math.min(40, 4 * Math.round(tileSide * 0.56 / 4)))
                // Even DIP size (12 DIP default) avoids half-pixel metrics at 150% DPI.
                readonly property int labelFontSize: Math.min(Theme.uiCaption, Math.max(12, 2 * Math.floor(tileSide * 0.09)))
                readonly property string displayPath: target.length > 0 ? target : path

                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 36
                Layout.minimumHeight: 36

                // Filled square tile card: native Win11 surface + hairline border
                Hook {
                    id: tileSurface
                    visible: !tile.empty
                    anchors.fill: parent
                    part: Theme.keySurface
                    hovered: tileArea.containsMouse && !tile.empty
                    pressed: tileArea.pressed && tileArea.pressedButtons === Qt.LeftButton && !tile.empty
                    flat: false
                    corner: Theme.cardRadius
                    dpr: window.dpr
                }

                // Subtle recessed square placeholder for empty slots so all squares stay crisp & balanced
                Rectangle {
                    visible: tile.empty
                    anchors.fill: parent
                    radius: Theme.cardRadius
                    color: tileArea.containsMouse
                        ? Theme.hover
                        : (Theme.dark ? Qt.rgba(1, 1, 1, 0.025) : Qt.rgba(0, 0, 0, 0.022))
                    border.width: Theme.edge(window.dpr)
                    border.color: tileArea.containsMouse ? Theme.controlBorder : Theme.divider
                }

                // 1:1 physical-pixel icon blit matching ResultRow / FavoriteTiles / AppsGrid
                // (sourceSize is in logical pixels — Qt multiplies by DPR once; smooth:false + 1/64 offset avoids D3D11 half-pixel blur).
                Image {
                    readonly property int pixels: Math.round(tile.iconSize * window.dpr)
                    readonly property real yShift: tile.showLabel ? 3 : 0

                    visible: !tile.empty
                    x: Theme.snap(gridLayout.x + tile.x + (tile.width - width) / 2, window.dpr) - gridLayout.x - tile.x + 1 / 64
                    y: Theme.snap(gridLayout.y + tile.y + (tile.height - height) / 2 - yShift, window.dpr) - gridLayout.y - tile.y + 1 / 64
                    width: pixels / window.dpr
                    height: pixels / window.dpr
                    source: tile.iconUrl
                    sourceSize.width: pixels / window.dpr
                    sourceSize.height: pixels / window.dpr
                    asynchronous: true
                    smooth: false
                    fillMode: Image.PreserveAspectFit
                    opacity: tile.available ? 1.0 : 0.42
                }

                // Full-width flush bottom ticker bar (TV lower-third style) built into the card's bottom edge
                Rectangle {
                    id: labelBadge
                    readonly property real inset: Theme.edge(window.dpr)
                    readonly property real innerRadius: Math.max(0, Theme.cardRadius - inset)

                    visible: !tile.empty && tile.showLabel
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.leftMargin: inset
                    anchors.rightMargin: inset
                    anchors.bottomMargin: inset
                    height: Theme.snapUp(Math.min(tile.height - 16, label.implicitHeight + 5), window.dpr)
                    topLeftRadius: 0
                    topRightRadius: 0
                    bottomLeftRadius: innerRadius
                    bottomRightRadius: innerRadius
                    color: Theme.dark ? Qt.rgba(0.0, 0.0, 0.0, 0.58) : Qt.rgba(0.12, 0.14, 0.17, 0.54)

                    Text {
                        id: label
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.leftMargin: 4
                        anchors.rightMargin: 4
                        y: {
                            const origin = gridLayout.y + tile.y + labelBadge.y
                            const localY = (labelBadge.height - height) / 2
                            return Theme.snap(origin + localY + baselineOffset, window.dpr) - origin - baselineOffset
                        }
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        text: tile.name
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                        maximumLineCount: tile.tileSide >= 54 ? 2 : 1
                        lineHeight: 1.08
                        color: "#FFFFFF"
                        opacity: tile.available ? 1.0 : 0.65
                        font.pixelSize: tile.labelFontSize
                        font.weight: Font.Normal
                        font.preferTypoLineMetrics: true
                    }
                }

                // Small pin badge in top-right corner for manually pinned slots
                Glyph {
                    visible: !tile.empty && tile.pinned
                    anchors.top: tile.top
                    anchors.right: tile.right
                    anchors.topMargin: 4
                    anchors.rightMargin: 4
                    glyph: "ph:push-pin"
                    size: 10
                    color: Theme.accent
                    opacity: tile.available ? 0.9 : 0.45
                }

                MouseArea {
                    id: tileArea
                    anchors.fill: parent
                    hoverEnabled: true
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    cursorShape: tile.empty ? Qt.ArrowCursor : Qt.PointingHandCursor

                    property string pressedKey: ""
                    property bool dismissedMenuOnPress: false

                    onPressed: (mouse) => {
                        tileTip.dismiss()
                        dismissedMenuOnPress = false
                        if (mouse.button === Qt.LeftButton && window.grid.menuOpen) {
                            window.grid.closeMenu()
                            dismissedMenuOnPress = true
                            pressedKey = ""
                            return
                        }
                        pressedKey = tile.empty ? "" : tile.itemKey
                    }

                    onClicked: (mouse) => {
                        tileTip.dismiss()
                        if (dismissedMenuOnPress) {
                            dismissedMenuOnPress = false
                            return
                        }
                        if (mouse.button === Qt.RightButton) {
                            const gp = tileArea.mapToGlobal(mouse.x, mouse.y)
                            window.grid.openMenu(tile.slot, gp.x, gp.y)
                        } else if (mouse.button === Qt.LeftButton && !tile.empty && !window.grid.doubleClickToOpen) {
                            if (pressedKey.length > 0 && pressedKey === tile.itemKey)
                                window.grid.activate(tile.slot, pressedKey)
                        }
                    }

                    onDoubleClicked: (mouse) => {
                        if (dismissedMenuOnPress) {
                            dismissedMenuOnPress = false
                            return
                        }
                        if (mouse.button === Qt.LeftButton && !tile.empty && window.grid.doubleClickToOpen) {
                            tileTip.dismiss()
                            if (pressedKey.length > 0 && pressedKey === tile.itemKey)
                                window.grid.activate(tile.slot, pressedKey)
                        }
                    }

                    onPositionChanged: (mouse) => {
                        if (tile.empty) {
                            tileTip.withdraw(tile)
                            return
                        }
                        const gp = tileArea.mapToGlobal(mouse.x, mouse.y)
                        const meta = tile.useCount > 0
                            ? qsTr("已打开 %1 次").arg(tile.useCount)
                            : (tile.pinned ? qsTr("已固定") : "")
                        const folderText = tile.available
                            ? (meta.length > 0 && tile.displayPath.length > 0
                                ? tile.displayPath + " · " + meta
                                : (tile.displayPath.length > 0 ? tile.displayPath : meta))
                            : qsTr("项目不可用或已卸载")
                        tileTip.offer(tile, tile.showLabel ? label : tile, {
                            name: tile.name,
                            folder: folderText,
                            path: tile.displayPath,
                            onDisk: false,
                            at: gp,
                            essential: !tile.showLabel || label.truncated || !tile.available
                        })
                    }

                    onExited: tileTip.withdraw(tile)
                }
            }
        }
    }
}
