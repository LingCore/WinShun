#include "Mojibake.h"

#include "AppCatalog.h"

#include <QDir>
#include <QTemporaryDir>
#include <QtTest>

using namespace Qt::StringLiterals;
using namespace ws;

namespace {

constexpr UINT kGbk = 936;

// What a program does to `text` when it reads its UTF-8 in `codePage`.
QString garbled(const QString& text, UINT codePage = kGbk)
{
    const QByteArray utf8 = text.toUtf8();
    const int size = ::MultiByteToWideChar(codePage, 0, utf8.constData(), static_cast<int>(utf8.size()), nullptr, 0);
    QString wide(size, Qt::Uninitialized);
    ::MultiByteToWideChar(codePage, 0, utf8.constData(), static_cast<int>(utf8.size()),
        reinterpret_cast<LPWSTR>(wide.data()), size);
    return wide;
}

} // namespace

class MojibakeTest : public QObject {
    Q_OBJECT
private slots:
    void reportedPath() // GitHub #346
    {
        const QString path = u"D:\\BaiduSyncdisk\\tourbox预设\\Winshun设置备份"_s;
        const QString shown = garbled(path);
        QVERIFY(shown.contains(u"棰勮"_s) && shown.contains(u"璁剧疆澶囦唤"_s)); // as the screenshot shows it
        QCOMPARE(utf8ReadAsAnsi(shown, kGbk), std::optional<QString>(path));
    }

    void neverAWrongAnswer()
    {
        // A garbling that lost bytes cannot be undone: none, never another text.
        const QStringList texts {u"预设"_s, u"设置备份"_s, u"文件夹"_s, u"我的文档 2026"_s, u"日本語のフォルダ"_s,
            u"한국어"_s, u"Ünïcödé"_s, u"😀 表情"_s, u"a预b设c"_s, u"项目资料\\合同.docx"_s};
        for (const QString& text : texts) {
            const std::optional<QString> back = utf8ReadAsAnsi(garbled(text), kGbk);
            QVERIFY2(!back || *back == text, qPrintable(text));
        }
    }

    void cleanTextStays()
    {
        for (const QString& text : {u""_s, u"C:\\Users\\Public"_s, u"中文路径"_s, u"D:\\百度网盘\\工作\\报告.docx"_s,
                 u"设置 - Win顺"_s, u"收藏夹"_s, u"最近的文件夹"_s, u"桌面"_s, u"下载"_s})
            QVERIFY2(!utf8ReadAsAnsi(text, kGbk), qPrintable(text));
        QVERIFY(!utf8ReadAsAnsi(garbled(u"预设"_s), CP_UTF8)); // nothing to undo where ANSI is UTF-8
    }

