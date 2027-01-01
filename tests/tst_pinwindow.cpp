// The pin window's text pick (GitHub #258): the pill that says what to do
// stays while the words are being read, then fades off the picture so it
// does not sit on the bottom line of what one wants to pick; a pick brings
// it back for a moment. And its key card (GitHub #343, PinKeyCard): the
// rows, when it shows, where, its picture, and what the pin tells about it.
// And the shadow round it.
#include "Geometry.h"
#include "PinKeyCard.h"
#include "PinPill.h"
#include "PinWindow.h"
#include "AnnotationFormat.h"
#include "RoundedCorners.h"

#include <QElapsedTimer>
#include <QGuiApplication>
#include <QImage>
#include <QScopeGuard>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>

using namespace ws::capture;
using namespace Qt::StringLiterals;

namespace {

// TrackPopupMenuEx runs its own message loop. Deliver the scan result there,
// then wait another turn to see whether the menu survived it (#877).
thread_local std::function<void()> menuTick;

void CALLBACK tickInMenu(HWND, UINT, UINT_PTR, DWORD)
{
    if (menuTick)
        menuTick();
}

} // namespace

class TestPinWindow : public QObject {
    Q_OBJECT

private slots:

    void translatedTextDrag()
    {
        QImage image(360, 150, QImage::Format_RGB32);
        image.fill(Qt::white);
        QPoint cursor;
        PinWindow::Host host;
        host.cursor = [&] { return cursor; };
        PinWindow pin(image, {90, 90}, std::move(host));
        pin.setAutoOcr(true);
        TranslatedBlock block;
        block.box = block.cover = block.drawArea = QRect(80, 50, 200, 40);
        block.translated = block.display = u"截图翻译文字"_s;
        block.fontPx = 20;
        block.flags = Qt::AlignCenter;
        const TranslatedLayout layout {image.size(), QGuiApplication::font().family(), {block}};
        QVERIFY(pin.setTranslationLayout(layout, u"zh"_s, {}, pin.revision()));
        const QPoint origin = pin.pictureRect().topLeft();
        const QRectF line = pin.recognizedLines().first().quad.boundingRect();
        const int span = qRound(line.width() / 3);
        for (int direction : {1, -1}) {
            cursor = origin + line.center().toPoint() - QPoint(direction * span / 2, 0);
            ::SendMessageW(pin.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, 0);
            cursor.rx() += direction * span;
            ::SendMessageW(pin.hwnd(), WM_MOUSEMOVE, MK_LBUTTON, 0);
            ::SendMessageW(pin.hwnd(), WM_LBUTTONUP, 0, 0);
            QCOMPARE(pin.pickedText(), u"翻译"_s);
        }
    }

    void dragToMarkAndUndo()
    {
        QImage base(360, 150, QImage::Format_RGB32);
        base.fill(Qt::white);
        QPoint cursor;
        PinWindow::Host host;
        host.cursor = [&] { return cursor; };
        PinWindow pin(base, {90, 90}, std::move(host));
        RedactLine line;
        line.text = u"ABCDEFGHIJ"_s;
        line.quad = QPolygonF(QRectF(80, 60, 200, 20));
        for (int i = 0; i < 10; ++i)
            line.chars.append({i, (i + 0.5f) / 10});
        pin.setAutoOcr(true);
        pin.setRecognizedLines({line});
        BYTE keys[256] {};
        QVERIFY(::GetKeyboardState(keys));
        const auto restoreKeys = qScopeGuard([&keys] { ::SetKeyboardState(keys); });
        BYTE held[256] {};
        QVERIFY(::SetKeyboardState(held));
        cursor = pin.pictureRect().topLeft() + QPoint(122, 70);
        ::SendMessageW(pin.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, 0);
        cursor.rx() += 76;
        ::SendMessageW(pin.hwnd(), WM_MOUSEMOVE, MK_LBUTTON, 0);
        ::SendMessageW(pin.hwnd(), WM_LBUTTONUP, 0, 0);
        QCOMPARE(pin.pickedText(), u"CDEF"_s);
        QVERIFY(pin.markPickedText(PinWindow::TextMark::Highlight));
        const auto marked = pin.image();
        const auto editable = pin.editingProject();
        QCOMPARE(editable.base, base);
        QCOMPARE(editable.doc.items.size(), 1);
        QCOMPARE(marked.pixel(85, 70), base.pixel(85, 70));
        QVERIFY(marked.pixel(160, 70) != base.pixel(160, 70));
        QCOMPARE(marked.pixel(270, 70), base.pixel(270, 70));
        held[VK_CONTROL] = 0x80;
        QVERIFY(::SetKeyboardState(held));
        ::SendMessageW(pin.hwnd(), WM_KEYDOWN, 'Z', 0);
        QCOMPARE(pin.image(), base);
        ::SendMessageW(pin.hwnd(), WM_KEYDOWN, 'Y', 0);
        QCOMPARE(pin.image(), marked);
        pin.flip(true);
        QCOMPARE(pin.image(), flippedImage(marked, true));
        QVERIFY(!pin.canUndoTextMark());
    }

    void marksOnPickedText()
    {
        QImage image(320, 160, QImage::Format_RGB32);
        image.fill(Qt::white);
        PinWindow pin(image, QPoint(40, 40), {});
        RedactLine line;
        line.text = u"Words"_s;
        line.quad = QPolygonF(QRectF(20, 20, 100, 20));
        RedactLine second = line;
        second.quad.translate(0, 40);
        pin.setRecognizedLines({line, second});
        using Mark = PinWindow::TextMark;
        QVERIFY(!pin.markPickedText(Mark::Highlight));
        for (auto style : {Mark::Highlight, Mark::Underline, Mark::Wave}) {
            pin.selectAllText();
            const int before = pin.revision();
            QVERIFY(pin.markPickedText(style));
            QVERIFY(pin.revision() > before);
            QVERIFY(!pin.hasPickedText());
            QVERIFY(pin.hasRecognizedLines());
            const QImage marked = pin.image();
            QCOMPARE(marked.pixel(5, 5), qRgb(255, 255, 255));
            QCOMPARE(marked.pixel(50, 30) != image.pixel(50, 30), style == Mark::Highlight);
            QCOMPARE(marked.pixel(50, 70), marked.pixel(50, 30));
            QVERIFY(marked.copy(20, 35, 100, 8) != image.copy(20, 35, 100, 8));
            QCOMPARE(marked.copy(20, 35, 100, 8), marked.copy(20, 75, 100, 8));
            if (style != Mark::Highlight)
                QCOMPARE(marked.copy(24, 35, 1, 8) == marked.copy(27, 35, 1, 8), style == Mark::Underline);
            pin.undoTextMark();
            QCOMPARE(pin.image(), image); // one undo covers both lines
            pin.undoTextMark(true);
            QCOMPARE(pin.image(), marked);
            pin.undoTextMark();
        }
        QImage base(400, 240, QImage::Format_RGB32);
        base.fill(Qt::white);
        annot::Document doc;
        doc.canvas = base.size();
        doc.crop = QRect(QPoint(50, 60), image.size());
        pin.setProject(annot::writeProject(doc, base));
        pin.selectAllText();
        QVERIFY(pin.markPickedText(Mark::Highlight));
        const auto project = annot::readProject(pin.project(), nullptr);
        QVERIFY(project);
        QCOMPARE(project->doc.items.size(), 2);
        QCOMPARE(annot::itemBox(project->doc.items.front()).topLeft(), QPoint(70, 80));
        const auto marked = pin.image();
        pin.collapse(PinForm::Tile);
        QCOMPARE(pin.image(), marked);
        pin.expand();
        QCOMPARE(pin.image(), marked);
        QImage translation(image.size(), QImage::Format_RGB32);
        translation.fill(Qt::lightGray);
        QVERIFY(pin.setTranslation(translation, u"Translated"_s, pin.revision()));
        QCOMPARE(pin.image(), translation);
        pin.showOtherSide();
        QCOMPARE(pin.image(), marked);
        pin.setPicture(image, {});
        QVERIFY(!pin.canUndoTextMark());
        QCOMPARE(pin.image(), image);
    }

