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
#include <QDeadlineTimer>
#include <QFile>
#include <QFontInfo>
#include <QGuiApplication>
#include <QRawFont>
#include <QOperatingSystemVersion>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlIncubator>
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
        qmlRegisterUncreatableType<WindowFrame>("WinShun", 1, 0, "WindowFrame", u"Provided by the test"_s);
        const QUrl url = QUrl::fromLocalFile(QStringLiteral(WINSHUN_QML_DIR) + u'/');
        qmlRegisterSingletonType(url.resolved(QUrl(u"Theme.qml"_s)), "WinShun", 1, 0, "Theme");
        qmlRegisterSingletonType(url.resolved(QUrl(u"SearchKeys.qml"_s)), "WinShun", 1, 0, "SearchKeys");
        for (const char* name : {"FlatButton", "Glyph", "Hook", "WindowEdge", "FocusRing"})
            qmlRegisterType(url.resolved(QUrl(QString::fromLatin1(name) + u".qml"_s)), "WinShun", 1, 0, name);
        return url;
    }();
    return folder;
}

// What the system icon font draws of a Glyph (GlyphFont.qml, made by the
// Glyph where PhosphorGlyph.fontDrawn); empty when there is no such part, or
// the font has no such glyph.
QString fontShown(const QObject* glyph)
{
    const auto* part = glyph->property("fontPart").value<QQuickItem*>();
    return part ? part->property("shown").toString() : QString();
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

} // namespace

// The file as written: Settings::save() writes it on ini::write()'s thread.
QString settled(const QString& file)
{
    ws::ini::flush(std::chrono::seconds(10));
    return file;
}

