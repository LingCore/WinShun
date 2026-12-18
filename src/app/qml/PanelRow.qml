pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// One row of the search panel (Panel.qml): a line in columns, as a file
// manager lists files: icon and name, the folder it is in (an app: where it
// comes from), its size, when it was last written; in 内容 also the matching
// line with its place in the file, a column of its own so that the path stays
// a path and files of one name can be told apart. The columns' places come
// from the panel (its header shows them). Clicks, the menu, dragging out and the selection work as on a
// ResultRow; the buttons a ResultRow shows are the menu's here.
Item {
    id: row

    required property int index
    required property string name
    required property string nameHtml
    required property var nameMatches
    required property string folder
    required property var folderMatches
    required property string path
    required property bool isDir
    required property string icon
    required property string thumbnail // a picture's, video's, PDF's; "" for none (see ResultRow)
    required property string snippetHtml
    required property int line
    required property string location
    required property bool isApp
    required property bool place
    required property bool web
    required property bool plugin
    required property bool pluginFile // ... that stands for a file: dragged out as that file (GitHub #448)
    readonly property bool draggable: (!isApp || pluginFile) && !offline && !missing
    required property string source
    required property bool selected
    required property string size // "1.2 MB"; empty for a folder, an app, or not known
    required property string modifiedDate // "2026-10-14 14:32"; empty when not known
    required property string createdDate
    required property string typeName
    required property string folderName
    required property bool offline
    required property bool missing
    required property bool empty // a folder with nothing in it, a file of 0 bytes (GitHub #391)
    required property bool opened // opened from this list already, the same words searched for: tagged
    required property bool favorite
    required property bool recent
    readonly property string emptyTag: !empty ? "" : isDir ? qsTranslate("ResultRow", "空文件夹") : qsTranslate("ResultRow", "空文件")
    readonly property string openedTag: opened ? qsTranslate("ResultRow", "打开过") : ""
    readonly property string fullNameTag: !opened ? emptyTag : emptyTag.length > 0 ? qsTranslate("ResultRow", "打开过 · %1").arg(emptyTag) : openedTag
    // Where the columns start and how wide they are (Panel.qml's header).
    property bool narrowMode: false
    property var columns: []
    property var columnLayout: ({})
    function columnX(id) { return columnLayout[id] ? columnLayout[id].x + 12 : 0 }
    function columnWidth(id) { return columnLayout[id] ? columnLayout[id].width - 24 : 0 }
    readonly property real nameX: narrowMode ? 12 : columnX("name")
    readonly property real pathX: narrowMode ? 0 : columnX("path")
    readonly property real nameWidth: narrowMode ? Math.max(0, row.width - 24) : columnWidth("name")
    readonly property real pathWidth: narrowMode ? 0 : columnWidth("path")
    readonly property real matchX: narrowMode ? 0 : columnX("match")
    readonly property real matchWidth: narrowMode ? 0 : columnWidth("match")
    property NameTip nameTip: null // the window's tip for a name or folder cut short

    readonly property bool current: ListView.isCurrentItem
    // Where the name starts: a rename's box has its text there, on the row below (GitHub #335).
    readonly property real nameLeft: title.x
    readonly property int selectedCount: ListView.view && ListView.view.model ? ListView.view.model.selectedCount : 0
    readonly property var results: ListView.view ? ListView.view.model : null
    // The window's device pixel ratio, passed by the panel: one Screen
    // attached object for all the rows (GitHub #111).
    property real dpr: 1
    // The style's own icon for a file's kind (Theme.typeIcon; null: the
    // system's). Apps, programs and links always keep the system's.
    readonly property string typeKind: Theme.typeIcon === null || isApp ? "" : isDir ? "folder" : SearchKeys.fileKind(path)
    readonly property bool styledIcon: typeKind.length > 0

    signal clicked(int index, int modifiers)
    signal doubleClicked(int index, int modifiers) // as ResultRow's
    signal menuRequested(int index, point globalPos, int modifiers)
    signal dragRequested(int index)
    signal previewRequested(int index) // as ResultRow's
    signal hoverMoved(int index, point globalPos)

    function onPixel(y) { return Math.round(y * row.dpr) / row.dpr }
    function upToPixel(y) { return Math.ceil(y * row.dpr - 1e-6) / row.dpr }

    // As ResultRow's: the whole name and folder (NameTip) when either is cut.
    function cut(shown: string, whole: string): bool {
        let a = 0
        for (let i = shown.indexOf("…"); i >= 0; i = shown.indexOf("…", i + 1))
            ++a
        if (a === 0)
            return false
        let b = 0
        for (let j = whole.indexOf("…"); j >= 0; j = whole.indexOf("…", j + 1))
            ++b
        return a > b
    }
    readonly property bool nameCut: title.truncated || cut(title.text, name)
    readonly property bool folderCut: pathWidth > 0 && folderText.truncated
    readonly property bool wantsTip: nameTip !== null && area.containsMouse && !area.pressed
                                     && (narrowMode ? (nameCut || folder.length > 0)
                                                    : ((nameCut || folderCut)
                                                       && ((area.mouseX >= nameX && area.mouseX < nameX + nameWidth)
                                                           || (area.mouseX >= pathX && area.mouseX < pathX + pathWidth))))
    onWantsTipChanged: offerTip()
    function offerTip() {
        if (!nameTip)
            return
        if (!wantsTip) {
            nameTip.withdraw(row)
            return
        }
        nameTip.offer(row, title, {
            name: name, folder: folder, path: path, size: size, modified: modifiedDate,
            onDisk: !isApp && !offline && !missing, at: area.mapToGlobal(area.mouseX, area.mouseY)
        })
    }
    function dropTip() {
        if (nameTip && nameTip.source === row)
            nameTip.dismiss()
    }
    onPathChanged: dropTip() // delegate reused for another result
    ListView.onPooled: dropTip()
    Component.onDestruction: dropTip()

    // The current row's highlight is the panel's list's own (one for all the
    // rows, Panel.qml); this one is under the others the mouse is on or that
    // are chosen: made the first time it shows, then only hidden (rows pass
    // under a still mouse while the list scrolls, docs/pitfalls.md).
    Hook {
        anchors.fill: parent
        anchors.leftMargin: Theme.rowInset
        anchors.rightMargin: Theme.rowInset
        visible: !row.current && (row.selected || area.containsMouse)
        lazy: true
        part: Theme.rowHighlight
        selected: row.selected
        hovered: area.containsMouse
        role: "panel"
        dpr: row.dpr
    }

    Image { // 20 logical pixels: 30 device pixels at 150 %, its own pixels unsmoothed as the box's icons
        id: iconImage

        readonly property real dpr: row.dpr
        readonly property int pixels: Math.round(20 * dpr)

        visible: !row.styledIcon && !thumbnailImage.ready
        x: row.nameX + 1 / 64
        y: row.onPixel((row.height - height) / 2) + 1 / 64
        width: pixels / dpr
        height: pixels / dpr
        opacity: row.offline || row.missing ? 0.6 : 1
        source: row.styledIcon ? "" : row.icon
        sourceSize.width: pixels / dpr
        sourceSize.height: pixels / dpr
        smooth: false
        asynchronous: true
        fillMode: Image.PreserveAspectFit
    }
    IconStandIn {
        picture: iconImage
        iconName: row.isApp ? "app-window" : row.isDir ? "folder" : "file"
    }
    Loader { // the style's own file icon (none in fluent: the system's above)
        x: iconImage.x
        y: iconImage.y
        width: iconImage.width
        height: iconImage.height
        opacity: iconImage.opacity
        active: row.styledIcon && !thumbnailImage.ready
        sourceComponent: Hook {
            part: Theme.typeIcon
            kind: row.typeKind
            size: iconImage.width
            hueIndex: row.typeKind === "folder" ? -2 : -1
            dpr: row.dpr
        }
    }
    Item { // a picture's, video's, PDF's thumbnail over the icon, a little larger: the densest rows are 30 high
        x: row.onPixel(row.nameX - 2)
        y: row.onPixel((row.height - height) / 2)
        width: 24
        height: 24
        opacity: iconImage.opacity

        FileThumbnail {
            id: thumbnailImage
            objectName: "panelThumbnail"
            dpr: row.dpr
            source: row.thumbnail
        }
    }

    readonly property real nameAreaWidth: Math.max(0, row.nameWidth - 28)
    readonly property real nameTagGap: 8
    readonly property real minNameWidth: Math.min(nameAreaWidth, Math.max(88, Math.floor(nameAreaWidth * 0.42)))
    readonly property real nameTagMaxWidth: Math.max(0, nameAreaWidth - minNameWidth - nameTagGap)
    TextMetrics {
        id: fullTagMetrics
        font.pixelSize: Theme.uiCaption
        text: row.opened && row.emptyTag.length > 0 ? row.fullNameTag : ""
    }
    // Keep the filename readable first: when both 打开过 and 空文件/空文件夹 apply
    // but the combined pill does not fit the column's tag budget (e.g. English/Russian
    // at default width), show the primary 打开过 pill instead of crushing the filename.
    readonly property string nameTag: row.opened && row.emptyTag.length > 0
        && Math.ceil(fullTagMetrics.advanceWidth) + 12 > nameTagMaxWidth ? row.openedTag : row.fullNameTag
    readonly property bool showNameTag: row.nameTag.length > 0 && nameTagMaxWidth >= 36
    readonly property real nameTagRoom: showNameTag ? Math.min(Math.ceil(emptyText.implicitWidth) + 12, nameTagMaxWidth) + nameTagGap : 0
    readonly property real nameRoom: Math.max(0, nameAreaWidth - nameTagRoom)

    Text { // the name, shortened around its matches
        id: title
        objectName: "panelRowTitle"
        x: row.nameX + 28
        width: Math.min(implicitWidth, row.nameRoom)
        y: row.narrowMode ? row.onPixel(row.height / 2 - height) : row.onPixel((row.height - height) / 2)
        opacity: row.offline || row.missing ? 0.6 : 1
        readonly property string renderedText: row.results && !row.isApp // the end kept, matches or none (see ResultRow)
              ? row.results.elidedHtml(row.name, row.nameMatches, row.nameRoom, font, row.results.highlightColor, row.results.highlightWeight)
              : row.nameHtml
        text: renderedText
        textFormat: renderedText.indexOf("<") < 0 && renderedText.indexOf("&") < 0 ? Text.PlainText : Text.StyledText
        elide: Text.ElideRight
        maximumLineCount: 1
        color: Theme.text
        font.pixelSize: Theme.uiTitle
        font.preferTypoLineMetrics: row.narrowMode
    }
    Rectangle {
        id: emptyChip
        objectName: "emptyTag"
        visible: row.showNameTag
        x: row.onPixel(title.x + title.width + row.nameTagGap)
        y: row.onPixel(title.y + (title.height - height) / 2)
        width: Math.min(Math.ceil(emptyText.implicitWidth) + 12, row.nameTagMaxWidth)
        height: row.upToPixel(emptyText.implicitHeight) + 2
        radius: Theme.pillRadius(height)
        color: Theme.tagFill

        Text {
            id: emptyText
            x: 6
            width: Math.max(0, emptyChip.width - 12)
            y: row.onPixel((emptyChip.height - height) / 2)
            text: row.nameTag
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: Theme.subtext
            font.pixelSize: Theme.uiCaption
            font.preferTypoLineMetrics: true
        }
    }
    Text { // compact subtitle in narrow file list mode: location + parent folder
        id: narrowSub
        objectName: "panelNarrowSub"
        visible: row.narrowMode && text.length > 0
        x: row.nameX + 28
        width: Math.max(0, row.nameWidth - 28)
        y: row.onPixel(row.height / 2 + 2)
        text: row.location.length > 0
            ? (row.folderName.length > 0 ? row.location + " · " + row.folderName : row.location)
            : row.folderName
        textFormat: Text.PlainText
        elide: Text.ElideRight
        maximumLineCount: 1
        color: Theme.faint
        font.pixelSize: Theme.uiCaption
        font.preferTypoLineMetrics: true
    }

    // The folder (an app: its origin), always from its start and cut off at its end, whatever was
    // searched for: a column's rows are read and sorted by their start, and the words found in a
    // folder only stand out in the part that shows (a double click on the separator, or the tip,
    // gives the rest). The small box's second line (ResultRow) still shortens around them.
    Text {
        id: folderText
        objectName: "panelPathText"
        readonly property bool marked: row.folderMatches.length > 0 && row.results !== null
        visible: row.pathWidth > 0
        x: row.pathX
        width: Math.max(0, row.pathWidth)
        y: row.onPixel((row.height - height) / 2)
        text: marked ? row.results.highlightedHtml(row.folder, row.folderMatches, row.results.highlightColor, row.results.highlightWeight)
            : row.folder
        textFormat: marked ? Text.StyledText : Text.PlainText
        elide: Text.ElideRight
        maximumLineCount: 1
        color: Theme.subtext
        font.pixelSize: Theme.uiBody
    }

    // 内容: where in the file ("第 3 行", "Sheet1 第 206 行"), then the line with the words in it.
    Text {
        id: placeText
        objectName: "panelMatchPlace"
        visible: row.matchWidth > 0 && row.location.length > 0
        x: row.matchX
        // A long sheet's name must not push its line out.
        width: Math.min(implicitWidth, row.matchWidth * 0.5)
        y: row.onPixel((row.height - height) / 2)
        text: row.location
        textFormat: Text.PlainText
        elide: Text.ElideRight
        color: Theme.faint
        font.pixelSize: Theme.uiBody
    }
    Text {
        id: matchText
        objectName: "panelMatchText"
        visible: row.matchWidth > 0
        x: row.matchX + (placeText.visible ? placeText.width + 8 : 0)
        width: Math.max(0, row.matchWidth - (placeText.visible ? placeText.width + 8 : 0))
        y: row.onPixel((row.height - height) / 2)
        text: row.snippetHtml
        textFormat: Text.StyledText
        elide: Text.ElideRight
        maximumLineCount: 1
        color: Theme.subtext
        font.pixelSize: Theme.uiBody
    }

    Repeater {
        model: row.columns
        delegate: Text {
            required property var modelData
            readonly property string columnId: modelData.id
            visible: !row.narrowMode && columnId !== "name" && columnId !== "path" && columnId !== "match"
            x: row.columnX(columnId)
            width: Math.max(0, row.columnWidth(columnId))
            y: row.onPixel((row.height - height) / 2)
            horizontalAlignment: columnId === "size" ? Text.AlignRight : Text.AlignLeft
            text: {
                switch (columnId) {
                case "size":
                    return row.plugin ? row.size
                        : row.isApp ? ""
                        : row.offline ? qsTr("离线") : row.missing ? qsTr("已不存在") : row.size
                case "modified": return row.modifiedDate
                case "created": return row.createdDate
                case "type": return row.typeName
                case "folder": return row.folderName
                case "source": return row.source
                default: return ""
                }
            }
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: Theme.subtext
            font.pixelSize: Theme.uiBody
            font.features: columnId === "size" || columnId === "modified" || columnId === "created" ? ({ "tnum": 1 }) : ({})
        }
    }

    MouseArea {
        id: area

        // As ResultRow: held and moved past the drag distance, the file is
        // dragged out of the window.
        property point pressedAt: Qt.point(0, 0)
        property bool draggedOut: false
        property int dragButton: Qt.NoButton // the button that pressed, which drags

        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.MiddleButton | Qt.RightButton
        onPressed: (mouse) => {
            if (row.nameTip)
                row.nameTip.dismiss()
            draggedOut = false
            pressedAt = Qt.point(mouse.x, mouse.y)
            dragButton = mouse.button
            // The right button too: Explorer then asks what to do with the drop (#338).
            preventStealing = (mouse.button & (Qt.LeftButton | Qt.RightButton)) !== 0 && row.draggable
                              && mouse.source === Qt.MouseEventNotSynthesized
        }
        // The wheel hides the tip even where the list does not scroll (Windows' own tips do);
        // passed on, so the list still scrolls.
        onWheel: (wheel) => {
            if (row.nameTip)
                row.nameTip.dismiss()
            wheel.accepted = false
        }
        onPositionChanged: (mouse) => {
            if (!pressed) { // moved: a tip dismissed (a key, a scroll) may come again
                row.offerTip()
                row.hoverMoved(row.index, area.mapToGlobal(mouse.x, mouse.y))
                return
            }
            if (!preventStealing || draggedOut || !(mouse.buttons & dragButton))
                return
            if (Math.hypot(mouse.x - pressedAt.x, mouse.y - pressedAt.y) < Application.styleHints.startDragDistance)
                return
            draggedOut = true
            row.dragRequested(row.index) // returns once it was let go
        }
        onClicked: (mouse) => {
            if (draggedOut)
                return
            if (mouse.button === Qt.RightButton)
                row.menuRequested(row.index, area.mapToGlobal(mouse.x, mouse.y), mouse.modifiers)
            else if (mouse.button === Qt.MiddleButton)
                row.previewRequested(row.index)
            else
                row.clicked(row.index, mouse.modifiers)
        }
        onDoubleClicked: (mouse) => {
            if (mouse.button === Qt.LeftButton)
                row.doubleClicked(row.index, mouse.modifiers)
            else if (mouse.button === Qt.MiddleButton) // a second middle click, as quick: closes again
                row.previewRequested(row.index)
        }
    }
}
