#include "FileFacts.h"
#include "Phosphor.h"
#include "platform/IniStore.h"
#include "PhosphorIcons.generated.h"
#include "Settings.h"
#include "PhosphorGlyph.h"
#include "StyleHook.h"
#include "PopupReveal.h"
#include "SystemTheme.h"
#include "WindowFrame.h"
#include "platform/WindowEffects.h"
#include "platform/Foreground.h"

#include <QDir>
#include <QFile>
#include <QFontInfo>
#include <QGuiApplication>
#include <QRawFont>
#include <QOperatingSystemVersion>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSettings>
#include <QScreen>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QTest>

#include <dwmapi.h>
#include <algorithm>
#include <array>
#include <cmath>

using namespace ws;
using namespace Qt::StringLiterals;

namespace {

// The app's QML folder, with SystemTheme and Theme registered and the icon
// fonts loaded (once).
QUrl qmlFolder()
{
    static const QUrl folder = [] {
        phosphor::loadFonts();
        qmlRegisterSingletonType<SystemTheme>("WinShun", 1, 0, "SystemTheme",
            [](QQmlEngine*, QJSEngine*) -> QObject* { return new SystemTheme; });
        qmlRegisterType<PhosphorGlyph>("WinShun", 1, 0, "PhosphorGlyph");
        qmlRegisterType<StyleHook>("WinShun", 1, 0, "StyleHook");
        const QUrl url = QUrl::fromLocalFile(QStringLiteral(WINSHUN_QML_DIR) + u'/');
        qmlRegisterSingletonType(url.resolved(QUrl(u"Theme.qml"_s)), "WinShun", 1, 0, "Theme");
        qmlRegisterSingletonType(url.resolved(QUrl(u"SearchKeys.qml"_s)), "WinShun", 1, 0, "SearchKeys");
        return url;
    }();
    return folder;
}

// What a window of its own (a tip, a menu) is made of, beside qmlFolder()'s (once).
void popupTypes()
{
    static const bool registered = [] {
        qmlFolder();
        qmlRegisterType<PopupReveal>("WinShun", 1, 0, "PopupReveal");
        qmlRegisterSingletonType<FileFacts>("WinShun", 1, 0, "FileFacts",
            [](QQmlEngine*, QJSEngine*) -> QObject* { return new FileFacts; });
        return true;
    }();
    Q_UNUSED(registered)
}

// SoundClip as a component that makes no sound (AuthorAvatar's).
class SilentClip : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString source MEMBER source)
    Q_PROPERTY(bool playing READ no CONSTANT)
    Q_PROPERTY(bool available READ no CONSTANT)

public:
    QString source;
    bool no() const { return false; }
    Q_INVOKABLE void prepare() {}
    Q_INVOKABLE void play() {}
    Q_INVOKABLE void stop() {}
    Q_INVOKABLE double level() const { return 0; }
};

// What the system icon font draws of a Glyph (GlyphFont.qml, made by the
// Glyph where PhosphorGlyph.fontDrawn); empty when there is no such part, or
// the font has no such glyph.
QString fontShown(const QObject* glyph)
{
    const auto* part = glyph->property("fontPart").value<QQuickItem*>();
    return part ? part->property("shown").toString() : QString();
}

// CIE76 ΔE between two colours (sRGB, D65): ~2 is just seen side by side,
// ~10 is a step anyone sees across a room on a poor screen.
double deltaE(const QColor& a, const QColor& b)
{
    const auto lab = [](const QColor& c) {
        const auto lin = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
        const double r = lin(c.redF()), g = lin(c.greenF()), bl = lin(c.blueF());
        const double x = (0.4124 * r + 0.3576 * g + 0.1805 * bl) / 0.95047;
        const double y = 0.2126 * r + 0.7152 * g + 0.0722 * bl;
        const double z = (0.0193 * r + 0.1192 * g + 0.9505 * bl) / 1.08883;
        const auto f = [](double t) { return t > 0.008856 ? std::cbrt(t) : 7.787 * t + 16.0 / 116; };
        return std::array<double, 3> {116 * f(y) - 16, 500 * (f(x) - f(y)), 200 * (f(y) - f(z))};
    };
    const auto p = lab(a), q = lab(b);
    return std::hypot(p[0] - q[0], p[1] - q[1], p[2] - q[2]);
}

// WCAG 2.1 contrast ratio of two opaque colours.
double contrast(const QColor& a, const QColor& b)
{
    const auto luminance = [](const QColor& c) {
        const auto lin = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
        return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.0722 * lin(c.blueF());
    };
    const auto [dark, light] = std::minmax(luminance(a), luminance(b));
    return (light + 0.05) / (dark + 0.05);
}

// `top` (maybe see-through) laid on the opaque `bottom`, as the scene graph blends them.
QColor over(const QColor& top, const QColor& bottom)
{
    const double a = top.alphaF();
    const auto mix = [a](double t, double b) { return a * t + (1 - a) * b; };
    return QColor::fromRgbF(mix(top.redF(), bottom.redF()), mix(top.greenF(), bottom.greenF()), mix(top.blueF(), bottom.blueF()));
}

// The keyboard's row or tile reads at a glance (GitHub #474): this far, in
// ΔE, off the floor it lies on and off the one under the pointer, about
// Fluent's accent-tinted row. Dark asks more: the same step near black is
// the first one a dim or poor screen loses.
struct SelectionContrast {
    double offFloor;
    double offHover;
};
constexpr SelectionContrast kSelectionLight {6.5, 4.5};
constexpr SelectionContrast kSelectionDark {9.0, 6.0};

// The words on it stay readable (docs/colors.md): text and subtext as body
// text, faint as a hint.
void verifyTextOn(const QObject& look, const QColor& face)
{
    for (const auto& [name, least] : {std::pair {"text", 4.5}, {"subtext", 4.5}, {"faint", 3.0}}) {
        const double ratio = contrast(look.property(name).value<QColor>(), face);
        QVERIFY2(ratio >= least, qPrintable(u"%1 on %2: %3:1"_s.arg(QLatin1StringView(name), face.name()).arg(ratio, 0, 'f', 2)));
    }
}

} // namespace

// The file as written: Settings::save() writes it on ini::write()'s thread.
QString settled(const QString& file)
{
    ws::ini::flush(std::chrono::seconds(10));
    return file;
}

class AppearanceTest : public QObject {
    Q_OBJECT

private slots:
    // What a Hook was given before its part was made reaches the part: a
    // part's own "property var segments: []" comes to life as it completes,
    // and used to take the place of what had been written (page tabs placed
    // before their style's part lost the mark under the current one).
    void hookStateSetBeforeItsPart()
    {
        qmlFolder();
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData("import QtQuick\nimport WinShun\n"
                          "StyleHook { width: 100; height: 40; currentIndex: 1\n"
                          "    segments: [{ x: 0, width: 40 }, { x: 40, width: 40 }]\n"
                          "    part: Component { Item { property var segments: []; property int currentIndex: -1 } } }\n",
            QUrl());
        std::unique_ptr<QObject> made(component.create());
        QVERIFY2(made, qPrintable(component.errorString()));
        QQuickItem* part = made->property("item").value<QQuickItem*>();
        QVERIFY(part);
        QCOMPARE(part->property("currentIndex").toInt(), 1);
        const QVariant segments = part->property("segments");
        QCOMPARE((segments.canConvert<QJSValue>() ? segments.value<QJSValue>().toVariant() : segments).toList().size(), qsizetype(2));
    }

    void inactiveBackdrop()
    {
        if (!win::backdropSupported()) QSKIP("Native backdrop needs Windows 11 22H2");
        const auto restore = qScopeGuard([] { win::setBackdropMaterial(win::BackdropMaterial::Mica); });
        QQuickWindow window;
        QQuickWindow plain;
        window.setFlags(Qt::Window | Qt::FramelessWindowHint);
        window.setColor(Qt::transparent);
        const HWND hwnd = reinterpret_cast<HWND>(window.winId());
        const HWND other = reinterpret_cast<HWND>(plain.winId());
        const HWND foreground = ::GetForegroundWindow();
        win::setBackdropMaterial(win::BackdropMaterial::Acrylic);
        QVERIFY(!win::backdropFrameActive(hwnd, false)); // unregistered windows stay opaque
        win::styleFramelessWindow(&window, true);
        QCOMPARE(win::backdropFrameActive(hwnd, false), win::materialsEnabled());
        QVERIFY(win::backdropFrameActive(hwnd, true));
        QVERIFY(!win::backdropFrameActive(other, false));
        int material = 0;
        QCOMPARE(::DwmGetWindowAttribute(hwnd, 38, &material, sizeof material), S_OK);
        QCOMPARE(material, 3);
        win::setBackdropMaterial(win::BackdropMaterial::Mica);
        QVERIFY(!win::backdropFrameActive(hwnd, false));
        QCOMPARE(::DwmGetWindowAttribute(hwnd, 38, &material, sizeof material), S_OK);
        QCOMPARE(material, 2);
        win::setBackdropMaterial(win::BackdropMaterial::Acrylic);
        QCOMPARE(win::backdropFrameActive(hwnd, false), win::materialsEnabled());
        QCOMPARE(::GetForegroundWindow(), foreground);
        QVERIFY(!window.isActive()); // visual activation never grants input focus
        win::styleFramelessWindow(&window, false);
        QVERIFY(!win::backdropFrameActive(hwnd, false));
    }

    void disabledFields_data()
    {
        QTest::addColumn<QString>("file");
        QTest::newRow("input") << u"InputBox.qml"_s;
        QTest::newRow("toggle") << u"ToggleSwitch.qml"_s;
    }

    void disabledFields()
    {
        QFETCH(QString, file);
        QTest::failOnWarning();
        const auto restore = qScopeGuard([] { SystemTheme::setUiStyle(u"fluent"_s); });
        SystemTheme::setUiStyle(u"liquid"_s);
        QQmlEngine engine;
        {
            QQmlComponent component(&engine, qmlFolder().resolved(QUrl(file)));
            std::unique_ptr<QObject> object(component.create());
            QVERIFY2(object, qPrintable(component.errorString()));
            auto* item = qobject_cast<QQuickItem*>(object.get());
            QVERIFY(item);
            if (file.startsWith(u"Input")) object->setProperty("text", u"Saved value"_s);
            else object->setProperty("checked", true);
            QCOMPARE(item->opacity(), 1.0);
            item->setEnabled(false);
            QTRY_VERIFY_WITH_TIMEOUT(item->opacity() < 1.0, 500);
            if (file.startsWith(u"Input")) QCOMPARE(object->property("text").toString(), u"Saved value"_s);
            else QVERIFY(object->property("checked").toBool());
            item->setEnabled(true);
            QTRY_COMPARE_WITH_TIMEOUT(item->opacity(), 1.0, 500);
        }
    }

