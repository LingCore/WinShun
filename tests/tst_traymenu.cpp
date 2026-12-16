#include "TrayMenu.h"
#include "CountdownWindow.h"
#include "PinManager.h"
#include "Phosphor.h"
#include "SystemTheme.h"
#include "platform/WindowEffects.h"

#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QJsonDocument>
#include <QJsonObject>
#include <QGuiApplication>
#include <QQmlEngine>
#include <QScopeGuard>
#include <QScreen>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QWindow>

#include <dwmapi.h>
#include <oleacc.h>
#include <wrl/client.h>

#include <algorithm>
#include <iterator>
#include <string_view>

using namespace ws;
using namespace Qt::StringLiterals;

namespace {
std::vector<shell::MenuItem> entries(bool english)
{
    std::vector<shell::MenuItem> items {
        {1, english ? u"Open WinShun\tDouble Shift"_s : u"打开 Win顺\t双击 Shift"_s, false, true, true},
        {2, english ? u"Clipboard history\tWin+Alt+V"_s : u"剪贴板历史\tWin+Alt+V"_s},
        {3, english ? u"Pause clipboard recording"_s : u"暂停记录剪贴板"_s},
        shell::MenuItem::separator(),
        {4, english ? u"14,723 items indexed"_s : u"已索引 14,723 项"_s, false, false},
        {5, english ? u"Rebuild index"_s : u"重建索引"_s},
        shell::MenuItem::separator(),
        {6, english ? u"Start at sign-in"_s : u"开机自动启动"_s, true},
        {7, english ? u"Settings…"_s : u"设置…"_s},
        {8, english ? u"Check for updates…\t0.16.0"_s : u"检查更新…\t0.16.0"_s},
        shell::MenuItem::separator(),
        {9, english ? u"Restart"_s : u"重新启动"_s},
        {10, english ? u"E&xit"_s : u"退出"_s},
        {0, english ? u"Screenshot and recording plugin with a deliberately long title"_s : u"截图与录屏"_s, false,
            true, false, {{21, u"Capture"_s}, {22, u"Unavailable"_s, false, false}, {23, u"Record"_s}}},
    };
    constexpr char16_t glyphs[] {
        0xE721, 0xE77F, 0xE769, 0, 0xE968, 0xE895, 0, 0xE7E8, 0xE713, 0xE896, 0, 0xE72C, 0xE8BB, 0xE722};
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (glyphs[i])
            items[i].glyph = QString(QChar(glyphs[i]));
    }
    items[4].secondary = true;
    return items;
}

// A row's height in logical pixels: 14 round its words, which are as large
// as in the QML menus (Theme.menuTextSize), and 28 at least.
int rowHeight(const QObject* theme)
{
    return std::max(28, theme->property("menuTextSize").toInt() + 14);
}

} // namespace

class TrayMenuTest : public QObject {
    Q_OBJECT
    HRESULT m_com = E_FAIL;
private slots:
    void initTestCase()
    {
        m_com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        QVERIFY(SUCCEEDED(m_com));
        phosphor::loadFonts();
        const int id = QFontDatabase::addApplicationFont(
            QCoreApplication::applicationDirPath() + u"/fonts/AlibabaPuHuiTi-3-55-Regular.ttf"_s);
        const auto families = QFontDatabase::applicationFontFamilies(id);
        if (!families.isEmpty())
            QGuiApplication::setFont(QFont(families.front()));
        qmlRegisterSingletonType<SystemTheme>(
            "WinShun", 1, 0, "SystemTheme", [](QQmlEngine*, QJSEngine*) -> QObject* { return new SystemTheme; });
        qmlRegisterSingletonType(
            QUrl::fromLocalFile(QStringLiteral(WINSHUN_QML_DIR) + u"/Theme.qml"_s), "WinShun", 1, 0, "Theme");
    }

