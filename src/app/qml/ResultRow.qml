pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// One result: icon, highlighted name, folder (or the matching line for
// content search) and a small trailing label. The current and the hovered row
// show buttons at the right end, the label (第 3 行, 最近) and the date moved
// left of them: reveal, copy, copy path, delete (click twice). An installed app shows where it comes from instead of a folder, an
// "应用" tag, and its own buttons: run as administrator, reveal, copy (its
// program file, if it has one), copy path. A place in Windows (a page of
// Settings, a Control Panel task, a system tool) is tagged "系统", says where
// in Windows it is, and has only the copy button, which copies its command.
// A web shortcut's site or search is tagged "网页" and copies its address; a
// search on one of its suggestions (under the search's own row) reads just
// the suggestion and is tagged "建议".
// A system switch (深色模式, 蓝牙: switchReady) shows its state in place of the
// "系统" tag, a switch at a width of its own whatever the state, and a gear
// that opens its page; its second line says what there is to know of it, or
// (in red) why the last try failed. A click on it, or on the row, is Enter.
// File metadata stays beside the text, also on the current row where the
// buttons take the right end. Size and date can be shown independently;
// together they align with the name and path, sharing one narrow column.
// A picture, a video, a PDF shows its thumbnail for an icon, once loaded.
// A file or folder on a network share that cannot be reached now is dimmed
// and tagged "离线".
// A plugin's row (an app in the list's terms) is tagged with the plugin's
// name, shows what the plugin said under its title, and has one button,
// which copies its text, when it has text of its own to copy or its Enter
// copies (its actions are the plugin's: Enter, Ctrl+Enter, Shift+Enter, and
// the menu).
// Shortcuts 1–9 have a column before the icons (Ctrl+1 opens the first row
// shown); one another program holds is struck through, its tip says why.
// A file's or folder's row can be dragged out with the mouse, into a chat or
// a folder (with the selection, when it is in it).
// 界面大小 密集: one line, 32 high. The folder (or, for a content match, the
// matching text) follows the name on its baseline in small grey type, the size
// and the date stand side by side, and the buttons are the small ones (as the
// clipboard's 密集 rows).
Item {
    id: row
    objectName: "resultRow-" + index

    required property int index
    required property string name
    // Read optional roles at their point of use. Required roles are fetched
    // for every delegate update, even for hidden dates, tips and switches.
    required property var model
    required property var nameMatches // where the terms are in the name: start, length, ...
    required property string folder
    required property var folderMatches // where in it the terms the name lacks are: start, length, ...
    required property string path
    required property bool isDir
    required property string icon
    required property string thumbnail // a picture's, video's, PDF's; "" for none
    readonly property string snippetHtml: contentMode ? (model.snippetHtml ?? "") : ""
    required property int line
    required property string location // of a content match: "第 3 行", "第 2 页"
    required property bool recent
    required property bool isApp // or a place, or a plugin's row
    required property bool place // or a web page
    required property bool web
    required property bool suggestion // a web search on one of the site's suggestions: tagged 建议
    required property bool packagedApp
    required property bool elevatable
    required property bool adminRun // Enter runs it as administrator (GitHub #313): said in place of 最近
    required property bool revealable
    required property bool copyable
    required property bool settingsAction
    required property bool selected // one of several picked with Ctrl / Shift
    required property bool offline // on a network share that cannot be reached now: dimmed, tagged
    required property bool plugin // a plugin's row
    required property bool windowResult
    required property bool trayResult // running in tray with a hidden main window (GitHub #859)
    required property string source // ... the plugin's name
    required property string partOfSpeech
    required property string presentation
    readonly property bool structured: plugin && (presentation === "word" || presentation === "heading"
        || presentation === "definition" || presentation === "example")
    readonly property bool heading: structured && presentation === "heading"
    readonly property bool definition: structured && presentation === "definition"
    readonly property bool example: structured && presentation === "example"
    readonly property int phoneticSeparator: presentation === "word" ? name.indexOf("  ") : -1
    readonly property string wordTitle: phoneticSeparator < 0 ? name : name.slice(0, phoneticSeparator)
    readonly property string wordPhonetic: phoneticSeparator < 0 ? "" : name.slice(phoneticSeparator + 2)
    readonly property real structuredHeight: heading ? Math.ceil((Theme.uiCaption + 4) * (folder.length > 0 ? 2 : 1) + 16)
        : Math.ceil(textColumn.height + 16)
    required property bool pluginCopies // ... with its own text to copy, or Enter copies: its copy button
    required property bool pluginFile // ... that stands for a file: copied and dragged out as that file (GitHub #448)
    readonly property bool startWsl: offline && /^\\\\wsl(?:\$|\.localhost)\\/i.test(path)
    readonly property bool draggable: (!isApp || pluginFile) && !offline && !missing
    required property string folderAway // ... its second line while the keyboard is on another row; "": the folder line
    required property bool favorite // one of its user's favorites: tagged 收藏 (with its group/keyword)
    required property string favoriteKeyword
    required property string favoriteGroup
    readonly property string favoriteBadgeText: !favorite ? ""
        : favoriteGroup.length > 0 && favoriteKeyword.length > 0 ? qsTr("%1 · %2").arg(favoriteGroup).arg(favoriteKeyword)
        : favoriteGroup.length > 0 ? qsTr("收藏 · %1").arg(favoriteGroup)
        : favoriteKeyword.length > 0 ? qsTr("收藏 · %1").arg(favoriteKeyword)
        : qsTr("收藏")
    required property bool missing // a favorite no longer there: dimmed, tagged
    required property bool empty // a folder with nothing in it, a file of 0 bytes: tagged, not to be gone into for nothing (GitHub #391)
    readonly property string emptyTag: !empty ? "" : isDir ? qsTr("空文件夹") : qsTr("空文件")
    required property bool opened // opened from this list already, the same words searched for: tagged
    // What is said right after the name: tray status, opened, empty (GitHub #391, #674, #859).
    readonly property string trayTag: trayResult ? qsTr("托盘运行中") : ""
    readonly property string nameTag: {
        if (!trayResult && !opened && !empty)
            return ""
        const parts = []
        if (trayTag.length > 0)
            parts.push(trayTag)
        if (opened)
            parts.push(qsTr("打开过"))
        if (emptyTag.length > 0)
            parts.push(emptyTag)
        return parts.join(" · ")
    }
    required property string switchId // a system switch's row (SearchResult::switchId)
    readonly property int switchOn: switchReady ? (model.switchOn ?? -1) : -1
    readonly property string switchError: switchId.length > 0 ? (model.switchError ?? "") : ""
    required property bool switchReady // draws its switch (else an ordinary place, with its tag)
    property bool showModified: true
    property bool compact: false
    // 密集 (the folder box, which is `compact`, keeps its two short lines).
    readonly property bool dense: Theme.metrics.dense && !compact
    property bool showSize: false
    readonly property bool sizeShown: fileSize.text.length > 0
    readonly property bool modifiedShown: date.text.length > 0
    property int hint: 0 // its number for the number keys (Ctrl+1…); 0 for none
    property bool reserveHintSpace: false // keep one shared left gutter across every row, as ClipRow and DialogBarRow do
    property string hintModifier: "Ctrl" // ... with this held
    property bool hintTaken: false // one of Win顺's own shortcuts has that chord: shown struck through
    property real hintOpacity: 1
    property real hintOffsetY: 0 // counter-scrolls numberSlot during smooth wheel gliding so 1–9 stay visually steady
    // 字母直达: the letter that opens (pastes) this row while the letters show, in the number's place; "" for none.
    property string hintLetter
    property bool hintArmed: false // true after tapping the jump key (renders keycap); false while previewing passively
    property string hintJumpKey: "Ctrl" // modifier tapped to arm letter jump, for the HoverTip
    // 字母直达 (GitHub #357): the letters for its buttons, the first visible one's first; "" none.
    property string actionLetters
    // The window's tip for a name or folder cut short (one for all its rows).
    property NameTip nameTip: null
    // The window's devicePixelRatio, passed by the list's host (GitHub #111).
    property real dpr: 1
    // The style's file icon (Theme.typeIcon) for a file or folder by its kind;
    // "": the system's icon (apps, programs, links, a place, a plugin's row).
    readonly property string typeKind: Theme.typeIcon === null || isApp ? "" : isDir ? "folder" : SearchKeys.fileKind(path)
    readonly property bool styledIcon: typeKind.length > 0

    readonly property bool contentMode: line > 0 // a content match (also mixed into 全部)
    readonly property bool current: ListView.isCurrentItem
    // The name's line: a rename's box goes beside it, never over it, its text
    // starting where the name does (GitHub #335).
    readonly property real nameLeft: textColumn.x + title.x
    readonly property real nameRight: textColumn.x + textColumn.width // short of the size, the date and the buttons
    readonly property real nameTop: textColumn.y
    readonly property real nameBottom: textColumn.y + nameLine.height
    // With rows selected, the background marks them; the current row keeps only its accent pill.
    readonly property int selectedCount: results ? results.selectedCount : 0
    readonly property var results: ListView.view ? ListView.view.model : null // the ResultModel
    // The narrow folder panel keeps filenames stable. Its actions remain
    // available from the context menu and keyboard shortcuts.
    readonly property bool showActions: !compact && (current || area.containsMouse)
    // The buttons: a set the list lends while the row shows them
    // (RowActionsPool, ResultActions), not one made in every row.
    property RowActionsPool actionsPool: null
    property Item borrowed: null
    readonly property Item actions: borrowed !== null && borrowed.host === row ? borrowed : null
    readonly property Item actionsArea: area // where a lent set sits
    readonly property real actionsRightMargin: switchReady ? switchControl.width + Theme.actionsInset + 4 + levelSpace : Theme.actionsInset
    // ... and it has some: a plugin's row may have none, its badge then stays (GitHub #113).
    readonly property bool actionsShown: showActions && actions !== null && actions.count > 0
    // The volume's number and bar, left of its switch (their room kept before the level is read).
    readonly property bool levelShown: switchReady && switchId === "volume"
    readonly property real levelSpace: levelShown ? levelControl.width + levelControl.anchors.rightMargin : 0
    // The switch and the volume bar are made the first time this row shows
    // one, then kept: a reused row may well show one again.
    property bool switchMade: false
    property bool levelMade: false
    onSwitchReadyChanged: if (switchReady) switchMade = true
    onLevelShownChanged: if (levelShown) levelMade = true
    // Room kept on the right for the buttons, the badge or the label (a
    // file's label, left of its buttons while they show).
    readonly property real trailingSpace: (switchReady ? switchControl.width + switchControl.anchors.rightMargin + levelSpace
                                                         + (showActions && actions !== null ? actions.actionsWidth + 2 : 0)
                                           : !isApp ? trailing.width + trailing.anchors.rightMargin
                                           : actionsShown ? actions.actionsWidth + actionsRightMargin
                                           : row.structured ? 16 : badge.width + badge.anchors.rightMargin) + 10
    property bool deleteArmed: false // first click on delete; the second one deletes

    signal clicked(int index, int modifiers)
    signal doubleClicked(int index, int modifiers) // opens, where a click only selects (Launcher.doubleClickToOpen, #44)
    signal menuRequested(int index, point globalPos, int modifiers) // with Shift: the system's menu
    signal actionRequested(int index, int action)
    signal switchClicked(int index) // its switch clicked
    signal dragRequested(int index) // its file or folder dragged out of the window
    signal previewRequested(int index) // middle click: the preview of this row, the file stays shut
    signal hoverMoved(int index, point globalPos) // the mouse moved over it (not pressed)
    signal hoverLeft(int index) // the mouse went off it

    // For screen readers: its name and folder; pressed, it opens, as a
    // double click (a click only selects with Launcher.doubleClickToOpen).
    Accessible.role: Accessible.ListItem
    Accessible.name: row.partOfSpeech.length > 0 ? row.partOfSpeech + " " + row.name
                   : row.trayResult ? qsTr("%1，托盘运行中").arg(row.name) : row.name
    Accessible.description: row.folder
    Accessible.selected: row.current || row.selected
    Accessible.onPressAction: {
        row.clicked(row.index, Qt.NoModifier)
        row.doubleClicked(row.index, Qt.NoModifier)
    }

    // Text on whole device pixels. Qt rounds each corner of a glyph's quad to
    // the pixel grid on the GPU, in single precision: on a half pixel (where
    // centring often puts it at 150 %) the rounding goes either way from one
    // scroll position to the next, and the text jumps or stretches by a pixel.
    function onPixel(y) { return Math.round(y * dpr) / dpr }
    function upToPixel(y) { return Math.ceil(y * dpr - 1e-6) / dpr }

    onShowActionsChanged: {
        if (!showActions)
            deleteArmed = false
        borrowActions()
    }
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
    }
    Component.onCompleted: borrowActions()
    ListView.onReused: borrowActions()
    function deleteClicked() { // its delete button: the first click arms it, the second deletes
        if (deleteArmed) {
            deleteArmed = false
            actionRequested(index, Launcher.Recycle)
        } else {
            deleteArmed = true
            disarmTimer.restart()
        }
    }
    // Taken for another switch, the new one is there from the first frame: nothing slides between two.
    onSwitchIdChanged: {
        const toggle = switchControl.item // no `as`: null with a second engine (docs/pitfalls)
        const level = levelControl.item
        if (toggle)
            toggle.animated = false
        if (level)
            level.animated = false
        Qt.callLater(() => {
            if (toggle)
                toggle.animated = true
            if (level)
                level.animated = true
        })
    }
    Connections {
        target: row.results
        function onSwitchNudged(id: string) {
            if (id === row.switchId)
                switchControl.item?.pulse()
        }
    }
    onPathChanged: { // delegate reused for another result
        deleteArmed = false
        dropTip()
    }

    // Shortened: more "…" shown than the text has (elidedHtml puts its own in).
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
    // 密集: a content match's folder is not on its line at all, so its tip is
    // always there to say where the file is.
    readonly property bool folderCut: dense ? (contentMode ? folder.length > 0
                                              : sideText.truncated || (folderLine.marked && cut(sideText.text, folder)))
                                    : contentMode ? contentFolder.truncated
                                    : folderLine.truncated || (folderLine.marked && cut(folderLine.text, folder))
    // What the second line says (密集: after the name on the first).
    readonly property string sideSource: contentMode ? snippetHtml : folderLine.away ? folderAway : folder
    // Over its icon or text (not the date, the buttons) with something cut:
    // the tip with all of it (NameTip), once the mouse rests there.
    readonly property bool wantsTip: nameTip !== null && (nameCut || folderCut) && area.containsMouse && !area.pressed
                                     && area.mouseX >= iconSlot.x && area.mouseX < textColumn.x + textColumn.width
    onWantsTipChanged: offerTip()
    function offerTip() {
        if (!nameTip)
            return
        if (!wantsTip) {
            nameTip.withdraw(row)
            return
        }
        nameTip.offer(row, title, {
            name: name, folder: folderLine.away ? folderAway : folder, path: path,
            size: model.size ?? "", modified: model.modifiedDate ?? "",
            onDisk: !isApp && !offline && !missing, at: area.mapToGlobal(area.mouseX, area.mouseY)
        })
    }
    function dropTip() {
        if (nameTip && nameTip.source === row)
            nameTip.dismiss()
    }
    ListView.onPooled: {
        dropTip()
        giveActions()
    }
    Component.onDestruction: {
        dropTip()
        giveActions()
    }

    Timer {
        id: disarmTimer
        interval: 3000
        onTriggered: row.deleteArmed = false
    }

    // The style's highlight (Theme.rowHighlight). The current row's is the
    // list's own, one for all its rows (Main.qml); here only the hover and,
    // with several rows picked, the picked ones that are not current. Made
    // the first time it shows, then only hidden: rows pass under a still
    // mouse while the list scrolls (docs/pitfalls.md, ClipRow).
    Hook {
        anchors.fill: parent
        anchors.leftMargin: Theme.rowInset
        anchors.rightMargin: Theme.rowInset
        anchors.topMargin: Theme.edge(row.dpr)
        anchors.bottomMargin: Theme.edge(row.dpr)
        visible: !row.current && (row.selected || area.containsMouse)
        lazy: true
        part: Theme.rowHighlight
        selected: row.selected
        hovered: area.containsMouse
        role: "list"
        dpr: row.dpr
    }

    Item {
        id: iconSlot
        visible: !row.structured
        objectName: "resultIcon"
        opacity: (row.offline && !row.startWsl) || row.missing ? 0.6 : 1
        x: Theme.iconInset + (row.reserveHintSpace ? 28 : 0)
        anchors.verticalCenter: parent.verticalCenter
        width: row.compact || row.dense ? 24 : 32 // 48 device pixels at 150 %, 64 at 200 %: sizes icons are drawn for
        height: width

        Image {
            id: iconImage
            visible: !thumbnailImage.ready && !row.styledIcon

            readonly property real dpr: row.dpr
            readonly property int pixels: Math.round(iconSlot.width * dpr)

            // Exactly as many device pixels as the icon has, sampled
            // unsmoothed: smoothly it would blur wherever it sits on a half
            // pixel (at 150 % most rows do). Nudged off the exact half pixel,
            // where the nearest sample is a tie that can take one column twice.
            // sourceSize is in logical pixels: Image asks the provider for it
            // times the device pixel ratio.
            x: 1 / 64
            y: 1 / 64
            width: pixels / dpr
            height: pixels / dpr
            source: row.styledIcon ? "" : row.icon // the style draws it: the system's is not asked for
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
            anchors.fill: parent
            active: row.styledIcon && !thumbnailImage.ready
            sourceComponent: Hook {
                part: Theme.typeIcon
                kind: row.typeKind
                size: iconSlot.width
                hueIndex: row.typeKind === "folder" ? -2 : -1
                dpr: row.dpr
            }
        }

        FileThumbnail {
            id: thumbnailImage
            dpr: row.dpr
            source: row.thumbnail
        }
    }

    Column {
        id: textColumn
        objectName: "resultText"
        opacity: (row.offline && !row.startWsl) || row.missing ? 0.6 : 1
        y: row.onPixel((row.height - height) / 2)
        anchors.left: iconSlot.right
        anchors.leftMargin: row.structured ? -iconSlot.width : row.compact || row.dense ? 8 : Theme.textStart - Theme.iconInset - iconSlot.width
        anchors.right: parent.right
        anchors.rightMargin: row.trailingSpace + (metadata.visible ? metadata.width + 16 : 0)
        // The folder box's short rows: closer, so that with any 界面字体 a
        // name is nearer its own folder than the next name's (GitHub #245).
        spacing: row.compact ? 2 : 4

        Item {
            id: nameLine
            width: parent.width
            height: row.upToPixel(title.implicitHeight)
            // 密集: with something after it the name keeps at least 60 % of the
            // line (cut around its matches); more where a short folder leaves
            // it room. A content match's text always takes what is left. The
            // empty tag goes after the name whatever its length.
            readonly property real tagRoom: emptyChip.visible ? emptyChip.width + emptyChip.anchors.leftMargin : 0
            readonly property real nameRoom: (!row.dense || row.sideSource.length === 0 ? width
                : row.contentMode ? Math.floor(width * 0.6)
                : Math.max(Math.floor(width * 0.6), Math.floor(width - sideText.anchors.leftMargin - Math.ceil(sideMetrics.advanceWidth)))) - tagRoom

            TextMetrics {
                id: sideMetrics
                font: sideText.font
                text: row.dense && !row.contentMode ? row.sideSource : ""
            }

            Text {
                id: title
                objectName: "resultTitle"
                x: row.definition || row.example || row.partOfSpeech.length > 0 ? speechTag.width + 12 : 0
                width: row.definition || row.example ? Math.max(0, nameLine.nameRoom - x)
                    : row.wordPhonetic.length > 0 ? Math.min(implicitWidth, Math.max(0, nameLine.nameRoom - x - phoneticText.implicitWidth - 10))
                    : Math.min(implicitWidth, Math.max(0, nameLine.nameRoom - x))
                // A long name is shortened around its matches, not past them,
                // and keeps its end (the extension, "(2)", "v3") with or
                // without any. An app's (and a web search's) is short, its
                // highlights its own.
                readonly property string renderedText: row.presentation === "word" ? row.wordTitle
                    : row.structured ? row.name
                    : !row.results ? "" : row.isApp ? (row.model.nameHtml ?? "")
                    : row.results.elidedHtml(row.name, row.nameMatches, nameLine.nameRoom, font, row.results.highlightColor, row.results.highlightWeight)
                text: renderedText
                textFormat: row.structured || (renderedText.indexOf("<") < 0 && renderedText.indexOf("&") < 0) ? Text.PlainText : Text.StyledText
                elide: Text.ElideRight
                wrapMode: row.definition || row.example ? Text.Wrap : Text.NoWrap
                maximumLineCount: row.definition || row.example ? (row.dense ? 1 : 2) : 1
                color: row.heading || row.example ? Theme.subtext : Theme.text
                font.pixelSize: row.heading ? Theme.uiCaption : row.compact ? 14 : Theme.uiTitle
                font.weight: row.heading ? Font.Medium : Font.Normal
                // The font's Windows line height (tall in the default font)
                // pushed a name and its folder apart, as far as a folder is
                // from the next name: in the folder box's short rows, and in
                // the launcher's at 紧凑 (GitHub #245). Its typographic one
                // keeps the two together.
                font.preferTypoLineMetrics: true
            }

            Text {
                id: phoneticText
                objectName: "dictionaryPhonetic"
                visible: row.wordPhonetic.length > 0
                x: title.x + title.width + 10
                width: Math.max(0, nameLine.nameRoom - x)
                anchors.verticalCenter: title.verticalCenter
                text: row.wordPhonetic
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: Theme.subtext
                font.pixelSize: row.compact ? 13 : Theme.uiCaption
                font.preferTypoLineMetrics: true
                Accessible.ignored: true
            }

            Rectangle {
                id: speechTag
                objectName: "partOfSpeechTag"
                visible: row.partOfSpeech.length > 0
                x: 0
                y: row.onPixel((nameLine.height - height) / 2)
                width: Math.round(Theme.uiCaption * 4.5)
                height: Math.min(24, nameLine.height)
                radius: Theme.smallControlRadius
                color: Theme.tagFill

                Text {
                    objectName: "partOfSpeechText"
                    anchors.centerIn: parent
                    width: parent.width - 8
                    text: row.partOfSpeech
                    textFormat: Text.PlainText
                    horizontalAlignment: Text.AlignHCenter
                    elide: Text.ElideRight
                    color: Theme.subtext
                    font.pixelSize: Theme.uiCaption
                    font.preferTypoLineMetrics: true
                    Accessible.ignored: true
                }
            }

            Rectangle {
                visible: row.heading
                anchors.left: title.right
                anchors.leftMargin: 12
                anchors.right: parent.right
                anchors.verticalCenter: title.verticalCenter
                height: Theme.edge(row.dpr)
                color: Theme.cardBorder
                Accessible.ignored: true
            }

            // 托盘运行中 / 打开过 / 空文件夹 right after the name, where the eye reads,
            // and on the selected row too, whose buttons take the right (GitHub #391, #859).
            Rectangle {
                id: emptyChip
                objectName: "emptyTag"
                visible: row.nameTag.length > 0
                anchors.left: title.right
                anchors.leftMargin: 8
                y: row.onPixel((nameLine.height - height) / 2)
                readonly property real dotLead: row.trayResult ? 10 : 0
                width: Math.ceil(emptyText.implicitWidth) + 12 + dotLead
                height: row.upToPixel(emptyText.implicitHeight) + 2
                radius: Theme.pillRadius(height)
                color: Theme.tagFill

                Rectangle {
                    visible: row.trayResult
                    x: 6
                    y: row.onPixel((emptyChip.height - height) / 2)
                    width: 6
                    height: 6
                    radius: Theme.pillRadius(width)
                    color: Theme.success
                }

                Text {
                    id: emptyText
                    x: 6 + emptyChip.dotLead
                    y: row.onPixel((emptyChip.height - height) / 2)
                    text: row.nameTag
                    textFormat: Text.PlainText
                    color: row.trayResult ? Theme.text : Theme.subtext
                    font.pixelSize: row.compact ? 12 : Theme.uiCaption
                    font.preferTypoLineMetrics: true
                }
            }

            Text { // content search: where the file lives, next to its name
                id: contentFolder
                visible: row.contentMode && !row.dense
                y: row.onPixel(title.baselineOffset - baselineOffset) // on the name's baseline
                anchors.left: emptyChip.visible ? emptyChip.right : title.right
                anchors.leftMargin: 8
                anchors.right: parent.right
                text: row.contentMode && !row.dense ? row.folder : ""
                textFormat: Text.PlainText
                elide: Text.ElideMiddle
                color: Theme.faint
                font.pixelSize: row.compact ? 12 : Theme.uiCaption
            }

            Text { // 密集: what the second line says, after the name on its baseline
                id: sideText
                visible: row.dense && row.sideSource.length > 0
                y: row.onPixel(title.baselineOffset - baselineOffset)
                anchors.left: emptyChip.visible ? emptyChip.right : title.right
                anchors.leftMargin: 8
                anchors.right: parent.right
                text: !row.dense ? ""
                    : row.contentMode ? row.snippetHtml
                    : folderLine.away ? row.folderAway
                    : folderLine.marked ? row.results.elidedHtml(row.folder, row.folderMatches, width, font, row.results.highlightColor, row.results.highlightWeight)
                    : row.folder
                textFormat: row.contentMode || folderLine.marked ? Text.StyledText : Text.PlainText
                elide: row.contentMode || folderLine.marked || folderLine.away ? Text.ElideRight : Text.ElideMiddle
                maximumLineCount: 1
                color: row.switchError.length > 0 ? Theme.danger : Theme.faint
                font.pixelSize: Theme.uiCaption
                font.preferTypoLineMetrics: true
            }
        }

        Text {
            id: folderLine
            // A plugin's row with a line for while the keyboard is on another
            // row (how to get there and what Enter then does: 传's request
            // that came in above it, GitHub #113): plain, kept from its start.
            readonly property bool away: !row.current && !row.contentMode && row.folderAway.length > 0
            // A term found in a folder rather than the name stands out there,
            // and stays in sight when the path is shortened.
            readonly property bool marked: !away && !row.contentMode && row.folderMatches.length > 0 && row.results !== null
            visible: !row.dense && (row.heading ? row.folder.length > 0 : !row.heading && (row.contentMode || row.folder.length > 0 || away))
            x: row.definition || row.example ? speechTag.width + 12 : 0
            width: parent.width - x
            text: row.dense ? ""
                : row.contentMode ? row.snippetHtml
                : away ? row.folderAway
                : marked ? row.results.elidedHtml(row.folder, row.folderMatches, width, font, row.results.highlightColor, row.results.highlightWeight)
                : row.folder
            textFormat: row.contentMode || marked ? Text.StyledText : Text.PlainText
            elide: row.contentMode || marked || away ? Text.ElideRight : Text.ElideMiddle
            maximumLineCount: 1
            color: row.switchError.length > 0 ? Theme.danger : Theme.subtext
            font.pixelSize: row.compact ? 12 : Theme.uiCaption
            font.preferTypoLineMetrics: true
        }
    }

    // One value is centred as before; two use the text's baselines. Both
    // lines on the left stop short of the wider value, including on hover.
    Item {
        id: metadata
        objectName: "resultMetadata"
        visible: row.sizeShown || row.modifiedShown
        anchors.right: parent.right
        anchors.rightMargin: row.trailingSpace
        height: row.height
        // 密集: the two side by side (size first, 12 apart), else one column.
        width: Math.ceil(row.dense ? (row.sizeShown ? fileSize.implicitWidth : 0) + (row.sizeShown && row.modifiedShown ? 12 : 0)
                                     + (row.modifiedShown ? date.implicitWidth : 0)
                                   : Math.max(row.sizeShown ? fileSize.implicitWidth : 0,
                                              row.modifiedShown ? date.implicitWidth : 0))

        Text {
            id: fileSize
            objectName: "fileSizeLabel"
            visible: row.sizeShown
            anchors.right: parent.right
            anchors.rightMargin: row.dense && row.modifiedShown ? date.implicitWidth + 12 : 0
            y: row.modifiedShown && !row.dense ? row.onPixel(textColumn.y + title.baselineOffset - baselineOffset)
                                               : row.onPixel((row.height - height) / 2)
            text: row.showSize ? (row.model.size ?? "") : ""
            textFormat: Text.PlainText
            color: Theme.faint
            font.pixelSize: row.compact ? 12 : Theme.uiCaption
        }

        Text {
            id: date
            objectName: "modifiedLabel"
            visible: row.modifiedShown
            anchors.right: parent.right
            y: row.sizeShown && !row.dense ? row.onPixel(textColumn.y + folderLine.y + folderLine.baselineOffset - baselineOffset)
                                           : row.onPixel((row.height - height) / 2)
            text: row.showModified ? (row.model.modified ?? "") : ""
            textFormat: Text.PlainText
            color: Theme.faint
            font.pixelSize: row.compact ? 12 : Theme.uiCaption
        }
    }

    // Where a content match is (第 3 行), or what the row is (最近, 收藏, 离线,
    // 已不存在): on the current and the hovered row too, left of the buttons,
    // the date before it as on the other rows.
    Text {
        id: trailing
        objectName: "resultTrailing"
        visible: !row.isApp
        anchors.right: parent.right
        anchors.rightMargin: row.actionsShown ? row.actions.actionsWidth + row.actionsRightMargin + (width > 0 ? 8 : 0) : 18
        y: row.onPixel((row.height - height) / 2)
        width: Math.min(implicitWidth, 200)
        elide: Text.ElideMiddle
        readonly property string tag: row.adminRun ? qsTr("管理员")
            : row.favorite ? row.favoriteBadgeText
            : row.recent ? qsTr("最近") : ""
        text: row.contentMode ? row.location
            : row.startWsl ? qsTr("打开时启动 WSL")
            : row.offline ? qsTr("离线")
            : row.missing ? qsTr("已不存在")
            : tag // 空文件夹 / 空文件: after the name (emptyTag)
        textFormat: Text.PlainText
        color: Theme.faint
        font.pixelSize: row.compact ? 12 : Theme.uiCaption
    }

    Rectangle {
        id: badge
        visible: row.isApp && !row.actionsShown && !row.switchReady && !row.structured
        anchors.right: parent.right
        anchors.rightMargin: 16
        anchors.verticalCenter: parent.verticalCenter
        width: badgeText.implicitWidth + 16
        height: Theme.badgeHeight
        radius: Theme.pillRadius(height)
        color: Theme.badge

        Text {
            id: badgeText
            anchors.horizontalCenter: parent.horizontalCenter
            y: row.onPixel((badge.height - height) / 2)
            text: row.plugin ? row.source : row.missing ? qsTr("已不存在")
                : row.adminRun ? qsTr("管理员")
                : row.favorite ? row.favoriteBadgeText
                : row.recent ? qsTr("最近") : row.suggestion ? qsTr("建议") : row.web ? qsTr("网页")
                : row.place ? qsTr("系统") : row.source
            color: Theme.accent
            font.pixelSize: row.compact ? 12 : Theme.uiCaption
        }
    }

    RowHintSlot {
        id: numberSlot
        objectName: "resultNumberSlot"
        glyphObjectName: "resultNumber"
        visible: row.reserveHintSpace && (row.hint > 0 || row.hintLetter.length > 0)
        opacity: row.hintArmed && row.hintLetter.length > 0 ? 1 : row.hintOpacity
        x: row.onPixel(Theme.tok("hintX", 14)) // centred between the style's mark (or card edge) and the icon
        y: row.hintOffsetY !== 0 ? -Math.round(-row.hintOffsetY * row.dpr) / row.dpr : 0
        height: row.height
        hint: row.hint
        hintLetter: row.hintLetter
        armed: row.hintArmed
        taken: row.hintTaken
        current: row.current
        compact: row.compact
        dpr: row.dpr
    }

    MouseArea {
        id: area

        // A file's or folder's row, held with the mouse and moved past the
        // system's drag distance, drags it out (into a chat, a folder). The
        // list then does not take the drag for scrolling (the wheel, the
        // scroll bar and touch still scroll it); the other rows scroll as before.
        property point pressedAt: Qt.point(0, 0)
        property bool draggedOut: false
        property int dragButton: Qt.NoButton // the button that pressed, which drags

        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.MiddleButton | Qt.RightButton
        onExited: row.hoverLeft(row.index)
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
            if (draggedOut) // the release that ended a drag out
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

        // Inside the MouseArea so that hovering a button still hovers the row.
        // A system switch, always there, at the same width in every state.
        // Made only for a switch's row (nearly all rows have none).
        Loader {
            id: switchControl
            active: row.switchReady || row.switchMade
            visible: row.switchReady
            anchors.right: parent.right
            anchors.rightMargin: Theme.actionsInset
            anchors.verticalCenter: parent.verticalCenter
            sourceComponent: ToggleSwitch {
                dpr: row.dpr
                // The volume is never "自定义": its word ("开", "关") right against
                // the bar's gap, not 自定义's width further.
                mixable: !row.levelShown
                wordAlign: Text.AlignRight
                activeFocusOnTab: false
                checked: row.switchOn === 1
                mixed: row.switchOn === 2
                unknown: row.switchOn < 0
                busy: row.switchReady && (row.model.switchBusy ?? false)
                onToggled: row.switchClicked(row.index)
            }
        }

        Loader { // the volume: its number and bar
            id: levelControl
            active: row.levelShown || row.levelMade
            visible: row.levelShown
            anchors.right: switchControl.left
            anchors.rightMargin: 12
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            opacity: switchControl.item ? switchControl.item.opacity : 1 // dimmed with the switch while a write takes long
            sourceComponent: SwitchLevel {
                value: row.levelShown ? (row.model.switchLevel ?? -1) : -1
                muted: row.switchOn === 0
                dpr: row.dpr
            }
        }
    }

    // One tip for all the buttons: it glides from one to the next. The date
    // has one too: the time in full.
    HoverTip {
        id: rowTip
        objectName: "resultRowTip"
        dpr: row.dpr
        kind: onKeys ? "interface" : "action"
        readonly property RowAction hovered: row.actions !== null ? row.actions.hovered : null
        // Hover handlers on items under the row's mouse area get no hover: asked of the area instead.
        function under(item: Item): bool {
            return area.containsMouse && !area.pressed && item.contains(item.mapFromItem(area, area.mouseX, area.mouseY))
        }
        readonly property bool onDate: !hovered && date.visible && area.containsMouse && !area.pressed
                                      && area.mouseX >= metadata.x && area.mouseX < metadata.x + metadata.width
                                      && under(date)
        readonly property bool onKeys: !hovered && !onDate && numberSlot.visible && numberSlot.opacity > 0
                                      && (row.hint > 0 || row.hintLetter.length > 0) && area.containsMouse && !area.pressed
                                      && area.mouseX >= numberSlot.x && area.mouseX < numberSlot.x + numberSlot.width
                                      && area.mouseY >= numberSlot.y && area.mouseY < numberSlot.y + numberSlot.height
        target: hovered ? hovered : onDate ? date : onKeys ? numberSlot : null
        text: hovered ? hovered.tip : onDate ? (row.model.modifiedFull ?? "")
            : !onKeys ? ""
            : row.hintLetter.length === 0 && row.hintTaken
                ? qsTr("%1 是你给 Win顺 设的快捷键，在这里按也是那个快捷键。可在设置的“结果列表”里改用 %2")
                  .arg(row.hintModifier + "+" + row.hint).arg(row.hintModifier === "Alt" ? "Ctrl" : "Alt")
            : qsTr("打开这一行")
        shortcut: hovered ? hovered.tipShortcut
                : !onKeys ? ""
                : row.hintLetter.length > 0
                    ? (row.hintArmed ? row.hintLetter : qsTr("轻按 %1 后按 %2").arg(row.hintJumpKey).arg(row.hintLetter))
                : !row.hintTaken ? row.hintModifier + "+" + row.hint : ""
    }
}