    // GitHub #368, #440: with 悬停提示 off, all non-essential tips stay down;
    // while on, each category (interface, action, path) is gated independently
    // across HoverTip and MenuPathTip, and essential tips (InfoDot's "i",
    // cut-off menu names) always show.
    void hoverTipsSwitch()
    {
        const auto restore = qScopeGuard([] {
            SystemTheme::setHoverTips(true);
            SystemTheme::setHoverTipKinds(true, true, true);
        });
        SystemTheme::setHoverTips(true);
        SystemTheme::setHoverTipKinds(true, true, true);
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(
            "import QtQuick\n"
            "import WinShun\n"
            "Window {\n"
            "    id: root\n"
            "    width: 320; height: 220; visible: true\n"
            "    property QtObject plain: plainTip\n"
            "    property QtObject action: actionTip\n"
            "    property QtObject dynamicTip: sharedTip\n"
            "    property QtObject essential: essentialTip\n"
            "    property QtObject pathTip: folderPathTip\n"
            "    property Item first: a\n"
            "    property Item second: b\n"
            "    property Item third: c\n"
            "    Rectangle { id: a; x: 20; y: 150; width: 40; height: 30 }\n"
            "    Rectangle { id: b; x: 120; y: 150; width: 40; height: 30 }\n"
            "    Rectangle { id: c; x: 220; y: 150; width: 40; height: 30 }\n"
            "    HoverTip { id: plainTip; delay: 20; linger: 20; text: \"plain\" }\n"
            "    HoverTip { id: actionTip; delay: 20; linger: 20; kind: \"action\"; text: \"action\" }\n"
            "    HoverTip { id: sharedTip; delay: 20; linger: 20; kind: \"interface\"; text: \"shared\" }\n"
            "    HoverTip { id: essentialTip; delay: 20; linger: 20; essential: true; text: \"essential\" }\n"
            "    MenuPathTip { id: folderPathTip; host: root; availableArea: Qt.rect(0, 0, 320, 220); text: \"D:\\\\Work\" }\n"
            "}\n",
            qmlFolder().resolved(QUrl(u"HoverTipsTest.qml"_s)));
        std::unique_ptr<QObject> window(component.create());
        QVERIFY2(window, qPrintable(component.errorString()));
        QObject* plain = window->property("plain").value<QObject*>();
        QObject* action = window->property("action").value<QObject*>();
        QObject* shared = window->property("dynamicTip").value<QObject*>();
        QObject* essential = window->property("essential").value<QObject*>();
        QObject* pathTip = window->property("pathTip").value<QObject*>();
        const QVariant first = window->property("first");
        const QVariant second = window->property("second");
        const QVariant third = window->property("third");
        QVERIFY(plain && action && shared && essential && pathTip);
        const auto shown = [](QObject* tip) { return tip->property("shown").toBool(); };
        const QVariant none = QVariant::fromValue<QQuickItem*>(nullptr);

        plain->setProperty("target", first); // all on: as ever
        QTRY_VERIFY_WITH_TIMEOUT(shown(plain), 1000);
        plain->setProperty("target", none);
        QTRY_VERIFY_WITH_TIMEOUT(!shown(plain), 1000);

        // #440 workflow: UI chrome off, row actions & folder menu paths on.
        SystemTheme::setHoverTipKinds(false, true, true);
        plain->setProperty("target", first);
        action->setProperty("target", second);
        pathTip->setProperty("target", third);
        QTRY_VERIFY_WITH_TIMEOUT(shown(action), 1000);
        QTRY_VERIFY_WITH_TIMEOUT(shown(pathTip), 1500);
        QVERIFY(!shown(plain));

        // Shared row tip dynamically switching kind (onKeys "interface" -> hovered "action").
        shared->setProperty("target", first);
        QTest::qWait(80);
        QVERIFY(!shown(shared));
        shared->setProperty("kind", u"action"_s);
        QTRY_VERIFY_WITH_TIMEOUT(shown(shared), 1000);
        shared->setProperty("kind", u"interface"_s);
        QVERIFY(!shown(shared)); // dismissed immediately on disallow

        // Turning off folder menu paths hides MenuPathTip unless essential (cut-off name).
        SystemTheme::setHoverTipKinds(false, true, false);
        QTRY_VERIFY_WITH_TIMEOUT(!shown(pathTip), 1000);
        pathTip->setProperty("essential", true);
        QTRY_VERIFY_WITH_TIMEOUT(shown(pathTip), 1500);
        pathTip->setProperty("essential", false);
        QTRY_VERIFY_WITH_TIMEOUT(!shown(pathTip), 1000);
        pathTip->setProperty("target", none);
        action->setProperty("target", none);
        shared->setProperty("target", none);

        // Master switch off: every non-essential category stays down, essential stays up.
        SystemTheme::setHoverTipKinds(true, true, true);
        SystemTheme::setHoverTips(false);
        plain->setProperty("target", first);
        action->setProperty("target", second);
        essential->setProperty("target", third);
        QTRY_VERIFY_WITH_TIMEOUT(shown(essential), 1000);
        QTest::qWait(120);
        QVERIFY(!shown(plain));
        QVERIFY(!shown(action));

        plain->setProperty("target", none);
        action->setProperty("target", none);
        SystemTheme::setHoverTips(true);
        plain->setProperty("target", first);
        QTRY_VERIFY_WITH_TIMEOUT(shown(plain), 1000);
        SystemTheme::setHoverTips(false); // turned off while up: gone at once
        QVERIFY(!shown(plain));
        QVERIFY(shown(essential));
    }

    // The tip of a favorite or picture tile (NameTip) says what the tile does
    // not show: one of 悬停提示's 完整路径 tips, down with that off. A name
    // shown cut, and a row's tip (offered only when cut), come all the same.
    void tileTipsFollowHoverTips()
    {
        const auto restore = qScopeGuard([] {
            SystemTheme::setHoverTips(true);
            SystemTheme::setHoverTipKinds(true, true, true);
        });
        SystemTheme::setHoverTips(true);
        SystemTheme::setHoverTipKinds(true, true, true);
        popupTypes();
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(
            "import QtQuick\n"
            "import WinShun\n"
            "Window {\n"
            "    id: root\n"
            "    x: 12000; y: 12000; width: 320; height: 220; visible: true\n" // off the screen: nothing of it is seen
            "    property alias tip: nameTip\n"
            "    property int moves: 0\n"
            "    QtObject {\n"
            "        id: stubHost\n"
            "        function screenArea(at) { return Qt.rect(0, 0, 0, 0) }\n"
            "        function prepareMenuWindow(window) {}\n"
            "    }\n"
            "    Rectangle { id: tile; x: 20; y: 20; width: 80; height: 60; Text { id: label; text: \"QQ\" } }\n"
            "    NameTip { id: nameTip; host: stubHost }\n"
            "    function facts() { return { name: \"QQ\", folder: \"E:\\\\QQNT\", path: \"E:\\\\QQNT\\\\QQ.exe\", onDisk: false, at: Qt.point(++moves, 5) } }\n"
            "    function offerTile(cut) { const f = facts(); f.essential = cut; nameTip.offer(tile, label, f) }\n"
            "    function offerRow() { nameTip.offer(tile, label, facts()) }\n"
            "}\n",
            qmlFolder().resolved(QUrl(u"NameTipTest.qml"_s)));
        std::unique_ptr<QObject> window(component.create());
        QVERIFY2(window, qPrintable(component.errorString()));
        QObject* tip = window->property("tip").value<QObject*>();
        QVERIFY(tip);
        const auto up = [tip] { return tip->property("visible").toBool(); };
        const auto offerTile = [&window](bool cut) { QMetaObject::invokeMethod(window.get(), "offerTile", Q_ARG(QVariant, cut)); };
        const auto dismiss = [tip] { QMetaObject::invokeMethod(tip, "dismiss"); };
        const int rest = SystemTheme::hoverTime() + 200; // had it been taken, it would be up by now

        offerTile(false); // all on: as ever
        QTRY_VERIFY_WITH_TIMEOUT(up(), 3000);
        SystemTheme::setHoverTips(false); // turned off while up: gone at once
        QVERIFY(!up());

        offerTile(false);
        QTest::qWait(rest);
        QVERIFY(!up());
        QVERIFY(!tip->property("source").value<QQuickItem*>());

        offerTile(true); // its name cut: the whole of it, as a row's
        QTRY_VERIFY_WITH_TIMEOUT(up(), 3000);
        dismiss();
        QMetaObject::invokeMethod(window.get(), "offerRow");
        QTRY_VERIFY_WITH_TIMEOUT(up(), 3000);
        dismiss();

        SystemTheme::setHoverTips(true); // by its kind: 完整路径
        SystemTheme::setHoverTipKinds(true, true, false);
        offerTile(false);
        QTest::qWait(rest);
        QVERIFY(!up());
        SystemTheme::setHoverTipKinds(false, false, true);
        offerTile(false);
        QTRY_VERIFY_WITH_TIMEOUT(up(), 3000);
        SystemTheme::setHoverTipKinds(true, true, false); // unticked while up
        QVERIFY(!up());
    }

    // GitHub #688: a tip with no room in a short window (the dialog bar with
    // its list closed) is a window of its own; with the window grown (the list
    // open) it is drawn inside again, and that window must not stay up, empty.
    void hoverTipWindowGoesWithItsBubble()
    {
        SystemTheme::setHoverTips(true);
        popupTypes();
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(
            "import QtQuick\n"
            "import WinShun\n"
            "Window {\n"
            "    x: 12000; y: 12000; width: 320; height: 44; visible: true\n" // off the screen
            "    property alias tip: hoverTip\n"
            "    property Item button: target\n"
            "    QtObject {\n"
            "        id: stubHost\n"
            "        function screenArea(at) { return Qt.rect(12000, 12000, 900, 700) }\n"
            "        function prepareMenuWindow(window) {}\n"
            "    }\n"
            "    Rectangle { id: target; x: 260; y: 6; width: 32; height: 32 }\n"
            "    HoverTip { id: hoverTip; host: stubHost; delay: 20; linger: 20; text: \"recent\" }\n"
            "}\n",
            qmlFolder().resolved(QUrl(u"HoverTipHostTest.qml"_s)));
        std::unique_ptr<QObject> window(component.create());
        QVERIFY2(window, qPrintable(component.errorString()));
        QObject* tip = window->property("tip").value<QObject*>();
        QVERIFY(tip);
        tip->setProperty("target", window->property("button"));
        QTRY_VERIFY_WITH_TIMEOUT(tip->property("shown").toBool(), 2000);
        QVERIFY(tip->property("detached").toBool());
        auto* popup = tip->findChild<QQuickWindow*>(u"hoverTipWindow"_s);
        QVERIFY(popup);
        QTRY_VERIFY(popup->isVisible());
        window->setProperty("height", 300);
        QTRY_VERIFY_WITH_TIMEOUT(!tip->property("detached").toBool() && tip->property("shown").toBool(), 2000);
        QVERIFY(!popup->isVisible());
        window->setProperty("height", 44);
        QTRY_VERIFY_WITH_TIMEOUT(tip->property("detached").toBool() && popup->isVisible(), 2000);
    }

    // The 拾穗计划 page's avatar sways for as long as the page is open. It drew
    // the whole settings window at the display's rate, 240 times a second on a
    // laptop, in front or not (GitHub #690's diagnostics): now at the sky's
    // rate, and not at all while its window is not the one in front.
    void swayingAvatarIsCheap()
    {
        popupTypes();
        static const int stub = qmlRegisterType<SilentClip>("WinShun", 1, 0, "SoundClip");
        static const int clock = qmlRegisterSingletonType(
            qmlFolder().resolved(QUrl(u"AuthorClock.qml"_s)), "WinShun", 1, 0, "AuthorClock");
        Q_UNUSED(stub)
        Q_UNUSED(clock)
        if (!SystemTheme().animations())
            QSKIP("Windows' animation effects are off: the avatar stays still");
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(
            "import QtQuick\n"
            "import WinShun\n"
            "Window {\n"
            "    x: 12000; y: 12000; width: 120; height: 120; visible: true\n" // off the screen
            "    property alias avatar: author\n"
            "    AuthorAvatar { id: author }\n"
            "}\n",
            qmlFolder().resolved(QUrl(u"AuthorAvatarTest.qml"_s)));
        std::unique_ptr<QObject> window(component.create());
        QVERIFY2(window, qPrintable(component.errorString()));
        QObject* avatar = window->property("avatar").value<QObject*>();
        QVERIFY(avatar);
        avatar->setProperty("awake", true); // as if its window were the one in front
        QTRY_VERIFY_WITH_TIMEOUT(avatar->property("swayAmount").toDouble() == 1, 3000);

        QSignalSpy moved(avatar, SIGNAL(swayPhaseChanged()));
        QTest::qWait(1000);
        QVERIFY2(moved.count() >= 15 && moved.count() <= 40, qPrintable(u"%1 a second"_s.arg(moved.count())));

        QVERIFY(avatar->setProperty("awake", false)); // another window came in front
        QTRY_VERIFY_WITH_TIMEOUT(avatar->property("swayAmount").toDouble() == 0, 2000);
        moved.clear();
        QTest::qWait(300);
        QCOMPARE(moved.count(), 0);
    }

