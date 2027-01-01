import QtQuick
import WinShun

// One clipboard history entry: what it is (a picture's thumbnail, a file's
// icon, a colour's swatch, or a sign for text and links), its first line
// (or where the query matched), where it came from and when. A click
// shows it in the preview; its paste button or a double click pastes it
// (ClipboardPage.qml). Set to, a click copies it instead (clickAction
// "copy"), or pastes it ("paste", as in Windows' own history), and that
// button then shows the preview. The first nine have a separate number column that
// pastes them (Alt+1…); picked rows show the order they will be pasted in;
// the current and the hovered row show buttons: paste, pin, delete.
Item {
    id: row

    required property int index
    required property int clipId
    required property int kind // ClipKind: 0 text, 1 link, 2 path, 3 files, 4 image
    required property string title
    required property string detail
    required property string icon
    required property string image
    required property string swatch
    required property int order // picked: 1, 2, ...
    required property string groupName
    required property bool pinned
    required property bool missing
    required property bool movable // in its group's own order: a handle to drag, Ctrl+Up/Down
    required property bool afterPinned // the first after those in "固定" listed first
    required property bool screenshot // a picture Win顺's capture took: tagged 截图 (when in no group)
    required property int fileCount // files and paths: how many
    required property bool pasted // pasted from the list before, with 粘贴后保持位置 on (else the last pasted is on top): a check mark
    required property string hotkey // its own shortcut (Clip::hotkey): in the badge, in its group's place
    // A formula 公式识别 copied (GitHub #514): its size at the document's size;
    // 0 for anything else. `image` is its look, black on white.
    required property real formulaWidth
    required property real formulaHeight
    required property string address // a link listed by its page's title: its address (ClipModel::AddressRole)
    required property string spoken // what a screen reader says (ClipModel::SpokenRole)
    property int hint: 0 // the number that pastes this row (Alt+1...); 0 for none
    property bool reserveHintSpace: false // keep one shared gutter, including rows beyond the nine numbered entries
    property string hintModifier: "Alt" // ... with this held
    property bool hintTaken: false // one of Win顺's own shortcuts has that chord: shown struck through
    property real hintOpacity: 1
    // 字母直达: the letter that opens (pastes) this row while the letters show, in the number's place; "" for none.
    property string hintLetter
    property bool hintArmed: false // true after tapping the jump key (renders keycap); false while previewing passively
    property string hintJumpKey: "Ctrl" // modifier tapped to arm letter jump, for the HoverTip
    property string pasteTip: qsTr("粘贴") // where the paste button pastes ("粘贴到搜索框")
    property string previewShortcut: "Alt+P"
    property string pinShortcut: "Ctrl+P"
    property string clickAction: "select" // what a click does (Clipboard::clickAction)
    readonly property bool clickToPaste: clickAction === "paste"
    property string pictureSize: "standard" // a picture's thumbnail: "small", "standard", "large" (Clipboard::pictureSize)
    // 简洁样式 (Clipboard::simple), as Windows' own history: what was copied
    // alone. Words and links without their sign, on up to two lines (picked
    // or pasted, the mark takes the sign's place); a picture (or a text's
    // look) its thumbnail, at least as high as the row allows, its name only
    // while searching (it says where the words matched); no source and time,
    // no 截图 tag. A link listed by its page's title has its address on the
    // second line. A file keeps the icon Explorer shows, a colour its swatch.
    property bool simple: false
    property bool searching: false // the list is a search's (Clipboard::query)
    property UiScale metrics: Theme.metrics

    // Thumbnail layout is independent of the clipboard kind (and its paste/drag actions).
    readonly property int iconSize: metrics.dense ? 24 : 32 // 密集: one line, a smaller icon
    // A formula lists as words do, drawn where their first line is: its code
    // says little to most (the preview shows it, a paste pastes it).
    readonly property bool formula: formulaWidth > 0 && formulaHeight > 0
    readonly property bool picture: (kind === 4 || image.length > 0) && !formula
    readonly property bool bare: simple && kind <= 1 && swatch.length === 0 && !picture // words or a link, no sign
    readonly property bool wrapped: bare && !metrics.dense // ... on two lines
    readonly property bool current: ListView.isCurrentItem
    readonly property int selectedCount: ListView.view ? ListView.view.model.selectedCount : 0
    // ... also while its handle is held: dragged, the row keeps them. Told by
    // the lent buttons (not read from them: which set the row has follows this).
    property bool handleHeld: false
    property bool rowButtons: true
    property bool canDragToGroup: false
    property bool entryDragged: false
    property bool entryDropAccepted: false
    readonly property bool showActions: handleHeld || (!entryDragged && (rowButtons || movable) && (current || area.containsMouse))
    opacity: entryDragged ? 0.55 : 1
    onEntryDraggedChanged: {
        if (!entryDragged && area.entryDragging) {
            area.entryDragging = false
            area.draggedOut = true
        }
    }

    readonly property int titleSize: simple ? metrics.uiBody : metrics.uiTitle // simple: the body's, as Windows' own history
    readonly property bool badgeWanted: hotkey.length > 0 || groupName.length > 0 || (screenshot && !simple)
    // The words' right margin where no buttons show (the badge's room).
    readonly property real restRightMargin: (badgeWanted ? badge.width + badge.anchors.rightMargin : 8) + 8
    readonly property real detailRoom: metrics.dense || simple ? 0 : detailText.height + textColumn.spacing

    // The formula: its letters as large as the words' (公式识别 draws them
    // 11 pt, as Word's), smaller to fit the room words have where no buttons
    // show, down to the detail line's size: a longer one is cut short there
    // as words are (whole in the preview). Hovered, its end goes under the
    // buttons, cut the same way, never drawn again smaller. At most as high
    // as the row: the list makes it formulaNeeded high, a picture's at most
    // (ClipboardPage). Its note before it, as before words.
    readonly property real textRoom: width - textColumn.x - restRightMargin
    readonly property real noteRoom: formula && title.length > 0 && formulaLoader.item
                                      ? Math.min(formulaLoader.item.noteWidth, textRoom / 2) : 0
    readonly property real noteGap: noteRoom > 0 ? Math.round(titleSize / 2) : 0
    readonly property real lookLetters: 11 * 96 / 72 // 公式识别's letters, in the document's pixels
    // The size its letters show at: as the words', the room's, the detail line's at least.
    readonly property real formulaLetters: formula ? Math.min(titleSize, Math.max(metrics.uiCaption,
                                                         lookLetters * (textRoom - noteRoom - noteGap) / formulaWidth)) : 0
    readonly property real formulaFit: formulaLetters / lookLetters
    readonly property real formulaNeeded: formula ? Math.ceil(formulaHeight * formulaFit) + 12 + detailRoom : 0
    readonly property real formulaShownFit: formula ? Math.max(0, Math.min(formulaFit, (height - 12 - detailRoom) / formulaHeight)) : 0
    readonly property int formulaShownWidth: Math.floor(formulaWidth * formulaShownFit)
    readonly property int formulaShownHeight: Math.floor(formulaHeight * formulaShownFit)
    // In the words' colour (ClipThumbnailProvider's "ink"): "#aarrggbb" or "#rrggbb" without the '#'.
    readonly property string formulaInk: String(Theme.text).slice(1)

    // The buttons: a set the list lends while the row shows them
    // (RowActionsPool, ClipActions), not one made in every row.
    property RowActionsPool actionsPool: null
    property Item borrowed: null
    readonly property Item actions: borrowed !== null && borrowed.host === row ? borrowed : null
    readonly property Item actionsArea: area // where a lent set sits
    onShowActionsChanged: borrowActions()
    function borrowActions() {
        if (!actionsPool)
            return
        if (showActions) {
            borrowed = actionsPool.take(row)
        } else {
            actionsPool.give(row)
            borrowed = null
        }
    }
    function giveActions() {
        if (actionsPool)
            actionsPool.give(row)
        borrowed = null
        handleHeld = false
    }
    Component.onCompleted: borrowActions()
    Component.onDestruction: giveActions()

    // Out of sight while in the view's reuse pool. Qt (6.12) leaves a pooled
    // row drawn where it was, and taking the mouse, when a search drops rows
    // in several separate runs and the list declares a transition
    // (docs/pitfalls.md: 搜索后列表下方留着旧行). Shown again when reused.
    ListView.onPooled: {
        if (area.entryDragging) {
            area.entryDragging = false
            area.draggedOut = true
            row.entryDragFinished(false)
        }
        row.visible = false
        giveActions()
    }
    ListView.onReused: {
        row.visible = true
        borrowActions()
    }

    // Its handle (ClipActions) dragged to `position`, in the handle's coordinates.
    function handleDragged(handle: Item, position: point) {
        const view = row.ListView.view
        if (!view)
            return
        const p = handle.mapToItem(view.contentItem, position.x, position.y)
        const to = view.indexAt(row.width / 2, p.y)
        const over = to >= 0 && to !== row.index ? view.itemAtIndex(to) : null
        // Only where the mouse would be on this row once moved:
        // rows of other heights (pictures) would swap it back.
        // Below it or above it on the screen, whichever way the
        // list is laid out.
        if (over && (over.y > row.y ? p.y >= over.y + over.height - row.height : p.y < over.y + row.height))
            row.moveRequested(row.index, to)
    }

    signal clicked(int index, int modifiers)
    signal pasteRequested(int index) // its paste button, a double click
    signal previewRequested(int index) // that button, with clickToPaste; a middle click
    signal hoverLeft(int index)
    signal dragRequested(int index)
    signal entryDragStarted(int index, point scenePos)
    signal entryDragMoved(point scenePos)
    signal entryDragFinished(bool commit)
    signal moveRequested(int from, int to) // its handle dragged over row `to`
    signal moveHeld(bool held) // its handle pressed, let go
    signal menuRequested(int index, point globalPos)
    signal actionRequested(int index, int action)
    signal hoverMoved(int index, point globalPos) // the mouse moved over it (not pressed)

    // For screen readers: its words (its note first), where and when it was
    // copied; pressed, it pastes, as Enter would.
    Accessible.role: Accessible.ListItem
    Accessible.name: row.spoken
    Accessible.description: row.detail
    Accessible.selected: row.current || row.order > 0
    Accessible.onPressAction: row.pasteRequested(row.index)

    // The window's, passed by the list (GitHub #111): a row that read Screen.*
    // would have a Screen attached object of its own, and each row the list
    // frees (a resize drains its pool) then leaves the shared QScreen, a
    // disconnect that walks every connection on it: rows x connections, 30 s
    // on a user's PC. Text on whole device pixels (see ResultRow).
    property real dpr: 1
    function onPixel(y) { return Math.round(y * dpr) / dpr }
    function upToPixel(y) { return Math.ceil(y * dpr - 1e-6) / dpr }

    // The style's highlight (Theme.rowHighlight). The current row's is the
    // list's own, one for all its rows (ClipboardPage); here only the hover
    // and the picked rows it does not cover. Made the first time it shows,
    // then only hidden: rows pass under a still mouse while the list
    // scrolls, and making the part on each was most of the styles' cost
    // there (a dropped frame at 240 Hz).
    readonly property bool sharedSelected: current && (selectedCount === 0 || order > 0)
    Hook {
        anchors.fill: parent
        anchors.leftMargin: Theme.rowInset
        anchors.rightMargin: Theme.rowInset
        anchors.topMargin: Theme.edge(row.dpr)
        anchors.bottomMargin: Theme.edge(row.dpr)
        visible: !row.sharedSelected && (row.order > 0 || area.containsMouse)
        lazy: true
        part: Theme.rowHighlight
        selected: row.order > 0
        hovered: area.containsMouse
        role: "list"
        dpr: row.dpr
    }

    Hook { // "固定" listed first: a line where the rest begin (the style's seam)
        visible: row.afterPinned
        lazy: true // one row has it
        x: 16
        // On the edge toward those: the bottom one in a list laid out bottom
        // to top (the clipboard turned over, GitHub #38).
        y: row.ListView.view?.verticalLayoutDirection === ListView.BottomToTop ? parent.height - height : 0
        width: parent.width - 32
        height: Theme.edge(row.dpr)
        part: Theme.separator
        dpr: row.dpr
    }

    Rectangle {
        objectName: "clipboardRowSeparator"
        visible: row.ListView.view !== null && row.index < row.ListView.view.count - 1
        x: iconSlot.x
        y: row.ListView.view?.verticalLayoutDirection === ListView.BottomToTop ? 0 : parent.height - height
        width: Math.max(0, parent.width - x - 16)
        height: Theme.edge(row.dpr)
        color: Theme.divider
    }

    Item {
        id: iconSlot
        objectName: "clipboardIconSlot"
        x: 16 + (row.reserveHintSpace ? 28 : 0)
        anchors.verticalCenter: parent.verticalCenter
        // Pictures larger, on a taller row (ClipboardPage.pictureRowHeight):
        // what is in them shows (GitHub #9); 108 x 68 holds a 16:10 screen whole,
        // 208 x 130 ("large") its details too (forum #137). "small": where an
        // icon would be, every row as high as the next (GitHub #328); simple,
        // with no name beside it, as high as that row allows.
        readonly property bool iconSized: !row.picture || (row.pictureSize === "small" && !row.simple)
        readonly property real smallHeight: Math.max(row.iconSize, row.height - 12)
        width: row.bare ? (row.order > 0 || row.pasted ? 20 : 0)
             : iconSized ? row.iconSize
             : row.pictureSize === "large" ? 208 : row.pictureSize === "small" ? Math.round(smallHeight * 1.6) : 108
        height: row.bare ? 20
              : iconSized ? row.iconSize
              : row.pictureSize === "large" ? 130 : row.pictureSize === "small" ? smallHeight : 68

        Rectangle { // text and links: a sign on a soft tile (not under a text's look, GitHub #367)
            objectName: "clipboardTextTile"
            anchors.fill: parent
            visible: row.kind <= 1 && row.swatch.length === 0 && !row.picture && !row.simple
            radius: Theme.largeControlRadius
            color: row.kind === 1 ? Theme.tok("clipLinkTint", Theme.badge) : Theme.tok("clipTextTint", Theme.badge) // a style may tint it as its file icons

            Glyph {
                anchors.centerIn: parent
                glyph: row.kind === 1 ? "" : "" // Link, Font
                objectName: "clipboardTextSign"
                iconName: row.formula ? "function" : "" // a formula: 公式识别's own sign
                size: 18
                color: row.kind === 1 ? Theme.tok("clipLinkInk", Theme.accent) : Theme.tok("clipTextInk", Theme.accent)
            }
        }

        ColorSwatch { // a colour value: the colour, a translucent one half over a checkerboard
            anchors.fill: parent
            visible: row.swatch.length > 0
            color: visible ? row.swatch : "transparent"
            radius: Theme.cardRadius
            borderColor: Theme.chipBorder
            cellSize: 4
            checkerColor: Theme.checker
            checkerAltColor: Theme.checkerAlt
        }

        Image { // files and paths: the icon Explorer shows
            id: fileIcon
            objectName: "clipboardFileIcon"

            readonly property real dpr: row.dpr
            readonly property int pixels: Math.round(row.iconSize * dpr)

            visible: (row.kind === 2 || row.kind === 3) && !thumbnail.ready
            x: Math.round((parent.width - width) / 2 * dpr) / dpr + 1 / 64
            y: Math.round((parent.height - height) / 2 * dpr) / dpr + 1 / 64
            width: pixels / dpr
            height: pixels / dpr
            source: visible ? row.icon : ""
            sourceSize.width: pixels / dpr // image provider: logical pixels
            sourceSize.height: pixels / dpr
            smooth: false
            asynchronous: true
            opacity: row.missing ? 0.45 : 1
        }

        Item { // pictures: a thumbnail, all of it, as large as the slot holds
            anchors.fill: parent
            visible: row.picture

            Rectangle { // while it loads (a picture, or a text's look)
                anchors.fill: parent
                visible: (row.kind === 4 || row.kind <= 1) && !thumbnail.ready
                radius: Theme.controlRadius
                color: Theme.track
            }

            Image {
                id: thumbnail
                objectName: "clipboardThumbnail"

                readonly property real dpr: row.dpr
                readonly property bool ready: status === Image.Ready && implicitWidth > 0
                // Keep sourceSize invariant across text <-> picture delegate reuse so Qt
                // never cancels/re-requests intermediate 32x32, 108x32, or 32x68 sizes.
                readonly property bool smallThumb: row.pictureSize === "small" && !row.simple
                readonly property int thumbW: smallThumb ? row.iconSize
                    : row.pictureSize === "large" ? 208
                    : row.pictureSize === "small" ? Math.round(iconSlot.smallHeight * 1.6) : 108
                readonly property int thumbH: smallThumb ? row.iconSize
                    : row.pictureSize === "large" ? 130
                    : row.pictureSize === "small" ? iconSlot.smallHeight : 68

                // Scaled once, when loaded, to fit the slot (sourceSize: both
                // set, the aspect kept), then drawn pixel for pixel, on whole
                // pixels: sharp. Kept scaled (ClipThumbnailProvider), so a row
                // scrolled back to shows its picture at once.
                // The image's leading edge follows the same gutter as text and file
                // icons; in an icon's place it is centred as an icon is.
                x: iconSlot.iconSized ? Math.round((parent.width - width) / 2 * dpr) / dpr : 0
                y: Math.round((parent.height - height) / 2 * dpr) / dpr
                width: ready ? implicitWidth : parent.width
                height: ready ? implicitHeight : parent.height
                visible: ready
                // Not while it is pooled (the roles are undefined then, which a
                // source takes for the file "undefined"): a source has a scheme.
                // A formula's look shows as words (formulaPicture), not here.
                source: row.picture && row.image.indexOf(":") > 0 ? row.image : ""
                // An image provider: sourceSize in logical pixels (Qt asks
                // for it times the device pixel ratio); the implicit size is
                // its pixels over the ratio.
                sourceSize: Qt.size(thumbW, thumbH)
                asynchronous: true
                autoTransform: true
                smooth: false
            }
        }

        Rectangle { // several pictures copied as files: how many, on the first one's thumbnail
            objectName: "clipboardPictureCount"
            visible: thumbnail.ready && row.fileCount > 1 && !iconSlot.iconSized
            x: thumbnail.x + thumbnail.width - width - 4
            y: thumbnail.y + thumbnail.height - height - 4
            width: Math.max(height, pictureCount.implicitWidth + 10)
            height: 18
            radius: Theme.pillRadius(height)
            color: Qt.rgba(0, 0, 0, 0.62) // over any picture, in either theme

            Text {
                id: pictureCount
                anchors.centerIn: parent
                text: row.fileCount > 1 ? row.fileCount : ""
                color: "white"
                font.pixelSize: 11
                font.weight: Font.DemiBold
            }
        }

        Rectangle { // picked: the order it is pasted in
            id: orderBadge
            visible: row.order > 0
            x: row.bare ? 1 : -7 // simple words: in the sign's place
            y: row.bare ? 1 : -6
            width: Math.max(18, orderText.implicitWidth + 8)
            height: 18
            radius: Theme.pillRadius(height)
            color: Theme.accentFill
            border.width: 2
            border.color: Theme.background

            CenteredNumber {
                id: orderText
                text: row.order > 0 ? row.order : ""
                color: Theme.accentText
                font.pixelSize: 12
                font.weight: Theme.fontStrong
            }
        }

        Rectangle { // pasted before: a white check on a blue disc, ringed like the order badge
            id: pastedMark
            objectName: "clipboardPastedMark"
            visible: row.pasted && !(row.bare && row.order > 0) // simple words: one mark in the sign's place, the order first
            // Whole device pixels at 100%, 150% and 200%: even logical sizes.
            x: row.bare ? 0 : parent.width - 12
            y: row.bare ? 0 : parent.height - 12
            width: 20
            height: 20
            radius: width / 2
            color: Theme.accentFill
            border.width: 2
            border.color: Theme.background
            Accessible.role: Accessible.Graphic
            Accessible.name: qsTr("已粘贴过")

            Glyph {
                anchors.centerIn: parent
                glyph: String.fromCharCode(0xE73E) // CheckMark
                size: 14
                color: Theme.accentText
            }
        }
    }

    Column {
        id: textColumn
        y: row.onPixel((row.height - height) / 2)
        anchors.left: iconSlot.right
        anchors.leftMargin: iconSlot.width > 0 ? 12 : 0
        anchors.right: parent.right
        anchors.rightMargin: row.showActions ? (row.actions !== null ? row.actions.actionsWidth : 0) + 14 + 8 : row.restRightMargin
        spacing: 4

        // Most histories have no drawn formulas. Keep this slot in the
        // column, and make its image and text only for a row that needs it.
        Loader {
            id: formulaLoader
            width: parent.width
            active: row.formula
            visible: item !== null && !item.failed // fall back to the note on error
            sourceComponent: Item {
                id: formulaLine
                objectName: "clipboardRowFormula"
                // Under the buttons: cut short, with an ellipsis as words have.
                readonly property bool cut: formulaPicture.width > width - formulaClip.x + 0.5
                readonly property bool failed: formulaPicture.status === Image.Error
                readonly property real noteWidth: formulaNote.implicitWidth
                implicitHeight: row.upToPixel(Math.max(formulaPicture.height, formulaNote.visible ? formulaNote.implicitHeight : 0))

                Text {
                    id: formulaNote
                    objectName: "clipboardFormulaNote"
                    visible: row.noteRoom > 0
                    y: row.onPixel((parent.height - height) / 2)
                    width: row.noteRoom
                    height: row.upToPixel(implicitHeight)
                    text: row.formula ? row.title : ""
                    textFormat: row.title.indexOf("<") < 0 && row.title.indexOf("&") < 0 ? Text.PlainText : Text.StyledText // escaped in C++
                    elide: Text.ElideRight
                    maximumLineCount: 1
                    color: Theme.text
                    font.pixelSize: row.titleSize
                }

                Item {
                    id: formulaClip
                    x: row.noteRoom > 0 ? row.onPixel(row.noteRoom + row.noteGap) : 0
                    width: formulaLine.cut ? Math.max(0, formulaLine.width - x - formulaEllipsis.implicitWidth) : formulaPicture.width
                    height: parent.height
                    clip: formulaLine.cut

                    Image {
                        id: formulaPicture
                        objectName: "clipboardFormula"
                        // Scaled once, when loaded, to the size it shows at, drawn
                        // pixel for pixel on whole pixels: sharp (as a thumbnail).
                        y: row.onPixel((parent.height - height) / 2)
                        width: implicitWidth > 0 ? implicitWidth : row.formulaShownWidth
                        height: implicitHeight > 0 ? implicitHeight : row.formulaShownHeight
                        // Not while pooled (the roles undefined), nor while its file is written.
                        source: row.formula && row.formulaShownWidth > 0 && row.image.indexOf(":") > 0
                                ? row.image + "?ink=" + row.formulaInk : ""
                        // By its width alone: its height follows exactly (both
                        // rounded down, the narrower fit would win).
                        sourceSize.width: row.formulaShownWidth
                        asynchronous: true
                        smooth: false
                    }
                }

                Text {
                    id: formulaEllipsis
                    objectName: "clipboardFormulaEllipsis"
                    visible: formulaLine.cut
                    x: formulaClip.x + formulaClip.width
                    y: row.onPixel((parent.height - height) / 2)
                    height: row.upToPixel(implicitHeight)
                    text: "…"
                    color: Theme.text
                    font.pixelSize: row.titleSize
                }
            }
        }

        Text {
            id: titleText
            objectName: "clipboardRowTitle"
            visible: (!(row.simple && row.picture) || row.searching) && !formulaLoader.visible
            width: parent.width - (besideAddress.visible ? besideAddress.width + 12 : 0)
            height: row.upToPixel(implicitHeight)
            text: row.simple && row.picture && !row.searching ? "" : row.title
            textFormat: text.indexOf("<") < 0 && text.indexOf("&") < 0 ? Text.PlainText : Text.StyledText // highlighted; escaped in C++
            elide: Text.ElideRight
            wrapMode: row.wrapped ? Text.Wrap : Text.NoWrap
            maximumLineCount: row.wrapped && row.address.length === 0 ? 2 : 1
            color: row.missing ? Theme.subtext : Theme.text
            // Simple: the body's size, as Windows' own history; two lines then keep a margin in the row.
            font.pixelSize: row.titleSize
        }

        Text {
            id: detailText
            objectName: "clipboardRowDetail"
            visible: !row.metrics.dense && (!row.simple || row.address.length > 0)
            width: parent.width
            text: row.metrics.dense ? "" : row.simple ? row.address : row.detail
            textFormat: Text.PlainText
            elide: Text.ElideRight
            maximumLineCount: 1
            color: Theme.subtext
            font.pixelSize: row.metrics.uiCaption
        }
    }

    Text { // 密集: one line, the address after the title
        id: besideAddress
        objectName: "clipboardRowAddress"
        visible: row.metrics.dense && row.address.length > 0
        anchors.right: textColumn.right
        y: row.onPixel((row.height - height) / 2)
        width: Math.min(row.upToPixel(implicitWidth), Math.max(textColumn.width - titleText.implicitWidth - 12, textColumn.width * 0.45))
        height: row.upToPixel(implicitHeight)
        text: row.metrics.dense ? row.address : ""
        textFormat: Text.PlainText
        elide: Text.ElideRight
        maximumLineCount: 1
        color: Theme.subtext
        font.pixelSize: row.metrics.uiCaption
    }

    Rectangle { // its own shortcut, else in a group: which; else a screenshot says so, quieter
        id: badge
        visible: row.badgeWanted && !row.showActions
        anchors.right: parent.right
        anchors.rightMargin: 16
        anchors.verticalCenter: parent.verticalCenter
        width: badgeRow.implicitWidth + 16
        height: row.metrics.badgeHeight
        radius: Theme.pillRadius(height)
        color: Theme.badge

        Row {
            id: badgeRow
            anchors.centerIn: parent
            spacing: 4

            Glyph { // its keys' (a keyboard), else pinned
                anchors.verticalCenter: parent.verticalCenter
                visible: row.hotkey.length > 0 || row.pinned
                glyph: row.hotkey.length > 0 ? "\uE765" : "\uE718" // Keyboard, Pin
                size: 14
                color: Theme.accent
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: !row.badgeWanted ? "" : row.hotkey.length > 0 ? row.hotkey : row.groupName.length > 0 ? row.groupName : qsTr("截图")
                textFormat: Text.PlainText
                elide: Text.ElideRight
                width: Math.min(implicitWidth, row.hotkey.length > 0 ? 160 : 96)
                color: row.hotkey.length > 0 || row.groupName.length > 0 ? Theme.accent : Theme.subtext
                font.pixelSize: row.metrics.uiCaption
            }
        }
    }

    RowHintSlot {
        id: numberSlot
        objectName: "clipboardNumberSlot"
        glyphObjectName: "clipboardNumber"
        visible: row.reserveHintSpace && (row.hint > 0 || row.hintLetter.length > 0)
        opacity: row.hintArmed && row.hintLetter.length > 0 ? 1 : row.hintOpacity
        x: row.onPixel(Theme.tok("clipHintX", 14))
        height: row.height
        hint: row.hint
        hintLetter: row.hintLetter
        armed: row.hintArmed
        taken: row.hintTaken
        current: row.current
        metrics: row.metrics
        dpr: row.dpr
    }

    MouseArea {
        id: area
        // Real mouse drags move rows to group tabs inside the window and hand
        // off to Clipboard::dragOut as files once dragged past the window edge;
        // right-button drags go straight to Explorer (#338); touch scrolls.
        property point pressedAt: Qt.point(0, 0)
        property bool draggedOut: false
        property bool entryDragging: false
        property int dragButton: Qt.NoButton // the button that pressed, which drags
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.MiddleButton | Qt.RightButton
        cursorShape: entryDragging ? (row.entryDropAccepted ? Qt.DragMoveCursor : Qt.ClosedHandCursor) : Qt.ArrowCursor
        onExited: row.hoverLeft(row.index)
        onPressed: (mouse) => {
            draggedOut = false
            entryDragging = false
            pressedAt = Qt.point(mouse.x, mouse.y)
            dragButton = mouse.button
            // The right button too: Explorer then asks what to do with the drop (#338).
            preventStealing = (mouse.button & (Qt.LeftButton | Qt.RightButton)) !== 0
                              && mouse.source === Qt.MouseEventNotSynthesized
        }
        onPositionChanged: (mouse) => {
            if (!pressed) {
                row.hoverMoved(row.index, area.mapToGlobal(mouse.x, mouse.y))
                return
            }
            if (!preventStealing || draggedOut || !(mouse.buttons & dragButton))
                return
            if (entryDragging) {
                row.entryDragMoved(area.mapToItem(null, mouse.x, mouse.y))
                return
            }
            if (Math.hypot(mouse.x - pressedAt.x, mouse.y - pressedAt.y) < Application.styleHints.startDragDistance)
                return
            if (dragButton === Qt.LeftButton && row.canDragToGroup) {
                entryDragging = true
                row.entryDragStarted(row.index, area.mapToItem(null, mouse.x, mouse.y))
            } else {
                draggedOut = true
                row.dragRequested(row.index)
            }
        }
        onReleased: {
            if (entryDragging) {
                entryDragging = false
                draggedOut = true
                row.entryDragFinished(true)
            }
        }
        onCanceled: {
            if (entryDragging) {
                entryDragging = false
                draggedOut = true
                row.entryDragFinished(false)
            }
        }
        onClicked: (mouse) => {
            if (draggedOut)
                return
            if (mouse.button === Qt.RightButton)
                row.menuRequested(row.index, area.mapToGlobal(mouse.x, mouse.y))
            else if (mouse.button === Qt.MiddleButton)
                row.previewRequested(row.index)
            else
                row.clicked(row.index, mouse.modifiers)
        }
        onDoubleClicked: (mouse) => {
            if (draggedOut)
                return
            // Where a click copies or pastes, the first of the two did it already.
            if (mouse.button === Qt.LeftButton && (mouse.modifiers & (Qt.ControlModifier | Qt.ShiftModifier)) === 0
                && (row.clickAction === "select" || row.clickAction === "none"))
                row.pasteRequested(row.index)
            else if (mouse.button === Qt.MiddleButton)
                row.previewRequested(row.index)
        }
    }

    HoverTip {
        id: rowTip
        objectName: "clipboardRowTip"
        dpr: row.dpr
        kind: onKeys ? "interface" : "action"
        readonly property RowAction hovered: row.actions !== null ? row.actions.hovered : null
        readonly property bool onKeys: !hovered && numberSlot.visible && numberSlot.opacity > 0
                                       && (row.hint > 0 || row.hintLetter.length > 0) && area.containsMouse && !area.pressed // (a hover handler under the area gets no hover)
                                       && area.mouseX >= numberSlot.x && area.mouseX < numberSlot.x + numberSlot.width
        readonly property bool onMark: !hovered && !onKeys && pastedMark.visible && area.containsMouse && !area.pressed
                                       && area.mouseX >= iconSlot.x - 2 && area.mouseX <= iconSlot.x + iconSlot.width + 10
                                       && pastedMark.contains(pastedMark.mapFromItem(area, area.mouseX, area.mouseY))
        target: hovered ? hovered : onKeys ? numberSlot : onMark ? pastedMark : null
        text: hovered ? hovered.tip
            : onMark ? qsTr("已粘贴过")
            : !onKeys ? ""
            : row.hintLetter.length === 0 && row.hintTaken
                ? qsTr("%1 是你给 Win顺 设的快捷键，在这里按也是那个快捷键。可在设置里改用 %2")
                  .arg(row.hintModifier + "+" + row.hint).arg(row.hintModifier === "Alt" ? "Ctrl" : "Alt")
            : qsTr("粘贴这一条")
        shortcut: hovered ? hovered.tipShortcut
                : !onKeys ? ""
                : row.hintLetter.length > 0
                    ? (row.hintArmed ? row.hintLetter : qsTr("轻按 %1 后按 %2").arg(row.hintJumpKey).arg(row.hintLetter))
                : !row.hintTaken ? (row.hintModifier.length > 0 ? row.hintModifier + "+" + row.hint : String(row.hint)) : ""
    }
}
