// ws::pathbox: windows of other programs that take a folder in a box of
// their own (PathBoxDialog.h), against stand-ins made of real controls
// (FakePathBoxDialog.h). 7-Zip's and WinRAR's are known only in those
// programs: copies of this test named 7zG.exe and WinRAR.exe run sevenZip and
// winRar (ctest -R tst_pathbox_), and under its own name the same windows are
// left alone. realBandizip drives the real program, when told where it is.
#include "FakePathBoxDialog.h"
#include "PathBoxDialog.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>

#include <windows.h>
#include <commctrl.h>

namespace pb = ws::pathbox;
using fakepathbox::make;
using fakepathbox::SevenZipDialog;
using fakepathbox::TreeBoxDialog;
using fakepathbox::WinRarDialog;

namespace {

bool runsAs(const char* program)
{
    return QFileInfo(QCoreApplication::applicationFilePath()).fileName().compare(QLatin1String(program), Qt::CaseInsensitive) == 0;
}

HWND visibleWindowOf(DWORD process)
{
    struct Search {
        DWORD process;
        HWND found = nullptr;
    } search {process};
    ::EnumWindows([](HWND window, LPARAM data) -> BOOL {
        auto* s = reinterpret_cast<Search*>(data);
        DWORD pid = 0;
        ::GetWindowThreadProcessId(window, &pid);
        if (pid != s->process || !::IsWindowVisible(window))
            return TRUE;
        s->found = window;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found;
}

} // namespace

class TestPathBox : public QObject {
    Q_OBJECT
private slots:
    void looksLikePath_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<bool>("path");
        QTest::newRow("drive root") << QStringLiteral("C:\\") << true;
        QTest::newRow("folder") << QStringLiteral("d:\\新 项目\\a b") << true;
        QTest::newRow("unc") << QStringLiteral("\\\\server\\share\\x") << true;
        QTest::newRow("empty") << QString() << false;
        QTest::newRow("words") << QStringLiteral("search here") << false;
        QTest::newRow("drive alone") << QStringLiteral("C:") << false;
        QTest::newRow("drive relative") << QStringLiteral("C:folder") << false;
        QTest::newRow("rooted") << QStringLiteral("\\folder") << false;
        QTest::newRow("server alone") << QStringLiteral("\\\\server") << false;
        QTest::newRow("server and slash") << QStringLiteral("\\\\server\\") << false;
        QTest::newRow("device") << QStringLiteral("\\\\.\\C:\\x") << false;
        QTest::newRow("url") << QStringLiteral("https://example.com/a") << false;
    }

    void looksLikePath()
    {
        QFETCH(QString, text);
        QFETCH(bool, path);
        QCOMPARE(pb::looksLikePath(text.toStdWString()), path);
    }

    // Bandizip's kind: the folder goes into the box, the program hears of the
    // edit (its tree follows), an entry of the list chosen before is no
    // longer, and nothing is confirmed.
    void treeAndBox_data()
    {
        QTest::addColumn<bool>("plainEdit");
        QTest::addColumn<QString>("folder");
        QTest::newRow("combo") << false << QStringLiteral("D:\\target");
        QTest::newRow("combo, named like a file") << false << QStringLiteral("D:\\a.zip");
        QTest::newRow("combo, non-ascii and space") << false << QStringLiteral("E:\\目标 文件夹\\子 目录");
        QTest::newRow("combo, share") << false << QStringLiteral("\\\\server\\share\\工具");
        QTest::newRow("edit") << true << QStringLiteral("D:\\目标 文件夹");
    }

    void treeAndBox()
    {
        QFETCH(bool, plainEdit);
        QFETCH(QString, folder);
        TreeBoxDialog dialog(L"C:\\Users", plainEdit);
        QVERIFY(dialog.valid());
        if (dialog.combo()) {
            ::SendMessageW(dialog.combo(), CB_SETCURSEL, 1, 0);
            QCOMPARE(dialog.path(), std::wstring(L"D:\\earlier two"));
        }
        const pb::Box box = pb::find(dialog.handle());
        QVERIFY(box);
        QCOMPARE(box.edit, dialog.edit());
        QCOMPARE(box.combo, dialog.combo());
        QVERIFY(!box.show);
        QCOMPARE(pb::folder(box), dialog.path());

        QVERIFY(pb::setFolder(box, folder.toStdWString()));
        QCOMPARE(dialog.path(), folder.toStdWString());
        QCOMPARE(pb::folder(box), folder.toStdWString());
        QTRY_COMPARE(dialog.shown(), folder.toStdWString()); // told of the edit: posted
        QVERIFY(dialog.edits() >= 1);
        if (dialog.combo())
            QCOMPARE(::SendMessageW(dialog.combo(), CB_GETCURSEL, 0, 0), LRESULT(CB_ERR));
        QVERIFY(dialog.answers().empty());
        QVERIFY(::IsWindow(dialog.handle()));
    }

    // Known by the path in its box; once known, the caller may say so, and it
    // stays one whatever the user is typing there.
    void treeAndBoxByItsText()
    {
        TreeBoxDialog dialog(L"type to search");
        QVERIFY(dialog.valid());
        QVERIFY(!pb::find(dialog.handle()));
        QVERIFY(pb::find(dialog.handle(), true));
        ::SetWindowTextW(dialog.edit(), L"\\\\nas\\media");
        QVERIFY(pb::find(dialog.handle()));
        ::SetWindowTextW(dialog.edit(), L"");
        QVERIFY(!pb::find(dialog.handle()));
        QVERIFY(pb::find(dialog.handle(), true));
    }

    // 7-Zip's OK answers with the list's selected entry before the text: after
    // setFolder it answers with the folder. Only in 7zG.exe / 7zFM.exe.
    void sevenZip_data()
    {
        QTest::addColumn<bool>("zs");
        QTest::newRow("7-Zip") << false;
        QTest::newRow("7-Zip ZS") << true;
    }

    void sevenZip()
    {
        QFETCH(bool, zs);
        SevenZipDialog dialog(zs ? SevenZipDialog::ExtractZs : SevenZipDialog::Extract);
        const std::wstring before = dialog.answer();
        QCOMPARE(before, std::wstring(L"C:\\extracted before\\"));
        const pb::Box box = pb::find(dialog.handle(), true);
        if (!runsAs("7zG.exe")) {
            QVERIFY(!box);
            QCOMPARE(dialog.answer(), before);
            return;
        }
        QVERIFY(box);
        QCOMPARE(box.combo, dialog.path());
        QVERIFY(!box.show);
        QCOMPARE(pb::folder(box), before);
        const std::wstring folder = L"E:\\解压 到这里\\a.7z";
        QVERIFY(pb::setFolder(box, folder));
        QCOMPARE(dialog.answer(), folder);
        QCOMPARE(pb::folder(box), folder);
        QVERIFY(dialog.answers().empty());
        // Not the Extract window: one of its lists missing.
        ::DestroyWindow(::GetDlgItem(dialog.handle(), 103));
        QVERIFY(!pb::find(dialog.handle(), true));
    }

    // "Add to Archive" numbers its first controls as "Extract" does, but its
    // box is the archive's name: a folder written there renamed the archive
    // to the folder (GitHub #644). Left alone, in 7-Zip as anywhere.
    void sevenZipAddToArchive()
    {
        SevenZipDialog dialog(SevenZipDialog::AddToArchive);
        QVERIFY(!pb::find(dialog.handle()));
        QVERIFY(!pb::find(dialog.handle(), true));
        QCOMPARE(dialog.answer(), std::wstring(L"Jh.7z"));
    }

    // WinRAR's: the box on the first page, then "Display" pressed for the
    // folder just written; on the other page (the first one hidden) as well.
    // Only in WinRAR.exe.
    void winRar()
    {
        WinRarDialog dialog;
        const std::wstring before = dialog.text();
        const pb::Box box = pb::find(dialog.handle(), true);
        if (!runsAs("WinRAR.exe")) {
            QVERIFY(!box);
            return;
        }
        QVERIFY(box);
        QCOMPARE(box.combo, dialog.path());
        QVERIFY(box.show);
        QCOMPARE(pb::folder(box), before);
        const std::wstring folder = L"E:\\解压 到这里";
        QVERIFY(pb::setFolder(box, folder));
        QCOMPARE(dialog.text(), folder);
        QTRY_COMPARE(dialog.displayed().size(), std::size_t(1)); // posted
        QCOMPARE(dialog.displayed().front(), folder);
        ::ShowWindow(dialog.page(), SW_HIDE);
        const pb::Box hidden = pb::find(dialog.handle());
        QVERIFY(hidden);
        QVERIFY(pb::setFolder(hidden, L"D:\\other"));
        QCOMPARE(dialog.text(), std::wstring(L"D:\\other"));
        QTRY_COMPARE(dialog.displayed().size(), std::size_t(2));
        QCOMPARE(dialog.answers(), 0);
        ::EnableWindow(dialog.path(), FALSE);
        QVERIFY(!pb::find(dialog.handle()));
    }

};

QTEST_MAIN(TestPathBox)
#include "tst_pathbox.moc"