    void translationMenuStaysAbovePin()
    {
        QImage image(360, 150, QImage::Format_RGB32);
        image.fill(Qt::white);
        const HMENU menu = ::CreatePopupMenu();
        QVERIFY(menu);
        const auto destroy = qScopeGuard([menu] { ::DestroyMenu(menu); });
        QVERIFY(::AppendMenuW(menu, MF_STRING, 1, L"Copy"));
        PinWindow::Host host;
        host.cursor = [] { return QPoint(220, 160); };
        host.menu = [&](PinWindow* owner, POINT at) {
            ::TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
                at.x, at.y, owner->hwnd(), nullptr);
        };
        PinWindow pin(image, {90, 90}, std::move(host));
        TranslatedBlock block;
        block.box = block.cover = block.drawArea = QRect(80, 50, 200, 40);
        block.translated = block.display = u"Translation"_s;
        const TranslatedLayout layout {image.size(), QGuiApplication::font().family(), {block}};
        QVERIFY(pin.setTranslationLayout(layout, u"en"_s, {}, pin.revision()));
        const auto menuAbovePin = [&] {
            for (HWND w = ::GetWindow(pin.hwnd(), GW_HWNDPREV); w; w = ::GetWindow(w, GW_HWNDPREV)) {
                if (::GetWindowThreadProcessId(w, nullptr) != ::GetCurrentThreadId())
                    continue;
                MENUBARINFO info {sizeof info};
                if (::GetMenuBarInfo(w, OBJID_CLIENT, 0, &info) && info.hMenu == menu)
                    return true;
            }
            return false;
        };
        bool before = false;
        bool above = false;
        menuTick = [&] {
            before = menuAbovePin();
            // An arriving hover can show a topmost owned window during the menu loop.
            ::SendMessageW(pin.hwnd(), WM_MOUSEMOVE, 0, 0);
            above = menuAbovePin();
            ::EndMenu();
        };
        const UINT_PTR timer = ::SetTimer(nullptr, 0, 80, tickInMenu);
        const auto stop = qScopeGuard([timer] {
            ::KillTimer(nullptr, timer);
            menuTick = {};
        });
        QVERIFY(timer);
        ::SendMessageW(pin.hwnd(), WM_CONTEXTMENU, reinterpret_cast<WPARAM>(pin.hwnd()), MAKELPARAM(220, 160));
        QVERIFY(before);
        QVERIFY(above);
    }

    void autoOcrKeepsMenuOpen()
    {
        QImage image(320, 180, QImage::Format_RGB32);
        image.fill(Qt::white);
        std::function<void(QList<RedactLine>)> reply;
        QString copied;
        PinWindow::Host host;
        host.copyText = [&](const QString& text) { copied = text; };
        host.readLines = [&](const QImage&, double, std::function<void(QList<RedactLine>)> done,
                             std::shared_ptr<const std::atomic<bool>>) { reply = std::move(done); };
        const HMENU menu = ::CreatePopupMenu();
        QVERIFY(menu);
        const auto destroy = qScopeGuard([menu] { ::DestroyMenu(menu); });
        QVERIFY(::AppendMenuW(menu, MF_STRING, 1, L"Copy"));
        int chosen = 0;
        host.menu = [&](PinWindow* owner, POINT at) {
            chosen = ::TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
                at.x, at.y, owner->hwnd(), nullptr);
        };
        PinWindow pin(image, QPoint(40, 40), std::move(host));
        pin.setAutoOcr(true);
        QVERIFY(reply);
        QVERIFY(pin.autoOcrPending());
        int ticks = 0;
        menuTick = [&] {
            if (++ticks == 1) {
                RedactLine line;
                line.text = u"sample"_s;
                line.quad = QPolygonF(QRectF(10, 10, 80, 20));
                reply({line});
            } else if (ticks == 2) {
                // Only our fixture receives these, even on a shared desktop.
                ::PostMessageW(pin.hwnd(), WM_KEYDOWN, VK_DOWN, 1);
                ::PostMessageW(pin.hwnd(), WM_KEYDOWN, VK_RETURN, 1);
            } else {
                ::EndMenu(); // bound a failure to select
            }
        };
        const UINT_PTR timer = ::SetTimer(nullptr, 0, 80, tickInMenu);
        const auto stop = qScopeGuard([timer] {
            ::KillTimer(nullptr, timer);
            menuTick = {};
        });
        QVERIFY(timer);
        ::SendMessageW(pin.hwnd(), WM_CONTEXTMENU, reinterpret_cast<WPARAM>(pin.hwnd()), MAKELPARAM(90, 90));
        QCOMPARE(chosen, 1);
        QVERIFY(!pin.autoOcrPending());
        QVERIFY(pin.hasRecognizedLines());
        QCOMPARE(pin.textHintAlpha(), 0);
        QVERIFY(pin.copyAllRecognizedText());
        QCOMPARE(copied, u"sample"_s);
    }

    // A pin stands off what is behind it whatever its colour: a black shadow
    // alone was nothing on a dark page (GitHub #821). Over white it darkens as
    // before, and nowhere does the shadow end in a line of its own.
    void pinShadowIsSeenOnAnyBackground()
    {
        const auto over = [](QRgb shade, int back) { return qRed(shade) + back * (255 - qAlpha(shade)) / 255; };
        for (const double dpr : {1.0, 1.25, 1.5, 1.75, 2.0}) {
            const PinFrame frame = pinFrame(dpr);
            QImage canvas(200, 160, QImage::Format_ARGB32_Premultiplied);
            canvas.fill(Qt::transparent);
            frame.paintShadow(canvas);
            const int y = canvas.height() / 2;
            const QRgb beside = canvas.pixel(frame.shadow - 1, y);
            for (const int dark : {0, 13, 30}) // black, GitHub's page, VS Code's
                QVERIFY2(over(beside, dark) - dark >= 40, qPrintable(u"%1 at %2"_s.arg(over(beside, dark)).arg(dpr)));
            QVERIFY2(255 - over(beside, 255) >= 40, qPrintable(u"%1 at %2"_s.arg(over(beside, 255)).arg(dpr)));
            int lightest = 0, darkest = 255; // a middle grey: glow and shadow must not cancel out
            for (int x = 0; x < frame.shadow; ++x) {
                lightest = std::max(lightest, over(canvas.pixel(x, y), 128));
                darkest = std::min(darkest, over(canvas.pixel(x, y), 128));
            }
            QVERIFY2(lightest - darkest >= 20, qPrintable(u"%1 to %2 at %3"_s.arg(darkest).arg(lightest).arg(dpr)));
            for (const int back : {0, 255}) {
                QVERIFY(std::abs(over(canvas.pixel(0, y), back) - back) <= 4);
                QVERIFY(std::abs(over(canvas.pixel(0, 0), back) - back) <= 4);
            }
            // The same on all four sides.
            QCOMPARE(canvas.pixel(canvas.width() - frame.shadow, y), beside);
            QCOMPARE(canvas.pixel(canvas.width() / 2, frame.shadow - 1), beside);
            QCOMPARE(canvas.pixel(canvas.width() / 2, canvas.height() - frame.shadow), beside);
        }
    }

    void roundedCornerRadiusDetection()
    {
        QImage opaque(120, 80, QImage::Format_RGB32);
        opaque.fill(qRgb(30, 120, 220));
        QCOMPARE(roundedCornerRadius(opaque), 0);

        for (const int r : {1, 2, 6, 12, 20, 32, 40}) {
            const QImage rounded = roundedCorners(opaque, r);
            QCOMPARE(roundedCornerRadius(rounded), r);
            QCOMPARE(roundedCornerRadius(pinPixels(rounded)), r);
        }

        QImage big(200, 160, QImage::Format_RGB32);
        big.fill(qRgb(10, 40, 90));
        QCOMPARE(roundedCornerRadius(pinPixels(roundedCorners(big, kMaxCornerRadius))), kMaxCornerRadius);

        QImage small(20, 14, QImage::Format_RGB32);
        small.fill(qRgb(90, 40, 10));
        QCOMPARE(roundedCornerRadius(pinPixels(roundedCorners(small, 20))), 7);

        // Transparent-background logo: not a rounded-corner box.
        QImage logo(64, 48, QImage::Format_ARGB32);
        logo.fill(Qt::transparent);
        for (int y = 8; y < 40; ++y) {
            for (int x = 8; x < 56; ++x)
                logo.setPixel(x, y, qRgba(200, 50, 50, 255));
        }
        QCOMPARE(roundedCornerRadius(pinPixels(logo)), 0);

        // A rounded rectangle with a transparent hole inside is see-through, not a solid rounded card.
        QImage holed = roundedCorners(opaque, 12);
        holed.setPixel(60, 40, qRgba(0, 0, 0, 0));
        QCOMPARE(roundedCornerRadius(pinPixels(holed)), 0);

        // Only top corners rounded: asymmetric, rejected.
        QImage half = roundedCorners(opaque, 12);
        for (int y = half.height() - 12; y < half.height(); ++y) {
            for (int x = 0; x < half.width(); ++x)
                half.setPixel(x, y, qRgba(30, 120, 220, 255));
        }
        QCOMPARE(roundedCornerRadius(pinPixels(half)), 0);
    }

    // A rounded-corner screenshot honours the border-and-shadow setting on
    // creation (unlike an arbitrary transparent-background PNG), and its
    // border and shadow follow the rounded corners.
    void roundedPinKeepsFrameAndFollowsCorners()
    {
        QImage base(120, 90, QImage::Format_RGB32);
        base.fill(qRgb(40, 130, 210));
        const QImage rounded = roundedCorners(base, 16);

        PinWindow framedPin(rounded, QPoint(80, 80), PinWindow::Host {}, std::nullopt, true);
        QVERIFY(framedPin.hwnd());
        QVERIFY(framedPin.framed());
        QVERIFY(framedPin.windowRect().width() > framedPin.pictureRect().width());
        QVERIFY(framedPin.windowRect().height() > framedPin.pictureRect().height());
        QCOMPARE(qAlpha(framedPin.image().pixel(0, 0)), 0);
        QCOMPARE(qAlpha(framedPin.image().pixel(60, 45)), 255);

        framedPin.setFramed(false);
        QVERIFY(!framedPin.framed());
        QCOMPARE(framedPin.windowRect(), framedPin.pictureRect());
        framedPin.setFramed(true);
        QVERIFY(framedPin.framed());
        QVERIFY(framedPin.windowRect().width() > framedPin.pictureRect().width());

        // Rotate, flip, and collapse/expand preserve rounded frame state.
        framedPin.rotate(true);
        QVERIFY(framedPin.framed());
        QCOMPARE(roundedCornerRadius(framedPin.image()), 16);
        framedPin.flip(true);
        QVERIFY(framedPin.framed());
        QCOMPARE(roundedCornerRadius(framedPin.image()), 16);
        framedPin.collapse(PinForm::Tile);
        framedPin.expand();
        QVERIFY(framedPin.framed());
        QCOMPARE(roundedCornerRadius(framedPin.image()), 16);

        PinWindow barePin(rounded, QPoint(80, 80), PinWindow::Host {}, std::nullopt, false);
        QVERIFY(barePin.hwnd());
        QVERIFY(!barePin.framed());
        QCOMPARE(barePin.windowRect(), barePin.pictureRect());

        // Arbitrary transparent PNG still starts bare even when framed = true.
        QImage logo(64, 48, QImage::Format_ARGB32);
        logo.fill(Qt::transparent);
        for (int y = 10; y < 38; ++y) {
            for (int x = 10; x < 54; ++x)
                logo.setPixel(x, y, qRgba(240, 80, 80, 255));
        }
        PinWindow logoPin(logo, QPoint(80, 80), PinWindow::Host {}, std::nullopt, true);
        QVERIFY(logoPin.hwnd());
        QVERIFY(!logoPin.framed());
        QCOMPARE(logoPin.windowRect(), logoPin.pictureRect());

        // Rounded frame geometry: shadow hugs the rounded arc, leaving the far
        // canvas corner transparent and placing the border on the rounded curve
        // rather than at the square bounding corner.
        const PinFrame frame = pinFrame(1.0);
        const int m = frame.margin();
        QImage canvas(120 + 2 * m, 90 + 2 * m, QImage::Format_ARGB32_Premultiplied);
        canvas.fill(Qt::transparent);
        const PinFrame::Corners corners {16.0, 16.0, 16.0, 16.0};
        const QColor borderColor(0xB4, 0xB4, 0xB4);
        frame.paintShadow(canvas, corners);
        frame.paintBorder(canvas, corners, borderColor);

        // Far corner of the canvas is outside the rounded shadow: completely clear.
        QCOMPARE(qAlpha(canvas.pixel(0, 0)), 0);
        // The square bounding corner (shadow, shadow) sits ~6.3 px outside the rounded arc:
        // only the faint outer shadow tail reaches it, never an opaque square border.
        QVERIFY(qAlpha(canvas.pixel(frame.shadow, frame.shadow)) < 20);
        // Straight side matches square shadow and border.
        const int midY = canvas.height() / 2;
        QVERIFY(qAlpha(canvas.pixel(frame.shadow - 1, midY)) > 40);
        QCOMPARE(canvas.pixel(frame.shadow, midY), borderColor.rgba());
        // Along the top-left corner diagonal, right on the outer arc (center at m+16, m+16, outerR=17):
        // distance from center to (cx - d, cy - d) is d*sqrt(2); outerR = 17 => d ≈ 12.02.
        const int c = m + 16;
        const int onBorder = c - 12; // d=12 -> radius 16.97 (inside outerR=17, on border)
        const int justOutside = c - 14; // d=14 -> radius 19.80 (in shadow, ~2.8 px outside border)
        QVERIFY(qAlpha(canvas.pixel(onBorder, onBorder)) >= 120);
        QVERIFY(qAlpha(canvas.pixel(justOutside, justOutside)) > 20);
        QVERIFY(qAlpha(canvas.pixel(justOutside, justOutside)) < 220);
    }

    // Which pictures a pin shows see-through (透明底的 PNG), and what the ones
    // that read it or collapse it get instead.
    void seeThroughPictures()
    {
        QImage opaque(40, 30, QImage::Format_RGB32);
        opaque.fill(qRgb(10, 20, 30));
        QCOMPARE(pinPixels(opaque).format(), QImage::Format_RGB32);
        // An alpha channel with nothing clear in it: an ordinary picture.
        QImage solid(40, 30, QImage::Format_ARGB32);
        solid.fill(qRgba(10, 20, 30, 255));
        QCOMPARE(pinPixels(solid).format(), QImage::Format_RGB32);
        QCOMPARE(pinPixels(solid).pixel(5, 5), qRgb(10, 20, 30));
        // Clear everywhere: alpha nobody filled in (a grab), its colours kept.
        QImage unfilled(40, 30, QImage::Format_ARGB32);
        unfilled.fill(qRgba(10, 20, 30, 0));
        QCOMPARE(pinPixels(unfilled).format(), QImage::Format_RGB32);
        QCOMPARE(pinPixels(unfilled).pixel(5, 5), qRgb(10, 20, 30));
        // Something drawn on nothing: see-through, whatever alpha format it came in.
        QImage logo(40, 30, QImage::Format_ARGB32);
        logo.fill(Qt::transparent);
        for (int y = 10; y < 20; ++y) {
            for (int x = 10; x < 30; ++x)
                logo.setPixel(x, y, qRgba(250, 250, 250, 255));
        }
        const QImage kept = pinPixels(logo);
        QCOMPARE(kept.format(), QImage::Format_ARGB32_Premultiplied);
        QCOMPARE(qAlpha(kept.pixel(0, 0)), 0);
        QCOMPARE(kept.pixel(15, 15), qRgba(250, 250, 250, 255));
        QCOMPARE(pinPixels(kept).format(), QImage::Format_ARGB32_Premultiplied);

        // On a page for the reader: dark under light ink, white under dark.
        const QImage lightOnDark = pinOnPage(kept);
        QCOMPARE(lightOnDark.format(), QImage::Format_RGB32);
        QCOMPARE(lightOnDark.pixel(0, 0), qRgb(0x20, 0x20, 0x20));
        QCOMPARE(lightOnDark.pixel(15, 15), qRgb(250, 250, 250));
        QImage ink = logo;
        for (int y = 10; y < 20; ++y) {
            for (int x = 10; x < 30; ++x)
                ink.setPixel(x, y, qRgba(20, 20, 20, 255));
        }
        QCOMPARE(pinOnPage(pinPixels(ink)).pixel(0, 0), qRgb(255, 255, 255));
        QCOMPARE(pinOnPage(opaque), opaque); // nothing to put a page under

        // On a checker for the tile: opaque, both squares there, the drawing on top.
        const QImage board = pinOnChecker(kept, 4);
        QCOMPARE(board.format(), QImage::Format_RGB32);
        QCOMPARE(board.pixel(0, 0), qRgb(0xD0, 0xD0, 0xD0));
        QCOMPARE(board.pixel(4, 0), qRgb(255, 255, 255));
        QCOMPARE(board.pixel(0, 4), qRgb(255, 255, 255));
        QCOMPARE(board.pixel(15, 15), qRgb(250, 250, 250));
    }

    // 复制全部文字 goes through Host::copyAllText when the owner has one (it may
    // join the lines); the lines picked by hand never do.
    void allTheWordsThroughTheOwner()
    {
        QImage image(320, 200, QImage::Format_RGB32);
        image.fill(Qt::white);
        RedactLine line;
        line.text = u"一行字"_s;
        line.quad = QPolygonF({QPointF(10, 10), QPointF(120, 10), QPointF(120, 34), QPointF(10, 34)});
        QStringList all, picked;
        PinWindow::Host host;
        host.copyText = [&](const QString& text) { picked.append(text); };
        host.copyAllText = [&](const QString& text) { all.append(text); };
        PinWindow pin(image, QPoint(140, 160), std::move(host));
        pin.setRecognizedLines({line});
        QVERIFY(pin.copyAllRecognizedText());
        QCOMPARE(all, QStringList {u"一行字"_s});
        QVERIFY(picked.isEmpty());
        pin.selectAllText();
        QVERIFY(pin.copyPickedText());
        QCOMPARE(picked, QStringList {u"一行字"_s});
        QCOMPARE(all.size(), 1);
    }

    // Auto-OCR on pin: quiet background scan, brief ready pill when text exists,
    // direct I-beam cursor (Alt overrides to move), Ctrl+A / Ctrl+C / T / Esc /
    // Shift+C instant cached copy, and cache lifecycle across rotate/collapse/Tab.
    void autoOcrDirectSelectionAndCache()
    {
        const DPI_AWARENESS_CONTEXT was = ::SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const auto restoreDpi = qScopeGuard([was] { ::SetThreadDpiAwarenessContext(was); });
        auto makeLine = [](const QString& text, QRectF box) {
            RedactLine l;
            l.text = text;
            l.quad = QPolygonF(box);
            l.quad.removeLast();
            for (int i = 0; i < text.size(); ++i)
                l.chars.append({i, static_cast<float>((i + 0.5) / text.size())});
            return l;
        };
        const QList<RedactLine> sample {
            makeLine(u"第一行"_s, QRectF(40, 40, 120, 24)),
            makeLine(u"第二行"_s, QRectF(40, 80, 120, 24)),
        };

        // 1. Quiet background scan; empty result shows no pill.
        {
            QImage img(320, 200, QImage::Format_RGB32);
            img.fill(Qt::white);
            std::function<void(QList<RedactLine>)> reply;
            PinWindow::Host host;
            host.readLines = [&](const QImage&, double, std::function<void(QList<RedactLine>)> done,
                                 std::shared_ptr<const std::atomic<bool>>) { reply = std::move(done); };
            PinWindow pin(img, QPoint(40, 40), std::move(host));
            pin.setAutoOcr(true);
            QVERIFY(reply);
            QCOMPARE(pin.textHintAlpha(), 0); // silent while scanning in background
            reply({});
            QVERIFY(pin.hasRecognizedLines());
            QCOMPARE(pin.recognizedLineCount(), 0);
            QCOMPARE(pin.textHintAlpha(), 0); // no pill when picture has no text
        }

        // 2. Auto-OCR with text: ready pill, cursor I-beam / Alt override, Ctrl+A, Ctrl+C, T, Esc, Shift+C, cache.
        {
            QPoint cursor;
            QImage img(400, 260, QImage::Format_RGB32);
            img.fill(Qt::white);
            int scans = 0;
            std::function<void(QList<RedactLine>)> reply;
            std::shared_ptr<const std::atomic<bool>> lastCancel;
            QString copiedText;
            bool copiedImage = false;
            bool closed = false;
            PinWindow::Host host;
            host.readLines = [&](const QImage&, double, std::function<void(QList<RedactLine>)> done,
                                 std::shared_ptr<const std::atomic<bool>> cancel) {
                ++scans;
                reply = std::move(done);
                lastCancel = std::move(cancel);
            };
            host.copyText = [&](const QString& text) { copiedText = text; };
            host.copy = [&](PinWindow*) { copiedImage = true; };
            host.closed = [&](PinWindow*) { closed = true; };
            host.cursor = [&] { return cursor; };
            PinWindow pin(img, {40, 40}, std::move(host));
            cursor = pin.pictureRect().topLeft() + QPoint(80, 52); // on the first line
            pin.setAutoOcr(true);
            QCOMPARE(scans, 1);
            QVERIFY(reply);
            reply(sample);
            QVERIFY(pin.hasRecognizedLines());
            QCOMPARE(pin.recognizedLineCount(), 2);
            QCOMPARE(pin.textHintAlpha(), 255);
            QCOMPARE(pin.textPillText(), u"已识别文字，可拖选"_s);

            // Cursor hit-test: I-beam on text, Move when Alt held.
            BYTE keys[256] {};
            QVERIFY(::GetKeyboardState(keys));
            BYTE held[256] {};
            std::copy(std::begin(keys), std::end(keys), std::begin(held));
            const auto restoreKeys = qScopeGuard([&keys] { ::SetKeyboardState(keys); });
            {
                held[VK_MENU] = 0;
                QVERIFY(::SetKeyboardState(held));
                QCOMPARE(::SendMessageW(pin.hwnd(), WM_SETCURSOR, reinterpret_cast<WPARAM>(pin.hwnd()),
                             MAKELPARAM(HTCLIENT, WM_MOUSEMOVE)),
                    LRESULT(TRUE)); // I-beam over recognized text
                held[VK_MENU] = 0x80; // Alt held: fall through to IDC_SIZEALL move cursor
                QVERIFY(::SetKeyboardState(held));
                QCOMPARE(::SendMessageW(pin.hwnd(), WM_SETCURSOR, reinterpret_cast<WPARAM>(pin.hwnd()),
                             MAKELPARAM(HTCLIENT, WM_MOUSEMOVE)),
                    LRESULT(FALSE));
                held[VK_MENU] = 0;
                QVERIFY(::SetKeyboardState(held));
            }

            // Only "none" leaves a double click to the text. It selects just the hit line, without copying.
            const auto doubleClick = [&] {
                ::SendMessageW(pin.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, 0);
                ::SendMessageW(pin.hwnd(), WM_LBUTTONUP, 0, 0);
                ::SendMessageW(pin.hwnd(), WM_LBUTTONDBLCLK, MK_LBUTTON, 0);
                ::SendMessageW(pin.hwnd(), WM_LBUTTONUP, 0, 0);
            };
            doubleClick();
            QVERIFY(!pin.hasPickedText());
            pin.setDoubleClick(PinDoubleClick::None);
            doubleClick();
            QCOMPARE(pin.pickedText(), u"第一行"_s);
            QVERIFY(copiedText.isEmpty());
            pin.setDoubleClick(PinDoubleClick::Reset);

            // Ctrl+A selects all text; Ctrl+C copies selected text (not image).
            held[VK_CONTROL] = 0x80;
            QVERIFY(::SetKeyboardState(held));
            ::SendMessageW(pin.hwnd(), WM_KEYDOWN, 'A', 0);
            QVERIFY(pin.hasPickedText());
            QCOMPARE(pin.pickedText(), u"第一行\n第二行"_s);
            QCOMPARE(pin.textPillText(), u"Ctrl+C 复制文字"_s);
            ::SendMessageW(pin.hwnd(), WM_KEYDOWN, 'C', 0);
            QCOMPARE(copiedText, u"第一行\n第二行"_s);
            QVERIFY(!copiedImage);
            QCOMPARE(pin.textPillText(), u"已复制选中文字"_s);

            // Pressing T while text is directly selected also copies selected text without entering box mode.
            copiedText.clear();
            held[VK_CONTROL] = 0;
            QVERIFY(::SetKeyboardState(held));
            ::SendMessageW(pin.hwnd(), WM_KEYDOWN, 'T', 0);
            QCOMPARE(copiedText, u"第一行\n第二行"_s);
            QVERIFY(!pin.textMode());

            // First Esc clears direct selection without closing the pin.
            ::SendMessageW(pin.hwnd(), WM_KEYDOWN, VK_ESCAPE, 0);
            QVERIFY(!pin.hasPickedText());
            QVERIFY(!closed && pin.hwnd());

            // Pressing T with nothing selected enters explicit box mode immediately (no re-OCR!).
            ::SendMessageW(pin.hwnd(), WM_KEYDOWN, 'T', 0);
            QVERIFY(pin.textMode());
            QCOMPARE(scans, 1);
            QCOMPARE(pin.textPillText(), u"拖选复制 · 双击复制整行 · Esc 退出"_s);
            cursor = pin.pictureRect().topLeft() + QPoint(80, 92);
            doubleClick();
            QCOMPARE(copiedText, u"第二行"_s);
            ::SendMessageW(pin.hwnd(), WM_KEYDOWN, VK_ESCAPE, 0);
            QVERIFY(!pin.textMode());
            QVERIFY(pin.hasRecognizedLines()); // cache survives endTextPick()

            // copyAllRecognizedText() copies instantly from cache without re-running OCR.
            copiedText.clear();
            QVERIFY(pin.copyAllRecognizedText());
            QCOMPARE(scans, 1);
            QCOMPARE(copiedText, u"第一行\n第二行"_s);
            QCOMPARE(pin.textPillText(), u"已复制全部文字"_s);

            // Collapse + expand preserves cached lines (no extra OCR).
            pin.collapse(PinForm::Tile);
            pin.expand();
            QVERIFY(pin.hasRecognizedLines());
            QCOMPARE(scans, 1);

            // Translation preserves original side's lines when flipping back with Tab.
            QImage translated(400, 260, QImage::Format_RGB32);
            translated.fill(Qt::yellow);
            QVERIFY(pin.setTranslation(translated, u"Line 1\nLine 2"_s, pin.revision()));
            QCOMPARE(scans, 2); // auto-OCR started for the translated side
            QVERIFY(lastCancel && !lastCancel->load());
            pin.showOtherSide(); // Tab back to original: cancels translated scan & restores original cache!
            QVERIFY(lastCancel->load());
            QVERIFY(pin.hasRecognizedLines());
            QCOMPARE(pin.recognizedLineCount(), 2);
            QCOMPARE(scans, 2);

            // Rotate invalidates cache and triggers a fresh scan; copyAll joins in-flight scan.
            pin.rotate(true);
            QVERIFY(!pin.hasRecognizedLines());
            QCOMPARE(scans, 3);
            copiedText.clear();
            QVERIFY(pin.copyAllRecognizedText());
            QCOMPARE(pin.textPillText(), u"识别文字中…"_s);
            reply({makeLine(u"旋转后"_s, QRectF(10, 10, 80, 20))});
            QCOMPARE(copiedText, u"旋转后"_s);
            QCOMPARE(pin.textPillText(), u"已复制全部文字"_s);

            // Second Esc (no selection, no text mode) closes the pin.
            ::SendMessageW(pin.hwnd(), WM_KEYDOWN, VK_ESCAPE, 0);
            QVERIFY(closed);
        }
    }

    // 截图翻译 (GitHub #191): the translation over the original, the original its other side.
    void translationAndItsOtherSide()
    {
        QImage original(320, 200, QImage::Format_RGB32);
        original.fill(Qt::white);
        QImage translated(320, 200, QImage::Format_RGB32);
        translated.fill(Qt::yellow);
        PinWindow pin(original, QPoint(40, 40), PinWindow::Host {});
        QVERIFY(pin.hwnd());
        QVERIFY(!pin.hasOtherSide() && !pin.translationShown());
        pin.showOtherSide(); // none: nothing
        QCOMPARE(pin.image(), original);
        pin.note(QStringLiteral("…"), true);

        const int revision = pin.revision();
        QVERIFY(!pin.setTranslation(translated.copy(0, 0, 100, 100), QStringLiteral("x"), revision)); // not this picture's size
        QVERIFY(!pin.setTranslation(translated, QStringLiteral("x"), revision + 1)); // not this picture any more
        QVERIFY(!pin.hasOtherSide());
        QVERIFY(pin.setTranslation(translated, QStringLiteral("words"), revision));
        QVERIFY(pin.hasOtherSide() && pin.translationShown());
        QCOMPARE(pin.image(), translated);
        QCOMPARE(pin.translatedWords(), QStringLiteral("words"));
        const QRect place = pin.pictureRect();
        pin.showOtherSide();
        QVERIFY(pin.hasOtherSide() && !pin.translationShown());
        QCOMPARE(pin.image(), original);
        QCOMPARE(pin.pictureRect(), place);
        ::SendMessageW(pin.hwnd(), WM_KEYDOWN, VK_TAB, 0); // Tab turns it over
        QVERIFY(pin.translationShown());
        QCOMPARE(pin.image(), translated);
        QCOMPARE(pin.revision(), revision); // turning it over is not another picture

        pin.flip(true); // another picture now: one side
        QVERIFY(!pin.hasOtherSide() && !pin.translationShown() && pin.translatedWords().isEmpty());
        QVERIFY(pin.revision() != revision);
        ::SendMessageW(pin.hwnd(), WM_KEYDOWN, VK_TAB, 0);
        QVERIFY(!pin.translationShown());
        QVERIFY(pin.setTranslation(translated, QStringLiteral("again"), pin.revision()));
        pin.rotate(true);
        QVERIFY(!pin.hasOtherSide());
        QVERIFY(pin.setTranslation(translated.transformed(QTransform().rotate(90)), QStringLiteral("again"), pin.revision()));
        pin.setPicture(original, {});
        QVERIFY(!pin.hasOtherSide());
    }

    // Copied words pinned (GitHub #388) are copied as words until edited: a picture then.
    void copiedWordsGoWithAnEdit()
    {
        QImage card(200, 60, QImage::Format_RGB32);
        card.fill(Qt::white);
        PinWindow pin(card, QPoint(40, 40), PinWindow::Host {});
        QVERIFY(pin.copiedText().isEmpty());
        pin.setCopiedText(QStringLiteral("原文"));
        pin.rotate(true); // still the words, turned
        QCOMPARE(pin.copiedText(), QStringLiteral("原文"));
        pin.setPicture(card, {});
        QVERIFY(pin.copiedText().isEmpty());
    }

    // PinWindow tracks historyId/sourcePath, preserves fullOrigin while collapsed,
    // and fires Host::closing before releasing pixels so PinHistory can snapshot it (#446, #427).
    void closingHookAndSourceMetadata()
    {
        QImage image(120, 80, QImage::Format_RGB32);
        image.fill(QColor(0x33, 0x66, 0x99));
        QImage imageAtClosing;
        QPoint originAtClosing;
        QString sourceAtClosing;
        quint64 historyIdAtClosing = 0;
        QStringList events;

        PinWindow::Host host;
        host.closing = [&](PinWindow* p) {
            events.append(u"closing"_s);
            imageAtClosing = p->image();
            originAtClosing = p->fullOrigin();
            sourceAtClosing = p->sourcePath();
            historyIdAtClosing = p->historyId();
        };
        host.closed = [&](PinWindow*) { events.append(u"closed"_s); };

        PinWindow pin(image, QPoint(140, 160), std::move(host));
        QVERIFY(pin.hwnd());
        pin.setHistoryId(77);
        pin.setSourcePath(u"C:\\pics\\a.png"_s);
        QCOMPARE(pin.historyId(), 77ULL);
        QCOMPARE(pin.sourcePath(), u"C:\\pics\\a.png"_s);
        QCOMPARE(pin.fullOrigin(), QPoint(140, 160));

        // Collapse to tile and verify fullOrigin still reports the uncollapsed location.
        pin.collapse(PinForm::Tile);
        QCOMPARE(pin.form(), PinForm::Tile);
        QCOMPARE(pin.fullOrigin(), QPoint(140, 160));

        // Exercise closing from the packed image. Each case runs in its own
        // process, so Qt must still be alive while the PNG writer finishes.
        QTRY_VERIFY(!pin.packed().isEmpty());
        pin.close();
        QCOMPARE(events, QStringList({u"closing"_s, u"closed"_s}));
        QCOMPARE(imageAtClosing.size(), QSize(120, 80));
        QCOMPARE(originAtClosing, QPoint(140, 160));
        QCOMPARE(sourceAtClosing, u"C:\\pics\\a.png"_s);
        QCOMPARE(historyIdAtClosing, 77ULL);
    }

    void longPictureDetectionAndInitialZoom()
    {
        const QSize room(1920, 1040);
        QCOMPARE(pinRoomSize(room), QSize(1728, 936));
        QVERIFY(!isLongPicture({800, 600}, room));
        QVERIFY(!isLongPicture({1920, 1080}, room));
        QVERIFY(!isLongPicture({4000, 3000}, room)); // normal 4K photo stays whole-fitted
        QCOMPARE(pinInitialZoom({4000, 3000}, room), fitZoom({4000, 3000}, room));

        // Vertical long screenshots open readable at width fit (up to 100%).
        QVERIFY(isLongPicture({800, 6000}, room));
        QCOMPARE(pinInitialZoom({800, 6000}, room), 1.0);
        QVERIFY(isLongPicture({2400, 12000}, room));
        QVERIFY(std::abs(pinInitialZoom({2400, 12000}, room) - (1920 * 0.9 / 2400)) < 1e-9);

        // Horizontal long screenshots open readable at height fit (up to 100%).
        QVERIFY(isLongPicture({8000, 600}, room));
        QCOMPARE(pinInitialZoom({8000, 600}, room), 1.0);
    }

    void pinViewportZoomAndScrollbars()
    {
        const QRect work(0, 0, 1920, 1040);
        const QSize limit = pinRoomSize(work.size()); // 1728 x 936
        const QSize longImg(800, 6000);
        QCOMPARE(pinViewportSize(longImg, limit), QSize(800, 936));
        QCOMPARE(pinMaxScroll(longImg, QSize(800, 936)), QPoint(0, 5064));
        QCOMPARE(clampPinScroll(QPoint(-50, 99999), longImg, QSize(800, 936)), QPoint(0, 5064));

        // Ordinary pin (within limit): zoomPinAbout matches zoomAbout exactly.
        const PinScrollState normal {{1000, 500}, {0, 0}, 1.0};
        const PinScrollState normalZoomed = zoomPinAbout(normal, {400, 300}, 2.0, {1100, 550}, limit, work);
        QCOMPARE(normalZoomed.origin, zoomAbout({1000, 500}, {1100, 550}, 1.0, 2.0));
        QCOMPARE(normalZoomed.scroll, QPoint(0, 0));

        // Scrollable long pin: zooming in keeps the pixel under the cursor fixed without moving Y origin off-screen.
        const PinScrollState scrolled {{300, 50}, {0, 2000}, 1.0};
        const QPoint cursor(700, 500);
        const PinScrollState in = zoomPinAbout(scrolled, longImg, 1.5, cursor, limit, work);
        QCOMPARE(in.origin.y(), 50);
        const double beforePy = (cursor.y() + 0.5 - scrolled.origin.y() + scrolled.scroll.y()) / scrolled.zoom;
        const double afterPy = (cursor.y() + 0.5 - in.origin.y() + in.scroll.y()) / in.zoom;
        QVERIFY(std::abs(beforePy - afterPy) <= 1.0);

        // Zooming all the way out to whole overview clears scroll to (0, 0).
        const PinScrollState out = zoomPinAbout(scrolled, longImg, 0.15, cursor, limit, work);
        QCOMPARE(out.scroll, QPoint(0, 0));

        // Viewport corner resize anchors opposite corner and clamps to content/work.
        const QRect start(300, 50, 800, 936);
        const QRect shorter = resizeViewportFromCorner(Corner::BottomRight, start, longImg, QPoint(950, 550), QSize(160, 160), work.size());
        QCOMPARE(shorter.topLeft(), start.topLeft());
        QCOMPARE(shorter.size(), QSize(650, 500));

        // Scrollbar geometry and thumb-to-scroll mapping.
        const auto bars = pinScrollbars(start, longImg, QPoint(0, 2532), 1.0);
        QCOMPARE(bars.size(), std::size_t(1));
        QVERIFY(!bars[0].horizontal);
        QVERIFY(start.contains(bars[0].track));
        QVERIFY(bars[0].track.contains(bars[0].thumb));
        QCOMPARE(pinScrollForThumb(bars[0], bars[0].track.top(), 5064, 0), 0);
        QCOMPARE(pinScrollForThumb(bars[0], bars[0].track.bottom() + 1, 5064, bars[0].thumb.height()), 5064);
    }

    // Long screenshots pinned via fitAbout open readable at 1:1 inside a capped
    // scrollable viewport, scroll via PageUp/PageDown/Home/End and scrollBy,
    // keep OCR coordinates aligned, preserve scroll across collapse/expand,
    // and list the scroll row in PinKeyCard.
    void longScreenshotPinOpensReadableAndScrolls()
    {
        const DPI_AWARENESS_CONTEXT was = ::SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const auto restoreDpi = qScopeGuard([was] { ::SetThreadDpiAwarenessContext(was); });

        QImage tall(600, 6000, QImage::Format_RGB32);
        tall.fill(Qt::white);
        const QPoint anchor(120, 80);
        PinWindow pin(tall, anchor, PinWindow::Host {}, anchor);
        QVERIFY(pin.hwnd());
        QVERIFY(pin.canScrollY());
        QVERIFY(!pin.canScrollX());
        QCOMPARE(pin.scrollOffset(), QPoint(0, 0));
        QVERIFY2(pin.zoom() >= 0.5, qPrintable(u"expected readable zoom, got %1"_s.arg(pin.zoom())));
        QVERIFY(pin.pictureRect().height() < tall.height());
        QCOMPARE(pin.hintAlpha(), 255); // opening scroll hint pill

        // PageDown / PageUp / End / Home
        ::SendMessageW(pin.hwnd(), WM_KEYDOWN, VK_NEXT, 0);
        const int afterPage = pin.scrollOffset().y();
        QVERIFY(afterPage > 0);
        QCOMPARE(pin.hintAlpha(), 0); // dismissed once user starts scrolling
        ::SendMessageW(pin.hwnd(), WM_KEYDOWN, VK_PRIOR, 0);
        QCOMPARE(pin.scrollOffset().y(), 0);
        ::SendMessageW(pin.hwnd(), WM_KEYDOWN, VK_END, 0);
        QCOMPARE(pin.scrollOffset().y(), pin.maxScroll().y());
        ::SendMessageW(pin.hwnd(), WM_KEYDOWN, VK_HOME, 0);
        QCOMPARE(pin.scrollOffset().y(), 0);

        // Collapse / expand preserves scroll offset.
        pin.scrollTo(QPoint(0, 900));
        QCOMPARE(pin.scrollOffset().y(), std::min(900, pin.maxScroll().y()));
        const QPoint keptScroll = pin.scrollOffset();
        pin.collapse(PinForm::Tile);
        QCOMPARE(pin.fullScroll(), keptScroll);
        QTRY_VERIFY(!pin.packed().isEmpty());
        pin.expand();
        QCOMPARE(pin.scrollOffset(), keptScroll);

        // OCR line near the scrolled region maps through scrollOffset correctly.
        RedactLine line;
        line.text = u"scrolled line"_s;
        line.quad = QPolygonF({QPointF(20, keptScroll.y() + 40), QPointF(240, keptScroll.y() + 40),
            QPointF(240, keptScroll.y() + 64), QPointF(20, keptScroll.y() + 64)});
        pin.setRecognizedLines({line});
        pin.selectAllText();
        QCOMPARE(pin.pickedText(), u"scrolled line"_s);

        // Horizontal long screenshot scrolls along X with PageDown / End / Home / WM_MOUSEHWHEEL.
        QImage wide(6000, 320, QImage::Format_RGB32);
        wide.fill(Qt::white);
        PinWindow hpin(wide, anchor, PinWindow::Host {}, anchor);
        QVERIFY(hpin.hwnd());
        QVERIFY(hpin.canScrollX());
        QVERIFY(!hpin.canScrollY());
        ::SendMessageW(hpin.hwnd(), WM_KEYDOWN, VK_NEXT, 0);
        QVERIFY(hpin.scrollOffset().x() > 0);
        ::SendMessageW(hpin.hwnd(), WM_KEYDOWN, VK_END, 0);
        QCOMPARE(hpin.scrollOffset().x(), hpin.maxScroll().x());
        ::SendMessageW(hpin.hwnd(), WM_KEYDOWN, VK_HOME, 0);
        QCOMPARE(hpin.scrollOffset().x(), 0);
        ::SendMessageW(hpin.hwnd(), WM_MOUSEHWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
        QVERIFY(hpin.scrollOffset().x() > 0);

        // Scrollbar drag and corner viewport resize + double-click reset.
        QPoint fakeCursor;
        PinWindow::Host dragHost;
        dragHost.cursor = [&] { return fakeCursor; };
        PinWindow dpin(tall, anchor, std::move(dragHost), anchor);
        QVERIFY(dpin.hwnd());
        const auto bars = pinScrollbars(dpin.pictureRect(), dpin.contentSize(), dpin.scrollOffset(), dpin.dpr());
        QCOMPARE(bars.size(), std::size_t(1));
        fakeCursor = bars[0].thumb.center();
        ::SendMessageW(dpin.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, 0);
        fakeCursor = QPoint(bars[0].thumb.center().x(), bars[0].track.bottom());
        ::SendMessageW(dpin.hwnd(), WM_MOUSEMOVE, MK_LBUTTON, 0);
        ::SendMessageW(dpin.hwnd(), WM_LBUTTONUP, 0, 0);
        QVERIFY(dpin.scrollOffset().y() > dpin.maxScroll().y() / 2);

        const QRect beforeResize = dpin.pictureRect();
        fakeCursor = beforeResize.bottomRight();
        ::SendMessageW(dpin.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, 0);
        fakeCursor = QPoint(beforeResize.right() - 80, beforeResize.bottom() - 120);
        ::SendMessageW(dpin.hwnd(), WM_MOUSEMOVE, MK_LBUTTON, 0);
        ::SendMessageW(dpin.hwnd(), WM_LBUTTONUP, 0, 0);
        QCOMPARE(dpin.pictureRect().topLeft(), beforeResize.topLeft());
        QVERIFY(dpin.pictureRect().height() < beforeResize.height());
        fakeCursor = dpin.pictureRect().center();
        ::SendMessageW(dpin.hwnd(), WM_LBUTTONDBLCLK, 0, 0);
        QCOMPARE(dpin.pictureRect().size(), beforeResize.size());
        QCOMPARE(dpin.scrollOffset(), QPoint(0, 0));

        // Ultra-tall screenshot (1000 x 30000): stays bounded to viewport even when zoomed to 200%,
        // keeping DIB size small and scrolling fast.
        QImage ultra(1000, 30000, QImage::Format_RGB32);
        ultra.fill(Qt::darkGray);
        PinWindow upin(ultra, anchor, PinWindow::Host {}, anchor);
        QVERIFY(upin.hwnd());
        QVERIFY(upin.pictureRect().height() <= 1600);
        ::SendMessageW(upin.hwnd(), WM_KEYDOWN, VK_OEM_PLUS, 0);
        QVERIFY(upin.zoom() > 1.0);
        QVERIFY(upin.pictureRect().height() <= 1600);
        QElapsedTimer timer;
        timer.start();
        for (int i = 0; i < 40; ++i)
            upin.scrollBy(QPoint(0, 120));
        const qint64 elapsedMs = timer.elapsed();
        qInfo() << "Ultra-tall pin (1000x30000 @" << int(std::lround(upin.zoom() * 100)) << "%) 40 scroll frames:" << elapsedMs << "ms, viewport" << upin.pictureRect().size();
        QVERIFY(upin.scrollOffset().y() > 0);

        // Key card adds the pan and scroll rows only when scrollable.
        const CaptureKeys keys;
        const auto normalRows = pinKeyRows(keys, false, false, false, false, false);
        const auto scrollRows = pinKeyRows(keys, false, false, false, false, true);
        QCOMPARE(scrollRows.size(), normalRows.size() + 2);
    }

    // A regular large picture (e.g. 2600x1500 on a 1080p screen) opens fitted
    // without scrollbars; zooming it past the viewport cap enters scrollable
    // mode and shows the scroll hint once (#928).
    void largePictureZoomShowsScrollHintOnce()
    {
        const DPI_AWARENESS_CONTEXT was = ::SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const auto restoreDpi = qScopeGuard([was] { ::SetThreadDpiAwarenessContext(was); });

        QImage big(3200, 2000, QImage::Format_RGB32);
        big.fill(QColor(10, 21, 32));
        const QPoint anchor(200, 200);
        PinWindow pin(big, anchor, PinWindow::Host {}, anchor);
        QVERIFY(pin.hwnd());
        QVERIFY(!pin.canScroll());

        // Zoom in until the zoomed picture exceeds the viewport.
        for (int i = 0; i < 10 && !pin.canScroll(); ++i)
            ::SendMessageW(pin.hwnd(), WM_KEYDOWN, VK_OEM_PLUS, 0);
        QVERIFY(pin.canScroll());
        QCOMPARE(pin.hintAlpha(), 255);
        QVERIFY2(pin.hintText().contains(u"Alt+"_s) && pin.hintText().contains(u"Shift+"_s),
            qPrintable(u"expected scroll hint on first zoom overflow, got: %1"_s.arg(pin.hintText())));

        // Further zoom steps show the compact percentage again.
        ::SendMessageW(pin.hwnd(), WM_KEYDOWN, VK_OEM_PLUS, 0);
        QVERIFY2(!pin.hintText().contains(u"Alt+"_s) && pin.hintText().endsWith(u'%'),
            qPrintable(u"expected compact zoom percent after hint shown once, got: %1"_s.arg(pin.hintText())));
    }

    // Middle-button drag and Shift+left-button drag pan a zoomed scrollable pin
    // in 2D without moving the window or collapsing to a tile, while plain left
    // drag still moves the window and a stationary middle click still collapses (#928).
    void middleAndShiftDragPanScrollablePin()
    {
        const DPI_AWARENESS_CONTEXT was = ::SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const auto restoreDpi = qScopeGuard([was] { ::SetThreadDpiAwarenessContext(was); });

        QPoint fakeCursor(300, 300);
        PinWindow::Host host;
        host.cursor = [&] { return fakeCursor; };

        QImage big(3600, 2400, QImage::Format_RGB32);
        big.fill(QColor(15, 25, 35));
        const QPoint anchor(150, 120);
        PinWindow pin(big, anchor, std::move(host), anchor);
        QVERIFY(pin.hwnd());
        QVERIFY(!pin.canScroll());

        // Zoom until both X and Y can scroll.
        for (int i = 0; i < 12 && !(pin.canScrollX() && pin.canScrollY()); ++i)
            ::SendMessageW(pin.hwnd(), WM_KEYDOWN, VK_OEM_PLUS, 0);
        QVERIFY(pin.canScrollX() && pin.canScrollY());
        pin.scrollTo(QPoint(120, 120));
        const QPoint originBefore = pin.pictureRect().topLeft();
        const QPoint scrollBefore = pin.scrollOffset();

        // Middle-button drag pans content (dragging pointer left/up increases scroll).
        fakeCursor = pin.pictureRect().center();
        ::SendMessageW(pin.hwnd(), WM_MBUTTONDOWN, MK_MBUTTON, 0);
        fakeCursor += QPoint(-60, -45);
        ::SendMessageW(pin.hwnd(), WM_MOUSEMOVE, MK_MBUTTON, 0);
        ::SendMessageW(pin.hwnd(), WM_MBUTTONUP, 0, 0);
        QCOMPARE(pin.form(), PinForm::Full); // drag did NOT collapse to tile
        QCOMPARE(pin.pictureRect().topLeft(), originBefore); // window did NOT move
        QVERIFY2(pin.scrollOffset().x() > scrollBefore.x() && pin.scrollOffset().y() > scrollBefore.y(),
            qPrintable(u"expected middle drag to pan scroll from (%1,%2), got (%3,%4)"_s
                           .arg(scrollBefore.x())
                           .arg(scrollBefore.y())
                           .arg(pin.scrollOffset().x())
                           .arg(pin.scrollOffset().y())));

        // Shift+left-button drag also pans content without moving the window.
        const QPoint scrollMid = pin.scrollOffset();
        fakeCursor = pin.pictureRect().center();
        ::SendMessageW(pin.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON | MK_SHIFT, 0);
        fakeCursor += QPoint(40, 30);
        ::SendMessageW(pin.hwnd(), WM_MOUSEMOVE, MK_LBUTTON | MK_SHIFT, 0);
        ::SendMessageW(pin.hwnd(), WM_LBUTTONUP, MK_SHIFT, 0);
        QCOMPARE(pin.pictureRect().topLeft(), originBefore);
        QVERIFY2(pin.scrollOffset().x() < scrollMid.x() && pin.scrollOffset().y() < scrollMid.y(),
            qPrintable(u"expected Shift+drag to pan back from (%1,%2), got (%3,%4)"_s
                           .arg(scrollMid.x())
                           .arg(scrollMid.y())
                           .arg(pin.scrollOffset().x())
                           .arg(pin.scrollOffset().y())));

        // Plain left-button drag still moves the pin window itself.
        const QPoint scrollAfterPan = pin.scrollOffset();
        fakeCursor = pin.pictureRect().center();
        ::SendMessageW(pin.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, 0);
        fakeCursor += QPoint(25, 20);
        ::SendMessageW(pin.hwnd(), WM_MOUSEMOVE, MK_LBUTTON, 0);
        ::SendMessageW(pin.hwnd(), WM_LBUTTONUP, 0, 0);
        QCOMPARE(pin.pictureRect().topLeft(), originBefore + QPoint(25, 20));
        QCOMPARE(pin.scrollOffset(), scrollAfterPan);

        // Stationary middle click still collapses to a tile.
        fakeCursor = pin.pictureRect().center();
        ::SendMessageW(pin.hwnd(), WM_MBUTTONDOWN, MK_MBUTTON, 0);
        ::SendMessageW(pin.hwnd(), WM_MBUTTONUP, 0, 0);
        QCOMPARE(pin.form(), PinForm::Tile);
    }

    // Cached OCR lines and translation blocks remember which OCR model produced
    // them so changing the OCR language invalidates stale results (#861).
    void translateAndRecognizedModelKey()
    {
        using namespace ws::capture;
        QImage pic(240, 120, QImage::Format_RGB32);
        pic.fill(Qt::white);

        QString currentModel = u"own-latin-1"_s;
        PinWindow::Host host;
        host.ocrAvailable = [] { return true; };
        host.ocrModelKey = [&] { return currentModel; };
        host.readLines = [](const QImage&, double, std::function<void(QList<RedactLine>)> done,
                             std::shared_ptr<const std::atomic<bool>>) {
            RedactLine line;
            line.text = u"CPU"_s;
            line.quad = QPolygonF(QRectF(10, 10, 60, 20));
            done({line});
        };

        PinWindow pin(pic, QPoint(40, 40), std::move(host));
        QVERIFY(pin.hwnd());
        pin.setAutoOcr(true);
        QTRY_VERIFY(pin.hasRecognizedLines());
        QCOMPARE(pin.recognizedModelKey(), u"own-latin-1"_s);

        TextBlock block;
        block.box = QRect(10, 10, 60, 20);
        block.text = u"CPU"_s;
        block.lineHeight = 20;
        block.lines = 1;
        QVERIFY(pin.setTranslationPending(pin.recognizedLines(), {block}, u"en"_s, u"正在翻译…"_s, pin.revision(), currentModel));
        QCOMPARE(pin.translateModelKey(), u"own-latin-1"_s);

        const auto preview = buildTranslatedLayout(pic, {block}, {u"Pro"_s}, QGuiApplication::font(), {true});
        QVERIFY(pin.setTranslationLayout(preview, u"en"_s, u"正在翻译…"_s, pin.revision()));
        QVERIFY(pin.translatedWords().isEmpty());
        pin.showOtherSide();
        QVERIFY(!pin.translationShown());
        QVERIFY(!pin.recognizedLines().isEmpty());
        QCOMPARE(pin.recognizedLines().first().text, u"CPU"_s);
        const TranslatedLayout layout = buildTranslatedLayout(pic, {block}, {u"Processor"_s}, QGuiApplication::font());
        QVERIFY(pin.setTranslationLayout(layout, u"en"_s, {}, pin.revision()));
        QCOMPARE(pin.translateModelKey(), u"own-latin-1"_s);
        // New snapshots and the final reply respect Tab while the model is working.
        QVERIFY(!pin.translationShown());
        QVERIFY(!pin.recognizedLines().isEmpty());
        QCOMPARE(pin.recognizedLines().first().text, u"CPU"_s);
        pin.showOtherSide();
        QVERIFY(pin.translationShown());
        QCOMPARE(pin.translatedWords(), u"Processor"_s);
        // Flipping back to Original keeps the original side's model key intact.
        pin.showOtherSide();
        QVERIFY(!pin.translationShown());
        QCOMPARE(pin.recognizedModelKey(), u"own-latin-1"_s);

        // Editing/transforming the pin clears translateModelKey and re-scans under the new model.
        currentModel = u"ppocr-v6-tiny"_s;
        pin.flip(true);
        QVERIFY(pin.translateModelKey().isEmpty());
        QTRY_COMPARE(pin.recognizedModelKey(), u"ppocr-v6-tiny"_s);
    }

};

QTEST_MAIN(TestPinWindow)
#include "tst_pinwindow.moc"
