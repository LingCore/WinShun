// --probe-runtime: the real App on a profile of its own.
#include "PictureFile.h"
#include "Preview.h"
#include "PreviewParts.h"
#include "miniz.h"
#include "UiLanguage.h"
#include "NavigationProbe.h"
#include "ForegroundUseProbe.h"
#include "IdleOpenProbe.h"
#include "LauncherSettingsProbe.h"
#include "PastePlainProbe.h"
#include "platform/AllocationTrace.h"
#include "platform/IniStore.h"
#include "platform/MemoryCensus.h"
#include "UiFont.h"
#include "BackupFiles.h"
#include "BackupSecrets.h"
#include "AiSettings.h"
#include "App.h"
#include "DiagnosticLog.h"
#include "DialogBar.h"
#include "Onboarding.h"
#include "Launcher.h"
#include "PathText.h"
#include "PointerAfterKeys.h"
#include "TrayPrograms.h"
#include "platform/WindowSearch.h"
#include "CommandLine.h"
#include "FilePreview.h"
#include "PluginSettings.h"
#include "Settings.h"
#include "SettingsCommand.h"
#include "SettingsEditor.h"
#include "SettingsSyncFiles.h"
#include "SystemTheme.h"
#include "WindowAvoidance.h"
#include "Host.h"
#include "Secrets.h"
#include "platform/SiteIcons.h"
#include "platform/FileDialog.h"
#include "platform/FileManagers.h"
#include "platform/Shell.h"
#include "platform/FolderViewHit.h"
#include "platform/TypeToSearch.h"
#include "platform/WindowEffects.h"
#include "platform/MessageWindow.h"
#include "platform/OcrFiles.h"
#include "platform/OcrPackage.h"
#include "ContentPaneProbe.h"
#include "Clipboard.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QPixmap>
#include <QCryptographicHash>
#include <QCursor>
#include <QProcess>
#include <QClipboard>
#include <QJsonArray>
#include <QThread>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QMutex>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlExpression>
#include <QAbstractEventDispatcher>
#include <QAbstractNativeEventFilter>
#include <QEventLoop>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QScopeGuard>
#include <QSettings>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QtMath>
#include <QTimer>
#include <QUuid>

#include <windows.h>
#include <dbt.h>
#include <psapi.h>
#include <winioctl.h>
#include <tlhelp32.h>
#include <ncrypt.h>
#include <ole2.h>
#include <shellapi.h>
#include <exdisp.h>
#include <uiautomation.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>

// Half the time this file takes to compile went into optimizing it, after every edit. On again at the
// end, where the templates it shares with the rest of the program are made.
#pragma optimize("", off)

using namespace Qt::StringLiterals;

