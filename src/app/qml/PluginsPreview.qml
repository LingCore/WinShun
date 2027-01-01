pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// The 插件 page on its own (or, with `aiPage`, the AI 助手 page), for the
// offscreen rendering PreviewPlugins.cpp does (--preview-plugins): the sections
// (its three tabs one under another) in a column shaped like the settings
// window's page column (what SettingsSection reads from its parent), over
// the page's colour, and the permission dialog over it when asked. Never
// shown to anyone: a window only so that it can be grabbed.
Window {
    id: preview

    required property PluginSettings plugins
    required property SettingsEditor editor
    property bool dialogShown: false
    property bool allowShown: false // 更新并允许
    property bool asideShown: false // a folder of the id's name that is no plugin (GitHub #253)
    property bool paidDialogShown: false // paid/closed-source first-install confirmation
    property bool aiPage: false
    property bool opened: false // two plugins opened (--open): their cards in place of the tiles

    width: 900
    height: page.implicitHeight + 48
    color: Theme.page
    flags: Qt.Tool | Qt.FramelessWindowHint

    SettingsSearch {
        id: settingsSearch
    }

    Column {
        id: page

        readonly property SettingsSearch search: settingsSearch
        readonly property real dpr: Screen.devicePixelRatio
        readonly property int currentPage: 0
        readonly property int currentTab: 0
        readonly property var pages: [{ title: preview.aiPage ? qsTr("AI 助手") : qsTr("插件"), glyph: preview.aiPage ? "" : "" }]
        readonly property var pageKeywords: [""]
        function openPage(index, tab) {}

        x: 24
        y: 24
        width: parent.width - 48
        spacing: 20

        Text {
            text: preview.aiPage ? qsTr("AI 助手") : qsTr("插件")
            color: Theme.text
            font.pixelSize: Theme.fontDisplay
            font.weight: Theme.fontStrong
        }

        AiAccessSection {
            page: 0
            width: parent.width
            visible: preview.aiPage
            editor: preview.editor
        }

        PluginsSection {
            id: pluginsSection
            page: 0
            width: parent.width
            visible: !preview.aiPage
            plugins: preview.plugins
        }

        PluginGallerySection {
            page: 0
            width: parent.width
            visible: !preview.aiPage
            plugins: preview.plugins
            editor: preview.editor
        }

        PluginDevSection {
            page: 0
            width: parent.width
            visible: !preview.aiPage
            plugins: preview.plugins
        }
    }

    PluginDialog {
        id: dialog
        z: 1
        anchors.fill: parent
        plugins: preview.plugins
        animated: false
    }

    Component.onCompleted: {
        if (preview.opened && !preview.aiPage) {
            pluginsSection.expandAt(1) // one card unfolded, its permissions with it
            pluginsSection.expandAt(4) // ... and the strict-sandbox one: its first permission wraps
        }
        if (preview.allowShown && !preview.aiPage) {
            dialog.ask("install", {
                id: "lingcore.kill", name: qsTr("结束进程"), installedVersion: "1.1.0", newVersion: "1.2.0",
                downgrade: false, same: false, allow: true, more: true, newNames: ["processes"],
                permissions: [
                    { name: "", text: qsTr("以普通用户权限运行，不是管理员；内存上限 %1 MB").arg(64), enforced: true, note: "" },
                    { name: "processes", text: qsTr("启动程序（起子进程，或打开程序、非网页链接）"), enforced: false, note: "" },
                    { name: "network", text: qsTr("联网"), enforced: false, note: qsTr("Win顺 不能阻止它联网") }
                ]
            })
        }
        if (preview.asideShown && !preview.aiPage) {
            dialog.ask("install", {
                id: "ra9fael.findmouse", name: qsTr("晃动找鼠标"), newVersion: "0.2.0", newInstall: true,
                foreignFolder: "C:\\Users\\me\\AppData\\Local\\WinShun\\plugins\\ra9fael.findmouse",
                asideName: "ra9fael.findmouse.old-20261108-183000"
            })
        }
        if (preview.paidDialogShown && !preview.aiPage) {
            dialog.ask("install", {
                id: "lingcore.prostudio", name: qsTr("批量音视频工坊"), newVersion: "2.1.0", newInstall: true,
                unreviewed: true, closedSource: true, paid: true, pricingUpgrade: false,
                pricingHeadline: qsTr("需购买授权") + " · " + qsTr("买断或按年") + " · " + qsTr("¥29 / ¥12/年"),
                pricingTrial: qsTr("支持 7 天全功能免费试用"),
                purchaseAvailable: true, purchaseHost: "store.example.com",
                homepage: "https://github.com/StudioDev/winshun-prostudio", sourceAvailable: true
            })
        }
        if (preview.dialogShown && !preview.aiPage) {
            dialog.ask("permissions", {
                id: "lingcore.kill", name: qsTr("结束进程"), version: "1.2.0", author: "LingCore",
                homepage: "https://github.com/LingCore/WinShun", source: qsTr("你的插件文件夹"),
                permissions: [ // the strict sandbox's sentence: the longest, wrapping onto a second line
                    { name: "", text: qsTr("在严格沙箱里运行：低完整性，不是管理员，写不了你的文件（只能写它自己的数据文件夹）；内存上限 %1 MB").arg(64), enforced: true, note: "" },
                    { name: "processes", text: qsTr("启动程序（起子进程，或打开程序、非网页链接）"), enforced: true, note: "" },
                    { name: "network", text: qsTr("联网"), enforced: false, note: qsTr("Win顺 不能阻止它联网") }
                ],
                more: true, newNames: ["network"]
            })
        }
    }
}
