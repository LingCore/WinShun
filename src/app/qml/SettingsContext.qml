import QtQuick
import WinShun

// What every page of the settings window reads from the window (one for the
// window): the search, where it is, the pages' names; and the two things a
// page asks the window to do (SettingsPage).
QtObject {
    property SettingsSearch search: null
    property real dpr: 1
    property int currentPage: 0
    property int currentTab: 0
    property var pages: []
    property var pageKeywords: []
    property var _components: ({})

    function cachedComponent(file: string): var {
        let comp = _components[file]
        if (!comp) {
            comp = Qt.createComponent(file)
            _components[file] = comp
        }
        return comp
    }

    signal pageMade(int index) // PageSlot's: its page is there
    signal openRequested(var which, var tab)
    signal partRequested(var which, string name)
    // The handler calls change() (SettingsWindow.holdInView).
    signal holdRequested(Item item, var change)
}
