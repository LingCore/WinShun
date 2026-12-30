import QtQuick
import WinShun

// The info button at the right of a footer: a click opens the shortcuts the
// footer has no room for (ShortcutTip), another closes them; so does a click
// anywhere else in the window. `host` is what the tip's window is placed and
// styled by (the launcher, the clipboard); `frame` the window's, which drags
// by the footer around it. `where` says whose shortcuts they are
// (Shortcuts.entries), `context` what they depend on. The launcher's has the
// search syntax too (GitHub #516): an example picked goes into the box.
Rectangle {
    id: info

    required property QtObject host
    required property WindowFrame frame
    property string where
    property var context: ({})

    readonly property bool open: tipLoader.item !== null && tipLoader.item.visible // no `as`: docs/pitfalls

    width: 32
    height: 32
    radius: Theme.controlRadius
    color: "transparent"
    readonly property real dpr: Screen.devicePixelRatio
    Accessible.role: Accessible.Button
    Accessible.name: qsTr("快捷键")
    Component.onCompleted: info.frame.addControl(info) // a button, not part of the drag area

    function close() {
        if (tipLoader.item)
            tipLoader.item.visible = false
    }

    onVisibleChanged: if (!visible) close()

    Hook { // the style's key (Theme.keySurface): flat until hovered, held while the tip is open
        id: surface
        anchors.fill: parent
        part: Theme.keySurface
        hovered: infoArea.containsMouse
        pressed: infoArea.pressed
        current: info.open
        flat: true
        role: "footer"
        dpr: info.dpr
    }

    Glyph {
        anchors.centerIn: parent
        anchors.verticalCenterOffset: surface.out("contentOffsetY", 0)
        inkScale: surface.out("contentScale", 1)
        glyph: "" // Info
        size: 18
        color: surface.out("foreground", infoArea.containsMouse || info.open ? Theme.text : Theme.subtext)
    }

    MouseArea {
        id: infoArea
        anchors.fill: parent
        hoverEnabled: true
        onClicked: {
            if (info.open) {
                info.close()
                return
            }
            tipLoader.active = true
            const tip = tipLoader.item
            tip.rows = Shortcuts.entries(info.where, info.context, true)
            tip.page = "keys"
            tip.syntaxOffered = info.where === "launcher"
            tip.guideOffered = info.where === "launcher"
            if (tip.syntaxOffered) {
                const typed = (info.host as Launcher).fileTypes.find(type => (type.keyword ?? "").length > 0)
                tip.syntaxGroups = SearchSyntax.groups({ typeKeyword: typed?.keyword ?? "", typeName: typed?.name ?? "" })
            }
            tip.popup(info)
        }
    }

    // While the tip is open, a press anywhere in the window closes it and
    // goes on to what it was on (the button itself toggles).
    MouseArea {
        id: outside
        parent: info.Window.contentItem
        anchors.fill: parent
        z: 1000
        enabled: info.open
        acceptedButtons: Qt.AllButtons
        onPressed: (mouse) => {
            if (!info.contains(info.mapFromItem(outside, mouse.x, mouse.y)))
                info.close()
            mouse.accepted = false
        }
    }

    Loader { // made when first wanted; gone with the window (see Main.qml's menu)
        id: tipLoader
        active: false
        sourceComponent: ShortcutTip {
            host: info.host
            onSettingsRequested: {
                info.close()
                info.host.openShortcutSettings()
            }
            onGuideRequested: {
                info.close()
                info.host.openGuide()
            }
            // Added to what is typed, or the whole of it (a path to go into); the caret after it.
            onSyntaxPicked: (example, replace) => {
                info.close()
                const launcher = info.host as Launcher
                const typed = launcher.query.replace(/\s+$/, "")
                launcher.query = replace || typed.length === 0 ? example : typed + " " + example
            }
            onQuickFiltersRequested: {
                const launcher = info.host as Launcher
                info.close()
                launcher.editQuickFilters()
            }
        }
    }

    Connections { // the window hidden: the tip goes too
        target: info.Window.window
        function onVisibleChanged() {
            if (!info.Window.window.visible)
                info.close()
        }
    }
}
