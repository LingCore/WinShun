pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// Gestures for program groups and single programs (GitHub #826): groups and
// individual programs on the left, the chosen group's members (or the chosen
// program's group memberships) plus its gestures and wheel on the right.
Item {
    id: page

    required property GestureEditor editor
    required property ActionPicker picker
    required property ProgramPicker programPicker
    property real dpr: Screen.devicePixelRatio
    property Flickable flick: null
    property string program // selected scope ("group:<id>" or "<app>.exe")
    property bool creatingGroup: false

    readonly property int currentPage: -1
    readonly property int currentTab: 0
    readonly property var groups: editor.groups
    readonly property var programs: editor.programs

    readonly property var currentGroup: {
        for (const g of groups) {
            if (g.scope === program)
                return g
        }
        if (program.length > 0) {
            for (const entry of programs) {
                if (entry.name === program)
                    return null
            }
        }
        return groups.length > 0 ? groups[0] : null
    }

    readonly property var currentProgram: {
        if (currentGroup !== null)
            return null
        for (const entry of programs) {
            if (entry.name === program)
                return entry
        }
        return programs.length > 0 ? programs[0] : null
    }

    readonly property string current: currentGroup !== null ? currentGroup.scope
                                    : currentProgram !== null ? currentProgram.name : ""

    implicitHeight: Math.max(left.implicitHeight, right.implicitHeight)
    width: parent ? parent.width : 0

    Column {
        id: left
        x: 0
        width: 216
        spacing: 16
        readonly property int currentPage: -1
        readonly property int currentTab: 0

        SettingsSection {
            id: groupListSection
            width: parent.width
            title: qsTr("程序分组")
            glyph: "ph:folders"

            Repeater {
                model: page.groups

                delegate: Item {
                    id: groupEntry

                    required property var modelData
                    required property int index
                    readonly property bool selected: modelData.scope === page.current
                    readonly property real edge: Theme.edge(page.dpr)

                    objectName: "groupEntry_" + groupEntry.index
                    width: parent.width
                    height: Theme.snap(48, page.dpr)
                    Accessible.role: Accessible.ListItem
                    Accessible.name: modelData.name

                    Hook {
                        x: groupEntry.edge
                        width: parent.width - 2 * groupEntry.edge
                        height: groupEntry.edge
                        part: groupEntry.y > 0 ? Theme.separator : null
                        extra: ({ card: true })
                        orientation: Qt.Horizontal
                        dpr: page.dpr
                    }
                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: 4
                        radius: Theme.controlRadius
                        color: groupEntry.selected ? Theme.navSelected : groupPick.containsMouse ? Theme.navHover : "transparent"
                    }
                    Rectangle {
                        visible: groupEntry.selected
                        x: 4
                        y: Theme.snap((parent.height - height) / 2, page.dpr)
                        width: 3
                        height: 16
                        radius: Theme.lineRadius
                        color: Theme.accent
                    }
                    Glyph {
                        x: 16
                        anchors.verticalCenter: parent.verticalCenter
                        glyph: "ph:folders"
                        size: 20
                        color: groupEntry.selected ? Theme.text : Theme.subtext
                    }
                    Column {
                        anchors.left: parent.left
                        anchors.leftMargin: 44
                        anchors.right: parent.right
                        anchors.rightMargin: 36
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 2

                        Text {
                            width: parent.width
                            text: groupEntry.modelData.name
                            elide: Text.ElideRight
                            color: Theme.text
                            font.pixelSize: Theme.fontBody
                            font.weight: groupEntry.selected ? Theme.fontStrong : Font.Normal
                        }
                        Text {
                            width: parent.width
                            text: groupEntry.modelData.apps.length > 0
                                ? qsTr("%1 个程序 · %2 个手势").arg(groupEntry.modelData.apps.length).arg(groupEntry.modelData.count)
                                : groupEntry.modelData.count > 0
                                    ? qsTr("还没有程序 · %1 个手势").arg(groupEntry.modelData.count)
                                    : qsTr("还没有程序")
                            elide: Text.ElideRight
                            color: Theme.subtext
                            font.pixelSize: Theme.fontCaption - 2
                        }
                    }
                    MouseArea {
                        id: groupPick
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            page.creatingGroup = false
                            page.program = groupEntry.modelData.scope
                        }
                    }
                    Item {
                        anchors.right: parent.right
                        anchors.rightMargin: 8
                        y: Theme.snap((parent.height - height) / 2, page.dpr)
                        width: 24
                        height: 24
                        visible: groupPick.containsMouse || dropGroupArea.containsMouse

                        Hook {
                            id: dropGroupPart
                            anchors.fill: parent
                            part: Theme.keySurface
                            hovered: dropGroupArea.containsMouse
                            pressed: dropGroupArea.pressed
                            flat: true
                            corner: Theme.smallControlRadius
                            role: "toolbar"
                            dpr: page.dpr
                        }
                        Glyph {
                            anchors.centerIn: parent
                            anchors.verticalCenterOffset: dropGroupPart.out("contentOffsetY", 0)
                            glyph: "ph:x"
                            size: 14
                            color: dropGroupArea.containsMouse ? Theme.danger : Theme.subtext
                        }
                        MouseArea {
                            id: dropGroupArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: page.editor.removeGroup(groupEntry.modelData.id)
                        }
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("删除这个分组")
                    }
                }
            }
            Item {
                width: parent.width
                height: Theme.snap(48, page.dpr)
                visible: page.groups.length === 0

                Text {
                    anchors.centerIn: parent
                    width: parent.width - 32
                    horizontalAlignment: Text.AlignHCenter
                    text: qsTr("还没有分组")
                    color: Theme.subtext
                    font.pixelSize: Theme.fontBody
                    elide: Text.ElideRight
                }
            }
            Item {
                width: parent.width
                height: Theme.snap(56, page.dpr)

                Hook {
                    x: Theme.edge(page.dpr)
                    width: parent.width - 2 * Theme.edge(page.dpr)
                    height: Theme.edge(page.dpr)
                    part: Theme.separator
                    extra: ({ card: true })
                    orientation: Qt.Horizontal
                    dpr: page.dpr
                }
                FlatButton {
                    id: addGroupButton
                    objectName: "addGroupButton"
                    visible: !page.creatingGroup
                    anchors.centerIn: parent
                    width: parent.width - 24
                    height: 32
                    dpr: page.dpr
                    glyph: "ph:plus"
                    text: qsTr("新建分组")
                    onClicked: {
                        newGroupInput.text = ""
                        page.creatingGroup = true
                        Qt.callLater(() => newGroupInput.takeFocus())
                    }
                }
                Row {
                    visible: page.creatingGroup
                    anchors.centerIn: parent
                    width: parent.width - 24
                    spacing: 6

                    function createNow() {
                        const scope = page.editor.addGroup(newGroupInput.text)
                        if (scope.length === 0)
                            return
                        page.program = scope
                        page.creatingGroup = false
                    }

                    InputBox {
                        id: newGroupInput
                        objectName: "newGroupInput"
                        width: parent.width - confirmGroup.width - parent.spacing
                        height: 32
                        maximumLength: 32
                        dpr: page.dpr
                        placeholder: qsTr("分组名，如 浏览器")
                        onAccepted: parent.createNow()
                        Keys.onEscapePressed: (event) => {
                            page.creatingGroup = false
                            event.accepted = true
                        }
                    }
                    FlatButton {
                        id: confirmGroup
                        objectName: "confirmGroupButton"
                        width: 32
                        height: 32
                        dpr: page.dpr
                        glyph: "ph:check"
                        highlighted: true
                        enabled: newGroupInput.text.trim().length > 0
                        Accessible.name: qsTr("确定新建分组")
                        onClicked: parent.createNow()
                    }
                }
            }
        }

        SettingsSection {
            id: programListSection
            width: parent.width
            title: qsTr("单个程序")
            glyph: "ph:app-window"

            Repeater {
                model: page.programs

                delegate: Item {
                    id: entry

                    required property var modelData
                    required property int index
                    readonly property bool selected: modelData.name === page.current
                    readonly property real edge: Theme.edge(page.dpr)

                    objectName: "programEntry_" + entry.index
                    width: parent.width
                    height: Theme.snap(48, page.dpr)
                    Accessible.role: Accessible.ListItem
                    Accessible.name: modelData.name

                    Hook {
                        x: entry.edge
                        width: parent.width - 2 * entry.edge
                        height: entry.edge
                        part: entry.y > 0 ? Theme.separator : null
                        extra: ({ card: true })
                        orientation: Qt.Horizontal
                        dpr: page.dpr
                    }
                    Rectangle { // the one chosen, as the settings' own list marks its category
                        anchors.fill: parent
                        anchors.margins: 4
                        radius: Theme.controlRadius
                        color: entry.selected ? Theme.navSelected : pick.containsMouse ? Theme.navHover : "transparent"
                    }
                    Rectangle {
                        visible: entry.selected
                        x: 4
                        y: Theme.snap((parent.height - height) / 2, page.dpr)
                        width: 3
                        height: 16
                        radius: Theme.lineRadius
                        color: Theme.accent
                    }
                    Glyph {
                        x: 16
                        anchors.verticalCenter: parent.verticalCenter
                        glyph: "ph:app-window"
                        size: 20
                        color: entry.selected ? Theme.text : Theme.subtext
                    }
                    Column {
                        anchors.left: parent.left
                        anchors.leftMargin: 44
                        anchors.right: parent.right
                        anchors.rightMargin: 36
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 2

                        Text {
                            width: parent.width
                            text: entry.modelData.name
                            elide: Text.ElideRight
                            color: Theme.text
                            font.pixelSize: Theme.fontBody
                            font.weight: entry.selected ? Theme.fontStrong : Font.Normal
                        }
                        Text {
                            width: parent.width
                            text: entry.modelData.count > 0 ? qsTr("%1 个手势").arg(entry.modelData.count) : qsTr("还没有手势")
                            elide: Text.ElideRight
                            color: Theme.subtext
                            font.pixelSize: Theme.fontCaption - 2
                        }
                    }
                    MouseArea {
                        id: pick
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            page.creatingGroup = false
                            page.program = entry.modelData.name
                        }
                    }
                    Item { // drop the program's gestures: shown while the pointer is on the row
                        anchors.right: parent.right
                        anchors.rightMargin: 8
                        y: Theme.snap((parent.height - height) / 2, page.dpr)
                        width: 24
                        height: 24
                        visible: pick.containsMouse || dropArea.containsMouse

                        Hook {
                            id: dropPart
                            anchors.fill: parent
                            part: Theme.keySurface
                            hovered: dropArea.containsMouse
                            pressed: dropArea.pressed
                            flat: true
                            corner: Theme.smallControlRadius
                            role: "toolbar"
                            dpr: page.dpr
                        }
                        Glyph {
                            anchors.centerIn: parent
                            anchors.verticalCenterOffset: dropPart.out("contentOffsetY", 0)
                            glyph: "ph:x"
                            size: 14
                            color: dropArea.containsMouse ? Theme.danger : Theme.subtext
                        }
                        MouseArea {
                            id: dropArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: page.editor.removeProgram(entry.modelData.name)
                        }
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("不再给这个程序单独设手势")
                    }
                }
            }
            Item { // no program yet
                width: parent.width
                height: Theme.snap(48, page.dpr)
                visible: page.programs.length === 0

                Text {
                    anchors.centerIn: parent
                    width: parent.width - 32
                    horizontalAlignment: Text.AlignHCenter
                    text: qsTr("还没有程序")
                    color: Theme.subtext
                    font.pixelSize: Theme.fontBody
                    elide: Text.ElideRight
                }
            }
            Item { // add one
                width: parent.width
                height: Theme.snap(56, page.dpr)

                Hook {
                    x: Theme.edge(page.dpr)
                    width: parent.width - 2 * Theme.edge(page.dpr)
                    height: Theme.edge(page.dpr)
                    part: Theme.separator
                    extra: ({ card: true })
                    orientation: Qt.Horizontal
                    dpr: page.dpr
                }
                FlatButton {
                    id: addButton
                    objectName: "addProgramButton"
                    anchors.centerIn: parent
                    width: parent.width - 24
                    height: 32
                    dpr: page.dpr
                    glyph: "ph:plus"
                    text: qsTr("添加程序")
                    onClicked: page.programPicker.ask(addButton, page.programs.map(entry => entry.name), (name) => {
                        page.creatingGroup = false
                        page.program = page.editor.addProgram(name)
                    })
                }
            }
        }
    }

    Column {
        id: right
        x: left.width + 16
        width: parent.width - x
        spacing: 20
        // The column its sections read (see SettingsSection.qml).
        readonly property int currentPage: -1
        readonly property int currentTab: 0

        SettingsSection {
            id: groupSection
            objectName: "groupSection"
            width: parent.width
            visible: page.currentGroup !== null
            title: qsTr("分组设置")
            glyph: "ph:folders"

            SettingRow {
                title: qsTr("分组名称")

                InputBox {
                    id: groupNameInput
                    objectName: "groupNameInput"
                    width: Math.min(180, Math.max(120, Math.floor(right.width * 0.48)))
                    height: 32
                    maximumLength: 32
                    dpr: page.dpr
                    text: page.currentGroup ? page.currentGroup.name : ""

                    function commit() {
                        if (!page.currentGroup)
                            return
                        const trimmed = text.trim()
                        if (trimmed.length === 0) {
                            text = page.currentGroup.name
                            return
                        }
                        page.editor.renameGroup(page.currentGroup.id, trimmed)
                    }

                    onAccepted: commit()
                    onEditingFinished: commit()
                }
            }

            SettingRow {
                title: qsTr("分组里的程序")
                description: qsTr("里面的程序共用下面的手势；单个程序里设了同一个手势时，以单个程序为准")
                stackControl: addGroupAppButton.implicitWidth > controlRoom * 0.42

                FlatButton {
                    id: addGroupAppButton
                    objectName: "addGroupAppButton"
                    dpr: page.dpr
                    glyph: "ph:plus"
                    text: qsTr("添加程序")
                    onClicked: {
                        if (!page.currentGroup)
                            return
                        page.programPicker.ask(addGroupAppButton, page.currentGroup.apps, (name) => {
                            if (page.currentGroup)
                                page.editor.addAppToGroup(page.currentGroup.id, name)
                        })
                    }
                }

                body: Flow {
                    width: parent.width
                    spacing: 8

                    Repeater {
                        model: page.currentGroup ? page.currentGroup.apps : []

                        delegate: Chip {
                            required property string modelData

                            text: modelData
                            onRemoveClicked: {
                                if (page.currentGroup)
                                    page.editor.removeAppFromGroup(page.currentGroup.id, modelData)
                            }
                        }
                    }
                    Text {
                        visible: !page.currentGroup || page.currentGroup.apps.length === 0
                        height: 32
                        verticalAlignment: Text.AlignVCenter
                        text: qsTr("还没有程序，点右上角添加")
                        color: Theme.faint
                        font.pixelSize: Theme.fontCaption
                    }
                }
            }
        }

        SettingsSection {
            id: membershipSection
            objectName: "membershipSection"
            width: parent.width
            visible: page.currentProgram !== null && page.currentProgram.groupRefs.length > 0
            title: qsTr("所属分组")
            glyph: "ph:folders"

            SettingRow {
                title: qsTr("同时使用以下分组的手势")
                description: qsTr("这里设的相同手势会优先覆盖分组；设成“什么都不做”可在这个程序里单独关掉分组手势")

                body: Flow {
                    width: parent.width
                    spacing: 8

                    Repeater {
                        model: page.currentProgram ? page.currentProgram.groupRefs : []

                        delegate: FlatButton {
                            required property var modelData

                            dpr: page.dpr
                            implicitHeight: 28
                            fontSize: Theme.fontCaption
                            glyphSize: 14
                            glyph: "ph:folders"
                            text: modelData.name
                            onClicked: page.program = modelData.scope
                        }
                    }
                }
            }
        }

        Loader {
            id: list
            width: parent.width
            active: page.current.length > 0
            visible: active

            sourceComponent: GestureList {
                editor: page.editor
                picker: page.picker
                mode: 2
                app: page.current
                isGroup: page.currentGroup !== null
                dpr: page.dpr
                flick: page.flick
            }
        }

        SettingsSection {
            id: empty
            width: parent.width
            visible: page.current.length === 0
            title: qsTr("程序或分组里的手势")
            glyph: "ph:hand-pointing"
            note: qsTr("可以给同类程序新建分组统一设置手势，也可以给单个程序单独设置。先在左边新建分组或添加程序")
        }
    }
}
