pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// Asked when the × beside the settings' 捐赠 button is clicked, before the
// button moves to the 拾穗计划 page (GitHub #402), over the window as
// UpdateDialog is and on the site's card as DonateDialog (DonateCard): a
// word from the author beside the avatar, the website to drop by, and two
// buttons. 捐赠 (the button itself, as in the title bar) opens the ways to
// donate (DonateDialog) and leaves the question up, thanking, for when the
// user comes back (refocus, once DonateDialog over it closes); 确认 (or
// Enter) moves the button. Esc or a click beside the card leave it where it
// is. The card is made when first asked: nothing of it is paid for at startup.
Item {
    id: dialog
    objectName: "donateMove"

    property bool open: false
    property bool thanked: false // 捐赠 was clicked while it was up
    readonly property real dpr: Screen.devicePixelRatio

    signal donate()
    signal donateNear() // the pointer on its 捐赠: the ways to donate are about to be asked for
    signal visitSite()
    signal confirmed()
    signal making() // the card's making has begun: to be hurried (SettingsEditor.hurryIncubation)

    // The card, made in the background as DonateDialog's is: begun when the
    // pointer comes to the × (prepare), put away with the window (release).
    function prepare() {
        if (loader.wanted)
            return
        loader.wanted = true
        making()
    }
    function release() {
        if (!open)
            loader.wanted = false
    }
    function ask() {
        prepare()
        thanked = false
        open = true
        forceActiveFocus()
    }
    function close() { open = false }
    function refocus() { forceActiveFocus() }
    function confirm() {
        close()
        confirmed()
    }

    visible: opacity > 0
    opacity: open ? 1 : 0
    Behavior on opacity { NumberAnimation { duration: 150; easing.type: Easing.OutCubic } }

    Keys.onEscapePressed: close()
    Keys.onReturnPressed: confirm()
    Keys.onEnterPressed: confirm()

    Rectangle { // dims the window; a click there leaves the button where it is
        anchors.fill: parent
        color: Theme.tok("scrim", Qt.rgba(0, 0, 0, Theme.dark ? 0.5 : 0.3))

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            hoverEnabled: true
            onWheel: (wheel) => wheel.accepted = true
            onClicked: dialog.close()
        }
    }

    Loader {
        id: loader

        property bool wanted: false

        // On whole device pixels: the card's cells are.
        x: Theme.snap((dialog.width - width) / 2, dialog.dpr)
        y: Theme.snap((dialog.height - height) / 2, dialog.dpr)
        active: wanted
        asynchronous: true
        sourceComponent: card
        transform: Translate {
            y: dialog.open && loader.status === Loader.Ready ? 0 : 10
            Behavior on y { NumberAnimation { duration: 200; easing.type: Easing.OutCubic } }
        }
    }

    Component {
        id: card

        DonateCard {
            id: face
            objectName: "donateMoveCard"

            dpr: dialog.dpr
            lively: dialog.open
            width: Theme.snap(Math.min(460, dialog.width - 56), dialog.dpr)
            height: Theme.snapUp(content.y + content.implicitHeight + 30, dialog.dpr)

            Column {
                id: content
                x: 28
                y: 34
                width: parent.width - 56
                spacing: 18

                Row {
                    width: parent.width
                    spacing: 16

                    Item { // the author's avatar, still; its picture's ring and shadow reach past this box
                        id: portrait
                        width: 48
                        height: 48

                        // Loaded at the whole device pixels it covers and sampled
                        // unsmoothed, a hair off the half pixel (see AuthorAvatar).
                        Image {
                            readonly property int pixels: Math.round(portrait.width * 96 / 56 * dialog.dpr)

                            anchors.centerIn: parent
                            anchors.horizontalCenterOffset: 1 / 64
                            anchors.verticalCenterOffset: 1 / 64
                            width: pixels / dialog.dpr
                            height: width
                            source: "qrc:/qt/qml/WinShun/gleaning/avatar.png"
                            sourceSize.width: pixels
                            sourceSize.height: pixels
                            smooth: false
                        }
                    }

                    Column {
                        width: parent.width - portrait.width - parent.spacing
                        spacing: 6

                        Text {
                            width: parent.width
                            text: qsTr("把捐赠按钮挪到%1页？").arg(Gleaning.title)
                            color: face.ink
                            font.pixelSize: Theme.fontTitle
                            font.weight: Theme.fontStrong
                            wrapMode: Text.Wrap
                        }
                        Text {
                            objectName: "donateMoveWord"
                            width: parent.width
                            textFormat: Text.StyledText
                            // The slogan's two words (用心, 好用) in the card's gold, bold.
                            // A sentence a line, as below: wrapped as one, a word broke over the lines.
                            text: dialog.thanked ? qsTr("谢谢你的心意！") + "<br>" + qsTr("Win顺 会继续用心做下去。")
                                                 : qsTr("用最<font color=\"%1\"><b>用心</b></font>的态度，做最<font color=\"%1\"><b>好用</b></font>的产品。").arg(face.goldStrong)
                                                   + "<br>" + qsTr("如果 Win顺 帮到了你，欢迎请我喝瓶快乐水～")
                            color: face.ink
                            font.pixelSize: Theme.fontBody
                            lineHeight: 1.15
                            wrapMode: Text.Wrap
                        }
                    }
                }

                Text { // what 确认 does, centred on the card (the arrow back, on the page, tells itself)
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    text: qsTr("点“确认”，它就挪到%1页，标题栏清爽一些。").arg(Gleaning.title)
                    color: face.inkSoft
                    font.pixelSize: Theme.fontCaption
                    lineHeight: 1.15
                    wrapMode: Text.Wrap
                }

                Rectangle { width: parent.width; height: Theme.edge(dialog.dpr); color: face.line }

                Item {
                    width: parent.width
                    height: confirmKey.height

                    Item { // the website, a link: underlined under the pointer
                        objectName: "donateMoveSite"
                        visible: Gleaning.siteUrl.length > 0
                        anchors.verticalCenter: parent.verticalCenter
                        width: siteWords.implicitWidth + 4 + siteArrow.width
                        height: siteWords.implicitHeight

                        Accessible.role: Accessible.Link
                        Accessible.name: siteWords.text
                        Accessible.onPressAction: dialog.visitSite()

                        Text {
                            id: siteWords
                            text: qsTr("来官网坐坐，那里很有趣")
                            color: face.gold
                            font.pixelSize: Theme.fontCaption
                            font.underline: siteArea.containsMouse
                        }
                        Glyph {
                            id: siteArrow
                            anchors.left: siteWords.right
                            anchors.leftMargin: 4
                            anchors.verticalCenter: siteWords.verticalCenter
                            iconName: "arrow-up-right"
                            size: 14
                            color: face.gold
                        }
                        MouseArea {
                            id: siteArea
                            anchors.fill: parent
                            anchors.margins: -4
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: dialog.visitSite()
                        }
                    }

                    Row {
                        anchors.right: parent.right
                        anchors.rightMargin: face.u // the key's shadow
                        spacing: 10

                        DonateButton {
                            objectName: "donateMoveDonate"
                            width: Math.max(implicitWidth, confirmKey.width)
                            height: confirmKey.height
                            dpr: dialog.dpr
                            onHoveredChanged: if (hovered) dialog.donateNear()
                            onClicked: {
                                dialog.thanked = true
                                dialog.donate()
                            }
                        }
                        DonateKey {
                            id: confirmKey
                            objectName: "donateMoveConfirm"
                            card: face
                            text: qsTr("确认")
                            onClicked: dialog.confirm()
                        }
                    }
                }
            }
        }
    }
}
