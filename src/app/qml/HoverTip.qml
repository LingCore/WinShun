pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// A Windows 11 style tooltip for whichever item `target` names (null: none).
// It appears after the mouse rests on a target for a moment, above it (below
// when there is no room) and kept inside the window. One tip can serve a group
// of neighbours: when `target` moves to another item while the tip is up, it
// glides over and takes the new text instead of hiding and showing again. It
// lives on the window's content item, so a clipping list cannot cut it off.
//
// It goes with the thing it was up for (GitHub #576): a click that was taken
// (the host calls dismiss(), as Windows' own tips go) keeps it away until the
// mouse comes to the target anew, and a target that moved in its window (the
// footer, as the list above it grew or went) is left behind, not followed;
// the tip comes up afresh there if the mouse still rests on it.
//
// The bubble is made the first time the tip shows, then kept: most tips (one
// in every result and clipboard row, one per button) never show, and until
// then a tip is only this item and its timer.
Item {
    id: tip

    property Item target
    property string text
    property string shortcut
    property int delay: 250
    property real maxWidth: 0 // the label wraps beyond this (0: only at the window's edges)
    property int linger: 150 // after the mouse leaves: time to reach a neighbour
    property real dpr: 0 // the window's, passed by a host that has it (GitHub #111)
    property QtObject host: null // permits a non-activating window when the host is too short
    // The bubble stays below this line of the window: what is above it is not
    // to be covered (the search box, by the tip of a footer right under it).
    property real ceiling: 0
    // The bubble stays above this line of the window (0: the window's bottom):
    // what lies below it is not to be entered (a native PreviewHost popup over
    // PreviewWindow's body, GitHub #833). With `host`, it detaches there instead.
    property real floor: 0
    property bool detached: false
    // Shown even with 外观 › 悬停提示 off (SystemTheme.hoverTips, GitHub #368):
    // the tip is all the thing is there for (InfoDot's "i", a setting's note).
    property bool essential: false
    // Tip category (GitHub #440): "interface" (UI chrome, type strip, toolbar
    // buttons, shortcut keys), "action" (result/clipboard row actions and full
    // timestamps), or "path" (folder menu full paths).
    property string kind: "interface"
    readonly property bool allowed: essential || (SystemTheme.hoverTips
        && (kind === "action" ? SystemTheme.hoverTipsActions
          : kind === "path"   ? SystemTheme.hoverTipsPaths
                              : SystemTheme.hoverTipsInterface))

    property bool shown: false

    // What is on screen. Kept while the tip fades out so it does not go blank.
    property Item anchor: null
    property string shownText
    property string shownShortcut

    // Where the bubble settles (it glides there from the last target).
    property real bubbleX: 0
    property real bubbleY: 0
    property point placedAt // where `anchor` was in the window when the bubble was placed
    property Item bubble: null
    property Window detachedPopup: null
    readonly property real fullWidth: bubble ? bubble.fullWidth : 0

    parent: anchor ? anchor.Window.contentItem : null
    z: 1000
    visible: bubble !== null && bubble.opacity > 0

    // `target` and the texts usually change together; settle once they all have.
    onTargetChanged: Qt.callLater(sync)
    onTextChanged: Qt.callLater(sync)
    onShortcutChanged: Qt.callLater(sync)
    onFloorChanged: if (shown) place()
    onFullWidthChanged: if (shown) place()
    onAllowedChanged: {
        if (!allowed) {
            timer.stop()
            shown = false
        } else if (target) {
            Qt.callLater(sync)
        }
    }
    Connections {
        target: tip.parent
        function onHeightChanged() { tip.resized() }
        function onWidthChanged() { tip.resized() }
    }

    // Gone, and not back while the mouse stays on this target.
    function dismiss() {
        timer.stop()
        shown = false
    }

    // The window has another size: the room for the bubble changed, or the
    // target went elsewhere in it, from under the mouse most of the time.
    function resized() {
        if (!shown || !anchor || !parent)
            return
        const p = anchor.mapToItem(parent, 0, 0)
        if (Math.abs(p.x - placedAt.x) < 0.5 && Math.abs(p.y - placedAt.y) < 0.5) {
            place()
            return
        }
        dismiss()
        Qt.callLater(sync) // still pointed at where it is now: up again after the usual wait
    }

    function sync() {
        if (target && allowed) {
            if (timer.hiding)
                timer.stop()
            if (shown) {
                latch()
                place()
            } else if (!timer.running) {
                timer.hiding = false
                timer.restart()
            }
        } else {
            if (!timer.hiding)
                timer.stop()
            if (shown && !timer.running) {
                timer.hiding = true
                timer.restart()
            }
        }
    }

    function latch() {
        anchor = target
        shownText = text
        shownShortcut = shortcut
        if (!bubble)
            bubble = Qt.createComponent("HoverTipBody.qml").createObject(tip, { tip: tip }) as Item
    }

    function place() {
        if (!parent || !anchor || !bubble)
            return
        const gap = 6
        const p = anchor.mapToItem(parent, 0, 0)
        placedAt = Qt.point(p.x, p.y)
        const fitsAbove = p.y - bubble.height - gap >= Math.max(4, ceiling)
        const limitBelow = floor > 0 ? Math.min(floor, parent.height - 4) : parent.height - 4
        const outside = host !== null && !fitsAbove && p.y + anchor.height + gap + bubble.height > limitBelow
        if (outside) {
            if (!detachedPopup)
                detachedPopup = Qt.createComponent("HoverTipWindow.qml").createObject(tip, { tip: tip }) as Window
            const at = anchor.mapToGlobal(0, 0)
            const area = host.screenArea(at)
            const popup = detachedPopup
            if (popup) {
                const x = Math.round(Math.max(area.x, Math.min(at.x + (anchor.width - fullWidth) / 2, area.x + area.width - popup.width)))
                // Clear of the window's own edge when the window itself is too short;
                // when only `floor` keeps it out of a native overlay below, stay right under the target.
                const clearsEdge = floor <= 0 || p.y + anchor.height + gap + bubble.height > parent.height - 4
                const edge = at.y - p.y + parent.height
                const below = clearsEdge ? Math.max(at.y + anchor.height + gap, edge + 4) : at.y + anchor.height + gap
                const y = Math.round(Math.max(area.y, below + popup.height <= area.y + area.height ? below : at.y - popup.height - gap))
                popup.setGeometry(x, y, popup.width, popup.height)
            }
            detached = true // its window is in place before it shows
            return
        }
        bubbleX = Math.max(8, Math.min(p.x + (anchor.width - fullWidth) / 2, parent.width - fullWidth - 8))
        bubbleY = fitsAbove ? p.y - bubble.height - gap : p.y + anchor.height + gap
        detached = false
    }

    // The wait before showing, or after the mouse left before hiding.
    Timer {
        id: timer
        property bool hiding: false
        interval: hiding ? tip.linger : tip.delay
        onTriggered: {
            if (hiding) {
                tip.shown = false
                return
            }
            if (!tip.target || !tip.allowed)
                return
            tip.latch()
            tip.place()
            tip.shown = true
        }
    }
}
