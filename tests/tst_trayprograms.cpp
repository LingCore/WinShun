#include "TrayPrograms.h"

#include <QtTest>

using namespace Qt::StringLiterals;
using namespace ws;

namespace {

AppInfo desktopApp(const QString& name, const QString& target, const QString& arguments = {})
{
    AppInfo app;
    app.name = name;
    app.id = target;
    app.target = target;
    app.arguments = arguments;
    app.kind = AppKind::Desktop;
    return app;
}

AppInfo packagedApp(const QString& name, const QString& folder)
{
    AppInfo app;
    app.name = name;
    app.id = name + u"_8wekyb3d8bbwe!App"_s;
    app.target = folder;
    app.kind = AppKind::Store;
    return app;
}

tray::Folders pcFolders()
{
    tray::Folders folders;
    folders.broad = {u"c:\\"_s, u"c:\\windows"_s, u"c:\\program files"_s, u"c:\\program files (x86)"_s,
        u"c:\\programdata"_s, u"c:\\users\\me"_s, u"c:\\users\\me\\appdata\\local"_s, u"c:\\users\\me\\appdata\\roaming"_s,
        u"c:\\users\\me\\appdata\\local\\programs"_s, u"d:\\"_s};
    folders.system = {u"c:\\windows"_s};
    return folders;
}

// Windows 10's TrayNotify\IconStreams: a 20-byte header, then one 1640-byte
// record per icon, the program's path first, in UTF-16 with its letters
// rotated by 13. The header words are those of a real Windows 10 22H2
// (19045): 20, 7, 65537, the number of records, 20.
QByteArray streamsOf(const QStringList& paths)
{
    QByteArray blob(20, '\0');
    const quint32 header[] {20, 7, 65537, static_cast<quint32>(paths.size()), 20};
    memcpy(blob.data(), header, sizeof(header));
    for (const QString& path : paths) {
        QByteArray record(tray::kStreamRecordSize, '\0');
        QString rotated = path;
        for (QChar& c : rotated) {
            const char16_t u = c.unicode();
            if (u >= u'a' && u <= u'z')
                c = QChar(u'a' + (u - u'a' + 13) % 26);
            else if (u >= u'A' && u <= u'Z')
                c = QChar(u'A' + (u - u'A' + 13) % 26);
        }
        memcpy(record.data(), rotated.utf16(), static_cast<size_t>(rotated.size()) * 2);
        blob.append(record);
    }
    return blob;
}

} // namespace

class TrayProgramsTest : public QObject {
    Q_OBJECT
private slots:
    void pathsAreComparedAlike()
    {
        QCOMPARE(tray::normalPath(u"C:/Program Files//Tencent\\Weixin\\Weixin.EXE"_s), u"c:\\program files\\tencent\\weixin\\weixin.exe"_s);
        QCOMPARE(tray::normalPath(u"D:\\Apps\\Foo\\"_s), u"d:\\apps\\foo"_s);
        QCOMPARE(tray::normalPath(u"\\\\?\\C:\\Foo\\a.exe"_s), u"c:\\foo\\a.exe"_s);
        QCOMPARE(tray::normalPath(u"D:\\"_s), u"d:\\"_s);
        QCOMPARE(tray::normalPath({}), QString());
    }

    void knownFolderPrefixIsExpanded()
    {
        const auto folderOf = [](const QString& guid) {
            return guid == u"{6D809377-6AF0-444B-8957-A3773F02200E}"_s ? u"C:\\Program Files"_s : QString();
        };
        QCOMPARE(tray::expandKnownFolder(u"{6D809377-6AF0-444B-8957-A3773F02200E}\\Tencent\\Weixin\\Weixin.exe"_s, folderOf),
            u"C:\\Program Files\\Tencent\\Weixin\\Weixin.exe"_s);
        // Not a folder Windows knows: left as it was, so that it matches nothing by mistake.
        QCOMPARE(tray::expandKnownFolder(u"{00000000-0000-0000-0000-000000000000}\\x.exe"_s, folderOf), QString());
        // A plain path stays.
        QCOMPARE(tray::expandKnownFolder(u"D:\\微信绿色版\\WeChat\\WeChat.exe"_s, folderOf), u"D:\\微信绿色版\\WeChat\\WeChat.exe"_s);
        QCOMPARE(tray::expandKnownFolder({}, folderOf), QString());
    }

