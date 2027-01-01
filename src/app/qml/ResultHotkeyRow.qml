import QtQuick
import WinShun

SettingRow {
    id: row
    required property string recorderName
    required property string hotkey
    property string error: ""
    readonly property bool recording: recorder.recording
    signal recorded(string key)
    function stop() { recorder.stop() }

    values: [row.hotkey]
    HotkeyRecorder {
        id: recorder
        objectName: row.recorderName
        hotkey: row.hotkey
        previewShortcut: true
        placeholder: qsTranslate("SettingsWindow", "未设置")
        onRecorded: key => row.recorded(key)
    }

    bodyShown: row.error.length > 0
    body: Text {
        objectName: row.recorderName + "Error"
        width: parent.width
        text: row.error
        color: Theme.danger
        font.pixelSize: Theme.fontCaption
        wrapMode: Text.Wrap
    }
}
