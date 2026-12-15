// Uses an owned window and temporary commands. No global keystrokes, user
// files or shell configuration are changed; foreground is restored afterward.
#include "FolderMenu.h"
#include "AppCatalog.h"
#include "Favorites.h"
#include "FileIconProvider.h"
#include "History.h"
#include "Phosphor.h"
#include "PhosphorGlyph.h"
#include "PointerAim.h"
#include "StyleHook.h"
#include "SystemCatalog.h"
#include "SystemTheme.h"
#include "platform/WindowEffects.h"

#include <QDir>
#include <memory>
#include <QGuiApplication>
#include <QStandardPaths>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QWindow>
#include <QScopeGuard>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlExpression>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QQuickItemGrabResult>
#include <QScreen>
#include <QStyleHints>
#include <QFontDatabase>
#include <QCursor>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QWheelEvent>
#include <cmath>
#include <commctrl.h>
#include <dwmapi.h>

namespace {
// Owned desktop-shaped windows: never changes Explorer or desktop settings.
class DesktopFixture {
public:
    HWND root = nullptr, view = nullptr, list = nullptr;
    DesktopFixture(const wchar_t* host)
    {
        const HINSTANCE instance = ::GetModuleHandleW(nullptr);
        for (const wchar_t* name : {host, L"SHELLDLL_DefView"}) {
            WNDCLASSW wc {};
            wc.lpfnWndProc = ::DefWindowProcW;
            wc.hInstance = instance;
            wc.lpszClassName = name;
            ::RegisterClassW(&wc);
        }
        INITCOMMONCONTROLSEX controls {sizeof controls, ICC_LISTVIEW_CLASSES};
        ::InitCommonControlsEx(&controls);
        root = ::CreateWindowExW(
            0, host, L"WinShun owned desktop test", WS_POPUP, 120, 120, 480, 320, nullptr, nullptr, instance, nullptr);
        view = ::CreateWindowExW(
            0, L"SHELLDLL_DefView", L"", WS_CHILD | WS_VISIBLE, 0, 0, 480, 320, root, nullptr, instance, nullptr);
        list = ::CreateWindowExW(
            0, WC_LISTVIEWW, L"", WS_CHILD | LVS_ICON, 0, 0, 480, 320, view, nullptr, instance, nullptr);
    }
    ~DesktopFixture() { ::DestroyWindow(root); }
    POINT point() const
    {
        POINT p {300, 220};
        ::ClientToScreen(root, &p);
        return p;
    }
    void show(bool viewVisible)
    {
        ::ShowWindow(view, viewVisible ? SW_SHOW : SW_HIDE);
        ::SetWindowPos(root, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
};
} // namespace

using namespace ws;
using namespace Qt::StringLiterals;

// A long folder name of `length` characters that reads as a real name. The
// menus of this test are shown on the screen: one character repeated ("长长长…")
// looks like garbled text to whoever watches the run.
static QString longFolderName(int length)
{
    const QString name = u"二〇二六年度华东区域重点客户合同归档与项目验收资料汇总以及各部门季度工作总结"
                         u"和下一年度预算规划讨论会议纪要含全部附件扫描件与签字盖章版本最终定稿"
                         u"请勿随意修改或删除如需更新请先联系档案管理员登记备案"_s;
    Q_ASSERT(length <= name.size());
    return name.left(length);
}

class FolderMenuTest : public QObject {
    Q_OBJECT

    static QQuickItem* visualItem(QQuickItem* root, const QString& name)
    {
        if (root->objectName() == name)
            return root;
        for (auto* child : root->childItems()) {
            if (auto* found = visualItem(child, name))
                return found;
        }
        return nullptr;
    }

    static int entryIn(const QVariantList& entries, const QString& title)
    {
        for (const auto& value : entries) {
            const auto row = value.toMap();
            if (row.value(u"text"_s).toString() == title && row.contains(u"action"_s))
                return row.value(u"action"_s).toInt();
            if (const int child = entryIn(row.value(u"children"_s).toList(), title); child >= 0)
                return child;
        }
        return -1;
    }
    static int entry(const FolderMenu& menu, const QString& title) { return entryIn(menu.entries(), title); }

    // Where the pointer is, for the menu (FolderMenu::setCursorSource) and
    // for Qt: QTest moves Qt's pointer, never the system's. Going from one
    // window to another, the one left is told, as Windows tells it.
    struct Pointer {
        QPoint at {-30000, -30000};
        QPointer<QWindow> over;
        void leave()
        {
            if (over) {
                QEvent left(QEvent::Leave);
                QCoreApplication::sendEvent(over, &left);
            }
            over = nullptr;
        }
        void moveTo(QWindow* window, QPoint local)
        {
            if (over != window)
                leave();
            over = window;
            at = window->mapToGlobal(local);
            QTest::mouseMove(window, local);
        }
        // A window came under the pointer, which has not moved: Windows tells
        // that one where the pointer is.
        void cameUnder(QWindow* window)
        {
            if (over != window)
                leave();
            over = window;
            QTest::mouseMove(window, window->mapFromGlobal(at));
        }
        void click(QWindow* window, QPoint local)
        {
            moveTo(window, local);
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, local);
        }
        void rightClick(QWindow* window, QPoint local)
        {
            moveTo(window, local);
            QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier, local);
        }
    };

    // The production menu (FolderMenuWindow.qml) for `menu`.
    static std::unique_ptr<QObject> load(QQmlEngine& engine, FolderMenu& menu)
    {
        QQmlComponent component(&engine, QUrl::fromLocalFile(QStringLiteral(WINSHUN_QML_DIR) + u"/FolderMenuWindow.qml"_s));
        std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"folderMenu"_s, QVariant::fromValue(&menu)}}));
        if (!object)
            qWarning().noquote() << component.errorString();
        return object;
    }
    static QVariant value(QObject* object, const QString& script)
    {
        QQmlExpression expression(qmlContext(object), object, script);
        const QVariant result = expression.evaluate();
        if (expression.hasError())
            qWarning().noquote() << expression.error().toString();
        return result;
    }
    // The window showing column `visual` of the menu (0: the menu's own).
    static QQuickWindow* column(QObject* menu, int visual)
    {
        return visual == 0 ? qobject_cast<QQuickWindow*>(menu)
                           : menu->findChild<QQuickWindow*>(u"folderMenuColumn%1"_s.arg(visual));
    }
    static QQuickItem* rowItem(QQuickWindow* window, int index)
    {
        return window ? visualItem(window->contentItem(), u"folderMenuEntry%1"_s.arg(index)) : nullptr;
    }
    // A point on row `index`, `across` of the way along it.
    static QPoint on(QQuickWindow* window, int index, qreal across = 0.3)
    {
        auto* item = rowItem(window, index);
        return item ? item->mapToScene(QPointF(item->width() * across, item->height() / 2)).toPoint() : QPoint(-1, -1);
    }
    static QPoint arrowOf(QQuickWindow* window, int index)
    {
        auto* item = window ? visualItem(window->contentItem(), u"folderMenuArrow%1"_s.arg(index)) : nullptr;
        return item ? item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint() : QPoint(-1, -1);
    }
    static qreal topOf(QQuickWindow* window, int index)
    {
        auto* item = rowItem(window, index);
        return item ? item->mapToGlobal(QPointF(0, 0)).y() : -1e6;
    }
    static bool aligned(qreal a, qreal b) { return std::abs(a - b) <= 1.01; }
    // Inside the work area `area`, 8 px from its edges (a pixel either way).
    static bool inside(const QRect& area, const QWindow* window)
    {
        const QRect r = window->geometry();
        return r.x() >= area.x() + 7 && r.y() >= area.y() + 7 && r.x() + r.width() <= area.x() + area.width() - 7
            && r.y() + r.height() <= area.y() + area.height() - 7;
    }
    static HWND handle(QWindow* window) { return reinterpret_cast<HWND>(window->winId()); }
    // A window on the screen's own pixels (Qt's whole ones are 1.5 of them at 150 %).
    static QRect screenRect(QWindow* window)
    {
        RECT r {};
        ::GetWindowRect(handle(window), &r);
        return QRect(QPoint(r.left, r.top), QSize(r.right - r.left, r.bottom - r.top));
    }
    // The edge Windows draws inside a window, in the screen's pixels: DWM's on
    // Windows 11 (DWMWA_VISIBLE_FRAME_BORDER_THICKNESS), WindowEdge's on 10.
    static int frameBorder(QWindow* window)
    {
        UINT thickness = 0;
        if (SUCCEEDED(::DwmGetWindowAttribute(handle(window), 37, &thickness, sizeof thickness)) && thickness > 0)
            return static_cast<int>(thickness);
        return std::max(1, qRound(window->devicePixelRatio()));
    }
    // `next` beside `before` (side 1: on its right), the border they share
    // one line on the screen's pixels (#348: one off, it was a 3 px seam).
    // Empty when so, else what is not.
    static QByteArray seam(QWindow* before, QWindow* next, int side)
    {
        const QRect a = screenRect(before), b = screenRect(next);
        const int border = frameBorder(before);
        const bool shared = side > 0 ? b.x() == a.x() + a.width() - border : b.x() + b.width() == a.x() + border;
        return shared ? QByteArray()
                      : u"side %1: %2..%3 then %4..%5, border %6"_s.arg(side).arg(a.x()).arg(a.x() + a.width())
                            .arg(b.x()).arg(b.x() + b.width()).arg(border).toUtf8();
    }
    // Where row `index` starts on the screen's own pixels.
    static qreal screenTop(QQuickWindow* window, int index)
    {
        auto* item = rowItem(window, index);
        return item ? screenRect(window).y() + item->mapToScene(QPointF(0, 0)).y() * window->devicePixelRatio() : -1e6;
    }
    // Whether `top` is in front of `below` on the screen.
    static bool inFront(QWindow* top, QWindow* below)
    {
        for (HWND h = ::GetWindow(handle(top), GW_HWNDNEXT); h; h = ::GetWindow(h, GW_HWNDNEXT)) {
            if (h == handle(below))
                return true;
        }
        return false;
    }
    // The wheel turned over `local` of `window` (towards the user: negative).
    static void wheel(QWindow* window, QPoint local, int notches)
    {
        QWheelEvent event(QPointF(local), QPointF(window->mapToGlobal(local)), QPoint(), QPoint(0, 120 * notches),
            Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QTest::lastMouseTimestamp += 300; // on QTest's clock, after its pointer's moves
        event.setTimestamp(QTest::lastMouseTimestamp);
        QCoreApplication::sendEvent(window, &event);
    }
    static QVariantMap group(const QString& text, const QVariantList& children)
    {
        return {{u"text"_s, text}, {u"glyph"_s, u"\uE8B7"_s}, {u"children"_s, children}};
    }
    static QVariantMap leaf(const QString& text) { return {{u"text"_s, text}, {u"glyph"_s, u"\uE8B7"_s}, {u"action"_s, 0}}; }
    // Somewhere on the screen away from the system's pointer, which the tests
    // never move: a window that came under it would get its moves too.
    static QRect awayFromPointer(QSize size)
    {
        const QRect screen = QGuiApplication::primaryScreen()->availableGeometry();
        const QPoint cursor = QCursor::pos();
        const int left = screen.x() + 16, right = screen.x() + screen.width() - size.width() - 16;
        const int top = screen.y() + 16, bottom = screen.y() + screen.height() - size.height() - 16;
        for (const QPoint corner : {QPoint(left, top), QPoint(right, top), QPoint(left, bottom), QPoint(right, bottom)}) {
            if (!QRect(corner, size).adjusted(-24, -24, 24, 24).contains(cursor))
                return QRect(corner, size);
        }
        return QRect(QPoint(left, top), size);
    }
    // A plain window under the menu for screenEvidence; none unless
    // WINSHUN_MENU_EVIDENCE asks for evidence.
    static std::unique_ptr<QQuickWindow> backdrop(const QRect& area, bool dark)
    {
        if (qEnvironmentVariableIsEmpty("WINSHUN_MENU_EVIDENCE"))
            return {};
        auto window = std::make_unique<QQuickWindow>();
        window->setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus);
        window->setProperty("_q_showWithoutActivating", true);
        window->setColor(dark ? QColor(0x1f, 0x23, 0x29) : QColor(0xe3, 0xe8, 0xee));
        window->setGeometry(area.adjusted(-40, -40, 40, 40));
        window->show();
        return window;
    }
    // The screen where the columns are, as Windows shows them (DWM's corners,
    // edges and shadows), over the backdrop: WINSHUN_MENU_EVIDENCE only.
    static bool screenEvidence(const QList<QQuickWindow*>& windows, const QString& name)
    {
        const QString folder = qEnvironmentVariable("WINSHUN_MENU_EVIDENCE");
        if (folder.isEmpty())
            return true;
        QTest::qWait(400); // revealed (FolderMenu::showColumn), the highlights where they go
        QRect bounds;
        for (const QQuickWindow* window : windows)
            bounds |= window->geometry();
        QScreen* screen = windows.first()->screen();
        const QRect whole = screen->geometry();
        bounds = bounds.adjusted(-20, -20, 20, 20) & whole;
        const QPixmap shot = screen->grabWindow(0, bounds.x() - whole.x(), bounds.y() - whole.y(), bounds.width(), bounds.height());
        const QString scale = QString::number(qRound(screen->devicePixelRatio() * 100));
        return QDir().mkpath(folder) && shot.save(folder + u'/' + name + u'-' + scale + u".png"_s);
    }