    void iconStreamsGiveTheirPrograms()
    {
        // As that Windows has them: a known folder's id first for the programs Windows put there.
        const QStringList paths {u"{6D809377-6AF0-444B-8957-A3773F02200E}\\WinShun\\WinShun.exe"_s,
            u"C:\\Users\\ws\\AppData\\Local\\Microsoft\\OneDrive\\OneDrive.exe"_s, u"D:\\工具\\Tray.exe"_s};
        QCOMPARE(tray::decodeIconStreams(streamsOf(paths)), paths);
        QCOMPARE(tray::decodeIconStreams(streamsOf({})), QStringList());
        QCOMPARE(tray::decodeIconStreams({}), QStringList());
        // A count that claims more records than there are bytes: what is there is read, nothing beyond.
        QByteArray cut = streamsOf(paths);
        cut.truncate(20 + tray::kStreamRecordSize + 100);
        QCOMPARE(tray::decodeIconStreams(cut), QStringList {paths.first()});
        // Not this layout at all.
        QCOMPARE(tray::decodeIconStreams(QByteArray(7, 'x')), QStringList());
    }

    void sameProgramIsTheApp()
    {
        const AppList apps {desktopApp(u"微信"_s, u"C:\\Program Files\\Tencent\\Weixin\\Weixin.exe"_s),
            desktopApp(u"记事本"_s, u"C:\\Windows\\System32\\notepad.exe"_s)};
        QCOMPARE(tray::appFor(apps, u"c:/program files/tencent/weixin/WEIXIN.exe"_s, pcFolders()), std::optional<std::size_t>(0));
        // By the very program, anywhere, even in the Windows folder.
        QCOMPARE(tray::appFor(apps, u"C:\\Windows\\System32\\notepad.exe"_s, pcFolders()), std::optional<std::size_t>(1));
        const std::vector<std::optional<std::size_t>> batch = tray::appsFor(
            apps,
            {u"c:/program files/tencent/weixin/WEIXIN.exe"_s, u""_s, u"C:\\Program Files\\Tencent\\Weixin\\Weixin.exe"_s,
                u"D:\\Other\\unknown.exe"_s, u"C:\\Windows\\System32\\notepad.exe"_s},
            pcFolders());
        QCOMPARE(batch.size(), std::size_t(5));
        QCOMPARE(batch[0], std::optional<std::size_t>(0));
        QVERIFY(!batch[1]);
        QCOMPARE(batch[2], std::optional<std::size_t>(0));
        QVERIFY(!batch[3]);
        QCOMPARE(batch[4], std::optional<std::size_t>(1));
    }

    void aTrayProgramBesideTheLauncherIsTheApp()
    {
        // 火绒: the tray program sits in the folder of the program the shortcut starts; its log
        // shortcut passes an argument, its uninstaller is an auxiliary.
        AppInfo uninstall = desktopApp(u"卸载火绒"_s, u"C:\\Program Files\\Huorong\\Sysdiag\\uninst.exe"_s);
        uninstall.auxiliary = true;
        const AppList apps {uninstall,
            desktopApp(u"火绒日志"_s, u"C:\\Program Files\\Huorong\\Sysdiag\\bin\\HipsLog.exe"_s, u"log0"_s),
            desktopApp(u"火绒安全软件"_s, u"C:\\Program Files\\Huorong\\Sysdiag\\bin\\HipsMain.exe"_s)};
        QCOMPARE(tray::appFor(apps, u"C:\\Program Files\\Huorong\\Sysdiag\\bin\\HipsTray.exe"_s, pcFolders()), std::optional<std::size_t>(2));
    }

    void aTrayProgramBelowTheLauncherIsTheApp()
    {
        // 钉钉: the shortcut starts a launcher (with an argument) one folder up; it is the only
        // program there.
        const AppList apps {desktopApp(u"钉钉"_s, u"C:\\Program Files (x86)\\DingDing\\DingtalkLauncher.exe"_s, u"/run:winmenu"_s),
            desktopApp(u"DingTalk Official Website"_s, u"C:\\Program Files (x86)\\DingDing\\DingTalk Official Website.url"_s)};
        QCOMPARE(tray::appFor(apps, u"C:\\Program Files (x86)\\DingDing\\main\\current_new\\DingTalk.exe"_s, pcFolders()),
            std::optional<std::size_t>(0));
        // Too far up to be the same program's.
        QVERIFY(!tray::appFor(apps, u"C:\\Program Files (x86)\\DingDing\\a\\b\\c\\d\\Deep.exe"_s, pcFolders()));
    }

