pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// What the 捐赠 button opens, over the window as DonateMoveDialog is: the
// author's WeChat reward code to scan with a phone, and under it the 爱发电
// page for those without WeChat. Esc, Enter, 关闭 or a click beside the card
// close it.
// On the site's card (DonateCard), under the greeting with 知音 in gold and
// notes rising from 音.
// The code is WeChat's own radial kind, which only WeChat draws and reads,
// so it is the code's picture cut out of the poster WeChat makes
// (resources/gleaning/wechat-reward.png, 432 px), always on a white plate.
// The card is made in the background (an asynchronous Loader, a few
// milliseconds at a time: the window hurries it on `making`), never in the
// click: made at once it held the interface up for a frame or two. It is
// begun when the pointer comes to a 捐赠 button (prepare), so a click finds
// it ready; a click that comes first dims the window at once and the card
// follows. Nothing of it is paid for at startup, and the window hidden puts
// it away again (release).
Item {
    id: dialog
    objectName: "donateWays"

    property bool open: false
    readonly property real dpr: Screen.devicePixelRatio
    readonly property real u: Math.max(1, Math.round(2 * dpr)) / dpr

    signal visitPage()
    signal making() // the card's making has begun: to be hurried (SettingsEditor.hurryIncubation)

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
    function show() {
        prepare()
        open = true
        forceActiveFocus()
    }
    function close() { open = false }

    visible: opacity > 0
    opacity: open ? 1 : 0
    Behavior on opacity { NumberAnimation { duration: 150; easing.type: Easing.OutCubic } }

    Keys.onEscapePressed: close()
    Keys.onReturnPressed: close()
    Keys.onEnterPressed: close()

    // The notes 音 gives off, in cells of [x, y, width, height]: one quaver, and two beamed.
    readonly property var quaver: [[2, 0, 1, 6], [3, 1, 1, 1], [4, 2, 1, 2], [0, 5, 3, 2]]
    readonly property var quavers: [[2, 1, 1, 5], [6, 0, 1, 5], [2, 1, 2, 1], [4, 0, 3, 1], [0, 5, 3, 2], [4, 4, 3, 2]]

    // A note rising from 音 and fading, as the site's sparks do, one after
    // another (`delay`, up to 1200 ms, into every three seconds: a phrase of
    // three, then a rest); it moves by whole device
    // pixels, so its cells stay sharp. Without animations there is none.
    component Note: Item {
        id: note
        property var cells
        property color ink
        property int delay: 0
        property real drift: 0 // to the right as it rises
        property real t: 0 // 0 to 1 through its rise

        y: Theme.snap(4 - 12 * t, dialog.dpr) // from the glyph's top (under the line's) to short of the card's edge
        transform: Translate { x: Theme.snap(note.drift * note.t, dialog.dpr) }
        opacity: t <= 0 ? 0 : t < 0.2 ? t * 5 : (1 - t) / 0.8

        Repeater {
            model: note.cells
            delegate: Rectangle {
                required property var modelData
                x: modelData[0] * dialog.u
                y: (modelData[1] - 8) * dialog.u // the note stands on the item's top
                width: modelData[2] * dialog.u
                height: modelData[3] * dialog.u
                color: note.ink
            }
        }
        SequentialAnimation {
            running: dialog.open && SystemTheme.animations
            loops: Animation.Infinite
            onRunningChanged: if (!running) note.t = 0

            PauseAnimation { duration: note.delay }
            NumberAnimation { target: note; property: "t"; from: 0; to: 1; duration: 1800 }
            PropertyAction { target: note; property: "t"; value: 0 }
            PauseAnimation { duration: 1200 - note.delay }
        }
    }

    Rectangle { // dims the window; a click there closes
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

        // On whole device pixels: the cells inside are.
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
            objectName: "donateCard"

            dpr: dialog.dpr
            lively: dialog.open
            width: Theme.snap(Math.min(348, dialog.width - 56), dialog.dpr)
            height: Theme.snapUp(content.y + content.implicitHeight + 30, dialog.dpr)

            Column {
                id: content
                x: 26
                y: 34
                width: parent.width - 52
                spacing: 0

                Row { // the greeting, 知音 in the site's gold; 音 sings (see Note)
                    id: greeting
                    objectName: "donateGreeting"

                    x: Theme.snap((parent.width - width) / 2, dialog.dpr)

                    Accessible.role: Accessible.StaticText
                    Accessible.name: lead.text + friend.text + sound.text

                    // In Chinese, written in 字库星球飞扬体: the seven characters of
                    // the greeting cut out of it (resources/gleaning/greeting.ttf, by
                    // `python -m fontTools.subset <font> --text=高山流水遇知音 --no-hinting
                    // --layout-features= --name-IDs=0,1,2,4,6`), so a translation keeps
                    // the interface's font.
                    readonly property bool written: brush.status === FontLoader.Ready && sound.text === "音"

                    FontLoader {
                        id: brush
                        source: "qrc:/qt/qml/WinShun/gleaning/greeting.ttf"
                    }

                    component Word: Text {
                        color: face.goldStrong
                        font.family: greeting.written ? brush.name : Qt.application.font.family
                        font.pixelSize: Theme.fontTitle + (greeting.written ? 10 : 4)
                        font.weight: greeting.written ? Font.Normal : Font.Medium
                        font.letterSpacing: greeting.written ? 2 : 0.5 // a translation: words, set as words are
                    }

                    Word {
                        id: lead
                        text: qsTr("高山流水遇")
                        color: face.ink
                    }
                    Word {
                        id: friend
                        text: qsTr("知")
                    }
                    Item {
                        width: sound.implicitWidth
                        height: sound.implicitHeight

                        Word { // a cell up on every sixth beat, as the flowers hop
                            id: sound
                            y: face.beat % 6 === 1 ? -dialog.u : 0
                            text: qsTr("音")
                        }
                        Note { // left, middle, right: apart all the way up
                            x: -3 * dialog.u
                            cells: dialog.quaver
                            ink: face.goldStrong
                            delay: 0
                            drift: -3
                        }
                        Note {
                            x: Theme.snap(sound.implicitWidth, dialog.dpr)
                            cells: dialog.quavers
                            ink: face.vineInks[3]
                            delay: 600
                            drift: 4
                        }
                        Note {
                            x: Theme.snap(sound.implicitWidth / 2, dialog.dpr) - 2 * dialog.u
                            cells: dialog.quaver
                            ink: face.vineInks[5]
                            delay: 1200
                        }
                    }
                }
                Item { width: 1; height: 8 }
                Text {
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    text: qsTr("随意支持，谢君相助")
                    color: face.inkSoft
                    font.pixelSize: Theme.fontCaption
                    lineHeight: 1.15
                    wrapMode: Text.Wrap
                }
                Item { width: 1; height: 30 }

                Item { // the white plate a phone reads the code on, in a dark theme too
                    id: plate
                    objectName: "donateCode"

                    readonly property int pixels: Math.round(Math.min(196, content.width - 24) * dialog.dpr)

                    x: Theme.snap((parent.width - width) / 2, dialog.dpr)
                    width: pixels / dialog.dpr
                    height: width

                    Accessible.role: Accessible.Graphic
                    Accessible.name: qsTr("微信赞赏码")

                    PixelFrame {
                        u: dialog.u
                        face: "#FFFFFF"
                        edge: face.plateEdge
                        drop: face.plateDrop
                    }
                    Image {
                        readonly property int pixels: plate.pixels - 2 * Math.round(5 * dialog.dpr)

                        anchors.centerIn: parent
                        width: pixels / dialog.dpr
                        height: width
                        source: Gleaning.donateCode
                        asynchronous: true // read and scaled off the interface's thread
                        sourceSize.width: pixels // a PNG: device pixels
                        sourceSize.height: pixels
                        smooth: true
                        mipmap: true
                    }

                    Rectangle { // the stamp over its top edge, as on the site's plans: the 捐赠 key's rose, white words
                        x: Theme.snap(10, dialog.dpr)
                        y: Theme.snap(-height / 2, dialog.dpr) - dialog.u / 2
                        width: Theme.snapUp(stamp.implicitWidth + 18, dialog.dpr)
                        height: Theme.snapUp(stamp.implicitHeight + 6, dialog.dpr)
                        color: "#DB2E62"

                        Row {
                            id: stamp
                            anchors.centerIn: parent
                            spacing: 6

                            Item { // the site's small bloom, in gold
                                anchors.verticalCenter: parent.verticalCenter
                                readonly property real cell: Math.max(1, Math.round(1.5 * dialog.dpr)) / dialog.dpr
                                width: 7 * cell
                                height: 7 * cell

                                Repeater {
                                    model: [
                                        [2, 0, 3, 2, 0], [2, 5, 3, 2, 0], [0, 2, 2, 3, 0], [5, 2, 2, 3, 0], [2, 2, 3, 3, 0],
                                        [3, 1, 1, 1, 1], [1, 3, 1, 1, 1], [5, 3, 1, 1, 1], [3, 5, 1, 1, 1],
                                        [3, 2, 1, 3, 1], [2, 3, 3, 1, 1], [3, 3, 1, 1, 2]
                                    ]
                                    delegate: Rectangle {
                                        required property var modelData
                                        x: modelData[0] * parent.cell
                                        y: modelData[1] * parent.cell
                                        width: modelData[2] * parent.cell
                                        height: modelData[3] * parent.cell
                                        color: ["#F7BE2E", "#FFF0C4", "#FFFFFF"][modelData[4]]
                                    }
                                }
                            }
                            Text {
                                text: qsTr("微信扫一扫")
                                color: "#FFFFFF"
                                font.pixelSize: Theme.fontCaption
                                font.weight: Font.Medium
                            }
                        }
                    }
                }
                Item { width: 1; height: 24 }
                Rectangle { width: parent.width; height: Theme.edge(dialog.dpr); color: face.line }
                Item { width: 1; height: 16 }

                Item {
                    width: parent.width
                    height: closeKey.height

                    Item { // 爱发电, a link: underlined under the pointer
                        objectName: "donatePage"
                        visible: Gleaning.donateUrl.length > 0
                        anchors.verticalCenter: parent.verticalCenter
                        width: pageWords.implicitWidth + 4 + pageArrow.width
                        height: pageWords.implicitHeight

                        Accessible.role: Accessible.Link
                        Accessible.name: pageWords.text
                        Accessible.onPressAction: dialog.visitPage()

                        Text {
                            id: pageWords
                            text: qsTr("没有微信？去爱发电")
                            color: face.gold
                            font.pixelSize: Theme.fontCaption
                            font.underline: pageArea.containsMouse
                        }
                        Glyph {
                            id: pageArrow
                            anchors.left: pageWords.right
                            anchors.leftMargin: 4
                            anchors.verticalCenter: pageWords.verticalCenter
                            iconName: "arrow-up-right"
                            size: 14
                            color: face.gold
                        }
                        MouseArea {
                            id: pageArea
                            anchors.fill: parent
                            anchors.margins: -4
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: dialog.visitPage()
                        }
                    }

                    DonateKey {
                        id: closeKey
                        objectName: "donateClose"
                        anchors.right: parent.right
                        anchors.rightMargin: dialog.u
                        card: face
                        text: qsTr("关闭")
                        onClicked: dialog.close()
                    }
                }
            }
        }
    }
}
