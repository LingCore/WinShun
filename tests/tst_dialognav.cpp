// Unit tests for the Qt-free classifier the #104 service helper relies on
// (ws::dialognav), and for the service's folder-request check and the
// quoting of the helper's command line. The UI-Automation tree walk needs real
// elevated dialogs and is covered by the live test. Here: Inno Setup,
// SHBrowseForFolder, the directory check, and the address-bar route against a
// synthetic Open dialog (FakeFileDialog.h, shared with tst_filedialog); and
// the file-name-box route (GitHub #143) against the Windows XP style and, in
// a copy of this test named acad.exe (ctest -R tst_dialognav_cad), against
// the stand-in for AutoCAD's own window (FakeCustomFileDialog.h).
#include "FixtureIme.h"
#include "DialogNav.h"
#include "FakeCustomFileDialog.h"
#include "FakeFileDialog.h"
#include "FakePathBoxDialog.h"
#include "FakePulsePickerDialog.h"
#include "ServiceLocation.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>

#include <windows.h>
#include <shellapi.h> // CommandLineToArgvW
#include <shlobj.h> // SHGetLocalizedName, IShellItem
#include <wrl/client.h>

#include <chrono>
#include <future>
#include <vector>

using ws::dialognav::Kind;
namespace dn = ws::dialognav;
using namespace std::chrono_literals;

namespace {
// The arguments CommandLineToArgvW makes of `command` (empty if it fails).
QStringList argvOf(const std::wstring& command)
{
    int argc = 0;
    LPWSTR* argv = ::CommandLineToArgvW(command.c_str(), &argc);
    if (!argv)
        return {};
    const auto freeArgv = qScopeGuard([argv] { ::LocalFree(argv); });
    QStringList result;
    for (int i = 0; i < argc; ++i)
        result << QString::fromWCharArray(argv[i]);
    return result;
}

// A folder path of about `length` characters: "C:\" then 10-character
// segments, with `trailingSlash` as asked.
QString longFolder(int length, bool trailingSlash)
{
    QString path = QStringLiteral("C:\\");
    for (int i = 0; path.size() < length; ++i)
        path += QStringLiteral("seg %1\\").arg(i, 5, 10, QLatin1Char('0'));
    if (!trailingSlash)
        path.chop(1);
    return path;
}

void registerClass(const wchar_t* name, const wchar_t* base = nullptr)
{
    WNDCLASSW wc {};
    if (base)
        ::GetClassInfoW(nullptr, base, &wc);
    else
        wc.lpfnWndProc = ::DefWindowProcW;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.lpszClassName = name;
    ::RegisterClassW(&wc);
}

// The Windows XP style as far as dialognav looks at it: the view, the file
// name box (cmb13, a combo box with its edit field) and OK. OK does with the
// box what the common dialog does: a folder there is gone to and the box
// emptied; anything else is the dialog's answer. Or, `answersOnOk`, a window
// that takes OK for its answer whatever the box holds, and closes.
class LegacyDialog {
public:
    explicit LegacyDialog(bool answersOnOk = false)
        : m_answersOnOk(answersOnOk)
    {
        m_window = make(L"#32770", nullptr, 0, 0);
        make(L"SHELLDLL_DefView", m_window, 0, 0);
        m_combo = make(L"ComboBox", m_window, CBS_DROPDOWN, 0x47C);
        m_edit = ::FindWindowExW(m_combo, nullptr, L"Edit", nullptr);
        m_ok = make(L"Button", m_window, 0, IDOK);
        ::SetWindowTextW(m_edit, L"keep name.txt");
        ::SetWindowLongPtrW(m_window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        m_previous = reinterpret_cast<WNDPROC>(::SetWindowLongPtrW(m_window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&proc)));
    }
    ~LegacyDialog()
    {
        if (::IsWindow(m_window))
            ::DestroyWindow(m_window);
    }
    LegacyDialog(const LegacyDialog&) = delete;
    LegacyDialog& operator=(const LegacyDialog&) = delete;

    HWND handle() const { return m_window; }
    HWND ok() const { return m_ok; }
    HWND combo() const { return m_combo; }
    bool valid() const { return m_window && m_combo && m_edit && m_ok; }
    QString fileName() const
    {
        wchar_t text[1024] {};
        ::GetWindowTextW(m_edit, text, 1024);
        return QString::fromWCharArray(text);
    }
    const QStringList& entered() const { return m_entered; }
    int answers() const { return m_answers; }

private:
    static HWND make(const wchar_t* type, HWND parent, DWORD style, int id)
    {
        return ::CreateWindowExW(0, type, L"", (parent ? WS_CHILD : WS_POPUP) | WS_VISIBLE | style, -20000, -20000, 400, 200,
            parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), ::GetModuleHandleW(nullptr), nullptr);
    }
    static LRESULT CALLBACK proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        auto* self = reinterpret_cast<LegacyDialog*>(::GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message != WM_COMMAND || LOWORD(wParam) != IDOK)
            return ::CallWindowProcW(self->m_previous, window, message, wParam, lParam);
        const QString name = self->fileName();
        const DWORD attributes = ::GetFileAttributesW(name.toStdWString().c_str());
        if (!self->m_answersOnOk && attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
            self->m_entered.push_back(name);
            ::SetWindowTextW(self->m_edit, L"");
            return 0;
        }
        ++self->m_answers;
        if (self->m_answersOnOk)
            ::DestroyWindow(window);
        return 0;
    }

    bool m_answersOnOk;
    HWND m_window = nullptr;
    HWND m_combo = nullptr;
    HWND m_edit = nullptr;
    HWND m_ok = nullptr;
    WNDPROC m_previous = nullptr;
    QStringList m_entered;
    int m_answers = 0;
};

bool runsAsCad()
{
    return QFileInfo(QCoreApplication::applicationFilePath()).fileName().compare(QStringLiteral("acad.exe"), Qt::CaseInsensitive) == 0;
}

struct Window {
    HWND handle = nullptr;
    Window(const wchar_t* type, HWND parent = nullptr, DWORD extra = 0, int id = 0)
        : handle(::CreateWindowExW(0, type, L"", (parent ? WS_CHILD : WS_POPUP) | WS_VISIBLE | extra, -20000, -20000,
            200, 100, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), ::GetModuleHandleW(nullptr), nullptr))
    {
    }
    ~Window()
    {
        if (handle)
            ::DestroyWindow(handle);
    }
};
} // namespace

