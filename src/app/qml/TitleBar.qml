pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// A Windows 11 title bar as tall as the system's own apps have (48 px): icon,
// title and the caption buttons. Its background is the window's. Windows
// treats the rest of it as the caption (see WindowFrame), so dragging,
// snapping, double-click and the window menu are the system's own.
Item {
    id: bar

    required property WindowFrame frame
    property string title
    property string iconSource
    property string iconGlyph
    property real iconX: 16
    // Set: the icon is a key, this drawn under it (the settings' logo: a TitleNavButton, to
    // the search box). A Component, not that type named here: plugins' windows build this
    // file in without it (src/*-plugin/CMakeLists.txt).
    property Component iconKeyComponent
    readonly property Item iconKey: keyLoader.item
    property color foreground: Theme.text
    // The close button asks (closeRequested) instead of closing the window, for a window that
    // empties itself first (EditWindow). Not by refusing the window's closing: that also stops
    // the application from quitting (Qt asks every window to close first).
    property bool closeIntercepted: false
    // false: a window of one size (WindowFrame.setFixedSize) has no maximise button.
    property bool maximizable: true
    // false: only the caption buttons, over a window that shows its own name (the first-run setup).
    property bool labelled: true
    // The window's own buttons, left of the caption buttons (the settings' 捐赠): clicks, not the drag area.
    property alias tools: toolRow.data
    // Optional controls beside the title (e.g. Back / Forward in Settings): clicks, not the drag area.
    // Placed at `leadingToolsX` when > 0, otherwise immediately after the title.
    property alias leadingTools: leadingToolRow.data
    property real leadingToolsX: 0
    // Controls immediately after the title need space even when it elides.
    readonly property real titleSpace: Math.max(0, toolRow.x - titleText.x - 24)

    signal closeRequested()

    // Full screen too: what Qt calls a maximized window where the taskbar hides itself.
    readonly property bool maximized: Window.visibility === Window.Maximized || Window.visibility === Window.FullScreen
    // Dimmed while the window is inactive, as Windows does.
    readonly property color ink: Window.active ? foreground : Qt.alpha(foreground, 0.4)

    height: 48

    Component.onCompleted: {
        frame.addDragArea(bar)
        frame.addControl(buttons)
        frame.addControl(keyLoader)
        frame.addControl(toolRow)
        frame.addControl(leadingToolRow)
        frame.setMaximizeButton(maximize)
    }

    Loader { // under the icon, when the icon is a key
        id: keyLoader
        active: bar.labelled && bar.iconKeyComponent !== null
        sourceComponent: bar.iconKeyComponent
        x: bar.iconX + 8 - width / 2
        anchors.verticalCenter: parent.verticalCenter
    }

    Image {
        id: icon
        visible: bar.labelled && bar.iconGlyph.length === 0

        // On whole device pixels and sampled unsmoothed, so it stays sharp
        // (see ResultRow).
        readonly property real dpr: Screen.devicePixelRatio
        readonly property int pixels: Math.round(16 * dpr)

        x: bar.iconX
        y: Theme.snap((bar.height - 16) / 2 + (keyLoader.item?.contentOffsetY ?? 0), dpr)
        width: pixels / dpr
        height: pixels / dpr
        source: bar.iconGlyph.length > 0 ? "" : (bar.iconSource.length > 0 ? bar.iconSource : bar.frame.icon)
        sourceSize.width: pixels / dpr
        sourceSize.height: pixels / dpr
        smooth: false
        asynchronous: true
    }

    Glyph {
        id: glyphIcon
        visible: bar.labelled && bar.iconGlyph.length > 0
        x: bar.iconX
        y: Math.round((bar.height - 16) / 2)
        glyph: bar.iconGlyph
        size: 16
        color: bar.Window.active ? Theme.accent : bar.ink
    }

    Text {
        id: titleText
        anchors.left: icon.right
        anchors.leftMargin: 16
        anchors.right: leadingToolRow.width > 0 && bar.leadingToolsX > 0 ? leadingToolRow.left : toolRow.left
        anchors.rightMargin: leadingToolRow.width > 0 && bar.leadingToolsX <= 0 ? leadingToolRow.width + 24 : 12
        anchors.verticalCenter: parent.verticalCenter
        visible: bar.labelled
        text: bar.title
        textFormat: Text.PlainText
        color: bar.ink
        font.pixelSize: Theme.fontCaption
        elide: Text.ElideRight
    }

    Row {
        id: leadingToolRow
        x: bar.leadingToolsX > 0 ? bar.leadingToolsX : titleText.x + Math.min(titleText.implicitWidth, titleText.width) + 12
        anchors.verticalCenter: parent.verticalCenter
        spacing: 2
        Accessible.role: Accessible.Grouping
        Accessible.ignored: width <= 0
    }

    component CaptionButton: Rectangle {
        id: button

        property string glyph
        property bool closes: false
        property bool hovered: area.containsMouse
        property bool pressed: area.pressed
        readonly property bool red: closes && (hovered || pressed)

        signal clicked()

        width: 46
        height: bar.height
        color: red ? (pressed ? Theme.closePressed : Theme.closeHover)
             : pressed ? Qt.alpha(bar.foreground, 0.04)
             : hovered ? Qt.alpha(bar.foreground, 0.06)
             : "transparent"

        Glyph {
            anchors.centerIn: parent
            glyph: button.glyph
            caption: true
            size: 10
            color: button.red ? (button.pressed ? Qt.alpha(Theme.accentText, 0.7) : Theme.accentText)
                 : button.pressed ? Qt.alpha(bar.ink, bar.ink.a * 0.7)
                 : bar.ink
        }

        MouseArea {
            id: area
            anchors.fill: parent
            hoverEnabled: true
            onClicked: button.clicked()
        }
    }

    Row {
        id: toolRow
        anchors.right: buttons.left
        anchors.rightMargin: width > 0 ? 8 : 0
        anchors.verticalCenter: parent.verticalCenter
        spacing: 4
    }

    Row {
        id: buttons
        anchors.right: parent.right

        CaptionButton {
            glyph: "" // ChromeMinimize
            onClicked: bar.Window.window.showMinimized()
        }
        CaptionButton {
            id: maximize
            visible: bar.maximizable
            // Its mouse goes to Windows (Snap Layouts): the frame says how to draw it.
            glyph: bar.maximized ? "" : "" // ChromeRestore, ChromeMaximize
            hovered: bar.frame.maximizeHovered
            pressed: bar.frame.maximizePressed
            onClicked: bar.maximized ? bar.Window.window.showNormal() : bar.Window.window.showMaximized()
        }
        CaptionButton {
            glyph: "" // ChromeClose
            objectName: "titleBarClose"
            closes: true
            onClicked: bar.closeIntercepted ? bar.closeRequested() : bar.Window.window.close()
        }
    }
}
