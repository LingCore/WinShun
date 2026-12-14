pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// Compact single-row horizontal pill strip for switching single-level favorite
// groups (used by FavoriteTiles, empty-query list view, and DialogBar's
// Favorites quick view; DialogBar's 最近 has its folders and files so too).
// Hidden by callers whenever no groups exist.
Item {
    id: strip

    required property var groups // [{ id, name, count }]
    required property string current
    property real dpr: 1
    // When dragging a favorite tile over a group pill to reassign it, the
    // hovered target pill's id ("" for none).
    property string dropTargetId: ""
    property bool showCounts: false
    // The first pill stands for every group (全部), drawn as such by the styles.
    property bool firstIsAll: true
    property int chipHeight: Math.min(22, Math.max(18, height - 4))
    property Item hoveredChip: null
    property string hoveredTip

    signal selected(string groupId)

    // The pointer resting on a pill picks it, as a click (the dialog bar
    // with 悬停打开列表, GitHub #708).
    property bool hoverSelects: false
    property string restingOn
    Timer {
        id: dwell
        interval: 150 // as from one of the bar's lists to the next
        onTriggered: strip.selected(strip.restingOn)
    }

    function ensureVisible(item) {
        if (!item)
            return
        const left = item.x
        const right = item.x + item.width
        if (left < flick.contentX)
            flick.contentX = left
        else if (right > flick.contentX + flick.width)
            flick.contentX = Math.max(0, right - flick.width)
    }

    // Returns { id, name } of the pill under a global logical point, or null.
    function groupAtGlobal(x, y) {
        const p = flick.mapFromGlobal(x, y)
        if (!visible || p.x < 0 || p.y < 0 || p.x >= flick.width || p.y >= flick.height)
            return null
        for (let i = 0; i < pills.count; ++i) {
            const pill = pills.itemAt(i)
            if (pill && pill.contains(pill.mapFromGlobal(x, y)))
                return { id: pill.modelData.id, name: pill.modelData.name }
        }
        return null
    }

    Flickable {
        id: flick
        anchors.fill: parent
        contentWidth: row.implicitWidth
        contentHeight: height
        flickableDirection: Flickable.HorizontalFlick
        boundsBehavior: Flickable.StopAtBounds
        clip: true
        interactive: contentWidth > width

        WheelHandler {
            target: null
            enabled: flick.contentWidth > flick.width
            acceptedModifiers: Qt.NoModifier
            onWheel: (event) => {
                const delta = event.angleDelta.x !== 0 ? event.angleDelta.x : event.angleDelta.y
                const maxX = Math.max(0, flick.contentWidth - flick.width)
                flick.contentX = Math.max(0, Math.min(maxX, flick.contentX - delta * 0.4))
            }
        }

        Row {
            id: row
            anchors.verticalCenter: parent.verticalCenter
            spacing: 4

            Repeater {
                id: pills
                model: strip.groups

                delegate: Item {
                    id: pill

                    required property int index
                    required property var modelData
                    readonly property bool isAll: strip.firstIsAll && index === 0
                    readonly property bool active: modelData.id === strip.current
                    readonly property bool dropTarget: strip.dropTargetId.length > 0 && modelData.id === strip.dropTargetId
                    readonly property real lead: surface.out("leadingInset", 0) > 0 ? surface.out("leadingInset", 0) : 8

                    objectName: "favoriteGroupChip-" + (modelData.id.length > 0 ? modelData.id : "all")
                    width: Theme.snapUp(lead + content.implicitWidth + 8, strip.dpr)
                    height: strip.chipHeight
                    onActiveChanged: if (active) Qt.callLater(() => strip.ensureVisible(pill))
                    Accessible.role: Accessible.RadioButton
                    Accessible.name: qsTr("%1，%2 项").arg(modelData.name).arg(modelData.count)
                    Accessible.checked: active
                    Accessible.onPressAction: strip.selected(modelData.id)

                    Hook {
                        id: surface
                        anchors.fill: parent
                        part: Theme.chipSurface
                        checked: pill.active
                        hovered: area.containsMouse || pill.dropTarget
                        pressed: area.pressed
                        isAll: pill.isAll
                        role: "group"
                        dpr: strip.dpr
                    }

                    Rectangle { // drop target ring when dragging a favorite icon onto this group
                        visible: pill.dropTarget
                        anchors.fill: parent
                        radius: Theme.chipRadius
                        color: "transparent"
                        border.width: Math.max(Theme.edge(strip.dpr), 1.5)
                        border.color: Theme.accentLine
                    }

                    Row {
                        id: content
                        x: pill.lead
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.verticalCenterOffset: surface.out("contentOffsetY", 0)
                        spacing: 4

                        Text {
                            id: pillLabel
                            text: pill.modelData.name
                            textFormat: Text.PlainText
                            color: surface.out("foreground", pill.active && !pill.isAll ? Theme.accentText
                                                            : pill.active || pill.dropTarget || area.containsMouse ? Theme.text : Theme.subtext)
                            font.pixelSize: Theme.uiCaption
                            font.weight: surface.out("fontWeight", pill.active || pill.dropTarget ? Theme.fontStrong : Font.Normal)
                        }
                        Text {
                            visible: strip.showCounts
                            text: pill.modelData.count
                            textFormat: Text.PlainText
                            color: pill.active ? pillLabel.color : Theme.faint
                            opacity: pill.active ? 0.8 : 1
                            font.pixelSize: Theme.uiCaption
                        }
                    }

                    MouseArea {
                        id: area
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onEntered: {
                            strip.hoveredChip = pill
                            strip.hoveredTip = qsTr("%1 · %2 项").arg(pill.modelData.name).arg(pill.modelData.count)
                        }
                        // Moved on it, not come up under a pointer at rest.
                        onPositionChanged: {
                            if (!strip.hoverSelects || pill.active || (dwell.running && strip.restingOn === pill.modelData.id))
                                return
                            strip.restingOn = pill.modelData.id
                            dwell.restart()
                        }
                        onExited: {
                            if (strip.restingOn === pill.modelData.id)
                                dwell.stop()
                            if (strip.hoveredChip === pill)
                                strip.hoveredChip = null
                        }
                        onClicked: {
                            dwell.stop()
                            strip.hoveredChip = null // no tip over what it just listed
                            strip.selected(pill.modelData.id)
                        }
                    }
                }
            }
        }
    }

    HoverTip {
        target: strip.dropTargetId.length === 0 ? strip.hoveredChip : null
        dpr: strip.dpr
        text: strip.hoveredTip
    }
}
