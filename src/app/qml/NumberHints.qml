import QtQuick
import WinShun

// One timer per window; short Ctrl gestures and other chords must not flash the rows.
//
// Letters (GitHub #175, 字母直达, off unless the setting is on): the key
// tapped by itself, down and up within tapMs with nothing else pressed,
// puts a letter on every row in view; the letter then opens (or pastes) its
// row with one hand, also the rows past the ninth. The tap again, Esc or
// any other key puts the numbers back. Which key (`trigger`) and which
// letters (`letters`, digits allowed) are the user's (GitHub #357); Shift+1
// is 1, whatever sign the layout puts there.
//
// 打开即直达 (GitHub #494, #508; `startOnOpen`, off unless set per panel):
// the panel calls opened() as it comes up, and the letters are there as if
// the key had been tapped, once it takes keys (`listening`) with rows to put
// them on (`hasRows`). A key pressed before that means words: the panel opens
// as ever. Esc then closes the panel (`jumpedOnOpen`), the letters being how
// it opened, where after a tap it only puts the numbers back.
// 自动直达延迟 (PR #511, `openDelayMs`, shared by the three panels): above 0,
// the wait starts once the native window is revealed (the panel's root calls
// presented(): App's showLauncher/revealLauncher and uncloakClipboard,
// DialogBarVisibility::reveal, the clipboard display process's own show), once
// per opening. Meanwhile any key newly pressed but the jump key by itself (an
// input method's keys too, which Qt never tells of: OpeningKeys), an input
// method composing, a click (the panels' PointHandler), the keys going
// elsewhere or closing cancel this opening's letters (cancelOpen); a pause
// does not rearm them, and a tap of the jump key brings them at once. 0
// enters as before, with no presentation needed.
Item {
    id: hints

    property string mode: "held"
    property int key: -1
    property bool listening: false
    property bool forceShow: false // show numbers immediately in "held" mode (e.g. clipboard without search box, #936)
    property bool held: false
    property bool ready: false
    // When number keys are off and letter jump is enabled, `mode` ("always" |
    // "held" | "off") previews the rows' letters calmly before the jump key is
    // tapped; tapping `jumpKey` arms `jumping` and switches them to keycaps.
    readonly property int hintKey: key >= 0 ? key : jumpEnabled ? jumpKey : -1
    readonly property bool shown: hintKey >= 0 && !jumping && !picking
                                  && (mode === "always" || (mode === "held" && ((listening && ready) || (forceShow && key >= 0))))
    // Keep opacity warm across armed <-> passive letter toggle in "always" mode
    // so cancelling jump mode swaps badge -> plain letter without blinking out.
    property real hintOpacity: shown || (key < 0 && jumpEnabled && mode === "always" && jumping) ? 1 : 0

    property bool jumpEnabled: false
    property string trigger: "auto" // auto: the number keys' modifier | ctrl | alt | shift
    readonly property int jumpKey: trigger === "ctrl" ? Qt.Key_Control : trigger === "alt" ? Qt.Key_Alt
                                 : trigger === "shift" ? Qt.Key_Shift : key >= 0 ? key : Qt.Key_Control
    readonly property string jumpKeyName: jumpKey === Qt.Key_Alt ? "Alt"
                                        : jumpKey === Qt.Key_Shift ? "Shift" : "Ctrl"
    property bool jumping: false
    property bool startOnOpen: false
    property int openDelayMs: 0 // 自动直达延迟: how long a revealed panel waits for words first
    property bool composing: false // the input method has words not yet in the box
    property bool openPresented: false // this opening's window was revealed (presented())
    property bool openDelayElapsed: true // this opening's wait is over (at once for 0)
    property bool hasRows: true
    property bool openPending: false // opened, the letters still to come
    property bool openWaited: false // keys were available during this opening's wait
    property bool jumpedOnOpen: false // jumping since the panel opened, not since a tap
    // Shift+letter in the search box (GitHub #357): the letters are on the
    // buttons of the row it picked (the current one), not on the rows.
    property bool picking: false
    readonly property bool letterPreview: key < 0 && jumpEnabled && mode !== "off"
                                          && !jumping && !picking && (shown || hintOpacity > 0)
    readonly property bool lettersShown: jumping || letterPreview
    property bool tapArmed: false
    property double tapAt: 0
    readonly property int tapMs: 350
    // The first row's first; the home row unless the user chose others.
    property string letters: "ASDFGHJKLQWERTYUIOPZXCVBNM"

    // The window's own key messages while this opening waits: Qt tells of no key an input
    // method takes, nor of a composition that has no text to show in the box yet (PR #541).
    OpeningKeys {
        window: hints.Window.window
        active: hints.openPending
        trigger: hints.jumpEnabled ? hints.jumpKey : 0
        onTyped: hints.cancelOpen()
    }

    Behavior on hintOpacity { NumberAnimation { duration: hints.shown ? 80 : 60 } }

    function reset() {
        delay.stop()
        held = false
        ready = false
    }
    // The panel came up (its shown): the letters, if it is to open with them.
    function opened() {
        cancelOpen()
        reset()
        leave()
        openWaited = false
        openPresented = false
        openDelayElapsed = openDelayMs <= 0 // zero preserves the existing immediate-entry behavior
        openPending = startOnOpen && !composing
        startOpened()
    }
    // The native window has been revealed, not merely shown while still cloaked.
    function presented() {
        if (!openPending || openPresented)
            return
        openPresented = true
        if (openDelayMs > 0) {
            openDelay.interval = openDelayMs
            openDelay.start()
        } else {
            openDelayElapsed = true
            startOpened()
        }
    }
    function cancelOpen() {
        openDelay.stop()
        openPending = false
    }
    function closed() {
        cancelOpen()
        reset()
        leave()
    }
    function startOpened() {
        if (!openPending || !listening)
            return
        openWaited = true
        if (!jumpEnabled || composing) { // a list without letters, or words already being composed
            cancelOpen()
            return
        }
        if (!hasRows || !openDelayElapsed || tapArmed)
            return
        cancelOpen()
        jumping = true
        jumpedOnOpen = true
    }
    // The letter of the row that many rows after the first in view; "" for none.
    function letterOf(offset: int): string {
        return lettersShown && offset >= 0 && offset < letters.length ? letters[offset] : ""
    }
    // The letter or digit of a key event ("" for none). Qt names a letter's
    // key A–Z in every layout (Russian and Greek too), but with Shift a
    // digit's by its sign ("!"): that one is told by its place on the digit
    // row (scan codes 2–11: 1–9, 0), as SearchKeys.shiftDigit does.
    function charOf(event: KeyEvent): string {
        const key = event.key
        if ((key >= Qt.Key_A && key <= Qt.Key_Z) || (key >= Qt.Key_0 && key <= Qt.Key_9))
            return String.fromCharCode(key)
        const place = event.nativeScanCode
        return place >= 2 && place <= 11 ? String((place - 1) % 10) : ""
    }
    // How many rows after the first in view that key's letter picks; -1: not one of the letters.
    function offsetOf(event): int {
        const c = charOf(event)
        return c.length > 0 ? letters.indexOf(c) : -1
    }
    function press(event) {
        const tapModifier = jumpKey === Qt.Key_Control ? Qt.ControlModifier
                          : jumpKey === Qt.Key_Shift ? Qt.ShiftModifier : Qt.AltModifier
        const tapsJumpKey = jumpEnabled && event.key === jumpKey && (event.modifiers & ~tapModifier) === 0
        // Any key newly pressed but the jump key by itself chooses search for this opening (Shift
        // may be switching the input method's language); a later pause does not rearm it. The
        // repeats of a key held since the panel opened are no typing.
        if (openPending && !event.isAutoRepeat && !tapsJumpKey)
            cancelOpen()
        if (!event.isAutoRepeat) {
            tapArmed = tapsJumpKey && listening
            if (tapArmed)
                tapAt = Date.now()
        }
        if (!listening || mode !== "held" || hintKey < 0 || event.isAutoRepeat)
            return
        if (event.key !== hintKey) {
            reset()
            return
        }
        const modifier = hintKey === Qt.Key_Control ? Qt.ControlModifier
                       : hintKey === Qt.Key_Shift ? Qt.ShiftModifier : Qt.AltModifier
        if ((event.modifiers & ~modifier) !== 0)
            return
        if (!held) {
            held = true
            delay.start()
        }
    }
    function release(event) {
        if (event.isAutoRepeat)
            return
        if (event.key === jumpKey) {
            if (tapArmed && jumpEnabled && listening && Date.now() - tapAt <= tapMs) {
                cancelOpen() // an explicit tap takes precedence over the opening timer
                if (!jumpEnabled || picking) {
                    leave()
                } else {
                    jumping = !jumping
                    jumpedOnOpen = false // tapped into (or out of): Esc only puts the numbers back
                }
            }
            tapArmed = false
        }
        if (event.key === hintKey)
            reset()
        startOpened()
    }
    function leave() {
        jumping = false
        picking = false
        tapArmed = false
        jumpedOnOpen = false
    }
    function pick() {
        jumping = false
        picking = true
    }

    onListeningChanged: {
        reset()
        leave()
        if (!listening && openWaited && (openPresented || openDelayMs <= 0))
            cancelOpen() // a presented panel lost the keys; pre-presentation routing may still change
        startOpened()
    }
    onStartOnOpenChanged: if (!startOnOpen) cancelOpen()
    onComposingChanged: if (composing) cancelOpen()
    onHasRowsChanged: startOpened()
    onModeChanged: reset()
    onKeyChanged: { reset(); leave() }
    onTriggerChanged: { reset(); leave() }
    onLettersChanged: leave()
    onJumpEnabledChanged: { reset(); leave(); startOpened() }

    Timer {
        id: openDelay
        onTriggered: {
            hints.openDelayElapsed = true
            hints.startOpened()
        }
    }

    Timer {
        id: delay
        interval: 180
        onTriggered: hints.ready = hints.held && hints.listening
    }
}
