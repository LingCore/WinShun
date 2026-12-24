import QtQuick

// The rows the number keys pick in a list (Alt+1… or Ctrl+1…): the first one
// at least half in view and the ones after it, nine at most, each at least
// half in view; as the list scrolls, the numbers go with it, as the search
// list's do (Main.qml). Told by the rows themselves, whatever their heights,
// and upside down too (ListView.BottomToTop: the first row at the bottom).
// The hints and the keys both ask this, so a number always pastes the row
// that shows it.
QtObject {
    id: rows

    required property ListView view
    // Follow the list while the numbers show (`first`, `last`, numberOf).
    // Hidden (held hints not held), nothing is worked out per frame of a
    // scroll: a key asks at its press (rowOf).
    property bool tracking: true
    // How many rows at most (the nine number keys; a letter each while the letters show).
    property int span: 9
    // -1 for none
    property int first: -1
    property int last: -1

    function recompute(full: bool) {
        if (!tracking || !view || view.count === 0 || view.height <= 0) {
            if (first !== -1)
                first = -1
            if (last !== -1)
                last = -1
            return
        }
        let nextFirst = -1
        if (!full && first >= 0 && first < view.count) {
            if (halfShown(first) && (first === 0 || !halfShown(first - 1)))
                nextFirst = first
            else if (first + 1 < view.count && halfShown(first + 1) && !halfShown(first))
                nextFirst = first + 1
            else if (first > 0 && halfShown(first - 1) && (first - 1 === 0 || !halfShown(first - 2)))
                nextFirst = first - 1
            else
                nextFirst = firstShown()
        } else {
            nextFirst = firstShown()
        }
        if (nextFirst < 0) {
            if (first !== -1)
                first = -1
            if (last !== -1)
                last = -1
            return
        }
        const maxLast = Math.min(view.count - 1, nextFirst + span - 1)
        let nextLast = -1
        if (!full && last >= nextFirst && last <= maxLast && halfShown(last)) {
            nextLast = last
            while (nextLast < maxLast && halfShown(nextLast + 1))
                ++nextLast
        } else if (!full && last > nextFirst && last - 1 <= maxLast && halfShown(last - 1)
                   && (last > maxLast || !halfShown(last))) {
            nextLast = last - 1
        } else {
            nextLast = lastShown(nextFirst)
        }
        if (first !== nextFirst)
            first = nextFirst
        if (last !== nextLast)
            last = nextLast
    }

    function recomputeFull() {
        recompute(true)
    }

    function scheduleFull() {
        // Named function so Qt.callLater deduplicates bursts of model/child signals in one tick.
        Qt.callLater(recomputeFull)
    }

    Component.onCompleted: recompute(true)
    onTrackingChanged: recompute(true)
    onSpanChanged: recompute(true)

    readonly property Connections viewWatch: Connections {
        target: rows.view
        function onContentYChanged() { rows.recompute(false) }
        function onHeightChanged() { rows.scheduleFull() }
        function onContentHeightChanged() { rows.scheduleFull() }
        function onOriginYChanged() { rows.scheduleFull() }
        function onCountChanged() {
            if (!rows.view || rows.view.count === 0)
                rows.recompute(true)
            else
                rows.scheduleFull()
        }
        function onVerticalLayoutDirectionChanged() { rows.recompute(true) }
        function onModelChanged() { rows.recompute(true) }
    }
    readonly property Connections contentWatch: Connections {
        target: rows.view ? rows.view.contentItem : null
        function onChildrenChanged() { rows.scheduleFull() }
    }
    readonly property Connections modelWatch: Connections {
        target: rows.view && typeof rows.view.model === "object" ? rows.view.model : null
        ignoreUnknownSignals: true
        function onModelReset() { rows.scheduleFull() }
        function onRowsInserted() { rows.scheduleFull() }
        function onRowsRemoved() { rows.scheduleFull() }
        function onRowsMoved() { rows.scheduleFull() }
        function onLayoutChanged() { rows.scheduleFull() }
    }

    // The number that row shows (1…span), else 0.
    function numberOf(index: int): int {
        return first >= 0 && index >= first && index <= last ? index - first + 1 : 0
    }
    // The row that number picks, else -1.
    function rowOf(number: int): int {
        const from = tracking ? first : firstShown()
        const to = tracking ? last : from >= 0 ? lastShown(from) : -1
        const row = from + number - 1
        return from >= 0 && number >= 1 && row <= to ? row : -1
    }

    function halfShown(row: int): bool {
        const item = view.itemAtIndex(row)
        if (!item || item.height <= 0)
            return false
        const top = Math.max(item.y, view.contentY)
        const bottom = Math.min(item.y + item.height, view.contentY + view.height)
        return bottom - top >= item.height / 2
    }
    function firstShown(): int {
        if (view.count === 0 || view.height <= 0 || view.width <= 0)
            return -1
        // The row at the edge the list begins at (its top; upside down, its
        // bottom), or past the margin there. Never fall back to scanning from
        // row 0 across the entire model: on a tens-of-thousands history that
        // stalls the GUI thread (GitHub #846).
        const flipped = view.verticalLayoutDirection === ListView.BottomToTop
        const edge = flipped ? view.contentY + view.height - 1 : view.contentY
        const inward = flipped ? -view.bottomMargin : view.topMargin
        let row = view.indexAt(1, edge)
        if (row < 0)
            row = view.indexAt(1, edge + inward)
        if (row < 0) {
            const dir = flipped ? -1 : 1
            const step = Math.max(12, Math.min(24, view.height / 4))
            for (let offset = Math.abs(inward) + step; row < 0 && offset < view.height; offset += step)
                row = view.indexAt(1, edge + dir * offset)
        }
        if (row < 0)
            return -1
        while (row > 0 && halfShown(row - 1))
            --row
        let checked = 0
        while (row < view.count && checked < span + 4) {
            if (halfShown(row))
                return row
            if (!view.itemAtIndex(row))
                return -1
            ++row
            ++checked
        }
        return -1
    }
    function lastShown(from: int): int {
        let row = from
        while (row + 1 < view.count && row + 1 <= from + span - 1 && halfShown(row + 1))
            ++row
        return row
    }
}
