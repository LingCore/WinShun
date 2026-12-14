pragma Singleton
import QtQuick

// 拾穗计划: the author's other works, open source and paid. Every program of
// the author's carries this page; the name comes from Millet's The Gleaners.
// Ported from MacShun (Gleaning.swift). The content lives here; only each
// work's number of users comes from lcstp.com (Updater.userCounts, keyed by
// `id`, the work's name on that site), shown when the page opens.
// To use the page in another program, change only `thisApp`, `works`,
// `authorUrl`, `feedbackUrl`, `donateUrl`, `siteUrl`, `qqGroup` and `thanks`.
QtObject {
    readonly property string title: qsTr("拾穗计划")

    readonly property string authorName: "LingCore" // the avatar is resources/gleaning/avatar.png
    readonly property string authorMotto: qsTr("努力，奋斗")
    // The author's homepage; when set, the author row gets a 作者主页 button.
    readonly property string authorUrl: ""
    // The official feedback form for this program.
    readonly property url feedbackUrl: "https://lcstp.com/projects/winshun/feedback"
    // What the 捐赠 button in the settings' title bar offers (DonateDialog):
    // first the author's WeChat reward code to scan, then the 爱发电 page, as
    // lcstp.com's own 向我捐赠 button. "" for the page shows no button.
    readonly property url donateCode: "qrc:/qt/qml/WinShun/gleaning/wechat-reward.png"
    readonly property string donateUrl: "https://afdian.com/a/lingcore"
    // The author's website, offered beside the 捐赠 button's question when it
    // is moved off the title bar (DonateMoveDialog); "" offers none.
    readonly property string siteUrl: "https://lcstp.com"
    // The users' QQ group, for talking together (feedback still goes to the
    // website); null shows no 加入 QQ 群 button.
    //   url: the group's join link, also drawn as the QR code (tools/make_qq_qr.py)
    readonly property var qqGroup: ({
        name: qsTr("麦田"),
        number: "576446871",
        url: "https://qm.qq.com/q/btbyWvs5ag",
        qr: "qrc:/qt/qml/WinShun/gleaning/qq-group.svg"
    })

    // Sites that list this program, thanked at the foot of the page; [] shows nothing.
    //   logo:  the site's own logo, drawn on a light plate
    //   words: its slogan, one short line
    //   url:   the site's page for this program
    readonly property var thanks: [
        {
            name: qsTr("果核剥壳"),
            logo: "qrc:/qt/qml/WinShun/gleaning/ghxi.png",
            words: qsTr("互联网的净土"),
            url: "https://www.ghxi.com/winshun.html"
        }
    ]

    // The work this program is: it gets the 正在使用 tag.
    readonly property string thisApp: "winshun"

    // The works the page has not shown yet (ids), given the ids it has (the
    // settings' gleaningSeenWorks): new ones wear a 新 in the settings' list
    // and on the page. Never this program itself.
    function unseen(seen: var): var {
        return works.filter(w => w.id !== thisApp && !seen.includes(w.id)).map(w => w.id)
    }

    // How a work is paid for, the tag on its card: its own `price`, else 开源 or 付费.
    function priceTag(work: var): string {
        return work.price ?? (work.openSource ? qsTr("开源") : qsTr("付费"))
    }

    // New works go here; open source ones are listed before paid ones. A work
    // added here is new to everyone who has opened the settings before (see
    // Settings::gleaningSeenWorks): the next time the settings window opens it
    // tells them of it once (NewWorkDialog). Nothing else to do.
    //   summary:  one short line (about ten characters), the rest is cut off
    //   url:      homepage, repository or shop page; "" when there is none yet
    //   icon:     the work's own coloured logo without a plate, drawn on a tile
    // Optional, for that one telling (NewWorkDialog):
    //   intro:    a sentence or two in the author's own voice, what it is for
    //   features: up to four short lines, what it does
    //   shortcuts: pairs of key labels and the action, browsed inside the card
    //   price:    the tag when 开源 or 付费 would not say it, e.g. qsTr("免费 + 买断")
    readonly property var works: [
        {
            id: "winshun",
            name: qsTr("Win顺"),
            summary: qsTr("让 Windows 用起来更顺手"),
            openSource: true,
            url: "https://github.com/LingCore/WinShun",
            icon: "qrc:/qt/qml/WinShun/gleaning/winshun.png"
        },
        {
            id: "macshun",
            name: qsTr("Mac顺"),
            summary: qsTr("把 Windows 的顺手带到 Mac"),
            shortcuts: [
                { keys: ["Win", "E"], action: qsTr("打开访达") },
                { keys: ["Alt", "Tab"], action: qsTr("切换应用") },
                { keys: ["Win", "V"], action: qsTr("查看剪贴板历史") }
            ],
            openSource: true,
            url: "https://github.com/LingCore/MacShun",
            icon: "qrc:/qt/qml/WinShun/gleaning/macshun.png"
        }
    ]
}