    // Copied words pinned (GitHub #388): Ctrl+C copies the words, not the picture.
    void copiedWordsPin()
    {
        QImage card(120, 40, QImage::Format_RGB32);
        card.fill(Qt::white);
        QImage copied;
        QImage ocrCopied;
        QString copiedText;
        std::vector<shell::MenuItem> menuSeen;
        capture::PinManager::Callbacks callbacks;
        callbacks.copy = [&](const QImage& image, bool) { copied = image; };
        callbacks.copyText = [&](const QString& text) { copiedText = text; };
        callbacks.ocrCopy = [&](const QImage& image, double, const QRect&) { ocrCopied = image; };
        QImage readFrom;
        QString readWith;
        callbacks.ocr = [&](const QImage&, double, const QRect&) {};
        callbacks.ocrAvailable = [] { return true; };
        callbacks.ocrTranslated = [&](const QImage& original, double, const QRect&, const QString& translation) {
            readFrom = original;
            readWith = translation;
        };
        QImage hung;
        bool lineOn = false;
        callbacks.hang = [&](const QImage& image, const QByteArray&) { hung = image; };
        callbacks.lineAvailable = [&] { return lineOn; };
        callbacks.popupMenu = [&](HWND, const std::vector<shell::MenuItem>& items, POINT) {
            menuSeen = items;
            for (const auto& item : items) {
                if (item.text.startsWith(u"复制选中文字\tCtrl+C"_s) || item.text.startsWith(u"复制全部文字\tShift+C"_s))
                    return item.id;
            }
            return 0;
        };
        capture::PinManager pins(std::move(callbacks));
        const QString words = u"贴住的原文\n第二行"_s;
        pins.pinFitted(card, QPoint(600, 200), QPoint(660, 220), false, words);
        QCOMPARE(pins.count(), 1);
        HWND pin = nullptr;
        ::EnumThreadWindows(::GetCurrentThreadId(), [](HWND window, LPARAM data) -> BOOL {
            wchar_t name[64] {};
            ::GetClassNameW(window, name, 64);
            if (std::wstring_view(name) == L"WinShun.Pin") {
                *reinterpret_cast<HWND*>(data) = window;
                return FALSE;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&pin));
        QVERIFY(pin);
        BYTE keys[256] {};
        QVERIFY(::GetKeyboardState(keys));
        BYTE held[256] {};
        std::copy(std::begin(keys), std::end(keys), std::begin(held));
        held[VK_CONTROL] = 0x80; // this thread's state, as GetKeyState reads it
        QVERIFY(::SetKeyboardState(held));
        auto restore = qScopeGuard([&keys] { ::SetKeyboardState(keys); });
        ::SendMessageW(pin, WM_KEYDOWN, 'C', 0);
        QCOMPARE(copiedText, words);
        QVERIFY(copied.isNull());
        // Shift+C on a text pin copies its text directly without OCR (#423).
        copiedText.clear();
        held[VK_CONTROL] = 0;
        held[VK_SHIFT] = 0x80;
        QVERIFY(::SetKeyboardState(held));
        ::SendMessageW(pin, WM_KEYDOWN, 'C', 0);
        QCOMPARE(copiedText, words);
        QVERIFY(ocrCopied.isNull());
        pins.closeAll();
        pins.pinFitted(card, QPoint(600, 200), QPoint(660, 220), false); // a picture: copied as one
        pin = nullptr;
        ::EnumThreadWindows(::GetCurrentThreadId(), [](HWND window, LPARAM data) -> BOOL {
            wchar_t name[64] {};
            ::GetClassNameW(window, name, 64);
            if (std::wstring_view(name) == L"WinShun.Pin" && ::IsWindowVisible(window)) {
                *reinterpret_cast<HWND*>(data) = window;
                return FALSE;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&pin));
        QVERIFY(pin);
        copiedText.clear();
        held[VK_SHIFT] = 0;
        held[VK_CONTROL] = 0x80;
        QVERIFY(::SetKeyboardState(held));
        ::SendMessageW(pin, WM_KEYDOWN, 'C', 0);
        QVERIFY(copiedText.isEmpty());
        QCOMPARE(copied, card);
        // Shift+C on a picture pin triggers ocrCopy (#423), and its menu offers 复制全部文字.
        held[VK_CONTROL] = 0;
        held[VK_SHIFT] = 0x80;
        QVERIFY(::SetKeyboardState(held));
        ::SendMessageW(pin, WM_KEYDOWN, 'C', 0);
        QCOMPARE(ocrCopied, card);
        ocrCopied = {};
        held[VK_SHIFT] = 0;
        QVERIFY(::SetKeyboardState(held));
        ::SendMessageW(pin, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(pin), MAKELPARAM(650, 220));
        QVERIFY(std::any_of(menuSeen.begin(), menuSeen.end(),
            [](const shell::MenuItem& m) { return m.text == u"复制全部文字\tShift+C"_s; }));
        QCOMPARE(ocrCopied, card);
        // A pin of 截图翻译: 识别文字 is 原文和译文 there, the words read from the
        // picture as it was taken whichever side shows, with the translation it has.
        {
            QImage original(120, 40, QImage::Format_RGB32);
            original.fill(Qt::yellow);
            QImage translatedSide(120, 40, QImage::Format_RGB32);
            translatedSide.fill(Qt::cyan);
            capture::PinWindow* turned = pins.pin(original, QPoint(900, 200), true);
            QVERIFY(turned);
            QVERIFY(turned->setTranslation(translatedSide, u"译文一\n译文二"_s, turned->revision()));
            const auto offersBoth = [&] {
                return std::any_of(menuSeen.begin(), menuSeen.end(),
                    [](const shell::MenuItem& m) { return m.text == u"原文和译文\tO"_s; });
            };
            ::SendMessageW(turned->hwnd(), WM_CONTEXTMENU, reinterpret_cast<WPARAM>(turned->hwnd()), MAKELPARAM(950, 220));
            QVERIFY(offersBoth());
            ::SendMessageW(turned->hwnd(), WM_KEYDOWN, 'O', 0);
            QCOMPARE(readFrom.convertToFormat(QImage::Format_RGB32), original);
            QCOMPARE(readWith, u"译文一\n译文二"_s);
            turned->showOtherSide(); // the original shows now: still its words, still that translation
            readFrom = {};
            ::SendMessageW(turned->hwnd(), WM_KEYDOWN, 'O', 0);
            QCOMPARE(readFrom.convertToFormat(QImage::Format_RGB32), original);
            // A pin that was not translated: 识别文字 as ever.
            ::SendMessageW(pin, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(pin), MAKELPARAM(650, 220));
            QVERIFY(!offersBoth());
            turned->close();
        }
        // 挂到晾衣绳: in the menu and on F4 only while the line is on; the pin stays.
        const auto offersHang = [&] {
            return std::any_of(menuSeen.begin(), menuSeen.end(),
                [](const shell::MenuItem& m) { return m.text == u"挂到晾衣绳\tF4"_s; });
        };
        QVERIFY(!offersHang());
        ::SendMessageW(pin, WM_KEYDOWN, VK_F4, 0);
        QVERIFY(hung.isNull());
        lineOn = true;
        ::SendMessageW(pin, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(pin), MAKELPARAM(650, 220));
        QVERIFY(offersHang());
        ::SendMessageW(pin, WM_KEYDOWN, VK_F4, 0);
        QCOMPARE(hung, card);
        QCOMPARE(pins.count(), 1);
        lineOn = false;

        // Picture pin with recognized & selected text offers 复制选中文字 (Ctrl+C) + 复制图片.
        capture::RedactLine line;
        line.text = u"选中这段字"_s;
        line.quad = QPolygonF(QRectF(10, 10, 100, 20));
        line.quad.removeLast();
        pins.closeAll();
        capture::PinWindow* withLines = pins.pin(card, QPoint(600, 200), false, {}, QList<capture::RedactLine> {line});
        QVERIFY(withLines);
        withLines->selectAllText();
        copiedText.clear();
        ocrCopied = {};
        ::SendMessageW(withLines->hwnd(), WM_CONTEXTMENU, reinterpret_cast<WPARAM>(withLines->hwnd()), MAKELPARAM(650, 220));
        QVERIFY(std::any_of(menuSeen.begin(), menuSeen.end(),
            [](const shell::MenuItem& m) { return m.text == u"复制选中文字\tCtrl+C"_s; }));
        QVERIFY(std::any_of(menuSeen.begin(), menuSeen.end(),
            [](const shell::MenuItem& m) { return m.text == u"复制图片"_s; }));
        QCOMPARE(copiedText, u"选中这段字"_s);
        QVERIFY(ocrCopied.isNull());
    }

    // Theme writes the look C++ draws by (SystemTheme::nativeLook): every
    // style's, squared by the 直角 setting; fluent's the very colours the
    // native surfaces had before it (the break notice, the pins' edge).
    void nativeLook_data()
    {
        QTest::addColumn<QString>("style");
        QTest::addColumn<bool>("dark");
        QTest::addColumn<bool>("round");
        for (const char* style : {"fluent", "brand", "tactile", "liquid"}) {
            for (const bool dark : {false, true}) {
                QTest::addRow("%s-%s", style, dark ? "dark" : "light") << QString::fromLatin1(style) << dark << true;
                QTest::addRow("%s-%s-square", style, dark ? "dark" : "light") << QString::fromLatin1(style) << dark << false;
            }
        }
    }

    void nativeLook()
    {
        QFETCH(QString, style);
        QFETCH(bool, dark);
        QFETCH(bool, round);
        QGuiApplication::styleHints()->setColorScheme(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
        SystemTheme::setRoundedCorners(round);
        SystemTheme::setUiStyle(u"fluent"_s);
        int told = 0;
        QObject receiver;
        SystemTheme::onNativeLookChanged(&receiver, [&] { ++told; });
        QQmlEngine engine;
        QObject* theme = engine.singletonInstance<QObject*>(u"WinShun"_s, u"Theme"_s);
        QVERIFY(theme);
        QCOMPARE(SystemTheme::nativeLook().value(u"style"_s).toString(), u"fluent"_s);
        SystemTheme::setUiStyle(style);
        QCoreApplication::processEvents();
        told = 0;
        SystemTheme::setUiStyle(style == u"fluent" ? u"brand"_s : u"fluent"_s);
        SystemTheme::setUiStyle(style); // one change and back: told once at most, after the loop turns
        QVERIFY(told == 0);
        QCoreApplication::processEvents();
        QVERIFY(told <= 1);

        const QVariantMap look = SystemTheme::nativeLook();
        QCOMPARE(look.value(u"style"_s).toString(), style);
        QCOMPARE(look.value(u"dark"_s).toBool(), dark);
        QCOMPARE(look.value(u"rounded"_s).toBool(), round);
        for (const char* radius : {"cardRadius", "controlRadius", "menuRadius", "menuItemRadius"}) {
            const qreal value = SystemTheme::nativeReal(radius, -1);
            QVERIFY2(value >= 0, radius);
            if (!round)
                QVERIFY2(value == 0, radius);
        }
        const auto rgb = [](const char* name) { return SystemTheme::nativeColor(name, QColor()).name(QColor::HexArgb); };
        for (const char* name : {"background", "windowEdge", "text", "tagFill", "menuBackground", "menuHover", "accentFill",
                 "accentText", "textSelection", "controlBorder"})
            QVERIFY2(SystemTheme::nativeColor(name, QColor()).isValid(), name);
        if (style == u"fluent") {
            QCOMPARE(rgb("background"), dark ? u"#ff202020"_s : u"#fff9f9f9"_s);
            QCOMPARE(rgb("windowEdge"), dark ? u"#ff6a6a6a"_s : u"#ffb4b4b4"_s);
            QCOMPARE(rgb("text"), dark ? u"#fff3f3f3"_s : u"#ff1b1b1b"_s);
            QCOMPARE(rgb("tagFill"), dark ? u"#12ffffff"_s : u"#0d000000"_s);
            QCOMPARE(SystemTheme::nativeReal("menuItemRadius", -1), round ? 4.0 : 0.0);
            QCOMPARE(SystemTheme::nativeReal("controlRadius", -1), round ? 4.0 : 0.0);
            QCOMPARE(SystemTheme::nativeReal("menuRadius", -1), round ? 8.0 : 0.0);
            QCOMPARE(SystemTheme::nativeReal("menuPadding", -1), 4.0);
            QCOMPARE(SystemTheme::nativeColor("caret", Qt::red).alpha(), 0); // none of its own
        } else {
            // A menu window's corner is DWM's in every style.
            QCOMPARE(SystemTheme::nativeReal("menuRadius", -1), round ? 8.0 : 0.0);
            QCOMPARE(SystemTheme::nativeReal("menuItemRadius", -1), round ? 4.0 : 0.0);
            QVERIFY(SystemTheme::nativeColor("caret", QColor()).alpha() > 0);
        }
        const QJsonObject json = SystemTheme::nativeLookJson();
        QCOMPARE(json.value(u"background"_s).toString(), rgb("background"));
        QCOMPARE(json.value(u"rounded"_s).toBool(), round);
        if (const QString folder = qEnvironmentVariable("WINSHUN_NATIVE_LOOK_DUMP"); !folder.isEmpty()) {
            QVERIFY(QDir().mkpath(folder));
            QFile file(QDir(folder).filePath(QString::fromLatin1(QTest::currentDataTag()) + u".json"_s));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(QJsonDocument(json).toJson());
        }
        SystemTheme::setUiStyle(u"fluent"_s);
        SystemTheme::setRoundedCorners(true);
    }

    // The menu in each style, drawn off screen (traymenu::render): the
    // style's menu colours, its item radius and inset; a hover that would
    // hardly show on the menu (tactile's key face) gets the key's rim.
    void styledRows_data()
    {
        QTest::addColumn<QString>("style");
        QTest::addColumn<bool>("dark");
        QTest::addColumn<qreal>("scale");
        for (const char* style : {"fluent", "brand", "tactile", "liquid"}) {
            for (const bool dark : {false, true}) {
                for (const qreal scale : {1.0, 1.5})
                    QTest::addRow("%s-%s-%d", style, dark ? "dark" : "light", int(scale * 100))
                        << QString::fromLatin1(style) << dark << scale;
            }
        }
    }

    void styledRows()
    {
        QFETCH(QString, style);
        QFETCH(bool, dark);
        QFETCH(qreal, scale);
        QGuiApplication::styleHints()->setColorScheme(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
        SystemTheme::setUiStyle(style);
        QQmlEngine engine;
        QObject* theme = engine.singletonInstance<QObject*>(u"WinShun"_s, u"Theme"_s);
        QVERIFY(theme);
        const QImage image = traymenu::render(entries(false), theme, scale, 1);
        QVERIFY(!image.isNull());
        if (const QString folder = qEnvironmentVariable("WINSHUN_TRAY_EVIDENCE"); !folder.isEmpty()) {
            QVERIFY(QDir().mkpath(folder));
            QVERIFY(image.save(QDir(folder).filePath(QString::fromLatin1(QTest::currentDataTag()) + u".png"_s)));
        }
        const QColor background = theme->property("menuBackground").value<QColor>();
        const QColor hover = theme->property("menuHover").value<QColor>();
        const auto opaque = [&background](const QColor& c) {
            const double t = c.alphaF();
            return QColor::fromRgbF(float(c.redF() * t + background.redF() * (1 - t)),
                float(c.greenF() * t + background.greenF() * (1 - t)), float(c.blueF() * t + background.blueF() * (1 - t)));
        };
        const auto similar = [](const QColor& a, const QColor& b) {
            return std::abs(a.red() - b.red()) <= 2 && std::abs(a.green() - b.green()) <= 2 && std::abs(a.blue() - b.blue()) <= 2;
        };
        // Row 2 (剪贴板历史) is highlighted: 6 px padding, then a row.
        const int top = qRound(6 * scale), row = qRound(rowHeight(theme) * scale);
        const int middle = top + row + row / 2;
        QVERIFY2(similar(image.pixelColor(1, middle), background), "the menu's own background left of the hover");
        const int inset = qRound(theme->property("menuPadding").toReal() * scale);
        QVERIFY2(similar(image.pixelColor(inset + qRound(2 * scale) + 1, middle), opaque(hover)), "the hover's fill");
        QVERIFY2(similar(image.pixelColor(inset - 2, middle), background), "the hover starts at menuPadding");
        SystemTheme::setUiStyle(u"fluent"_s);
    }

    // The words as large as in Win顺's QML menus at every 界面大小 (never the
    // caption's size, which read as small beside them and Windows' own menus),
    // the rows as much higher: 10 rows, a line of information, 3 separators
    // and the padding above and below.
    void textSize_data()
    {
        QTest::addColumn<QString>("size");
        QTest::addColumn<int>("text");
        QTest::addColumn<int>("row");
        QTest::addColumn<int>("info");
        QTest::newRow("dense") << u"dense"_s << 14 << 28 << 26;
        QTest::newRow("compact") << u"compact"_s << 14 << 28 << 26;
        QTest::newRow("standard") << u"standard"_s << 16 << 30 << 26;
        QTest::newRow("roomy") << u"roomy"_s << 18 << 32 << 28;
    }

    void textSize()
    {
        QFETCH(QString, size);
        QFETCH(int, text);
        QFETCH(int, row);
        QFETCH(int, info);
        SystemTheme::setUiSize(size);
        const auto restore = qScopeGuard([] { SystemTheme::setUiSize(u"standard"_s); });
        QQmlEngine engine;
        QObject* theme = engine.singletonInstance<QObject*>(u"WinShun"_s, u"Theme"_s);
        QVERIFY(theme);
        QCOMPARE(theme->property("menuTextSize").toInt(), text);
        for (const qreal scale : {1.0, 1.5}) {
            const QImage image = traymenu::render(entries(false), theme, scale);
            QCOMPARE(image.height(), // each row on whole device pixels
                2 * qRound(6 * scale) + 3 * qRound(7 * scale) + qRound(info * scale) + 10 * qRound(row * scale));            if (const QString folder = qEnvironmentVariable("WINSHUN_TRAY_EVIDENCE"); !folder.isEmpty()) {
                QVERIFY(QDir().mkpath(folder));
                QVERIFY(image.save(QDir(folder).filePath(u"size-%1-%2.png"_s.arg(size).arg(int(scale * 100)))));
            }
        }
    }

    // The delayed capture's countdown as the capture plugin makes it: the
    // style's accentFill and menuRadius (0 in the 直角 setting).
    void countdown_data() { nativeLook_data(); }

    void countdown()
    {
        QFETCH(QString, style);
        QFETCH(bool, dark);
        QFETCH(bool, round);
        QGuiApplication::styleHints()->setColorScheme(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
        SystemTheme::setRoundedCorners(round);
        SystemTheme::setUiStyle(style);
        QQmlEngine engine;
        QVERIFY(engine.singletonInstance<QObject*>(u"WinShun"_s, u"Theme"_s));
        const QColor fill = SystemTheme::nativeColor("accentFill", QColor());
        const qreal radius = SystemTheme::nativeReal("menuRadius", -1);
        QVERIFY(fill.isValid() && radius >= 0);
        for (const double dpr : {1.0, 1.5}) {
            const QImage image = capture::CountdownWindow::picture(3, fill, radius, dpr);
            QCOMPARE(image.pixelColor(0, 0).alpha(), round ? 0 : 255); // the corner
            const QColor middle = image.pixelColor(image.width() - 4, image.height() / 2);
            QCOMPARE(middle.rgb(), fill.rgb());
            if (const QString folder = qEnvironmentVariable("WINSHUN_TRAY_EVIDENCE"); !folder.isEmpty())
                QVERIFY(image.save(QDir(folder).filePath(u"countdown-%1-%2.png"_s.arg(QString::fromLatin1(QTest::currentDataTag())).arg(int(dpr * 100)))));
        }
        SystemTheme::setUiStyle(u"fluent"_s);
        SystemTheme::setRoundedCorners(true);
    }

    void cleanupTestCase()
    {
        if (SUCCEEDED(m_com))
            ::CoUninitialize();
    }
};

QTEST_MAIN(TrayMenuTest)
#include "tst_traymenu.moc"
