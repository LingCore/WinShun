import QtQuick
import WinShun

// 设置全局快捷键 (GitHub #678), on a result's row or on an app of the home
// row: recording at once, the keys pressed are its shortcut, Backspace takes
// it away, Esc or a click elsewhere leaves it. The launcher's footer says
// what is being set, and why keys were not taken (the box stays for others).
// The window places it (openOn) after Launcher::beginHotkey said yes.
HotkeyRecorder {
    id: box

    required property Launcher launcher
    property var pending: null // keys pressed, saved once the recording ended
    property int row: -1 // the row it stands on; -1: an app of the home row

    signal closed() // put away: the keyboard goes back where it was

    visible: false
    z: 900
    color: Theme.background // it lies over the row
    prompt: hotkey.length > 0 ? qsTr("按新的组合键，退格键去掉") : qsTr("请按下组合键…")
    onRecorded: (keys) => box.pending = keys
    onRecordingChanged: {
        box.launcher.recordingHotkey = recording
        if (!recording && visible)
            Qt.callLater(box.commit)
    }

    function openOn(index, item) {
        box.pending = null
        box.hotkey = box.launcher.hotkeyNow()
        box.row = index
        box.visible = true
        box.placeOn(item)
        box.forceActiveFocus()
    }
    // A row's right end, its name left in sight; under a tile (or an app of
    // the home row), above it where the window ends first.
    function placeOn(item) {
        const onRow = item.nameLeft !== undefined
        const at = item.mapToItem(box.parent, 0, 0)
        const x = onRow ? at.x + item.width - box.width - 12 : at.x + (item.width - box.width) / 2
        const below = at.y + item.height + 2
        const y = onRow ? at.y + (item.height - box.height) / 2
            : below + box.height <= box.parent.height ? below : at.y - box.height - 2
        box.x = Theme.snap(Math.max(8, Math.min(x, box.parent.width - box.width - 8)), box.dpr)
        box.y = Theme.snap(y, box.dpr)
    }
    // The recording ended: keys pressed are saved (and it goes on recording
    // when they cannot be had), else the box is put away.
    function commit() {
        if (!box.visible)
            return
        const keys = box.pending
        box.pending = null
        if (keys !== null && !box.launcher.finishHotkey(keys)) {
            box.forceActiveFocus()
            return
        }
        box.close()
    }
    function close() {
        if (!box.visible)
            return
        box.visible = false
        box.pending = null
        box.launcher.cancelHotkey() // nothing left to cancel once saved
        box.launcher.recordingHotkey = false
        box.closed()
    }
}
