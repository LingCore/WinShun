pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// A plugin in the settings (PluginSettings.list). Folded, three lines: its
// icon, name and tags, what it does, where it stands with its keywords as
// keys to press; its switch, its menu and a chevron on the right. Unfolded
// (a click on the header, a keycap, the settings search, a plugin's row
// asking for its settings): its keywords to change (with who has one it
// cannot use), 给 AI 用, its permissions (what Windows enforces ticked, the
// rest "仅声明"), the settings its manifest declares, each drawn with
// Win顺's own controls (the plugin design, §4.7), and its version and
// author. Built like ShareCard. Whether it is unfolded is the section's
// (PluginsSection.expandedIds): the list is reset when plugins come or go.
Rectangle {
    id: card

    property SettingsEditor editor: null
    required property bool webSearch
    property real dpr: 1 // passed from PluginsSection / PluginGallerySection (GitHub #111)
    readonly property Item webOptions: detailsLoader.item ? detailsLoader.item.webOptions : null
    readonly property bool detailsSettled: !expanded || (detailsLoader.item !== null
        && Math.abs(details.height - detailsLoader.item.implicitHeight) < 0.5)
    signal editWebShortcut(int index, Item button)
    required property PluginSettings plugins
    required property string pluginId
    required property string name
    required property string version
    required property string author
    required property string homepage
    required property string feedback // its author's issues (or homepage): 向作者反馈问题
    property string purchaseUrl: ""
    property string sponsorUrl: ""
    required property string description
    required property bool bundled
    required property bool official // Win顺's own: the green 官方 tag
    required property string icon
    required property bool pluginEnabled // not `enabled`: that is the Item's own
    required property bool usable
    required property string status
    required property string tone
    required property string error
    required property bool crashed
    required property bool resident
    required property var keywords
    required property var permissions
    required property var settings
    required property bool hasReadme
    required property bool settingsWindow // the plugin's own settings window: 设置 beside the switch
    required property bool hasData
    required property bool aiExpose // the manifest offers its commands to the AI: the switch below shows
    required property bool aiEnabled
    required property string aiNote
    // `elevated` (PluginSettings' Card): "elevated" a shield by the name,
    // while Win顺 runs as administrator; "host": Win顺 itself runs with
    // normal rights on an administrator's account, so the plugin does too: a
    // line with 以管理员身份重新启动.
    required property string elevation
    required property string elevationNote
    required property string staged // a newer version downloaded, put in place when the user is away (PluginUpdates)
    required property string report // what its running process says of its work (winshun/status)
    required property string reportTone
    required property real progress
    required property var reportActions
    property bool marked: false // what the settings search found
    property bool expanded: false
    property bool animated: true // not in the offscreen preview: it draws no frames to run them

    property bool loadedOnce: false // the details, made on the first unfolding and kept
    property string pendingFocus // the command whose keyword box takes the focus once made

    // Anything to unfold: a plugin that cannot be used has none.
    readonly property bool hasDetails: webSearch || keywords.length > 0 || aiExpose || settings.length > 0
    // Starting, waiting for a yes, or broken: said on the card. Running or ready is only in the tip.
    readonly property bool noteworthy: tone === "busy" || tone === "warn" || tone === "error"
    // The keywords shown folded, as keys to press: the first few (all of them are in the details).
    readonly property var shownKeywords: keywords.filter(k => k.keyword.length > 0).slice(0, 3)
    // The tip of the "i" by the name: who made it, how it stands, what it may do.
    readonly property string infoText: {
        const lines = []
        if (descriptionText.truncated) // folded
            lines.push(description, "")
        if (author.length > 0)
            lines.push(qsTr("作者：%1").arg(author))
        if (bundled)
            lines.push(qsTr("来源：随 Win顺 提供（关闭即可停用，暂不支持单独卸载）"))
        if (status.length > 0 && !noteworthy)
            lines.push(qsTr("状态：%1").arg(status))
        if (permissions.length > 0) {
            lines.push(qsTr("权限："))
            for (const p of permissions)
                lines.push("• " + p.text + (p.note.length > 0 ? "（" + p.note + "）" : "") + (p.enforced ? "" : qsTr("（仅声明）")))
        }
        return lines.join("\n")
    }
    readonly property color toneColor: tone === "ok" ? Theme.success
                                     : tone === "busy" ? Theme.accent
                                     : tone === "warn" ? Theme.caution
                                     : tone === "error" ? Theme.danger
                                     : Theme.faint

    signal expandRequested(bool on)

    // Unfolds the card and puts the cursor in a command's keyword box.
    function focusKeyword(command) {
        if (!expanded)
            expandRequested(true)
        pendingFocus = ""
        pendingFocus = command
    }

    function onPixel(v) { return Math.round(v * card.dpr) / card.dpr }

    onExpandedChanged: if (expanded) loadedOnce = true
    Component.onCompleted: if (expanded) loadedOnce = true

    implicitHeight: body.implicitHeight + 24
    radius: Theme.controlRadius
    color: "transparent"
    // One element for UI Automation; one filtered away is skipped whole (see SettingsSection).
    Accessible.role: Accessible.Grouping
    Accessible.name: name

    Hook { // the style's card (Theme.cardPart), a plate inside the section's
        anchors.fill: parent
        part: Theme.cardPart
        corner: Theme.controlRadius
        extra: ({ inset: true })
        dpr: card.dpr
    }
    Rectangle { // found by the settings search: the card's face, marked
        visible: card.marked
        anchors.fill: parent
        anchors.margins: Theme.edge(card.dpr)
        radius: Math.max(0, Theme.controlRadius - Theme.edge(card.dpr))
        color: Theme.selection
    }

    Rectangle { // found by the settings search: a mark by the name, as SettingRow has
        visible: card.marked
        x: 3
        y: body.y + header.y + texts.y + (nameText.height - height) / 2
        width: 3
        height: 16
        radius: Theme.smallRadius
        color: Theme.accent
    }

    Column {
        id: body
        x: 14
        y: 12
        width: parent.width - 28
        spacing: 10

        Item { // the header: icon, names, state; the switch, the menu and the chevron on the right
            id: header
            width: parent.width
            height: Math.max(texts.implicitHeight, controls.implicitHeight)

            MouseArea { // a click anywhere but the controls and the keycaps folds or unfolds it
                id: headerArea
                anchors.fill: parent
                enabled: card.hasDetails
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: card.expandRequested(!card.expanded)
            }

            Item {
                id: iconSlot
                width: 32
                height: 32
                y: 2

                Image { // whole device pixels, unsmoothed (see ResultRow)
                    readonly property real dpr: card.dpr
                    readonly property int pixels: Math.round(32 * dpr)

                    x: 1 / 64
                    y: 1 / 64
                    width: pixels / dpr
                    height: pixels / dpr
                    source: card.icon
                    sourceSize.width: pixels / dpr
                    sourceSize.height: pixels / dpr
                    smooth: false
                    asynchronous: true
                    fillMode: Image.PreserveAspectFit
                }
            }

            Column {
                id: texts
                anchors.left: iconSlot.right
                anchors.leftMargin: 12
                anchors.right: controls.left
                anchors.rightMargin: 12
                spacing: 4

                Row { // the name, the version, and the rest behind an "i"
                    width: parent.width
                    spacing: 8

                    Text {
                        id: nameText
                        text: card.name
                        textFormat: Text.PlainText
                        color: Theme.text
                        font.pixelSize: Theme.fontBody
                        font.weight: Theme.fontStrong
                        elide: Text.ElideRight
                        width: Math.min(implicitWidth, parent.width - (versionText.visible ? versionText.width + 8 : 0)
                                                        - (officialTag.visible ? officialTag.width + 8 : 0)
                                                        - (bundledTag.visible ? bundledTag.width + 8 : 0)
                                                        - (aiTag.visible ? aiTag.width + 8 : 0)
                                                        - (shield.visible ? shield.width + 8 : 0)
                                                        - (infoDot.visible ? infoDot.width + 8 : 0))
                    }
                    Text {
                        id: versionText
                        objectName: "pluginVersion"
                        visible: text.length > 0
                        anchors.baseline: nameText.baseline
                        text: card.version
                        textFormat: Text.PlainText
                        color: Theme.faint
                        font.pixelSize: Theme.fontCaption
                    }
                    Glyph { // it runs as administrator, as Win顺 does
                        id: shield
                        visible: card.elevation === "elevated"
                        anchors.verticalCenter: nameText.verticalCenter
                        glyph: String.fromCharCode(0xE7EF) // Admin: Phosphor's shield-check
                        size: 16
                        color: Theme.subtext
                        Accessible.role: Accessible.Graphic
                        Accessible.name: card.elevationNote

                        MouseArea {
                            id: shieldArea
                            anchors.fill: parent
                            hoverEnabled: true
                        }
                        HoverTip {
                            target: shieldArea.containsMouse ? shield : null
                            text: card.elevationNote
                        }
                    }
                    Tag { // 官方: Win顺's own
                        id: officialTag
                        objectName: "pluginOfficial"
                        visible: card.official
                        tone: "success"
                        text: qsTr("官方")
                    }
                    Tag { // 随包: it came with Win顺
                        id: bundledTag
                        visible: card.bundled
                        text: qsTr("随包")

                        HoverHandler { id: bundledHover }
                        HoverTip {
                            target: bundledHover.hovered ? bundledTag : null
                            dpr: card.dpr
                            text: qsTr("随 Win顺 一起提供，关闭即可停用，暂不支持单独卸载")
                        }
                    }
                    Tag { // its commands are tools of the AI's
                        id: aiTag
                        visible: card.aiExpose && card.aiEnabled
                        text: "AI"
                    }
                    InfoDot { // who made it, how it stands, what it may do
                        id: infoDot
                        objectName: "pluginInfo"
                        anchors.verticalCenter: nameText.verticalCenter
                        dpr: card.dpr
                        text: card.infoText
                    }
                }
                Item { // its keywords as keys to press, then what it does: one line folded, all of it unfolded
                    id: about

                    // Unfolded, a description that does not fit beside the keys goes under them.
                    readonly property bool below: card.expanded && capsRow.visible
                        && descriptionText.implicitWidth > width - capsRow.width - 8

                    width: parent.width
                    height: below ? capsRow.height + 6 + descriptionText.implicitHeight
                                  : Math.max(capsRow.visible ? 24 : 0, descriptionText.implicitHeight)
                    visible: capsRow.visible || card.description.length > 0

                    Row {
                        id: capsRow
                        visible: card.shownKeywords.length > 0
                        spacing: 6

                        Repeater {
                            model: card.shownKeywords

                            delegate: Item { // the keyword, as keys to press; a click goes to its box
                                id: keycap

                                required property var modelData

                                width: Math.max(28, keycapText.implicitWidth + 14)
                                height: 24

                                Hook { // the style's key (Theme.keySurface): it can be pressed
                                    id: keycapPart
                                    anchors.fill: parent
                                    part: Theme.keySurface
                                    hovered: keycapArea.containsMouse
                                    pressed: keycapArea.pressed
                                    role: "toolbar"
                                    dpr: card.dpr
                                }
                                Text {
                                    id: keycapText
                                    anchors.centerIn: parent
                                    anchors.verticalCenterOffset: keycapPart.out("contentOffsetY", 0)
                                    text: keycap.modelData.keyword
                                    textFormat: Text.PlainText
                                    color: keycap.modelData.conflict.length > 0 ? Theme.danger : keycapPart.out("foreground", Theme.text)
                                    font.pixelSize: Theme.fontCaption
                                }
                                MouseArea {
                                    id: keycapArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: card.focusKeyword(keycap.modelData.command)
                                }
                            }
                        }
                    }
                    Text {
                        id: descriptionText
                        objectName: "pluginDescription"
                        anchors.left: capsRow.visible && !about.below ? capsRow.right : parent.left
                        anchors.leftMargin: capsRow.visible && !about.below ? 8 : 0
                        anchors.right: parent.right
                        y: about.below ? capsRow.height + 6 : card.onPixel((about.height - height) / 2)
                        text: card.description
                        textFormat: Text.PlainText
                        color: Theme.subtext
                        font.pixelSize: Theme.fontCaption
                        wrapMode: card.expanded ? Text.Wrap : Text.NoWrap
                        elide: Text.ElideRight
                        lineHeight: card.expanded ? 1.15 : 1
                    }
                }
                Column { // where it stands, only when that needs a look (the tip by the name says it otherwise)
                    visible: card.noteworthy
                    width: parent.width
                    spacing: 6

                    Item {
                        id: stateItem

                        // A line as tall as a keycap; a long message wraps under its dot.
                        readonly property int lineHeight: 24

                        width: Math.min(dot.width + 8 + statusText.implicitWidth + 6, parent.width)
                        height: Math.max(lineHeight, statusText.implicitHeight)

                        Rectangle {
                            id: dot
                            y: Math.round(statusText.y + statusText.fontInfo.pixelSize * 0.62 - height / 2)
                            width: 8
                            height: 8
                            radius: Theme.pillRadius(width)
                            color: card.toneColor

                            SequentialAnimation on opacity { // starting
                                running: card.tone === "busy" && SystemTheme.animations && (card.Window.window?.visible ?? false) // the hidden settings window kept: no frames to drive
                                loops: Animation.Infinite
                                alwaysRunToEnd: true
                                NumberAnimation { to: 0.3; duration: 600; easing.type: Easing.InOutSine }
                                NumberAnimation { to: 1; duration: 600; easing.type: Easing.InOutSine }
                            }
                        }
                        Text {
                            id: statusText
                            anchors.left: dot.right
                            anchors.leftMargin: 8
                            anchors.right: parent.right
                            anchors.rightMargin: 6
                            y: lineCount > 1 ? 0 : card.onPixel((stateItem.lineHeight - implicitHeight) / 2)
                            text: card.status
                            textFormat: Text.PlainText
                            color: card.tone === "error" ? Theme.danger : card.tone === "warn" ? Theme.caution : Theme.subtext
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                            lineHeight: 1.15
                        }
                    }

                    FlatButton { // one click to try starting again after a crash or security-program refusal
                        dpr: card.dpr
                        objectName: "retryPlugin-" + card.pluginId
                        visible: card.crashed
                        implicitHeight: 28
                        text: qsTr("重试启动")
                        onClicked: card.plugins.reload(card.pluginId)
                    }
                }

                PluginReport { // an index being built: how far, and 暂停
                    objectName: "pluginReport"
                    width: parent.width
                    dpr: card.dpr
                    text: card.report
                    tone: card.reportTone
                    progress: card.progress
                    actions: card.reportActions
                    onActionRequested: (action) => card.plugins.statusAction(card.pluginId, action)
                }

                Column { // `elevated` while Win顺 runs with normal rights: how it is, and the one click
                    visible: card.elevation === "host"
                    width: parent.width
                    spacing: 6

                    Text {
                        width: parent.width
                        text: card.elevationNote
                        textFormat: Text.PlainText
                        color: Theme.subtext // nothing wrong: how it is
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                        lineHeight: 1.15
                    }
                    FlatButton {
                        dpr: card.dpr
                        objectName: "elevationRestart"
                        visible: card.elevation === "host"
                        anchors.right: parent.right
                        implicitHeight: 28
                        text: qsTr("以管理员身份重新启动")
                        onClicked: card.plugins.restartAsAdministrator()
                    }
                }
            }

            Row {
                id: controls
                anchors.right: parent.right
                y: 0
                spacing: 8

                FlatButton { // a newer version is downloaded: it waited for the plugin's program to stop
                    id: stagedButton
                    dpr: card.dpr
                    objectName: "applyStagedUpdate"
                    anchors.verticalCenter: parent.verticalCenter
                    visible: card.staged.length > 0
                    implicitHeight: 32
                    highlighted: true
                    text: qsTr("更新到 %1").arg(card.staged)
                    onClicked: card.plugins.gallery.applyNow(card.pluginId)

                    HoverHandler { id: stagedHover }
                    HoverTip {
                        target: stagedHover.hovered ? stagedButton : null
                        dpr: card.dpr
                        maxWidth: 320
                        text: qsTr("新版本已经下载好。现在更新会先停一下这个插件；不点的话，等你离开电脑、它闲着时自动换上")
                    }
                }
                FlatButton { // the plugin's own settings window (webSearch's options are already inside the expanded card)
                    objectName: "pluginSettings-" + card.pluginId
                    dpr: card.dpr
                    anchors.verticalCenter: parent.verticalCenter
                    visible: card.settingsWindow && card.usable && card.pluginEnabled && !card.crashed && !(card.webSearch && card.expanded)
                    implicitHeight: 32
                    text: qsTr("设置")
                    onClicked: card.plugins.showSettings(card.pluginId)
                }
                ToggleSwitch {
                    dpr: card.dpr
                    anchors.verticalCenter: parent.verticalCenter
                    word: false
                    enabled: card.usable
                    checked: card.pluginEnabled
                    onToggled: (on) => card.plugins.setEnabled(card.pluginId, on)
                }
                FlatButton { // the menu: 说明, 打开文件夹, 重新加载, 查看日志, 卸载
                    dpr: card.dpr
                    id: menuButton
                    anchors.verticalCenter: parent.verticalCenter
                    implicitHeight: 32
                    implicitWidth: 32
                    flat: true
                    glyph: "" // More
                    onClicked: menu.open = !menu.open
                }
                Item { // folded or not; the header's click does it
                    anchors.verticalCenter: parent.verticalCenter
                    width: 20
                    height: 32
                    opacity: card.hasDetails ? 1 : 0

                    Glyph {
                        anchors.centerIn: parent
                        glyph: "" // ChevronDown
                        size: 14
                        color: headerArea.containsMouse ? Theme.text : Theme.subtext
                        rotation: card.expanded ? 180 : 0

                        Behavior on rotation {
                            enabled: card.animated && SystemTheme.animations
                            NumberAnimation { duration: 200; easing.type: Easing.BezierSpline; easing.bezierCurve: [0, 0, 0, 1, 1, 1] }
                        }
                    }
                }
            }
        }

        Item { // the details, unfolding
            id: details

            width: parent.width
            height: card.expanded && detailsLoader.item ? detailsLoader.item.implicitHeight : 0
            visible: height > 0
            clip: true

            // As quick as Windows' own; folding starts at once.
            Behavior on height {
                enabled: card.animated && SystemTheme.animations
                NumberAnimation {
                    duration: 200
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: card.expanded ? [0, 0, 0, 1, 1, 1] : [0.3, 0, 1, 1, 1, 1]
                }
            }

            Loader {
                id: detailsLoader
                width: parent.width
                active: card.loadedOnce
                sourceComponent: detailsComponent
            }
        }
    }

    Component {
        id: detailsComponent

        Column {
            property alias webOptions: webOptionsLoader.item
            width: detailsLoader.width
            spacing: 12

            Rectangle {
                width: parent.width
                height: Theme.edge(card.dpr)
                color: Theme.divider
            }

            Loader {
                id: webOptionsLoader
                width: parent.width
                active: card.webSearch && card.expanded && card.pluginEnabled && card.editor !== null
                sourceComponent: WebSearchOptions {
                    dpr: card.dpr
                    editor: card.editor
                    onEditRequested: (index, button) => card.editWebShortcut(index, button)
                }
            }

            Column { // the commands: each one's keywords, and its own shortcut (GitHub #466)
                width: parent.width
                spacing: 6
                visible: card.keywords.length > 0

                Text {
                    width: parent.width
                    text: card.keywords.every(k => k.own)
                          ? qsTr("关键字（多个用空格分开）；快捷键在任何地方按下就直接开始，点它到插件的设置里改")
                          : card.keywords.every(k => k.runs)
                          ? qsTr("关键字（多个用空格分开）；快捷键在任何地方按下就直接开始，不经过搜索框（录制时按 Backspace 清除）")
                          : card.keywords.some(k => k.takesSelection)
                          ? qsTr("关键字（多个用空格分开）；快捷键在任何地方按下，直接打开搜索框并填好关键字，选中了文字就一起带进来（录制时按 Backspace 清除）")
                          : qsTr("关键字（多个用空格分开）；快捷键在任何地方按下，直接打开搜索框并填好关键字（录制时按 Backspace 清除）")
                    color: Theme.subtext
                    font.pixelSize: Theme.fontCaption
                    wrapMode: Text.Wrap
                }
                Column {
                    id: keywordGrid

                    // One column of command names: as wide as the longest of them, a
                    // third of the card at most (a longer one wraps, its row growing).
                    readonly property real labelWidth: {
                        let widest = 84
                        for (const k of card.keywords)
                            widest = Math.max(widest, Math.ceil(commandMetrics.advanceWidth(k.title)) + 1)
                        return Math.min(widest, Math.max(84, Math.floor(width / 3)))
                    }
                    // The shortcut beside the keyword where both fit, under it otherwise.
                    readonly property bool wide: width - labelWidth >= 476

                    width: parent.width
                    spacing: 6

                    FontMetrics { id: commandMetrics; font.pixelSize: Theme.fontCaption }

                    Repeater {
                        model: card.keywords

                        delegate: Column {
                            id: keywordCell

                            required property var modelData
                            property string rejected // why what was typed is not taken (setKeyword)

                            function takeFocus() {
                                if (card.pendingFocus.length > 0 && card.pendingFocus === modelData.command) {
                                    card.pendingFocus = ""
                                    keywordBox.takeFocus()
                                }
                            }

                            width: keywordGrid.width
                            spacing: 4
                            Component.onCompleted: takeFocus()

                            Connections {
                                target: card
                                function onPendingFocusChanged() { keywordCell.takeFocus() }
                            }

                            Item {
                                id: keywordLine

                                // Where the keyword's box ends: at the shortcut beside it, or the line's end.
                                readonly property real boxRight: keywordGrid.wide ? hotkeyRecorder.x - 12 : width
                                // The name's line: the box's height, or a wrapped name's; the box in its middle.
                                readonly property real rowHeight: Math.max(32, Theme.snapUp(Math.max(keywordLabel.implicitHeight,
                                                                            keylessNote.visible ? keylessNote.implicitHeight : 0), card.dpr))
                                readonly property real boxY: Theme.snap((rowHeight - 32) / 2, card.dpr)

                                width: parent.width
                                height: keywordGrid.wide ? rowHeight : rowHeight + 6 + 32

                                Text {
                                    id: keywordLabel
                                    objectName: "pluginKeywordLabel-" + card.pluginId + "/" + keywordCell.modelData.command
                                    y: Theme.snap((keywordLine.rowHeight - height) / 2, card.dpr)
                                    width: keywordGrid.labelWidth
                                    text: keywordCell.modelData.title
                                    textFormat: Text.PlainText
                                    color: Theme.text
                                    font.pixelSize: Theme.fontCaption
                                    wrapMode: Text.Wrap
                                }
                                InputBox {
                                    dpr: card.dpr
                                    id: keywordBox
                                    visible: !keylessNote.visible
                                    objectName: "pluginKeyword-" + card.pluginId + "/" + keywordCell.modelData.command
                                    x: keywordLabel.width + 8
                                    y: keywordLine.boxY
                                    width: (resetButton.visible ? resetButton.x - 4 : keywordLine.boxRight) - x
                                    implicitHeight: 32
                                    text: keywordCell.modelData.keyword
                                    placeholder: qsTr("无")
                                    error: keywordCell.rejected.length > 0
                                    onTextChanged: keywordCell.rejected = ""
                                    onEditingFinished: {
                                        if (text !== keywordCell.modelData.keyword)
                                            keywordCell.rejected = card.plugins.setKeyword(card.pluginId, keywordCell.modelData.command, text)
                                    }
                                }
                                Text { // no keyword, its shortcut alone: what it does
                                    id: keylessNote
                                    objectName: "pluginKeylessNote-" + card.pluginId + "/" + keywordCell.modelData.command
                                    visible: text.length > 0
                                    x: keywordBox.x
                                    y: Theme.snap((keywordLine.rowHeight - height) / 2, card.dpr)
                                    width: keywordLine.boxRight - x
                                    text: keywordCell.modelData.keylessNote
                                    textFormat: Text.PlainText
                                    color: Theme.subtext
                                    font.pixelSize: Theme.fontCaption
                                    wrapMode: Text.Wrap
                                }
                                FlatButton { // the keyword was changed: back to the plugin's
                                    dpr: card.dpr
                                    id: resetButton
                                    objectName: "pluginKeywordReset-" + card.pluginId + "/" + keywordCell.modelData.command
                                    visible: keywordCell.modelData.user
                                    x: keywordLine.boxRight - width
                                    y: keywordLine.boxY
                                    implicitHeight: 32
                                    flat: true
                                    text: qsTr("默认")
                                    onClicked: card.plugins.resetKeyword(card.pluginId, keywordCell.modelData.command)
                                }
                                HotkeyRecorder { // the command's own shortcut: the launcher, its keyword typed
                                    id: hotkeyRecorder
                                    objectName: "pluginCommandHotkey-" + card.pluginId + "/" + keywordCell.modelData.command
                                    x: keywordGrid.wide ? Theme.snap(parent.width - width, card.dpr) : keywordBox.x
                                    y: keywordGrid.wide ? keywordLine.boxY : keywordLine.rowHeight + 6
                                    width: Math.min(Theme.snapUp(implicitWidth, card.dpr), parent.width - keywordBox.x) // whole pixels: its edges stay sharp
                                    implicitHeight: 32
                                    // Kept by the plugin itself: that one, changed in its settings.
                                    opensElsewhere: keywordCell.modelData.own
                                    hotkey: keywordCell.modelData.own ? keywordCell.modelData.ownHotkey : keywordCell.modelData.hotkey
                                    onOpened: card.plugins.showSettings(card.pluginId)
                                    onRecordingChanged: card.plugins.recordingHotkey = recording
                                    onRecorded: (hotkey) => card.plugins.setCommandHotkey(card.pluginId, keywordCell.modelData.command, hotkey)
                                }
                            }
                            Row { // other keys recorded here before the plugin kept one itself: they work beside it
                                objectName: "pluginCommandOtherHotkey-" + card.pluginId + "/" + keywordCell.modelData.command
                                visible: keywordCell.modelData.own && keywordCell.modelData.hotkey.length > 0
                                spacing: 8

                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: qsTr("以前在这里录的 %1 也还能用").arg(keywordCell.modelData.hotkey)
                                    textFormat: Text.PlainText
                                    color: Theme.subtext
                                    font.pixelSize: Theme.fontCaption
                                }
                                FlatButton {
                                    objectName: "pluginCommandOtherHotkeyClear-" + card.pluginId + "/" + keywordCell.modelData.command
                                    dpr: card.dpr
                                    implicitHeight: 32
                                    flat: true
                                    text: qsTr("清除")
                                    onClicked: card.plugins.setCommandHotkey(card.pluginId, keywordCell.modelData.command, "")
                                }
                            }
                            Text { // the shortcut does not work: why
                                objectName: "pluginCommandHotkeyError-" + card.pluginId + "/" + keywordCell.modelData.command
                                visible: keywordCell.modelData.hotkeyError.length > 0
                                width: parent.width
                                text: keywordCell.modelData.hotkeyError
                                textFormat: Text.PlainText
                                color: Theme.danger
                                font.pixelSize: Theme.fontCaption
                                wrapMode: Text.Wrap
                            }
                            Text { // not taken as typed
                                objectName: "pluginKeywordRejected-" + card.pluginId + "/" + keywordCell.modelData.command
                                visible: keywordCell.rejected.length > 0
                                width: parent.width
                                text: keywordCell.rejected
                                textFormat: Text.PlainText
                                color: Theme.danger
                                font.pixelSize: Theme.fontCaption
                                wrapMode: Text.Wrap
                            }
                            Text { // who has it
                                visible: keywordCell.modelData.conflict.length > 0
                                width: parent.width
                                text: keywordCell.modelData.conflict
                                textFormat: Text.PlainText
                                color: Theme.danger
                                font.pixelSize: Theme.fontCaption
                                wrapMode: Text.Wrap
                            }
                        }
                    }
                }
            }

            Item { // 给 AI 用: its commands as the AI's tools (the AI page's switch gates it)
                width: parent.width
                height: aiColumn.implicitHeight
                visible: card.aiExpose

                Column {
                    id: aiColumn
                    anchors.left: parent.left
                    anchors.right: aiSwitch.left
                    anchors.rightMargin: 12
                    spacing: 2

                    Text {
                        width: parent.width
                        text: qsTr("给 AI 用")
                        textFormat: Text.PlainText
                        color: Theme.text
                        font.pixelSize: Theme.fontCaption
                        elide: Text.ElideRight
                    }
                    Text {
                        width: parent.width
                        visible: text.length > 0
                        text: card.aiNote
                        textFormat: Text.PlainText
                        color: Theme.faint
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                    }
                }
                ToggleSwitch {
                    dpr: card.dpr
                    id: aiSwitch
                    anchors.right: parent.right
                    y: Math.round((aiColumn.implicitHeight - height) / 2)
                    checked: card.aiEnabled
                    onToggled: (on) => card.plugins.setAiEnabled(card.pluginId, on)
                }
            }

            Column { // the settings the manifest declares
                id: settingsColumn

                // Down the card, the numbers' boxes and units are columns of
                // one width each: the sliders' tracks start and end together.
                readonly property real valueWidth: {
                    let widest = 0
                    for (const s of card.settings)
                        if (s.slider === true)
                            for (const end of [s.min, s.max])
                                widest = Math.max(widest, valueMetrics.advanceWidth(Number(end).toFixed(s.decimals ?? 0)))
                    return Math.max(52, Math.ceil(widest) + 24)
                }
                readonly property real unitWidth: {
                    let widest = 0
                    for (const s of card.settings)
                        if (s.type === "number" && (s.unit ?? "").length > 0)
                            widest = Math.max(widest, valueMetrics.advanceWidth(s.unit))
                    return Math.ceil(widest)
                }

                width: parent.width
                spacing: 6
                visible: card.settings.length > 0
                Accessible.role: Accessible.Grouping

                FontMetrics { id: valueMetrics; font.pixelSize: Theme.fontBody }

                Rectangle {
                    width: parent.width
                    height: Theme.edge(card.dpr)
                    color: Theme.divider
                }

                Repeater {
                    // By position, not over the list: a value saved gives the
                    // card a new list, and its rows stay (with the focus in
                    // them: a slider moved by keys) instead of being made again.
                    model: card.settings.length

                    delegate: Item {
                        id: settingRow

                        Accessible.role: Accessible.Grouping
                        required property int index
                        readonly property var modelData: card.settings[index] ?? ({})
                        readonly property string kind: modelData.type ?? ""
                        // A text of several lines: its box the row's width, under the title.
                        readonly property bool wide: kind === "text" && modelData.multiline === true
                        readonly property real titleHeight: wide ? Math.ceil(settingTitle.implicitHeight) + 6 : 0
                        // The line of the title and the control beside it: taller for a wrapped title.
                        readonly property real lineHeight: wide ? titleHeight + settingControl.implicitHeight
                            : Math.max(36, settingControl.implicitHeight, Math.ceil(settingTitle.implicitHeight))
                        // Where the error and the hint begin, clear of both.
                        readonly property real under: Math.max(settingControl.y + settingControl.height + 4, lineHeight)

                        width: settingsColumn.width
                        height: lineHeight + (settingError.visible ? settingError.implicitHeight + 4 : 0)
                                + (settingHint.visible ? settingHint.implicitHeight + 4 : 0)

                        Text {
                            id: settingTitle
                            objectName: "pluginSettingTitle-" + card.pluginId + "/" + (settingRow.modelData.key ?? "")
                            anchors.left: parent.left
                            anchors.right: settingRow.wide ? parent.right : settingControl.left
                            anchors.rightMargin: settingRow.wide ? 0 : 12
                            y: settingRow.wide ? 0 : Math.round((settingRow.lineHeight - height) / 2)
                            text: settingRow.modelData.title ?? ""
                            textFormat: Text.PlainText
                            color: Theme.text
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        }
                        Text { // a shortcut Windows would not give the plugin: why (GitHub #518)
                            id: settingError
                            objectName: "pluginSettingError-" + card.pluginId + "/" + (settingRow.modelData.key ?? "")
                            anchors.left: parent.left
                            anchors.right: parent.right
                            y: settingRow.under
                            visible: text.length > 0
                            text: settingRow.modelData.hotkeyError ?? ""
                            textFormat: Text.PlainText
                            color: Theme.danger
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                        }
                        Text {
                            id: settingHint
                            objectName: "pluginSettingHint-" + card.pluginId + "/" + (settingRow.modelData.key ?? "")
                            anchors.left: parent.left
                            anchors.right: parent.right
                            y: settingError.visible ? settingError.y + settingError.height + 4 : settingRow.under
                            visible: text.length > 0
                            text: settingRow.modelData.hint ?? ""
                            textFormat: Text.PlainText
                            color: Theme.faint
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                        }

                        Item { // the control for its type
                            id: settingControl

                            readonly property Item control: controlLoader.item as Item

                            anchors.right: parent.right
                            y: settingRow.wide ? settingRow.titleHeight // middle of a line a title made taller
                                               : Math.round((settingRow.lineHeight - Math.max(36, implicitHeight)) / 2)
                            implicitWidth: control ? control.implicitWidth : 0
                            implicitHeight: control ? control.implicitHeight : 0
                            width: settingRow.wide ? settingRow.width : implicitWidth
                            height: implicitHeight

                            Loader {
                                id: controlLoader
                                width: settingRow.wide ? settingControl.width : undefined
                                sourceComponent: settingRow.wide ? linesControl
                                               : settingRow.kind === "bool" ? boolControl
                                               : settingRow.kind === "choice" ? choiceControl
                                               : settingRow.kind === "folder" || settingRow.kind === "file" ? pathControl
                                               : settingRow.kind === "hotkey" ? hotkeyControl
                                               : settingRow.kind === "number" && settingRow.modelData.slider === true ? rangeControl
                                               : textControl
                            }

                            Component {
                                id: boolControl
                                ToggleSwitch {
                                    dpr: card.dpr
                                    checked: settingRow.modelData.value === true
                                    onToggled: (on) => card.plugins.setSettingValue(card.pluginId, settingRow.modelData.key, on)
                                }
                            }
                            Component {
                                id: rangeControl
                                SettingSlider { // a number with both ends (GitHub #359): slid, or typed into the box beside it
                                    objectName: "pluginSlider-" + card.pluginId + "/" + (settingRow.modelData.key ?? "")
                                    implicitHeight: 32
                                    dpr: card.dpr
                                    editable: true
                                    boxWidth: settingsColumn.valueWidth
                                    unitWidth: settingsColumn.unitWidth
                                    rail: Theme.controlBorder // Theme.track is the page's: on a card it is all but gone
                                    label: settingRow.modelData.title ?? ""
                                    from: settingRow.modelData.min ?? 0
                                    to: settingRow.modelData.max ?? 1
                                    stepSize: settingRow.modelData.step ?? 1
                                    decimals: settingRow.modelData.decimals ?? 0
                                    unit: settingRow.modelData.unit ?? ""
                                    value: Number(settingRow.modelData.value ?? 0)
                                    property double lastPreviewMs: 0
                                    onPreviewed: (value) => {
                                        const now = Date.now()
                                        if (now - lastPreviewMs >= 20) {
                                            lastPreviewMs = now
                                            card.plugins.previewSettingValue(card.pluginId, settingRow.modelData.key, value)
                                        }
                                    }
                                    onCommitted: (value) => card.plugins.setSettingValue(card.pluginId, settingRow.modelData.key, value)
                                }
                            }
                            Component {
                                id: textControl
                                Row { // text, number (its unit after it), password (masked, kept by the Credential Manager)
                                    spacing: 6

                                    InputBox {
                                        objectName: "pluginSetting-" + card.pluginId + "/" + (settingRow.modelData.key ?? "")
                                        dpr: card.dpr
                                        width: 220
                                        implicitHeight: 32
                                        text: settingRow.kind === "password" ? "" : String(settingRow.modelData.value ?? "")
                                        placeholder: settingRow.kind === "password" ? (settingRow.modelData.set ? qsTr("已保存，输入可替换") : qsTr("未设置")) : ""
                                        echoMode: settingRow.kind === "password" ? TextInput.Password : TextInput.Normal
                                        validator: settingRow.kind === "number" ? numberValidator : null
                                        function finish() {
                                            if (settingRow.kind === "password") {
                                                if (text.length > 0) {
                                                    card.plugins.setSettingValue(card.pluginId, settingRow.modelData.key, text)
                                                    clear()
                                                }
                                                return
                                            }
                                            const number = settingRow.kind === "number"
                                            const typed = number ? text.replace(/[,\s]/g, "") : text // "1,234" as 1234
                                            if (typed !== String(settingRow.modelData.value ?? "")
                                                    && (!number || (typed.length > 0 && isFinite(Number(typed)))))
                                                card.plugins.setSettingValue(card.pluginId, settingRow.modelData.key, typed)
                                            // What is kept: a number fitted to its range may be the one it had;
                                            // a number box left empty shows its value again.
                                            text = Qt.binding(() => String(settingRow.modelData.value ?? ""))
                                        }
                                        onEditingFinished: finish()
                                        // The validator lets Enter, and leaving, say so only for a number.
                                        onInputFocusedChanged: if (!inputFocused && settingRow.kind === "number") finish()

                                        DoubleValidator { id: numberValidator; notation: DoubleValidator.StandardNotation }
                                    }
                                    Text { // a number's unit, in the card's column of them
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: settingsColumn.unitWidth
                                        visible: settingRow.kind === "number" && width > 0
                                        text: settingRow.modelData.unit ?? ""
                                        textFormat: Text.PlainText
                                        color: Theme.subtext
                                        font.pixelSize: Theme.fontBody
                                    }
                                }
                            }
                            Component {
                                id: choiceControl
                                // Side by side while they fit beside the title; else
                                // one button with the chosen one's short name (what
                                // comes before its "（…）") and a menu of them all.
                                Item {
                                    id: choice

                                    readonly property var labels: settingRow.modelData.options ?? []
                                    readonly property int index: settingRow.modelData.optionIndex ?? 0
                                    readonly property real available: settingRow.width - settingTitle.implicitWidth - 24
                                    readonly property real actionSpace: choiceAction.visible ? choiceAction.implicitWidth + 8 : 0
                                    readonly property bool fits: tabs.implicitWidth + actionSpace <= available
                                    readonly property bool stacked: choiceAction.visible && !fits
                                        && menuButton.implicitWidth + actionSpace > available
                                    readonly property real selectorWidth: fits ? tabs.implicitWidth : menuButton.implicitWidth

                                    function choose(index) {
                                        card.plugins.setSettingValue(card.pluginId, settingRow.modelData.key,
                                                                     settingRow.modelData.optionValues[index])
                                    }
                                    function shortName(label) {
                                        return String(label ?? "").split("（")[0].split(" (")[0].trim()
                                    }

                                    implicitWidth: stacked ? Math.max(selectorWidth, choiceAction.implicitWidth) : selectorWidth + actionSpace
                                    implicitHeight: (fits ? tabs.implicitHeight : menuButton.implicitHeight)
                                        + (stacked ? 4 + choiceAction.implicitHeight : 0)

                                    ScopeTabs {
                                        id: tabs
                                        visible: choice.fits
                                        labels: choice.labels
                                        current: choice.index
                                        onActivated: (index) => choice.choose(index)
                                    }
                                    FlatButton {
                                        dpr: card.dpr
                                        id: menuButton
                                        x: choice.stacked ? choice.width - width : 0
                                        objectName: "pluginChoice-" + card.pluginId + "/" + (settingRow.modelData.key ?? "")
                                        visible: !choice.fits
                                        implicitHeight: 32
                                        text: choice.shortName(choice.labels[choice.index])
                                        trailingGlyph: String.fromCharCode(0xE70D) // ChevronDown
                                        onClicked: choiceMenu.open = !choiceMenu.open

                                        DropMenu {
                                            id: choiceMenu
                                            anchor: menuButton
                                            entries: choice.labels.map((label, i) => ({
                                                text: label,
                                                glyph: i === choice.index ? String.fromCharCode(0xE73E) : "" // CheckMark
                                            }))
                                            onActivated: (index) => choice.choose(index)
                                        }
                                    }
                                    FlatButton {
                                        id: choiceAction
                                        objectName: "pluginChoiceAction-" + card.pluginId + "/" + (settingRow.modelData.key ?? "")
                                        anchors.right: parent.right
                                        y: choice.stacked ? menuButton.height + 4 : 0
                                        visible: text.length > 0
                                        dpr: card.dpr
                                        implicitHeight: 32
                                        highlighted: true
                                        text: settingRow.modelData.actionTitle ?? ""
                                        Accessible.role: Accessible.Button
                                        Accessible.name: text
                                        Accessible.onPressAction: clicked()
                                        onClicked: card.plugins.statusAction(card.pluginId, settingRow.modelData.actionId)
                                    }
                                }
                            }
                            Component {
                                id: linesControl
                                SettingTextArea {
                                    objectName: "pluginSetting-" + card.pluginId + "/" + (settingRow.modelData.key ?? "")
                                    dpr: card.dpr
                                    value: String(settingRow.modelData.value ?? "")
                                    label: settingRow.modelData.title ?? ""
                                    onCommitted: (text) => card.plugins.setSettingValue(card.pluginId, settingRow.modelData.key, text)
                                }
                            }
                            Component {
                                id: pathControl
                                Row {
                                    spacing: 8

                                    Text {
                                        id: pathText
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: Math.min(implicitWidth, 260)
                                        text: String(settingRow.modelData.value ?? "").length > 0 ? String(settingRow.modelData.value) : qsTr("未设置")
                                        textFormat: Text.PlainText
                                        color: String(settingRow.modelData.value ?? "").length > 0 ? Theme.text : Theme.faint
                                        font.pixelSize: Theme.fontCaption
                                        elide: Text.ElideMiddle

                                        HoverHandler { id: pathHover }
                                        HoverTip { // the whole path, when the middle is left out
                                            target: pathHover.hovered && pathText.truncated ? pathText : null
                                            dpr: card.dpr
                                            kind: "path"
                                            maxWidth: 420
                                            text: pathText.text
                                        }
                                    }
                                    FlatButton {
                                        dpr: card.dpr
                                        implicitHeight: 32
                                        text: qsTr("选择")
                                        onClicked: settingRow.kind === "folder" ? card.plugins.pickFolderSetting(card.pluginId, settingRow.modelData.key)
                                                                                : card.plugins.pickFileSetting(card.pluginId, settingRow.modelData.key)
                                    }
                                }
                            }
                            Component {
                                id: hotkeyControl
                                HotkeyRecorder {
                                    objectName: "pluginSettingHotkey-" + card.pluginId + "/" + (settingRow.modelData.key ?? "")
                                    implicitHeight: 32
                                    hotkey: String(settingRow.modelData.value ?? "")
                                    onRecordingChanged: card.plugins.recordingHotkey = recording
                                    onRecorded: (hotkey) => card.plugins.setSettingValue(card.pluginId, settingRow.modelData.key, hotkey)
                                }
                            }
                        }
                    }
                }
            }

            Item { // room under the last line, inside the clip
                width: 1
                height: 2
            }
        }
    }

    // The "…" menu, under its button (on top of the whole window: DropMenu).
    DropMenu {
        id: menu
        anchor: menuButton
        menuWidth: 180
        entries: [
            { text: qsTr("说明"), glyph: "", act: () => card.plugins.openReadme(card.pluginId), shown: card.hasReadme, danger: false }, // Document
            { text: qsTr("主页"), glyph: "", act: () => card.plugins.openHomepage(card.pluginId), shown: card.homepage.length > 0, danger: false }, // Link
            { text: qsTr("获取授权"), glyph: "ph:shopping-bag", act: () => card.plugins.openPurchaseUrl(card.pluginId), shown: card.purchaseUrl.length > 0, danger: false },
            { text: qsTr("赞赏作者"), glyph: "ph:heart", act: () => card.plugins.openSponsorUrl(card.pluginId), shown: card.sponsorUrl.length > 0, danger: false },
            { text: qsTr("向作者反馈问题"), glyph: "", act: () => card.plugins.reportProblem(card.pluginId), shown: card.feedback.length > 0, danger: false }, // Message
            { text: qsTr("打开文件夹"), glyph: "", act: () => card.plugins.openFolder(card.pluginId), shown: true, danger: false }, // FolderOpen
            { text: qsTr("重新加载"), glyph: "", act: () => card.plugins.reload(card.pluginId), shown: true, danger: false }, // Refresh
            { text: qsTr("查看日志"), glyph: "", act: () => card.plugins.openLog(), shown: true, danger: false }, // Log
            { text: qsTr("卸载"), glyph: "", act: () => card.plugins.uninstall(card.pluginId), shown: !card.bundled, danger: true }, // Delete
            { text: qsTr("随包提供，暂不支持单独卸载"), glyph: "", act: () => {}, shown: card.bundled, danger: false, enabled: false } // Delete
        ].filter(e => e.shown)
        onActivated: (index) => menu.entries[index].act()
    }
}
