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
    property var segments: [] // [{x, width, label}] of each tab in the part, laid out here; label = the words' part of it, before a chip
    function placeSegments() {
        const list = []
        for (let i = 0; i < tabRepeater.count; ++i) {
            const tab = tabRepeater.itemAt(i)
            if (tab)
                list.push({ x: row.x + tab.x, width: tab.width, label: tab.labelWidth })
        }
        segments = list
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

    implicitWidth: row.implicitWidth + 6
    implicitHeight: tabHeight + 6
    radius: Theme.largeCardRadius
    color: segmentedPart ? "transparent" : Theme.track

    Hook { // over the tabs' row, not the margin around it: a hover fill as tall as a tab
        id: track
        y: row.y
        width: parent.width
        height: tabs.shownTabHeight
        visible: tabs.segmentedPart
        part: tabs.segmentedPart ? Theme.segmented : null
        count: tabs.labels.length
        currentIndex: {
            for (let i = 0; i < tabs.labels.length; ++i) {
                if (i === tabs.current || (i === tabs.subOf && tabs.subLabel.length > 0 && tabs.current === tabs.subValue))
                    return i
            }
            return -1
        }
        hoveredIndex: tabs.hoveredIndex
        pressedIndex: tabs.pressedIndex
        segments: tabs.segments
        role: tabs.role
        dpr: tabs.dpr
    }

    Row {
        id: row
        x: tabs.onPixel((tabs.width - width) / 2)
        y: tabs.onPixel((tabs.height - height) / 2)
        spacing: 2
        onPositioningComplete: tabs.placeSegments()
        onXChanged: tabs.placeSegments()

        Repeater {
            id: tabRepeater
            model: tabs.labels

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
                onXChanged: tabs.placeSegments()

                Text {
                    id: label
                    // The smaller tab (or the plugin's chip) current: this one is the way back to the whole.
                    readonly property color ownColor: tab.off ? Theme.faint : tab.active && !tab.subCurrent && !tab.pluginOpen ? Theme.text : Theme.subtext
                    readonly property int ownWeight: tab.active ? Theme.fontStrong : Font.Normal
                    x: tabs.multiSelect ? 26 : tab.lead
                    y: tabs.onPixel((tab.height - height) / 2 + (tabs.segmentedPart ? track.call("labelOffsetY", [tab.index], 0) : 0))
                    text: tab.modelData
                    color: tab.off || !tabs.segmentedPart || tab.subCurrent || tab.pluginOpen ? ownColor : track.call("labelColor", [tab.index], ownColor)
                    font.pixelSize: tabs.bodySize
                    font.weight: tabs.segmentedPart ? track.call("labelWeight", [tab.index], ownWeight) : ownWeight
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
