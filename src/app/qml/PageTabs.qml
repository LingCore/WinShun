pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// Tabs under a settings page's title, splitting a long page into shorter
// ones (SettingsSection.tab), as in Windows 11's SelectorBar: the labels in
// a row, a short accent bar under the current one. ← and → move between
// them while the bar has the keyboard. The style's segmented part
// (Theme.segmented, role "tabs") draws the rest; fluent's is that
// SelectorBar, another style's a track with a knob. A width too narrow for
// them all puts the rest on further lines: none is cut off.
Item {
    id: bar

    property var labels: []
    property int current: 0
    // Read once for the labels and the part (GitHub #111; docs/pitfalls.md).
    readonly property real dpr: Screen.devicePixelRatio
    // Where the first label starts, from the bar's left: fluent's labels have
    // no track, so the first one stands under the page's title (-12 for its
    // padding); a style with a track starts it at the cards' edge.
    readonly property real inset: Theme.tok("pageTabsInset", -12)
    // A style with a track (inset >= 0): the knob keeps the same room from
    // the track's ends as from its top and bottom, and the labels are centred
    // on the track (fluent's stand 2 higher, clear of the bar under them).
    readonly property bool tracked: inset >= 0
    readonly property real pad: tracked ? Theme.tok("pageTabsPad", 0) : 0
    readonly property int lineHeight: [36, 40, 44][Theme.step]
    property int hoveredIndex: -1
    property int pressedIndex: -1

    // Room for each label in bold, so that it keeps its place when it becomes
    // the current one. Whole pixels: a half one would leave the labels to its
    // right blurred.
    readonly property var widths: {
        bold.font // measured again when it changes
        return bar.labels.map(label => Math.ceil(bold.boundingRect(label).width) + 24)
    }
    // Where each line starts, as text: the lines are made anew only when it changes.
    readonly property string breaks: {
        const room = bar.width - bar.inset - 2 * bar.pad + 0.5
        const starts = [0]
        let used = 0
        for (let i = 0; i < bar.widths.length; ++i) {
            if (used > 0 && used + bar.widths[i] > room) {
                starts.push(i)
                used = 0
            }
            used += bar.widths[i]
        }
        return starts.join(",")
    }
    readonly property var lines: { // [[index, …], …]
        const starts = bar.breaks.split(",").map(Number)
        return starts.map((start, n) => Array.from(
            { length: (n + 1 < starts.length ? starts[n + 1] : bar.labels.length) - start }, (_, i) => start + i))
    }

    signal activated(int index)

    implicitWidth: inset + 2 * pad + widths.reduce((sum, width) => sum + width, 0)
    implicitHeight: lines.length * lineHeight
    activeFocusOnTab: true

    Keys.onLeftPressed: if (current > 0) activated(current - 1)
    Keys.onRightPressed: if (current < labels.length - 1) activated(current + 1)

    FontMetrics {
        id: bold
        font.pixelSize: Theme.fontBody
        font.weight: Theme.fontStrong
    }

    Repeater {
        model: bar.lines.length

        delegate: Item {
            id: line

            required property int index
            readonly property var tabs: bar.lines[index] ?? []
            property var segments: [] // [{x, width}] of each label in the part, laid out here

            function placeSegments() {
                const list = []
                for (let i = 0; i < items.count; ++i) {
                    const item = items.itemAt(i)
                    if (item)
                        list.push({ x: row.x + item.x, width: item.width })
                }
                segments = list
            }

            y: index * bar.lineHeight
            width: bar.width
            height: bar.lineHeight

            Hook { // under the labels: a hover fill, the mark of the current one
                id: track
                y: 2
                width: line.width
                height: line.height - (bar.tracked ? 4 : 3) // a track: centred on the line
                part: Theme.segmented
                count: line.tabs.length
                currentIndex: line.tabs.indexOf(bar.current)
                hoveredIndex: line.tabs.indexOf(bar.hoveredIndex)
                pressedIndex: line.tabs.indexOf(bar.pressedIndex)
                segments: line.segments
                role: "tabs"
                dpr: bar.dpr
            }

            Row {
                id: row
                x: bar.inset + bar.pad
                height: parent.height
                onPositioningComplete: line.placeSegments()
                onXChanged: line.placeSegments()

                Repeater {
                    id: items
                    model: line.tabs

                    delegate: Item {
                        id: item

                        required property int index // on its line
                        required property int modelData // in labels
                        readonly property string text: bar.labels[modelData] ?? ""
                        readonly property bool selected: modelData === bar.current
                        objectName: "pageTab" + modelData

                        width: bar.widths[modelData] ?? 0
                        height: row.height
                        onWidthChanged: line.placeSegments()
                        onXChanged: line.placeSegments()

                        Text {
                            id: label
                            // On a track the label is centred on the knob by its ink:
                            // the line box centred leaves CJK ink 1 px high (measured
                            // at 150%, bold and regular alike). Fluent's stand 2
                            // higher, clear of the bar under them.
                            readonly property real inkShift: bar.tracked ? 1 : -2
                            anchors.centerIn: parent
                            anchors.verticalCenterOffset: inkShift + track.call("labelOffsetY", [item.index], 0)
                            text: item.text
                            color: track.call("labelColor", [item.index],
                                              item.selected || area.containsMouse && !area.pressed ? Theme.text : Theme.subtext)
                            font.pixelSize: Theme.fontBody
                            font.weight: track.call("labelWeight", [item.index], item.selected ? Theme.fontStrong : Font.Normal)
                        }
                        MouseArea {
                            id: area
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: bar.activated(item.modelData)
                            onContainsMouseChanged: {
                                if (containsMouse)
                                    bar.hoveredIndex = item.modelData
                                else if (bar.hoveredIndex === item.modelData)
                                    bar.hoveredIndex = -1
                            }
                            onPressedChanged: {
                                if (pressed)
                                    bar.pressedIndex = item.modelData
                                else if (bar.pressedIndex === item.modelData)
                                    bar.pressedIndex = -1
                            }
                        }
                    }
                }
            }

            Rectangle { // keyboard focus, around the current label
                readonly property int at: line.tabs.indexOf(bar.current)
                readonly property Item target: at >= 0 && items.count > at ? items.itemAt(at) : null

                visible: bar.activeFocus && target !== null
                x: target ? row.x + target.x : 0
                y: 2
                width: target ? target.width : 0
                height: parent.height - 4
                radius: Theme.controlRadius
                color: "transparent"
                border.width: 2
                border.color: Theme.text
            }
        }
    }
}
