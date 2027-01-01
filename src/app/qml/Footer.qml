pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// On the left, how the list is chosen (Ctrl+S goes to the next): with nothing
// typed, what was opened last or the files written last; else best match
// first or by when last written, newest or oldest first (Ctrl+S goes round
// these), or from the 更多 menu by name, folder, type or size (#44); in the
// panel its columns' headers do this, and the big pictures, which have none,
// get the same chips for the panel's order (#483). Beside it a word
// when there is something to read ("已复制路径", an error), never the work
// going on, which the divider shows (Launcher::refreshStatus); keyboard
// hints on the right (the three used most; the info button after them lists the rest;
// before it 新版本 while a newer Win顺 waits),
// then a button that clears the recent items (while there are some to clear),
// and in the panel at the very right its 列表 / 大图 switch. The divider above
// shows work going on. Window movement belongs to the visible header handles.
Item {
    id: footer

    required property Launcher launcher
    required property WindowFrame frame
    property bool compact: false
    // Shown quietly in the status slot while scrolled and no status message is up.
    property string positionText: ""
    readonly property string shownStatus: launcher.statusText.length > 0 ? launcher.statusText : positionText

    signal galleryRequested(bool gallery) // the panel's view switch

    // The 更多 sort menu is open: Esc closes just it, and it never outlives the launcher (Main.qml).
    property alias sortMenuOpen: sortMenu.open

    // The window's, read once by the host (GitHub #111).
    property real dpr: Screen.devicePixelRatio
    // Where the search box ends, in the window: the tips stay below it. With
    // no rows the footer is right under the box, and a tip above the footer
    // lay over what is typed there (GitHub #576); it goes under the window then.
    property real tipTop: 0

    readonly property real hintsRight: updateMark.visible ? updateMark.x - 8 : info.visible ? info.x - 8
        : clearHistory.visible ? clearHistory.x - 8 : viewSwitch.visible ? viewSwitch.x - 10 : width - 18

    // A hidden parent makes every child's visible false. Ask what belongs
    // here instead, so the first message, button or key can bring it back.
    readonly property bool hasContent: launcher.panel || order.wanted || launcher.shortcutHelp || launcher.canClearHistory
                                       || launcher.updateVersion.length > 0 || shownStatus.length > 0 || launcher.statusActionText.length > 0
                                       || (launcher.footerHints && (enterHint.label.length > 0 || secondHint.label.length > 0 || tabHint.wanted))
    implicitHeight: hasContent ? (compact ? 32 : Theme.footerHeight) : showBusy ? progressLine.height : 0

    // The chrome's layer (as the search row's), on the window's base.
    Rectangle {
        anchors.fill: parent
        color: Theme.layer
    }

    // The divider shows work only once it has lasted a moment, so brief
    // work does not make it blink.
    property bool showBusy: false
    readonly property bool busy: launcher.busy
    onBusyChanged: {
        if (busy) {
            busyDelay.start()
        } else {
            busyDelay.stop()
            showBusy = false
        }
    }
    Component.onCompleted: {
        showBusy = busy
    }
    Timer {
        id: busyDelay
        interval: 400
        onTriggered: footer.showBusy = footer.busy
    }

    // The divider, and while work goes on (indexing, reading files for their
    // contents, a search or a plugin slow to answer) the bar along it: filled
    // as far as a content scan has come, or a light running along it while
    // how far is not known. Done, it fills up and fades.
    Item {
        id: progressLine

        readonly property bool running: footer.showBusy
        readonly property real fraction: footer.launcher.progress
        property bool determinate: false
        property real shown: 0 // of the width, filled

        function update() {
            if (running && footer.launcher.busy) {
                determinate = fraction >= 0
                if (determinate)
                    shown = fraction
            } else if (determinate) {
                shown = 1
            }
        }
        onRunningChanged: update()
        onFractionChanged: update()

        width: parent.width
        height: Theme.edge(footer.dpr) // the divider line and the progress on it, whole device pixels
        clip: true

        Rectangle { // where the chrome's layer meets the rows
            anchors.fill: parent
            color: Theme.layerEdge
        }

        Item {
            id: bar
            anchors.fill: parent
            opacity: progressLine.running ? 1 : 0
            Behavior on opacity {
                enabled: SystemTheme.animations && (footer.Window.window?.visible ?? false)
                NumberAnimation { duration: progressLine.running ? 150 : 500; easing.type: Easing.OutCubic }
            }

            Rectangle {
                visible: progressLine.determinate
                width: Math.round(parent.width * progressLine.shown)
                height: parent.height
                color: Theme.accent
                Behavior on width {
                    enabled: SystemTheme.animations && (footer.Window.window?.visible ?? false) && bar.opacity > 0.99 // appearing: at once, not back from the last scan's end
                    NumberAnimation { duration: 200; easing.type: Easing.OutCubic }
                }
            }

            Rectangle {
                id: sweep
                visible: !progressLine.determinate
                width: Math.round(parent.width * 0.3)
                height: parent.height
                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    GradientStop { position: 0; color: Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0) }
                    GradientStop { position: 0.5; color: Theme.accent }
                    GradientStop { position: 1; color: Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0) }
                }

                NumberAnimation on x {
                    from: -sweep.width
                    to: progressLine.width
                    duration: 1400
                    loops: Animation.Infinite
                    running: sweep.visible && bar.opacity > 0 && footer.Window.active
                }
            }
        }
    }

    Text {
        id: status
        objectName: "footerStatus"
        anchors.left: order.visible ? order.right : parent.left
        anchors.leftMargin: order.visible ? 14 : 18
        anchors.right: hints.left
        anchors.rightMargin: 12 + (statusLink.visible ? statusLink.linkWidth + 10 : 0)
        anchors.verticalCenter: parent.verticalCenter
        text: footer.shownStatus
        textFormat: Text.PlainText // may name a file
        color: footer.launcher.statusText.length > 0 ? Theme.subtext : Theme.faint
        font.pixelSize: footer.compact ? 12 : Theme.uiBody
        font.features: footer.launcher.statusText.length > 0 ? ({}) : ({ "tnum": 1 })
        elide: Text.ElideRight
    }

    // A message that can be acted on (Launcher.statusActionText): its link right
    // after the words, accent on the plain bar as the hint rows' links are: 启用
    // after the expand hint, 暂停 / 继续 for a list that refreshes by itself. The
    // mouse's; the same is in the settings.
    Text {
        id: statusLink
        objectName: "footerStatusAction"
        readonly property real linkWidth: Math.ceil(implicitWidth) // whole pixels: what is laid out by it stays sharp
        visible: footer.launcher.statusActionText.length > 0
        anchors.left: status.left
        anchors.leftMargin: Math.ceil(status.contentWidth) + 10
        anchors.verticalCenter: parent.verticalCenter
        text: footer.launcher.statusActionText
        color: Theme.accent
        font.pixelSize: status.font.pixelSize
        Accessible.role: Accessible.Button
        Accessible.name: text
        Accessible.onPressAction: footer.launcher.takeStatusAction()

        MouseArea {
            anchors.fill: parent
            anchors.margins: -6 // a small word to hit
            cursorShape: Qt.PointingHandCursor
            onClicked: footer.launcher.takeStatusAction()
        }
        Component.onCompleted: footer.frame.addControl(statusLink) // a button, not part of the drag area
    }

    // A few choices side by side, on the style's segmented part (role "sort").
    component Choices: Row {
        id: choices

        property alias labels: options.model
        property int current: 0
        property string glyph
        property string tip
        readonly property bool tipWanted: hover.hovered
        property int hoveredIndex: -1
        property int pressedIndex: -1
        // Each choice's place in the part, [{x, width}]: laid out here.
        property var segments: []
        function placeSegments() {
            const list = []
            for (let i = 0; i < options.count; ++i) {
                const chip = options.itemAt(i)
                if (chip)
                    list.push({ x: chips.x + chip.x, width: chip.width })
            }
            segments = list
        }

        signal activated(int index)

        spacing: 6

        function onPixel(v) { return Math.round(v * footer.dpr) / footer.dpr }

        HoverHandler { id: hover }

        Glyph {
            anchors.verticalCenter: parent.verticalCenter
            glyph: choices.glyph
            size: 18
            color: Theme.faint
        }

        Item {
            y: choices.onPixel((choices.height - height) / 2) // whole device pixels: centred, at 150 % it sat on half ones
            width: chips.implicitWidth + 4
            height: Theme.chipHeight

            Hook {
                id: track
                anchors.fill: parent
                part: Theme.segmented
                count: options.count
                currentIndex: choices.current
                hoveredIndex: choices.hoveredIndex
                pressedIndex: choices.pressedIndex
                segments: choices.segments
                role: "sort"
                dpr: footer.dpr
            }

            Row {
                id: chips
                x: 2
                y: 2
                spacing: 2
                onPositioningComplete: choices.placeSegments()

                Repeater {
                    id: options

                    delegate: Item {
                        id: chip

                        required property int index
                        required property string modelData
                        readonly property bool active: index === choices.current

                        width: Math.ceil(label.implicitWidth) + 16 // whole pixels: the labels after it stay sharp
                        height: Theme.chipHeight - 4
                        Accessible.role: Accessible.RadioButton
                        Accessible.name: modelData
                        Accessible.checked: active

                        Text {
                            id: label
                            x: choices.onPixel((chip.width - width) / 2)
                            y: choices.onPixel((chip.height - height) / 2 + track.call("labelOffsetY", [chip.index], 0))
                            text: chip.modelData
                            color: track.call("labelColor", [chip.index], chip.active || area.containsMouse ? Theme.text : Theme.subtext)
                            font.pixelSize: Theme.uiCaption
                            font.weight: track.call("labelWeight", [chip.index], chip.active ? Theme.fontStrong : Font.Normal)
                        }

                        MouseArea {
                            id: area
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onContainsMouseChanged: {
                                if (containsMouse)
                                    choices.hoveredIndex = chip.index
                                else if (choices.hoveredIndex === chip.index)
                                    choices.hoveredIndex = -1
                            }
                            onPressedChanged: {
                                if (pressed)
                                    choices.pressedIndex = chip.index
                                else if (choices.pressedIndex === chip.index)
                                    choices.pressedIndex = -1
                            }
                            onClicked: choices.activated(chip.index)
                        }
                    }
                }
            }
        }
    }

    // Nothing typed: which start list. Else the order; not for a plugin
    // command's list, which is in the plugin's.
    readonly property bool atStart: !panelOrder && launcher.query.trim().length === 0 && launcher.scope !== Launcher.Content
                                    && !(launcher.scope === Launcher.Files && launcher.fileType >= 0) // a kind's files, sorted
    // The panel's big pictures: the chips order the panel (its columns' order, Launcher.panelSortChoice).
    readonly property bool panelOrder: launcher.panel && launcher.gallery
    readonly property int shownSort: panelOrder ? launcher.panelSortChoice : launcher.sort
    function chooseSort(sort: int) {
        if (panelOrder)
            launcher.choosePanelSort(sort)
        else
            launcher.sort = sort
    }
    // An order a column's header gave and no chip has, in the last chip.
    readonly property string columnSortLabel: {
        const names = ({ 1: qsTr("名称"), 2: qsTr("文件夹"), 5: qsTr("类型"), 6: qsTr("创建时间"), 7: qsTr("文件夹"), 8: qsTr("来源") })
        const name = names[launcher.panelSortKey] ?? qsTr("更多")
        const usual = launcher.panelSortKey === 6 // the newest made first, as the header's first click
        return launcher.panelSortDescending === usual ? name : qsTr("%1倒序").arg(name)
    }

    Choices {
        id: order
        objectName: "footerOrder" // the previews click its last chip
        // Not at the start with no start list (set so in the settings, GitHub #24).
        readonly property bool wanted: (footer.panelOrder || (footer.launcher.pluginKeyword.length === 0 && !footer.launcher.panel))
                                       && footer.launcher.scope !== Launcher.Apps // the apps' own order: by use, or by name
                                       && !(footer.atStart && footer.launcher.startList === Launcher.NoStartList)
        visible: wanted
        anchors.left: parent.left
        anchors.leftMargin: 16
        anchors.verticalCenter: parent.verticalCenter
        glyph: footer.atStart ? "\uE81C" : "\uE8CB" // History, Sort
        // Last chip: "更多", or the name of the sort chosen from its menu (#44).
        labels: footer.compact ? [footer.compactSortLabels[footer.atStart ? footer.launcher.startList : footer.shownSort] ?? qsTr("更多")]
                              : footer.atStart ? [qsTr("最近打开"), qsTr("最近修改")]
                                 : [qsTr("最匹配"), qsTr("最新"), qsTr("最早"),
                                    !footer.moreSorts ? qsTr("更多")
                                    : footer.shownSort < 0 ? footer.columnSortLabel : footer.sortChipLabels[footer.shownSort - 3]]
        current: footer.compact ? 0 : footer.atStart ? footer.launcher.startList : footer.moreSorts ? 3 : footer.shownSort
        tip: footer.atStart ? footer.launcher.newestInFolders
                              ? qsTr("不输入时列出最近打开的，或选定文件夹里最近修改的文件（在 设置 › 结果列表 里选）")
                              : qsTr("不输入时列出最近打开的，或最近修改的文件")
                              : qsTr("最匹配的在前，或按修改时间：最新的在前、最早的在前；“更多”里还能按名称、所在文件夹、类型、大小排")
        onActivated: (index) => {
            tip.dismiss() // the click was taken: the list changes, and the footer may move with it (GitHub #576)
            if (footer.compact)
                sortMenu.open = !sortMenu.open
            else if (footer.atStart)
                footer.launcher.startList = index
            else if (index === 3)
                sortMenu.open = !sortMenu.open // opened by it, closed by it again
            else
                footer.chooseSort(index)
        }
        Component.onCompleted: footer.frame.addControl(order) // buttons, not part of the drag area
    }

    // The sorts the chips have no room for (Launcher.Sort from ByName on).
    readonly property var sortLabels: [qsTr("名称"), qsTr("所在文件夹"), qsTr("类型"), qsTr("大的在前"), qsTr("小的在前"), qsTr("打开最多")]
    readonly property var compactSortLabels: atStart ? [qsTr("最近打开"), qsTr("最近修改")]
        : [qsTr("最匹配"), qsTr("最新"), qsTr("最早")].concat(sortLabels)
    // On the chip the short word, so a long name does not push the key hints
    // out of the bar (#44); the menu has the full ones.
    readonly property var sortChipLabels: [qsTr("名称"), qsTr("文件夹"), qsTr("类型"), qsTr("大在前"), qsTr("小在前"), qsTr("常打开")]
    readonly property bool moreSorts: shownSort >= Launcher.ByName || shownSort < 0
    // The panel has no count of what was opened to sort by.
    readonly property var menuSortLabels: panelOrder ? sortLabels.slice(0, 5) : sortLabels

    DropMenu {
        id: sortMenu
        anchor: order
        menuWidth: 150
        entries: (footer.compact ? footer.compactSortLabels : footer.menuSortLabels).map((label, i) => ({
            text: label,
            glyph: (footer.compact ? (footer.atStart ? footer.launcher.startList : footer.shownSort) === i
                                  : footer.shownSort === i + Launcher.ByName) ? "" : ""
        }))
        onActivated: (index) => {
            if (footer.compact && footer.atStart)
                footer.launcher.startList = index
            else
                footer.chooseSort((footer.compact ? 0 : Launcher.ByName) + index)
        }
    }

    Connections {
        target: footer.launcher
        function onSortChanged() { sortMenu.open = false } // Ctrl+S while it is open
        function onPanelSortChanged() { sortMenu.open = false }
    }

    Row {
        id: hints
        objectName: "footerKeyHints"
        visible: footer.launcher.footerHints
        width: visible ? implicitWidth : 0
        anchors.right: parent.right
        anchors.rightMargin: footer.width - footer.hintsRight
        anchors.verticalCenter: parent.verticalCenter
        spacing: 14

        // What the keys do on the row the keyboard is on (Launcher.keyHints:
        // a plugin's row names its own actions, a row with no location has
        // no Ctrl+Enter, Tab completes the row that offers it). Plain words,
        // not "↵": a symbol missing from the UI font triggers system-wide
        // font fallback, which costs tens of MB.
        readonly property var keyHints: footer.launcher.keyHints

        // Hints give way to the status: Ctrl+Enter's first (always 打开位置 or
        // so, learnt once), then Enter's, whose words change with the row
        // (打开文件夹, 用“…”打开, 以管理员身份运行); Tab's stays (in a folder it
        // is the way back out, GitHub #361). Mostly there is none, and all
        // show. Worked out from the full widths, not the laid-out ones, which
        // depend on it.
        readonly property real statusNeeds: Math.ceil(statusMetrics.advanceWidth) + (statusLink.visible ? statusLink.linkWidth + 10 : 0)
        readonly property real statusRoom: footer.hintsRight - (order.visible ? 16 + order.width + 14 : 18) - 12
        function widthOf(shown) { // these hints side by side; Tab's only when it has something to say
            const widths = shown.map(h => h === tabHint && !tabHint.wanted ? 0 : h.fullWidth).filter(w => w > 0)
            return widths.reduce((a, b) => a + b, 0) + hints.spacing * Math.max(0, widths.length - 1)
        }
        function roomWith(shown) { return statusRoom - widthOf(shown) } // the status's, with these hints shown
        readonly property real allWidth: visible ? widthOf([enterHint, secondHint, tabHint]) : 0
        readonly property int given: statusNeeds <= roomWith([enterHint, secondHint, tabHint]) ? 0
                                     : statusNeeds <= roomWith([enterHint, tabHint]) ? 1
                                     : statusNeeds <= roomWith([tabHint]) ? 2 : 3

        TextMetrics {
            id: statusMetrics
            font.pixelSize: footer.compact ? 12 : Theme.uiBody
            font.features: footer.launcher.statusText.length > 0 ? ({}) : ({ "tnum": 1 })
            text: footer.shownStatus
        }

        KeyHint { dpr: footer.dpr; id: enterHint; visible: hints.given < 2 && label.length > 0; keys: "Enter"; label: hints.keyHints.enter ?? "" }
        KeyHint { dpr: footer.dpr; id: secondHint; visible: hints.given < 1 && label.length > 0; keys: hints.keyHints.secondKeys ?? ""; label: hints.keyHints.second ?? "" }
        KeyHint { dpr: footer.dpr; id: tabHint; objectName: "footerTabHint"; readonly property bool wanted: label.length > 0 && label !== qsTranslate("ws::Launcher", "切换范围"); visible: hints.given < 3 && wanted; keys: hints.keyHints.tabKeys || "Tab"; label: hints.keyHints.tab ?? "" }
    }

    // A newer Win顺 is out (Launcher.updateVersion, while the tray icon has its
    // badge): said here too, the place seen by who has the tray icon off or
    // folded away, or was not there for the notice. A click shows what is new.
    RowAction {
        id: updateMark // not "update": the divider's update() above would find the button
        objectName: "footerUpdate"
        dpr: footer.dpr
        visible: footer.launcher.updateVersion.length > 0
        role: "footer"
        iconSize: 18
        iconName: "arrow-circle-up"
        accent: true
        // Its word while that costs no key hint and no word of the status
        // (worked out from the icon alone: not from its own width, which
        // depends on it); else the icon, in the accent's colour, says it.
        readonly property real wordWidth: Math.ceil(wordMetrics.advanceWidth) + 12 // more than the icon alone
        readonly property real anchorX: info.visible ? info.x : clearHistory.visible ? clearHistory.x
                                        : viewSwitch.visible ? viewSwitch.x : footer.width
        readonly property bool wordFits: hints.statusNeeds + hints.allWidth + wordWidth
            <= anchorX - anchors.rightMargin - 32 - 8 - (order.visible ? 16 + order.width + 14 : 18) - 12
        text: footer.compact || !wordFits ? "" : wordMetrics.text

        TextMetrics {
            id: wordMetrics
            font.pixelSize: Theme.fontCaption
            text: qsTr("新版本")
        }
        tip: qsTr("Win顺 %1 可以更新了，点这里看更新内容").arg(footer.launcher.updateVersion)
        anchors.right: info.visible ? info.left : clearHistory.visible ? clearHistory.left
                       : viewSwitch.visible ? viewSwitch.left : parent.right
        anchors.rightMargin: info.visible || clearHistory.visible ? 2 : viewSwitch.visible ? 10 : 6
        anchors.verticalCenter: parent.verticalCenter
        Accessible.role: Accessible.Button
        Accessible.name: updateMark.tip
        onClicked: {
            tip.dismiss()
            footer.launcher.openUpdate()
        }
        Component.onCompleted: footer.frame.addControl(updateMark) // a button, not part of the drag area
    }

    // The launcher's other shortcuts, when it is clicked.
    ShortcutsButton {
        id: info
        objectName: "shortcutsButton"
        visible: footer.launcher.shortcutHelp

        readonly property string modifier: footer.launcher.numberKeys === "alt" ? "Alt" : "Ctrl"
        where: "launcher"
        context: ({
            previewKey: footer.launcher.previewHotkey,
            openKey: footer.launcher.openHotkey,
            revealKey: footer.launcher.revealHotkey,
            historyModifier: !footer.launcher.queryHistoryEnabled || footer.launcher.historyKeys === "off" ? "" : footer.launcher.historyKeys === "alt" ? "Alt" : "Ctrl",
            numberModifier: footer.launcher.numberKeys === "off" ? "" : modifier,
            // typed in a folder's window (GitHub #110): where switchTypingFolder takes it
            folderTyping: footer.launcher.typingFolder.length > 0
                          && footer.launcher.scope !== Launcher.Content && !footer.launcher.panel
        })

        host: footer.launcher
        frame: footer.frame
        anchors.right: clearHistory.visible ? clearHistory.left : viewSwitch.visible ? viewSwitch.left : parent.right
        anchors.rightMargin: clearHistory.visible ? 2 : viewSwitch.visible ? 10 : 6
        anchors.verticalCenter: parent.verticalCenter
    }

    // Two clicks, as a row's delete button: the first arms it.
    RowAction {
        dpr: footer.dpr
        id: clearHistory
        objectName: "clearHistoryButton"

        property bool armed: false

        visible: footer.launcher.canClearHistory
        role: "footer"
        iconSize: 18 // match the footer's other icons (ShortcutsButton, sort, FileViewSwitch)
        anchors.right: viewSwitch.visible ? viewSwitch.left : parent.right
        anchors.rightMargin: viewSwitch.visible ? 8 : 6
        anchors.verticalCenter: parent.verticalCenter
        iconName: "broom"
        tip: armed ? "" : qsTr("清除最近使用记录")
        text: armed ? qsTr("确认清除") : ""
        danger: armed
        onClicked: {
            tip.dismiss()
            if (armed) {
                armed = false
                footer.launcher.clearHistory()
            } else {
                armed = true
                disarm.restart()
            }
        }
        onVisibleChanged: armed = false
        Component.onCompleted: footer.frame.addControl(clearHistory) // a button, not part of the drag area

        Timer {
            id: disarm
            interval: 3000
            onTriggered: clearHistory.armed = false
        }
    }

    FileViewSwitch {
        id: viewSwitch
        visible: footer.launcher.panel
        anchors.right: parent.right
        anchors.rightMargin: 10
        anchors.verticalCenter: parent.verticalCenter
        launcher: footer.launcher
        dpr: footer.dpr
        onModeRequested: gallery => footer.galleryRequested(gallery)
        Component.onCompleted: footer.frame.addControl(viewSwitch) // buttons, not part of the drag area
    }

    HoverTip {
        id: tip
        objectName: "footerTip" // the previews read where it is
        host: footer.launcher
        ceiling: footer.tipTop
        dpr: footer.dpr
        // Not while the sort menu is open: the tip would cover its last row (#44).
        target: updateMark.tipWanted ? updateMark : clearHistory.tipWanted ? clearHistory
                : order.tipWanted && order.visible && !sortMenu.open ? order : null
        text: updateMark.tipWanted ? updateMark.tip : clearHistory.tipWanted ? clearHistory.tip : order.tip
        shortcut: updateMark.tipWanted || clearHistory.tipWanted ? "" : "Ctrl+S"
    }
}
