pragma ComponentBehavior: Bound
import QtQuick
import WinShun

Window {
    id: window
    required property Window host
    property QtObject popupHost: null // Clipboard: prepareMenuWindow for DWM border, shadow and corners
    property bool ready: false
    required property rect anchorRect
    required property rect availableArea
    required property var info
    required property UiScale metrics
    readonly property bool hovered: pointer.hovered
    // Text selected in it with the mouse. The window never takes the keys,
    // so the page's Ctrl+C and Enter ask it (GitHub #439).
    readonly property string selectedText: body.selectedText
    function copySelection(): bool { return body.copySelection() }
    property bool wordsShown: true // a picture's words (Clipboard.pictureWords)
    property bool plainByDefault: false // Clipboard.pastePlain
    signal wordsToggled()
    readonly property real rightRoom: availableArea.x + availableArea.width - anchorRect.x - anchorRect.width - 16
    readonly property real leftRoom: anchorRect.x - availableArea.x - 16
    signal copyRequested(string text, bool remember)
    signal openLinkRequested() // a link's 在浏览器中打开

    objectName: "clipboardHoverPreview"
    transientParent: host
    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.WindowDoesNotAcceptFocus
    color: Theme.background
    visible: ready && host.visible
    Component.onCompleted: {
        if (popupHost)
            popupHost.prepareMenuWindow(this)
        ready = true
    }
    // As wide as its text, or a text's look (a formula in it) wholly, within 280 to 480.
    width: Math.ceil(Math.min(Math.max(280, Math.min(480, Math.max(measure.advanceWidth + 32,
                                                                   info.look ? (info.width ?? 0) + 40 : 0))),
                              availableArea.width - 16))
    height: Math.ceil(Math.min(Math.max(80, body.naturalHeight), 480, availableArea.height - 16))
    // Keep the list anchored. Prefer the right, then the left, and clamp on
    // narrow monitors. Vertical placement follows the hovered row.
    x: Math.round(Math.max(availableArea.x + 8, Math.min(
        rightRoom >= width || rightRoom >= leftRoom
            ? anchorRect.x + anchorRect.width + 8 : anchorRect.x - width - 8,
        availableArea.x + availableArea.width - width - 8)))
    y: Math.round(Math.max(availableArea.y + 8, Math.min(anchorRect.y,
        availableArea.y + availableArea.height - height - 8)))

    TextMetrics {
        id: measure
        text: (window.info.fileText ?? window.info.text ?? "").slice(0, 256) // a copied file: by what it says
        font.pixelSize: window.metrics.uiBody
    }
    ClipPreview {
        id: body
        anchors.fill: parent
        anchors.margins: 1
        metrics: window.metrics
        info: window.info
        plainByDefault: window.plainByDefault
        compact: true
        parentTop: 1
        onCopyRequested: (text, remember) => window.copyRequested(text, remember)
        onOpenLinkRequested: window.openLinkRequested()
        wordsShown: window.wordsShown
        onWordsToggled: window.wordsToggled()
    }
    HoverHandler { id: pointer }
    WindowEdge { fill: Theme.background }
}