namespace ws::preview {

namespace {

constexpr int kFolderTypingMany = 40; // --folder-typing's many_NN.txt: more rows than its box shows

// Starts the production App with an isolated profile and no global shortcuts,
// shell integration, update checks or service access. Optional clipboard
// recording reads the system clipboard but never changes it. Reports contain
// lifecycle and resource counters, never clipboard contents or user file names.
bool forgetRuntimeIdentity()
{
    // LocalSend persists a named CNG key as well as files. Forget only the
    // identity created in this probe's private profile, before removing it.
    QFile file(Settings::profile() + u"/plugins/winshun.localsend.data/identity.key"_s);
    if (!file.exists())
        return true;
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QString name = QString::fromUtf8(file.readAll());
    if (!name.startsWith(u"WinShun.LocalSend."))
        return false;
    HMODULE module = LoadLibraryExW(L"ncrypt.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module)
        return false;
    const auto unload = qScopeGuard([&] { FreeLibrary(module); });
    const auto openProvider = reinterpret_cast<decltype(&NCryptOpenStorageProvider)>(GetProcAddress(module, "NCryptOpenStorageProvider"));
    const auto openKey = reinterpret_cast<decltype(&NCryptOpenKey)>(GetProcAddress(module, "NCryptOpenKey"));
    const auto deleteKey = reinterpret_cast<decltype(&NCryptDeleteKey)>(GetProcAddress(module, "NCryptDeleteKey"));
    const auto freeObject = reinterpret_cast<decltype(&NCryptFreeObject)>(GetProcAddress(module, "NCryptFreeObject"));
    if (!openProvider || !openKey || !deleteKey || !freeObject)
        return false;
    NCRYPT_PROV_HANDLE provider = 0;
    NCRYPT_KEY_HANDLE key = 0;
    const auto release = qScopeGuard([&] {
        if (key)
            freeObject(key);
        if (provider)
            freeObject(provider);
    });
    if (openProvider(&provider, MS_KEY_STORAGE_PROVIDER, 0) != ERROR_SUCCESS)
        return false;
    const SECURITY_STATUS opened = openKey(provider, &key, name.toStdWString().c_str(), 0, NCRYPT_SILENT_FLAG);
    if (opened == NTE_BAD_KEYSET || opened == NTE_NOT_FOUND)
        return true;
    if (opened != ERROR_SUCCESS || deleteKey(key, NCRYPT_SILENT_FLAG) != ERROR_SUCCESS)
        return false;
    key = 0;
    return true;
}

// Every place and size a window is given while this lives, as Windows
// tells it (WM_WINDOWPOSCHANGED): where its bottom edge has been.
class BottomWatch : public QAbstractNativeEventFilter {
public:
    explicit BottomWatch(HWND window)
        : m_window(window)
    {
        QCoreApplication::instance()->installNativeEventFilter(this);
    }
    ~BottomWatch() override { QCoreApplication::instance()->removeNativeEventFilter(this); }
    bool nativeEventFilter(const QByteArray&, void* message, qintptr*) override
    {
        const MSG* msg = static_cast<const MSG*>(message);
        RECT at {};
        if (msg->hwnd == m_window && msg->message == WM_WINDOWPOSCHANGED && ::GetWindowRect(m_window, &at)) {
            ++changes;
            lowest = std::max(lowest, at.bottom);
            highest = std::min(highest, at.bottom);
            tallest = std::max(tallest, at.bottom - at.top);
        }
        return false;
    }
    int changes = 0;
    LONG lowest = LONG_MIN, highest = LONG_MAX, tallest = 0;

private:
    HWND m_window;
};

bool probeFolderTyping(App& app, const QDir& out, const QString& folder, QJsonObject& report)
{
    using Microsoft::WRL::ComPtr;
    bool ok = true;
    QJsonArray checks;
    const auto check = [&](bool passed, const char* name) {
        checks.append(QJsonObject {{u"name"_s, QString::fromUtf8(name)}, {u"passed"_s, passed}});
        ok = passed && ok;
        if (!passed) qWarning("folder typing: %s", name);
        report.insert(u"folder_typing"_s, checks);
    };
    const HRESULT initialized = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const auto uninitialize = qScopeGuard([&] { if (SUCCEEDED(initialized)) ::CoUninitialize(); });
    ComPtr<IShellWindows> windows;
    if (FAILED(::CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows))))
        return false;
    const auto browsers = [&] {
        std::vector<ComPtr<IWebBrowser2>> found;
        long count = 0;
        windows->get_Count(&count);
        for (long i = 0; i < count; ++i) {
            VARIANT at {}; at.vt = VT_I4; at.lVal = i;
            ComPtr<IDispatch> dispatch;
            ComPtr<IWebBrowser2> web;
            if (windows->Item(at, &dispatch) == S_OK && dispatch && SUCCEEDED(dispatch.As(&web)))
                found.push_back(web);
        }
        return found;
    };
    std::vector<SHANDLE_PTR> before;
    for (const auto& web : browsers()) { SHANDLE_PTR hwnd = 0; web->get_HWND(&hwnd); before.push_back(hwnd); }
    const HWND previous = ::GetForegroundWindow();
    HWND root = nullptr, tab = nullptr;
    ComPtr<IWebBrowser2> owned;
    const auto cleanup = qScopeGuard([&] {
        app.hideLauncher();
        if (owned) {
            int tabs = 0;
            for (const auto& web : browsers()) {
                SHANDLE_PTR hwnd = 0; web->get_HWND(&hwnd);
                if (reinterpret_cast<HWND>(hwnd) == root) ++tabs;
            }
            // Never close a pre-existing window, or user-added tabs.
            const QString shown = QString::fromStdWString(filemanager::explorerFolder(tab));
            if (tabs == 1 && (shown == folder || shown.startsWith(folder + u'\\'))) {
                ::PostMessageW(root, WM_CLOSE, 0, 0); // Quit() leaves a Windows 11 tab window open
                QElapsedTimer closing; closing.start();
                while (::IsWindow(root) && closing.elapsed() < 2000) pump(20);
            }
        }
        if (::IsWindow(previous)) ::SetForegroundWindow(previous);
    });
    const std::wstring command = L"/n,/separate,\"" + folder.toStdWString() + L"\"";
    if (reinterpret_cast<INT_PTR>(::ShellExecuteW(nullptr, L"open", L"explorer.exe", command.c_str(), nullptr, SW_SHOWNORMAL)) <= 32)
        return false;
    QElapsedTimer waiting; waiting.start();
    while (!owned && waiting.elapsed() < 15000) {
        for (const auto& web : browsers()) {
            SHANDLE_PTR hwnd = 0; web->get_HWND(&hwnd);
            if (std::ranges::find(before, hwnd) != before.end()) continue;
            ComPtr<IServiceProvider> services;
            ComPtr<IShellBrowser> browser;
            HWND candidate = nullptr;
            if (SUCCEEDED(web.As(&services)) && SUCCEEDED(services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser)))
                && SUCCEEDED(browser->GetWindow(&candidate))
                && QString::fromStdWString(filemanager::explorerFolder(candidate)) == folder) {
                owned = web; root = reinterpret_cast<HWND>(hwnd); tab = candidate; break;
            }
        }
        pump(30);
    }
    check(owned != nullptr, "own Explorer fixture opened in a new window");
    if (!owned) return false;
    MONITORINFO monitor {sizeof monitor};
    ::GetMonitorInfoW(::MonitorFromWindow(root, MONITOR_DEFAULTTONEAREST), &monitor);
    const RECT area = monitor.rcWork;
    ::SetWindowPos(root, nullptr, area.left + 8, area.top + 8, (area.right - area.left) / 3,
        area.bottom - area.top - 16, SWP_NOZORDER | SWP_NOACTIVATE);
    pump(300);
    ComPtr<IServiceProvider> services;
    ComPtr<IShellBrowser> browser;
    owned.As(&services);
    if (!services || FAILED(services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser)))) return false;
    IShellBrowser* shown = browser.Get(); // whose selection is read: a tab of its own later
    const auto selected = [&] {
        ComPtr<IShellView> shellView;
        ComPtr<IFolderView2> view;
        ComPtr<IShellItemArray> selection;
        ComPtr<IShellItem> item;
        DWORD count = 0;
        int focused = -1;
        if (FAILED(shown->QueryActiveShellView(&shellView)) || FAILED(shellView.As(&view))
            || FAILED(view->GetSelection(FALSE, &selection)) || !selection
            || FAILED(selection->GetCount(&count)) || count != 1
            || FAILED(view->GetFocusedItem(&focused)) || focused < 0
            || FAILED(view->GetItem(focused, IID_PPV_ARGS(&item)))) return QString();
        PWSTR path = nullptr;
        if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) return QString();
        const QString result = QString::fromWCharArray(path);
        ::CoTaskMemFree(path);
        return result;
    };
    ::SetForegroundWindow(root);
    app.showFolderSearch(root, tab, App::TypingIn::Explorer, folder);
    QQuickWindow* window = nullptr;
    Launcher* launcher = nullptr;
    for (auto* candidate : QGuiApplication::allWindows()) {
        if (auto* controller = candidate->property("launcher").value<Launcher*>()) {
            window = qobject_cast<QQuickWindow*>(candidate); launcher = controller; break;
        }
    }
    if (!window || !launcher) return false;
    const QString prefix = folder + u"\\ "_s;
    int lowTall = 0; // the box with kFolderTypingMany rows in a window low on the screen
    const auto search = [&](const QString& words, int count) {
        launcher->setQuery(prefix + words);
        waiting.restart();
        while ((launcher->searching() || launcher->results()->count() != count) && waiting.elapsed() < 5000)
            pump(20);
        return !launcher->searching() && launcher->results()->count() == count;
    };
    const bool found = search(u"follow_"_s, 3);
    check(found, "production search found three real direct children");
    if (!found) return false;
    settle(window, 3);
    auto* field = window->property("searchBar").value<QObject*>();
    if (field) QMetaObject::invokeMethod(field, "focusAtEnd");
    const auto key = [&](int code) {
        QKeyEvent event(QEvent::KeyPress, code, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &event);
    };
    const auto follows = [&] {
        const auto* row = launcher->results()->at(launcher->currentRow());
        if (!row) return false;
        const QString expected = row->path;
        waiting.restart();
        while (selected() != expected && waiting.elapsed() < 3000) pump(20);
        return selected() == expected;
    };
    check(launcher->currentRow() == 0 && follows(), "initial result selected and focused in the real Shell view");
    key(Qt::Key_Down);
    check(launcher->currentRow() == 1 && follows(), "Down follows the production QML current row");
    key(Qt::Key_Up);
    check(launcher->currentRow() == 0 && follows(), "Up follows the production QML current row");
    key(Qt::Key_Down); key(Qt::Key_Down); key(Qt::Key_Up); key(Qt::Key_Up); key(Qt::Key_Down);
    check(launcher->currentRow() == 1 && follows(), "rapid navigation selects the latest row");
    check(::GetForegroundWindow() == reinterpret_cast<HWND>(window->winId()) && window->isActive(),
        "Explorer selection never took keyboard focus");
    // GitHub #548: the file selected there is framed in the accent colour,
    // over Explorer and under the launcher, and the frame follows the row.
    const auto markWindow = [] {
        for (HWND w = ::FindWindowExW(nullptr, nullptr, L"WinShun.SelectionMark", nullptr); w;
             w = ::FindWindowExW(nullptr, w, L"WinShun.SelectionMark", nullptr)) {
            DWORD pid = 0;
            ::GetWindowThreadProcessId(w, &pid);
            if (pid == ::GetCurrentProcessId())
                return w;
        }
        return HWND {};
    };
    const auto framed = [&](RECT* where) {
        waiting.restart();
        RECT mark {};
        std::optional<RECT> item;
        bool same = false;
        while (!same && waiting.elapsed() < 3000) {
            pump(30);
            const HWND m = markWindow();
            item = folderview::explorerSelectedItem(root, tab);
            same = m && ::IsWindowVisible(m) && item && ::GetWindowRect(m, &mark) && ::EqualRect(&mark, &*item);
        }
        if (where)
            *where = mark;
        return same;
    };
    const auto zOrderOf = [](HWND wanted) {
        int at = 0;
        for (HWND w = ::GetTopWindow(nullptr); w; w = ::GetWindow(w, GW_HWNDNEXT), ++at)
            if (w == wanted)
                return at;
        return -1;
    };
    RECT firstMark {}, secondMark {};
    check(framed(&firstMark), "the selected file is framed where Explorer shows it");
    {
        const int launcherAt = zOrderOf(reinterpret_cast<HWND>(window->winId()));
        const int markAt = zOrderOf(markWindow());
        const int rootAt = zOrderOf(root);
        check(launcherAt >= 0 && launcherAt < markAt && markAt < rootAt, "the frame is above Explorer and under the launcher");
        const LONG_PTR style = ::GetWindowLongPtrW(markWindow(), GWL_EXSTYLE);
        check((style & (WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW)) == (WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW),
            "the frame lets clicks through and never takes the focus");
        report.insert(u"selection_mark"_s, QJsonObject {{u"rect"_s, QJsonArray {int(firstMark.left), int(firstMark.top),
            int(firstMark.right - firstMark.left), int(firstMark.bottom - firstMark.top)}},
            {u"z"_s, QJsonArray {launcherAt, markAt, rootAt}}});
        if (window->screen() && !::IsRectEmpty(&firstMark)) {
            // Its edge is the accent colour itself, on the screen (one pixel at 100 %).
            const QImage screen = window->screen()->grabWindow(0).toImage();
            const QPoint edge(firstMark.left - monitor.rcMonitor.left, (firstMark.top + firstMark.bottom) / 2 - monitor.rcMonitor.top);
            const QColor seen = screen.pixelColor(edge);
            const QColor accent = SystemTheme::accentColor();
            check(std::abs(seen.red() - accent.red()) <= 6 && std::abs(seen.green() - accent.green()) <= 6
                    && std::abs(seen.blue() - accent.blue()) <= 6,
                "the frame's edge is drawn in the accent colour");
            report.insert(u"selection_mark_edge"_s, QJsonArray {seen.name(), accent.name()});
        }
    }
    key(Qt::Key_Down);
    check(launcher->currentRow() == 2 && follows() && framed(&secondMark) && !::EqualRect(&secondMark, &firstMark),
        "the frame moves with the row");
    key(Qt::Key_Up);
    check(launcher->currentRow() == 1 && follows() && framed(nullptr), "the frame comes back with the row");
    // The mouse moved onto another row: the keys are for that one from then
    // on (PointerAfterKeys), so its file is the one Explorer selects and the
    // frame is on; off the rows, or the keyboard moving again, the keyboard's
    // row's. A stand-in pointer: the real mouse is never touched.
    {
        QPoint pointer = QCursor::pos();
        PointerAfterKeys::setSource([&pointer] { return pointer; });
        const auto real = qScopeGuard([] { PointerAfterKeys::setSource({}); });
        auto* rows = window->property("view").value<QQuickItem*>();
        const auto moveTo = [&](QPointF scene) {
            const QPointF global = window->mapToGlobal(scene);
            pointer = global.toPoint();
            QMouseEvent move(QEvent::MouseMove, scene, global, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &move);
        };
        const auto rowPoint = [&](int index, qreal dx = 0) {
            QQuickItem* row = nullptr;
            if (rows)
                QMetaObject::invokeMethod(rows, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, row), Q_ARG(int, index));
            return row ? row->mapToScene({row->width() * 0.3 + dx, row->height() / 2}) : QPointF();
        };
        const auto shows = [&](int index) {
            const auto* row = launcher->results()->at(index);
            const QString expected = row ? row->path : QString();
            waiting.restart();
            while (selected() != expected && waiting.elapsed() < 3000) pump(20);
            return !expected.isEmpty() && selected() == expected;
        };
        RECT pointedMark {}, keyMark {};
        framed(&keyMark);
        moveTo(rowPoint(2));
        check(launcher->pointedRow() == 2 && launcher->currentRow() == 1 && shows(2) && framed(&pointedMark)
                && !::EqualRect(&pointedMark, &keyMark),
            "the file of the row the mouse moved onto is selected and framed, the current row stays");
        moveTo(rowPoint(0));
        check(launcher->pointedRow() == 0 && shows(0) && framed(nullptr), "the frame follows the mouse from row to row");
        check(::GetForegroundWindow() == reinterpret_cast<HWND>(window->winId()), "following the mouse never took keyboard focus");
        moveTo(rows ? rows->mapToScene({rows->width() / 2, -8}) : QPointF()); // above the rows: the search field
        check(launcher->pointedRow() == -1 && shows(1) && framed(&pointedMark) && ::EqualRect(&pointedMark, &keyMark),
            "off the rows, the current row's file is selected and framed again");
        moveTo(rowPoint(0));
        check(launcher->pointedRow() == 0 && shows(0), "back on a row, its file again");
        key(Qt::Key_Down);
        check(launcher->pointedRow() == -1 && launcher->currentRow() == 2 && shows(2),
            "the keyboard moving takes the selection back from a mouse left on a row");
        moveTo(rowPoint(0, 1)); // a hand's tremor: a pixel, not a move
        pump(200);
        check(launcher->pointedRow() == -1 && shows(2), "a mouse that only trembled after the keys takes nothing");
        key(Qt::Key_Up);
        check(launcher->currentRow() == 1 && follows(), "the keyboard's row again for what follows");
    }
    RECT searchRect {}, sourceRect {};
    ::GetWindowRect(reinterpret_cast<HWND>(window->winId()), &searchRect);
    ::GetWindowRect(root, &sourceRect);
    const RECT fileList = folderview::explorerTypingCorner(root, tab);
    check(searchRect.right <= sourceRect.right && searchRect.left >= sourceRect.left
            && searchRect.top >= fileList.top && searchRect.bottom <= fileList.bottom + 1, // Qt rounds its top and its height each
        "compact search stays inside the originating Explorer file area");
    report.insert(u"compact_box"_s, QJsonArray {int(searchRect.left), int(searchRect.top), int(searchRect.right), int(searchRect.bottom)});
    report.insert(u"compact_list"_s, QJsonArray {int(fileList.left), int(fileList.top), int(fileList.right), int(fileList.bottom)});
    report.insert(u"compact_window"_s, QJsonArray {int(sourceRect.left), int(sourceRect.top), int(sourceRect.right), int(sourceRect.bottom)});
    check(window->width() <= 460, "folder search uses a compact width");
    check(field && field->property("text").toString() == u"follow_"_s,
        "folder input shows only the query, keeping its path out of editable text");
    if (field) {
        field->setProperty("text", u"follow_2"_s);
        waiting.restart();
        while ((launcher->searching() || launcher->results()->count() != 1) && waiting.elapsed() < 5000)
            pump(20);
        check(launcher->query() == prefix + u"follow_2"_s && launcher->results()->count() == 1,
            "editing the visible query preserves the folder context and searches it");
        field->setProperty("text", QString());
        check(launcher->query() == prefix && !launcher->typingFolder().isEmpty(),
            "clearing the query keeps the folder context");
        check(search(u"follow_"_s, 3), "query restored after input editing");
        settle(window, 3);
    }
    const auto bounds = [](const RECT& rect) { return QJsonArray {int(rect.left), int(rect.top),
        int(rect.right - rect.left), int(rect.bottom - rect.top)}; };
    report.insert(u"source_bounds"_s, bounds(sourceRect));
    report.insert(u"search_bounds"_s, bounds(searchRect));
    if (window->screen()) {
        // Read the composed desktop so native Mica/title bars are captured
        // correctly. Save only the two test-owned window regions.
        const auto desktop = window->screen()->grabWindow(0);
        const auto region = [&](const RECT& rect) {
            return QRect(rect.left - monitor.rcMonitor.left, rect.top - monitor.rcMonitor.top,
                rect.right - rect.left, rect.bottom - rect.top);
        };
        check(desktop.copy(region(searchRect)).save(out.filePath(u"typing-search.png"_s)), "production search screenshot saved");
        check(desktop.copy(region(sourceRect)).save(out.filePath(u"typing-explorer.png"_s)), "Explorer selection screenshot saved");
    }

    // GitHub #246: only the folder searched, and more rows than the box
    // shows. Where it looked and the ways to widen or narrow that stay in
    // sight under the rows (ScopeBar), not after the last row; its link,
    // clicked, searches everywhere.
    const std::function<QQuickItem*(QQuickItem*, const QString&)> named = [&](QQuickItem* item, const QString& name) -> QQuickItem* {
        if (item->objectName() == name)
            return item;
        for (QQuickItem* child : item->childItems())
            if (QQuickItem* found = named(child, name))
                return found;
        return nullptr;
    };
    launcher->setTypingScope(Launcher::TypingScope::Folder);
    if (search(u"many_"_s, kFolderTypingMany)) {
        settle(window, 3);
        const auto* rows = window->property("view").value<QQuickItem*>();
        check(rows && rows->property("contentHeight").toReal() > rows->height(), "folder only: more rows than the box shows");
        // GitHub #548: a file Explorer scrolls to is framed there at once,
        // not where it was before the scroll: where the frame was, from the
        // keys on, and when Explorer had the file selected.
        for (int i = 1; i < kFolderTypingMany; ++i)
            key(Qt::Key_Down);
        const auto* last = launcher->results()->at(launcher->currentRow());
        const QString expected = last ? last->path : QString();
        QElapsedTimer since;
        since.start();
        QJsonArray trail;
        RECT shownAt {};
        bool shownBefore = false;
        qint64 selectedAt = -1, framedAt = -1;
        while (framedAt < 0 && since.elapsed() < 3000) {
            const HWND m = markWindow();
            RECT mark {};
            const bool visible = m && ::IsWindowVisible(m) && ::GetWindowRect(m, &mark);
            if (visible != shownBefore || (visible && !::EqualRect(&mark, &shownAt))) {
                trail.append(QJsonArray {since.elapsed(), visible, int(mark.left), int(mark.top), int(mark.bottom - mark.top)});
                shownBefore = visible;
                shownAt = mark;
            }
            if (selectedAt < 0 && !expected.isEmpty() && selected() == expected)
                selectedAt = since.elapsed();
            if (selectedAt >= 0 && visible) {
                if (const auto item = folderview::explorerSelectedItem(root, tab); item && ::EqualRect(&mark, &*item))
                    framedAt = since.elapsed();
            }
            if (framedAt < 0)
                pump(5);
        }
        {
            QElapsedTimer asking;
            asking.start();
            for (int i = 0; i < 5; ++i)
                folderview::explorerSelectedItem(root, tab);
            report.insert(u"selection_mark_query_ms"_s, asking.elapsed() / 5.0);
        }
        report.insert(u"selection_mark_scroll"_s,
            QJsonObject {{u"selected_ms"_s, selectedAt}, {u"framed_ms"_s, framedAt}, {u"trail"_s, trail}});
        check(selectedAt >= 0 && framedAt >= 0 && framedAt - selectedAt < 200, "a file scrolled to is framed there at once");
        QQuickItem* bar = named(window->contentItem(), u"scopeBar"_s);
        const QRectF barRect = bar ? bar->mapRectToScene(QRectF(0, 0, bar->width(), bar->height())) : QRectF();
        check(bar && bar->isVisible() && barRect.height() > 0 && barRect.top() >= 0 && barRect.bottom() <= window->height(),
            "the scope bar is in sight without scrolling");
        const QVariantList footer = window->property("hints").toList();
        check(std::none_of(footer.cbegin(), footer.cend(), [](const QVariant& hint) {
            const QString kind = hint.toMap().value(u"kind"_s).toString();
            return kind == u"everywhere" || kind == u"level";
        }), "the scope links are not repeated after the last row");
        report.insert(u"scope_bar"_s, QJsonArray {barRect.x(), barRect.y(), barRect.width(), barRect.height()});
        if (window->screen()) {
            RECT box {};
            ::GetWindowRect(reinterpret_cast<HWND>(window->winId()), &box);
            const QPoint origin(box.left - monitor.rcMonitor.left, box.top - monitor.rcMonitor.top);
            const QPixmap picture = window->screen()->grabWindow(0).copy(QRect(origin, QSize(box.right - box.left, box.bottom - box.top)));
            check(picture.save(out.filePath(u"typing-scope.png"_s)), "scope bar screenshot saved");
        }
        QQuickItem* widen = named(window->contentItem(), u"scopeLink-everywhere"_s);
        if (widen) {
            const QPointF at = widen->mapToScene(QPointF(widen->width() / 2, widen->height() / 2));
            QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, {});
            QCoreApplication::sendEvent(window, &press);
            QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), Qt::LeftButton, {}, {});
            QCoreApplication::sendEvent(window, &release);
            pump(100);
        }
        waiting.restart();
        while ((launcher->searching() || launcher->typingFolderOnly()) && waiting.elapsed() < 5000)
            pump(20);
        settle(window, 2);
        check(widen && !launcher->typingFolderOnly() && !window->property("showScopeBar").toBool(),
            "its link, clicked, searches everywhere and the bar goes");
    } else {
        check(false, "folder only: every row of a long list found");
    }
    launcher->setTypingScope(Launcher::TypingScope::Everywhere); // as the setting (FolderTyping=first)
    check(search(u"follow_"_s, 3), "query restored after the scope bar");
    {
        // A kind of file named with the words (GitHub #366): the folder first,
        // then elsewhere, as without it; not "nothing found" for a folder
        // that holds none, and only the kind named.
        const QString childPrefix = folder + u"\\child\\ "_s;
        launcher->setTypingFolder(childPrefix);
        launcher->setTypingScope(Launcher::TypingScope::Everywhere);
        bool kindElsewhere = false;
        for (const QString& words : {u"documents: type-elsewhere"_s, u"type-elsewhere :documents"_s}) {
            launcher->setQuery(childPrefix + words);
            waiting.restart();
            while ((launcher->searching() || launcher->results()->count() != 1) && waiting.elapsed() < 5000)
                pump(20);
            const QString row = launcher->results()->count() == 1 ? launcher->results()->pathAt(0) : QString();
            kindElsewhere = !launcher->searching() && launcher->typingFolder() == u"child"_s
                && QDir::toNativeSeparators(row).compare(folder + u"\\type-elsewhere.docx"_s, Qt::CaseInsensitive) == 0;
            report.insert(u"kind_elsewhere"_s, QJsonObject {{u"words"_s, words}, {u"rows"_s, launcher->results()->count()},
                {u"first"_s, row}, {u"typing_folder"_s, launcher->typingFolder()}});
            if (!kindElsewhere)
                break;
        }
        check(kindElsewhere, "a kind of file typed in a folder still lists what is found elsewhere");
        launcher->setTypingFolder(prefix);
        launcher->setTypingScope(Launcher::TypingScope::Everywhere);
        check(search(u"follow_"_s, 3), "query restored after the kind of file");
    }
    settle(window, 3);
    check(search(u"follow_1"_s, 1) && launcher->currentRow() == 0 && follows(),
        "a unique result is selected in the source view");
    check(search(u"follow_2"_s, 1) && launcher->currentRow() == 0 && follows(),
        "replacing a unique result follows its new path without changing the row or count");
    report.insert(u"same_size_replacement"_s, QJsonObject {
        {u"row"_s, launcher->currentRow()},
        {u"expected"_s, launcher->results()->pathAt(launcher->currentRow())},
        {u"selected"_s, selected()}});
    const QString chosen = selected();
    check(!filemanager::selectInExplorer(tab, (folder + u"\\child"_s).toStdWString(), chosen.toStdWString(), [] { return true; }),
        "changed source folder rejected without navigation");
    check(!filemanager::selectInExplorer(tab, folder.toStdWString(), (folder + u"\\child\\nested-only.txt"_s).toStdWString(), [] { return true; }),
        "nested result never navigates the original folder");
    int guards = 0;
    check(!filemanager::selectInExplorer(tab, folder.toStdWString(), chosen.toStdWString(), [&] { return ++guards < 3; })
        && guards >= 3 && selected() == chosen, "superseded work rejected after COM lookup");
    launcher->setQuery(prefix + u"nested-only"_s);
    pump(500);
    check(selected() == chosen && QString::fromStdWString(filemanager::explorerFolder(tab)) == folder,
        "browsing a nested result preserves the source directory and selection");
    check(!::IsWindowVisible(markWindow()), "a result not in the folder is not framed");
    launcher->setQuery(prefix + u"follow_"_s);
    pump(300);
    const QString beforeHide = selected();
    key(Qt::Key_Down);
    app.hideLauncher();
    pump(300);
    check(selected() == beforeHide, "hiding cancels the pending selection");
    check(!::IsWindowVisible(markWindow()), "hiding the launcher takes the frame away");

    // The second tab of the window (GitHub #182): typed in there, the arrow
    // keys follow in that tab; a result in a subfolder is reached by Ctrl+Enter,
    // which says so in the footer, and takes that tab to it.
    // Explorer's own buttons, by UI Automation: the tab strip's "+" and the
    // "x" of its last tab (keys injected into it never opened a tab here).
    const auto press = [&](const wchar_t* id, bool last) {
        ComPtr<IUIAutomation> automation;
        ComPtr<IUIAutomationElement> window;
        ComPtr<IUIAutomationCondition> condition;
        ComPtr<IUIAutomationElementArray> found;
        ComPtr<IUIAutomationElement> button;
        ComPtr<IUnknown> pattern;
        ComPtr<IUIAutomationInvokePattern> invoke;
        VARIANT name {};
        name.vt = VT_BSTR;
        name.bstrVal = ::SysAllocString(id);
        const auto release = qScopeGuard([&] { ::VariantClear(&name); });
        int count = 0;
        return SUCCEEDED(::CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&automation)))
            && SUCCEEDED(automation->ElementFromHandle(root, &window))
            && SUCCEEDED(automation->CreatePropertyCondition(UIA_AutomationIdPropertyId, name, &condition))
            && SUCCEEDED(window->FindAll(TreeScope_Descendants, condition.Get(), &found))
            && SUCCEEDED(found->get_Length(&count)) && count > 0
            && SUCCEEDED(found->GetElement(last ? count - 1 : 0, &button))
            && SUCCEEDED(button->GetCurrentPattern(UIA_InvokePatternId, &pattern)) && SUCCEEDED(pattern.As(&invoke))
            && SUCCEEDED(invoke->Invoke());
    };
    const auto tabsOf = [&] {
        std::vector<ComPtr<IShellBrowser>> found;
        for (const auto& web : browsers()) {
            SHANDLE_PTR hwnd = 0; web->get_HWND(&hwnd);
            ComPtr<IServiceProvider> provider;
            ComPtr<IShellBrowser> inTab;
            if (reinterpret_cast<HWND>(hwnd) == root && SUCCEEDED(web.As(&provider))
                && SUCCEEDED(provider->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&inTab))))
                found.push_back(inTab);
        }
        return found;
    };
    app.hideLauncher();
    const auto firstTabs = tabsOf();
    ComPtr<IShellBrowser> second;
    if (press(L"AddButton", false)) {
        waiting.restart();
        while (!second && waiting.elapsed() < 5000) {
            pump(50);
            for (const auto& inTab : tabsOf()) {
                HWND candidate = nullptr;
                inTab->GetWindow(&candidate);
                if (candidate != tab && std::ranges::none_of(firstTabs, [&](const auto& known) {
                        HWND other = nullptr;
                        known->GetWindow(&other);
                        return other == candidate;
                    }))
                    second = inTab;
            }
        }
    }
    check(second != nullptr, "a second tab opened in the own Explorer window");
    if (!second)
        return false;
    HWND secondTab = nullptr;
    second->GetWindow(&secondTab);
    filemanager::goTo(secondTab, folder.toStdWString());
    waiting.restart();
    while (QString::fromStdWString(filemanager::explorerFolder(secondTab)) != folder && waiting.elapsed() < 5000)
        pump(50);
    pump(500);
    const auto closeSecond = qScopeGuard([&] {
        app.hideLauncher();
        if (::IsWindow(secondTab) && press(L"CloseButton", true)) {
            QElapsedTimer closing; closing.start();
            while (tabsOf().size() > 1 && closing.elapsed() < 3000) pump(50);
        }
    });
    shown = second.Get();
    ::SetForegroundWindow(root);
    app.showFolderSearch(root, secondTab, App::TypingIn::Explorer, folder);
    const bool again = search(u"follow_"_s, 3);
    check(again, "production search found the three children again for the second tab");
    if (!again)
        return false;
    settle(window, 3);
    if (field) QMetaObject::invokeMethod(field, "focusAtEnd");
    check(launcher->currentRow() == 0 && follows(), "initial result selected in the second tab");
    key(Qt::Key_Down);
    check(launcher->currentRow() == 1 && follows(), "Down follows in the second tab");
    key(Qt::Key_Down);
    check(launcher->currentRow() == 2 && follows(), "Down follows to the last child in the second tab");
    check(launcher->keyHints().value(u"second"_s).toString() == QCoreApplication::translate("ws::Launcher", "打开位置"),
        "a child of the folder keeps the plain 打开位置 hint");
    const QString nestedFile = QDir::toNativeSeparators(folder + u"\\child\\nested-only.txt"_s);
    launcher->setQuery(prefix + u"nested-only"_s);
    waiting.restart();
    while ((launcher->searching() || launcher->results()->count() < 1) && waiting.elapsed() < 5000)
        pump(20);
    pump(300);
    check(launcher->keyHints().value(u"second"_s).toString() == QCoreApplication::translate("ws::Launcher", "在原窗口定位"),
        "a result in a subfolder says Ctrl+Enter locates it in the original window");
    check(selected() != nestedFile && QString::fromStdWString(filemanager::explorerFolder(secondTab)) == folder,
        "moving onto the subfolder result left the second tab where it was");
    const int warned = g_warnings;
    QKeyEvent reveal(QEvent::KeyPress, Qt::Key_Return, Qt::ControlModifier);
    QCoreApplication::sendEvent(window, &reveal);
    waiting.restart();
    while ((QString::fromStdWString(filemanager::explorerFolder(secondTab)) != folder + u"\\child"_s
               || QDir::fromNativeSeparators(selected()).compare(QDir::fromNativeSeparators(nestedFile), Qt::CaseInsensitive) != 0)
        && waiting.elapsed() < 5000)
        pump(50);
    check(QString::fromStdWString(filemanager::explorerFolder(secondTab)) == folder + u"\\child"_s
            && QDir::fromNativeSeparators(selected()).compare(QDir::fromNativeSeparators(nestedFile), Qt::CaseInsensitive) == 0,
        "Ctrl+Enter took the second tab to the subfolder and selected the file");

    // A window too large to keep clear of, centred (GitHub #203: the box went
    // to the top left of the screen): in the bottom right corner of the file
    // list of the tab typed in, within the window.
    app.hideLauncher();
    pump(300);
    ::SetWindowPos(root, nullptr, area.left + (area.right - area.left) / 8, area.top + (area.bottom - area.top) / 8,
        (area.right - area.left) * 3 / 4, (area.bottom - area.top) * 3 / 4, SWP_NOZORDER | SWP_NOACTIVATE);
    pump(500);
    ::SetForegroundWindow(root);
    app.showFolderSearch(root, secondTab, App::TypingIn::Explorer, QString::fromStdWString(filemanager::explorerFolder(secondTab)));
    pump(600);
    settle(window, 3);
    {
        const RECT list = folderview::explorerTypingCorner(root, secondTab);
        RECT box {}, client {};
        ::GetWindowRect(reinterpret_cast<HWND>(window->winId()), &box);
        ::GetClientRect(root, &client);
        ::MapWindowPoints(root, nullptr, reinterpret_cast<POINT*>(&client), 2);
        const int gap = qRound(windowavoidance::kExplorerListGap * (window->screen() ? window->screen()->devicePixelRatio() : 1.0));
        check(box.left >= client.left && box.top >= client.top && box.right <= client.right && box.bottom <= client.bottom,
            "too large to keep clear of: the box is inside the Explorer window");
        check(std::abs(list.right - box.right - gap) <= 2
                && std::abs(std::min(client.bottom, area.bottom) - box.bottom) <= 2,
            "too large to keep clear of: at the right of its file list, down to the window's bottom (over the status bar)");
        check(box.left != area.left || box.top != area.top, "too large to keep clear of: not at the top left of the screen");
        // Low on the screen, its rows have the room it opened with above it,
        // not what is left under its top (GitHub #234).
        const bool many = search(u"many_"_s, kFolderTypingMany);
        settle(window, 3);
        RECT grown {};
        ::GetWindowRect(reinterpret_cast<HWND>(window->winId()), &grown);
        lowTall = window->height();
        check(many && std::abs(grown.bottom - box.bottom) <= 1, "low on the screen: grown with its rows, its bottom where it was");
        report.insert(u"low_grown_height"_s, lowTall);
        launcher->setQuery(prefix);
        pump(200);
        report.insert(u"centred_explorer_list"_s, QJsonArray {int(list.left), int(list.top), int(list.right - list.left),
            int(list.bottom - list.top)});
        report.insert(u"centred_explorer_box"_s, QJsonArray {int(box.left), int(box.top), int(box.right - box.left),
            int(box.bottom - box.top)});
    }
    app.hideLauncher();
    pump(300);

    // GitHub #234: more rows and wider columns than the list shows, so that
    // Explorer shows both its scroll bars. The box sits against them, in the
    // corner they leave, as it sits in the corner of a list without any, and
    // over neither. Opened by typing it lists nothing until the words come,
    // and as its rows come its bottom stays where it is, the window made
    // taller and moved up in one step.
    {
        // The probe's own folder: rows enough for the bar on the right.
        filemanager::goTo(secondTab, folder.toStdWString());
        waiting.restart();
        while (QString::fromStdWString(filemanager::explorerFolder(secondTab)) != folder && waiting.elapsed() < 5000)
            pump(50);
        pump(500);
        const qreal scale = window->screen() ? window->screen()->devicePixelRatio() : 1.0;
        if (ComPtr<IShellView> shellView; SUCCEEDED(second->QueryActiveShellView(&shellView))) {
            if (ComPtr<IFolderView> folderView; SUCCEEDED(shellView.As(&folderView)))
                folderView->SetCurrentViewMode(FVM_DETAILS);
            // A name column wider than the list: the bar at the bottom.
            UINT count = 0;
            if (ComPtr<IColumnManager> columns; SUCCEEDED(shellView.As(&columns))
                && SUCCEEDED(columns->GetColumnCount(CM_ENUM_VISIBLE, &count)) && count > 0) {
                std::vector<PROPERTYKEY> keys(count);
                CM_COLUMNINFO name {sizeof(CM_COLUMNINFO), CM_MASK_WIDTH};
                name.uWidth = UINT(qRound(900 * scale));
                if (SUCCEEDED(columns->GetColumns(CM_ENUM_VISIBLE, keys.data(), count)))
                    columns->SetColumnInfo(keys.front(), &name);
            }
        }
        struct Bars {
            HWND view = nullptr;
            RECT vertical {}, horizontal {};
        };
        const auto barsOf = [secondTab] {
            Bars bars;
            ::EnumChildWindows(secondTab, [](HWND child, LPARAM param) -> BOOL {
                auto& bars = *reinterpret_cast<Bars*>(param);
                wchar_t name[32] {};
                ::GetClassNameW(child, name, 32);
                RECT at {};
                if (std::wstring_view(name) == L"SHELLDLL_DefView" && ::IsWindowVisible(child) && !bars.view)
                    bars.view = child;
                else if (std::wstring_view(name) == L"ScrollBar" && bars.view && ::IsChild(bars.view, child)
                    && ::IsWindowVisible(child) && ::GetWindowRect(child, &at))
                    (at.bottom - at.top > at.right - at.left ? bars.vertical : bars.horizontal) = at;
                return TRUE;
            }, reinterpret_cast<LPARAM>(&bars));
            return bars;
        };
        // The list 560 px wide whatever the navigation pane takes: room for
        // the box beside the bar on the right, too little for the columns.
        const int height = qRound(600 * scale);
        int width = qRound(760 * scale);
        ::SetWindowPos(root, nullptr, area.left + 40, area.top + 40, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
        pump(500);
        if (RECT view {}; ::GetWindowRect(barsOf().view, &view))
            width += qRound(560 * scale) - (view.right - view.left);
        ::SetWindowPos(root, nullptr, 0, 0, width, height, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE);
        pump(800);
        const Bars bars = barsOf();
        const bool both = !::IsRectEmpty(&bars.vertical) && !::IsRectEmpty(&bars.horizontal);
        check(both, "a folder of more rows and columns than fit: Explorer shows both scroll bars");
        ::SetForegroundWindow(root);
        app.showFolderSearch(root, secondTab, App::TypingIn::Explorer, folder);
        pump(600);
        settle(window, 3);
        RECT box {}, overlap {};
        ::GetWindowRect(reinterpret_cast<HWND>(window->winId()), &box);
        const int gap = qRound(windowavoidance::kExplorerListGap * scale);
        check(launcher->results()->count() == 0 && !launcher->searching(),
            "opened by typing: nothing is listed before the words typed");
        if (both) {
            RECT client {};
            ::GetClientRect(root, &client);
            ::MapWindowPoints(root, nullptr, reinterpret_cast<POINT*>(&client), 2);
            check(!::IntersectRect(&overlap, &box, &bars.vertical), "with scroll bars: the box is not over the one on the right");
            check(std::abs(bars.vertical.left - box.right - gap) <= 2
                    && std::abs(std::min(client.bottom, area.bottom) - box.bottom) <= 2,
                "with scroll bars: against the one on the right, down to the window's bottom");
        }
        {
            const int shortBox = box.bottom - box.top;
            BottomWatch watch(reinterpret_cast<HWND>(window->winId()));
            const bool listed = search(u"many_"_s, kFolderTypingMany);
            settle(window, 3);
            check(listed, "the words typed: their rows are listed");
            check(watch.changes > 0 && watch.tallest > shortBox, "the box grew taller with its rows");
            check(watch.lowest == box.bottom && watch.highest == box.bottom,
                "growing, its bottom never left the corner: taller and moved up in one step");
            report.insert(u"grow_changes"_s, watch.changes);
            report.insert(u"grow_bottoms"_s, QJsonArray {int(watch.highest), int(watch.lowest), int(box.bottom)});
            ::GetWindowRect(reinterpret_cast<HWND>(window->winId()), &box);
        }
        // Opened by a key whose rows come while it is still kept from view:
        // first seen with them, as tall as they make it (GitHub #234).
        {
            app.hideLauncher();
            pump(300);
            ::SetForegroundWindow(root);
            app.showFolderSearch(root, secondTab, App::TypingIn::Explorer, folder);
            const HWND own = reinterpret_cast<HWND>(window->winId());
            waiting.restart();
            while (window->height() == 0 && waiting.elapsed() < 200)
                pump(5);
            pump(80); // its first frame is drawn; the key's rows are awaited (App::kTypedRowsCap is 700 ms)
            const bool held = window->isVisible() && isCloaked(own);
            const int emptyHeight = window->height();
            launcher->setQuery(prefix + u"many_"_s);
            int seenAt = 0;
            waiting.restart();
            while (waiting.elapsed() < 2000) {
                pump(2);
                if (!isCloaked(own)) {
                    seenAt = window->height();
                    break;
                }
            }
            const bool rows = launcher->results()->count() == kFolderTypingMany;
            BottomWatch watch(own);
            settle(window, 3);
            pump(300);
            check(held, "opened by a key typed: kept from view until that key's rows are in it");
            check(seenAt > emptyHeight && rows, "first seen with the rows of the key typed, taller than the empty box");
            check(window->height() == seenAt, "seen once, at its final height: it does not grow after");
            check(lowTall == seenAt, "low on the screen: as tall with as many rows as anywhere");
            report.insert(u"typed_reveal"_s, QJsonArray {held, emptyHeight, seenAt, window->height(), int(watch.changes)});
            ::GetWindowRect(own, &box);
        }
        const auto rectOf = [](const RECT& r) { return QJsonArray {int(r.left), int(r.top), int(r.right - r.left), int(r.bottom - r.top)}; };
        report.insert(u"scrollbars_vertical"_s, rectOf(bars.vertical));
        report.insert(u"scrollbars_horizontal"_s, rectOf(bars.horizontal));
        report.insert(u"scrollbars_box"_s, rectOf(box));
        if (window->screen()) {
            RECT frame {};
            ::GetWindowRect(root, &frame);
            const QRect region(frame.left - monitor.rcMonitor.left, frame.top - monitor.rcMonitor.top,
                frame.right - frame.left, frame.bottom - frame.top);
            check(window->screen()->grabWindow(0).copy(region).save(out.filePath(u"typing-scrollbars.png"_s)),
                "with scroll bars: screenshot saved");
        }
    }
    app.hideLauncher();
    pump(300);

    // Typed in Directory Opus (GitHub #82), by a window of its class standing
    // in for a lister (production needs the real one only to read its folder):
    // the box in the bottom right corner of the file list, the folder before
    // the words.
    WNDCLASSW listerClass {};
    listerClass.lpfnWndProc = ::DefWindowProcW;
    listerClass.hInstance = ::GetModuleHandleW(nullptr);
    listerClass.lpszClassName = L"dopus.lister";
    ::RegisterClassW(&listerClass);
    const HWND lister = ::CreateWindowExW(0, L"dopus.lister", L"Opus stand-in", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        area.left + 20, area.top + 20, std::min<int>(1600, area.right - area.left - 40), area.bottom - area.top - 40,
        nullptr, nullptr, listerClass.hInstance, nullptr);
    RECT client {};
    if (lister)
        ::GetClientRect(lister, &client);
    const HWND list = lister ? ::CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE, 300, 120,
                                    client.right - 320, client.bottom - 140, lister, nullptr, listerClass.hInstance, nullptr)
                             : nullptr;
    const auto closeLister = qScopeGuard([&] {
        app.hideLauncher();
        if (lister)
            ::DestroyWindow(lister);
        ::UnregisterClassW(L"dopus.lister", listerClass.hInstance);
    });
    check(list != nullptr, "a stand-in Opus lister opened");
    if (!list)
        return false;
    pump(300);
    app.showFolderSearch(lister, list, App::TypingIn::Opus, folder);
    pump(600);
    settle(window, 3);
    RECT listRect {}, boxRect {};
    ::GetWindowRect(list, &listRect);
    ::GetWindowRect(reinterpret_cast<HWND>(window->winId()), &boxRect);
    const qreal scale = window->screen() ? window->screen()->devicePixelRatio() : 1.0;
    const int gap = qRound(12 * scale);
    check(boxRect.left >= listRect.left && boxRect.top >= listRect.top && boxRect.right <= listRect.right
            && boxRect.bottom <= listRect.bottom,
        "the Opus box is inside the file list");
    check(std::abs(listRect.right - boxRect.right - gap) <= 2, "the Opus box sits 12 px from the right edge of the list");
    report.insert(u"opus_list"_s, QJsonArray {int(listRect.left), int(listRect.top), int(listRect.right - listRect.left),
        int(listRect.bottom - listRect.top)});
    report.insert(u"opus_box"_s, QJsonArray {int(boxRect.left), int(boxRect.top), int(boxRect.right - boxRect.left),
        int(boxRect.bottom - boxRect.top)});
    check(launcher->query() == prefix && !launcher->typingFolder().isEmpty(),
        "the tab's folder before the words");

    // The compact width is temporary; measure the user's regular launcher
    // before testing another folder opening (GitHub #234).
    app.hideLauncher();
    pump(300);
    app.showLauncher();
    pump(300);
    settle(window, 3);
    const int userWidth = window->width();
    app.hideLauncher();
    pump(300);
    ::MoveWindow(list, 700, 120, qRound(540 * scale), client.bottom - 140, TRUE);
    app.showFolderSearch(lister, list, App::TypingIn::Opus, folder);
    pump(600);
    settle(window, 3);
    ::GetWindowRect(list, &listRect);
    ::GetWindowRect(reinterpret_cast<HWND>(window->winId()), &boxRect);
    RECT clientOnScreen = client;
    ::MapWindowPoints(lister, nullptr, reinterpret_cast<POINT*>(&clientOnScreen), 2);
    check(std::abs(int(boxRect.right - boxRect.left) - qRound(460 * scale)) <= 2, "folder typing is 460 logical px wide");
    check(std::abs(listRect.right - boxRect.right - gap) <= 2 && boxRect.bottom <= listRect.bottom - gap + 2
            && boxRect.left >= listRect.left && boxRect.left >= clientOnScreen.left,
        "over a narrow list: compact search fits inside, 12 px from its right and above its bottom");
    report.insert(u"opus_narrow_list"_s, QJsonArray {int(listRect.left), int(listRect.top), int(listRect.right - listRect.left),
        int(listRect.bottom - listRect.top)});
    report.insert(u"opus_narrow_box"_s, QJsonArray {int(boxRect.left), int(boxRect.top), int(boxRect.right - boxRect.left),
        int(boxRect.bottom - boxRect.top)});
    app.hideLauncher();
    pump(300);
    app.showLauncher();
    pump(600);
    settle(window, 3);
    check(std::abs(window->width() - userWidth) <= 1, "opened elsewhere afterwards: the user's width again");
    app.hideLauncher();
    // The tab and the stand-in come to the front as the launcher goes: the
    // warnings about its losing the front that this makes are no fault.
    pump(500);
    g_warnings = warned;
    return ok;
}

// Typing in the bar under a dialog, a key every 120 ms, over the few thousand
// files --file-dialog-typing makes: for each key, how long setQuery kept this
// thread, when the rows came, when the frame with them was shown, the longest
// this thread was kept by one thing meanwhile, and the height of the window
// (it grows and shrinks with the rows).
// Which event kept this thread longest: told before each one is delivered,
// so one's time runs till the next is, or till done() after the loop's turn.
class SlowestEvent : public QObject {
public:
    SlowestEvent() { m_clock.start(); qApp->installEventFilter(this); }
    void done() { close(); m_from = -1; }
    QString take()
    {
        const QString told = m_slowestNs > 0 ? u"%1 ms: %2"_s.arg(m_slowestNs / 1e6, 0, 'f', 1).arg(m_slowest) : QString();
        m_slowestNs = 0;
        return told;
    }

protected:
    bool eventFilter(QObject* receiver, QEvent* event) override
    {
        close();
        m_from = m_clock.nsecsElapsed();
        m_what = u"%1 %2 event %3"_s.arg(QLatin1StringView(receiver->metaObject()->className()), receiver->objectName())
                     .arg(static_cast<int>(event->type()));
        return false;
    }

private:
    void close()
    {
        if (m_from >= 0 && m_clock.nsecsElapsed() - m_from > m_slowestNs) {
            m_slowestNs = m_clock.nsecsElapsed() - m_from;
            m_slowest = m_what;
        }
    }
    QElapsedTimer m_clock;
    qint64 m_from = -1;
    qint64 m_slowestNs = 0;
    QString m_what;
    QString m_slowest;
};