    void ungarbledPathNeedsTheFolder()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString real = QDir::toNativeSeparators(dir.filePath(u"tourbox预设"_s));
        QVERIFY(QDir().mkpath(real));
        if (::GetACP() == kGbk) { // ungarbledPath() uses this machine's code page
            const QString shown = garbled(real);
            QCOMPARE(ungarbledPath(shown), real);
            QVERIFY(QDir().mkpath(shown)); // made by a backup to the garbled path: the real one still wins
            QCOMPARE(ungarbledPath(shown), real);
            QVERIFY(QDir(real).removeRecursively());
            QCOMPARE(ungarbledPath(shown), shown); // nothing better on disk: as it was
        }
        QCOMPARE(ungarbledPath(real), real);
        const QString missing = dir.filePath(u"不存在的文件夹"_s);
        QCOMPARE(ungarbledPath(missing), missing);
        QCOMPARE(ungarbledPath(QString()), QString());
    }

    // A program whose own "file description" was built garbled (its .rc in
    // UTF-8, compiled as GBK): the clipboard row under its files said
    // "甯府鎴浘宸ュ叿锛屽…" for "帮帮截图工具，…".
    void reportedProgramName()
    {
        const QString name = u"帮帮截图工具，好用的截图软件"_s;
        const QString shown = garbled(name);
        QVERIFY(shown.startsWith(u"甯"_s) && shown.contains(u"浘宸ュ叿锛"_s)); // as the screenshot shows it
        QCOMPARE(ungarbledName(shown, kGbk), name);
        QCOMPARE(ungarbledName(garbled(u"截图 Pro"_s), kGbk), u"截图 Pro"_s);
        QCOMPARE(ungarbledName(garbled(u"日本語ツール"_s), kGbk), u"日本語ツール"_s);
    }

    // The garbling was done on the PC that built the program: undone for
    // GBK also where this PC's code page is another.
    void programNameOnAnotherCodePage()
    {
        const QString name = u"帮帮截图工具"_s;
        QCOMPARE(ungarbledName(garbled(name), 1252), name);
        QCOMPARE(ungarbledName(garbled(name), CP_UTF8), name);
    }

    // An odd number of characters leaves one byte over: the garbling turned
    // it (and what followed it) into "?". That character is gone; the rest
    // is read again.
    void programNameThatLostAByte()
    {
        QVERIFY(garbled(u"服务器"_s).endsWith(u'?'));
        QCOMPARE(ungarbledName(garbled(u"服务器"_s), kGbk), u"服务"_s);
        QCOMPARE(ungarbledName(garbled(u"服务器 2.0"_s), kGbk), u"服务2.0"_s);
        QCOMPARE(ungarbledName(garbled(u"帮帮我截图"_s), kGbk), u"帮帮我截"_s);
        const QString one = garbled(u"中"_s); // nothing of it left to read
        QCOMPARE(ungarbledName(one, kGbk), one);
    }

    void cleanProgramNamesStay()
    {
        for (const QString& name : {u""_s, u"Notepad++"_s, u"What is this?"_s, u"微信"_s, u"注册表编辑器"_s, u"QQ音乐"_s,
                 u"WPS 文字"_s, u"百度网盘"_s, u"腾讯会议?"_s, u"忙"_s, u"陆"_s, u"忙碌"_s, u"画图"_s, u"截图工具"_s,
                 u"任务管理器"_s, u"Windows 资源管理器"_s, u"日本語のツール"_s, u"한국어"_s, u"Ünïcödé"_s, u"Café ½"_s,
                 u"涓"_s, u"鍣?"_s})
            QVERIFY2(ungarbledName(name, kGbk) == name, qPrintable(name));
    }

    // What the Start menu calls a program is what its user knows it by, and
    // was never garbled.
    void startMenuNameOfAProgram()
    {
        const auto app = [](const QString& name, const QString& target, const QString& arguments = {},
                             AppKind kind = AppKind::Desktop) {
            AppInfo a;
            a.name = name;
            a.id = target.isEmpty() ? name : target;
            a.target = target;
            a.arguments = arguments;
            a.kind = kind;
            a.prepare();
            return a;
        };
        AppInfo named = programApp(uR"(D:\Green\tool.exe)"_s);
        named.giveName(u"小工具"_s);
        const AppList apps {
            app(u"帮帮截图设置"_s, uR"(D:\Tools\bang\bang.exe)"_s, u"--settings"_s),
            app(u"帮帮截图"_s, uR"(D:\Tools\bang\bang.exe)"_s),
            app(u"卸载帮帮截图"_s, uR"(D:\Tools\bang\setup.exe)"_s, u"/uninstall"_s),
            app(u"帮帮截图 使用说明"_s, uR"(D:\Tools\bang\help.chm)"_s),
            app(u"某网页应用"_s, uR"(C:\Program Files\Google\Chrome\Application\chrome_proxy.exe)"_s, u"--app-id=abc"_s),
            app(u"只带参数"_s, uR"(D:\Tools\one\one.exe)"_s, u"--tray"_s),
            app(u"计算器"_s, QString(), QString(), AppKind::Store),
            programApp(uR"(D:\Green\other.exe)"_s),
            named,
        };
        QCOMPARE(startMenuNameOf(apps, uR"(D:\Tools\bang\bang.exe)"_s), u"帮帮截图"_s); // not the one with arguments
        QCOMPARE(startMenuNameOf(apps, u"d:/tools/BANG/bang.EXE"_s), u"帮帮截图"_s);
        QCOMPARE(startMenuNameOf(apps, uR"(D:\Tools\one\one.exe)"_s), u"只带参数"_s); // the only one there is
        QCOMPARE(startMenuNameOf(apps, uR"(D:\Green\tool.exe)"_s), u"小工具"_s); // as its user named it
        // An uninstaller, a document, a program that runs something else, a
        // program listed by its file name only: no name of the program's.
        QCOMPARE(startMenuNameOf(apps, uR"(D:\Tools\bang\setup.exe)"_s), QString());
        QCOMPARE(startMenuNameOf(apps, uR"(D:\Tools\bang\help.chm)"_s), QString());
        QCOMPARE(startMenuNameOf(apps, uR"(C:\Program Files\Google\Chrome\Application\chrome_proxy.exe)"_s), QString());
        QCOMPARE(startMenuNameOf(apps, uR"(D:\Green\other.exe)"_s), QString());
        QCOMPARE(startMenuNameOf(apps, uR"(D:\Elsewhere\bang.exe)"_s), QString());
        QCOMPARE(startMenuNameOf(apps, QString()), QString());
    }

    // A description that reads well is the name; a garbled one gives way to
    // the Start menu's name, and is read again only where there is none.
    void programLabelOrder()
    {
        int asked = 0;
        const auto listed = [&](const QString& name) {
            return [&asked, name] {
                ++asked;
                return name;
            };
        };
        QCOMPARE(programLabel(u"微信"_s, listed(u"WeChat"_s)), u"微信"_s);
        QCOMPARE(programLabel(QString(), listed(u"WeChat"_s)), QString());
        QCOMPARE(asked, 0); // the list is not looked through for a name that reads well
        QCOMPARE(programLabel(garbled(u"帮帮截图工具"_s), listed(u"帮帮截图"_s)), u"帮帮截图"_s);
        QCOMPARE(programLabel(garbled(u"服务器"_s), listed(u"某某服务器"_s)), u"某某服务器"_s);
        QCOMPARE(programLabel(garbled(u"帮帮截图工具"_s), listed(QString())), u"帮帮截图工具"_s);
        QCOMPARE(programLabel(garbled(u"服务器"_s), listed(QString())), u"服务"_s);
        QCOMPARE(asked, 4);
    }
};

QTEST_GUILESS_MAIN(MojibakeTest)
#include "tst_mojibake.moc"