    void twoProgramsInOneFolderAreNotGuessedBetween()
    {
        const AppList apps {desktopApp(u"A"_s, u"D:\\Tools\\Suite\\a.exe"_s), desktopApp(u"B"_s, u"D:\\Tools\\Suite\\b.exe"_s)};
        QVERIFY(!tray::appFor(apps, u"D:\\Tools\\Suite\\c.exe"_s, pcFolders()));
        QCOMPARE(tray::appFor(apps, u"D:\\Tools\\Suite\\b.exe"_s, pcFolders()), std::optional<std::size_t>(1)); // itself: sure
    }

    void aFolderTooBroadSaysNothing()
    {
        // A shortcut straight into Program Files or the Windows folder is of that program only.
        const AppList apps {desktopApp(u"Reg"_s, u"C:\\Windows\\regedit.exe"_s), desktopApp(u"Top"_s, u"C:\\Program Files\\top.exe"_s),
            desktopApp(u"Root"_s, u"D:\\root.exe"_s), desktopApp(u"Mine"_s, u"C:\\Users\\me\\mine.exe"_s)};
        for (const QString& exe : {u"C:\\Windows\\System32\\SecurityHealthSystray.exe"_s, u"C:\\Windows\\SystemApps\\x\\y.exe"_s,
                 u"C:\\Program Files\\Other\\o.exe"_s, u"D:\\other.exe"_s, u"C:\\Users\\me\\AppData\\Local\\Foo\\f.exe"_s})
            QVERIFY2(!tray::appFor(apps, exe, pcFolders()), qUtf8Printable(exe));
    }

    void hostedAndAuxiliaryAppsAreNeverIt()
    {
        AppInfo hosted = desktopApp(u"开发者命令提示"_s, u"C:\\Windows\\System32\\cmd.exe"_s, u"/k vcvars64.bat"_s);
        hosted.hosted = true;
        AppInfo manual = desktopApp(u"Manual"_s, u"D:\\Foo\\Bar\\readme.exe"_s);
        manual.auxiliary = true;
        const AppList apps {hosted, manual};
        QVERIFY(!tray::appFor(apps, u"C:\\Windows\\System32\\cmd.exe"_s, pcFolders()));
        QVERIFY(!tray::appFor(apps, u"D:\\Foo\\Bar\\readme.exe"_s, pcFolders()));
        QVERIFY(!tray::appFor(apps, u"D:\\Foo\\Bar\\x.exe"_s, pcFolders()));
    }