// `keys`: each letter as a key of the keyboard (SendInput, a Unicode key: no
// input method composes it), sent only while the bar's window is in front;
// else the text is set as the field sets it.
QJsonArray typeInDialogBar(DialogBar* bar, QQuickWindow* window, bool keys_)
{
    QJsonArray keys;
    SlowestEvent slowest;
    const QString words[] = {u"report 12"_s, u"notes"_s, u"report 1234 x"_s};
    for (const QString& word : words) {
        bar->setQuery({});
        pump(400);
        for (qsizetype typed = 1; typed <= word.size(); ++typed) {
            QElapsedTimer since;
            since.start();
            qint64 rowsAt = -1;
            std::atomic<qint64> frameAt {-1};
            std::atomic<bool> rowsIn {false};
            const auto onRows = QObject::connect(bar, &DialogBar::resultsReplaced, bar, [&] {
                if (rowsAt < 0) {
                    rowsAt = since.nsecsElapsed();
                    rowsIn = true;
                    window->update();
                }
            });
            const auto onFrame = QObject::connect(window, &QQuickWindow::frameSwapped, window, [&] {
                if (rowsIn && frameAt < 0)
                    frameAt = since.nsecsElapsed();
            }, Qt::DirectConnection);
            qint64 queryAt = -1;
            const auto onQuery = QObject::connect(bar, &DialogBar::queryChanged, bar, [&] {
                if (queryAt < 0)
                    queryAt = since.nsecsElapsed();
            });
            if (keys_) {
                if (GetForegroundWindow() != reinterpret_cast<HWND>(window->winId())) {
                    QObject::disconnect(onRows);
                    QObject::disconnect(onFrame);
                    QObject::disconnect(onQuery);
                    keys.append(QJsonObject {{u"query"_s, word.left(typed)}, {u"skipped"_s, u"the bar is not in front"_s}});
                    return keys;
                }
                INPUT strokes[2] {};
                strokes[0].type = strokes[1].type = INPUT_KEYBOARD;
                strokes[0].ki.wScan = strokes[1].ki.wScan = word[typed - 1].unicode();
                strokes[0].ki.dwFlags = KEYEVENTF_UNICODE;
                strokes[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
                since.restart();
                SendInput(2, strokes, sizeof(INPUT));
            } else {
                bar->setQuery(word.left(typed));
            }
            const qint64 call = since.nsecsElapsed();
            qint64 last = since.nsecsElapsed();
            qint64 kept = 0;
            while (since.elapsed() < 120 || (frameAt < 0 && since.elapsed() < 1500)) {
                QCoreApplication::processEvents(QEventLoop::AllEvents);
                slowest.done();
                const qint64 now = since.nsecsElapsed();
                kept = std::max(kept, now - last);
                QThread::usleep(300);
                last = since.nsecsElapsed();
            }
            QObject::disconnect(onRows);
            QObject::disconnect(onFrame);
            QObject::disconnect(onQuery);
            const auto ms = [](qint64 ns) { return ns < 0 ? -1.0 : qRound(ns / 10000.0) / 100.0; };
            keys.append(QJsonObject {{u"query"_s, bar->query()}, {u"set_query_ms"_s, ms(call)}, {u"query_ms"_s, ms(queryAt)}, {u"rows_ms"_s, ms(rowsAt)},
                {u"frame_ms"_s, ms(frameAt.load())}, {u"longest_kept_ms"_s, ms(kept)}, {u"slowest_event"_s, slowest.take()}, {u"rows"_s, bar->rows()},
                {u"found"_s, bar->results()->rowCount()}, {u"height"_s, window->height()}});
        }
    }
    bar->setQuery({});
    pump(300);
    return keys;
}

bool probeFileDialog(const QStringList& args, const QDir& out, const QString& selected, QJsonObject& report)
{
    const auto samePath = [&selected](const QString& path) {
        return QDir::cleanPath(QDir::fromNativeSeparators(path)).compare(QDir::cleanPath(selected), Qt::CaseInsensitive) == 0;
    };
    const HWND target = reinterpret_cast<HWND>(valueAfter(args, u"--file-dialog-window").toULongLong());
    const DWORD expected = valueAfter(args, u"--file-dialog-pid").toULong();
    DWORD pid = 0;
    GetWindowThreadProcessId(target, &pid);
    const bool valid = expected && pid == expected && filedialog::kind(target) != filedialog::Kind::None;
    report.insert(u"dialog_target_valid"_s, valid);
    if (!valid)
        return false;
    INPUT nothing {};
    nothing.type = INPUT_MOUSE; // production's foreground permission handoff; no move/buttons/keys
    SendInput(1, &nothing, sizeof nothing);
    SetForegroundWindow(target);
    QQuickWindow* window = nullptr;
    DialogBar* bar = nullptr;
    QElapsedTimer waiting;
    waiting.start();
    while (!bar && waiting.elapsed() < 5000) {
        pump(30);
        for (QWindow* candidate : QGuiApplication::allWindows()) {
            auto* quick = qobject_cast<QQuickWindow*>(candidate);
            auto* controller = quick ? quick->property("bar").value<DialogBar*>() : nullptr;
            if (controller && controller->isShown() && quick->isVisible()) {
                window = quick;
                bar = controller;
                break;
            }
        }
    }
    report.insert(u"dialog_bar_visible"_s, bar != nullptr);
    if (!bar)
        return false;
    if (!window->isActive())
        bar->toggleFocus(); // the same foreground handoff as double Ctrl
    waiting.restart();
    while (!window->isActive() && waiting.elapsed() < 2000)
        pump(20);
    report.insert(u"dialog_bar_focused"_s, window->isActive());
    if (!window->isActive())
        return false;
    if (args.contains(u"--file-dialog-typing"_s))
        report.insert(u"dialog_typing"_s, typeInDialogBar(bar, window, args.contains(u"--file-dialog-keys"_s)));
    bar->setQuery(QFileInfo(selected).completeBaseName());
    int row = -1;
    waiting.restart();
    while (row < 0 && waiting.elapsed() < 10000) {
        pump(50);
        for (int at = 0; at < bar->results()->rowCount(); ++at) {
            if (samePath(bar->results()->pathAt(at))) {
                row = at;
                break;
            }
        }
    }
    report.insert(u"dialog_search_found"_s, row >= 0);
    report.insert(u"dialog_query"_s, bar->query());
    report.insert(u"dialog_result_count"_s, bar->results()->rowCount());
    waiting.restart();
    while (bar->rows() <= 0 && waiting.elapsed() < 1000)
        pump(20);
    report.insert(u"dialog_result_rows_visible"_s, bar->rows());
    report.insert(u"dialog_can_open"_s, bar->canOpen());
    if (row < 0 || bar->rows() <= 0 || !saveGrab(window, out.filePath(u"dialog-bar.png"_s)))
        return false;
    RECT dialog {}, panel {};
    if (GetWindowRect(target, &dialog) && GetWindowRect(reinterpret_cast<HWND>(window->winId()), &panel)) {
        RECT combined {};
        UnionRect(&combined, &dialog, &panel);
        QGuiApplication::primaryScreen()->grabWindow(0, combined.left, combined.top,
            combined.right - combined.left, combined.bottom - combined.top).save(out.filePath(u"dialog-with-search.png"_s));
    }
    // --file-dialog-approximate [words]: words that name no file but are found
    // by the fuzzy fallback (wsh: the letters of WinShun-dialog-…): the bar's
    // line over the list says so, under the box and above the rows, and goes
    // once the words name a file again.
    if (args.contains(u"--file-dialog-approximate"_s)) {
        QJsonObject part;
        const QString words = valueAfter(args, u"--file-dialog-approximate", u"wsh"_s);
        bar->setQuery(words);
        waiting.restart();
        while ((bar->approximateNote().isEmpty() || bar->rows() <= 0 || bar->noteHeight() <= 0) && waiting.elapsed() < 10000)
            pump(50);
        pump(300);
        auto* line = window->findChild<QQuickItem*>(u"dialogApproximateNote"_s);
        auto* lineText = window->findChild<QQuickItem*>(u"dialogApproximateText"_s);
        auto* shownList = window->findChild<QQuickItem*>(u"dialogResults"_s);
        const auto top = [window](QQuickItem* of) { return of ? of->mapToItem(window->contentItem(), QPointF(0, 0)).y() : -1.0; };
        part.insert(u"words"_s, words);
        part.insert(u"note"_s, bar->approximateNote());
        part.insert(u"note_height"_s, bar->noteHeight());
        part.insert(u"rows"_s, bar->rows());
        part.insert(u"list_above"_s, bar->listAbove());
        part.insert(u"window_height"_s, window->height());
        part.insert(u"bar_height"_s, bar->barHeight());
        part.insert(u"line_visible"_s, line && line->isVisible());
        part.insert(u"line_top"_s, top(line));
        part.insert(u"line_height"_s, line ? line->height() : -1);
        part.insert(u"list_top"_s, top(shownList));
        part.insert(u"text_truncated"_s, lineText && lineText->property("truncated").toBool());
        auto* leadBlock = window->findChild<QQuickItem*>(u"dialogApproximateLead"_s); // the answer, with a colour under it
        part.insert(u"lead"_s, bar->approximateLead());
        part.insert(u"lead_visible"_s, leadBlock && leadBlock->isVisible());
        part.insert(u"lead_inside_line"_s, leadBlock && line && top(leadBlock) >= top(line) && top(leadBlock) + leadBlock->height() <= top(line) + line->height());
        const qreal lineTop = top(line);
        const bool placed = line && line->isVisible() && shownList && !bar->approximateNote().isEmpty() && !bar->approximateLead().isEmpty()
            && leadBlock && leadBlock->isVisible() && top(leadBlock) >= lineTop && top(leadBlock) + leadBlock->height() <= lineTop + line->height()
            && bar->noteHeight() == DialogBar::kNoteHeight && bar->rows() > 0
            && top(shownList) >= lineTop + line->height() - 0.5
            && (bar->listAbove() ? lineTop >= 0 : lineTop >= bar->barHeight() - 0.5)
            && lineTop + line->height() + shownList->height() <= window->height() + 1;
        report.insert(u"dialog_approximate"_s, part);
        report.insert(u"dialog_approximate_placed"_s, placed);
        if (!saveGrab(window, out.filePath(u"dialog-approximate-note.png"_s)))
            return false;
        RECT dialogBox {}, panelBox {};
        if (GetWindowRect(target, &dialogBox) && GetWindowRect(reinterpret_cast<HWND>(window->winId()), &panelBox)) {
            RECT combined {};
            UnionRect(&combined, &dialogBox, &panelBox);
            QGuiApplication::primaryScreen()->grabWindow(0, combined.left, combined.top,
                combined.right - combined.left, combined.bottom - combined.top).save(out.filePath(u"dialog-approximate-with-dialog.png"_s));
        }
        bar->setQuery(QFileInfo(selected).completeBaseName()); // a name again: the line goes, its room with it
        waiting.restart();
        while ((!bar->approximateNote().isEmpty() || bar->noteHeight() != 0) && waiting.elapsed() < 10000)
            pump(50);
        report.insert(u"dialog_approximate_gone_after_name"_s, bar->approximateNote().isEmpty() && bar->noteHeight() == 0);
        return placed && bar->approximateNote().isEmpty() && bar->noteHeight() == 0; // the jump is another check's
    }
    bar->choose(row, false);
    waiting.restart();
    bool selectedInDialog = false;
    const bool observed = args.contains(u"--file-dialog-state"_s);
    // Bandizip answers nothing while its tree opens down to the folder: for
    // seconds, with the folder made here under a Temp of thousands.
    while (!selectedInDialog && waiting.elapsed() < (observed ? 5000 : 20000)) {
        pump(50);
        if (!observed) {
            const QString folder = QString::fromStdWString(filedialog::currentFolder(target));
            selectedInDialog = samePath(folder);
            continue;
        }
        QFile observer(valueAfter(args, u"--file-dialog-state"));
        if (!observer.open(QIODevice::ReadOnly))
            continue;
        const QJsonObject state = QJsonDocument::fromJson(observer.readAll()).object();
        if (state.value(u"pid"_s).toInteger() != expected)
            continue;
        for (const QJsonValue& item : state.value(u"browsers"_s).toArray()) {
            const QJsonObject browser = item.toObject();
            const QString path = QDir(browser.value(u"directory"_s).toString()).filePath(browser.value(u"filename"_s).toString());
            selectedInDialog = samePath(path);
            if (selectedInDialog)
                break;
        }
    }
    report.insert(u"dialog_selection_confirmed"_s, selectedInDialog);
    report.insert(u"dialog_selection_ms"_s, waiting.elapsed());
    if (!observed)
        report.insert(u"dialog_folder_shown"_s, QString::fromStdWString(filedialog::currentFolder(target)));
    report.insert(u"dialog_still_open"_s, IsWindow(target) != FALSE);
    return selectedInDialog && IsWindow(target);
}

bool probeOnboarding(const QStringList& args, const QDir& out, QJsonObject& report)
{
    const QString action = valueAfter(args, u"--onboarding-probe");
    bool passed = true;
    QJsonObject checks;
    const auto check = [&](const QString& name, bool value) {
        checks.insert(name, value);
        passed = passed && value;
    };
    const auto guideWindow = []() -> QQuickWindow* {
        for (QWindow* candidate : QGuiApplication::allWindows()) {
            if (candidate->property("setup").value<Onboarding*>())
                return qobject_cast<QQuickWindow*>(candidate);
        }
        return nullptr;
    };
    const auto launcherWindow = []() -> QQuickWindow* {
        for (QWindow* candidate : QGuiApplication::allWindows()) {
            if (candidate->property("launcher").value<Launcher*>())
                return qobject_cast<QQuickWindow*>(candidate);
        }
        return nullptr;
    };
    pump(100);
    QPointer<QQuickWindow> window = guideWindow();
    if (action == u"legacy") {
        check(u"existing_profile_has_no_guide"_s, !window);
        check(u"existing_profile_starts_runtime"_s, launcherWindow());
        report.insert(u"checks"_s, checks);
        return passed;
    }
    check(u"guide_created"_s, window);
    if (!window) {
        report.insert(u"checks"_s, checks);
        return false;
    }
    QPointer<Onboarding> setup = window->property("setup").value<Onboarding*>();
    QObject::connect(setup.data(), &Onboarding::accepted, qApp, [] { say(u"onboarding: accepted"_s); });
    QObject::connect(window.data(), &QObject::destroyed, qApp, [] { say(u"onboarding: window destroyed"_s); });
    const QSize guideSize = window->size();
    const auto visible = [&](const QString& name) {
        const auto* item = visualNamed(window->contentItem(), name);
        return item && item->isVisible();
    };
    const auto navigate = [&](const QString& name) {
        auto* button = visualNamed(window->contentItem(), name);
        const bool clicked = button && button->isVisible() && QMetaObject::invokeMethod(button, "clicked");
        settle(window);
        if (!window || !setup || setup->committed()) {
            report.insert(u"checks"_s, checks);
            throw std::runtime_error("The guide closed or committed during navigation");
        }
        return clicked;
    };
    SystemTheme::setBackdropOn(false); // grabWindow does not capture the native Mica behind it
    showOffScreen(window);
    settle(window);
    check(u"no_launcher_before_confirmation"_s, !launcherWindow());
    check(u"no_clipboard_database_before_confirmation"_s,
        QDir(Settings::dataDir()).entryList({u"*clip*.db*"_s, u"*clip*.sqlite*"_s}, QDir::Files).isEmpty());
    for (const QString& name : {u"onboardingSearch"_s, u"onboardingActivation"_s, u"onboardingClipboard"_s, u"onboardingCapture"_s})
        check(name, visualNamed(window->contentItem(), name));
    check(u"initial_screenshot"_s, saveGrab(window, out.filePath(u"onboarding.png"_s)));
    {
        // A window of one size (WindowFrame::setFixedSize), asked as Windows asks: its edges do not
        // size it and nothing maximises it; its top drags it, but for the caption buttons.
        const HWND hwnd = reinterpret_cast<HWND>(window->winId());
        RECT rect {};
        ::GetWindowRect(hwnd, &rect);
        const auto hit = [hwnd](long x, long y) { return ::SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(x, y)); };
        const long midX = (rect.left + rect.right) / 2;
        const long midY = (rect.top + rect.bottom) / 2;
        const long inCaption = rect.top + std::lround(20 * window->effectiveDevicePixelRatio());
        const long inCloseButton = rect.right - std::lround(20 * window->effectiveDevicePixelRatio());
        check(u"edges_do_not_size"_s, hit(rect.left + 1, midY) == HTCLIENT && hit(rect.right - 2, midY) == HTCLIENT
            && hit(midX, rect.bottom - 2) == HTCLIENT && hit(midX, rect.top + 1) == HTCAPTION
            && hit(rect.left + 1, rect.top + 1) == HTCAPTION);
        check(u"nothing_maximises"_s, !(::GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_MAXIMIZEBOX));
        check(u"top_drags_the_window"_s, hit(midX, inCaption) == HTCAPTION && hit(rect.left + 40, inCaption) == HTCAPTION);
        check(u"close_button_is_its_own"_s, hit(inCloseButton, inCaption) == HTCLIENT);
    }
    check(u"page_one_groups"_s, setup->page() == 0 && visible(u"onboardingSearch"_s) && visible(u"onboardingActivation"_s)
        && !visible(u"onboardingClipboard"_s) && !visible(u"onboardingCapture"_s));
    if (auto* summary = visualNamed(window->contentItem(), u"onboardingSummary"_s)) {
        report.insert(u"summary_geometry"_s, QJsonObject {{u"width"_s, summary->width()}, {u"height"_s, summary->height()},
            {u"implicit_height"_s, summary->implicitHeight()}, {u"visible"_s, summary->isVisible()},
            {u"text"_s, summary->property("text").toString()}});
        const QImage frame = window->grabWindow();
        const qreal dpr = window->effectiveDevicePixelRatio();
        const QRectF bounds = summary->mapRectToItem(window->contentItem(), QRectF(QPointF(), summary->size()));
        const QRect pixels(qRound(bounds.x() * dpr), qRound(bounds.y() * dpr), qRound(bounds.width() * dpr), qRound(bounds.height() * dpr));
        const QColor ink = summary->property("color").value<QColor>();
        int count = 0;
        const QRect clipped = pixels.intersected(frame.rect());
        for (int y = clipped.top(); y <= clipped.bottom(); ++y) {
            for (int x = clipped.left(); x <= clipped.right(); ++x) {
                const QColor pixel = frame.pixelColor(x, y);
                if (std::max({std::abs(pixel.red() - ink.red()), std::abs(pixel.green() - ink.green()), std::abs(pixel.blue() - ink.blue())}) < 48)
                    ++count;
            }
        }
        check(u"page_one_summary_painted"_s, summary->isVisible() && summary->height() > 0 && count > 12);
        // Two lines at most, beside the buttons: not cut off in any language.
        check(u"page_one_summary_whole"_s, !summary->property("truncated").toBool());
    } else {
        check(u"page_one_summary_painted"_s, false);
    }
    // The keys to open it by, all of them inside their card in any language.
    auto* activation = visualNamed(window->contentItem(), u"onboardingActivationChoice"_s);
    check(u"activation_choice_fits"_s,
        activation && activation->implicitWidth() <= activation->parentItem()->width() + 0.5);
    check(u"next_button"_s, navigate(u"onboardingNext"_s));
    check(u"page_two_groups"_s, setup->page() == 1 && !visible(u"onboardingSearch"_s) && !visible(u"onboardingActivation"_s)
        && visible(u"onboardingClipboard"_s) && visible(u"onboardingCapture"_s));
    for (const QString& name : {u"onboardingClipboardToggle"_s, u"onboardingCaptureToggle"_s}) {
        auto* toggle = visualNamed(window->contentItem(), name);
        check(name + u"_visible"_s, toggle && toggle->isVisible() && toggle->width() >= toggle->implicitWidth()
            && toggle->width() > 0 && toggle->height() > 0);
    }
    check(u"next_does_not_start_runtime"_s, !setup->committed() && !launcherWindow());
    check(u"second_page_screenshot"_s, saveGrab(window, out.filePath(u"onboarding-page2.png"_s)));
    writeTree(window, out.filePath(u"onboarding-page2.tree.txt"_s));
    check(u"previous_button"_s, navigate(u"onboardingPrevious"_s));
    check(u"back_to_page_one"_s, setup->page() == 0 && visible(u"onboardingSearch"_s));

    // Real empty-profile startup is inspected without starting its default
    // disk scan or enabling any global feature on the test machine.
    if (action == u"fresh") {
        for (int pass = 0; pass < 8; ++pass) {
            check(u"rapid_next_%1"_s.arg(pass), navigate(u"onboardingNext"_s) && setup->page() == 1);
            check(u"rapid_back_%1"_s.arg(pass), navigate(u"onboardingPrevious"_s) && setup->page() == 0);
        }
        Settings loaded;
        loaded.load();
        check(u"fresh_profile_still_pending"_s, !loaded.onboardingComplete);
        report.insert(u"checks"_s, checks);
        return passed;
    }

    auto* toggle = visualNamed(window->contentItem(), u"onboardingContentToggle"_s);
    check(u"draft_toggle"_s, toggle && QMetaObject::invokeMethod(toggle, "toggled", Q_ARG(bool, true)));
    Settings draft;
    draft.load();
    check(u"draft_not_saved"_s, !draft.onboardingComplete && !draft.contentIndex && !draft.clipboard);
    {
        // Exercise opt-in persistence through the production controller without
        // recording the user's clipboard. Restore this probe's draft afterwards.
        Onboarding consent(draft);
        consent.setProperty("clipboard", true);
        consent.setProperty("clipboardWinV", true);
        consent.apply();
        Settings optedIn;
        optedIn.load();
        check(u"clipboard_explicit_opt_in_saved"_s, optedIn.clipboard && optedIn.clipboardWinV && optedIn.onboardingComplete);
        check(u"restore_private_draft"_s, draft.saveChecked());
    }
    for (int mode = 0; mode < 3; ++mode) {
        setup->setProperty("activation", mode);
        setup->beginTest();
        const int key = mode == 0 ? Qt::Key_Control : mode == 1 ? Qt::Key_Alt : Qt::Key_Shift;
        for (int tap = 0; tap < 2; ++tap) {
            QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
            QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &press);
            QCoreApplication::sendEvent(window, &release);
        }
        check(u"double_tap_test_%1"_s.arg(mode), !setup->testing() && !setup->testMessage().isEmpty());
    }

    std::vector<int> freeKeys;
    for (int number = 24; number >= 13 && freeKeys.size() < 2; --number) {
        if (::RegisterHotKey(nullptr, 0x7351, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, VK_F1 + number - 1)) {
            ::UnregisterHotKey(nullptr, 0x7351);
            freeKeys.push_back(number);
        }
    }
    check(u"isolated_shortcuts_available"_s, freeKeys.size() == 2);
    if (freeKeys.size() != 2) {
        report.insert(u"checks"_s, checks);
        return false;
    }
    const QString launchHotkey = u"Ctrl+Alt+Shift+F%1"_s.arg(freeKeys[0]);
    const QString captureHotkey = u"Ctrl+Alt+Shift+F%1"_s.arg(freeKeys[1]);
    setup->setProperty("activation", 3);
    check(u"invalid_first_page_does_not_advance"_s, navigate(u"onboardingNext"_s)
        && setup->page() == 0 && !setup->message().isEmpty() && !setup->committed());
    setup->setProperty("launchHotkey", launchHotkey);
    setup->beginTest();
    QKeyEvent testKey(QEvent::KeyPress, Qt::Key_F1 + freeKeys[0] - 1, Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier);
    QCoreApplication::sendEvent(window, &testKey);
    check(u"local_shortcut_test"_s, !setup->testing() && !setup->testMessage().isEmpty());

    check(u"next_with_choices"_s, navigate(u"onboardingNext"_s) && setup->page() == 1);
    {
        Settings uncommitted;
        uncommitted.load();
        check(u"next_keeps_choices_in_draft"_s, !uncommitted.onboardingComplete && !uncommitted.contentIndex
            && uncommitted.hotkey.isEmpty() && !launcherWindow());
    }
    setup->setProperty("clipboard", true);
    setup->setProperty("clipboardWinV", true);
    setup->setProperty("capture", true);
    setup->setProperty("captureHotkey", captureHotkey);
    setup->beginTest(true);
    setup->setRecording(true);
    check(u"back_preserves_all_choices"_s, navigate(u"onboardingPrevious"_s) && setup->page() == 0
        && setup->property("contentIndex").toBool() && setup->property("launchHotkey").toString() == launchHotkey
        && setup->property("clipboard").toBool() && setup->property("clipboardWinV").toBool()
        && setup->property("capture").toBool() && setup->property("captureHotkey").toString() == captureHotkey);
    check(u"navigation_releases_key_capture"_s, !setup->testing() && !setup->recording());
    // The window is as tall as its taller step with everything on it: nothing is scrolled.
    const auto wholeStepShown = [&] {
        const auto* scroll = qobject_cast<QQuickItem*>(visualNamed(window->contentItem(), u"onboardingScroll"_s));
        return scroll && !scroll->property("interactive").toBool()
            && scroll->property("contentHeight").toDouble() <= scroll->height() + 0.5;
    };
    check(u"first_page_needs_no_scrolling"_s, wholeStepShown());
    check(u"first_page_choices_screenshot"_s, saveGrab(window, out.filePath(u"onboarding-page1-choices.png"_s)));
    check(u"return_to_page_two"_s, navigate(u"onboardingNext"_s) && setup->page() == 1);
    setup->setProperty("clipboard", false); // layout/consent tests never record the user's clipboard
    setup->setProperty("clipboardWinV", false);

    // An enabled screenshot without a shortcut must keep the draft open.
    setup->setProperty("captureHotkey", QString());
    auto* start = visualNamed(window->contentItem(), u"onboardingStart"_s);
    QMetaObject::invokeMethod(start, "clicked");
    check(u"invalid_shortcut_stays_in_guide"_s, !setup->committed() && !setup->message().isEmpty() && !launcherWindow());
    setup->setProperty("captureHotkey", launchHotkey);
    QMetaObject::invokeMethod(start, "clicked");
    check(u"duplicate_shortcuts_rejected"_s, !setup->committed() && !setup->message().isEmpty());
    setup->setProperty("captureHotkey", captureHotkey);
    setup->beginTest(true);
    QKeyEvent captureKey(QEvent::KeyPress, Qt::Key_F1 + freeKeys[1] - 1, Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier);
    QCoreApplication::sendEvent(window, &captureKey);
    check(u"local_capture_shortcut_test"_s, !setup->testing() && !setup->testMessage().isEmpty());
    setup->setProperty("launchHotkey", QString());
    QMetaObject::invokeMethod(start, "clicked");
    settle(window);
    check(u"final_validation_returns_to_first_page"_s, setup->page() == 0 && !setup->committed()
        && !setup->message().isEmpty() && visible(u"onboardingActivation"_s));
    setup->setProperty("launchHotkey", launchHotkey);
    check(u"repair_first_page_and_continue"_s, navigate(u"onboardingNext"_s) && setup->page() == 1
        && setup->property("captureHotkey").toString() == captureHotkey);
    const bool capturing = action == u"capture" || action == u"offline" || action == u"incompatible" || action == u"retry";
    setup->setProperty("capture", capturing);
    {
        QTemporaryDir blocked;
        const QString originalProfile = Settings::profile();
        Settings::useProfile(blocked.path());
        const auto restore = qScopeGuard([&] { Settings::useProfile(originalProfile); });
        check(u"blocked_settings_fixture"_s, blocked.isValid() && QDir().mkpath(Settings::filePath()));
        QMetaObject::invokeMethod(start, "clicked");
        check(u"save_failure_keeps_guide_and_draft"_s, !setup->committed() && !setup->message().isEmpty()
            && !launcherWindow() && setup->property("contentIndex").toBool());
    }
    settle(window);
    check(u"save_error_screenshot"_s, saveGrab(window, out.filePath(u"onboarding-save-error.png"_s)));
    setup->setProperty("contentIndex", false);
    setup->setProperty("contentIndex", true);

    setup->setProperty("clipboard", true);
    setup->setProperty("clipboardWinV", true);
    setup->setProperty("capture", true);
    settle(window);
    check(u"second_page_needs_no_scrolling"_s, wholeStepShown());
    // A screen with less room than that: a shorter window, whose step scrolls.
    const QVariant room = window->property("roomHeight");
    const int shortRoom = 400;
    window->setProperty("roomHeight", shortRoom);
    settle(window);
    check(u"short_screen_gets_short_window"_s, window->height() == shortRoom);
    auto* flick = qobject_cast<QQuickItem*>(visualNamed(window->contentItem(), u"onboardingScroll"_s));
    if (flick)
        flick->setProperty("contentY", std::max(0.0, flick->property("contentHeight").toDouble() - flick->height()));
    settle(window);
    auto* capture = qobject_cast<QQuickItem*>(visualNamed(window->contentItem(), u"onboardingCapture"_s));
    check(u"last_feature_reachable_at_minimum_size"_s, capture && flick
        && capture->mapToItem(flick, QPointF(0, capture->height())).y() <= flick->height() + 1);
    check(u"compact_screenshot"_s, saveGrab(window, out.filePath(u"onboarding-compact.png"_s)));
    window->setProperty("roomHeight", room);
    if (flick) flick->setProperty("contentY", 0);
    settle(window);
    check(u"window_back_to_its_size"_s, window->size() == guideSize);
    check(u"choices_screenshot"_s, saveGrab(window, out.filePath(u"onboarding-choices.png"_s)));
    setup->setProperty("clipboard", false);
    setup->setProperty("clipboardWinV", false);
    setup->setProperty("capture", capturing);
    if (action == u"later")
        check(u"later_from_first_page"_s, navigate(u"onboardingPrevious"_s) && setup->page() == 0);

    const QString button = action == u"later" ? u"onboardingLater"_s : u"onboardingStart"_s;
    QMetaObject::invokeMethod(visualNamed(window->contentItem(), button), "clicked");
    if (capturing) {
        QElapsedTimer waiting;
        waiting.start();
        bool permissionSeen = false;
        bool retried = false;
        while (waiting.elapsed() < 30000) {
            pump(20);
            // Turning the screenshot on was the yes: no question over the setup.
            for (QObject* asked : window->findChildren<QObject*>()) {
                if (asked->objectName() == u"pluginDialogCard" && asked->property("visible").toBool())
                    permissionSeen = true;
            }
            if (setup->canRetry() && action == u"retry" && !retried) {
                check(u"offline_before_retry"_s, true);
                // Keep Windows' Unicode environment: qgetenv/qputenv would
                // lose the Chinese characters in this workspace's fixture path.
                _wputenv_s(L"WINSHUN_PLUGIN_INDEX", qEnvironmentVariable("WINSHUN_ONBOARDING_RETRY_INDEX").toStdWString().c_str());
                QMetaObject::invokeMethod(visualNamed(window->contentItem(), u"onboardingRetry"_s), "clicked");
                retried = true;
                continue;
            }
            if (setup->captureReady() || setup->canRetry())
                break;
        }
        check(u"capture_committed"_s, setup->committed());
        const bool accepted = action == u"capture" || action == u"retry";
        check(u"no_second_permission_question"_s, !permissionSeen);
        check(u"capture_expected_state"_s, accepted ? setup->captureReady() : setup->canRetry());
        QSettings captureIni(Settings::dataDir() + u"/plugins/winshun.capture.data/capture.ini"_s, QSettings::IniFormat);
        check(u"capture_shortcut_saved"_s, captureIni.value(u"Capture/Hotkey"_s).toString() == captureHotkey);
        check(u"printscreen_unchanged"_s, !captureIni.value(u"Capture/PrintScreen"_s, true).toBool());
        if (accepted) {
            bool registered = false;
            QElapsedTimer waitingForKey;
            waitingForKey.start();
            while (waitingForKey.elapsed() < 5000) {
                if (::RegisterHotKey(nullptr, 0x7351, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, VK_F1 + freeKeys[1] - 1))
                    ::UnregisterHotKey(nullptr, 0x7351);
                else {
                    registered = ::GetLastError() == ERROR_HOTKEY_ALREADY_REGISTERED;
                    break;
                }
                pump(20);
            }
            check(u"capture_shortcut_registered_by_real_component"_s, registered);
        }
        report.insert(u"capture_message"_s, setup->message());
        settle(window);
        check(u"capture_status_screenshot"_s, saveGrab(window, out.filePath(u"onboarding-capture.png"_s)));
        QMetaObject::invokeMethod(visualNamed(window->contentItem(), setup->captureReady() ? u"onboardingStart"_s : u"onboardingLater"_s), "clicked");
    }
    pump(150);
    check(u"guide_closes_after_completion"_s, !guideWindow());
    check(u"runtime_created_after_confirmation"_s, launcherWindow());
    check(u"launcher_visible_after_setup"_s, launcherWindow() && launcherWindow()->isVisible());
    Settings saved;
    saved.load();
    check(u"completion_saved"_s, saved.onboardingComplete);
    check(u"index_choice_saved"_s, saved.contentIndex == (action != u"later"));
    check(u"no_clipboard_without_opt_in"_s, !saved.clipboard && !saved.clipboardWinV);
    check(u"capture_pending_saved"_s, saved.onboardingCapturePending == (capturing && action != u"capture" && action != u"retry"));
    check(u"activation_choice_saved"_s, action == u"later" ? saved.doubleCtrl && saved.doubleTapKey == u"ctrl"
        : !saved.doubleCtrl && saved.hotkey == launchHotkey);
    report.insert(u"checks"_s, checks);
    return passed;
}

