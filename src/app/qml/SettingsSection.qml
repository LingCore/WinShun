import QtQuick
import WinShun

// A card holding SettingRows, with an optional title and note above it.
//
// It shows while its page and its tab on that page are the current ones;
// while the settings are searched, while some of its rows fit the words,
// whatever its tab, the first such section of a page under the page's
// name. Both come from the column of pages in the settings window: search,
// currentPage, currentTab, pages, pageKeywords, openPage().
Column {
    id: section

    property string title
    property string glyph: ""
    property string note
    property int page: -1 // the index into the window's pages
    property int tab: 0 // the index into its page's tabs, on a page that has them
    property bool shown: true // false: away on its tab too (nothing in it applies now)
    default property alias rows: card.data

    // The column of pages in the settings window (see above).
    readonly property var column: parent
    readonly property var host: column && column.host !== undefined ? column.host : null
    readonly property var cardSeparatorExtra: ({ card: true })
    readonly property SettingsSearch search: column && column.search !== undefined ? column.search : null
    readonly property bool searching: search !== null && search.active
    readonly property var pageInfo: column && column.pages !== undefined ? column.pages[page] ?? null : null
    // What its rows are found by besides their own words: the page's title and
    // the other words people look for it by, the section's title.
    readonly property var contextWords: {
        const words = pageInfo ? [pageInfo.title] : []
        if (pageInfo && column.pageKeywords !== undefined)
            words.push(...(column.pageKeywords[page] ?? "").split(";").filter(word => word.length > 0))
        if (title.length > 0)
            words.push(title)
        return words
    }
    // The window's device pixel ratio, for this section and its rows: one
    // Screen attached object for all of them (GitHub #111; docs/pitfalls.md).
    readonly property real dpr: column && column.dpr !== undefined ? column.dpr : Screen.devicePixelRatio
    // Its rows on show while searching.
    readonly property int found: searching && search.total >= 0 ? search.sectionCount(section) : 0
    // While searching: the first section of its page on show, which carries the page's name.
    readonly property bool leads: {
        if (!searching || found === 0 || !parent)
            return false
        const siblings = parent.children
        for (let i = 0; i < siblings.length; ++i) {
            const other = siblings[i]
            if (other === section)
                return true
            if (other.page === page && other.visible)
                return false
        }
        return true
    }

    // Lays out the rows now rather than before the next frame, for a
    // position to be read right after they changed.
    function layoutNow() {
        for (let i = 0; i < card.children.length; ++i) {
            const child = card.children[i]
            if (child && child.visible && child.layoutNow)
                child.layoutNow()
        }
        card.forceLayout()
        section.forceLayout()
    }

    // Searching: not before the results above it are there (SettingsSearch.waiting).
    visible: searching ? found > 0 && (search.waiting < 0 || page < search.waiting)
                       : shown && !!column && column.currentPage === page && column.currentTab === tab
    spacing: 8
    // One element for UI Automation (screen readers, input methods, assistants
    // that read the window in front): a section away on another page or tab is
    // then a single invisible one that Qt skips whole, not every text in it
    // loose under the window, each walked past (docs/pitfalls.md, “设置窗口在前台时卡”).
    Accessible.role: Accessible.Grouping
    Accessible.name: title.length > 0 ? title : (pageInfo?.title ?? "")

    property Item leadHeader: null
    onLeadsChanged: {
        if (leads && !leadHeader) {
            const comp = section.host ? section.host.cachedComponent("SettingsSectionLead.qml")
                                      : Qt.createComponent("SettingsSectionLead.qml")
            leadHeader = comp.createObject(leadSlot, { section: section }) as Item
        }
    }

    Item { // the page's name over its results (content created only while searching)
        id: leadSlot
        visible: section.leads
        width: parent.width
        height: 32
    }

    Item {
        visible: section.title.length > 0
        width: parent.width
        height: 26

        Row {
            x: 0 // the icon's container on the card's edge
            anchors.verticalCenter: parent.verticalCenter
            spacing: 8

            Glyph {
                id: sectionGlyph
                visible: section.glyph.length > 0
                anchors.verticalCenter: parent.verticalCenter
                glyph: section.glyph
                size: 16
                color: Theme.accent
            }

            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: section.title
                color: Theme.text
                font.pixelSize: Theme.fontBody
                font.weight: Theme.fontStrong
            }
        }
    }

    Text {
        width: parent.width
        visible: section.note.length > 0
        text: section.note
        color: Theme.subtext
        font.pixelSize: Theme.fontCaption
        wrapMode: Text.Wrap
    }

    Item {
        width: parent.width
        height: Theme.snap(card.implicitHeight, section.dpr) // whole device pixels: the bottom edge as crisp as the top

        Hook { // the style's card (Theme.cardPart): fill and 1 px edge
            lazy: true
            anchors.fill: parent
            part: Theme.cardPart
            dpr: section.dpr
        }

        Column {
            id: card

            readonly property Item section: parent.parent // what its rows read: this section

            width: parent.width
        }
    }
}
