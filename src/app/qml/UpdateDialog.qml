pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// "Software update", a Windows 11 style dialog over the settings window:
// checking, up to date, failed, or a new version with what changed in it.
// "Download and install" downloads, checks and installs it (see Updater),
// with the download's progress and a way to cancel it.
Item {
    id: dialog

    required property Updater updater
    property string icon // the program's icon (image://fileicon/...)
    property bool open: false
    readonly property real dpr: Screen.devicePixelRatio

    property bool copied: false // the Scoop command was copied

    // A link in the dialog's words: accent coloured, underlined under the pointer.
    component LinkText: Text {
        id: link
        signal clicked()

        color: Theme.accent
        font.pixelSize: Theme.fontCaption
        font.underline: area.containsMouse
        Accessible.role: Accessible.Link
        Accessible.name: text
        Accessible.onPressAction: link.clicked()

        MouseArea {
            id: area
            anchors.fill: parent
            anchors.margins: -4
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: link.clicked()
        }
    }

    function show() {
        copied = false
        open = true
        dialog.updater.noteShown()
        if (bodyLoader.item)
            bodyLoader.item.focusCard()
    }
    function close() { open = false }

    visible: opacity > 0
    opacity: open ? 1 : 0
    Behavior on opacity { NumberAnimation { duration: 150; easing.type: Easing.OutCubic } }

    Loader {
        id: bodyLoader
        anchors.fill: parent
        active: dialog.open || dialog.opacity > 0
        sourceComponent: Component { Item {
            function focusCard() { card.forceActiveFocus() }

            Rectangle { // dims the window; clicks stay out of it
        anchors.fill: parent
        color: Theme.tok("scrim", Qt.rgba(0, 0, 0, Theme.dark ? 0.5 : 0.3))

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            hoverEnabled: true
            onWheel: (wheel) => wheel.accepted = true
        }
    }

    Item {
        id: card
        objectName: "updateCard"

        readonly property bool newer: dialog.updater.available
        readonly property string stage: dialog.updater.installStage // "" when nothing is under way
        readonly property bool cancellable: stage === "downloading"
        readonly property bool skippablePlugins: stage === "plugins"
        readonly property bool pluginDownloading: newer && stage === "plugins"
            && dialog.updater.pluginCount > 0 && dialog.updater.packageMB > 0
        readonly property bool failed: newer && stage === "" && dialog.updater.installProblem.length > 0

        anchors.centerIn: parent
        width: Math.min(520, parent.width - 48)
        height: content.implicitHeight + 48
        scale: dialog.open ? 1 : 0.96
        Behavior on scale { NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }

        Keys.onEscapePressed: dialog.close()
        Keys.onReturnPressed: primary.clicked()
        Keys.onEnterPressed: primary.clicked()

        Hook { // the style's floating box (Theme.menuFrame)
            anchors.fill: parent
            part: Theme.menuFrame
            dpr: dialog.dpr
        }

        MouseArea { anchors.fill: parent } // a click on the card does not reach the dimmer

        Column {
            id: content
            x: 24
            y: 24
            width: parent.width - 48
            spacing: 16

            Row {
                width: parent.width
                spacing: 16

                Image {
                    id: appIcon

                    // Whole device pixels, unsmoothed: sharp (see TitleBar).
                    readonly property real dpr: Screen.devicePixelRatio
                    readonly property int pixels: Math.round(48 * dpr)

                    anchors.verticalCenter: parent.verticalCenter
                    width: pixels / dpr
                    height: pixels / dpr
                    source: dialog.icon
                    sourceSize.width: pixels / dpr
                    sourceSize.height: pixels / dpr
                    smooth: false
                }

                Column {
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width - appIcon.width - parent.spacing - (busy.visible ? busy.width + parent.spacing : 0)
                    spacing: 4

                    Text {
                        width: parent.width
                        text: dialog.updater.checking ? qsTr("正在检查更新…")
                            : card.newer && dialog.updater.urgent ? qsTr("Win顺 %1 是重要更新").arg(dialog.updater.availableVersion)
                            : card.newer ? qsTr("Win顺 %1 可以更新了").arg(dialog.updater.availableVersion)
                            : dialog.updater.problem.length > 0 ? qsTr("检查更新失败")
                            : qsTr("已经是最新版本")
                        color: Theme.text
                        font.pixelSize: Theme.fontTitle
                        font.weight: Theme.fontStrong
                        wrapMode: Text.Wrap
                    }
                    Text {
                        objectName: "updateText"
                        width: parent.width
                        visible: text.length > 0
                        text: dialog.updater.checking ? ""
                            : card.newer && card.stage === "downloading" ? qsTr("正在下载… %1 / %2 MB")
                                .arg(dialog.updater.downloadedMB.toFixed(1)).arg(dialog.updater.packageMB.toFixed(1))
                            : card.newer && card.stage === "verifying" ? qsTr("正在校验安装包…")
                            : card.newer && card.pluginDownloading ? qsTr("正在下载插件（%1 / %2）… %3 / %4 MB")
                                .arg(dialog.updater.pluginIndex).arg(dialog.updater.pluginCount)
                                .arg(dialog.updater.downloadedMB.toFixed(1)).arg(dialog.updater.packageMB.toFixed(1))
                            : card.newer && card.stage === "plugins" && dialog.updater.pluginCount > 0
                                ? qsTr("正在下载插件的新版本（%1 / %2），好了就安装，插件和 Win顺 一起换上…")
                                    .arg(dialog.updater.pluginIndex).arg(dialog.updater.pluginCount)
                            : card.newer && card.stage === "plugins" ? qsTr("正在检查插件更新，好了就安装，插件和 Win顺 一起换上…")
                            : card.newer && card.stage === "installing" ? (dialog.updater.scoop
                                ? qsTr("Win顺 马上关闭，Scoop 在新打开的窗口里更新，完成后自动重新打开。")
                                : dialog.updater.portable
                                ? qsTr("Win顺 马上关闭并替换程序文件，完成后自动重新打开。")
                                : qsTr("正在安装：Win顺 会先关闭，装好后自动重新打开。为所有用户安装的，系统会先确认管理员权限。"))
                            : card.newer && dialog.updater.installProblem.length > 0 ? dialog.updater.installProblem
                            : card.newer ? (dialog.updater.scoop
                                ? (dialog.updater.scoopRuns
                                    ? qsTr("你现在用的是 %1，是用 Scoop 装的。会打开一个窗口运行 scoop update，完成后自动重新打开，设置和索引原样保留。").arg(dialog.updater.currentVersion)
                                    : qsTr("你现在用的是 %1，是用 Scoop 装的。请在 PowerShell 里运行下面的命令（全局安装要用管理员身份）：").arg(dialog.updater.currentVersion))
                                : dialog.updater.portable
                                ? qsTr("你现在用的是 %1。下载并校验后自动替换程序文件并重新打开，data 文件夹里的设置和索引原样保留。").arg(dialog.updater.currentVersion)
                                : qsTr("你现在用的是 %1。下载并校验后自动安装并重新打开，设置和索引都会保留。").arg(dialog.updater.currentVersion))
                            : dialog.updater.problem.length > 0 ? dialog.updater.problem
                            : qsTr("Win顺 %1 是目前最新的版本。").arg(dialog.updater.currentVersion)
                        color: (card.newer ? card.stage === "" && dialog.updater.installProblem.length > 0
                                           : dialog.updater.problem.length > 0) ? Theme.danger : Theme.subtext
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                        lineHeight: 1.15
                    }
                }

                Item { // three dots pulsing while checking or waiting without a progress bar
                    id: busy
                    objectName: "updateBusy"
                    visible: dialog.updater.checking
                        || (card.newer && card.stage !== "" && card.stage !== "downloading" && !card.pluginDownloading)
                    anchors.verticalCenter: parent.verticalCenter
                    width: 30
                    height: 8

                    Repeater {
                        model: 3
                        delegate: Rectangle {
                            id: dot
                            required property int index
                            x: index * 11
                            width: 6
                            height: 6
                            radius: Theme.pillRadius(width)
                            color: Theme.accent

                            SequentialAnimation on opacity {
                                running: busy.visible && dialog.open
                                loops: Animation.Infinite
                                PauseAnimation { duration: dot.index * 160 }
                                NumberAnimation { from: 0.25; to: 1; duration: 320 }
                                NumberAnimation { from: 1; to: 0.25; duration: 320 }
                                PauseAnimation { duration: (2 - dot.index) * 160 }
                            }
                        }
                    }
                }
            }

            Rectangle { // the command to run by hand (Scoop, global or without scoop found)
                visible: card.newer && dialog.updater.scoop && !dialog.updater.scoopRuns && card.stage === ""
                width: parent.width
                height: command.implicitHeight + 16
                radius: Theme.cardRadius
                color: Theme.hover
                border.width: 1
                border.color: Theme.cardBorder

                Text {
                    id: command
                    anchors.fill: parent
                    anchors.margins: 8
                    verticalAlignment: Text.AlignVCenter
                    text: dialog.updater.scoopCommand
                    color: Theme.text
                    font.family: "Consolas"
                    font.pixelSize: Theme.fontCaption
                    wrapMode: Text.WrapAnywhere
                }
            }

            Rectangle { // how much is downloaded
                objectName: "updateProgress"
                visible: card.newer && (card.stage === "downloading" || card.pluginDownloading)
                width: parent.width
                height: 4
                radius: Theme.progressRadius
                color: Theme.track

                Rectangle {
                    width: parent.width * dialog.updater.installProgress
                    height: parent.height
                    radius: Theme.progressRadius
                    color: Theme.accent

                    Behavior on width { NumberAnimation { duration: 150 } }
                }
            }

            Rectangle { // what is new
                id: notesBox
                visible: card.newer && (dialog.updater.summary.length > 0 || dialog.updater.highlights.length > 0)
                width: parent.width
                height: Math.min(notes.implicitHeight + 24, 240)
                radius: Theme.cardRadius
                color: Theme.hover
                border.width: 1
                border.color: Theme.cardBorder
                clip: true

                Flickable {
                    id: notesFlick
                    anchors.fill: parent
                    anchors.margins: 12
                    contentWidth: width
                    contentHeight: notes.implicitHeight
                    boundsBehavior: Flickable.StopAtBounds

                    Column {
                        id: notes
                        width: notesFlick.width
                        spacing: 10
                        // On whole device pixels wherever it has scrolled to,
                        // a fiftieth of one lower (see SettingsWindow).
                        transform: Translate {
                            y: {
                                const dpr = Screen.devicePixelRatio
                                const deviceY = (dialog.y + card.y + content.y + notesBox.y + notesFlick.y
                                                 + notesFlick.contentItem.y + notes.y) * dpr
                                return (Math.round(deviceY) - deviceY + 0.02) / dpr
                            }
                        }

                        Text {
                            width: parent.width
                            visible: text.length > 0
                            text: dialog.updater.summary
                            textFormat: Text.MarkdownText // **bold**, `code`, links
                            color: Theme.text
                            font.pixelSize: Theme.fontCaption
                            wrapMode: Text.Wrap
                            onLinkActivated: (link) => dialog.updater.openDownloadPage()
                        }
                        Repeater {
                            model: dialog.updater.highlights
                            delegate: Row {
                                id: item
                                required property var modelData
                                width: notes.width
                                spacing: 8

                                Text {
                                    width: 22
                                    text: item.modelData.symbol.length > 0 ? item.modelData.symbol : "•"
                                    color: Theme.text
                                    font.pixelSize: Theme.fontCaption
                                    horizontalAlignment: Text.AlignHCenter
                                }
                                Text {
                                    width: parent.width - 30
                                    text: item.modelData.text
                                    textFormat: Text.MarkdownText
                                    color: Theme.text
                                    font.pixelSize: Theme.fontCaption
                                    wrapMode: Text.Wrap
                                    lineHeight: 1.1
                                }
                            }
                        }
                    }
                }
            }

            Row {
                visible: card.newer
                spacing: 20

                LinkText { // the full notes, on lcstp.com
                    text: qsTr("查看完整说明")
                    onClicked: dialog.updater.openDownloadPage()
                }
                LinkText { // updating here failed: the package by hand
                    objectName: "updateManual"
                    visible: card.failed && !dialog.updater.scoop
                    text: qsTr("打开下载页")
                    onClicked: {
                        dialog.updater.openDownloads()
                        dialog.close()
                    }
                }
            }

            Item {
                width: parent.width
                height: primary.implicitHeight

                FlatButton { // not reminded of this version again; still shown when asked
                    objectName: "updateSkip"
                    dpr: dialog.dpr
                    visible: card.newer && !dialog.updater.skipped && card.stage === ""
                    anchors.left: parent.left
                    role: "dialog"
                    flat: true
                    text: qsTr("跳过这个版本")
                    onClicked: {
                        dialog.updater.skip()
                        dialog.close()
                    }
                }

                Row {
                    anchors.right: parent.right
                    spacing: 8

                    FlatButton {
                        objectName: "updateLater"
                        dpr: dialog.dpr
                        role: "dialog"
                        visible: !dialog.updater.checking && (card.stage === "" || card.cancellable || card.skippablePlugins)
                                 && (card.newer || dialog.updater.problem.length > 0)
                        text: card.cancellable ? qsTr("取消")
                            : card.skippablePlugins ? qsTr("先安装 Win顺")
                            : card.newer ? qsTr("以后再说") : qsTr("打开下载页")
                        onClicked: {
                            if (card.cancellable) {
                                dialog.updater.cancelInstall()
                                return
                            }
                            if (card.skippablePlugins) {
                                dialog.updater.skipPluginsWait()
                                return
                            }
                            if (!card.newer)
                                dialog.updater.openDownloadPage()
                            dialog.close()
                        }
                    }
                    FlatButton {
                        dpr: dialog.dpr
                        id: primary
                        objectName: "updatePrimary"
                        role: "dialog"
                        highlighted: true
                        enabled: !card.newer || card.stage === ""
                        glyph: card.newer && card.stage === "" && !(dialog.updater.scoop && !dialog.updater.scoopRuns) ? "" : "" // Download
                        text: card.newer ? (card.stage === "downloading" ? qsTr("正在下载…")
                                : card.stage === "verifying" ? qsTr("正在校验…")
                                : card.stage === "plugins" ? qsTr("等待插件…")
                                : card.stage === "installing" ? qsTr("正在安装…")
                                : dialog.updater.scoop
                                ? (dialog.updater.scoopRuns ? qsTr("用 Scoop 更新") : dialog.copied ? qsTr("已复制") : qsTr("复制命令"))
                                : card.failed ? qsTr("重试")
                                : dialog.updater.portable ? qsTr("下载并更新") : qsTr("下载并安装"))
                            : dialog.updater.checking ? qsTr("关闭")
                            : dialog.updater.problem.length > 0 ? qsTr("重试")
                            : qsTr("好")
                        onClicked: {
                            if (card.newer) {
                                if (card.stage !== "") {
                                    // under way
                                } else if (dialog.updater.scoop && !dialog.updater.scoopRuns) {
                                    dialog.updater.copyScoopCommand()
                                    dialog.copied = true
                                } else {
                                    dialog.updater.install()
                                }
                            } else if (!dialog.updater.checking && dialog.updater.problem.length > 0) {
                                dialog.updater.check(true)
                            } else {
                                dialog.close()
                            }
                        }
                    }
                }
            }
        }
        }
        }
        }
    }
}