// Production App, launcher, settings model and plugin installation on the
// runtime probe's isolated profile. Opens no browser and uses no user data.
// --ws-plugin-check <ws.exe> (GitHub #251): the real ws.exe against this App
// over a pipe of the probe's own, through everything between: the server,
// the tools kept for ws, PluginCommands, the 插件 page and its dialogs. What
// the user would click is answered here through the dialog's own accept and
// reject. The library is a list and two packages made beside the report
// (wsPluginFixture, before the App starts).
const QString kWsPluginPipe = u"WinShun.Probe.WsPlugin.%1"_s.arg(QCoreApplication::applicationPid());

QByteArray probePluginManifest(const QString& id, const QString& version, bool program = false)
{
    QJsonObject o {{u"manifest"_s, 1}, {u"id"_s, id}, {u"name"_s, QJsonObject {{u"zh"_s, u"探针插件"_s}, {u"en"_s, u"Probe plugin"_s}}},
        {u"version"_s, version}, {u"permissions"_s, QJsonArray {u"network"_s}},
        {u"commands"_s, QJsonArray {QJsonObject {{u"id"_s, u"list"_s}, {u"keyword"_s, u"zzprobe"_s}, {u"title"_s, u"List"_s},
                            {u"run"_s, QJsonObject {{u"items"_s, QJsonArray {QJsonObject {{u"id"_s, u"a"_s}, {u"title"_s, u"Alpha"_s}}}}}}}}}};
    if (program) { // a program of its own: the library lists it as nobody's review
        o.insert(u"runtime"_s, QJsonObject {{u"mode"_s, u"once"_s}, {u"program"_s, u"probe.exe"_s}});
        o.insert(u"minWinShun"_s, u"0.22.0"_s);
        QJsonArray commands = o.value(u"commands"_s).toArray();
        QJsonObject command = commands[0].toObject();
        command.remove(u"run"_s);
        commands[0] = command;
        o.insert(u"commands"_s, commands);
    }
    return QJsonDocument(o).toJson();
}

bool wsPluginFixture(const QDir& out)
{
    const auto package = [&](const QString& id, const QString& review, bool program) -> QJsonObject {
        mz_zip_archive zip {};
        if (!mz_zip_writer_init_heap(&zip, 0, 0))
            return {};
        const QByteArray manifest = probePluginManifest(id, u"1.0.0"_s, program);
        bool ok = mz_zip_writer_add_mem(&zip, "plugin.json", manifest.constData(), static_cast<size_t>(manifest.size()), MZ_DEFAULT_LEVEL);
        if (program)
            ok = ok && mz_zip_writer_add_mem(&zip, "probe.exe", "MZ", 2, MZ_DEFAULT_LEVEL);
        void* buffer = nullptr;
        size_t size = 0;
        ok = ok && mz_zip_writer_finalize_heap_archive(&zip, &buffer, &size);
        mz_zip_writer_end(&zip);
        if (!ok)
            return {};
        const QByteArray bytes(static_cast<const char*>(buffer), static_cast<qsizetype>(size));
        mz_free(buffer);
        const QString name = id + u"-1.0.0.wsplugin"_s;
        QFile file(out.filePath(name));
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size())
            return {};
        QJsonObject entry {{u"id"_s, id}, {u"name"_s, QJsonObject {{u"zh"_s, u"探针插件"_s}}}, {u"version"_s, u"1.0.0"_s},
            {u"url"_s, name}, {u"sha256"_s, QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex())},
            {u"size"_s, bytes.size()}, {u"review"_s, review}, {u"permissions"_s, QJsonArray {u"network"_s}}};
        if (program)
            entry.insert(u"runtime"_s, QJsonObject {{u"mode"_s, u"once"_s}, {u"program"_s, u"probe.exe"_s}});
        return entry;
    };
    const QJsonObject listed = package(u"probe.listed"_s, u"reviewed"_s, false);
    const QJsonObject native = package(u"probe.native"_s, u"unreviewed-native"_s, true);
    if (listed.isEmpty() || native.isEmpty())
        return false;
    QFile index(out.filePath(u"ws-plugin-index.json"_s));
    if (!index.open(QIODevice::WriteOnly)
        || index.write(QJsonDocument(QJsonObject {{u"schema"_s, 1}, {u"plugins"_s, QJsonArray {listed, native}}}).toJson()) <= 0)
        return false;
    _wputenv_s(L"WINSHUN_PLUGIN_INDEX", QDir::toNativeSeparators(index.fileName()).toStdWString().c_str());
    QSettings settings(Settings::filePath(), QSettings::IniFormat);
    settings.setValue(u"Mcp/Enabled"_s, true); // the connection ws shares with AI clients
    settings.sync();
    return settings.status() == QSettings::NoError;
}

bool probeWsPlugin(App& app, const QStringList& args, const QDir& out, QJsonObject& report)
{
    Q_UNUSED(app);
    QJsonObject checks;
    QJsonArray runs;
    bool passed = true;
    const auto check = [&](bool ok, const QString& key) {
        checks.insert(key, ok);
        if (!ok) { qWarning().noquote() << "ws plugin:" << key; passed = false; }
        return ok;
    };
    const auto finish = qScopeGuard([&] { report.insert(u"ws_plugin"_s, QJsonObject {{u"checks"_s, checks}, {u"runs"_s, runs}, {u"passed"_s, passed}}); });
    const QString wsExe = valueAfter(args, u"--ws-plugin-check");
    if (!check(QFileInfo::exists(wsExe), u"ws_exe_given"_s))
        return false;

    struct Ran {
        int code = -1;
        QString out;
        QString err;
    };
    // ws as a person or an agent runs it, this App answering meanwhile.
    const auto ws = [&](const QStringList& words) {
        QProcess process;
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert(u"WS_SETTINGS"_s, QDir::toNativeSeparators(Settings::filePath()));
        environment.insert(u"WS_LANG"_s, u"zh"_s);
        environment.insert(u"WS_ENCODING"_s, u"utf8"_s);
        environment.remove(u"QT_QPA_PLATFORM"_s);
        process.setProcessEnvironment(environment);
        process.start(wsExe, QStringList {u"--pipe"_s, kWsPluginPipe, u"--no-start"_s, u"plugin"_s} + words);
        QElapsedTimer timer;
        timer.start();
        while (process.state() != QProcess::NotRunning && timer.elapsed() < 60000)
            pump(20);
        Ran ran;
        if (process.state() != QProcess::NotRunning)
            process.kill();
        else
            ran.code = process.exitCode();
        ran.out = QString::fromUtf8(process.readAllStandardOutput());
        ran.err = QString::fromUtf8(process.readAllStandardError());
        runs.push_back(QJsonObject {{u"ws"_s, words.join(u' ')}, {u"code"_s, ran.code}, {u"out"_s, ran.out}, {u"err"_s, ran.err}});
        return ran;
    };
    const auto stateOf = [&](const QString& id) -> QString {
        const Ran listed = ws({u"list"_s, u"--json"_s});
        for (const QJsonValue plugin : QJsonDocument::fromJson(listed.out.toUtf8()).array()) {
            if (plugin.toObject().value(u"id"_s).toString() == id)
                return plugin.toObject().value(u"version"_s).toString() + u' ' + plugin.toObject().value(u"state"_s).toString();
        }
        return listed.code == 0 ? u"absent"_s : u"list failed"_s;
    };
    QQuickWindow* window = nullptr;
    const auto settingsWindow = [&]() -> QQuickWindow* {
        for (auto* candidate : QGuiApplication::allWindows()) {
            if (candidate->property("editor").value<SettingsEditor*>())
                return qobject_cast<QQuickWindow*>(candidate);
        }
        return nullptr;
    };
    // The page's question, as it stands over the settings window: its kind while it is up.
    const auto question = [&]() -> QQuickItem* {
        window = settingsWindow();
        if (!window || !window->isVisible())
            return nullptr;
        settle(window, 2);
        // Above its card: the dialog itself (its content is loaded on demand).
        QQuickItem* dialog = visualNamed(window->contentItem(), u"pluginDialogCard"_s);
        while (dialog && !dialog->property("kind").isValid())
            dialog = dialog->parentItem();
        return dialog && dialog->property("open").toBool() ? dialog : nullptr;
    };
    const auto questionKind = [&] {
        QQuickItem* dialog = question();
        return dialog ? dialog->property("kind").toString() : QString();
    };
    const auto answer = [&](bool yes) {
        QQuickItem* dialog = question();
        if (!dialog)
            return false;
        const bool called = yes ? QMetaObject::invokeMethod(dialog, "accept", Q_ARG(QVariant, QVariant(false)))
                                : QMetaObject::invokeMethod(dialog, "reject");
        pump(300);
        return called;
    };
    const QString userDir = Settings::dataDir() + u"/plugins"_s;
    const QString source = out.filePath(u"ws-plugin-src"_s);
    const auto writeSource = [&](const QString& version) {
        QDir().mkpath(source);
        QFile file(source + u"/plugin.json"_s);
        return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(probePluginManifest(u"probe.hello"_s, version)) > 0;
    };

    // A folder of one's own: installed at once, off, and no window comes up for it.
    check(ws({u"list"_s}).code <= 1, u"list_answers"_s); // 1: a build folder without the plugins that come with Win顺
    check(writeSource(u"1.0.0"_s), u"source_written"_s);
    Ran ran = ws({u"install"_s, QDir::toNativeSeparators(source)});
    check(ran.code == 0 && ran.out.contains(u"ws plugin enable probe.hello"_s), u"install_folder_done"_s);
    check(QFileInfo::exists(userDir + u"/probe.hello/plugin.json"_s), u"install_folder_in_place"_s);
    check(stateOf(u"probe.hello"_s) == u"1.0.0 off", u"installed_is_off"_s);
    check(!settingsWindow() || !settingsWindow()->isVisible(), u"install_folder_shows_no_window"_s);

    // Turned on for the first time: the user's to answer, in the settings window.
    ran = ws({u"enable"_s, u"probe.hello"_s});
    check(ran.code == 1, u"enable_first_time_asks"_s);
    check(questionKind() == u"permissions", u"permission_dialog_up"_s);
    check(window && saveGrab(window, out.filePath(u"ws-plugin-permissions.png"_s)), u"permission_screenshot"_s);
    check(stateOf(u"probe.hello"_s) == u"1.0.0 off", u"off_until_answered"_s);
    check(answer(false) && stateOf(u"probe.hello"_s) == u"1.0.0 off", u"declined_stays_off"_s);
    check(ws({u"enable"_s, u"probe.hello"_s}).code == 1 && questionKind() == u"permissions", u"asks_again_after_no"_s);
    check(answer(true) && stateOf(u"probe.hello"_s) == u"1.0.0 on", u"agreed_turns_on"_s);
    check(ws({u"enable"_s, u"probe.hello"_s}).code == 0 && questionKind().isEmpty(), u"enable_again_asks_nothing"_s);

    // The loop of someone writing a plugin: changed, installed again, still on.
    check(writeSource(u"1.1.0"_s), u"source_changed"_s);
    ran = ws({u"install"_s, QDir::toNativeSeparators(source)});
    check(ran.code == 0 && questionKind().isEmpty(), u"reinstall_done_unasked"_s);
    check(stateOf(u"probe.hello"_s) == u"1.1.0 on", u"reinstall_stays_on"_s);
    check(ws({u"disable"_s, u"probe.hello"_s}).code == 0 && stateOf(u"probe.hello"_s) == u"1.1.0 off", u"disable"_s);
    check(ws({u"enable"_s, u"probe.hello"_s}).code == 0 && stateOf(u"probe.hello"_s) == u"1.1.0 on", u"enable_once_agreed_unasked"_s);

    // The library: found, installed on its page; a package nobody reviewed is asked about.
    ran = ws({u"search"_s, u"probe"_s});
    check(ran.code == 0 && ran.out.contains(u"probe.listed"_s) && ran.out.contains(u"probe.native"_s), u"search_lists_library"_s);
    ran = ws({u"install"_s, u"probe.listed"_s});
    check(ran.code == 0 && QFileInfo::exists(userDir + u"/probe.listed/plugin.json"_s), u"install_listed_done"_s);
    check(stateOf(u"probe.listed"_s) == u"1.0.0 off", u"listed_is_off"_s);
    check(ws({u"install"_s, u"probe.listed"_s}).code == 0, u"install_listed_again_is_done"_s);
    ran = ws({u"install"_s, u"probe.native"_s});
    check(ran.code == 1 && questionKind() == u"install", u"unreviewed_package_asks"_s);
    check(window && saveGrab(window, out.filePath(u"ws-plugin-unreviewed.png"_s)), u"unreviewed_screenshot"_s);
    check(answer(false) && !QFileInfo::exists(userDir + u"/probe.native"_s), u"unreviewed_declined_not_installed"_s);
    check(ws({u"install"_s, u"probe.absent"_s}).code == 7, u"unknown_id_fails"_s);

    // Removing: always the user's to answer.
    ran = ws({u"remove"_s, u"probe.hello"_s});
    check(ran.code == 1 && questionKind() == u"uninstall", u"remove_asks"_s);
    check(window && saveGrab(window, out.filePath(u"ws-plugin-remove.png"_s)), u"remove_screenshot"_s);
    check(QFileInfo::exists(userDir + u"/probe.hello/plugin.json"_s), u"there_until_answered"_s);
    check(answer(true) && !QFileInfo::exists(userDir + u"/probe.hello"_s), u"confirmed_removes"_s);
    check(stateOf(u"probe.hello"_s) == u"absent", u"removed_is_gone"_s);
    check(ws({u"enable"_s, u"probe.hello"_s}).code == 6, u"gone_is_not_found"_s);
    if (QQuickWindow* shown = settingsWindow()) { // put away as the user would
        shown->close();
        pump(300);
    }
    // The cards the list made again (a plugin came, went, changed) were left
    // to deleteLater, which nothing runs here: this probe has no event loop,
    // only pump(). Left alive, a card would outlive the theme at the App's
    // end, and the glyph of its switch, its font's family then empty
    // (Toggle.qml), has Qt look for its default "MS Sans Serif": a
    // DirectWrite warning that is this probe's, not the App's.
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    return passed;
}

bool captureProbeKeyFree(const QString& shortcut)
{
    UINT modifiers = 0, vk = 0;
    if (!MessageWindow::parseHotkey(shortcut, &modifiers, &vk)) return false;
    if (!::RegisterHotKey(nullptr, 0x7119, modifiers, vk)) return false;
    ::UnregisterHotKey(nullptr, 0x7119);
    return true;
}

// The probe's foreground fixture stands for a game: the presses of one key it
// hears are counted (not its repeats), which is all a game would get of it.
struct CaptureProbeKeys {
    WNDPROC original = nullptr;
    UINT vk = 0;
    std::atomic<int> presses {0};
};

CaptureProbeKeys captureProbeKeys;

LRESULT CALLBACK captureProbeKeyProc(HWND window, UINT message, WPARAM w, LPARAM l)
{
    if ((message == WM_KEYDOWN || message == WM_SYSKEYDOWN) && w == captureProbeKeys.vk && !(l & (1 << 30)))
        ++captureProbeKeys.presses;
    return ::CallWindowProcW(captureProbeKeys.original, window, message, w, l);
}

