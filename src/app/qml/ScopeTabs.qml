pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// Segmented control: 全部 / 文件 / 内容. Tab and Shift+Tab switch too.
// Also used in the settings window with other labels.
//
// A tab can hold a smaller one, shown in it while either is current: 文件
// opens to 文件 › 文件夹. `subOf` is the tab's index, `subValue` what
// activated() gives for the smaller one (Launcher.Folders); clicking it
// again goes back to its tab.
//
// The first tab (全部) opens the same way to a plugin's command while its
// keyword has the list: 全部 › [icon] 结束进程, with `pluginLabel` and
// `pluginIcon` (an image URL); the chip is current as long as it shows,
// and clicking it is pluginClicked (the launcher leaves the keyword).
//
// In a SettingRow, whose controlRoom is all the width a control has, tabs that
// are wider than that go on lines (`wrapped`): each line is a track of its
// own, with the same words, so that nothing is cut off in the narrowest
// window or in a language with long words.
Rectangle {
    id: tabs

    property int current: 0
    property bool contentTab: true // the launcher's: 内容 is there (Launcher.contentEnabled)
    property var labels: contentTab ? [qsTr("全部"), qsTr("文件"), qsTr("内容")] : [qsTr("全部"), qsTr("文件")]
    property int subOf: -1
    property int subValue: -1
    property string subLabel
    property string pluginLabel
    property string pluginIcon
    // Tabs shown but not to be chosen now (their indices), greyed: the
    // settings' choices that mean nothing at the moment.
    property var disabled: []
    property bool multiSelect: false
    property var checkedIndices: []

    signal activated(int scope)
    signal toggled(int index, bool checked)
    signal pluginClicked()

    // Read by all the tabs: one Screen attached object, not one per item
    // (GitHub #111; docs/pitfalls.md); a host that has the window's passes it.
    property real dpr: 0
    readonly property real pixelRatio: track.dpr
    // Where it stands, for the style's segmented part (Hook.role): "scope" in
    // the launcher's search field; "" elsewhere (the settings' choices).
    property string role
    readonly property bool animate: SystemTheme.animations && (tabs.Window.window?.visible ?? false)
    // One choice: the style's segmented part draws all but the words (the
    // checkboxes of multiSelect keep their own chips).
    readonly property bool segmentedPart: !multiSelect
    property int hoveredIndex: -1
    property int pressedIndex: -1
    // The tabs are laid out here (placeSegments), not by a Row, so that they can go on lines.
    // `place`: where each is in `row` ({x, y, line, local: its number in its line}); `lines`: of each
    // line, which starts at the row's left, its width and its segments ([{x, width, label}] of each
    // tab, in `row`; label = the words' part of it, before a chip). A track's own segments come from
    // where the row is (segmentsIn): the words and the chip under them have the one place.
    property var place: []
    property var lines: [{ width: 0, segments: [] }]
    property real naturalWidth: 0 // the tabs on one line, without the margin: what implicitWidth says, wrapped or not
    property real contentWidth: 0 // what `row` is: the tabs on one line, or the room less the margin when wrapped
    // Lines of the full tab height; one line as high as the tabs are shown (a host may hold them lower).
    readonly property real contentHeight: lines.length > 1 ? lines.length * tabHeight + (lines.length - 1) * lineGap : shownTabHeight
    property bool readyForLayout: false
    readonly property int margin: 3 // around the tabs, inside the track
    readonly property int tabGap: 2
    readonly property int lineGap: 4

    // All the width the host gives a control (SettingRow.controlRoom); 0: it says none, and the tabs
    // are as wide as their words.
    function roomOf(host: var): real {
        for (let p = host; p; p = p.parent) {
            if (p.controlRoom !== undefined)
                return p.controlRoom
        }
        return 0
    }
    readonly property real room: roomOf(tabs.parent)
    // Wider than the room: on lines. Tabs that are over by a little (`slack`, in the card's padding)
    // stay on one, as they were before there were lines; once on lines they are back on one only
    // when they fit the room itself, so that the current tab's bolder words cannot send them back and forth.
    readonly property int slack: 12
    property bool wrapped: false
    // Resizing a window normally changes only the empty room around a
    // single track. Until it needs wrapping the segments haven't moved.
    onRoomChanged: if (wrapped || (room > 0 && naturalWidth > room - 2 * margin + slack)) placeSegments()
    Component.onCompleted: {
        readyForLayout = true
        placeSegments()
    }

    readonly property int currentTab: {
        for (let i = 0; i < labels.length; ++i) {
            if (i === current || (i === subOf && subLabel.length > 0 && current === subValue))
                return i
        }
        return -1
    }
    // A tab's number in the track of its own line; with the tabs on one line, its own.
    function localOf(line: int, index: int): int {
        if (index < 0)
            return -1
        if (!wrapped)
            return line === 0 ? index : -1
        const spot = place[index]
        return spot && spot.line === line ? spot.local : -1
    }
    // What the part says of a tab (labelColor and the like), from the track of its line.
    function partCall(index: int, name: string, fallback: var): var {
        const spot = wrapped ? place[index] : null
        const hook = !spot || spot.line === 0 ? track : moreTracks.itemAt(spot.line - 1)
        return hook ? hook.call(name, [spot ? spot.local : index], fallback) : fallback
    }

    // A line's segments in its track's terms, the track's left being `inset` left of the row's.
    function segmentsIn(line: var, inset: real): var {
        return line ? line.segments.map(segment => ({ x: inset + segment.x, width: segment.width, label: segment.label })) : []
    }

    // What layOut sets can change a tab's width in turn (a tab on another line, its word bolder or not):
    // laid out once more then, not in the middle of it. It settles at once; the count is for a style that never would.
    property bool placing: false
    property bool placeAgain: false
    function placeSegments() {
        if (!readyForLayout) // the Repeater is still building the initial labels
            return
        placeAgain = true
        if (placing)
            return
        placing = true
        try {
            for (let round = 0; placeAgain && round < 4; ++round) {
                placeAgain = false
                layOut()
            }
        } finally {
            placing = false
        }
    }
    function layOut() {
        const count = tabRepeater.count
        const widths = []
        const words = []
        let natural = 0
        for (let i = 0; i < count; ++i) {
            const tab = tabRepeater.itemAt(i)
            widths.push(tab ? tab.width : 0)
            words.push(tab ? tab.labelWidth : 0)
            natural += widths[i] + (i > 0 ? tabGap : 0)
        }
        const fit = room - 2 * margin
        if (room > 0 && natural > fit + slack)
            wrapped = true
        else if (wrapped && natural <= fit)
            wrapped = false
        const limit = wrapped ? fit : Infinity
        const pitch = tabHeight + lineGap
        const rowWidth = wrapped ? fit : natural
        // Compare numeric inputs with the existing layout, without serializing
        // every position and segment to JSON on each animated width change.
        if (natural === naturalWidth && rowWidth === contentWidth && place.length === count) {
            let same = true
            for (let i = 0; i < count; ++i) {
                const spot = place[i]
                const old = lines[spot.line].segments[spot.local]
                if (old.width !== widths[i] || old.label !== words[i] || spot.y !== spot.line * pitch) {
                    same = false
                    break
                }
            }
            if (same)
                return
        }
        const spots = []
        const made = []
        let x = 0
        let line = 0
        for (let i = 0; i < count; ++i) {
            if (x > 0 && x + widths[i] > limit) {
                x = 0
                ++line
            }
            if (!made[line])
                made[line] = { width: 0, segments: [] }
            const own = made[line]
            spots.push({ x: x, y: line * pitch, line: line, local: own.segments.length })
            own.segments.push({ x: x, width: widths[i], label: words[i] })
            own.width = x + widths[i]
            x += widths[i] + tabGap
        }
        if (made.length === 0)
            made.push({ width: 0, segments: [] })
        place = spots
        lines = made
        naturalWidth = natural
        contentWidth = rowWidth
    }

    // Labels on whole device pixels (see SearchBar.onPixel): centred, at 150 %
    // they sat on half ones, and came out a pixel taller on some frames while
    // the launcher slid in.
    function onPixel(v) { return Math.round(v * tabs.pixelRatio) / tabs.pixelRatio }


    // In the launcher: as large as 界面大小 says (Theme.tabHeight); in the
    // settings window, follows Theme.step cleanly (28 / 32 / 36).
    property bool scaled: false
    readonly property int tabHeight: scaled ? Theme.tabHeight : [28, 32, 36][Theme.step]
    // The tabs' own height: lower when a host holds it lower than it would be
    // (the keys in a style's inset search field). A segmented track fills the
    // height it is given; the margin only belongs to the plain track.
    readonly property real shownTabHeight: Math.min(tabHeight, segmentedPart ? height : height - 6)
    readonly property int bodySize: scaled ? Theme.uiBody : Theme.fontBody
    readonly property int captionSize: scaled ? Theme.uiCaption : Theme.fontCaption

    // implicitWidth stays what the tabs need on one line, as hosts that choose between these tabs and
    // a drop-down by it expect (PluginDevSection, PluginCard); wrapped, the width is the room.
    implicitWidth: naturalWidth + 2 * margin
    width: wrapped ? room : implicitWidth
    implicitHeight: lines.length > 1 ? lines.length * tabHeight + (lines.length - 1) * lineGap + 2 * margin : tabHeight + 6
    radius: Theme.largeCardRadius
    color: segmentedPart ? "transparent" : Theme.track

    Hook { // over the tabs' row, not the margin around it: a hover fill as tall as a tab
        id: track
        readonly property var ownLine: tabs.lines[0]
        // On one line the track is the item's whole width; on lines, each its tabs'.
        x: tabs.wrapped ? row.x - tabs.margin : 0
        y: row.y
        width: tabs.wrapped ? ownLine.width + 2 * tabs.margin : parent.width
        height: tabs.shownTabHeight
        visible: tabs.segmentedPart
        part: tabs.segmentedPart ? Theme.segmented : null
        count: tabs.wrapped ? ownLine.segments.length : tabs.labels.length
        currentIndex: tabs.localOf(0, tabs.currentTab)
        hoveredIndex: tabs.localOf(0, tabs.hoveredIndex)
        pressedIndex: tabs.localOf(0, tabs.pressedIndex)
        segments: tabs.segmentsIn(ownLine, tabs.wrapped ? tabs.margin : row.x)
        role: tabs.role
        dpr: tabs.dpr
    }

    Repeater { // the tracks of the lines after the first
        id: moreTracks
        model: Math.max(0, tabs.lines.length - 1)

        delegate: Hook {
            id: more
            required property int index
            readonly property var ownLine: tabs.lines[index + 1] // gone for a moment when the lines are fewer
            x: row.x - tabs.margin
            y: row.y + (index + 1) * (tabs.tabHeight + tabs.lineGap)
            width: ownLine ? ownLine.width + 2 * tabs.margin : 0
            height: tabs.shownTabHeight
            visible: tabs.segmentedPart && ownLine !== undefined
            part: tabs.segmentedPart ? Theme.segmented : null
            count: ownLine ? ownLine.segments.length : 0
            currentIndex: tabs.localOf(more.index + 1, tabs.currentTab)
            hoveredIndex: tabs.localOf(more.index + 1, tabs.hoveredIndex)
            pressedIndex: tabs.localOf(more.index + 1, tabs.pressedIndex)
            segments: tabs.segmentsIn(ownLine, tabs.margin)
            role: tabs.role
            dpr: tabs.dpr
        }
    }

    Item {
        id: row
        x: tabs.onPixel((tabs.width - width) / 2)
        y: tabs.onPixel((tabs.height - height) / 2)
        width: tabs.contentWidth
        height: tabs.contentHeight

        Repeater {
            id: tabRepeater
            model: tabs.labels
            onCountChanged: tabs.placeSegments()

            delegate: Rectangle {
                id: tab

                required property int index
                required property string modelData
                readonly property bool isChecked: tabs.multiSelect && tabs.checkedIndices.indexOf(index) >= 0
                readonly property bool hasSub: index === tabs.subOf && tabs.subLabel.length > 0
                readonly property bool subCurrent: hasSub && tabs.current === tabs.subValue
                readonly property bool active: tabs.multiSelect ? isChecked : (index === tabs.current || subCurrent)
                readonly property bool open: hasSub && active
                // The plugin's chip: in the first tab, while it is current.
                readonly property bool hasPlugin: index === 0 && tabs.pluginLabel.length > 0
                readonly property bool pluginOpen: hasPlugin && tabs.current === 0
                readonly property bool off: tabs.disabled.length > 0 && tabs.disabled.indexOf(index) >= 0
                // Whole device pixels (at 150 % a whole logical one can still be half): a half one would leave the labels to its right blurred.
                // Where the words start: after the lamp's room where the part has one (tactile's scope keys), else 12.
                readonly property real lead: tabs.segmentedPart && track.out("leadingInset", 0) > 0 ? track.out("leadingInset", 0) : 12
                readonly property real labelWidth: Theme.snapUp(label.implicitWidth + (tabs.multiSelect ? 38 : lead + 12), tabs.pixelRatio)

                // A chip after the words sits as far from the tab's end as from its top and bottom (4): the sub's width is 8 more than that.
                property Item checkGlyph: null
                property Item subItem: null
                property Item pluginSubItem: null
                readonly property bool needsCheck: tabs.multiSelect
                onNeedsCheckChanged: {
                    if (needsCheck && !checkGlyph) {
                        checkGlyph = Qt.createComponent("Glyph.qml").createObject(tab, {
                            x: 8,
                            size: 14,
                            visible: Qt.binding(() => tabs.multiSelect),
                            glyph: Qt.binding(() => tab.isChecked ? "\uE73E" : "\uE739"),
                            color: Qt.binding(() => tab.off ? Theme.faint : tab.isChecked ? Theme.accent : Theme.subtext)
                        }) as Item
                        if (checkGlyph)
                            checkGlyph.anchors.verticalCenter = tab.verticalCenter
                    }
                }
                onHasSubChanged: {
                    if (hasSub && !subItem)
                        subItem = Qt.createComponent("ScopeTabSub.qml").createObject(tab, { tabs: tabs, tab: tab }) as Item
                }
                onHasPluginChanged: {
                    if (hasPlugin && !pluginSubItem)
                        pluginSubItem = Qt.createComponent("ScopeTabPluginSub.qml").createObject(tab, { tabs: tabs, tab: tab }) as Item
                }

                readonly property var spot: tabs.place[index]
                x: spot ? spot.x : 0
                y: spot ? spot.y : 0
                width: labelWidth + (open && subItem ? subItem.fullWidth - 8 : 0) + (pluginOpen && pluginSubItem ? pluginSubItem.fullWidth - 8 : 0)
                height: tabs.shownTabHeight
                radius: Theme.largeControlRadius
                clip: true
                Accessible.role: tabs.multiSelect ? Accessible.CheckBox : Accessible.RadioButton
                Accessible.name: tab.modelData
                Accessible.checked: tab.active
                Accessible.onPressAction: if (!tab.off) {
                    if (tabs.multiSelect) tabs.toggled(tab.index, !tab.isChecked)
                    else tabs.activated(tab.index)
                }
                // One choice: the segmented part draws the chip under the words.
                color: tabs.segmentedPart ? "transparent" : active ? Theme.chipActive : area.containsMouse ? Theme.chipHover : "transparent"
                border.width: active && !tabs.segmentedPart ? Theme.edge(tabs.pixelRatio) : 0
                border.color: Theme.chipBorder
                Behavior on width { enabled: tabs.animate; NumberAnimation { duration: 150; easing.type: Easing.OutCubic } }
                onWidthChanged: tabs.placeSegments()

                Text {
                    id: label
                    // The smaller tab (or the plugin's chip) current: this one is the way back to the whole.
                    readonly property color ownColor: tab.off ? Theme.faint : tab.active && !tab.subCurrent && !tab.pluginOpen ? Theme.text : Theme.subtext
                    readonly property int ownWeight: tab.active ? Theme.fontStrong : Font.Normal
                    x: tabs.multiSelect ? 26 : tab.lead
                    y: tabs.onPixel((tab.height - height) / 2 + (tabs.segmentedPart ? tabs.partCall(tab.index, "labelOffsetY", 0) : 0))
                    text: tab.modelData
                    color: tab.off || !tabs.segmentedPart || tab.subCurrent || tab.pluginOpen ? ownColor : tabs.partCall(tab.index, "labelColor", ownColor)
                    font.pixelSize: tabs.bodySize
                    font.weight: tabs.segmentedPart ? tabs.partCall(tab.index, "labelWeight", ownWeight) : ownWeight
                }

                MouseArea {
                    id: area
                    width: tab.labelWidth
                    height: parent.height
                    enabled: !tab.off
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: tabs.multiSelect ? tabs.toggled(tab.index, !tab.isChecked) : tabs.activated(tab.index)
                    onContainsMouseChanged: {
                        if (containsMouse)
                            tabs.hoveredIndex = tab.index
                        else if (tabs.hoveredIndex === tab.index)
                            tabs.hoveredIndex = -1
                    }
                    onPressedChanged: {
                        if (pressed)
                            tabs.pressedIndex = tab.index
                        else if (tabs.pressedIndex === tab.index)
                            tabs.pressedIndex = -1
                    }
                }
            }
        }
    }
}
