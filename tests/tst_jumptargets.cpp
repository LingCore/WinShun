#include "platform/JumpTargets.h"

#include <QtTest>

#include <string>
#include <vector>

using namespace ws;

namespace {

using Folders = std::vector<std::wstring>;

const std::wstring kTc = L"D:\\项目\\合同";
const std::wstring kExplorer = L"C:\\Users\\me\\Downloads";
const std::wstring kTab = L"E:\\照片\\2026";
const std::wstring kWindows = L"C:\\Windows";
const std::wstring kTcOtherwise = L"d:\\项目\\合同\\"; // the same folder, written another way

} // namespace

class JumpTargetsTest : public QObject {
    Q_OBJECT

private slots:
    void mappedDriveAcrossSessions()
    {
        const std::wstring folder = LR"(Z:\项目 1\资料)";
        const std::wstring remote = LR"(\\server\share\项目 1\资料)";
        unsigned int type = DRIVE_REMOTE;
        unc::DiskProbe disk;
        disk.driveType = [&](std::wstring_view) { return type; };
        disk.mappedDrive = [&](std::wstring_view path) { return path == folder ? remote : std::wstring(); };
        QCOMPARE(jumptargets::destination(folder, false, disk), folder);
        QCOMPARE(jumptargets::destination(folder, true, disk), remote);
        type = DRIVE_NO_ROOT_DIR;
        QCOMPARE(jumptargets::destination(folder, false, disk), remote);
        QCOMPARE(jumptargets::destination(remote, true, disk), remote);
        QCOMPARE(jumptargets::destination(kTab, true, disk), kTab);
        type = DRIVE_FIXED; // a remembered mapping must not shadow a local disk
        QCOMPARE(jumptargets::destination(folder, true, disk), folder);
    }

    // GitHub #561: Total Commander minimized (behind every window) or in the
    // notification area (not among them), an Explorer window open as well:
    // the folder of the window used last comes first all the same.
    void windowUsedLastComesFirst()
    {
        QCOMPARE(jumptargets::ordered(kTc, Folders {kExplorer, kTab, kTc}), (Folders {kTc, kExplorer, kTab}));
        QCOMPARE(jumptargets::ordered(kTc, Folders {kExplorer}), (Folders {kTc, kExplorer}));
        QCOMPARE(jumptargets::ordered(kTc, Folders {}), (Folders {kTc}));
    }

    void withoutOneAsTheyAre()
    {
        QCOMPARE(jumptargets::ordered(std::wstring(), Folders {kExplorer, kTab}), (Folders {kExplorer, kTab}));
        QCOMPARE(jumptargets::ordered(std::wstring(), Folders {}), Folders {});
    }

    void eachFolderOnce()
    {
        // The same folder written another way is the same folder.
        const std::wstring other = L"d:\\项目\\合同\\";
        QCOMPARE(jumptargets::ordered(other, Folders {kExplorer, kTc, L"c:\\users\\ME\\downloads", {}}),
            (Folders {other, kExplorer}));
    }

    // A folder with more to it than its path (filemanager::Folder): by its path.
    void byPath()
    {
        struct Shown {
            std::wstring path;
            int in = 0;
            bool operator==(const Shown&) const = default;
        };
        const std::vector<Shown> open {{kExplorer, 1}, {kTc, 2}, {kTab, 1}};
        QVERIFY(jumptargets::ordered(Shown {kTc, 2}, open, &Shown::path)
            == (std::vector<Shown> {{kTc, 2}, {kExplorer, 1}, {kTab, 1}}));
        QVERIFY(jumptargets::ordered(Shown {}, open, &Shown::path) == open);
    }

    void firstPressGoesToTheFirst()
    {
        const Folders folders {kTc, kExplorer, kTab};
        QCOMPARE(jumptargets::next(folders, kWindows, {}), kTc);
        QCOMPARE(jumptargets::next(folders, {}, {}), kTc);
        // Already there without having been sent (it opened there): still the first.
        QCOMPARE(jumptargets::next(folders, kTc, {}), kTc);
        QCOMPARE(jumptargets::next(folders, kExplorer, {}), kTc);
    }