private slots:
    void initTestCase()
    {
        phosphor::loadFonts();
        qmlRegisterUncreatableType<FolderMenu>("WinShun", 1, 0, "FolderMenu", u"Provided by the application"_s);
        qmlRegisterSingletonType<SystemTheme>(
            "WinShun", 1, 0, "SystemTheme", [](QQmlEngine*, QJSEngine*) -> QObject* { return new SystemTheme; });
        qmlRegisterType<PhosphorGlyph>("WinShun", 1, 0, "PhosphorGlyph");
        qmlRegisterType<StyleHook>("WinShun", 1, 0, "StyleHook");
        qmlRegisterType<PointerAim>("WinShun", 1, 0, "PointerAim");
        const QUrl folder = QUrl::fromLocalFile(QStringLiteral(WINSHUN_QML_DIR) + u'/');
        qmlRegisterSingletonType(folder.resolved(QUrl(u"Theme.qml"_s)), "WinShun", 1, 0, "Theme");
        QFile data(QCoreApplication::applicationDirPath() + u"/fonts/AlibabaPuHuiTi-3-55-Regular.ttf"_s);
        QVERIFY(data.open(QIODevice::ReadOnly));
        const int font = QFontDatabase::addApplicationFontFromData(data.readAll());
        if (font >= 0)
            QGuiApplication::setFont(QFont(QFontDatabase::applicationFontFamilies(font).first()));
    }

    void hiddenDesktopIcons_data()
    {
        QTest::addColumn<QString>("host");
        QTest::addColumn<bool>("viewVisible");
        QTest::newRow("progman-background") << QStringLiteral("Progman") << false;
        QTest::newRow("progman-defview") << QStringLiteral("Progman") << true;
        QTest::newRow("worker-background") << QStringLiteral("WorkerW") << false;
        QTest::newRow("worker-defview") << QStringLiteral("WorkerW") << true;
    }

    void hiddenDesktopIcons()
    {
        QFETCH(QString, host);
        QFETCH(bool, viewVisible);
        const HWND previous = ::GetForegroundWindow();
        const auto restore = qScopeGuard([&] {
            if (::IsWindow(previous))
                ::SetForegroundWindow(previous);
        });
        DesktopFixture desktop(reinterpret_cast<const wchar_t*>(host.utf16()));
        QVERIFY(desktop.root && desktop.view && desktop.list);
        desktop.show(viewVisible);
        const POINT pt = desktop.point();
        const HWND clicked = ::WindowFromPoint(pt);
        QCOMPARE(clicked, viewVisible ? desktop.view : desktop.root);
        const auto hit = folderview::classifyMenu(clicked, pt);
        QCOMPARE(hit.surface, folderview::Surface::Desktop);
        QCOMPARE(hit.view, clicked);
        folderview::BlankTrace trace;
        QVERIFY(folderview::isBlank(hit, &trace));
        QCOMPARE(QByteArray(trace.by), QByteArray("desktop-background"));
        QWindow menuWindow;
        FolderMenu menu(nullptr, nullptr);
        menu.setWindow(&menuWindow);
        menu.setOptions(false, true, false, false);
        QSignalSpy popup(&menu, &FolderMenu::popupRequested);
        menu.doubleClicked(clicked, pt);
        QTest::qWait(30);
        QCOMPARE(popup.size(), 0); // the desktop switch still takes priority
    }

    void desktopCanvasGuards()
    {
        const HWND previous = ::GetForegroundWindow();
        const auto restore = qScopeGuard([&] {
            if (::IsWindow(previous))
                ::SetForegroundWindow(previous);
        });
        DesktopFixture desktop(L"Progman");
        desktop.show(true);
        const POINT pt = desktop.point();
        auto hit = folderview::classifyMenu(desktop.view, pt);
        QCOMPARE(hit.surface, folderview::Surface::Desktop);
        QVERIFY(folderview::isBlank(hit));
        // Showing the icons covers the background. Keep the original icon
        // list path, and reject a delayed background hit after that change.
        ::ShowWindow(desktop.list, SW_SHOW);
        QCOMPARE(::WindowFromPoint(pt), desktop.list);
        QVERIFY(!folderview::isBlank(hit));
        QCOMPARE(folderview::classifyMenu(desktop.list, pt).view, desktop.list);
        QCOMPARE(folderview::classify(desktop.view, pt).surface, folderview::Surface::None);
        ::ShowWindow(desktop.list, SW_HIDE);
        const HWND edit = ::CreateWindowExW(0, L"Edit", L"", WS_CHILD | WS_VISIBLE, 0, 0, 480, 320, desktop.view,
            nullptr, ::GetModuleHandleW(nullptr), nullptr);
        QVERIFY(edit);
        QCOMPARE(::WindowFromPoint(pt), edit);
        QCOMPARE(folderview::classifyMenu(edit, pt).surface, folderview::Surface::None);
        QVERIFY(!folderview::isBlank(hit));
        ::DestroyWindow(edit);
        QVERIFY(folderview::isBlank(hit));
        ::DestroyWindow(desktop.view);
        desktop.view = desktop.list = nullptr;
        // A similarly named application window without a desktop view is
        // not accepted; the actual shell's wallpaper hosts are separate.
        QCOMPARE(folderview::classifyMenu(desktop.root, pt).surface, folderview::Surface::None);
        QVERIFY(!folderview::sameDesktop(desktop.root, ::GetShellWindow()));
    }

    void commandsAndSettings()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const HWND previous = ::GetForegroundWindow();
        auto restore = qScopeGuard([previous] {
            if (previous && ::IsWindow(previous))
                ::SetForegroundWindow(previous);
        });
        QWindow source;
        source.setTitle(u"WinShun folder menu test"_s);
        source.resize(320, 160);
        source.show();
        QVERIFY(QTest::qWaitForWindowExposed(&source));
        win::bringToFront(&source);
        QTRY_COMPARE_WITH_TIMEOUT(::GetForegroundWindow(), reinterpret_cast<HWND>(source.winId()), 3000);

        Favorites favorites(temporary.filePath(u"favorites.json"_s));
        const QString output = temporary.filePath(u"command-ran.txt"_s);
        QString quotedOutput = QDir::toNativeSeparators(output);
        quotedOutput.replace(u'\'', u"''"_s);
        Favorite command {Favorite::Kind::Command, u"winshun-command:menu-test"_s, u"Test command"_s, u"test"_s,
            u"powershell.exe -NoProfile -NonInteractive -Command \"[IO.File]::WriteAllText('"_s + quotedOutput
                + u"',(Get-Location).Path)\""_s,
            temporary.path()};
        command.silent = true;
        QVERIFY(favorites.add(command));
        QWindow menuWindow;
        FolderMenu menu(nullptr, &favorites);
        menu.setWindow(&menuWindow);
        menu.setRecordHistory(false);
        menu.setGroups(true, false, false);
        QSignalSpy changed(&menu, &FolderMenu::entriesChanged);
        QSignalSpy settings(&menu, &FolderMenu::settingsRequested);
        QSignalSpy menuSettings(&menu, &FolderMenu::menuSettingsRequested);
        QSignalSpy notice(&menu, &FolderMenu::notice);

        const auto open = [&] {
            changed.clear();
            menu.hotkeyPressed();
            return changed.wait(5000);
        };
        QVERIFY(open());
        const int settingsIndex = entry(menu, u"菜单设置…"_s);
        const int commandIndex = entry(menu, command.name);
        QVERIFY(settingsIndex >= 0);
        QVERIFY(commandIndex >= 0);
        // The menu's own row: its settings, not the window wherever it was left.
        menu.trigger(settingsIndex);
        QCOMPARE(menuSettings.size(), 1);
        QCOMPARE(settings.size(), 0);

        QVERIFY(open());
        menu.trigger(entry(menu, command.name));
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(output), 10000);
        QFile file(output);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(QDir::cleanPath(QString::fromUtf8(file.readAll())), QDir::cleanPath(temporary.path()));
        QCOMPARE(notice.size(), 0);

        // The visible entry keeps the command's identity, not its old row.
        QVERIFY(open());
        const int removedIndex = entry(menu, command.name);
        QVERIFY(removedIndex >= 0);
        QVERIFY(favorites.remove(command.path));
        menu.trigger(removedIndex);
        QCOMPARE(notice.size(), 1);
        QVERIFY(notice.first().first().toString().contains(u"已移除"));
    }

    // Win顺's settings and a plugin's kept among the favorites (GitHub #389,
    // #390) open in Win顺, never through the shell.
    void ownPlaceFavorites()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const HWND previous = ::GetForegroundWindow();
        auto restore = qScopeGuard([previous] {
            if (previous && ::IsWindow(previous))
                ::SetForegroundWindow(previous);
        });
        QWindow source;
        source.setTitle(u"WinShun folder menu test"_s);
        source.resize(320, 160);
        source.show();
        QVERIFY(QTest::qWaitForWindowExposed(&source));
        win::bringToFront(&source);
        QTRY_COMPARE_WITH_TIMEOUT(::GetForegroundWindow(), reinterpret_cast<HWND>(source.winId()), 3000);

        SystemCatalog places;
        PlaceList own;
        PlaceInfo settings;
        settings.name = u"Win顺 设置"_s;
        settings.key = u"winshun/settings"_s;
        settings.command = kSettingsCommand.toString();
        settings.kind = AppKind::Tool;
        own.push_back(settings);
        PlaceInfo capture;
        capture.name = u"截图录屏 设置"_s;
        capture.key = u"winshun/settings/plugin/winshun.capture"_s;
        capture.command = kPluginSettingsCommand.toString() + u"winshun.capture"_s;
        capture.kind = AppKind::Tool;
        own.push_back(capture);
        // A page and an option of the settings (GitHub #601): Win顺's own to open as well.
        PlaceInfo page;
        page.name = u"Win顺 设置 › 剪贴板"_s;
        page.key = u"winshun/settings/clipboard"_s;
        page.command = kSettingsPlaceCommand.toString() + u"clipboard"_s;
        page.kind = AppKind::Tool;
        own.push_back(page);
        PlaceInfo option;
        option.name = u"Win顺 设置 › 常规 › 自动检查更新"_s;
        option.key = u"winshun/settings/option/Update/Automatic"_s;
        option.command = kSettingsOptionCommand.toString() + u"Update/Automatic"_s;
        option.kind = AppKind::Tool;
        own.push_back(option);
        places.setOwnPlaces(std::move(own));

        Favorites favorites(temporary.filePath(u"favorites.json"_s));
        QVERIFY(favorites.add({Favorite::Kind::Place, settings.path(), u"我的设置"_s, u"sz"_s}));
        QVERIFY(favorites.add({Favorite::Kind::Place, capture.path(), u"截图设置"_s, u"jt"_s}));
        QVERIFY(favorites.add({Favorite::Kind::Place, page.path(), u"剪贴板设置"_s, {}}));
        QVERIFY(favorites.add({Favorite::Kind::Place, option.path(), u"更新设置"_s, {}}));
        QWindow menuWindow;
        FolderMenu menu(nullptr, &favorites);
        menu.setCatalogs(nullptr, &places);
        menu.setWindow(&menuWindow);
        menu.setRecordHistory(false);
        menu.setGroups(true, false, false);
        QSignalSpy changed(&menu, &FolderMenu::entriesChanged);
        QSignalSpy opened(&menu, &FolderMenu::settingsRequested);
        QSignalSpy menuSettings(&menu, &FolderMenu::menuSettingsRequested);
        QSignalSpy plugin(&menu, &FolderMenu::pluginSettingsRequested);
        QSignalSpy notice(&menu, &FolderMenu::notice);
        const auto open = [&] {
            changed.clear();
            menu.hotkeyPressed();
            return changed.wait(5000);
        };
        QVERIFY(open());
        menu.trigger(entry(menu, u"截图设置"_s));
        QCOMPARE(plugin.size(), 1);
        QCOMPARE(plugin.first().first().toString(), u"winshun.capture"_s);
        QVERIFY(open());
        menu.trigger(entry(menu, u"我的设置"_s));
        QCOMPARE(opened.size(), 1);
        QCOMPARE(menuSettings.size(), 0); // the favorite is Win顺's settings as a whole
        QSignalSpy within(&menu, &FolderMenu::settingsPlaceRequested);
        QVERIFY(open());
        menu.trigger(entry(menu, u"剪贴板设置"_s));
        QVERIFY(open());
        menu.trigger(entry(menu, u"更新设置"_s));
        QCOMPARE(within.size(), 2);
        QCOMPARE(within.at(0).first().toString(), u"winshun:settings/clipboard"_s);
        QCOMPARE(within.at(1).first().toString(), u"winshun:settings/option/Update/Automatic"_s);
        QCOMPARE(opened.size(), 1); // neither is the settings as a whole, nor a plugin's
        QCOMPARE(plugin.size(), 1);
        QCOMPARE(notice.size(), 0);
    }

    // A web favorite (添加网址): listed with the others, chosen it asks for its
    // page in the browser chosen for web pages, not run as a command line.
    void webPageFavorite()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const HWND previous = ::GetForegroundWindow();
        auto restore = qScopeGuard([previous] {
            if (previous && ::IsWindow(previous))
                ::SetForegroundWindow(previous);
        });
        QWindow source;
        source.setTitle(u"WinShun folder menu test"_s);
        source.resize(320, 160);
        source.show();
        QVERIFY(QTest::qWaitForWindowExposed(&source));
        win::bringToFront(&source);
        QTRY_COMPARE_WITH_TIMEOUT(::GetForegroundWindow(), reinterpret_cast<HWND>(source.winId()), 3000);

        Favorites favorites(temporary.filePath(u"favorites.json"_s));
        QVERIFY(favorites.add(addressFavorite(u"https://www.zhihu.com/"_s, u"知乎"_s)));
        QWindow menuWindow;
        FolderMenu menu(nullptr, &favorites);
        menu.setWindow(&menuWindow);
        menu.setRecordHistory(false);
        menu.setGroups(true, false, false);
        QSignalSpy changed(&menu, &FolderMenu::entriesChanged);
        QSignalSpy pages(&menu, &FolderMenu::webPageRequested);
        changed.clear();
        menu.hotkeyPressed();
        QVERIFY(changed.wait(5000));
        menu.trigger(entry(menu, u"知乎"_s));
        QCOMPARE(pages.size(), 1);
        QCOMPARE(pages.first().first().toString(), u"https://www.zhihu.com/"_s);
    }

    // Copy path (GitHub #137): on the desktop the folder is the Desktop
    // directory; the entry puts it on the clipboard as plain native text, and
    // its switch hides it. Where there is no folder (the hotkey over a window
    // that is not a file manager) the entry is not offered at all.
    void copyPath()
    {
        const HWND previous = ::GetForegroundWindow();
        const auto restore = qScopeGuard([&] {
            if (::IsWindow(previous))
                ::SetForegroundWindow(previous);
        });
        DesktopFixture desktop(L"WorkerW");
        QVERIFY(desktop.root && desktop.view && desktop.list);
        desktop.show(true);
        const POINT pt = desktop.point();
        const HWND clicked = ::WindowFromPoint(pt);
        QCOMPARE(clicked, desktop.view);
        // The menu only comes up where it was asked for: put the fixture in front.
        std::unique_ptr<QWindow> wrapped(QWindow::fromWinId(reinterpret_cast<WId>(desktop.root)));
        win::bringToFront(wrapped.get());
        QTRY_COMPARE_WITH_TIMEOUT(::GetForegroundWindow(), desktop.root, 3000);

        QWindow menuWindow;
        FolderMenu menu(nullptr, nullptr);
        menu.setWindow(&menuWindow);
        menu.setRecordHistory(false);
        QString copied; // never the real clipboard: it feeds Win+V and Win顺 history
        menu.setClipboardWriter([&](const QString& text) { copied = text; });
        menu.setOptions(false, false, true, false);
        menu.setGroups(false, true, false);
        QSignalSpy changed(&menu, &FolderMenu::entriesChanged);
        const auto open = [&] {
            changed.clear();
            menu.doubleClicked(clicked, pt);
            return changed.wait(5000);
        };

        QVERIFY(open());
        const int copy = entry(menu, u"复制路径"_s);
        QVERIFY(copy >= 0);
        QVERIFY(entry(menu, u"菜单设置…"_s) > copy); // between search and the shells, above Settings
        menu.trigger(copy);
        QCOMPARE(copied,
            QDir::toNativeSeparators(QStandardPaths::writableLocation(QStandardPaths::DesktopLocation)));

        // Open folders other than this one only (GitHub #393): never an empty "0" group.
        menu.setGroups(false, false, true);
        menu.setInlineCounts(0, 0, 0);
        QVERIFY(open());
        if (const int windows = entry(menu, u"已打开的文件夹"_s); windows >= 0)
            QVERIFY(!menu.entries().at(windows).toMap().value(u"children"_s).toList().isEmpty());
        menu.setGroups(false, true, false);

        menu.setItems(true, false, true, true, true, true);
        QVERIFY(open());
        QCOMPARE(entry(menu, u"复制路径"_s), -1);
        QVERIFY(entry(menu, u"菜单设置…"_s) >= 0);
    }

    void noFolderNoCopyPath()
    {
        QWindow source;
        source.setTitle(u"WinShun folder menu test"_s);
        source.resize(320, 160);
        source.show();
        QVERIFY(QTest::qWaitForWindowExposed(&source));
        win::bringToFront(&source);
        QTRY_COMPARE_WITH_TIMEOUT(::GetForegroundWindow(), reinterpret_cast<HWND>(source.winId()), 3000);
        QWindow menuWindow;
        FolderMenu menu(nullptr, nullptr);
        menu.setWindow(&menuWindow);
        menu.setRecordHistory(false);
        QSignalSpy changed(&menu, &FolderMenu::entriesChanged);
        menu.hotkeyPressed();
        QVERIFY(changed.wait(5000));
        QCOMPARE(entry(menu, u"复制路径"_s), -1);
        QVERIFY(entry(menu, u"菜单设置…"_s) >= 0);
    }

    // The recent folders as they are now, not as they were when the menu was
    // last up: it came with the list gathered after the showing before (the
    // first with the one gathered at startup), so a folder just used was not
    // there and a cleared history still was.
    void recentFoldersAreCurrentWhenShown()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        qputenv("WINSHUN_RECENT", "own"); // Win顺's history alone, not this user's Windows list
        const auto restore = qScopeGuard([] { qunsetenv("WINSHUN_RECENT"); });
        const QDir root(temporary.path());
        QVERIFY(root.mkdir(u"合同"_s));
        QVERIFY(root.mkdir(u"照片"_s));
        const QString older = QDir::toNativeSeparators(root.filePath(u"合同"_s));
        const QString newer = QDir::toNativeSeparators(root.filePath(u"照片"_s));
        History history(temporary.filePath(u"history.txt"_s));
        history.record(older, 1'000);

        // Asked for by the hotkey over whatever is in front, and never put on
        // the screen: the window given to it is not shown.
        if (!::GetForegroundWindow())
            QSKIP("No window is in front to ask the menu over");
        QWindow menuWindow;
        FolderMenu menu(&history, nullptr);
        menu.setWindow(&menuWindow);
        menu.setGroups(false, true, false);
        menu.setRecordHistory(true); // gathers in the background, as at startup
        QSignalSpy changed(&menu, &FolderMenu::entriesChanged);
        const auto listed = [&] {
            changed.clear();
            menu.hotkeyPressed();
            if (!changed.wait(5000))
                return QStringList {u"no menu"_s};
            QStringList folders;
            for (const auto& value : menu.entries()) {
                const QVariantMap group = value.toMap();
                if (group.value(u"text"_s).toString() != u"最近的文件夹"_s)
                    continue;
                for (const auto& child : group.value(u"children"_s).toList())
                    folders.append(child.toMap().value(u"tooltip"_s).toString());
            }
            return folders;
        };
        QCOMPARE(listed(), QStringList {older});
        history.record(newer, 2'000);
        QCOMPARE(listed(), (QStringList {newer, older}));

        // Launching a portable program of the user's is no visit to its folder.
        QVERIFY(root.mkdir(u"工具"_s));
        const QString program = QDir::toNativeSeparators(root.filePath(u"工具/小工具.exe"_s));
        QFile stub(program); // never run
        QVERIFY(stub.open(QIODevice::WriteOnly));
        stub.close();
        AppInfo info;
        info.name = u"小工具"_s;
        info.id = program;
        info.portable = true;
        AppCatalog apps;
        apps.setApps(std::make_shared<const AppList>(AppList {info}));
        menu.setCatalogs(&apps, nullptr);
        history.record(program, 3'000);
        QCOMPARE(listed(), (QStringList {newer, older}));
        menu.setCatalogs(nullptr, nullptr);
        history.remove(program);

        history.remove(older);
        QCOMPARE(listed(), QStringList {newer});
        history.clear();
        QCOMPARE(listed(), QStringList());
    }

    void directFolderGroups()
    {
        QVariantList children;
        for (int i = 0; i < 24; ++i)
            children.append(QVariantMap {{u"text"_s, u"项目 %1"_s.arg(i)}, {u"action"_s, i}, {u"tooltip"_s, u"C:\\项目\\%1"_s.arg(i)}});
        const QString title = u"最近的文件夹"_s;
        for (const int count : {-2, 0, 1, 3, 10, 20, 50}) {
            const auto rows = FolderMenu::groupEntries(title, u"folder"_s, children, count);
            if (count <= 0) {
                QCOMPARE(rows.size(), 1);
                QCOMPARE(rows.first().toMap().value(u"children"_s).toList(), children);
                continue;
            }
            const int shown = std::min(count, FolderMenu::kInlineMax);
            QCOMPARE(rows.size(), shown + 2); // non-selectable heading, direct rows, More
            QVERIFY(rows.first().toMap().value(u"disabled"_s).toBool());
            QVERIFY(rows.first().toMap().value(u"heading"_s).toBool());
            QCOMPARE(rows.first().toMap().value(u"detail"_s).toString(), QString::number(children.size()));
            QVariantList reconstructed = rows.sliced(1, shown);
            const auto more = rows.last().toMap();
            QCOMPARE(more.value(u"pageTitle"_s).toString(), title);
            reconstructed.append(more.value(u"children"_s).toList());
            QCOMPARE(reconstructed, children); // every action preserved once, in order
        }
        // kInlineAll (-1): every item directly in the top column, no More page even past kInlineMax.
        const auto all = FolderMenu::groupEntries(title, u"folder"_s, children, FolderMenu::kInlineAll);
        QCOMPARE(all.size(), children.size() + 1);
        QVERIFY(all.first().toMap().value(u"heading"_s).toBool());
        QCOMPARE(all.first().toMap().value(u"detail"_s).toString(), QString::number(children.size()));
        QCOMPARE(all.sliced(1), children);
        const auto exact = FolderMenu::groupEntries(title, {}, children.first(3), 3);
        QCOMPARE(exact.size(), 4); // no empty More page
        QVERIFY(!exact.last().toMap().contains(u"children"_s));
        const auto empty = FolderMenu::groupEntries(title, {}, {}, FolderMenu::kInlineAll);
        QCOMPARE(empty.size(), 1);
        QVERIFY(empty.first().toMap().value(u"disabled"_s).toBool());
    }

    // Expanding a group directly separates it from neighboring groups;
    // when all groups stay collapsed, no separator is inserted between them.
    void inlineGroupSeparator()
    {
        const QVariantList favs {
            QVariantMap {{u"text"_s, u"Alpha"_s}, {u"action"_s, 0}},
            QVariantMap {{u"text"_s, u"Beta"_s}, {u"action"_s, 1}},
        };
        const QVariantList recent {
            QVariantMap {{u"text"_s, u"Docs"_s}, {u"action"_s, 2}},
            QVariantMap {{u"text"_s, u"Downloads"_s}, {u"action"_s, 3}},
        };
        const QVariantList open {
            QVariantMap {{u"text"_s, u"Work"_s}, {u"action"_s, 4}},
        };

        // 0 / 0 / 0: all collapsed -> no separators between groups.
        const auto allCollapsed = FolderMenu::assembleGroups({
            FolderMenu::groupEntries(u"收藏夹"_s, u"s"_s, favs, 0),
            FolderMenu::groupEntries(u"最近的文件夹"_s, u"r"_s, recent, 0),
            FolderMenu::groupEntries(u"已打开的文件夹"_s, u"w"_s, open, 0),
        });
        QCOMPARE(allCollapsed.size(), 3);
        QCOMPARE(allCollapsed.at(0).toMap().value(u"text"_s).toString(), u"收藏夹"_s);
        QCOMPARE(allCollapsed.at(1).toMap().value(u"text"_s).toString(), u"最近的文件夹"_s);
        QCOMPARE(allCollapsed.at(2).toMap().value(u"text"_s).toString(), u"已打开的文件夹"_s);

        // -1 / 0 / 0 (Listary style): separator after inline favorites, none between recent and open.
        const auto favsInline = FolderMenu::assembleGroups({
            FolderMenu::groupEntries(u"收藏夹"_s, u"s"_s, favs, FolderMenu::kInlineAll),
            FolderMenu::groupEntries(u"最近的文件夹"_s, u"r"_s, recent, 0),
            FolderMenu::groupEntries(u"已打开的文件夹"_s, u"w"_s, open, 0),
        });
        QCOMPARE(favsInline.size(), 6); // heading, Alpha, Beta, sep, Recent, Open
        QVERIFY(favsInline.at(0).toMap().value(u"heading"_s).toBool());
        QCOMPARE(favsInline.at(1).toMap().value(u"text"_s).toString(), u"Alpha"_s);
        QCOMPARE(favsInline.at(2).toMap().value(u"text"_s).toString(), u"Beta"_s);
        QVERIFY(favsInline.at(3).toMap().value(u"separator"_s).toBool());
        QCOMPARE(favsInline.at(4).toMap().value(u"text"_s).toString(), u"最近的文件夹"_s);
        QCOMPARE(favsInline.at(5).toMap().value(u"text"_s).toString(), u"已打开的文件夹"_s);

        // 0 / -1 / 0: separator both before and after the middle inline group.
        const auto middleInline = FolderMenu::assembleGroups({
            FolderMenu::groupEntries(u"收藏夹"_s, u"s"_s, favs, 0),
            FolderMenu::groupEntries(u"最近的文件夹"_s, u"r"_s, recent, FolderMenu::kInlineAll),
            FolderMenu::groupEntries(u"已打开的文件夹"_s, u"w"_s, open, 0),
        });
        QCOMPARE(middleInline.size(), 7); // Favs, sep, heading, Docs, Downloads, sep, Open
        QCOMPARE(middleInline.at(0).toMap().value(u"text"_s).toString(), u"收藏夹"_s);
        QVERIFY(middleInline.at(1).toMap().value(u"separator"_s).toBool());
        QVERIFY(middleInline.at(2).toMap().value(u"heading"_s).toBool());
        QVERIFY(middleInline.at(5).toMap().value(u"separator"_s).toBool());
        QCOMPARE(middleInline.at(6).toMap().value(u"text"_s).toString(), u"已打开的文件夹"_s);

        // Empty favorites with kInlineAll stays a single disabled submenu row -> no separator before Recent.
        const auto emptyFavs = FolderMenu::assembleGroups({
            FolderMenu::groupEntries(u"收藏夹"_s, u"s"_s, {}, FolderMenu::kInlineAll),
            FolderMenu::groupEntries(u"最近的文件夹"_s, u"r"_s, recent, 0),
        });
        QCOMPARE(emptyFavs.size(), 2);
        QVERIFY(!emptyFavs.at(0).toMap().value(u"heading"_s).toBool());
        QCOMPARE(emptyFavs.at(1).toMap().value(u"text"_s).toString(), u"最近的文件夹"_s);
    }

    void favoriteGroupPresentation()
    {
        QVariantList primary;
        for (int i = 0; i < 3; ++i)
            primary.append(QVariantMap {{u"text"_s, u"Folder %1"_s.arg(i)}, {u"action"_s, i}});
        QVariantList apps;
        for (int i = 0; i < 6; ++i)
            apps.append(QVariantMap {{u"text"_s, u"App %1"_s.arg(i)}, {u"action"_s, 10 + i}});

        // Without apps: no separator or toggle row is added.
        const auto noApps = FolderMenu::favoriteGroupEntries(u"收藏夹"_s, u"s"_s, primary, {}, false, 0);
        QCOMPARE(noApps.size(), 1);
        QCOMPARE(noApps.first().toMap().value(u"detail"_s).toString(), u"3"_s);
        QCOMPARE(noApps.first().toMap().value(u"children"_s).toList().size(), 3);

        // Submenu mode (0): badge counts actual favorites (9), not separator/toggle rows.
        const auto subExpanded = FolderMenu::favoriteGroupEntries(u"收藏夹"_s, u"s"_s, primary, apps, true, 0);
        QCOMPARE(subExpanded.size(), 1);
        QCOMPARE(subExpanded.first().toMap().value(u"detail"_s).toString(), u"9"_s);
        const auto subExpandedRows = subExpanded.first().toMap().value(u"children"_s).toList();
        QCOMPARE(subExpandedRows.size(), 3 + 1 + 1 + 6);
        QVERIFY(subExpandedRows[3].toMap().value(u"separator"_s).toBool());
        QCOMPARE(subExpandedRows[4].toMap().value(u"toggle"_s).toString(), u"apps"_s);
        QCOMPARE(subExpandedRows[4].toMap().value(u"expanded"_s).toBool(), true);
        QCOMPARE(subExpandedRows[4].toMap().value(u"detail"_s).toString(), u"6"_s);

        const auto subCollapsed = FolderMenu::favoriteGroupEntries(u"收藏夹"_s, u"s"_s, primary, apps, false, 0);
        QCOMPARE(subCollapsed.first().toMap().value(u"detail"_s).toString(), u"9"_s);
        const auto subCollapsedRows = subCollapsed.first().toMap().value(u"children"_s).toList();
        QCOMPARE(subCollapsedRows.size(), 3 + 1 + 1);
        QCOMPARE(subCollapsedRows[4].toMap().value(u"toggle"_s).toString(), u"apps"_s);
        QCOMPARE(subCollapsedRows[4].toMap().value(u"expanded"_s).toBool(), false);

        // Apps only: never disabled when collapsed, and no leading separator.
        const auto appsOnly = FolderMenu::favoriteGroupEntries(u"收藏夹"_s, u"s"_s, {}, apps, false, 0);
        QVERIFY(!appsOnly.first().toMap().value(u"disabled"_s).toBool());
        const auto appsOnlyRows = appsOnly.first().toMap().value(u"children"_s).toList();
        QCOMPARE(appsOnlyRows.size(), 1);
        QCOMPARE(appsOnlyRows.first().toMap().value(u"toggle"_s).toString(), u"apps"_s);

        // All-inline (-1): no inner separator before the toggle row.
        const auto inlineCollapsed = FolderMenu::favoriteGroupEntries(u"收藏夹"_s, u"s"_s, primary, apps, false, FolderMenu::kInlineAll);
        QCOMPARE(inlineCollapsed.size(), 1 + 3 + 1);
        QVERIFY(inlineCollapsed[0].toMap().value(u"heading"_s).toBool());
        QCOMPARE(inlineCollapsed[0].toMap().value(u"detail"_s).toString(), u"9"_s);
        QCOMPARE(inlineCollapsed[4].toMap().value(u"toggle"_s).toString(), u"apps"_s);

        const auto inlineExpanded = FolderMenu::favoriteGroupEntries(u"收藏夹"_s, u"s"_s, primary, apps, true, FolderMenu::kInlineAll);
        QCOMPARE(inlineExpanded.size(), 1 + 3 + 1 + 6);
        QCOMPARE(inlineExpanded[4].toMap().value(u"expanded"_s).toBool(), true);
        QCOMPARE(inlineExpanded[5].toMap().value(u"action"_s).toInt(), 10);

        // First-N inline (5) with 3 primary < 5: collapsed omits More; expanded shows 2 direct apps + More(4).
        const auto topNCollapsed = FolderMenu::favoriteGroupEntries(u"收藏夹"_s, u"s"_s, primary, apps, false, 5);
        QCOMPARE(topNCollapsed.size(), 1 + 3 + 1);
        QCOMPARE(topNCollapsed.last().toMap().value(u"toggle"_s).toString(), u"apps"_s);

        const auto topNExpanded = FolderMenu::favoriteGroupEntries(u"收藏夹"_s, u"s"_s, primary, apps, true, 5);
        QCOMPARE(topNExpanded.size(), 1 + 3 + 1 + 2 + 1); // heading, 3 folders, toggle, 2 apps, More
        QCOMPARE(topNExpanded.last().toMap().value(u"detail"_s).toString(), u"4"_s);
        QCOMPARE(topNExpanded.last().toMap().value(u"children"_s).toList().size(), 4);

        // First-N inline (2) with 3 primary >= 2: remaining primary + collapsible apps live in More.
        const auto overflow = FolderMenu::favoriteGroupEntries(u"收藏夹"_s, u"s"_s, primary, apps, false, 2);
        QCOMPARE(overflow.size(), 1 + 2 + 1); // heading, 2 folders, More
        QCOMPARE(overflow.last().toMap().value(u"detail"_s).toString(), u"7"_s);
        const auto moreRows = overflow.last().toMap().value(u"children"_s).toList();
        QCOMPARE(moreRows.size(), 1 + 1 + 1); // 1 folder, sep, collapsed toggle
        QCOMPARE(moreRows.last().toMap().value(u"toggle"_s).toString(), u"apps"_s);
    }

    void shortPagePathTip_data()
    {
        QTest::addColumn<QPoint>("position");
        QTest::newRow("top-left") << QPoint(8, 8);
        QTest::newRow("bottom-right") << QPoint(432, 505);
    }

    // Run with QT_QPA_PLATFORM=offscreen: this uses the production menu QML
    // without shell discovery, global keys or foreground-window changes.
    void shortPagePathTip()
    {
        QFETCH(QPoint, position);
        FolderMenu menu(nullptr, nullptr);
        const QString path = u"C:\\项目资料\\"_s + longFolderName(90) + u"\\outputs"_s;
        menu.previewEntries({QVariantMap {{u"text"_s, u"outputs"_s}, {u"tooltip"_s, path}}});
        QQmlEngine engine;
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        QQmlComponent component(&engine,
            QUrl::fromLocalFile(QStringLiteral(WINSHUN_QML_DIR) + u"/FolderMenuWindow.qml"_s));
        std::unique_ptr<QObject> object(component.createWithInitialProperties({
            {u"folderMenu"_s, QVariant::fromValue(&menu)}, {u"availableArea"_s, QRectF(0, 0, 800, 600)},
            {u"popupAnchor"_s, position}}));
        QVERIFY2(object, qPrintable(component.errorString()));
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        QVERIFY(window);
        window->setPosition(position);
        window->show();
        QTRY_VERIFY(visualItem(window->contentItem(), u"folderMenuEntry0"_s));
        auto* row = visualItem(window->contentItem(), u"folderMenuEntry0"_s);
        object->setProperty("hoveredText", path);
        object->setProperty("hoveredEntry", QVariant::fromValue(row));
        auto* tip = object->findChild<QQuickWindow*>(u"menuPathTip"_s);
        QVERIFY(tip);
        QTRY_VERIFY(tip->isVisible());
        QCOMPARE(tip->transientParent(), window);
        QVERIFY(tip->flags().testFlag(Qt::WindowDoesNotAcceptFocus));
        QVERIFY(tip->flags().testFlag(Qt::WindowTransparentForInput));
        QVERIFY(QRect(8, 8, 784, 584).contains(tip->geometry()));
        const auto* label = visualItem(tip->contentItem(), u"menuPathLabel"_s);
        QVERIFY(label);
        QCOMPARE(label->property("text").toString(), path);
        QVERIFY(label->property("paintedHeight").toReal() <= label->height() + 1);
        QVERIFY(!label->property("truncated").toBool());
        const QString evidence = qEnvironmentVariable("WINSHUN_MENU_EVIDENCE");
        if (!evidence.isEmpty()) {
            QVERIFY(QDir().mkpath(evidence));
            QTest::qWait(50);
            QVERIFY(tip->grabWindow().save(evidence + u"/path-tip-%1.png"_s.arg(QLatin1String(QTest::currentDataTag()))));
        }
        window->hide();
        QTRY_VERIFY(!tip->isVisible());
        QCOMPARE(warnings.count(), 0);
    }

    // GitHub #413: a row's full path follows 外观 › 悬停提示 (#368). Off, it
    // stays down on a row that shows its whole name and still comes up on one
    // whose name is cut off; it goes as the switch is turned off.
    void pathTipFollowsHoverTips()
    {
        const auto restore = qScopeGuard([] { SystemTheme::setHoverTips(true); });
        SystemTheme::setHoverTips(false);
        FolderMenu menu(nullptr, nullptr);
        const QString shortPath = u"C:\\资料\\outputs"_s;
        const QString longName = longFolderName(80);
        const QString longPath = u"C:\\资料\\"_s + longName;
        menu.previewEntries({QVariantMap {{u"text"_s, u"outputs"_s}, {u"tooltip"_s, shortPath}},
            QVariantMap {{u"text"_s, longName}, {u"tooltip"_s, longPath}}});
        QQmlEngine engine;
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        QQmlComponent component(&engine,
            QUrl::fromLocalFile(QStringLiteral(WINSHUN_QML_DIR) + u"/FolderMenuWindow.qml"_s));
        std::unique_ptr<QObject> object(component.createWithInitialProperties({
            {u"folderMenu"_s, QVariant::fromValue(&menu)}, {u"availableArea"_s, QRectF(0, 0, 800, 600)},
            {u"popupAnchor"_s, QPoint(8, 8)}}));
        QVERIFY2(object, qPrintable(component.errorString()));
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        QVERIFY(window);
        window->setPosition(8, 8);
        window->show();
        QTRY_VERIFY(visualItem(window->contentItem(), u"folderMenuEntry1"_s));
        auto* fits = visualItem(window->contentItem(), u"folderMenuEntry0"_s);
        auto* cut = visualItem(window->contentItem(), u"folderMenuEntry1"_s);
        QVERIFY(fits && cut);
        QVERIFY(!fits->property("cut").toBool());
        QVERIFY(cut->property("cut").toBool());
        auto* tip = object->findChild<QQuickWindow*>(u"menuPathTip"_s);
        QVERIFY(tip);
        const auto point = [&](int i, QQuickItem* row) {
            QVERIFY(QMetaObject::invokeMethod(object.get(), "pointed", Q_ARG(QVariant, 0), Q_ARG(QVariant, i),
                Q_ARG(QVariant, QVariant::fromValue(row))));
        };
        const auto shownText = [&] {
            const auto* label = visualItem(tip->contentItem(), u"menuPathLabel"_s);
            return label ? label->property("text").toString() : QString();
        };

        point(0, fits); // off: the whole name is there, no path
        QTest::qWait(500);
        QVERIFY(!tip->isVisible());
        point(1, cut); // off, the name cut off: its words come up
        QTRY_VERIFY(tip->isVisible());
        QCOMPARE(shownText(), longPath);
        point(0, fits);
        QTRY_VERIFY(!tip->isVisible());

        SystemTheme::setHoverTips(true); // on: as ever, on the row it rests on
        QTRY_VERIFY(tip->isVisible());
        QCOMPARE(shownText(), shortPath);
        SystemTheme::setHoverTips(false); // turned off while up: gone
        QTRY_VERIFY(!tip->isVisible());
        window->hide();
        QCOMPARE(warnings.count(), 0);
    }

    void pagesAndLongLists_data()
    {
        QTest::addColumn<bool>("dark");
        QTest::addColumn<bool>("round");
        QTest::newRow("light") << false << true;
        QTest::newRow("dark") << true << true;
        QTest::newRow("light-square") << false << false;
        QTest::newRow("dark-square") << true << false;
    }

    void pagesAndLongLists()
    {
        QFETCH(bool, dark);
        QFETCH(bool, round);
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const HWND previous = ::GetForegroundWindow();
        const auto scheme = QGuiApplication::styleHints()->colorScheme();
        const bool previousCorners = win::roundedCorners();
        auto restore = qScopeGuard([&] {
            QGuiApplication::styleHints()->setColorScheme(scheme);
            SystemTheme::setRoundedCorners(previousCorners);
            if (previous && ::IsWindow(previous))
                ::SetForegroundWindow(previous);
        });
        QGuiApplication::styleHints()->setColorScheme(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
        SystemTheme::setRoundedCorners(round);
        QWindow source;
        source.setTitle(u"WinShun menu page test"_s);
        source.setGeometry(QRect(awayFromPointer(QSize(900, 680)).topLeft(), QSize(320, 160)));
        source.show();
        QVERIFY(QTest::qWaitForWindowExposed(&source));
        win::bringToFront(&source);
        const HWND sourceHandle = reinterpret_cast<HWND>(source.winId());
        QTRY_COMPARE_WITH_TIMEOUT(::GetForegroundWindow(), sourceHandle, 3000);

        Favorites favorites(temporary.filePath(u"favorites.json"_s));
        const QStringList labels {u"项目资料"_s, u"年度报告"_s, u"设计素材"_s, u"客户合同"_s,
            u"会议记录"_s, u"归档备份"_s, u"财务报表"_s, u"产品文档"_s};
        for (int i = 0; i < 50; ++i) {
            const QString path = temporary.filePath(u"folder-%1"_s.arg(i));
            QVERIFY(QDir().mkpath(path));
            QVERIFY(favorites.add({Favorite::Kind::Folder, QDir::toNativeSeparators(path),
                i < labels.size() ? labels[i] : u"文件夹 %1：一段很长的名称，用来检查省略和滚动"_s.arg(i), {}}));
        }
        const QString output = temporary.filePath(u"menu-command-ran.txt"_s);
        QString quoted = QDir::toNativeSeparators(output);
        quoted.replace(u'\'', u"''"_s);
        Favorite command {Favorite::Kind::Command, u"winshun-command:page-test"_s, u"写入验证文件"_s, u"verify"_s,
            u"powershell.exe -NoProfile -NonInteractive -Command \"[IO.File]::WriteAllText('"_s + quoted
                + u"','menu-ok')\""_s,
            temporary.path()};
        command.silent = true;
        QVERIFY(favorites.add(command));
        QVERIFY(favorites.add({Favorite::Kind::File, temporary.filePath(u"readme.txt"_s), u"使用说明"_s, {}}));
        QVERIFY(favorites.add({Favorite::Kind::App, u"shell:AppsFolder\\notepad.exe"_s, u"记事本"_s, {}}));
        QVERIFY(favorites.add({Favorite::Kind::Place, u"winshun-place:test"_s, u"系统设置"_s, {}}));

        FolderMenu menu(nullptr, &favorites);
        menu.setRecordHistory(false);
        menu.setGroups(true, false, false);
        Pointer pointer;
        menu.setCursorSource([&pointer] { return pointer.at; });
        QQmlEngine engine;
        engine.addImageProvider(u"fileicon"_s, new FileIconProvider);
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        QQmlComponent component(
            &engine, QUrl::fromLocalFile(QStringLiteral(WINSHUN_QML_DIR) + u"/FolderMenuWindow.qml"_s));
        std::unique_ptr<QObject> object(
            component.createWithInitialProperties({{u"folderMenu"_s, QVariant::fromValue(&menu)}}));
        QVERIFY2(object, qPrintable(component.errorString()));
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        QVERIFY(window);
        menu.setWindow(window);
        QSignalSpy changed(&menu, &FolderMenu::entriesChanged);
        const auto open = [&] {
            changed.clear();
            menu.hotkeyPressed();
            return changed.wait(5000) && menu.isOpen();
        };
        const auto shot = [&](QQuickWindow* shown, const QString& name) {
            const QString folder = qEnvironmentVariable("WINSHUN_MENU_EVIDENCE");
            if (folder.isEmpty())
                return true;
            return QDir().mkpath(folder)
                && shown->grabWindow().save(folder + u'/' + name + (round ? QString() : u"-square"_s)
                    + (dark ? u"-dark.png"_s : u"-light.png"_s));
        };
        const auto depth = [&] { return object->property("depth").toInt(); };
        const auto highlighted = [&] { return object->property("highlighted").toInt(); };
        const auto key = [&](Qt::Key k) { emit menu.keyPressed(k, {}); };
        QVERIFY(open());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QCOMPARE(::GetForegroundWindow(), sourceHandle);
        const auto root = menu.entries();
        QCOMPARE(root.first().toMap().value(u"text"_s).toString(), u"收藏夹"_s);
        QCOMPARE(root.first().toMap().value(u"detail"_s).toString(), u"54"_s);
        const auto children = root.first().toMap().value(u"children"_s).toList();
        QCOMPARE(children.size(), 56); // 53 non-apps, separator, collapsible Apps header, 1 app
        QCOMPARE(children[50].toMap().value(u"detail"_s).toString(), u"verify"_s);
        QVERIFY(children[50].toMap().value(u"icon"_s).toString().startsWith(u"image://fileicon/command/"));
        QCOMPARE(children.first().toMap().value(u"detail"_s).toString(), QString());
        QVERIFY(!children.first().toMap().value(u"tooltip"_s).toString().isEmpty());
        QVERIFY(children[53].toMap().value(u"separator"_s).toBool());
        QCOMPARE(children[54].toMap().value(u"toggle"_s).toString(), u"apps"_s);
        QCOMPARE(children[55].toMap().value(u"text"_s).toString(), u"记事本"_s);
        QVERIFY(shot(window, u"root"_s));

        // A click on a group's row opens its column beside the menu, which
        // stays where it is; nothing runs, and the window in front keeps it.
        const QPoint topLeft = window->position();
        QTRY_VERIFY(rowItem(window, 0));
        pointer.click(window, on(window, 0));
        QCOMPARE(depth(), 2);
        auto* favoritesColumn = column(object.get(), 1);
        QVERIFY(favoritesColumn);
        QVERIFY(favoritesColumn->isVisible());
        QCOMPARE(window->position(), topLeft);
        QCOMPARE(favoritesColumn->transientParent(), window);
        QVERIFY(favoritesColumn->flags().testFlag(Qt::WindowDoesNotAcceptFocus));
        QVERIFY(favoritesColumn->width() >= object->property("minWidth").toInt());
        QVERIFY(favoritesColumn->width() <= object->property("maxWidth").toInt());
        QVERIFY(!QFile::exists(output)); // browsing never executes a command
        QCOMPARE(::GetForegroundWindow(), sourceHandle);
        pointer.leave();
        // Left closes it, back on the row it came from; the menu stays.
        key(Qt::Key_Left);
        QCOMPARE(depth(), 1);
        QVERIFY(!favoritesColumn->isVisible());
        QCOMPARE(highlighted(), 0);
        QVERIFY(menu.isOpen());
        // Right opens it again, its first row chosen; the row it came from
        // stays highlighted in the menu, fainter.
        key(Qt::Key_Right);
        QCOMPARE(depth(), 2);
        QVERIFY(favoritesColumn->isVisible());
        QCOMPARE(highlighted(), 0);
        QCOMPARE(value(object.get(), u"rowShown(0)"_s).toInt(), 0);
        QVERIFY(value(object.get(), u"fainter(0)"_s).toBool());
        auto* scroll = visualItem(favoritesColumn->contentItem(), u"folderMenuScroll"_s);
        QVERIFY(scroll);
        QTRY_VERIFY(scroll->property("contentHeight").toReal() > scroll->height());
        const QRectF area = menu.screenArea(window->position());
        QVERIFY(favoritesColumn->height() <= area.height() - 16);
        QVERIFY(area.contains(QRectF(favoritesColumn->geometry())));
        QTest::qWait(150); // asynchronous shell icons before visual evidence
        QVERIFY(shot(favoritesColumn, u"favorites"_s));
        key(Qt::Key_End);
        QCOMPARE(highlighted(), 55);
        QTRY_VERIFY(scroll->property("contentY").toReal() > 0);
        QTRY_VERIFY(visualItem(favoritesColumn->contentItem(), u"folderMenuEntry55"_s));
        const auto* last = visualItem(favoritesColumn->contentItem(), u"folderMenuEntry55"_s);
        const auto bottom = last->mapToItem(scroll, QPointF(0, last->height())).y();
        QVERIFY(bottom <= scroll->height() + 1);
        QVERIFY(shot(favoritesColumn, u"favorites-end"_s));
        key(Qt::Key_Left);
        QCOMPARE(depth(), 1);
        key(Qt::Key_Right);
        key(Qt::Key_Backspace);
        QCOMPARE(depth(), 1);
        // Esc closes the whole menu, its columns with it.
        key(Qt::Key_Right);
        QCOMPARE(depth(), 2);
        key(Qt::Key_Escape);
        QVERIFY(!menu.isOpen());
        QVERIFY(!window->isVisible());
        QVERIFY(!favoritesColumn->isVisible());
        QVERIFY(open());
        QCOMPARE(depth(), 1);
        key(Qt::Key_Down);
        key(Qt::Key_Return);
        QCOMPARE(depth(), 2);
        object->setProperty("highlighted", 50);
        key(Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(output), 10000);
        QVERIFY(!menu.isOpen());
        QVERIFY(!favoritesColumn->isVisible());
        QFile written(output);
        QVERIFY(written.open(QIODevice::ReadOnly));
        QCOMPARE(written.readAll(), QByteArray("menu-ok"));
        QCOMPARE(::GetForegroundWindow(), sourceHandle);
        QCOMPARE(warnings.count(), 0);

        menu.setGroups(false, false, false);
        QVERIFY(open());
        QCOMPARE(menu.entries().size(), 1); // disabled groups are not leaked as commands
        QCOMPARE(entry(menu, command.name), -1);
        menu.dismiss();
        QVERIFY(favorites.remove(command.path));
        menu.setGroups(true, false, false);
        QVERIFY(open());
        QCOMPARE(entry(menu, command.name), -1);
        menu.dismiss();
    }

    // The folders inside a folder (GitHub #170): by name with numbers by
    // value, hidden ones and files left out.
    void subfolders()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QDir root(temporary.path());
        for (const QString& name : {u"10月"_s, u"2月"_s, u"24年"_s, u"25年"_s, u"藏起来的"_s})
            QVERIFY(root.mkpath(name));
        QVERIFY(::SetFileAttributesW(reinterpret_cast<const wchar_t*>(
                                         QDir::toNativeSeparators(root.filePath(u"藏起来的"_s)).utf16()),
            FILE_ATTRIBUTE_HIDDEN));
        QFile file(root.filePath(u"3月.txt"_s));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        const QStringList expected {u"2月"_s, u"10月"_s, u"24年"_s, u"25年"_s};
        QCOMPARE(FolderMenu::subfolders(temporary.path()), expected);
        QCOMPARE(FolderMenu::subfolders(temporary.path() + u'/'), expected);
        QCOMPARE(FolderMenu::subfolders(temporary.path(), 2), expected.first(2));
        QCOMPARE(FolderMenu::subfolders(root.filePath(u"2月"_s)), QStringList());
        QCOMPARE(FolderMenu::subfolders(root.filePath(u"没有这个"_s)), QStringList());
        QCOMPARE(FolderMenu::subfolders({}), QStringList());

        // With its files (GitHub #384): after the folders, in the same order,
        // hidden ones left out; past `max`, how many more.
        for (const QString& name : {u"10.txt"_s, u"2.txt"_s, u"藏起来.txt"_s}) {
            QFile more(root.filePath(name));
            QVERIFY(more.open(QIODevice::WriteOnly));
        }
        QVERIFY(::SetFileAttributesW(reinterpret_cast<const wchar_t*>(
                                         QDir::toNativeSeparators(root.filePath(u"藏起来.txt"_s)).utf16()),
            FILE_ATTRIBUTE_HIDDEN));
        FolderMenu::Listing found = FolderMenu::listing(temporary.path(), true);
        QCOMPARE(found.folders, expected);
        QCOMPARE(found.files, (QStringList {u"2.txt"_s, u"3月.txt"_s, u"10.txt"_s}));
        QCOMPARE(found.moreFiles, 0);
        found = FolderMenu::listing(temporary.path(), true, 2);
        QCOMPARE(found.folders, expected.first(2));
        QCOMPARE(found.files, (QStringList {u"2.txt"_s, u"3月.txt"_s}));
        QCOMPARE(found.moreFiles, 1);
        QCOMPARE(FolderMenu::listing(temporary.path(), false).files, QStringList());
    }

    // A folder's row leads to the folders inside it, column after column: by
    // the Right key, a click on its arrow, or the pointer resting on it. The
    // row itself still goes to the folder; a column that comes while the
    // pointer rests opens nothing further.
    void folderPages()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QDir root(temporary.path());
        for (const QString& name : {u"工作/2月"_s, u"工作/10月"_s, u"工作/24年"_s, u"工作/25年/a一月"_s, u"工作/25年/b二月"_s})
            QVERIFY(root.mkpath(name));
        const QString work = QDir::toNativeSeparators(root.filePath(u"工作"_s));
        const HWND previous = ::GetForegroundWindow();
        auto restore = qScopeGuard([previous] {
            if (previous && ::IsWindow(previous))
                ::SetForegroundWindow(previous);
        });
        QWindow source;
        source.setTitle(u"WinShun folder pages test"_s);
        source.setGeometry(QRect(awayFromPointer(QSize(900, 400)).topLeft(), QSize(320, 160)));
        source.show();
        QVERIFY(QTest::qWaitForWindowExposed(&source));
        win::bringToFront(&source);
        const HWND sourceHandle = reinterpret_cast<HWND>(source.winId());
        QTRY_COMPARE_WITH_TIMEOUT(::GetForegroundWindow(), sourceHandle, 3000);

        Favorites favorites(temporary.filePath(u"favorites.json"_s));
        QVERIFY(favorites.add({Favorite::Kind::Folder, work, u"工作"_s, {}}));
        QVERIFY(favorites.add({Favorite::Kind::File, root.filePath(u"readme.txt"_s), u"使用说明"_s, {}}));
        FolderMenu menu(nullptr, &favorites);
        menu.setRecordHistory(false);
        menu.setGroups(true, false, false);
        QStringList opened; // never the real file manager
        menu.setOpener([&](const QString& folder) { opened.append(QDir::toNativeSeparators(folder)); });
        Pointer pointer;
        menu.setCursorSource([&pointer] { return pointer.at; });
        QQmlEngine engine;
        engine.addImageProvider(u"fileicon"_s, new FileIconProvider);
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        std::unique_ptr<QObject> object = load(engine, menu);
        QVERIFY(object);
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        QVERIFY(window);
        menu.setWindow(window);
        QSignalSpy changed(&menu, &FolderMenu::entriesChanged);
        const auto open = [&] {
            changed.clear();
            menu.hotkeyPressed();
            return changed.wait(5000) && menu.isOpen();
        };
        const auto depth = [&] { return object->property("depth").toInt(); };
        const auto highlighted = [&] { return object->property("highlighted").toInt(); };
        const auto folder = [&] { return value(object.get(), u"page === null ? '' : (page.folder ?? '')"_s).toString(); };
        const auto texts = [&] { return value(object.get(), u"entries.map(e => e.text ?? '').join('|')"_s).toString(); };
        const auto key = [&](Qt::Key k) { emit menu.keyPressed(k, {}); };
        const auto shot = [&](QQuickWindow* shown, const QString& name) {
            const QString evidence = qEnvironmentVariable("WINSHUN_MENU_EVIDENCE");
            return evidence.isEmpty() || (QDir().mkpath(evidence) && shown->grabWindow().save(evidence + u'/' + name + u".png"_s));
        };

        // Keys: Right opens the column a row leads to, its first row chosen,
        // the rows it came from still highlighted; Enter goes there; Left
        // closes the last column, back on the row it came from.
        QVERIFY(open());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        key(Qt::Key_Down);
        key(Qt::Key_Right);
        QCOMPARE(texts(), u"工作|使用说明"_s);
        QCOMPARE(highlighted(), 0);
        key(Qt::Key_Right);
        QTRY_COMPARE(folder(), work);
        QCOMPARE(depth(), 3);
        QCOMPARE(texts(), u"2月|10月|24年|25年"_s);
        QCOMPARE(highlighted(), 0);
        QCOMPARE(value(object.get(), u"rowShown(0)"_s).toInt(), 0);
        QCOMPARE(value(object.get(), u"rowShown(1)"_s).toInt(), 0);
        QTest::qWait(150); // asynchronous shell icons before visual evidence
        QVERIFY(shot(column(object.get(), 2), u"folder-page"_s));
        key(Qt::Key_End);
        key(Qt::Key_Right);
        QTRY_COMPARE(folder(), work + u"\\25年"_s);
        QCOMPARE(texts(), u"a一月|b二月"_s);
        key(Qt::Key_Right); // nothing inside: says so, and nothing to choose
        QTRY_COMPARE(folder(), work + u"\\25年\\a一月"_s);
        QCOMPARE(texts(), u"没有子文件夹"_s);
        QCOMPARE(highlighted(), -1);
        QCOMPARE(depth(), 5);
        key(Qt::Key_Left);
        QCOMPARE(depth(), 4);
        QCOMPARE(folder(), work + u"\\25年"_s);
        QCOMPARE(highlighted(), 0);
        QVERIFY(!column(object.get(), 4)->isVisible());
        key(Qt::Key_Left);
        QCOMPARE(folder(), work);
        QCOMPARE(highlighted(), 3);
        // Read once while the menu is up, a folder's column comes at once.
        key(Qt::Key_Right);
        QCOMPARE(folder(), work + u"\\25年"_s);
        QVERIFY(value(object.get(), u"pending === null"_s).toBool());
        key(Qt::Key_Down);
        key(Qt::Key_Return);
        QCOMPARE(opened, QStringList {work + u"\\25年\\b二月"_s});
        QVERIFY(!menu.isOpen());
        QVERIFY(!column(object.get(), 3)->isVisible());
        opened.clear();

        // A file among the favorites leads nowhere: Right on it does nothing.
        QVERIFY(open());
        QCOMPARE(depth(), 1);
        key(Qt::Key_Down);
        key(Qt::Key_Right);
        QCOMPARE(texts(), u"工作|使用说明"_s);
        key(Qt::Key_Down);
        key(Qt::Key_Right);
        QTest::qWait(300);
        QCOMPARE(depth(), 2);
        QCOMPARE(texts(), u"工作|使用说明"_s);

        // The pointer: a click on a row's arrow opens its column; while the
        // pointer rests there, nothing further opens.
        auto* favoritesColumn = column(object.get(), 1);
        QVERIFY(favoritesColumn);
        QTRY_VERIFY(arrowOf(favoritesColumn, 0).x() > 0);
        pointer.click(favoritesColumn, arrowOf(favoritesColumn, 0));
        QTRY_COMPARE(folder(), work);
        QCOMPARE(depth(), 3);
        QVERIFY(opened.isEmpty());
        QVERIFY(menu.isOpen());
        QTest::qWait(700);
        QCOMPARE(depth(), 3);
        // Resting on a row opens its column after a moment, nothing chosen in
        // it; the one that comes opens nothing further.
        auto* foldersColumn = column(object.get(), 2);
        QVERIFY(foldersColumn);
        QTRY_VERIFY(on(foldersColumn, 3).x() > 0);
        pointer.moveTo(foldersColumn, on(foldersColumn, 3, 0.2));
        pointer.moveTo(foldersColumn, on(foldersColumn, 3, 0.4));
        QTest::qWait(150);
        QCOMPARE(depth(), 3); // not at once
        QTRY_COMPARE(folder(), work + u"\\25年"_s);
        QCOMPARE(depth(), 4);
        QCOMPARE(highlighted(), -1);
        QTest::qWait(700);
        QCOMPARE(depth(), 4);
        QVERIFY(shot(column(object.get(), 3), u"folder-page-pointer"_s));
        // Back on the row of a column before whose column is up: the columns
        // after that one close.
        pointer.moveTo(favoritesColumn, on(favoritesColumn, 0));
        QTRY_COMPARE(depth(), 3);
        QCOMPARE(folder(), work);
        QCOMPARE(highlighted(), 3);
        // Onto a row there that leads nowhere: every column after its own closes.
        pointer.moveTo(favoritesColumn, on(favoritesColumn, 1, 0.1));
        QTRY_COMPARE(depth(), 2);
        QCOMPARE(highlighted(), 1);
        QVERIFY(!foldersColumn->isVisible());
        // A click on a folder's row goes there.
        pointer.click(favoritesColumn, on(favoritesColumn, 0, 0.1));
        QVERIFY(!menu.isOpen());
        QCOMPARE(opened, QStringList {work});
        QCOMPARE(::GetForegroundWindow(), sourceHandle);

        // Closed before the folder answered: nothing comes for the next menu.
        QVERIFY(open());
        QSignalSpy listed(&menu, &FolderMenu::folderListed);
        menu.listFolder(work);
        menu.dismiss();
        QVERIFY(open());
        QTest::qWait(300);
        QCOMPARE(listed.size(), 0);
        QCOMPARE(folder(), QString());
        menu.dismiss();
        QCOMPARE(warnings.count(), 0);
    }

    // A folder's column with its files (GitHub #384): folders first, then
    // files, a file chosen opened; an empty folder says so; past 500 files a
    // row for the folder itself. Each column as wide as its names want,
    // between the narrowest and widest a column goes.
    void folderPageFiles()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QDir root(temporary.path());
        const QString longName = u"c 二〇二六年度华东区域重点客户合同归档与项目验收资料汇总"_s;
        for (const QString& name : {u"资料/b 子文件夹"_s, u"资料/a 子文件夹"_s, u"资料/"_s + longName, u"资料/a 子文件夹/空的"_s})
            QVERIFY(root.mkpath(name));
        for (const QString& name : {u"资料/说明.txt"_s, u"资料/10.txt"_s, u"资料/2.txt"_s}) {
            QFile file(root.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        QVERIFY(root.mkpath(u"很多"_s));
        for (int i = 1; i <= 502; ++i) {
            QFile file(root.filePath(u"很多/%1.txt"_s.arg(i)));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        const QString data = QDir::toNativeSeparators(root.filePath(u"资料"_s));
        const QString many = QDir::toNativeSeparators(root.filePath(u"很多"_s));
        const HWND previous = ::GetForegroundWindow();
        auto restore = qScopeGuard([previous] {
            if (previous && ::IsWindow(previous))
                ::SetForegroundWindow(previous);
        });
        QWindow source;
        source.setTitle(u"WinShun folder files test"_s);
        source.setGeometry(QRect(awayFromPointer(QSize(1200, 500)).topLeft(), QSize(320, 160)));
        source.show();
        QVERIFY(QTest::qWaitForWindowExposed(&source));
        win::bringToFront(&source);
        const HWND sourceHandle = reinterpret_cast<HWND>(source.winId());
        QTRY_COMPARE_WITH_TIMEOUT(::GetForegroundWindow(), sourceHandle, 3000);

        Favorites favorites(temporary.filePath(u"favorites.json"_s));
        QVERIFY(favorites.add({Favorite::Kind::Folder, data, u"资料"_s, {}}));
        QVERIFY(favorites.add({Favorite::Kind::Folder, many, u"很多"_s, {}}));
        FolderMenu menu(nullptr, &favorites);
        menu.setRecordHistory(false);
        menu.setGroups(true, false, false);
        menu.setListFiles(true);
        QStringList opened; // never the real programs
        menu.setOpener([&](const QString& path) { opened.append(QDir::toNativeSeparators(path)); });
        Pointer pointer;
        menu.setCursorSource([&pointer] { return pointer.at; });
        QQmlEngine engine;
        engine.addImageProvider(u"fileicon"_s, new FileIconProvider);
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        std::unique_ptr<QObject> object = load(engine, menu);
        QVERIFY(object);
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        QVERIFY(window);
        menu.setWindow(window);
        QSignalSpy changed(&menu, &FolderMenu::entriesChanged);
        const auto open = [&] {
            changed.clear();
            menu.hotkeyPressed();
            return changed.wait(5000) && menu.isOpen();
        };
        const int narrowest = object->property("minWidth").toInt();
        const int widest = object->property("maxWidth").toInt();
        QVERIFY(narrowest > 0 && narrowest < widest);
        const auto depth = [&] { return object->property("depth").toInt(); };
        const auto highlighted = [&] { return object->property("highlighted").toInt(); };
        const auto folder = [&] { return value(object.get(), u"page === null ? '' : (page.folder ?? '')"_s).toString(); };
        const auto texts = [&] { return value(object.get(), u"entries.map(e => e.text ?? '').join('|')"_s).toString(); };
        const auto key = [&](Qt::Key k) { emit menu.keyPressed(k, {}); };
        const auto shot = [&](QQuickWindow* shown, const QString& name) {
            const QString evidence = qEnvironmentVariable("WINSHUN_MENU_EVIDENCE");
            return evidence.isEmpty() || (QDir().mkpath(evidence) && shown->grabWindow().save(evidence + u'/' + name + u".png"_s));
        };

        QVERIFY(open());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QVERIFY(window->width() >= narrowest && window->width() <= widest);
        key(Qt::Key_Down);
        key(Qt::Key_Right);
        QCOMPARE(texts(), u"资料|很多"_s);
        QCOMPARE(column(object.get(), 1)->width(), narrowest); // short names
        key(Qt::Key_Right);
        QTRY_COMPARE(folder(), data);
        QCOMPARE(texts(), u"a 子文件夹|b 子文件夹|"_s + longName + u"|2.txt|10.txt|说明.txt"_s);
        auto* files = column(object.get(), 2);
        QVERIFY(files);
        QTRY_VERIFY(files->isVisible());
        QCOMPARE(files->width(), widest); // the long name: cut short at the widest
        QTest::qWait(150); // asynchronous shell icons before visual evidence
        QVERIFY(shot(column(object.get(), 1), u"files-favorites"_s));
        QVERIFY(shot(files, u"files-column"_s));
        QVERIFY(files->contentItem()->childItems().first()->property("naturalWidth").toReal() > widest);
        QVERIFY2(aligned(files->x(), column(object.get(), 1)->x() + column(object.get(), 1)->width() - 1),
            qPrintable(u"x %1"_s.arg(files->x())));
        // A file leads nowhere; Enter opens it.
        key(Qt::Key_End);
        QCOMPARE(highlighted(), 5);
        key(Qt::Key_Right);
        QTest::qWait(300);
        QCOMPARE(depth(), 3);
        key(Qt::Key_Return);
        QCOMPARE(opened, QStringList {data + u"\\说明.txt"_s});
        QVERIFY(!menu.isOpen());
        opened.clear();

        // An empty folder says so, nothing to choose.
        QVERIFY(open());
        key(Qt::Key_Down);
        key(Qt::Key_Right);
        key(Qt::Key_Right);
        QTRY_COMPARE(folder(), data);
        key(Qt::Key_Right);
        QTRY_COMPARE(folder(), data + u"\\a 子文件夹"_s);
        QCOMPARE(texts(), u"空的"_s);
        key(Qt::Key_Right);
        QTRY_COMPARE(folder(), data + u"\\a 子文件夹\\空的"_s);
        QCOMPARE(texts(), u"空文件夹"_s);
        QCOMPARE(highlighted(), -1);
        menu.dismiss();

        // 500 files, then a row that opens the folder for the rest.
        QVERIFY(open());
        key(Qt::Key_Down);
        key(Qt::Key_Right);
        key(Qt::Key_Down);
        key(Qt::Key_Right);
        QTRY_COMPARE(folder(), many);
        QCOMPARE(value(object.get(), u"entries.length"_s).toInt(), 501);
        QCOMPARE(value(object.get(), u"entries[0].text + '|' + entries[499].text"_s).toString(), u"1.txt|500.txt"_s);
        QCOMPARE(value(object.get(), u"entries[500].text"_s).toString(), u"还有 2 个文件，打开文件夹查看"_s);
        key(Qt::Key_End);
        key(Qt::Key_Return);
        QCOMPARE(opened, QStringList {many});
        QVERIFY(!menu.isOpen());

        // Without files: only the folders, as before.
        opened.clear();
        menu.setListFiles(false);
        QVERIFY(open());
        key(Qt::Key_Down);
        key(Qt::Key_Right);
        key(Qt::Key_Down);
        key(Qt::Key_Right);
        QTRY_COMPARE(folder(), many);
        QCOMPARE(texts(), u"没有子文件夹"_s);
        menu.dismiss();
        QCOMPARE(warnings.count(), 0);
    }

    void cascadeColumns_data()
    {
        QTest::addColumn<bool>("dark");
        QTest::newRow("light") << false;
        QTest::newRow("dark") << true;
    }

    // Each column beside the one before it (GitHub #348): on that one's side
    // while there is room, flipped where the screen ends and on that way
    // after, against the edge (over the one before) where neither side has
    // room; its first row level with the row it came from; all inside the
    // work area. Past eight columns the last window shows the last column.
    void cascadeColumns()
    {
        QFETCH(bool, dark);
        const auto scheme = QGuiApplication::styleHints()->colorScheme();
        const auto restore = qScopeGuard([&] { QGuiApplication::styleHints()->setColorScheme(scheme); });
        QGuiApplication::styleHints()->setColorScheme(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
        QVariantList chain {leaf(u"底"_s)};
        for (int level = 10; level >= 1; --level)
            chain = {group(u"层 %1"_s.arg(level), chain), leaf(u"文件 a"_s), leaf(u"文件 b"_s)};
        QVariantList many;
        for (int i = 1; i <= 14; ++i)
            many.append(leaf(u"文件夹 %1"_s.arg(i)));
        FolderMenu menu(nullptr, nullptr);
        menu.previewEntries({chain.first(),
            group(u"项目资料"_s, {leaf(u"2024"_s),
                group(u"2025"_s, {leaf(u"01 一月"_s), leaf(u"02 二月"_s), leaf(u"03 三月：一段很长的名称，用来检查省略"_s)}),
                leaf(u"客户合同"_s), leaf(u"设计素材"_s)}),
            leaf(u"年度报告"_s), leaf(u"会议记录"_s), leaf(u"归档备份"_s), leaf(u"财务报表"_s), leaf(u"产品文档"_s),
            group(u"很多"_s, many)});
        Pointer pointer; // never over the menu here: the keys only
        menu.setCursorSource([&pointer] { return pointer.at; });
        QQmlEngine engine;
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        std::unique_ptr<QObject> object = load(engine, menu);
        QVERIFY(object);
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        QVERIFY(window);
        const int width = window->width();
        const QRect area = awayFromPointer(QSize(width + 2 * object->property("maxWidth").toInt() + 60, 460));
        const auto behind = backdrop(area, dark);
        const auto popup = [&](const QRect& within, QPoint at) {
            emit menu.popupRequested(QPointF(at));
            object->setProperty("availableArea", QRectF(within));
            QMetaObject::invokeMethod(object.get(), "place");
        };
        const auto key = [&](Qt::Key k) { emit menu.keyPressed(k, {}); };
        const auto depth = [&] { return object->property("depth").toInt(); };
        const auto highlighted = [&] { return object->property("highlighted").toInt(); };
        const auto tops = [](qreal a, qreal b) { return u"row tops %1 and %2"_s.arg(a).arg(b).toUtf8(); };

        // To the right while there is room, each first row level with the row
        // it came from, which stays highlighted, fainter.
        popup(area, area.topLeft() + QPoint(8, 8));
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QCOMPARE(window->position(), area.topLeft() + QPoint(8, 8));
        key(Qt::Key_Down);
        key(Qt::Key_Down);
        key(Qt::Key_Right);
        QCOMPARE(depth(), 2);
        auto* first = column(object.get(), 1);
        QVERIFY(first);
        QVERIFY(first->isVisible());
        QTRY_VERIFY(rowItem(first, 1));
        QCOMPARE(first->transientParent(), window);
        QCOMPARE(::GetWindow(handle(first), GW_OWNER), handle(window)); // in front of the menu, always
        QVERIFY(first->flags().testFlag(Qt::WindowDoesNotAcceptFocus));
        QVERIFY(!first->isActive());
        QCOMPARE(first->width(), object->property("minWidth").toInt()); // short names: as narrow as a column goes
        QVERIFY2(aligned(first->x(), window->x() + width - 1), qPrintable(u"x %1"_s.arg(first->x())));
        QVERIFY2(aligned(topOf(first, 0), topOf(window, 1)), tops(topOf(first, 0), topOf(window, 1)).constData());
        QCOMPARE(highlighted(), 0);
        QCOMPARE(value(object.get(), u"rowShown(0)"_s).toInt(), 1);
        QVERIFY(value(object.get(), u"fainter(0)"_s).toBool());
        key(Qt::Key_Down);
        key(Qt::Key_Right);
        QCOMPARE(depth(), 3);
        auto* second = column(object.get(), 2);
        QVERIFY(second);
        QVERIFY(second->isVisible());
        QTRY_VERIFY(rowItem(second, 0));
        QVERIFY2(aligned(second->x(), first->x() + first->width() - 1), qPrintable(u"x %1"_s.arg(second->x())));
        QVERIFY2(aligned(topOf(second, 0), topOf(first, 1)), tops(topOf(second, 0), topOf(first, 1)).constData());
        QCOMPARE(value(object.get(), u"rowShown(1)"_s).toInt(), 1);
        // On the screen's own pixels: each border the columns share one line,
        // every row level with the one it came from (half a pixel at 150 %).
        QByteArray wrong = seam(window, first, 1);
        QVERIFY2(wrong.isEmpty(), wrong.constData());
        wrong = seam(first, second, 1);
        QVERIFY2(wrong.isEmpty(), wrong.constData());
        QVERIFY2(std::abs(screenTop(first, 0) - screenTop(window, 1)) <= 0.51,
            tops(screenTop(first, 0), screenTop(window, 1)).constData());
        QVERIFY2(std::abs(screenTop(second, 0) - screenTop(first, 1)) <= 0.51,
            tops(screenTop(second, 0), screenTop(first, 1)).constData());
        QVERIFY(screenEvidence({window, first, second}, dark ? u"cascade-dark"_s : u"cascade-light"_s));

        // The full path in front of every column, those shown after it too.
        key(Qt::Key_Left);
        QCOMPARE(depth(), 2);
        auto* tip = object->findChild<QQuickWindow*>(u"menuPathTip"_s);
        QVERIFY(tip);
        object->setProperty("hoveredText", u"C:\\项目资料\\2025"_s);
        object->setProperty("hoveredEntry", QVariant::fromValue(rowItem(first, 1)));
        QTRY_VERIFY(tip->isVisible());
        QVERIFY(inFront(tip, first));
        key(Qt::Key_Right);
        QCOMPARE(depth(), 3);
        QVERIFY(second->isVisible());
        QVERIFY2(inFront(tip, second) && inFront(tip, first) && inFront(tip, window), "the path behind a column");
        QTRY_VERIFY(rowItem(second, 0));
        object->setProperty("hoveredText", u"C:\\项目资料\\2025\\01 一月"_s);
        object->setProperty("hoveredEntry", QVariant::fromValue(rowItem(second, 0)));
        QTRY_COMPARE(tip->property("shownText").toString(), u"C:\\项目资料\\2025\\01 一月"_s);
        QVERIFY(tip->isVisible());
        QVERIFY2(inFront(tip, second) && inFront(tip, first), "the path behind its own column");
        object->setProperty("hoveredText", QString());
        QTRY_VERIFY(!tip->isVisible());
        key(Qt::Key_Escape);
        QVERIFY(!window->isVisible());
        QVERIFY(!first->isVisible());
        QVERIFY(!second->isVisible());

        // Where the screen ends on the right: to the left, and on that way after.
        const QPoint rightmost(area.x() + area.width() - 8 - width - 20, area.y() + 8);
        popup(area, rightmost);
        QCOMPARE(window->position(), rightmost);
        key(Qt::Key_Down);
        key(Qt::Key_Down);
        key(Qt::Key_Right);
        QVERIFY(first->isVisible());
        QVERIFY2(aligned(first->x(), window->x() - first->width() + 1), qPrintable(u"x %1"_s.arg(first->x())));
        QCOMPARE(first->property("direction").toInt(), -1);
        QVERIFY2(aligned(topOf(first, 0), topOf(window, 1)), tops(topOf(first, 0), topOf(window, 1)).constData());
        key(Qt::Key_Down);
        key(Qt::Key_Right);
        QVERIFY(second->isVisible());
        QVERIFY2(aligned(second->x(), first->x() - second->width() + 1), qPrintable(u"x %1"_s.arg(second->x())));
        QVERIFY(inside(area, second));
        wrong = seam(window, first, -1);
        QVERIFY2(wrong.isEmpty(), wrong.constData());
        wrong = seam(first, second, -1);
        QVERIFY2(wrong.isEmpty(), wrong.constData());
        key(Qt::Key_Escape);

        // No room on either side: against the edge, over the menu.
        const QRect narrow(area.topLeft(), QSize(width + 150, area.height()));
        popup(narrow, narrow.topLeft() + QPoint(8, 8));
        key(Qt::Key_Down);
        key(Qt::Key_Down);
        key(Qt::Key_Right);
        QVERIFY(first->isVisible());
        QVERIFY(inside(narrow, first));
        QVERIFY(first->x() < window->x() + width - 1);
        QVERIFY2(aligned(topOf(first, 0), topOf(window, 1)), tops(topOf(first, 0), topOf(window, 1)).constData());
        key(Qt::Key_Escape);

        // Level with its row only as far as the work area lets it.
        popup(area, area.topLeft() + QPoint(8, 8));
        key(Qt::Key_End);
        QCOMPARE(highlighted(), 7);
        key(Qt::Key_Right);
        QVERIFY(first->isVisible());
        QTRY_VERIFY(rowItem(first, 0));
        QVERIFY(inside(area, first));
        QVERIFY2(topOf(first, 0) < topOf(window, 7) - 1, tops(topOf(first, 0), topOf(window, 7)).constData());
        key(Qt::Key_Escape);

        // Deeper than eight columns: the last window shows the last column.
        popup(area, area.topLeft() + QPoint(8, 8));
        key(Qt::Key_Down);
        for (int i = 0; i < 10; ++i)
            key(Qt::Key_Right);
        QCOMPARE(depth(), 11);
        QCOMPARE(value(object.get(), u"windows.length"_s).toInt(), 7);
        QVERIFY(!column(object.get(), 8));
        QCOMPARE(value(object.get(), u"windows[6].page.text"_s).toString(), u"层 10"_s);
        for (int visual = 0; visual < 8; ++visual) {
            auto* shown = column(object.get(), visual);
            QVERIFY(shown && shown->isVisible());
            QVERIFY2(inside(area, shown), qPrintable(u"column %1 at %2"_s.arg(visual).arg(shown->x())));
            if (visual == 0)
                continue;
            // Right, right, then left over them, and so on: every seam one line.
            wrong = seam(column(object.get(), visual - 1), shown, shown->property("direction").toInt());
            QVERIFY2(wrong.isEmpty(), qPrintable(u"column %1: "_s.arg(visual) + QString::fromUtf8(wrong)));
        }
        key(Qt::Key_Left);
        QCOMPARE(depth(), 10);
        QCOMPARE(value(object.get(), u"windows[6].page.text"_s).toString(), u"层 9"_s);
        QCOMPARE(highlighted(), 0);
        key(Qt::Key_Escape);
        for (int visual = 0; visual < 8; ++visual)
            QVERIFY(!column(object.get(), visual)->isVisible());
        QCOMPARE(warnings.count(), 0);
    }

    // The pointer (GitHub #348): resting on a row opens its column after a
    // moment; on its way there it passes rows that open nothing (menu aim)
    // unless it stops on one; back on a row of a column before, the columns
    // after that one close; a column that comes over a pointer at rest
    // chooses nothing under it until the pointer moves.
    void cascadePointer()
    {
        FolderMenu menu(nullptr, nullptr);
        menu.previewEntries({
            group(u"项目资料"_s, {group(u"2024"_s, {leaf(u"一月"_s), leaf(u"二月"_s)}), group(u"2025"_s, {leaf(u"三月"_s)}),
                leaf(u"说明"_s), leaf(u"合同"_s), leaf(u"报告"_s), leaf(u"素材"_s)}),
            group(u"归档"_s, {leaf(u"旧项目"_s), leaf(u"备份"_s), leaf(u"其他"_s), leaf(u"杂项"_s)}),
            leaf(u"设置"_s),
            group(u"图片"_s, {group(u"截图"_s, {leaf(u"今天"_s), leaf(u"昨天"_s)}), group(u"壁纸"_s, {leaf(u"风景"_s)}),
                leaf(u"图标"_s)}),
            leaf(u"Repos"_s)});
        Pointer pointer;
        menu.setCursorSource([&pointer] { return pointer.at; });
        QQmlEngine engine;
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        std::unique_ptr<QObject> object = load(engine, menu);
        QVERIFY(object);
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        QVERIFY(window);
        const int width = window->width();
        const QRect area = awayFromPointer(QSize(width + 2 * object->property("maxWidth").toInt() + 60, 460));
        const auto popup = [&](const QRect& within, QPoint at) {
            emit menu.popupRequested(QPointF(at));
            object->setProperty("availableArea", QRectF(within));
            QMetaObject::invokeMethod(object.get(), "place");
        };
        const auto key = [&](Qt::Key k, const QString& text = {}) { emit menu.keyPressed(k, text); };
        const auto depth = [&] { return object->property("depth").toInt(); };
        const auto highlighted = [&] { return object->property("highlighted").toInt(); };
        const auto from = [&](int level) {
            return value(object.get(), u"pages.length > %1 ? pages[%1].from : -1"_s.arg(level)).toInt();
        };
        const auto aiming = [&](int row) { return value(object.get(), u"aim.running && aimRow === %1"_s.arg(row)).toBool(); };
        const auto state = [&] {
            return value(object.get(), u"JSON.stringify({aimRow, hoverRow, pointerRow, depth, rest: restingCursor, last: lastCursor})"_s)
                .toString().toUtf8();
        };

        // Resting on a row opens its column after a moment, nothing chosen in it.
        popup(area, area.topLeft() + QPoint(8, 8));
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QTRY_VERIFY(rowItem(window, 4));
        pointer.moveTo(window, on(window, 0));
        QCOMPARE(highlighted(), 0);
        QTest::qWait(150);
        QCOMPARE(depth(), 1); // not at once
        QTRY_COMPARE(depth(), 2);
        QCOMPARE(from(0), 0);
        QCOMPARE(highlighted(), -1);
        auto* first = column(object.get(), 1);
        QVERIFY(first);
        QTRY_VERIFY(rowItem(first, 2));

        // On its way to that column, across the rows below: they open nothing.
        pointer.moveTo(window, on(window, 1, 0.8));
        QVERIFY2(aiming(1), state().constData());
        QCOMPARE(value(object.get(), u"rowShown(0)"_s).toInt(), 0);
        pointer.moveTo(first, on(first, 2, 0.1));
        QVERIFY(!aiming(1));
        QCOMPARE(highlighted(), 2);
        QTest::qWait(500);
        QCOMPARE(depth(), 2);
        QCOMPARE(from(0), 0);

        // Stopped on one of them: chosen after all, and its column opens.
        pointer.moveTo(window, on(window, 0));
        QTest::qWait(400); // on the row its column came from: as it was
        QCOMPARE(depth(), 2);
        QCOMPARE(from(0), 0);
        pointer.moveTo(window, on(window, 1, 0.8));
        QVERIFY2(aiming(1), state().constData());
        QTest::qWait(100);
        QCOMPARE(from(0), 0);
        QTRY_COMPARE(from(0), 1);
        QCOMPARE(depth(), 2);

        // Deeper, then back on the row in the menu that the column came from:
        // the columns after that one close.
        pointer.moveTo(window, on(window, 0, 0.1)); // up its left side, not towards the column
        QTRY_COMPARE(from(0), 0);
        QTRY_VERIFY(rowItem(first, 0));
        pointer.moveTo(first, on(first, 0));
        QTRY_COMPARE(depth(), 3);
        auto* second = column(object.get(), 2);
        QVERIFY(second && second->isVisible());
        pointer.moveTo(window, on(window, 0));
        QTRY_COMPARE(depth(), 2);
        QCOMPARE(highlighted(), 0);
        QVERIFY(!second->isVisible());
        // A row there that leads nowhere: every column after the menu closes.
        pointer.moveTo(window, on(window, 2, 0.1));
        QTRY_COMPARE(depth(), 1);
        QCOMPARE(highlighted(), 2);
        QVERIFY(!first->isVisible());

        // Letters choose in the last column.
        pointer.leave();
        key(Qt::Key_R, u"r"_s);
        QCOMPARE(highlighted(), 4);
        key(Qt::Key_Home);
        key(Qt::Key_Right);
        QCOMPARE(depth(), 2);
        QCOMPARE(highlighted(), 0);
        key(Qt::Key_2, u"2"_s);
        QCOMPARE(highlighted(), 1);
        key(Qt::Key_Escape);

        // No room beside the menu: the column comes over the pointer resting
        // on its row, and chooses nothing under it until the pointer moves.
        const QRect narrow(area.topLeft(), QSize(width + 150, area.height()));
        popup(narrow, narrow.topLeft() + QPoint(8, 8));
        pointer.moveTo(window, on(window, 3, 0.8));
        QTRY_COMPARE(depth(), 2);
        QVERIFY(first->isVisible());
        QVERIFY2(first->geometry().contains(pointer.at),
            qPrintable(u"pointer %1,%2 column x %3"_s.arg(pointer.at.x()).arg(pointer.at.y()).arg(first->x())));
        pointer.cameUnder(first);
        QTest::qWait(700);
        QCOMPARE(depth(), 2);
        QCOMPARE(highlighted(), -1);
        pointer.moveTo(first, first->mapFromGlobal(pointer.at) + QPoint(3, 0));
        QTRY_COMPARE(depth(), 3);
        key(Qt::Key_Escape);
        QCOMPARE(warnings.count(), 0);
    }

    // A column scrolled (GitHub #348): the columns after it follow the row
    // they came from while it is in sight and close once it is not; the rows
    // the list brings under the pointer at rest open nothing until it moves.
    void cascadeScroll()
    {
        QVariantList folders;
        for (int i = 1; i <= 30; ++i)
            folders.append(group(u"文件夹 %1"_s.arg(i), {leaf(u"文件 %1"_s.arg(i))}));
        FolderMenu menu(nullptr, nullptr);
        menu.previewEntries({group(u"很多文件夹"_s, folders), leaf(u"设置"_s)});
        Pointer pointer;
        menu.setCursorSource([&pointer] { return pointer.at; });
        QQmlEngine engine;
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        std::unique_ptr<QObject> object = load(engine, menu);
        QVERIFY(object);
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        QVERIFY(window);
        const QRect area = awayFromPointer(QSize(3 * window->width() + 60, 460));
        emit menu.popupRequested(QPointF(area.topLeft() + QPoint(8, 8)));
        object->setProperty("availableArea", QRectF(area));
        QMetaObject::invokeMethod(object.get(), "place");
        QVERIFY(QTest::qWaitForWindowExposed(window));
        const auto key = [&](Qt::Key k) { emit menu.keyPressed(k, {}); };
        const auto depth = [&] { return object->property("depth").toInt(); };
        const auto from = [&](int level) {
            return value(object.get(), u"pages.length > %1 ? pages[%1].from : -1"_s.arg(level)).toInt();
        };
        const auto inSight = [&](int row) { return value(object.get(), u"columnAt(1).rowInSight(%1)"_s.arg(row)).toBool(); };
        const auto state = [&] {
            return value(object.get(), u"JSON.stringify({hoverRow, pointerRow, highlighted, depth, rest: restingCursor})"_s)
                .toString().toUtf8();
        };

        // Row 8 of the long column opens its own beside it.
        key(Qt::Key_Down);
        key(Qt::Key_Right);
        auto* first = column(object.get(), 1);
        QVERIFY(first && first->isVisible());
        QTRY_VERIFY(rowItem(first, 8));
        for (int i = 0; i < 8; ++i)
            key(Qt::Key_Down);
        key(Qt::Key_Right);
        QCOMPARE(depth(), 3);
        QCOMPARE(from(1), 8);
        auto* second = column(object.get(), 2);
        QVERIFY(second && second->isVisible());
        QTRY_VERIFY(rowItem(second, 0));
        auto* list = visualItem(first->contentItem(), u"folderMenuScroll"_s);
        QVERIFY(list);
        pointer.moveTo(first, on(first, 8)); // on that row, then at rest
        QTest::qWait(400);
        QCOMPARE(depth(), 3);
        QCOMPARE(from(1), 8);

        // Two rows down: its column follows the row.
        const qreal was = screenTop(first, 8);
        list->setProperty("contentY", 2 * object->property("itemHeight").toReal());
        QVERIFY(screenTop(first, 8) < was - 10);
        QVERIFY(inSight(8));
        QCOMPARE(depth(), 3);
        QVERIFY2(std::abs(screenTop(second, 0) - screenTop(first, 8)) <= 0.51,
            qPrintable(u"row tops %1 and %2"_s.arg(screenTop(second, 0)).arg(screenTop(first, 8))));
        QTest::qWait(700); // the row now under the pointer: nothing
        QVERIFY2(depth() == 3 && from(1) == 8, state().constData());

        // The wheel on until the row is out of sight: its column closes, the
        // row stays chosen, and nothing under the pointer opens.
        const QPoint local = first->mapFromGlobal(pointer.at);
        // A notch moves as many rows as the system's wheel lines, not two rows'
        // worth of 24-pixel lines (GitHub #384).
        const qreal top = list->property("contentY").toReal();
        const qreal step = std::max(1, QGuiApplication::styleHints()->wheelScrollLines()) * object->property("itemHeight").toReal();
        wheel(first, local, -1);
        QTRY_VERIFY2(list->property("contentY").toReal() - top >= step - 1,
            qPrintable(u"one notch moved %1 of %2"_s.arg(list->property("contentY").toReal() - top).arg(step)));
        for (int i = 0; i < 12 && depth() == 3; ++i) {
            wheel(first, local, -1);
            QTest::qWait(200);
        }
        QVERIFY2(depth() == 2, state().constData());
        QVERIFY(!second->isVisible());
        QVERIFY(!inSight(8));
        QCOMPARE(object->property("highlighted").toInt(), 8);
        QTRY_VERIFY(!list->property("moving").toBool());
        QTest::qWait(700);
        QVERIFY2(depth() == 2, state().constData());

        // The pointer moves: the row under it opens its column.
        pointer.moveTo(first, local + QPoint(3, 0));
        QTRY_COMPARE(depth(), 3);
        QVERIFY(from(1) > 8);
        key(Qt::Key_Escape);
        QVERIFY(!first->isVisible());
        QCOMPARE(warnings.count(), 0);
    }

    // Favorite apps can be collapsed in place inside the menu (remembered) and
    // any favorite kind can be hidden completely via setFavoriteKinds.
    void favoriteKindsAndCollapsibleApps()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        Favorites favorites(temporary.filePath(u"favorites.json"_s));
        for (const QString& name : {u"不忘初心"_s, u"教程"_s, u"项目"_s}) {
            const QString dir = temporary.filePath(name);
            QVERIFY(QDir().mkpath(dir));
            QVERIFY(favorites.add({Favorite::Kind::Folder, QDir::toNativeSeparators(dir), name, {}}));
        }
        const QString output = temporary.filePath(u"toggle-cmd.txt"_s);
        QString quoted = QDir::toNativeSeparators(output);
        quoted.replace(u'\'', u"''"_s);
        Favorite command {Favorite::Kind::Command, u"winshun-command:toggle-test"_s, u"运行检查"_s, u"chk"_s,
            u"powershell.exe -NoProfile -NonInteractive -Command \"[IO.File]::WriteAllText('"_s + quoted + u"','ok')\""_s,
            temporary.path()};
        command.silent = true;
        QVERIFY(favorites.add(command));
        QVERIFY(favorites.add({Favorite::Kind::File, temporary.filePath(u"notes.txt"_s), u"笔记"_s, {}}));
        QVERIFY(favorites.add({Favorite::Kind::Place, u"winshun-place:test"_s, u"蓝牙设置"_s, {}}));
        for (int i = 1; i <= 12; ++i) {
            QVERIFY(favorites.add({Favorite::Kind::App, u"shell:AppsFolder\\demo.app.%1"_s.arg(i),
                u"示例应用 %1"_s.arg(i), {}}));
        }

        FolderMenu menu(nullptr, &favorites);
        menu.setRecordHistory(false);
        menu.setGroups(true, false, false);
        Pointer pointer;
        menu.setCursorSource([&pointer] { return pointer.at; });
        QQmlEngine engine;
        engine.addImageProvider(u"fileicon"_s, new FileIconProvider);
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        std::unique_ptr<QObject> object = load(engine, menu);
        QVERIFY(object);
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        QVERIFY(window);
        menu.setWindow(window);

        const QRect area = awayFromPointer(QSize(780, 560));
        QSignalSpy expandedSpy(&menu, &FolderMenu::appsExpandedRequested);
        const auto open = [&](QPoint anchor = {}) {
            menu.previewMenu(temporary.path());
            const QPoint at = anchor.isNull() ? area.topLeft() + QPoint(8, 8) : anchor;
            emit menu.popupRequested(QPointF(at));
            object->setProperty("availableArea", QRectF(area));
            QMetaObject::invokeMethod(object.get(), "place");
            return window->isVisible();
        };
        const auto depth = [&] { return object->property("depth").toInt(); };
        const auto highlighted = [&] { return object->property("highlighted").toInt(); };
        const auto key = [&](Qt::Key k) { emit menu.keyPressed(k, {}); };
        const auto capture = [&](const QList<QQuickWindow*>& windows, const QString& name) {
            const QString folder = qEnvironmentVariable("WINSHUN_MENU_EVIDENCE");
            if (folder.isEmpty())
                return true;
            QTest::qWait(250);
            QRect bounds;
            for (const QQuickWindow* w : windows)
                bounds |= w->geometry();
            const qreal dpr = windows.first()->devicePixelRatio();
            QImage canvas(bounds.size() * dpr, QImage::Format_ARGB32_Premultiplied);
            canvas.fill(QColor(0xe3, 0xe8, 0xee));
            QPainter painter(&canvas);
            for (QQuickWindow* w : windows) {
                QImage grab = w->grabWindow();
                grab.setDevicePixelRatio(1);
                painter.drawImage(QPointF((w->x() - bounds.x()) * dpr, (w->y() - bounds.y()) * dpr), grab);
            }
            painter.end();
            return QDir().mkpath(folder) && canvas.save(folder + u'/' + name + u".png"_s);
        };

        // 1. Submenu mode: starts expanded, click collapses in place and emits persistence signal.
        QVERIFY(open());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QCOMPARE(menu.entries().first().toMap().value(u"detail"_s).toString(), u"18"_s);
        QTRY_VERIFY(rowItem(window, 0));
        pointer.click(window, on(window, 0));
        QCOMPARE(depth(), 2);
        auto* favColumn = column(object.get(), 1);
        QVERIFY(favColumn && favColumn->isVisible());
        // 6 non-apps (0..5), separator (6), toggle row (7), 12 apps (8..19)
        QTRY_VERIFY(rowItem(favColumn, 7));
        const int expandedHeight = favColumn->height();
        QCOMPARE(value(object.get(), u"pages[0].children.length"_s).toInt(), 20);
        QVERIFY(capture({window, favColumn}, u"apps-expanded"_s));

        pointer.click(favColumn, on(favColumn, 7));
        QVERIFY(window->isVisible()); // clicking toggle never dismisses the menu
        QCOMPARE(depth(), 2);
        QVERIFY(favColumn->isVisible());
        QCOMPARE(expandedSpy.size(), 1);
        QCOMPARE(expandedSpy.last().first().toBool(), false);
        QCOMPARE(menu.appsExpanded(), false);
        QCOMPARE(value(object.get(), u"pages[0].children.length"_s).toInt(), 8); // 6 non-apps + sep + toggle
        QCOMPARE(highlighted(), 7);
        QTRY_VERIFY(favColumn->height() < expandedHeight);
        QVERIFY(inside(area, favColumn));
        QVERIFY(capture({window, favColumn}, u"apps-collapsed"_s));

        // Keyboard: Right expands, Left collapses (staying in column 1), second Left closes column 1.
        pointer.leave();
        key(Qt::Key_End);
        QCOMPARE(highlighted(), 7);
        key(Qt::Key_Right);
        QCOMPARE(menu.appsExpanded(), true);
        QCOMPARE(value(object.get(), u"pages[0].children.length"_s).toInt(), 20);
        QCOMPARE(highlighted(), 7);
        QTRY_VERIFY(favColumn->height() == expandedHeight);
        QVERIFY(inside(area, favColumn));
        key(Qt::Key_Left);
        QCOMPARE(depth(), 2);
        QCOMPARE(menu.appsExpanded(), false);
        QCOMPARE(value(object.get(), u"pages[0].children.length"_s).toInt(), 8);
        key(Qt::Key_Space);
        QCOMPARE(menu.appsExpanded(), true);
        key(Qt::Key_Space);
        QCOMPARE(menu.appsExpanded(), false);
        key(Qt::Key_Left);
        QCOMPARE(depth(), 1);
        QVERIFY(!favColumn->isVisible());

        // Action IDs stay intact after in-place toggling: triggering the command works.
        key(Qt::Key_Right);
        QCOMPARE(depth(), 2);
        object->setProperty("highlighted", 3); // 运行检查
        key(Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(output), 10000);
        QVERIFY(!window->isVisible());

        // Reopening remembers the collapsed state.
        QVERIFY(open());
        const auto reopenedChildren = menu.entries().first().toMap().value(u"children"_s).toList();
        QCOMPARE(reopenedChildren.size(), 8);
        QCOMPARE(reopenedChildren[7].toMap().value(u"expanded"_s).toBool(), false);
        menu.dismiss();

        // Expanding a collapsed submenu near the bottom of availableArea keeps it inside the work area.
        QVERIFY(open(QPoint(area.x() + 8, area.y() + area.height() - 120)));
        key(Qt::Key_Down);
        key(Qt::Key_Right);
        QCOMPARE(depth(), 2);
        QTRY_VERIFY(favColumn->isVisible());
        QVERIFY(inside(area, favColumn));
        object->setProperty("highlighted", 7);
        key(Qt::Key_Return);
        QCOMPARE(menu.appsExpanded(), true);
        QTRY_VERIFY(favColumn->height() >= expandedHeight - 1);
        QVERIFY(inside(area, favColumn));
        menu.dismiss();
        menu.setAppsExpanded(false);

        // 2. All-inline mode (-1): toggling right in the top column expands & collapses in place.
        menu.setInlineCounts(FolderMenu::kInlineAll, 0, 0);
        QVERIFY(open());
        // heading(0), 6 non-apps(1..6), toggle(7), sep(8), 5 folder actions(9..13), sep(14), Settings(15)
        QCOMPARE(menu.entries()[7].toMap().value(u"toggle"_s).toString(), u"apps"_s);
        const int inlineCollapsedCount = menu.entries().size();
        const int inlineCollapsedHeight = window->height();
        QTRY_VERIFY(rowItem(window, 7));
        QVERIFY(capture({window}, u"inline-collapsed"_s));
        pointer.click(window, on(window, 7));
        QVERIFY(window->isVisible());
        QCOMPARE(menu.appsExpanded(), true);
        QCOMPARE(menu.entries().size(), inlineCollapsedCount + 12);
        QCOMPARE(highlighted(), 7);
        QTRY_VERIFY(window->height() >= inlineCollapsedHeight);
        QVERIFY(inside(area, window));
        QVERIFY(capture({window}, u"inline-expanded"_s));
        pointer.click(window, on(window, 7));
        QCOMPARE(menu.appsExpanded(), false);
        QCOMPARE(menu.entries().size(), inlineCollapsedCount);
        menu.dismiss();

        // 3. Top-N inline mode (8 > 6 non-apps): collapsed hides More, expanded adds 2 direct apps + More(10).
        menu.setInlineCounts(8, 0, 0);
        QVERIFY(open());
        const int topNCollapsedCount = menu.entries().size();
        QTRY_VERIFY(rowItem(window, 7));
        pointer.click(window, on(window, 7));
        QCOMPARE(menu.appsExpanded(), true);
        QCOMPARE(menu.entries().size(), topNCollapsedCount + 3); // + 2 direct apps + More
        QCOMPARE(menu.entries()[10].toMap().value(u"detail"_s).toString(), u"10"_s);
        pointer.click(window, on(window, 7));
        QCOMPARE(menu.appsExpanded(), false);
        QCOMPARE(menu.entries().size(), topNCollapsedCount);
        menu.dismiss();

        // 4. Favorite kind filtering: hiding apps removes apps, toggle and separator completely.
        menu.setInlineCounts(0, 0, 0);
        menu.setFavoriteKinds({true, true, false, true, true});
        QVERIFY(open());
        QCOMPARE(menu.entries().first().toMap().value(u"detail"_s).toString(), u"6"_s);
        QCOMPARE(menu.entries().first().toMap().value(u"children"_s).toList().size(), 6);
        menu.dismiss();

        // Folders only: badge shows 3 and only folders appear.
        menu.setFavoriteKinds({true, false, false, false, false});
        QVERIFY(open());
        QCOMPARE(menu.entries().first().toMap().value(u"detail"_s).toString(), u"3"_s);
        const auto folderOnly = menu.entries().first().toMap().value(u"children"_s).toList();
        QCOMPARE(folderOnly.size(), 3);
        QCOMPARE(folderOnly[0].toMap().value(u"text"_s).toString(), u"不忘初心"_s);
        menu.dismiss();

        QCOMPARE(warnings.count(), 0);
    }

    void favoriteCustomGroups()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString plainDir = QDir::toNativeSeparators(dir.filePath(u"日常目录"_s));
        const QString workDir = QDir::toNativeSeparators(dir.filePath(u"项目资料"_s));
        const QString workDoc = QDir::toNativeSeparators(dir.filePath(u"方案.txt"_s));
        QVERIFY(QDir().mkpath(plainDir) && QDir().mkpath(workDir));
        QFile doc(workDoc);
        QVERIFY(doc.open(QIODevice::WriteOnly));
        doc.write("ok");
        doc.close();

        Favorites favorites(dir.filePath(u"favorites.json"_s));
        const QString workId = favorites.addGroup(u"工作"_s);
        const QString appGroupId = favorites.addGroup(u"常用软件"_s);
        const QString emptyId = favorites.addGroup(u"空白组"_s);
        QVERIFY(!workId.isEmpty() && !appGroupId.isEmpty() && !emptyId.isEmpty());

        Favorite fPlain = favoriteForPath(plainDir, true);
        Favorite fWorkDir = favoriteForPath(workDir, true);
        fWorkDir.group = workId;
        Favorite fWorkDoc = favoriteForPath(workDoc, false);
        fWorkDoc.group = workId;
        Favorite fWorkApp {Favorite::Kind::App, u"shell:AppsFolder\\Work.App!App"_s, u"工作软件"_s, {}};
        fWorkApp.group = workId;
        Favorite fGroupedApp {Favorite::Kind::App, u"shell:AppsFolder\\Only.App!App"_s, u"独立软件"_s, {}};
        fGroupedApp.group = appGroupId;
        Favorite fUngroupedApp {Favorite::Kind::App, u"shell:AppsFolder\\Free.App!App"_s, u"未分组软件"_s, {}};
        QCOMPARE(favorites.addAll({fPlain, fWorkDir, fWorkDoc, fWorkApp, fGroupedApp, fUngroupedApp}), 6);

        FolderMenu menu(nullptr, &favorites);
        menu.setGroups(true, false, false);
        menu.setItems(false, false, false, false, false, false);
        menu.setAppsExpanded(false);

        // Submenu mode (inlineCount = 0): 收藏夹(6) contains ungrouped 日常目录,
        // custom group submenus 工作(3) & 常用软件(1) (empty 空白组 omitted),
        // then separator + collapsed ungrouped 应用(1).
        menu.setInlineCounts(0, 0, 0);
        menu.previewMenu();
        QCOMPARE(menu.entries().size(), 1);
        const QVariantMap favRoot = menu.entries().first().toMap();
        QCOMPARE(favRoot.value(u"detail"_s).toString(), u"6"_s);
        const QVariantList children = favRoot.value(u"children"_s).toList();
        QCOMPARE(children.size(), 5); // 日常目录, 工作›, 常用软件›, separator, 应用 toggle
        QCOMPARE(children[0].toMap().value(u"text"_s).toString(), u"日常目录"_s);
        QCOMPARE(children[1].toMap().value(u"text"_s).toString(), u"工作"_s);
        QCOMPARE(children[1].toMap().value(u"glyph"_s).toString(), u"ph:folders"_s);
        QCOMPARE(children[1].toMap().value(u"detail"_s).toString(), u"3"_s);
        const QVariantList workChildren = children[1].toMap().value(u"children"_s).toList();
        QCOMPARE(workChildren.size(), 3);
        QCOMPARE(workChildren[0].toMap().value(u"text"_s).toString(), u"项目资料"_s);
        QCOMPARE(workChildren[1].toMap().value(u"text"_s).toString(), u"方案.txt"_s);
        QCOMPARE(workChildren[2].toMap().value(u"text"_s).toString(), u"工作软件"_s); // stays inside user's group
        QCOMPARE(children[2].toMap().value(u"text"_s).toString(), u"常用软件"_s);
        QCOMPARE(children[2].toMap().value(u"detail"_s).toString(), u"1"_s);
        QVERIFY(children[3].toMap().value(u"separator"_s).toBool());
        QCOMPARE(children[4].toMap().value(u"toggle"_s).toString(), u"apps"_s);
        QCOMPARE(children[4].toMap().value(u"detail"_s).toString(), u"1"_s); // only ungrouped app

        // Inline-all mode (-1): heading(6), 日常目录, 工作›, 常用软件›, 应用 toggle(1).
        menu.setInlineCounts(FolderMenu::kInlineAll, 0, 0);
        menu.previewMenu();
        QCOMPARE(menu.entries().size(), 5);
        QCOMPARE(menu.entries()[0].toMap().value(u"detail"_s).toString(), u"6"_s);
        QCOMPARE(menu.entries()[1].toMap().value(u"text"_s).toString(), u"日常目录"_s);
        QCOMPARE(menu.entries()[2].toMap().value(u"text"_s).toString(), u"工作"_s);
        QCOMPARE(menu.entries()[3].toMap().value(u"text"_s).toString(), u"常用软件"_s);
        QCOMPARE(menu.entries()[4].toMap().value(u"toggle"_s).toString(), u"apps"_s);

        // Top-N inline mode (2): heading(6), 日常目录, 工作›, 更多›(2 actual items: 常用软件(1) + 未分组软件(1)).
        menu.setInlineCounts(2, 0, 0);
        menu.previewMenu();
        QCOMPARE(menu.entries().size(), 4);
        QCOMPARE(menu.entries()[3].toMap().value(u"text"_s).toString(), FolderMenu::tr("更多…"));
        QCOMPARE(menu.entries()[3].toMap().value(u"detail"_s).toString(), u"2"_s);

        // Kind filter hiding apps removes 常用软件 group (now empty) and 未分组软件 toggle,
        // while keeping 工作 with its 2 non-app items.
        menu.setInlineCounts(0, 0, 0);
        menu.setFavoriteKinds({true, true, false, true, true});
        menu.previewMenu();
        const QVariantMap noAppsRoot = menu.entries().first().toMap();
        QCOMPARE(noAppsRoot.value(u"detail"_s).toString(), u"3"_s);
        const QVariantList noAppsChildren = noAppsRoot.value(u"children"_s).toList();
        QCOMPARE(noAppsChildren.size(), 2); // 日常目录, 工作›(2)
        QCOMPARE(noAppsChildren[1].toMap().value(u"text"_s).toString(), u"工作"_s);
        QCOMPARE(noAppsChildren[1].toMap().value(u"detail"_s).toString(), u"2"_s);

        // Triggering an action inside a custom group opens that favorite cleanly.
        QString opened;
        menu.setOpener([&opened](const QString& path) { opened = path; });
        const int docAction = entry(menu, u"方案.txt"_s);
        QVERIFY(docAction >= 0);
        menu.trigger(docAction);
        QCOMPARE(opened, workDoc);
    }

    // A favorite's row right-clicked comes out of the favorites without a
    // trip to the settings: the menu stays up, the rows after it come up a
    // place, a group with none left goes, the others keep working.
    void rightClickRemovesFavorite()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const auto native = [&](const QString& name) { return QDir::toNativeSeparators(temporary.filePath(name)); };
        for (const QString& name : {u"甲"_s, u"乙"_s, u"丙"_s, u"项目资料"_s, u"合同"_s})
            QVERIFY(QDir().mkpath(native(name)));
        const QString notes = native(u"笔记.txt"_s);
        QFile file(notes);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("ok");
        file.close();

        Favorites favorites(temporary.filePath(u"favorites.json"_s));
        const QString workId = favorites.addGroup(u"工作"_s);
        QVERIFY(!workId.isEmpty());
        Favorite project = favoriteForPath(native(u"项目资料"_s), true);
        project.group = workId;
        Favorite contract = favoriteForPath(native(u"合同"_s), true);
        contract.group = workId;
        QCOMPARE(favorites.addAll({favoriteForPath(native(u"甲"_s), true), favoriteForPath(native(u"乙"_s), true),
                     favoriteForPath(native(u"丙"_s), true), favoriteForPath(notes, false), project, contract}),
            6);

        FolderMenu menu(nullptr, &favorites);
        menu.setRecordHistory(false);
        menu.setGroups(true, false, false);
        menu.setInlineCounts(0, 0, 0);
        QString opened;
        menu.setOpener([&opened](const QString& path) { opened = path; });
        Pointer pointer;
        menu.setCursorSource([&pointer] { return pointer.at; });
        QQmlEngine engine;
        engine.addImageProvider(u"fileicon"_s, new FileIconProvider);
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        std::unique_ptr<QObject> object = load(engine, menu);
        QVERIFY(object);
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        QVERIFY(window);
        menu.setWindow(window);

        const QRect area = awayFromPointer(QSize(780, 560));
        const auto open = [&](const QString& folder) {
            menu.previewMenu(folder);
            emit menu.popupRequested(QPointF(area.topLeft() + QPoint(8, 8)));
            object->setProperty("availableArea", QRectF(area));
            QMetaObject::invokeMethod(object.get(), "place");
            return window->isVisible();
        };
        const auto depth = [&] { return object->property("depth").toInt(); };
        const auto highlighted = [&] { return object->property("highlighted").toInt(); };
        const auto texts = [&](const QString& rows) {
            QStringList out;
            for (const QVariant& row : value(object.get(), rows).toList())
                out.append(row.toMap().value(u"text"_s).toString());
            return out;
        };

        // 1. In the favorites' column: 乙 goes, the menu stays, 丙 takes its row.
        QVERIFY(open(temporary.path()));
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QCOMPARE(menu.entries().first().toMap().value(u"detail"_s).toString(), u"6"_s);
        QTRY_VERIFY(rowItem(window, 0));
        pointer.click(window, on(window, 0));
        QCOMPARE(depth(), 2);
        auto* favColumn = column(object.get(), 1);
        QVERIFY(favColumn && favColumn->isVisible());
        QTRY_VERIFY(rowItem(favColumn, 4));
        QCOMPARE(texts(u"pages[0].children"_s), (QStringList {u"甲"_s, u"乙"_s, u"丙"_s, u"笔记.txt"_s, u"工作"_s}));
        pointer.rightClick(favColumn, on(favColumn, 1));
        QVERIFY(!favorites.contains(native(u"乙"_s)));
        QVERIFY(favorites.contains(native(u"甲"_s)) && favorites.contains(native(u"丙"_s)));
        QVERIFY(window->isVisible() && favColumn->isVisible());
        QCOMPARE(depth(), 2);
        QCOMPARE(texts(u"pages[0].children"_s), (QStringList {u"甲"_s, u"丙"_s, u"笔记.txt"_s, u"工作"_s}));
        QCOMPARE(menu.entries().first().toMap().value(u"detail"_s).toString(), u"5"_s);
        QCOMPARE(highlighted(), 1);

        // 2. In a group's column: its last favorite goes, and the group with it.
        QTRY_VERIFY(rowItem(favColumn, 3));
        pointer.click(favColumn, on(favColumn, 3));
        QCOMPARE(depth(), 3);
        auto* groupColumn = column(object.get(), 2);
        QVERIFY(groupColumn && groupColumn->isVisible());
        QTRY_VERIFY(rowItem(groupColumn, 1));
        QCOMPARE(texts(u"pages[1].children"_s), (QStringList {u"项目资料"_s, u"合同"_s}));
        pointer.rightClick(groupColumn, on(groupColumn, 0));
        QVERIFY(!favorites.contains(native(u"项目资料"_s)));
        QCOMPARE(depth(), 3);
        QCOMPARE(texts(u"pages[1].children"_s), (QStringList {u"合同"_s}));
        QCOMPARE(highlighted(), 0);
        QCOMPARE(texts(u"pages[0].children"_s).size(), 4);
        pointer.rightClick(groupColumn, on(groupColumn, 0));
        QVERIFY(!favorites.contains(native(u"合同"_s)));
        QVERIFY(window->isVisible());
        QCOMPARE(depth(), 2);
        QVERIFY(!groupColumn->isVisible());
        QCOMPARE(texts(u"pages[0].children"_s), (QStringList {u"甲"_s, u"丙"_s, u"笔记.txt"_s}));
        QCOMPARE(menu.entries().first().toMap().value(u"detail"_s).toString(), u"3"_s);
        QCOMPARE(highlighted(), 2);

        // 3. Rows that are no favorite's: a right click does nothing.
        const int copyRow = [&] {
            for (qsizetype i = 0; i < menu.entries().size(); ++i) {
                if (menu.entries().at(i).toMap().value(u"text"_s).toString() == FolderMenu::tr("复制路径"))
                    return static_cast<int>(i);
            }
            return -1;
        }();
        QVERIFY(copyRow >= 0);
        const qsizetype rowCount = menu.entries().size();
        QTRY_VERIFY(rowItem(window, copyRow));
        pointer.rightClick(window, on(window, copyRow));
        QVERIFY(window->isVisible());
        QCOMPARE(menu.entries().size(), rowCount);
        QCOMPARE(favorites.items().size(), qsizetype(3));

        // 4. What was not taken out still works: the actions did not move.
        const int notesAction = entry(menu, u"笔记.txt"_s);
        QVERIFY(notesAction >= 0);
        menu.trigger(notesAction);
        QCOMPARE(opened, notes);
        QVERIFY(!window->isVisible());

        // 5. The folder the menu is for: its row offers to add it, not to take it out.
        QVERIFY(open(native(u"甲"_s)));
        QVERIFY(entry(menu, FolderMenu::tr("从收藏夹移除这个文件夹")) >= 0);
        QVERIFY(entry(menu, FolderMenu::tr("收藏这个文件夹")) < 0);
        QTRY_VERIFY(rowItem(window, 0));
        pointer.click(window, on(window, 0));
        auto* again = column(object.get(), 1);
        QVERIFY(again && again->isVisible());
        QTRY_VERIFY(rowItem(again, 0));
        pointer.rightClick(again, on(again, 0));
        QVERIFY(!favorites.contains(native(u"甲"_s)));
        QVERIFY(entry(menu, FolderMenu::tr("从收藏夹移除这个文件夹")) < 0);
        const int addAction = entry(menu, FolderMenu::tr("收藏这个文件夹"));
        QVERIFY(addAction >= 0);
        menu.trigger(addAction);
        QVERIFY(favorites.contains(native(u"甲"_s)));
        QVERIFY(!window->isVisible());

        // 6. With the favorites in the menu's own column.
        menu.setInlineCounts(FolderMenu::kInlineAll, 0, 0);
        QVERIFY(open(temporary.path()));
        QTRY_VERIFY(rowItem(window, 1));
        const QString first = menu.entries().at(1).toMap().value(u"text"_s).toString();
        const qsizetype inlineCount = menu.entries().size();
        pointer.rightClick(window, on(window, 1));
        QVERIFY(window->isVisible());
        QCOMPARE(menu.entries().size(), inlineCount - 1);
        QVERIFY(menu.entries().at(1).toMap().value(u"text"_s).toString() != first);
        QCOMPARE(highlighted(), 1);
        menu.dismiss();

        QCOMPARE(warnings.count(), 0);
    }
};

QTEST_MAIN(FolderMenuTest)
#include "tst_foldermenu.moc"
