import QtQuick
import WinShun

// Changing a favorite in the settings (收藏夹): its name and its keyword,
// and its place in the list for the keyboard (上移, 下移; the mouse drags the
// grip). FavoritesSettings checks and saves it, or says what is wrong. Enter
// saves, Esc puts it away. A shortcut (a command that presses keys,
// KeyChord.h) has its keys recorded instead of a command line; a web
// address (添加网址) has the address in place of one.
Item {
    id: form
    property real dpr: Screen.devicePixelRatio // the window's, passed by a host that has it (GitHub #111)
    objectName: "favoriteForm"

    required property FavoritesSettings favorites
    required property int index
    required property var favorite // as FavoritesSettings.items has it
    required property int count // of favorites
    property int prevTarget: index - 1
    property int nextTarget: index + 1
    // What was typed and not saved yet, {name, keyword}, when the form is
    // made again (moved with 上移, the list redone): null for none.
    property var draft: null
    property string error
    property bool ready: false // the fields filled in
    property string iconData
    property bool silent: false // 静默执行, 以管理员身份运行 (GitHub #112)
    property bool administrator: false
    property bool searchFiles: false // the words after the keyword find files for {query} (GitHub #319)
    property bool fileMenu: false // in Explorer's menu on a file or a folder, which {query} gets (GitHub #61)
    property int iconRequest: 0
    readonly property bool iconLoading: iconRequest > 0
    property string previewCommand
    property string previewDirectory
    readonly property bool command: favorite.kind === "command"
    readonly property bool pressesKeys: command && (favorite.pressesKeys ?? false)
    readonly property bool web: command && (favorite.web ?? false)
    readonly property bool runsCommand: command && !pressesKeys && !web // a command line, its folder and options
    // The address typed, as it would be kept ("zhihu.com" with https://); empty: not one yet.
    readonly property string address: web ? form.favorites.addressFrom(addressField.text) : ""
    // Its page's title once read: what an empty name becomes.
    property string pageTitle
    property string titleOf // the address pageTitle is the title of
    // A shortcut's keys, as KeyChord writes them ("Ctrl+Shift+N").
    property string keys
    property string groupId
    property bool creatingGroup: false
    property string groupError
    // Its own shortcut that works anywhere (GitHub #619): in force once
    // recorded, not with 保存. Why it was not taken (another favorite's keys).
    property string hotkeyError
    readonly property bool takesHotkey: form.index >= 0 && !form.pressesKeys
    // The drop pie (拖文件时按 ` 键) is on: a folder's form shows how the pie
    // will write its name when it gets shortened.
    property bool dropPie: false
    readonly property string pieName: dropPie && (favorite.kind === "folder" || favorite.kind === "place")
                                      ? (nameField.text.trim().length > 0 ? nameField.text : favorite.ownName).trim()
                                      : ""
    readonly property string pieLabel: pieName.length > 0 ? DropPieText.label(pieName) : ""
    readonly property var groupOptions: {
        const list = [{ id: "", name: qsTr("未分组") }]
        const groups = form.favorites ? form.favorites.groups : []
        for (let i = 0; i < groups.length; ++i)
            list.push({ id: groups[i].id, name: groups[i].name })
        return list
    }
    readonly property int selectedGroupIndex: {
        for (let i = 0; i < groupOptions.length; ++i) {
            if (groupOptions[i].id === form.groupId)
                return i
        }
        return 0
    }

    signal finished()
    signal edited(string name, string keyword, string commandLine, string directory, string icon, bool silent, bool administrator, bool searchFiles, bool fileMenu, string keys, string groupId)
    signal moveRequested(int to) // 上移 or 下移: the form goes with it

    function save() {
        if (form.iconLoading)
            return
        form.error = form.pressesKeys
            ? form.favorites.saveKeys(form.index, nameField.text, keywordField.text, form.keys, form.iconData, form.groupId)
            : form.web
            ? form.favorites.saveAddress(form.index, nameField.text.trim().length > 0 || form.titleOf !== form.address
                                                     ? nameField.text : form.pageTitle,
                                         keywordField.text, addressField.text, form.iconData, form.groupId)
            : form.command
            ? form.favorites.saveCommand(form.index, nameField.text, keywordField.text, commandField.text, directoryField.text, form.iconData, form.silent, form.administrator, form.searchFiles, form.fileMenu, form.groupId)
            : form.favorites.save(form.index, nameField.text, keywordField.text, form.groupId)
        if (form.error.length === 0)
            form.finished()
    }

    function commitNewGroup() {
        const text = newGroupInput.text.trim()
        const err = form.favorites.createGroup(text, false)
        if (err.length > 0) {
            form.groupError = err
            return
        }
        const createdId = form.favorites.groupIdByName(text)
        form.groupError = ""
        form.creatingGroup = false
        newGroupInput.text = ""
        if (createdId.length > 0)
            form.groupId = createdId
    }

    function changed() {
        error = ""
        if (ready)
            edited(nameField.text, keywordField.text, form.web ? addressField.text : commandField.text, directoryField.text, form.iconData, form.silent, form.administrator, form.searchFiles, form.fileMenu, form.keys, form.groupId)
    }

    onKeysChanged: form.changed()
    onGroupIdChanged: form.changed()
    onIconDataChanged: form.changed()
    onSilentChanged: form.changed()
    onAdministratorChanged: form.changed()
    onSearchFilesChanged: form.changed()
    onFileMenuChanged: form.changed()

    Timer {
        id: previewDelay
        interval: 250
        onTriggered: {
            form.previewCommand = commandField.text
            form.previewDirectory = directoryField.text
        }
    }

    // Once the address settles (typed, or pasted), the page's title and icon.
    Timer {
        id: addressDelay
        interval: 600
        onTriggered: {
            form.previewCommand = form.address
            if (form.address.length > 0 && form.address !== form.titleOf
                    && (form.index < 0 || form.address !== form.favorite.command))
                form.favorites.lookUpTitle(form.address)
        }
    }

    Connections {
        target: form.favorites
        function onTitleRead(url, title) {
            if (url === form.address) {
                form.titleOf = url
                form.pageTitle = title
            }
        }
        function onCommandIconReady(request, icon, error) {
            if (request !== form.iconRequest)
                return
            form.iconRequest = 0
            if (error.length > 0) {
                form.error = error
            } else {
                form.error = ""
                form.iconData = icon
            }
        }
    }

    implicitHeight: fields.implicitHeight + 28
    Keys.onEscapePressed: form.finished()
    Component.onCompleted: {
        nameField.text = form.draft ? form.draft.name : !form.command && form.favorite.name === form.favorite.ownName ? "" : form.favorite.name
        keywordField.text = form.draft ? form.draft.keyword : form.favorite.keyword
        commandField.text = form.pressesKeys || form.web ? "" : form.draft ? form.draft.commandLine ?? "" : form.favorite.command ?? ""
        addressField.text = !form.web ? "" : form.draft ? form.draft.commandLine ?? "" : form.favorite.command ?? ""
        directoryField.text = form.draft ? form.draft.directory ?? "" : form.favorite.workingDirectory ?? ""
        form.keys = form.draft ? form.draft.keys ?? "" : form.favorite.keys ?? ""
        const defaultGroup = form.index < 0 && form.favorites.selectedGroup.length > 0
            && form.favorites.selectedGroup !== form.favorites.ungroupedKey ? form.favorites.selectedGroup : ""
        form.groupId = form.draft ? form.draft.groupId ?? "" : (form.favorite.group ?? defaultGroup)
        form.iconData = form.draft ? form.draft.icon ?? "" : form.favorite.commandIcon ?? ""
        form.silent = form.draft ? form.draft.silent ?? false : form.favorite.silent ?? false
        form.administrator = form.draft ? form.draft.administrator ?? false : form.favorite.administrator ?? false
        form.searchFiles = form.draft ? form.draft.searchFiles ?? false : form.favorite.searchFiles ?? false
        form.fileMenu = form.draft ? form.draft.fileMenu ?? false : form.favorite.fileMenu ?? false
        // A shortcut's icon: the keyboard.
        form.previewCommand = form.pressesKeys ? "winshun:keys/" : form.web ? form.address : commandField.text
        form.previewDirectory = directoryField.text
        form.ready = true
        if (form.web && form.index < 0)
            addressField.takeFocus()
        else
            nameField.takeFocus()
    }

    // A box with its label above and, if any, a hint below.
    component Field: Column {
        id: field

        property string label
        property string hint
        property alias text: box.text
        property alias placeholder: box.placeholder

        signal accepted()

        function takeFocus() { box.takeFocus() }

        spacing: 6

        Text {
            text: field.label
            color: Theme.text
            font.pixelSize: Theme.fontCaption
        }
        InputBox {
            dpr: form.dpr
            id: box
            width: field.width
            onAccepted: field.accepted()
        }
        Text {
            visible: field.hint.length > 0
            width: field.width
            text: field.hint
            color: Theme.subtext
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
            lineHeight: 1.15
        }
    }

    // A switch with its label and what it does beneath.
    component Option: Row {
        id: option

        property string label
        property string hint
        property alias checked: toggle.checked
        signal toggled(bool on)

        spacing: 12

        ToggleSwitch {
            dpr: form.dpr
            id: toggle
            word: false
            anchors.verticalCenter: parent.verticalCenter
            Accessible.name: option.label
            onToggled: (on) => option.toggled(on)
        }
        Column {
            width: option.width - toggle.width - option.spacing
            spacing: 2

            Text {
                width: parent.width
                text: option.label
                color: Theme.text
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.Wrap
            }
            Text {
                width: parent.width
                text: option.hint
                color: Theme.subtext
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.Wrap
                lineHeight: 1.15
            }
        }
    }

    Rectangle { // sets the form apart from the rows around it
        anchors.fill: parent
        anchors.margins: 1
        radius: Theme.smallControlRadius
        color: Theme.navHover
    }

    Column {
        id: fields
        x: 14
        y: 14
        width: parent.width - 28
        spacing: 14

        Field {
            id: addressField
            objectName: "favoriteAddress"
            visible: form.web
            width: parent.width
            label: qsTr("网址")
            // The address outside qsTr: lupdate reads "//" in QML strings wrongly (docs/pitfalls.md).
            placeholder: "https://www.zhihu.com"
            hint: qsTr("从浏览器地址栏复制过来即可，只写域名也行")
            onTextChanged: { form.changed(); addressDelay.restart() }
            onAccepted: form.save()
        }

        Text {
            visible: !form.command
            width: parent.width
            text: form.favorite.shownPath
            textFormat: Text.PlainText
            color: Theme.subtext
            font.pixelSize: Theme.fontCaption
            elide: Text.ElideMiddle
        }

        Row {
            width: parent.width
            spacing: 12

            Field {
                id: nameField
                objectName: "favoriteName"
                width: parent.width - keywordField.width - parent.spacing
                label: qsTr("名称")
                placeholder: !form.web ? form.favorite.ownName
                    : form.titleOf === form.address ? form.pageTitle : form.favorite.ownName
                hint: form.pressesKeys ? qsTr("例如：新建文件夹") : form.web ? qsTr("不填就用网页标题")
                    : form.command ? qsTr("例如：用 VS Code 打开") : qsTr("不填就用它自己的名字")
                onTextChanged: form.changed()
                onAccepted: form.save()
            }
            Field {
                id: keywordField
                objectName: "favoriteKeyword"
                width: 200
                label: qsTr("关键词")
                placeholder: form.pressesKeys ? qsTr("例如 xj") : form.web ? qsTr("可选，例如 zh")
                    : form.command ? qsTr("例如 code") : qsTr("可选，例如 gz")
                hint: form.pressesKeys || form.favorite.kind === "plugin" ? qsTr("只输入它，按 Enter 执行")
                    : form.command && !form.web ? qsTr("输入它，再按 Enter 运行") : qsTr("只输入它，按 Enter 就打开")
                onTextChanged: form.changed()
                onAccepted: form.save()
            }
        }

        Text {
            visible: form.pieLabel.length > 0 && form.pieLabel !== form.pieName.replace(/\s+/g, " ")
            width: parent.width
            topPadding: -6 // with the name's hint above it
            text: qsTr("圆盘里显示为：%1。名字太长时可以起个短名").arg(form.pieLabel)
            textFormat: Text.PlainText
            color: Theme.subtext
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
        }

        Column {
            width: parent.width
            spacing: 6

            Text {
                text: qsTr("分组")
                color: Theme.text
                font.pixelSize: Theme.fontCaption
            }
            Flow {
                width: parent.width
                spacing: 8

                ChoiceBox {
                    id: groupChoice
                    objectName: "favoriteGroupChoice"
                    dpr: form.dpr
                    width: 220
                    model: form.groupOptions.map(o => o.name)
                    currentIndex: form.selectedGroupIndex
                    Accessible.name: qsTr("分组")
                    onActivated: (idx) => {
                        if (idx >= 0 && idx < form.groupOptions.length)
                            form.groupId = form.groupOptions[idx].id
                    }
                }
                FlatButton {
                    dpr: form.dpr
                    visible: !form.creatingGroup && form.favorites.groups.length < form.favorites.maxGroups
                    flat: true
                    glyph: "ph:plus"
                    text: qsTr("新建分组")
                    onClicked: {
                        form.groupError = ""
                        form.creatingGroup = true
                        Qt.callLater(() => newGroupInput.takeFocus())
                    }
                }
                Row {
                    visible: form.creatingGroup
                    spacing: 6

                    InputBox {
                        id: newGroupInput
                        objectName: "favoriteFormNewGroupInput"
                        dpr: form.dpr
                        width: 180
                        placeholder: qsTr("分组名称，如：工作")
                        onTextChanged: form.groupError = ""
                        onAccepted: form.commitNewGroup()
                        Keys.onEscapePressed: (event) => {
                            form.creatingGroup = false
                            form.groupError = ""
                            event.accepted = true
                        }
                    }
                    FlatButton {
                        dpr: form.dpr
                        highlighted: true
                        text: qsTr("创建")
                        onClicked: form.commitNewGroup()
                    }
                    FlatButton {
                        dpr: form.dpr
                        flat: true
                        text: qsTr("取消")
                        onClicked: {
                            form.creatingGroup = false
                            form.groupError = ""
                            newGroupInput.text = ""
                        }
                    }
                }
            }
            Text {
                visible: form.groupError.length > 0
                width: parent.width
                text: form.groupError
                textFormat: Text.PlainText
                color: Theme.danger
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.Wrap
            }
        }

        Column { // a key that opens it from anywhere
            visible: form.takesHotkey
            width: parent.width
            spacing: 6

            Text {
                text: qsTr("全局快捷键")
                color: Theme.text
                font.pixelSize: Theme.fontCaption
            }
            HotkeyRecorder {
                id: hotkeyRecorder
                objectName: "favoriteHotkeyRecorder" // FavoritesSection.recordingKeys
                dpr: form.dpr
                width: Math.min(implicitWidth, parent.width)
                hotkey: form.favorite.hotkey ?? ""
                onRecorded: (hotkey) => form.hotkeyError = form.favorites.setHotkey(form.index, hotkey)
            }
            Text { // not taken, or taken and not working: why
                objectName: "favoriteHotkeyError"
                readonly property string why: form.hotkeyError.length > 0 ? form.hotkeyError : form.favorite.hotkeyError ?? ""
                visible: why.length > 0
                width: parent.width
                text: why
                textFormat: Text.PlainText
                color: Theme.danger
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.Wrap
            }
            Text {
                width: parent.width
                text: (form.favorite.kind === "folder"
                       ? qsTr("在任何地方按下，搜索框就打开在这个文件夹里，最新的文件排在最前；再按一次收起")
                       : qsTr("在任何地方按下，就像在搜索框里对它按回车一样打开"))
                      + qsTr("。录好就生效；点一下框再按退格键清除")
                color: Theme.subtext
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.Wrap
                lineHeight: 1.15
            }
        }

        Column {
            visible: form.pressesKeys
            width: parent.width
            spacing: 6

            Text {
                text: qsTr("快捷键")
                color: Theme.text
                font.pixelSize: Theme.fontCaption
            }
            HotkeyRecorder {
                id: keysRecorder
                objectName: "favoriteKeysRecorder" // FavoritesSection.recordingKeys
                keyMode: true
                keyMinimumWidth: 220
                hotkey: form.keys
                placeholder: qsTr("点击录制快捷键")
                Accessible.name: recording ? qsTr("正在录制快捷键") : form.keys.length > 0 ? form.keys : qsTr("快捷键")
                onKeyPressed: (key, modifiers) => {
                    const chord = Qt.ControlModifier | Qt.AltModifier | Qt.ShiftModifier | Qt.MetaModifier
                    if (key === Qt.Key_Escape && (modifiers & chord) === 0) { // Esc alone cancels
                        stop()
                        return
                    }
                    const keys = form.favorites.keysOf(key, modifiers)
                    if (keys.length === 0) {
                        partial = qsTr("这个键不能用，换一个试试")
                        partialIsHint = true
                        return
                    }
                    form.keys = keys
                    stop()
                }
            }
            Text {
                width: parent.width
                text: qsTr("点一下框，再按下组合键，Esc 取消。快捷键会按在打开搜索框前正在用的窗口里；以管理员身份运行的窗口收不到")
                color: Theme.subtext
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.Wrap
                lineHeight: 1.15
            }
        }

        Row {
            visible: form.runsCommand
            width: parent.width
            spacing: 8
            Field {
                id: commandField
                objectName: "favoriteCommand"
                width: parent.width - pickButton.width - parent.spacing
                label: qsTr("命令")
                placeholder: '"C:\\Tools\\Code.exe" {query}'
                hint: qsTr("{query} 接收关键词后面的文字，自动作为一个参数；支持 %环境变量%。不会自动通过命令提示符执行。")
                onTextChanged: { form.changed(); previewDelay.restart() }
                onAccepted: form.save()
            }
            FlatButton {
                dpr: form.dpr
                id: pickButton
                y: 24
                text: qsTr("选择程序…")
                onClicked: {
                    const picked = form.favorites.pickCommand()
                    if (picked.length > 0)
                        commandField.text = picked
                }
            }
        }
        Field {
            id: directoryField
            visible: form.runsCommand
            width: parent.width
            label: qsTr("工作文件夹")
            // The path outside qsTr: lupdate reads "\\" in QML strings wrongly (docs/pitfalls.md).
            placeholder: qsTr("可选，例如 %1").arg("D:\\Projects")
            hint: qsTr("不填则由 Windows 决定；路径不用加引号")
            onTextChanged: { form.changed(); previewDelay.restart() }
            onAccepted: form.save()
        }

        Option {
            objectName: "favoriteSearchFiles"
            visible: form.runsCommand
            enabled: commandField.text.indexOf("{query}") >= 0
            width: parent.width
            label: qsTr("关键词后面的字用来搜索文件")
            hint: enabled ? qsTr("输入关键词和要找的名字，在搜到的文件或文件夹上按 Enter，就把它的完整路径交给 {query}；列表最后一行仍可原样传入输入的字")
                          : qsTr("命令里要有 {query}，用来接收选中的文件或文件夹")
            checked: form.searchFiles && enabled
            onToggled: (on) => form.searchFiles = on
        }
        Option {
            objectName: "favoriteFileMenu"
            visible: form.runsCommand
            enabled: commandField.text.indexOf("{query}") >= 0
            width: parent.width
            label: qsTr("显示在文件和文件夹的右键菜单里")
            hint: enabled ? qsTr("在资源管理器里右键文件或文件夹，“Win顺 命令”里选它，就把完整路径交给 {query}；Windows 11 在“显示更多选项”里")
                          : qsTr("命令里要有 {query}，用来接收右键的文件或文件夹")
            checked: form.fileMenu && enabled
            onToggled: (on) => form.fileMenu = on
        }
        Option {
            objectName: "favoriteSilent"
            visible: form.runsCommand
            width: parent.width
            label: qsTr("静默执行")
            hint: qsTr("控制台程序、.bat、.cmd 和 .ps1 不弹出黑色窗口，输出不显示。自带窗口的程序照常显示")
            checked: form.silent
            onToggled: (on) => form.silent = on
        }
        Option {
            objectName: "favoriteAdministrator"
            visible: form.runsCommand
            width: parent.width
            label: qsTr("以管理员身份运行")
            hint: form.silent
                  ? qsTr("每次运行都会先弹出系统的权限确认，确认框里显示的是 Win顺")
                  : qsTr("每次运行都会先弹出系统的权限确认")
            checked: form.administrator
            onToggled: (on) => form.administrator = on
        }

        Column {
            visible: form.command
            width: parent.width
            spacing: 8

            Text {
                text: qsTr("图标")
                color: Theme.text
                font.pixelSize: Theme.fontCaption
            }
            Row {
                width: parent.width
                spacing: 12

                Item {
                    width: 44
                    height: 44

                    Hook { // the style's card (Theme.cardPart), small: the icon's frame
                        anchors.fill: parent
                        part: Theme.cardPart
                        corner: Theme.controlRadius
                        dpr: form.dpr
                    }

                    Image {
                        id: iconPreview
                        objectName: "favoriteIconPreview"
                        anchors.centerIn: parent
                        width: 32
                        height: 32
                        sourceSize.width: width
                        sourceSize.height: height
                        asynchronous: true
                        smooth: false
                        // Asked again when a site's icon arrives.
                        source: form.favorites.siteIconsArrived >= 0
                                ? form.favorites.commandIconUrl(form.previewCommand, form.previewDirectory, form.iconData, Theme.dark) : ""
                        Accessible.ignored: true
                    }
                    Glyph {
                        anchors.centerIn: parent
                        visible: iconPreview.status !== Image.Ready
                        glyph: form.web ? "ph:globe" : "\uE756"
                        size: 28
                        color: Theme.subtext
                    }
                }
                Column {
                    width: parent.width - 56
                    spacing: 6

                    Flow {
                        width: parent.width
                        spacing: 8

                        FlatButton {
                            dpr: form.dpr
                            objectName: "favoritePickIcon"
                            Accessible.role: Accessible.Button
                            Accessible.name: qsTr("选择图标…")
                            text: form.iconLoading ? qsTr("正在读取图标…") : qsTr("选择图标…")
                            enabled: !form.iconLoading
                            onClicked: form.iconRequest = form.favorites.pickCommandIcon()
                        }
                        FlatButton {
                            dpr: form.dpr
                            objectName: "favoriteResetIcon"
                            Accessible.role: Accessible.Button
                            Accessible.name: qsTr("恢复自动")
                            flat: true
                            text: qsTr("恢复自动")
                            enabled: form.iconData.length > 0 && !form.iconLoading
                            onClicked: form.iconData = ""
                        }
                    }
                    Text {
                        width: parent.width
                        text: form.iconData.length > 0
                              ? qsTr("自定义图标已随收藏保存，移动或删除原文件也不受影响")
                              : form.pressesKeys
                              ? qsTr("自动使用键盘图标；也可选择 PNG、ICO、SVG，或从其他程序、快捷方式提取")
                              : form.web
                              ? qsTr("自动使用网站自己的图标；也可选择 PNG、ICO、SVG，或从其他程序、快捷方式提取")
                              : qsTr("自动使用程序图标；也可选择 PNG、ICO、SVG，或从其他程序、快捷方式提取")
                        color: Theme.subtext
                        font.pixelSize: Theme.fontCaption
                        wrapMode: Text.Wrap
                    }
                }
            }
        }

        Text {
            visible: form.error.length > 0
            width: parent.width
            text: form.error
            textFormat: Text.PlainText
            color: Theme.danger
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
        }

        Item {
            width: parent.width
            height: buttons.height

            Row {
                id: buttons
                spacing: 8

                FlatButton {
                    dpr: form.dpr
                    highlighted: true
                    enabled: !form.iconLoading
                    text: qsTr("保存")
                    onClicked: form.save()
                }
                FlatButton {
                    dpr: form.dpr
                    text: qsTr("取消")
                    onClicked: form.finished()
                }
            }
            Row {
                visible: form.index >= 0
                anchors.right: parent.right
                spacing: 2

                FlatButton {
                    dpr: form.dpr
                    flat: true
                    enabled: form.prevTarget >= 0 && !form.iconLoading
                    text: qsTr("上移")
                    glyph: "\uE74A" // Up
                    onClicked: form.moveRequested(form.prevTarget)
                }
                FlatButton {
                    dpr: form.dpr
                    flat: true
                    enabled: form.nextTarget >= 0 && form.nextTarget < form.count && !form.iconLoading
                    text: qsTr("下移")
                    glyph: "\uE74B" // Down
                    onClicked: form.moveRequested(form.nextTarget)
                }
            }
        }
    }
}
