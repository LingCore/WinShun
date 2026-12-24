// The screen capture's pure parts (src/capture): the geometry (Qt's buffer
// scale, edges and handles, nudges, where the toolbar goes, what a click
// picks), the file names, the HDR tone mapping and HDR file, the PrtScn
// value kept, and the session's state machine driven with physical pixels,
// without windows (but for the capture exclusion's, fully transparent).
#include "AnnotationFormat.h"
#include "CaptureDiagnostics.h"
#include "CaptureExclusion.h"
#include "CaptureHistory.h"
#include "CaptureSession.h"
#include "Geometry.h"
#include "Grabber.h"
#include "Hdr.h"
#include "PrintScreen.h"
#include "RoundedCorners.h"
#include "ToolbarLayout.h"
#include "TranslateOverlay.h"
#include "WindowSnapshot.h"

#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHash>
#include <QMetaEnum>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>

#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

using namespace ws::capture;
using namespace Qt::StringLiterals;
using Microsoft::WRL::ComPtr;

namespace {

// A JPEG XR's pixels as half floats, RGBA (WIC); empty when it cannot be read.
std::vector<std::uint16_t> readJxr(const QString& path)
{
    const HRESULT init = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED); // a guiless test: none yet
    const auto uninit = qScopeGuard([init] {
        if (SUCCEEDED(init))
            ::CoUninitialize();
    });
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
        return {};
    ComPtr<IWICBitmapDecoder> decoder;
    const QString native = QDir::toNativeSeparators(path);
    if (FAILED(factory->CreateDecoderFromFilename(reinterpret_cast<const wchar_t*>(native.utf16()), nullptr, GENERIC_READ,
            WICDecodeMetadataCacheOnDemand, &decoder)))
        return {};
    ComPtr<IWICBitmapFrameDecode> frame;
    UINT width = 0;
    UINT height = 0;
    WICPixelFormatGUID format {};
    if (FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) || FAILED(frame->GetPixelFormat(&format))
        || !::IsEqualGUID(format, GUID_WICPixelFormat64bppRGBAHalf))
        return {};
    std::vector<std::uint16_t> pixels(std::size_t(width) * height * 4);
    if (FAILED(frame->CopyPixels(nullptr, width * 8, UINT(pixels.size() * 2), reinterpret_cast<BYTE*>(pixels.data()))))
        return {};
    return pixels;
}

} // namespace

namespace {

// One monitor of 1000 × 800 physical pixels at the virtual desktop's origin.
struct Rig {
    CaptureScreen screen {0};
    CaptureSession session;
    std::vector<QRect> tops;
    std::vector<std::vector<QRect>> children;

    explicit Rig(qreal dpr = 1.0)
    {
        screen.setGeometry(QRect(0, 0, 1000, 800), dpr, QSize(qRound(1000 / dpr), qRound(800 / dpr)));
        QImage image(1000, 800, QImage::Format_RGB32);
        image.fill(qRgb(0x12, 0x34, 0x56));
        image.setPixel(10, 10, qRgb(0xAB, 0xCD, 0xEF));
        screen.setImage(image);
    }
    void begin()
    {
        CaptureSession::Windows windows;
        windows.tops = tops;
        windows.children = [this](std::size_t i) { return i < children.size() ? children[i] : std::vector<QRect> {}; };
        session.begin({&screen}, std::move(windows));
    }
    void drag(QPoint from, QPoint to)
    {
        session.pointerMove(0, from);
        session.pointerPress(0, from, Qt::LeftButton);
        session.pointerMove(0, (from + to) / 2);
        session.pointerMove(0, to);
        session.pointerRelease(0, to, Qt::LeftButton);
    }
    void click(QPoint at)
    {
        session.pointerMove(0, at);
        session.pointerPress(0, at, Qt::LeftButton);
        session.pointerRelease(0, at, Qt::LeftButton);
    }
    // A second monitor to the right of the first, shorter and lower (GitHub
    // #409): the desktop is 1800 x 800, with gaps above and below `other`.
    void beginTwo(CaptureScreen& other)
    {
        other.setGeometry(QRect(1000, 100, 800, 600), 1.0, QSize(800, 600));
        QImage image(800, 600, QImage::Format_RGB32);
        image.fill(qRgb(0x20, 0x80, 0x20));
        other.setImage(image);
        session.begin({&screen, &other}, {});
    }
};

// A kind's place among the tools (AnnotationModel::setTool).
int toolOf(annot::Kind kind)
{
    for (qsizetype i = 0; i < annot::tools().size(); ++i) {
        if (annot::tools()[i].kind == kind)
            return int(i);
    }
    return -1;
}

} // namespace

class TestCapture : public QObject {
    Q_OBJECT

private slots:
    // QML reads a type's enum keys unscoped (CaptureSession.Pin): a key in two of
    // its Q_ENUMs gives the toolbar the wrong action (1.1.33's QuickMode::Pin = 2
    // made 贴图 cancel, its Ocr = 1 made 识别文字 save).
    void qmlEnumKeysAreUnique()
    {
        const QMetaObject& meta = CaptureSession::staticMetaObject;
        QHash<QByteArray, QByteArray> owner; // key -> its enum
        for (int e = meta.enumeratorOffset(); e < meta.enumeratorCount(); ++e) {
            const QMetaEnum en = meta.enumerator(e);
            for (int k = 0; k < en.keyCount(); ++k) {
                const QByteArray key = en.key(k);
                QVERIFY2(!owner.contains(key), qPrintable(u"%1 is in both %2 and %3"_s.arg(QString::fromLatin1(key),
                                                   QString::fromLatin1(owner.value(key)), QString::fromLatin1(en.name()))));
                owner.insert(key, en.name());
            }
        }
        const QMetaEnum action = QMetaEnum::fromType<CaptureSession::Action>();
        QCOMPARE(action.keyToValue("Pin"), int(CaptureSession::Action::Pin));
        QCOMPARE(action.keyToValue("Ocr"), int(CaptureSession::Action::Ocr));
    }

    // Never one screen pixel thick (GitHub #592), and no bar at any scaling.
    void selectionLineIsSeen()
    {
        for (const auto& [dpr, pixels] : {std::pair {1.0, 2}, std::pair {1.25, 2}, std::pair {1.5, 2}, std::pair {1.75, 3},
                 std::pair {2.0, 3}, std::pair {3.0, 5}})
            QCOMPARE(selectionLine(dpr), pixels);
    }

    void longCaptureFrameStaysOnScreen()
    {
        for (const QRect screen : {QRect(0, 0, 2560, 1600), QRect(-1920, -1080, 1920, 1080)}) {
            for (int thickness : {2, 3, 4}) {
                const auto full = longCaptureBorder(screen, screen, thickness);
                for (const QRect& strip : full) {
                    QVERIFY(screen.contains(strip));
                    QVERIFY(!strip.isEmpty());
                }
                QCOMPARE(full[0].top(), screen.top());
                QCOMPARE(full[1].bottom(), screen.bottom());
                QCOMPARE(full[2].left(), screen.left());
                QCOMPARE(full[3].right(), screen.right());
                const QRect inner = screen.adjusted(40, 40, -40, -40);
                for (const QRect& strip : longCaptureBorder(inner, screen, thickness)) {
                    QVERIFY(screen.contains(strip));
                    QVERIFY(!inner.intersects(strip));
                }
                const QRect corner(screen.topLeft(), QSize(600, 440));
                const auto cornerStrips = longCaptureBorder(corner, screen, thickness);
                for (const QRect& strip : cornerStrips)
                    QVERIFY(screen.contains(strip));
                // On the screen's edge a strip lies inside the selection: the
                // top and left here (left out of the frames, see below).
                QVERIFY(corner.intersects(cornerStrips[0]));
                QVERIFY(corner.contains(cornerStrips[2]));
                QVERIFY(!corner.intersects(cornerStrips[1]));
                QVERIFY(!corner.intersects(cornerStrips[3]));
            }
        }
    }

