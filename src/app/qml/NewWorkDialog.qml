pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// A postcard from the author. SettingsWindow decides when a work is new
// and records the announcement. Only the open card owns artwork and controls.
Item {
    id: dialog
    objectName: "newWork"

    property bool open: false
    property var works: []
    readonly property real dpr: Screen.devicePixelRatio
    readonly property bool several: works.length > 1
    readonly property string site: works.length === 1 ? (works[0].url ?? "") : ""
    property Item previousFocus

    signal visit(url: string)
    signal making()

    function ask(list) {
        if (!open)
            previousFocus = Window.activeFocusItem
        works = list
        open = true
        making()
        forceActiveFocus()
    }
    function close() {
        if (!open)
            return
        open = false
        if (previousFocus?.visible && Window.window?.visible)
            previousFocus.forceActiveFocus()
        previousFocus = null
    }
    function visitSite(url: string) {
        if (open && url.length) {
            close()
            visit(url)
        }
    }

    visible: open || opacity > 0
    opacity: open ? 1 : 0
    Behavior on opacity {
        enabled: SystemTheme.animations
        NumberAnimation { duration: dialog.open ? 160 : 110; easing.type: Easing.OutCubic }
    }

    Keys.onEscapePressed: close()
    Keys.onReturnPressed: close()
    Keys.onEnterPressed: close()
    Keys.onTabPressed: if (loader.status === Loader.Ready) loader.item.stepFocus(true)
    Keys.onBacktabPressed: if (loader.status === Loader.Ready) loader.item.stepFocus(false)
    Keys.onPressed: event => {
        if (loader.status !== Loader.Ready)
            return
        if (event.key === Qt.Key_PageDown || event.key === Qt.Key_PageUp) {
            loader.item.page(event.key === Qt.Key_PageDown ? 1 : -1)
            event.accepted = true
        }
    }

    Rectangle {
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
        x: Theme.snap((dialog.width - width) / 2, dialog.dpr)
        y: Theme.snap((dialog.height - height) / 2, dialog.dpr)
        active: dialog.visible && (dialog.Window.window?.visible ?? false)
        enabled: dialog.open
        asynchronous: true
        sourceComponent: card
        transform: Translate {
            y: dialog.open && loader.status === Loader.Ready ? 0 : 12
            Behavior on y {
                enabled: SystemTheme.animations
                NumberAnimation { duration: dialog.open ? 230 : 110; easing.type: Easing.OutCubic }
            }
        }
    }

    component WorkBlock: Column {
        id: block
        objectName: "newWorkBlock"
        required property var modelData
        readonly property bool hasLink: (modelData.url ?? "").length > 0
        readonly property bool full: !dialog.several
        spacing: 14

        Row {
            width: parent.width
            spacing: 16

            Rectangle {
                id: tile
                width: block.full ? 64 : 48
                height: width
                anchors.verticalCenter: parent.verticalCenter
                radius: width * 0.26
                color: Theme.dark && block.modelData.darkLogo ? WarmPalette.logoPlate : Theme.control
                border.width: Theme.edge(dialog.dpr)
                border.color: Theme.controlBorder

                Image {
                    anchors.centerIn: parent
                    width: block.full ? 40 : 28
                    height: width
                    source: block.modelData.icon ?? ""
                    sourceSize.width: Math.ceil(width * dialog.dpr)
                    sourceSize.height: Math.ceil(height * dialog.dpr)
                    fillMode: Image.PreserveAspectFit
                    asynchronous: true
                }
            }

            Column {
                width: parent.width - tile.width - parent.spacing
                spacing: 2

                Row {
                    width: parent.width
                    spacing: 10

                    Item {
                        id: name
                        objectName: "newWorkName"
                        width: Math.min(parent.width - price.width - parent.spacing, title.implicitWidth + (block.hasLink ? 22 : 0))
                        height: title.implicitHeight
                        activeFocusOnTab: block.hasLink && !block.full

                        Accessible.role: block.hasLink ? Accessible.Link : Accessible.StaticText
                        Accessible.name: title.text
                        Accessible.onPressAction: if (block.hasLink) dialog.visitSite(block.modelData.url)
                        Keys.onReturnPressed: dialog.visitSite(block.modelData.url)
                        Keys.onEnterPressed: dialog.visitSite(block.modelData.url)
                        Keys.onSpacePressed: dialog.visitSite(block.modelData.url)

                        Text {
                            id: title
                            width: parent.width - (block.hasLink ? 22 : 0)
                            text: block.modelData.name
                            color: link.containsMouse || name.activeFocus ? Theme.accent : Theme.text
                            font.pixelSize: block.full ? Theme.fontDisplay : Theme.fontTitle
                            font.weight: Theme.fontStrong
                            font.underline: link.containsMouse || name.activeFocus
                            wrapMode: Text.Wrap
                        }
                        Glyph {
                            visible: block.hasLink
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            iconName: "arrow-up-right"
                            size: 16
                            color: link.containsMouse || name.activeFocus ? Theme.accent : Theme.subtext
                        }
                        MouseArea {
                            id: link
                            anchors.fill: parent
                            enabled: block.hasLink
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: dialog.visitSite(block.modelData.url)
                        }
                    }
                    Tag {
                        id: price
                        objectName: "newWorkPrice"
                        text: Gleaning.priceTag(block.modelData)
                        tone: block.modelData.openSource ? "success" : "accent"
                        dpr: dialog.dpr
                    }
                }
                Text {
                    width: parent.width
                    visible: text.length > 0
                    text: block.modelData.summary ?? ""
                    color: Theme.subtext
                    font.pixelSize: block.full ? Theme.fontBody : Theme.fontCaption
                    wrapMode: Text.Wrap
                }
            }
        }

        Text {
            objectName: "newWorkIntro"
            visible: block.full && text.length > 0
            width: parent.width
            text: block.modelData.intro ?? ""
            color: Theme.text
            font.pixelSize: Theme.fontBody
            lineHeight: 1.15
            wrapMode: Text.Wrap
        }
        Column {
            visible: details.count > 0
            width: parent.width
            spacing: 6
            Repeater {
                id: details
                model: block.full ? (block.modelData.features ?? []).slice(0, 4) : []

                delegate: Text {
                    required property string modelData
                    objectName: "newWorkFeature"
                    width: parent.width
                    leftPadding: 22
                    text: modelData
                    color: Theme.text
                    font.pixelSize: Theme.fontBody
                    wrapMode: Text.Wrap
                    Glyph {
                        y: Theme.snap((parent.height / parent.lineCount - height) / 2, dialog.dpr)
                        iconName: "check"
                        color: Theme.accent
                        size: 16
                    }
                }
            }
        }

        Loader {
            width: parent.width
            active: block.full && (block.modelData.shortcuts?.length ?? 0) > 0
            visible: active
            sourceComponent: WorkShortcuts {
                dpr: dialog.dpr
                examples: block.modelData.shortcuts
            }
        }
    }

    Component {
        id: card

        Item {
            id: face
            objectName: "newWorkCard"
            width: Theme.snap(Math.min(512, dialog.width - 48), dialog.dpr)
            height: view.height + footer.height
            readonly property real inset: 24
            function page(direction: int) {
                if (view.interactive)
                    bar.page(direction)
            }

            // Keep Tab inside the postcard, including links when several
            // works arrive together. With the dialog itself focused, Enter dismisses.
            function stepFocus(forward: bool) {
                const current = dialog.Window.activeFocusItem ?? dialog
                let next = current.nextItemInFocusChain(forward)
                let ancestor = next
                while (ancestor && ancestor !== face)
                    ancestor = ancestor.parent
                if (!ancestor)
                    next = forward ? dialog.nextItemInFocusChain(true) : (visitKey.visible ? visitKey : okKey)
                next.forceActiveFocus(forward ? Qt.TabFocusReason : Qt.BacktabFocusReason)
                if (view.interactive && next !== visitKey && next !== okKey) {
                    const top = next.mapToItem(view.contentItem, 0, 0).y
                    const bottom = top + next.height
                    if (top < view.contentY + 8)
                        view.contentY = Math.max(0, top - 8)
                    else if (bottom > view.contentY + view.height - 8)
                        view.contentY = Math.min(view.contentHeight - view.height, bottom + 8 - view.height)
                }
            }

            PixelFrame {
                u: Theme.snap(2, dialog.dpr)
                face: Theme.menuBackground
                edge: Theme.menuEdge
                drop: Theme.menuShadow
                off: 2
            }
            MouseArea { anchors.fill: parent; acceptedButtons: Qt.AllButtons }

            Flickable {
                id: view
                objectName: "newWorkContent"
                readonly property bool compact: dialog.height < 500
                readonly property real padding: compact ? 12 : 20
                width: face.width
                height: Math.min(contentHeight, dialog.height - 2 * padding - footer.height)
                contentHeight: Theme.snapUp(landscape.height + content.implicitHeight + 2 * padding, dialog.dpr)
                interactive: contentHeight > height
                boundsBehavior: Flickable.StopAtBounds
                clip: interactive
                flickableDirection: Flickable.VerticalFlick

                Item {
                    id: landscape
                    objectName: "newWorkLandscape"
                    readonly property real margin: view.compact ? 12 : 16
                    width: view.width
                    height: scene.y + scene.height
                    clip: true

                    // Extend the sky with the same cached texture. Keep the
                    // horizon at its original scale, even for longer translations.
                    component Scenery: Image {
                        width: landscape.width
                        height: 152
                        source: "qrc:/qt/qml/WinShun/gleaning/postcard.png"
                        sourceSize: Qt.size(256, 76)
                        smooth: false
                        Accessible.ignored: true
                    }
                    Scenery {
                        // Only the clear patch above the sun, between the mill and the cat.
                        anchors.bottom: scene.top
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: 2 * scene.width
                        height: 2 * scene.height
                        mirrorVertically: true
                    }
                    Scenery {
                        id: scene
                        y: invitation.y + invitation.height - 20 // keep the windmill blades below the invitation
                    }

                    // Shade each caption only as far as its own text extends.
                    component Caption: Text {
                        id: caption
                        property real shade: 0.56
                        width: Math.min(Theme.snapUp(implicitWidth, dialog.dpr), landscape.width - 2 * landscape.margin)
                        height: Theme.snapUp(implicitHeight, dialog.dpr)
                        leftPadding: 8
                        rightPadding: 8
                        topPadding: 2
                        bottomPadding: 2
                        color: Theme.accentText
                        wrapMode: Text.Wrap
                        Rectangle {
                            z: -1
                            anchors.fill: parent
                            radius: Theme.smallRadius
                            color: Qt.alpha(Theme.pick("scrim"), caption.shade)
                        }
                    }
                    Caption {
                        id: greeting
                        shade: 0.46
                        x: landscape.margin
                        y: view.compact ? 8 : 12
                        text: qsTr("打扰一下")
                        font.pixelSize: view.compact ? Theme.fontTitle : Theme.fontSearch
                        font.weight: Theme.fontStrong
                    }
                    Caption {
                        id: invitation
                        x: greeting.x
                        y: greeting.y + greeting.height + 4
                        text: dialog.several ? qsTr("我做了几款新软件，想请你看看。") : qsTr("我做了一款新软件，想请你看看。")
                        font.pixelSize: view.compact ? Theme.fontCaption : Theme.fontBody
                    }
                    Caption {
                        objectName: "newWorkOnce"
                        shade: 0.70 // over the bright reflection on the lake
                        x: landscape.margin
                        y: landscape.height - height - 8
                        text: qsTr("只在发布新作品时弹窗，每款一次，不会反复打扰。")
                        font.pixelSize: Theme.fontCaption
                    }

                    // One shooting star on arrival, another if the pointer
                    // returns. The sky itself is a single 256 × 76 texture.
                    function shoot() {
                        if (dialog.open && SystemTheme.animations && !flight.running)
                            flight.start()
                    }
                    Component.onCompleted: shoot()
                    HoverHandler { onHoveredChanged: if (hovered) landscape.shoot() }

                    Item {
                        id: star
                        visible: flight.running
                        rotation: -17
                        Rectangle {
                            width: 68
                            height: 2
                            gradient: Gradient {
                                orientation: Gradient.Horizontal
                                GradientStop { position: 0; color: Theme.accentText }
                                GradientStop { position: 1; color: "transparent" }
                            }
                        }
                        Glyph {
                            x: -8
                            y: -7
                            size: 16
                            iconName: "star-four"
                            filled: true
                            color: Theme.accentText
                        }
                    }
                    ParallelAnimation {
                        id: flight
                        XAnimator { target: star; from: landscape.width; to: Math.max(landscape.width - 144, greeting.x + greeting.width + 12); duration: 460; easing.type: Easing.OutQuad }
                        YAnimator { target: star; from: 2; to: 36; duration: 460; easing.type: Easing.OutQuad }
                        SequentialAnimation {
                            OpacityAnimator { target: star; from: 0; to: 1; duration: 100 }
                            PauseAnimation { duration: 140 }
                            OpacityAnimator { target: star; from: 1; to: 0; duration: 220 }
                        }
                    }
                }

                Column {
                    id: content
                    x: face.inset
                    y: landscape.height + view.padding
                    width: view.width - 2 * face.inset
                    spacing: 18
                    Repeater {
                        model: dialog.works
                        delegate: WorkBlock { width: content.width }
                    }
                }
            }
            ListScrollBar {
                id: bar
                anchors.right: view.right
                y: view.y
                height: view.height
                flickable: view
                dpr: dialog.dpr
            }

            Item {
                id: footer
                y: view.y + view.height
                width: face.width
                height: Theme.snapUp(Math.max(byline.height, actions.height) + 32, dialog.dpr)

                Rectangle { width: parent.width; height: Theme.edge(dialog.dpr); color: Theme.divider }

                Image {
                    readonly property int pixels: Math.round(64 * dialog.dpr)
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.verticalCenterOffset: 1 / 64
                    x: face.inset - 14 + 1 / 64
                    width: pixels / dialog.dpr
                    height: width
                    sourceSize: Qt.size(pixels, pixels)
                    source: "qrc:/qt/qml/WinShun/gleaning/avatar.png"
                    smooth: false
                }
                Column {
                    id: byline
                    x: face.inset + 48
                    width: actions.x - x - 10
                    anchors.verticalCenter: parent.verticalCenter
                    Text {
                        text: Gleaning.authorName
                        color: Theme.text
                        font.pixelSize: Theme.fontCaption
                        font.weight: Theme.fontStrong
                    }
                    Text {
                        width: parent.width
                        text: Gleaning.title
                        color: Theme.subtext
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                    }
                }
                Row {
                    id: actions
                    anchors.right: parent.right
                    anchors.rightMargin: face.inset
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 10
                    FlatButton {
                        id: okKey
                        objectName: "newWorkOk"
                        dpr: dialog.dpr
                        width: Math.max(88, implicitWidth)
                        text: qsTr("知道了")
                        onClicked: dialog.close()
                    }
                    FlatButton {
                        id: visitKey
                        objectName: "newWorkVisit"
                        visible: dialog.site.length > 0
                        dpr: dialog.dpr
                        width: Math.max(136, implicitWidth + 8)
                        text: qsTr("去官网看看")
                        trailingGlyph: "ph:arrow-up-right"
                        highlighted: true
                        onClicked: dialog.visitSite(dialog.site)
                    }
                }
            }
        }
    }
}