    // A chord shown beside a menu's entry does what the entry does while the
    // menu is up, for the menu's row (website feedback d2e51511: Ctrl+C there
    // only closed the menu). Ctrl going down for it leaves the menu up; a
    // letter typed closes it for the box, as ever.
    void menuChordsPickTheirEntries()
    {
        popupTypes();
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(
            "import QtQuick\n"
            "import WinShun\n"
            "Window {\n"
            "    id: root\n"
            "    x: 12000; y: 12000; width: 200; height: 100; visible: true\n" // off the screen: nothing of it is seen
            "    property alias menu: contextMenu\n"
            "    property var picked: []\n"
            "    QtObject {\n"
            "        id: stubHost\n"
            "        function screenArea(at) { return Qt.rect(0, 0, 0, 0) }\n"
            "        function prepareMenuWindow(window) {}\n"
            "    }\n"
            "    ContextMenu {\n"
            "        id: contextMenu\n"
            "        host: stubHost\n"
            "        onTriggered: (row, action) => root.picked = root.picked.concat([row * 100 + action])\n"
            "    }\n"
            "    function open() {\n"
            "        contextMenu.popup(7, \"row\", [\n"
            "            { action: 1, text: \"打开\", shortcut: \"Enter\" },\n"
            "            { action: 2, text: \"打开所在位置\", shortcut: \"Ctrl+Enter\" },\n"
            "            { separator: true },\n"
            "            { action: 3, text: \"复制\", shortcut: \"Ctrl+C\" },\n"
            "            { action: 4, text: \"复制完整路径\", shortcut: \"Ctrl+Shift+C\" },\n"
            "            { action: 5, text: \"重命名\", shortcut: \"F2\" },\n"
            "            { action: 7, text: \"识别文字\", shortcut: \"R\" },\n"
            "            { action: 6, text: \"移到回收站\", shortcut: \"Delete\", enabled: false },\n"
            "            { action: 8, text: \"更多选项\", shortcut: \"Shift+右键\" }\n"
            "        ], Qt.point(12000, 12000), false, false)\n"
            "    }\n"
            "    function press(key: int, modifiers: int): bool { return contextMenu.handleKey({ key: key, modifiers: modifiers }) }\n"
            "    function matches(text: string, key: int, modifiers: int): bool { return SearchKeys.chordMatches(text, key, modifiers) }\n"
            "}\n",
            qmlFolder().resolved(QUrl(u"MenuChordTest.qml"_s)));
        std::unique_ptr<QObject> window(component.create());
        QVERIFY2(window, qPrintable(component.errorString()));
        QObject* menu = window->property("menu").value<QObject*>();
        QVERIFY(menu);
        const auto up = [menu] { return menu->property("visible").toBool(); };
        const auto open = [&] {
            window->setProperty("picked", QVariantList {});
            QMetaObject::invokeMethod(window.get(), "open");
            return QTest::qWaitFor(up, 3000);
        };
        const auto press = [&window](int key, Qt::KeyboardModifiers modifiers = {}) {
            bool taken = false;
            QMetaObject::invokeMethod(window.get(), "press", Q_RETURN_ARG(bool, taken), Q_ARG(int, key), Q_ARG(int, int(modifiers)));
            return taken;
        };
        const auto picked = [&window] { return window->property("picked").toList(); };
        const Qt::KeyboardModifiers ctrlShift = Qt::ControlModifier | Qt::ShiftModifier;

        QVERIFY(open());
        QVERIFY(!press(Qt::Key_Control, Qt::ControlModifier)); // the first half of a chord
        QVERIFY(up());
        QVERIFY(press(Qt::Key_C, Qt::ControlModifier));
        QCOMPARE(picked(), QVariantList {703}); // the menu's row, the entry's action
        QVERIFY(!up());

        QVERIFY(open());
        QVERIFY(!press(Qt::Key_Shift, ctrlShift));
        QVERIFY(press(Qt::Key_C, ctrlShift));
        QCOMPARE(picked(), QVariantList {704});

        QVERIFY(open());
        QVERIFY(press(Qt::Key_Down)); // an entry highlighted: Ctrl+Enter is still its own entry's
        QVERIFY(press(Qt::Key_Enter, Qt::ControlModifier | Qt::KeypadModifier));
        QCOMPARE(picked(), QVariantList {702});

        QVERIFY(open());
        QVERIFY(press(Qt::Key_F2));
        QCOMPARE(picked(), QVariantList {705});

        QVERIFY(open());
        QVERIFY(press(Qt::Key_R)); // a letter an entry is marked with (a plugin's action) is that entry, not typed
        QCOMPARE(picked(), QVariantList {707});

        QVERIFY(open());
        QVERIFY(press(Qt::Key_Return)); // the menu's own key: none highlighted, it only closes
        QVERIFY(picked().isEmpty());
        QVERIFY(!up());

        QVERIFY(open());
        QVERIFY(!press(Qt::Key_Delete)); // an entry that cannot be picked has no key
        QVERIFY(picked().isEmpty());
        QVERIFY(!up());

        QVERIFY(open());
        QVERIFY(!press(Qt::Key_A)); // typed: the box's
        QVERIFY(picked().isEmpty());
        QVERIFY(!up());

        const auto matches = [&window](const QString& text, int key, Qt::KeyboardModifiers modifiers = {}) {
            bool same = false;
            QMetaObject::invokeMethod(window.get(), "matches", Q_RETURN_ARG(bool, same), Q_ARG(QString, text), Q_ARG(int, key),
                Q_ARG(int, int(modifiers)));
            return same;
        };
        QVERIFY(matches(u"Ctrl+↑"_s, Qt::Key_Up, Qt::ControlModifier));
        QVERIFY(matches(u"Ctrl++"_s, Qt::Key_Plus, Qt::ControlModifier));
        QVERIFY(matches(u"Ctrl+Shift+1"_s, Qt::Key_Exclam, ctrlShift)); // as Windows hands the key over
        QVERIFY(matches(u"Space"_s, Qt::Key_Space));
        QVERIFY(matches(u"F12"_s, Qt::Key_F12));
        QVERIFY(matches(u"alt+p"_s, Qt::Key_P, Qt::AltModifier));
        QVERIFY(matches(u"E"_s, Qt::Key_E)); // a plugin's action marked with a letter alone (编辑 E, 识别文字 R)
        QVERIFY(!matches(u"E"_s, Qt::Key_E, Qt::ControlModifier));
        QVERIFY(!matches(u"Ctrl+C"_s, Qt::Key_C, Qt::ControlModifier | Qt::AltModifier));
        QVERIFY(!matches(u"Ctrl+C"_s, Qt::Key_C));
        QVERIFY(!matches(u"Shift+右键"_s, Qt::Key_Shift, Qt::ShiftModifier)); // names no key
        QVERIFY(!matches(u"右键"_s, Qt::Key_A));
        QVERIFY(!matches(QString(), Qt::Key_A));
    }

    void glassAppearance()
    {
        QTest::failOnWarning();
        QTemporaryDir profile;
        Settings::useProfile(profile.path());
        Settings original = Settings::defaults();
        QCOMPARE(original.glassTransparency, 50);
        QCOMPARE(original.glassClarity, 50);
        original.glassTransparency = 81;
        original.glassClarity = 23;
        QVERIFY(original.saveChecked());
        Settings restored;
        restored.load();
        QCOMPARE(restored.glassTransparency, 81);
        QCOMPARE(restored.glassClarity, 23);
        QSettings ini(settled(Settings::filePath()), QSettings::IniFormat);
        ini.setValue(u"Appearance/GlassTransparency"_s, -30);
        ini.setValue(u"Appearance/GlassClarity"_s, 150);
        ini.sync();
        restored.load();
        QCOMPARE(restored.glassTransparency, 0);
        QCOMPARE(restored.glassClarity, 100);
        const auto cleanup = qScopeGuard([] {
            SystemTheme::setGlassAppearance(50, 50);
            SystemTheme::setBackdropAvailable(false);
        });
        SystemTheme::setBackdropAvailable(true);
        SystemTheme::setBackdropOn(true);
        QQmlEngine engine;
        QQmlComponent source(&engine, qmlFolder().resolved(QUrl(u"themes/liquid/Look.qml"_s)));
        std::unique_ptr<QObject> look(source.create());
        QVERIFY2(look, qPrintable(source.errorString()));
        const QColor ink = look->property("text").value<QColor>();
        SystemTheme::setGlassAppearance(0, 50);
        QCOMPARE(look->property("windowTint").value<QColor>().alphaF(), 1.0);
        SystemTheme::setGlassAppearance(50, 50);
        const auto defaultTint = look->property("windowTint").value<QColor>();
        QVERIFY(defaultTint.alphaF() > 0 && defaultTint.alphaF() < 1);
        const auto defaultCard = look->property("cardFill").value<QColor>();
        SystemTheme::setGlassAppearance(100, 50);
        QCOMPARE(look->property("windowTint").value<QColor>().alphaF(), 0.0);
        QCOMPARE(look->property("cardFill").value<QColor>(), defaultCard);
        if (win::materialsEnabled()) {
            SystemTheme::setGlassAppearance(100, 0);
            const auto softCard = look->property("cardFill").value<QColor>();
            SystemTheme::setGlassAppearance(100, 100);
            QVERIFY(softCard.alphaF() < defaultCard.alphaF());
            QCOMPARE(look->property("cardFill").value<QColor>().alphaF(), 1.0);
        }
        QCOMPARE(look->property("text").value<QColor>(), ink);
        SystemTheme::setBackdropOn(false);
        SystemTheme::setGlassAppearance(0, 0);
        const auto solid = look->property("cardFill").value<QColor>();
        SystemTheme::setGlassAppearance(100, 100);
        QCOMPARE(look->property("cardFill").value<QColor>(), solid);
        QCOMPARE(solid.alphaF(), 1.0);
        // The search row, the status bar and a view beside the rows are the
        // window's own glass at every setting, never a slab of their own
        // (卡片清晰度 up used to turn the two bars solid white).
        QVERIFY(look->property("paneClear").toBool());
        for (const bool backdrop : {true, false}) {
            SystemTheme::setBackdropOn(backdrop);
            for (const int level : {0, 50, 100}) {
                SystemTheme::setGlassAppearance(level, level);
                QCOMPARE(look->property("layer").value<QColor>().alphaF(), 0.0);
            }
        }
    }