// Exercise the real App -> plugin host -> capture process path, with keyboard
// input confined to an owned foreground fixture and the plugin's own overlay.
bool probeCaptureHotkeys(App& app, const QString& original, const QDir& out, QJsonObject& report)
{
    QJsonObject checks;
    bool passed = true;
    const auto check = [&](bool ok, const QString& name) {
        checks.insert(name, ok);
        report.insert(u"capture_hotkey_checks"_s, checks);
        if (!ok) { qWarning().noquote() << "capture hotkeys:" << name; passed = false; }
        return ok;
    };
    const auto wait = [&](const auto& condition) {
        QElapsedTimer timer; timer.start();
        while (!condition() && timer.elapsed() < 8000) pump(20);
        return condition();
    };
    app.showSettings();
    pump(100);
    SettingsEditor* editor = nullptr;
    for (auto* window : QGuiApplication::allWindows()) {
        if (auto* found = window->property("editor").value<SettingsEditor*>()) {
            editor = found;
            window->hide();
            break;
        }
    }
    if (!check(editor != nullptr, u"settings_model"_s)) return false;
    editor->plugins()->setDeveloperMode(true);
    const HWND previous = ::GetForegroundWindow();
    const HWND fixture = ::CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"WinShun issue 183 keyboard fixture",
        WS_OVERLAPPEDWINDOW, 80, 80, 640, 400, nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    if (!check(fixture != nullptr, u"owned_foreground_fixture"_s)) return false;
    ::ShowWindow(fixture, SW_SHOWMAXIMIZED);
    const auto cleanup = qScopeGuard([&] {
        ::DestroyWindow(fixture);
        if (previous && ::IsWindow(previous)) ::SetForegroundWindow(previous);
    });
    const auto captureWindow = [&]() -> HWND {
        HWND found = nullptr;
        const QString root = QDir::toNativeSeparators(Settings::profile() + u"/plugins/winshun.capture/"_s);
        while ((found = ::FindWindowExW(HWND_MESSAGE, found, L"WinShun.Capture.Messages", nullptr))) {
            DWORD pid = 0; ::GetWindowThreadProcessId(found, &pid);
            win32::UniqueHandle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
            wchar_t path[32768]; DWORD size = DWORD(std::size(path));
            if (process.valid() && ::QueryFullProcessImageNameW(process.get(), 0, path, &size)
                && QString::fromWCharArray(path, size).startsWith(root, Qt::CaseInsensitive)) return found;
        }
        return nullptr;
    };
    const auto windowOf = [&](bool settings) -> HWND {
        DWORD pid = 0; ::GetWindowThreadProcessId(captureWindow(), &pid);
        struct Find { DWORD pid; bool settings; HWND found = nullptr; } find {pid, settings};
        ::EnumWindows([](HWND window, LPARAM data) -> BOOL {
            auto& f = *reinterpret_cast<Find*>(data);
            DWORD owner = 0; ::GetWindowThreadProcessId(window, &owner);
            if (!f.pid || owner != f.pid || !::IsWindowVisible(window)) return TRUE;
            wchar_t text[256]; ::GetWindowTextW(window, text, int(std::size(text)));
            const QString title = QString::fromWCharArray(text);
            const bool isSettings = title.contains(u"截图设置") || title.contains(u"Screenshot settings", Qt::CaseInsensitive);
            if (f.settings ? isSettings : !isSettings && (title.startsWith(u"截图") || title.startsWith(u"Screenshot"))) {
                f.found = window; return FALSE;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&find));
        return find.found;
    };
    const auto keyEvent = [](WORD vk, bool up) {
        INPUT input {}; input.type = INPUT_KEYBOARD; input.ki.wVk = vk;
        input.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
        return ::SendInput(1, &input, sizeof input) == 1;
    };
    const auto finish = [&](const QString& name, const QElapsedTimer& since, qint64* duration, QWindow* search = nullptr) {
        if (!check(wait([&] { return windowOf(false) != nullptr; }), name + u"_overlay")) return false;
        const qint64 elapsed = since.elapsed();
        if (duration)
            *duration = elapsed;
        report.insert(name + u"_overlay_ms", elapsed);
        if (search)
            check(!search->isVisible(), u"search_hidden_before_overlay"_s);
        const HWND overlay = windowOf(false);
        check(wait([&] { return ::GetForegroundWindow() == overlay; }), name + u"_focus");
        if (::GetForegroundWindow() != overlay) return false;
        if (name == u"after_settings")
            // Capture windows exclude themselves from screen capture. This
            // records the fixture behind it, not proof of the overlay's pixels.
            QGuiApplication::primaryScreen()->grabWindow(WId(overlay)).save(out.filePath(u"foreground-fixture.png"_s));
        keyEvent(VK_ESCAPE, false); keyEvent(VK_ESCAPE, true);
        return check(wait([&] { return !windowOf(false); }), name + u"_cancel");
    };
    const auto fire = [&](const QString& shortcut, const QString& name, qint64* duration = nullptr) {
        ::SetForegroundWindow(fixture);
        pump(100);
        if (!check(::GetForegroundWindow() == fixture, name + u"_foreground")) return false;
        UINT modifiers = 0, vk = 0;
        MessageWindow::parseHotkey(shortcut, &modifiers, &vk);
        const std::pair<UINT, WORD> modifierKeys[] {{MOD_CONTROL, VK_CONTROL}, {MOD_ALT, VK_MENU},
            {MOD_SHIFT, VK_SHIFT}, {MOD_WIN, VK_LWIN}};
        for (const auto& [flag, key] : modifierKeys) if (modifiers & flag) keyEvent(key, false);
        QElapsedTimer since;
        since.start();
        const bool sent = keyEvent(WORD(vk), false);
        pump(30);
        keyEvent(WORD(vk), true);
        for (auto it = std::rbegin(modifierKeys); it != std::rend(modifierKeys); ++it)
            if (modifiers & it->first) keyEvent(it->second, true);
        return check(sent, name + u"_sent") && finish(name, since, duration);
    };
    if (!check(wait([&] { return captureWindow() && !captureProbeKeyFree(original); }), u"registered_at_startup"_s)) return false;
    pump(500); // older plugins briefly expose an overlay while warming it
    if (!check(wait([&] { return !windowOf(false); }), u"idle_overlay_hidden"_s)) return false;
    const auto integrityOf = [](HANDLE process) -> DWORD {
        HANDLE raw = nullptr;
        if (!::OpenProcessToken(process, TOKEN_QUERY, &raw)) return 0;
        win32::UniqueHandle token(raw);
        alignas(TOKEN_MANDATORY_LABEL) BYTE buffer[128]; DWORD size = 0;
        if (!::GetTokenInformation(token.get(), TokenIntegrityLevel, buffer, sizeof buffer, &size)) return 0;
        const PSID sid = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buffer)->Label.Sid;
        return *::GetSidSubAuthority(sid, *::GetSidSubAuthorityCount(sid) - 1);
    };
    DWORD pid = 0; ::GetWindowThreadProcessId(captureWindow(), &pid);
    win32::UniqueHandle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    report.insert(u"host_integrity_rid"_s, int(integrityOf(::GetCurrentProcess())));
    report.insert(u"capture_integrity_rid"_s, int(integrityOf(process.get())));
    // The fixture of higher integrity than the plugin (--strict): as an
    // administrator's game is for a plugin without those rights.
    const bool outranked = integrityOf(process.get()) < integrityOf(::GetCurrentProcess());
    if (!fire(original, u"before_settings"_s)) return false;
    editor->plugins()->showSettings(u"winshun.capture"_s);
    if (!check(wait([&] { return windowOf(true) != nullptr; }), u"open_capture_settings"_s)) return false;
    ::PostMessageW(windowOf(true), WM_CLOSE, 0, 0);
    check(wait([&] { return !windowOf(true); }), u"close_capture_settings"_s);
    if (!fire(original, u"after_settings"_s)) return false;
    editor->plugins()->setEnabled(u"winshun.capture"_s, false);
    check(wait([&] { return captureProbeKeyFree(original); }), u"disable_releases_shortcut"_s);
    check(wait([&] { return !captureWindow(); }), u"disabled_process_exits"_s);
    const QString rebound = u"Ctrl+Alt+Shift+F23"_s;
    if (!check(captureProbeKeyFree(rebound), u"rebound_shortcut_available"_s)) return false;
    {
        QSettings config(Settings::profile() + u"/plugins/winshun.capture.data/capture.ini"_s, QSettings::IniFormat);
        config.setValue(u"Capture/Hotkey"_s, rebound); config.sync();
    }
    editor->plugins()->setEnabled(u"winshun.capture"_s, true);
    check(wait([&] { return captureWindow() && !captureProbeKeyFree(rebound); }), u"reenable_registers_rebound"_s);
    check(captureProbeKeyFree(original), u"old_shortcut_released"_s);
    fire(rebound, u"rebound"_s);
    editor->plugins()->setEnabled(u"winshun.capture"_s, false);
    check(wait([&] { return captureProbeKeyFree(rebound); }), u"final_release"_s);
    // 不响应: over a program in full screen the key is not held at all (that
    // program gets it), and is again once it no longer fills the screen. No
    // key is sent: whether another may register it tells who holds it.
    {
        QSettings config(Settings::profile() + u"/plugins/winshun.capture.data/capture.ini"_s, QSettings::IniFormat);
        config.setValue(u"Capture/GuardedKeys"_s, 2); config.sync();
    }
    editor->plugins()->setEnabled(u"winshun.capture"_s, true);
    ::SetForegroundWindow(fixture);
    check(wait([&] { return captureWindow() && !captureProbeKeyFree(rebound); }), u"ignore_holds_key_over_a_window"_s);
    // The fixture as a game: a program filling its monitor, or a window again.
    const auto coverMonitor = [&](bool full) {
        if (full) {
            MONITORINFO monitor {sizeof monitor};
            ::GetMonitorInfoW(::MonitorFromWindow(fixture, MONITOR_DEFAULTTONEAREST), &monitor);
            const RECT& all = monitor.rcMonitor;
            ::ShowWindow(fixture, SW_RESTORE);
            ::SetWindowLongPtrW(fixture, GWL_STYLE, WS_POPUP | WS_VISIBLE);
            ::SetWindowPos(fixture, nullptr, all.left, all.top, all.right - all.left, all.bottom - all.top,
                SWP_NOZORDER | SWP_FRAMECHANGED);
            ::SetForegroundWindow(fixture);
            pump(100);
        } else {
            ::SetWindowLongPtrW(fixture, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
            ::SetWindowPos(fixture, nullptr, 80, 80, 640, 400, SWP_NOZORDER | SWP_FRAMECHANGED);
        }
    };
    coverMonitor(true);
    if (check(::GetForegroundWindow() == fixture, u"full_screen_fixture_in_front"_s)) {
        check(wait([&] { return captureProbeKeyFree(rebound); }), u"ignore_lets_key_go_over_full_screen"_s);
        coverMonitor(false);
        check(wait([&] { return !captureProbeKeyFree(rebound); }), u"ignore_holds_key_again"_s);
    }
    editor->plugins()->setEnabled(u"winshun.capture"_s, false);
    check(wait([&] { return captureProbeKeyFree(rebound); }), u"ignore_final_release"_s);
    // 再按一次 (GitHub #676): over a game the key is let go of, so the game
    // hears the first press as it hears every one; that press shows the hint
    // and starts no capture, and the same key again within 1.5 s does. Real
    // keys, sent to the fixture that stands for the game and counts them.
    {
        QSettings config(Settings::profile() + u"/plugins/winshun.capture.data/capture.ini"_s, QSettings::IniFormat);
        config.setValue(u"Capture/GuardedKeys"_s, 1); config.sync();
    }
    editor->plugins()->setEnabled(u"winshun.capture"_s, true);
    UINT reboundModifiers = 0, reboundVk = 0;
    MessageWindow::parseHotkey(rebound, &reboundModifiers, &reboundVk);
    captureProbeKeys.vk = reboundVk;
    captureProbeKeys.original = reinterpret_cast<WNDPROC>(
        ::SetWindowLongPtrW(fixture, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(captureProbeKeyProc)));
    const auto hintShown = [&] {
        struct Find { DWORD pid = 0; bool found = false; } find;
        ::GetWindowThreadProcessId(captureWindow(), &find.pid);
        ::EnumWindows([](HWND window, LPARAM data) -> BOOL {
            auto& f = *reinterpret_cast<Find*>(data);
            DWORD owner = 0; ::GetWindowThreadProcessId(window, &owner);
            if (!f.pid || owner != f.pid || !::IsWindowVisible(window)) return TRUE;
            wchar_t text[256]; ::GetWindowTextW(window, text, int(std::size(text)));
            const QString title = QString::fromWCharArray(text);
            if (title.startsWith(u"再按一次") || title.startsWith(u"Press again", Qt::CaseInsensitive)) {
                f.found = true; return FALSE;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&find));
        return find.found;
    };
    // The chord: modifiers down, the key down `downs` times (a key held down
    // repeats), `gap` ms apart, then everything up.
    const auto pressRebound = [&](int downs, int gap) {
        const std::pair<UINT, WORD> modifierKeys[] {{MOD_CONTROL, VK_CONTROL}, {MOD_ALT, VK_MENU},
            {MOD_SHIFT, VK_SHIFT}, {MOD_WIN, VK_LWIN}};
        for (const auto& [flag, key] : modifierKeys) if (reboundModifiers & flag) keyEvent(key, false);
        bool sent = true;
        for (int i = 0; i < downs; ++i) { sent = keyEvent(WORD(reboundVk), false) && sent; pump(gap); }
        keyEvent(WORD(reboundVk), true);
        for (auto it = std::rbegin(modifierKeys); it != std::rend(modifierKeys); ++it)
            if (reboundModifiers & it->first) keyEvent(it->second, true);
        return sent;
    };
    const auto settleInGame = [&] {
        ::SetForegroundWindow(fixture);
        return wait([&] { return ::GetForegroundWindow() == fixture && captureProbeKeyFree(rebound); });
    };
    ::SetForegroundWindow(fixture);
    check(wait([&] { return captureWindow() && !captureProbeKeyFree(rebound); }), u"again_holds_key_over_a_window"_s);
    coverMonitor(true);
    const bool againInFront = check(::GetForegroundWindow() == fixture, u"again_full_screen_fixture_in_front"_s);
    if (againInFront && outranked) {
        // A program of higher integrity than the plugin (--strict) shows no raw
        // input of the plugin its keys: the key stays held as before (the first
        // press is the hint's, the game does not hear it) and the second captures.
        check(wait([&] { return !captureProbeKeyFree(rebound); }), u"again_keeps_key_over_a_higher_integrity_program"_s);
        const int heard = captureProbeKeys.presses;
        pressRebound(1, 30);
        check(wait(hintShown), u"again_outranked_first_press_shows_hint"_s);
        check(captureProbeKeys.presses == heard, u"again_outranked_first_press_is_the_hints"_s);
        pump(300);
        check(!windowOf(false), u"again_outranked_first_press_starts_no_capture"_s);
        QElapsedTimer since;
        since.start();
        pressRebound(1, 30);
        finish(u"again_outranked_second_press"_s, since, nullptr);
    } else if (againInFront
        && check(wait([&] { return captureProbeKeyFree(rebound); }), u"again_lets_key_go_over_full_screen"_s)) {
        // The first press: the game hears it, the hint is up, nothing is captured.
        int heard = captureProbeKeys.presses;
        check(pressRebound(1, 30), u"again_first_press_sent"_s);
        check(wait([&] { return captureProbeKeys.presses == heard + 1; }), u"again_first_press_reaches_game"_s);
        check(wait(hintShown), u"again_first_press_shows_hint"_s);
        pump(300);
        check(!windowOf(false), u"again_first_press_starts_no_capture"_s);
        // The same key again while the hint is up: the capture (the game hears this press too).
        ++heard;
        QElapsedTimer since;
        since.start();
        check(pressRebound(1, 30), u"again_second_press_sent"_s);
        finish(u"again_second_press"_s, since, nullptr);
        check(captureProbeKeys.presses == heard + 1, u"again_second_press_reaches_game"_s);
        check(!hintShown(), u"again_hint_gone_with_the_capture"_s);
        // Too late for the first: the hint again, no capture.
        settleInGame();
        pressRebound(1, 30);
        check(wait(hintShown), u"again_late_press_shows_hint"_s);
        check(wait([&] { return !hintShown(); }), u"again_hint_goes_by_itself"_s);
        pump(100); // beyond the second press's 1.5 s, whatever the hint's timer did
        pressRebound(1, 30);
        check(wait(hintShown), u"again_press_after_hint_gone_shows_hint_again"_s);
        pump(300);
        check(!windowOf(false), u"again_press_after_hint_gone_starts_no_capture"_s);
        // One press held down repeats; the repeats are not the second press.
        check(wait([&] { return !hintShown(); }), u"again_hint_gone_before_held_key"_s);
        heard = captureProbeKeys.presses;
        pressRebound(6, 60); // 6 downs, 60 ms apart: well inside the hint's 1.5 s
        check(hintShown(), u"again_held_key_shows_hint"_s);
        pump(300);
        check(!windowOf(false), u"again_held_key_is_one_press"_s);
        check(captureProbeKeys.presses == heard + 1, u"again_held_key_reaches_game"_s);
        check(wait([&] { return !hintShown(); }), u"again_hint_gone_after_held_key"_s);
    }
    if (againInFront) {
        // Out of the game the key is held, and the capture is at once.
        coverMonitor(false);
        check(wait([&] { return !captureProbeKeyFree(rebound); }), u"again_holds_key_again_outside_a_game"_s);
        fire(rebound, u"again_outside_a_game"_s);
    }
    captureProbeKeys.vk = 0;
    editor->plugins()->setEnabled(u"winshun.capture"_s, false);
    check(wait([&] { return captureProbeKeyFree(rebound); }), u"again_final_release"_s);
    report.insert(u"capture_hotkey_checks"_s, checks);
    report.insert(u"capture_hotkeys_passed"_s, passed);
    QFile pluginLog(Settings::profile() + u"/plugins.log"_s);
    if (pluginLog.open(QIODevice::ReadOnly)) {
        QFile copy(out.filePath(u"capture-hotkey-plugins.log"_s));
        if (copy.open(QIODevice::WriteOnly)) copy.write(pluginLog.readAll());
    }
    return passed;
}

// ---- --capture-collage-probe (runtime probe) ------------------------------------------
// 拼图 (GitHub #802) through the real App -> plugin host -> capture process:
// the capture key over a plain window of the probe's own, Alt+D for the
// window under the pointer, and the 拼图 window comes to the front with it.
// Ctrl+S saves the whole into the probe's folder (a save folder is chosen,
// so no picker; --save-format webp: as that kind of file) and puts nothing on
// the clipboard. Once more while it is open: two, one under the other.
// Closed, its pictures go: the next is one.
bool probeCaptureCollage(App& app, const QString& hotkey, const QString& saveFormat, const QDir& out, QJsonObject& report)
{
    QJsonObject checks;
    bool passed = true;
    const auto check = [&](bool ok, const QString& name) {
        checks.insert(name, ok);
        report.insert(u"capture_collage_checks"_s, checks);
        if (!ok) { qWarning().noquote() << "capture collage:" << name; passed = false; }
        return ok;
    };
    const auto wait = [&](const auto& condition) {
        QElapsedTimer timer; timer.start();
        while (!condition() && timer.elapsed() < 8000) pump(20);
        return condition();
    };
    // The plugin's files are this build's, not the library's: developer mode runs them (as probeCaptureHotkeys).
    app.showSettings();
    pump(100);
    SettingsEditor* editor = nullptr;
    for (auto* window : QGuiApplication::allWindows()) {
        if (auto* found = window->property("editor").value<SettingsEditor*>()) {
            editor = found;
            window->hide();
            break;
        }
    }
    if (!check(editor != nullptr, u"settings_model"_s)) return false;
    editor->plugins()->setDeveloperMode(true);
    const auto keepLog = qScopeGuard([&] { // the profile goes with the run
        QFile pluginLog(Settings::profile() + u"/plugins.log"_s);
        QFile copy(out.filePath(u"capture-collage-plugins.log"_s));
        if (pluginLog.open(QIODevice::ReadOnly) && copy.open(QIODevice::WriteOnly)) copy.write(pluginLog.readAll());
    });
    // Nobody else's: the keys sent reach the overlay and the 拼图 window only.
    for (const auto& [modifiers, vk, name] : {std::tuple {UINT(MOD_ALT), UINT('D'), "alt_d_free"},
             std::tuple {UINT(MOD_CONTROL), UINT('S'), "ctrl_s_free"}}) {
        const bool free = ::RegisterHotKey(nullptr, 0x7119, modifiers | MOD_NOREPEAT, vk);
        if (free) ::UnregisterHotKey(nullptr, 0x7119);
        if (!check(free, QString::fromLatin1(name))) return false;
    }
    const auto keyEvent = [](WORD vk, bool up) {
        INPUT input {}; input.type = INPUT_KEYBOARD; input.ki.wVk = vk;
        input.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
        return ::SendInput(1, &input, sizeof input) == 1;
    };
    const auto chord = [&](UINT modifiers, WORD vk) {
        const std::pair<UINT, WORD> modifierKeys[] {{MOD_CONTROL, VK_CONTROL}, {MOD_ALT, VK_MENU}, {MOD_SHIFT, VK_SHIFT}, {MOD_WIN, VK_LWIN}};
        bool sent = true;
        for (const auto& [flag, key] : modifierKeys) if (modifiers & flag) sent = keyEvent(key, false) && sent;
        sent = keyEvent(vk, false) && sent;
        pump(30);
        keyEvent(vk, true);
        for (auto it = std::rbegin(modifierKeys); it != std::rend(modifierKeys); ++it)
            if (modifiers & it->first) keyEvent(it->second, true);
        return sent;
    };
    const QString root = QDir::toNativeSeparators(Settings::profile() + u"/plugins/winshun.capture/"_s);
    const auto capturePid = [&]() -> DWORD {
        HWND found = nullptr;
        while ((found = ::FindWindowExW(HWND_MESSAGE, found, L"WinShun.Capture.Messages", nullptr))) {
            DWORD pid = 0; ::GetWindowThreadProcessId(found, &pid);
            win32::UniqueHandle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
            wchar_t path[32768]; DWORD size = DWORD(std::size(path));
            if (process.valid() && ::QueryFullProcessImageNameW(process.get(), 0, path, &size)
                && QString::fromWCharArray(path, size).startsWith(root, Qt::CaseInsensitive)) return pid;
        }
        return 0;
    };
    // A shown window of the capture process whose title starts so.
    const auto windowTitled = [&](std::initializer_list<QStringView> starts) -> HWND {
        struct Find { DWORD pid; std::initializer_list<QStringView> starts; HWND found = nullptr; } find {capturePid(), starts};
        ::EnumWindows([](HWND window, LPARAM data) -> BOOL {
            auto& f = *reinterpret_cast<Find*>(data);
            DWORD owner = 0; ::GetWindowThreadProcessId(window, &owner);
            if (!f.pid || owner != f.pid || !::IsWindowVisible(window)) return TRUE;
            wchar_t text[256]; ::GetWindowTextW(window, text, int(std::size(text)));
            const QString title = QString::fromWCharArray(text);
            for (QStringView start : f.starts) {
                if (title.startsWith(start, Qt::CaseInsensitive) && !title.contains(u"设置") && !title.contains(u"settings", Qt::CaseInsensitive)) {
                    f.found = window; return FALSE;
                }
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&find));
        return find.found;
    };
    const auto overlay = [&] { return windowTitled({u"截图", u"Screenshot"}); };
    const auto collage = [&] { return windowTitled({u"拼图", u"Collage"}); };
    for (int i = 0; i < 2 && !(capturePid() && !captureProbeKeyFree(hotkey)); ++i) // a first start, its QML compiled
        wait([&] { return capturePid() && !captureProbeKeyFree(hotkey); });
    report.insert(u"capture_pid"_s, int(capturePid()));
    if (!check(capturePid() && !captureProbeKeyFree(hotkey), u"registered_at_startup"_s)) return false;
    pump(500);

    // One colour (the window frame's), on top, where the pointer is put: the window under it is this.
    const HWND previous = ::GetForegroundWindow();
    POINT pointer {};
    ::GetCursorPos(&pointer);
    const QRect area(120, 120, 640, 400); // physical px, on the primary monitor
    const HWND fixture = ::CreateWindowExW(WS_EX_TOPMOST, L"STATIC", L"WinShun issue 802 collage fixture", WS_POPUP | SS_BLACKRECT,
        area.x(), area.y(), area.width(), area.height(), nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    if (!check(fixture != nullptr, u"fixture"_s)) return false;
    ::ShowWindow(fixture, SW_SHOWNORMAL);
    const auto cleanup = qScopeGuard([&] {
        if (const HWND window = collage()) ::PostMessageW(window, WM_CLOSE, 0, 0);
        ::DestroyWindow(fixture);
        ::SetCursorPos(pointer.x, pointer.y);
        if (previous && ::IsWindow(previous)) ::SetForegroundWindow(previous);
    });
    const DWORD clipboard = ::GetClipboardSequenceNumber();
    UINT hotkeyModifiers = 0, hotkeyVk = 0;
    MessageWindow::parseHotkey(hotkey, &hotkeyModifiers, &hotkeyVk);

    // The capture key, Alt+D: the 拼图 window, in front.
    const auto add = [&](const QString& name) {
        ::SetForegroundWindow(fixture);
        ::SetCursorPos(area.center().x(), area.center().y());
        pump(150);
        chord(hotkeyModifiers, WORD(hotkeyVk));
        if (!check(wait([&] { return overlay() && ::GetForegroundWindow() == overlay(); }), name + u"_overlay"_s)) return false;
        pump(400); // the window under the pointer found
        chord(MOD_ALT, 'D');
        return check(wait([&] { return !overlay(); }), name + u"_overlay_gone"_s)
            && check(wait([&] { return collage() && ::GetForegroundWindow() == collage(); }), name + u"_collage_in_front"_s);
    };
    const QDir saved(out.filePath(u"saved"_s));
    const auto savedFiles = [&] { return saved.entryInfoList({u"*."_s + saveFormat}, QDir::Files, QDir::Time | QDir::Reversed); };
    // Ctrl+S in the 拼图 window: the whole, saved; its size.
    const auto save = [&](const QString& name) -> QSize {
        const qsizetype before = savedFiles().size();
        if (!check(::GetForegroundWindow() == collage(), name + u"_keys_to_collage"_s)) return {};
        chord(MOD_CONTROL, 'S');
        if (!check(wait([&] { return savedFiles().size() == before + 1; }), name + u"_saved"_s)) return {};
        pump(300); // written through
        const QImage whole = decodePictureFile(savedFiles().last().absoluteFilePath(), 0);
        // White round it, 16 px; inside, the window's one colour (SS_BLACKRECT's, a grey in Windows 11).
        const QColor inside = whole.isNull() ? QColor() : whole.pixelColor(16 + area.width() / 2, 16 + area.height() / 2);
        const bool drawn = !whole.isNull() && whole.pixelColor(4, 4) == Qt::white && whole.pixelColor(15, 15) == Qt::white
            && whole.pixelColor(whole.width() - 5, whole.height() - 5) == Qt::white && inside != Qt::white
            && whole.pixelColor(16, 16) == inside && whole.pixelColor(16 + area.width() - 1, 16 + area.height() - 1) == inside;
        check(drawn, name + u"_white_round_the_window"_s);
        report.insert(name + u"_size"_s, u"%1x%2"_s.arg(whole.width()).arg(whole.height()));
        return whole.size();
    };
    const QSize one(area.width() + 32, area.height() + 32); // 四周留白 16, as it starts
    if (add(u"first"_s))
        check(save(u"first"_s) == one, u"first_one_picture"_s);
    if (add(u"second"_s)) // while it is open: under the first, 16 between
        check(save(u"second"_s) == QSize(one.width(), 2 * area.height() + 16 + 32), u"second_two_pictures"_s);
    if (const HWND window = collage()) {
        ::PostMessageW(window, WM_CLOSE, 0, 0);
        check(wait([&] { return !collage(); }), u"closed"_s);
    }
    if (add(u"after_close"_s))
        check(save(u"after_close"_s) == one, u"after_close_one_picture_again"_s);
    check(::GetClipboardSequenceNumber() == clipboard, u"clipboard_untouched"_s);
    report.insert(u"capture_collage_passed"_s, passed);
    return passed;
}

// ---- --settings-reopen-check (runtime probe) ----------------------------------------
// The settings window is made once and kept (App::showSettings): closed, it is
// hidden and puts itself back as a window made anew would be
// (SettingsWindow.resetForReopen). Opened, left in a state, closed the way the
// title bar closes it (QWindow::close), opened again and looked at; then the
// ways in from elsewhere on the kept window, and --settings-opens more
// openings timed. Shown without activation, no input sent (StartOptions::settingsProbe).

QQuickWindow* productionSettingsWindow()
{
    for (QWindow* candidate : QGuiApplication::allWindows()) {
        if (candidate->property("editor").value<SettingsEditor*>())
            return qobject_cast<QQuickWindow*>(candidate);
    }
    return nullptr;
}

// Every Timer, animation or other object of the window that says it is
// running (Repeater and Loader items are reached through the visual tree).
QStringList runningInWindow(QQuickWindow* window)
{
    QSet<QObject*> seen;
    QStringList running;
    const std::function<void(QObject*)> walk = [&](QObject* object) {
        if (!object || seen.contains(object))
            return;
        seen.insert(object);
        const QMetaObject* meta = object->metaObject();
        const int index = meta->indexOfProperty("running");
        if (index >= 0 && meta->property(index).read(object).toBool()) {
            const QObject* owner = object->parent();
            running.push_back(u"%1 (in %2 %3)"_s.arg(QString::fromLatin1(meta->className()),
                owner ? QString::fromLatin1(owner->metaObject()->className()) : u"-"_s, owner ? owner->objectName() : QString()));
        }
        for (QObject* child : object->children())
            walk(child);
        if (auto* item = qobject_cast<QQuickItem*>(object)) {
            for (QQuickItem* child : item->childItems())
                walk(child);
        }
    };
    walk(window);
    walk(window->contentItem());
    return running;
}

// The GUI thread left alone (an event loop that sleeps, not pump()'s spin) for
// `ms`: how often it woke and how much CPU it took. Work done on a timer or
// for an animation (a kept window's) shows as tens of wakes a second.
QJsonObject guiThreadIdle(int ms)
{
    const auto cpuMs = [] {
        FILETIME created {}, exited {}, kernel {}, user {};
        if (!GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user))
            return -1.0;
        const auto ticks = [](const FILETIME& t) { return (static_cast<quint64>(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
        return static_cast<double>(ticks(kernel) + ticks(user)) / 10000.0;
    };
    int wakes = 0;
    const QMetaObject::Connection counting = QObject::connect(QAbstractEventDispatcher::instance(),
        &QAbstractEventDispatcher::awake, [&wakes] { ++wakes; });
    const double before = cpuMs();
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
    const double cpu = cpuMs() - before;
    QObject::disconnect(counting);
    return {{u"ms"_s, ms}, {u"wakes"_s, wakes}, {u"gui_cpu_ms"_s, cpu}};
}

// --plugin-exit-check <plugin_fake.exe> (GitHub #715): the 插件 page's
// questions answered while the plugin's program takes its time to leave.
constexpr QStringView kSlowExitPlugin = u"probe.slowexit";

bool probeSettingsReopen(App& app, const QStringList& args, const QDir& out, QJsonObject& report)
{
    QJsonObject checks;
    QJsonArray openings;
    bool passed = true;
    const auto check = [&](bool ok, const QString& key) {
        checks.insert(key, ok);
        if (!ok) {
            qWarning().noquote() << "settings reopen:" << key;
            passed = false;
        }
        return ok;
    };
    // Shown, then pumped until its first frame was drawn and what waited for it ran.
    const auto open = [&](const std::function<void()>& how, const QString& what,
                          const std::function<void(QQuickWindow*)>& drawn = {}) -> QQuickWindow* {
        const int before = app.settingsOpening().count;
        how();
        QElapsedTimer waited;
        waited.start();
        while (waited.elapsed() < 5000
            && (app.settingsOpening().count == before || app.settingsOpening().firstFrameMs < 0))
            pump(10);
        if (drawn && productionSettingsWindow())
            drawn(productionSettingsWindow());
        pump(150);
        const App::SettingsOpening& o = app.settingsOpening();
        openings.append(QJsonObject {{u"what"_s, what}, {u"reused"_s, o.reused}, {u"firstFrameMs"_s, o.firstFrameMs}});
        say(u"settings %1: %2, first frame after %3 ms"_s.arg(what, o.reused ? u"shown again"_s : u"made"_s).arg(o.firstFrameMs));
        return productionSettingsWindow();
    };
    const auto close = [&](QQuickWindow* window) {
        window->close(); // as the title bar's ✕, Alt+F4 or the taskbar's 关闭窗口
        pump(300);
    };
    const auto js = [&](QQuickWindow* window, const QString& expression) { return evaluateIn(window, expression); };

    const int warningsBefore = g_warnings; // a QML error in the reset is a warning
    const QJsonObject idleBefore = guiThreadIdle(3000); // the app with no settings window yet
    report.insert(u"gui_idle_before_first_open"_s, idleBefore);

    const auto watchFirstFrame = [&](QQuickWindow* w) {
        // Made for the first frame: the page it opened on, and no other.
        const QString madeFirst = js(w, u"[0, 1, 2, 3, 4, 5, 6, 7, 8, 9].filter(i => pageItem(i) !== null).join(',')"_s).toString();
        report.insert(u"made_for_first_frame"_s, madeFirst);
        check(madeFirst == js(w, u"String(currentPage)"_s).toString(), u"first_frame_made_one_page"_s);
        check(!js(w, u"fillTimer.running"_s).toBool(), u"opening_does_not_eagerly_fill_unused_pages"_s);
    };
    // A way in from elsewhere, as App's own call it (App::showClipboardSettings …):
    // where it opens, given before the window is shown.
    const auto showAt = [&](const char* method, const QVariant& value = {}) {
        app.showSettings([method, value](QQuickWindow* w) {
            if (value.isValid())
                QMetaObject::invokeMethod(w, method, Q_ARG(QVariant, value));
            else
                QMetaObject::invokeMethod(w, method);
        });
    };
    // --settings-first-open clipboard: the first opening by such a way in, which makes that page only.
    const bool firstByLink = valueAfter(args, u"--settings-first-open") == u"clipboard";
    // No white flash: the page is made as the window is told to show
    // (SettingsWindow.onVisibleChanged, connected first), before the native window shows.
    QJsonObject shown;
    QMetaObject::Connection showing;
    QQuickWindow* window = open([&] {
        app.showSettings([&](QQuickWindow* w) {
            showing = QObject::connect(w, &QWindow::visibleChanged, w, [&, w](bool visible) {
                if (!visible || !shown.isEmpty())
                    return;
                shown.insert(u"native_window_visible"_s, IsWindowVisible(reinterpret_cast<HWND>(w->winId())) != FALSE);
                shown.insert(u"page_made"_s, js(w, u"pageItem(currentPage) !== null"_s).toBool());
            }, Qt::DirectConnection);
            if (firstByLink)
                QMetaObject::invokeMethod(w, "showClipboardPage");
        });
    }, firstByLink ? u"first (clipboard page)"_s : u"first"_s, watchFirstFrame);
    QObject::disconnect(showing);
    report.insert(u"when_shown"_s, shown);
    check(shown.value(u"page_made"_s).toBool() && shown.contains(u"native_window_visible"_s)
            && !shown.value(u"native_window_visible"_s).toBool(),
        u"page_made_before_the_native_window_shows"_s);
    if (firstByLink)
        check(window && js(window, u"currentPage === clipboardPage"_s).toBool(), u"first_opening_on_clipboard_page"_s);
    if (window) {
        // Whether this engine makes objects asynchronously at all (an incubation
        // controller: QQmlApplicationEngine's, the launcher's window, now hidden):
        // a page made again in the background, then thrown away.
        QQmlEngine* engine = qmlEngine(window);
        QJsonObject incubation {{u"controller"_s, engine && engine->incubationController() != nullptr}};
        int othersShown = 0;
        for (QWindow* other : QGuiApplication::allWindows())
            othersShown += other != window && other->isVisible();
        incubation.insert(u"other_windows_shown"_s, othersShown);
        QQmlExpression start(qmlContext(window), window, u"scopeSlot.content.incubateObject(scopeSlot, {}, Qt.Asynchronous)"_s);
        const QJSValue incubator = start.evaluate().value<QJSValue>();
        const int atOnce = incubator.property(u"status"_s).toInt(); // Component.Ready 1, Loading 2
        qint64 took = 0;
        const qint64 block = longestBlock(5000, [&] { return incubator.property(u"status"_s).toInt() != 2; }, &took);
        incubation.insert(u"status_at_once"_s, atOnce == 2 ? u"Loading"_s : atOnce == 1 ? u"Ready"_s : QString::number(atOnce));
        incubation.insert(u"status_after"_s, incubator.property(u"status"_s).toInt() == 1 ? u"Ready"_s : u"not ready"_s);
        incubation.insert(u"took_ms"_s, took);
        incubation.insert(u"gui_longest_block_ms"_s, block);
        delete incubator.property(u"object"_s).toQObject(); // at once, before anything else changes the window
        pump(50);
        report.insert(u"incubation"_s, incubation);
        say(u"settings incubation: %1"_s.arg(QString::fromUtf8(QJsonDocument(incubation).toJson(QJsonDocument::Compact))));
    }
    if (!check(window && window->isVisible(), u"opened"_s))
        return false;
    QPointer<QQuickWindow> made(window);
    const WId handle = window->winId();
    check(!app.settingsOpening().reused && app.settingsOpening().firstFrameMs >= 0, u"first_opening_made_and_drawn"_s);

    // Left in a state: another page, scrolled, a search typed, dialogs and a
    // form open, a card unfolded, a field half filled, a hotkey being recorded.
    js(window, u"showPage('results', 2)"_s);
    settle(window, 2);
    js(window, u"flick.contentY = 200"_s);
    js(window, u"searchBox.setText('主题')"_s);
    {
        QElapsedTimer waitSearch;
        waitSearch.start();
        while (!js(window, u"searchReady"_s).toBool() && waitSearch.elapsed() < 5000)
            pump(10);
    }
    pump(100);
    js(window, u"updateDialog.show()"_s);
    js(window, u"pluginDialog.ask('uninstall', {id: 'zz.fixture', name: 'Fixture'})"_s);
    js(window, u"webEditing = -1"_s);
    js(window, u"part('scope', 'nameInput').text = '半截'"_s);
    js(window, u"part('clipboard', 'captureKeywordError').text = 'stale'"_s);
    js(window, u"part(pluginsPage, 'pluginsSection').expand('zz.fixture')"_s);
    js(window, u"editor.plugins.recordingHotkey = true"_s);
    pump(100);
    check(js(window, u"searching && beforeSearch !== null && updateDialog.open && pluginDialog.open && webDialog.active"_s).toBool(),
        u"state_before_close"_s);
    check(js(window, u"editor.recordingHotkey"_s).toBool(), u"recording_suspends_hotkeys_before_close"_s);

    close(window);
    check(made && !made->isVisible(), u"close_hides_and_keeps"_s);
    if (!made)
        return false;
    check(made->handle() && made->winId() == handle, u"close_keeps_native_window"_s);
    check(!js(made, u"editor.recordingHotkey || editor.plugins.recordingHotkey"_s).toBool(), u"recording_stopped_on_hide"_s);
    // What runs while hidden: animations that run to the end of their round
    // (some 1.2 s) are allowed that long.
    pump(1500);
    const QStringList running = runningInWindow(made);
    report.insert(u"running_while_hidden"_s, QJsonArray::fromStringList(running));
    check(running.isEmpty(), u"nothing_runs_while_hidden"_s);
    const QJsonObject idleHidden = guiThreadIdle(3000);
    report.insert(u"gui_idle_while_hidden"_s, idleHidden);
    // A timer or animation left running would wake it some 60 times a second.
    check(idleHidden.value(u"wakes"_s).toInt() <= idleBefore.value(u"wakes"_s).toInt() + 15, u"hidden_window_does_not_wake_the_app"_s);

    window = open([&] { app.showSettings(); }, u"again"_s);
    check(window == made && window->winId() == handle, u"reopened_same_window"_s);
    check(app.settingsOpening().reused && app.settingsOpening().firstFrameMs >= 0, u"reopening_reused_and_drawn"_s);
    check(js(window, u"currentPage === 0 && currentTab === 0 && lastTabs.length === 0"_s).toBool(), u"reopened_on_first_page"_s);
    check(js(window, u"flick.contentY === 0"_s).toBool(), u"reopened_at_top"_s);
    check(js(window, u"searchBox.query === '' && !searching && beforeSearch === null && settingsSearch.current === null"_s).toBool(),
        u"reopened_search_empty"_s);
    check(js(window, u"!updateDialog.open && !pluginDialog.open && !webDialog.active && webEditing === -2"_s).toBool(),
        u"reopened_no_dialogs"_s);
    check(js(window, u"part('scope', 'nameInput').text === '' && part('clipboard', 'captureKeywordError').text === ''"
                     u" && part(pluginsPage, 'pluginsSection').expandedIds.length === 0"_s).toBool(),
        u"reopened_fields_cleared"_s);
    check(!js(window, u"editor.recordingHotkey || editor.plugins.recordingHotkey"_s).toBool(), u"reopened_not_recording"_s);

    // The ways in from elsewhere, on the kept window: each shows it again, at its place.
    close(window);
    window = open([&] { showAt("showClipboardPage"); }, u"clipboard page"_s);
    check(js(window, u"currentPage === clipboardPage"_s).toBool(), u"deep_link_clipboard_page"_s);

    close(window);
    window = open([&] { showAt("showPlace", u"results,2"_s); }, u"place results,2"_s);
    check(js(window, u"currentPage === resultsPage && currentTab === 2"_s).toBool(), u"deep_link_place"_s);

    close(window);
    const QString key = u"Launcher/Autostart"_s;
    const aisettings::Entry* entry = aisettings::find(key);
    const aisettings::Section* section = entry ? aisettings::sectionOf(entry->section) : nullptr;
    window = open([&] { app.showSettingsFor(key); }, u"setting "_s + key);
    pump(300); // showSetting finds the row after its search (Qt.callLater)
    check(section && js(window, u"pages[currentPage].id"_s).toString() == section->page
            && (entry->tab < 0 || js(window, u"currentTab"_s).toInt() == entry->tab)
            && js(window, u"!searching"_s).toBool(),
        u"deep_link_setting"_s);

    close(window);
    QString pluginId;
    if (auto* list = qobject_cast<QAbstractItemModel*>(window->property("editor").value<SettingsEditor*>()->plugins()->property("list").value<QObject*>());
        list && list->rowCount() > 0)
        pluginId = list->data(list->index(0, 0), list->roleNames().key("pluginId")).toString();
    if (!pluginId.isEmpty()) {
        window = open([&] { showAt("showPluginPage", pluginId); }, u"plugin "_s + pluginId);
        check(js(window, u"currentPage === pluginsPage && currentTab === 0 && part(pluginsPage, 'pluginsSection').expandedIds.indexOf('%1') >= 0"_s.arg(pluginId)).toBool(),
            u"deep_link_plugin_card"_s);
        close(window);
    } else {
        report.insert(u"deep_link_plugin_card"_s, u"skipped: no plugin installed"_s);
    }

    window = open([&] { app.showUpdate(); }, u"update dialog"_s);
    check(js(window, u"updateDialog.open && currentPage === generalPage"_s).toBool(), u"deep_link_update_dialog"_s);
    close(window);

    // Minimized, then closed (the taskbar's 关闭窗口): opens normal again.
    window = open([&] { app.showSettings(); }, u"before minimizing"_s);
    window->setWindowStates(Qt::WindowMinimized);
    pump(300);
    close(window);
    window = open([&] { app.showSettings(); }, u"after minimized"_s);
    check(!(window->windowStates() & Qt::WindowMinimized) && window->isVisible(), u"reopened_not_minimized"_s);
    close(window);

    // Closed a while: the pages made for that opening are put away, all but
    // the first (App::unloadClosedSettings, GitHub #459), and what they held
    // goes back; the next opening is as any, each page made again when gone to.
    {
        const auto commitMb = [] {
            PROCESS_MEMORY_COUNTERS counters {sizeof counters};
            GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof counters);
            return static_cast<double>(counters.PagefileUsage) / (1024.0 * 1024.0);
        };
        const QString others = u"[1, 2, 3, 4, 5, 6, 7, 8, 9, 10].filter(i => pageItem(i) !== null).length"_s;
        window = open([&] { app.showSettings(); }, u"all pages"_s);
        js(window, u"loadAllPages()"_s);
        pump(1500); // drawn, and what the pages set going has ended
        check(js(window, others).toInt() == 10, u"unload_all_pages_were_made"_s);
        const double withPages = commitMb();
        app.setSettingsUnloadAfter(400);
        close(window);
        check(js(window, others).toInt() == 10, u"unload_not_at_once"_s); // opened again soon: as it was left
        guiThreadIdle(2500); // in an event loop that runs: destroy() is a deleteLater, which pump() never carries out
        const double after = commitMb();
        // Closed past m_settingsUnload: the settings window and its dedicated QML
        // engine are destroyed completely, returning all JS heap / QML / graphics memory.
        check(made.isNull() && productionSettingsWindow() == nullptr, u"unload_destroys_closed_window_and_engine"_s);
        report.insert(u"unload_commit_mb"_s, QJsonObject {{u"with_pages"_s, std::round(withPages)}, {u"after"_s, std::round(after)}});
        say(u"settings pages put away: commit with all pages %1 MB, after %2 MB"_s.arg(std::round(withPages)).arg(std::round(after)));
        check(withPages - after > 60, u"unload_gives_memory_back"_s);

        window = open([&] { app.showSettings(); }, u"after settings were torn down"_s);
        check(!app.settingsOpening().reused && window && js(window, u"currentPage === 0 && pageItem(0) !== null"_s).toBool(),
            u"unload_reopened_cleanly_on_first_page"_s);
        made = window;
        const WId reopenedHandle = window ? window->winId() : 0;
        js(window, u"showPage(keysPage, keysListTab)"_s); // 按键一览, its sections made anew
        pump(500);
        check(js(window, u"currentPage === keysPage && pageItem(keysPage) !== null && shortcutModel.count === shortcutSections.length"_s).toBool(),
            u"unload_page_made_again"_s);
        js(window, u"loadAllPages()"_s);
        check(js(window, others).toInt() == 10, u"unload_all_pages_made_again"_s);

        // Left open: the pages left behind go too, all but the one on show
        // (SettingsWindow.trimUnusedPagesNow, GitHub #467), and one gone back to
        // is made again where it was left. The search: --settings-search-check.
        const QString madeNow = u"[0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10].filter(i => pageItem(i) !== null).join(',')"_s;
        // What Task Manager's 内存 follows: the freed pages' memory is given back
        // at once though the window is in use (App, IdleTrim::freed).
        const auto workingSetMb = [] {
            PROCESS_MEMORY_COUNTERS counters {sizeof counters};
            GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof counters);
            return static_cast<double>(counters.WorkingSetSize) / (1024.0 * 1024.0);
        };
        const double openWithPages = workingSetMb();
        js(window, u"leftPagesMs = 300"_s);
        js(window, u"showPage(scopePage)"_s);
        pump(300);
        const int leftAt = js(window, u"flick.contentY = Math.min(120, Math.max(0, flick.contentHeight - flick.height)); flick.contentY"_s).toInt();
        guiThreadIdle(4000); // put away one per turn, then given back a second later, on a thread
        // The page under the real pointer is kept (hoverNav): said, to tell that from a page left by mistake.
        say(u"settings pages left: made %1, pointer on %2"_s.arg(js(window, madeNow).toString(), js(window, u"String(navHovered)"_s).toString()));
        check(js(window, madeNow).toString() == js(window, u"String(scopePage)"_s).toString()
                && js(window, u"visible"_s).toBool(),
            u"left_pages_put_away"_s);
        const double openAfter = workingSetMb();
        report.insert(u"left_pages_working_set_mb"_s, QJsonObject {{u"with_pages"_s, std::round(openWithPages)}, {u"after"_s, std::round(openAfter)}});
        say(u"settings pages left behind put away: working set with all pages %1 MB, after %2 MB"_s.arg(std::round(openWithPages)).arg(std::round(openAfter)));
        check(openWithPages - openAfter > 50, u"left_pages_give_memory_back"_s);
        js(window, u"showPage(resultsPage)"_s);
        guiThreadIdle(1500);
        check(js(window, madeNow).toString() == js(window, u"String(resultsPage)"_s).toString(), u"left_pages_follow_the_page_on_show"_s);
        js(window, u"navigateBack()"_s);
        pump(400);
        check(js(window, u"currentPage === scopePage && pageItem(scopePage) !== null"_s).toBool()
                && js(window, u"Math.round(flick.contentY)"_s).toInt() == leftAt,
            u"left_page_made_again_where_it_was"_s);
        js(window, u"leftPagesMs = 30000"_s);

        app.setSettingsUnloadAfter(60'000); // not during what follows
        close(window);
        // More openings within the keep window reuse the same native window.
        const int more = std::clamp(valueAfter(args, u"--settings-opens", u"5"_s).toInt(), 0, 100);
        for (int i = 0; i < more; ++i) {
            window = open([&] { app.showSettings(); }, u"timed"_s);
            close(window);
            pump(200);
        }
        check(made && made->winId() == reopenedHandle, u"one_native_window_across_quick_reopens"_s);
    }
    report.insert(u"warnings"_s, g_warnings - warningsBefore);
    check(g_warnings == warningsBefore, u"no_warnings"_s);

    report.insert(u"checks"_s, checks);
    report.insert(u"openings"_s, openings);
    report.insert(u"passed"_s, passed);
    QFile json(out.filePath(u"settings-reopen.json"_s));
    if (json.open(QIODevice::WriteOnly))
        json.write(QJsonDocument(report).toJson());
    return passed;
}

// ---- --settings-memory-check (runtime probe) ----------------------------------------
// What the settings window costs the production App, on a real window (its own
// Direct3D device and swap chain, which the off-screen previews do not have):
// before it was ever opened, opened on its first page, with every page made,
// closed, and closed a while (App::putSettingsAway). Each stage: private memory
// committed and in use, the heaps' share of it and how much of that is blocks in
// use, the rest (the JavaScript heap, the graphics driver's). Written to
// settings-memory.json. Shown without activation, no input sent.
bool probeSettingsMemory(App& app, const QDir& out)
{
    QJsonArray stages;
    const auto mb = [](std::uint64_t bytes) { return std::round(static_cast<double>(bytes) / 1048576.0 * 10) / 10; };
    const auto stage = [&](const QString& name) {
        const memory::Census now = memory::census(true);
        stages.append(QJsonObject {{u"stage"_s, name}, {u"commit_mb"_s, mb(now.commit)}, {u"private_mb"_s, mb(now.privateWorkingSet)},
            {u"heaps_committed_mb"_s, mb(now.heapCommitted)}, {u"heaps_in_use_mb"_s, mb(now.heapBytes)},
            {u"outside_heaps_mb"_s, mb(now.privateOutsideHeaps)}, {u"video_dedicated_mb"_s, mb(now.videoDedicated)},
            {u"video_shared_mb"_s, mb(now.videoShared)}});
        say(u"settings memory: %1: commit %2 MB, private %3 MB, heaps %4 MB committed with %5 MB in use, outside heaps %6 MB, video %7 + %8 MB"_s
                .arg(name).arg(mb(now.commit)).arg(mb(now.privateWorkingSet)).arg(mb(now.heapCommitted)).arg(mb(now.heapBytes))
                .arg(mb(now.privateOutsideHeaps)).arg(mb(now.videoDedicated)).arg(mb(now.videoShared)));
        QStringList large; // what is no heap's, a megabyte and more: the JavaScript heap's segments, pictures, a driver's buffers
        for (const auto& one : now.large) {
            if (!one.heap && large.size() < 40)
                large.append(u"%1%2"_s.arg(mb(one.bytes)).arg(one.code ? u"x"_s : QString()));
        }
        say(u"settings memory:   outside heaps, 1 MB and more: "_s + large.join(u' '));
        return now;
    };
    const auto open = [&](const QString& what) -> QQuickWindow* {
        const int before = app.settingsOpening().count;
        app.showSettings();
        QElapsedTimer waited;
        waited.start();
        while (waited.elapsed() < 5000 && (app.settingsOpening().count == before || app.settingsOpening().firstFrameMs < 0))
            pump(10);
        pump(300);
        say(u"settings memory: %1: %2, first frame after %3 ms"_s.arg(what, app.settingsOpening().reused ? u"shown again"_s : u"made"_s)
                .arg(app.settingsOpening().firstFrameMs));
        return productionSettingsWindow();
    };
    QJsonArray openings;
    const auto opened = [&](const QString& what) {
        openings.append(QJsonObject {{u"what"_s, what}, {u"reused"_s, app.settingsOpening().reused},
            {u"first_frame_ms"_s, app.settingsOpening().firstFrameMs}});
    };

    guiThreadIdle(2000);
    const memory::Census before = stage(u"no settings window yet"_s);
    QQuickWindow* window = open(u"first opening"_s);
    if (!window)
        return false;
    opened(u"first"_s);
    stage(u"opened, first page"_s);
    const QImage first = window->grabWindow();
    evaluateIn(window, u"loadAllPages()"_s);
    guiThreadIdle(2000);
    const memory::Census all = stage(u"every page made"_s);
    app.setSettingsUnloadAfter(500);
    window->close();
    guiThreadIdle(200);
    stage(u"closed"_s);
    guiThreadIdle(5000);
    const memory::Census away = stage(u"closed a while"_s);
    window = open(u"opened again"_s);
    opened(u"after it was put away"_s);
    const bool shownAgain = window && window->isVisible()
        && evaluateIn(window, u"currentPage === 0 && pageItem(0) !== null"_s).toBool();
    stage(u"opened again, first page"_s);
    // What it draws with was given up meanwhile (App::settingsPagesWentAway):
    // made again, the window shows what it showed. Pixels that differ by more
    // than a rounding: none but a line that tells something of now.
    const QImage again = window ? window->grabWindow() : QImage();
    double differing = 1;
    if (!first.isNull() && first.size() == again.size()) {
        const QImage a = first.convertToFormat(QImage::Format_RGB32), b = again.convertToFormat(QImage::Format_RGB32);
        qint64 off = 0;
        for (int y = 0; y < a.height(); ++y) {
            const QRgb* la = reinterpret_cast<const QRgb*>(a.constScanLine(y));
            const QRgb* lb = reinterpret_cast<const QRgb*>(b.constScanLine(y));
            for (int x = 0; x < a.width(); ++x)
                off += std::abs(qRed(la[x]) - qRed(lb[x])) > 24 || std::abs(qGreen(la[x]) - qGreen(lb[x])) > 24
                    || std::abs(qBlue(la[x]) - qBlue(lb[x])) > 24;
        }
        differing = static_cast<double>(off) / (static_cast<double>(a.width()) * a.height());
    }
    const bool drawnAsBefore = differing < 0.01;
    if (!drawnAsBefore) {
        first.save(out.filePath(u"settings-memory-first.png"_s));
        again.save(out.filePath(u"settings-memory-again.png"_s));
    }
    say(u"settings memory: drawn again after its graphics went: %1% of the pixels differ: %2"_s.arg(differing * 100, 0, 'f', 2)
            .arg(drawnAsBefore ? u"ok"_s : u"FAILED"_s));
    if (window)
        window->close();
    guiThreadIdle(5000);
    const memory::Census awayAgain = stage(u"closed a while again"_s);

    // What a closed settings window may leave behind, over what the App held
    // before it was ever opened (--settings-memory-left, MB).
    const double left = (static_cast<double>(away.commit) - static_cast<double>(before.commit)) / 1048576.0;
    const double leftAgain = (static_cast<double>(awayAgain.commit) - static_cast<double>(before.commit)) / 1048576.0;
    const double allowed = valueAfter(QCoreApplication::arguments(), u"--settings-memory-left", u"0"_s).toDouble();
    // The card's memory, all of it back: the window's device went with its swap chain and textures.
    const bool videoBack = away.videoDedicated + away.videoShared <= before.videoDedicated + before.videoShared + 4 * 1048576ULL;
    if (!videoBack)
        say(u"settings memory: FAILED: closed a while, it still holds graphics memory"_s);
    const bool passed = shownAgain && drawnAsBefore && videoBack && (allowed <= 0 || (left <= allowed && leftAgain <= allowed));
    say(u"settings memory: every page %1 MB over the start; closed a while %2 MB over it, again %3 MB%4: %5"_s
            .arg(std::round((static_cast<double>(all.commit) - static_cast<double>(before.commit)) / 1048576.0)).arg(std::round(left))
            .arg(std::round(leftAgain)).arg(allowed > 0 ? u" (allowed %1)"_s.arg(allowed) : QString(), passed ? u"passed"_s : u"FAILED"_s));
    QFile json(out.filePath(u"settings-memory.json"_s));
    return json.open(QIODevice::WriteOnly)
        && json.write(QJsonDocument(QJsonObject {{u"stages"_s, stages}, {u"openings"_s, openings}, {u"left_mb"_s, std::round(left)},
                                        {u"left_again_mb"_s, std::round(leftAgain)}, {u"passed"_s, passed}}).toJson()) > 0
        && passed;
}

// ---- --settings-search-check (runtime probe) ----------------------------------------
// The settings searched and looked through as they are used, on a real window
// (GitHub #807: every page was made for the first letter typed, and stayed).
// Each word: what the search says before the pages of its results are made
// (SettingsSearch.learn) is what those pages say once they are; the results
// further down come as they are scrolled to; Enter goes to the best. How long
// a word takes. --settings-search-memory: also what it all holds, every page
// looked at and six words typed; with --settings-keep-pages, every page kept,
// as it was before, to compare with. Written to settings-search.json. Shown without activation, no input sent.
bool probeSettingsSearch(App& app, const QStringList& args, const QDir& out)
{
    const bool keepAll = args.contains(u"--settings-keep-pages"_s);
    const bool measure = args.contains(u"--settings-search-memory"_s);
    bool passed = true;
    const auto check = [&passed](bool ok, const QString& what) {
        if (!ok) {
            qWarning().noquote() << "settings search:" << what;
            passed = false;
        }
        return ok;
    };
    QJsonArray stages;
    const auto stage = [&](const QString& name) {
        const memory::Census now = memory::census(true);
        const auto mb = [](std::uint64_t bytes) { return std::round(static_cast<double>(bytes) / 1048576.0 * 10) / 10; };
        stages.append(QJsonObject {{u"stage"_s, name}, {u"commit_mb"_s, mb(now.commit)}, {u"heaps_committed_mb"_s, mb(now.heapCommitted)},
            {u"heaps_in_use_mb"_s, mb(now.heapBytes)}, {u"outside_heaps_mb"_s, mb(now.privateOutsideHeaps)}});
        say(u"settings search: %1: commit %2 MB, heaps %3 MB with %4 MB in use, outside heaps %5 MB"_s.arg(name).arg(mb(now.commit))
                .arg(mb(now.heapCommitted)).arg(mb(now.heapBytes)).arg(mb(now.privateOutsideHeaps)));
    };
    // The most committed while something is done: what is in use is given back
    // in between, the probe's window not being the one in front (IdleTrim).
    double most = 0;
    double mostPrivate = 0; // likewise Task Manager's figure
    const auto look = [&] {
        PROCESS_MEMORY_COUNTERS_EX2 counters {.cb = sizeof(PROCESS_MEMORY_COUNTERS_EX2)};
        GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof counters);
        most = std::max(most, static_cast<double>(counters.PagefileUsage) / 1048576.0);
        mostPrivate = std::max(mostPrivate, static_cast<double>(counters.PrivateWorkingSetSize) / 1048576.0);
    };
    const auto mostSoFar = [&](const QString& name) {
        say(u"settings search: %1: at most %2 MB committed, %3 MB in use"_s.arg(name).arg(std::round(most)).arg(std::round(mostPrivate)));
        stages.append(QJsonObject {{u"stage"_s, name}, {u"commit_at_most_mb"_s, std::round(most)}, {u"private_at_most_mb"_s, std::round(mostPrivate)}});
        most = mostPrivate = 0;
    };
    guiThreadIdle(measure ? 2000 : 200);
    stage(u"no settings window yet"_s);
    app.showSettings();
    guiThreadIdle(measure ? 1500 : 500);
    QQuickWindow* window = productionSettingsWindow();
    if (!check(window && window->isVisible(), u"not opened"_s))
        return false;
    const auto js = [window](const QString& expression) { return evaluateIn(window, expression); };
    const auto until = [&](const QString& condition, int ms) { // how long it took; -1: never
        QElapsedTimer clock;
        clock.start();
        while (clock.elapsed() < ms) {
            if (js(condition).toBool())
                return static_cast<int>(clock.elapsed());
            look();
            guiThreadIdle(5);
        }
        return -1;
    };
    const QString madeNow = u"pageSlots.length - Array.from({length: pageSlots.length}, (_, i) => pageItem(i)).filter(p => p === null).length"_s;
    const QString answer = u"JSON.stringify([settingsSearch.total, Array.from({length: pages.length}, (_, i) => settingsSearch.counts[i] ?? 0),"
                           u" settingsSearch.current?.title ?? '', settingsSearch.current?.section.page ?? -1])"_s;
    stage(u"opened, first page"_s);
    if (keepAll)
        js(u"pagesKept = 99"_s);

    // Every page looked at, one after another: the last few stay.
    for (int page = 0; page < (measure ? js(u"pageSlots.length"_s).toInt() : 6); ++page) {
        if (page == 1 && !measure)
            js(u"navigate(resultsPage); navigate(scopePage)"_s); // faster than the next frame
        js(u"navigate(%1)"_s.arg(page));
        qint64 took = 0;
        const qint64 block = longestBlock(5000, [&] { return window->property("currentPage").toInt() == page; }, &took);
        say(u"settings navigation: page %1 in %2 ms, longest timer gap %3 ms"_s.arg(page).arg(took).arg(block));
        check(window->property("currentPage").toInt() == page, u"category did not open"_s);
        if (page == 1 && !measure)
            check(js(u"pageItem(resultsPage) === null && pageItem(scopePage) === null && keysSlot.loadMs < 0"_s).toBool(),
                u"rapid navigation made skipped pages or forced the last one synchronously"_s);
        guiThreadIdle(350); // before the one left goes
        look();
        guiThreadIdle(350);
    }
    mostSoFar(u"pages looked at"_s);
    guiThreadIdle(1500);
    const int kept = js(madeNow).toInt();
    stage(u"%1 pages kept of those"_s.arg(kept));
    check(keepAll || kept <= 4, u"pages left behind were kept"_s); // 3, and one under the pointer
    js(u"showPage(0)"_s);
    js(u"trimUnusedPagesNow()"_s);
    guiThreadIdle(2500);
    stage(u"back on the first page, the others left"_s);

    // Words typed, a letter every 120 ms: the first one waits for every page to be read.
    QJsonArray typed;
    for (const QString& query : measure ? QStringList {u"jtb"_s, u"主题"_s, u"索引"_s, u"插件"_s, u"kjj"_s, u"win"_s} : QStringList()) {
        for (qsizetype letters = 1; letters < query.size(); ++letters) {
            js(u"searchBox.setText('%1')"_s.arg(query.first(letters)));
            guiThreadIdle(120);
            look();
        }
        js(u"searchBox.setText('%1')"_s.arg(query));
        const int waited = until(u"appliedQuery === '%1'"_s.arg(query), 10'000);
        guiThreadIdle(300);
        look();
        const int pages = js(madeNow).toInt();
        guiThreadIdle(2700); // those not needed for it gone
        const int stay = js(madeNow).toInt();
        say(u"settings search: '%1' typed: on show after %2 ms, %3 pages there, then %4"_s.arg(query).arg(waited).arg(pages).arg(stay));
        typed.append(QJsonObject {{u"query"_s, query}, {u"ms"_s, waited}, {u"pages"_s, pages}, {u"pages_after"_s, stay}});
        stage(u"'%1' found, looked at"_s.arg(query));
    }
    if (measure)
        mostSoFar(u"six words typed"_s);

    // What is said of the pages not made, against the pages themselves.
    QJsonArray words, edits;
    for (const QString& query : {u"s"_s, u"剪贴板"_s, u"剪贴板 图片"_s, u"快捷键"_s, u"Ctrl"_s, u"主题"_s, u"索引"_s, u"去设置"_s, u"win"_s,
             u"开"_s, u"zxqj"_s, u"搜索语法"_s, u"内存"_s}) {
        js(u"searchBox.clear(); recentPages = [0]; pointedPage = -1; dropPages()"_s);
        until(madeNow + u" <= 2"_s, 1000);
        js(u"searchBox.setText('%1')"_s.arg(query));
        int waited = 0;
        if (words.isEmpty() && !measure) {
            // The first letter used to force whole pages to finish synchronously.
            // Time the event loop, but check the load path, independent of CPU speed.
            qint64 took = 0;
            const auto applied = [&] { return window->property("appliedQuery").toString() == query; };
            const qint64 block = longestBlock(10'000, applied, &took);
            waited = applied() ? static_cast<int>(took) : -1;
            say(u"settings search: cold lookup in %1 ms, longest timer gap %2 ms"_s.arg(took).arg(block));
            check(js(u"searchReady && Array.from({length: pageSlots.length}, (_, i) => i === 0 || pageSlots[i].loadMs < 0).every(Boolean)"_s).toBool(),
                u"typing built whole pages synchronously"_s);
        } else {
            waited = until(u"appliedQuery === '%1'"_s.arg(query), 10'000);
        }
        if (!check(waited >= 0, u"never looked up: "_s + query))
            continue;
        const QString said = js(answer).toString();
        js(u"dropPages()"_s); // now, not a second later: what Enter goes to must stay
        guiThreadIdle(250);
        check(window->grabWindow().save(out.filePath(u"word-%1.png"_s.arg(words.size()))), u"no picture"_s); // the same with --settings-keep-pages
        QElapsedTimer scrolling; // down through all of them, as with the wheel
        scrolling.start();
        while (js(u"settingsSearch.waiting"_s).toInt() >= 0 && scrolling.elapsed() < 10'000) {
            js(u"flick.contentY = Math.max(0, flick.contentHeight - flick.height)"_s);
            guiThreadIdle(20);
        }
        const QString found = js(answer).toString();
        say(u"settings search: '%1' after %2 ms: %3"_s.arg(query).arg(waited).arg(said));
        words.append(QJsonObject {{u"query"_s, query}, {u"ms"_s, waited}, {u"said"_s, said}, {u"found"_s, found}});
        check(said == found, u"'%1': said %2, the pages say %3"_s.arg(query, said, found));
        const QString hidden = js(u"results().filter(r => !r.row.visible).map(r => r.row.title).join(' | ')"_s).toString();
        check(hidden.isEmpty(), u"'%1': counted, not on show: %2"_s.arg(query, hidden));
        if (query == u"剪贴板") {
            // Narrow a populated list and undo the edit. Measure the work
            // done on the input thread, without waiting for a repaint.
            for (int i = 0; i < 12; ++i) {
                const QString text = i % 2 ? query : u"剪贴板 图片"_s;
                QElapsedTimer timer;
                timer.start();
                js(u"searchBox.setText('%1')"_s.arg(text));
                edits.append(timer.nsecsElapsed() / 1e6);
                check(window->property("appliedQuery").toString() == text, u"loaded results did not update immediately"_s);
                guiThreadIdle(20);
            }
            check(js(answer).toString() == found, u"undoing the edit did not restore the same results"_s);
        }
    }

    // ↓ from the last result there to one whose page is not; then Enter, before and after the results are there.
    js(u"searchBox.clear()"_s);
    guiThreadIdle(1500);
    js(u"searchBox.setText('s')"_s);
    until(u"appliedQuery === 's'"_s, 5000);
    if (js(u"settingsSearch.waiting"_s).toInt() >= 0) {
        js(u"(() => { const list = results().filter(r => r.row.visible); settingsSearch.current = list[list.length - 1].row })()"_s);
        const int from = js(u"settingsSearch.current.section.page"_s).toInt();
        js(u"moveCurrent(1)"_s);
        check(js(u"settingsSearch.current.visible"_s).toBool() && js(u"settingsSearch.current.section.page"_s).toInt() >= from
                && js(u"settingsSearch.current.mapToItem(flick, 0, 0).y + settingsSearch.current.height <= flick.height"_s).toBool(),
            u"down did not go on to the next page's results"_s);
    }
    js(u"searchBox.clear()"_s);
    js(u"searchBox.setText('jtb'); searchBox.activated()"_s);
    until(u"!searching && currentPage === clipboardPage"_s, 5000);
    check(js(u"!searching && currentPage === clipboardPage && flick.contentHeight > 200"_s).toBool(), u"Enter did not go to the best result"_s);

    // Back to the search it came from, as it was scrolled.
    js(u"navigateBack()"_s);
    check(js(u"searching && searchBox.query === 'jtb' && settingsSearch.total > 0"_s).toBool(), u"back did not return to the search"_s);
    js(u"searchBox.clear()"_s);
    guiThreadIdle(4000);
    const int left = js(madeNow).toInt();
    stage(u"search cleared"_s);
    check(keepAll || left <= 4, u"%1 pages stayed after the search"_s.arg(left));

    // Searching and clearing from 拾穗计划 (warm scene) with a custom-caret style
    // toggles SettingsSearchBox's cursorDelegate inside textChanged (Caret.qml).
    const QString prevStyle = SystemTheme::uiStyle();
    SystemTheme::setUiStyle(u"brand"_s);
    js(u"showPage('gleaning', 0)"_s);
    until(u"warm === true"_s, 2000);
    check(js(u"warm === true"_s).toBool(), u"gleaning page did not enter warm mode"_s);
    js(u"searchBox.setText('s')"_s);
    until(u"appliedQuery === 's' && !warm"_s, 5000);
    check(js(u"searching && !warm"_s).toBool(), u"searching from gleaning page did not leave warm mode"_s);
    js(u"searchBox.clear()"_s);
    until(u"!searching && warm"_s, 2000);
    check(js(u"!searching && warm"_s).toBool(), u"clearing search from gleaning page did not return to warm mode"_s);
    SystemTheme::setUiStyle(prevStyle);

    window->close();

    QFile json(out.filePath(u"settings-search.json"_s));
    return json.open(QIODevice::WriteOnly)
        && json.write(QJsonDocument(QJsonObject {{u"stages"_s, stages}, {u"typed"_s, typed}, {u"words"_s, words},
                                        {u"edit_ms"_s, edits}, {u"passed"_s, passed}}).toJson()) > 0
        && passed;
}

// --probe-runtime <folder> --live: the production App on the real desktop, at
// the screen's own scale, beside the Win顺 that runs (this one never took the
// instance mutex), until <folder>\stop appears. Lines in <folder>\cmd.txt
// (taken and deleted as they come) open its windows for a look at them:
//   show [text] | hide | clip | settings [place] | style <fluent|brand|tactile>
//   | theme <light|dark|system> | set <SettingsEditor property> <value>
//   | call <SettingsEditor method> (one without arguments: exportDiagnostics)
//   | windows (their places into windows.json) | press <objectName> (its clicked())
//   | watch-launch (foreground HWND before the next launch into launch-front.txt)
//   | profile (the profile folder into profile.txt)
// Each batch done is counted in <folder>\ack.txt.
int runLive(App& app, const QDir& out)
{
    // Synthetic colours behind the real HWND make native blur/fallback visible.
    // grabWindow() alone cannot capture DWM's backdrop or prove inactive Acrylic.
    QQmlEngine backdropEngine;
    std::unique_ptr<QObject> backdropFixture;
    std::unique_ptr<QQuickWindow> backdropFocus;
    // A second start of the user's own copy (Explorer's verbs, --query) finds
    // the first message window in z order: never this one.
    for (HWND candidate = nullptr; (candidate = ::FindWindowExW(nullptr, candidate, L"WinShun.MessageWindow", nullptr));) {
        DWORD pid = 0;
        ::GetWindowThreadProcessId(candidate, &pid);
        if (pid == ::GetCurrentProcessId())
            ::SetWindowPos(candidate, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    const auto editor = [&app]() -> SettingsEditor* {
        for (QWindow* window : QGuiApplication::allWindows()) {
            if (auto* found = window->property("editor").value<SettingsEditor*>())
                return found;
        }
        app.handleCommand(settingscommand::make({})); // made once, then kept
        pump(300);
        for (QWindow* window : QGuiApplication::allWindows()) {
            if (auto* found = window->property("editor").value<SettingsEditor*>())
                return found;
        }
        return nullptr;
    };
    // pump() runs outside exec(): destroy()/deleteLater() would never happen
    // there, and a style switch would leave every part of the style before
    // under the new one. The app's own loop deletes them; so does this.
    const auto settle = [](int ms) {
        pump(ms);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    };
    int batches = 0;
    while (!QFile::exists(out.filePath(u"stop"_s))) {
        settle(100);
        QFile commands(out.filePath(u"cmd.txt"_s));
        if (!commands.exists() || !commands.open(QIODevice::ReadOnly))
            continue;
        const QStringList lines = QString::fromUtf8(commands.readAll()).split(u'\n', Qt::SkipEmptyParts);
        commands.close();
        commands.remove();
        for (const QString& raw : lines) {
            const QString line = raw.trimmed();
            const QString verb = line.section(u' ', 0, 0);
            const QString rest = line.section(u' ', 1);
            if (verb == u"show")
                app.showLauncher(rest);
            else if (verb == u"hide")
                app.hideLauncher();
            else if (verb == u"clip")
                app.showClipboard();
            else if (verb == u"dismiss") { // the clipboard's Esc: it never takes the focus, so no key can be sent to it
                for (QWindow* window : QGuiApplication::allWindows()) {
                    if (auto* clipboard = window->property("clipboard").value<QObject*>())
                        QMetaObject::invokeMethod(clipboard, "dismiss");
                }
            }
            else if (verb == u"settings")
                app.handleCommand(settingscommand::make(rest));
            else if (verb == u"style" || verb == u"theme") {
                if (SettingsEditor* found = editor())
                    found->setProperty(verb == u"style" ? "uiStyle" : "theme", rest);
            } else if (verb == u"set") { // set <SettingsEditor property> <value>
                if (SettingsEditor* found = editor())
                    found->setProperty(rest.section(u' ', 0, 0).toLatin1().constData(), rest.section(u' ', 1));
            } else if (verb == u"call") { // call <SettingsEditor method without arguments>: what its button does
                // The diagnostics journal is off in a probe: for its export, kept
                // in <folder>\journal, where the package is found afterwards.
                if (rest == u"exportDiagnostics" && !diagnostics::current())
                    diagnostics::initialize(out.filePath(u"journal"_s));
                if (SettingsEditor* found = editor())
                    QMetaObject::invokeMethod(found, rest.toLatin1().constData());
            } else if (verb == u"launcher") {
                // Observe the isolated instance without sending a --dump to the installed copy.
                app.dumpLauncher(out.filePath(u"launcher.json"_s));
            } else if (verb == u"watch-launch") {
                // After App's focus handoff, before shell dispatch. A slow script
                // alone would also pass if hiding the launcher restored focus later.
                for (QWindow* window : QGuiApplication::allWindows()) {
                    if (auto* launcher = window->property("launcher").value<Launcher*>()) {
                        QObject::connect(launcher, &Launcher::launchingExternal, window, [out, window] {
                            const auto front = reinterpret_cast<quintptr>(::GetForegroundWindow());
                            QTimer::singleShot(0, window, [out, front] {
                                QFile file(out.filePath(u"launch-front.txt"_s));
                                if (file.open(QIODevice::WriteOnly))
                                    file.write(QByteArray::number(front));
                            });
                        }, Qt::SingleShotConnection);
                        break;
                    }
                }
            } else if (verb == u"windows") {
                QJsonArray list;
                for (QWindow* window : QGuiApplication::topLevelWindows()) {
                    if (!window->isVisible())
                        continue;
                    const QRect r = window->geometry();
                    list.append(QJsonObject {{u"title"_s, window->title()}, {u"object"_s, window->objectName()},
                        {u"class"_s, QString::fromLatin1(window->metaObject()->className())},
                        {u"hwnd"_s, QString::number(window->winId())}, {u"dpr"_s, window->devicePixelRatio()},
                        {u"active"_s, window->isActive()},
                        {u"foreground"_s, ::GetForegroundWindow() == reinterpret_cast<HWND>(window->winId())},
                        {u"color"_s, qobject_cast<QQuickWindow*>(window) ? qobject_cast<QQuickWindow*>(window)->color().name(QColor::HexArgb) : QString()},
                        {u"x"_s, r.x()}, {u"y"_s, r.y()}, {u"w"_s, r.width()}, {u"h"_s, r.height()}});
                }
                QFile json(out.filePath(u"windows.json"_s));
                if (json.open(QIODevice::WriteOnly))
                    json.write(QJsonDocument(list).toJson());
            } else if (verb == u"profile") { // profile.txt: this run's profile folder (its state.ini, between two runs)
                QFile text(out.filePath(u"profile.txt"_s));
                if (text.open(QIODevice::WriteOnly))
                    text.write(QDir::toNativeSeparators(Settings::profile()).toUtf8());
            } else if (verb == u"press") { // press <objectName>: its clicked(), as a click would, to look at what it opens
                // By the items on show (a list's rows are not QObject children of the list).
                const std::function<QQuickItem*(QQuickItem*)> find = [&](QQuickItem* item) -> QQuickItem* {
                    if (item->objectName() == rest && item->isVisible())
                        return item;
                    for (QQuickItem* child : item->childItems())
                        if (QQuickItem* found = find(child))
                            return found;
                    return nullptr;
                };
                for (QWindow* window : QGuiApplication::topLevelWindows()) {
                    auto* quick = qobject_cast<QQuickWindow*>(window);
                    QQuickItem* found = quick && window->isVisible() ? find(quick->contentItem()) : nullptr;
                    if (found && QMetaObject::invokeMethod(found, "clicked"))
                        break;
                }
            } else if (verb == u"parts") { // parts.txt: every style part alive in the visible windows
                QStringList found;
                const std::function<void(QQuickItem*, int)> walk = [&](QQuickItem* item, int depth) {
                    const QQmlContext* context = qmlContext(item);
                    const QString url = context ? context->baseUrl().toString() : QString();
                    const qsizetype at = url.indexOf(u"/themes/"_s);
                    if (at >= 0 && depth < 400) {
                        const QQuickItem* host = item->parentItem();
                        const QQmlContext* hostContext = host ? qmlContext(host) : nullptr;
                        found << u"%1 visible=%2 %3x%4 in %5 %6"_s.arg(url.mid(at + 8)).arg(item->isVisible())
                                     .arg(item->width()).arg(item->height())
                                     .arg(host ? QString::fromLatin1(host->metaObject()->className()) : QString())
                                     .arg(hostContext ? hostContext->baseUrl().fileName() : QString());
                        return; // the part's own insides are its business
                    }
                    for (QQuickItem* child : item->childItems())
                        walk(child, depth + 1);
                };
                for (QWindow* window : QGuiApplication::topLevelWindows()) {
                    auto* quick = qobject_cast<QQuickWindow*>(window);
                    if (!quick || !window->isVisible())
                        continue;
                    found << u"== %1"_s.arg(window->title());
                    walk(quick->contentItem(), 0);
                }
                QFile text(out.filePath(u"parts.txt"_s));
                if (text.open(QIODevice::WriteOnly))
                    text.write(found.join(u'\n').toUtf8());
            }
            settle(50);
        }
        QFile ack(out.filePath(u"ack.txt"_s));
        if (ack.open(QIODevice::WriteOnly))
            ack.write(QByteArray::number(++batches));
    }
    return 0;
}

// --probe-runtime <folder> --window-memory <a.qml;b.qml> [--renderer d3d11] [--scale 2]
// What a window costs by itself: each file (a Window) made, shown without
// activation and deleted again, in an engine of its own with the app's
// graphics settings; before, with it on show and after, this process's memory
// and its share of the graphics cards'. For telling what of a window's cost
// is the window (its Direct3D device, swap chain, atlas) and what its content.
int runWindowMemory(const QStringList& args)
{
    const auto mb = [](std::uint64_t bytes) { return std::round(static_cast<double>(bytes) / 1048576.0 * 10) / 10; };
    memory::Census last = memory::census(false);
    const auto stage = [&](const QString& name) {
        const memory::Census now = memory::census(false);
        say(u"window memory: %1: commit %2 MB (%3), video %4 MB (%5) + %6 MB (%7)"_s.arg(name).arg(mb(now.commit))
                .arg((static_cast<double>(now.commit) - static_cast<double>(last.commit)) / 1048576.0, 0, 'f', 1, u'+')
                .arg(mb(now.videoDedicated))
                .arg((static_cast<double>(now.videoDedicated) - static_cast<double>(last.videoDedicated)) / 1048576.0, 0, 'f', 1, u'+')
                .arg(mb(now.videoShared))
                .arg((static_cast<double>(now.videoShared) - static_cast<double>(last.videoShared)) / 1048576.0, 0, 'f', 1, u'+'));
        last = now;
    };
    QQmlEngine engine;
    pump(500);
    stage(u"no window"_s);
    bool ok = true;
    for (const QString& file : valueAfter(args, u"--window-memory").split(u';', Qt::SkipEmptyParts)) {
        QQmlComponent component(&engine, QUrl::fromLocalFile(file));
        std::unique_ptr<QObject> object(component.create());
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        if (!window) {
            say(u"window memory: %1: %2"_s.arg(file, component.errorString()));
            ok = false;
            continue;
        }
        window->setFlag(Qt::WindowDoesNotAcceptFocus);
        window->setProperty("_q_showWithoutActivating", true);
        window->show();
        pump(2500);
        stage(u"%1 on show (%2x%3 at %4)"_s.arg(QFileInfo(file).fileName()).arg(window->width()).arg(window->height())
                  .arg(window->devicePixelRatio()));
        window->hide();
        pump(1000);
        stage(u"%1 hidden"_s.arg(QFileInfo(file).fileName()));
        object.reset();
        pump(1500);
        stage(u"%1 deleted"_s.arg(QFileInfo(file).fileName()));
    }
    engine.collectGarbage();
    // The profile prepare() named: only the engine's cache folder is in it.
    if (const QFileInfo profile(Settings::profile()); profile.fileName().startsWith(u"WinShun-preview-")
        && QDir::cleanPath(profile.absolutePath()).compare(QDir::cleanPath(QDir::tempPath()), Qt::CaseInsensitive) == 0)
        QDir(profile.absoluteFilePath()).removeRecursively();
    return ok ? 0 : 4;
}

} // namespace

int runRuntime(const QStringList& args)
{
    if (args.contains(u"--window-memory"_s))
        return runWindowMemory(args);
    const QDir out(valueAfter(args, kRuntimeFlag));
    const QString probeHotkey = valueAfter(args, u"--probe-hotkey", u"Ctrl+Alt+Shift+F24"_s);
    // Redirect this process's HKCU writes too: profiles alone do not isolate
    // shell verbs and Win+V/Win+S ownership. Child plugins use their own data
    // folders; the capture fixture below never takes PrtScn.
    const std::wstring registryPath = (u"Software\\WinShun\\RuntimeTests\\"_s + QUuid::createUuid().toString(QUuid::WithoutBraces)).toStdWString();
    HKEY realUser = nullptr;
    HKEY sandbox = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"", 0, KEY_ALL_ACCESS, &realUser) != ERROR_SUCCESS)
        return 4;
    if (RegCreateKeyExW(realUser, registryPath.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &sandbox, nullptr) != ERROR_SUCCESS) {
        RegCloseKey(realUser);
        return 4;
    }
    const auto registryCleanup = qScopeGuard([&] {
        RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
        RegCloseKey(sandbox);
        RegDeleteTreeW(realUser, registryPath.c_str());
        RegCloseKey(realUser);
    });
    if (RegOverridePredefKey(HKEY_CURRENT_USER, sandbox) != ERROR_SUCCESS)
        return 4;
    for (const wchar_t* path : {L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
             L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced"}) {
        HKEY key = nullptr;
        if (RegCreateKeyExW(sandbox, path, 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS)
            return 4;
        RegCloseKey(key);
    }
    Settings settings = Settings::defaults();
    const QString onboardingAction = valueAfter(args, u"--onboarding-probe");
    settings.onboardingComplete = onboardingAction.isEmpty() || onboardingAction == u"legacy";
    settings.uiStyle = SystemTheme::uiStyle(); // --style, set in run()
    settings.language = previewLanguage(args);
    if (args.contains(u"--dark"_s))
        settings.theme = u"dark"_s;
    if (!onboardingAction.isEmpty())
        settings.transparency = u"off"_s;
    settings.doubleCtrl = false;
    settings.hotkey.clear();
    settings.dialogJump = false;
    settings.dialogBar = args.contains(u"--file-dialog-window"_s);
    settings.dialogAutoJumpAsked = true;
    settings.dialogBarPlace = u"below"_s;
    settings.dialogAutoJump = false;
    settings.explorerMenu = false;
    settings.explorerPinPicture = false;
    settings.explorerHangPicture = false;
    settings.uriProtocol = false;
    settings.explorerTyping = false;
    settings.opusTyping = false;
    settings.folderMenu = u"off"_s;
    settings.folderMenuHotkey.clear();
    settings.taskbarSearchBox = false;
    settings.autoUpdate = false;
    settings.pluginAutoUpdate = false;
    settings.usageReport = false;
    settings.proxyMode = u"none"_s; // loopback/file fixtures never use the user's proxy
    settings.mcp = false;
    settings.clipboard = args.contains(u"--with-clipboard"_s);
    settings.clipboardWinV = false;
    settings.clipboardHotkey.clear();
    settings.pluginConfig(u"winshun.switches"_s).enabled = false; // optional unless --runtime-plugins installs it
    settings.indexAccess = u"walk"_s;
    settings.indexScope = u"folders"_s;
    settings.selectedDrives = QStringList {};
    settings.indexFoldersChosen = true;
    settings.rescanOnStartup = false;
    settings.indexFolders = {Settings::profile() + u"/fixture"_s};
    std::unique_ptr<QTemporaryDir> dialogFiles;
    const bool typingProbe = args.contains(u"--folder-typing"_s);
    if (settings.dialogBar || typingProbe) {
        // App's data directory is always excluded. Keep the searchable
        // fixture in a separate owned folder, outside the private profile:
        // the caller's (--dialog-files, where its dialog shows already), or one made here.
        const QString givenFiles = valueAfter(args, u"--dialog-files");
        if (givenFiles.isEmpty()) {
            dialogFiles = std::make_unique<QTemporaryDir>(QDir::temp().filePath(u"WinShun-dialog-files-XXXXXX"_s));
            if (!dialogFiles->isValid())
                return 4;
        }
        settings.indexFolders = {givenFiles.isEmpty() ? dialogFiles->path() : QDir::cleanPath(QDir::fromNativeSeparators(givenFiles))};
        settings.selectedDrives = QStringList {QDir::toNativeSeparators(QStorageInfo(settings.indexFolders.front()).rootPath())};
        settings.excludedPaths = {Settings::profile() + u"/excluded"_s}; // an empty list reloads the TEMP-excluding defaults
    }
    // --idle-open-index: folders with enough in them for an index of a real size.
    if (const QString folders = valueAfter(args, u"--idle-open-index"); !folders.isEmpty()) {
        settings.indexFolders = folders.split(u';', Qt::SkipEmptyParts);
        QStringList drives;
        for (const QString& folder : std::as_const(settings.indexFolders)) {
            const QString drive = QDir::toNativeSeparators(QStorageInfo(folder).rootPath());
            if (!drives.contains(drive, Qt::CaseInsensitive))
                drives.push_back(drive);
        }
        settings.selectedDrives = drives;
    }
    QDir().mkpath(settings.indexFolders.front());
    if (typingProbe) {
        settings.opusTypingScope = u"folder"_s;
        settings.save();
        const QDir files(settings.indexFolders.front());
        for (int i = 1; i <= 3; ++i) {
            QFile file(files.filePath(u"follow_%1.txt"_s.arg(i)));
            if (!file.open(QIODevice::WriteOnly) || file.write("isolated Explorer selection fixture\n") < 0) return 4;
        }
        for (int i = 1; i <= kFolderTypingMany; ++i) { // more rows than the box shows (GitHub #246)
            QFile file(files.filePath(u"many_%1.txt"_s.arg(i, 2, 10, QChar(u'0'))));
            if (!file.open(QIODevice::WriteOnly)) return 4;
        }
        files.mkdir(u"child"_s);
        QFile nested(files.filePath(u"child/nested-only.txt"_s));
        if (!nested.open(QIODevice::WriteOnly)) return 4;
        // Found only outside child\, and only one of them a document (GitHub #366).
        for (const QString& name : {u"type-elsewhere.docx"_s, u"type-elsewhere.png"_s}) {
            QFile file(files.filePath(name));
            if (!file.open(QIODevice::WriteOnly)) return 4;
        }
    }
    // Not into a folder of the user's (--idle-open-index).
    QDir().mkpath(Settings::profile());
    QFile fixture(args.contains(u"--idle-open-index"_s) ? Settings::profile() + u"/startup-probe.txt"_s
                                                        : settings.indexFolders.front() + u"/startup-probe.txt"_s);
    if (!fixture.open(QIODevice::WriteOnly))
        return 4;
    fixture.write("WinShun isolated startup probe\n");
    fixture.close();
    // What the bar is to find and give the window: a file copied here, or,
    // with no sample (a window that takes folders: a path box, a folder
    // picker), a folder made here.
    const bool dialogFolder = settings.dialogBar && !args.contains(u"--file-dialog-sample"_s);
    const QString dialogSample = QDir(settings.indexFolders.front()).filePath(
        dialogFolder ? u"WinShun-dialog-验证 文件夹"_s
        : u"WinShun-dialog-验证.blend"_s);
    if (settings.dialogBar && !args.contains(u"--dialog-live-check"_s) // that one's files are the caller's
        && !(dialogFolder ? QDir().mkpath(dialogSample) : QFile::copy(valueAfter(args, u"--file-dialog-sample"), dialogSample)))
        return 4;
    if (args.contains(u"--file-dialog-typing"_s)) { // something to search through
        const QDir files(settings.indexFolders.front());
        for (int i = 0; i < 6000; ++i) {
            const QString group = u"group %1"_s.arg(i / 200, 2, 10, QLatin1Char('0'));
            if (i % 200 == 0 && !files.mkpath(group))
                return 4;
            QFile file(files.filePath(group + (i % 3 ? u"/report %1 季度.xlsx"_s : u"/notes %1 会议.docx"_s).arg(i, 4, 10, QLatin1Char('0'))));
            if (!file.open(QIODevice::WriteOnly))
                return 4;
        }
    }

    const QDir plugins(valueAfter(args, u"--runtime-plugins"));
    if (args.contains(u"--runtime-plugins"_s)) {
        for (const QFileInfo& folder : plugins.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            auto candidate = plugin::install::inspect(folder.absoluteFilePath());
            if (!candidate || !candidate->manifest) {
                qWarning("runtime probe: %s is no plugin: %s", qPrintable(folder.fileName()), qPrintable(candidate ? candidate->error : QString()));
                return 4;
            }
            const QString id = candidate->manifest->id;
            QString error;
            if (plugin::install::place(*candidate, Settings::profile() + u"/plugins"_s, &error).isEmpty()) {
                qWarning("runtime probe install: %s", qPrintable(error));
                return 4;
            }
            PluginConfig& config = settings.pluginConfig(id);
            config.enabled = true;
            config.confirmed = candidate->manifest->permissions.names();
            if (id == u"winshun.localsend")
                config.settings.append({u"receive"_s, u"false"_s});
            if (id == u"winshun.capture") {
                QSettings capture(Settings::profile() + u"/plugins/winshun.capture.data/capture.ini"_s, QSettings::IniFormat);
                capture.setValue(u"Capture/Hotkey"_s, probeHotkey);
                capture.setValue(u"Capture/PrintScreen"_s, false);
                if (args.contains(u"--capture-collage-probe"_s)) { // Ctrl+S saves there, asking nothing
                    capture.setValue(u"Capture/SaveFolder"_s, QDir::toNativeSeparators(out.filePath(u"saved"_s)));
                    capture.setValue(u"Capture/SaveFormat"_s, valueAfter(args, u"--save-format", u"png"_s));
                }
                if (args.contains(u"--live"_s)) // the presenter too, for a look at it; a key nobody has
                    capture.setValue(u"Capture/PresentHotkey"_s, u"Ctrl+Alt+Shift+F23"_s);
            }
        }
    }
    const bool live = args.contains(u"--live"_s);
    if (live)
        settings.clipboard = true; // its window to look at; the history below, nothing of the user's shown
    const bool activationPaste = args.contains(u"--activation-paste-check"_s);
    const bool gameCheck = args.contains(u"--full-screen-game-check"_s); // GitHub #452
    const bool fieldFocus = gameCheck || args.contains(u"--field-focus-check"_s);
    if (activationPaste || fieldFocus) { // GitHub #432: the clipboard's own chord, nobody else's
        if (!activationPasteChordFree()) {
            qWarning("activation paste: %s is someone else's already", qPrintable(QString(kActivationPasteProbeChord)));
            return 4;
        }
        settings.clipboard = true;
        settings.clipboardHotkey = QString(kActivationPasteProbeChord);
    }
    const bool dialogLive = args.contains(u"--dialog-live-check"_s);
    if (dialogLive && !seedDialogLive(settings, Settings::dataDir(), args))
        return 4;
    const bool dropPieLive = args.contains(u"--drop-pie-live-check"_s);
    if (dropPieLive && !seedDropPieLive(Settings::dataDir(), args))
        return 4;
    settings.save(); // prepared profiles normally skip onboarding
    if (activationPaste
        && !seedActivationPastePicture(Settings::dataDir() + u"/clipboard"_s,
            std::clamp(valueAfter(args, u"--picture-width", u"240"_s).toInt(), 16, 6000)))
        return 4;
    if (fieldFocus && !seedFieldFocus(Settings::dataDir() + u"/clipboard"_s))
        return 4;
    if (live || args.contains(u"--idle-open-check"_s) || args.contains(u"--foreground-use-check"_s)) {
        ClipStore store(Settings::dataDir() + u"/clipboard"_s);
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (!store.open(now)) return 4;
        const QStringList texts = live
            ? QStringList {u"会议纪要：下周三前提交验收报告"_s, u"https://example.com/docs/winshun"_s, u"F:\\项目资料\\2026\\验收报告.pdf"_s,
                  u"SELECT name, size FROM files WHERE size > 1048576;"_s, u"alpha clipboard display fixture"_s, u"beta clipboard display fixture"_s}
            : QStringList {u"alpha clipboard display fixture"_s, u"beta clipboard display fixture"_s};
        for (const QString& text : texts) {
            ClipCapture clip;
            clip.text = text;
            clip.source = u"Display probe"_s;
            if (!store.add(clip, now)) return 4;
        }
        store.flush();
    }
    if (onboardingAction == u"fresh")
        QFile::remove(Settings::filePath()); // only this probe's private profile
    if (onboardingAction == u"legacy") {
        QSettings legacy(Settings::filePath(), QSettings::IniFormat);
        legacy.remove(u"Setup/Completed"_s);
        legacy.sync();
    }
    if (args.contains(u"--legacy-semantic"_s)) {
        QSettings legacy(Settings::filePath(), QSettings::IniFormat);
        legacy.setValue(u"Plugin.winshun.semantic/Enabled"_s, true);
    }
    if (args.contains(u"--legacy-capture"_s)) {
        QSettings legacy(Settings::filePath(), QSettings::IniFormat);
        legacy.setValue(u"Capture/Enabled"_s, true);
        legacy.setValue(u"Capture/Hotkey"_s, probeHotkey);
        legacy.setValue(u"Capture/PrintScreen"_s, false);
    }
    QJsonObject report;
    if (!onboardingAction.isEmpty()) {
        bool passed = false;
        try {
            App app;
            passed = app.start({.background = true}) && probeOnboarding(args, out, report);
        } catch (const std::exception& error) {
            report.insert(u"error"_s, QString::fromUtf8(error.what()));
            say(u"onboarding probe aborted: "_s + QString::fromUtf8(error.what()));
        }
        QByteArray logged;
        if (QFile log(g_logPath); log.open(QIODevice::ReadOnly))
            logged = log.readAll();
        // The probe's own: showOffScreen gives the guide, shown already, new
        // window flags, and Qt a new native handle for them (WindowFrame says so).
        qsizetype expectedWarnings = logged.count("WARNING: Window frame: the window has a new native handle (onboardingWindow), hooked again");
        if (onboardingAction == u"offline" || onboardingAction == u"retry")
            expectedWarnings += logged.count("WARNING: Plugin library: no list from http://127.0.0.1:1/unreachable.json");
        // The screenshot's copy made unreadable on purpose (verify-onboarding.ps1, included-broken): the library instead.
        if (args.contains(u"--copy-fallback"_s))
            expectedWarnings += logged.count("WARNING: Onboarding: screenshot not installed from");
        // The settings file blocked on purpose, to see the guide say it could not save.
        if (report.value(u"checks"_s).toObject().contains(u"blocked_settings_fixture"_s))
            expectedWarnings += logged.count("WARNING: Could not write WinShun.ini status");
        report.insert(u"warnings"_s, g_warnings);
        report.insert(u"expected_warnings"_s, static_cast<int>(expectedWarnings));
        const int unexpected = std::max(0, g_warnings - static_cast<int>(expectedWarnings));
        report.insert(u"unexpected_warnings"_s, unexpected);
        report.insert(u"passed"_s, passed);
        QFile json(out.filePath(u"onboarding.json"_s));
        const bool saved = json.open(QIODevice::WriteOnly) && json.write(QJsonDocument(report).toJson()) > 0;
        const QFileInfo privateProfile(Settings::profile());
        if (privateProfile.fileName().startsWith(u"WinShun-preview-")
            && QDir::cleanPath(privateProfile.absolutePath()).compare(QDir::cleanPath(QDir::tempPath()), Qt::CaseInsensitive) == 0)
            QDir(privateProfile.absoluteFilePath()).removeRecursively();
        else
            return 4;
        return passed && saved ? std::min(unexpected, 100) : 4;
    }
    if (args.contains(u"--ws-plugin-check"_s)) { // a check of its own: none of the startup probe's other measurements
        bool passed = wsPluginFixture(out);
        if (passed) {
            App app;
            passed = app.start({.background = true, .settingsProbe = true, .mcpPipe = kWsPluginPipe}) && probeWsPlugin(app, args, out, report);
        }
        const int warnings = g_warnings; // the App's end included
        report.insert(u"warnings"_s, warnings);
        QFile json(out.filePath(u"ws-plugin.json"_s));
        const bool saved = json.open(QIODevice::WriteOnly) && json.write(QJsonDocument(report).toJson()) > 0;
        QDir(Settings::profile()).removeRecursively();
        say(u"ws plugin: %1, %2 warning(s)"_s.arg(passed ? u"passed"_s : u"FAILED"_s).arg(warnings));
        return passed && saved ? std::min(warnings, 100) : 4;
    }
    {
        // --idle-open-check, --live …: its profile goes once the App is gone.
        // Removed while the App lived, the folder came back as it saved its
        // index or its clipboard on the way out (left in %TEMP%, a run each).
        const auto probeProfile = qScopeGuard([&args] {
            const QFileInfo profile(Settings::profile());
            if ((args.contains(u"--idle-open-check"_s) || args.contains(u"--foreground-use-check"_s) || args.contains(u"--live"_s) || args.contains(u"--activation-paste-check"_s) || args.contains(u"--dialog-live-check"_s) || args.contains(u"--drop-pie-live-check"_s) || args.contains(u"--field-focus-check"_s) || args.contains(u"--full-screen-game-check"_s) || args.contains(u"--drag-refresh-check"_s) || args.contains(u"--expand-hint-check"_s) || args.contains(u"--panel-fill-check"_s) || args.contains(u"--settings-memory-check"_s) || args.contains(u"--settings-reopen-check"_s) || args.contains(u"--settings-search-check"_s) || args.contains(u"--capture-collage-probe"_s)) && profile.fileName().startsWith(u"WinShun-preview-") && QDir::cleanPath(profile.absolutePath()).compare(QDir::cleanPath(QDir::tempPath()), Qt::CaseInsensitive) == 0)
                QDir(profile.absoluteFilePath()).removeRecursively();
        });
        // Before the App is made, so that what it holds from its start is told too.
        if (args.contains(u"--foreground-use-trace"_s) && !(memory::allocationTrace::start() && checkAllocationTrace()))
            return 4;
        if ((args.contains(u"--capture-hotkey-probe"_s) || args.contains(u"--capture-collage-probe"_s))
            && !captureProbeKeyFree(probeHotkey)) {
            qWarning("capture hotkeys: test shortcut unavailable, no input sent");
            return 4;
        }
        App app;
        QElapsedTimer since;
        since.start();
        if (!app.start({.background = true, .settingsProbe = args.contains(u"--settings-reopen-check"_s)
                    || args.contains(u"--settings-memory-check"_s) || args.contains(u"--settings-search-check"_s)}))
            return 4;
        if (args.contains(u"--live"_s))
            return runLive(app, out); // its profile: probeProfile
        if (args.contains(u"--capture-hotkey-probe"_s) && !probeCaptureHotkeys(app, probeHotkey, out, report)) {
            QFile failed(out.filePath(u"capture-hotkey-failed.json"_s));
            if (failed.open(QIODevice::WriteOnly)) failed.write(QJsonDocument(report).toJson());
            return 4;
        }
        if (args.contains(u"--capture-collage-probe"_s)) {
            const bool passed = probeCaptureCollage(app, probeHotkey, valueAfter(args, u"--save-format", u"png"_s), out, report);
            report.insert(u"warnings"_s, g_warnings);
            QFile json(out.filePath(u"capture-collage.json"_s));
            const bool written = json.open(QIODevice::WriteOnly) && json.write(QJsonDocument(report).toJson()) > 0;
            return passed && written ? 0 : 4; // its profile: probeProfile
        }
        report.insert(u"start_ms"_s, static_cast<double>(since.elapsed()));
        pump(std::clamp(valueAfter(args, u"--settle-ms", u"3000"_s).toInt(), 100, 60000));
        if (args.contains(u"--idle-open-check"_s))
            return checkIdleOpen(app, args, out) ? 0 : 4; // its profile goes after the App (probeProfile)
        if (args.contains(u"--foreground-use-check"_s))
            return checkForegroundUse(app, args, out) ? 0 : 4; // its profile likewise
        if (args.contains(u"--drag-refresh-check"_s))
            return checkDragRefresh(app, args, out) ? 0 : 4; // its profile likewise
        if (args.contains(u"--panel-fill-check"_s))
            return checkPanelFill(app, out) ? 0 : 4;
        if (args.contains(u"--expand-hint-check"_s))
            return checkExpandHint(app, args, out) ? 0 : 4; // its profile likewise
        if (args.contains(u"--activation-paste-check"_s))
            return checkActivationPaste(app, args, out) ? 0 : 4; // its profile likewise
        if (args.contains(u"--full-screen-game-check"_s))
            return checkFullScreenGame(app, args, out) ? 0 : 4; // its profile likewise
        if (args.contains(u"--field-focus-check"_s))
            return checkFieldFocus(app, args, out) ? 0 : 4; // its profile likewise
        if (dialogLive)
            return checkDialogLive(app, args, out) ? 0 : 4; // its profile likewise
        if (dropPieLive)
            return checkDropPieLive(app, args, out) ? 0 : 4; // its profile likewise
        if (args.contains(u"--settings-reopen-check"_s))
            return probeSettingsReopen(app, args, out, report) ? 0 : 4;
        if (args.contains(u"--settings-memory-check"_s))
            return probeSettingsMemory(app, out) ? 0 : 4; // its profile likewise
        if (args.contains(u"--settings-search-check"_s))
            return probeSettingsSearch(app, args, out) ? 0 : 4; // its profile likewise
        if ((settings.dialogBar && !probeFileDialog(args, out, dialogSample, report))
            || (typingProbe && !probeFolderTyping(app, out, QDir::toNativeSeparators(settings.indexFolders.front()), report))) {
            QFile failed(out.filePath(u"runtime.json"_s));
            if (failed.open(QIODevice::WriteOnly))
                failed.write(QJsonDocument(report).toJson());
            return 4;
        }

        // Private bytes can be summed; working sets also include shared pages.
        std::vector<DWORD> owned {GetCurrentProcessId()};
        QJsonArray processes;
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE)
            return 4;
        PROCESSENTRY32W entry {sizeof(entry)};
        std::vector<PROCESSENTRY32W> all;
        if (Process32FirstW(snapshot, &entry)) {
            do { all.push_back(entry); } while (Process32NextW(snapshot, &entry));
        }
        CloseHandle(snapshot);
        double totalPrivate = 0;
        for (std::size_t i = 0; i < owned.size(); ++i) {
            for (const auto& process : all) {
                if (process.th32ParentProcessID == owned[i] && std::ranges::find(owned, process.th32ProcessID) == owned.end())
                    owned.push_back(process.th32ProcessID);
            }
            const DWORD pid = owned[i];
            HANDLE handle = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
            if (!handle)
                continue;
            PROCESS_MEMORY_COUNTERS_EX memory {sizeof(memory)};
            if (GetProcessMemoryInfo(handle, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory))) {
                const auto found = std::ranges::find(all, pid, &PROCESSENTRY32W::th32ProcessID);
                processes.append(QJsonObject {{u"pid"_s, static_cast<double>(pid)},
                    {u"name"_s, found == all.end() ? QString() : QString::fromWCharArray(found->szExeFile)},
                    {u"private_bytes"_s, static_cast<double>(memory.PrivateUsage)},
                    {u"working_set_bytes"_s, static_cast<double>(memory.WorkingSetSize)}});
                totalPrivate += static_cast<double>(memory.PrivateUsage);
            }
            CloseHandle(handle);
        }
        report.insert(u"processes"_s, processes);
        report.insert(u"total_private_bytes"_s, totalPrivate);
        report.insert(u"clipboard"_s, settings.clipboard);
        report.insert(u"qt"_s, QString::fromLatin1(qVersion()));
        if (args.contains(u"--runtime-ui"_s)) {
            app.showSettings();
            pump(100);
            QQuickWindow* window = nullptr;
            SettingsEditor* editor = nullptr;
            for (QWindow* candidate : QGuiApplication::allWindows()) {
                if (auto* found = candidate->property("editor").value<SettingsEditor*>()) {
                    editor = found;
                    window = qobject_cast<QQuickWindow*>(candidate);
                    break;
                }
            }
            if (!window || !editor)
                return 4;
            showOffScreen(window);
        QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, window->property("pluginsPage")), Q_ARG(QVariant, QVariant(0)));
        settle(window, 3);
        report.insert(u"recovery_before"_s, editor->plugins()->recoveryMessage());
        if (args.contains(u"--install-gallery"_s)) {
            auto requests = std::make_shared<int>(0);
            const auto connection = QObject::connect(editor->plugins(), &PluginSettings::confirmationNeeded, editor,
                [requests](const QVariantMap&) { ++*requests; });
            const auto disconnect = qScopeGuard([&] { QObject::disconnect(connection); });
            auto* gallery = editor->plugins()->gallery();
            QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, window->property("pluginsPage")), Q_ARG(QVariant, QVariant(1)));
            gallery->setActive(true);
            QElapsedTimer waiting;
            waiting.start();
            while (gallery->fetching() && waiting.elapsed() < 15000)
                pump(20);
            const QString id = valueAfter(args, u"--install-gallery");
            settle(window, 3);
            QObject* install = visualNamed(window->contentItem(), u"installPlugin-"_s + id);
            if (!install || !install->property("enabled").toBool())
                return 4;
            QMetaObject::invokeMethod(install, "clicked");
            while (gallery->downloading() && waiting.elapsed() < 15000)
                pump(20);
            report.insert(u"permission_requests"_s, *requests);
            report.insert(u"enabled_before_consent"_s, QSettings(Settings::filePath(), QSettings::IniFormat).value(u"Plugin."_s + id + u"/Enabled"_s).toBool());
            settle(window, 3);
            if (!saveGrab(window, out.filePath(u"install-permission.png"_s)))
                return 4;
            if (args.contains(u"--approve-install"_s))
                editor->plugins()->confirmEnable(id);
            else
                editor->plugins()->declineEnable(id);
            report.insert(u"enabled_after_consent"_s, QSettings(Settings::filePath(), QSettings::IniFormat).value(u"Plugin."_s + id + u"/Enabled"_s).toBool());
        }
        if (args.contains(u"--retry-index"_s)) {
            _wputenv_s(L"WINSHUN_PLUGIN_INDEX", valueAfter(args, u"--retry-index").toStdWString().c_str());
            QObject* retry = visualNamed(window->contentItem(), u"retryPluginRecovery"_s);
            if (!retry)
                return 4;
            QMetaObject::invokeMethod(retry, "clicked");
        }
        if (args.contains(u"--local-package"_s))
            editor->plugins()->install(valueAfter(args, u"--local-package"));
        QElapsedTimer waiting;
        waiting.start();
        while (editor->plugins()->recovering() && waiting.elapsed() < 15000)
            pump(20);
        const bool captureInstalled = QFileInfo::exists(Settings::profile() + u"/plugins/winshun.capture/plugin.json"_s);
        const auto captureRunning = [&] {
            auto* list = editor->plugins()->list();
            for (int row = 0; row < list->rowCount(); ++row) {
                const QModelIndex at = list->index(row);
                if (list->data(at, PluginListModel::IdRole).toString() == u"winshun.capture")
                    return list->data(at, PluginListModel::StatusRole).toString().startsWith(PluginSettings::tr("运行中"));
            }
            return false;
        };
        const QString readyFile = valueAfter(args, u"--probe-ready-file");
        waiting.restart();
        while (captureInstalled && (!captureRunning() || (!readyFile.isEmpty() && !QFileInfo::exists(readyFile)))
            && waiting.elapsed() < 5000)
            pump(20);
        report.insert(u"recovery_after"_s, editor->plugins()->recoveryMessage());
        report.insert(u"recovering"_s, editor->plugins()->recovering());
        report.insert(u"capture_installed"_s, captureInstalled);
        report.insert(u"capture_running"_s, captureRunning());
        QSettings capture(Settings::profile() + u"/plugins/winshun.capture.data/capture.ini"_s, QSettings::IniFormat);
        report.insert(u"capture_hotkey"_s, capture.value(u"Capture/Hotkey"_s).toString());
        if (!saveGrab(window, out.filePath(u"runtime-recovery.png"_s)))
            return 4;
        }
        report.insert(u"warnings"_s, g_warnings);
    }
    QFile json(out.filePath(u"runtime.json"_s));
    const bool saved = json.open(QIODevice::WriteOnly) && json.write(QJsonDocument(report).toJson()) > 0;
    if (!forgetRuntimeIdentity()) {
        qWarning("runtime probe: could not forget its temporary LocalSend identity; profile kept at %s", qPrintable(Settings::profile()));
        return 4;
    }
    QDir(Settings::profile()).removeRecursively();
    say(u"production App startup: isolated profile, %1 process(es), %2 MiB private, %3 warning(s)"_s
        .arg(report.value(u"processes"_s).toArray().size()).arg(report.value(u"total_private_bytes"_s).toDouble() / 1048576.0, 0, 'f', 1).arg(g_warnings));
    return saved ? std::min(g_warnings, 100) : 4;
}

} // namespace ws::preview

#pragma optimize("", on)
