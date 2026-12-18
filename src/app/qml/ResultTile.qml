pragma ComponentBehavior: Bound

import QtQuick
import WinShun

Item {
    id: tile

    required property int index
    required property string name
    required property var nameMatches
    required property string folder
    required property string path
    required property string icon
    required property string galleryThumbnail
    required property string size
    required property string modifiedDate
    required property bool isApp
    required property bool pluginFile // a plugin's row that stands for a file: dragged out as that file (GitHub #448)
    required property bool offline
    required property bool missing
    required property bool opened // opened from this list already, the same words searched for: tagged
    readonly property string openedTag: opened ? qsTranslate("ResultRow", "打开过") : ""
    readonly property bool startWsl: offline && /^\\\\wsl(?:\$|\.localhost)\\/i.test(path)
    readonly property bool draggable: (!isApp || pluginFile) && !offline && !missing
    required property bool selected
    property NameTip nameTip: null
    property real dpr: 1 // the window's, passed by the gallery (GitHub #111)
    readonly property bool current: GridView.isCurrentItem
    // The name's line, top and bottom: a rename's box goes beside it, never over it (GitHub #335).
    readonly property real nameTop: title.y
    readonly property real nameBottom: title.y + title.height
    readonly property var results: GridView.view ? GridView.view.model : null
    readonly property int selectedCount: results ? results.selectedCount : 0
    readonly property bool wantsTip: area.containsMouse && !area.pressed
    // The name or folder shown shortened (elidedHtml puts in a "…" of its own):
    // its tip comes with 外观 › 悬停提示 off too (NameTip).
    function countEllipses(s: string): int {
        let count = 0
        for (let at = s.indexOf("…"); at >= 0; at = s.indexOf("…", at + 1))
            ++count
        return count
    }
    readonly property bool cut: title.truncated || countEllipses(title.text) > countEllipses(name) || place.truncated
    signal clicked(int index, int modifiers)
    signal doubleClicked(int index, int modifiers)
    signal menuRequested(int index, point globalPos, int modifiers)
    signal dragRequested(int index)
    signal previewRequested(int index)
    signal hoverMoved(int index, point globalPos)

    Accessible.role: Accessible.ListItem
    Accessible.name: name
    Accessible.description: folder
    Accessible.selected: selected || current

    function dropTip() {
        if (nameTip && nameTip.source === tile)
            nameTip.dismiss()
    }
    function offerTip() {
        if (!nameTip)
            return
        if (!wantsTip) {
            nameTip.withdraw(tile)
            return
        }
        nameTip.offer(tile, title, {
            name: name, folder: folder, path: path, size: size, modified: modifiedDate,
            onDisk: !isApp && !offline && !missing, essential: cut, at: area.mapToGlobal(area.mouseX, area.mouseY)
        })
    }
    onWantsTipChanged: offerTip()
    onPathChanged: dropTip()
    GridView.onPooled: {
        tile.visible = false
        dropTip()
    }
    GridView.onReused: tile.visible = true
    Component.onDestruction: dropTip()

    Rectangle {
        anchors.fill: parent
        anchors.margins: 4
        radius: Theme.controlRadius
        color: tile.selected || (tile.current && tile.selectedCount === 0)
            ? Theme.selection : area.containsMouse ? Theme.hover : "transparent"
        border.width: tile.current ? Theme.edge(tile.dpr) : 0
        border.color: Theme.accent
    }

    Item {
        id: picture
        x: 12
        y: 12
        width: parent.width - 24
        height: Math.max(32, parent.height - 72)

        Image {
            anchors.centerIn: parent
            width: 48
            height: 48
            source: tile.icon
            sourceSize: Qt.size(48, 48)
            asynchronous: true
            visible: preview.status !== Image.Ready || preview.implicitWidth <= 0
        }
        Image {
            id: preview
            objectName: "fileGalleryThumbnail"
            anchors.fill: parent
            source: tile.galleryThumbnail
            sourceSize: Qt.size(picture.width, picture.height)
            fillMode: Image.PreserveAspectFit
            asynchronous: true
            smooth: true
            visible: status === Image.Ready && implicitWidth > 0
        }
    }
    Rectangle {
        id: openedChip
        objectName: "openedTag"
        visible: tile.openedTag.length > 0 && picture.width >= 40
        width: Math.min(Math.ceil(openedText.implicitWidth) + 12, Math.max(0, picture.width - 4))
        height: Math.ceil((openedText.implicitHeight + 2) * tile.dpr - 1e-6) / tile.dpr
        x: Math.round((picture.x + picture.width - width) * tile.dpr) / tile.dpr
        y: Math.round(picture.y * tile.dpr) / tile.dpr
        radius: Theme.pillRadius(height)
        color: Theme.card
        border.width: Theme.edge(tile.dpr)
        border.color: Theme.cardBorder

        Text {
            id: openedText
            x: 6
            width: Math.max(0, openedChip.width - 12)
            y: Math.round(((openedChip.height - height) / 2) * tile.dpr) / tile.dpr
            text: tile.openedTag
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: Theme.subtext
            font.pixelSize: Theme.uiCaption
            font.preferTypoLineMetrics: true
        }
    }
    Text {
        id: title
        x: 12
        y: picture.y + picture.height + 6
        width: parent.width - 24
        text: tile.results && tile.nameMatches.length > 0
            ? tile.results.elidedHtml(tile.name, tile.nameMatches, width, font, tile.results.highlightColor, tile.results.highlightWeight) : tile.name
        textFormat: tile.nameMatches.length > 0 ? Text.StyledText : Text.PlainText
        elide: Text.ElideMiddle
        horizontalAlignment: Text.AlignHCenter
        font.pixelSize: Theme.uiBody
        color: tile.missing || (tile.offline && !tile.startWsl) ? Theme.faint : Theme.text
    }
    Text {
        id: place
        x: title.x
        y: title.y + title.height + 3
        width: title.width
        text: tile.startWsl ? qsTr("打开时启动 WSL") : tile.offline ? qsTr("离线") : tile.missing ? qsTr("已不存在") : tile.folder
        textFormat: Text.PlainText
        elide: Text.ElideMiddle
        horizontalAlignment: Text.AlignHCenter
        font.pixelSize: Theme.uiCaption
        color: Theme.subtext
    }
    MouseArea {
        id: area
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.MiddleButton | Qt.RightButton
        property point pressedAt
        property bool draggedOut: false
        property int dragButton: Qt.NoButton // the button that pressed, which drags
        onPressed: mouse => {
            tile.dropTip()
            draggedOut = false
            pressedAt = Qt.point(mouse.x, mouse.y)
            dragButton = mouse.button
            // The right button too: Explorer then asks what to do with the drop (#338).
            preventStealing = (mouse.button & (Qt.LeftButton | Qt.RightButton)) !== 0 && tile.draggable
                && mouse.source === Qt.MouseEventNotSynthesized
        }
        onPositionChanged: mouse => {
            if (!pressed) {
                tile.offerTip()
                tile.hoverMoved(tile.index, mapToGlobal(mouse.x, mouse.y))
            } else if (preventStealing && !draggedOut && (mouse.buttons & dragButton)
                && Math.hypot(mouse.x - pressedAt.x, mouse.y - pressedAt.y) >= Application.styleHints.startDragDistance) {
                draggedOut = true
                tile.dragRequested(tile.index)
            }
        }
        onWheel: wheel => { tile.dropTip(); wheel.accepted = false }
        onClicked: mouse => {
            if (draggedOut)
                return
            if (mouse.button === Qt.RightButton)
                tile.menuRequested(tile.index, mapToGlobal(mouse.x, mouse.y), mouse.modifiers)
            else if (mouse.button === Qt.MiddleButton)
                tile.previewRequested(tile.index)
            else
                tile.clicked(tile.index, mouse.modifiers)
        }
        onDoubleClicked: mouse => {
            if (mouse.button === Qt.LeftButton && !draggedOut)
                tile.doubleClicked(tile.index, mouse.modifiers)
            else if (mouse.button === Qt.MiddleButton)
                tile.previewRequested(tile.index)
        }
    }
}