    void styleRoundTrip()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        Settings::useProfile(profile.path());
        for (const QString& style : {u"fluent"_s, u"brand"_s, u"tactile"_s, u"liquid"_s}) {
            Settings settings = Settings::defaults();
            settings.uiStyle = style;
            QVERIFY(settings.saveChecked());
            Settings restored;
            restored.load();
            QCOMPARE(restored.uiStyle, style);
        }
        for (const QString& value : {u" LIQUID "_s, u"invalid"_s}) {
            QSettings ini(settled(Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Appearance/UiStyle"_s, value);
            ini.sync();
            Settings restored;
            restored.load();
            QCOMPARE(restored.uiStyle, value == u" LIQUID " ? u"liquid"_s : u"fluent"_s);
        }
    }

    void liveBackdropSwitch()
    {
        if (!win::backdropSupported())
            QSKIP("Native materials require Windows 11 22H2 or later");
        const auto restore = qScopeGuard([] { SystemTheme::setUiStyle(u"fluent"_s); });
        QWindow translucent, opaque;
        translucent.setFlags(Qt::Tool | Qt::FramelessWindowHint);
        opaque.setFlags(translucent.flags());
        SystemTheme::setUiStyle(u"fluent"_s);
        win::styleFramelessWindow(&translucent, true);
        win::styleFramelessWindow(&opaque, false);
        const auto material = [](QWindow& window) {
            int value = -1;
            ::DwmGetWindowAttribute(reinterpret_cast<HWND>(window.winId()), 38, &value, sizeof value);
            return value;
        };
        for (const QString& style : {u"liquid"_s, u"brand"_s, u"liquid"_s, u"tactile"_s, u"fluent"_s}) {
            SystemTheme::setUiStyle(style);
            QCOMPARE(SystemTheme::uiStyle(), style);
            const int expected = style == u"liquid" ? 3 : 2;
            QCOMPARE(material(translucent), expected);
            QCOMPARE(material(opaque), 1);
            QWindow createdAfter;
            createdAfter.setFlags(translucent.flags());
            win::styleFramelessWindow(&createdAfter, true);
            QCOMPARE(material(createdAfter), expected);
        }
        // Reconfiguring an existing window as opaque must remove its opt-in.
        win::styleFramelessWindow(&translucent, false);
        SystemTheme::setUiStyle(u"liquid"_s);
        QCOMPARE(material(translucent), 1);
    }

    void liquidParts_data()
    {
        QTest::addColumn<bool>("dark");
        QTest::addColumn<bool>("round");
        QTest::addColumn<bool>("backdrop");
        for (const bool dark : {false, true})
            for (const bool round : {false, true})
                for (const bool backdrop : {false, true})
                    QTest::addRow("%s-%s-%s", dark ? "dark" : "light", round ? "round" : "square", backdrop ? "native" : "solid")
                        << dark << round << backdrop;
    }

    void liquidParts()
    {
        QFETCH(bool, dark);
        QFETCH(bool, round);
        QFETCH(bool, backdrop);
        QTest::failOnWarning();
        const auto restore = qScopeGuard([] {
            SystemTheme::setUiStyle(u"fluent"_s);
            SystemTheme::setRoundedCorners(true);
            SystemTheme::setBackdropAvailable(false);
        });
        QGuiApplication::styleHints()->setColorScheme(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
        SystemTheme::setRoundedCorners(round);
        SystemTheme::setBackdropAvailable(backdrop);
        SystemTheme::setBackdropOn(true);
        QQmlEngine engine;
        QQmlComponent source(&engine, qmlFolder().resolved(QUrl(u"themes/liquid/Look.qml"_s)));
        std::unique_ptr<QObject> look(source.create());
        QVERIFY2(look, qPrintable(source.errorString()));
        QCOMPARE(look->property("name").toString(), u"liquid"_s);
        QCOMPARE(look->property("backdrop").toBool(), backdrop && win::materialsEnabled());
        for (const char* hook : {"windowFrame", "searchField", "inputField", "keySurface", "segmented", "chipSurface",
                 "rowHighlight", "menuFrame", "toggle", "keyHint", "separator", "scrollBar", "card"}) {
            auto* component = look->property(hook).value<QQmlComponent*>();
            QVERIFY2(component, hook);
            std::unique_ptr<QObject> part(component->create(component->creationContext()));
            QVERIFY2(part, qPrintable(component->errorString()));
            const auto checkRadii = [&](auto&& self, QObject* object) -> void {
                if (!round && object->property("radius").isValid())
                    QCOMPARE(object->property("radius").toReal(), 0.0);
                for (QObject* child : object->children()) self(self, child);
            };
            checkRadii(checkRadii, part.get());
            // Exercise live state changes, not just the default object.
            for (const char* state : {"focused", "hovered", "pressed", "checked", "current", "error"})
                if (part->metaObject()->indexOfProperty(state) >= 0)
                    QVERIFY(part->setProperty(state, true));
            checkRadii(checkRadii, part.get());
        }
    }

    // The row the keyboard is on reads at a glance in every 界面风格, light
    // and dark, on the list's own colour and on Mica (a plain one and a
    // wallpaper-tinted one, as GitHub #474's): its face stands off the list
    // and off the row under the pointer by CIELAB ΔE, measured on the
    // pixels the style's own part draws. Fluent's accent tint sets the bar.
    void rowStates_data()
    {
        QTest::addColumn<QString>("style");
        QTest::addColumn<bool>("dark");
        QTest::addColumn<QColor>("mica"); // invalid: no Mica, the list's own colour
        for (const QString style : {u"fluent"_s, u"brand"_s, u"tactile"_s, u"liquid"_s}) {
            for (const bool dark : {false, true}) {
                const char* name = dark ? "dark" : "light";
                QTest::addRow("%s-%s-solid", qPrintable(style), name) << style << dark << QColor();
                if (style == u"tactile")
                    continue; // never see-through
                QTest::addRow("%s-%s-mica", qPrintable(style), name) << style << dark << QColor(dark ? "#202020" : "#F3F3F3");
                QTest::addRow("%s-%s-tinted", qPrintable(style), name) << style << dark << QColor(dark ? "#1D2332" : "#E9EEF6");
            }
        }
    }

    void rowStates()
    {
        QFETCH(QString, style);
        QFETCH(bool, dark);
        QFETCH(QColor, mica);
        const auto restore = qScopeGuard([] {
            QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Light);
            SystemTheme::setBackdropAvailable(false);
        });
        QGuiApplication::styleHints()->setColorScheme(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
        SystemTheme::setBackdropAvailable(mica.isValid());
        SystemTheme::setBackdropOn(true);
        if (mica.isValid() && !win::materialsEnabled())
            QSKIP("no Mica on this Windows");
        QQmlEngine engine;
        QQmlComponent source(&engine, qmlFolder().resolved(QUrl(u"themes/%1/Look.qml"_s.arg(style))));
        std::unique_ptr<QObject> look(source.create());
        QVERIFY2(look, qPrintable(source.errorString()));
        auto* component = look->property("rowHighlight").value<QQmlComponent*>();
        QVERIFY(component);

        // Three result rows as the launcher has them: the keyboard's, the pointer's, one at rest.
        const QSize rowSize(320, 52);
        QQuickWindow window;
        window.setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
        window.resize(rowSize.width() + 40, 3 * rowSize.height() + 40);
        const QColor base = mica.isValid() ? mica : look->property("background").value<QColor>();
        window.setColor(base);
        std::vector<std::unique_ptr<QObject>> parts;
        // On the style's tray where it lays one under the rows (tactile's groove).
        if (auto* tray = look->property("tray").value<QQmlComponent*>()) {
            std::unique_ptr<QObject> part(tray->create(tray->creationContext()));
            QVERIFY2(part, qPrintable(tray->errorString()));
            auto* item = qobject_cast<QQuickItem*>(part.get());
            QVERIFY(item);
            item->setParentItem(window.contentItem());
            item->setSize(QSizeF(window.width(), window.height()));
            parts.push_back(std::move(part));
        }
        for (int i = 0; i < 3; ++i) {
            std::unique_ptr<QObject> part(component->create(component->creationContext()));
            QVERIFY2(part, qPrintable(component->errorString()));
            auto* item = qobject_cast<QQuickItem*>(part.get());
            QVERIFY(item);
            item->setParentItem(window.contentItem());
            item->setPosition(QPointF(20, 20 + i * rowSize.height()));
            item->setSize(rowSize);
            item->setProperty("role", u"list"_s);
            item->setProperty("dpr", window.devicePixelRatio());
            item->setProperty("current", i == 0); // as the launcher's: current and selected
            item->setProperty("selected", i == 0);
            item->setProperty("hovered", i == 1);
            parts.push_back(std::move(part));
        }
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QTest::qWait(400); // past the parts' fades
        const QImage pixels = window.grabWindow();
        QVERIFY(!pixels.isNull());
        const qreal dpr = qreal(pixels.width()) / window.width(); // the software grab's own ratio can say 1
        // Clear of the bar at the rows' left: a face's middle, and its top
        // device pixel (the edge, where the style draws one).
        const int x = qRound((20 + rowSize.width() * 0.7) * dpr);
        const auto face = [&](int row) { return pixels.pixelColor(x, qRound((20 + (row + 0.5) * rowSize.height()) * dpr)); };
        const auto edge = [&](int row) { return pixels.pixelColor(x, qRound((20 + row * rowSize.height()) * dpr)); };
        // Its mark: the face, or a white face's 1 px edge (brand, light: a
        // raised card on a near-white list, GitHub #267), whichever stands off more.
        const double offList = std::max(deltaE(face(0), face(2)), deltaE(edge(0), edge(2)));
        const double offHover = std::max(deltaE(face(0), face(1)), deltaE(edge(0), edge(1)));
        qInfo("%s: selected %s (edge %s), hovered %s, list %s: dE %.1f off the list, %.1f off the hovered row", QTest::currentDataTag(),
            qPrintable(face(0).name()), qPrintable(edge(0).name()), qPrintable(face(1).name()), qPrintable(face(2).name()), offList, offHover);
        const SelectionContrast least = dark ? kSelectionDark : kSelectionLight;
        QVERIFY2(offList >= least.offFloor, qPrintable(u"the selected row is %1 off the list"_s.arg(offList, 0, 'f', 1)));
        QVERIFY2(offHover >= least.offHover, qPrintable(u"the selected row is %1 off the hovered row"_s.arg(offHover, 0, 'f', 1)));
        verifyTextOn(*look, face(0));
    }

    // The same for what Theme.selection marks against Theme.hover: the
    // keyboard's tile (results, apps, favourites) and the chosen chips and cards.
    void selectionTokens_data() { rowStates_data(); }

    void selectionTokens()
    {
        QFETCH(QString, style);
        QFETCH(bool, dark);
        QFETCH(QColor, mica);
        const auto restore = qScopeGuard([] {
            QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Light);
            SystemTheme::setBackdropAvailable(false);
        });
        QGuiApplication::styleHints()->setColorScheme(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
        SystemTheme::setBackdropAvailable(mica.isValid());
        SystemTheme::setBackdropOn(true);
        if (mica.isValid() && !win::materialsEnabled())
            QSKIP("no Mica on this Windows");
        QQmlEngine engine;
        QQmlComponent source(&engine, qmlFolder().resolved(QUrl(u"themes/%1/Look.qml"_s.arg(style))));
        std::unique_ptr<QObject> look(source.create());
        QVERIFY2(look, qPrintable(source.errorString()));
        const QColor floor = mica.isValid() ? mica : look->property("background").value<QColor>();
        const QColor selected = over(look->property("selection").value<QColor>(), floor);
        const QColor hovered = over(look->property("hover").value<QColor>(), floor);
        const double offFloor = deltaE(selected, floor), offHover = deltaE(selected, hovered);
        qInfo("%s: selection %s, hover %s, floor %s: dE %.1f off the floor, %.1f off hover", QTest::currentDataTag(),
            qPrintable(selected.name()), qPrintable(hovered.name()), qPrintable(floor.name()), offFloor, offHover);
        const SelectionContrast least = dark ? kSelectionDark : kSelectionLight;
        QVERIFY2(offFloor >= least.offFloor, qPrintable(u"selection is %1 off the floor"_s.arg(offFloor, 0, 'f', 1)));
        QVERIFY2(offHover >= least.offHover, qPrintable(u"selection is %1 off hover"_s.arg(offHover, 0, 'f', 1)));
        verifyTextOn(*look, selected);
    }

    void liveComposedOutline_data()
    {
        QTest::addColumn<int>("kind");
        QTest::addColumn<bool>("dark");
        QTest::addColumn<bool>("backdrop");
        for (const bool dark : {false, true}) {
            for (int kind = 0; kind < 3; ++kind) {
                const QByteArray name = QByteArray(dark ? "dark-" : "light-") + QByteArray::number(kind);
                QTest::newRow(name.constData()) << kind << dark << false;
            }
        }
        QTest::newRow("light-backdrop") << 0 << false << true;
        QTest::newRow("dark-backdrop") << 0 << true << true;
    }

    void liveComposedOutline()
    {
        QFETCH(int, kind);
        QFETCH(bool, dark);
        QFETCH(bool, backdrop);
        const QString output = qEnvironmentVariable("WINSHUN_APPEARANCE_LIVE");
        if (output.isEmpty())
            QSKIP("Opt in to desktop-composed window checks with WINSHUN_APPEARANCE_LIVE=<output folder>");
        if (backdrop && !win::backdropSupported())
            QSKIP("Mica requires Windows 11 22H2 or later");
        QVERIFY(QDir().mkpath(output));
        QGuiApplication::styleHints()->setColorScheme(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
        SystemTheme::setRoundedCorners(false);
        QQmlEngine engine;
        QQmlComponent edge(&engine, qmlFolder().resolved(QUrl(u"WindowEdge.qml"_s)));
        // Keep a known, owned background behind the complete window rectangle:
        // grabWindow() on the client alone cannot see a missing DWM outline.
        QQuickWindow background;
        background.setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus);
        background.setColor(QColor("#CC3399"));
        background.setGeometry(100, 100, 420, 280);
        background.show();
        QVERIFY(QTest::qWaitForWindowExposed(&background));
        QQuickWindow window;
        window.setFlags(background.flags());
        window.setTransientParent(&background);
        window.setColor(backdrop ? QColor(Qt::transparent) : QColor(dark ? "#202020" : "#F9F9F9"));
        if (backdrop) {
            auto format = window.requestedFormat();
            format.setAlphaBufferSize(8);
            window.setFormat(format);
        }
        window.setGeometry(160, 160, 240, 120);
        std::unique_ptr<QObject> object(edge.create());
        QVERIFY2(object, qPrintable(edge.errorString()));
        auto* item = qobject_cast<QQuickItem*>(object.get());
        QVERIFY(item);
        item->setParentItem(window.contentItem());
        // Menu, resizable clipboard/launcher, and settings with its own title bar.
        WindowFrame frame(kind == 2);
        if (kind != 0) {
            frame.setWindow(&window);
            frame.setResizable(true);
        }
        win::styleFramelessWindow(&window, backdrop);
        win::setDarkFrame(&window, dark);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        qInfo() << "Desktop composition DPR:" << window.devicePixelRatio();
        int step = 0;
        for (const bool round : {false, true, false}) {
            if (kind == 1 && step == 2)
                frame.setResizable(false); // Leaving a resizable panel must retain its shadow.
            SystemTheme::setRoundedCorners(round);
            const bool native = QOperatingSystemVersion::current() >= QOperatingSystemVersion::Windows11;
            QTRY_COMPARE(item->isVisible(), !native);
            QTest::qWait(120);
            ::DwmFlush();
            const QImage pixels = window.screen()->grabWindow(0, window.x() - 8, window.y() - 8,
                window.width() + 16, window.height() + 16).toImage();
            QVERIFY(!pixels.isNull());
            const QString name = u"%1-%2-%3-%4.png"_s.arg(dark ? u"dark"_s : u"light"_s)
                .arg(backdrop ? u"backdrop"_s : QString::number(kind))
                .arg(round ? u"round"_s : u"square"_s).arg(step++);
            QVERIFY(pixels.save(QDir(output).filePath(name)));
            const qreal desktopScale = pixels.devicePixelRatio();
            const QPoint shadowPoint(qRound(6 * desktopScale), pixels.height() / 2);
            QVERIFY2(pixels.pixelColor(shadowPoint) != background.color(), "Native shadow missing outside the window");
            RECT client {};
            QVERIFY(::GetClientRect(reinterpret_cast<HWND>(window.winId()), &client));
            QCOMPARE(client.right, qRound(window.width() * window.devicePixelRatio()));
            QCOMPARE(client.bottom, qRound(window.height() * window.devicePixelRatio()));
            if (kind == 0 || (kind == 1 && step == 3)) {
                QVERIFY(!(::GetWindowLongPtrW(reinterpret_cast<HWND>(window.winId()), GWL_STYLE) & WS_THICKFRAME));
                RECT bounds {};
                QVERIFY(::GetWindowRect(reinterpret_cast<HWND>(window.winId()), &bounds));
                QCOMPARE(::SendMessageW(reinterpret_cast<HWND>(window.winId()), WM_NCHITTEST, 0,
                    MAKELPARAM(bounds.left + 1, (bounds.top + bounds.bottom) / 2)), LRESULT(HTCLIENT));
            }
            if (!round) {
                const qreal scale = pixels.devicePixelRatio();
                const int left = qRound(8 * scale), top = qRound(8 * scale);
                const int right = left + qRound(window.width() * scale) - 1;
                const int bottom = top + qRound(window.height() * scale) - 1;
                const int middleX = (left + right) / 2, middleY = (top + bottom) / 2;
                const QList<QPoint> sides {QPoint(middleX, top), QPoint(middleX, bottom),
                    QPoint(left, middleY), QPoint(right, middleY)};
                if (native) {
                    for (const QPoint& point : sides)
                        QVERIFY(pixels.pixelColor(point) != window.color());
                    // Prove these pixels belong to DWM, rather than a matching
                    // client stroke. BORDER_COLOR is set-only; do not read it.
                    constexpr COLORREF probeColor = RGB(17, 181, 91);
                    const HWND hwnd = reinterpret_cast<HWND>(window.winId());
                    QVERIFY(SUCCEEDED(::DwmSetWindowAttribute(hwnd, 34, &probeColor, sizeof probeColor)));
                    QTest::qWait(120);
                    ::DwmFlush();
                    const QImage nativePixels = window.screen()->grabWindow(0, window.x() - 8, window.y() - 8,
                        window.width() + 16, window.height() + 16).toImage();
                    QVERIFY(nativePixels.save(QDir(output).filePath(u"native-"_s + name)));
                    constexpr COLORREF defaultColor = 0xFFFFFFFF;
                    QVERIFY(SUCCEEDED(::DwmSetWindowAttribute(hwnd, 34, &defaultColor, sizeof defaultColor)));
                    for (const QPoint& point : sides)
                        QCOMPARE(nativePixels.pixelColor(point), QColor(17, 181, 91));
                } else {
                    const QColor outline(dark ? "#6A6A6A" : "#B4B4B4");
                    for (const QPoint& point : sides)
                        QCOMPARE(pixels.pixelColor(point), outline);
                }
                if (!backdrop)
                    QCOMPARE(pixels.pixelColor(left + int(std::ceil(scale)) + 1, middleY), window.color());
            }
        }
    }

    // Start with words typed: the first Esc clears them, the search stays in
    // front; pressed again after its time, and not for ever.
    void flyoutEscPressedAgain()
    {
        using foreground::FlyoutStep;
        using foreground::flyoutStep;
        QCOMPARE(flyoutStep(false, 0, 1), FlyoutStep::Done); // closed by the first
        QCOMPARE(flyoutStep(true, 0, 1), FlyoutStep::Wait);
        QCOMPARE(flyoutStep(true, foreground::kFlyoutEscWaitMs - 1, 1), FlyoutStep::Wait);
        QCOMPARE(flyoutStep(true, foreground::kFlyoutEscWaitMs, 1), FlyoutStep::PressAgain);
        QCOMPARE(flyoutStep(true, 10, 2), FlyoutStep::Wait);
        QCOMPARE(flyoutStep(false, 200, 2), FlyoutStep::Done); // the second closed it
        QCOMPARE(flyoutStep(true, foreground::kFlyoutEscWaitMs, foreground::kFlyoutEscPresses), FlyoutStep::Done);
    }

    // Task View and its kind are told by their band; the taskbar, which the
    // Start menu takes into its own band, and Explorer's cloaked helpers are
    // none (the launcher waited 1.6 s on the taskbar after the Start menu).
    void shellViewIsNotTheTaskbar()
    {
        using foreground::ShellWindowFacts;
        using foreground::isShellView;
        QVERIFY(isShellView(ShellWindowFacts {.explorer = true, .visible = true, .band = 5})); // Task View
        QVERIFY(!isShellView(ShellWindowFacts {.explorer = true, .visible = true, .taskbar = true, .band = 6}));
        QVERIFY(!isShellView(ShellWindowFacts {.explorer = true, .visible = true, .cloaked = true, .band = 3}));
        QVERIFY(!isShellView(ShellWindowFacts {.explorer = true, .visible = true, .band = foreground::kDesktopBand}));
        QVERIFY(!isShellView(ShellWindowFacts {.explorer = true, .visible = true, .band = 0})); // not known
        QVERIFY(!isShellView(ShellWindowFacts {.explorer = true, .visible = false, .band = 16})); // ForegroundStaging
        QVERIFY(!isShellView(ShellWindowFacts {.explorer = false, .visible = true, .band = 6})); // a flyout's host
    }

    void shellHosts()
    {
        for (const auto name : {u"SearchHost.exe", u"StartMenuExperienceHost.exe", u"SearchApp.exe", u"searchui.EXE"}) {
            QVERIFY(foreground::isSearchHost(QStringView(name)));
            QVERIFY(foreground::isShellFlyout(QStringView(name)));
        }
        for (const auto name : {u"ShellHost.exe", u"ShellExperienceHost.exe"}) {
            QVERIFY(!foreground::isSearchHost(QStringView(name)));
            QVERIFY(foreground::isShellFlyout(QStringView(name)));
        }
        for (const auto name : {u"", u"explorer.exe", u"notepad.exe", u"SearchApp.exe.bak"}) {
            QVERIFY(!foreground::isSearchHost(QStringView(name)));
            QVERIFY(!foreground::isShellFlyout(QStringView(name)));
        }
    }

    // GitHub #121: a game its anti-cheat guards cannot be opened, even for
    // its name; the lists and the full-screen checks still know it. Here a
    // process made with no one let in (an empty DACL).
    void programOfGuardedProcess()
    {
        ACL acl {};
        QVERIFY(::InitializeAcl(&acl, sizeof acl, ACL_REVISION));
        SECURITY_DESCRIPTOR descriptor {};
        QVERIFY(::InitializeSecurityDescriptor(&descriptor, SECURITY_DESCRIPTOR_REVISION));
        QVERIFY(::SetSecurityDescriptorDacl(&descriptor, TRUE, &acl, FALSE));
        SECURITY_ATTRIBUTES guarded {sizeof guarded, &descriptor, FALSE};
        wchar_t system[MAX_PATH] {};
        QVERIFY(::GetSystemDirectoryW(system, MAX_PATH) > 0);
        const std::wstring ping = std::wstring(system) + L"\\PING.EXE";
        std::wstring command = L"\"" + ping + L"\" -n 30 127.0.0.1";
        STARTUPINFOW startup {sizeof startup};
        PROCESS_INFORMATION info {};
        QVERIFY(::CreateProcessW(ping.c_str(), command.data(), &guarded, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr,
            &startup, &info));
        const auto end = qScopeGuard([&] {
            ::TerminateProcess(info.hProcess, 0);
            ::WaitForSingleObject(info.hProcess, 5000);
            ::CloseHandle(info.hThread);
            ::CloseHandle(info.hProcess);
        });
        if (const HANDLE opened = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, info.dwProcessId)) {
            ::CloseHandle(opened);
            QSKIP("This account opens any process (the debug privilege on)");
        }
        QCOMPARE(foreground::programOfProcess(info.dwProcessId).toLower(), u"ping.exe"_s);
        QCOMPARE(foreground::programOfProcess(::GetCurrentProcessId()).toLower(), u"tst_appearance.exe"_s);
        QVERIFY(foreground::programOfProcess(0).isEmpty());
    }

    void settingsRoundTrip()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        Settings::useProfile(profile.path());
        const QString expected = QOperatingSystemVersion::current() >= QOperatingSystemVersion::Windows11
            ? u"round"_s : u"square"_s;
        QCOMPARE(Settings::defaults().corners, expected);
        Settings settings;
        settings.load();
        QCOMPARE(settings.corners, expected);
        for (const QString& value : {u"square"_s, u"round"_s}) {
            settings.corners = value;
            settings.save();
            Settings loaded;
            loaded.load();
            QCOMPARE(loaded.corners, value);
        }
        for (const QString& value : {u"invalid"_s, u""_s, u" SQUARE "_s}) {
            QSettings ini(settled(Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Appearance/Corners"_s, value);
            ini.sync();
            settings.load();
            QCOMPARE(settings.corners, value == u" SQUARE " ? u"square"_s : expected);
        }
        // 搜索框阴影 (GitHub #412): standard by default, unknown values back to it.
        QCOMPARE(settings.searchShadow, u"standard"_s);
        for (const QString& value : {u"light"_s, u"none"_s, u"standard"_s}) {
            settings.searchShadow = value;
            settings.save();
            Settings loaded;
            loaded.load();
            QCOMPARE(loaded.searchShadow, value);
        }
        for (const QString& value : {u"dark"_s, u""_s, u" NONE "_s}) {
            QSettings ini(settled(Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Appearance/SearchShadow"_s, value);
            ini.sync();
            settings.load();
            QCOMPARE(settings.searchShadow, value == u" NONE " ? u"none"_s : u"standard"_s);
        }
    }

    void liveWindows()
    {
        if (QOperatingSystemVersion::current() < QOperatingSystemVersion::Windows11)
            QSKIP("DWM corner attributes require Windows 11");
        QWindow normal;
        normal.setFlags(Qt::Tool | Qt::FramelessWindowHint);
        win::styleFramelessWindow(&normal);
        const HWND page = ::CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP,
            0, 0, 80, 60, nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        QVERIFY(page);
        win::setWindowCorners(page, true);
        const auto preference = [](HWND hwnd) {
            int value = -1;
            return SUCCEEDED(::DwmGetWindowAttribute(hwnd, 33, &value, sizeof value)) ? value : -1;
        };
        for (bool round : {false, true, false, true}) {
            SystemTheme::setRoundedCorners(round);
            QCOMPARE(preference(reinterpret_cast<HWND>(normal.winId())), round ? 2 : 1);
            QCOMPARE(preference(page), round ? 3 : 1);
            QWindow createdAfter;
            createdAfter.setFlags(Qt::Tool | Qt::FramelessWindowHint);
            win::styleFramelessWindow(&createdAfter);
            QCOMPARE(preference(reinterpret_cast<HWND>(createdAfter.winId())), round ? 2 : 1);
        }
        ::DestroyWindow(page);

        // 搜索框阴影 (GitHub #412): the caption gives the full shadow; none is
        // square whatever the 圆角 setting, and stays so through a restyle
        // (applyTheme) and a change of that setting.
        const auto hwnd = reinterpret_cast<HWND>(normal.winId());
        const auto caption = [hwnd] { return (::GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CAPTION) == WS_CAPTION; };
        SystemTheme::setRoundedCorners(true);
        win::setWindowShadow(&normal, win::WindowShadow::Light);
        QVERIFY(!caption());
        QCOMPARE(preference(hwnd), 2);
        QVERIFY(win::nativeBorder(win::WindowShadow::Light));
        win::setWindowShadow(&normal, win::WindowShadow::None);
        QVERIFY(!caption());
        QCOMPARE(preference(hwnd), 1);
        QVERIFY(!win::nativeBorder(win::WindowShadow::None));
        win::styleFramelessWindow(&normal); // sets the caption again: kept off
        QVERIFY(!caption());
        QCOMPARE(preference(hwnd), 1);
        SystemTheme::setRoundedCorners(false);
        SystemTheme::setRoundedCorners(true);
        QCOMPARE(preference(hwnd), 1);
        QVERIFY(win::nativeBorder(win::WindowShadow::Standard));
        SystemTheme::setRoundedCorners(false);
        QVERIFY(!win::nativeBorder(win::WindowShadow::Light)); // a square popup: no edge from DWM
        SystemTheme::setRoundedCorners(true);
        win::setWindowShadow(&normal, win::WindowShadow::Standard);
        QVERIFY(caption());
        QCOMPARE(preference(hwnd), 2);
    }

    void liveTokensAndSquarePixels()
    {
        QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Light);
        const QUrl folder = qmlFolder();
        QQmlEngine engine;
        QQmlComponent probe(&engine);
        probe.setData(R"(
            import QtQuick
            import WinShun 1.0
            QtObject {
                readonly property real radius: Theme.controlRadius
                readonly property real pill: Theme.pillRadius(26)
                readonly property color edge: Theme.windowEdge
                readonly property int header: Theme.headerHeight
                readonly property int row: Theme.rowHeight
                readonly property int body: Theme.uiBody
                readonly property int fontDisplay: Theme.fontDisplay
                readonly property int fontTitle: Theme.fontTitle
                readonly property int fontBody: Theme.fontBody
                readonly property int fontCaption: Theme.fontCaption
            }
        )", folder);
        std::unique_ptr<QObject> values(probe.create());
        QVERIFY2(values, qPrintable(probe.errorString()));
        QSignalSpy changed(values.get(), SIGNAL(radiusChanged()));
        for (bool round : {true, false, true, false}) {
            SystemTheme::setRoundedCorners(round);
            QCOMPARE(values->property("radius").toDouble(), round ? 4.0 : 0.0);
            QCOMPARE(values->property("pill").toDouble(), round ? 13.0 : 0.0);
        }
        QVERIFY(changed.count() >= 3);
        QSignalSpy resized(values.get(), SIGNAL(rowChanged()));
        // 密集 (one line per result, GitHub #352), 紧凑, 标准, 宽松, 标准 again.
        const QStringList sizes {u"dense"_s, u"compact"_s, u"standard"_s, u"roomy"_s, u"standard"_s};
        const int headers[] {44, 56, 64, 72, 64};
        const int rows[] {32, 52, 60, 68, 60};
        const int bodies[] {14, 14, 16, 18, 16};
        const int displays[] {24, 24, 28, 32, 28};
        const int titles[] {16, 16, 18, 20, 18};
        const int captions[] {12, 12, 14, 16, 14};
        for (int i = 0; i < sizes.size(); ++i) {
            SystemTheme::setUiSize(sizes[i]);
            QCOMPARE(values->property("header").toInt(), headers[i]);
            QCOMPARE(values->property("row").toInt(), rows[i]);
            QCOMPARE(values->property("body").toInt(), bodies[i]);
            QCOMPARE(values->property("fontDisplay").toInt(), displays[i]);
            QCOMPARE(values->property("fontTitle").toInt(), titles[i]);
            QCOMPARE(values->property("fontBody").toInt(), bodies[i]);
            QCOMPARE(values->property("fontCaption").toInt(), captions[i]);
        }
        QCOMPARE(resized.count(), 5);

        QQuickWindow window;
        window.setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
        window.resize(160, 90);
        window.setColor(QColor("#F9F9F9"));
        QQmlComponent edge(&engine, folder.resolved(QUrl(u"WindowEdge.qml"_s)));
        std::unique_ptr<QObject> object(edge.create());
        QVERIFY2(object, qPrintable(edge.errorString()));
        auto* item = qobject_cast<QQuickItem*>(object.get());
        QVERIFY(item);
        item->setParentItem(window.contentItem());
        win::styleFramelessWindow(&window);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const QImage pixels = window.grabWindow();
        QVERIFY(!pixels.isNull());
        const bool native = QOperatingSystemVersion::current() >= QOperatingSystemVersion::Windows11;
        QCOMPARE(item->isVisible(), !native);
        const QColor border = native ? window.color() : values->property("edge").value<QColor>();
        // Exclude the final partially covered clear pixel at fractional DPR.
        const int right = native ? int(std::floor(window.width() * window.devicePixelRatio())) - 1 : pixels.width() - 1;
        const int bottom = native ? int(std::floor(window.height() * window.devicePixelRatio())) - 1 : pixels.height() - 1;
        for (const QPoint& p : {QPoint(0, 0), QPoint(right, 0),
                 QPoint(0, bottom), QPoint(right, bottom),
                 QPoint(1, 0), QPoint(0, 1)})
            QCOMPARE(pixels.pixelColor(p), border);
        QCOMPARE(item->property("antialiasing").toBool(), false);
    }

    // An icon the font lacks is told (an older Windows 10's Segoe MDL2
    // Assets has not every icon, and the text took a Chinese character from
    // another font there); one it has is not, nor anything in a font that is
    // not installed (drawn as it ever was).
    void iconFontGlyphs()
    {
        const QString view(QChar(0xE890));
        QVERIFY(SystemTheme::fontHas(u"Segoe MDL2 Assets"_s, view));
        QVERIFY(!SystemTheme::fontHas(u"Arial"_s, view));
        QVERIFY(!SystemTheme::fontHas(u"Arial"_s, u"A"_s + view));
        QVERIFY(SystemTheme::fontHas(u"Arial"_s, u"A"_s));
        QVERIFY(SystemTheme::fontHas(u"No Such Font 7f3a"_s, view));
        SystemTheme theme;
        QVERIFY(theme.hasGlyph(QString(QChar(0xED1A)))); // Hide: in this Windows' icon font
        QVERIFY(theme.hasGlyph(view));
        QVERIFY(theme.hasGlyph(QString()));

        // Glyph.qml, a code point Phosphor has no icon for: one the icon font
        // has as it is; one it lacks (U+E000 is in neither icon font) not at
        // all, in the room of one.
        QQmlEngine engine;
        QQmlComponent glyph(&engine, qmlFolder().resolved(QUrl(u"Glyph.qml"_s)));
        const QString minimize(QChar(0xE921)); // ChromeMinimize
        QVERIFY(!phosphor::forSegoe(minimize));
        std::unique_ptr<QObject> shown(glyph.createWithInitialProperties({{u"glyph"_s, minimize}}));
        QVERIFY2(shown, qPrintable(glyph.errorString()));
        QVERIFY(shown->property("fontDrawn").toBool()); // the system font's part, made for this icon
        QCOMPARE(fontShown(shown.get()), minimize);
        std::unique_ptr<QObject> lacking(glyph.createWithInitialProperties({{u"glyph"_s, QString(QChar(0xE000))}, {u"size"_s, 20}}));
        QVERIFY2(lacking, qPrintable(glyph.errorString()));
        QVERIFY(lacking->property("fontDrawn").toBool());
        QCOMPARE(fontShown(lacking.get()), QString());
        QCOMPARE(lacking->property("implicitWidth").toReal(), 20.0);
        QCOMPARE(lacking->property("implicitHeight").toReal(), 20.0);
    }

    // Every mapped icon is in the bundled font it is drawn with (read from
    // the resources, not by name: an installed "Phosphor" would hide a
    // missing one), and Glyph.qml draws it from there, in its box.
    void phosphorIcons()
    {
        const QUrl folder = qmlFolder(); // loads the fonts
        const auto fontFile = [](const QString& name) {
            QFile file(u":/fonts/"_s + name);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        const QRawFont regular(fontFile(u"Phosphor.ttf"_s), 16);
        const QRawFont fill(fontFile(u"Phosphor-Fill.ttf"_s), 16);
        QVERIFY(regular.isValid() && fill.isValid());
        const QList<QChar> codes = phosphor::segoeCodes();
        QVERIFY(codes.size() >= 80);
        for (const QChar code : codes) {
            const std::optional<phosphor::Icon> icon = phosphor::forSegoe(QString(code));
            QVERIFY2(icon, qPrintable(u"U+%1"_s.arg(uint(code.unicode()), 4, 16)));
            const QRawFont& font = icon->family == fill.familyName() ? fill : regular;
            QCOMPARE(icon->family, font.familyName());
            QVERIFY2(font.supportsCharacter(icon->text.front()), qPrintable(u"U+%1"_s.arg(uint(code.unicode()), 4, 16)));
        }
        QCOMPARE(phosphor::forSegoe(QString(QChar(0xE841)))->family, fill.familyName()); // PinnedFill
        QCOMPARE(phosphor::forSegoe(QString(QChar(0xE718)))->family, regular.familyName()); // Pin
        // SearchBar's filter keys (#279): the shown state is the filled funnel,
        // the idle one the outline. Both are Segoe code points that resolve
        // only through the alias table, so an upstream rebase must keep them.
        const auto filterShown = phosphor::forSegoe(QString(QChar(0xE16E)));
        const auto filterIdle = phosphor::forSegoe(QString(QChar(0xE71C)));
        QVERIFY(filterShown && filterIdle);
        QCOMPARE(filterShown->family, fill.familyName());
        QCOMPARE(filterIdle->family, regular.familyName());
        QCOMPARE(filterShown->text, filterIdle->text);
        QVERIFY(!phosphor::forSegoe(QString(2, QChar(0xE718))));
        QVERIFY(!phosphor::forSegoe(QString()));

        // View: Phosphor's eye, in a box of its size, the overlay left out;
        // the font's line box is its em square (the drawn size, no line gap).
        QQmlEngine engine;
        QQmlComponent glyph(&engine, folder.resolved(QUrl(u"Glyph.qml"_s)));
        const QString view(QChar(0xE890));
        std::unique_ptr<QObject> eye(glyph.createWithInitialProperties({{u"glyph"_s, view}, {u"size"_s, 20}, {u"overlay"_s, QString(QChar(0xE718))}}));
        QVERIFY2(eye, qPrintable(glyph.errorString()));
        QCOMPARE(eye->property("implicitWidth").toReal(), 20.0);
        QCOMPARE(eye->property("implicitHeight").toReal(), 20.0);
        // The icon is the item itself, an outline (not text: see PhosphorGlyph.h),
        // with nothing made beside it: no Text, no Loader, no part for the system font.
        const auto* eyeItem = qobject_cast<const PhosphorGlyph*>(eye.get());
        QVERIFY2(eyeItem, eye->metaObject()->className());
        QCOMPARE(eyeItem->text(), phosphor::forSegoe(view)->text);
        QCOMPARE(eyeItem->family(), regular.familyName());
        QCOMPARE(eyeItem->em(), 20.0); // the container is the em, whatever the font DPI
        QVERIFY(!eyeItem->fontDrawn());
        QVERIFY(eyeItem->childItems().isEmpty());
        QVERIFY(eye->findChildren<QObject*>().isEmpty());
        // A caption button keeps Windows' own close glyph.
        const QString close(QChar(0xE8BB));
        std::unique_ptr<QObject> caption(glyph.createWithInitialProperties({{u"glyph"_s, close}, {u"caption"_s, true}}));
        QVERIFY2(caption, qPrintable(glyph.errorString()));
        QVERIFY(qobject_cast<const PhosphorGlyph*>(caption.get())->text().isEmpty());
        QCOMPARE(fontShown(caption.get()), close);

        // Both families are what Qt picks by those names, and drawn: the
        // pinned pin (Fill) has much more ink than the outlined one.
        for (const QRawFont* font : {&regular, &fill})
            QCOMPARE(QFontInfo(QFont(font->familyName())).family(), font->familyName());
        QQmlComponent pins(&engine);
        pins.setData(R"(
            import QtQuick
            Row {
                Glyph { glyph: String.fromCharCode(0xE841); size: 32; color: "black" } // PinnedFill
                Glyph { glyph: String.fromCharCode(0xE718); size: 32; color: "black" } // Pin
            }
        )", folder);
        std::unique_ptr<QObject> row(pins.create());
        QVERIFY2(row, qPrintable(pins.errorString()));
        QQuickWindow window;
        window.setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
        window.resize(64, 32);
        window.setColor(Qt::white);
        qobject_cast<QQuickItem*>(row.get())->setParentItem(window.contentItem());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const QImage pixels = window.grabWindow();
        QVERIFY(!pixels.isNull());
        const auto ink = [&](int from, int to) {
            int dark = 0;
            for (int y = 0; y < pixels.height(); ++y)
                for (int x = from; x < to; ++x)
                    dark += qGray(pixels.pixel(x, y)) < 128;
            return dark;
        };
        const int half = pixels.width() / 2;
        const int pinned = ink(0, half);
        const int outline = ink(half, pixels.width());
        QVERIFY2(outline > 0 && pinned > outline * 3 / 2, qPrintable(u"pinned %1, outline %2"_s.arg(pinned).arg(outline)));
    }

    // The generated name table is the whole bundled icon set: every name
    // resolves in both weights, and a name nobody has never reaches the
    // system icon font (Glyph.qml keeps the room but draws nothing).
    void phosphorNames()
    {
        const QUrl folder = qmlFolder(); // loads the fonts
        const auto fontFile = [](const QString& name) {
            QFile file(u":/fonts/"_s + name);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        const QRawFont regular(fontFile(u"Phosphor.ttf"_s), 16);
        const QRawFont fill(fontFile(u"Phosphor-Fill.ttf"_s), 16);
        QVERIFY(regular.isValid() && fill.isValid());

        qsizetype named = 0;
        for (const phosphor::generated::Entry& entry : phosphor::generated::kNames) {
            const QString name = QString::fromLatin1(entry.name.data(), qsizetype(entry.name.size()));
            const std::optional<phosphor::Icon> icon = phosphor::forName(name);
            QVERIFY2(icon, qPrintable(name));
            QCOMPARE(icon->text, QString(QChar(entry.code)));
            QCOMPARE(icon->family, regular.familyName());
            QVERIFY2(regular.supportsCharacter(icon->text.front()), qPrintable(name));
            QVERIFY2(fill.supportsCharacter(icon->text.front()), qPrintable(name));
            const std::optional<phosphor::Icon> filled = phosphor::forName(name, phosphor::Weight::Fill);
            QVERIFY2(filled, qPrintable(name));
            QCOMPARE(filled->family, fill.familyName());
            QCOMPARE(filled->text, icon->text);
            ++named;
        }
        QCOMPARE(named, qsizetype(phosphor::generated::kNames.size()));
        QVERIFY(phosphor::generated::kIconCount == 1512);
        QVERIFY(!phosphor::forName(u"no-such-icon"_s));
        QVERIFY(!phosphor::forName(QString()));

        const std::optional<phosphor::Icon> heart = phosphor::forName(u"heart"_s);
        QVERIFY(heart);
        const std::optional<phosphor::Icon> bySpec = phosphor::resolve(u"ph:heart"_s);
        QVERIFY(bySpec);
        QCOMPARE(bySpec->text, heart->text);
        const std::optional<phosphor::Icon> filledSpec = phosphor::resolve(u"ph-fill:heart"_s);
        QVERIFY(filledSpec);
        QCOMPARE(filledSpec->family, fill.familyName());
        QVERIFY(!phosphor::resolve(u"ph:no-such-icon"_s));
        QVERIFY(!phosphor::resolve(u"ph:"_s));
        QVERIFY(!phosphor::resolve(u"heart"_s)); // a bare name is not a spec
        const QString pin(QChar(0xE718));
        QCOMPARE(phosphor::resolve(pin)->text, phosphor::forSegoe(pin)->text);

        QQmlEngine engine;
        QQmlComponent glyph(&engine, folder.resolved(QUrl(u"Glyph.qml"_s)));
        std::unique_ptr<QObject> byName(glyph.createWithInitialProperties({{u"iconName"_s, u"heart"_s}, {u"size"_s, 20}}));
        QVERIFY2(byName, qPrintable(glyph.errorString()));
        QCOMPARE(qobject_cast<const PhosphorGlyph*>(byName.get())->text(), heart->text);
        std::unique_ptr<QObject> unknown(glyph.createWithInitialProperties({{u"iconName"_s, u"no-such-icon"_s}, {u"size"_s, 20}}));
        QVERIFY2(unknown, qPrintable(glyph.errorString()));
        QCOMPARE(qobject_cast<const PhosphorGlyph*>(unknown.get())->text(), QString());
        QVERIFY(!unknown->property("fontDrawn").toBool()); // nor the system font's
        QVERIFY(!unknown->property("fontPart").value<QQuickItem*>());
        QCOMPARE(unknown->property("implicitWidth").toReal(), 20.0);
    }

    // A symmetric icon is drawn symmetric in pixels at this scale (the
    // ctest runs 1, 1.25, 1.5 and 2; the em, 18 px, is 22.5 device pixels at
    // 1.25): the cancel x and the plus mirror onto themselves about their
    // diagonal, and their middle is as far right as it is down, within half
    // a device pixel of the box's; those and the save button's chevron
    // mirror left to right about a pixel centre or edge. Native text put the
    // x a fraction of a pixel lower than across and its axis between pixels
    // ("warped" at 150 %).
    void phosphorAxesAlike()
    {
        const QUrl folder = qmlFolder();
        QQmlEngine engine;
        QQmlComponent scene(&engine);
        scene.setData(R"(
            import QtQuick
            Rectangle {
                width: 120; height: 40; color: "white"
                Glyph { x: 8; y: 8; glyph: String.fromCharCode(0xE711); size: 16; color: "black" } // Cancel: x
                Glyph { x: 48; y: 8; glyph: String.fromCharCode(0xE710); size: 16; color: "black" } // Add: plus
                Glyph { x: 88; y: 8; glyph: String.fromCharCode(0xE70D); size: 16; color: "black" } // ChevronDown
            }
        )", folder);
        std::unique_ptr<QObject> root(scene.create());
        QVERIFY2(root, qPrintable(scene.errorString()));
        QQuickWindow window;
        window.setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
        window.resize(120, 40);
        window.setColor(Qt::white);
        qobject_cast<QQuickItem*>(root.get())->setParentItem(window.contentItem());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const QImage pixels = window.grabWindow();
        QVERIFY(!pixels.isNull());
        const qreal dpr = window.effectiveDevicePixelRatio();
        for (const int left : {8, 48, 88}) {
            const int from = qRound(left * dpr) - 4, top = qRound(8 * dpr) - 4, side = qRound(16 * dpr) + 8;
            const auto at = [&](int x, int y) {
                return x < 0 || x >= side ? 0.0 : 1 - qGray(pixels.pixel(from + x, top + y)) / 255.0;
            };
            double ink = 0, across = 0, down = 0, unlike = 0;
            for (int y = 0; y < side; ++y) {
                for (int x = 0; x < side; ++x) {
                    const double a = at(x, y);
                    ink += a;
                    across += a * (x + 0.5);
                    down += a * (y + 0.5);
                    unlike += std::abs(a - at(y, x));
                }
            }
            QVERIFY(ink > 0);
            // Left to right about the ink's own middle: on a pixel centre or edge.
            const int axis = qRound(2 * across / ink); // twice the middle
            double sideways = 0;
            for (int y = 0; y < side; ++y)
                for (int x = 0; x < side; ++x)
                    sideways += std::abs(at(x, y) - at(axis - 1 - x, y));
            const double middleX = across / ink - side / 2.0, middleY = down / ink - side / 2.0;
            const QString what = u"at %1: diagonal %2, sideways %3, middle %4, %5"_s.arg(left).arg(unlike / ink)
                                     .arg(sideways / ink).arg(middleX).arg(middleY);
            QVERIFY2(sideways / ink < 0.05, qPrintable(what));
            if (left == 88)
                continue; // the chevron: no diagonal, its ink not in the em's middle
            QVERIFY2(unlike / ink < 0.05, qPrintable(what));
            QVERIFY2(std::abs(middleX - middleY) < 0.05, qPrintable(what));
            QVERIFY2(std::abs(middleX) <= 0.55, qPrintable(what));
        }
    }

    // SearchKeys.uiZoomAction, UiSizeToast rendering, and Qt Quick Shortcut
    // delivery for Ctrl++ / Ctrl+= / Ctrl+- / Ctrl+0 (main and numpad keys).
    void uiZoomKeysAndToast()
    {
        QTest::failOnWarning();
        const auto restore = qScopeGuard([] { SystemTheme::setUiSize(u"standard"_s); });
        const QUrl folder = qmlFolder();
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(
            "import QtQuick\n"
            "import WinShun\n"
            "Window {\n"
            "    id: root\n"
            "    width: 360; height: 180; visible: true\n"
            "    property var deltas: []\n"
            "    property Item toastItem: toast\n"
            "    function checkZoom(key: int, mods: int): int { return SearchKeys.uiZoomAction(key, mods) }\n"
            "    Shortcut { sequences: SearchKeys.zoomInSequences; autoRepeat: false; onActivated: root.deltas = root.deltas.concat([1]) }\n"
            "    Shortcut { sequences: SearchKeys.zoomOutSequences; autoRepeat: false; onActivated: root.deltas = root.deltas.concat([-1]) }\n"
            "    Shortcut { sequences: SearchKeys.zoomResetSequences; autoRepeat: false; onActivated: root.deltas = root.deltas.concat([0]) }\n"
            "    UiSizeToast { id: toast; anchors.centerIn: parent; dpr: Screen.devicePixelRatio }\n"
            "}\n",
            folder.resolved(QUrl(u"UiZoomTest.qml"_s)));
        std::unique_ptr<QObject> object(component.create());
        QVERIFY2(object, qPrintable(component.errorString()));
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));

        const auto action = [&](int key, Qt::KeyboardModifiers mods) {
            int result = -99;
            QMetaObject::invokeMethod(window, "checkZoom", Q_RETURN_ARG(int, result),
                Q_ARG(int, key), Q_ARG(int, int(mods)));
            return result;
        };
        // Zoom in: Ctrl+=, Ctrl++, Ctrl+Shift+=, Ctrl+Numpad+
        QCOMPARE(action(Qt::Key_Equal, Qt::ControlModifier), 1);
        QCOMPARE(action(Qt::Key_Plus, Qt::ControlModifier), 1);
        QCOMPARE(action(Qt::Key_Plus, Qt::ControlModifier | Qt::ShiftModifier), 1);
        QCOMPARE(action(Qt::Key_Equal, Qt::ControlModifier | Qt::ShiftModifier), 1);
        QCOMPARE(action(Qt::Key_Plus, Qt::ControlModifier | Qt::KeypadModifier), 1);
        // Zoom out: Ctrl+-, Ctrl+Numpad-
        QCOMPARE(action(Qt::Key_Minus, Qt::ControlModifier), -1);
        QCOMPARE(action(Qt::Key_Minus, Qt::ControlModifier | Qt::KeypadModifier), -1);
        // Reset: Ctrl+0, Ctrl+Numpad0
        QCOMPARE(action(Qt::Key_0, Qt::ControlModifier), 2);
        QCOMPARE(action(Qt::Key_0, Qt::ControlModifier | Qt::KeypadModifier), 2);
        // Rejected chords: plain, Alt, AltGr, Win, shifted minus/zero, digits 1..9
        QCOMPARE(action(Qt::Key_Plus, Qt::NoModifier), 0);
        QCOMPARE(action(Qt::Key_Equal, Qt::AltModifier), 0);
        QCOMPARE(action(Qt::Key_Equal, Qt::ControlModifier | Qt::AltModifier), 0);
        QCOMPARE(action(Qt::Key_Plus, Qt::ControlModifier | Qt::MetaModifier), 0);
        QCOMPARE(action(Qt::Key_Minus, Qt::ControlModifier | Qt::ShiftModifier), 0);
        QCOMPARE(action(Qt::Key_0, Qt::ControlModifier | Qt::ShiftModifier), 0);
        QCOMPARE(action(Qt::Key_1, Qt::ControlModifier), 0);

        // UiSizeToast presentation and dismissal.
        auto* toast = window->property("toastItem").value<QQuickItem*>();
        QVERIFY(toast);
        QVERIFY(!toast->isVisible());
        QMetaObject::invokeMethod(toast, "present", Q_ARG(QString, u"界面大小：宽松"_s), Q_ARG(int, 3), Q_ARG(int, 4));
        QCOMPARE(toast->property("shown").toBool(), true);
        QCOMPARE(toast->property("message").toString(), u"界面大小：宽松"_s);
        QCOMPARE(toast->property("level").toInt(), 3);
        QVERIFY(toast->implicitWidth() > 40);
        QVERIFY(toast->implicitHeight() >= 32);
        QMetaObject::invokeMethod(toast, "dismiss");
        QCOMPARE(toast->property("shown").toBool(), false);

        // Live Shortcut delivery via QTest::keyClick.
        const auto click = [&](Qt::Key key, Qt::KeyboardModifiers mods, int expected) {
            window->setProperty("deltas", QVariantList {});
            QTest::keyClick(window, key, mods);
            QCOMPARE(window->property("deltas").toList(), QVariantList {expected});
        };
        click(Qt::Key_Equal, Qt::ControlModifier, 1);
        click(Qt::Key_Plus, Qt::ControlModifier, 1);
        click(Qt::Key_Plus, Qt::ControlModifier | Qt::ShiftModifier, 1);
        click(Qt::Key_Equal, Qt::ControlModifier | Qt::ShiftModifier, 1);
        click(Qt::Key_Plus, Qt::ControlModifier | Qt::KeypadModifier, 1);
        click(Qt::Key_Minus, Qt::ControlModifier, -1);
        click(Qt::Key_Minus, Qt::ControlModifier | Qt::KeypadModifier, -1);
        click(Qt::Key_0, Qt::ControlModifier, 0);
        click(Qt::Key_0, Qt::ControlModifier | Qt::KeypadModifier, 0);
    }

    // A window handed over before it has a native handle (the preview's,
    // made by its factory): the handle made then is its first, not a new one
    // to hook again with a warning. One really made anew is still followed.
    void windowFrameTakesAWindowNotYetMade_data()
    {
        QTest::addColumn<bool>("madeAnew");
        QTest::newRow("first handle") << false;
        QTest::newRow("handle made anew") << true;
    }
    void windowFrameTakesAWindowNotYetMade()
    {
        QFETCH(bool, madeAnew);
        QWindow window;
        window.setFlags(Qt::Window | Qt::FramelessWindowHint);
        window.setGeometry(140, 140, 320, 200);
        QVERIFY(!window.handle());
        WindowFrame frame(true);
        const auto styled = [&] {
            const auto hwnd = reinterpret_cast<HWND>(window.winId());
            return (::GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_THICKFRAME) != 0; // ownFrame's WS_OVERLAPPEDWINDOW
        };
        if (!madeAnew)
            QTest::failOnWarning(QRegularExpression(u"new native handle"_s));
        frame.setWindow(&window);
        QVERIFY(window.handle());
        QVERIFY(styled());
        if (madeAnew) {
            window.destroy();
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u"new native handle"_s));
            window.create();
            QVERIFY(styled());
        }
    }

    // WindowFrame + WS_EX_LAYERED (both panel-style setResizable and ownFrame
    // WS_OVERLAPPEDWINDOW) must suppress GDI WM_NCPAINT so the legacy Aero
    // Basic frame never bleeds through transparent Mica/Acrylic surfaces.
    void windowFrameSuppressesLayeredNcPaint()
    {
        for (const bool ownFrame : {false, true}) {
            QWindow window;
            window.setFlags(ownFrame ? (Qt::Window | Qt::FramelessWindowHint)
                                     : (Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint));
            window.setGeometry(140, 140, 480, 320);
            window.create();
            const HWND hwnd = reinterpret_cast<HWND>(window.winId());
            ::SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ::GetWindowLongPtrW(hwnd, GWL_EXSTYLE) | WS_EX_LAYERED);
            ::SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
            WindowFrame frame(ownFrame);
            frame.setWindow(&window);
            win::styleFramelessWindow(&window, true);
            if (!ownFrame)
                win::setWindowShadow(&window, win::WindowShadow::Light);
            window.show();
            QVERIFY(QTest::qWaitForWindowExposed(&window));

            if (!ownFrame) {
                win::setWindowShadow(&window, win::WindowShadow::Standard);
                frame.setResizable(true);
                window.resize(640, 400);
            }
            ::SendMessageW(hwnd, WM_NCPAINT, 1, 0);
            ::SendMessageW(hwnd, WM_NCACTIVATE, TRUE, 0);
            ::SendMessageW(hwnd, WM_NCACTIVATE, FALSE, 0);
            ::SendMessageW(hwnd, WM_NCACTIVATE, TRUE, 0);
            QTest::qWait(30);
            ::DwmFlush();

            RECT rc {};
            QVERIFY(::GetWindowRect(hwnd, &rc));
            const int w = rc.right - rc.left;
            const int h = rc.bottom - rc.top;
            const HDC screen = ::GetDC(nullptr);
            const HDC mem = ::CreateCompatibleDC(screen);
            BITMAPINFO bi {};
            bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
            void* bits = nullptr;
            const HBITMAP bmp = ::CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
            const HGDIOBJ old = ::SelectObject(mem, bmp);
            const BOOL ok = ::PrintWindow(hwnd, mem, PW_RENDERFULLCONTENT);
            QImage shot;
            if (ok && bits)
                shot = QImage(static_cast<const uchar*>(bits), w, h, w * 4, QImage::Format_ARGB32).copy();
            ::SelectObject(mem, old);
            ::DeleteObject(bmp);
            ::DeleteDC(mem);
            ::ReleaseDC(nullptr, screen);
            QVERIFY(!shot.isNull());
            const auto diff = [](QRgb a, QRgb b) {
                return std::max({std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)), std::abs(qBlue(a) - qBlue(b))});
            };
            QVERIFY2(diff(shot.pixel(w / 2, 10), shot.pixel(w / 2, 60)) <= 20, ownFrame ? "ownFrame top NC bleed" : "panel top NC bleed");
            QVERIFY2(diff(shot.pixel(4, h / 2), shot.pixel(28, h / 2)) <= 20, ownFrame ? "ownFrame left NC bleed" : "panel left NC bleed");
            QVERIFY2(diff(shot.pixel(w - 5, h / 2), shot.pixel(w - 29, h / 2)) <= 20, ownFrame ? "ownFrame right NC bleed" : "panel right NC bleed");
            window.hide();
        }
    }

    // Every filled/active chipSurface and keySurface must itself enforce readable
    // foreground & iconColor contrast (WCAG >= 4.5:1 on solid fills) in every
    // theme style and in both light and dark modes, even when a host supplies a
    // plain neutral fallback (look.text).
    void surfaceForegroundContrast_data()
    {
        QTest::addColumn<QString>("style");
        QTest::addColumn<bool>("dark");
        for (const QString style : {u"fluent"_s, u"brand"_s, u"tactile"_s, u"liquid"_s}) {
            for (const bool dark : {false, true})
                QTest::addRow("%s-%s", qPrintable(style), dark ? "dark" : "light") << style << dark;
        }
    }

    void surfaceForegroundContrast()
    {
        QFETCH(QString, style);
        QFETCH(bool, dark);
        const auto restore = qScopeGuard([] {
            QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Light);
            SystemTheme::setUiStyle(u"fluent"_s);
            SystemTheme::setBackdropAvailable(false);
        });
        QGuiApplication::styleHints()->setColorScheme(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
        SystemTheme::setUiStyle(style);
        SystemTheme::setBackdropAvailable(false);

        QQmlEngine engine;
        QQmlComponent source(&engine, qmlFolder().resolved(QUrl(u"themes/%1/Look.qml"_s.arg(style))));
        std::unique_ptr<QObject> look(source.create());
        QVERIFY2(look, qPrintable(source.errorString()));
        const QColor floor = look->property("background").value<QColor>();
        const QColor neutralFallback = look->property("text").value<QColor>();

        struct Case {
            const char* label;
            const char* hook;
            QVariantMap props;
            double minText;
            double minIcon;
        };
        const std::vector<Case> cases {
            {"chip-checked-group", "chipSurface", {{u"checked"_s, true}, {u"isAll"_s, false}, {u"hueIndex"_s, -1}, {u"role"_s, u"group"_s}}, 4.5, 4.5},
            {"chip-checked-type", "chipSurface", {{u"checked"_s, true}, {u"isAll"_s, false}, {u"hueIndex"_s, 0}, {u"role"_s, u"type"_s}}, 4.5, 4.5},
            {"chip-checked-all", "chipSurface", {{u"checked"_s, true}, {u"isAll"_s, true}, {u"hueIndex"_s, -1}, {u"role"_s, u"group"_s}}, 4.5, 3.0},
            {"key-checked", "keySurface", {{u"checked"_s, true}, {u"flat"_s, true}, {u"role"_s, u"toolbar"_s}}, 4.5, 4.5},
            {"key-highlighted", "keySurface", {{u"highlighted"_s, true}, {u"flat"_s, false}, {u"role"_s, u"toolbar"_s}}, 4.5, 4.5},
            {"key-danger", "keySurface", {{u"danger"_s, true}, {u"flat"_s, false}, {u"role"_s, u"toolbar"_s}}, 4.5, 4.5},
            {"key-current", "keySurface", {{u"current"_s, true}, {u"flat"_s, true}, {u"role"_s, u"dialog"_s}}, 3.0, 3.0},
        };

        const QSize box(88, 32);
        QQuickWindow window;
        window.setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
        window.resize(box.width() + 40, static_cast<int>(cases.size()) * (box.height() + 8) + 40);
        window.setColor(floor);
        std::vector<std::unique_ptr<QObject>> parts;
        for (std::size_t i = 0; i < cases.size(); ++i) {
            auto* comp = look->property(cases[i].hook).value<QQmlComponent*>();
            QVERIFY2(comp, cases[i].label);
            std::unique_ptr<QObject> part(comp->create(comp->creationContext()));
            QVERIFY2(part, qPrintable(comp->errorString()));
            auto* item = qobject_cast<QQuickItem*>(part.get());
            QVERIFY(item);
            item->setParentItem(window.contentItem());
            item->setPosition(QPointF(20, 20 + static_cast<qreal>(i) * (box.height() + 8)));
            item->setSize(box);
            item->setProperty("dpr", window.devicePixelRatio());
            for (auto it = cases[i].props.cbegin(); it != cases[i].props.cend(); ++it) {
                if (part->metaObject()->indexOfProperty(it.key().toUtf8().constData()) >= 0)
                    part->setProperty(it.key().toUtf8().constData(), it.value());
            }
            parts.push_back(std::move(part));
        }
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QTest::qWait(300); // past color animations
        const QImage pixels = window.grabWindow();
        QVERIFY(!pixels.isNull());
        const qreal dpr = qreal(pixels.width()) / window.width();
        const auto readInk = [&](QObject* part, const char* name) {
            const QVariant v = part->property(name);
            if (!v.isValid() || v.isNull())
                return neutralFallback;
            const QColor c = v.value<QColor>();
            return c.isValid() && c.alpha() > 0 ? c : neutralFallback;
        };
        for (std::size_t i = 0; i < cases.size(); ++i) {
            const int cx = qRound((20 + box.width() * 0.65) * dpr);
            const int cy = qRound((20 + static_cast<qreal>(i) * (box.height() + 8) + box.height() * 0.5) * dpr);
            const QColor face = pixels.pixelColor(cx, cy);
            const QColor fg = readInk(parts[i].get(), "foreground");
            const QColor icon = readInk(parts[i].get(), "iconColor");
            const double fgRatio = contrast(fg, face);
            const double iconRatio = contrast(icon, face);
            QVERIFY2(fgRatio >= cases[i].minText,
                qPrintable(u"%1 %2: foreground %3 on face %4 is %5:1 (< %6:1)"_s
                               .arg(QString::fromLatin1(QTest::currentDataTag()), QLatin1StringView(cases[i].label),
                                   fg.name(), face.name())
                               .arg(fgRatio, 0, 'f', 2)
                               .arg(cases[i].minText, 0, 'f', 1)));
            QVERIFY2(iconRatio >= cases[i].minIcon,
                qPrintable(u"%1 %2: iconColor %3 on face %4 is %5:1 (< %6:1)"_s
                               .arg(QString::fromLatin1(QTest::currentDataTag()), QLatin1StringView(cases[i].label),
                                   icon.name(), face.name())
                               .arg(iconRatio, 0, 'f', 2)
                               .arg(cases[i].minIcon, 0, 'f', 1)));
        }
    }

    // ScopeTabs' plugin chip sits on solid accentFill: monochrome plugin icons
    // from both glyph/ and ph/ URLs must be treated as mono so they render white
    // rather than dark grey on dark blue.
    void scopePluginChipMonoIcon()
    {
        QTest::failOnWarning();
        QQmlEngine engine;
        QQmlComponent component(&engine, qmlFolder().resolved(QUrl(u"ScopeTabs.qml"_s)));
        std::unique_ptr<QObject> obj(component.createWithInitialProperties({
            {u"pluginLabel"_s, u"计算器"_s},
            {u"pluginIcon"_s, u"image://fileicon/ph/cGg6Y2FsY3VsYXRvcg/light"_s},
        }));
        QVERIFY2(obj, qPrintable(component.errorString()));
        auto* root = qobject_cast<QQuickItem*>(obj.get());
        QVERIFY(root);
        std::function<QQuickItem*(QQuickItem*)> findMonoImage = [&](QQuickItem* item) -> QQuickItem* {
            if (!item)
                return nullptr;
            if (item->property("mono").isValid())
                return item;
            for (QQuickItem* child : item->childItems()) {
                if (QQuickItem* hit = findMonoImage(child))
                    return hit;
            }
            return nullptr;
        };
        QQuickItem* img = findMonoImage(root);
        QVERIFY2(img, "ScopeTabs plugin chip image not found");
        QVERIFY2(img->property("mono").toBool(), "ph: plugin icon must be treated as monochrome on accentFill");
        obj->setProperty("pluginIcon", u"image://fileicon/glyph/VTArRTczNA/light"_s);
        QVERIFY(img->property("mono").toBool());
        obj->setProperty("pluginIcon", u"image://fileicon/plugin/id/logo/light"_s);
        QVERIFY(!img->property("mono").toBool());
    }
};

QTEST_MAIN(AppearanceTest)
#include "tst_appearance.moc"
