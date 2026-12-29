pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// The clipboard page's scope tabs: 全部, 固定 and custom groups, plus a + that
// makes a new one. Type filters sit on the right, independent of the
// selected group. Tab and
// Shift+Tab switch tabs. Naming a group (new or renamed) happens in a field at
// the end of the row; Enter keeps the name, Esc drops it. An entry's note is
// typed in the same field, the tabs put away meanwhile: the row is the box and
// its colours alone. A tab dragged across the row changes places (Clipboard::
// moveTab), its chip following the pointer while the others make way for it;
// 固定 can be hidden from its menu (hideTab, restoreTab).
Item {
    id: tabs

    required property var clipboard
    property bool naming: false
    // What the box is for: a group's name, or an entry's note (GitHub #267).
    property string namePlaceholder: qsTr("分组名称")
    property int nameLength: 40
    property string nameText // what the field starts with
    property real parentLeft // where the parent's left is in the window: to draw on whole device pixels
    property real edge // the window's sizing border at its sides: a press there is Windows'
    // A note's colour (GitHub #398): picked beside the box, Clip::noteColor
    // (0 none, else Theme.noteColors[noteColor - 1]); Tab and Shift+Tab go
    // through them. Only while a note is typed (`colored`).
    property bool colored: false
    property int noteColor: 0
    // Theme.noteColors' names, for the tip and screen readers.
    readonly property list<string> colorNames: [qsTr("红"), qsTr("橙"), qsTr("黄"), qsTr("绿"), qsTr("蓝"), qsTr("紫"), qsTr("灰")]
    readonly property bool noting: naming && colored
    property real tabsX // where the categories were scrolled to: back there as the note is done
    onNotingChanged: {
        if (noting)
            tabsX = flick.contentX
        else
            Qt.callLater(() => flick.contentX = Math.min(tabsX, Math.max(0, flick.contentWidth - flick.width)))
    }

    property bool suppressTips: false // entry drag in progress: hide tab-bar hover tips
    signal nameCommitted(string name)
    signal nameCancelled()
    signal menuRequested(int category, point globalPos)
    signal filterMenuRequested(Item anchor)
    signal entryDropScrolled()

    // Entry drag-to-group highlight and edge auto-scroll state (ClipboardPage).
    property int entryDropTab: -1
    property bool entryDropNew: false
    property int entryDropScrollDir: 0
    Timer {
        interval: 16
        repeat: true
        running: tabs.entryDropScrollDir !== 0
        onTriggered: {
            const maxX = Math.max(0, flick.contentWidth - flick.width)
            const next = Math.max(0, Math.min(maxX, flick.contentX + tabs.entryDropScrollDir * 8))
            if (next === flick.contentX) {
                tabs.entryDropScrollDir = 0
                return
            }
            flick.contentX = next
            tabs.entryDropScrolled()
        }
    }
    function clearEntryDrop() {
        entryDropTab = -1
        entryDropNew = false
        entryDropScrollDir = 0
    }
    function hitEntryDrop(scenePos: point, canAcceptTab) {
        if (!tabs.visible || tabs.naming) {
            clearEntryDrop()
            return null
        }
        const tp = tabs.mapFromItem(null, scenePos.x, scenePos.y)
        if (tp.y < -6 || tp.y > tabs.height + 6 || tp.x < 0 || tp.x > tabs.width) {
            clearEntryDrop()
            return null
        }
        const fp = flick.mapFromItem(null, scenePos.x, scenePos.y)
        const maxX = Math.max(0, flick.contentWidth - flick.width)
        if (maxX > 0 && fp.x >= -12 && fp.x < 24 && flick.contentX > 0)
            entryDropScrollDir = -1
        else if (maxX > 0 && fp.x > flick.width - 24 && fp.x <= flick.width + 12 && flick.contentX < maxX)
            entryDropScrollDir = 1
        else
            entryDropScrollDir = 0

        if (fp.x < 0 || fp.x > flick.width) {
            entryDropTab = -1
            entryDropNew = false
            return null
        }
        const list = tabs.clipboard.categories
        for (let i = 0; i < chips.count && i < list.length; ++i) {
            const it = chips.itemAt(i)
            if (!it || !it.visible)
                continue
            const ip = it.mapFromItem(null, scenePos.x, scenePos.y)
            if (ip.x >= -3 && ip.x <= it.width + 3) {
                const data = list[i]
                if (canAcceptTab(i, data)) {
                    entryDropTab = i
                    entryDropNew = false
                    return { kind: "tab", index: i, group: data.group, pinned: !!data.pinned, title: data.title }
                }
                entryDropTab = -1
                entryDropNew = false
                return null
            }
        }
        if (addChip.visible && addChip.enabled) {
            const ap = addChip.mapFromItem(null, scenePos.x, scenePos.y)
            if (ap.x >= -3 && ap.x <= addChip.width + 3) {
                entryDropTab = -1
                entryDropNew = true
                return { kind: "new", index: -1, group: -1, pinned: false, title: "" }
            }
        }
        entryDropTab = -1
        entryDropNew = false
        return null
    }

    // A tab dragged toward another place in the row (built-in or group's):
    // its chip comes along under the pointer (ghost) and the others make
    // way, the gap saying where it lands (makeWay); let go, it goes there.
    // 全部 stays first (Clipboard::moveTab).
    property bool dragging: false
    property int dragFrom: -1
    property int dropSlot: -1
    property real dragX: -1 // the pointer, in this item's coordinates
    // How far the tab at `index` stands aside for the one in hand: those
    // after its old place close that up, those from the gap on open it. The
    // tabs' own places (x) stay, so where it lands (slotAt) does not waver.
    function makeWay(index: int): real {
        if (!dragging || dragFrom <= 0 || dropSlot < 0 || index === dragFrom)
            return 0
        const held = chips.itemAt(dragFrom)
        const room = held ? held.width + row.spacing : 0
        return (index >= dropSlot ? room : 0) - (index > dragFrom ? room : 0)
    }
    function slotAt(x: real): int { // in the row's coordinates; never before 全部
        let slot = 1
        for (let i = 1; i < chips.count; ++i) {
            const it = chips.itemAt(i)
            if (!it || !it.visible)
                continue
            if (x >= it.x + it.width / 2)
                slot = i + 1
        }
        return slot
    }
    function dragTo(area: Item, mouseX: real) {
        const p = area.mapToItem(row, mouseX, 0)
        // A tab dragged past an end turns the row under it.
        if (p.x < flick.contentX + 16)
            flick.contentX = Math.max(0, flick.contentX - 16)
        else if (p.x > flick.contentX + flick.width - 16)
            flick.contentX = Math.min(Math.max(0, flick.contentWidth - flick.width), flick.contentX + 16)
        dragX = area.mapToItem(tabs, mouseX, 0).x
        dropSlot = slotAt(p.x)
    }
    // Let go, the tab in hand slides into the gap left for it (settling)
    // and is put there; taken away (the grab lost), the row is as it was.
    property bool settling: false
    property real settleX: 0 // the tab in hand on its way into the gap, in this item's coordinates
    function gapX(): real { // the gap's left edge, in the row's coordinates
        const held = chips.itemAt(dragFrom)
        if (!held)
            return 0
        if (dropSlot <= dragFrom)
            return chips.itemAt(dropSlot)?.x ?? held.x
        let x = held.x
        for (let i = dragFrom + 1; i < dropSlot; ++i)
            x += (chips.itemAt(i)?.width ?? 0) + row.spacing
        return x
    }
    function endDrag(commit = true) {
        if (commit && dragging && dragFrom > 0 && dropSlot >= 0 && SystemTheme.animations) {
            settleX = ghost.x
            settling = true
            settle.to = Theme.snap(flick.x + gapX() - flick.contentX, dpr)
            settle.start()
            return
        }
        finishDrag(commit)
    }
    function finishDrag(commit = true) {
        const from = dragFrom
        const slot = dropSlot
        settle.stop()
        settling = false
        dragging = false
        dragFrom = -1
        dropSlot = -1
        dragX = -1
        // The chip's own place, or right after it: where it already is.
        if (commit && from > 0 && slot >= 0 && slot !== from && slot !== from + 1)
            Qt.callLater(() => clipboard.moveTab(from, slot > from ? slot - 1 : slot))
    }
    NumberAnimation {
        id: settle
        target: tabs
        property: "settleX"
        duration: 120
        easing.type: Easing.OutCubic
        onFinished: tabs.finishDrag()
    }
    function startNaming(text, withColors = false) {
        nameText = text
        colored = withColors
        if (!withColors)
            noteColor = 0
        naming = true
        field.text = text
        field.selectAll()
        field.forceActiveFocus()
        Qt.callLater(() => flick.contentX = Math.max(0, flick.contentWidth - flick.width))
    }
    function stopNaming() { naming = false }

    property UiScale metrics: Theme.metrics
    readonly property real dpr: Screen.devicePixelRatio

    implicitHeight: tabs.metrics.tabsHeight

    Flickable {
        id: flick
        objectName: "clipTabsView"
        anchors.fill: parent
        // Test the two natural widths before reserving any space for filtering.
        // Using flick.width here would let a change of mode reverse itself.
        readonly property real room: tabs.width - 34 - orderChip.width // both margins and the gap before the controls
        readonly property bool showTypes: row.implicitWidth + types.implicitWidth + 4 <= room
        readonly property real filterWidth: tabs.naming ? 0 : 4 + (showTypes ? types.implicitWidth : filterChip.width)
        readonly property real rightControls: orderChip.width + filterWidth
        // Not all the tabs fit: room for the carets that say so (RowEnd), the
        // left one inside the window's sizing border.
        readonly property bool crowded: row.implicitWidth > room - filterWidth
        anchors.leftMargin: crowded ? 14 + tabs.edge : 14
        anchors.rightMargin: 14 + rightControls + (crowded ? 14 : 6)
        contentWidth: row.implicitWidth
        // Resizing or changing the compact filter's label can push the selected
        // group out of view without changing which group is active.
        onWidthChanged: Qt.callLater(tabs.revealActiveTab)
        // While a name is typed the box at the end stays in sight: the row is laid out
        // a moment after the box grows, so this follows the width it comes to.
        onContentWidthChanged: if (tabs.naming) contentX = Math.max(0, contentWidth - width)
        contentHeight: height
        flickableDirection: Flickable.HorizontalFlick
        boundsBehavior: Flickable.StopAtBounds
        interactive: !tabs.dragging
        clip: true

        RowWheel {
            id: rowWheel
            view: flick
        }

        Row {
            id: row
            anchors.verticalCenter: parent.verticalCenter
            spacing: 6
            // On whole device pixels wherever it has scrolled to, a fiftieth
            // of one to the right (see SettingsWindow): the tabs' names are
            // centred, often on half pixels.
            transform: Translate {
                x: {
                    const dpr = Screen.devicePixelRatio
                    const deviceX = (tabs.parentLeft + tabs.x + flick.x + flick.contentItem.x + row.x) * dpr
                    return (Math.round(deviceX) - deviceX + 0.02) / dpr
                }
            }

            Repeater {
                id: chips
                model: tabs.clipboard.categories

                // A chip on the style's chipSurface (role "group"); while
                // it is dragged the chip in hand (ghost below) is the one
                // seen, and the others stand aside for it (makeWay).
                delegate: Item {
                    id: chip

                    required property int index
                    required property var modelData
                    objectName: "clipTab" + index
                    readonly property bool active: index === tabs.clipboard.category

                    visible: !tabs.noting
                    width: card.width
                    height: card.height
                    opacity: tabs.dragging && tabs.dragFrom === chip.index ? 0 : 1
                    transform: Translate {
                        x: tabs.makeWay(chip.index)
                        Behavior on x {
                            enabled: SystemTheme.animations && tabs.dragging
                            NumberAnimation { duration: 120; easing.type: Easing.OutCubic }
                        }
                    }
                    onActiveChanged: if (active) Qt.callLater(() => tabs.ensureVisible(chip))

                    ClipTabChip {
                        id: card
                        title: chip.modelData.title
                        pinned: chip.modelData.pinned
                        active: chip.active
                        isAll: chip.index === 0
                        hovered: area.containsMouse
                        pressed: area.pressed
                        dragged: tabs.dragging
                        dropTarget: tabs.entryDropTab === chip.index
                    }

                    MouseArea {
                        id: area
                        anchors.fill: parent
                        hoverEnabled: true
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        cursorShape: Qt.PointingHandCursor
                        // A tab dragged is moved, not the row scrolled (a wheel
                        // still turns it; dragTo follows the pointer past an end).
                        preventStealing: true
                        property real pressX: 0
                        property real pressY: 0
                        property bool moved: false // it went to another place: let go, not a click
                        onPressed: (mouse) => {
                            moved = false
                            if (mouse.button === Qt.LeftButton) {
                                pressX = mouse.x
                                pressY = mouse.y
                                tabs.dragFrom = chip.index
                            }
                        }
                        onPositionChanged: (mouse) => {
                            if (!pressed || tabs.dragFrom !== chip.index)
                                return
                            if (!tabs.dragging) {
                                if (chip.index === 0
                                        || Math.hypot(mouse.x - pressX, mouse.y - pressY) < Application.styleHints.startDragDistance)
                                    return
                                tabs.dragging = true
                                moved = true
                            }
                            tabs.dragTo(area, mouse.x)
                        }
                        onReleased: if (tabs.dragFrom === chip.index) tabs.endDrag(tabs.dragging)
                        onCanceled: if (tabs.dragFrom === chip.index) tabs.endDrag(false)
                        onClicked: (mouse) => {
                            if (moved) { // let go: it moved, it did not choose
                                moved = false
                                return
                            }
                            tabs.dragFrom = -1
                            if (mouse.button === Qt.RightButton)
                                tabs.menuRequested(chip.index, area.mapToGlobal(mouse.x, mouse.y))
                            else
                                tabs.clipboard.category = chip.index
                        }
                    }
                }
            }

            Item { // naming a group
                visible: tabs.naming
                // As wide as what is typed, or as the words that say what to type.
                width: Math.max(120, Math.max(field.contentWidth, field.text.length === 0 ? hintMetrics.advanceWidth : 0) + 28)

                TextMetrics { // measured apart from the items laid out in the box
                    id: hintMetrics
                    font: field.font
                    text: tabs.namePlaceholder
                }
                height: tabs.metrics.chipHeight + 2

                Hook { // the style's field, always focused here
                    id: namePart
                    anchors.fill: parent
                    part: Theme.inputField
                    focused: true
                    dpr: tabs.dpr
                }

                TextInput {
                    id: field
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    verticalAlignment: TextInput.AlignVCenter
                    clip: true
                    // A note in the colour picked: as the list will show it.
                    color: tabs.colored && tabs.noteColor > 0 ? Theme.noteColors[tabs.noteColor - 1] : namePart.out("textColor", Theme.text)
                    font.pixelSize: tabs.metrics.uiTab
                    selectByMouse: true
                    selectionColor: Theme.textSelection
                    selectedTextColor: Theme.text
                    maximumLength: tabs.nameLength
                    Keys.onPressed: (event) => {
                        if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                            tabs.nameCommitted(field.text.trim())
                            event.accepted = true
                        } else if (event.key === Qt.Key_Escape) {
                            if (field.preeditText.length === 0) { // Esc while composing belongs to the input method
                                tabs.nameCancelled()
                                event.accepted = true
                            }
                        } else if (event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab) {
                            event.accepted = true // stays in the field; a note's colour is the next one
                            if (tabs.colored) {
                                const count = Theme.noteColors.length + 1
                                tabs.noteColor = (tabs.noteColor + (event.key === Qt.Key_Tab ? 1 : count - 1)) % count
                            }
                        }
                    }
                    onActiveFocusChanged: if (!activeFocus && tabs.naming) tabs.nameCancelled()

                    Text {
                        anchors.fill: parent
                        verticalAlignment: Text.AlignVCenter
                        visible: field.text.length === 0 && field.preeditText.length === 0
                        text: tabs.namePlaceholder
                        color: namePart.out("placeholderColor", Theme.faint)
                        font: field.font
                    }
                }
            }

            Row { // a note's colour: none, then Theme.noteColors (GitHub #398)
                id: swatches
                visible: tabs.naming && tabs.colored
                anchors.verticalCenter: parent.verticalCenter
                spacing: 0
                property int hovered: -1

                Repeater {
                    model: Theme.noteColors.length + 1

                    delegate: Item {
                        id: swatch
                        required property int index
                        readonly property bool none: index === 0
                        readonly property color ink: none ? Theme.subtext : Theme.noteColors[index - 1]
                        readonly property bool picked: tabs.noteColor === index
                        // One logical px drawn on whole device pixels (Theme.edge), the dot inside it.
                        readonly property real line: Theme.edge(tabs.dpr)
                        width: 22
                        height: tabs.metrics.chipHeight + 2
                        Accessible.role: Accessible.RadioButton
                        Accessible.name: none ? qsTr("无颜色") : tabs.colorNames[index - 1]
                        Accessible.checked: picked

                        Rectangle { // picked (or under the mouse): a ring around it
                            readonly property real size: Theme.snap(18, tabs.dpr)
                            x: Theme.snap((swatch.width - size) / 2, tabs.dpr)
                            y: Theme.snap((swatch.height - size) / 2, tabs.dpr)
                            width: size
                            height: size
                            radius: size / 2
                            color: "transparent"
                            border.width: swatch.line
                            border.color: swatch.ink
                            visible: swatch.picked || swatchArea.containsMouse
                            opacity: swatch.picked ? 1 : 0.45
                        }
                        Rectangle { // the colour; none: an empty circle
                            readonly property real size: Theme.snap(12, tabs.dpr)
                            x: Theme.snap((swatch.width - size) / 2, tabs.dpr)
                            y: Theme.snap((swatch.height - size) / 2, tabs.dpr)
                            width: size
                            height: size
                            radius: size / 2
                            color: swatch.none ? "transparent" : swatch.ink
                            border.width: swatch.none ? swatch.line : 0
                            border.color: swatch.ink
                        }
                        MouseArea {
                            id: swatchArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onContainsMouseChanged: swatches.hovered = containsMouse ? swatch.index : (swatches.hovered === swatch.index ? -1 : swatches.hovered)
                            onClicked: tabs.noteColor = swatch.index // the box keeps the focus: a MouseArea takes none
                        }
                    }
                }
            }

            Item { // + : a new group
                id: addChip
                objectName: "clipTabAdd"
                visible: !tabs.naming
                // Keep the scroll range, but don't leave half a plus beside the scroll arrow.
                enabled: x + width <= flick.contentX + flick.width + 0.5
                opacity: enabled ? 1 : 0
                width: height
                height: tabs.metrics.chipHeight + 2

                Hook { // the style's key, flat until hovered, round as the chips
                    id: addKey
                    anchors.fill: parent
                    part: Theme.keySurface
                    hovered: addArea.containsMouse || tabs.entryDropNew
                    pressed: addArea.pressed
                    flat: true
                    corner: Theme.chipRadius
                    role: "toolbar"
                    dpr: tabs.dpr
                }

                Rectangle {
                    anchors.fill: parent
                    visible: tabs.entryDropNew
                    radius: Theme.chipRadius
                    color: Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.14)
                    border.width: Theme.edge(tabs.dpr) * 2
                    border.color: Theme.accent
                }

                Glyph {
                    x: Theme.snap((parent.width - width) / 2, Screen.devicePixelRatio) // on whole device pixels
                    y: Theme.snap((parent.height - height) / 2, Screen.devicePixelRatio)
                    glyph: "" // Add
                    size: tabs.metrics.dense ? 18 : 24 // as the header's pin button (RowAction)
                    color: addKey.out("foreground", addArea.containsMouse ? Theme.text : Theme.subtext)
                    inkScale: addKey.out("contentScale", 1)
                }

                MouseArea {
                    id: addArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        addTip.dismiss()
                        tabs.clipboard.groupNameRequested(-2, 0) // a new, empty group
                    }
                }
            }
        }
    }

    RowEnd { // more tabs to the left: in the row's own margin
        wheel: rowWheel
        x: tabs.edge
        height: parent.height
    }
    RowEnd { // more to the right, before the order button
        wheel: rowWheel
        forward: true
        x: flick.x + flick.width
        height: parent.height
    }

    ClipTabChip { // the tab in hand: follows the pointer along the row
        id: ghost
        readonly property var held: tabs.dragging && tabs.dragFrom >= 0 && tabs.dragFrom < tabs.clipboard.categories.length
                                    ? tabs.clipboard.categories[tabs.dragFrom] : null
        objectName: "clipTabGhost"
        visible: held !== null
        z: 4
        // Within the row, and never over 全部, which stays first.
        readonly property real least: {
            const all = chips.itemAt(0)
            return Math.max(0, flick.x + (all ? all.x + all.width + row.spacing : 0) - flick.contentX)
        }
        x: tabs.settling ? tabs.settleX
                         : Theme.snap(Math.max(least, Math.min(flick.x + flick.width - width, tabs.dragX - width / 2)), tabs.dpr)
        y: Theme.snap((tabs.height - height) / 2, tabs.dpr)
        title: held ? held.title : ""
        pinned: held ? held.pinned : false
        active: tabs.dragFrom === tabs.clipboard.category
        isAll: tabs.dragFrom === 0
        pressed: !tabs.settling
    }

    MouseArea { // the closed hand over the row while a tab is dragged; no click into it as the tab settles
        anchors.fill: parent
        visible: tabs.dragging
        z: 3
        acceptedButtons: tabs.settling ? Qt.AllButtons : Qt.NoButton
        cursorShape: tabs.settling ? Qt.ArrowCursor : Qt.ClosedHandCursor
    }

    readonly property string activeType: clipboard.typeFilter ?? "all"
    function typeTitle(key: string): string {
        switch (key) {
        case "text": return qsTr("文本")
        case "links": return qsTr("链接")
        case "images": return qsTr("图片")
        case "files": return qsTr("文件")
        default: return qsTr("类型")
        }
    }

    component TypeKey: Item {
        id: button
        required property string label
        required property bool active
        required property int textSize
        property bool menu: false
        readonly property bool hovered: area.containsMouse
        readonly property color foreground: key.out("foreground", active ? Theme.accentText : hovered ? Theme.text : Theme.subtext)
        readonly property real dpr: Screen.devicePixelRatio
        signal chosen()
        signal cleared()

        width: Math.ceil(title.implicitWidth) + (menu ? 30 : 12)
        Accessible.role: Accessible.Button
        Accessible.name: label
        Accessible.checkable: !menu
        Accessible.checked: !menu && active
        Accessible.onPressAction: chosen()

        Hook {
            id: key
            anchors.fill: parent
            part: Theme.keySurface
            hovered: area.containsMouse
            pressed: area.pressed
            checked: button.active
            flat: !button.active
            corner: Theme.chipRadius
            role: "toolbar"
            dpr: button.dpr
        }
        Text {
            id: title
            anchors.verticalCenter: parent.verticalCenter
            anchors.verticalCenterOffset: key.out("contentOffsetY", 0)
            x: button.menu ? 8 : 6
            text: button.label
            textFormat: Text.PlainText
            color: button.foreground
            font.pixelSize: button.textSize
        }
        MouseArea {
            id: area
            anchors.fill: parent
            hoverEnabled: true
            acceptedButtons: Qt.LeftButton | Qt.RightButton
            cursorShape: Qt.PointingHandCursor
            onClicked: mouse => {
                if (mouse.button === Qt.LeftButton)
                    button.chosen()
                else if (button.active)
                    button.cleared()
                else if (button.menu)
                    button.chosen()
            }
        }
    }

    Row {
        id: types
        visible: !tabs.naming && flick.showTypes
        anchors.right: orderChip.left
        anchors.rightMargin: 4
        anchors.verticalCenter: parent.verticalCenter
        spacing: 2

        Repeater {
            model: ["text", "links", "images", "files"]
            delegate: TypeKey {
                required property string modelData
                objectName: "clipType-" + modelData
                label: tabs.typeTitle(modelData)
                active: tabs.activeType === modelData
                height: orderChip.height
                textSize: tabs.metrics.uiTab
                onChosen: tabs.clipboard.setTypeFilter(active ? "all" : modelData)
                onCleared: tabs.clipboard.setTypeFilter("all")
            }
        }
    }

    TypeKey {
        id: filterChip
        objectName: "clipTypeFilterButton"
        visible: !tabs.naming && !flick.showTypes
        anchors.right: orderChip.left
        anchors.rightMargin: 4
        anchors.verticalCenter: parent.verticalCenter
        height: orderChip.height
        textSize: tabs.metrics.uiTab
        menu: true
        active: tabs.activeType !== "all"
        label: tabs.typeTitle(tabs.activeType)
        Accessible.name: active ? qsTr("类型筛选：%1").arg(label) : qsTr("按类型筛选")
        onChosen: {
            filterTip.dismiss()
            tabs.filterMenuRequested(filterChip)
        }
        onCleared: {
            filterTip.dismiss()
            tabs.clipboard.setTypeFilter("all")
        }

        Glyph {
            anchors.right: parent.right
            anchors.rightMargin: 6
            anchors.verticalCenter: parent.verticalCenter
            glyph: "ph:caret-down"
            size: 12
            color: filterChip.foreground
        }
    }

    // How the list is ordered: "固定" first (in its own order), or all newest
    // first (Clipboard.pinnedFirst). A group's tab has its own order either way.
    Item {
        id: orderChip
        anchors.right: parent.right
        anchors.rightMargin: 14
        anchors.verticalCenter: parent.verticalCenter
        width: height
        height: tabs.metrics.chipHeight + 2
        Accessible.role: Accessible.Button
        Accessible.name: tabs.clipboard.pinnedFirst ? qsTr("取消固定排在最前") : qsTr("固定排在最前")
        Accessible.checkable: true
        Accessible.checked: tabs.clipboard.pinnedFirst
        Accessible.onPressAction: tabs.clipboard.pinnedFirst = !tabs.clipboard.pinnedFirst

        Hook { // the style's key: "固定的排在最前" on is its checked state
            id: orderKey
            anchors.fill: parent
            part: Theme.keySurface
            hovered: orderArea.containsMouse
            pressed: orderArea.pressed
            checked: tabs.clipboard.pinnedFirst
            flat: true
            corner: Theme.chipRadius
            role: "toolbar"
            dpr: tabs.dpr
        }

        Glyph {
            x: Theme.snap((parent.width - width) / 2, tabs.dpr) // on whole device pixels
            y: Theme.snap((parent.height - height) / 2, tabs.dpr)
            glyph: "" // Sort
            size: tabs.metrics.dense ? 18 : 24 // as the header's pin button (RowAction)
            color: orderKey.out("foreground", tabs.clipboard.pinnedFirst ? Theme.accentText : orderArea.containsMouse ? Theme.text : Theme.subtext)
            inkScale: orderKey.out("contentScale", 1)
        }

        MouseArea {
            id: orderArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: {
                orderTip.dismiss()
                tabs.clipboard.pinnedFirst = !tabs.clipboard.pinnedFirst
            }
        }
    }

    HoverTip {
        id: filterTip
        target: !tabs.suppressTips && !tabs.dragging && filterChip.hovered ? filterChip : null
        text: filterChip.active ? qsTr("当前仅看%1（点击切换，右键清除筛选）").arg(filterChip.label)
                                : qsTr("按类型筛选：文本、链接、图片、文件")
    }

    HoverTip {
        id: orderTip
        target: !tabs.suppressTips && !tabs.dragging && orderArea.containsMouse ? orderChip : null
        text: tabs.clipboard.pinnedFirst ? qsTr("固定的始终排在最前（可拖动调整顺序）。点一下改为平时按时间")
                                         : qsTr("平时按时间，搜索时固定优先。点一下让平时也固定排在最前")
    }

    function revealActiveTab() {
        if (!flick.crowded || tabs.naming || tabs.dragging || tabs.suppressTips || flick.moving)
            return
        const item = chips.itemAt(tabs.clipboard.category)
        if (item)
            ensureVisible(item)
    }

    function ensureVisible(item) {
        const x = item.mapToItem(row, 0, 0).x
        if (x < flick.contentX)
            flick.contentX = x
        else if (x + item.width > flick.contentX + flick.width)
            flick.contentX = x + item.width - flick.width
    }

    HoverTip {
        id: addTip
        target: !tabs.suppressTips && !tabs.dragging && addArea.containsMouse ? addChip : null
        text: qsTr("新建分组：放进分组的内容不会过期")
    }

    HoverTip {
        target: swatches.hovered >= 0 ? swatches : null
        text: (swatches.hovered === 0 ? qsTr("不用颜色") : swatches.hovered > 0 ? qsTr("备注用%1色").arg(tabs.colorNames[swatches.hovered - 1]) : "")
              + qsTr("（Tab 键也能切换）")
    }
}
