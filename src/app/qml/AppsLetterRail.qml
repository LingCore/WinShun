pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// A–Z / # vertical index rail along the right edge of 应用 › 全部: highlights
// the top visible letter and jumps on click or drag, with a brief callout bubble.
Item {
    id: rail

    required property var letters // [{ letter, index, count }] (27 buckets A–Z + #)
    property int currentIndex: 0 // first visible app index in the grid
    property real dpr: 1

    signal letterSelected(int appIndex, string letter)

    readonly property var activeLetters: {
        const list = []
        for (const item of letters) {
            if (item && item.index >= 0)
                list.push(item)
        }
        return list
    }

    // Compact layout: show all 27 buckets when there is comfortable vertical room
    // (>= 11 logical px each); in shorter windows fall back to active letters only,
    // and downsample cleanly if even those would crowd.
    readonly property var shownLetters: {
        const avail = Math.max(0, height - 8)
        if (letters.length === 0 || activeLetters.length === 0 || avail < 24)
            return []
        if (avail >= letters.length * 11)
            return letters
        const maxSlots = Math.max(2, Math.floor(avail / 12))
        if (activeLetters.length <= maxSlots)
            return activeLetters
        const picked = []
        const last = activeLetters.length - 1
        for (let i = 0; i < maxSlots; ++i)
            picked.push(activeLetters[Math.round(i * last / (maxSlots - 1))])
        return picked
    }

    // Which letter bucket the current top visible tile belongs to.
    readonly property string activeLetter: {
        let found = ""
        for (const item of activeLetters) {
            if (item.index <= currentIndex)
                found = item.letter
            else
                break
        }
        return found
    }

    property string bubbleLetter: ""
    property real bubbleCenterY: height / 2
    property bool scrubbing: false

    function onPixel(v) { return Math.round(v * dpr) / dpr }

    function nearestActive(slotIndex) {
        if (shownLetters.length === 0)
            return null
        const clamped = Math.max(0, Math.min(shownLetters.length - 1, slotIndex))
        if (shownLetters[clamped].index >= 0)
            return shownLetters[clamped]
        for (let d = 1; d < shownLetters.length; ++d) {
            if (clamped - d >= 0 && shownLetters[clamped - d].index >= 0)
                return shownLetters[clamped - d]
            if (clamped + d < shownLetters.length && shownLetters[clamped + d].index >= 0)
                return shownLetters[clamped + d]
        }
        return null
    }

    function pickAtY(mouseY) {
        if (shownLetters.length === 0 || track.height <= 0)
            return
        const rel = mouseY - track.y
        const slot = Math.floor(rel / slotHeight)
        const entry = nearestActive(slot)
        if (!entry)
            return
        bubbleLetter = entry.letter
        bubbleCenterY = Math.max(20, Math.min(height - 20, track.y + Math.max(0, Math.min(shownLetters.length - 1, slot)) * slotHeight + slotHeight / 2))
        bubbleFade.restart()
        letterSelected(entry.index, entry.letter)
    }

    readonly property real slotHeight: shownLetters.length > 0
        ? Math.min(16, Math.max(11, Math.floor((height - 8) / shownLetters.length * dpr) / dpr))
        : 12

    width: 20
    Accessible.role: Accessible.Pane
    Accessible.name: qsTr("按字母快速定位")

    Timer {
        id: bubbleFade
        interval: 450
        onTriggered: if (!rail.scrubbing) rail.bubbleLetter = ""
    }

    Item {
        id: track
        x: 0
        y: rail.onPixel((rail.height - height) / 2)
        width: rail.width
        height: rail.shownLetters.length * rail.slotHeight

        Repeater {
            id: repeater
            model: rail.shownLetters

            delegate: Item {
                id: slot

                required property int index
                required property var modelData
                readonly property bool hasApps: modelData.index >= 0
                readonly property bool current: hasApps && modelData.letter === (rail.scrubbing && rail.bubbleLetter.length > 0 ? rail.bubbleLetter : rail.activeLetter)

                objectName: "appsLetterSlot_" + modelData.letter
                x: 0
                y: index * rail.slotHeight
                width: track.width
                height: rail.slotHeight

                Rectangle {
                    visible: slot.current
                    x: rail.onPixel((parent.width - width) / 2)
                    y: rail.onPixel((parent.height - height) / 2)
                    width: 16
                    height: Math.min(parent.height, 14)
                    radius: Math.min(Theme.smallControlRadius, height / 2)
                    color: Theme.accentFill
                }

                Text {
                    x: rail.onPixel((parent.width - width) / 2)
                    y: rail.onPixel((parent.height - height) / 2)
                    text: slot.modelData.letter
                    textFormat: Text.PlainText
                    font.pixelSize: 10
                    font.weight: slot.current ? Font.DemiBold : Font.Normal
                    color: slot.current ? Theme.accentText : slot.hasApps ? Theme.subtext : Theme.faint
                    opacity: slot.hasApps ? 1 : 0.32
                }
            }
        }
    }

    MouseArea {
        id: area
        objectName: "appsLetterRailArea"
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onPressed: (mouse) => {
            rail.scrubbing = true
            rail.pickAtY(mouse.y)
        }
        onPositionChanged: (mouse) => {
            if (rail.scrubbing)
                rail.pickAtY(mouse.y)
        }
        onReleased: {
            rail.scrubbing = false
            bubbleFade.restart()
        }
        onCanceled: {
            rail.scrubbing = false
            rail.bubbleLetter = ""
        }
    }

    // Floating letter callout while clicking or scrubbing the rail.
    Rectangle {
        id: bubble
        objectName: "appsLetterBubble"
        visible: opacity > 0.01
        opacity: rail.bubbleLetter.length > 0 ? 1 : 0
        x: -width - 8
        y: rail.onPixel(rail.bubbleCenterY - height / 2)
        width: 36
        height: 36
        radius: Theme.largeControlRadius
        color: Theme.card
        border.width: Theme.edge(rail.dpr)
        border.color: Theme.cardBorder
        Behavior on opacity {
            enabled: SystemTheme.animations
            NumberAnimation { duration: 120 }
        }

        Text {
            anchors.centerIn: parent
            text: rail.bubbleLetter
            textFormat: Text.PlainText
            font.pixelSize: 18
            font.weight: Font.DemiBold
            color: Theme.accent
        }
    }
}