class TestDialogNav : public QObject {
    Q_OBJECT
public:
    static void initMain() { disableFixtureIme(); }

private slots:
    void initTestCase()
    {
        for (const auto* name : {L"TSelectFolderForm", L"TSelectDirDlg", L"TFolderTreeView", L"TStartMenuFolderTreeView",
                 L"SysTreeView32", L"SHBrowseForFolder ShellNameSpace Control", L"SHELLDLL_DefView"})
            registerClass(name);
        for (const auto* name : {L"TNewPathEdit", L"TNewEdit", L"TEdit"})
            registerClass(name, L"Edit");
        registerClass(L"WsNavButton", L"Button");
    }

    void nullAndPlain()
    {
        QCOMPARE(dn::classify(nullptr), Kind::None);
        Window plain(L"#32770");
        QCOMPARE(dn::classify(plain.handle), Kind::None); // no controls yet
    }

    void innoFolder_data()
    {
        QTest::addColumn<QString>("form");
        QTest::addColumn<QString>("edit");
        QTest::newRow("current") << QStringLiteral("TSelectFolderForm") << QStringLiteral("TNewPathEdit");
        QTest::newRow("inno6") << QStringLiteral("TSelectDirDlg") << QStringLiteral("TNewEdit");
        QTest::newRow("old-edit") << QStringLiteral("TSelectDirDlg") << QStringLiteral("TEdit");
    }

    void innoFolder()
    {
        QFETCH(QString, form);
        QFETCH(QString, edit);
        Window dialog(form.toStdWString().c_str());
        Window tree(L"TFolderTreeView", dialog.handle);
        Window box(edit.toStdWString().c_str(), dialog.handle);
        QVERIFY(dialog.handle && tree.handle && box.handle);
        QCOMPARE(dn::classify(dialog.handle), Kind::Folder);
        ::ShowWindow(box.handle, SW_HIDE); // a hidden box is not the destination edit
        QCOMPARE(dn::classify(dialog.handle), Kind::None);
    }

    void rejectInnoLookalikes()
    {
        Window startMenu(L"TSelectFolderForm");
        Window smTree(L"TStartMenuFolderTreeView", startMenu.handle);
        Window smBox(L"TNewPathEdit", startMenu.handle);
        QCOMPARE(dn::classify(startMenu.handle), Kind::None);
        Window readOnly(L"TSelectFolderForm");
        Window roTree(L"TFolderTreeView", readOnly.handle);
        Window roBox(L"TNewPathEdit", readOnly.handle, ES_READONLY);
        QCOMPARE(dn::classify(readOnly.handle), Kind::None);
    }

    void browseOldStyle()
    {
        Window dialog(L"#32770");
        Window tree(L"SysTreeView32", dialog.handle, 0, 0x3741);
        Window ok(L"WsNavButton", dialog.handle, 0, IDOK);
        QVERIFY(dialog.handle && tree.handle && ok.handle);
        QCOMPARE(dn::classify(dialog.handle), Kind::Browse);
        ::DestroyWindow(ok.handle);
        ok.handle = nullptr;
        QCOMPARE(dn::classify(dialog.handle), Kind::None); // no OK button: not a browse dialog we drive
    }

    void browseNewStyle()
    {
        Window dialog(L"#32770");
        Window control(L"SHBrowseForFolder ShellNameSpace Control", dialog.handle);
        Window tree(L"SysTreeView32", control.handle);
        Window ok(L"WsNavButton", dialog.handle, 0, IDOK);
        QVERIFY(dialog.handle && control.handle && tree.handle && ok.handle);
        QCOMPARE(dn::classify(dialog.handle), Kind::Browse);
    }

