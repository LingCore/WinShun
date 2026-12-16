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

    void cleanupTestCase()
    {
        if (SUCCEEDED(m_com))
            ::CoUninitialize();
    }
};

QTEST_MAIN(TrayMenuTest)
#include "tst_traymenu.moc"
