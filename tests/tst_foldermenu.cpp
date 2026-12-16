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