    // The long screenshot's border strips (no shadow) are left out of the
    // frames only when they lie in the region: a selection on the screen's
    // left edge (a maximized window) has its left strip inside it.
    void longCaptureBorderExclusion()
    {
        MONITORINFO info {sizeof info};
        QVERIFY(::GetMonitorInfoW(::MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &info));
        const QRect screen(info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right - info.rcMonitor.left,
            info.rcMonitor.bottom - info.rcMonitor.top);
        const QRect selection(screen.left(), screen.top() + 100, 600, 400);
        const auto strips = longCaptureBorder(selection, screen, 3);
        std::array<HWND, 4> windows {};
        const auto destroy = qScopeGuard([&] {
            for (HWND window : windows)
                if (window)
                    ::DestroyWindow(window);
        });
        const auto affinity = [](HWND window) {
            DWORD value = 0xFFFF;
            ::GetWindowDisplayAffinity(window, &value);
            return value;
        };
        for (std::size_t i = 0; i < strips.size(); ++i) {
            const QRect& r = strips[i];
            windows[i] = ::CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                L"STATIC", L"", WS_POPUP, r.x(), r.y(), r.width(), r.height(), nullptr, nullptr, nullptr, nullptr);
            QVERIFY(windows[i]);
            ::SetLayeredWindowAttributes(windows[i], 0, 0, LWA_ALPHA); // nothing on the screen
            ::ShowWindow(windows[i], SW_SHOWNOACTIVATE);
            excludeFromCapture(windows[i], selection, true, 0);
            QCOMPARE(affinity(windows[i]), DWORD(i == 2 ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE));
        }
        // With a window's shadow allowed for, the strip beside it would be too.
        excludeFromCapture(windows[3], selection, true);
        QCOMPARE(affinity(windows[3]), DWORD(WDA_EXCLUDEFROMCAPTURE));
        // Not capturing: every strip shows in a screenshot.
        for (HWND window : windows) {
            excludeFromCapture(window, selection, false, 0);
            QCOMPARE(affinity(window), DWORD(WDA_NONE));
        }
    }

    void regionRecordingAction()
    {
        Rig rig;
        rig.begin();
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.drag({100, 100}, {499, 399});
        QVERIFY(rig.session.key(Qt::Key_R, Qt::ControlModifier));
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Record);

        Rig tiny;
        tiny.begin();
        QSignalSpy none(&tiny.session, &CaptureSession::finished);
        tiny.drag({100, 100}, {119, 119});
        tiny.session.act(static_cast<int>(CaptureSession::Action::Record));
        QCOMPARE(none.count(), 0);
        QVERIFY(tiny.session.active());
    }

    void initTestCase()
    {
        qRegisterMetaType<CaptureSession::Action>();
        qRegisterMetaType<ColorFormat>("ws::capture::ColorFormat");
    }

    // ---- grabbing --------------------------------------------------------

    // A monitor that went and came back has a new handle at the same place
    // and size, and nothing tells of it. A picture taken under the old one
    // matches no overlay: the screen showed black and every selection came
    // out one pixel, until the screenshot was started again (website
    // feedback da227800).
    void picturesNameTheMonitorsAsTheyAreNow()
    {
        Grabber grabber;
        const std::vector<Grabber::Shot> before = grabber.grab();
        if (before.empty() || before.front().image.isNull())
            QSKIP("no screen to take a picture of");
        grabber.forgetMonitorsForTest();
        const std::vector<Grabber::Shot> after = grabber.grab();
        QCOMPARE(after.size(), before.size());
        for (const Grabber::Shot& shot : after) {
            MONITORINFO info {sizeof info};
            QVERIFY2(::GetMonitorInfoW(shot.monitor, &info), "a picture under a handle that is no monitor's");
            QCOMPARE(shot.image.size(), QSize(info.rcMonitor.right - info.rcMonitor.left, info.rcMonitor.bottom - info.rcMonitor.top));
        }
    }

    // ---- 圆角 -------------------------------------------------------------

    void roundedGrabIgnoresUnusedAlphaBytes()
    {
        QImage image(60, 40, QImage::Format_RGB32);
        image.fill(qRgb(30, 120, 220));
        // A desktop grab is BGRX. Its spare byte can be zero even in the middle.
        reinterpret_cast<QRgb*>(image.scanLine(20))[30] = 0x001e78dc;
        image.setDevicePixelRatio(1.5);
        const auto rounded = ws::capture::roundedCorners(std::move(image), 12);
        QCOMPARE(rounded.devicePixelRatio(), 1.5);
        QCOMPARE(rounded.pixel(30, 20), qRgb(30, 120, 220));
        QCOMPARE(qAlpha(rounded.pixel(0, 0)), 0);
    }

    void theCornerButtonGoesThroughItsStepsForThisCaptureOnly()
    {
        using ws::capture::nextCornerRadius;
        for (const auto [from, to] : std::array<std::pair<int, int>, 6> {{{0, 6}, {6, 12}, {12, 20}, {20, 0}, {9, 12}, {64, 0}}})
            QCOMPARE(nextCornerRadius(from), to);
        Rig rig;
        CaptureSession& session = rig.session;
        QSignalSpy changed(&session, &CaptureSession::cornerRadiusChanged);
        QCOMPARE(session.cornerRadius(), 0);
        session.stepCornerRadius();
        session.setCornerRadius(6); // no change, no second signal
        QVERIFY(session.cornerRadius() == 6 && changed.size() == 1);
        session.setCornerRadius(500);
        QCOMPARE(session.cornerRadius(), ws::capture::kMaxCornerRadius);
        session.setCornerRadius(-3);
        QVERIFY(session.cornerRadius() == 0 && changed.size() == 3);
        session.setCornerRadius(12);
        session.end(); // the capture is over: the next one is square again
        QCOMPARE(session.cornerRadius(), 0);
        // GitHub #855: default corner radius applies to each capture; toolbar override & mid-capture default change.
        session.setDefaultCornerRadius(12);
        QVERIFY(session.defaultCornerRadius() == 12 && session.cornerRadius() == 12);
        rig.begin();
        session.setDefaultCornerRadius(20);
        QCOMPARE(session.cornerRadius(), 12); // active capture untouched
        session.setCornerRadius(0);
        session.end();
        QCOMPARE(session.cornerRadius(), 20);
        session.setDefaultCornerRadius(500);
        QCOMPARE(session.defaultCornerRadius(), ws::capture::kMaxCornerRadius);
        session.setDefaultCornerRadius(-4);
        QCOMPARE(session.defaultCornerRadius(), 0);
    }

    // Only what leaves as a picture of the selection is rounded.
    void onlyPicturesOfTheSelectionAreRounded()
    {
        using Action = CaptureSession::Action;
        const QMetaEnum actions = QMetaEnum::fromType<Action>();
        const QList<Action> rounded {Action::Copy, Action::CopyPin, Action::Save, Action::SaveAs, Action::SavePrevious,
            Action::SavePdf, Action::Pin, Action::Hang, Action::Collage};
        for (int i = 0; i < actions.keyCount(); ++i)
            QCOMPARE(CaptureSession::roundsPicture(static_cast<Action>(actions.value(i))), rounded.contains(static_cast<Action>(actions.value(i))));
    }

    // ---- geometry --------------------------------------------------------

    void bufferScaleRounds()
    {
        // 2560 px at 150 %: 1706.67 logical units, Qt's window 1707 wide,
        // its buffer 2561 → the real scale is 2560/1707 · … only when exact.
        QCOMPARE(bufferScale(1707, 1.5), std::round(1707 * 1.5) / 1707);
        QCOMPARE(bufferScale(1000, 1.0), 1.0);
        QCOMPARE(bufferScale(0, 1.25), 1.25); // no size yet: the DPR itself
        QVERIFY(std::abs(toLogical(2560, 1707, 1.5) * bufferScale(1707, 1.5) - 2560) < 1e-9);
    }

    // GitHub #510: the overlay's window is its buffer's size, or the copy
    // that presents it stretches the frozen picture (2561 onto 2560 at 150 %).
    void wholeBufferSizeMatchesQt()
    {
        QCOMPARE(wholeBufferSize({2560, 1600}, 1.5), QSize(2561, 1601));
        QCOMPARE(wholeBufferSize({1920, 1080}, 1.5), QSize(1920, 1080));
        QCOMPARE(wholeBufferSize({2560, 1440}, 1.25), QSize(2560, 1440));
        QCOMPARE(wholeBufferSize({2560, 1600}, 1.75), QSize(2560, 1600));
        QCOMPARE(wholeBufferSize({2880, 1800}, 1.75), QSize(2881, 1801));
        QCOMPARE(wholeBufferSize({2400, 1200}, 1.75), QSize(2401, 1201)); // 1371 logical would be 2399: one more
        QCOMPARE(wholeBufferSize({3840, 2160}, 1.0), QSize(3840, 2160));
        // Qt's own arithmetic: the native length to whole logical units
        // (QSize / qreal), the buffer from those (QSize * qreal).
        const auto logicalOf = [](int native, double dpr) { return (QSize(native, 1) / dpr).width(); };
        const auto bufferOf = [](int logical, double dpr) { return (QSize(logical, 1) * dpr).width(); };
        for (const double dpr : {1.0, 1.25, 1.5, 1.75, 2.0, 2.25, 2.5, 3.0, 3.5, 1.1, 1.3, 1.4, 1.6, 2.1}) {
            for (int physical = 480; physical <= 7680; ++physical) {
                const int native = wholeBufferSize({physical, physical}, dpr).width();
                QVERIFY2(native >= physical && native - physical < dpr, // less than a logical pixel more
                    qPrintable(u"%1 px at %2: %3"_s.arg(physical).arg(dpr).arg(native)));
                QVERIFY2(bufferOf(logicalOf(native, dpr), dpr) == native,
                    qPrintable(u"%1 px at %2: window %3, buffer %4"_s.arg(physical).arg(dpr).arg(native)
                                   .arg(bufferOf(logicalOf(native, dpr), dpr))));
            }
        }
    }

    void toPhysicalRoundsBack()
    {
        for (const double dpr : {1.0, 1.25, 1.5, 1.75, 2.0, 2.25}) {
            for (int p = 0; p < 3000; p += 7)
                QCOMPARE(toPhysical(p / dpr, dpr), p);
        }
    }

    void spanRectIncludesBothPixels()
    {
        QCOMPARE(spanRect({10, 20}, {10, 20}), QRect(10, 20, 1, 1));
        QCOMPARE(spanRect({30, 40}, {10, 20}), QRect(10, 20, 21, 21));
    }

    void moveIntoKeepsOnScreen()
    {
        const QRect screen(0, 0, 100, 100);
        QCOMPARE(moveInto(QRect(-5, -5, 10, 10), screen), QRect(0, 0, 10, 10));
        QCOMPARE(moveInto(QRect(95, 95, 10, 10), screen), QRect(90, 90, 10, 10));
        QCOMPARE(moveInto(QRect(10, 10, 300, 20), screen), QRect(0, 10, 100, 20)); // too wide: cut
    }

    void handleAtEdgesAndCorners()
    {
        const QRect sel(100, 100, 200, 100); // edge lines x 100 and 300, y 100 and 200
        const int reach = 6;
        QCOMPARE(handleAt(sel, {100, 100}, reach), Handle::TopLeft);
        QCOMPARE(handleAt(sel, {299, 199}, reach), Handle::BottomRight);
        QCOMPARE(handleAt(sel, {300, 100}, reach), Handle::TopRight); // just outside the right edge
        QCOMPARE(handleAt(sel, {94, 150}, reach), Handle::Left);
        QCOMPARE(handleAt(sel, {92, 150}, reach), Handle::None); // centre 92.5: 7.5 away
        QCOMPARE(handleAt(sel, {200, 205}, reach), Handle::Bottom);
        QCOMPARE(handleAt(sel, {200, 150}, reach), Handle::Move);
        QCOMPARE(handleAt(sel, {500, 500}, reach), Handle::None);
        QCOMPARE(handleAt(QRect(), {0, 0}, reach), Handle::None);
        // Tiny: every pixel is near a corner; the nearer edges win, not
        // always the top left.
        const QRect tiny(50, 50, 3, 3);
        QCOMPARE(handleAt(tiny, {52, 51}, reach), Handle::TopRight);
        QCOMPARE(handleAt(tiny, {50, 52}, reach), Handle::BottomLeft);
        QCOMPARE(handleAt(tiny, {52, 52}, reach), Handle::BottomRight);
    }

    void dragHandleResizesAndFlips()
    {
        const QRect screen(0, 0, 1000, 800);
        const QRect start(100, 100, 200, 100);
        QCOMPARE(dragHandle(start, Handle::Right, {50, 999}, screen), QRect(100, 100, 250, 100));
        QCOMPARE(dragHandle(start, Handle::TopLeft, {-20, -30}, screen), QRect(80, 70, 220, 130));
        // Past the opposite edge: it becomes that edge.
        QCOMPARE(dragHandle(start, Handle::Left, {250, 0}, screen), QRect(300, 100, 50, 100));
        // Onto the opposite edge: one pixel stays.
        QCOMPARE(dragHandle(start, Handle::Bottom, {0, -100}, screen), QRect(100, 100, 200, 1));
        // Kept on the screen.
        QCOMPARE(dragHandle(start, Handle::BottomRight, {5000, 5000}, screen), QRect(100, 100, 900, 700));
        QCOMPARE(dragHandle(start, Handle::Move, {-500, 0}, screen), QRect(0, 100, 200, 100));
        // At the screen's right edge, a pixel wide grows inwards.
        QCOMPARE(dragHandle(QRect(990, 0, 10, 10), Handle::Left, {50, 0}, screen), QRect(999, 0, 1, 10));
    }

    void nudgeMovesAndResizes()
    {
        const QRect screen(0, 0, 100, 100);
        QCOMPARE(nudge(QRect(10, 10, 20, 20), 1, 0, false, screen), QRect(11, 10, 20, 20));
        QCOMPARE(nudge(QRect(0, 10, 20, 20), -1, 0, false, screen), QRect(0, 10, 20, 20)); // at the edge
        QCOMPARE(nudge(QRect(10, 10, 20, 20), 1, 1, true, screen), QRect(10, 10, 21, 21));
        QCOMPARE(nudge(QRect(10, 10, 1, 1), -1, -1, true, screen), QRect(10, 10, 1, 1)); // never under a pixel
        QCOMPARE(nudge(QRect(10, 10, 90, 20), 1, 0, true, screen), QRect(10, 10, 90, 20)); // the screen's edge
    }

    void toolbarBelowAboveInside()
    {
        const QRect screen(0, 0, 1000, 800);
        const QSize bar(200, 40);
        ToolbarPlace p = placeToolbar(QRect(100, 100, 300, 200), bar, screen, 8);
        QCOMPARE(p.where, ToolbarPlace::Below);
        QCOMPARE(p.topLeft, QPoint(200, 308)); // right edges aligned
        p = placeToolbar(QRect(100, 700, 300, 90), bar, screen, 8);
        QCOMPARE(p.where, ToolbarPlace::Above);
        QCOMPARE(p.topLeft, QPoint(200, 652));
        p = placeToolbar(QRect(0, 0, 1000, 800), bar, screen, 8);
        QCOMPARE(p.where, ToolbarPlace::Inside);
        QCOMPARE(p.topLeft, QPoint(800, 752));
        p = placeToolbar(QRect(0, 100, 50, 50), bar, screen, 8); // narrow at the left: kept on the screen
        QCOMPARE(p.topLeft.x(), 0);
    }

    // The long screenshot's panel goes where the toolbar does, but inside a
    // selection that fills the screen at its top, not over the lines that
    // scroll in at the bottom (GitHub #519).
    void longCapturePanelInsideAtTheTop()
    {
        const QRect screen(0, 0, 1000, 800);
        const QSize panel(500, 140);
        QCOMPARE(placeLongCapturePanel(QRect(100, 100, 600, 300), panel, screen, 8), QPoint(200, 408)); // below
        QCOMPARE(placeLongCapturePanel(QRect(100, 500, 600, 290), panel, screen, 8), QPoint(200, 352)); // above
        QCOMPARE(placeLongCapturePanel(QRect(0, 0, 1000, 800), panel, screen, 8), QPoint(500, 8)); // inside, at the top
        QCOMPARE(placeLongCapturePanel(QRect(10, 30, 900, 760), panel, screen, 8), QPoint(410, 38));
    }

    // Only the capture's own surfaces (pins, countdown) stay out of the window
    // list; Win顺's settings window and other windows are picked like any app's.
    void ownWindowsAreDetectedExceptCaptureSurfaces()
    {
        QVERIFY(WindowSnapshot::isCaptureSurfaceClass(L"WinShun.Pin"));
        QVERIFY(WindowSnapshot::isCaptureSurfaceClass(L"WinShun.Countdown"));
        QVERIFY(!WindowSnapshot::isCaptureSurfaceClass(L"Qt6120QWindowIcon")); // the settings window
        QVERIFY(!WindowSnapshot::isCaptureSurfaceClass(L"Notepad"));
        QVERIFY(!WindowSnapshot::isCaptureSurfaceClass(L""));
    }

    void hitChainPicksTopmost()
    {
        const QRect screen(0, 0, 1000, 800);
        const std::vector<QRect> windows {QRect(100, 100, 400, 300), QRect(50, 50, 800, 600)};
        const auto children = [](std::size_t i) {
            return i == 0 ? std::vector<QRect> {QRect(100, 100, 400, 300), QRect(120, 120, 200, 100), QRect(130, 130, 50, 20)}
                          : std::vector<QRect> {};
        };
        // Smallest first; a child as big as its window is left out; the screen last.
        std::vector<QRect> chain = hitChain(windows, children, {140, 135}, screen);
        QCOMPARE(chain.size(), std::size_t(4));
        QCOMPARE(chain[0], QRect(130, 130, 50, 20));
        QCOMPARE(chain[1], QRect(120, 120, 200, 100));
        QCOMPARE(chain[2], QRect(100, 100, 400, 300));
        QCOMPARE(chain[3], screen);
        // Under the first window only the second one.
        chain = hitChain(windows, children, {60, 60}, screen);
        QCOMPARE(chain.size(), std::size_t(2));
        QCOMPARE(chain[0], QRect(50, 50, 800, 600));
        // A window reaching off the screen is cut to it.
        chain = hitChain({QRect(-100, -100, 300, 300)}, {}, {10, 10}, screen);
        QCOMPARE(chain[0], QRect(0, 0, 200, 200));
        QVERIFY(hitChain(windows, children, {2000, 10}, screen).empty());
    }

    void fileNamesCountUp()
    {
        const QDateTime when(QDate(2026, 10, 19), QTime(9, 5, 7));
        QCOMPARE(screenshotFileName(when, {}), u"WinShun_20261019_090507.png"_s);
        const QStringList taken {u"WinShun_20261019_090507.png"_s, u"WinShun_20261019_090507_1.png"_s};
        QCOMPARE(screenshotFileName(when, [&](const QString& n) { return taken.contains(n); }),
            u"WinShun_20261019_090507_2.png"_s);
    }

    void colorHexUpperCase()
    {
        QCOMPARE(colorHex(qRgb(0xAB, 0x0C, 0x01)), u"#AB0C01"_s);
    }

    // ---- pins ----------------------------------------------------------------

    void zoomStepsPassThroughOneAndStopAtTheEnds()
    {
        QCOMPARE(nextZoom(1.0, 1), 1.1); // a notch is 10%
        QCOMPARE(nextZoom(1.0, -1), 0.9);
        QCOMPARE(nextZoom(1.1, -1), 1.0); // back to exactly 100%
        QCOMPARE(nextZoom(0.9, 1), 1.0);
        QCOMPARE(nextZoom(1.05, -1), 1.0); // between steps (a corner drag): the next one that way
        QCOMPARE(nextZoom(1.05, 1), 1.1);
        QCOMPARE(nextZoom(1.0, 10), 2.0);
        QCOMPARE(nextZoom(2.0, 1), 2.1); // #164: no jump to 300% after 200%
        QCOMPARE(nextZoom(1.0, 20), 3.0);
        QCOMPARE(nextZoom(1.0, 100), 8.0);
        QCOMPARE(nextZoom(1.0, -100), 0.1);
        QCOMPARE(nextZoom(8.0, 1), 8.0);
        QCOMPARE(nextZoom(0.1, -1), 0.1);
        QCOMPARE(nextZoom(1.0, 30, 2.55), 2.5); // the window budget stops it
        QCOMPARE(nextZoom(2.5, 1, 2.55), 2.5);
        // Smooth: sorted, no step more than 10% of the picture beyond 60% (the
        // few under that are 5% of 100%), the crisp whole multiples and 100%
        // among them, going up and down returns to the same step.
        const std::vector<double>& steps = zoomSteps();
        QVERIFY(std::ranges::is_sorted(steps));
        QCOMPARE(steps.front(), 0.1);
        QCOMPARE(steps.back(), 8.0);
        for (std::size_t i = 1; i < steps.size(); ++i) {
            QVERIFY(steps[i] > steps[i - 1]);
            if (steps[i - 1] >= 0.6)
                QVERIFY2(steps[i] / steps[i - 1] <= 1.17, qPrintable(QString::number(steps[i - 1])));
            QCOMPARE(nextZoom(steps[i - 1], 1), steps[i]);
            QCOMPARE(nextZoom(steps[i], -1), steps[i - 1]);
        }
        for (const double whole : {1.0, 3.0, 4.0, 5.0, 6.0, 8.0})
            QVERIFY(std::ranges::find(steps, whole) != steps.end());
        QCOMPARE(nextZoom(nextZoom(1.0, 37), -37), 1.0); // up and down: exactly 100% again
    }

    void maxZoomKeepsTheWindowInBudget()
    {
        QCOMPARE(maxZoom({100, 100}, 24'000'000), 8.0);
        const double z = maxZoom({2560, 1600}, 24'000'000);
        QVERIFY(z > 2.4 && z < 2.5);
        QVERIFY(qint64(2560 * z) * qint64(1600 * z) <= 24'000'000 + 10'000);
        QCOMPARE(maxZoom({20000, 20000}, 24'000'000), 1.0); // never below its own size
    }

    void zoomedSizeIsExactAtOne()
    {
        QCOMPARE(zoomedSize({333, 201}, 1.0), QSize(333, 201));
        QCOMPARE(zoomedSize({333, 201}, 2.0), QSize(666, 402));
        QCOMPARE(zoomedSize({333, 201}, 0.5), QSize(167, 101));
        QCOMPARE(zoomedSize({5, 5}, 0.1), QSize(1, 1));
    }

    void fitZoomKeepsPicturesSmallerThanTheRoomAtTheirSize()
    {
        QCOMPARE(fitZoom({1920, 1080}, {1920, 1200}), 0.9); // 90% of either side
        QCOMPARE(fitZoom({800, 600}, {1920, 1040}), 1.0); // never above its own size
        // A long screenshot: the side that runs over the room sets the zoom,
        // and its pixels are what the pin keeps.
        const double longShot = fitZoom({1200, 20000}, {1920, 1040});
        QVERIFY(std::abs(longShot - 1040 * 0.9 / 20000) < 1e-9);
        QCOMPARE(zoomedSize({1200, 20000}, longShot), QSize(56, 936));
        QCOMPARE(fitZoom({1200, 20000}, {1900, 30000}), 1.0);
        QCOMPARE(fitZoom({1200, 20000}, {}), 1.0);
    }

    void fitOriginKeepsTheAnchorPixelThenComesIntoTheWorkArea()
    {
        const QRect work(0, 0, 1920, 1040);
        // A file pinned round the cursor: its middle stays at the cursor.
        const QSize photo(4000, 3000);
        const QPoint cursor(960, 520);
        const double zoom = fitZoom(photo, work.size());
        const QPoint at = fitOrigin(cursor - QPoint(2000, 1500), photo, zoom, cursor, work);
        const QSize shown = zoomedSize(photo, zoom);
        QVERIFY(std::abs(at.x() + shown.width() / 2 - cursor.x()) <= 1);
        QVERIFY(std::abs(at.y() + shown.height() / 2 - cursor.y()) <= 1);
        // A long screenshot keeps its top left where the scrolled region's was.
        const QSize longShot(1200, 20000);
        const QPoint region(300, 50);
        QCOMPARE(fitOrigin(region, longShot, fitZoom(longShot, work.size()), region, work), region);
        // Near an edge it comes in; at 100% that is all that changes.
        QCOMPARE(fitOrigin(QPoint(1800, 950), QSize(300, 200), 1.0, QPoint(1950, 1050), work), QPoint(1620, 840));
        // On a second monitor, within that monitor's area.
        const QRect right(1920, 0, 2560, 1400);
        const QPoint there = fitOrigin(QPoint(1700, -800), photo, fitZoom(photo, right.size()), QPoint(3700, 700), right);
        QVERIFY(right.contains(QRect(there, zoomedSize(photo, fitZoom(photo, right.size())))));
    }

    void wheelDownReachesAZoomFittedUnderTheSmallestStep()
    {
        QCOMPARE(nextZoom(0.1, -1, 8.0, 0.047), 0.047); // the fitted long picture
        QCOMPARE(nextZoom(0.047, -1, 8.0, 0.047), 0.047);
        QCOMPARE(nextZoom(0.047, 1, 8.0, 0.047), 0.1); // and back up to the steps
        QCOMPARE(nextZoom(1.0, -1), 0.9); // the editor's, with no floor
    }

    void zoomAboutKeepsThePixelUnderTheCursor()
    {
        const QPoint origin(1000, 500);
        const QPoint cursor(1100, 550); // the picture's pixel (100, 50)
        const QPoint twice = zoomAbout(origin, cursor, 1.0, 2.0);
        QCOMPARE(twice, QPoint(900, 450)); // pixel 100 now spans 1100..1101 on the screen
        // Back to 100% from anywhere lands on whole pixels where it started.
        QCOMPARE(zoomAbout(twice, cursor, 2.0, 1.0), origin);
        const QPoint odd = zoomAbout(origin, cursor, 1.0, 1.25);
        const QPoint back = zoomAbout(odd, cursor, 1.25, 1.0);
        QVERIFY((back - origin).manhattanLength() <= 1);
        // The cursor on the picture's top left pixel keeps that corner there.
        QCOMPARE(zoomAbout(origin, origin, 1.0, 3.0), QPoint(999, 499));
    }

    void opacityStepsByTenths()
    {
        QCOMPARE(nextOpacity(1.0, 1), 1.0);
        QCOMPARE(nextOpacity(1.0, -1), 0.9);
        QCOMPARE(nextOpacity(0.2, -5), 0.1);
        QCOMPARE(nextOpacity(0.55, 1), 0.7); // 0.55 rounds to 0.6 first
    }

    void clickThroughPinTakesTheMouseWithCtrlOver()
    {
        // A pin that is not click-through never lets the mouse through.
        QVERIFY(!pinLetsMouseThrough(false, false, false, false));
        QVERIFY(!pinLetsMouseThrough(false, true, true, false));
        // Click-through: through, except with Ctrl held and the cursor over it.
        QVERIFY(pinLetsMouseThrough(true, false, false, false));
        QVERIFY(pinLetsMouseThrough(true, false, true, false)); // over it, no Ctrl
        QVERIFY(pinLetsMouseThrough(true, true, false, false)); // Ctrl, cursor elsewhere
        QVERIFY(!pinLetsMouseThrough(true, true, true, false)); // both: reachable
        // Dragged or its menu up: it keeps the mouse, Ctrl or not.
        QVERIFY(!pinLetsMouseThrough(true, false, false, true));
    }

    // ---- OCR -------------------------------------------------------------------

    void ocrUpscalesSmallText()
    {
        QCOMPARE(ocrUpscale({400, 200}, 1.0), 2.0); // 100%: twice
        QCOMPARE(ocrUpscale({400, 200}, 1.25), 2.0);
        QCOMPARE(ocrUpscale({400, 200}, 1.5), 1.0); // 150% and up: as it is
        QCOMPARE(ocrUpscale({400, 200}, 2.0), 1.0);
        QCOMPARE(ocrUpscale({1200, 200}, 1.0), 2000.0 / 1200); // no wider than the reader takes
        QCOMPARE(ocrUpscale({1700, 200}, 1.0), 1.0); // under a quarter more: not worth it
        QCOMPARE(ocrUpscale({}, 1.0), 1.0);
    }

    void placeOverPutsThePictureWhereItWas()
    {
        const QRect area(0, 0, 1000, 800);
        const QSize box(620, 300);
        QCOMPARE(placeOver({100, 200, 596, 80}, box, {12, 60}, area), QPoint(88, 140));
        QCOMPARE(placeOver({100, 20, 596, 80}, box, {12, 60}, area), QPoint(88, 0)); // no room for the bar over it
        QCOMPARE(placeOver({390, 700, 596, 80}, box, {12, 60}, area), QPoint(378, 500)); // nor for the words under it
        QCOMPARE(placeOver({-1900, 200, 596, 80}, box, {12, 60}, {-1920, 0, 1920, 1080}), QPoint(-1912, 140)); // a screen at the left
    }

    void placeBesideTriesEachSide()
    {
        const QRect area(0, 0, 1000, 800);
        const QSize box(200, 100);
        QCOMPARE(placeBeside({100, 100, 300, 200}, box, area, 10), QPoint(410, 100)); // right
        QCOMPARE(placeBeside({700, 100, 290, 200}, box, area, 10), QPoint(490, 100)); // left
        QCOMPARE(placeBeside({50, 100, 900, 200}, box, area, 10), QPoint(50, 310)); // under
        QCOMPARE(placeBeside({50, 650, 900, 140}, box, area, 10), QPoint(50, 540)); // over
        QCOMPARE(placeBeside({10, 10, 980, 780}, box, area, 10), QPoint(400, 350)); // the middle
        QCOMPARE(placeBeside({100, 750, 300, 40}, box, area, 10), QPoint(410, 700)); // kept in the area
    }

    // ---- the Start menu ----------------------------------------------------------

    void changedRegionFindsTheFlyoutWithoutItsShadow()
    {
        QImage without(400, 300, QImage::Format_RGB32);
        without.fill(qRgb(30, 30, 30));
        QImage with = without.copy();
        for (int i = 0; i < 40; ++i) // a few sparse changes elsewhere (a caret, a clock)
            with.setPixel((i * 37) % 400, (i * 53) % 300, qRgb(200, 200, 200));
        // A shadow 6 pixels round the flyout: darker, by a little.
        for (int y = 44; y < 256; ++y)
            for (int x = 94; x < 306; ++x)
                with.setPixel(x, y, qRgb(20, 20, 20));
        // The flyout: a 2 px border and busy contents (text over acrylic).
        for (int y = 50; y < 250; ++y)
            for (int x = 100; x < 300; ++x) {
                const bool edge = x < 102 || x >= 298 || y < 52 || y >= 248;
                with.setPixel(x, y, edge ? qRgb(60, 60, 60) : ((x / 3 + y / 5) % 2 ? qRgb(40, 40, 40) : qRgb(220, 220, 220)));
            }
        QCOMPARE(changedRegion(with, without, with.rect(), 4, 0.3), QRect(100, 50, 200, 200));
        // Cut to the area asked about (the work area: not the taskbar).
        QCOMPARE(changedRegion(with, without, QRect(0, 0, 400, 150), 4, 0.3), QRect(100, 50, 200, 100));
        QCOMPARE(changedRegion(without, without, without.rect(), 4, 0.3), QRect());
        QCOMPARE(changedRegion(with, without.scaled(10, 10), with.rect(), 4, 0.3), QRect());
    }

    // ---- HDR -----------------------------------------------------------------

    void hdrMapsWhiteAndBlack()
    {
        // scRGB 1.0 is 80 nits: with the SDR white at 80, 0.5 stays the sRGB
        // of 0.5 (under the knee); the brightest pixel (8.0) ends at white,
        // and 1.0 is rolled off below it to make room. With nothing above
        // white, nothing is rolled off: 1.0 is white.
        const auto half = [](float f) { // float → half for the plain values used here
            if (f == 0)
                return std::uint16_t(0);
            int e;
            const float m = std::frexp(f, &e); // f = m · 2^e, m in [0.5, 1)
            const int exp = e - 1 + 15;
            const auto mant = static_cast<std::uint16_t>(std::lround((m * 2 - 1) * 1024));
            return static_cast<std::uint16_t>((exp << 10) | mant);
        };
        QCOMPARE(halfToFloat(half(1.0f)), 1.0f);
        QCOMPARE(halfToFloat(half(0.5f)), 0.5f);
        QCOMPARE(encodeSrgb(0.0f), std::uint8_t(0));
        QCOMPARE(encodeSrgb(1.0f), std::uint8_t(255));
        std::uint16_t pixels[4 * 4] {}; // 4 pixels, RGBA
        const float values[4] {0.0f, 0.5f, 1.0f, 8.0f};
        for (int i = 0; i < 4; ++i) {
            pixels[i * 4 + 0] = pixels[i * 4 + 1] = pixels[i * 4 + 2] = half(values[i]);
            pixels[i * 4 + 3] = half(1.0f);
        }
        const QImage out = mapScRgbToSdr(pixels, 4, 1, 4 * 4 * 2, 80.0);
        QCOMPARE(out.size(), QSize(4, 1));
        QCOMPARE(qRed(out.pixel(0, 0)), 0);
        QVERIFY(std::abs(qRed(out.pixel(1, 0)) - 188) <= 2); // sRGB(0.5) = 188, under the knee
        QVERIFY(qRed(out.pixel(2, 0)) > 230 && qRed(out.pixel(2, 0)) < 255);
        QCOMPARE(qRed(out.pixel(3, 0)), 255);
        QCOMPARE(qRed(mapScRgbToSdr(pixels, 3, 1, 4 * 4 * 2, 80.0).pixel(2, 0)), 255);
        // A brighter SDR white (200 nits) makes the same value darker.
        const QImage dimmer = mapScRgbToSdr(pixels, 4, 1, 4 * 4 * 2, 200.0);
        QVERIFY(qRed(dimmer.pixel(2, 0)) < 255);
    }

    // GitHub #133: the HDR file beside a saved picture. Every half comes back
    // from floatToHalf as it was; the frame is kept and cut as captured; what
    // was drawn over it goes in at the SDR white level; and the JPEG XR holds
    // the half floats as they are, above 1.0 too (12.5 = 1000 nits).
    void hdrFileKeepsTheFrame()
    {
        for (std::uint32_t h = 0; h < 0x10000; ++h) {
            if ((h & 0x7C00) == 0x7C00 && (h & 0x3FF))
                continue; // NaN
            QCOMPARE(floatToHalf(halfToFloat(std::uint16_t(h))), std::uint16_t(h));
        }
        QCOMPARE(floatToHalf(1e6f), std::uint16_t(0x7C00)); // beyond the largest half: infinity
        QCOMPARE(floatToHalf(65519.0f), std::uint16_t(0x7BFF)); // rounds down to 65504
        QCOMPARE(decodeSrgb(0), 0.0f);
        QCOMPARE(decodeSrgb(255), 1.0f);
        for (int v : {1, 50, 188, 254})
            QCOMPARE(int(encodeSrgb(decodeSrgb(std::uint8_t(v)))), v);

        // 5x3, rows padded to 8 pixels, each pixel's red its index / 10 (up to 1.4), the rest of row 0 HDR.
        constexpr int kW = 5;
        constexpr int kH = 3;
        constexpr int kPitch = 8 * 4;
        std::vector<std::uint16_t> source(std::size_t(kPitch) * kH, 0xFFFF);
        for (int y = 0; y < kH; ++y)
            for (int x = 0; x < kW; ++x) {
                std::uint16_t* p = &source[std::size_t(y) * kPitch + std::size_t(x) * 4];
                p[0] = floatToHalf((y * kW + x) / 10.0f);
                p[1] = floatToHalf(y == 0 ? 12.5f : 0.25f);
                p[2] = floatToHalf(0.5f);
                p[3] = floatToHalf(1.0f);
            }
        const HdrPixels frame = HdrPixels::fromScRgb(source.data(), kW, kH, kPitch * 2, 240.0);
        QCOMPARE(frame.width, kW);
        QCOMPARE(frame.rgba.size(), std::size_t(kW * kH * 4));
        QCOMPARE(frame.rgba[(1 * kW + 2) * 4], floatToHalf(0.7f));
        HdrPixels cut = frame.copy(QRect(1, 1, 3, 2));
        QCOMPARE(QSize(cut.width, cut.height), QSize(3, 2));
        QCOMPARE(cut.sdrWhiteNits, 240.0);
        QCOMPARE(cut.rgba[0], floatToHalf(0.6f)); // (1, 1)
        QCOMPARE(cut.rgba[(1 * 3 + 2) * 4], floatToHalf(1.3f)); // (3, 2)
        QVERIFY(frame.copy(QRect(3, 0, 3, 1)).isNull()); // not inside
        QVERIFY(frame.copy(QRect()).isNull());

        // Drawn over: one pixel changed, to 50% grey; at 240 nits SDR white that is 3x its linear value.
        QImage plain(3, 2, QImage::Format_RGB32);
        plain.fill(qRgb(10, 20, 30));
        QImage drawn = plain.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        drawn.setPixel(1, 0, qRgb(188, 188, 188));
        const std::vector<std::uint16_t> before = cut.rgba;
        paintSdrOver(cut, plain, drawn);
        for (std::size_t i = 0; i < cut.rgba.size(); ++i) {
            if (i / 4 != 1)
                QCOMPARE(cut.rgba[i], before[i]);
        }
        QVERIFY(std::abs(halfToFloat(cut.rgba[4]) - decodeSrgb(188) * 3.0f) < 0.005f);
        QCOMPARE(cut.rgba[7], floatToHalf(1.0f));

        // The JPEG XR, read back through WIC.
        QTemporaryDir dir;
        const QString jxr = dir.filePath(u"frame.jxr"_s);
        QVERIFY(writeJxr(jxr, frame));
        QCOMPARE(readJxr(jxr), frame.rgba);
        QVERIFY(!writeJxr(dir.filePath(u"none/there.jxr"_s), frame)); // no folder: no file, no crash
        QVERIFY(!writeJxr(dir.filePath(u"empty.jxr"_s), HdrPixels()));
        QVERIFY(!QFileInfo::exists(dir.filePath(u"empty.jxr"_s)));
    }

    // ---- PrtScn ----------------------------------------------------------

    void printScreenValueRoundTrips()
    {
        std::optional<DWORD> value;
        QCOMPARE(ws::printscreen::encode(std::nullopt), u"absent"_s);
        QVERIFY(ws::printscreen::decode(u"absent"_s, &value));
        QVERIFY(!value);
        QVERIFY(ws::printscreen::decode(ws::printscreen::encode(DWORD {1}), &value));
        QCOMPARE(value, std::optional<DWORD>(1));
        QVERIFY(!ws::printscreen::decode(u"yes"_s, &value));
        QVERIFY(!ws::printscreen::decode(QString(), &value));
    }

    // ---- the session -----------------------------------------------------

    void dragSelectsAndEnterCopies()
    {
        Rig rig;
        rig.begin();
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.drag({100, 100}, {299, 199});
        QVERIFY(rig.session.hasSelection());
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 200, 100));
        QCOMPARE(rig.screen.selection(), QRect(100, 100, 200, 100));
        QVERIFY(rig.screen.dimmed());
        QVERIFY(!rig.screen.adjusting());
        QVERIFY(rig.session.key(Qt::Key_Return, Qt::NoModifier));
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Copy);
        QCOMPARE(finished[0][2].toRect(), QRect(100, 100, 200, 100));
    }

    void dragBeyondTheScreenIsClamped()
    {
        Rig rig;
        rig.begin();
        rig.session.pointerMove(0, {900, 700});
        rig.session.pointerPress(0, {900, 700}, Qt::LeftButton);
        rig.session.pointerMove(0, {1500, 1200}); // the mouse grabbed past the edge
        rig.session.pointerRelease(0, {1500, 1200}, Qt::LeftButton);
        QCOMPARE(rig.session.selectionRect(), QRect(900, 700, 100, 100));
    }

    void clickPicksWindowAndControl()
    {
        Rig rig;
        rig.tops = {QRect(100, 100, 400, 300)};
        rig.children = {{QRect(120, 120, 100, 40)}};
        rig.begin();
        rig.session.pointerMove(0, {130, 130});
        QCOMPARE(rig.screen.hover(), QRect(120, 120, 100, 40)); // the control
        rig.session.wheel(0, {130, 130}, 1); // out: the window
        QCOMPARE(rig.screen.hover(), QRect(100, 100, 400, 300));
        rig.session.wheel(0, {130, 130}, 1); // out: the screen
        QCOMPARE(rig.screen.hover(), QRect(0, 0, 1000, 800));
        rig.session.wheel(0, {130, 130}, 5); // no further
        QCOMPARE(rig.screen.hover(), QRect(0, 0, 1000, 800));
        rig.session.wheel(0, {130, 130}, -1);
        rig.click({131, 131}); // a twitch under the drag threshold is still a click
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 400, 300));
        QCOMPARE(rig.screen.hover(), QRect()); // no outline over a selection
    }

    void clickOnDesktopPicksTheScreen()
    {
        Rig rig;
        rig.begin();
        rig.click({500, 500});
        QCOMPARE(rig.session.selectionRect(), QRect(0, 0, 1000, 800));
    }

    // 只检测窗口 (GitHub #360, Snipaste's Tab): before a selection Tab switches
    // the outline between the smallest control under the pointer and its whole
    // window, at once and without a move, and says so; the wheel still steps out
    // to the screen; UI Automation is not asked meanwhile; a click picks what is
    // outlined. Held, it switches once; not with a button held, nor while the
    // size panel has the keys. With a selection Tab is not the session's: the
    // overlay's focus chain takes it to the toolbar's buttons.
    void tabSwitchesToWholeWindows()
    {
        Rig rig;
        const QRect window(100, 100, 400, 300);
        const QRect control(120, 120, 100, 40);
        rig.tops = {window};
        rig.children = {{QRect(110, 110, 300, 200), control}};
        int asked = 0;
        CaptureSession::Windows windows;
        windows.tops = rig.tops;
        windows.children = [&rig](std::size_t i) { return rig.children[i]; };
        windows.probe = [&asked](std::size_t, QPoint) { ++asked; };
        rig.session.begin({&rig.screen}, std::move(windows));
        QSignalSpy switched(&rig.session, &CaptureSession::windowsOnlyChanged);
        rig.session.pointerMove(0, {130, 130});
        QCOMPARE(rig.screen.hover(), control);
        QCOMPARE(asked, 1);

        QVERIFY(rig.session.keyPressed(Qt::Key_Tab, Qt::NoModifier));
        QVERIFY(rig.session.windowsOnly());
        QCOMPARE(switched.count(), 1);
        QCOMPARE(switched[0][0].toBool(), true);
        QCOMPARE(rig.screen.hover(), window); // the pointer where it was
        QVERIFY(!rig.screen.notice().isEmpty()); // said on the pointer's monitor
        rig.session.pointerMove(0, {140, 150});
        QCOMPARE(rig.screen.hover(), window);
        QCOMPARE(asked, 1); // no UI Automation for whole windows
        rig.session.wheel(0, {140, 150}, -1); // nothing smaller than the window now
        QCOMPARE(rig.screen.hover(), window);
        rig.session.wheel(0, {140, 150}, 1); // out: the screen
        QCOMPARE(rig.screen.hover(), QRect(0, 0, 1000, 800));
        QVERIFY(rig.session.keyPressed(Qt::Key_Tab, Qt::NoModifier, true)); // held down: still the one switch
        QVERIFY(rig.session.windowsOnly());
        QCOMPARE(switched.count(), 1);

        // Shift+Tab comes as Backtab: back to the smallest control, not the screen the wheel had reached.
        QVERIFY(rig.session.keyPressed(Qt::Key_Backtab, Qt::ShiftModifier));
        QVERIFY(!rig.session.windowsOnly());
        QCOMPARE(rig.screen.hover(), control);
        QCOMPARE(asked, 2); // asked again
        QCOMPARE(switched.count(), 2);
        QVERIFY(!rig.session.keyPressed(Qt::Key_Tab, Qt::ControlModifier)); // Ctrl+Tab is not it
        QVERIFY(!rig.session.windowsOnly());

        // Not with the button held (it picks what was outlined at the press), nor in the size panel.
        rig.session.pointerPress(0, {130, 130}, Qt::LeftButton);
        QVERIFY(rig.session.keyPressed(Qt::Key_Tab, Qt::NoModifier));
        QVERIFY(!rig.session.windowsOnly());
        rig.session.pointerRelease(0, {130, 130}, Qt::LeftButton);
        QCOMPARE(rig.session.selectionRect(), control);
        rig.session.pointerPress(0, {130, 130}, Qt::RightButton); // a step back: picking again
        QVERIFY(!rig.session.hasSelection());
        QVERIFY(rig.session.active());
        rig.session.setSizeEditing(true); // its fields take Tab
        QVERIFY(rig.session.sizeEditing());
        QVERIFY(!rig.session.keyPressed(Qt::Key_Tab, Qt::NoModifier));
        QVERIFY(!rig.session.windowsOnly());
        rig.session.setSizeEditing(false);

        // A click with windows only picks the whole window; what Tab said goes with the press.
        QVERIFY(rig.session.keyPressed(Qt::Key_Tab, Qt::NoModifier));
        QVERIFY(!rig.screen.notice().isEmpty());
        rig.click({131, 131});
        QCOMPARE(rig.session.selectionRect(), window);
        QVERIFY(rig.screen.notice().isEmpty());
        QVERIFY(!rig.session.keyPressed(Qt::Key_Tab, Qt::NoModifier));
        QVERIFY(!rig.session.keyPressed(Qt::Key_Backtab, Qt::ShiftModifier));
        QVERIFY(rig.session.windowsOnly());
        QCOMPARE(switched.count(), 3);
        // The right button drops it: picking again, still whole windows.
        rig.session.pointerPress(0, {131, 131}, Qt::RightButton);
        rig.session.pointerMove(0, {132, 132});
        QCOMPARE(rig.screen.hover(), window);
    }

    // The setting ([Capture] WindowsOnly) and Tab are one switch, kept from one
    // capture to the next; set while hovering, the outline follows at once. The
    // taskbar is a window like the others; the desktop, a window as large as
    // the screen, is the screen. 识别屏幕文字 and 截图翻译 pick the same way.
    void windowsOnlyIsKeptAndShared()
    {
        Rig rig;
        const QRect taskbar(0, 752, 1000, 48);
        const QRect window(100, 100, 400, 300);
        const QRect control(120, 120, 100, 40);
        rig.tops = {taskbar, window, QRect(0, 0, 1000, 800)}; // the desktop at the bottom
        rig.children = {{QRect(400, 752, 48, 48)}, {control}, {QRect(0, 0, 1000, 752)}};
        QSignalSpy switched(&rig.session, &CaptureSession::windowsOnlyChanged);
        rig.session.setWindowsOnly(true); // as the settings say, before a capture
        rig.session.setWindowsOnly(true);
        QCOMPARE(switched.count(), 1); // told once
        rig.begin();
        QVERIFY(rig.session.windowsOnly());
        rig.session.pointerMove(0, {420, 770});
        QCOMPARE(rig.screen.hover(), taskbar); // not the button in it
        rig.session.pointerMove(0, {700, 600});
        QCOMPARE(rig.screen.hover(), QRect(0, 0, 1000, 800));
        rig.session.pointerMove(0, {130, 130});
        QCOMPARE(rig.screen.hover(), window);
        QVERIFY(rig.screen.notice().isEmpty()); // only Tab says it
        rig.session.setWindowsOnly(false); // the settings window, meanwhile
        QCOMPARE(rig.screen.hover(), control);
        rig.session.end();
        QVERIFY(!rig.session.windowsOnly());
        rig.session.setWindowsOnly(true);
        rig.begin();
        rig.session.end();
        QVERIFY(rig.session.windowsOnly()); // a capture beginning or ending leaves it

        rig.session.setWindowsOnly(false);
        rig.session.setOcrOnly(true);
        rig.begin();
        QCOMPARE(rig.session.keyHintRows(), (QStringList {u"wheel"_s, u"tab"_s, u"wasd"_s, u"quit"_s}));
        rig.session.pointerMove(0, {130, 130});
        QCOMPARE(rig.screen.hover(), control);
        QVERIFY(rig.session.key(Qt::Key_Tab, Qt::NoModifier));
        QVERIFY(rig.session.windowsOnly());
        QCOMPARE(rig.screen.hover(), window);
        QVERIFY(!rig.screen.notice().isEmpty());
        QVERIFY(rig.session.key(Qt::Key_Tab, Qt::ControlModifier)); // still the OCR picker's: nothing else happens
        QVERIFY(rig.session.windowsOnly());
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.click({131, 131});
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::OcrCopy);
        QCOMPARE(finished[0][2].toRect(), window); // the whole window's words
    }

    void handlesResizeAndInsideMoves()
    {
        Rig rig;
        rig.begin();
        rig.drag({100, 100}, {299, 199});
        // The right edge line is at x 300: a press on pixel 300 takes it.
        rig.drag({300, 150}, {350, 150});
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 250, 100));
        rig.drag({200, 150}, {210, 160}); // inside: moved
        QCOMPARE(rig.session.selectionRect(), QRect(110, 110, 250, 100));
        rig.session.pointerMove(0, {200, 150});
        QCOMPARE(rig.screen.cursorShape(), int(Qt::SizeAllCursor));
        rig.session.pointerMove(0, {110, 110});
        QCOMPARE(rig.screen.cursorShape(), int(Qt::SizeFDiagCursor));
    }

    void grownToTakesInThePixelBesideTheSelection()
    {
        const QRect screen(0, 0, 1000, 800);
        const QRect sel(100, 100, 200, 100); // pixels 100..299 by 100..199
        QCOMPARE(handleTowards(sel, {150, 150}), Handle::None);
        QCOMPARE(handleTowards(sel, {99, 150}), Handle::Left);
        QCOMPARE(handleTowards(sel, {300, 150}), Handle::Right);
        QCOMPARE(handleTowards(sel, {150, 99}), Handle::Top);
        QCOMPARE(handleTowards(sel, {150, 200}), Handle::Bottom);
        QCOMPARE(handleTowards(sel, {50, 50}), Handle::TopLeft);
        QCOMPARE(handleTowards(sel, {400, 50}), Handle::TopRight);
        QCOMPARE(handleTowards(sel, {50, 400}), Handle::BottomLeft);
        QCOMPARE(handleTowards(sel, {400, 400}), Handle::BottomRight);
        // The pixel clicked is the selection's last one on that side.
        QCOMPARE(grownTo(sel, {150, 150}, {}, screen), sel);
        QCOMPARE(grownTo(sel, {399, 150}, {}, screen), QRect(100, 100, 300, 100));
        QCOMPARE(grownTo(sel, {50, 150}, {}, screen), QRect(50, 100, 250, 100));
        QCOMPARE(grownTo(sel, {150, 20}, {}, screen), QRect(100, 20, 200, 180));
        QCOMPARE(grownTo(sel, {499, 399}, {}, screen), QRect(100, 100, 400, 300));
        QCOMPARE(grownTo(sel, {0, 799}, {}, screen), QRect(0, 100, 300, 700));
        // A shape held: the corner goes as a dragged one does.
        const QRect square(100, 100, 100, 100);
        QCOMPARE(grownTo(square, {299, 249}, QSize(1, 1), screen),
            keepRatio(QRect(100, 100, 200, 150), square, Handle::BottomRight, QSize(1, 1), screen));
        const QRect kept = grownTo(square, {299, 249}, QSize(1, 1), screen);
        QCOMPARE(kept.width(), kept.height());
    }

    // A click beside the selection grows it out to the point (PixPin does the
    // same); a drag there still draws a new one.
    void clickOutsideGrowsSelectionDragOutsideReplacesIt()
    {
        Rig rig;
        rig.begin();
        rig.drag({100, 100}, {199, 199});
        QSignalSpy changed(&rig.session, &CaptureSession::selectionChanged);
        rig.click({599, 399});
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 500, 300));
        QCOMPARE(changed.count(), 1);
        rig.click({150, 50}); // above only: the top edge
        QCOMPARE(rig.session.selectionRect(), QRect(100, 50, 500, 350));
        rig.click({300, 300}); // inside: nothing
        QCOMPARE(rig.session.selectionRect(), QRect(100, 50, 500, 350));
        rig.drag({700, 600}, {799, 649});
        QCOMPARE(rig.session.selectionRect(), QRect(700, 600, 100, 50));
        // Shift+click outside unions with the detected element under the cursor (#776).
        CaptureSession::Windows w {{QRect(0, 0, 1000, 700)},
            [](std::size_t) { return std::vector<QRect> {{100, 100, 400, 40}, {100, 144, 400, 40}, {100, 188, 400, 40}}; }};
        rig.session.begin({&rig.screen}, std::move(w));
        rig.click({150, 120});
        rig.session.pointerMove(0, {150, 160}, Qt::ShiftModifier);
        QVERIFY(rig.screen.hover() == QRect(100, 144, 400, 40) && rig.screen.hoverAdds());
        auto shiftClick = [&](QPoint pt) { rig.session.pointerPress(0, pt, Qt::LeftButton, Qt::ShiftModifier); rig.session.pointerRelease(0, pt, Qt::LeftButton); };
        shiftClick({150, 160});
        QVERIFY(rig.session.selectionRect() == QRect(100, 100, 400, 84) && !rig.screen.hoverAdds());
        shiftClick({150, 200});
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 400, 128));
    }

    // The second click of a double click beside the selection lands on the
    // edge the first one moved there: it must not copy (or drag that edge).
    void doubleClickOutsideGrowsOnceAndDoesNotCopy()
    {
        Rig rig;
        rig.begin();
        rig.drag({100, 100}, {199, 199});
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.click({399, 299});
        rig.session.pointerPress(0, {399, 299}, Qt::LeftButton);
        rig.session.doubleClick(0, {399, 299});
        rig.session.pointerRelease(0, {399, 299}, Qt::LeftButton);
        QCOMPARE(finished.count(), 0);
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 300, 200));
        // A double click in it afterwards copies as ever.
        rig.click({200, 200});
        rig.session.pointerPress(0, {200, 200}, Qt::LeftButton);
        rig.session.doubleClick(0, {200, 200});
        rig.session.pointerRelease(0, {200, 200}, Qt::LeftButton);
        QCOMPARE(finished.count(), 1);
    }

    void clickOutsideGrowsOntoTheOtherMonitor()
    {
        Rig rig;
        CaptureScreen other {1};
        rig.beginTwo(other);
        rig.drag({800, 300}, {899, 399});
        rig.session.pointerMove(1, {100, 200}); // desktop (1100, 300)
        rig.session.pointerPress(1, {100, 200}, Qt::LeftButton);
        rig.session.pointerRelease(1, {100, 200}, Qt::LeftButton);
        QCOMPARE(rig.session.selectionScreen(), CaptureSession::kDesktop);
        QCOMPARE(rig.session.selectionRect(), QRect(800, 300, 301, 100));
    }

    void arrowsNudgeAndShiftResizes()
    {
        Rig rig;
        rig.begin();
        rig.drag({100, 100}, {199, 199});
        rig.session.key(Qt::Key_Right, Qt::NoModifier);
        rig.session.key(Qt::Key_Down, Qt::NoModifier);
        QCOMPARE(rig.session.selectionRect(), QRect(101, 101, 100, 100));
        rig.session.key(Qt::Key_Left, Qt::ShiftModifier);
        QCOMPARE(rig.session.selectionRect(), QRect(101, 101, 99, 100));
        rig.session.key(Qt::Key_Down, Qt::ShiftModifier);
        QCOMPARE(rig.session.selectionRect(), QRect(101, 101, 99, 101));
    }

    void arrowsWithoutSelectionMoveTheCursor()
    {
        Rig rig;
        rig.begin();
        QSignalSpy moves(&rig.session, &CaptureSession::cursorMoveRequested);
        rig.session.pointerMove(0, {0, 0});
        rig.session.key(Qt::Key_Left, Qt::NoModifier); // already at the edge
        rig.session.key(Qt::Key_Down, Qt::NoModifier);
        QCOMPARE(moves.count(), 2);
        QCOMPARE(moves[0][0].toPoint(), QPoint(0, 0));
        QCOMPARE(moves[1][0].toPoint(), QPoint(0, 1));
    }

    // The right button steps back: a selection with nothing drawn in it goes
    // back to picking, and from there the capture ends.
    void rightClickClearsThenCancels()
    {
        Rig rig;
        rig.begin();
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.drag({100, 100}, {199, 199});
        rig.session.pointerPress(0, {150, 150}, Qt::RightButton);
        QVERIFY(!rig.session.hasSelection());
        QVERIFY(rig.screen.dimmed()); // back to hover: outside the prospective selection stays dim
        QCOMPARE(finished.count(), 0);
        // With a maximized window under the pointer this screen looks as before
        // the capture, another monitor still dark: said that it goes on.
        QCOMPARE(rig.screen.notice(), u"已取消选区 · 再点一次右键退出截图"_s);
        rig.session.pointerPress(0, {50, 50}, Qt::RightButton);
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Cancel);
    }

    // Esc ends the capture at once where there is nothing to lose (GitHub
    // #580): a window clicked or an area dragged, no tool taken up, nothing
    // drawn. One press, as the toolbar's 取消 is one click. With a tool on it
    // first puts the tool down, and with annotations it first puts them away
    // (escapePutsAnnotationsDownThenCancels).
    void escapeLeavesABareSelection()
    {
        const QRect window(120, 120, 200, 200);
        for (const bool clicked : {true, false}) {
            Rig rig;
            rig.tops = {window};
            rig.begin();
            QSignalSpy finished(&rig.session, &CaptureSession::finished);
            if (clicked) {
                rig.session.pointerMove(0, {200, 200});
                rig.click({200, 200});
                QCOMPARE(rig.session.selectionRect(), window);
            } else {
                rig.drag({100, 100}, {199, 199});
            }
            QVERIFY(rig.session.key(Qt::Key_Escape, Qt::NoModifier));
            QCOMPARE(finished.count(), 1);
            QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Cancel);
        }
        // A tool taken up and nothing drawn: Esc puts the tool down, the next one leaves.
        Rig rig;
        rig.begin();
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.drag({100, 100}, {399, 399});
        rig.session.key(Qt::Key_E, Qt::NoModifier);
        QVERIFY(rig.session.annotation()->tool() >= 0);
        rig.session.key(Qt::Key_Escape, Qt::NoModifier);
        QCOMPARE(rig.session.annotation()->tool(), -1);
        QVERIFY(rig.session.hasSelection());
        QCOMPARE(finished.count(), 0);
        rig.session.key(Qt::Key_Escape, Qt::NoModifier);
        QCOMPARE(finished.count(), 1);
        // Before a selection it ends the capture, as it always did.
        Rig hovering;
        hovering.begin();
        QSignalSpy left(&hovering.session, &CaptureSession::finished);
        hovering.session.pointerMove(0, {300, 300});
        hovering.session.key(Qt::Key_Escape, Qt::NoModifier);
        QCOMPARE(left.count(), 1);
    }

    void escapeDuringDragGoesBack()
    {
        Rig rig;
        rig.begin();
        rig.drag({100, 100}, {199, 199});
        rig.session.pointerMove(0, {199, 150});
        rig.session.pointerPress(0, {199, 150}, Qt::LeftButton); // the right edge
        rig.session.pointerMove(0, {400, 150});
        QVERIFY(rig.screen.adjusting());
        rig.session.key(Qt::Key_Escape, Qt::NoModifier);
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 100, 100));
        QVERIFY(!rig.screen.adjusting());
    }

    void doubleClickInsideCopiesAsIs()
    {
        Rig rig;
        rig.begin();
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.drag({100, 100}, {199, 199});
        // A double click: press, release, then the second press (Adjusting: Move).
        rig.click({150, 150});
        rig.session.pointerPress(0, {150, 150}, Qt::LeftButton);
        rig.session.doubleClick(0, {150, 150});
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Copy);
        QCOMPARE(finished[0][2].toRect(), QRect(100, 100, 100, 100));
    }

    void ctrlSSavesAndColourCopies()
    {
        Rig rig;
        rig.begin();
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        QSignalSpy colors(&rig.session, &CaptureSession::colorCopied);
        rig.session.pointerMove(0, {10, 10});
        QCOMPARE(rig.screen.color(), u"#ABCDEF"_s);
        QCOMPARE(rig.screen.loupe().size(), QSize(CaptureScreen::kLoupeCells, CaptureScreen::kLoupeCells));
        QCOMPARE(rig.screen.loupe().pixel(CaptureScreen::kLoupeCells / 2, CaptureScreen::kLoupeCells / 2),
            qRgb(0xAB, 0xCD, 0xEF));
        const qint64 loupe = rig.screen.loupe().cacheKey();
        rig.screen.setColorFormat(ColorFormat::Rgb);
        QCOMPARE(rig.screen.loupe().cacheKey(), loupe); // changing text does not upload the same pixels again
        rig.screen.setColorFormat(ColorFormat::Hex);
        QVERIFY(rig.session.key(Qt::Key_C, Qt::NoModifier));
        QCOMPARE(colors.count(), 1);
        QCOMPARE(colors[0][0].toString(), u"#ABCDEF"_s);
        QCOMPARE(finished.count(), 1); // and the capture ends, as with Ctrl+C
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Cancel);
        rig.begin();
        QVERIFY(rig.session.key(Qt::Key_S, Qt::NoModifier)); // S alone: cursor down
        rig.drag({100, 100}, {199, 199});
        QVERIFY(rig.session.key(Qt::Key_S, Qt::ControlModifier));
        QCOMPARE(finished.count(), 2);
        QCOMPARE(finished[1][0].value<CaptureSession::Action>(), CaptureSession::Action::Save);
    }

    void magnifierCanBeTurnedOff()
    {
        Rig rig;
        rig.begin();
        rig.session.setMagnifier(false);
        rig.session.pointerMove(0, {50, 50});
        QVERIFY(!rig.screen.magnifierShown());
        rig.session.setMagnifier(true);
        rig.session.pointerMove(0, {60, 60});
        QVERIFY(rig.screen.magnifierShown());
    }

    void magnifierOnlyOverASelectionMade()
    {
        Rig rig;
        rig.begin();
        rig.session.pointerMove(0, {50, 50});
        QVERIFY(rig.screen.magnifierShown()); // picking: everywhere
        rig.session.pointerMove(0, {100, 100});
        rig.session.pointerPress(0, {100, 100}, Qt::LeftButton);
        rig.session.pointerMove(0, {300, 300});
        QVERIFY(rig.screen.magnifierShown()); // drawing: everywhere
        rig.session.pointerMove(0, {199, 199});
        rig.session.pointerRelease(0, {199, 199}, Qt::LeftButton);
        QVERIFY(rig.screen.magnifierShown()); // made: over it
        rig.session.pointerMove(0, {200, 150});
        QVERIFY(rig.screen.magnifierShown()); // and on its frame
        rig.session.pointerMove(0, {204, 150});
        QVERIFY(!rig.screen.magnifierShown()); // on the handle beyond it: not until it is dragged
        rig.session.pointerPress(0, {204, 150}, Qt::LeftButton);
        rig.session.pointerMove(0, {230, 150});
        QVERIFY(rig.screen.magnifierShown());
        rig.session.pointerRelease(0, {230, 150}, Qt::LeftButton);
        rig.session.pointerMove(0, {300, 150});
        QVERIFY(!rig.screen.magnifierShown()); // beside it: gone
        QSignalSpy colors(&rig.session, &CaptureSession::colorCopied);
        QVERIFY(rig.session.key(Qt::Key_C, Qt::NoModifier));
        QCOMPARE(colors.count(), 0); // no colour copied that is not shown
        rig.session.pointerMove(0, {150, 150});
        QVERIFY(rig.screen.magnifierShown());
        rig.session.mouseLeft(0); // onto the toolbar
        QVERIFY(!rig.screen.magnifierShown());
        rig.session.pointerMove(0, {150, 151});
        QVERIFY(rig.screen.magnifierShown());
        rig.session.pointerMove(0, {101, 150});
        for (int i = 0; i < 20; ++i)
            rig.session.key(Qt::Key_Right, Qt::NoModifier); // the selection moves away from the cursor
        QCOMPARE(rig.session.selectionRect().left(), 120);
        QVERIFY(!rig.screen.magnifierShown());
        rig.session.pointerPress(0, {101, 150}, Qt::RightButton); // back to picking, the cursor where it was
        QVERIFY(rig.screen.magnifierShown());
        rig.drag({100, 100}, {199, 199});
        rig.session.pointerMove(0, {300, 300});
        rig.session.pointerPress(0, {300, 300}, Qt::LeftButton); // beside it: a click keeps it
        QVERIFY(!rig.screen.magnifierShown());
        rig.session.pointerMove(0, {400, 400}); // a drag draws a new one
        QVERIFY(rig.screen.magnifierShown());
    }

    // The magnifier is for a pixel: an edge to place, a colour to read. Where
    // the pointer draws or holds an annotation it only covered the work.
    void magnifierGivesWayToTheAnnotations()
    {
        using annot::Kind;
        Rig rig;
        rig.begin();
        rig.drag({100, 100}, {499, 399});
        rig.session.pointerMove(0, {300, 300});
        QVERIFY(rig.screen.magnifierShown()); // no tool: the colour there
        QSignalSpy colors(&rig.session, &CaptureSession::colorCopied);
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        QSignalSpy formats(&rig.session, &CaptureSession::colorFormatChanged);

        // A tool chosen by its key, the pointer where it was: gone at once.
        rig.session.annotation()->setTool(toolOf(Kind::Pen));
        QVERIFY(!rig.screen.magnifierShown());
        rig.session.pointerMove(0, {310, 300});
        QVERIFY(!rig.screen.magnifierShown());
        rig.session.pointerMove(0, {499, 300}); // on the selection's frame with it: not until it is dragged
        QVERIFY(!rig.screen.magnifierShown());
        rig.session.pointerMove(0, {310, 300});
        // What went with the magnifier goes with it: C ended the capture, a Shift alone changed the format.
        QVERIFY(rig.session.key(Qt::Key_C, Qt::NoModifier));
        rig.session.key(Qt::Key_Shift, Qt::ShiftModifier);
        rig.session.keyReleased(Qt::Key_Shift);
        QCOMPARE(colors.count(), 0);
        QCOMPARE(finished.count(), 0);
        QCOMPARE(formats.count(), 0);
        // The stroke itself.
        rig.session.pointerPress(0, {310, 300}, Qt::LeftButton);
        rig.session.pointerMove(0, {340, 320});
        QVERIFY(!rig.screen.magnifierShown());
        rig.session.pointerMove(0, {360, 340});
        rig.session.pointerRelease(0, {360, 340}, Qt::LeftButton);
        QVERIFY(!rig.screen.magnifierShown());
        QCOMPARE(rig.session.annotation()->itemCount(), 1);
        // An edge of the selection dragged with the tool on: there to place it by.
        rig.session.pointerMove(0, {499, 250});
        rig.session.pointerPress(0, {499, 250}, Qt::LeftButton);
        rig.session.pointerMove(0, {520, 250});
        QVERIFY(rig.screen.magnifierShown());
        rig.session.pointerRelease(0, {520, 250}, Qt::LeftButton);
        QVERIFY(!rig.screen.magnifierShown());

        // The eyedropper aims at one pixel: back while it is on.
        rig.session.pointerMove(0, {200, 200});
        rig.session.annotation()->pickColor(true);
        QVERIFY(rig.session.annotation()->picking());
        QVERIFY(rig.screen.magnifierShown());
        rig.session.pointerMove(0, {201, 200});
        QVERIFY(rig.screen.magnifierShown());
        rig.click({201, 200}); // taken
        QVERIFY(!rig.session.annotation()->picking());
        QVERIFY(!rig.screen.magnifierShown());

        // No tool: over the bare picture again, not over what was drawn.
        rig.session.annotation()->setTool(-1);
        rig.session.pointerMove(0, {200, 200});
        QVERIFY(rig.screen.magnifierShown());
        rig.session.pointerMove(0, {340, 320}); // on the stroke: a press would move it
        QVERIFY(!rig.screen.magnifierShown());
        rig.session.pointerPress(0, {340, 320}, Qt::LeftButton);
        rig.session.pointerMove(0, {350, 330});
        QVERIFY(!rig.screen.magnifierShown());
        rig.session.pointerRelease(0, {350, 330}, Qt::LeftButton);
        QVERIFY(!rig.screen.magnifierShown());
    }

    // Moving the whole selection: the pixel under the hand says nothing of where its edges go.
    void magnifierAwayWhileTheSelectionIsMoved()
    {
        Rig rig;
        rig.begin();
        rig.drag({100, 100}, {299, 299});
        rig.session.pointerMove(0, {200, 200});
        QVERIFY(rig.screen.magnifierShown());
        rig.session.pointerPress(0, {200, 200}, Qt::LeftButton);
        QVERIFY(rig.screen.magnifierShown()); // a click alone does not blink it
        rig.session.pointerMove(0, {260, 240});
        QCOMPARE(rig.session.selectionRect().topLeft(), QPoint(160, 140));
        QVERIFY(!rig.screen.magnifierShown());
        rig.session.pointerRelease(0, {260, 240}, Qt::LeftButton);
        QVERIFY(rig.screen.magnifierShown()); // at rest over it again
    }

    void f3PinsAndTheToolbarReads()
    {
        Rig rig;
        rig.begin();
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.drag({100, 100}, {199, 149});
        QVERIFY(rig.session.key(Qt::Key_F3, Qt::NoModifier));
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Pin);
        QCOMPARE(finished[0][2].toRect(), QRect(100, 100, 100, 50));
        rig.begin();
        rig.drag({10, 20}, {59, 39});
        rig.session.act(int(CaptureSession::Action::Ocr)); // the toolbar's 识别文字
        QCOMPARE(finished.count(), 2);
        QCOMPARE(finished[1][0].value<CaptureSession::Action>(), CaptureSession::Action::Ocr);
        QCOMPARE(finished[1][2].toRect(), QRect(10, 20, 50, 20));
        rig.begin();
        rig.drag({10, 20}, {59, 39});
        rig.session.act(99); // reject unknown actions even with a live selection
        QCOMPARE(finished.count(), 2);
        rig.session.act(int(CaptureSession::Action::OcrTable));
        QCOMPARE(finished.count(), 3);
        QCOMPARE(finished[2][0].value<CaptureSession::Action>(), CaptureSession::Action::OcrTable);
        QCOMPARE(finished[2][2].toRect(), QRect(10, 20, 50, 20));
    }

    // 挂到晾衣绳 (F4, the toolbar, a mouse button): where the picture goes when
    // the user sends it there. With the line off it says so and the capture goes on.
    void hangIsAWayOutOnlyWithTheLineOn()
    {
        Rig rig;
        rig.begin();
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.drag({10, 20}, {209, 319});
        QVERIFY(!rig.session.lineAvailable());
        QVERIFY(!rig.session.keyHintRows().contains(u"hang"_s));
        QVERIFY(rig.session.key(Qt::Key_F4, {}));
        QCOMPARE(finished.count(), 0);
        QVERIFY(!rig.screen.notice().isEmpty());
        QVERIFY(rig.session.hasSelection()); // nothing lost
        rig.session.act(int(CaptureSession::Action::Hang));
        QCOMPARE(finished.count(), 0);

        QSignalSpy available(&rig.session, &CaptureSession::lineAvailableChanged);
        rig.session.setLineAvailable(true);
        rig.session.setLineAvailable(true);
        QCOMPARE(available.count(), 1);
        const QStringList rows = rig.session.keyHintRows();
        QCOMPARE(rows.indexOf(u"hang"_s), rows.indexOf(u"pin"_s) + 1); // beside 贴到屏幕
        QVERIFY(rig.session.key(Qt::Key_F4, {}));
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Hang);
        QCOMPARE(finished[0][2].toRect(), QRect(10, 20, 200, 300));

        // The key cleared: no row in the hints; the toolbar's button still hangs.
        rig.begin();
        CaptureKeys keys;
        keys.set(KeyAction::Hang, {});
        rig.session.annotation()->setKeys(keys);
        rig.drag({10, 20}, {209, 319});
        QVERIFY(!rig.session.keyHintRows().contains(u"hang"_s));
        rig.session.act(int(CaptureSession::Action::Hang));
        QCOMPARE(finished.count(), 2);
        QCOMPARE(finished[1][0].value<CaptureSession::Action>(), CaptureSession::Action::Hang);
    }

    void ctrlLStartsALongScreenshotWithoutAnnotations()
    {
        Rig rig;
        rig.begin();
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.drag({100, 100}, {499, 399});
        drawRect(rig, {150, 150}, {300, 250});
        QVERIFY(rig.session.key(Qt::Key_L, Qt::ControlModifier));
        QCOMPARE(finished.count(), 0); // 先完成或放弃标注
        QVERIFY(!rig.screen.notice().isEmpty());
        rig.session.act(int(CaptureSession::Action::Long)); // the toolbar's 长截图 alike
        QCOMPARE(finished.count(), 0);
        rig.begin();
        rig.drag({10, 20}, {49, 319}); // 40 px wide: too narrow to scroll
        QVERIFY(rig.session.key(Qt::Key_L, Qt::ControlModifier));
        QCOMPARE(finished.count(), 0);
        QVERIFY(!rig.screen.notice().isEmpty());
        rig.begin();
        rig.drag({10, 20}, {209, 319});
        QVERIFY(rig.session.key(Qt::Key_L, Qt::ControlModifier));
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Long);
        QCOMPARE(finished[0][2].toRect(), QRect(10, 20, 200, 300));
    }

    void flyoutIsPickedOverTheWindows()
    {
        Rig rig;
        rig.tops = {QRect(0, 0, 1000, 700)}; // a window under the Start menu
        rig.children = {{QRect(50, 50, 200, 100)}};
        rig.begin();
        rig.session.pointerMove(0, {60, 60});
        QCOMPARE(rig.screen.hover(), QRect(50, 50, 200, 100));
        // Found once the menu closed, while the cursor is already there.
        rig.session.setFlyout(QRect(40, 40, 300, 400));
        QCOMPARE(rig.screen.hover(), QRect(40, 40, 300, 400)); // no controls of its own
        rig.session.pointerMove(0, {600, 600}); // beside it: the window again
        QCOMPARE(rig.screen.hover(), QRect(0, 0, 1000, 700));
        rig.session.pointerMove(0, {60, 60});
        rig.session.wheel(0, {60, 60}, 1);
        QCOMPARE(rig.screen.hover(), QRect(0, 0, 1000, 800)); // out: the screen
        rig.session.end();
        rig.begin(); // the next capture has none
        rig.session.pointerMove(0, {60, 60});
        QCOMPARE(rig.screen.hover(), QRect(50, 50, 200, 100));
    }

    void copyOnSelectFinishesAtOnce()
    {
        Rig rig;
        rig.session.setCopyOnSelect(true);
        rig.begin();
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.drag({100, 100}, {199, 199});
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][2].toRect(), QRect(100, 100, 100, 100));
    }

    // 识别屏幕文字 (#198): a drag let go of or a click on a window reads its
    // words at once (copy-on-select or not); Esc and the right button end
    // it; the keys that take, save, pin or bring back a picture do nothing;
    // the corner hints are only the pointer's; end() leaves a normal capture.
    void ocrOnlyCapture()
    {
        using Action = CaptureSession::Action;
        const auto actionOf = [](const QList<QVariant>& call) { return call[0].value<Action>(); };
        {
            Rig rig;
            rig.session.setCopyOnSelect(true);
            rig.session.setOcrOnly(true);
            rig.begin();
            QVERIFY(rig.session.ocrOnly());
            QCOMPARE(rig.session.keyHintRows(), (QStringList {u"wheel"_s, u"tab"_s, u"wasd"_s, u"quit"_s}));
            QSignalSpy finished(&rig.session, &CaptureSession::finished);
            rig.drag({100, 100}, {199, 149});
            QCOMPARE(finished.count(), 1);
            QCOMPARE(actionOf(finished[0]), Action::OcrCopy);
            QCOMPARE(finished[0][2].toRect(), QRect(100, 100, 100, 50));
            rig.session.end();
            QVERIFY(!rig.session.ocrOnly());
        }
        {
            Rig rig;
            rig.tops = {QRect(50, 50, 400, 300)};
            rig.session.setOcrOnly(true);
            rig.begin();
            QSignalSpy finished(&rig.session, &CaptureSession::finished);
            rig.click({60, 60}); // the window under it
            QCOMPARE(finished.count(), 1);
            QCOMPARE(actionOf(finished[0]), Action::OcrCopy);
            QCOMPARE(finished[0][2].toRect(), QRect(50, 50, 400, 300));
        }
        {
            Rig rig;
            rig.session.setOcrOnly(true);
            rig.begin();
            QSignalSpy finished(&rig.session, &CaptureSession::finished);
            rig.session.pointerMove(0, {300, 300});
            for (const auto& [key, mods] : std::initializer_list<std::pair<int, Qt::KeyboardModifiers>> {
                     {Qt::Key_F3, {}}, {Qt::Key_S, Qt::ControlModifier}, {Qt::Key_C, Qt::ControlModifier}, {Qt::Key_Comma, {}},
                     {Qt::Key_R, {}}, {Qt::Key_L, Qt::ControlModifier}, {Qt::Key_Q, {}}, {Qt::Key_H, {}}, {Qt::Key_1, {}},
                     {Qt::Key_D, Qt::ControlModifier | Qt::ShiftModifier}, {Qt::Key_R, Qt::ControlModifier}})
                rig.session.key(key, mods);
            QCOMPARE(finished.count(), 0);
            QVERIFY(!rig.session.hasSelection());
            // A press, then the right button while dragging: the capture ends, not just the drag.
            rig.session.pointerPress(0, {300, 300}, Qt::LeftButton);
            rig.session.pointerMove(0, {400, 400});
            rig.session.pointerPress(0, {400, 400}, Qt::RightButton);
            QCOMPARE(finished.count(), 1);
            QCOMPARE(actionOf(finished[0]), Action::Cancel);
        }
        {
            Rig rig;
            rig.session.setOcrOnly(true);
            rig.begin();
            QSignalSpy finished(&rig.session, &CaptureSession::finished);
            rig.session.pointerMove(0, {300, 300});
            rig.session.key(Qt::Key_Escape, Qt::NoModifier);
            QCOMPARE(finished.count(), 1);
            QCOMPARE(actionOf(finished[0]), Action::Cancel);
            rig.session.end();
            // The next capture is a normal one: a drag leaves a selection to work on.
            rig.begin();
            QVERIFY(!rig.session.ocrOnly());
            QSignalSpy next(&rig.session, &CaptureSession::finished);
            rig.drag({100, 100}, {199, 199});
            QCOMPARE(next.count(), 0);
            QVERIFY(rig.session.hasSelection());
        }
    }

    // 截图并直接贴图 (#450): QuickMode::Pin pins on release, click or Enter
    // regardless of copyOnSelect/pinOnCopy, keeps the size chip visible (!ocrOnly),
    // remembers the selection, ignores Shift+C/other actions, and resets on end().
    void pinOnlyCapture()
    {
        using Action = CaptureSession::Action;
        using QuickMode = CaptureSession::QuickMode;
        const auto actionOf = [](const QList<QVariant>& call) { return call[0].value<Action>(); };
        {
            Rig rig;
            rig.session.setCopyOnSelect(true);
            rig.session.setPinOnCopy(true);
            rig.session.setQuickMode(QuickMode::Pin);
            rig.begin();
            QVERIFY(rig.session.quickPicking());
            QVERIFY(!rig.session.ocrOnly());
            QCOMPARE(rig.session.quickMode(), QuickMode::Pin);
            QCOMPARE(rig.session.keyHintRows(), (QStringList {u"wheel"_s, u"tab"_s, u"wasd"_s, u"quit"_s}));
            QSignalSpy finished(&rig.session, &CaptureSession::finished);
            rig.drag({100, 100}, {249, 179});
            QCOMPARE(finished.count(), 1);
            QCOMPARE(actionOf(finished[0]), Action::Pin);
            QCOMPARE(finished[0][2].toRect(), QRect(100, 100, 150, 80));
            QCOMPARE(rig.session.selectionHistoryCount(), 1);
            rig.session.end();
            QVERIFY(!rig.session.quickPicking());
            QCOMPARE(rig.session.quickMode(), QuickMode::None);
        }
        {
            Rig rig;
            rig.tops = {QRect(50, 50, 400, 300)};
            rig.session.setQuickMode(QuickMode::Pin);
            rig.begin();
            QSignalSpy finished(&rig.session, &CaptureSession::finished);
            rig.click({60, 60});
            QCOMPARE(finished.count(), 1);
            QCOMPARE(actionOf(finished[0]), Action::Pin);
            QCOMPARE(finished[0][2].toRect(), QRect(50, 50, 400, 300));
        }
        {
            Rig rig;
            rig.tops = {QRect(80, 90, 320, 200)};
            rig.session.setQuickMode(QuickMode::Pin);
            rig.begin();
            QSignalSpy finished(&rig.session, &CaptureSession::finished);
            rig.session.pointerMove(0, {120, 120});
            rig.session.key(Qt::Key_C, Qt::ShiftModifier); // OCR shortcut ignored in Pin mode
            QCOMPARE(finished.count(), 0);
            rig.session.key(Qt::Key_Return, Qt::NoModifier);
            QCOMPARE(finished.count(), 1);
            QCOMPARE(actionOf(finished[0]), Action::Pin);
            QCOMPARE(finished[0][2].toRect(), QRect(80, 90, 320, 200));
        }
        {
            Rig rig;
            rig.session.setQuickMode(QuickMode::Pin);
            rig.begin();
            QSignalSpy finished(&rig.session, &CaptureSession::finished);
            rig.session.pointerMove(0, {200, 200});
            rig.session.key(Qt::Key_Escape, Qt::NoModifier);
            QCOMPARE(finished.count(), 1);
            QCOMPARE(actionOf(finished[0]), Action::Cancel);
            rig.session.end();
            rig.begin();
            QVERIFY(!rig.session.quickPicking());
            QSignalSpy next(&rig.session, &CaptureSession::finished);
            rig.drag({100, 100}, {199, 199});
            QCOMPARE(next.count(), 0);
            QVERIFY(rig.session.hasSelection());
        }
    }

    // 截图并直接复制 (#612): QuickMode::Copy copies on release, click or Enter
    // with 选好就复制 off, as that switch does for every capture (so 复制截图时
    // 同时贴图 pins it too); no toolbar's keys, and the capture after it is an
    // ordinary one, which keeps its selection to work on.
    void copyOnlyCapture()
    {
        using Action = CaptureSession::Action;
        using QuickMode = CaptureSession::QuickMode;
        const auto actionOf = [](const QList<QVariant>& call) { return call[0].value<Action>(); };
        {
            Rig rig;
            rig.session.setQuickMode(QuickMode::Copy);
            rig.begin();
            QVERIFY(rig.session.quickPicking());
            QVERIFY(!rig.session.ocrOnly()); // the size chip stays, as for a picture pinned
            QCOMPARE(rig.session.keyHintRows(), (QStringList {u"wheel"_s, u"tab"_s, u"wasd"_s, u"quit"_s}));
            QSignalSpy finished(&rig.session, &CaptureSession::finished);
            rig.drag({100, 100}, {249, 179});
            QCOMPARE(finished.count(), 1);
            QCOMPARE(actionOf(finished[0]), Action::Copy);
            QCOMPARE(finished[0][2].toRect(), QRect(100, 100, 150, 80));
            QCOMPARE(rig.session.selectionHistoryCount(), 1);
            rig.session.end();
            QCOMPARE(rig.session.quickMode(), QuickMode::None);
            // The capture's own key next: the selection stays, to be annotated.
            rig.begin();
            QSignalSpy next(&rig.session, &CaptureSession::finished);
            rig.drag({100, 100}, {199, 199});
            QCOMPARE(next.count(), 0);
            QVERIFY(rig.session.hasSelection());
        }
        {
            Rig rig;
            rig.tops = {QRect(50, 50, 400, 300)};
            rig.session.setPinOnCopy(true);
            rig.session.setQuickMode(QuickMode::Copy);
            rig.begin();
            QSignalSpy finished(&rig.session, &CaptureSession::finished);
            rig.click({60, 60});
            QCOMPARE(finished.count(), 1);
            QCOMPARE(actionOf(finished[0]), Action::CopyPin);
            QCOMPARE(finished[0][2].toRect(), QRect(50, 50, 400, 300));
        }
        {
            Rig rig;
            rig.tops = {QRect(80, 90, 320, 200)};
            rig.session.setQuickMode(QuickMode::Copy);
            rig.begin();
            QSignalSpy finished(&rig.session, &CaptureSession::finished);
            rig.session.pointerMove(0, {120, 120});
            for (const auto& [key, mods] : std::initializer_list<std::pair<int, Qt::KeyboardModifiers>> {
                     {Qt::Key_F3, {}}, {Qt::Key_S, Qt::ControlModifier}, {Qt::Key_C, Qt::ShiftModifier}, {Qt::Key_R, {}},
                     {Qt::Key_1, {}}})
                rig.session.key(key, mods);
            QCOMPARE(finished.count(), 0);
            rig.session.key(Qt::Key_Return, Qt::NoModifier);
            QCOMPARE(finished.count(), 1);
            QCOMPARE(actionOf(finished[0]), Action::Copy);
            QCOMPARE(finished[0][2].toRect(), QRect(80, 90, 320, 200));
        }
        {
            Rig rig;
            rig.session.setQuickMode(QuickMode::Copy);
            rig.begin();
            QSignalSpy finished(&rig.session, &CaptureSession::finished);
            rig.session.pointerMove(0, {200, 200});
            rig.session.key(Qt::Key_Escape, Qt::NoModifier);
            QCOMPARE(finished.count(), 1);
            QCOMPARE(actionOf(finished[0]), Action::Cancel);
        }
    }

    // 录屏 and 长截图 by name (the search box, the tray): the region picked goes
    // straight on, with no toolbar. One too small for either is said so, and
    // picked again: the picking has nothing else to go on with.
    void recordAndLongOnlyCaptures()
    {
        using Action = CaptureSession::Action;
        using QuickMode = CaptureSession::QuickMode;
        const auto actionOf = [](const QList<QVariant>& call) { return call[0].value<Action>(); };
        for (const auto& [mode, action] : {std::pair {QuickMode::Record, Action::Record}, std::pair {QuickMode::Long, Action::Long}}) {
            {
                Rig rig;
                rig.session.setQuickMode(mode);
                rig.begin();
                QVERIFY(rig.session.quickPicking());
                QCOMPARE(rig.session.keyHintRows(), (QStringList {u"wheel"_s, u"tab"_s, u"wasd"_s, u"quit"_s}));
                QSignalSpy finished(&rig.session, &CaptureSession::finished);
                rig.drag({100, 100}, {399, 299});
                QCOMPARE(finished.count(), 1);
                QCOMPARE(actionOf(finished[0]), action);
                QCOMPARE(finished[0][2].toRect(), QRect(100, 100, 300, 200));
            }
            {
                Rig rig;
                rig.session.setQuickMode(mode);
                rig.begin();
                QSignalSpy finished(&rig.session, &CaptureSession::finished);
                const int tooShort = CaptureSession::kLongMinimum - 8;
                rig.drag({100, 100}, {100 + tooShort, 100 + tooShort});
                QCOMPARE(finished.count(), 0);
                QVERIFY(!rig.session.hasSelection());
                QVERIFY(rig.session.quickPicking());
                rig.drag({100, 100}, {399, 299}); // again, large enough
                QCOMPARE(finished.count(), 1);
                QCOMPARE(actionOf(finished[0]), action);
            }
            {
                Rig rig;
                rig.session.setQuickMode(mode);
                rig.begin();
                QSignalSpy finished(&rig.session, &CaptureSession::finished);
                rig.session.pointerMove(0, {200, 200});
                rig.session.key(Qt::Key_Escape, Qt::NoModifier);
                QCOMPARE(finished.count(), 1);
                QCOMPARE(actionOf(finished[0]), Action::Cancel);
            }
        }
    }

    void logicalInputAtFractionalScale()
    {
        // 150 %: Qt's logical position × 1.5 is the physical pixel again.
        Rig rig(1.5);
        rig.begin();
        rig.session.mouseMoved(0, 101 / 1.5, 51 / 1.5);
        QCOMPARE(rig.screen.cursor(), QPoint(101, 51));
        // The handle reach, 6 px at 100 %, is 9 px at 150 %.
        rig.drag({100, 100}, {199, 199});
        rig.session.pointerMove(0, {208, 150});
        QCOMPARE(rig.screen.cursorShape(), int(Qt::SizeHorCursor));
    }

    void endClearsState()
    {
        Rig rig;
        rig.begin();
        rig.drag({100, 100}, {199, 199});
        rig.session.end();
        QVERIFY(!rig.session.active());
        QCOMPARE(rig.screen.selection(), QRect());
        QVERIFY(!rig.screen.cursorHere());
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.session.key(Qt::Key_Return, Qt::NoModifier); // nothing after the end
        QCOMPARE(finished.count(), 0);
    }

    // ---- annotating (AnnotationModel under the session) -------------------
    void polylineSurvivesDoubleClickRouting()
    {
        Rig rig;
        rig.begin();
        rig.drag({100, 100}, {700, 500});
        QVERIFY(rig.session.key(Qt::Key_L, {}));
        auto* model = rig.session.annotation();
        model->setPanel({{u"lineMode"_s, u"polyline"_s}});
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.click({150, 150});
        rig.session.pointerMove(0, {350, 170});
        QVERIFY(model->pathActive());
        QCOMPARE(model->document().items.first().points.last(), QPointF(350.5, 170.5));
        rig.click({350, 170});
        // Qt delivers the second press before doubleClick.
        rig.session.pointerPress(0, {350, 170}, Qt::LeftButton);
        rig.session.doubleClick(0, {350, 170});
        rig.session.pointerRelease(0, {350, 170}, Qt::LeftButton);
        QVERIFY(!model->pathActive());
        QCOMPARE(model->itemCount(), 1);
        QCOMPARE(model->document().items.first().points.size(), 2);
        QVERIFY(finished.isEmpty());
        rig.click({450, 250});
        rig.click({550, 300});
        rig.session.pointerPress(0, {550, 300}, Qt::RightButton);
        QVERIFY(!model->pathActive());
        QCOMPARE(model->itemCount(), 2);
        QVERIFY(rig.session.hasSelection());
        QVERIFY(finished.isEmpty());
    }

    // A rectangle drawn with the R key and the mouse, then the tool put away.
    static void drawRect(Rig& rig, QPoint from, QPoint to)
    {
        rig.session.key(Qt::Key_1, Qt::NoModifier);
        rig.drag(from, to);
        rig.session.key(Qt::Key_1, Qt::NoModifier); // the same key: tool off
    }

    // , and . ask for the history (Capture shows it), not in the middle of a drag or a text.
    void historyKeysStep()
    {
        Rig rig;
        rig.begin();
        QSignalSpy steps(&rig.session, &CaptureSession::historyStep);
        QVERIFY(rig.session.key(Qt::Key_Comma, Qt::NoModifier));
        QVERIFY(rig.session.key(Qt::Key_Less, Qt::ShiftModifier));
        QVERIFY(rig.session.key(Qt::Key_Period, Qt::NoModifier));
        QVERIFY(!rig.session.key(Qt::Key_Comma, Qt::ControlModifier));
        QCOMPARE(steps.size(), 3);
        QCOMPARE(steps[0][0].toInt(), 1);
        QCOMPARE(steps[1][0].toInt(), 1);
        QCOMPARE(steps[2][0].toInt(), -1);
        rig.session.pointerMove(0, {100, 100});
        rig.session.pointerPress(0, {100, 100}, Qt::LeftButton);
        rig.session.pointerMove(0, {300, 300});
        rig.session.key(Qt::Key_Comma, Qt::NoModifier); // dragging
        rig.session.pointerRelease(0, {300, 300}, Qt::LeftButton);
        QCOMPARE(steps.size(), 3);
        rig.session.key(Qt::Key_1, Qt::NoModifier); // a rectangle under way (no text: this test has no fonts)
        rig.session.pointerMove(0, {150, 150});
        rig.session.pointerPress(0, {150, 150}, Qt::LeftButton);
        rig.session.pointerMove(0, {200, 200});
        rig.session.key(Qt::Key_Comma, Qt::NoModifier);
        rig.session.pointerRelease(0, {200, 200}, Qt::LeftButton);
        QCOMPARE(steps.size(), 3);
        QVERIFY(rig.session.key(Qt::Key_Comma, Qt::NoModifier)); // drawn: the tool on is no stroke under way
        QCOMPARE(steps.size(), 4);
    }

    // Another capture's selection and annotations in place of these, and back.
    void replaceShotRestoresSelectionAndAnnotations()
    {
        Rig rig;
        rig.begin();
        rig.drag({100, 100}, {499, 399});
        drawRect(rig, {150, 150}, {300, 250});
        const CaptureSession::Kept live = rig.session.kept();
        QCOMPARE(live.screen, 0);
        QCOMPARE(live.rect, QRect(100, 100, 400, 300));
        QVERIFY(live.doc && live.doc->items.size() == 1);

        rig.session.replaceShot({}, 0, QRect(10, 20, 30, 40), std::nullopt);
        QCOMPARE(rig.session.selectionRect(), QRect(10, 20, 30, 40));
        QVERIFY(!rig.session.hasAnnotations());
        rig.session.replaceShot({}, -1, {}, std::nullopt); // one with no selection kept
        QVERIFY(!rig.session.hasSelection());

        rig.session.replaceShot({}, live.screen, live.rect, live.doc);
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 400, 300));
        QVERIFY(rig.session.hasAnnotations());
        QCOMPARE(rig.session.annotation()->document().items.size(), 1);
        QCOMPARE(rig.session.annotation()->selectionRect(), QRect(100, 100, 400, 300));
        QVERIFY(rig.session.key(Qt::Key_Return, Qt::NoModifier)); // and it is taken as any selection
    }

    void historyStoreKeepsTheNewest()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString folder = dir.filePath(u"capture-history"_s);
        const auto shot = [](const QString& id, QRgb colour) {
            HistoryShot s;
            s.id = id;
            QImage left(64, 48, QImage::Format_RGB32);
            left.fill(colour);
            QImage right(32, 48, QImage::Format_ARGB32_Premultiplied);
            right.fill(qRgb(1, 2, 3));
            s.screens = {{QRect(0, 0, 64, 48), 1.5, left}, {QRect(64, 0, 32, 48), 1.0, right}};
            s.screen = 1;
            s.selection = QRect(2, 3, 20, 10);
            return s;
        };
        CaptureHistory history;
        history.setFolder(folder);
        history.setLimit(2);
        history.add(shot(u"1000"_s, qRgb(10, 0, 0)));
        HistoryShot annotated = shot(u"1001"_s, qRgb(20, 0, 0));
        annot::Document doc;
        doc.canvas = QSize(32, 48);
        doc.crop = QRect(2, 3, 20, 10);
        annotated.document = QJsonDocument(annot::toJson(doc)).toJson();
        history.add(annotated);
        history.add(shot(u"1002"_s, qRgb(30, 0, 0)));
        history.flush();
        QCOMPARE(history.ids(), QStringList({u"1002"_s, u"1001"_s}));

        const std::optional<HistoryShot> read = CaptureHistory::read(folder, u"1001"_s);
        QVERIFY(read);
        QCOMPARE(read->screens.size(), std::size_t(2));
        QCOMPARE(read->screens[0].rect, QRect(0, 0, 64, 48));
        QCOMPARE(read->screens[0].dpr, 1.5);
        QCOMPARE(read->screens[0].image.pixel(5, 5), qRgb(20, 0, 0));
        QCOMPARE(read->screens[1].image.format(), QImage::Format_ARGB32_Premultiplied); // as it was
        QCOMPARE(read->screen, 1);
        QCOMPARE(read->selection, QRect(2, 3, 20, 10));
        QVERIFY(!read->document.isEmpty());
        QVERIFY(read->fits({QRect(64, 0, 32, 48), QRect(0, 0, 64, 48)}));
        QVERIFY(!read->fits({QRect(0, 0, 64, 48)}));
        QVERIFY(!read->fits({QRect(0, 0, 64, 48), QRect(64, 0, 33, 48)}));

        // Taken again from the history: the old one goes.
        history.add(shot(u"1003"_s, qRgb(40, 0, 0)), u"1002"_s);
        history.flush();
        QCOMPARE(history.ids(), QStringList({u"1003"_s, u"1001"_s}));

        // A write cut short is never read, and goes with the next one.
        QVERIFY(QDir(folder).mkpath(u"999.part"_s));
        QCOMPARE(history.ids(), QStringList({u"1003"_s, u"1001"_s}));
        history.setLimit(0);
        history.flush();
        QVERIFY(history.ids().isEmpty());
        QVERIFY(QDir(folder).entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty());
    }

    // A capture's folder is renamed into place once written; Windows refuses
    // while another program has a file in it open (the virus scanner looking
    // at the picture just written). The capture used to be dropped then.
    void historyWaitsForAFileHeldInItsFolder()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString folder = dir.filePath(u"capture-history"_s);
        QVERIFY(QDir(folder).mkpath(u"3000.part"_s));
        const QString held = QDir(folder).filePath(u"3000.part/held.bin"_s);
        // As a scanner opens it: reading, sharing read and write, not delete.
        const HANDLE handle = ::CreateFileW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(held).utf16()), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        QVERIFY(handle != INVALID_HANDLE_VALUE);
        HistoryShot shot;
        shot.id = u"3000"_s;
        QImage picture(40, 30, QImage::Format_RGB32);
        picture.fill(qRgb(9, 8, 7));
        shot.screens = {{QRect(0, 0, 40, 30), 1.0, picture}};
        shot.screen = 0;
        shot.selection = QRect(1, 1, 10, 10);
        CaptureHistory history;
        history.setFolder(folder);
        history.add(std::move(shot));
        QThread::msleep(300); // the folder cannot be renamed meanwhile
        ::CloseHandle(handle);
        history.flush();
        QCOMPARE(history.ids(), QStringList({u"3000"_s}));
        const std::optional<HistoryShot> read = CaptureHistory::read(folder, u"3000"_s);
        QVERIFY(read);
        QCOMPARE(read->screens[0].image.pixel(3, 3), qRgb(9, 8, 7));
    }

    void toolKeysAndDrawingGoToTheAnnotations()
    {
        Rig rig;
        rig.begin();
        rig.drag({100, 100}, {499, 399});
        AnnotationModel* annot = rig.session.annotation();
        QVERIFY(annot->active());
        QCOMPARE(annot->selectionRect(), QRect(100, 100, 400, 300));
        QVERIFY(rig.session.key(Qt::Key_1, Qt::NoModifier));
        QCOMPARE(annot->tool(), 0);
        rig.drag({150, 150}, {300, 250});
        QCOMPARE(annot->document().items.size(), 1);
        QVERIFY(rig.session.hasSelection()); // drawing inside never made a new selection
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 400, 300));
        QVERIFY(rig.session.key(Qt::Key_1, Qt::NoModifier)); // again: off
        QCOMPARE(annot->tool(), -1);
        // Ctrl+Z is the annotations' while a selection is up
        QVERIFY(rig.session.key(Qt::Key_Z, Qt::ControlModifier));
        QCOMPARE(annot->document().items.size(), 0);
    }

    // A text being typed is committed, never left to be dropped, when the
    // press goes somewhere the annotations are not (another monitor here):
    // the words stay on the picture and the selection stands.
    void typingThenAPressOnAnotherMonitorKeepsTheWords()
    {
        Rig rig;
        CaptureScreen other(1);
        rig.beginTwo(other);
        rig.drag({100, 100}, {499, 399});
        drawRect(rig, {150, 150}, {300, 250});
        AnnotationModel* annot = rig.session.annotation();
        int textTool = -1;
        for (qsizetype i = 0; i < annot::tools().size(); ++i) {
            if (annot::tools()[i].kind == annot::Kind::Text)
                textTool = int(i);
        }
        QVERIFY(textTool >= 0);
        annot->setTool(textTool);
        rig.click({200, 300});
        QVERIFY(annot->editingText());
        annot->setEditingText(u"abc"_s);
        rig.session.pointerMove(1, {1200, 300});
        rig.session.pointerPress(1, {1200, 300}, Qt::LeftButton);
        rig.session.pointerRelease(1, {1200, 300}, Qt::LeftButton);
        QVERIFY(!annot->editingText());
        QCOMPARE(annot->itemCount(), 2);
        QVERIFY(std::ranges::any_of(annot->document().items, [](const annot::Item& item) { return item.text == u"abc"_s; }));
        QVERIFY(rig.session.hasSelection());
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 400, 300));
    }

    void escapePutsSelectionAndAnnotationsDownTogether()
    {
        Rig rig;
        rig.begin();
        rig.drag({100, 100}, {499, 399});
        drawRect(rig, {150, 150}, {300, 250});
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        // First Esc exits the active Rect tool into selection mode (#415);
        // next Esc puts the selection and its annotations down together.
        rig.session.key(Qt::Key_Escape, Qt::NoModifier);
        QVERIFY(rig.session.hasSelection());
        QCOMPARE(rig.session.annotation()->tool(), -1);
        rig.session.key(Qt::Key_Escape, Qt::NoModifier);
        QVERIFY(!rig.session.hasSelection());
        QVERIFY(rig.session.hasAnnotations()); // kept, waiting for Ctrl+Z
        QVERIFY(!rig.screen.notice().isEmpty());
        QCOMPARE(finished.count(), 0);
        rig.session.key(Qt::Key_Z, Qt::ControlModifier); // back as they were
        QVERIFY(rig.session.hasSelection());
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 400, 300));
        QCOMPARE(rig.session.annotation()->document().items.size(), 1);
        rig.session.key(Qt::Key_Escape, Qt::NoModifier); // down again
        rig.session.key(Qt::Key_Escape, Qt::NoModifier); // out
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Cancel);
        QVERIFY(rig.session.hasAnnotations()); // the capture reads them for its draft
    }

    void escapeDuringAStrokeOnlyDropsTheStroke()
    {
        Rig rig;
        rig.begin();
        rig.drag({100, 100}, {499, 399});
        rig.session.key(Qt::Key_E, Qt::NoModifier);
        rig.session.pointerMove(0, {150, 150});
        rig.session.pointerPress(0, {150, 150}, Qt::LeftButton);
        rig.session.pointerMove(0, {250, 250});
        QVERIFY(rig.session.annotation()->gestureActive());
        rig.session.key(Qt::Key_Escape, Qt::NoModifier);
        QVERIFY(!rig.session.annotation()->gestureActive());
        rig.session.pointerRelease(0, {250, 250}, Qt::LeftButton);
        QCOMPARE(rig.session.annotation()->document().items.size(), 0);
        QVERIFY(rig.session.hasSelection()); // the selection stayed
    }

    void doubleClickOnAnObjectNeverCopies()
    {
        Rig rig;
        rig.begin();
        rig.drag({100, 100}, {499, 399});
        drawRect(rig, {150, 150}, {300, 250});
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        // Qt: press, release, then the second press as a press and a double click
        rig.session.pointerMove(0, {150, 200});
        rig.session.pointerPress(0, {150, 200}, Qt::LeftButton); // on the rectangle's left edge
        rig.session.pointerRelease(0, {150, 200}, Qt::LeftButton);
        rig.session.pointerPress(0, {150, 200}, Qt::LeftButton);
        rig.session.doubleClick(0, {150, 200});
        rig.session.pointerRelease(0, {150, 200}, Qt::LeftButton);
        QCOMPARE(finished.count(), 0);
        // on the bare picture it still copies
        rig.session.pointerMove(0, {400, 350});
        rig.session.pointerPress(0, {400, 350}, Qt::LeftButton);
        rig.session.pointerRelease(0, {400, 350}, Qt::LeftButton);
        rig.session.pointerPress(0, {400, 350}, Qt::LeftButton);
        rig.session.doubleClick(0, {400, 350});
        QCOMPARE(finished.count(), 1);
    }

    // With a tool on, a double click on the bare picture still copies, and
    // what its first click put down (the pen's dot) is not in the picture.
    // The text and number tools need fonts: tst_annotmodel, doubleClickThatFinishes.
    void doubleClickCopiesWithAToolOn()
    {
        using annot::Kind;
        for (Kind kind : {Kind::Rect, Kind::Arrow, Kind::Pen}) {
            Rig rig;
            rig.begin();
            rig.drag({100, 100}, {499, 399});
            drawRect(rig, {150, 150}, {250, 220}); // an annotation there already
            int tool = -1;
            for (qsizetype i = 0; i < annot::tools().size(); ++i) {
                if (annot::tools()[i].kind == kind)
                    tool = int(i);
            }
            rig.session.annotation()->setTool(tool);
            QCOMPARE(rig.session.annotation()->tool(), tool);
            QSignalSpy finished(&rig.session, &CaptureSession::finished);
            rig.session.pointerMove(0, {400, 350});
            rig.session.pointerPress(0, {400, 350}, Qt::LeftButton);
            rig.session.pointerRelease(0, {400, 350}, Qt::LeftButton);
            rig.session.pointerPress(0, {400, 350}, Qt::LeftButton);
            rig.session.doubleClick(0, {400, 350});
            rig.session.pointerRelease(0, {400, 350}, Qt::LeftButton);
            QVERIFY2(finished.count() == 1, qPrintable(u"tool kind %1"_s.arg(int(kind))));
            QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Copy);
            QVERIFY2(rig.session.annotation()->itemCount() == 1, qPrintable(u"tool kind %1"_s.arg(int(kind))));
            QVERIFY(!rig.session.annotation()->editingText());
        }
        // Set to do nothing: the tool's click stays what it was (a dot of the pen).
        Rig rig;
        rig.begin();
        CaptureSession::MouseActions actions;
        actions.doubleLeft = u"none"_s;
        rig.session.setMouseActions(actions);
        rig.drag({100, 100}, {499, 399});
        int pen = -1;
        for (qsizetype i = 0; i < annot::tools().size(); ++i) {
            if (annot::tools()[i].kind == Kind::Pen)
                pen = int(i);
        }
        rig.session.annotation()->setTool(pen);
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.session.pointerMove(0, {400, 350});
        rig.session.pointerPress(0, {400, 350}, Qt::LeftButton);
        rig.session.pointerRelease(0, {400, 350}, Qt::LeftButton);
        rig.session.pointerPress(0, {400, 350}, Qt::LeftButton);
        rig.session.doubleClick(0, {400, 350});
        rig.session.pointerRelease(0, {400, 350}, Qt::LeftButton);
        QCOMPARE(finished.count(), 0);
        QCOMPARE(rig.session.annotation()->itemCount(), 1);
    }

    // 截当前窗口 / 截当前屏幕: the selection is made for the user as the capture
    // begins, from a rectangle on the virtual desktop, cut to its monitor.
    void selectGlobalMakesTheSelectionAtTheStart()
    {
        Rig rig;
        CaptureScreen other {1};
        rig.beginTwo(other); // 0: (0,0) 1000x800; 1: (1000,100) 800x600
        QSignalSpy changed(&rig.session, &CaptureSession::selectionChanged);
        // A maximized window on the second monitor reaches past its edges.
        QVERIFY(rig.session.selectGlobal(QRect(992, 92, 816, 616)));
        QCOMPARE(rig.session.selectionScreen(), 1);
        QCOMPARE(rig.session.selectionRect(), QRect(0, 0, 800, 600));
        QCOMPARE(changed.count(), 1);
        QVERIFY(rig.session.hasSelection());
        // Past choosing: not again. It is adjusted and finished as any other.
        QVERIFY(!rig.session.selectGlobal(QRect(0, 0, 100, 100)));
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.session.act(static_cast<int>(CaptureSession::Action::Copy));
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Copy);

        Rig one;
        one.begin();
        QVERIFY(!one.session.selectGlobal(QRect(5000, 5000, 100, 100))); // on no monitor
        QVERIFY(!one.session.selectGlobal(QRect()));
        QVERIFY(!one.session.hasSelection());
        QVERIFY(one.session.selectGlobal(QRect(100, 100, 300, 200)));
        QCOMPARE(one.session.selectionRect(), QRect(100, 100, 300, 200));
    }

    // 选好区域后直接拿起上次的工具: off, a selection has no tool on, as ever.
    void aNewSelectionHasNoToolByDefault()
    {
        Rig rig;
        rig.session.setLastTools({u"arrow"_s, u"bogus"_s, u"rect"_s, u"arrow"_s});
        QCOMPARE(rig.session.lastTools(), (QStringList {u"arrow"_s, u"rect"_s}));
        rig.begin();
        rig.drag({100, 100}, {499, 399});
        QCOMPARE(rig.session.annotation()->tool(), -1);
        // The tool last in hand is kept all the same, for the day the switch goes on, the ones before after it (#790).
        rig.session.key(Qt::Key_E, Qt::NoModifier);
        QCOMPARE(rig.session.lastTools(), (QStringList {u"ellipse"_s, u"arrow"_s, u"rect"_s}));
        rig.session.key(Qt::Key_E, Qt::NoModifier);
        QCOMPARE(rig.session.lastTools().value(0), u"ellipse"_s);
    }

    void keepToolPutsTheLastToolInHand()
    {
        const auto kindOn = [](Rig& rig) {
            const int tool = rig.session.annotation()->tool();
            return tool < 0 ? QString() : annot::kindName(annot::tools()[tool].kind);
        };
        Rig rig;
        rig.session.setKeepTool(true);
        rig.session.setLastTools({u"arrow"_s});
        rig.begin();
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.drag({100, 100}, {499, 399});
        QCOMPARE(kindOn(rig), u"arrow"_s);
        // A drag in the selection draws at once; the selection stays.
        rig.drag({150, 150}, {300, 250});
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 400, 300));
        QCOMPARE(rig.session.annotation()->document().items.size(), 1);
        QCOMPARE(rig.session.annotation()->document().items[0].kind, annot::Kind::Arrow);
        // With something drawn, Esc goes in its steps: the tool down first.
        rig.session.key(Qt::Key_Escape, Qt::NoModifier);
        QCOMPARE(kindOn(rig), QString());
        QCOMPARE(finished.count(), 0);
        QCOMPARE(rig.session.lastTools().value(0), u"arrow"_s);
    }

    // The tool nobody took up, nothing drawn with it: a bare selection still, one Esc leaves (#580).
    void escapeLeavesWithTheKeptToolUnused()
    {
        Rig rig;
        rig.session.setKeepTool(true);
        rig.session.setLastTools({u"pen"_s});
        rig.begin();
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.drag({100, 100}, {499, 399});
        QVERIFY(rig.session.annotation()->tool() >= 0);
        rig.session.key(Qt::Key_Escape, Qt::NoModifier);
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Cancel);
    }

    // A tool put down in a capture stays down for its next selections; one
    // chosen is the one they get, and the one the next capture starts with.
    void keepToolFollowsWhatTheUserDoesInTheCapture()
    {
        Rig rig;
        rig.session.setKeepTool(true);
        rig.session.setLastTools({u"rect"_s});
        rig.begin();
        rig.drag({100, 100}, {499, 399});
        QVERIFY(rig.session.annotation()->tool() >= 0);
        // The right button on the tool nobody took up goes straight back to
        // picking, and the next selection has the tool again.
        rig.session.pointerPress(0, {300, 300}, Qt::RightButton);
        QVERIFY(!rig.session.hasSelection());
        rig.drag({200, 200}, {599, 499});
        QVERIFY(rig.session.annotation()->tool() >= 0);
        rig.session.key(Qt::Key_1, Qt::NoModifier); // the rectangle's key: down
        QCOMPARE(rig.session.annotation()->tool(), -1);
        rig.session.pointerPress(0, {300, 300}, Qt::RightButton);
        QVERIFY(!rig.session.hasSelection());
        rig.drag({200, 200}, {599, 499});
        QCOMPARE(rig.session.annotation()->tool(), -1);
        QCOMPARE(rig.session.lastTools().value(0), u"rect"_s);
        rig.session.key(Qt::Key_E, Qt::NoModifier);
        QCOMPARE(rig.session.lastTools().value(0), u"ellipse"_s);
        // The next capture.
        rig.session.end();
        rig.begin();
        rig.drag({100, 100}, {499, 399});
        QCOMPARE(annot::tools()[rig.session.annotation()->tool()].kind, annot::Kind::Ellipse);
    }

    void aPressOutsideTheSelectionKeepsItWhileAnnotated()
    {
        Rig rig;
        rig.begin();
        rig.drag({100, 100}, {499, 399});
        drawRect(rig, {150, 150}, {300, 250});
        rig.drag({600, 500}, {800, 700}); // would have drawn a new selection
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 400, 300));
        QVERIFY(!rig.screen.notice().isEmpty()); // 已有标注：…
        QCOMPARE(rig.session.annotation()->document().items.size(), 1);
        // A click there grows it, as dragging its edge would: the annotation stays where it is.
        const annot::Item before = rig.session.annotation()->document().items[0];
        rig.click({599, 449});
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 500, 350));
        QCOMPARE(rig.session.annotation()->document().items[0], before);
    }

    void hHidesTheToolbar()
    {
        Rig rig;
        rig.begin();
        QVERIFY(!rig.session.key(Qt::Key_H, Qt::NoModifier)); // nothing selected: not taken
        rig.drag({100, 100}, {499, 399});
        QSignalSpy hidden(&rig.session, &CaptureSession::toolbarHiddenChanged);
        QVERIFY(rig.session.key(Qt::Key_H, Qt::NoModifier));
        QVERIFY(rig.session.toolbarHidden());
        QVERIFY(rig.session.key(Qt::Key_H, Qt::NoModifier));
        QVERIFY(!rig.session.toolbarHidden());
        QCOMPARE(hidden.count(), 2);
    }

    // ---- a size typed in or picked (GitHub #308) ----

    void ratioSizeFollowsTheLeadAndFits()
    {
        const QSize room(1000, 800);
        QCOMPARE(ratioSize({1280, 5}, {16, 9}, Qt::Horizontal, {4000, 4000}), QSize(1280, 720));
        QCOMPARE(ratioSize({5, 1080}, {16, 9}, Qt::Vertical, {4000, 4000}), QSize(1920, 1080));
        QCOMPARE(ratioSize({300, 300}, {}, Qt::Horizontal, room), QSize(300, 300)); // no shape held
        QCOMPARE(ratioSize({5000, 300}, {}, Qt::Horizontal, room), QSize(1000, 300));
        // Past the room: both shrink, the shape stays.
        QCOMPARE(ratioSize({1920, 1}, {16, 9}, Qt::Horizontal, room), QSize(1000, 563));
        QCOMPARE(ratioSize({1, 2000}, {1, 1}, Qt::Vertical, room), QSize(800, 800));
        QCOMPARE(ratioSize({1, 1}, {1000, 1}, Qt::Horizontal, room), QSize(1, 1)); // never under a pixel
        QCOMPARE(ratioSize({0, 0}, {1, 1}, Qt::Horizontal, room), QSize(1, 1));
    }

    void resizedKeepsTheCornerWhereThereIsRoom()
    {
        const QRect screen(0, 0, 1000, 800);
        QCOMPARE(resized(QRect(100, 100, 50, 50), {300, 200}, screen), QRect(100, 100, 300, 200));
        QCOMPARE(resized(QRect(900, 700, 50, 50), {300, 200}, screen), QRect(700, 600, 300, 200)); // moved in
        QCOMPARE(resized(QRect(100, 100, 50, 50), {5000, 5000}, screen), screen); // no larger than the monitor
        QCOMPARE(resized(QRect(100, 100, 50, 50), {0, -3}, screen), QRect(100, 100, 1, 1));
        QCOMPARE(sizedAround({500, 400}, {200, 100}, screen), QRect(400, 350, 200, 100));
        QCOMPARE(sizedAround({5, 5}, {200, 100}, screen), QRect(0, 0, 200, 100));
        QCOMPARE(sizedAround({995, 795}, {200, 100}, screen), QRect(800, 700, 200, 100));
    }

    void ratioHeldWhileDraggingAndNudging()
    {
        const QRect screen(0, 0, 1000, 800);
        const QSize wide(16, 9);
        // Drawn out: the corner pressed stays, the side dragged further leads.
        QCOMPARE(spanRatio({100, 100}, {419, 120}, wide, screen), QRect(100, 100, 320, 180));
        QCOMPARE(spanRatio({100, 100}, {110, 279}, wide, screen), QRect(100, 100, 320, 180));
        QCOMPARE(spanRatio({500, 500}, {181, 490}, wide, screen), QRect(181, 321, 320, 180)); // up and left
        QCOMPARE(spanRatio({100, 100}, {419, 120}, {}, screen), spanRect({100, 100}, {419, 120}));
        QCOMPARE(spanRatio({900, 100}, {999, 700}, {1, 1}, screen), QRect(900, 100, 100, 100)); // the screen's edge
        // A corner handle: the opposite corner stays.
        const QRect start(200, 200, 320, 180);
        const auto dragged = [&](Handle h, QPoint by) { return keepRatio(dragHandle(start, h, by, screen), start, h, wide, screen); };
        QCOMPARE(dragged(Handle::BottomRight, {160, 0}), QRect(200, 200, 480, 270));
        QCOMPARE(dragged(Handle::TopLeft, {-160, 0}), QRect(40, 110, 480, 270));
        QCOMPARE(dragged(Handle::BottomRight, {-400, -270}), QRect(40, 110, 160, 90)); // past the corner: the other side of it
        // An edge leads, the other side grows about its middle.
        QCOMPARE(dragged(Handle::Right, {160, 0}), QRect(200, 155, 480, 270));
        QCOMPARE(dragged(Handle::Bottom, {0, 90}), QRect(120, 200, 480, 270));
        QCOMPARE(dragged(Handle::Move, {10, 10}), QRect(210, 210, 320, 180));
        const QRect all = dragged(Handle::Right, {5000, 0});
        QCOMPARE(all.size(), QSize(800, 450)); // as far as the screen goes
        QVERIFY(screen.contains(all));
        // Shift with the arrows.
        QCOMPARE(nudgeRatio(QRect(100, 100, 160, 90), 16, 0, wide, screen), QRect(100, 100, 176, 99));
        QCOMPARE(nudgeRatio(QRect(100, 100, 160, 90), 0, 9, wide, screen), QRect(100, 100, 176, 99));
        QCOMPARE(nudgeRatio(QRect(100, 100, 160, 90), 1, 0, {}, screen), QRect(100, 100, 161, 90));
        QCOMPARE(nudgeRatio(QRect(840, 100, 160, 90), 1, 0, wide, screen), QRect(840, 100, 160, 90)); // at the edge
    }

    void sizePresetsReadAndWrite()
    {
        QCOMPARE(parseSizePreset(u"1920x1080"), (SizePreset {{1920, 1080}, false}));
        QCOMPARE(parseSizePreset(u" 1280 × 720 "), (SizePreset {{1280, 720}, false}));
        QCOMPARE(parseSizePreset(u"800*600"), (SizePreset {{800, 600}, false}));
        QCOMPARE(parseSizePreset(u"800X600"), (SizePreset {{800, 600}, false}));
        QCOMPARE(parseSizePreset(u"16:9"), (SizePreset {{16, 9}, true}));
        QCOMPARE(parseSizePreset(u"4：3"), (SizePreset {{4, 3}, true}));
        for (const QStringView bad : {u"", u"x", u"1920", u"1920x", u"x1080", u"0x10", u"10x0", u"-5x10", u"100000x1", u"axb", u"1x2x3"})
            QVERIFY2(!parseSizePreset(bad).valid(), qPrintable(bad.toString()));
        const auto presets = parseSizePresets(u"1920x1080, 16:9,junk,1920x1080,,4:3");
        QCOMPARE(presets.size(), std::size_t(3)); // what reads, once each
        QCOMPARE(sizePresetsText(presets), u"1920x1080,16:9,4:3"_s);
        QCOMPARE(parseSizePresets(sizePresetsText(presets)), presets);
        QCOMPARE(parseSizePresets(kDefaultSizePresets).size(), std::size_t(6));
        QString many;
        for (int i = 1; i <= 30; ++i)
            many += u"%1x%1,"_s.arg(i);
        QCOMPARE(parseSizePresets(many).size(), kSizePresetLimit);
    }

    void sizeTypedInResizesTheSelection()
    {
        Rig rig;
        CaptureSession& s = rig.session;
        rig.begin();
        rig.drag({100, 100}, {299, 199});
        QCOMPARE(s.selectionRect(), QRect(100, 100, 200, 100));
        QSignalSpy changed(&s, &CaptureSession::selectionChanged);
        s.setSize(640, 480);
        QCOMPARE(s.selectionRect(), QRect(100, 100, 640, 480)); // the top left stays
        QCOMPARE(changed.count(), 1);
        QCOMPARE(rig.screen.selection(), QRect(100, 100, 640, 480));
        s.setSize(640, 480);
        QCOMPARE(changed.count(), 1); // the same again tells nothing
        s.setSize(950, 780);
        QCOMPARE(s.selectionRect(), QRect(50, 20, 950, 780)); // moved in from the edges
        s.setSize(5000, 5000);
        QCOMPARE(s.selectionRect(), QRect(0, 0, 1000, 800));
        s.setSize(0, 10);
        QCOMPARE(s.selectionRect(), QRect(0, 0, 1000, 800)); // not a size
        // Annotations stay where they were drawn: the selection may still be sized.
        s.setSize(400, 300);
        s.annotation()->setTool(0);
        rig.drag({50, 50}, {150, 150});
        s.annotation()->setTool(-1);
        QVERIFY(s.hasAnnotations());
        s.setSize(500, 300);
        QCOMPARE(s.selectionRect().size(), QSize(500, 300));
        QVERIFY(s.hasAnnotations());
    }

    void sizeWithNoSelectionMakesOneAboutThePointer()
    {
        Rig rig;
        CaptureSession& s = rig.session;
        rig.begin();
        s.setSize(300, 200);
        QVERIFY(!s.hasSelection()); // the pointer is nowhere yet
        s.pointerMove(0, {500, 400});
        s.setSize(300, 200);
        QVERIFY(s.hasSelection());
        QCOMPARE(s.selectionRect(), QRect(350, 300, 300, 200));
        QCOMPARE(s.phaseName(), u"selected"_s);
        QVERIFY(s.annotation()->active()); // a selection like any other: the tools are there
        // The pointer is in it: a drag moves it into place.
        rig.drag({500, 400}, {510, 420});
        QCOMPARE(s.selectionRect(), QRect(360, 320, 300, 200));
        s.pointerPress(0, {510, 420}, Qt::RightButton); // back to picking
        s.pointerMove(0, {5, 5});
        s.setSize(300, 200);
        QCOMPARE(s.selectionRect(), QRect(0, 0, 300, 200)); // by the corner: on the screen
    }

    void ratioLockHoldsTheShape()
    {
        Rig rig;
        CaptureSession& s = rig.session;
        rig.begin();
        rig.drag({100, 100}, {419, 279});
        QCOMPARE(s.selectionRect(), QRect(100, 100, 320, 180));
        QSignalSpy told(&s, &CaptureSession::ratioChanged);
        QVERIFY(!s.ratioLocked());
        s.lockRatio(320, 180);
        QVERIFY(s.ratioLocked());
        QCOMPARE(s.ratio(), QSize(320, 180));
        QCOMPARE(told.count(), 1);
        // A number typed leads; the other follows.
        s.setSize(640, 1, Qt::Horizontal);
        QCOMPARE(s.selectionRect(), QRect(100, 100, 640, 360));
        s.setSize(1, 180, Qt::Vertical);
        QCOMPARE(s.selectionRect(), QRect(100, 100, 320, 180));
        // Shift with the arrows, a handle, a new drag.
        QVERIFY(s.key(Qt::Key_Right, Qt::ShiftModifier));
        QCOMPARE(s.selectionRect(), QRect(100, 100, 321, 181));
        s.setSize(320, 1);
        s.pointerMove(0, {420, 280});
        s.pointerPress(0, {420, 280}, Qt::LeftButton); // the bottom right corner
        s.pointerMove(0, {580, 290});
        s.pointerRelease(0, {580, 290}, Qt::LeftButton);
        QCOMPARE(s.selectionRect(), QRect(100, 100, 480, 270));
        rig.drag({600, 500}, {759, 510});
        QCOMPARE(s.selectionRect(), QRect(600, 500, 160, 90));
        // Let go of: free again.
        s.lockRatio(0, 0);
        QVERIFY(!s.ratioLocked());
        s.setSize(100, 100);
        QCOMPARE(s.selectionRect().size(), QSize(100, 100));
        // A window clicked, a region recalled and the next capture have their own shape.
        s.lockRatio(1, 1);
        s.pointerPress(0, {500, 400}, Qt::RightButton); // back to picking
        rig.click({900, 700});
        QVERIFY(!s.ratioLocked());
        QCOMPARE(s.selectionRect(), QRect(0, 0, 1000, 800));
        s.lockRatio(1, 1);
        s.rememberSelection(QRect(10, 10, 300, 100));
        s.pointerPress(0, {900, 700}, Qt::RightButton); // back to picking
        QVERIFY(s.key(Qt::Key_R, Qt::NoModifier));
        QVERIFY(!s.ratioLocked());
        QCOMPARE(s.selectionRect(), QRect(10, 10, 300, 100));
        s.lockRatio(4, 3);
        rig.begin();
        QVERIFY(!s.ratioLocked());
    }

    // Shift held while the selection is drawn: a square from the corner
    // pressed; while an edge or corner is dragged: the shape it had. Pressed
    // or let go of with the mouse still, the shape follows at once; let go
    // of, the drag is free again. Such a Shift is not the "Shift alone" that
    // changes the colour's format, and a shape held by the lock stays that one.
    void shiftHoldsTheShapeWhileDragging()
    {
        Rig rig;
        CaptureSession& s = rig.session;
        rig.begin();
        const ColorFormat format = s.colorFormat();
        s.pointerMove(0, {100, 100});
        s.pointerPress(0, {100, 100}, Qt::LeftButton);
        s.pointerMove(0, {300, 160});
        QCOMPARE(s.selectionRect(), QRect(100, 100, 201, 61)); // free
        s.pointerMove(0, {399, 160}, Qt::ShiftModifier);
        QCOMPARE(s.selectionRect(), QRect(100, 100, 300, 300)); // the side dragged further leads
        s.pointerMove(0, {399, 160});
        QCOMPARE(s.selectionRect(), QRect(100, 100, 300, 61));
        s.key(Qt::Key_Shift, Qt::ShiftModifier); // the mouse still: a square at once
        QCOMPARE(s.selectionRect(), QRect(100, 100, 300, 300));
        s.keyReleased(Qt::Key_Shift);
        QCOMPARE(s.selectionRect(), QRect(100, 100, 300, 61));
        s.pointerMove(0, {20, 60}, Qt::ShiftModifier); // up and left of the press: the corner pressed stays
        QCOMPARE(s.selectionRect(), QRect(20, 20, 81, 81));
        s.pointerMove(0, {959, 700}, Qt::ShiftModifier); // no larger than the screen has room for
        QCOMPARE(s.selectionRect(), QRect(100, 100, 700, 700));
        s.pointerMove(0, {419, 279}, Qt::ShiftModifier);
        s.pointerMove(0, {419, 279});
        s.pointerRelease(0, {419, 279}, Qt::LeftButton);
        QCOMPARE(s.selectionRect(), QRect(100, 100, 320, 180));
        QVERIFY(!s.ratioLocked()); // held for the drag only
        QCOMPARE(s.colorFormat(), format);

        // The bottom right corner: free without Shift, 16 : 9 as it was with it.
        s.pointerMove(0, {420, 280});
        s.pointerPress(0, {420, 280}, Qt::LeftButton);
        s.pointerMove(0, {580, 290});
        QCOMPARE(s.selectionRect(), QRect(100, 100, 480, 190));
        s.key(Qt::Key_Shift, Qt::ShiftModifier);
        QCOMPARE(s.selectionRect(), QRect(100, 100, 480, 270));
        s.keyReleased(Qt::Key_Shift);
        QCOMPARE(s.selectionRect(), QRect(100, 100, 480, 190));
        s.pointerMove(0, {580, 290}, Qt::ShiftModifier);
        s.pointerRelease(0, {580, 290}, Qt::LeftButton);
        QCOMPARE(s.selectionRect(), QRect(100, 100, 480, 270));
        QCOMPARE(s.colorFormat(), format);
        // An edge: it leads, the other side grows about its middle.
        s.pointerMove(0, {580, 235});
        s.pointerPress(0, {580, 235}, Qt::LeftButton); // the right edge
        s.pointerMove(0, {740, 235}, Qt::ShiftModifier);
        s.pointerRelease(0, {740, 235}, Qt::LeftButton);
        QCOMPARE(s.selectionRect(), QRect(100, 55, 640, 360));
        // Moved with Shift: moved, the size as it is.
        s.pointerMove(0, {400, 200});
        s.pointerPress(0, {400, 200}, Qt::LeftButton);
        s.pointerMove(0, {410, 230}, Qt::ShiftModifier);
        s.pointerRelease(0, {410, 230}, Qt::LeftButton);
        QCOMPARE(s.selectionRect(), QRect(110, 85, 640, 360));

        // A shape held by the lock is the one kept, Shift or not.
        s.lockRatio(4, 3);
        s.pointerPress(0, {400, 200}, Qt::RightButton); // back to picking
        s.pointerMove(0, {100, 100});
        s.pointerPress(0, {100, 100}, Qt::LeftButton);
        s.pointerMove(0, {499, 150}, Qt::ShiftModifier);
        s.pointerRelease(0, {499, 150}, Qt::LeftButton);
        QCOMPARE(s.selectionRect(), QRect(100, 100, 400, 300));
    }

    void sizePresetsApplyAndAreKept()
    {
        Rig rig;
        CaptureSession& s = rig.session;
        QSignalSpy listed(&s, &CaptureSession::sizePresetsChanged);
        QSignalSpy edited(&s, &CaptureSession::sizePresetsEdited);
        s.setSizePresets(parseSizePresets(u"640x480,16:9"));
        QCOMPARE(listed.count(), 1);
        QCOMPARE(edited.count(), 0); // the settings' own list is not an edit
        const QVariantList list = s.sizePresetList();
        QCOMPARE(list.size(), 2);
        QCOMPARE(list[0].toMap().value(u"label"_s).toString(), u"640 × 480"_s);
        QCOMPARE(list[1].toMap().value(u"ratio"_s).toBool(), true);
        rig.begin();
        s.pointerMove(0, {500, 400});
        // Before a selection: a size makes one about the pointer.
        s.applySizePreset(0);
        QCOMPARE(s.selectionRect(), QRect(180, 160, 640, 480));
        QVERIFY(!s.ratioLocked());
        // A shape: held, and the selection made to fit by its width.
        s.applySizePreset(1);
        QVERIFY(s.ratioLocked());
        QCOMPARE(s.selectionRect(), QRect(180, 160, 640, 360));
        // A size while a shape is held: that size exactly, and its shape from then on.
        s.applySizePreset(0);
        QCOMPARE(s.selectionRect(), QRect(180, 160, 640, 480));
        QCOMPARE(s.ratio(), QSize(640, 480));
        // Before a selection: a shape is held for the drag to come, and says so.
        s.pointerPress(0, {500, 400}, Qt::RightButton); // back to picking
        QVERIFY(!s.hasSelection() && s.active());
        s.lockRatio(0, 0);
        s.applySizePreset(1);
        QVERIFY(!s.hasSelection());
        QVERIFY(!rig.screen.notice().isEmpty());
        rig.drag({100, 100}, {419, 110});
        QCOMPARE(s.selectionRect(), QRect(100, 100, 320, 180));
        s.applySizePreset(7); // not one
        QCOMPARE(s.selectionRect(), QRect(100, 100, 320, 180));
        // The list: added once, taken out, never past its limit.
        s.addSizePreset(320, 180);
        s.addSizePreset(320, 180);
        s.addSizePreset(0, 5);
        QCOMPARE(sizePresetsText(s.sizePresets()), u"640x480,16:9,320x180"_s);
        QCOMPARE(edited.count(), 1);
        s.removeSizePreset(0);
        s.removeSizePreset(9);
        QCOMPARE(sizePresetsText(s.sizePresets()), u"16:9,320x180"_s);
        QCOMPARE(edited.count(), 2);
        for (int i = 1; i <= 30; ++i)
            s.addSizePreset(i, i);
        QCOMPARE(s.sizePresets().size(), kSizePresetLimit);
        QVERIFY(s.sizePresetsFull());
    }

    void sizePanelOpensWithFAndGivesWay()
    {
        Rig rig;
        CaptureSession& s = rig.session;
        rig.begin();
        QSignalSpy told(&s, &CaptureSession::sizeEditingChanged);
        QVERIFY(s.key(Qt::Key_F, Qt::NoModifier));
        QVERIFY(!s.sizeEditing()); // no selection and no pointer: nowhere to open
        s.pointerMove(0, {500, 400});
        QVERIFY(rig.screen.magnifierShown());
        QVERIFY(s.key(Qt::Key_F, Qt::NoModifier));
        QVERIFY(s.sizeEditing());
        QVERIFY(!rig.screen.magnifierShown());
        QVERIFY(s.keyHints().isEmpty());
        // Esc closes the panel first, the capture stays.
        QVERIFY(s.key(Qt::Key_Escape, Qt::NoModifier));
        QVERIFY(!s.sizeEditing() && s.active());
        QVERIFY(rig.screen.magnifierShown());
        QCOMPARE(told.count(), 2);
        // A press on the picture closes it and is the press it would have been.
        s.setSizeEditing(true);
        rig.drag({100, 100}, {299, 199});
        QVERIFY(!s.sizeEditing());
        QCOMPARE(s.selectionRect(), QRect(100, 100, 200, 100));
        // With a selection; not while a button is held, nor into a text being typed.
        QVERIFY(s.key(Qt::Key_F, Qt::NoModifier));
        QVERIFY(s.sizeEditing());
        s.setSizeEditing(false);
        s.pointerPress(0, {150, 150}, Qt::LeftButton);
        s.pointerMove(0, {180, 180});
        QVERIFY(s.key(Qt::Key_F, Qt::NoModifier));
        QVERIFY(!s.sizeEditing());
        s.pointerRelease(0, {180, 180}, Qt::LeftButton);
        // Ctrl+F and Shift+F are not it.
        s.key(Qt::Key_F, Qt::ControlModifier);
        s.key(Qt::Key_F, Qt::ShiftModifier);
        QVERIFY(!s.sizeEditing());
        // Finishing closes it; 识别屏幕文字 has no sizes.
        s.setSizeEditing(true);
        QVERIFY(s.key(Qt::Key_Return, Qt::NoModifier));
        QVERIFY(!s.sizeEditing());
        s.end();
        s.setOcrOnly(true);
        rig.begin();
        s.pointerMove(0, {500, 400});
        s.key(Qt::Key_F, Qt::NoModifier);
        QVERIFY(!s.sizeEditing());
        s.setSize(300, 200);
        QVERIFY(!s.hasSelection());
    }

    void aNewCaptureStartsClean()
    {
        Rig rig;
        rig.begin();
        rig.drag({100, 100}, {499, 399});
        drawRect(rig, {150, 150}, {300, 250});
        rig.session.end();
        QVERIFY(!rig.session.annotation()->active());
        rig.begin();
        QVERIFY(!rig.session.hasAnnotations());
        rig.drag({100, 100}, {499, 399});
        QCOMPARE(rig.session.annotation()->document().items.size(), 0);
    }

    void annotationsFollowTheStylesGiven()
    {
        Rig rig;
        rig.session.setStyles(ws::capture::annot::StyleMemory::fromJson(
            u"{\"version\":1,\"rect\":{\"color\":\"#1E88E5\",\"width\":7,\"fill\":\"none\"}}"_s));
        rig.begin();
        rig.drag({100, 100}, {499, 399});
        drawRect(rig, {150, 150}, {300, 250});
        const auto& item = rig.session.annotation()->document().items.first();
        QCOMPARE(item.style.color, qRgb(0x1E, 0x88, 0xE5));
        QCOMPARE(item.style.width, 7);
        QVERIFY(!rig.session.stylesChanged()); // nothing was changed on the panel
    }

    // ---- the mouse buttons after a selection (#46) -----------------------------

    void defaultButtonsKeepTheOldBehaviour()
    {
        Rig rig;
        rig.begin();
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.drag({100, 100}, {299, 299});
        // middle and the side buttons do nothing by default
        for (Qt::MouseButton b : {Qt::MiddleButton, Qt::BackButton, Qt::ForwardButton})
            rig.session.pointerPress(0, {150, 150}, b);
        QCOMPARE(finished.count(), 0);
        QVERIFY(rig.session.hasSelection());
        // the right button steps back: selection down, then the capture ends
        rig.session.pointerPress(0, {150, 150}, Qt::RightButton);
        QVERIFY(!rig.session.hasSelection());
        QCOMPARE(finished.count(), 0);
        rig.session.pointerPress(0, {150, 150}, Qt::RightButton);
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Cancel);
    }

    void buttonsRunTheirActions_data()
    {
        QTest::addColumn<int>("button");
        QTest::addColumn<QString>("name");
        QTest::addColumn<int>("action");
        using A = CaptureSession::Action;
        const struct {
            Qt::MouseButton button;
            const char* name;
            A action;
        } rows[] {{Qt::MiddleButton, "copy", A::Copy}, {Qt::BackButton, "save", A::Save},
            {Qt::ForwardButton, "pin", A::Pin}, {Qt::RightButton, "ocr", A::Ocr}, {Qt::MiddleButton, "cancel", A::Cancel},
            {Qt::MiddleButton, "ocrcopy", A::OcrCopy}, {Qt::BackButton, "ocrsearch", A::OcrSearch},
            {Qt::ForwardButton, "ocrweb", A::OcrWeb}, {Qt::MiddleButton, "ocrtranslate", A::OcrTranslate}};
        for (const auto& r : rows)
            QTest::newRow(r.name) << int(r.button) << QString::fromLatin1(r.name) << int(r.action);
    }
    void buttonsRunTheirActions()
    {
        QFETCH(int, button);
        QFETCH(QString, name);
        QFETCH(int, action);
        Rig rig;
        rig.begin();
        CaptureSession::MouseActions actions;
        const auto b = Qt::MouseButton(button);
        (b == Qt::MiddleButton ? actions.middle : b == Qt::BackButton ? actions.back : b == Qt::ForwardButton ? actions.forward : actions.right) = name;
        rig.session.setMouseActions(actions);
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        // No selection yet: the right button steps back, out of the capture; the
        // others take what the pointer frames, as Enter does (here the monitor).
        rig.session.pointerMove(0, {50, 50});
        rig.session.pointerPress(0, {50, 50}, b);
        rig.session.pointerRelease(0, {50, 50}, b);
        QCOMPARE(finished.count(), 1);
        const auto before = b == Qt::RightButton ? CaptureSession::Action::Cancel : CaptureSession::Action(action);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), before);
        if (before != CaptureSession::Action::Cancel)
            QCOMPARE(finished[0][2].toRect(), QRect(0, 0, 1000, 800));
        rig.begin(); // start again
        finished.clear();
        rig.drag({100, 100}, {299, 299});
        rig.session.pointerPress(0, {150, 150}, b);
        QCOMPARE(finished.count(), 0); // it acts when the same button is let go of on the capture
        rig.session.pointerRelease(0, {150, 150}, b);
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action(action));
        if (CaptureSession::Action(action) != CaptureSession::Action::Cancel) // a cancel takes nothing
            QCOMPARE(finished[0][2].toRect(), QRect(100, 100, 200, 200));
    }

    // 识别文字并搜索 / 网页搜索 and the OCR window's 网页搜索 hand the words over as one line.
    void ocrWordsBecomeOneLine()
    {
        QCOMPARE(ocrOneLine(u"  第一行\n  第二行\t\tthird \r\n"_s), u"第一行 第二行 third"_s);
        QVERIFY(ocrOneLine(u" \n\t "_s).isEmpty());
        QCOMPARE(ocrOneLine(QString(1000, u'x')).size(), 256);
        QCOMPARE(ocrOneLine(u"x"_s, 3), u"x"_s);
        QCOMPARE(ocrOneLine(u"abcdef"_s, 3), u"abc"_s);
    }

    // 截图翻译 in place (GitHub #191): the reader's lines as the blocks a translator gets.
    void ocrLinesBecomeBlocks()
    {
        const auto line = [](double x, double y, double w, double h, const QString& text) {
            RedactLine l;
            l.quad = QPolygonF({QPointF(x, y), QPointF(x + w, y), QPointF(x + w, y + h), QPointF(x, y + h)});
            l.text = text;
            return l;
        };
        // A paragraph of three lines (the last one short), a heading above it, two labels under it.
        QList<RedactLine> page {
            line(40, 20, 180, 40, u"Heading"_s),
            line(40, 100, 700, 30, u"Screenshots are read on this computer. Nothing leaves it until you"_s),
            line(40, 132, 660, 30, u"ask for a translation, and then only the words go to the service"_s),
            line(40, 164, 270, 30, u"you chose in the settings."_s),
            line(40, 230, 50, 30, u"File"_s),
            line(40, 262, 50, 30, u"Edit"_s),
        };
        QList<TextBlock> blocks = ocrBlocks(page);
        QCOMPARE(blocks.size(), 4);
        QCOMPARE(blocks[0].text, u"Heading"_s);
        QCOMPARE(blocks[1].text,
            u"Screenshots are read on this computer. Nothing leaves it until you ask for a translation, and then only the words go to the service you chose in the settings."_s);
        QCOMPARE(blocks[1].lines, 3);
        QCOMPARE(blocks[1].box, QRect(40, 100, 700, 94));
        QCOMPARE(blocks[1].lineHeight, 30.0);
        QCOMPARE(blocks[2].text, u"File"_s);
        QCOMPARE(blocks[3].text, u"Edit"_s);
        // The order the reader gave them in does not matter.
        std::ranges::reverse(page);
        QCOMPARE(ocrBlocks(page), blocks);

        // Two columns side by side: each its own paragraph, the lines not mixed across.
        const QList<TextBlock> columns = ocrBlocks({
            line(20, 20, 300, 24, u"The left column says one thing and goes"_s),
            line(400, 20, 300, 24, u"while the right one says another and"_s),
            line(20, 46, 200, 24, u"on like this."_s),
            line(400, 46, 180, 24, u"ends here."_s),
        });
        QCOMPARE(columns.size(), 2);
        QCOMPARE(columns[0].text, u"The left column says one thing and goes on like this."_s);
        QCOMPARE(columns[1].text, u"while the right one says another and ends here."_s);

        // Not one paragraph: another size (a caption), too far below, an indent, a sentence that
        // ended, a list item, a line that stopped short of the edge.
        const QString full = u"A line long enough to be running text all the way"_s;
        QCOMPARE(ocrBlocks({line(20, 20, 400, 24, full), line(20, 46, 200, 16, u"smaller"_s)}).size(), 2);
        QCOMPARE(ocrBlocks({line(20, 20, 400, 24, full), line(20, 80, 200, 24, u"far below"_s)}).size(), 2);
        QCOMPARE(ocrBlocks({line(20, 20, 400, 24, full), line(80, 46, 200, 24, u"indented"_s)}).size(), 2);
        QCOMPARE(ocrBlocks({line(20, 20, 400, 24, full + u'.'), line(20, 46, 200, 24, u"next"_s)}).size(), 2);
        QCOMPARE(ocrBlocks({line(20, 20, 400, 24, full), line(20, 46, 200, 24, u"- item"_s)}).size(), 2);
        QCOMPARE(ocrBlocks({line(20, 20, 400, 24, full), line(20, 46, 600, 24, full + full)}).size(), 2);
        QCOMPARE(ocrBlocks({line(20, 20, 400, 24, full), line(20, 46, 200, 24, u"and on"_s)}).size(), 1);
        // CJK lines are glued without a space.
        QCOMPARE(ocrBlocks({line(20, 20, 400, 24, u"这是一段比较长的中文文字，显示到右边"_s), line(20, 46, 120, 24, u"就会换行"_s)}).first().text,
            u"这是一段比较长的中文文字，显示到右边就会换行"_s);
        // A turned line is a block of its own, marked; no words, no block.
        RedactLine turned = line(20, 20, 400, 24, full);
        turned.quad[1].ry() += 60;
        turned.quad[2].ry() += 60;
        const QList<TextBlock> odd = ocrBlocks({turned, line(20, 200, 100, 24, u"  "_s)});
        QCOMPARE(odd.size(), 1);
        QVERIFY(!odd.first().level);
    }

    // The ground's colour from round the words, the words' own from their strokes.
    void blockColorsFromThePicture()
    {
        QImage image(200, 80, QImage::Format_RGB32);
        image.fill(QColor(32, 34, 40));
        for (int x = 40; x < 160; x += 6) { // strokes, with a softer edge
            for (int y = 24; y < 56; ++y) {
                image.setPixelColor(x, y, QColor(140, 150, 170));
                image.setPixelColor(x + 1, y, QColor(240, 240, 250));
                image.setPixelColor(x + 2, y, QColor(240, 240, 250));
            }
        }
        const BlockColors dark = blockColors(image, QRect(36, 20, 128, 40));
        QCOMPARE(dark.paper, QColor(32, 34, 40));
        QCOMPARE(dark.ink, QColor(240, 240, 250));
        // Nothing stands out: black or white by the ground. Off the picture: no crash.
        image.fill(QColor(250, 250, 250));
        QCOMPARE(blockColors(image, QRect(36, 20, 128, 40)).ink, QColor(Qt::black));
        image.fill(QColor(10, 10, 10));
        QCOMPARE(blockColors(image, QRect(-20, -20, 500, 500)).ink, QColor(Qt::white));
        QCOMPARE(blockColors(image, QRect(900, 900, 5, 5)).paper, QColor(Qt::white));
    }

    // 翻译 (GitHub #191): a sentence the screen cut in two is one again for the translator.
    void ocrLinesBecomeParagraphs()
    {
        // Running text that reached the right edge goes on; the short last line ends the paragraph.
        QCOMPARE(ocrParagraphs(u"The quick brown fox jumps over the lazy\ndog and keeps running through the field\nuntil night.\nA new paragraph."_s, 3000),
            u"The quick brown fox jumps over the lazy dog and keeps running through the field until night.\nA new paragraph."_s);
        // No space between two CJK characters, one between a CJK character and a word.
        QCOMPARE(ocrParagraphs(u"这是一段比较长的中文文字，在屏幕上显示到右边\n就会换行，翻译时应该接成一句话再用 Win\nShun 翻译。"_s, 3000),
            u"这是一段比较长的中文文字，在屏幕上显示到右边就会换行，翻译时应该接成一句话再用 Win Shun 翻译。"_s);
        // A word hyphenated at the break is whole again.
        QCOMPARE(ocrParagraphs(u"Screenshots are read on this computer, the trans-\nlation is the service's."_s, 3000),
            u"Screenshots are read on this computer, the translation is the service's."_s);
        // Short lines (a menu, labels) stay lines, however alike in width.
        QCOMPARE(ocrParagraphs(u"File\nEdit\nView\nHelp"_s, 3000), u"File\nEdit\nView\nHelp"_s);
        QCOMPARE(ocrParagraphs(u"打开文件所在的文件夹\n复制文件的完整路径吧"_s, 3000), u"打开文件所在的文件夹\n复制文件的完整路径吧"_s);
        // A full line that ends its sentence, and one before a list item, end there.
        QCOMPARE(ocrParagraphs(u"This line is as wide as the widest one is.\nThis one starts another sentence, though\n- and this is a list item\n2. so is this"_s, 3000),
            u"This line is as wide as the widest one is.\nThis one starts another sentence, though\n- and this is a list item\n2. so is this"_s);
        // Blanks: trimmed, runs of them one space, empty lines gone (and nothing joined across one).
        QCOMPARE(ocrParagraphs(u"  a  b \n\n \n c\r\n"_s, 3000), u"a b\nc"_s);
        QCOMPARE(ocrParagraphs(u"The quick brown fox jumps over the lazy\n\ndog."_s, 3000), u"The quick brown fox jumps over the lazy\ndog."_s);
        QVERIFY(ocrParagraphs(u" \n\t "_s, 3000).isEmpty());
        QCOMPARE(ocrParagraphs(QString(5000, u'y'), 3000).size(), 3000);
    }

    void hiddenToolbarButtonsAreTheSessionsToTell()
    {
        Rig rig;
        QSignalSpy changed(&rig.session, &CaptureSession::hiddenButtonsChanged);
        QVERIFY(rig.session.hiddenButtons().isEmpty());
        rig.session.setHiddenButtons({u"pin"_s, u"ocr"_s});
        QCOMPARE(rig.session.hiddenButtons(), (QStringList {u"pin"_s, u"ocr"_s}));
        QCOMPARE(changed.count(), 1);
        rig.session.setHiddenButtons({u"pin"_s, u"ocr"_s}); // the same: no signal
        QCOMPARE(changed.count(), 1);
        // The keys of a hidden button still work.
        rig.begin();
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.drag({100, 100}, {299, 299});
        rig.session.key(Qt::Key_F3, Qt::NoModifier);
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Pin);
    }

    void unsetButtonsOrBadNamesDoNothing()
    {
        Rig rig;
        rig.begin();
        CaptureSession::MouseActions actions;
        actions.middle = u"nonsense"_s; // unknown: the default (none)
        actions.back = u"back"_s; // back is the right button's alone
        actions.right = u"none"_s;
        rig.session.setMouseActions(actions);
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.drag({100, 100}, {299, 299});
        for (Qt::MouseButton b : {Qt::MiddleButton, Qt::BackButton, Qt::ForwardButton, Qt::RightButton})
            rig.session.pointerPress(0, {150, 150}, b);
        QCOMPARE(finished.count(), 0);
        QVERIFY(rig.session.hasSelection()); // right set to none: the selection stays; Esc still leaves
        rig.session.key(Qt::Key_Escape, Qt::NoModifier);
        QCOMPARE(finished.count(), 1);
    }

    // A tool that is merely on does not hold up the middle and side buttons:
    // no stepping out of the tool first.
    void withAToolOnTheMiddleAndSideButtonsStillAct()
    {
        for (Qt::MouseButton b : {Qt::MiddleButton, Qt::BackButton, Qt::RightButton}) {
            Rig rig;
            rig.begin();
            CaptureSession::MouseActions actions;
            actions.middle = u"pin"_s;
            actions.back = u"pin"_s;
            actions.right = u"pin"_s; // set to an action, it is no longer the step back
            rig.session.setMouseActions(actions);
            QSignalSpy finished(&rig.session, &CaptureSession::finished);
            rig.drag({100, 100}, {499, 399});
            rig.session.key(Qt::Key_1, Qt::NoModifier); // a tool is on
            QVERIFY(rig.session.annotation()->tool() >= 0);
            rig.session.pointerPress(0, {150, 150}, b);
            QCOMPARE(finished.count(), 0); // on the release
            rig.session.pointerRelease(0, {150, 150}, b);
            QCOMPARE(finished.count(), 1);
            QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Pin);
        }
    }

    void whileDrawingTheRightButtonStepsBackAndTheRestSleep()
    {
        Rig rig;
        rig.begin();
        CaptureSession::MouseActions actions;
        actions.right = u"copy"_s;
        actions.middle = u"copy"_s;
        actions.back = u"save"_s;
        rig.session.setMouseActions(actions);
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.drag({100, 100}, {499, 399});
        rig.session.key(Qt::Key_1, Qt::NoModifier); // a tool is on
        rig.session.pointerPress(0, {150, 150}, Qt::LeftButton); // a stroke under way
        QVERIFY(rig.session.annotation()->gestureActive());
        rig.session.pointerPress(0, {200, 200}, Qt::MiddleButton);
        QCOMPARE(finished.count(), 0);
        rig.session.pointerPress(0, {200, 200}, Qt::RightButton); // back(): the stroke is dropped, not copied
        QCOMPARE(finished.count(), 0);
        QVERIFY(!rig.session.annotation()->gestureActive());
        QVERIFY(rig.session.hasSelection());
    }

    void aPressedButtonActsOnlyOnItsRelease()
    {
        Rig rig;
        rig.begin();
        CaptureSession::MouseActions actions;
        actions.middle = u"copy"_s;
        actions.back = u"save"_s;
        rig.session.setMouseActions(actions);
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.drag({100, 100}, {299, 299});
        // moved before the release: void
        rig.session.pointerPress(0, {150, 150}, Qt::MiddleButton);
        rig.session.pointerMove(0, {190, 190});
        rig.session.pointerRelease(0, {190, 190}, Qt::MiddleButton);
        QCOMPARE(finished.count(), 0);
        // another button between: void; and a different button's release does nothing
        rig.session.pointerPress(0, {150, 150}, Qt::MiddleButton);
        rig.session.pointerRelease(0, {150, 150}, Qt::BackButton);
        QCOMPARE(finished.count(), 0);
        rig.session.pointerPress(0, {150, 150}, Qt::BackButton);
        rig.session.pointerRelease(0, {150, 150}, Qt::MiddleButton);
        QCOMPARE(finished.count(), 0);
        // a still release of the same button acts
        rig.session.pointerPress(0, {150, 150}, Qt::BackButton);
        rig.session.pointerRelease(0, {150, 150}, Qt::BackButton);
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Save);
    }

    // Over a window it frames, before any selection, Enter takes that window:
    // so do the middle and side buttons. A middle button set to 复制并贴图 did
    // nothing there. The right button still leaves; a quick capture (pin,
    // copy...) has its own action on the left button's release, no others.
    void beforeASelectionTheButtonsTakeTheFramedWindow()
    {
        using A = CaptureSession::Action;
        for (Qt::MouseButton b : {Qt::MiddleButton, Qt::BackButton, Qt::ForwardButton, Qt::RightButton}) {
            Rig rig;
            rig.tops = {QRect(200, 150, 400, 300)};
            rig.begin();
            CaptureSession::MouseActions actions;
            actions.middle = actions.back = actions.forward = actions.right = u"copypin"_s;
            rig.session.setMouseActions(actions);
            QSignalSpy finished(&rig.session, &CaptureSession::finished);
            rig.session.pointerMove(0, {300, 250});
            QVERIFY(!rig.session.hasSelection());
            rig.session.pointerPress(0, {300, 250}, b);
            if (b == Qt::RightButton) {
                QCOMPARE(finished.count(), 1);
                QCOMPARE(finished[0][0].value<A>(), A::Cancel);
                continue;
            }
            QCOMPARE(finished.count(), 0); // on the release, as on a selection
            rig.session.pointerRelease(0, {300, 250}, b);
            QCOMPARE(finished.count(), 1);
            QCOMPARE(finished[0][0].value<A>(), A::CopyPin);
            QCOMPARE(finished[0][2].toRect(), QRect(200, 150, 400, 300));
        }
        {
            Rig rig;
            rig.tops = {QRect(200, 150, 400, 300)};
            rig.session.setQuickMode(CaptureSession::QuickMode::Pin);
            rig.begin();
            CaptureSession::MouseActions actions;
            actions.middle = u"copypin"_s;
            rig.session.setMouseActions(actions);
            QSignalSpy finished(&rig.session, &CaptureSession::finished);
            rig.session.pointerMove(0, {300, 250});
            rig.session.pointerPress(0, {300, 250}, Qt::MiddleButton);
            rig.session.pointerRelease(0, {300, 250}, Qt::MiddleButton);
            QCOMPARE(finished.count(), 0);
        }
    }

    // ---- stage 7 -----------------------------------------------------------------------------

    void saveWaitsForADestinationBeforeRememberingItsRegion()
    {
        Rig rig;
        rig.begin();
        rig.drag({100, 100}, {299, 199});
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        QVERIFY(rig.session.key(Qt::Key_S, Qt::ControlModifier));
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Save);
        QCOMPARE(rig.session.selectionHistoryCount(), 0);
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 200, 100));
        QVERIFY(rig.session.active()); // The controller may leave the capture here on Cancel.
        rig.session.act(static_cast<int>(CaptureSession::Action::SavePrevious));
        QCOMPARE(finished.count(), 2);
        QCOMPARE(finished[1][0].value<CaptureSession::Action>(), CaptureSession::Action::SavePrevious);
        QCOMPARE(rig.session.selectionHistoryCount(), 1);
    }

    void savePdfAlwaysAsksAndWaitsBeforeRememberingRegion()
    {
        Rig rig;
        rig.session.setSaveDirect(true);
        rig.begin();
        rig.drag({100, 100}, {299, 199});
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.session.act(static_cast<int>(CaptureSession::Action::SavePdf));
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::SavePdf);
        QCOMPARE(rig.session.selectionHistoryCount(), 0);
        QVERIFY(rig.session.active());
    }

    // #194: with a save folder chosen, Ctrl+S saves straight into it; 另存为… still asks.
    void aChosenSaveFolderSkipsThePicker()
    {
        Rig rig;
        rig.session.setSaveDirect(true);
        rig.begin();
        rig.drag({100, 100}, {299, 199});
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        QVERIFY(rig.session.key(Qt::Key_S, Qt::ControlModifier));
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::SavePrevious);
        QCOMPARE(rig.session.selectionHistoryCount(), 1); // no picker to wait for
        rig.begin();
        rig.drag({100, 100}, {299, 199});
        rig.session.act(static_cast<int>(CaptureSession::Action::SaveAs));
        QCOMPARE(finished.count(), 2);
        QCOMPARE(finished[1][0].value<CaptureSession::Action>(), CaptureSession::Action::Save);
    }

    void wasdMovesThePointerInPhysicalPixels_data()
    {
        QTest::addColumn<qreal>("dpr");
        QTest::addColumn<int>("key");
        QTest::addColumn<QPoint>("delta");
        for (qreal dpr : {1.0, 1.25, 1.5, 2.0}) {
            for (const auto& [key, delta] : std::vector<std::pair<int, QPoint>> {
                     {Qt::Key_W, {0, -1}}, {Qt::Key_A, {-1, 0}}, {Qt::Key_S, {0, 1}}, {Qt::Key_D, {1, 0}}}) {
                QTest::newRow(qPrintable(QString::number(dpr) + u'-' + QString::number(key))) << dpr << key << delta;
            }
        }
    }

    void wasdMovesThePointerInPhysicalPixels()
    {
        QFETCH(qreal, dpr);
        QFETCH(int, key);
        QFETCH(QPoint, delta);
        Rig rig(dpr);
        rig.begin();
        rig.drag({100, 100}, {299, 199});
        const QRect original = rig.session.selectionRect();
        QSignalSpy changed(&rig.session, &CaptureSession::selectionChanged);
        QSignalSpy cursor(&rig.session, &CaptureSession::cursorMoveRequested);
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        QVERIFY(rig.session.key(key, Qt::NoModifier));
        QCOMPARE(cursor.count(), 1);
        QCOMPARE(cursor.last()[0].toPoint(), QPoint(299, 199) + delta);
        QVERIFY(rig.session.key(key, Qt::ShiftModifier));
        QCOMPARE(cursor.last()[0].toPoint(), QPoint(299, 199) + delta * 10);
        QCOMPARE(rig.session.selectionRect(), original); // the selection belongs to the arrow keys
        QCOMPARE(changed.count(), 0);
        QCOMPARE(rig.session.annotation()->tool(), -1); // A must not select the arrow tool.
        QCOMPARE(finished.count(), 0); // D must not trigger a delayed screenshot.
        // The arrow keys still move the selection and Shift+arrows resize it.
        const int arrow = key == Qt::Key_W ? Qt::Key_Up : key == Qt::Key_A ? Qt::Key_Left
            : key == Qt::Key_S ? Qt::Key_Down : Qt::Key_Right;
        QVERIFY(rig.session.key(arrow, Qt::NoModifier));
        QCOMPARE(rig.session.selectionRect(), original.translated(delta));
        const QRect moved = rig.session.selectionRect();
        QVERIFY(rig.session.key(arrow, Qt::ShiftModifier));
        QCOMPARE(rig.session.selectionRect(), QRect(moved.topLeft(), moved.size() + QSize(delta.x(), delta.y())));
        QCOMPARE(cursor.count(), 2);
    }

    // The pin and save keys as the user set them (#187): the old ones do
    // nothing then, plain S still moves the pointer, a cleared key leaves no
    // hint row, and the text box hands the new ones over.
    void remappedPinAndSaveKeys()
    {
        CaptureKeys keys;
        keys.set(KeyAction::Save, QKeyCombination(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_S));
        keys.set(KeyAction::Pin, QKeyCombination(Qt::Key_F4));
        const auto finishedBy = [&](int key, Qt::KeyboardModifiers modifiers) -> std::optional<CaptureSession::Action> {
            Rig rig;
            rig.session.setKeys(keys);
            rig.begin();
            rig.drag({100, 100}, {299, 199});
            QSignalSpy finished(&rig.session, &CaptureSession::finished);
            rig.session.key(key, modifiers);
            if (finished.isEmpty())
                return std::nullopt;
            return finished[0][0].value<CaptureSession::Action>();
        };
        QCOMPARE(finishedBy(Qt::Key_S, Qt::ControlModifier | Qt::ShiftModifier), CaptureSession::Action::Save);
        QCOMPARE(finishedBy(Qt::Key_F4, Qt::NoModifier), CaptureSession::Action::Pin);
        QCOMPARE(finishedBy(Qt::Key_S, Qt::ControlModifier), std::nullopt);
        QCOMPARE(finishedBy(Qt::Key_F3, Qt::NoModifier), std::nullopt);
        // An Alt chord on a tool's letter pins; the tool keys never take Alt.
        keys.set(KeyAction::Pin, QKeyCombination(Qt::AltModifier, Qt::Key_P));
        QCOMPARE(finishedBy(Qt::Key_P, Qt::AltModifier), CaptureSession::Action::Pin);
        keys.set(KeyAction::Pin, QKeyCombination(Qt::Key_F4));

        Rig rig;
        rig.session.setKeys(keys);
        rig.begin();
        rig.session.pointerMove(0, {10, 10});
        QSignalSpy cursor(&rig.session, &CaptureSession::cursorMoveRequested);
        QVERIFY(rig.session.key(Qt::Key_S, Qt::NoModifier));
        QCOMPARE(cursor.last()[0].toPoint(), QPoint(10, 11));
        rig.drag({100, 100}, {299, 199});
        QVERIFY(rig.session.keyHints().contains(u"save"_s));
        QVERIFY(rig.session.keyHints().contains(u"pin"_s));
        QVERIFY(rig.session.annotation()->isFinishKey(Qt::Key_F4, Qt::NoModifier));
        QVERIFY(!rig.session.annotation()->isFinishKey(Qt::Key_F3, Qt::NoModifier));
        QCOMPARE(rig.session.annotation()->pinKeyText(), u"F4"_s);
        keys.set(KeyAction::Pin, QKeyCombination());
        rig.session.setKeys(keys);
        QVERIFY(!rig.session.keyHints().contains(u"pin"_s));
        QVERIFY(rig.session.keyHints().contains(u"save"_s));
        QCOMPARE(rig.session.annotation()->pinKeyText(), QString());
    }

    // The 贴图 hotkey while capturing (#469): the selection pinned as by
    // 贴到屏幕, its region the one dragged; held back mid-drag, and nothing
    // once the capture has ended.
    void pinByHotkeyPinsTheSelection()
    {
        Rig rig;
        rig.begin();
        rig.drag({100, 100}, {299, 199});
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.session.pointerPress(0, {150, 150}, Qt::LeftButton); // moving it: held back
        rig.session.pointerMove(0, {160, 150});
        rig.session.pinByHotkey();
        QCOMPARE(finished.count(), 0);
        rig.session.pointerRelease(0, {160, 150}, Qt::LeftButton);
        const QRect selected = rig.session.selectionRect();
        rig.session.pinByHotkey();
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Pin);
        QCOMPARE(finished[0][2].toRect(), selected);
    }

    // With a button held the arrows are the pointer too (they did nothing
    // there, while moving it before the press): the drag goes along.
    void arrowsMoveThePointerWhileAButtonIsHeld()
    {
        Rig rig(1.5);
        rig.begin();
        rig.session.pointerMove(0, {100, 100});
        QSignalSpy cursor(&rig.session, &CaptureSession::cursorMoveRequested);
        rig.session.pointerPress(0, {100, 100}, Qt::LeftButton);
        QVERIFY(rig.session.key(Qt::Key_Right, Qt::ShiftModifier)); // pressed
        QCOMPARE(cursor.last()[0].toPoint(), QPoint(110, 100));
        rig.session.pointerMove(0, cursor.last()[0].toPoint());
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 11, 1));
        QVERIFY(rig.session.key(Qt::Key_Down, Qt::NoModifier)); // dragging
        QCOMPARE(cursor.last()[0].toPoint(), QPoint(110, 101));
        rig.session.pointerMove(0, cursor.last()[0].toPoint());
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 11, 2));
        QVERIFY(rig.session.key(Qt::Key_Left, Qt::NoModifier));
        QVERIFY(rig.session.key(Qt::Key_Up, Qt::NoModifier));
        QCOMPARE(cursor.last()[0].toPoint(), QPoint(110, 100));
        const int moves = cursor.count();
        QVERIFY(rig.session.key(Qt::Key_Right, Qt::ControlModifier)); // not with Ctrl
        QCOMPARE(cursor.count(), moves);
        rig.session.pointerMove(0, {150, 140});
        rig.session.pointerRelease(0, {150, 140}, Qt::LeftButton);
        // Released: the arrows move the area again, the pointer stays.
        const QRect selected = rig.session.selectionRect();
        QVERIFY(rig.session.key(Qt::Key_Right, Qt::NoModifier));
        QCOMPARE(rig.session.selectionRect(), selected.translated(1, 0));
        QCOMPARE(cursor.count(), moves);
    }

    void wasdMovesThePointerInEveryPhaseAndStaysOnScreen()
    {
        Rig rig(1.5);
        rig.begin();
        rig.session.pointerMove(0, {10, 10});
        QSignalSpy cursor(&rig.session, &CaptureSession::cursorMoveRequested);
        // Hover: a pixel, Shift ten, clamped to the screen.
        QVERIFY(rig.session.key(Qt::Key_W, Qt::NoModifier));
        QCOMPARE(cursor.last()[0].toPoint(), QPoint(10, 9));
        QVERIFY(rig.session.key(Qt::Key_A, Qt::ShiftModifier));
        QCOMPARE(cursor.last()[0].toPoint(), QPoint(0, 10));
        QVERIFY(!rig.session.hasSelection());
        QVERIFY(!rig.session.key(Qt::Key_W, Qt::AltModifier));
        QVERIFY(!rig.session.key(Qt::Key_A, Qt::MetaModifier));
        QCOMPARE(cursor.count(), 2);
        // Pressed: the pointer moves; the system's move then drags out the area.
        rig.session.pointerMove(0, {100, 100});
        rig.session.pointerPress(0, {100, 100}, Qt::LeftButton);
        QVERIFY(rig.session.key(Qt::Key_D, Qt::ShiftModifier));
        QCOMPARE(cursor.last()[0].toPoint(), QPoint(110, 100));
        rig.session.pointerMove(0, cursor.last()[0].toPoint());
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 11, 1));
        // Dragging: the dragged corner follows each step.
        QVERIFY(rig.session.key(Qt::Key_S, Qt::NoModifier));
        QCOMPARE(cursor.last()[0].toPoint(), QPoint(110, 101));
        rig.session.pointerMove(0, cursor.last()[0].toPoint());
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 11, 2));
        QVERIFY(rig.session.key(Qt::Key_D, Qt::NoModifier));
        rig.session.pointerMove(0, cursor.last()[0].toPoint());
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 12, 2));
        for (int i = 0; i < 100; ++i) { // far beyond the right and bottom edges
            rig.session.key(Qt::Key_D, Qt::ShiftModifier);
            rig.session.pointerMove(0, cursor.last()[0].toPoint());
            rig.session.key(Qt::Key_S, Qt::ShiftModifier);
            rig.session.pointerMove(0, cursor.last()[0].toPoint());
        }
        QCOMPARE(cursor.last()[0].toPoint(), QPoint(999, 799));
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 900, 700));
        // R in a busy phase still does nothing.
        const QRect dragging = rig.session.selectionRect();
        QVERIFY(rig.session.key(Qt::Key_R, Qt::NoModifier));
        QCOMPARE(rig.session.selectionRect(), dragging);
        rig.session.pointerRelease(0, {999, 799}, Qt::LeftButton);
        // Selected: no button, the pointer just moves and the area stays.
        const int before = cursor.count();
        for (int key : {Qt::Key_W, Qt::Key_A, Qt::Key_S, Qt::Key_D})
            QVERIFY(rig.session.key(key, Qt::NoModifier));
        QCOMPARE(cursor.count(), before + 4);
        QCOMPARE(rig.session.selectionRect(), dragging);
        // The arrow keys keep moving the area.
        rig.session.replaceShot({}, 0, QRect(500, 300, 100, 50), std::nullopt);
        QVERIFY(rig.session.key(Qt::Key_Left, Qt::NoModifier));
        QCOMPARE(rig.session.selectionRect(), QRect(499, 300, 100, 50));
        // Adjusting: a handle drag follows the pointer.
        rig.session.pointerMove(0, {599, 349});
        rig.session.pointerPress(0, {599, 349}, Qt::LeftButton);
        rig.session.pointerMove(0, {609, 359});
        QVERIFY(rig.session.key(Qt::Key_D, Qt::ShiftModifier));
        QCOMPARE(cursor.last()[0].toPoint(), QPoint(619, 359));
        const QRect adjusted = rig.session.selectionRect();
        rig.session.pointerMove(0, cursor.last()[0].toPoint());
        QCOMPARE(rig.session.selectionRect().width(), adjusted.width() + 10);
        rig.session.pointerRelease(0, {619, 359}, Qt::LeftButton);
        // Annotating: a shape being drawn follows too.
        rig.session.replaceShot({}, 0, QRect(100, 100, 400, 300), std::nullopt);
        QVERIFY(rig.session.key(Qt::Key_1, Qt::NoModifier));
        rig.session.pointerMove(0, {150, 150});
        rig.session.pointerPress(0, {150, 150}, Qt::LeftButton);
        rig.session.pointerMove(0, {200, 200});
        QVERIFY(rig.session.annotation()->gestureActive());
        QVERIFY(rig.session.key(Qt::Key_W, Qt::ShiftModifier));
        QCOMPARE(cursor.last()[0].toPoint(), QPoint(200, 190));
        QVERIFY(rig.session.annotation()->gestureActive());
        rig.session.pointerMove(0, cursor.last()[0].toPoint());
        rig.session.pointerRelease(0, {200, 190}, Qt::LeftButton);
        QCOMPARE(rig.session.annotation()->itemCount(), 1);
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 400, 300));
    }

    void recentRegionsKeepTenUniqueCompletedSelectionsAndCycle()
    {
        Rig rig;
        for (int i = 0; i < 12; ++i) {
            rig.begin();
            rig.drag({20 + i * 20, 100}, {99 + i * 20, 169});
            rig.session.key(Qt::Key_Return, Qt::NoModifier);
            rig.session.end();
        }
        QCOMPARE(rig.session.selectionHistoryCount(), 10);
        rig.begin();
        for (int i = 0; i < 10; ++i) {
            QVERIFY(rig.session.key(Qt::Key_R, Qt::NoModifier));
            QCOMPARE(rig.session.selectionRect(), QRect(20 + (11 - i) * 20, 100, 80, 70));
            QCOMPARE(rig.session.recalledSelection(), i);
        }
        QVERIFY(rig.session.key(Qt::Key_R, Qt::NoModifier));
        QCOMPARE(rig.session.recalledSelection(), 0);
        QVERIFY(rig.session.keyPressed(Qt::Key_R, Qt::NoModifier, true));
        QCOMPARE(rig.session.recalledSelection(), 0); // Holding R must not spin through the history.
        QVERIFY(rig.session.key(Qt::Key_R, Qt::ShiftModifier));
        QCOMPARE(rig.session.recalledSelection(), 9);
        const QRect duplicate = rig.session.selectionRect();
        rig.session.key(Qt::Key_Return, Qt::NoModifier);
        rig.session.end();
        rig.begin();
        rig.session.key(Qt::Key_R, Qt::NoModifier);
        QCOMPARE(rig.session.selectionHistoryCount(), 10);
        QCOMPARE(rig.session.selectionRect(), duplicate);
        rig.session.key(Qt::Key_R, Qt::NoModifier);
        QCOMPARE(rig.session.selectionRect(), QRect(240, 100, 80, 70));
        rig.session.key(Qt::Key_Escape, Qt::NoModifier);
        rig.session.end();
        rig.begin();
        rig.session.act(int(CaptureSession::Action::Delay));
        rig.session.end();
        rig.begin();
        rig.session.key(Qt::Key_R, Qt::NoModifier);
        QCOMPARE(rig.session.selectionRect(), duplicate); // Cancel and Delay never record a region.
        QCOMPARE(rig.session.selectionHistoryCount(), 10);
    }

    void recentRegionsSkipDisconnectedMonitorsAndProtectAnnotations()
    {
        Rig rig;
        rig.session.rememberSelection(QRect(100, 100, 200, 100));
        rig.session.rememberSelection(QRect(-1000, -1000, 200, 100));
        rig.session.rememberSelection({});
        rig.begin();
        rig.session.key(Qt::Key_R, Qt::NoModifier);
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 200, 100));
        QCOMPARE(rig.session.recalledSelection(), 1);
        QCOMPARE(rig.session.selectionHistoryCount(), 2);
        rig.session.key(Qt::Key_1, Qt::NoModifier);
        rig.drag({120, 120}, {180, 150});
        QCOMPARE(rig.session.annotation()->itemCount(), 1);
        const QRect selected = rig.session.selectionRect();
        rig.session.key(Qt::Key_R, Qt::NoModifier);
        QCOMPARE(rig.session.selectionRect(), selected);
        QCOMPARE(rig.session.annotation()->itemCount(), 1);
        QVERIFY(rig.screen.notice().contains(u"标注"));
        rig.session.annotation()->setTool(-1);
        rig.session.key(Qt::Key_Escape, Qt::NoModifier); // deselects the drawn rect (#415)
        rig.session.key(Qt::Key_Escape, Qt::NoModifier); // Park the annotations, as when drawing a new selection.
        QVERIFY(!rig.session.hasSelection());
        rig.session.key(Qt::Key_R, Qt::NoModifier);
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 200, 100));
        QVERIFY(!rig.session.hasAnnotations());
    }

    void workAreaLeavesOutTheTaskbar()
    {
        CaptureScreen screen {0};
        screen.setGeometry(QRect(1000, 0, 1000, 800), 1.0, QSize(1000, 800));
        QCOMPARE(screen.workArea(), QRect(0, 0, 1000, 800)); // unknown: the whole monitor
        screen.setWorkArea(QRect(1000, 0, 1000, 752)); // a taskbar along the bottom
        QCOMPARE(screen.workArea(), QRect(0, 0, 1000, 752));
        screen.setWorkArea(QRect(1048, 0, 952, 800)); // ... on the left
        QCOMPARE(screen.workArea(), QRect(48, 0, 952, 800));
        screen.setWorkArea(QRect(0, 0, 1000, 800)); // another monitor's: none of this one
        QCOMPARE(screen.workArea(), QRect(0, 0, 1000, 800));
    }

    void rBringsBackTheLastSelectionOnItsMonitor()
    {
        CaptureScreen first {0};
        CaptureScreen second {1};
        first.setGeometry(QRect(0, 0, 1000, 800), 1.0, QSize(1000, 800));
        second.setGeometry(QRect(1000, 0, 1000, 800), 1.0, QSize(1000, 800));
        QImage image(1000, 800, QImage::Format_RGB32);
        image.fill(Qt::gray);
        first.setImage(image);
        second.setImage(image);
        CaptureSession session;
        QSignalSpy selections(&session, &CaptureSession::selectionChanged);
        // Nothing remembered: a word, no selection.
        session.begin({&first, &second}, {});
        session.pointerMove(0, {50, 50});
        QVERIFY(session.key(Qt::Key_R, Qt::ShiftModifier));
        QVERIFY(!session.hasSelection());
        QVERIFY(!first.notice().isEmpty());
        session.end();
        // The last capture was on the second monitor, the cursor is on the first.
        session.rememberSelection(QRect(1100, 100, 300, 200));
        session.begin({&first, &second}, {});
        session.pointerMove(0, {50, 50});
        selections.clear();
        QVERIFY(session.key(Qt::Key_R, Qt::ShiftModifier));
        QVERIFY(session.hasSelection());
        QCOMPARE(session.selectionScreen(), 1);
        QCOMPARE(session.selectionRect(), QRect(100, 100, 300, 200));
        QCOMPARE(second.selection(), QRect(100, 100, 300, 200));
        QVERIFY(first.selection().isNull());
        QVERIFY(selections.count() >= 1);
        // One remembered region: either direction keeps the same selection.
        QVERIFY(session.key(Qt::Key_R, Qt::ShiftModifier));
        QCOMPARE(session.selectionRect(), QRect(100, 100, 300, 200));
        session.end();
        // R alone restores the latest region too.
        session.begin({&first, &second}, {});
        QVERIFY(session.key(Qt::Key_R, Qt::NoModifier));
        QCOMPARE(session.selectionRect(), QRect(100, 100, 300, 200));
    }

    void shiftChangesTheColourFormatAndCCopiesIt()
    {
        Rig rig;
        rig.begin();
        QSignalSpy colors(&rig.session, &CaptureSession::colorCopied);
        QSignalSpy formats(&rig.session, &CaptureSession::colorFormatChanged);
        // Shift alone, as in PixPin: pressed and let go of with nothing between.
        const auto tapShift = [&rig] {
            rig.session.key(Qt::Key_Shift, Qt::ShiftModifier);
            rig.session.keyReleased(Qt::Key_Shift);
        };
        rig.session.pointerMove(0, {10, 10});
        QCOMPARE(rig.screen.colorText(), u"#ABCDEF"_s);
        tapShift(); // the same digits without the #
        QCOMPARE(rig.session.colorFormat(), ColorFormat::HexBare);
        QCOMPARE(rig.screen.colorText(), u"ABCDEF"_s);
        QCOMPARE(rig.screen.color(), u"#ABCDEF"_s);
        QVERIFY(rig.screen.flash().contains(u'#'));
        tapShift();
        QCOMPARE(rig.session.colorFormat(), ColorFormat::Rgb);
        QCOMPARE(rig.screen.colorText(), u"rgb(171, 205, 239)"_s);
        QCOMPARE(rig.screen.color(), u"#ABCDEF"_s); // the swatch keeps its hex
        QVERIFY(rig.screen.flash().contains(u"RGB"_s));
        QVERIFY(rig.session.key(Qt::Key_C, Qt::NoModifier));
        QCOMPARE(colors.count(), 1);
        QCOMPARE(colors[0][0].toString(), u"rgb(171, 205, 239)"_s);
        rig.begin(); // C ended it; the format stays
        rig.session.pointerMove(0, {10, 10});
        QCOMPARE(rig.screen.colorText(), u"rgb(171, 205, 239)"_s);
        tapShift();
        QCOMPARE(rig.screen.colorText(), u"hsl(210, 68%, 80%)"_s);
        tapShift();
        QCOMPARE(rig.screen.colorText(), u"#ABCDEF"_s);
        QCOMPARE(formats.count(), 4);
        tapShift();
        QVERIFY(rig.session.key(Qt::Key_C, Qt::NoModifier)); // copied as it is shown
        QCOMPARE(colors.count(), 2);
        QCOMPARE(colors[1][0].toString(), u"ABCDEF"_s);
        rig.begin();
        rig.session.pointerMove(0, {10, 10});
        // Shift with another key, a click or the wheel between: not alone.
        rig.session.key(Qt::Key_Shift, Qt::ShiftModifier);
        rig.session.key(Qt::Key_R, Qt::ShiftModifier);
        rig.session.keyReleased(Qt::Key_Shift);
        rig.session.key(Qt::Key_Shift, Qt::ShiftModifier);
        rig.session.pointerPress(0, {10, 10}, Qt::LeftButton, Qt::ShiftModifier);
        rig.session.pointerRelease(0, {10, 10}, Qt::LeftButton);
        rig.session.keyReleased(Qt::Key_Shift);
        rig.session.pointerPress(0, {10, 10}, Qt::RightButton); // the click picked the screen: back to picking
        rig.session.key(Qt::Key_Shift, Qt::ShiftModifier);
        rig.session.wheelAngle(0, {10, 10}, 120, 0);
        rig.session.keyReleased(Qt::Key_Shift);
        rig.session.key(Qt::Key_Shift, Qt::ShiftModifier | Qt::ControlModifier); // Ctrl+Shift
        rig.session.keyReleased(Qt::Key_Shift);
        QCOMPARE(formats.count(), 5);
        // The format outlasts the capture (the app keeps it in the settings).
        rig.session.setColorFormat(ColorFormat::Hsl);
        rig.session.end();
        rig.begin();
        rig.session.pointerMove(0, {10, 10});
        QCOMPARE(rig.screen.colorText(), u"hsl(210, 68%, 80%)"_s);
        // Ctrl+C is still the picture's copy; Shift+C copies its words (PixPin's 识别文字并复制).
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        QVERIFY(rig.session.key(Qt::Key_C, Qt::ControlModifier));
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Copy);
        rig.begin();
        rig.drag({100, 100}, {299, 199});
        QVERIFY(rig.session.key(Qt::Key_C, Qt::ShiftModifier));
        QCOMPARE(finished.count(), 2);
        QCOMPARE(finished[1][0].value<CaptureSession::Action>(), CaptureSession::Action::OcrCopy);
        QCOMPARE(finished[1][2].toRect(), QRect(100, 100, 200, 100));
        QCOMPARE(rig.session.colorFormat(), ColorFormat::Hsl); // and leaves the format alone
    }

    void qAndDAsk()
    {
        Rig rig;
        rig.begin();
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.drag({100, 100}, {299, 299});
        QVERIFY(rig.session.key(Qt::Key_Q, Qt::NoModifier));
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Qr);
        QCOMPARE(finished[0][1].toInt(), 0);
        QCOMPARE(finished[0][2].toRect(), QRect(100, 100, 200, 200));
        // Without a selection the window under the cursor is read, as for the other keys.
        rig.begin();
        finished.clear();
        rig.session.pointerMove(0, {400, 400});
        QVERIFY(rig.session.key(Qt::Key_Q, Qt::NoModifier));
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Qr);
        // Ctrl+Shift+D ends this capture for the delayed one: it needs no selection and takes no picture.
        rig.begin();
        finished.clear();
        QVERIFY(rig.session.key(Qt::Key_D, Qt::ControlModifier | Qt::ShiftModifier));
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Delay);
        QVERIFY(!rig.session.key(Qt::Key_D, Qt::ControlModifier)); // Ctrl+D is the annotation's copy
        rig.begin();
        finished.clear();
        rig.session.act(int(CaptureSession::Action::Delay));
        QCOMPARE(finished.count(), 1);
    }

    void controlsFoundLaterJoinTheHover()
    {
        Rig rig;
        rig.tops = {QRect(100, 100, 600, 500)};
        rig.children = {{}};
        QList<QPair<std::size_t, QPoint>> asked;
        CaptureSession::Windows windows;
        windows.tops = rig.tops;
        windows.children = [&rig](std::size_t i) { return rig.children[i]; };
        windows.probe = [&asked](std::size_t i, QPoint p) { asked.append({i, p}); };
        rig.session.begin({&rig.screen}, std::move(windows));
        rig.session.pointerMove(0, {250, 250});
        QCOMPARE(rig.screen.hover(), QRect(100, 100, 600, 500)); // the window: nothing finer known
        QCOMPARE(asked.size(), 1);
        QCOMPARE(asked[0].first, std::size_t(0)); // asked about the window the point is in, at that point
        QCOMPARE(asked[0].second, QPoint(250, 250));
        // The probe answers: a control; the hover is worked out again at the cursor.
        rig.children[0] = {QRect(100, 100, 200, 500), QRect(150, 200, 300, 120)};
        rig.session.refreshHover();
        QCOMPARE(rig.screen.hover(), QRect(150, 200, 300, 120)); // the smallest holding the point
        rig.session.pointerMove(0, {110, 400});
        QCOMPARE(rig.screen.hover(), QRect(100, 100, 200, 500));
        // Outside every window: no question.
        asked.clear();
        rig.session.pointerMove(0, {900, 700});
        QVERIFY(asked.isEmpty());
        // Once a selection is made, the hover is not asked about.
        rig.drag({300, 300}, {399, 399});
        asked.clear();
        rig.session.pointerMove(0, {250, 250});
        QVERIFY(asked.isEmpty());
        rig.session.refreshHover(); // and refreshing then changes nothing
        QCOMPARE(rig.session.selectionRect(), QRect(300, 300, 100, 100));
    }

    // What the picture shows inside a window (a browser's, which cannot be
    // asked for its controls) is picked like a control: the innermost first,
    // the wheel out from it to the window. Not with whole windows only.
    void elementsSeenInThePictureAreHovered()
    {
        Rig rig;
        const QRect window(100, 100, 600, 500);
        const QRect card(150, 200, 300, 200);
        const QRect picture(170, 220, 120, 90);
        QList<QRect> areas;
        std::vector<QRect> seen; // nothing until the picture has been read
        CaptureSession::Windows windows;
        windows.tops = {window};
        windows.elements = [&](const QRect& area, QPoint) {
            areas.append(area);
            return seen;
        };
        rig.session.begin({&rig.screen}, std::move(windows));
        rig.session.pointerMove(0, {200, 250});
        QCOMPARE(rig.screen.hover(), window);
        QCOMPARE(areas.constLast(), window); // asked about the window's part of the picture
        seen = {picture, card};
        rig.session.refreshHover();
        QCOMPARE(rig.screen.hover(), picture);
        rig.session.wheel(0, {200, 250}, 1);
        QCOMPARE(rig.screen.hover(), card);
        rig.session.wheel(0, {200, 250}, 1);
        QCOMPARE(rig.screen.hover(), window);
        QVERIFY(rig.session.keyPressed(Qt::Key_Tab, Qt::NoModifier));
        areas.clear();
        rig.session.pointerMove(0, {201, 251});
        QCOMPARE(rig.screen.hover(), window);
        QVERIFY(areas.isEmpty()); // the picture is not read then
        QVERIFY(rig.session.keyPressed(Qt::Key_Tab, Qt::NoModifier));
        QCOMPARE(rig.screen.hover(), picture);
        // Off every window, the monitor's picture is asked about.
        seen = {};
        rig.session.pointerMove(0, {900, 700});
        QCOMPARE(areas.constLast(), QRect(0, 0, 1000, 800));
        seen = {picture, card};
        rig.click({201, 251});
        QCOMPARE(rig.session.selectionRect(), picture);
    }

    void hoverDimsEveryMonitorWithoutMakingASelection()
    {
        Rig rig;
        rig.tops = {QRect(100, 100, 600, 500)};
        CaptureScreen other(1);
        other.setGeometry(QRect(1000, 0, 1000, 800), 1.0, QSize(1000, 800));
        rig.session.begin({&rig.screen, &other}, {rig.tops, {}, {}});
        rig.session.pointerMove(0, {200, 200});
        QVERIFY(rig.screen.dimmed());
        QVERIFY(other.dimmed());
        QVERIFY(other.hover().isEmpty());
        QCOMPARE(rig.screen.hover(), QRect(100, 100, 600, 500));
        QVERIFY(!rig.session.hasSelection());
        QVERIFY(rig.screen.selection().isEmpty());
        rig.session.end();
        QVERIFY(!rig.screen.dimmed());
        QVERIFY(!other.dimmed());
    }

    // GitHub #409: a selection drawn onto another monitor is over both, on
    // their picture together; back onto the first it is on that one again.
    void selectionDrawnOntoAnotherMonitorSpansBoth()
    {
        Rig rig;
        CaptureScreen other(1);
        rig.beginTwo(other);
        QCOMPARE(rig.session.desktopRect(), QRect(0, 0, 1800, 800));
        // Qt sends the moves of a drag to the window pressed in, beyond its edges too.
        rig.session.pointerMove(0, {900, 50});
        rig.session.pointerPress(0, {900, 50}, Qt::LeftButton);
        rig.session.pointerMove(0, {950, 100});
        QCOMPARE(rig.session.selectionScreen(), 0);
        rig.session.pointerMove(0, {1099, 249});
        QCOMPARE(rig.session.selectionScreen(), CaptureSession::kDesktop);
        QCOMPARE(rig.session.selectionRect(), QRect(900, 50, 200, 200));
        rig.session.pointerMove(0, {999, 249});
        QCOMPARE(rig.session.selectionScreen(), 0);
        QCOMPARE(rig.session.selectionRect(), QRect(900, 50, 100, 200));
        rig.session.pointerMove(0, {1099, 249});
        rig.session.pointerRelease(0, {1099, 249}, Qt::LeftButton);
        QCOMPARE(rig.session.selectionScreen(), CaptureSession::kDesktop);
        // Each monitor has it whole in its own pixels; the toolbar goes to its bottom right corner's.
        QCOMPARE(rig.screen.selection(), QRect(900, 50, 200, 200));
        QCOMPARE(other.selection(), QRect(-100, -50, 200, 200));
        QVERIFY(!rig.screen.home());
        QVERIFY(other.home());
        QVERIFY(!rig.session.keyHintRows().contains(u"long"_s));
        // The picture: both monitors' pixels, black where neither is.
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.session.key(Qt::Key_Return, Qt::NoModifier);
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][1].toInt(), CaptureSession::kDesktop);
        const QRect rect = finished[0][2].toRect();
        QCOMPARE(rig.session.virtualRect(CaptureSession::kDesktop, rect), QRect(900, 50, 200, 200));
        const QImage picture = rig.session.desktopPicture().copy(rect);
        QCOMPARE(picture.size(), QSize(200, 200));
        QCOMPARE(picture.pixel(0, 0), qRgb(0x12, 0x34, 0x56));
        QCOMPARE(picture.pixel(150, 20), qRgb(0, 0, 0)); // (1050, 70): above the second monitor
        QCOMPARE(picture.pixel(150, 150), qRgb(0x20, 0x80, 0x20)); // (1050, 200)
        // Remembered where it was, for R.
        rig.session.end();
        CaptureScreen again(1);
        rig.beginTwo(again);
        rig.session.pointerMove(0, {100, 100});
        QVERIFY(rig.session.key(Qt::Key_R, Qt::NoModifier));
        QCOMPARE(rig.session.selectionScreen(), CaptureSession::kDesktop);
        QCOMPARE(rig.session.selectionRect(), QRect(900, 50, 200, 200));
    }

    void selectionMovedOntoAnotherMonitor()
    {
        Rig rig;
        CaptureScreen other(1);
        rig.beginTwo(other);
        rig.drag({800, 300}, {899, 399});
        QCOMPARE(rig.session.selectionScreen(), 0);
        // Moved over the edge: over both.
        rig.session.pointerPress(0, {850, 350}, Qt::LeftButton);
        rig.session.pointerMove(0, {1000, 350});
        rig.session.pointerRelease(0, {1000, 350}, Qt::LeftButton);
        QCOMPARE(rig.session.selectionScreen(), CaptureSession::kDesktop);
        QCOMPARE(rig.session.selectionRect(), QRect(950, 300, 100, 100));
        // Moved on from the second monitor's overlay: wholly on it.
        rig.session.pointerMove(1, {20, 250});
        rig.session.pointerPress(1, {20, 250}, Qt::LeftButton);
        rig.session.pointerMove(1, {120, 250});
        rig.session.pointerRelease(1, {120, 250}, Qt::LeftButton);
        QCOMPARE(rig.session.selectionScreen(), 1);
        QCOMPARE(rig.session.selectionRect(), QRect(50, 200, 100, 100));
        QVERIFY(rig.screen.selection().isEmpty());
        QVERIFY(other.home());
        // Its left edge dragged onto the first monitor, and Esc in the middle: as it was.
        rig.session.pointerPress(1, {50, 250}, Qt::LeftButton); // the left edge
        rig.session.pointerMove(1, {-60, 250});
        QCOMPARE(rig.session.selectionScreen(), CaptureSession::kDesktop);
        rig.session.key(Qt::Key_Escape, Qt::NoModifier);
        QCOMPARE(rig.session.selectionScreen(), 1);
        QCOMPARE(rig.session.selectionRect(), QRect(50, 200, 100, 100));
    }

    // The wheel past the whole screen: every monitor at once, as the click then picks.
    void wheelPastTheScreenPicksEveryMonitor()
    {
        Rig rig;
        CaptureScreen other(1);
        rig.beginTwo(other);
        rig.session.pointerMove(1, {100, 100});
        QCOMPARE(other.hover(), QRect(0, 0, 800, 600)); // no windows: the screen
        rig.session.wheel(1, {100, 100}, 1);
        QCOMPARE(other.hover(), QRect(-1000, -100, 1800, 800));
        QCOMPARE(rig.screen.hover(), QRect(0, 0, 1800, 800));
        QVERIFY(other.home()); // the size by the pointer
        QVERIFY(!rig.screen.home());
        rig.session.wheel(1, {100, 100}, 1); // no further
        rig.session.wheel(1, {100, 100}, -1);
        QCOMPARE(other.hover(), QRect(0, 0, 800, 600));
        QVERIFY(rig.screen.hover().isEmpty());
        rig.session.wheel(1, {100, 100}, 1);
        rig.session.pointerPress(1, {100, 100}, Qt::LeftButton);
        rig.session.pointerRelease(1, {100, 100}, Qt::LeftButton);
        QCOMPARE(rig.session.selectionScreen(), CaptureSession::kDesktop);
        QCOMPARE(rig.session.selectionRect(), QRect(0, 0, 1800, 800));
        // Its bottom right corner is in the gap below the second monitor: the
        // toolbar on the first, which has most of it.
        QVERIFY(rig.screen.home());
        QVERIFY(!other.home());
        // A long screenshot and a recording follow one window: not over several monitors.
        QSignalSpy finished(&rig.session, &CaptureSession::finished);
        rig.session.act(static_cast<int>(CaptureSession::Action::Long));
        rig.session.act(static_cast<int>(CaptureSession::Action::Record));
        QCOMPARE(finished.count(), 0);
        QVERIFY(!rig.screen.notice().isEmpty());

        // One monitor: the screen is as far as the wheel goes.
        Rig one;
        one.begin();
        one.session.pointerMove(0, {100, 100});
        one.session.wheel(0, {100, 100}, 3);
        QCOMPARE(one.screen.hover(), QRect(0, 0, 1000, 800));
        QVERIFY(one.session.desktopPicture().isNull());
    }

    // Annotations on a selection over two monitors are drawn on their picture
    // together, from either overlay; they hold the selection to it.
    void annotationsOverSeveralMonitors()
    {
        Rig rig;
        CaptureScreen other(1);
        rig.beginTwo(other);
        rig.session.pointerMove(0, {900, 200});
        rig.session.pointerPress(0, {900, 200}, Qt::LeftButton);
        rig.session.pointerMove(0, {1199, 399});
        rig.session.pointerRelease(0, {1199, 399}, Qt::LeftButton);
        QCOMPARE(rig.session.annotationScreen(), CaptureSession::kDesktop);
        QCOMPARE(rig.session.annotation()->document().canvas, QSize(1800, 800));
        QCOMPARE(rig.screen.annotationArea(), QRect(0, 0, 1800, 800));
        QCOMPARE(other.annotationArea(), QRect(-1000, -100, 1800, 800));
        // A rectangle drawn on the second monitor's overlay, in the desktop picture's pixels.
        rig.session.key(Qt::Key_1, Qt::NoModifier);
        rig.session.pointerMove(1, {50, 150});
        rig.session.pointerPress(1, {50, 150}, Qt::LeftButton);
        rig.session.pointerMove(1, {100, 200});
        rig.session.pointerMove(1, {150, 250});
        rig.session.pointerRelease(1, {150, 250}, Qt::LeftButton);
        rig.session.key(Qt::Key_1, Qt::NoModifier);
        QVERIFY(rig.session.hasAnnotations());
        const annot::Document& doc = rig.session.annotation()->document();
        QCOMPARE(doc.items.size(), 1);
        const QRectF box = annot::bounds(doc, doc.items.first());
        QVERIFY2(std::abs(box.center().x() - 1100) < 4 && std::abs(box.center().y() - 300) < 4,
            qPrintable(u"%1,%2"_s.arg(box.center().x()).arg(box.center().y())));
        // With annotations it stays on their picture, even wholly on one monitor.
        rig.session.pointerPress(0, {950, 300}, Qt::LeftButton); // inside, clear of the rectangle
        rig.session.pointerMove(0, {1250, 300});
        rig.session.pointerRelease(0, {1250, 300}, Qt::LeftButton);
        QCOMPARE(rig.session.selectionScreen(), CaptureSession::kDesktop);
        QCOMPARE(rig.session.selectionRect(), QRect(1200, 200, 300, 200));
        // Kept and brought back (the history, Esc and Ctrl+Z) on the desktop picture.
        const CaptureSession::Kept kept = rig.session.kept();
        QCOMPARE(kept.screen, CaptureSession::kDesktop);
        QVERIFY(kept.doc && kept.doc->items.size() == 1);
        rig.session.replaceShot({}, -1, {}, std::nullopt);
        QVERIFY(!rig.session.hasAnnotations());
        rig.session.replaceShot({}, kept.screen, kept.rect, kept.doc);
        QCOMPARE(rig.session.selectionScreen(), CaptureSession::kDesktop);
        QCOMPARE(rig.session.annotation()->document().items.size(), 1);
        QVERIFY(other.home());
    }

    void historyKeepsASelectionOverSeveralMonitors()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString folder = dir.filePath(u"capture-history"_s);
        HistoryShot shot;
        shot.id = u"2000"_s;
        QImage left(64, 48, QImage::Format_RGB32);
        left.fill(qRgb(1, 2, 3));
        QImage right(32, 40, QImage::Format_RGB32);
        right.fill(qRgb(4, 5, 6));
        shot.screens = {{QRect(0, 0, 64, 48), 1.0, left}, {QRect(64, 8, 32, 40), 1.0, right}};
        shot.spans = true;
        shot.selection = QRect(50, 10, 30, 20);
        CaptureHistory history;
        history.setFolder(folder);
        history.add(shot);
        history.flush();
        const std::optional<HistoryShot> read = CaptureHistory::read(folder, u"2000"_s);
        QVERIFY(read);
        QVERIFY(read->spans);
        QCOMPARE(read->screen, -1);
        QCOMPARE(read->selection, QRect(50, 10, 30, 20));
    }

    void copyAndPinActions()
    {
        for (int way = 0; way < 4; ++way) {
            Rig rig;
            rig.session.setPinOnCopy(way != 3);
            rig.session.setCopyOnSelect(way == 1);
            CaptureSession::MouseActions actions;
            actions.middle = u"copypin"_s;
            rig.session.setMouseActions(actions);
            rig.begin();
            QSignalSpy finished(&rig.session, &CaptureSession::finished);
            rig.drag({100, 100}, {199, 199});
            if (way == 0)
                rig.session.key(Qt::Key_Return, Qt::NoModifier);
            else if (way == 2)
                rig.session.act(static_cast<int>(CaptureSession::Action::Copy));
            else if (way == 3) {
                rig.session.pointerPress(0, {150, 150}, Qt::MiddleButton);
                QCOMPARE(finished.count(), 0); // act on release, not on the window underneath
                rig.session.pointerRelease(0, {150, 150}, Qt::MiddleButton);
            }
            QCOMPARE(finished.count(), 1);
            QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::CopyPin);
            QCOMPARE(finished[0][2].toRect(), QRect(100, 100, 100, 100));
        }
    }

    void doubleLeftFollowsTheSetting()
    {
        for (const QString& name : {u"none"_s, u"save"_s}) {
            Rig rig;
            rig.begin();
            CaptureSession::MouseActions actions;
            actions.doubleLeft = name;
            rig.session.setMouseActions(actions);
            QSignalSpy finished(&rig.session, &CaptureSession::finished);
            rig.drag({100, 100}, {199, 199});
            rig.click({150, 150});
            rig.session.pointerPress(0, {150, 150}, Qt::LeftButton);
            rig.session.doubleClick(0, {150, 150});
            QCOMPARE(finished.count(), name == u"none" ? 0 : 1);
            if (name == u"save")
                QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Save);
        }
    }

    void toolToggleAndGestureRefreshCursor()
    {
        Rig rig;
        rig.begin();
        rig.drag({100, 100}, {499, 399});
        AnnotationModel* annot = rig.session.annotation();
        QVERIFY(annot);
        // Hover inside the selection: cursor is SizeAllCursor (selection move).
        rig.session.pointerMove(0, {250, 250});
        QCOMPARE(rig.screen.cursorShape(), int(Qt::SizeAllCursor));
        // Enabling Rect tool via key '1' immediately refreshes cursorShape to CrossCursor without mouse motion.
        QVERIFY(rig.session.key(Qt::Key_1, Qt::NoModifier));
        QCOMPARE(rig.screen.cursorShape(), int(Qt::CrossCursor));
        // Draw a rectangle, then drag its edge body (clear of the midpoint resize handle) right onto
        // the selection's left edge: active annotation gesture keeps SizeAllCursor instead of flickering.
        rig.drag({120, 150}, {220, 220});
        const QPoint edge(120, 165);
        rig.session.pointerMove(0, edge);
        QCOMPARE(rig.screen.cursorShape(), int(Qt::SizeAllCursor));
        rig.session.pointerPress(0, edge, Qt::LeftButton);
        rig.session.pointerMove(0, {100, 165}); // directly on the selection's left border!
        QCOMPARE(rig.screen.cursorShape(), int(Qt::SizeAllCursor));
        rig.session.pointerRelease(0, {100, 165}, Qt::LeftButton);
        // Turning off Rect tool via Esc refreshes cursor immediately.
        rig.session.pointerMove(0, {350, 300});
        QCOMPARE(rig.screen.cursorShape(), int(Qt::CrossCursor));
        QVERIFY(rig.session.key(Qt::Key_Escape, Qt::NoModifier));
        QCOMPARE(annot->tool(), -1);
        QCOMPARE(rig.screen.cursorShape(), int(Qt::SizeAllCursor));
    }

    // GitHub #761: smooth hover outline transitions, speed settings, and gap anti-flicker.
    void hoverMotionSmoothTransitionAndGapAntiFlicker()
    {
        const QRect elemA(100, 100, 80, 32);
        const QRect elemB(190, 100, 80, 32);
        const QRect bigWindow(0, 0, 1000, 800);

        // First appearance snaps directly with no fly-in from (0,0,0,0).
        HoverMotion motion;
        QVERIFY(motion.setTarget(elemA, false));
        QCOMPARE(motion.current(), elemA);
        QCOMPARE(motion.committed(), elemA);
        QVERIFY(!motion.active());
        QVERIFY(!motion.holding());

        // Fast sweep across a narrow gap: elemA -> bigWindow (25 ms) -> elemB.
        // The enclosing window must not flash into view while crossing the gap.
        QVERIFY(motion.setTarget(bigWindow, false));
        QVERIFY(motion.holding());
        QVERIFY(motion.active());
        QCOMPARE(motion.current(), elemA);
        QCOMPARE(motion.committed(), elemA);
        motion.advance(0.025);
        QVERIFY(motion.holding());
        QCOMPARE(motion.current(), elemA);

        // Landing on elemB cancels the held expansion and glides smoothly from elemA to elemB.
        QVERIFY(motion.setTarget(elemB, false));
        QVERIFY(!motion.holding());
        QCOMPARE(motion.committed(), elemB);
        QVERIFY(motion.active());
        int prevX = elemA.x();
        for (int frame = 0; frame < 30 && motion.active(); ++frame) {
            motion.advance(0.016);
            const QRect r = motion.current();
            QVERIFY2(r.x() >= prevX && r.x() <= elemB.x(), "monotone move with zero overshoot");
            QCOMPARE(r.y(), elemA.y());
            QCOMPARE(r.height(), elemA.height());
            prevX = r.x();
        }
        QVERIFY(!motion.active());
        QCOMPARE(motion.current(), elemB);

        // Pausing in the gap past the hold window smoothly expands to the enclosing window.
        QVERIFY(motion.setTarget(bigWindow, false));
        QVERIFY(motion.holding());
        motion.advance(0.060); // crosses the 50 ms hold and begins expanding
        QVERIFY(!motion.holding());
        QCOMPARE(motion.committed(), bigWindow);
        QVERIFY(motion.active());
        const QRect mid = motion.current();
        QVERIFY(mid.width() > elemB.width() && mid.width() < bigWindow.width());
        for (int frame = 0; frame < 40 && motion.active(); ++frame)
            motion.advance(0.016);
        QVERIFY(!motion.active());
        QCOMPARE(motion.current(), bigWindow);

        // Shrinking from window to element begins immediately with no hold.
        QVERIFY(motion.setTarget(elemA, false));
        QVERIFY(!motion.holding());
        QCOMPARE(motion.committed(), elemA);
        motion.advance(0.030);
        QVERIFY(motion.current().width() < bigWindow.width() && motion.current().width() > elemA.width());
        for (int frame = 0; frame < 40 && motion.active(); ++frame)
            motion.advance(0.016);
        QCOMPARE(motion.current(), elemA);

        // Immediate expansion (wheel / Tab) bypasses the gap hold.
        QVERIFY(motion.setTarget(bigWindow, true));
        QVERIFY(!motion.holding());
        QCOMPARE(motion.committed(), bigWindow);
        motion.advance(0.020);
        QVERIFY(motion.current().width() > elemA.width());

        // Speed presets: Fast progresses farther than Normal, and Normal farther than Slow, in the same time.
        const auto widthAfter = [&](HoverSpeed speed) {
            HoverMotion m;
            m.setSpeed(speed);
            m.setTarget(elemA, true);
            m.setTarget(bigWindow, true);
            m.advance(0.040);
            return m.current().width();
        };
        const int fastW = widthAfter(HoverSpeed::Fast);
        const int normalW = widthAfter(HoverSpeed::Normal);
        const int slowW = widthAfter(HoverSpeed::Slow);
        QVERIFY(fastW > normalW && normalW > slowW);

        // Off snaps immediately and stays inactive.
        HoverMotion off;
        off.setSpeed(HoverSpeed::Off);
        off.setTarget(elemA, false);
        off.setTarget(bigWindow, false);
        QCOMPARE(off.current(), bigWindow);
        QVERIFY(!off.active());

        // Negative multi-monitor coordinates settle cleanly too.
        HoverMotion spanning;
        spanning.setTarget(QRect(-600, -100, 200, 150), true);
        spanning.setTarget(QRect(-1000, -100, 1800, 800), true);
        for (int frame = 0; frame < 50 && spanning.active(); ++frame)
            spanning.advance(0.016);
        QVERIFY(!spanning.active());
        QCOMPARE(spanning.current(), QRect(-1000, -100, 1800, 800));
    }

    void hoverMotionVelocityTransitAndLanding()
    {
        const QRect elemA(50, 50, 80, 32);
        const QRect elemB(180, 50, 240, 140);
        const QRect elemC(460, 80, 60, 28);
        const QRect elemD(620, 260, 140, 48);

        HoverMotion motion;
        QVERIFY(motion.setTarget(elemA, false));
        QCOMPARE(motion.current(), elemA);

        // Fast sweep across elemB and elemC toward elemD: intermediate elements are held, never flashing.
        motion.notePointerMove(1200.0, 0.016);
        QVERIFY(motion.setTarget(elemB, false));
        QVERIFY(motion.holding());
        QCOMPARE(motion.committed(), elemA);
        motion.advance(0.016);
        QCOMPARE(motion.current(), elemA);

        motion.notePointerMove(1100.0, 0.016);
        QVERIFY(motion.setTarget(elemC, false));
        QVERIFY(motion.holding());
        QCOMPARE(motion.committed(), elemA);
        motion.advance(0.016);
        QCOMPARE(motion.current(), elemA);

        motion.notePointerMove(900.0, 0.016);
        QVERIFY(motion.setTarget(elemD, false));
        QVERIFY(motion.holding());
        QCOMPARE(motion.committed(), elemA);

        // Decelerating onto elemD commits immediately for one direct glide from elemA to elemD.
        QVERIFY(motion.notePointerMove(120.0, 0.016));
        QVERIFY(!motion.holding());
        QCOMPARE(motion.committed(), elemD);
        QVERIFY(motion.active());
        for (int frame = 0; frame < 50 && motion.active(); ++frame)
            motion.advance(0.016);
        QVERIFY(!motion.active());
        QCOMPARE(motion.current(), elemD);

        // Stopping dead (no further pointer moves) commits within ~24 ms stillness, never lagging 70+ ms.
        motion.notePointerMove(900.0, 0.016);
        QVERIFY(motion.setTarget(elemA, false));
        QVERIFY(motion.holding());
        motion.advance(0.016);
        QVERIFY(motion.holding());
        motion.advance(0.016); // total stillTime = 32 ms >= 24 ms -> commits immediately!
        QVERIFY(!motion.holding());
        QCOMPARE(motion.committed(), elemA);
        for (int frame = 0; frame < 50 && motion.active(); ++frame)
            motion.advance(0.016);
        QCOMPARE(motion.current(), elemA);

        // Medium-speed rapid hopping across mixed-size elements (380 px/s) suppresses intermediate strobing.
        motion.notePointerMove(380.0, 0.016);
        QVERIFY(motion.setTarget(elemB, false));
        QVERIFY(motion.holding()); // dramatic size jump (>=2.5x) held
        motion.notePointerMove(380.0, 0.016);
        QVERIFY(motion.setTarget(elemC, false));
        QVERIFY(motion.holding()); // rapid hop stays held
        QCOMPARE(motion.committed(), elemA);

        // Slow, deliberate move to a new element commits immediately with no transit hold.
        QVERIFY(motion.notePointerMove(100.0, 0.050)); // braking onto held elemC commits it immediately
        QCOMPARE(motion.committed(), elemC);
        for (int frame = 0; frame < 50 && motion.active(); ++frame)
            motion.advance(0.016);
        motion.notePointerMove(100.0, 0.016);
        QVERIFY(motion.setTarget(elemD, false));
        QVERIFY(!motion.holding());
        QCOMPARE(motion.committed(), elemD);

        // Cruising fast across a wide intermediate element (> 100 ms transit) keeps holding without flashing.
        motion.notePointerMove(1000.0, 0.016);
        QVERIFY(motion.setTarget(elemB, false));
        QVERIFY(motion.holding());
        for (int i = 0; i < 8; ++i) { // 128 ms still flying at 1000 px/s
            motion.advance(0.016);
            motion.notePointerMove(1000.0, 0.016);
        }
        QVERIFY(motion.holding());
        QCOMPARE(motion.committed(), elemD);

        // Browsing down a list across wide parent-window gaps (150 ms each at 190 px/s) glides row-to-row
        // without ever flashing the enclosing window, then stopping dead on the window commits in ~42 ms.
        const QRect window(0, 0, 1920, 1080);
        const QRect row1(40, 200, 260, 28);
        const QRect row2(40, 270, 240, 28);
        HoverMotion browse;
        QVERIFY(browse.setTarget(row1, false));
        QCOMPARE(browse.committed(), row1);
        browse.notePointerMove(190.0, 0.016);
        QVERIFY(browse.setTarget(window, false)); // enter 30px gap
        for (int i = 0; i < 10; ++i) { // 160 ms crossing gap while moving
            browse.advance(0.016);
            browse.notePointerMove(190.0, 0.016);
        }
        QVERIFY(browse.holding());
        QCOMPARE(browse.committed(), row1); // never flashed the whole window
        QVERIFY(browse.setTarget(row2, false));
        QVERIFY(!browse.holding());
        QCOMPARE(browse.committed(), row2); // glided directly to row2!

        browse.notePointerMove(190.0, 0.016);
        QVERIFY(browse.setTarget(window, false)); // move onto empty window and stop dead
        browse.advance(0.016);
        browse.advance(0.016);
        QVERIFY(browse.holding()); // 32 ms < 42 ms
        browse.advance(0.016); // 48 ms >= 42 ms stillness -> commits window
        QVERIFY(!browse.holding());
        QCOMPARE(browse.committed(), window);
    }

    void hoverSessionTransitionIntegration()
    {
        Rig rig;
        const QRect win(50, 50, 800, 600);
        const QRect elemA(100, 100, 80, 40);
        const QRect elemB(190, 100, 80, 40);
        rig.tops = {win};
        rig.children = {{elemA, elemB}};
        rig.begin();

        // First move onto elemA snaps immediately.
        rig.session.pointerMove(0, {120, 120});
        QCOMPARE(rig.screen.hover(), elemA);
        QCOMPARE(rig.screen.shownHover(), elemA);
        QVERIFY(!rig.screen.hoverAnimating());

        // Crossing the 10 px gap between elemA and elemB hits `win` logically (so clicking stays accurate),
        // while shownHover and hoverLabelRect stay on elemA during the brief hold.
        rig.session.pointerMove(0, {185, 120});
        QCOMPARE(rig.screen.hover(), win);
        QCOMPARE(rig.screen.shownHover(), elemA);
        QCOMPARE(rig.screen.hoverLabelRect(), elemA);
        QVERIFY(rig.screen.hoverAnimating());
        rig.screen.stepHoverAnimation(0.020);
        QCOMPARE(rig.screen.shownHover(), elemA);

        // Reaching elemB glides directly from elemA to elemB without ever flashing `win`.
        rig.session.pointerMove(0, {210, 120});
        QCOMPARE(rig.screen.hover(), elemB);
        QCOMPARE(rig.screen.hoverLabelRect(), elemB);
        QVERIFY(rig.screen.hoverAnimating());
        for (int i = 0; i < 40 && rig.screen.hoverAnimating(); ++i) {
            rig.screen.stepHoverAnimation(0.016);
            QVERIFY(rig.screen.shownHover().width() <= elemB.width() + 2);
        }
        QVERIFY(!rig.screen.hoverAnimating());
        QCOMPARE(rig.screen.shownHover(), elemB);

        // Wheel stepping out bypasses the gap hold and starts expanding immediately.
        rig.session.wheel(0, {210, 120}, 1);
        QCOMPARE(rig.screen.hover(), win);
        QCOMPARE(rig.screen.hoverLabelRect(), win);
        rig.screen.stepHoverAnimation(0.025);
        QVERIFY(rig.screen.shownHover().width() > elemB.width());

        // Clicking picks the logical hover and stops the hover animation at once.
        rig.click({210, 120});
        QCOMPARE(rig.screen.selection(), win);
        QVERIFY(!rig.screen.hoverAnimating());
        QVERIFY(rig.screen.shownHover().isEmpty());

        // Setting Off disables animation immediately on a fresh capture.
        rig.session.setHoverAnimation(HoverSpeed::Off);
        QCOMPARE(rig.session.hoverAnimation(), u"off"_s);
        rig.begin();
        rig.session.pointerMove(0, {120, 120});
        QCOMPARE(rig.screen.shownHover(), elemA);
        rig.session.pointerMove(0, {185, 120});
        QCOMPARE(rig.screen.shownHover(), win);
        QVERIFY(!rig.screen.hoverAnimating());
    }

    // Uniformly expanding/shrinking a selection and Alt-symmetric handle drags (#763).
    void expandRectAndSymmetricDrag()
    {
        const QRect screen(0, 0, 1000, 800);
        const QRect box(100, 100, 200, 80);
        // Symmetrical 4-side expand and exact round-trip shrink.
        const QRect grown = expandRect(box, 4, {}, screen);
        QCOMPARE(grown, QRect(96, 96, 208, 88));
        QCOMPARE(expandRect(grown, -4, {}, screen), box);
        // Touching one screen edge stops that side without shifting the element inside.
        QCOMPARE(expandRect(QRect(2, 100, 200, 80), 4, {}, screen), QRect(0, 96, 206, 88));
        // Shrinking past 1 px never flips and stays centred.
        QCOMPARE(expandRect(QRect(100, 100, 6, 40), -4, {}, screen), QRect(102, 104, 1, 32));
        QCOMPARE(expandRect(QRect(100, 100, 1, 1), -4, {}, screen), QRect(100, 100, 1, 1));
        // Locked aspect ratio expands and shrinks symmetrically around the middle.
        const QRect wide = expandRect(QRect(100, 100, 160, 90), 4, QSize(16, 9), screen);
        QCOMPARE(wide, QRect(96, 98, 168, 95));
        const QRect tall = expandRect(QRect(100, 100, 90, 160), 4, QSize(9, 16), screen);
        QCOMPARE(tall, QRect(98, 96, 95, 168));
        // Negative-origin multi-monitor desktop bounds.
        const QRect desktop(-1920, 0, 3840, 1080);
        QCOMPARE(expandRect(QRect(-1918, 20, 100, 50), 4, {}, desktop), QRect(-1920, 16, 106, 58));

        // Symmetric handle dragging (Alt + edge / corner).
        QCOMPARE(dragHandleSymmetric(box, Handle::Right, {20, 999}, {}, screen), QRect(80, 100, 240, 80));
        QCOMPARE(dragHandleSymmetric(box, Handle::Left, {-20, 0}, {}, screen), QRect(80, 100, 240, 80));
        QCOMPARE(dragHandleSymmetric(box, Handle::Top, {0, -10}, {}, screen), QRect(100, 90, 200, 100));
        QCOMPARE(dragHandleSymmetric(box, Handle::BottomRight, {20, 15}, {}, screen), QRect(80, 85, 240, 110));
        // Dragging past centre swaps cleanly around the original centre.
        QCOMPARE(dragHandleSymmetric(box, Handle::Right, {-150, 0}, {}, screen), QRect(150, 100, 100, 80));
        // Symmetric + locked ratio (Shift+Alt).
        QCOMPARE(dragHandleSymmetric(QRect(100, 100, 200, 100), Handle::Right, {20, 0}, QSize(200, 100), screen),
            QRect(80, 90, 240, 120));
    }

    void expandSelectionByWheelKeysAndAltDrag()
    {
        Rig rig;
        CaptureSession& s = rig.session;
        rig.begin();
        rig.drag({100, 100}, {299, 179});
        QCOMPARE(s.selectionRect(), QRect(100, 100, 200, 80));
        QVERIFY(s.keyHints().contains(u"expand"_s));

        // Bare selection: wheel expands/shrinks 4 px per side; Ctrl 1 px; Shift 10 px.
        s.wheelAngle(0, {150, 140}, 120, 100);
        QCOMPARE(s.selectionRect(), QRect(96, 96, 208, 88));
        s.wheelAngle(0, {150, 140}, -120, 200);
        QCOMPARE(s.selectionRect(), QRect(100, 100, 200, 80));
        s.wheelAngle(0, {150, 140}, 120, 300, Qt::ControlModifier);
        QCOMPARE(s.selectionRect(), QRect(99, 99, 202, 82));
        s.wheelAngle(0, {150, 140}, 120, 400, Qt::ShiftModifier);
        QCOMPARE(s.selectionRect(), QRect(89, 89, 222, 102));

        // Smooth touchpad deltas accumulate to one notch and reset on direction flip.
        s.wheelAngle(0, {150, 140}, 60, 500);
        QCOMPARE(s.selectionRect(), QRect(89, 89, 222, 102));
        s.wheelAngle(0, {150, 140}, -60, 520); // flipped: discards the +60
        QCOMPARE(s.selectionRect(), QRect(89, 89, 222, 102));
        s.wheelAngle(0, {150, 140}, -60, 600);
        QCOMPARE(s.selectionRect(), QRect(93, 93, 214, 94));

        // +/- keys expand/shrink 4 px (Ctrl: 1 px), even while a tool is on.
        QVERIFY(s.key(Qt::Key_Plus, Qt::ShiftModifier)); // main-row Shift+= still steps 4 px
        QCOMPARE(s.selectionRect(), QRect(89, 89, 222, 102));
        QVERIFY(s.key(Qt::Key_Equal, Qt::NoModifier));
        QCOMPARE(s.selectionRect(), QRect(85, 85, 230, 110));
        QVERIFY(s.key(Qt::Key_Minus, Qt::ControlModifier));
        QCOMPARE(s.selectionRect(), QRect(86, 86, 228, 108));
        QVERIFY(s.key(Qt::Key_Underscore, Qt::ShiftModifier));
        QCOMPARE(s.selectionRect(), QRect(90, 90, 220, 100));

        // With an annotation tool on: plain wheel sizes the tool, Alt+wheel and +/- still expand the selection.
        s.annotation()->setTool(0); // rectangle
        const int widthBefore = s.annotation()->panel().value(u"width"_s).toInt();
        s.wheelAngle(0, {150, 140}, 120, 700);
        QCOMPARE(s.selectionRect(), QRect(90, 90, 220, 100));
        QVERIFY(s.annotation()->panel().value(u"width"_s).toInt() > widthBefore);
        // Qt converts Alt+wheel into horizontal delta: wheeled() picks up angleDeltaX.
        s.wheeled(0, 150, 140, 0, 120, Qt::AltModifier);
        QCOMPARE(s.selectionRect(), QRect(86, 86, 228, 108));
        QVERIFY(s.key(Qt::Key_Minus, Qt::NoModifier));
        QCOMPARE(s.selectionRect(), QRect(90, 90, 220, 100));

        // While typing text, +/- and Alt+wheel do not touch the selection.
        s.annotation()->setTool(6); // text
        s.pointerPress(0, {140, 130}, Qt::LeftButton);
        s.pointerRelease(0, {140, 130}, Qt::LeftButton);
        QVERIFY(s.annotation()->editingText());
        QVERIFY(!s.key(Qt::Key_Plus, Qt::ShiftModifier));
        s.wheelAngle(0, {150, 140}, 120, 800, Qt::AltModifier);
        QCOMPARE(s.selectionRect(), QRect(90, 90, 220, 100));
        s.key(Qt::Key_Escape, Qt::NoModifier); // close empty text
        s.annotation()->setTool(-1);

        // Alt + handle drag resizes symmetrically and toggles live mid-drag.
        // Right edge of (90, 90, 220, 100) is x = 309 (exclusive 310).
        s.pointerPress(0, {309, 140}, Qt::LeftButton);
        s.pointerMove(0, {329, 140}, Qt::NoModifier);
        QCOMPARE(s.selectionRect(), QRect(90, 90, 240, 100));
        QVERIFY(s.key(Qt::Key_Alt, Qt::AltModifier));
        QCOMPARE(s.selectionRect(), QRect(70, 90, 260, 100));
        s.keyReleased(Qt::Key_Alt);
        QCOMPARE(s.selectionRect(), QRect(90, 90, 240, 100));
        s.pointerMove(0, {329, 140}, Qt::AltModifier | Qt::ShiftModifier);
        QCOMPARE(s.selectionRect(), QRect(70, 81, 260, 118));
        s.pointerRelease(0, {329, 140}, Qt::LeftButton);

        // Expanding a recalled selection clears the recalled index; +/- does nothing before a selection.
        s.key(Qt::Key_Return, Qt::NoModifier); // record selection into history
        rig.begin();
        QVERIFY(!s.key(Qt::Key_Plus, Qt::NoModifier));
        QVERIFY(s.key(Qt::Key_R, Qt::NoModifier));
        QCOMPARE(s.recalledSelection(), 0);
        QVERIFY(s.key(Qt::Key_Equal, Qt::ControlModifier));
        QCOMPARE(s.recalledSelection(), -1);
    }

    void cursorPatchReversibleOnSdrAndHdr()
    {
        HCURSOR arrow = ::LoadCursorW(nullptr, IDC_ARROW);
        QVERIFY(arrow != nullptr);

        QImage sdr(320, 240, QImage::Format_RGB32);
        sdr.fill(qRgb(42, 110, 180));
        const QImage cleanSdr = sdr.copy();

        HdrPixels hdr;
        hdr.width = sdr.width();
        hdr.height = sdr.height();
        hdr.sdrWhiteNits = 200.0;
        hdr.rgba.resize(static_cast<std::size_t>(hdr.width) * hdr.height * 4, 0x3C00);
        const std::size_t brightIdx = (static_cast<std::size_t>(62) * hdr.width + 82) * 4;
        hdr.rgba[brightIdx] = hdr.rgba[brightIdx + 1] = hdr.rgba[brightIdx + 2] = 0x4000; // super-white 2.0
        const std::vector<std::uint16_t> cleanHdr = hdr.rgba;

        const QPoint hotspot(80, 60);
        const CursorPatch patch = captureCursorPatch(sdr, &hdr, hotspot, arrow);
        QVERIFY(!patch.isNull() && patch.withoutCursor.sizeInBytes() < 64 * 1024);
        QVERIFY(!patch.hdrWithout.isNull() && !patch.hdrWith.isNull());

        QImage refSdr = cleanSdr.copy();
        QVERIFY(drawCursor(refSdr, hotspot, arrow));
        HdrPixels refHdr = hdr;
        paintSdrOver(refHdr, cleanSdr, refSdr);

        applyCursorPatch(sdr, &hdr, patch, true);
        QCOMPARE(sdr, refSdr);
        QCOMPARE(hdr.rgba, refHdr.rgba);
        QVERIFY(sdr != cleanSdr);

        applyCursorPatch(sdr, &hdr, patch, false);
        QCOMPARE(sdr, cleanSdr);
        QCOMPARE(hdr.rgba, cleanHdr);

        applyCursorPatch(sdr, &hdr, patch, true);
        QCOMPARE(sdr, refSdr);
        QCOMPARE(hdr.rgba, refHdr.rgba);

        QImage edge = cleanSdr.copy();
        const CursorPatch edgePatch = captureCursorPatch(edge, nullptr, QPoint(318, 238), arrow);
        QVERIFY(!edgePatch.isNull() && edge.rect().contains(edgePatch.rect));
        applyCursorPatch(edge, nullptr, edgePatch, true);
        applyCursorPatch(edge, nullptr, edgePatch, false);
        QCOMPARE(edge, cleanSdr);
    }

    void cursorToggleKeyAndSession()
    {
        Rig rig;
        rig.begin();
        CaptureSession& s = rig.session;
        QSignalSpy toggleSpy(&s, &CaptureSession::cursorToggleRequested);

        s.setCursorState(false, false);
        QVERIFY(!s.cursorAvailable() && !s.cursorShown());
        QVERIFY(s.key(Qt::Key_M, Qt::ControlModifier));
        QCOMPARE(toggleSpy.count(), 0);

        s.setCursorState(true, false);
        QVERIFY(s.key(Qt::Key_M, Qt::ControlModifier));
        QCOMPARE(toggleSpy.count(), 1);
        QCOMPARE(toggleSpy.takeFirst().first().toBool(), true);

        rig.drag({50, 50}, {200, 180});
        QVERIFY(s.annotation()->active());

        s.setCursorState(true, true);
        QImage updated = rig.screen.image().copy();
        updated.setPixel(80, 80, qRgb(255, 0, 128));
        rig.screen.setImage(updated);
        s.pictureUpdated(0, QRect(75, 75, 16, 16));
        QCOMPARE(s.annotation()->base().pixel(80, 80), qRgb(255, 0, 128));

        QVERIFY(s.key(Qt::Key_M, Qt::ControlModifier));
        QCOMPARE(toggleSpy.count(), 1);
        QCOMPARE(toggleSpy.takeFirst().first().toBool(), false);
    }
};

int main(int argc, char** argv)
{
    // Text annotations lay their words out with the fonts: a font database
    // needs a QGuiApplication, offscreen being enough.
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    if (!qEnvironmentVariableIsSet("QT_QPA_FONTDIR"))
        qputenv("QT_QPA_FONTDIR", (qEnvironmentVariable("WINDIR", u"C:\\Windows"_s) + u"\\Fonts"_s).toLocal8Bit());
    QGuiApplication app(argc, argv);
    TestCapture test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_capture.moc"
