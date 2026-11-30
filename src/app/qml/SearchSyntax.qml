pragma Singleton
import QtQuick

// What can be written in the search box (core/Query.cpp, the folder and type
// prefixes of Launcher), as examples, in one table (GitHub #516): the
// footer's help card shows it beside the keys (ShortcutTip's 搜索语法 page:
// a click puts an example in the box), the settings in full (快捷键 ›
// 搜索语法, made as 按键一览's sections). A group:
//   title    its heading
//   column   0 or 1: the card's column (the card is two, side by side)
//   rows     [{example, text, replace}]: what to type, what it does;
//            `replace`: picked on the card it is the whole query (a path to
//            go into), else it is added to what is typed
// The context: `typeKeyword` and `typeName`, a kind of file with a keyword
// (Launcher.fileTypes), for the row of the type prefix; none, no such row.
QtObject {
    function groups(context: var): var {
        const year = new Date().getFullYear()
        const types = [{ example: "ext:pdf,docx", text: qsTr("只要这些扩展名的文件") }]
        if (context && (context.typeKeyword ?? "").length > 0)
            types.push({ example: ":" + context.typeKeyword, text: qsTr("只看“%1”这类文件").arg(context.typeName) })
        return [
            { title: qsTr("名字", "search syntax"), column: 0, rows: [
                { example: qsTr("报告 2024", "search syntax example"), text: qsTr("几个词都要有，顺序不限") },
                { example: "ndbg", text: qsTr("拼音首字母或全拼：找“年度报告”") },
                { example: qsTr("\"年度 报告\"", "search syntax example"), text: qsTr("引号里的当成一个整体") },
                { example: qsTr("报告 | 总结", "search syntax example"), text: qsTr("有其中一个就行（| 两边要有空格）") },
                { example: qsTr("!草稿", "search syntax example"), text: qsTr("不要名字里有这个词的") },
                { example: "*.pdf", text: qsTr("通配符：* 任意多个字，? 一个字") },
                { example: "^IMG", text: qsTr("名字以它开头") },
                { example: ".pdf$", text: qsTr("名字以它结尾") },
                { example: "regex:^IMG_\\d+", text: qsTr("按正则表达式匹配名字") },
                { example: "fz:rpt", text: qsTr("跳着字找：rpt 找 Report") }
            ] },
            { title: qsTr("文件里的字（“内容”范围）"), column: 0, rows: [
                { example: qsTr("合同 ext:docx", "search syntax example"), text: qsTr("只在这类文件里找这些字") },
                { example: qsTr("合同 财务/", "search syntax example"), text: qsTr("只在叫这个名字的文件夹里找") }
            ] },
            { title: qsTr("位置", "search syntax"), column: 1, rows: [
                // (the separator outside the words: lupdate reads "\\r" as a line break)
                { example: qsTr("项目", "search syntax example") + "\\readme", text: qsTr("在名字带“项目”的文件夹里找") },
                { example: "!node_modules\\", text: qsTr("不要这个文件夹里的") },
                { example: "C:\\Windows\\", text: qsTr("按 Enter 进去，再打字在里面找"), replace: true }
            ] },
            { title: qsTr("类型", "search syntax"), column: 1, rows: types },
            { title: qsTr("大小", "search syntax"), column: 1, rows: [
                { example: "size:>10mb", text: qsTr("大于 10 MB（也能写 <、>=、<=）") },
                { example: "size:1mb..5mb", text: qsTr("1 MB 到 5 MB 之间") },
                { example: "size:large", text: qsTr("Everything 的大小档（tiny 到 gigantic）") }
            ] },
            { title: qsTr("修改时间", "search syntax"), column: 1, rows: [
                { example: "dm:today", text: qsTr("今天改过的（yesterday 昨天）") },
                { example: "dm:thisweek", text: qsTr("本周（thismonth 本月，thisyear 今年）") },
                { example: "dm:7d", text: qsTr("最近 7 天（w 星期，m 月，y 年）") },
                { example: "dm:" + year + "-01", text: qsTr("%1 年 1 月").arg(year) },
                { example: "dm:" + year + "-01.." + year + "-03", text: qsTr("1 月到 3 月（> 之后，< 之前）") }
            ] }
        ]
    }
}
