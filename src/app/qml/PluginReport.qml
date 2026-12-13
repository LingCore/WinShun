import QtQuick
import WinShun

// What a running plugin says of its own long work (winshun/status, GitHub
// #458): a line with the tone's dot, a bar under it when it says how far
// along, and its buttons at the right (暂停, 继续) where there is room for
// them (PluginCard; a PluginTile shows the line and the bar).
Item {
    id: report

    property string text
    property string tone // ok | busy | idle | warn | error
    property real progress: -1 // 0…1; below 0: no bar
    property var actions: [] // [{id, title}]
    property bool buttons: true
    property int maximumLineCount: 3
    property real dpr: Screen.devicePixelRatio
    // The plugin's page, opened (PluginCard's unfolded card): the words of a
    // warning the line cuts short are all there in a dialog of the window's own.
    property bool detailsEnabled: false
    property bool detailsOpen: false
    property Item detailsReturnFocus: null // where the keyboard was, for after the dialog

    readonly property bool detailsWarning: detailsEnabled && tone === "warn" && text.length > 0
    readonly property bool hasBar: progress >= 0
    readonly property color toneColor: tone === "ok" ? Theme.success
                                     : tone === "busy" ? Theme.accent
                                     : tone === "warn" ? Theme.caution
                                     : tone === "error" ? Theme.danger
                                     : Theme.faint

    signal actionRequested(string action)

    visible: text.length > 0
    implicitHeight: Theme.snapUp(line.height + (hasBar ? bar.height + 6 : 0), dpr)
    Accessible.role: hasBar ? Accessible.ProgressBar : Accessible.StaticText
    Accessible.name: text

    Item {
        id: line
        width: parent.width
        height: Theme.snapUp(Math.max(keys.visible ? keys.height : 16, label.implicitHeight), report.dpr)

        Rectangle {
            id: dot
            y: Math.round(label.y + label.fontInfo.pixelSize * 0.62 - height / 2)
            width: 8
            height: 8
            radius: Theme.pillRadius(width)
            color: report.toneColor

            SequentialAnimation on opacity { // at work
                running: report.tone === "busy" && report.visible && SystemTheme.animations && (report.Window.window?.visible ?? false)
                loops: Animation.Infinite
                alwaysRunToEnd: true
                NumberAnimation { to: 0.3; duration: 600; easing.type: Easing.InOutSine }
                NumberAnimation { to: 1; duration: 600; easing.type: Easing.InOutSine }
            }
        }
        Text {
            id: label
            anchors.left: dot.right
            anchors.leftMargin: 8
            anchors.right: keys.visible ? keys.left : parent.right
            anchors.rightMargin: keys.visible ? 10 : 0
            y: lineCount > 1 ? 0 : Theme.snap((line.height - implicitHeight) / 2, report.dpr)
            text: report.text
            textFormat: Text.PlainText
            color: report.tone === "error" ? Theme.danger : report.tone === "warn" ? Theme.caution : Theme.subtext
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
            maximumLineCount: report.maximumLineCount
            elide: Text.ElideRight
            lineHeight: 1.15
        }
        Row {
            id: keys
            visible: report.buttons && report.actions.length > 0
            anchors.right: parent.right
            spacing: 6

            Repeater {
                model: report.buttons ? report.actions : []

                delegate: FlatButton {
                    required property var modelData

                    objectName: "pluginReportAction_" + modelData.id
                    dpr: report.dpr
                    implicitHeight: 26
                    fontSize: Theme.fontCaption
                    text: modelData.title
                    onClicked: report.actionRequested(modelData.id)
                }
            }
        }
        MouseArea { // the dot and the words of a warning; its buttons keep their clicks
            objectName: "pluginReportWarning"
            visible: report.detailsWarning
            anchors.left: parent.left
            anchors.top: parent.top
            height: parent.height
            width: keys.visible ? keys.x : parent.width
            onClicked: report.detailsOpen = true
        }
    }

    Rectangle {
        id: bar
        objectName: "pluginReportBar"
        visible: report.hasBar
        y: line.height + 6
        width: parent.width
        height: 4
        radius: Theme.progressRadius
        color: Theme.track

        Rectangle {
            width: Theme.snap(parent.width * Math.max(0, Math.min(1, report.progress)), report.dpr)
            height: parent.height
            radius: Theme.progressRadius
            color: report.tone === "idle" ? Theme.faint : Theme.accent

            Behavior on width {
                enabled: SystemTheme.animations
                NumberAnimation { duration: 150 }
            }
        }
    }

    // The whole of a warning the line above cut short (its words are all the
    // plugin said; the card only has three lines for them), in the window's own
    // style: a plate over the page's dimmer, as PluginNotesDialog has it. The
    // page is the host's to open (detailsEnabled); this only shows the words,
    // and the warning stays as it is behind it.
    Item {
        id: detailsLayer
        parent: report.Window.window ? report.Window.window.contentItem : report
        anchors.fill: parent
        visible: report.detailsOpen
        z: 900 // over the page; the window's tips (1000) stay over it

        Rectangle {
            anchors.fill: parent
            color: Theme.tok("scrim", Qt.rgba(0, 0, 0, Theme.dark ? 0.5 : 0.3))

            MouseArea {
                anchors.fill: parent
                acceptedButtons: Qt.AllButtons
                hoverEnabled: true
                onWheel: (wheel) => wheel.accepted = true
                onClicked: report.detailsOpen = false
            }
        }

        FocusScope {
            id: detailsCard
            anchors.centerIn: parent
            width: Math.min(520, parent.width - 48)
            height: Math.min(parent.height - 32, 24 + detailsHead.height + 12
                             + Math.max(64, Math.min(detailsText.contentHeight + 24, 360)) + 24)
            focus: report.detailsOpen
            Keys.onEscapePressed: report.detailsOpen = false

            Hook { // the style's floating box (Theme.menuFrame)
                anchors.fill: parent
                part: Theme.menuFrame
                dpr: report.dpr
            }

            MouseArea { anchors.fill: parent } // a click on the card does not close it

            Item {
                id: detailsHead
                x: 24
                y: 24
                width: parent.width - 48
                height: Math.max(detailsTitle.height, detailsClose.height)

                Text {
                    id: detailsTitle
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("详细信息")
                    textFormat: Text.PlainText
                    color: Theme.text
                    font.pixelSize: Theme.fontTitle
                    font.weight: Theme.fontStrong
                }
                FlatButton {
                    id: detailsClose
                    objectName: "pluginReportDetailsClose"
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    dpr: report.dpr
                    role: "dialog"
                    text: qsTr("关闭")
                    onClicked: report.detailsOpen = false
                }
            }

            Rectangle { // the words on a plate of their own, scrolled when they do not fit
                id: detailsPlate
                x: 24
                y: detailsHead.y + detailsHead.height + 12
                width: parent.width - 48
                height: Math.max(64, parent.height - y - 24)
                radius: Theme.cardRadius
                color: Theme.hover
                border.width: 1
                border.color: Theme.cardBorder

                Flickable {
                    id: detailsFlick
                    anchors.fill: parent
                    anchors.margins: 12
                    contentWidth: width
                    contentHeight: detailsText.contentHeight
                    clip: contentHeight > height
                    boundsBehavior: Flickable.StopAtBounds
                    flickableDirection: Flickable.VerticalFlick

                    ListWheelScroll { view: detailsFlick; animate: SystemTheme.animations }

                    TextEdit {
                        id: detailsText
                        width: detailsFlick.width
                        text: report.text
                        textFormat: TextEdit.PlainText
                        readOnly: true
                        selectByMouse: true
                        persistentSelection: true
                        wrapMode: TextEdit.Wrap
                        color: Theme.text
                        selectionColor: Theme.textSelection
                        selectedTextColor: Theme.text
                        font.pixelSize: Theme.fontCaption
                    }
                }

                ListScrollBar {
                    visible: detailsFlick.contentHeight > detailsFlick.height
                    flickable: detailsFlick
                    anchors.right: parent.right
                    anchors.rightMargin: 2
                    y: detailsFlick.y
                    height: detailsFlick.height
                    dpr: report.dpr
                }
            }
        }
    }

    onDetailsOpenChanged: {
        if (detailsOpen) {
            detailsReturnFocus = report.Window.window ? report.Window.window.activeFocusItem : null
            detailsCard.forceActiveFocus()
        } else {
            const back = detailsReturnFocus
            detailsReturnFocus = null
            if (back)
                back.forceActiveFocus()
        }
    }
    onTextChanged: if (detailsOpen && text.length === 0) detailsOpen = false
}