    // GitHub #553: pressed again where the last press left it, the next one.
    void pressedAgainGoesRound()
    {
        const Folders folders {kTc, kExplorer, kTab};
        QCOMPARE(jumptargets::next(folders, kTc, {kTc, kTc}), kExplorer);
        QCOMPARE(jumptargets::next(folders, kExplorer, {kExplorer, kTc}), kTab);
        QCOMPARE(jumptargets::next(folders, kTab, {kTab, kTc}), kTc);
        QCOMPARE(jumptargets::next(folders, kTcOtherwise, {kTc, kTc}), kExplorer);
    }

    void takenElsewhereStartsOver()
    {
        const Folders folders {kTc, kExplorer, kTab};
        QCOMPARE(jumptargets::next(folders, kWindows, {kExplorer, kTc}), kTc);
        QCOMPARE(jumptargets::next(folders, kTab, {kExplorer, kTc}), kTc);
    }

    // Since the last press its user went to another folder in the file
    // manager (or to another of its windows): that one is wanted now, not
    // the next of the old round, though the dialog has not moved.
    void anotherFolderInFrontStartsOver()
    {
        // Sent to Explorer's (the second then), Total Commander in front; now the tab's folder is.
        QCOMPARE(jumptargets::next({kTab, kTc, kExplorer}, kExplorer, {kExplorer, kTc}), kTab);
        // Sent to the one in front, which another has taken the place of.
        QCOMPARE(jumptargets::next({kExplorer, kTc, kTab}, kTc, {kTc, kTc}), kExplorer);
        QCOMPARE(jumptargets::next({kTab, kExplorer}, kTc, {kTc, kTc}), kTab);
    }

    void unreadableCountsAsStillThere()
    {
        // An administrator's dialog: where it is cannot be read.
        const Folders folders {kTc, kExplorer};
        QCOMPARE(jumptargets::next(folders, {}, {kTc, kTc}), kExplorer);
        QCOMPARE(jumptargets::next(folders, {}, {kExplorer, kTc}), kTc);
    }

    void oneFolderStays()
    {
        QCOMPARE(jumptargets::next({kTc}, kTc, {kTc, kTc}), kTc);
        QCOMPARE(jumptargets::next({}, kTc, {kTc, kTc}), std::wstring());
    }

    void sentToAFolderNoLongerShown()
    {
        // The window that showed it (behind the one in front) was closed since.
        QCOMPARE(jumptargets::next({kTc, kTab}, kExplorer, {kExplorer, kTc}), kTc);
    }

    void goesByItself_data()
    {
        QTest::addColumn<bool>("first");
        QTest::addColumn<bool>("fromManager");
        QTest::addColumn<bool>("atOpen");
        QTest::addColumn<bool>("ownBox");
        QTest::addColumn<bool>("goes");
        QTest::newRow("a dialog comes up") << true << false << true << false << true;
        QTest::newRow("comes up, only on the way back") << true << false << false << false << false;
        QTest::newRow("comes up from the file manager") << true << true << false << false << true;
        QTest::newRow("back from the file manager") << false << true << true << false << true;
        QTest::newRow("back, only on the way back") << false << true << false << false << true;
        QTest::newRow("back from another program") << false << false << true << false << false;
        // GitHub #644: "extract to" and an installer's folder come up filled in.
        QTest::newRow("own box comes up") << true << false << true << true << false;
        QTest::newRow("own box comes up from the file manager") << true << true << true << true << false;
        QTest::newRow("own box, back from the file manager") << false << true << true << true << true;
    }

    void goesByItself()
    {
        QFETCH(bool, first);
        QFETCH(bool, fromManager);
        QFETCH(bool, atOpen);
        QFETCH(bool, ownBox);
        QFETCH(bool, goes);
        QCOMPARE(jumptargets::goesByItself(first, fromManager, atOpen, ownBox), goes);
    }
};

QTEST_APPLESS_MAIN(JumpTargetsTest)
#include "tst_jumptargets.moc"
