pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import WinShun

// Settings → 搜索范围 › 应用 (#505): the folders of portable programs, listed
// as apps; the programs found there and the other apps given names of the
// user's (UserAppsSettings), each to name, hide or show again.
SettingsSection {
    id: appsSection

    required property SettingsEditor editor
    readonly property UserAppsSettings apps: editor.userApps
    property string editing: "" // the path of the row whose name is being typed
    function resetForReopen() {
        editing = ""
        appFilter.clear()
    }

    title: qsTr("便携软件与别名")
    glyph: "ph:app-window"

    SettingRow {
        id: foldersRow

        title: qsTr("便携软件文件夹")
        keywords: qsTr("绿色软件;便携;免安装;解压;portable;green;目录;文件夹").split(";")
        values: appsSection.apps.folders
        description: qsTr("收录文件夹里的 .exe 和快捷方式，像开始菜单里的软件一样搜索")
        tip: qsTr("每个软件一个文件夹、或按厂商/分类再套一层时都会收录；有和文件夹同名的程序就只取它")

        FlatButton {
            dpr: appsSection.dpr
            text: qsTr("添加文件夹")
            glyph: "ph:plus"
            onClicked: appsSection.apps.addFolder()
        }

        body: Rectangle {
            width: parent.width
            height: Math.max(folderList.implicitHeight, 40)
            radius: Theme.controlRadius
            color: "transparent"
            border.width: 1
            border.color: Theme.cardBorder

            Text {
                visible: appsSection.apps.folders.length === 0
                anchors.centerIn: parent
                text: qsTr("还没有添加文件夹")
                color: Theme.faint
                font.pixelSize: Theme.fontCaption
            }

            Column {
                id: folderList
                width: parent.width

                Repeater {
                    model: appsSection.apps.folders

                    delegate: Item {
                        id: folderRow

                        required property int index
                        required property string modelData

                        width: folderList.width
                        height: 42

                        Rectangle {
                            visible: folderRow.index > 0
                            x: 12
                            width: parent.width - 24
                            height: Theme.edge(appsSection.dpr)
                            color: Theme.divider
                        }
                        Glyph {
                            id: folderIcon
                            x: 12
                            anchors.verticalCenter: parent.verticalCenter
                            glyph: "ph:folder"
                            size: 18
                        }
                        Text {
                            anchors.left: folderIcon.right
                            anchors.leftMargin: 10
                            anchors.right: removeFolder.left
                            anchors.rightMargin: 8
                            anchors.verticalCenter: parent.verticalCenter
                            text: folderRow.modelData
                            textFormat: Text.PlainText
                            color: Theme.text
                            font.pixelSize: Theme.fontBody
                            elide: Text.ElideMiddle
                        }
                        FlatButton {
                            id: removeFolder
                            dpr: appsSection.dpr
                            anchors.right: parent.right
                            anchors.rightMargin: 6
                            anchors.verticalCenter: parent.verticalCenter
                            implicitHeight: 32
                            flat: true
                            text: qsTr("移除")
                            onClicked: appsSection.apps.removeFolder(folderRow.index)
                        }
                    }
                }
            }
        }
    }

    SettingRow {
        id: namesRow

        property bool showHidden: false
        readonly property string query: appFilter.text.trim().toLowerCase().replace(/\\/g, "/")
        readonly property var matches: {
            const all = appsSection.apps.items
            if (!query.length)
                return all
            const contains = value => value.toLowerCase().replace(/\\/g, "/").includes(query)
            return all.filter(item => contains(item.name) || contains(item.ownName)
                              || contains(item.where) || contains(item.path))
        }
        readonly property var listedApps: matches.filter(item => !item.hidden)
        readonly property var hiddenApps: matches.filter(item => item.hidden)
        readonly property var displayedApps: showHidden ? hiddenApps : listedApps

        title: qsTr("软件和别名")
        stackControl: width - leftInset - 18 - groups.implicitWidth - 24 < 240
        keywords: qsTr("别名;改名;名字;中文名;隐藏;忽略;不显示;排序;alias;rename;hide;ignore;sort").split(";")
        values: appsSection.apps.items.map(item => item.name)
        description: qsTr("设别名后原名仍可搜；在搜索结果中按 F2 也能改")
        onHitChanged: {
            if (!hit || !hit.values.length)
                return
            const names = new Set(hit.values)
            appFilter.clear()
            const listedMatch = listedApps.some(item => names.has(item.name))
            const hiddenMatch = hiddenApps.some(item => names.has(item.name))
            if (listedMatch !== hiddenMatch)
                showHidden = hiddenMatch
        }

        ScopeTabs {
            id: groups
            objectName: "appVisibilityTabs"
            dpr: appsSection.dpr
            labels: [qsTr("未隐藏（%1）").arg(namesRow.listedApps.length),
                     qsTr("已隐藏（%1）").arg(namesRow.hiddenApps.length)]
            current: namesRow.showHidden ? 1 : 0
            activeFocusOnTab: true
            Keys.onLeftPressed: activated(0)
            Keys.onRightPressed: activated(1)
            onActivated: index => {
                if (appsSection.editing.length > 0)
                    forceActiveFocus()
                namesRow.showHidden = index === 1
            }
            FocusRing { host: groups }
        }

        body: [RowLayout {
            width: parent.width
            spacing: 8

            InputBox {
                id: appFilter
                objectName: "appListFilter"
                Layout.fillWidth: true
                dpr: appsSection.dpr
                clearable: true
                placeholder: qsTr("按名称、别名或路径筛选")
                Accessible.name: placeholder
            }

            ChoiceBox {
                id: appSort
                objectName: "appListSort"
                Layout.preferredWidth: implicitWidth
                dpr: appsSection.dpr
                implicitContentWidthPolicy: ChoiceBox.WidestText
                model: [qsTr("原名升序"), qsTr("原名降序"),
                        qsTr("显示名称升序"), qsTr("显示名称降序")]
                currentIndex: appsSection.apps.sortOrder
                Accessible.name: qsTr("应用排序")
                onActivated: index => appsSection.apps.sortBy(index)
            }
        }, Rectangle {
            width: parent.width
            height: emptyList.visible ? Math.max(40, emptyList.implicitHeight + 16) : appList.implicitHeight
            radius: Theme.controlRadius
            color: "transparent"
            border.width: 1
            border.color: Theme.cardBorder

            Text {
                id: emptyList
                visible: namesRow.displayedApps.length === 0
                anchors.centerIn: parent
                width: parent.width - 24
                horizontalAlignment: Text.AlignHCenter
                text: namesRow.query.length ? qsTr("当前列表没有匹配的应用")
                      : namesRow.showHidden ? qsTr("没有已隐藏的应用")
                      : namesRow.hiddenApps.length > 0 ? qsTr("应用都在“已隐藏”列表中")
                      : qsTr("添加文件夹后，找到的软件列在这里；设置了别名的软件也在这里")
                color: Theme.faint
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.Wrap
            }

            Column {
                id: appList
                width: parent.width

                Repeater {
                    model: namesRow.displayedApps

                    delegate: Item {
                        id: appRow

                        required property int index
                        required property var modelData
                        readonly property bool editing: appsSection.editing === modelData.path
                        // Keep room for a recognizable name and path, including with longer translations.
                        readonly property bool stackActions: !editing && appButtons.x - appIcon.x - appIcon.width - 18 < 150

                        objectName: modelData.path
                        width: appList.width
                        height: stackActions ? 52 + appButtons.height : 52

                        Rectangle {
                            visible: appRow.index > 0
                            x: 12
                            width: parent.width - 24
                            height: Theme.edge(appsSection.dpr)
                            color: Theme.divider
                        }
                        Item { // as its row shows it in the launcher
                            id: appIcon
                            opacity: appRow.modelData.missing ? 0.5 : 1
                            x: 12
                            y: (52 - height) / 2
                            width: 24
                            height: 24

                            Image {
                                readonly property int pixels: Math.round(appIcon.width * appsSection.dpr)

                                // Exactly its device pixels, unsmoothed (as in ResultRow).
                                x: 1 / 64
                                y: 1 / 64
                                width: pixels / appsSection.dpr
                                height: pixels / appsSection.dpr
                                sourceSize.width: pixels / appsSection.dpr
                                sourceSize.height: pixels / appsSection.dpr
                                smooth: false
                                asynchronous: true
                                source: appRow.modelData.icon
                            }
                        }
                        Column {
                            visible: !appRow.editing
                            anchors.left: appIcon.right
                            anchors.leftMargin: 10
                            anchors.right: appRow.stackActions ? parent.right : appButtons.left
                            anchors.rightMargin: 8
                            anchors.verticalCenter: appIcon.verticalCenter
                            spacing: 2

                            Text {
                                width: parent.width
                                text: appRow.modelData.name
                                textFormat: Text.PlainText
                                color: appRow.modelData.missing ? Theme.subtext : Theme.text
                                font.pixelSize: Theme.fontBody
                                elide: Text.ElideRight
                            }
                            Text {
                                width: parent.width
                                text: {
                                    const item = appRow.modelData
                                    const parts = []
                                    if (item.missing)
                                        parts.push(qsTr("找不到了"))
                                    if (item.named && item.ownName.length > 0)
                                        parts.push(qsTr("原名 %1").arg(item.ownName))
                                    parts.push(item.where)
                                    return parts.join(" · ")
                                }
                                textFormat: Text.PlainText
                                color: appRow.modelData.missing ? Theme.danger : Theme.subtext
                                font.pixelSize: Theme.fontCaption
                                elide: Text.ElideMiddle
                            }
                        }
                        InputBox {
                            id: nameBox
                            visible: appRow.editing
                            anchors.left: appIcon.right
                            anchors.leftMargin: 10 - textInset
                            anchors.right: appButtons.left
                            anchors.rightMargin: 8
                            anchors.verticalCenter: parent.verticalCenter
                            implicitHeight: 32
                            dpr: appsSection.dpr
                            maximumLength: 40 // kMaxAppNameLength
                            placeholder: qsTr("不填就用原来的名字（%1）").arg(appRow.modelData.ownName)
                            Accessible.name: qsTr("别名")
                            property bool pending: false
                            function finish(save: bool) {
                                if (!pending)
                                    return
                                pending = false // hiding the editor can also deliver focus loss
                                const path = appRow.modelData.path
                                const draft = text
                                if (appsSection.editing === path)
                                    appsSection.editing = ""
                                if (save)
                                    appsSection.apps.setName(path, draft)
                            }
                            onAccepted: finish(true)
                            Keys.onEscapePressed: finish(false)
                            onInputFocusedChanged: if (!inputFocused) finish(true)
                        }
                        // In columns, right to left: 隐藏 (portable programs; its room
                        // kept on the others' rows), 改名, 清除别名 (named ones).
                        Row {
                            id: appButtons
                            anchors.right: parent.right
                            anchors.rightMargin: 6
                            y: appRow.stackActions ? appRow.height - height - 4 : (appRow.height - height) / 2
                            spacing: 2

                            FlatButton {
                                dpr: appsSection.dpr
                                visible: appRow.modelData.named && !appRow.modelData.missing && !appRow.editing
                                implicitHeight: 32
                                flat: true
                                text: qsTr("清除别名")
                                Accessible.description: qsTr("用回原来的名字")
                                onClicked: appsSection.apps.setName(appRow.modelData.path, "")
                            }
                            FlatButton {
                                dpr: appsSection.dpr
                                visible: !appRow.modelData.missing && !appRow.editing
                                implicitHeight: 32
                                flat: true
                                text: qsTr("改名")
                                objectName: "appRename"
                                onClicked: {
                                    appsSection.editing = appRow.modelData.path
                                    nameBox.text = appRow.modelData.named ? appRow.modelData.name : ""
                                    nameBox.pending = true
                                    nameBox.takeFocus()
                                }
                            }
                            Item {
                                visible: !appRow.modelData.missing
                                width: hideButton.implicitWidth
                                height: hideButton.implicitHeight

                                FlatButton {
                                    id: hideButton
                                    objectName: "appVisibility"
                                    anchors.right: parent.right
                                    dpr: appsSection.dpr
                                    visible: (appRow.modelData.portable || appRow.modelData.hidden) && !appRow.editing
                                    implicitHeight: 32
                                    flat: true
                                    text: appRow.modelData.hidden ? qsTr("恢复显示") : qsTr("隐藏")
                                    Accessible.role: Accessible.Button
                                    Accessible.name: text
                                    Accessible.description: appRow.modelData.name
                                    Accessible.onPressAction: clicked()
                                    onClicked: {
                                        if (activeFocus)
                                            groups.forceActiveFocus(Qt.TabFocusReason)
                                        appsSection.apps.setHidden(appRow.modelData.path, !appRow.modelData.hidden)
                                    }
                                }
                            }
                            FlatButton {
                                dpr: appsSection.dpr
                                visible: appRow.modelData.missing
                                objectName: "appForget"
                                implicitHeight: 32
                                flat: true
                                text: qsTr("移除")
                                onClicked: appsSection.apps.forget(appRow.modelData.path)
                            }
                        }
                    }
                }
            }
        }]
    }
}