    void theHiddenMainWindowIsTheCaptionedResizableOne()
    {
        // WeChat's windows as they were read off it, 2026-12-15 (150 %): the login window of a second start,
        // the message windows of the system and of its tray icon (the latter captioned, larger, no sizing frame),
        // and the main window, hidden.
        const auto window = [](quint32 style, int width, int height, bool visible, const QString& title, quint32 exStyle = 0x100,
                                bool owned = false, const QString& className = {}) {
            tray::WindowFacts facts;
            facts.style = style;
            facts.exStyle = exStyle;
            facts.width = width;
            facts.height = height;
            facts.visible = visible;
            facts.owned = owned;
            facts.title = title;
            facts.className = className;
            return facts;
        };
        std::vector<tray::WindowFacts> nativeApp {
            window(0x96C40000, 442, 581, true, u"微信"_s), // visible window
            window(0x04C00000, 202, 56, false, {}), // system message window
            window(0x86C70000, 1320, 1217, false, u"应用主窗"_s, 0x100, false, u"StandardFrame"_s), // non-Qt hidden main window
            window(0x04C00000, 1920, 1117, false, u"WxTrayIconMessageWindow"_s),
        };
        QCOMPARE(tray::hiddenMainWindow(nativeApp), std::optional<std::size_t>(2));

        // GitHub #774: hidden Qt5/Qt6 QWidget windows (e.g. WeChat 4.x Qt51514QWindowIcon)
        // must NOT be picked for external ShowWindowAsync, which leaves Qt's WA_Mapped false
        // and paints an unresponsive window. They are restored via UIA tray icon Invoke instead.
        QVERIFY(tray::isQtWindowClass(u"Qt51514QWindowIcon"_s));
        QVERIFY(tray::isQtWindowClass(u"Qt6120QWindowIcon"_s));
        QVERIFY(!tray::isQtWindowClass(u"WeChatMainWndForPC"_s));
        QVERIFY(!tray::isQtWindowClass(u"Chrome_WidgetWin_1"_s));
        std::vector<tray::WindowFacts> weixinQt {
            window(0x86C70000, 1320, 1217, false, u"微信"_s, 0x100, false, u"Qt51514QWindowIcon"_s),
        };
        QVERIFY(!tray::hiddenMainWindow(weixinQt));
        // GitHub #859: hasHiddenMainWindow DOES recognize Qt hidden main windows
        // (WeChat 4.x closed to tray) so All search can offer Enter-to-wake, while
        // tray-only helpers (message windows / tool windows / Chrome background) return false.
        QVERIFY(tray::hasHiddenMainWindow(weixinQt));
        QVERIFY(tray::hasHiddenMainWindow(nativeApp));
        QVERIFY(!tray::hasHiddenMainWindow({nativeApp[0], nativeApp[1], nativeApp[3]}));
        QVERIFY(!tray::hasHiddenMainWindow({}));

        // Tray icon tooltip matching for UIA Invoke (#774).
        QVERIFY(tray::trayIconNameMatches(u"微信"_s, {u"微信"_s, u"Weixin"_s}));
        QVERIFY(tray::trayIconNameMatches(u"微信 - 2条新消息"_s, {u"微信"_s, u"Weixin"_s}));
        QVERIFY(tray::trayIconNameMatches(u"Weixin (在线)"_s, {u"微信"_s, u"Weixin"_s}));
        QVERIFY(!tray::trayIconNameMatches(u"微信开发者工具"_s, {u"微信"_s}));
        QVERIFY(!tray::trayIconNameMatches(u"网络"_s, {u"微信"_s}));

        // None of them fits: nothing is shown, the program is started.
        QVERIFY(!tray::hiddenMainWindow({nativeApp[0], nativeApp[1], nativeApp[3]}));
        QVERIFY(!tray::hiddenMainWindow({}));
        // Each reason by itself: a window with an owner, a tool window, one that cannot be activated, no title, too small.
        constexpr quint32 resizable = 0x86C70000;
        QVERIFY(!tray::hiddenMainWindow({window(resizable, 900, 700, false, u"x"_s, 0x100, true)}));
        QVERIFY(!tray::hiddenMainWindow({window(resizable, 900, 700, false, u"x"_s, 0x80)}));
        QVERIFY(!tray::hiddenMainWindow({window(resizable, 900, 700, false, u"x"_s, 0x08000000)}));
        QVERIFY(!tray::hiddenMainWindow({window(resizable, 900, 700, false, {})}));
        QVERIFY(!tray::hiddenMainWindow({window(resizable, 250, 700, false, u"x"_s)}));
        QVERIFY(!tray::hiddenMainWindow({window(resizable, 900, 150, false, u"x"_s)}));
        // One a frame to maximize by, not to drag the edge by (a dialog-like main window): still one.
        QCOMPARE(tray::hiddenMainWindow({window(0x86CF0000 & ~0x40000u, 800, 600, false, u"x"_s)}), std::optional<std::size_t>(0));
        // The largest of several.
        QCOMPARE(tray::hiddenMainWindow({window(resizable, 800, 600, false, u"a"_s), window(resizable, 1000, 800, false, u"b"_s)}),
            std::optional<std::size_t>(1));
    }

    void aPackagedAppOwnsItsFolder()
    {
        const AppList apps {packagedApp(u"Telegram"_s, u"C:\\Program Files\\WindowsApps\\Telegram.Desktop_5.0_x64__abc"_s),
            packagedApp(u"计算器"_s, u"C:\\Windows\\SystemApps\\Calc_1.0"_s)};
        QCOMPARE(tray::appFor(apps, u"C:\\Program Files\\WindowsApps\\Telegram.Desktop_5.0_x64__abc\\Telegram.exe"_s, pcFolders()),
            std::optional<std::size_t>(0));
        // Built into Windows: its folder is the system's.
        QVERIFY(!tray::appFor(apps, u"C:\\Windows\\SystemApps\\Calc_1.0\\Calc.exe"_s, pcFolders()));
        QVERIFY(!tray::appFor(apps, u"C:\\Program Files\\WindowsApps\\Other_1.0\\o.exe"_s, pcFolders()));
    }
};

QTEST_GUILESS_MAIN(TrayProgramsTest)
#include "tst_trayprograms.moc"
