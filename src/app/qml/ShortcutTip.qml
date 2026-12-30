pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// The shortcuts a footer has no room for, grouped, shown when its info button
// (ShortcutsButton) is clicked: the keys, and beside them what they do, and
// a last row that opens the settings' list of all of them. A window of its
// own (as ContextMenu), so it is not cut off by a launcher that is short
// (nothing typed: just the search box and the footer). It never takes the
// focus; the mouse works on its last row. `host` is the launcher or the
// clipboard: the screen area and the native styling of the window (rounded,
// shadowed). A menu's type at the 界面大小, as every key list (the capture's
// and the pin's cards): what a key does in the menus' words, the keycaps,
// headings and the last row in their captions. The launcher's has a second
// page, the search syntax (SyntaxSheet, GitHub #516), a link away.
Window {
    id: tip

    objectName: "shortcutTip"
    required property QtObject host
    // [{group, keys, text}, …] in their groups' order (Shortcuts.entries)
    property var rows: []
    // "keys", or "syntax" (only where syntaxOffered: the launcher's)
    property string page: "keys"
    property bool syntaxOffered: false
    property bool guideOffered: false
    property var syntaxGroups: [] // SearchSyntax.groups()

    readonly property int padding: 12
    readonly property int gap: 6 // from the button
    readonly property bool syntaxPage: page === "syntax"
    // The screen area's height where it is shown (popup): the syntax scrolls in it.
    property real roomHeight: Infinity

    signal settingsRequested()
    signal guideRequested()
    signal syntaxPicked(string example, bool replace)
    signal quickFiltersRequested()

    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.WindowDoesNotAcceptFocus
    color: Theme.menuBackground
    width: Math.ceil(Math.max(syntaxPage ? syntaxLoader.implicitWidth : grid.implicitWidth, links.implicitWidth)) + 2 * padding
    height: Math.ceil(content.implicitHeight) + 2 * padding

    property Item button: null

    PopupReveal { // seen once drawn: never white
        id: reveal
        window: tip
    }

    function onPixel(v) { return Math.round(v * Screen.devicePixelRatio) / Screen.devicePixelRatio }

    // Over `button` (under it when there is no room above), its right
    // edge at the button's, kept on the screen.
    function popup(button) {
        tip.button = button
        const area = host.screenArea(button.mapToGlobal(0, 0))
        roomHeight = area.height > 0 ? area.height - 2 * gap : Infinity
        grid.forceLayout() // its size now, not after the next frame: placed by it
        content.forceLayout()
        place()
        host.prepareMenuWindow(tip)
        reveal.show()
    }

    function place() {
        if (!button)
            return
        const pos = button.mapToGlobal(0, 0)
        const area = host.screenArea(pos)
        let x = pos.x + button.width - width
        let y = pos.y - height - gap
        if (area.width > 0) {
            if (y < area.y)
                y = pos.y + button.height + gap
            x = Math.max(area.x, Math.min(x, area.x + area.width - width))
            y = Math.max(area.y, Math.min(y, area.y + area.height - height))
        }
        tip.setGeometry(Math.round(x), Math.round(y), width, height)
    }
    // The rows changed while shown (another number key setting): still over the button.
    onWidthChanged: if (visible) place()
    onHeightChanged: if (visible) place()

    Column {
        id: content
        x: tip.padding
        y: tip.padding
        spacing: 8

        Grid {
            id: grid
            visible: !tip.syntaxPage
            columns: 2
            columnSpacing: 14
            rowSpacing: 6
            verticalItemAlignment: Grid.AlignVCenter

            Repeater {
                // Per row: its keys and what they do; a heading before the
                // first of each group (its cell beside it has no width, so
                // the heading runs over it).
                model: {
                    const cells = []
                    let group = ""
                    for (const row of tip.rows) {
                        if (row.group !== group) {
                            group = row.group
                            cells.push({ kind: "heading", text: group }, { kind: "none", text: "" })
                        }
                        cells.push({ kind: "keys", text: row.keys }, { kind: "label", text: row.text })
                    }
                    return cells
                }

                delegate: Loader {
                    id: cell

                    required property var modelData

                    sourceComponent: cell.modelData.kind === "keys" ? keysCell
                                   : cell.modelData.kind === "label" ? labelCell
                                   : cell.modelData.kind === "heading" ? headingCell : spacerCell

                    Component {
                        id: keysCell

                        Item { // a key cap, as the footer's (KeyHint)
                            id: cap
                            width: keyText.implicitWidth + 10
                            height: Theme.keycapHeight

                            Hook { // the style's key cap (Theme.keyHint): it only tells, never pressed
                                id: capPart
                                anchors.fill: parent
                                part: Theme.keyHint
                                dpr: Screen.devicePixelRatio
                            }

                            Text {
                                id: keyText
                                x: tip.onPixel((cap.width - width) / 2)
                                y: tip.onPixel((cap.height - height) / 2 + capPart.out("contentOffsetY", 0))
                                text: cell.modelData.text
                                color: capPart.out("foreground", Theme.subtext)
                                font.pixelSize: Theme.menuCaptionSize
                            }
                        }
                    }

                    Component {
                        id: labelCell

                        Text {
                            objectName: "shortcutText"
                            text: cell.modelData.text
                            color: Theme.text
                            font.pixelSize: Theme.menuTextSize
                        }
                    }

                    Component {
                        id: spacerCell

                        Item { width: 1; height: 1 } // the cell beside a heading
                    }

                    Component {
                        id: headingCell

                        Item {
                            width: 1 // (a cell of no width is not placed at all)
                            height: heading.implicitHeight + 6

                            Text {
                                id: heading
                                anchors.bottom: parent.bottom
                                anchors.bottomMargin: 2
                                text: cell.modelData.text
                                color: Theme.subtext
                                font.pixelSize: Theme.menuCaptionSize
                                font.weight: Theme.fontStrong
                            }
                        }
                    }
                }
            }
        }

        Loader {
            id: syntaxLoader
            active: tip.syntaxPage
            visible: active
            sourceComponent: SyntaxSheet {
                groups: tip.syntaxGroups
                // what the card has besides it: its padding, the seam and the links
                maxHeight: tip.roomHeight - 2 * tip.padding - 2 * content.spacing - seam.height - links.height
                onPicked: (example, replace) => tip.syntaxPicked(example, replace)
            }
        }

        Hook { // the style's seam
            id: seam
            width: links.width
            height: Theme.edge(Screen.devicePixelRatio)
            part: Theme.separator
            dpr: Screen.devicePixelRatio
        }

        Item { // keys: all of them, in the settings, 功能一览, and the syntax; syntax: back, and a quick filter
            id: links
            readonly property real minWidth: first.implicitWidth
                + (guideLink.visible ? 18 + guideLink.implicitWidth : 0)
                + (second.visible ? (guideLink.visible ? 18 : 24) + second.implicitWidth : 0)
            width: Math.max(tip.syntaxPage ? syntaxLoader.implicitWidth : grid.implicitWidth, minWidth)
            implicitWidth: minWidth
            height: first.implicitHeight + 8

            LinkText {
                id: first
                objectName: tip.syntaxPage ? "syntaxBackLink" : "shortcutLink"
                text: tip.syntaxPage ? "‹  " + qsTr("快捷键") : qsTr("全部快捷键…") + "  ›"
                onClicked: tip.syntaxPage ? tip.page = "keys" : tip.settingsRequested()
            }
            LinkText {
                id: guideLink
                objectName: "shortcutGuideLink"
                visible: !tip.syntaxPage && tip.guideOffered
                x: Math.round(first.width + (links.width - first.width - (second.visible ? second.width : 0) - width) / 2)
                text: qsTr("功能一览") + "  ›"
                onClicked: tip.guideRequested()
            }
            LinkText {
                id: second
                objectName: tip.syntaxPage ? "syntaxQuickFilterLink" : "shortcutSyntaxLink"
                anchors.right: parent.right
                visible: tip.syntaxOffered
                text: tip.syntaxPage ? qsTr("把常用条件存成快捷筛选…") + "  ›" : qsTr("搜索语法") + "  ›"
                onClicked: tip.syntaxPage ? tip.quickFiltersRequested() : tip.page = "syntax"
            }
        }
    }

    component LinkText: Text {
        id: linkText
        signal clicked()
        anchors.verticalCenter: parent.verticalCenter
        color: linkArea.pressed ? Theme.subtext : Theme.accent
        font.pixelSize: Theme.menuCaptionSize
        font.underline: linkArea.containsMouse
        Accessible.role: Accessible.Link
        Accessible.name: text

        MouseArea {
            id: linkArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: linkText.clicked()
        }
    }

    WindowEdge { body: false } // the menu's colour is the window's
}
