pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// The context menu of a row (a search result, a clipboard entry), drawn to
// match the launcher (Windows 11 style). A window of its own, so it can
// extend past the launcher's edges; it never takes the focus, so the page
// forwards the keys to handleKey(). `host` is the page's view-model: it
// knows the screen area (screenArea) and styles the window (prepareMenuWindow).
Window {
    id: menu

    required property QtObject host
    property int row: -1
    property var key // what the row was (a path): the page closes the menu if a refresh puts another there
    property var entries: []
    property var parentList: null
    property int highlighted: -1
    property real heightLimit: Infinity
    property bool keyboardHighlight: false
    property point pointerPosition: Qt.point(-1, -1)

    readonly property real padding: Theme.menuPadding
    readonly property int itemHeight: Theme.menuItemHeight
    readonly property real dpr: Screen.devicePixelRatio
    // Up for the user: not while it is drawn ahead (prewarm), unseen.
    readonly property bool opened: visible && !reveal.prewarming

    signal triggered(int row, int action)

    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.WindowDoesNotAcceptFocus
    color: Theme.menuBackground
    height: Math.min(content.implicitHeight + 2 * padding, heightLimit)

    // Seen once its frame is drawn: never white while a first frame sets up
    // the window's graphics, nor with the entries it had when last hidden.
    PopupReveal {
        id: reveal
        window: menu
    }

    // `pos`: global point (logical pixels) for the top-left corner (`upward`:
    // the bottom-left one); the menu flips left / up (down) when it would
    // leave the screen there.
    // With a button anchor, align the right edges and fit on one side of it.
    function popup(row, key, items, pos, fromKeyboard, upward, anchor = null) {
        parentList = null
        if (!place(row, key, items, pos, fromKeyboard, upward, anchor))
            return
        reveal.show()
        raise()
    }

    // Drawn once ahead, unseen, then hidden again: a window's first frame
    // sets up its graphics, which takes a second or more on some PCs, and the
    // first right-click would wait for it. What it draws is never seen.
    function prewarm(pos) {
        if (!visible && place(-1, undefined, [{ text: "Win顺" }], pos, false, false))
            reveal.prewarm()
    }

    function place(row, key, items, pos, fromKeyboard, upward, anchor = null) {
        menu.row = row
        menu.key = key
        entries = items
        if (entries.length === 0) {
            dismiss()
            return false
        }
        let w = 0
        for (let i = 0; i < repeater.count; ++i)
            w = Math.max(w, repeater.itemAt(i).implicitWidth)
        const area = host.screenArea(pos)
        content.forceLayout() // its height for these entries, now
        const naturalHeight = content.implicitHeight + 2 * padding
        const maxWidth = area.width > 0 ? area.width : Infinity
        width = Math.min(Math.max(240, w + 2 * padding), anchor ? Math.min(440, maxWidth) : maxWidth)
        heightLimit = area.height > 0 ? area.height : Infinity

        let x = pos.x
        let y = upward ? pos.y - height : pos.y
        if (anchor) {
            const preferredHeight = Math.min(naturalHeight, 12 * itemHeight + 2 * padding)
            const above = anchor.mapToGlobal(0, -4).y
            const roomBelow = area.y + area.height - pos.y
            const roomAbove = above - area.y
            const placeAbove = area.height > 0 && preferredHeight > roomBelow && roomAbove > roomBelow
            const available = area.height > 0 ? Math.max(itemHeight + 2 * padding, placeAbove ? roomAbove : roomBelow) : Infinity
            heightLimit = Math.min(preferredHeight, available)
            x = pos.x - width
            y = placeAbove ? above - height : pos.y
        }
        if (area.width > 0) {
            if (!anchor && x + width > area.x + area.width)
                x = x - width
            if (!anchor && (upward ? y < area.y : y + height > area.y + area.height))
                y = upward ? pos.y : y - height
            x = Math.max(area.x, Math.min(x, area.x + area.width - width))
            y = Math.max(area.y, Math.min(y, area.y + area.height - height))
        }
        menu.setGeometry(Math.round(x), Math.round(y), width, height)
        viewport.cancelFlick()
        viewport.contentY = 0
        pointerPosition = Qt.point(-1, -1)
        moveHighlight(fromKeyboard ? step(-1, 1) : -1)
        host.prepareMenuWindow(menu)
        return true
    }

    function dismiss() {
        parentList = null
        visible = false
        highlighted = -1
    }

    function activate(i) {
        const entry = entries[i]
        if (!entry || entry.separator || entry.heading || entry.enabled === false)
            return
        // One level of choices in this same non-activating window.
        if (entry.choices) {
            parentList = { items: entries, index: i, pos: Qt.point(x, y) }
            place(row, key, entry.choices, parentList.pos, false, false)
            moveHighlight(step(0, 1)) // first action after Back
            return
        }
        if (entry.back && parentList) {
            const previous = parentList
            parentList = null
            place(row, key, previous.items, previous.pos, false, false)
            moveHighlight(previous.index)
            return
        }
        const r = row
        dismiss()
        triggered(r, entry.action)
    }

    // Next selectable entry from `from` in direction `delta`, wrapping around.
    function step(from, delta) {
        const n = entries.length
        let i = from
        for (let k = 0; k < n; ++k) {
            i = ((i + delta) % n + n) % n
            if (!entries[i].separator && !entries[i].heading && entries[i].enabled !== false)
                return i
        }
        return -1
    }

    function moveHighlight(index) {
        keyboardHighlight = index >= 0
        highlighted = index
        if (!current)
            return
        if (current.y < viewport.contentY)
            viewport.contentY = current.y
        else if (current.y + current.height > viewport.contentY + viewport.height)
            viewport.contentY = current.y + current.height - viewport.height
    }

    function pointAt(index, position) {
        // Scrolling can deliver hover events even while the pointer is stationary.
        const moved = pointerPosition.x >= 0 && (Math.abs(position.x - pointerPosition.x) * dpr >= 0.5
                                                || Math.abs(position.y - pointerPosition.y) * dpr >= 0.5)
        pointerPosition = position
        if (keyboardHighlight && !moved)
            return
        keyboardHighlight = false
        highlighted = index
    }

    // The entry whose chord, shown beside it, is this key; -1 for none. One
    // that cannot be picked has none.
    function entryForKey(event) {
        for (let i = 0; i < entries.length; ++i) {
            const entry = entries[i]
            if (entry.shortcut && !entry.separator && !entry.heading && entry.enabled !== false
                    && (SearchKeys.chordMatches(entry.shortcut, event.key, event.modifiers)
                        || (entry.alternateShortcut && SearchKeys.chordMatches(entry.alternateShortcut, event.key, event.modifiers))))
                return i
        }
        return -1
    }

    // Returns true when the key was for the menu.
    function handleKey(event) {
        if (event.key === Qt.Key_O && (event.modifiers & ~Qt.KeypadModifier) === Qt.ControlModifier) {
            if (highlighted < 0)
                moveHighlight(step(-1, 1))
            return true
        }
        // Ctrl, Shift or Alt going down: the first half of a chord an entry
        // shows, perhaps, so the menu stays for the second.
        if ([Qt.Key_Control, Qt.Key_Shift, Qt.Key_Alt, Qt.Key_Meta].includes(event.key))
            return false
        // A chord shown beside an entry does what the entry does, for the
        // menu's row (website feedback d2e51511: it only closed the menu).
        // Before the menu's own keys, so Ctrl+Enter is the entry that shows
        // it and not Enter on the one highlighted.
        if ((event.modifiers & (Qt.ControlModifier | Qt.ShiftModifier | Qt.AltModifier | Qt.MetaModifier)) !== 0) {
            const chord = entryForKey(event)
            if (chord >= 0) {
                activate(chord)
                return true
            }
        }
        switch (event.key) {
        case Qt.Key_Down: moveHighlight(step(highlighted, 1)); return true
        case Qt.Key_Up: moveHighlight(step(highlighted < 0 ? 0 : highlighted, -1)); return true
        case Qt.Key_Home: moveHighlight(step(-1, 1)); return true
        case Qt.Key_End: moveHighlight(step(0, -1)); return true
        case Qt.Key_Return:
        case Qt.Key_Enter:
        case Qt.Key_Space:
            if (highlighted >= 0)
                activate(highlighted)
            else
                dismiss()
            return true
        case Qt.Key_Escape:
        case Qt.Key_Left:
            if (parentList)
                activate(0)
            else
                dismiss()
            return true
        case Qt.Key_Menu:
            dismiss()
            return true
        case Qt.Key_Right:
            if (entries[highlighted]?.choices)
                activate(highlighted)
            return true
        case Qt.Key_PageUp:
        case Qt.Key_PageDown:
            return true
        default: {
            const single = entryForKey(event) // F2, Delete: a key alone that the menu has no use of its own for
            if (single >= 0) {
                activate(single)
                return true
            }
            dismiss() // typing goes on in the search box
            return false
        }
        }
    }

    // The highlight under the item chosen or pointed at: one for the whole
    // menu (the style's rowHighlight, role "menu"), jumping from item to item
    // or sliding as the style says (Theme.rowSlide).
    readonly property Item current: highlighted >= 0 && highlighted < repeater.count ? repeater.itemAt(highlighted) : null
    Flickable {
        id: viewport
        objectName: "contextMenuViewport"
        anchors.fill: parent
        anchors.topMargin: menu.padding
        anchors.bottomMargin: menu.padding
        clip: true
        contentWidth: width
        contentHeight: content.implicitHeight
        flickableDirection: Flickable.VerticalFlick
        boundsBehavior: Flickable.StopAtBounds
        interactive: contentHeight > height
    }
    Hook {
        id: highlight
        objectName: "contextMenuHighlight"
        parent: viewport.contentItem

        readonly property real wantedY: menu.current ? content.y + menu.current.y : 0
        property bool placed: false // it stood under an item before: slides from there
        property real shownY: 0

        visible: menu.current !== null
        x: content.x
        y: shownY
        width: menu.width - 2 * menu.padding
        height: menu.itemHeight
        // A part that knows the menu (declares `role`, or `inMenu` as brand's
        // does) draws the item's fill; one that does not (a list's highlight)
        // leaves it to the menu's own.
        readonly property bool inMenu: item !== null && ("role" in item || "inMenu" in item)
        part: Theme.rowHighlight
        hovered: inMenu
        position: shownY
        role: "menu"
        dpr: menu.dpr

        Rectangle {
            anchors.fill: parent
            visible: !highlight.inMenu
            radius: Theme.menuItemRadius
            color: Theme.menuHover
        }

        onWantedYChanged: {
            const had = placed
            placed = menu.current !== null
            if (had && placed && Theme.rowSlide > 0 && SystemTheme.animations) {
                slide.to = wantedY
                slide.restart()
            } else {
                slide.stop()
                shownY = wantedY
            }
        }
        NumberAnimation {
            id: slide
            target: highlight
            property: "shownY"
            duration: Theme.rowSlide
            easing.type: Easing.OutCubic
        }
    }

    Column {
        id: content
        parent: viewport.contentItem
        z: 1 // the highlight is behind the labels and icons
        x: menu.padding

        Repeater {
            id: repeater
            model: menu.entries

            delegate: Item {
                id: entry
                objectName: "contextMenuEntry-" + index

                required property var modelData
                required property int index
                readonly property bool separator: modelData.separator === true
                readonly property bool heading: modelData.heading === true
                readonly property bool disabled: modelData.enabled === false // shown, cannot be picked
                readonly property bool danger: modelData.danger === true

                width: menu.width - 2 * menu.padding
                height: separator ? 9 : heading ? 24 : menu.itemHeight
                implicitWidth: separator ? 0 : heading ? 28 + headingLabel.implicitWidth
                    : 44 + label.implicitWidth + 40 + shortcut.implicitWidth + 14

                Hook { // the style's seam, edge to edge
                    visible: entry.separator
                    anchors.verticalCenter: parent.verticalCenter
                    x: -menu.padding
                    width: menu.width
                    height: Theme.edge(menu.dpr)
                    part: Theme.separator
                    dpr: menu.dpr
                }

                Text {
                    id: headingLabel
                    visible: entry.heading
                    x: 14
                    width: Math.max(0, parent.width - 28)
                    anchors.verticalCenter: parent.verticalCenter
                    text: entry.modelData.text ?? ""
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    color: Theme.subtext
                    font.pixelSize: Theme.menuCaptionSize
                    font.weight: Font.DemiBold
                }

                Glyph {
                    visible: !entry.separator && !entry.heading && icon.status !== Image.Ready
                    x: 14
                    anchors.verticalCenter: parent.verticalCenter
                    // `checked: true` marks the entry as on (a column that is shown) in the icon's place
                    glyph: entry.modelData.checked === true ? String.fromCharCode(0xE73E) : (entry.modelData.glyph ?? "") // CheckMark
                    size: 18
                    color: entry.disabled ? Theme.faint : entry.danger ? Theme.danger : Theme.text
                }

                Image {
                    id: icon
                    x: 14
                    width: 18
                    height: width
                    anchors.verticalCenter: parent.verticalCenter
                    source: menu.visible && !entry.heading && entry.y + entry.height > viewport.contentY
                            && entry.y < viewport.contentY + viewport.height ? (entry.modelData.icon ?? "") : ""
                    sourceSize: Qt.size(Math.ceil(width * menu.dpr), Math.ceil(height * menu.dpr))
                    fillMode: Image.PreserveAspectFit
                    asynchronous: true
                    visible: status === Image.Ready
                }

                Text {
                    id: label
                    visible: !entry.separator && !entry.heading
                    x: 44
                    width: Math.max(0, parent.width - x - (shortcut.text.length ? shortcut.width + 26 : 18))
                    anchors.verticalCenter: parent.verticalCenter
                    text: entry.modelData.text ?? ""
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    color: entry.disabled ? Theme.faint : entry.danger ? Theme.danger : Theme.text
                    font.pixelSize: Theme.menuTextSize
                }

                Glyph {
                    visible: !!entry.modelData.choices
                    anchors.right: parent.right
                    anchors.rightMargin: 14
                    anchors.verticalCenter: parent.verticalCenter
                    glyph: "ph:caret-right"
                    color: Theme.subtext
                }

                Text {
                    id: shortcut
                    visible: !entry.separator && !entry.heading
                    anchors.right: parent.right
                    anchors.rightMargin: 14
                    anchors.verticalCenter: parent.verticalCenter
                    text: entry.modelData.shortcut ?? ""
                    color: Theme.faint
                    font.pixelSize: Theme.menuCaptionSize
                }

                MouseArea {
                    id: pointerArea
                    anchors.fill: parent
                    enabled: !entry.separator && !entry.heading && !entry.disabled
                    hoverEnabled: true
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    onPositionChanged: mouse => menu.pointAt(entry.index,
                        pointerArea.mapToItem(menu.contentItem, mouse.x, mouse.y))
                    onExited: if (!menu.keyboardHighlight && menu.highlighted === entry.index) menu.highlighted = -1
                    onClicked: menu.activate(entry.index)
                }
            }
        }
    }

    ListScrollBar {
        flickable: viewport
        anchors.right: viewport.right
        anchors.top: viewport.top
        anchors.bottom: viewport.bottom
        dpr: menu.dpr
    }

    WindowEdge { body: false } // the menu's colour is the window's
}