class FakeOcrBubbleHost : public QObject {
    Q_OBJECT
public:
    QString edited;
    Q_INVOKABLE void editOcrText(const QString& text) { edited = text; }
};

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

    // The settings window has a QML engine of its own: what is chosen there
    // reaches the search box's engine too, whichever of the two was made
    // last, and once the settings' is gone.
    void aChangeReachesEveryEngine()
    {
        qmlFolder();
        const auto restore = qScopeGuard([style = SystemTheme::uiStyle(), size = SystemTheme::uiSize()] {
            SystemTheme::setUiStyle(style);
            SystemTheme::setUiSize(size);
        });
        const auto bound = [](QQmlEngine& engine) {
            QQmlComponent component(&engine);
            component.setData("import QtQml\nimport WinShun\n"
                              "QtObject { property string style: SystemTheme.uiStyle; property string size: SystemTheme.uiSize }",
                QUrl());
            return std::unique_ptr<QObject>(component.create());
        };
        QQmlEngine search;
        const std::unique_ptr<QObject> box = bound(search);
        QVERIFY(box);
        QObject listener; // C++ that draws for itself
        int told = 0;
        SystemTheme::onAppearanceChanged(&listener, [&told] { ++told; });
        {
            QQmlEngine settings;
            const std::unique_ptr<QObject> window = bound(settings);
            QVERIFY(window);
            SystemTheme::setUiStyle(u"brand"_s);
            SystemTheme::setUiSize(u"compact"_s);
            QCOMPARE(window->property("style").toString(), u"brand"_s);
            QCOMPARE(box->property("style").toString(), u"brand"_s);
            QCOMPARE(box->property("size").toString(), u"compact"_s);
        }
        SystemTheme::setUiStyle(u"tactile"_s);
        SystemTheme::setUiSize(u"roomy"_s);
        QCOMPARE(box->property("style").toString(), u"tactile"_s);
        QCOMPARE(box->property("size").toString(), u"roomy"_s);
        QCOMPARE(told, 2);
    }

    // A window that grows shows the system's material in the new part until
    // it has drawn that: a grey strip under the warm opaque holiday looks.
    // They have none, and the looks that stand on it have it back.
    void anOpaqueLookHasNoMaterial()
    {
        if (!win::backdropSupported())
            QSKIP("This Windows has no material for windows");
        qmlFolder();
        const auto restore = qScopeGuard([available = SystemTheme::backdropAvailable(), mode = SystemTheme::seasonalMode(),
                                             full = SystemTheme::seasonalFullTheme()] {
            SystemTheme::setSeasonalFullTheme(full);
            SystemTheme::setSeasonalMode(mode);
            SystemTheme::setBackdropAvailable(available);
        });
        SystemTheme::setBackdropAvailable(true);
        QWindow window;
        window.setFlags(Qt::Window | Qt::FramelessWindowHint);
        win::styleFramelessWindow(&window, true);
        window.create();
        const auto material = [&window] {
            int value = -1;
            ::DwmGetWindowAttribute(reinterpret_cast<HWND>(window.winId()), 38 /* DWMWA_SYSTEMBACKDROP_TYPE */, &value, sizeof value);
            return value;
        };
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData("import QtQml\nimport WinShun\nQtObject { property bool backdrop: Theme.backdrop }", QUrl());
        const std::unique_ptr<QObject> look(component.create());
        QVERIFY2(look, qPrintable(component.errorString()));
        QVERIFY(look->property("backdrop").toBool());
        QCOMPARE(material(), 2); // Mica
        for (const QString& holiday : {u"christmas"_s, u"spring"_s}) {
            SystemTheme::setSeasonalMode(holiday);
            SystemTheme::setSeasonalFullTheme(true);
            QVERIFY(!look->property("backdrop").toBool());
            QTRY_COMPARE_WITH_TIMEOUT(material(), 1, 3000); // none, once the opaque look is drawn
            SystemTheme::setSeasonalFullTheme(false);
            QCOMPARE(material(), 2);
        }
    }

    // The holiday looks' corner pictures: the search box grows and shrinks
    // with the scope (全部, 文件, 内容, 应用) and as words are typed; the
    // pictures at its top stay as they are, in place, size and strength.
    // They went by the height up to 260 px, so changed under the user's eyes.
    void holidayCornersStayAsTheWindowGrows()
    {
        qmlFolder();
        const auto restore = qScopeGuard([mode = SystemTheme::seasonalMode(), full = SystemTheme::seasonalFullTheme(),
                                             scheme = QGuiApplication::styleHints()->colorScheme()] {
            QGuiApplication::styleHints()->setColorScheme(scheme);
            SystemTheme::setSeasonalFullTheme(full);
            SystemTheme::setSeasonalMode(mode);
        });
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData("import QtQuick\nimport WinShun\n"
                          "Item { width: 760; height: 215\n"
                          "    property Item body: frame.item\n"
                          "    Loader { id: frame; anchors.fill: parent; sourceComponent: Theme.windowFrame } }\n",
            QUrl());
        std::unique_ptr<QObject> made(component.create());
        QVERIFY2(made, qPrintable(component.errorString()));
        auto* window = qobject_cast<QQuickItem*>(made.get());
        QVERIFY(window);
        // The pictures held at the top: from the nearer side, their size and strength.
        const auto atTheTop = [&] {
            QStringList seen;
            const auto* body = made->property("body").value<QQuickItem*>();
            for (const QQuickItem* child : body ? body->childItems() : QList<QQuickItem*> {}) {
                if (!child->inherits("QQuickImage") || !child->isVisible() || child->y() > 0)
                    continue;
                const qreal side = std::min(child->x(), window->width() - child->x() - child->width());
                seen << u"%1,%2 %3x%4 %5"_s.arg(side).arg(child->y()).arg(child->width()).arg(child->height()).arg(child->opacity());
            }
            return seen;
        };
        for (const QString& holiday : {u"christmas"_s, u"spring"_s}) {
            for (const Qt::ColorScheme scheme : {Qt::ColorScheme::Light, Qt::ColorScheme::Dark}) {
                SystemTheme::setSeasonalMode(holiday);
                SystemTheme::setSeasonalFullTheme(true);
                QGuiApplication::styleHints()->setColorScheme(scheme);
                QCoreApplication::processEvents();
                window->setHeight(215); // a row or two
                const QStringList first = atTheTop();
                QVERIFY2(!first.isEmpty(), qPrintable(holiday));
                for (const qreal height : {56.0, 150.0, 260.0, 300.0, 635.0}) { // the box alone ... 应用's grid
                    window->setHeight(height);
                    QVERIFY2(atTheTop() == first, qPrintable(u"%1 %2 at %3 px: %4, at 215 px: %5"_s.arg(holiday)
                                                                  .arg(scheme == Qt::ColorScheme::Dark ? u"dark"_s : u"light"_s)
                                                                  .arg(height).arg(atTheTop().join(u"; "_s), first.join(u"; "_s))));
                    // Nor do the bottom's pictures come up into the search row and the strip.
                    const auto* body = made->property("body").value<QQuickItem*>();
                    for (const QQuickItem* child : body->childItems()) {
                        if (child->inherits("QQuickImage") && child->isVisible() && child->y() > 0)
                            QVERIFY2(child->y() >= 96, qPrintable(u"%1 at %2 px: a picture at %3"_s.arg(holiday).arg(height).arg(child->y())));
                    }
                }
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

    // The chip of a choice (ScopeTabs) is under its words, whatever made the
    // tabs wider or narrower since they were made. `incubated`: a piece at a
    // time, as the settings window makes its other pages while it is idle: the
    // tabs had their words one after the other, and the chip stayed where it
    // was before the last of them, 13 px off (GitHub #750).
    void choiceChipUnderItsWords_data()
    {
        QTest::addColumn<bool>("incubated");
        QTest::newRow("at once") << false;
        QTest::newRow("a piece at a time") << true;
    }

    void choiceChipUnderItsWords()
    {
        QFETCH(const bool, incubated);
        QQuickWindow window;
        window.setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
        window.resize(600, 200);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));

        const QUrl folder = qmlFolder();
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import WinShun
            Item {
                id: host
                property real controlRoom: 600 // what a SettingRow says
                property var labels: ["圆角", "直角"]
                property int current: 0
                width: 600; height: 200
                Row {
                    x: host.width - width
                    ScopeTabs { objectName: "tabs"; labels: host.labels; current: host.current }
                }
            }
        )", folder);
        const QVariantMap inWindow {{u"parent"_s, QVariant::fromValue(window.contentItem())}};
        std::unique_ptr<QObject> made;
        QQmlIncubationController pieces;
        if (incubated) {
            engine.setIncubationController(&pieces);
            QQmlIncubator incubator(QQmlIncubator::Asynchronous);
            incubator.setInitialProperties(inWindow);
            component.create(incubator);
            QDeadlineTimer limit(5000);
            while (incubator.isLoading() && !limit.hasExpired()) {
                std::atomic<bool> go = false; // one step
                pieces.incubateWhile(&go);
                QCoreApplication::processEvents();
            }
            QVERIFY2(incubator.isReady(), qPrintable(component.errorString()));
            made.reset(incubator.object());
        } else {
            made.reset(component.createWithInitialProperties(inWindow));
        }
        const auto noController = qScopeGuard([&] { engine.setIncubationController(nullptr); });
        QVERIFY2(made, qPrintable(component.errorString()));
        auto* host = qobject_cast<QQuickItem*>(made.get());
        auto* tabs = host->findChild<QQuickItem*>(u"tabs"_s);
        QVERIFY(tabs);

        // The words' boxes and the tracks' segments, both in `tabs`; as text, to be read when they differ.
        struct Places {
            QStringList words;
            QStringList chips;
        };
        const auto places = [&] {
            Places all;
            const auto box = [](QPointF at, qreal width) { return u"%1,%2+%3"_s.arg(at.x()).arg(at.y()).arg(width); };
            const std::function<void(QQuickItem*)> walk = [&](QQuickItem* item) {
                if (item->metaObject()->indexOfProperty("labelWidth") >= 0)
                    all.words << box(item->mapToItem(tabs, QPointF()), item->width());
                if (item->isVisible() && qobject_cast<StyleHook*>(item)) {
                    const QVariant value = item->property("segments");
                    for (const QVariant& one : (value.canConvert<QJSValue>() ? value.value<QJSValue>().toVariant() : value).toList()) {
                        const QVariantMap segment = one.toMap();
                        all.chips << box(item->mapToItem(tabs, QPointF(segment.value(u"x"_s).toReal(), 0)), segment.value(u"width"_s).toReal());
                    }
                }
                for (QQuickItem* child : item->childItems())
                    walk(child);
            };
            walk(tabs);
            return all;
        };
        const Places first = places();
        QCOMPARE(first.words.size(), 2);
        QCOMPARE(first.chips, first.words);

        const auto change = [&](const char* property, const QVariant& value) {
            host->setProperty(property, value);
            QTest::qWait(300);
            return places();
        };
        Places now = change("current", 1);
        QCOMPARE(now.chips, now.words);
        for (const QStringList& labels : {QStringList {u"标准标准"_s, u"无"_s}, QStringList {u"标准"_s, u"浅"_s, u"无"_s}, QStringList {u"标准"_s, u"无"_s}}) {
            now = change("labels", labels);
            QCOMPARE(now.words.size(), labels.size());
            QCOMPARE(now.chips, now.words);
        }
        for (const qreal room : {80.0, 600.0}) { // on two lines, and back on one
            now = change("controlRoom", room);
            QCOMPARE(now.words[0].section(u',', 1).section(u'+', 0, 0) != now.words[1].section(u',', 1).section(u'+', 0, 0), room < 100);
            QCOMPARE(now.chips, now.words);
        }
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

    // GitHub #838: moving the pointer from OcrBubble's draggable body onto its
    // 编辑 / 钉住 / 关闭 buttons (HTCLIENT FlatButtons with MouseArea) used to
    // drop bubble.hovered to false and start the 300 ms leaveTimer, dismissing
    // the card right under the cursor before the click completed. SettingsNotice
    // had the same sibling-HoverHandler bug over its buttons.
    void ocrBubbleAndNoticeStayHoveredOverButtons()
    {
        const QUrl appQml = qmlFolder();
        const QUrl captureQml = QUrl::fromLocalFile(QStringLiteral(WINSHUN_CAPTURE_QML_DIR) + u'/');
        QQmlEngine engine;
        engine.addImportPath(QStringLiteral(WINSHUN_QML_DIR));

        // --- OcrBubble.qml ---
        {
            WindowFrame frame(false);
            FakeOcrBubbleHost host;
            QQmlComponent comp(&engine, captureQml.resolved(QUrl(u"OcrBubble.qml"_s)));
            QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
            std::unique_ptr<QObject> obj(comp.createWithInitialProperties({
                {u"frame"_s, QVariant::fromValue(&frame)},
                {u"host"_s, QVariant::fromValue<QObject*>(&host)},
                {u"hideSeconds"_s, 2},
            }));
            QVERIFY2(obj, qPrintable(comp.errorString()));
            auto* window = qobject_cast<QQuickWindow*>(obj.get());
            QVERIFY(window);
            window->create();
            frame.setWindow(window);
            frame.setNoActivate(true);
            QVERIFY(QMetaObject::invokeMethod(window, "present",
                Q_ARG(QVariant, u"copied"_s), Q_ARG(QVariant, u"第一行\n第二行"_s), Q_ARG(QVariant, QString())));
            window->setPosition(100, 100);
            window->show();
            QVERIFY(QTest::qWaitForWindowExposed(window));
            QTest::qWait(50);

            auto* editBtn = window->findChild<QQuickItem*>(u"ocrBubbleEdit"_s);
            auto* pinBtn = window->findChild<QQuickItem*>(u"ocrBubblePin"_s);
            auto* closeBtn = window->findChild<QQuickItem*>(u"ocrBubbleClose"_s);
            QVERIFY(editBtn && pinBtn && closeBtn);
            QVERIFY(editBtn->isVisible() && editBtn->width() > 0 && editBtn->height() > 0);

            const auto centerOf = [](QQuickItem* item) {
                return item->mapToScene(QPointF(item->width() / 2.0, item->height() / 2.0)).toPoint();
            };

            // Simulate pointer entering the draggable card body (hadHover = true),
            // then moving onto the 编辑 button and resting 450 ms (> 300 ms leaveTimer).
            const QPoint bodyPt(20, window->height() - 20);
            QTest::mouseMove(window, bodyPt);
            QTest::qWait(30);
            // Force hadHover as happens over HTCAPTION dragSurface in real Win32 hover.
            window->setProperty("hadHover", true);
            const QPoint editPt = centerOf(editBtn);
            QTest::mouseMove(window, editPt);
            QTest::qWait(450);

            QVERIFY2(window->property("hovered").toBool(), "OcrBubble lost hovered state over 编辑 button");
            QVERIFY2(window->isVisible(), "OcrBubble dismissed itself while hovering 编辑 button");

            // Clicking 编辑 must still invoke editOcrText and dismiss the bubble.
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, editPt);
            QTRY_COMPARE(host.edited, u"第一行\n第二行"_s);
            QTRY_VERIFY(!window->isVisible());

            // Also verify 钉住 and 关闭 keep hovered == true.
            QVERIFY(QMetaObject::invokeMethod(window, "present",
                Q_ARG(QVariant, u"copied"_s), Q_ARG(QVariant, u"hello"_s), Q_ARG(QVariant, QString())));
            window->show();
            QVERIFY(QTest::qWaitForWindowExposed(window));
            QTest::qWait(30);
            for (QQuickItem* btn : {pinBtn, closeBtn}) {
                QTest::mouseMove(window, centerOf(btn));
                QTest::qWait(30);
                QVERIFY2(window->property("hovered").toBool(), qPrintable(u"OcrBubble lost hovered over "_s + btn->objectName()));
            }
            window->hide();
        }

        // --- SettingsNotice.qml (same sibling HoverHandler pattern) ---
        {
            WindowFrame frame(false);
            QObject host;
            QQmlComponent comp(&engine, appQml.resolved(QUrl(u"SettingsNotice.qml"_s)));
            QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
            std::unique_ptr<QObject> obj(comp.createWithInitialProperties({
                {u"frame"_s, QVariant::fromValue(&frame)},
                {u"host"_s, QVariant::fromValue<QObject*>(&host)},
            }));
            QVERIFY2(obj, qPrintable(comp.errorString()));
            auto* window = qobject_cast<QQuickWindow*>(obj.get());
            QVERIFY(window);
            window->create();
            frame.setWindow(window);
            frame.setNoActivate(true);
            const QVariantMap batch {
                {u"id"_s, 1}, {u"client"_s, u"Test"_s}, {u"count"_s, 1},
                {u"items"_s, QVariantList {QVariantMap {{u"title"_s, u"设置项"_s}, {u"old_text"_s, u"旧"_s}, {u"new_text"_s, u"新"_s}}}},
            };
            QVERIFY(QMetaObject::invokeMethod(window, "present", Q_ARG(QVariant, batch)));
            window->setPosition(100, 100);
            window->show();
            QVERIFY(QTest::qWaitForWindowExposed(window));
            QTest::qWait(50);

            auto* undoBtn = window->findChild<QQuickItem*>(u"settingsNoticeUndo"_s);
            auto* closeBtn = window->findChild<QQuickItem*>(u"settingsNoticeClose"_s);
            QVERIFY(undoBtn && closeBtn);
            for (QQuickItem* btn : {undoBtn, closeBtn}) {
                const QPoint pt = btn->mapToScene(QPointF(btn->width() / 2.0, btn->height() / 2.0)).toPoint();
                QTest::mouseMove(window, pt);
                QTest::qWait(30);
                QVERIFY2(window->property("hovered").toBool(), qPrintable(u"SettingsNotice lost hovered over "_s + btn->objectName()));
            }
            window->hide();
        }
    }

    // MemoryBar (运行状况): segments always fit inside bar.width with exact
    // device-pixel seams, clean pill caps even when an end segment is zero or
    // narrower than the corner radius, and an empty track when all entries are 0.
    void memoryBarStaysInsideAndRoundsEnds()
    {
        QQmlEngine engine;
        const QUrl folder = qmlFolder();
        const auto makeEntry = [](double value, const QString& color) {
            return QVariantMap {{u"value"_s, value}, {u"color"_s, QColor(color)}};
        };

        // 1. Pure geometry across fractional DPIs and odd widths: zero gaps, zero overflow.
        QQmlComponent comp(&engine, folder.resolved(QUrl(u"MemoryBar.qml"_s)));
        QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
        const QVariantList mixed {
            makeEntry(0.0, u"#5AA9F5"_s),
            makeEntry(-5.0, u"#E57FB8"_s),
            makeEntry(7.4, u"#5AA9F5"_s),
            makeEntry(22.0, u"#A98BF0"_s),
            makeEntry(0.9, u"#F0A85A"_s),
            makeEntry(1.7, u"#8FA3B8"_s),
            makeEntry(40.0, u"#6E7F94"_s),
            makeEntry(2.5, u"#45C2B6"_s),
            makeEntry(3.1, u"#E57FB8"_s),
        };
        for (const double dpr : {1.0, 1.25, 1.5, 1.75}) {
            for (const double w : {399.0, 400.0, 541.0}) {
                std::unique_ptr<QObject> obj(comp.createWithInitialProperties({
                    {u"width"_s, w},
                    {u"dpr"_s, dpr},
                    {u"entries"_s, mixed},
                }));
                QVERIFY2(obj, qPrintable(comp.errorString()));
                const int totalPx = obj->property("totalPx").toInt();
                QVERIFY(totalPx > 0);
                QVERIFY(totalPx / dpr <= w + 1e-6);
                const QVariantList segs = obj->property("segments").toList();
                QCOMPARE(segs.size(), 7);
                int prevEnd = 0;
                for (const QVariant& item : segs) {
                    const QVariantMap s = item.toMap();
                    const int startPx = s.value(u"startPx"_s).toInt();
                    const int endPx = s.value(u"endPx"_s).toInt();
                    QCOMPARE(startPx, prevEnd);
                    QVERIFY(endPx > startPx);
                    QVERIFY(endPx <= totalPx);
                    prevEnd = endPx;
                }
                QCOMPARE(prevEnd, totalPx);
            }
        }

        // 2. Rendered pixels in a window wider than the bar: no pixel ever escapes
        // outside [barX, barX + barWidth], and tiny/zero end segments keep rounded caps.
        QQuickWindow window;
        window.setFlags(Qt::FramelessWindowHint);
        window.setColor(QColor(u"#181818"_s));
        window.resize(360, 40);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const double dpr = window.devicePixelRatio();

        std::unique_ptr<QObject> obj(comp.createWithInitialProperties({
            {u"x"_s, 20.0},
            {u"y"_s, 16.0},
            {u"width"_s, 200.0},
            {u"dpr"_s, dpr},
            {u"entries"_s, QVariantList {
                makeEntry(0.0, u"#5AA9F5"_s),
                makeEntry(1.0, u"#5AA9F5"_s),
                makeEntry(198.0, u"#A98BF0"_s),
                makeEntry(1.0, u"#45C2B6"_s),
            }},
        }));
        QVERIFY2(obj, qPrintable(comp.errorString()));
        auto* bar = qobject_cast<QQuickItem*>(obj.get());
        QVERIFY(bar);
        bar->setParentItem(window.contentItem());
        QTest::qWait(40);

        const auto checkBounds = [&](const QImage& img, const char* label) {
            QVERIFY(!img.isNull());
            const QRgb bg = qRgb(0x18, 0x18, 0x18);
            const int leftPx = int(std::floor(20.0 * dpr)) - 1;
            const int rightPx = int(std::ceil(220.0 * dpr)) + 1;
            for (int y = 0; y < img.height(); ++y) {
                for (int x = 0; x < img.width(); ++x) {
                    if (x < leftPx || x > rightPx) {
                        QVERIFY2(img.pixel(x, y) == bg,
                            qPrintable(u"%1: pixel escaped bar bounds at (%2, %3)"_s.arg(QLatin1StringView(label)).arg(x).arg(y)));
                    }
                }
            }
        };

        // Tiny 1-px end segments: no overflow and outer top-left corner stays rounded (bg).
        const QImage narrowImg = window.grabWindow();
        checkBounds(narrowImg, "narrow-ends");
        const int cornerX = int(std::round(20.0 * dpr));
        const int cornerY = int(std::round(16.0 * dpr));
        QCOMPARE(narrowImg.pixel(cornerX, cornerY), qRgb(0x18, 0x18, 0x18));
        // Middle of bar is painted purple (#A98BF0), proving it rendered.
        QCOMPARE(narrowImg.pixel(int(std::round(120.0 * dpr)), int(std::round(20.0 * dpr))), qRgb(0xA9, 0x8B, 0xF0));

        // Huge entries (simulating stale breakdown >> total): still stays strictly inside [20, 220].
        bar->setProperty("entries", QVariantList {
            makeEntry(500.0, u"#5AA9F5"_s),
            makeEntry(500.0, u"#6E7F94"_s),
        });
        QTest::qWait(40);
        checkBounds(window.grabWindow(), "huge-entries");

        // All-zero entries: no segment children, track renders inside [20, 220].
        bar->setProperty("entries", QVariantList {
            makeEntry(0.0, u"#5AA9F5"_s),
            makeEntry(0.0, u"#A98BF0"_s),
        });
        QTest::qWait(40);
        QCOMPARE(bar->property("segments").toList().size(), 0);
        const QImage emptyImg = window.grabWindow();
        checkBounds(emptyImg, "empty-track");
        QVERIFY(emptyImg.pixel(int(std::round(120.0 * dpr)), int(std::round(20.0 * dpr))) != qRgb(0x18, 0x18, 0x18));

        window.hide();
    }

};

QTEST_MAIN(AppearanceTest)
#include "tst_appearance.moc"
