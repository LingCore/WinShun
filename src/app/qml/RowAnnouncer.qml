import QtQuick

// For screen readers: says aloud the row a list's keyboard comes to, the
// keyboard staying in a search box (the rows never take the focus). Said once
// the row settles, so a held ↓ or a burst of typing is one announcement, not
// one per row passed; said too when the keyboard comes (what Enter would take).
Timer {
    required property ListView view
    // The keyboard is on the view's window, or routed to it.
    property bool listening: false
    readonly property Item row: view.currentItem
    property string said // the row last said ("index\nname"): not said again while it stays

    interval: 120
    onRowChanged: restart()
    onListeningChanged: {
        said = ""
        if (listening)
            restart()
    }
    onTriggered: {
        const name = row ? row.Accessible.name : ""
        const which = view.currentIndex + "\n" + name
        if (!listening || name.length === 0 || which === said)
            return
        said = which
        view.Accessible.announce(name)
    }
}