    void existingDirectory()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const std::wstring path = QDir::toNativeSeparators(dir.path()).toStdWString();
        QVERIFY(dn::isExistingDirectory(path.c_str()));
        QVERIFY(!dn::isExistingDirectory((path + L"\\does-not-exist").c_str()));
        QVERIFY(!dn::isExistingDirectory(L""));
        const QString file = dir.path() + QStringLiteral("/a.txt");
        QFile f(file);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.close();
        QVERIFY(!dn::isExistingDirectory(QDir::toNativeSeparators(file).toStdWString().c_str())); // a file, not a folder
    }

    // As tst_filedialog's: the address bar gets the folder with a trailing
    // backslash, a folder that is gone (or a file) nothing at all.
    void addressBar_data()
    {
        QTest::addColumn<QString>("leaf"); // under a temporary folder; empty: that drive's root
        QTest::addColumn<bool>("slash");
        QTest::newRow("folder") << QStringLiteral("target") << false;
        QTest::newRow("with backslash") << QStringLiteral("target") << true;
        QTest::newRow("named like a file") << QStringLiteral("a.txt") << false;
        QTest::newRow("non-ascii, space") << QStringLiteral("目标 文件夹") << false;
        QTest::newRow("drive root") << QString() << false;
    }

    void addressBar()
    {
        QFETCH(QString, leaf);
        QFETCH(bool, slash);
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString base = QDir::toNativeSeparators(root.path());
        if (!leaf.isEmpty())
            QVERIFY(QDir(root.path()).mkdir(leaf));
        QString folder = leaf.isEmpty() ? base.left(3) : base + QLatin1Char('\\') + leaf;
        if (slash)
            folder += QLatin1Char('\\');
        fakedialog::OpenDialog dialog((base + QStringLiteral("\\start")).toStdWString());
        QVERIFY(dialog.valid());
        QCOMPARE(dn::classify(dialog.handle()), Kind::Open);
        QVERIFY(dn::navigateToFolder(dialog.handle(), folder.toStdWString()));
        QCOMPARE(dialog.entered().size(), std::size_t(1));
        const QString typed = folder.endsWith(QLatin1Char('\\')) ? folder : folder + QLatin1Char('\\');
        QCOMPARE(QString::fromStdWString(dialog.entered().front()), typed);
        QCOMPARE(QString::fromStdWString(dialog.fileName()), QString());
    }

    // No text box yet: one click on the crumbs makes it. A dialog that is
    // not DPI aware never shows the one it makes, which is used all the same.
    void addressBarByClick_data()
    {
        QTest::addColumn<bool>("shown");
        QTest::newRow("shown") << true;
        QTest::newRow("left hidden (not DPI aware)") << false;
    }

    void addressBarByClick()
    {
        QFETCH(bool, shown);
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QVERIFY(QDir(root.path()).mkdir(QStringLiteral("target")));
        const QString base = QDir::toNativeSeparators(root.path());
        const QString folder = base + QStringLiteral("\\target");
        fakedialog::OpenDialog dialog((base + QStringLiteral("\\start")).toStdWString(),
            shown ? fakedialog::AddressBox::ShownByClick : fakedialog::AddressBox::HiddenByClick);
        QVERIFY(dialog.valid());
        // From another thread, as by the helper: this one takes the posted
        // click (and the messages sent) meanwhile, and must till it is done:
        // GetWindowText among them waits on these windows with no timeout.
        auto going = std::async(std::launch::async,
            [&] { return dn::navigateToFolder(dialog.handle(), folder.toStdWString()); });
        while (going.wait_for(0ms) != std::future_status::ready)
            QTest::qWait(5);
        QVERIFY(going.get());
        QVERIFY(dialog.clicks() >= 1); // one, but another if this thread was held up past 300 ms
        QCOMPARE(dialog.entered().size(), std::size_t(1));
        QCOMPARE(QString::fromStdWString(dialog.entered().front()), folder + QLatin1Char('\\'));
        QCOMPARE(QString::fromStdWString(dialog.address()), QStringLiteral("Address: ") + folder);
        QCOMPARE(QString::fromStdWString(dialog.fileName()), QString());
    }

    void addressBarGone()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString base = QDir::toNativeSeparators(root.path());
        QFile file(root.filePath(QStringLiteral("note.txt")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        fakedialog::OpenDialog dialog((base + QStringLiteral("\\start")).toStdWString());
        QVERIFY(dialog.valid());
        const std::wstring before = dialog.address();
        for (const QString& gone : {base + QStringLiteral("\\gone"), base + QStringLiteral("\\note.txt")}) {
            QVERIFY(!dn::navigateToFolder(dialog.handle(), gone.toStdWString()));
            QVERIFY(dialog.entered().empty());
            QCOMPARE(QString::fromStdWString(dialog.fileName()), QString());
            QCOMPARE(QString::fromStdWString(dialog.address()), QString::fromStdWString(before));
        }
    }

    // The service hands the folder to the helper on its command line, which
    // the helper's argv (the CommandLineToArgvW rules) must give back intact.
    void quoteRoundTrip_data()
    {
        QTest::addColumn<QString>("folder");
        QTest::newRow("drive root") << QStringLiteral("C:\\");
        QTest::newRow("trailing slash, space") << QStringLiteral("D:\\a b\\");
        QTest::newRow("spaces") << QStringLiteral("C:\\Program Files (x86)\\Common Files");
        QTest::newRow("unc") << QStringLiteral("\\\\server\\share\\x");
        QTest::newRow("unc trailing slash") << QStringLiteral("\\\\server\\share x\\y\\");
        QTest::newRow("non-ascii") << QStringLiteral("F:\\wsnav104\\nav7731目标");
        QTest::newRow("no space") << QStringLiteral("C:\\Windows");
        QTest::newRow("long 259") << longFolder(259, false).left(259);
        QTest::newRow("long 300 slash") << longFolder(300, true);
        QTest::newRow("long 1000") << longFolder(1000, false);
        QTest::newRow("long 32000 slash") << longFolder(32000, true);
        // Beyond what a folder request may hold, for the quoting itself.
        QTest::newRow("three trailing slashes") << QStringLiteral("C:\\a\\\\\\");
        QTest::newRow("embedded quote") << QStringLiteral("a\"b");
        QTest::newRow("slash quote") << QStringLiteral("a\\\"b");
        QTest::newRow("slashes quote slash") << QStringLiteral("a\\\\\"b\\");
        QTest::newRow("empty") << QString();
    }

    void quoteRoundTrip()
    {
        QFETCH(QString, folder);
        const std::wstring command = L"\"C:\\Program Files\\WinShun\\WinShunService.exe\" --navigate-dialog 1234 "
            + dn::quoteArgument(folder.toStdWString());
        const QStringList argv = argvOf(command);
        QCOMPARE(argv.size(), 4);
        QCOMPARE(argv.at(1), QStringLiteral("--navigate-dialog"));
        QCOMPARE(argv.at(3), folder);
    }

    void naiveQuotingLosesDriveRoot()
    {
        // The quoting the service used before: "C:\" escapes its own closing
        // quote, so the helper got `C:"` and refused it.
        const QStringList argv = argvOf(L"x.exe --navigate-dialog 1 \"C:\\\"");
        QCOMPARE(argv.size(), 4);
        QCOMPARE(argv.at(3), QStringLiteral("C:\""));
        QCOMPARE(QString::fromStdWString(dn::quoteArgument(L"C:\\")), QStringLiteral("\"C:\\\\\""));
    }

    // What the service checks before it builds that command line (string
    // rules only: it never looks the path up as LocalSystem).
    void folderRequest_data()
    {
        QTest::addColumn<QString>("folder");
        QTest::addColumn<bool>("valid");
        QTest::newRow("drive root") << QStringLiteral("C:\\") << true;
        QTest::newRow("lower-case drive") << QStringLiteral("d:\\x") << true;
        QTest::newRow("spaces") << QStringLiteral("C:\\Program Files\\Oray") << true;
        QTest::newRow("trailing slash") << QStringLiteral("D:\\a b\\") << true;
        QTest::newRow("non-ascii") << QStringLiteral("F:\\wsnav104\\nav7731目标") << true;
        QTest::newRow("unc share") << QStringLiteral("\\\\server\\share") << true;
        QTest::newRow("unc folder") << QStringLiteral("\\\\server\\share\\x\\") << true;
        QTest::newRow("at the limit") << longFolder(400, false).left(int(dn::kMaxFolderChars)) << true;

        QTest::newRow("empty") << QString() << false;
        QTest::newRow("too long") << longFolder(400, false).left(int(dn::kMaxFolderChars) + 1) << false;
        QTest::newRow("relative") << QStringLiteral("relative\\x") << false;
        QTest::newRow("drive only") << QStringLiteral("C:") << false;
        QTest::newRow("drive-relative") << QStringLiteral("C:x") << false;
        QTest::newRow("rooted") << QStringLiteral("\\x") << false;
        QTest::newRow("forward slashes") << QStringLiteral("C:/x") << false;
        QTest::newRow("quote") << QStringLiteral("C:\\a\"b") << false;
        QTest::newRow("tab") << QStringLiteral("C:\\a\tb") << false;
        QTest::newRow("newline") << QStringLiteral("C:\\a\nb") << false;
        QTest::newRow("del") << (QStringLiteral("C:\\a") + QChar(0x7F)) << false;
        QTest::newRow("c1 control") << (QStringLiteral("C:\\a") + QChar(0x85)) << false;
        QTest::newRow("nul") << (QStringLiteral("C:\\a") + QChar(0) + QStringLiteral("b")) << false;
        QTest::newRow("stream colon") << QStringLiteral("C:\\a:b") << false;
        QTest::newRow("wildcard") << QStringLiteral("C:\\a*") << false;
        QTest::newRow("question mark") << QStringLiteral("C:\\a?") << false;
        QTest::newRow("angle") << QStringLiteral("C:\\a<b>") << false;
        QTest::newRow("pipe") << QStringLiteral("C:\\a|b") << false;
        QTest::newRow("dot segment") << QStringLiteral("C:\\.\\x") << false;
        QTest::newRow("dot-dot segment") << QStringLiteral("C:\\a\\..\\b") << false;
        QTest::newRow("empty segment") << QStringLiteral("C:\\a\\\\b") << false;
        QTest::newRow("doubled trailing slash") << QStringLiteral("C:\\a\\\\") << false;
        QTest::newRow("unc server only") << QStringLiteral("\\\\server") << false;
        QTest::newRow("unc no share") << QStringLiteral("\\\\server\\") << false;
        QTest::newRow("unc empty server") << QStringLiteral("\\\\\\x") << false;
        QTest::newRow("unc empty share") << QStringLiteral("\\\\server\\\\x") << false;
        QTest::newRow("unc dot-dot share") << QStringLiteral("\\\\server\\..\\x") << false;
        QTest::newRow("device path") << QStringLiteral("\\\\.\\PhysicalDrive0") << false;
        QTest::newRow("dot-dot server") << QStringLiteral("\\\\..\\x") << false;
        QTest::newRow("long-path prefix") << QStringLiteral("\\\\?\\C:\\x") << false;
    }

    void folderRequest()
    {
        QFETCH(QString, folder);
        QFETCH(bool, valid);
        QCOMPARE(dn::isValidFolderRequest(folder.toStdWString()), valid);
        // What the service accepts, the helper's argv gives back intact.
        if (valid) {
            const QStringList argv = argvOf(L"x.exe --navigate-dialog 1 " + dn::quoteArgument(folder.toStdWString()));
            QCOMPARE(argv.size(), 4);
            QCOMPARE(argv.at(3), folder);
        }
    }

    // A file's name sent along with its folder (GitHub #353): one name, never
    // a path, a stream or a wildcard; the helper's argv gives it back intact.
    void fileNameRequest_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<bool>("valid");
        QTest::newRow("plain") << QStringLiteral("roads.shp") << true;
        QTest::newRow("Chinese and spaces") << QStringLiteral("图纸 项目.dwg") << true;
        QTest::newRow("no extension") << QStringLiteral("README") << true;
        QTest::newRow("dots and brackets") << QStringLiteral("#1 a.b (copy) [2].txt") << true;
        QTest::newRow("at the limit") << QString(int(dn::kMaxFileNameChars), QLatin1Char('a')) << true;
        QTest::newRow("leading dot") << QStringLiteral(".gitignore") << true;

        QTest::newRow("empty") << QString() << false;
        QTest::newRow("too long") << QString(int(dn::kMaxFileNameChars) + 1, QLatin1Char('a')) << false;
        QTest::newRow("dot") << QStringLiteral(".") << false;
        QTest::newRow("dot-dot") << QStringLiteral("..") << false;
        QTest::newRow("trailing space") << QStringLiteral("a.txt ") << false;
        QTest::newRow("trailing dot") << QStringLiteral("a.") << false;
        QTest::newRow("a path") << QStringLiteral("..\\up.txt") << false;
        QTest::newRow("absolute") << QStringLiteral("C:\\a.txt") << false;
        QTest::newRow("forward slash") << QStringLiteral("a/b.txt") << false;
        QTest::newRow("stream colon") << QStringLiteral("a.txt:x") << false;
        QTest::newRow("wildcard") << QStringLiteral("*.txt") << false;
        QTest::newRow("question mark") << QStringLiteral("a?.txt") << false;
        QTest::newRow("quote") << QStringLiteral("a\"b.txt") << false;
        QTest::newRow("angle") << QStringLiteral("a<b>.txt") << false;
        QTest::newRow("pipe") << QStringLiteral("a|b.txt") << false;
        QTest::newRow("tab") << QStringLiteral("a\tb.txt") << false;
        QTest::newRow("del") << (QStringLiteral("a") + QChar(0x7F)) << false;
        QTest::newRow("nul") << (QStringLiteral("a") + QChar(0) + QStringLiteral("b")) << false;
    }

    void fileNameRequest()
    {
        QFETCH(QString, name);
        QFETCH(bool, valid);
        QCOMPARE(dn::isValidFileName(name.toStdWString()), valid);
        if (valid) {
            const QStringList argv = argvOf(L"x.exe --navigate-dialog 1 " + dn::quoteArgument(L"C:\\") + L" "
                + dn::quoteArgument(name.toStdWString()));
            QCOMPARE(argv.size(), 5);
            QCOMPARE(argv.at(3), QStringLiteral("C:\\"));
            QCOMPARE(argv.at(4), name);
        }
    }

    // Gone to the folder, the file's name in the box (GitHub #353), and
    // nothing pressed; a window that takes a folder names no file.
    void putsAFileName()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const std::wstring folder = QDir::toNativeSeparators(root.path()).toStdWString();
        const std::wstring name = L"图纸 项目.dwg";
        {
            fakedialog::OpenDialog dialog(folder + L"\\start");
            QVERIFY(dialog.valid());
            QVERIFY(dn::navigateToFolder(dialog.handle(), folder));
            QVERIFY(dn::putFileName(dialog.handle(), name));
            QCOMPARE(dialog.fileName(), name);
            QCOMPARE(dialog.entered().size(), std::size_t(1)); // the folder, in the address bar
            QVERIFY(!dn::putFileName(dialog.handle(), L"..\\up.txt"));
            QCOMPARE(dialog.fileName(), name);
        }
        {
            LegacyDialog dialog;
            QVERIFY(dn::navigateToFolder(dialog.handle(), folder));
            QVERIFY(dn::putFileName(dialog.handle(), name));
            QCOMPARE(dialog.fileName(), QString::fromStdWString(name));
            QCOMPARE(dialog.entered().size(), qsizetype(1));
            QCOMPARE(dialog.answers(), 0);
        }
        {
            fakepathbox::TreeBoxDialog dialog;
            QVERIFY(dialog.valid());
            QVERIFY(!dn::putFileName(dialog.handle(), name));
            QCOMPARE(dialog.path(), std::wstring(L"C:\\Users"));
        }
        QVERIFY(!dn::putFileName(nullptr, name));
    }

    // The Windows XP style has no address bar: the folder goes through the
    // file name box and OK, and the name that was there comes back (#143).
    void legacyByName_data()
    {
        QTest::addColumn<QString>("leaf");
        QTest::newRow("folder") << QStringLiteral("target");
        QTest::newRow("a folder named as a file") << QStringLiteral("target.txt");
        QTest::newRow("Chinese and spaces") << QStringLiteral("图纸 项目");
    }

    void legacyByName()
    {
        QFETCH(QString, leaf);
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QVERIFY(QDir(root.path()).mkdir(leaf));
        const QString target = QDir::toNativeSeparators(root.path() + QLatin1Char('/') + leaf);
        LegacyDialog dialog;
        QVERIFY(dialog.valid());
        QCOMPARE(dn::classify(dialog.handle()), Kind::Legacy);
        QVERIFY(dn::navigateToFolder(dialog.handle(), target.toStdWString()));
        QCOMPARE(dialog.entered(), QStringList {target + QLatin1Char('\\')}); // with the backslash: a folder or nothing
        QCOMPARE(dialog.fileName(), QStringLiteral("keep name.txt"));
        QCOMPARE(dialog.answers(), 0);
        QVERIFY(::IsWindow(dialog.handle()));
    }

    // Nothing is typed and OK never goes where it would not go to a folder.
    void legacyLeftAlone()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const std::wstring path = QDir::toNativeSeparators(root.path()).toStdWString();
        {
            LegacyDialog dialog; // the folder is gone
            QVERIFY(!dn::navigateToFolder(dialog.handle(), path + L"\\gone"));
            QCOMPARE(dialog.fileName(), QStringLiteral("keep name.txt"));
        }
        {
            LegacyDialog dialog; // OK greyed out: the program is not taking one now
            ::EnableWindow(dialog.ok(), FALSE);
            QVERIFY(!dn::navigateToFolder(dialog.handle(), path));
            QCOMPARE(dialog.fileName(), QStringLiteral("keep name.txt"));
            QVERIFY(dialog.entered().isEmpty());
            QCOMPARE(dialog.answers(), 0);
        }
        {
            LegacyDialog dialog; // no file name box: a view and OK alone are no file dialog of ours
            ::DestroyWindow(dialog.combo());
            QCOMPARE(dn::classify(dialog.handle()), Kind::None);
            QVERIFY(!dn::navigateToFolder(dialog.handle(), path));
            QVERIFY(dialog.entered().isEmpty());
            QCOMPARE(dialog.answers(), 0);
        }
    }

    // A window that takes OK for its answer all the same is gone: not done,
    // so the caller says so instead of "went there".
    void legacyThatAnswersOnOk()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        LegacyDialog dialog(true);
        QVERIFY(dialog.valid());
        QVERIFY(!dn::navigateToFolder(dialog.handle(), QDir::toNativeSeparators(root.path()).toStdWString()));
        QCOMPARE(dialog.answers(), 1);
        QVERIFY(!::IsWindow(dialog.handle()));
    }

    // AutoCAD's own file window (the stand-in keeps its file name as MFC
    // does, told by CBN_EDITCHANGE): only in acad.exe / acadlt.exe.
    void cadByName()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QVERIFY(QDir(root.path()).mkdir(QStringLiteral("图纸 项目.dwg")));
        const std::wstring target = QDir::toNativeSeparators(root.path() + QStringLiteral("/图纸 项目.dwg")).toStdWString();
        fakedialog::CustomFileDialog dialog;
        QVERIFY(dialog.valid());
        if (!runsAsCad()) { // another program's window that looks alike is left alone
            QCOMPARE(dn::classify(dialog.handle()), Kind::None);
            QVERIFY(!dn::navigateToFolder(dialog.handle(), target));
            QCOMPARE(dialog.fileName(), std::wstring(L"keep-name.dwg"));
            QCOMPARE(dialog.notifications(), 0);
            QVERIFY(!dn::putFileName(dialog.handle(), L"新图.dwg"));
            return;
        }
        QCOMPARE(dn::classify(dialog.handle()), Kind::Legacy);
        QVERIFY(dn::navigateToFolder(dialog.handle(), target));
        QCOMPARE(dialog.entered(), std::vector<std::wstring> {target + L'\\'});
        QCOMPARE(dialog.fileName(), std::wstring(L"keep-name.dwg"));
        QVERIFY(dialog.notifications() >= 2); // the folder and the name put back both reached its own file name
        // A file's name (GitHub #353): told to it as well, and not opened.
        const int told = dialog.notifications();
        QVERIFY(dn::putFileName(dialog.handle(), L"新图.dwg"));
        QCOMPARE(dialog.fileName(), std::wstring(L"新图.dwg"));
        QVERIFY(dialog.notifications() > told);
        QVERIFY(!dialog.accepted());
        QVERIFY(::IsWindow(dialog.handle()));
    }

    void cadLeftAlone_data()
    {
        QTest::addColumn<int>("missing");
        QTest::newRow("file type missing") << 0;
        QTest::newRow("file list missing") << 1;
        QTest::newRow("cancel missing") << 2;
        QTest::newRow("two editable boxes") << 3;
    }

    void cadLeftAlone()
    {
        if (!runsAsCad())
            QSKIP("ctest -R tst_dialognav_cad runs this in its copy named acad.exe");
        QFETCH(int, missing);
        fakedialog::CustomFileDialog dialog;
        QVERIFY(dialog.valid());
        switch (missing) {
        case 0: dialog.withoutType(); break;
        case 1: dialog.withoutList(); break;
        case 2: dialog.withoutCancel(); break;
        case 3: dialog.ambiguousName(); break;
        }
        QCOMPARE(dn::classify(dialog.handle()), Kind::None);
        QVERIFY(!dn::navigateToFolder(dialog.handle(), L"C:\\"));
        QCOMPARE(dialog.fileName(), std::wstring(L"keep-name.dwg"));
        QCOMPARE(dialog.notifications(), 0);
        QVERIFY(!dialog.accepted());
    }

    // A window that takes a folder in a box of its own (pathbox, Bandizip's
    // kind): a Folder, taken there through that box and never confirmed. The
    // helper remembers nothing: a box holding no path is none.
    void pathBoxFolder()
    {
        fakepathbox::TreeBoxDialog dialog;
        QVERIFY(dialog.valid());
        QCOMPARE(dn::classify(dialog.handle()), Kind::Folder);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkpath(QStringLiteral("目标 文件夹.zip")));
        const std::wstring path = QDir::toNativeSeparators(dir.filePath(QStringLiteral("目标 文件夹.zip"))).toStdWString();
        QVERIFY(!dn::navigateToFolder(dialog.handle(), path + L"\\gone"));
        QVERIFY(!dn::navigateToFolder(dialog.handle(), L"relative"));
        QCOMPARE(dialog.path(), std::wstring(L"C:\\Users"));
        QCOMPARE(dialog.edits(), 0);
        QVERIFY(dn::navigateToFolder(dialog.handle(), path));
        QCOMPARE(dialog.path(), path);
        QTRY_COMPARE(dialog.shown(), path); // told of the edit: posted
        QVERIFY(dialog.answers().empty());
        QVERIFY(::IsWindow(dialog.handle()));
        ::SetWindowTextW(dialog.edit(), L"not a path");
        QCOMPARE(dn::classify(dialog.handle()), Kind::None);
        QVERIFY(!dn::navigateToFolder(dialog.handle(), path));
        QCOMPARE(dialog.path(), std::wstring(L"not a path"));
    }

    void navigateChecksFolder()
    {
        // The helper's entry applies the same rules, then wants a directory,
        // before it acts: an Inno-style picker takes a good folder into its
        // path box and is left alone otherwise.
        Window dialog(L"TSelectFolderForm");
        Window tree(L"TFolderTreeView", dialog.handle);
        Window box(L"TNewPathEdit", dialog.handle);
        QVERIFY(dialog.handle && tree.handle && box.handle);
        QCOMPARE(dn::classify(dialog.handle), Kind::Folder);
        const auto boxText = [&box] {
            wchar_t text[512] {};
            ::GetWindowTextW(box.handle, text, 512);
            return QString::fromWCharArray(text);
        };
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const std::wstring path = QDir::toNativeSeparators(dir.path()).toStdWString();
        QVERIFY(dn::isExistingDirectory((path + L"\\..").c_str()));
        QVERIFY(!dn::navigateToFolder(dialog.handle, path + L"\\..")); // a real folder, not a plain request
        QVERIFY(!dn::navigateToFolder(dialog.handle, path + L"\\gone")); // not a directory
        QVERIFY(!dn::navigateToFolder(dialog.handle, L"relative"));
        QCOMPARE(boxText(), QString());
        QVERIFY(dn::navigateToFolder(dialog.handle, path));
        QCOMPARE(boxText(), QString::fromStdWString(path));
    }

    void requesterBesideService_data()
    {
        QTest::addColumn<QString>("client");
        QTest::addColumn<QString>("service");
        QTest::addColumn<bool>("accepted");
        const QString service = QStringLiteral("C:\\Program Files\\WinShun\\WinShunService.exe");
        QTest::newRow("beside") << QStringLiteral("C:\\Program Files\\WinShun\\WinShun.exe") << service << true;
        QTest::newRow("case") << QStringLiteral("c:\\PROGRAM FILES\\winshun\\WINSHUN.EXE") << service << true;
        QTest::newRow("other program") << QStringLiteral("C:\\Program Files\\WinShun\\WinShunMcp.exe") << service << false;
        QTest::newRow("portable") << QStringLiteral("D:\\tools\\WinShun\\WinShun.exe") << service << false;
        QTest::newRow("folder prefix") << QStringLiteral("C:\\Program Files\\WinShun2\\WinShun.exe") << service << false;
        QTest::newRow("subfolder") << QStringLiteral("C:\\Program Files\\WinShun\\bin\\WinShun.exe") << service << false;
        QTest::newRow("parent") << QStringLiteral("C:\\Program Files\\WinShun.exe") << service << false;
        QTest::newRow("name suffix") << QStringLiteral("C:\\Program Files\\WinShun\\WinShun.exe.bak") << service << false;
        QTest::newRow("bare name") << QStringLiteral("WinShun.exe") << service << false;
        QTest::newRow("empty") << QString() << service << false;
        QTest::newRow("service bare") << QStringLiteral("C:\\Program Files\\WinShun\\WinShun.exe")
                                      << QStringLiteral("WinShunService.exe") << false;
    }

    void requesterBesideService()
    {
        // Who the service offers its session helpers to (GitHub #104): only
        // WinShun.exe in its own folder.
        QFETCH(QString, client);
        QFETCH(QString, service);
        QFETCH(bool, accepted);
        QCOMPARE(ws::svcloc::isWinShunBeside(client.toStdWString(), service.toStdWString()), accepted);
    }

    void requesterInstalledFrom_data()
    {
        QTest::addColumn<QString>("client");
        QTest::addColumn<QString>("installedFrom");
        QTest::addColumn<bool>("accepted");
        // An all-users install to a folder ordinary users may change: its
        // --install put the service into the protected folder (GitHub #104).
        const QString from = QStringLiteral("D:\\Softwares\\WinShun\\WinShun.exe");
        QTest::newRow("installed from") << from << from << true;
        QTest::newRow("case") << QStringLiteral("d:\\softwares\\winshun\\WINSHUN.exe") << from << true;
        QTest::newRow("beside still") << QStringLiteral("C:\\Program Files\\WinShun Service\\WinShun.exe") << from << true;
        QTest::newRow("other copy") << QStringLiteral("D:\\tools\\WinShun\\WinShun.exe") << from << false;
        QTest::newRow("other program there") << QStringLiteral("D:\\Softwares\\WinShun\\WinShunMcp.exe") << from << false;
        QTest::newRow("folder prefix") << QStringLiteral("D:\\Softwares\\WinShun2\\WinShun.exe") << from << false;
        QTest::newRow("none recorded") << from << QString() << false;
        QTest::newRow("empty client") << QString() << QString() << false;
    }

    void requesterInstalledFrom()
    {
        // Dialog navigation also serves the copy the service was installed
        // from, as its command line (--installed-from) names it.
        QFETCH(QString, client);
        QFETCH(QString, installedFrom);
        QFETCH(bool, accepted);
        const std::wstring service = L"C:\\Program Files\\WinShun Service\\WinShunService.exe";
        QCOMPARE(ws::svcloc::servesDialogNav(client.toStdWString(), service, installedFrom.toStdWString()), accepted);
    }

    void localizedNamesAsTheShell()
    {
        // The helper's folder-tree names, read without the shell namespace,
        // are the shell's own: "用户" for C:\Users on a Chinese Windows,
        // "Users" (no localized name needed) on an English one.
        QVERIFY(SUCCEEDED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)));
        const auto uninitialize = qScopeGuard([] { ::CoUninitialize(); });
        const auto shellName = [](const std::wstring& path) {
            Microsoft::WRL::ComPtr<IShellItem> item;
            PWSTR name = nullptr;
            if (FAILED(::SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item)))
                || FAILED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name)))
                return QString();
            const QString result = QString::fromWCharArray(name);
            ::CoTaskMemFree(name);
            return result;
        };
        const QString profile = QDir::toNativeSeparators(QDir::homePath());
        const QStringList folders {QStringLiteral("C:\\Users"), QStringLiteral("C:\\Users\\Public"),
            QStringLiteral("C:\\Program Files"), profile + QStringLiteral("\\Desktop"),
            profile + QStringLiteral("\\Documents"), profile + QStringLiteral("\\Downloads"),
            profile + QStringLiteral("\\Contacts")};
        int localized = 0;
        for (const QString& folder : folders) {
            if (!QFileInfo(folder).isDir())
                continue;
            const std::wstring path = folder.toStdWString();
            const QString shown = shellName(path);
            const QString leaf = folder.section(QLatin1Char('\\'), -1);
            const QString ours = QString::fromStdWString(dn::localizedName(path));
            if (!shown.isEmpty() && shown.compare(leaf, Qt::CaseInsensitive) != 0) {
                QCOMPARE(ours, shown);
                ++localized;
            } else {
                QVERIFY2(ours.isEmpty() || ours.compare(leaf, Qt::CaseInsensitive) == 0, qPrintable(folder + u' ' + ours));
            }
        }
        qInfo("%d folders with a localized name", localized);
        QCOMPARE(dn::localizedName(L"C:\\wsdn-no-such-folder"), std::wstring());
    }

    void localizedNameOnlyFromProtectedModules()
    {
        // desktop.ini is the user's to write: a name it points at in a module
        // a non-administrator can change is not read, though a copy of
        // Windows' own module has the very string.
        const QString common = qEnvironmentVariable("CommonProgramFiles");
        const QString source = common + QStringLiteral("\\system\\wab32res.dll"); // 联系人 / Contacts: 10100
        if (common.isEmpty() || !QFileInfo::exists(source))
            QSKIP("no wab32res.dll here");
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString base = QDir::toNativeSeparators(dir.path());
        const QString copy = base + QStringLiteral("\\res\\wab32res.dll");
        QVERIFY(QDir().mkpath(base + QStringLiteral("\\res")));
        QVERIFY(QFile::copy(source, copy));
        const QDir sourceDir = QFileInfo(source).dir();
        for (const QString& language : sourceDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QString mui = sourceDir.filePath(language + QStringLiteral("/wab32res.dll.mui"));
            if (QFileInfo::exists(mui) && QDir().mkpath(base + QStringLiteral("\\res\\") + language))
                QFile::copy(mui, base + QStringLiteral("\\res\\") + language + QStringLiteral("\\wab32res.dll.mui"));
        }
        const auto stringOf = [](const QString& module) {
            const HMODULE strings = ::LoadLibraryExW(reinterpret_cast<const wchar_t*>(module.utf16()), nullptr,
                LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
            wchar_t text[256] {};
            const int n = strings ? ::LoadStringW(strings, 10100, text, 256) : 0;
            if (strings)
                ::FreeLibrary(strings);
            return n > 0 ? std::wstring(text, static_cast<std::size_t>(n)) : std::wstring();
        };
        const std::wstring name = stringOf(source);
        if (name.empty() || stringOf(copy) != name)
            QSKIP("the copy does not give the string by itself (no satellite for this language)");
        // Two folders (desktop.ini is cached per folder): one names the copy,
        // one Windows' own module.
        std::vector<std::wstring> made;
        const auto cleanup = qScopeGuard([&made] {
            for (const std::wstring& folder : made) {
                ::SetFileAttributesW((folder + L"\\desktop.ini").c_str(), FILE_ATTRIBUTE_NORMAL);
                ::SetFileAttributesW(folder.c_str(), FILE_ATTRIBUTE_NORMAL);
            }
        });
        const auto folderNaming = [&](const QString& folderName, const QString& module) {
            const std::wstring folder = (base + u'\\' + folderName).toStdWString();
            if (!::CreateDirectoryW(folder.c_str(), nullptr))
                return std::wstring();
            made.push_back(folder);
            const QString ini = QStringLiteral("[.ShellClassInfo]\r\nLocalizedResourceName=@%1,-10100\r\n").arg(module);
            QFile file(QString::fromStdWString(folder + L"\\desktop.ini"));
            if (!file.open(QIODevice::WriteOnly))
                return std::wstring();
            file.write("\xFF\xFE", 2); // UTF-16LE
            file.write(reinterpret_cast<const char*>(ini.utf16()), ini.size() * 2);
            file.close();
            ::SetFileAttributesW((folder + L"\\desktop.ini").c_str(), FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
            ::SetFileAttributesW(folder.c_str(), FILE_ATTRIBUTE_READONLY); // what makes Windows read its desktop.ini
            return folder;
        };
        const std::wstring user = folderNaming(QStringLiteral("named-by-copy"), copy);
        const std::wstring system = folderNaming(QStringLiteral("named-by-windows"), source);
        QVERIFY(!user.empty() && !system.empty());
        wchar_t module[MAX_PATH] {};
        int id = 0;
        QVERIFY(SUCCEEDED(::SHGetLocalizedName(user.c_str(), module, MAX_PATH, &id))); // Windows would read it
        QCOMPARE(dn::localizedName(user), std::wstring());
        QCOMPARE(dn::localizedName(system), name);
    }

    void pulsePickerClassify()
    {
        fakepulse::PickerDialog full;
        QVERIFY(full.valid());
        QCOMPARE(dn::classify(full.handle()), Kind::Folder);

        for (const fakepulse::Options& bad : {
                 fakepulse::Options {.className = L"OtherPickerWindow"},
                 fakepulse::Options {.hasAddress = false},
                 fakepulse::Options {.hasFileName = false},
                 fakepulse::Options {.hasSearch = false},
             }) {
            fakepulse::PickerDialog dialog(bad);
            QVERIFY(dialog.valid());
            QCOMPARE(dn::classify(dialog.handle()), Kind::None);
        }
    }

    void pulsePickerNavigate_data()
    {
        QTest::addColumn<QString>("leaf");
        QTest::addColumn<bool>("slash");
        QTest::addColumn<bool>("stealFocus");
        QTest::addColumn<unsigned>("asyncHideMs");
        QTest::newRow("folder") << QStringLiteral("target") << false << false << 0u;
        QTest::newRow("named like a file") << QStringLiteral("a.pdf") << false << false << 0u;
        QTest::newRow("non-ascii, space") << QStringLiteral("目标 文件夹") << true << false << 0u;
        QTest::newRow("startup focus race") << QStringLiteral("race") << false << true << 0u;
        QTest::newRow("async address hide") << QStringLiteral("async") << false << false << 30u;
    }

    void pulsePickerNavigate()
    {
        QFETCH(QString, leaf);
        QFETCH(bool, slash);
        QFETCH(bool, stealFocus);
        QFETCH(unsigned, asyncHideMs);
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QVERIFY(QDir(root.path()).mkdir(leaf));
        QString folder = QDir::toNativeSeparators(root.filePath(leaf));
        if (slash)
            folder += QLatin1Char('\\');

        fakepulse::PickerDialog dialog(fakepulse::Options {
            .draft = L"1224-01.pdf",
            .stealFocusOnFirstSetText = stealFocus,
            .asyncHideMs = asyncHideMs,
        });
        QVERIFY(dialog.valid());
        QCOMPARE(dn::classify(dialog.handle()), Kind::Folder);
        INPUT nothing {};
        nothing.type = INPUT_MOUSE;
        ::SendInput(1, &nothing, sizeof nothing);
        ::SetForegroundWindow(dialog.handle());
        if (::GetForegroundWindow() != dialog.handle())
            QSKIP("could not bring synthetic Pulse picker to the foreground");

        auto going = std::async(std::launch::async,
            [&] { return dn::navigateToFolder(dialog.handle(), folder.toStdWString()); });
        while (going.wait_for(0ms) != std::future_status::ready)
            QTest::qWait(5);
        QVERIFY(going.get());
        const QString typed = folder.endsWith(QLatin1Char('\\')) ? folder : folder + QLatin1Char('\\');
        QCOMPARE(dialog.entered().size(), std::size_t(1));
        QCOMPARE(QString::fromStdWString(dialog.entered().front()), typed);
        QCOMPARE(dialog.nameAccepted(), 0);
        QCOMPARE(QString::fromStdWString(dialog.fileName()), QStringLiteral("1224-01.pdf"));
        QVERIFY(::IsWindowVisible(dialog.handle()));
        QVERIFY(!::IsWindowVisible(dialog.addressEdit()));
        if (stealFocus)
            QVERIFY(dialog.f4Count() >= 2);
        // Never overwrite the file name box of a Pulse picker.
        QVERIFY(!dn::putFileName(dialog.handle(), L"other.pdf"));
        QCOMPARE(QString::fromStdWString(dialog.fileName()), QStringLiteral("1224-01.pdf"));
    }

    void pulsePickerSafetyGuards()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QVERIFY(QDir(root.path()).mkdir(QStringLiteral("target")));
        const QString folder = QDir::toNativeSeparators(root.filePath(QStringLiteral("target")));
        QFile file(root.filePath(QStringLiteral("note.txt")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();

        fakepulse::PickerDialog dialog;
        QVERIFY(dialog.valid());
        INPUT nothing {};
        nothing.type = INPUT_MOUSE;
        ::SendInput(1, &nothing, sizeof nothing);
        ::SetForegroundWindow(dialog.handle());
        if (::GetForegroundWindow() != dialog.handle())
            QSKIP("could not bring synthetic Pulse picker to the foreground");

        // Missing path or file: rejected without sending F4.
        for (const QString& bad : {QDir::toNativeSeparators(root.filePath(QStringLiteral("gone"))),
                 QDir::toNativeSeparators(root.filePath(QStringLiteral("note.txt")))}) {
            QVERIFY(!dn::navigateToFolder(dialog.handle(), bad.toStdWString()));
            QVERIFY(dialog.entered().empty());
            QCOMPARE(dialog.f4Count(), 0);
        }

        // Overwrite prompt active: refused without touching the dialog.
        dialog.setOverwritePrompt(true);
        auto blocked = std::async(std::launch::async,
            [&] { return dn::navigateToFolder(dialog.handle(), folder.toStdWString()); });
        while (blocked.wait_for(0ms) != std::future_status::ready)
            QTest::qWait(5);
        QVERIFY(!blocked.get());
        QVERIFY(dialog.entered().empty());
        QCOMPARE(dialog.f4Count(), 0);
        dialog.setOverwritePrompt(false);

        // Disabled dialog: refused.
        ::EnableWindow(dialog.handle(), FALSE);
        auto disabled = std::async(std::launch::async,
            [&] { return dn::navigateToFolder(dialog.handle(), folder.toStdWString()); });
        while (disabled.wait_for(0ms) != std::future_status::ready)
            QTest::qWait(5);
        QVERIFY(!disabled.get());
        QVERIFY(dialog.entered().empty());
        QCOMPARE(dialog.f4Count(), 0);
        ::EnableWindow(dialog.handle(), TRUE);
    }
};

QTEST_GUILESS_MAIN(TestDialogNav)
#include "tst_dialognav.moc"
