import QtQuick

// lcstp.com's frame round the item it fills: an edge one cell wide outside
// it, the corner cells left out, and a hard shadow `off` cells down and
// right. `u` is the cell, whole device pixels (DonateCard.u).
Item {
    id: frame

    property real u: 2
    property color face
    property color edge
    property color drop: "transparent"
    property int off: 3

    anchors.fill: parent

    Rectangle { x: frame.off * frame.u; y: x; width: frame.width; height: frame.height; color: frame.drop }
    Rectangle { y: -frame.u; width: frame.width; height: frame.u; color: frame.edge }
    Rectangle { y: frame.height; width: frame.width; height: frame.u; color: frame.edge }
    Rectangle { x: -frame.u; width: frame.u; height: frame.height; color: frame.edge }
    Rectangle { x: frame.width; width: frame.u; height: frame.height; color: frame.edge }
    Rectangle { anchors.fill: parent; color: frame.face }
}
