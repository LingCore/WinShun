import QtQuick

// Check box mark for fluent/Toggle.qml, created only when kind === "check".
Text {
    required property var part

    visible: part.kind === "check" && part.lit
    anchors.centerIn: parent
    text: "\uE73E" // CheckMark
    font: part.look ? part.look.glyphFont(Math.round(part.height * 0.6)) : Qt.font({pixelSize: Math.max(1, Math.round(part.height * 0.6))})
    color: part.look ? part.look.accentText : "transparent"
}
