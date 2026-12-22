pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// The 拾穗计划 page's content; GleaningBackdrop lies under the whole window.
// One screen: the works at the top, the feedback note and the footer down in
// the wheat field, the gap between them growing with the window. It scrolls
// only when the works no longer fit.
Flickable {
    id: page

    required property SettingsEditor editor

    signal donate() // its 捐赠 button, when moved here: the window shows the ways (DonateDialog)
    signal donateNear() // the pointer on it: the window makes them ahead
    required property Updater updater
    property real edgePullY: 0
    property real shownPullY: edgePullY
    Behavior on shownPullY {
        enabled: SystemTheme.animations
        NumberAnimation { duration: 140; easing.type: Easing.OutCubic }
    }

    // Open source before paid, each in the order of Gleaning.works (a sort would not keep it once the list is long).
    readonly property var works: Gleaning.works.filter(w => w.openSource).concat(Gleaning.works.filter(w => !w.openSource))
    readonly property int openSourceCount: Gleaning.works.filter(w => w.openSource).length
    readonly property real iconSize: 36 // the works' icon tiles
    readonly property real iconPadding: 8 // between a tile's edge and its logo

    contentWidth: width
    contentHeight: contentLoader.item ? contentLoader.item.wantedHeight : height
    boundsBehavior: Flickable.StopAtBounds
    clip: true

    // The works new to this visit (ids): not shown on this page before. They
    // get a 新 and a pulse of light, once the page has settled; the settings'
    // list loses its 新 at the same moment (they are marked as shown). Emptied
    // when the page is left, so the next visit shows nothing special.
    property var fresh: []
    readonly property int arriveDelay: 350 // the page's opening animation has played
    // The settings window is about to tell of the new works itself (NewWorkDialog): no 新, no pulse here.
    property bool holdNew: false

    // Each time the page opens, the avatar pops up to say hello.
    onVisibleChanged: {
        if (!visible) {
            arrive.stop();
            fresh = [];
            return;
        }
        AuthorClock.play();
        updater.fetchUserCounts();
        arrive.restart();
    }

    Timer {
        id: arrive
        interval: page.arriveDelay
        onTriggered: {
            const seen = page.editor.gleaningSeenWorks;
            if (seen.length === 0 || page.holdNew) // the first opening of the settings has not noted the works yet (SettingsWindow)
                return;
            const unseen = Gleaning.unseen(seen);
            if (unseen.length === 0)
                return;
            // Noted first: saving the setting takes a moment, which must not eat the start of the pulse.
            page.editor.markGleaningSeen(Gleaning.works.map(w => w.id));
            page.fresh = unseen;
        }
    }

    // The topmost card in `fresh`, when it is not wholly on show: scrolled to.
    NumberAnimation {
        id: reveal
        target: page
        property: "contentY"
        duration: 260
        easing.type: Easing.OutCubic
    }
    property Item revealing: null
    function revealCard(card: Item): void {
        if (!revealing || card.mapToItem(page.contentItem, 0, 0).y < revealing.mapToItem(page.contentItem, 0, 0).y)
            revealing = card; // each new card asks; the cards come one after another
        Qt.callLater(showRevealing);
    }
    function showRevealing(): void {
        const card = revealing;
        revealing = null;
        if (!card)
            return;
        const top = card.mapToItem(page.contentItem, 0, 0).y;
        const margin = 24;
        const maxY = Math.max(0, page.contentHeight - page.height);
        let to = page.contentY;
        if (top + card.height + margin > page.contentY + page.height)
            to = top + card.height + margin - page.height;
        if (top - margin < to)
            to = top - margin;
        to = Math.max(0, Math.min(maxY, to));
        if (Math.abs(to - page.contentY) < 1)
            return;
        reveal.stop();
        if (SystemTheme.animations) {
            reveal.to = to;
            reveal.restart();
        } else {
            page.contentY = to;
        }
    }

    component Tag: Rectangle {
        property alias text: tagLabel.text
        property color textColor: WarmPalette.ink
        property real fontSize: 12

        implicitWidth: tagLabel.implicitWidth + 16
        implicitHeight: tagLabel.implicitHeight + 6
        baselineOffset: tagLabel.y + tagLabel.baselineOffset
        radius: Theme.pillRadius(height)
        color: WarmPalette.chip

        Text {
            id: tagLabel
            anchors.centerIn: parent
            color: parent.textColor
            font.pixelSize: parent.fontSize
            font.weight: Theme.fontStrong
        }
    }

    component IconTile: Rectangle {
        width: page.iconSize
        height: page.iconSize
        radius: page.iconSize * 0.27
        color: WarmPalette.iconFill
        border.width: 1
        border.color: WarmPalette.iconStroke
    }

    // One work, without a frame, straight on the field. With an address its
    // name is a link: underlined under the mouse, opened in the browser.
    component WorkItem: Row {
        id: work

        required property var modelData
        readonly property bool current: modelData.id === Gleaning.thisApp
        readonly property bool hasLink: modelData.url.length > 0
        property bool fresh: false // new to this visit: a 新 among its tags

        spacing: 14

        IconTile {
            color: WarmPalette.dark && work.modelData.darkLogo ? WarmPalette.logoPlate : WarmPalette.iconFill
            Image {
                anchors.fill: parent
                anchors.margins: page.iconPadding
                source: work.modelData.icon
                // Image pixels: for a PNG, sourceSize is not scaled by the
                // device pixel ratio (only image providers, SVG and PDF are).
                sourceSize.width: Math.ceil(width * Screen.devicePixelRatio)
                sourceSize.height: Math.ceil(height * Screen.devicePixelRatio)
                fillMode: Image.PreserveAspectFit
                smooth: true
            }
        }

        Column {
            width: work.width - page.iconSize - work.spacing
            spacing: 4

            Item {
                width: title.implicitWidth + (work.hasLink ? arrow.implicitWidth + 6 : 0)
                height: title.implicitHeight

                Text {
                    id: title
                    text: work.modelData.name
                    color: WarmPalette.ink
                    font.pixelSize: Theme.fontTitle
                    font.weight: Theme.fontStrong
                    font.underline: link.containsMouse
                }
                Glyph {
                    id: arrow
                    visible: work.hasLink
                    anchors.left: title.right
                    anchors.leftMargin: link.containsMouse ? 7 : 6
                    anchors.verticalCenter: title.verticalCenter
                    anchors.verticalCenterOffset: link.containsMouse ? -1 : 0
                    glyph: "" // OpenInNewWindow
                    size: 14
                    color: link.containsMouse ? WarmPalette.ink : WarmPalette.inkSoft
                }
                MouseArea {
                    id: link
                    anchors.fill: parent
                    enabled: work.hasLink
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: page.editor.openUrl(work.modelData.url)
                }
            }
            Text {
                width: parent.width
                text: work.modelData.summary
                color: WarmPalette.inkSoft
                font.pixelSize: Theme.fontCaption
                elide: Text.ElideRight
            }
            Row {
                topPadding: 3
                spacing: 6

                Tag {
                    objectName: "workNewTag"
                    visible: work.fresh
                    color: WarmPalette.accent
                    textColor: "white"
                    text: qsTr("新")
                }
                Tag { text: Gleaning.priceTag(work.modelData) }
                Tag { visible: work.current; text: qsTr("正在使用") }
                Tag {
                    readonly property int users: page.updater.userCounts[work.modelData.id] ?? 0
                    visible: users > 0
                    text: qsTr("%1 位用户").arg(users.toLocaleString(Qt.locale(), "f", 0))
                }
            }
        }
    }

    // Until there is another work: a dashed tile among the works.
    component ComingSoonItem: Row {
        spacing: 14

        IconTile {
            color: "transparent"
            border.width: 0

            Canvas { // dashed border
                anchors.fill: parent
                onPaint: {
                    const ctx = getContext("2d")
                    ctx.reset()
                    ctx.strokeStyle = WarmPalette.iconStroke
                    ctx.lineWidth = 1.2
                    ctx.setLineDash([3, 3])
                    ctx.roundedRect(0.6, 0.6, width - 1.2, height - 1.2, page.iconSize * 0.27, page.iconSize * 0.27)
                    ctx.stroke()
                }
            }
            Glyph {
                anchors.centerIn: parent
                glyph: "" // FavoriteStar
                size: 18
                color: WarmPalette.ink
            }
        }
        Column {
            spacing: 4

            Text {
                text: qsTr("更多作品正在路上")
                color: WarmPalette.ink
                opacity: 0.85
                font.pixelSize: Theme.fontTitle
                font.weight: Theme.fontStrong
            }
            Text {
                text: qsTr("新作品做好就放在这里")
                color: WarmPalette.inkSoft
                font.pixelSize: Theme.fontCaption
            }
        }
    }

    // Drawn on whole device pixels, a fiftieth of one lower, wherever the page
    // has scrolled to (see SettingsWindow).
    component Snapped: Translate {
        required property Item item
        y: {
            const dpr = Screen.devicePixelRatio
            const deviceY = (page.y + page.contentItem.y + item.y) * dpr
            return (Math.round(deviceY) - deviceY + 0.02) / dpr + page.shownPullY
        }
    }
    // A line further down in `bottom`, which Snapped puts on a device pixel:
    // its offset from bottom's top rounded to whole device pixels too.
    component SnappedInBottom: Translate {
        required property real offset
        y: {
            const dpr = Screen.devicePixelRatio
            return (Math.round(offset * dpr) - offset * dpr) / dpr
        }
    }

    Loader {
        id: contentLoader
        active: page.visible
        width: page.width
        height: page.contentHeight
        sourceComponent: Component { Item {
            readonly property real wantedHeight: Math.max(page.height, top.implicitHeight + bottom.implicitHeight + 40 + 20)

            Column {
                id: top
        x: 32
        y: 22
        width: page.width - 64
        transform: Snapped { item: top }

        // Hero: the title and how many works there are.
        Text {
            visible: Gleaning.title.toUpperCase() !== text // in English the title says it already
            text: "GLEANING"
            color: WarmPalette.inkSoft
            font.pixelSize: 12
            font.weight: Font.Bold
            font.letterSpacing: 4.5
        }
        Item {
            width: parent.width
            height: heroTitle.implicitHeight
            Text {
                id: heroTitle
                text: Gleaning.title
                color: WarmPalette.ink
                font.pixelSize: 44
                font.weight: Font.Bold
            }
            Row {
                anchors.left: heroTitle.right
                anchors.leftMargin: 16
                anchors.baseline: heroTitle.baseline
                baselineOffset: worksTag.baselineOffset
                spacing: 6

                Tag { id: worksTag; fontSize: 13; text: qsTr("%n 个作品", "", Gleaning.works.length) }
                Tag { fontSize: 13; visible: page.openSourceCount > 0; text: qsTr("%n 个开源", "", page.openSourceCount) }
                Tag {
                    fontSize: 13
                    visible: Gleaning.works.length > page.openSourceCount
                    text: qsTr("%n 个付费", "", Gleaning.works.length - page.openSourceCount)
                }
            }
        }
        Text {
            topPadding: 2
            text: qsTr("怀一腔热忱赴生活，留几分温情暖人间")
            color: WarmPalette.inkSoft
            font.pixelSize: Theme.fontBody
        }

        // The author: avatar, name and motto.
        Item {
            width: parent.width
            height: 22 + Math.max(avatar.size, authorInfo.implicitHeight)
            AuthorAvatar {
                id: avatar
                y: 22 + Math.max(0, (authorInfo.implicitHeight - size) / 2) // the motto is large: keep both centred
                size: 70
            }
            Column {
                id: authorInfo
                anchors.left: avatar.right
                anchors.leftMargin: 16
                anchors.verticalCenter: avatar.verticalCenter
                spacing: 3

                Row {
                    spacing: 8
                    Text {
                        id: authorName
                        text: Gleaning.authorName
                        color: WarmPalette.ink
                        font.pixelSize: 20
                        font.weight: Font.Bold
                    }
                    Tag {
                        anchors.verticalCenter: authorName.verticalCenter
                        text: qsTr("作者")
                    }
                }
                Text {
                    text: Gleaning.authorMotto
                    color: WarmPalette.inkSoft
                    font.pointSize: 24
                    font.weight: Font.Bold
                }
            }
            Row { // at the row's end: 捐赠 (when moved here from the title bar), the homepage
                anchors.right: parent.right
                anchors.verticalCenter: avatar.verticalCenter
                spacing: 10

                Row { // moved here from the title bar (GitHub #402); the arrow beside it puts it back
                    objectName: "pageDonateButton"
                    visible: Gleaning.donateUrl.length > 0 && page.editor.donateOnGleaningPage
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 2

                    DonateButton {
                        anchors.verticalCenter: parent.verticalCenter
                        height: 32
                        dpr: Screen.devicePixelRatio
                        onHoveredChanged: if (hovered) page.donateNear()
                        onClicked: page.donate()
                    }
                    DonateSideKey {
                        objectName: "pageDonateBack"
                        anchors.verticalCenter: parent.verticalCenter
                        height: 32
                        iconName: "arrow-line-up"
                        tip: qsTr("放回标题栏")
                        dpr: Screen.devicePixelRatio
                        ink: WarmPalette.inkSoft
                        strongInk: WarmPalette.ink
                        onClicked: page.editor.donateOnGleaningPage = false
                    }
                }
                Rectangle { // homepage
                    visible: Gleaning.authorUrl.length > 0
                    anchors.verticalCenter: parent.verticalCenter
                    width: homepage.implicitWidth + 28
                    height: homepage.implicitHeight + 14
                    radius: Theme.pillRadius(height)
                    color: WarmPalette.chip

                    Row {
                        id: homepage
                        anchors.centerIn: parent
                        spacing: 6
                        Text {
                            text: qsTr("作者主页")
                            color: WarmPalette.ink
                            font.pixelSize: Theme.fontCaption
                            font.weight: Theme.fontStrong
                        }
                        Glyph {
                            anchors.verticalCenter: parent.verticalCenter
                            glyph: "" // OpenInNewWindow
                            size: 14
                            color: WarmPalette.ink
                        }
                    }
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: page.editor.openUrl(Gleaning.authorUrl)
                    }
                }
            }
        }

        // The works, as many columns as fit.
        Grid {
            id: grid

            readonly property int minimumColumnWidth: 230
            readonly property real cellWidth: (width - columnSpacing * (columns - 1)) / columns

            topPadding: 26
            width: parent.width
            columns: Math.max(1, Math.floor((width + columnSpacing) / (minimumColumnWidth + columnSpacing)))
            columnSpacing: 28
            rowSpacing: 20

            Repeater {
                model: page.works
                delegate: Item {
                    id: cell

                    required property var modelData
                    readonly property bool fresh: page.fresh.includes(modelData.id)
                    property real glow: 0 // the pulse of light behind a new work's card, 0 to 1

                    width: grid.cellWidth
                    height: card.height

                    onFreshChanged: {
                        if (!fresh)
                            return;
                        page.revealCard(cell);
                        if (SystemTheme.animations)
                            pulse.restart();
                    }
                    // Two soft swells of light, one after the other: seen without
                    // looking for it, and over before it can tire.
                    SequentialAnimation {
                        id: pulse
                        loops: 2
                        NumberAnimation { target: cell; property: "glow"; to: 1; duration: 320; easing.type: Easing.OutQuad }
                        NumberAnimation { target: cell; property: "glow"; to: 0; duration: 520; easing.type: Easing.InOutQuad }
                    }
                    Rectangle { // a plate a little larger than the card, white on the warm field
                        objectName: "workGlow"
                        x: -12
                        y: -10
                        width: parent.width + 24
                        height: parent.height + 20
                        radius: 14
                        color: "white"
                        opacity: cell.glow * (WarmPalette.dark ? 0.3 : 0.6)
                        visible: opacity > 0
                    }
                    WorkItem {
                        id: card
                        width: parent.width
                        modelData: cell.modelData
                        fresh: cell.fresh
                    }
                }
            }
            ComingSoonItem {
                visible: Gleaning.works.every(w => w.id === Gleaning.thisApp)
                width: grid.cellWidth
            }
        }
    }

    Column {
        id: bottom
        x: 32
        y: page.contentHeight - implicitHeight - 18
        width: page.width - 64
        spacing: 18
        transform: Snapped { item: bottom }

        // Feedback: a small tilted envelope, a heading and a capsule button.
        Column {
            width: parent.width
            spacing: 6

            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: 9

                IconBadge { // a small tilted envelope
                    anchors.verticalCenter: parent.verticalCenter
                    width: 42 // room for the tilted square
                    height: 42
                    badgeSize: 36
                    angle: -9
                    glyph: "" // Mail
                    iconFont: Theme.iconFont
                    topColor: WarmPalette.accentLight
                    bottomColor: WarmPalette.accent
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("您的建议非常重要")
                    color: WarmPalette.ink
                    font.pixelSize: 22
                    font.weight: Font.Bold
                }
            }
            Text {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("有任何建议，或想对开发者说的话，欢迎到官网反馈")
                color: WarmPalette.ink
                opacity: 0.85
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.Wrap
            }
            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                topPadding: 8
                spacing: 14

                Rectangle { // open the official feedback form
                    id: writeButton

                    width: writeLabel.implicitWidth + 36
                    height: writeLabel.implicitHeight + 18
                    radius: Theme.pillRadius(height)
                    gradient: Gradient {
                        GradientStop { position: 0; color: writeArea.containsMouse ? Qt.lighter(WarmPalette.accentLight, 1.06) : WarmPalette.accentLight }
                        GradientStop { position: 1; color: writeArea.containsMouse ? Qt.lighter(WarmPalette.accent, 1.06) : WarmPalette.accent }
                    }

                    Row {
                        id: writeLabel
                        anchors.centerIn: parent
                        spacing: 7
                        Glyph {
                            anchors.verticalCenter: parent.verticalCenter
                            glyph: "" // Send
                            size: 14
                            color: "white"
                        }
                        Text {
                            text: qsTr("进官网反馈")
                            color: "white"
                            font.pixelSize: Theme.fontCaption
                            font.weight: Theme.fontStrong
                        }
                    }
                    MouseArea {
                        id: writeArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: page.editor.openUrl(Gleaning.feedbackUrl)
                    }
                }

                Rectangle { // the users' QQ group: its card with the QR code
                    id: qqButton

                    visible: !!Gleaning.qqGroup
                    width: qqLabel.implicitWidth + 36
                    height: writeButton.height
                    radius: Theme.pillRadius(height)
                    color: qqArea.containsMouse || qqCard.opened ? Qt.lighter(WarmPalette.chip, 1.25) : WarmPalette.chip
                    border.width: 1
                    border.color: WarmPalette.iconStroke

                    Row {
                        id: qqLabel
                        anchors.centerIn: parent
                        spacing: 7
                        Glyph {
                            anchors.verticalCenter: parent.verticalCenter
                            iconName: "chats-circle"
                            size: 16
                            color: WarmPalette.ink
                        }
                        Text {
                            text: qsTr("加入 QQ 群")
                            color: WarmPalette.ink
                            font.pixelSize: Theme.fontCaption
                            font.weight: Theme.fontStrong
                        }
                    }
                    MouseArea {
                        id: qqArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: qqCard.opened ? qqCard.close() : qqCard.open()
                    }

                    QqGroupCard {
                        id: qqCard
                        editor: page.editor
                        x: Math.round((qqButton.width - width) / 2)
                        y: -height - 10
                    }
                }
            }
        }

        Column {
            id: foot
            width: parent.width
            spacing: 12

            // Thanks to the sites that list the program: the site's logo on a
            // light plate, the thanks and its slogan beside it; the whole row
            // opens its page there.
            Repeater {
                model: Gleaning.thanks
                delegate: Item {
                    id: thanked

                    required property var modelData
                    readonly property string host: modelData.url.split("/")[2].replace(/^www\./, "")

                    anchors.horizontalCenter: parent.horizontalCenter
                    implicitWidth: thanksRow.implicitWidth
                    implicitHeight: thanksRow.implicitHeight
                    transform: SnappedInBottom { offset: foot.y + thanked.y }

                    Row {
                        id: thanksRow
                        spacing: 14

                        Rectangle { // the logo has colours of its own, orange among them: never straight on the field
                            width: 150
                            height: 46
                            radius: 10
                            color: thanksArea.containsMouse ? "white" : WarmPalette.logoPlate
                            border.width: 1
                            border.color: WarmPalette.iconStroke

                            Image {
                                anchors.fill: parent
                                anchors.margins: 9
                                source: thanked.modelData.logo
                                sourceSize.width: Math.ceil(width * Screen.devicePixelRatio)
                                sourceSize.height: Math.ceil(height * Screen.devicePixelRatio)
                                fillMode: Image.PreserveAspectFit
                                smooth: true
                            }
                        }
                        Column {
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 4

                            Row {
                                spacing: 6
                                Text {
                                    id: thanksTitle
                                    text: qsTr("感谢%1收录推荐").arg(thanked.modelData.name)
                                    color: WarmPalette.ink
                                    font.pixelSize: Theme.fontBody
                                    font.weight: Theme.fontStrong
                                    font.underline: thanksArea.containsMouse
                                }
                                Glyph {
                                    anchors.verticalCenter: thanksTitle.verticalCenter
                                    glyph: "" // OpenInNewWindow
                                    size: 14
                                    color: thanksArea.containsMouse ? WarmPalette.ink : WarmPalette.inkSoft
                                }
                            }
                            Text {
                                text: [thanked.modelData.words, thanked.host].join(" · ")
                                color: WarmPalette.inkSoft
                                font.pixelSize: Theme.fontCaption
                            }
                        }
                    }
                    MouseArea {
                        id: thanksArea
                        anchors.fill: parent
                        anchors.margins: -4
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: page.editor.openUrl(thanked.modelData.url)
                    }
                }
            }
            Text {
                id: footnote
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                transform: SnappedInBottom { offset: foot.y + footnote.y }
                text: qsTr("“拾穗计划”的名字取自米勒的名画《拾穗者》")
                color: WarmPalette.ink
                opacity: 0.8
                font.pixelSize: Theme.fontCaption
            }
        }
    }
        }
        }
    }
}
