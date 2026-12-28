pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// The presenter's ink on one monitor (GitHub #189):
// a transparent, topmost window the size of the monitor, made by
// PresenterHost. What is not ink shows the live desktop; W and K put a
// board beneath the ink of their own. The mouse and keys go to the
// monitor's PresenterScreen, which hands them to its annotation model; the
// laser pointer's trail is this window's own. While the presenter lets the
// mouse through, the host makes the window transparent for input.
Window {
    id: window

    required property Presenter presenter
    required property PresenterScreen screenModel

    readonly property AnnotationModel annot: screenModel.model
    readonly property real dpr: screenModel.dpr
    readonly property real unit: 1 / dpr // image px to logical px
    readonly property int boardKind: screenModel.board
    readonly property bool onBoard: boardKind !== PresenterState.Board.None
    readonly property int boardFadeMs: 120

    // No native caption on entering full screen, as in CaptureOverlay (#893).
    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.CustomizeWindowHint | Qt.WindowStaysOnTopHint
    color: "transparent"
    title: qsTr("演示")

    onActiveChanged: if (active) ink.forceActiveFocus()
    // Asked of `boardKind` itself: `onBoard` may still be the old answer
    // here, and the black board opened from none came up white (GitHub #485).
    onBoardKindChanged: board.show(boardKind)

    Item {
        id: ink

        anchors.fill: parent
        focus: true
        Component.onCompleted: window.screenModel.cursorItem = ink

        Keys.onPressed: (event) => {
            event.accepted = window.screenModel.keyPressed(event.key, event.modifiers, event.isAutoRepeat)
        }
        Keys.onReleased: (event) => {
            if (!event.isAutoRepeat)
                window.screenModel.keyReleased(event.key)
        }

        AnnotationCanvas { // the ink on the desktop
            anchors.fill: parent
            model: window.screenModel.desk
            sparse: true
            live: true
            scaleX: window.unit
            scaleY: window.unit
        }

        Rectangle { // the board
            id: board
            // The last board shown: it fades out in its own colour.
            property int kind: PresenterState.Board.White
            function show(wanted: int) {
                if (wanted !== PresenterState.Board.None)
                    kind = wanted
            }
            Component.onCompleted: show(window.boardKind) // made with a board open already
            anchors.fill: parent
            color: kind === PresenterState.Board.Black ? window.presenter.blackBoardColor : window.presenter.whiteBoardColor
            opacity: window.onBoard ? 1 : 0
            visible: opacity > 0 // the opacity itself animates (an animator would leave it at its end)
            Behavior on opacity { NumberAnimation { duration: window.boardFadeMs; easing.type: Easing.OutCubic } }
        }

        AnnotationCanvas { // the ink on the board
            anchors.fill: parent
            model: window.screenModel.boardModel
            visible: window.onBoard && model !== null
            sparse: true
            live: true
            scaleX: window.unit
            scaleY: window.unit
        }

        MouseArea { // beneath the text box and the number box: their presses stay with them
            anchors.fill: parent
            hoverEnabled: true
            acceptedButtons: Qt.LeftButton | Qt.RightButton
            onPressed: (m) => {
                window.screenModel.mousePressed(m.x, m.y, m.button, m.modifiers)
                if (m.button === Qt.LeftButton && window.presenter.laser)
                    laser.press(m.x, m.y)
            }
            onPositionChanged: (m) => {
                window.screenModel.mouseMoved(m.x, m.y, m.modifiers)
                laser.move(m.x, m.y)
            }
            onReleased: (m) => {
                window.screenModel.mouseReleased(m.x, m.y, m.button)
                if (m.button === Qt.LeftButton)
                    laser.release()
            }
            onDoubleClicked: (m) => {
                if (m.button === Qt.LeftButton)
                    window.screenModel.mouseDoubleClicked(m.x, m.y)
            }
            onWheel: (w) => {
                window.screenModel.wheeled(w.angleDelta.y !== 0 ? w.angleDelta.y : w.angleDelta.x)
                w.accepted = true
            }
        }

        AnnotateObjects { // the selected objects' handles, the text box, the number box
            anchors.fill: parent
            annot: window.annot
            keyTarget: ink
            sx: window.unit
            sy: window.unit
            dpr: window.dpr
            onKeyForwarded: (key, modifiers) => window.screenModel.keyPressed(key, modifiers)
        }

        LaserTrail {
            id: laser
            color: window.presenter.laserColor
            lineWidth: window.presenter.laserWidth
        }
    }

    Connections {
        target: window.presenter
        function onModeChanged() {
            if (window.presenter.mode !== PresenterState.Mode.Draw)
                laser.clear()
        }
    }
}
