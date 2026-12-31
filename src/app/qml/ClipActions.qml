pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// A clipboard row's buttons (ClipRow): its handle to drag (in its group's
// own order), paste (or, with clickToPaste, the preview), pin, delete. Not
// made in every row: the list keeps a few sets (RowActionsPool) and lends one
// to a row while it shows them (see ResultActions).
Item {
    id: bar

    property ClipRow host: null // the row it is lent to; null: put away
    property real dpr: 1 // passed from ClipboardPage (GitHub #111)

    // Keep button state sticky across host -> null -> nextHost handoffs so
    // RowAction buttons and their Row layout do not toggle visibility/reflow on every hover flip.
    property bool cachedRowButtons: true
    property bool cachedDense: false
    property bool cachedMovable: false
    property bool cachedClickToPaste: false
    property bool cachedPinned: false
    property string cachedPasteTip: qsTranslate("ClipRow", "粘贴")
    property string cachedPreviewShortcut: "Alt+P"
    property string cachedPinShortcut: "Ctrl+P"

    function syncFromHost() {
        if (!host)
            return
        cachedRowButtons = host.rowButtons
        if (host.metrics)
            cachedDense = host.metrics.dense
        cachedMovable = host.movable
        cachedClickToPaste = host.clickToPaste
        cachedPinned = host.pinned
        cachedPasteTip = host.pasteTip
        cachedPreviewShortcut = host.previewShortcut
        cachedPinShortcut = host.pinShortcut
    }
    onHostChanged: syncFromHost()

    Connections {
        target: bar.host
        function onRowButtonsChanged() { if (bar.host) bar.cachedRowButtons = bar.host.rowButtons }
        function onMetricsChanged() { if (bar.host && bar.host.metrics) bar.cachedDense = bar.host.metrics.dense }
        function onMovableChanged() { if (bar.host) bar.cachedMovable = bar.host.movable }
        function onClickToPasteChanged() { if (bar.host) bar.cachedClickToPaste = bar.host.clickToPaste }
        function onPinnedChanged() { if (bar.host) bar.cachedPinned = bar.host.pinned }
        function onPasteTipChanged() { if (bar.host) bar.cachedPasteTip = bar.host.pasteTip }
        function onPreviewShortcutChanged() { if (bar.host) bar.cachedPreviewShortcut = bar.host.previewShortcut }
        function onPinShortcutChanged() { if (bar.host) bar.cachedPinShortcut = bar.host.pinShortcut }
    }
    Connections {
        target: bar.host ? bar.host.metrics : null
        function onDenseChanged() { if (bar.host && bar.host.metrics) bar.cachedDense = bar.host.metrics.dense }
    }

    // For the row: the room the buttons take and the button the mouse rests
    // on (its HoverTip); its handle held, it tells the row (ClipRow.handleHeld).
    readonly property real actionsWidth: actions.width
    readonly property RowAction hovered: moveAction.tipWanted ? moveAction
                                       : pasteAction.tipWanted ? pasteAction
                                       : pinAction.tipWanted ? pinAction
                                       : removeAction.tipWanted ? removeAction : null

    // Put in the row's mouse area by the pool, so that hovering a button still hovers the row.
    width: parent ? parent.width : 0
    height: parent ? parent.height : 0
    visible: host !== null

    Row {
        id: actions
        anchors.right: parent.right
        anchors.rightMargin: 14
        anchors.verticalCenter: parent.verticalCenter
        spacing: 2

        RowAction { // dragged up or down: to another place in its group
            id: moveAction
            dpr: bar.dpr
            shared: true
            small: bar.cachedDense
            visible: bar.cachedMovable
            draggable: true
            glyph: "" // GripperBarHorizontal
            tip: qsTranslate("ClipRow", "拖动调整顺序")
            tipShortcut: "Ctrl+↑/↓"
            onHeldChanged: {
                const row = bar.host // let go off the row, it gives this set back at once
                if (!row)
                    return
                row.handleHeld = held
                row.moveHeld(held)
            }
            onDragMoved: (position) => {
                if (bar.host)
                    bar.host.handleDragged(moveAction, position)
            }
        }
        RowAction { // a click pastes already (clickToPaste): the preview here instead
            id: pasteAction
            visible: bar.cachedRowButtons
            dpr: bar.dpr
            shared: true
            small: bar.cachedDense
            glyph: bar.cachedClickToPaste ? "" : "" // View, Paste
            tip: bar.cachedClickToPaste ? qsTranslate("ClipRow", "预览") : bar.cachedPasteTip
            tipShortcut: bar.cachedClickToPaste ? bar.cachedPreviewShortcut : "Enter"
            onClicked: {
                if (!bar.host)
                    return
                if (bar.host.clickToPaste)
                    bar.host.previewRequested(bar.host.index)
                else
                    bar.host.pasteRequested(bar.host.index)
            }
        }
        RowAction {
            id: pinAction
            visible: bar.cachedRowButtons
            dpr: bar.dpr
            shared: true
            small: bar.cachedDense
            glyph: bar.cachedPinned ? "" : "" // Unpin, Pin
            tip: bar.cachedPinned ? qsTranslate("ClipRow", "取消固定") : qsTranslate("ClipRow", "固定（不会过期）")
            tipShortcut: bar.cachedPinShortcut
            onClicked: if (bar.host) bar.host.actionRequested(bar.host.index, Clipboard.Pin)
        }
        RowAction {
            id: removeAction
            visible: bar.cachedRowButtons
            dpr: bar.dpr
            shared: true
            small: bar.cachedDense
            glyph: "" // Delete
            tip: qsTranslate("ClipRow", "删除")
            tipShortcut: "Delete"
            onClicked: if (bar.host) bar.host.actionRequested(bar.host.index, Clipboard.Remove)
        }
    }
}
