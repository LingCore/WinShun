import QtQuick
import WinShun

// One app in 应用's grid (AppsGrid): its icon and, under it, its name. Some
// forty are made at once as the grid comes up, so a tile has no more than
// that; what only one of them shows at a time, or takes, is the grid's own.
Item {
    id: tile

    required property int index
    required property string name
    required property string folder
    required property string path
    required property string icon
    required property bool favorite
    required property bool windowResult
    required property bool trayResult // 运行: an app in the tray, with no window (Enter starts it)
    property real dpr: 1 // the window's, passed by the grid
    property int iconSize: 40
    property real offPixel: 0 // to whole device pixels, vertically (AppsGrid.offPixel)
    property bool starShown: true // a favorite's; not while the grid's own star is there
    property bool held: false // being dragged to reorder or move into a favorite group
    property real tileOpacity: 1
    readonly property alias label: appLabel
    signal opened()
    signal unstarred()

    opacity: tileOpacity
    transform: Translate { y: tile.offPixel }
    Accessible.role: Accessible.Button
    Accessible.name: tile.trayResult ? qsTranslate("AppsGrid", "%1，在托盘里").arg(tile.name) : tile.name
    Accessible.onPressAction: tile.opened()

    Image { // as a row's icon (ResultRow.qml): its own pixels, unsmoothed
        readonly property real side: Math.round(tile.iconSize * tile.dpr) / tile.dpr

        x: (tile.width - tile.iconSize) / 2 + 1 / 64
        y: (Theme.metrics.level < 2 ? 10 : 12) + 1 / 64
        width: side
        height: side
        source: tile.icon
        sourceSize.width: side
        sourceSize.height: side
        smooth: false
        asynchronous: true
        fillMode: Image.PreserveAspectFit
    }
    Text {
        id: appLabel
        x: 6
        y: Theme.metrics.level < 2 ? 54 : 58
        width: tile.width - 12
        horizontalAlignment: Text.AlignHCenter
        text: tile.name
        textFormat: Text.PlainText
        color: Theme.text
        font.pixelSize: Theme.uiCaption
        font.preferTypoLineMetrics: true
        elide: Text.ElideRight
        wrapMode: Text.Wrap
        maximumLineCount: 2
    }
    Loader { // the marks few tiles have
        active: tile.trayResult || (tile.favorite && !tile.windowResult)
        anchors.fill: parent
        sourceComponent: Item {
            Glyph { // 在托盘里: no window to switch to, the program is started (and brings its own up)
                x: 8
                y: 8
                visible: tile.trayResult
                iconName: "tray-arrow-down"
                size: 16
            }
            Glyph {
                x: tile.width - width - 8
                y: 8
                visible: tile.favorite && !tile.windowResult && tile.starShown
                iconName: "star"
                filled: true
                size: 16
                color: Theme.accent
                Accessible.role: Accessible.Button
                Accessible.name: qsTranslate("AppsGrid", "从收藏夹移除")
                Accessible.onPressAction: tile.unstarred()
            }
        }
    }
}
