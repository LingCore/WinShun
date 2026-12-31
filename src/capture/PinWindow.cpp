#include "PinWindow.h"

#include "AnnotationCommands.h"
#include "AnnotationFormat.h"
#include "RoundedCorners.h"

#include <QCache>
#include <QPainterPath>

#include <QBuffer>
#include <QCoreApplication>
#include <QDebug>
#include <QGuiApplication>
#include <QPainter>

#include <imm.h>
#include <windowsx.h>

#include <algorithm>
#include <utility>
#include <cmath>
#include <cstring>
#include <thread>

namespace ws::capture {

namespace {

const wchar_t* const kClassName = L"WinShun.Pin";
constexpr UINT kEncoded = WM_APP + 1; // the PNG bytes of a collapsed pin are made (lParam: the job)
constexpr UINT_PTR kHintTimer = 1;
constexpr UINT_PTR kTranslateBarHideTimer = 2;
constexpr UINT_PTR kTranslateTipTimer = 3;
constexpr UINT_PTR kShimmerTimer = 4;
constexpr UINT kTranslateBarGraceMs = 420;
constexpr UINT kTranslateTipDelayMs = 260;
constexpr UINT kShimmerTickMs = 80;
constexpr UINT kShimmerLargeTickMs = 120;
constexpr qint64 kHintHoldMs = 900; // the zoom or opacity stays this long after the last notch ...
constexpr qint64 kNoteHoldMs = 1800; // status notes (Tab 看原文, 没有找到文字) float outside and stay readable
constexpr qint64 kHintFadeMs = 240; // ... then fades out in this
constexpr UINT kFadeTickMs = 16; // 60 fps fade on the lightweight pill window
constexpr qint64 kPillHoldMs = 2200; // the text pick's pill: long enough to read, then fades out (GitHub #258)
constexpr qint64 kAutoReadyHoldMs = 1600;
constexpr qint64 kSelectionHintHoldMs = 1800;
constexpr qint64 kCopiedHoldMs = 1500;
// Skip automatic background OCR on tiny swatches or giant stitched pictures (> 4K*4K); manual T / Shift+C still reads them.
constexpr qint64 kAutoOcrMaxPixels = 16'000'000;

// Showing a topmost owned window can lift the whole pin above a tracking
// menu. Hover timers and asynchronous replies still run in its nested loop.
bool inMenuLoop()
{
    GUITHREADINFO gui {sizeof gui};
    return ::GetGUIThreadInfo(::GetCurrentThreadId(), &gui) && (gui.flags & GUI_INMENUMODE);
}

qint64 steadyNowMs()
{
    return static_cast<qint64>(::GetTickCount64());
}

// 255 through `hold` ms of `age`, then down to 0 over kHintFadeMs.
int fadedAlpha(qint64 age, qint64 hold)
{
    if (age < hold)
        return 255;
    if (age >= hold + kHintFadeMs)
        return 0;
    return static_cast<int>(255 * (hold + kHintFadeMs - age) / kHintFadeMs);
}

void registerClass()
{
    static const bool registered = [] {
        WNDCLASSEXW wc {sizeof wc};
        wc.style = CS_DBLCLKS; // a double click: back to the size it was pinned at
        wc.lpfnWndProc = [](HWND h, UINT m, WPARAM w, LPARAM l) { return ::DefWindowProcW(h, m, w, l); };
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.hCursor = ::LoadCursorW(nullptr, IDC_SIZEALL); // it moves where it is dragged
        wc.lpszClassName = kClassName;
        return ::RegisterClassExW(&wc) != 0;
    }();
    Q_UNUSED(registered);
}

// A frame `thickness` pixels wide just inside `outer`.
void ring(QPainter& painter, const QRect& outer, int thickness, const QColor& color)
{
    const int t = std::min({thickness, outer.width(), outer.height()});
    painter.fillRect(QRect(outer.left(), outer.top(), outer.width(), t), color);
    painter.fillRect(QRect(outer.left(), outer.bottom() - t + 1, outer.width(), t), color);
    painter.fillRect(QRect(outer.left(), outer.top() + t, t, outer.height() - 2 * t), color);
    painter.fillRect(QRect(outer.right() - t + 1, outer.top() + t, t, outer.height() - 2 * t), color);
}

// The picture's rows into the canvas at `at`, opaque: grabbed pixels may
// carry alpha 0 (BitBlt), which a layered window would show as nothing.
void copyOpaque(const QImage& picture, QImage& canvas, QPoint at)
{
    const int w = std::min(picture.width(), canvas.width() - at.x());
    for (int y = 0; y < picture.height() && at.y() + y < canvas.height(); ++y) {
        const auto* in = reinterpret_cast<const QRgb*>(picture.constScanLine(y));
        auto* out = reinterpret_cast<QRgb*>(canvas.scanLine(at.y() + y)) + at.x();
        for (int x = 0; x < w; ++x)
            out[x] = in[x] | 0xFF000000u;
    }
}

// Premultiplied `src` composited over premultiplied `dst` (for rounded frames
// whose border and shadow sit behind the picture's corner arc), with clear
// pixels floored to `least` alpha so Windows still routes mouse input here.
inline QRgb overWithFloor(QRgb src, QRgb dst, int least, QRgb floor)
{
    const int sa = qAlpha(src);
    QRgb out;
    if (sa == 255) {
        out = src;
    } else if (sa == 0) {
        out = dst;
    } else if (dst == 0) {
        out = src;
    } else {
        const int inv = 255 - sa;
        const int r = qRed(src) + (qRed(dst) * inv + 127) / 255;
        const int g = qGreen(src) + (qGreen(dst) * inv + 127) / 255;
        const int b = qBlue(src) + (qBlue(dst) * inv + 127) / 255;
        const int a = sa + (qAlpha(dst) * inv + 127) / 255;
        out = qRgba(std::min(255, r), std::min(255, g), std::min(255, b), std::min(255, a));
    }
    return qAlpha(out) >= least ? out : (out & 0x00FFFFFFu) | floor;
}

// A see-through picture's rows (premultiplied) into the canvas at `at`. Its
// clear places get the faintest alpha there is, not none: Windows gives the
// mouse to what is under a layered window wherever its alpha is 0, and the
// whole rectangle is the pin (dragged, zoomed about the cursor, its corners
// pulled, its close button in a corner). `least`: that alpha, more for a pin
// shown faint (present() scales every alpha by the pin's opacity).
void copySeeThrough(const QImage& picture, QImage& canvas, QPoint at, int least)
{
    const QRgb floor = static_cast<QRgb>(least) << 24;
    const int w = std::min(picture.width(), canvas.width() - at.x());
    for (int y = 0; y < picture.height() && at.y() + y < canvas.height(); ++y) {
        const auto* in = reinterpret_cast<const QRgb*>(picture.constScanLine(y));
        auto* out = reinterpret_cast<QRgb*>(canvas.scanLine(at.y() + y)) + at.x();
        for (int x = 0; x < w; ++x)
            out[x] = overWithFloor(in[x], out[x], least, floor);
    }
}

void copyPicture(const QImage& picture, QImage& canvas, QPoint at, int least)
{
    if (picture.hasAlphaChannel())
        copySeeThrough(picture, canvas, at, least);
    else
        copyOpaque(picture, canvas, at);
}

// Copies a sub-rectangle `src` of `picture` directly into `canvas` at `at`
// (used for 1:1 scrollable viewports with zero intermediate allocation).
void copyPictureRect(const QImage& picture, const QRect& src, QImage& canvas, QPoint at, int least)
{
    const QRect clipped = src & picture.rect();
    if (clipped.isEmpty())
        return;
    const int w = std::min(clipped.width(), canvas.width() - at.x());
    const int h = std::min(clipped.height(), canvas.height() - at.y());
    if (w <= 0 || h <= 0)
        return;
    if (picture.hasAlphaChannel()) {
        const QRgb floor = static_cast<QRgb>(least) << 24;
        for (int y = 0; y < h; ++y) {
            const auto* in = reinterpret_cast<const QRgb*>(picture.constScanLine(clipped.top() + y)) + clipped.left();
            auto* out = reinterpret_cast<QRgb*>(canvas.scanLine(at.y() + y)) + at.x();
            for (int x = 0; x < w; ++x)
                out[x] = overWithFloor(in[x], out[x], least, floor);
        }
    } else {
        for (int y = 0; y < h; ++y) {
            const auto* in = reinterpret_cast<const QRgb*>(picture.constScanLine(clipped.top() + y)) + clipped.left();
            auto* out = reinterpret_cast<QRgb*>(canvas.scanLine(at.y() + y)) + at.x();
            for (int x = 0; x < w; ++x)
                out[x] = in[x] | 0xFF000000u;
        }
    }
}

// The key types "?" on the keyboard layout in use (Shift+/ on most, not on all).
bool typesQuestionMark(UINT virtualKey, LPARAM lParam)
{
    BYTE state[256] {};
    if (!::GetKeyboardState(state))
        return false;
    wchar_t typed[4] {};
    const UINT scan = (static_cast<UINT>(lParam) >> 16) & 0xFFu;
    // 4: the keyboard's state (a dead key waiting) is left as it was.
    const int count = ::ToUnicodeEx(virtualKey, scan, state, typed, 4, 4, ::GetKeyboardLayout(0));
    return count == 1 && typed[0] == L'?';
}

} // namespace

// The pin keeps only the strokes in image pixels, never a bitmap per undo.
// Each selection is a single editor command, even across several lines.
struct PinWindow::Marks {
    annot::Document doc;
    annot::CommandStack history;
    // Repainting every spline on each mouse move quickly dominates a frame.
    // Only the narrow strips under text are cached, never a full pin.
    mutable QCache<quint32, QImage> strokes {2 * 1024 * 1024};

    void paint(QImage& image, QRect clip, QPoint origin, double zoom) const
    {
        if (doc.items.isEmpty())
            return;
        QPainter p(&image);
        p.setClipRect(clip);
        p.translate(origin);
        p.scale(zoom, zoom);
        p.setRenderHint(QPainter::SmoothPixmapTransform, zoom != 1.0);
        const QRectF visible = p.clipBoundingRect();
        for (const auto& item : doc.items) {
            QColor color(item.style.color);
            if (item.kind == annot::Kind::Marker) {
                color.setAlphaF(item.style.markerOpacity / 100.0);
                p.fillRect(annot::itemBox(item), color);
                continue;
            }
            // Every crest is at most four pixels from the baseline.
            const QRect area = QRectF(item.points.front(), item.points.back()).normalized()
                .adjusted(-4, -12, 4, 12).toAlignedRect();
            if (!visible.intersects(area))
                continue;
            if (const auto* cached = strokes.object(item.id)) {
                p.drawImage(area.topLeft(), *cached);
                continue;
            }
            QImage strip(area.size(), QImage::Format_ARGB32_Premultiplied);
            strip.fill(Qt::transparent);
            {
                QPainter stroke(&strip);
                stroke.setRenderHint(QPainter::Antialiasing);
                stroke.strokePath(annot::linePath(annot::translated(item, -area.topLeft())),
                    QPen(color, item.style.width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            }
            p.drawImage(area.topLeft(), strip);
            strokes.insert(item.id, new QImage(strip), strip.sizeInBytes());
        }
    }
};

PinWindow::PinWindow(const QImage& image, QPoint origin, Host host, std::optional<QPoint> fitAbout, bool framed,
    std::optional<Kept> kept)
    : m_host(std::move(host))
    , m_image(pinPixels(image))
    , m_imageSize(image.size())
    , m_cornerRadius(roundedCornerRadius(m_image))
    , m_origin(origin)
    // A see-through picture starts as the picture alone: an edge and a shadow
    // round its rectangle would box in what has no box. A rounded-corner
    // picture IS a box (with rounded corners), so it honours `framed` with a
    // matching rounded border and shadow. Its menu's 边框和阴影 still gives
    // them to any pin; one that comes back is as it was left.
    , m_framed(framed && (kept || !m_image.hasAlphaChannel() || m_cornerRadius > 0))
    , m_bareForSeeThrough(framed && !m_framed)
{
    registerClass();
    // Per-monitor v2 whatever the thread's default: the picture must stay
    // in physical pixels, and WM_DPICHANGED must come.
    const DPI_AWARENESS_CONTEXT previous = ::SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (kept) {
        const QRect work = workAreaAt(m_origin);
        m_wholeFitZoom = fitZoom(m_imageSize, work.size());
        m_fitZoom = std::clamp(kept->fitZoom, 0.01, 1.0);
        m_fittedCap = m_fitZoom < 1.0 || isLongPicture(m_imageSize, work.size());
        updateViewportBase(m_origin);
        m_zoom = std::clamp(kept->zoom, minZoom(), maxAllowedZoom());
        m_opacity = std::clamp(kept->opacity, 0.1, 1.0);
        m_topmost = kept->topmost;
        m_scroll = kept->scroll;
        clampScroll();
        m_shown = false;
    } else if (fitAbout) {
        fitToWorkArea(*fitAbout);
    } else {
        m_fittedCap = false;
        m_wholeFitZoom = fitZoom(m_imageSize, workAreaAt(m_origin).size());
        updateViewportBase(m_origin);
    }
    m_hwnd = ::CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | (m_topmost ? WS_EX_TOPMOST : 0), kClassName, L"Win顺 贴图", WS_POPUP,
        m_origin.x(), m_origin.y(), 1, 1, nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    if (previous)
        ::SetThreadDpiAwarenessContext(previous);
    if (!m_hwnd) {
        qWarning() << "Screen capture: no pin window, error" << ::GetLastError();
        return;
    }
    ::SetWindowLongPtrW(m_hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    ::SetWindowLongPtrW(m_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&PinWindow::proc));
    // No input method: a pin takes no text, and with the thread's default
    // context a letter typed at it opened the IME's candidate window. Qt
    // does the same for its windows whose focus takes no text
    // (QWindowsInputContext::setWindowsImeEnabled); the overlay's text
    // box keeps its own.
    ::ImmAssociateContextEx(m_hwnd, nullptr, 0);
    m_translateBar.setCallbacks(
        [this](TranslateBarAction action, QPoint anchor) { handleTranslateBarAction(action, anchor); },
        [this](bool hovered) {
            if (!m_hwnd)
                return;
            if (hovered) {
                m_translateBarGrace = false;
                ::KillTimer(m_hwnd, kTranslateBarHideTimer);
                hideTranslateTip();
                syncTranslateChrome();
            } else if (!m_tracking && m_translateBarState.mode == TranslateBarState::Mode::Ready) {
                m_translateBarGrace = true;
                ::SetTimer(m_hwnd, kTranslateBarHideTimer, kTranslateBarGraceMs, nullptr);
            }
        });
    m_dpi = std::max<UINT>(96, ::GetDpiForWindow(m_hwnd));
    updateFrame();
    render();
    if (kept)
        return; // shown by its owner, without the focus: nobody asked for it just now
    ::ShowWindow(m_hwnd, SW_SHOW);
    ::SetForegroundWindow(m_hwnd); // Esc closes it at once; Win顺 is in front (the overlay was)
    if (fitAbout && canScroll()) {
        m_scrollHintShown = true;
        showHint(QCoreApplication::translate("ws::capture::PinWindow", "中键或 Shift+拖动 平移 · Alt+滚轮 滚动"), 2400);
        syncPills();
    }
}

PinWindow::~PinWindow()
{
    *m_alive = false;
    m_hintPill.destroy();
    m_textPill.destroy();
    m_translateBar.destroy();
    m_translateTip.destroy();
    cancelPendingScan();
    if (m_encode)
        m_encode->cancelled = true;
    if (m_hwnd) {
        ::SetWindowLongPtrW(m_hwnd, GWLP_USERDATA, 0);
        ::DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    releasePixels();
}

QSize PinWindow::fullSize() const
{
    return m_image.isNull() ? m_imageSize : m_image.size();
}

QImage PinWindow::rawPicture() const
{
    if (!m_image.isNull())
        return m_image;
    QImage decoded;
    return !m_png.isEmpty() && decoded.loadFromData(m_png, "PNG") ? pinPixels(decoded) : QImage();
}

QImage PinWindow::markedPicture(QImage picture, bool translated) const
{
    if (const auto& marks = m_marks[translated]; marks && !picture.isNull())
        marks->paint(picture, picture.rect(), {}, 1.0);
    return picture;
}

QImage PinWindow::image() const
{
    return m_translationShown ? translatedImage() : originalImage();
}

QImage PinWindow::originalImage() const
{
    return markedPicture(m_translationShown && !m_other.isNull() ? m_other : rawPicture(), false);
}

QImage PinWindow::translatedImage() const
{
    return markedPicture(rawTranslation(), true);
}

QImage PinWindow::rawTranslation() const
{
    if (!m_translateLayout.isEmpty()) {
        if (m_bakedTranslation.isNull()) {
            const QImage orig = rawPicture();
            if (!orig.isNull())
                m_bakedTranslation = renderTranslatedLayout(
                    orig.format() == QImage::Format_RGB32 ? orig : pinOnPage(orig), m_translateLayout);
        }
        return m_bakedTranslation;
    }
    if (m_other.isNull())
        return {};
    return m_translationShown ? rawPicture() : m_other;
}

QByteArray PinWindow::packed() const
{
    // The collapsed PNG is the unmarked base. The history must take image()
    // instead when that would lose a mark or the visible translation.
    return m_translationShown || (m_marks[0] && !m_marks[0]->doc.items.isEmpty()) ? QByteArray() : m_png;
}

QString PinWindow::copiedText() const
{
    const auto& marks = m_marks[m_translationShown];
    return marks && !marks->doc.items.isEmpty() ? QString() : m_copiedText;
}

QByteArray PinWindow::project() const
{
    // History already saves a plain pin with its marks baked into the PNG.
    // Preserve an existing layered project alongside that picture.
    const auto& marks = m_marks[m_translationShown];
    if (m_project.isEmpty() || !marks || marks->doc.items.isEmpty())
        return m_project;
    const auto project = editingProject();
    return project.basePng.isEmpty() ? QByteArray() : annot::writeProject(project.doc, project.base, project.basePng);
}

annot::Project PinWindow::editingProject() const
{
    // Pass the base and the vector items straight to the editor. Encoding
    // and immediately decoding a long screenshot would stall the UI.
    annot::Project project;
    if (!m_project.isEmpty()) {
        if (auto saved = annot::readProject(m_project, nullptr))
            project = std::move(*saved);
    }
    const auto& marks = m_marks[m_translationShown];
    if (project.base.isNull()) {
        project.base = pinOnPage(m_translationShown ? rawTranslation() : rawPicture());
        if (marks)
            project.doc = marks->doc;
        else {
            project.doc.canvas = project.base.size();
            project.doc.crop = project.base.rect();
            project.doc.dpr = 0; // the editor's display
        }
    } else if (marks && !marks->doc.items.isEmpty()) {
        auto items = marks->doc.items;
        for (auto& item : items) {
            item = annot::translated(item, project.doc.crop.topLeft());
            item.id = item.seq = 0;
        }
        annot::AddItems(std::move(items)).apply(project.doc);
    }
    return project;
}

QImage PinWindow::readableImage() const
{
    return pinOnPage(image());
}

int PinWindow::leastAlpha() const
{
    return std::clamp(static_cast<int>(std::ceil(1.0 / m_opacity)), 1, 255);
}

const QImage& PinWindow::shownImage() const
{
    return m_form == PinForm::Full ? m_image : m_thumb;
}

QRect PinWindow::pictureRect() const
{
    if (m_form != PinForm::Full)
        return QRect(m_origin, m_thumb.size());
    return QRect(m_origin, pinViewportSize(contentSize(), viewportLimit()));
}

QPoint PinWindow::maxScroll() const
{
    if (m_form != PinForm::Full)
        return {};
    return pinMaxScroll(contentSize(), pictureRect().size());
}

void PinWindow::scrollBy(QPoint delta)
{
    if (m_form != PinForm::Full || delta.isNull())
        return;
    scrollTo(m_scroll + delta);
}

void PinWindow::scrollTo(QPoint offset)
{
    if (m_form != PinForm::Full)
        return;
    const QPoint next = clampPinScroll(offset, contentSize(), pictureRect().size());
    if (next == m_scroll)
        return;
    m_scroll = next;
    if (!m_hintStays && m_hintAlpha > 0)
        clearHint();
    render();
}

void PinWindow::clampScroll()
{
    m_scroll = clampPinScroll(m_scroll, contentSize(), pictureRect().size());
}

QRect PinWindow::windowRect() const
{
    return pinWindowRect(pictureRect(), m_frame);
}

void PinWindow::updateFrame()
{
    // A tile or a tab is a small thing to click: always told apart from what is under it.
    m_frame = pinFrame(dpr(), m_framed || m_form != PinForm::Full);
}

void PinWindow::setFramed(bool on)
{
    m_bareForSeeThrough = false; // asked for: it stays as asked
    if (m_framed == on)
        return;
    m_framed = on;
    updateFrame();
    render(); // the window grows or shrinks round the picture, which stays
}

QRect PinWindow::workArea() const
{
    const QRect p = pictureRect();
    const RECT r {p.left(), p.top(), p.right() + 1, p.bottom() + 1};
    MONITORINFO info {sizeof info};
    if (::GetMonitorInfoW(::MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &info))
        return QRect(info.rcWork.left, info.rcWork.top, info.rcWork.right - info.rcWork.left, info.rcWork.bottom - info.rcWork.top);
    return QRect(0, 0, 1920, 1080);
}

QRect PinWindow::workAreaAt(QPoint point) const
{
    const POINT at {point.x(), point.y()};
    MONITORINFO info {sizeof info};
    if (::GetMonitorInfoW(::MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &info))
        return QRect(info.rcWork.left, info.rcWork.top, info.rcWork.right - info.rcWork.left, info.rcWork.bottom - info.rcWork.top);
    return QRect(0, 0, 1920, 1080);
}

QRect PinWindow::monitorAreaAt(QPoint point) const
{
    const POINT at {point.x(), point.y()};
    MONITORINFO info {sizeof info};
    if (::GetMonitorInfoW(::MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &info))
        return QRect(info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right - info.rcMonitor.left,
            info.rcMonitor.bottom - info.rcMonitor.top);
    return QRect(0, 0, 1920, 1080);
}

QSize PinWindow::viewportLimit() const
{
    constexpr int kMaxSide = 16384; // well under Win32 32767 px signed coord / GDI limits
    const QSize chosen = !m_customViewportCap.isEmpty() ? m_customViewportCap : m_baseViewportCap;
    if (chosen.isEmpty())
        return QSize(kMaxSide, kMaxSide);
    return QSize(std::clamp(chosen.width(), 1, kMaxSide), std::clamp(chosen.height(), 1, kMaxSide));
}

void PinWindow::updateViewportBase(QPoint anchor)
{
    const QSize base = m_fittedCap ? pinRoomSize(workAreaAt(anchor).size()) : monitorAreaAt(anchor).size();
    m_baseViewportCap = QSize(std::max(1, base.width()), std::max(1, base.height()));
}

QRect PinWindow::pillBounds() const
{
    const QRect p = pictureRect();
    const RECT r {p.left(), p.top(), p.right() + 1, p.bottom() + 1};
    MONITORINFO info {sizeof info};
    if (::GetMonitorInfoW(::MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &info)) {
        const QRect work(info.rcWork.left, info.rcWork.top, info.rcWork.right - info.rcWork.left,
            info.rcWork.bottom - info.rcWork.top);
        if (work.intersects(p))
            return work;
        return QRect(info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right - info.rcMonitor.left,
            info.rcMonitor.bottom - info.rcMonitor.top);
    }
    return QRect(0, 0, 1920, 1080);
}

void PinWindow::fitToWorkArea(QPoint anchor)
{
    // The anchor's monitor, not the one nearest the whole picture's top
    // left: a long picture's middle at the cursor starts thousands of pixels
    // above it, nearer a monitor stacked on top.
    const QRect work = workAreaAt(anchor);
    m_fittedCap = true;
    m_customViewportCap = {};
    updateViewportBase(anchor);
    m_wholeFitZoom = fitZoom(m_imageSize, work.size());
    m_fitZoom = pinInitialZoom(m_imageSize, work.size());
    m_zoom = m_fitZoom;
    m_scroll = {};
    if (isLongPicture(m_imageSize, work.size())) {
        const QSize view = pinViewportSize(zoomedSize(m_imageSize, m_zoom), viewportLimit());
        // Long capture pins pass origin == anchor (top-left of scrolled region);
        // file/clipboard pins pass origin centered on anchor. Start at the top.
        QPoint at = m_origin == anchor ? anchor : QPoint(anchor.x() - view.width() / 2, anchor.y() - view.height() / 2);
        at.setX(std::clamp(at.x(), work.left(), (std::max)(work.left(), work.right() + 1 - view.width())));
        at.setY(std::clamp(at.y(), work.top(), (std::max)(work.top(), work.bottom() + 1 - view.height())));
        m_origin = at;
    } else {
        m_origin = fitOrigin(m_origin, m_imageSize, m_zoom, anchor, work);
    }
}

double PinWindow::minZoom() const
{
    // Shrinking stays possible down to the smallest step; a picture fitted
    // under it (or a long picture whose overview sits under it) can reach its whole fit.
    return (std::min)({m_wholeFitZoom, m_fitZoom, zoomSteps().front()});
}

double PinWindow::maxAllowedZoom() const
{
    // When viewport-capped, the DIB never exceeds viewportLimit() (~one monitor),
    // so long pictures can zoom cleanly up to 800% without allocating a giant DIB.
    const QSize cap = viewportLimit();
    const qint64 capArea = static_cast<qint64>(cap.width()) * cap.height();
    if (capArea > 0 && capArea <= kZoomBudget)
        return 8.0;
    return maxZoom(fullSize(), kZoomBudget);
}

std::optional<QRect> PinWindow::edgeTab() const
{
    if (m_form != PinForm::Edge)
        return std::nullopt;
    return pictureRect();
}

void PinWindow::placeTab(QPoint topLeft)
{
    if (m_form != PinForm::Edge || !m_hwnd)
        return;
    const QRect tab = pictureRect();
    const std::vector<QRect> taken = m_host.takenTabs ? m_host.takenTabs(this) : std::vector<QRect> {};
    moveTo(edgeTabRect(topLeft.x() + tab.width() / 2, tab.size(), workAreaAt(topLeft), taken).topLeft());
}

QPoint PinWindow::openOrigin() const
{
    switch (m_form) {
    case PinForm::Tile: return expandedOrigin(m_savedOrigin, m_tileAtCollapse, m_origin);
    case PinForm::Edge: return m_savedOrigin;
    case PinForm::Full: break;
    }
    return m_origin;
}

void PinWindow::settleEdgeTab()
{
    // Let go of over another pin's tab: beside it, as a tab newly put there.
    if (m_form != PinForm::Edge || !m_moved || !m_host.takenTabs)
        return;
    const QRect tab = pictureRect();
    // (Its middle as edgeTabRect halves the width: QRect::center() is a pixel left of it, and the tab would creep.)
    moveTo(edgeTabRect(tab.left() + tab.width() / 2, tab.size(), workArea(), m_host.takenTabs(this)).topLeft());
}

void PinWindow::releasePixels()
{
    if (m_dc) {
        ::SelectObject(m_dc, m_oldBitmap);
        ::DeleteDC(m_dc);
        m_dc = nullptr;
    }
    if (m_bitmap) {
        ::DeleteObject(m_bitmap);
        m_bitmap = nullptr;
    }
    m_bits = nullptr;
    m_dibSize = {};
    m_image = {};
    m_other = {};
    m_otherCornerRadius = 0;
    m_bakedTranslation = {};
    m_scaled = {};
    m_thumb = {};
    m_png = {};
}

void PinWindow::render()
{
    const QImage& source = shownImage();
    if (!m_hwnd || source.isNull())
        return;
    const QRect window = windowRect();
    if (m_dibSize != window.size()) {
        if (m_dc) {
            ::SelectObject(m_dc, m_oldBitmap);
            ::DeleteObject(m_bitmap);
        } else {
            m_dc = ::CreateCompatibleDC(nullptr);
        }
        BITMAPINFO info {};
        info.bmiHeader.biSize = sizeof info.bmiHeader;
        info.bmiHeader.biWidth = window.width();
        info.bmiHeader.biHeight = -window.height(); // top-down, as QImage
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        m_bitmap = ::CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!m_bitmap) {
            qWarning() << "Screen capture: no pin bitmap of" << window.size();
            m_bits = nullptr;
            m_dibSize = {};
            return;
        }
        m_oldBitmap = ::SelectObject(m_dc, m_bitmap);
        m_bits = static_cast<uchar*>(bits);
        m_dibSize = window.size();
    }
    // The DIB as a QImage (BGRA in memory = ARGB32 on little endian), no copy.
    QImage canvas(m_bits, m_dibSize.width(), m_dibSize.height(), m_dibSize.width() * 4, QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Qt::transparent);
    const int m = m_frame.margin();
    const QRect picture(m, m, window.width() - 2 * m, window.height() - 2 * m);
    const QSize content = m_form == PinForm::Full ? contentSize() : m_thumb.size();
    const PinFrame::Corners corners = displayedCorners(picture.size(), content);
    m_frame.paintShadow(canvas, corners);
    if (corners.any())
        m_frame.paintBorder(canvas, corners, borderColor());
    const bool scrollable = m_form == PinForm::Full && (content.width() > picture.width() || content.height() > picture.height());
    const bool drawVector = m_form == PinForm::Full && m_translationShown && !m_translateLayout.isEmpty();
    const QImage& renderSource = (drawVector && !m_other.isNull()) ? m_other : m_image;
    if (m_form != PinForm::Full) {
        m_scaled = {};
        copyOpaque(m_thumb, canvas, picture.topLeft());
    } else if (scrollable) {
        // Render only the visible slice: keeps DIB memory & draw time small even
        // on 40,000 px long screenshots at high zoom.
        m_scaled = {};
        if (std::abs(m_zoom - 1.0) < 1e-9) {
            copyPictureRect(renderSource, QRect(m_scroll, picture.size()), canvas, picture.topLeft(), leastAlpha());
        } else {
            const int imgW = renderSource.width();
            const int imgH = renderSource.height();
            const double sx0 = m_scroll.x() / m_zoom;
            const double sy0 = m_scroll.y() / m_zoom;
            const double sx1 = (m_scroll.x() + picture.width()) / m_zoom;
            const double sy1 = (m_scroll.y() + picture.height()) / m_zoom;
            const int ix0 = std::clamp(static_cast<int>(std::floor(sx0)) - 1, 0, std::max(0, imgW - 1));
            const int iy0 = std::clamp(static_cast<int>(std::floor(sy0)) - 1, 0, std::max(0, imgH - 1));
            const int ix1 = std::clamp(static_cast<int>(std::ceil(sx1)) + 1, ix0 + 1, imgW);
            const int iy1 = std::clamp(static_cast<int>(std::ceil(sy1)) + 1, iy0 + 1, imgH);
            QImage slice(picture.size(), renderSource.format());
            slice.fill(Qt::transparent);
            {
                QPainter p(&slice);
                const bool whole = m_zoom > 1.0 && std::abs(m_zoom - std::round(m_zoom)) < 1e-9;
                p.setRenderHint(QPainter::SmoothPixmapTransform, !whole);
                p.setCompositionMode(QPainter::CompositionMode_Source);
                const QRectF srcRect(ix0, iy0, ix1 - ix0, iy1 - iy0);
                const QRectF dstRect((ix0 - sx0) * m_zoom, (iy0 - sy0) * m_zoom, (ix1 - ix0) * m_zoom, (iy1 - iy0) * m_zoom);
                p.drawImage(dstRect, renderSource, srcRect);
            }
            copyPicture(slice, canvas, picture.topLeft(), leastAlpha());
        }
    } else if (std::abs(m_zoom - 1.0) < 1e-9) {
        m_scaled = {};
        copyPicture(renderSource, canvas, picture.topLeft(), leastAlpha()); // its pixels as they are
    } else {
        if (m_scaled.size() != picture.size()) {
            // Whole multiples as squares of pixels; other zooms smoothed
            // (QImage::scaled filters properly when shrinking).
            const bool whole = m_zoom > 1 && std::abs(m_zoom - std::round(m_zoom)) < 1e-9;
            m_scaled = renderSource.scaled(picture.size(), Qt::IgnoreAspectRatio, whole ? Qt::FastTransformation : Qt::SmoothTransformation)
                           .convertToFormat(renderSource.format());
        }
        copyPicture(m_scaled, canvas, picture.topLeft(), leastAlpha());
    }
    if (drawVector) {
        QPainter vp(&canvas);
        const QColor accent = m_host.accent ? m_host.accent() : QColor(0x0F, 0x6C, 0xBD);
        paintTranslatedLayout(vp, renderSource, m_translateLayout, m_zoom,
            QPointF(picture.left() - m_scroll.x(), picture.top() - m_scroll.y()), QRectF(picture),
            m_hoveredTranslateBlock, accent, m_shimmerPhase);
    }
    if (m_form == PinForm::Full && m_marks[m_translationShown])
        m_marks[m_translationShown]->paint(canvas, picture, picture.topLeft() - m_scroll, m_zoom);
    if (m_form == PinForm::Full
        && (!m_picked.isEmpty() || (m_picking && !m_pickDirect && !m_pickBand.isEmpty())))
        drawTextLayer(canvas, picture);
    if (scrollable && (!m_clickThrough || m_reachable))
        drawScrollbars(canvas, window);
    if (const QRect button = closeButton(); !button.isEmpty())
        drawCloseButton(canvas, button.translated(-window.topLeft()));
    if (const QRect button = menuButton(); !button.isEmpty())
        drawMenuButton(canvas, button.translated(-window.topLeft()));
    if (corners.any())
        present();
    else
        paintBorder();
    syncPills();
}

void PinWindow::drawScrollbars(QImage& canvas, const QRect& window)
{
    const std::vector<PinScrollbar> bars = pinScrollbars(pictureRect(), contentSize(), m_scroll, dpr());
    if (bars.empty())
        return;
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const double stroke = std::max(1.0, dpr());
    const int grow = std::max(1, static_cast<int>(std::lround(2 * dpr())));
    for (const PinScrollbar& bar : bars) {
        const int id = bar.horizontal ? 2 : 1;
        const bool active = m_scrollDrag == id || m_scrollHot == id;
        QRect thumb = bar.thumb.translated(-window.topLeft());
        if (active) {
            if (bar.horizontal)
                thumb.adjust(0, -grow, 0, 0);
            else
                thumb.adjust(-grow, 0, 0, 0);
        }
        const qreal radius = std::min(thumb.width(), thumb.height()) * 0.5;
        painter.setBrush(QColor(20, 20, 20, active ? 210 : 155));
        painter.setPen(QPen(QColor(255, 255, 255, active ? 225 : 170), stroke));
        painter.drawRoundedRect(QRectF(thumb).adjusted(stroke * 0.5, stroke * 0.5, -stroke * 0.5, -stroke * 0.5),
            radius, radius);
    }
}

int PinWindow::hitScrollbar(QPoint cursor) const
{
    if (m_form != PinForm::Full || m_textMode || (m_clickThrough && !m_reachable))
        return 0;
    const std::vector<PinScrollbar> bars = pinScrollbars(pictureRect(), contentSize(), m_scroll, dpr());
    for (const PinScrollbar& bar : bars) {
        if (bar.hit.contains(cursor))
            return bar.horizontal ? 2 : 1;
    }
    return 0;
}

void PinWindow::updateScrollHover(QPoint cursor)
{
    const int hot = m_scrollDrag != 0 ? m_scrollDrag
        : (m_dragging || m_panning || m_middleDown || m_picking || m_closePressed || m_menuPressed
              || closeButton().contains(cursor) || menuButton().contains(cursor))
        ? 0
        : hitScrollbar(cursor);
    if (hot != m_scrollHot) {
        m_scrollHot = hot;
        render();
    }
}

void PinWindow::dragScrollbar(QPoint cursor)
{
    if (m_scrollDrag == 0 || m_form != PinForm::Full)
        return;
    const std::vector<PinScrollbar> bars = pinScrollbars(pictureRect(), contentSize(), m_scroll, dpr());
    const bool horiz = m_scrollDrag == 2;
    for (const PinScrollbar& bar : bars) {
        if (bar.horizontal != horiz)
            continue;
        const QPoint most = maxScroll();
        if (horiz)
            scrollTo(QPoint(pinScrollForThumb(bar, cursor.x(), most.x(), m_scrollGrab), m_scroll.y()));
        else
            scrollTo(QPoint(m_scroll.x(), pinScrollForThumb(bar, cursor.y(), most.y(), m_scrollGrab)));
        return;
    }
}

QRect PinWindow::closeButton() const
{
    if (m_form != PinForm::Full || m_textMode || m_picking || m_closeCorner == Corner::None
        || (m_clickThrough && !m_reachable))
        return {};
    return closeButtonRect(pictureRect(), m_closeCorner, dpr());
}

void PinWindow::drawCloseButton(QImage& canvas, const QRect& button)
{
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    // A dark disc that reads over any picture; red under the cursor, as a window's close button.
    painter.setBrush(m_closeHot ? (m_closePressed ? QColor(0xA3, 0x23, 0x17) : QColor(0xC4, 0x2B, 0x1C))
                                : QColor(0, 0, 0, 150));
    painter.drawEllipse(QRectF(button));
    // Phosphor's X (Regular): from 56 to 200 of its 256 grid, round ends,
    // drawn in a 14 px box at a 1.5 px line.
    const QPointF c = QRectF(button).center();
    const double half = 14 * dpr() * (72.0 / 256.0);
    QPen pen(Qt::white, 1.5 * dpr(), Qt::SolidLine, Qt::RoundCap);
    painter.setPen(pen);
    painter.drawLine(QPointF(c.x() - half, c.y() - half), QPointF(c.x() + half, c.y() + half));
    painter.drawLine(QPointF(c.x() + half, c.y() - half), QPointF(c.x() - half, c.y() + half));
}

QRect PinWindow::menuButton() const
{
    if (!m_host.menu || closeButton().isEmpty())
        return {};
    return menuButtonRect(pictureRect(), m_closeCorner, dpr());
}

void PinWindow::drawMenuButton(QImage& canvas, const QRect& button)
{
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    // The close button's dark disc; darker under the cursor, not a colour: it ends nothing.
    painter.setBrush(QColor(0, 0, 0, m_menuHot ? (m_menuPressed ? 240 : 215) : 150));
    painter.drawEllipse(QRectF(button));
    // Phosphor's dots-three: three dots on the middle line, 68 of its 256
    // grid apart, in a 16 px box; as heavy as the X's 1.5 px line.
    const QPointF c = QRectF(button).center();
    const double apart = 16 * dpr() * (68.0 / 256.0);
    const double r = 1.0 * dpr();
    painter.setBrush(Qt::white);
    for (const int i : {-1, 0, 1})
        painter.drawEllipse(QPointF(c.x() + i * apart, c.y()), r, r);
}

void PinWindow::updateCloseHover(QPoint cursor)
{
    if (!m_hwnd)
        return;
    Corner corner = m_closeCorner;
    if (!m_tracking) { // the cursor has just come onto the picture
        TRACKMOUSEEVENT track {sizeof track, TME_LEAVE, m_hwnd, 0};
        m_tracking = ::TrackMouseEvent(&track) != FALSE;
        corner = entryCorner(pictureRect(), cursor);
    }
    const bool changed = corner != m_closeCorner;
    m_closeCorner = corner;
    const QRect button = closeButton();
    const bool hot = !button.isEmpty() && button.contains(cursor) && (!m_dragging || m_closePressed) && !m_menuPressed;
    const QRect menu = menuButton();
    const bool menuHot = !menu.isEmpty() && menu.contains(cursor) && (!m_dragging || m_menuPressed) && !m_closePressed;
    if (changed || hot != m_closeHot || menuHot != m_menuHot) {
        m_closeHot = hot;
        m_menuHot = menuHot;
        render();
    }
}

void PinWindow::showHint(const QString& text, qint64 holdMs, bool stay)
{
    if (!m_hwnd)
        return;
    m_hint = text;
    m_hintStays = stay && !text.isEmpty();
    m_hintHoldMs = holdMs;
    m_hintSince = text.isEmpty() ? 0 : steadyNowMs();
    m_hintAlpha = text.isEmpty() ? 0 : 255;
    scheduleHintTimer();
}

void PinWindow::clearHint()
{
    m_hint.clear();
    m_hintStays = false;
    m_hintSince = 0;
    m_hintAlpha = 0;
    m_hintPill.hide();
    scheduleHintTimer();
}

void PinWindow::showPill(PillKind kind)
{
    if (!m_hwnd)
        return;
    m_pillKind = kind;
    if (kind == PillKind::None) {
        m_pillSince = 0;
        m_pillAlpha = 0;
        m_textPill.hide();
        scheduleHintTimer();
        return;
    }
    m_pillSince = steadyNowMs();
    m_pillAlpha = 255;
    scheduleHintTimer();
}

void PinWindow::clearPill()
{
    m_pillKind = PillKind::None;
    m_pillSince = 0;
    m_pillAlpha = 0;
    m_textPill.hide();
    scheduleHintTimer();
}

void PinWindow::dismissAutoReadyPill()
{
    if (m_pillKind != PillKind::AutoReady || m_pillAlpha <= 0)
        return;
    clearPill();
}

QString PinWindow::textPillText() const
{
    switch (m_pillKind) {
    case PillKind::None:
        return {};
    case PillKind::AutoReady:
        return QCoreApplication::translate("ws::capture::PinWindow", "已识别文字，可拖选");
    case PillKind::Reading:
        return QCoreApplication::translate("ws::capture::PinWindow", "识别文字中…");
    case PillKind::PickHint:
        return QCoreApplication::translate("ws::capture::PinWindow", "拖选复制 · 双击复制整行 · Esc 退出");
    case PillKind::SelectionHint:
        return m_keys.has(KeyAction::PinCopy)
            ? QCoreApplication::translate("ws::capture::PinWindow", "%1 复制文字").arg(m_keys.text(KeyAction::PinCopy))
            : QCoreApplication::translate("ws::capture::PinWindow", "右键复制选中文字");
    case PillKind::Copied:
        return m_textMode ? QCoreApplication::translate("ws::capture::PinWindow", "已复制文字 · Esc 退出")
                          : QCoreApplication::translate("ws::capture::PinWindow", "已复制选中文字");
    case PillKind::CopiedAll:
        return QCoreApplication::translate("ws::capture::PinWindow", "已复制全部文字");
    case PillKind::NoText:
        return QCoreApplication::translate("ws::capture::PinWindow", "图片里没有找到文字");
    }
    return {};
}

qint64 PinWindow::pillHoldMs() const
{
    switch (m_pillKind) {
    case PillKind::AutoReady:
    case PillKind::NoText:
        return kAutoReadyHoldMs;
    case PillKind::SelectionHint:
        return kSelectionHintHoldMs;
    case PillKind::Copied:
        return m_textMode ? kPillHoldMs : kCopiedHoldMs;
    case PillKind::CopiedAll:
        return kCopiedHoldMs;
    case PillKind::PickHint:
    case PillKind::Reading:
    case PillKind::None:
        return kPillHoldMs;
    }
    return kPillHoldMs;
}

void PinWindow::scheduleHintTimer()
{
    if (!m_hwnd)
        return;
    const qint64 now = steadyNowMs();
    std::optional<qint64> nextMs;
    const auto consider = [&](bool active, bool stays, qint64 since, qint64 hold) {
        if (!active || stays || since <= 0)
            return;
        const qint64 age = std::max<qint64>(0, now - since);
        const qint64 wait = age < hold ? std::max<qint64>(kFadeTickMs, hold - age) : static_cast<qint64>(kFadeTickMs);
        nextMs = nextMs ? std::min(*nextMs, wait) : wait;
    };
    consider(m_hintAlpha > 0 && !m_hint.isEmpty(), m_hintStays, m_hintSince, m_hintHoldMs);
    consider(m_pillAlpha > 0 && m_pillKind != PillKind::None, m_pillKind == PillKind::Reading, m_pillSince, pillHoldMs());
    if (nextMs)
        ::SetTimer(m_hwnd, kHintTimer, static_cast<UINT>(std::clamp<qint64>(*nextMs, kFadeTickMs, 60'000)), nullptr);
    else
        ::KillTimer(m_hwnd, kHintTimer);
}

void PinWindow::hintTick()
{
    const qint64 now = steadyNowMs();
    const int hint = m_hintStays ? 255 : (m_hintSince && !m_hint.isEmpty()) ? fadedAlpha(now - m_hintSince, m_hintHoldMs) : 0;
    // The pill stays while the words are still being read: it says so.
    const int pill = m_pillKind == PillKind::Reading
        ? 255
        : (m_pillSince && m_pillKind != PillKind::None) ? fadedAlpha(now - m_pillSince, pillHoldMs()) : 0;
    if (hint != m_hintAlpha) {
        m_hintAlpha = hint;
        if (m_hintAlpha <= 0) {
            m_hintSince = 0;
            m_hintPill.hide();
        } else if (m_hintPill.visible()) {
            m_hintPill.setAlpha(m_hintAlpha);
        }
    }
    if (pill != m_pillAlpha) {
        m_pillAlpha = pill;
        if (m_pillAlpha <= 0) {
            m_pillSince = 0;
            if (m_pillKind != PillKind::Reading)
                m_pillKind = PillKind::None;
            m_textPill.hide();
        } else if (m_textPill.visible()) {
            m_textPill.setAlpha(m_pillAlpha);
        }
    }
    scheduleHintTimer();
}

void PinWindow::syncPills()
{
    if (!m_hwnd || !visibleNow() || m_form != PinForm::Full) {
        m_hintPill.hide();
        m_textPill.hide();
        return;
    }
    const QRect picture = pictureRect();
    const QRect bounds = pillBounds();
    const double scale = dpr();
    const int gap = std::max(2, static_cast<int>(std::lround(6 * scale)));
    const int inset = std::max(4, static_cast<int>(std::lround(8 * scale)));
    const QRect close = closeButton().united(menuButton()); // what a pill inside the picture keeps clear of
    const PinPill::Look look {
        m_host.accent ? m_host.accent() : QColor(0x0F, 0x6C, 0xBD),
        std::max(0.0, m_host.pillRadius ? m_host.pillRadius() : 4.0),
    };

    QRect hintRect;
    if (m_hintAlpha > 0 && !m_hint.isEmpty() && (m_hintPill.visible() || !inMenuLoop())) {
        const QSize size = PinPill::pillSize(m_hint, scale);
        const PinPillPlace place = placePinPill(picture, m_frame.border, size, bounds, PinPillEdge::Top, gap, inset, {}, close);
        hintRect = place.rect;
        m_hintPill.show(m_hwnd, m_topmost, m_hint, place.rect, scale, look, m_hintAlpha);
    } else {
        m_hintPill.hide();
    }

    const QString textLabel = m_pillAlpha > 0 && m_pillKind != PillKind::None && !m_picking ? textPillText() : QString();
    if (!textLabel.isEmpty() && (m_textPill.visible() || !inMenuLoop())) {
        const QSize size = PinPill::pillSize(textLabel, scale);
        const QRect avoid = hintRect.united(m_translateBar.rect());
        const PinPillPlace place = placePinPill(picture, m_frame.border, size, bounds, PinPillEdge::Bottom, gap, inset, avoid, close);
        m_textPill.show(m_hwnd, m_topmost, textLabel, place.rect, scale, look, m_pillAlpha);
    } else {
        m_textPill.hide();
    }
    syncTranslateChrome();
}

TranslateChromeLook PinWindow::translateChromeLook() const
{
    return {
        m_host.dark && m_host.dark(),
        m_host.accent ? m_host.accent() : QColor(0x0F, 0x6C, 0xBD),
        m_host.edge ? m_host.edge() : QColor(),
        std::max(0.0, m_host.pillRadius ? m_host.pillRadius() : 4.0),
    };
}

bool PinWindow::wantsTranslateBar() const
{
    if (!m_hwnd || !visibleNow() || m_form != PinForm::Full || !m_translateActive)
        return false;
    if (m_clickThrough && !m_reachable)
        return false;
    if (m_translateBarState.mode != TranslateBarState::Mode::Ready)
        return true; // always visible while translating or reporting an error
    return m_tracking || m_translateBar.hovered() || m_translateBarGrace;
}

void PinWindow::syncTranslateChrome()
{
    if (!wantsTranslateBar() || (!m_translateBar.visible() && inMenuLoop())) {
        m_translateBar.hide();
        if (!m_tracking || !m_translationShown || m_translateLayout.isEmpty())
            hideTranslateTip();
        return;
    }
    const QRect picture = pictureRect();
    const QRect bounds = pillBounds();
    const double scale = dpr();
    const int gap = std::max(2, static_cast<int>(std::lround(6 * scale)));
    const int inset = std::max(4, static_cast<int>(std::lround(8 * scale)));
    const QRect close = closeButton().united(menuButton());
    const QSize size = PinTranslateBar::barSize(m_translateBarState, scale);
    const QRect avoid = m_hintPill.rect();
    const PinPillPlace place = placePinPill(picture, m_frame.border, size, bounds, PinPillEdge::Bottom, gap, inset, avoid, close);
    m_translateBar.show(m_hwnd, m_topmost, m_translateBarState, place.rect, scale, translateChromeLook(), 255);
}

void PinWindow::hideTranslateTip()
{
    if (m_hwnd)
        ::KillTimer(m_hwnd, kTranslateTipTimer);
    m_pendingTipBlock = -1;
    m_translateTip.hide();
}

void PinWindow::showTranslateTipFor(int blockIndex)
{
    if (!m_hwnd || !visibleNow() || m_form != PinForm::Full || !m_translationShown || m_dragging || m_picking
        || (m_clickThrough && !m_reachable) || blockIndex < 0 || blockIndex >= m_translateLayout.blocks.size()
        || inMenuLoop()) {
        hideTranslateTip();
        return;
    }
    const TranslatedBlock& b = m_translateLayout.blocks[blockIndex];
    if (b.pending || (b.original.isEmpty() && b.translated.isEmpty())) {
        hideTranslateTip();
        return;
    }
    const QRect picture = pictureRect();
    const QRect blockScreen(
        picture.left() + static_cast<int>(std::floor(b.cover.left() * m_zoom)) - m_scroll.x(),
        picture.top() + static_cast<int>(std::floor(b.cover.top() * m_zoom)) - m_scroll.y(),
        std::max(1, static_cast<int>(std::ceil(b.cover.width() * m_zoom))),
        std::max(1, static_cast<int>(std::ceil(b.cover.height() * m_zoom))));
    const QRect clamped = blockScreen.intersected(picture);
    if (clamped.isEmpty()) {
        hideTranslateTip();
        return;
    }
    m_translateTip.show(m_hwnd, m_topmost, b.original, b.translated, clamped, pillBounds(),
        m_translateBar.rect().united(m_hintPill.rect()), dpr(), translateChromeLook());
}

void PinWindow::updateTranslateHover(QPoint cursor)
{
    if (!m_hwnd || m_form != PinForm::Full || !m_translationShown || m_translateLayout.isEmpty()
        || m_dragging || m_panning || m_middleDown || m_picking || m_closePressed || m_menuPressed || m_scrollDrag != 0
        || closeButton().contains(cursor) || menuButton().contains(cursor) || hitScrollbar(cursor) != 0) {
        if (m_hoveredTranslateBlock != -1) {
            m_hoveredTranslateBlock = -1;
            render();
        }
        hideTranslateTip();
        return;
    }
    const int idx = pictureRect().contains(cursor) ? m_translateLayout.blockAt(toImageF(cursor)) : -1;
    const int valid = (idx >= 0 && !m_translateLayout.blocks[idx].pending) ? idx : -1;
    if (valid == m_hoveredTranslateBlock)
        return;
    m_hoveredTranslateBlock = valid;
    render();
    hideTranslateTip();
    if (valid >= 0) {
        m_pendingTipBlock = valid;
        ::SetTimer(m_hwnd, kTranslateTipTimer, kTranslateTipDelayMs, nullptr);
    }
}

void PinWindow::handleTranslateBarAction(TranslateBarAction action, QPoint screenAnchor)
{
    switch (action) {
    case TranslateBarAction::ShowOriginal:
        if (hasOtherSide() && m_translationShown)
            showOtherSide();
        break;
    case TranslateBarAction::ShowTranslation:
        if (hasOtherSide() && !m_translationShown)
            showOtherSide();
        break;
    case TranslateBarAction::ChooseTarget:
        if (m_host.chooseTranslateTarget)
            m_host.chooseTranslateTarget(this, screenAnchor);
        break;
    case TranslateBarAction::CopyText:
        if (m_host.ocrCopy)
            m_host.ocrCopy(this);
        break;
    case TranslateBarAction::Compare:
        if (m_host.ocr)
            m_host.ocr(this);
        break;
    case TranslateBarAction::Retry:
        if (m_host.retranslate)
            m_host.retranslate(this, m_translateTarget);
        break;
    case TranslateBarAction::Setup:
        if (m_host.openTranslateSetup)
            m_host.openTranslateSetup();
        break;
    }
}

void PinWindow::syncShimmerTimer()
{
    if (!m_hwnd)
        return;
    if (m_form == PinForm::Full && visibleNow() && m_translationShown && m_translateLayout.hasPending()) {
        const qint64 pixels = static_cast<qint64>(m_imageSize.width()) * m_imageSize.height();
        ::SetTimer(m_hwnd, kShimmerTimer, pixels > 1'500'000 ? kShimmerLargeTickMs : kShimmerTickMs, nullptr);
    } else {
        ::KillTimer(m_hwnd, kShimmerTimer);
    }
}

void PinWindow::shimmerTick()
{
    if (!m_hwnd || m_form != PinForm::Full || !visibleNow() || !m_translationShown || !m_translateLayout.hasPending()) {
        syncShimmerTimer();
        return;
    }
    m_shimmerPhase = std::fmod(m_shimmerPhase + 0.045, 1.0);
    render();
}

void PinWindow::drawTextLayer(QImage& canvas, const QRect& picture)
{
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::Antialiasing, false);
    const QColor accent = m_host.accent ? m_host.accent() : QColor(0x0F, 0x6C, 0xBD);
    const double z = m_zoom;
    // The lines picked: a veil of the accent over them, clipped to the picture.
    QColor veil = accent;
    veil.setAlpha(110);
    for (const PickedLine& line : std::as_const(m_picked)) {
        const QRect box = QRect(picture.left() + static_cast<int>(std::floor(line.box.left() * z)) - m_scroll.x(),
            picture.top() + static_cast<int>(std::floor(line.box.top() * z)) - m_scroll.y(),
            std::max(1, static_cast<int>(std::ceil(line.box.width() * z))),
            std::max(1, static_cast<int>(std::ceil(line.box.height() * z))))
            & picture;
        if (!box.isEmpty())
            painter.fillRect(box, veil);
    }
    if (m_picking && !m_pickDirect && !m_pickBand.isEmpty()) {
        const QRect band = QRect(picture.left() + static_cast<int>(std::lround(m_pickBand.left() * z)) - m_scroll.x(),
            picture.top() + static_cast<int>(std::lround(m_pickBand.top() * z)) - m_scroll.y(),
            static_cast<int>(std::lround(m_pickBand.width() * z)), static_cast<int>(std::lround(m_pickBand.height() * z)))
            & picture;
        if (!band.isEmpty()) {
            painter.setPen(QPen(accent, std::max(1, static_cast<int>(std::lround(dpr())))));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(band.adjusted(0, 0, -1, -1));
        }
    }
}

QColor PinWindow::borderColor() const
{
    const bool dark = m_host.dark && m_host.dark();
    // Theme.windowEdge whether active or not: Win顺's edges are one grey,
    // never the accent; the shadow tells the pin apart.
    // Firmer while a click-through pin is held reachable by Ctrl (#59).
    // The firmer grey has no token: the same in every 界面风格.
    const QColor edge = m_host.edge ? m_host.edge() : QColor();
    return m_reachable ? (dark ? QColor(0xA8, 0xA8, 0xA8) : QColor(0x70, 0x70, 0x70))
        : edge.isValid() ? QColor(edge.red(), edge.green(), edge.blue()) // opaque: Source composition
                         : (dark ? QColor(0x6A, 0x6A, 0x6A) : QColor(0xB4, 0xB4, 0xB4));
}

PinFrame::Corners PinWindow::displayedCorners(const QSize& pictureSize, const QSize& content) const
{
    if (m_form != PinForm::Full || m_frame.border < 1)
        return {};
    const bool drawVector = m_translationShown && !m_translateLayout.isEmpty();
    const int baseRadius = (drawVector && !m_other.isNull()) ? m_otherCornerRadius : m_cornerRadius;
    if (baseRadius <= 0)
        return {};
    const double r = std::min({baseRadius * m_zoom, pictureSize.width() * 0.5, pictureSize.height() * 0.5});
    if (r <= 0.0)
        return {};
    const bool atLeft = m_scroll.x() <= 0;
    const bool atTop = m_scroll.y() <= 0;
    const bool atRight = m_scroll.x() + pictureSize.width() >= content.width();
    const bool atBottom = m_scroll.y() + pictureSize.height() >= content.height();
    return {
        atLeft && atTop ? r : 0.0,
        atRight && atTop ? r : 0.0,
        atLeft && atBottom ? r : 0.0,
        atRight && atBottom ? r : 0.0,
    };
}

void PinWindow::paintBorder()
{
    if (!m_bits)
        return;
    const QSize content = m_form == PinForm::Full ? contentSize() : m_thumb.size();
    if (displayedCorners(pictureRect().size(), content).any()) {
        render(); // rounded border sits behind the picture's anti-aliased corner arc
        return;
    }
    QImage canvas(m_bits, m_dibSize.width(), m_dibSize.height(), m_dibSize.width() * 4, QImage::Format_ARGB32_Premultiplied);
    if (m_frame.border > 0) { // none: the picture alone (setFramed)
        const int s = m_frame.shadow;
        QPainter painter(&canvas);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        ring(painter, QRect(s, s, m_dibSize.width() - 2 * s, m_dibSize.height() - 2 * s), m_frame.border, borderColor());
    }
    present();
}

void PinWindow::present()
{
    if (!m_hwnd || !m_dc)
        return;
    const QRect window = windowRect();
    POINT to {window.x(), window.y()};
    SIZE size {window.width(), window.height()};
    POINT from {0, 0};
    BLENDFUNCTION blend {AC_SRC_OVER, 0, static_cast<BYTE>(std::lround(255 * m_opacity)), AC_SRC_ALPHA};
    if (!::UpdateLayeredWindow(m_hwnd, nullptr, &to, &size, m_dc, &from, 0, &blend, ULW_ALPHA))
        qWarning() << "Screen capture: UpdateLayeredWindow failed, error" << ::GetLastError();
    // Every change of the picture, its size, form or opacity is drawn through here.
    if (m_host.changed)
        m_host.changed(this);
}

void PinWindow::setZoom(double zoom, QPoint cursor)
{
    if (m_form != PinForm::Full)
        return;
    const bool wasScrollable = canScroll();
    updateViewportBase(pictureRect().center());
    zoom = std::clamp(zoom, minZoom(), maxAllowedZoom());
    if (m_pillKind == PillKind::AutoReady)
        clearPill();
    if (std::abs(zoom - m_zoom) >= 1e-9) {
        const QRect work = workArea();
        const PinScrollState next = zoomPinAbout({m_origin, m_scroll, m_zoom}, fullSize(), zoom, cursor, viewportLimit(), work);
        m_origin = next.origin;
        m_scroll = next.scroll;
        m_zoom = next.zoom;
        // Once the zoomed picture fits comfortably without scrolling, drop any manual viewport cap.
        if (!canScroll())
            m_customViewportCap = {};
    }
    // The percent shows at the ends too, where the notch changes nothing.
    // The first time zooming pushes a pin past its viewport, also hint how to scroll it (#928).
    const int pct = static_cast<int>(std::lround(zoom * 100));
    if (!wasScrollable && canScroll() && !m_scrollHintShown) {
        m_scrollHintShown = true;
        showHint(QCoreApplication::translate("ws::capture::PinWindow", "%1% · 中键或 Shift+拖动 平移 · Alt+滚轮 滚动").arg(pct), 2400);
    } else {
        showHint(QString::number(pct) + u'%', kHintHoldMs);
    }
    render();
}

void PinWindow::setOpacity(double opacity)
{
    const int least = leastAlpha();
    m_opacity = std::clamp(opacity, 0.1, 1.0);
    if (shownImage().hasAlphaChannel() && leastAlpha() != least)
        render(); // its clear places stay the pin's at this opacity too (copySeeThrough)
    else
        present();
    // The percent shows at the ends too, where the notch changes nothing.
    if (m_form == PinForm::Full) {
        showHint(QCoreApplication::translate("ws::capture::PinWindow", "透明度 %1%")
                     .arg(static_cast<int>(std::lround(m_opacity * 100))),
            kHintHoldMs);
        syncPills();
    }
}

void PinWindow::moveTo(QPoint origin)
{
    if (origin == m_origin || !m_hwnd)
        return;
    m_origin = origin; // first: a WM_DPICHANGED inside the move draws it there
    const QRect window = windowRect();
    ::SetWindowPos(m_hwnd, nullptr, window.x(), window.y(), 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    syncPills();
    if (m_host.changed)
        m_host.changed(this);
}

void PinWindow::setPicture(const QImage& image, QByteArray project)
{
    if (!m_hwnd || image.isNull())
        return;
    if (m_form != PinForm::Full)
        expand();
    invalidateLines();
    const bool wasSeeThrough = m_image.hasAlphaChannel();
    m_image = pinPixels(image);
    m_cornerRadius = roundedCornerRadius(m_image);
    m_imageSize = m_image.size();
    m_scaled = {};
    m_wholeFitZoom = fitZoom(m_imageSize, workArea().size());
    clampScroll();
    m_project = std::move(project);
    m_copiedText.clear(); // edited: a picture now, copied as one
    forgetOtherSide();
    if (wasSeeThrough && !m_image.hasAlphaChannel()) {
        // Edited on its page (pinOnPage): an ordinary picture from here on,
        // said so, and framed again if only being see-through had left it bare.
        if (std::exchange(m_bareForSeeThrough, false)) {
            m_framed = true;
            updateFrame();
        }
        showHint(QCoreApplication::translate("ws::capture::PinWindow", "编辑后不再是透明底"), kNoteHoldMs);
    }
    render();
    maybeStartAutoOcr();
}

bool PinWindow::setTranslation(const QImage& translated, const QString& words, int revision)
{
    if (!m_hwnd || m_form != PinForm::Full || m_image.isNull() || revision != m_revision || translated.size() != m_imageSize)
        return false;
    cancelPendingScan();
    if (m_readState == ReadState::Reading)
        m_readState = ReadState::Unread;
    m_copyAllWhenReady = false;
    m_autoScan = false;
    resetTextInteraction();
    // Keep the original side's cached lines so Tab back to it is instant.
    m_otherLines = std::move(m_lines);
    m_otherReadState = m_readState;
    m_lines.clear();
    m_readState = ReadState::Unread;
    m_marks[1].reset();
    m_other = std::exchange(m_image, translated.convertToFormat(QImage::Format_RGB32));
    m_otherCornerRadius = std::exchange(m_cornerRadius, 0);
    m_translatedWords = words;
    m_translationShown = true;
    m_translateActive = true;
    m_translateLayout = {};
    m_translateBarState = {TranslateBarState::Mode::Ready, true, true, m_translateTarget, {}, {}, false};
    m_scaled = {};
    m_project.clear(); // the annotations are in the picture now, under the new words or beside them
    syncShimmerTimer();
    render();
    maybeStartAutoOcr();
    return true;
}

void PinWindow::setTranslating(const QString& statusText, const QString& targetCode)
{
    if (!m_hwnd || m_form != PinForm::Full)
        return;
    m_translateActive = true;
    m_translateTarget = targetCode;
    m_translateBarState = {TranslateBarState::Mode::Busy, m_translationShown, hasOtherSide(), m_translateTarget,
        statusText, {}, false};
    clearHint();
    syncTranslateChrome();
}

bool PinWindow::setTranslationPending(const QList<RedactLine>& originalLines, const QList<TextBlock>& blocks,
    const QString& targetCode, const QString& statusText, int revision, const QString& modelKey)
{
    if (!m_hwnd || m_form != PinForm::Full || m_image.isNull() || revision != m_revision)
        return false;
    m_translateActive = true;
    m_translateTarget = targetCode;
    m_translateModelKey = modelKey;
    m_translateBlocks = blocks;
    const QImage base = readableOriginal();
    // The pending layout already shows the translated side. Keep its original
    // OCR in the opposite slot, even before the first word arrives.
    cancelPendingScan();
    resetTextInteraction();
    m_otherLines = originalLines;
    m_otherReadModelKey = modelKey;
    m_otherReadState = ReadState::Ready;
    m_lines.clear();
    m_readModelKey.clear();
    m_readState = ReadState::Ready;
    m_translatedWords.clear();
    m_bakedTranslation = {};
    if (m_translationShown && !m_other.isNull()) {
        m_image = m_other;
        m_cornerRadius = m_otherCornerRadius;
    }
    m_other = {};
    m_otherCornerRadius = 0;
    m_marks[1].reset();
    m_translateLayout = buildPendingLayout(base, blocks, QGuiApplication::font());
    m_translationShown = true;
    m_translateBarState = {TranslateBarState::Mode::Busy, true, hasOtherSide(), m_translateTarget, statusText, {}, false};
    m_hoveredTranslateBlock = -1;
    hideTranslateTip();
    clearHint();
    m_scaled = {};
    syncShimmerTimer();
    render();
    return true;
}

bool PinWindow::setTranslationLayout(const TranslatedLayout& layout, const QString& targetCode,
    const QString& busyProgress, int revision)
{
    if (!m_hwnd || m_form != PinForm::Full || m_image.isNull() || revision != m_revision || layout.imageSize != m_imageSize)
        return false;
    // A user looking at the original with Tab should stay there and keep
    // their selection while the hidden translation finishes.
    const bool keepOriginal = !m_translationShown && m_translateLayout.hasPending();
    if (!keepOriginal) {
        cancelPendingScan();
        m_copyAllWhenReady = false;
        m_autoScan = false;
        resetTextInteraction();
    }

    // Keep only ONE full bitmap (m_image = original); m_bakedTranslation is
    // rasterized lazily on copy/save/PinKeep instead of duplicating 8–33 MB per pin.
    if (!m_other.isNull()) {
        if (m_translationShown) {
            std::swap(m_image, m_other);
            std::swap(m_cornerRadius, m_otherCornerRadius);
            std::swap(m_lines, m_otherLines);
            std::swap(m_readModelKey, m_otherReadModelKey);
            std::swap(m_readState, m_otherReadState);
        }
        m_other = {};
        m_otherCornerRadius = 0;
    }
    const bool enteringTranslation = m_translateLayout.isEmpty() || !m_translationShown;
    if (!keepOriginal && enteringTranslation && m_otherReadState == ReadState::Unread && m_readState == ReadState::Ready) {
        m_otherLines = std::move(m_lines);
        m_otherReadModelKey = std::move(m_readModelKey);
        m_otherReadState = m_readState;
    }

    m_translationShown = !keepOriginal;
    m_translateActive = true;
    m_translateTarget = targetCode;
    m_translateLayout = layout;
    m_bakedTranslation = {};
    m_translatedWords = layout.allTranslatedText();
    // Populate selectable text directly from the vector layout: ZERO PaddleOCR re-run!
    if (keepOriginal) {
        m_otherLines = layout.selectableLines();
        m_otherReadState = ReadState::Ready;
    } else {
        m_lines = layout.selectableLines();
        m_readState = ReadState::Ready;
    }
    m_project.clear();
    m_scaled = {};
    m_hoveredTranslateBlock = -1;
    hideTranslateTip();

    const bool stillBusy = layout.hasPending() && !busyProgress.isEmpty();
    m_translateBarState = {
        stillBusy ? TranslateBarState::Mode::Busy : TranslateBarState::Mode::Ready,
        m_translationShown,
        true,
        m_translateTarget,
        busyProgress,
        {},
        false,
    };
    if (!stillBusy)
        clearHint();
    syncShimmerTimer();
    render();
    return true;
}

void PinWindow::setTranslationError(const QString& message, const QString& actionLabel, bool isSetup, int revision,
    bool hasSource)
{
    if (!m_hwnd || revision != m_revision)
        return;
    // Drop any pending skeleton overlay so the clean original picture stays visible.
    if (m_translateLayout.hasPending()) {
        m_translateLayout = {};
        m_bakedTranslation = {};
        m_translatedWords.clear();
        if (m_translationShown && m_other.isNull()) {
            m_lines = std::move(m_otherLines);
            m_readModelKey = std::move(m_otherReadModelKey);
            m_readState = m_otherReadState;
            m_translationShown = false;
        }
        m_otherLines.clear();
        m_otherReadModelKey.clear();
        m_otherReadState = ReadState::Unread;
    }
    m_translateActive = true;
    m_translateBarState = {TranslateBarState::Mode::Error, m_translationShown, hasOtherSide(), m_translateTarget,
        message, actionLabel, isSetup, hasSource};
    m_hoveredTranslateBlock = -1;
    hideTranslateTip();
    clearHint();
    syncShimmerTimer();
    render();
}

QString PinWindow::blockTranslationAt(QPoint screenPoint) const
{
    if (m_form != PinForm::Full || !m_translationShown || m_translateLayout.isEmpty())
        return {};
    const int idx = m_translateLayout.blockAt(toImageF(screenPoint));
    if (idx < 0 || idx >= m_translateLayout.blocks.size())
        return {};
    const TranslatedBlock& b = m_translateLayout.blocks[idx];
    return b.pending ? QString() : b.translated;
}

void PinWindow::showOtherSide()
{
    if (!m_hwnd || m_form != PinForm::Full || m_image.isNull() || !hasOtherSide())
        return;
    cancelPendingScan();
    if (m_readState == ReadState::Reading)
        m_readState = ReadState::Unread;
    m_copyAllWhenReady = false;
    m_autoScan = false;
    resetTextInteraction();
    if (!m_hintStays && m_hintAlpha > 0)
        clearHint(); // dismiss a stale "Tab 看原文" pill once the user has already flipped
    if (!m_other.isNull()) {
        std::swap(m_image, m_other);
        std::swap(m_cornerRadius, m_otherCornerRadius);
    }
    std::swap(m_lines, m_otherLines);
    std::swap(m_readModelKey, m_otherReadModelKey);
    std::swap(m_readState, m_otherReadState);
    m_translationShown = !m_translationShown;
    m_translateBarState.showingTranslation = m_translationShown;
    m_hoveredTranslateBlock = -1;
    hideTranslateTip();
    m_scaled = {};
    syncShimmerTimer();
    render();
    maybeStartAutoOcr();
    refreshCursor();
}

void PinWindow::forgetOtherSide()
{
    ++m_revision;
    m_marks[0].reset();
    m_marks[1].reset();
    m_other = {};
    m_otherCornerRadius = 0;
    m_bakedTranslation = {};
    m_otherLines.clear();
    m_otherReadModelKey.clear();
    m_otherReadState = ReadState::Unread;
    m_translatedWords.clear();
    m_translationShown = false;
    m_translateActive = false;
    m_translateTarget.clear();
    m_translateModelKey.clear();
    m_translateBlocks.clear();
    m_translateLayout = {};
    m_translateBarState = {};
    m_translateBarGrace = false;
    m_hoveredTranslateBlock = -1;
    hideTranslateTip();
    m_translateBar.hide();
    if (m_hwnd) {
        ::KillTimer(m_hwnd, kTranslateBarHideTimer);
        ::KillTimer(m_hwnd, kShimmerTimer);
    }
    if (m_hintStays)
        clearHint(); // any in-flight translation for the old revision is now invalidated
}

void PinWindow::note(const QString& text, bool stay)
{
    if (!m_hwnd)
        return;
    if (text.isEmpty()) { // none: the one that stayed goes
        clearHint();
        return;
    }
    showHint(text, kNoteHoldMs, stay);
    syncPills();
}

void PinWindow::setShown(bool shown)
{
    m_shown = shown;
    applyVisibility();
}

void PinWindow::restyle()
{
    if (m_textMode || !m_picked.isEmpty()) {
        render(); // the text highlight and pills
    } else {
        paintBorder();
        syncPills(); // accent fill and corner radius
    }
    if (m_translateTip.visible() && m_hoveredTranslateBlock >= 0)
        showTranslateTipFor(m_hoveredTranslateBlock);
}

void PinWindow::setAllHidden(bool hidden)
{
    m_allHidden = hidden;
    applyVisibility();
}

void PinWindow::setGroupHidden(bool hidden)
{
    if (m_groupHidden == hidden)
        return;
    m_groupHidden = hidden;
    applyVisibility();
}

void PinWindow::setPutAway(bool away)
{
    if (m_putAway == away)
        return;
    m_putAway = away;
    applyVisibility();
}

void PinWindow::applyVisibility()
{
    if (m_hwnd)
        ::ShowWindow(m_hwnd, visibleNow() ? SW_SHOWNA : SW_HIDE);
    syncPills();
}

void PinWindow::setTopmost(bool on)
{
    m_topmost = on;
    if (m_hwnd) {
        ::SetWindowPos(m_hwnd, on ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        m_hintPill.setTopmost(m_hwnd, on);
        m_textPill.setTopmost(m_hwnd, on);
        m_translateBar.setTopmost(m_hwnd, on);
        m_translateTip.setTopmost(m_hwnd, on);
    }
    if (m_host.changed)
        m_host.changed(this);
}

void PinWindow::setClickThrough(bool on)
{
    m_clickThrough = on;
    const bool was = m_reachable;
    if (!on)
        m_reachable = false;
    applyClickThrough();
    if (was != m_reachable)
        paintBorder(); // the cue goes with it
    if (m_host.changed)
        m_host.changed(this);
}

void PinWindow::applyClickThrough()
{
    if (!m_hwnd)
        return;
    const bool through = m_clickThrough && !m_reachable;
    LONG_PTR style = ::GetWindowLongPtrW(m_hwnd, GWL_EXSTYLE);
    const LONG_PTR wanted = through ? style | WS_EX_TRANSPARENT : style & ~LONG_PTR(WS_EX_TRANSPARENT);
    if (wanted == style)
        return;
    ::SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, wanted);
    ::SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

bool PinWindow::updateReachable(bool ctrlDown, QPoint cursor, bool menuUp)
{
    if (!m_hwnd || !m_clickThrough)
        return false;
    const bool over = pictureRect().contains(cursor);
    const bool reachable = !pinLetsMouseThrough(true, ctrlDown, over, m_dragging || menuUp);
    if (reachable == m_reachable)
        return false;
    m_reachable = reachable;
    qInfo() << "Screen capture: click-through pin" << (reachable ? "reachable (Ctrl)" : "click-through again");
    applyClickThrough();
    paintBorder(); // the cue: a firmer grey while it takes the mouse
    return true;
}

void PinWindow::close()
{
    if (m_hwnd)
        ::DestroyWindow(m_hwnd); // WM_NCDESTROY lets go of the pixels and tells the owner
}

// ---- turning and flipping ------------------------------------------------------------

void PinWindow::rotate(bool clockwise)
{
    if (!m_hwnd || m_form != PinForm::Full || m_image.isNull())
        return;
    m_image = image();
    invalidateLines();
    const QRect before = pictureRect();
    const QImage::Format format = m_image.format();
    m_image = turnedImage(m_image, clockwise).convertToFormat(format); // see-through or not, as it was
    m_cornerRadius = roundedCornerRadius(m_image);
    m_imageSize = m_image.size();
    m_scaled = {};
    m_customViewportCap = {};
    m_scroll = {};
    const QRect work = workArea();
    m_wholeFitZoom = fitZoom(m_imageSize, work.size());
    updateViewportBase(before.center());
    m_origin = recenteredOrigin(before, pinViewportSize(contentSize(), viewportLimit()));
    if (canScroll()) {
        const QSize view = pictureRect().size();
        m_origin.setX(std::clamp(m_origin.x(), work.left(), (std::max)(work.left(), work.right() + 1 - view.width())));
        m_origin.setY(std::clamp(m_origin.y(), work.top(), (std::max)(work.top(), work.bottom() + 1 - view.height())));
    }
    m_project.clear(); // the annotations were drawn on the other way up
    forgetOtherSide();
    render();
    maybeStartAutoOcr();
}

void PinWindow::flip(bool horizontal)
{
    if (!m_hwnd || m_form != PinForm::Full || m_image.isNull())
        return;
    m_image = image();
    invalidateLines();
    m_image = flippedImage(m_image, horizontal);
    m_cornerRadius = roundedCornerRadius(m_image);
    m_scaled = {};
    const QPoint most = maxScroll();
    if (horizontal && most.x() > 0)
        m_scroll.setX(most.x() - m_scroll.x());
    if (!horizontal && most.y() > 0)
        m_scroll.setY(most.y() - m_scroll.y());
    m_project.clear();
    forgetOtherSide();
    render();
    maybeStartAutoOcr();
}

// ---- collapsing ------------------------------------------------------------------------------

void PinWindow::collapse(PinForm to)
{
    if (!m_hwnd || to == PinForm::Full || m_form != PinForm::Full || m_image.isNull())
        return;
    // Keep already-recognized lines across collapse/expand; only stop an active read/selection.
    if (m_readState == ReadState::Reading) {
        cancelPendingScan();
        m_readState = ReadState::Unread;
        m_autoScan = false;
        m_copyAllWhenReady = false;
    }
    resetTextInteraction();
    const QRect work = workArea();
    const QRect before = pictureRect();
    QRect tab;
    QImage thumb;
    // A see-through picture's thumbnail on a checker: opaque, something to click.
    const int checker = std::max(2, static_cast<int>(std::lround(4 * dpr())));
    const QImage thumbSrc = image();
    if (to == PinForm::Tile) {
        const QSize size = tileThumbSize(m_imageSize, dpr());
        thumb = pinOnChecker(thumbSrc.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation), checker)
                    .convertToFormat(QImage::Format_RGB32);
        tab = tileRect(before.topLeft(), size, work);
    } else {
        const QSize size = edgeTabSize(dpr());
        const QImage fitted = thumbSrc.scaled(size, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        thumb = pinOnChecker(
            fitted.copy((fitted.width() - size.width()) / 2, (fitted.height() - size.height()) / 2, size.width(), size.height()),
            checker)
                    .convertToFormat(QImage::Format_RGB32);
        tab = edgeTabRect(before.center().x(), size, work, m_host.takenTabs ? m_host.takenTabs(this) : std::vector<QRect> {});
    }
    m_bakedTranslation = {}; // drop any lazy translation bitmap on collapse to save RAM
    m_savedOrigin = m_origin;
    m_savedZoom = m_zoom;
    m_savedScroll = m_scroll;
    m_savedViewportCap = m_customViewportCap;
    m_scrollHot = 0;
    m_scrollDrag = 0;
    m_form = to;
    updateFrame();
    m_thumb = thumb;
    m_scaled = {};
    m_origin = tab.topLeft();
    m_tileAtCollapse = m_origin;
    render(); // the window shrinks to the thumbnail: the big bitmap goes
    // The picture itself: its PNG bytes made on a thread of their own; once
    // they are there the pixels are let go of (kEncoded).
    auto job = std::make_shared<EncodeJob>();
    m_encode = job;
    const HWND hwnd = m_hwnd;
    std::thread([job, image = m_image, hwnd] {
        QBuffer buffer(&job->bytes);
        buffer.open(QIODevice::WriteOnly);
        // Quality 85 is zlib level 1: fast, and the bytes a fraction of the pixels.
        if (!image.save(&buffer, "PNG", 85))
            job->bytes.clear();
        if (!job->cancelled)
            ::PostMessageW(hwnd, kEncoded, 0, reinterpret_cast<LPARAM>(job.get()));
    }).detach();
}

void PinWindow::finishEncode(const EncodeJob* job)
{
    if (!m_encode || m_encode.get() != job || m_encode->cancelled || m_form == PinForm::Full)
        return;
    std::shared_ptr<EncodeJob> done = std::move(m_encode);
    m_encode.reset();
    if (done->bytes.isEmpty())
        return; // could not be packed: the pixels stay
    m_png = std::move(done->bytes);
    m_image = {};
    if (m_host.released)
        m_host.released(this);
}

void PinWindow::expand()
{
    if (!m_hwnd || m_form == PinForm::Full)
        return;
    if (m_encode) {
        m_encode->cancelled = true;
        m_encode.reset();
    }
    QImage full = rawPicture();
    if (full.isNull())
        return; // the bytes do not decode: the thumbnail stays
    const QPoint origin = m_form == PinForm::Tile ? expandedOrigin(m_savedOrigin, m_tileAtCollapse, m_origin) : m_savedOrigin;
    m_image = std::move(full);
    m_png = {};
    m_thumb = {};
    m_form = PinForm::Full;
    updateFrame();
    m_origin = origin;
    m_zoom = m_savedZoom;
    m_customViewportCap = m_savedViewportCap;
    m_scroll = m_savedScroll;
    clampScroll();
    m_scaled = {};
    render();
    maybeStartAutoOcr();
    refreshCursor();
}

// ---- picking text -----------------------------------------------------------------------------

QPoint PinWindow::toImage(QPoint screen) const
{
    const QPointF p = toImageF(screen);
    return QPoint(static_cast<int>(std::lround(p.x())), static_cast<int>(std::lround(p.y())));
}

QPointF PinWindow::toImageF(QPoint screen) const
{
    return QPointF(screen - m_origin + m_scroll) / m_zoom;
}

bool PinWindow::ocrAvailable() const
{
    return m_host.readLines != nullptr && (!m_host.ocrAvailable || m_host.ocrAvailable());
}

bool PinWindow::canDirectSelect() const
{
    return m_autoOcr && m_form == PinForm::Full && !m_textMode && !m_clickThrough
        && m_readState == ReadState::Ready && !m_lines.isEmpty();
}

double PinWindow::textHitPadding() const
{
    return std::clamp(2.0 / std::max(0.05, m_zoom), 1.0, 4.0);
}

bool PinWindow::hitText(QPoint screen) const
{
    return hasTextAt(m_lines, toImageF(screen), textHitPadding());
}

void PinWindow::refreshCursor()
{
    if (!m_hwnd || m_form != PinForm::Full)
        return;
    POINT pt {};
    if (!::GetCursorPos(&pt) || ::WindowFromPoint(pt) != m_hwnd)
        return;
    ::SendMessageW(m_hwnd, WM_SETCURSOR, reinterpret_cast<WPARAM>(m_hwnd), MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
}

void PinWindow::cancelPendingScan()
{
    if (m_scanCancel) {
        m_scanCancel->store(true, std::memory_order_release);
        m_scanCancel.reset();
    }
}

void PinWindow::resetTextInteraction()
{
    m_textMode = false;
    m_picking = false;
    m_pickDirect = false;
    m_pickDragged = false;
    m_picked.clear();
    m_pickBand = {};
    clearPill();
    if (m_hwnd && ::GetCapture() == m_hwnd)
        ::ReleaseCapture();
}

void PinWindow::invalidateLines()
{
    cancelPendingScan();
    m_readState = ReadState::Unread;
    m_autoScan = false;
    m_copyAllWhenReady = false;
    m_lines.clear();
    resetTextInteraction();
}

void PinWindow::setAutoOcr(bool on)
{
    if (m_autoOcr == on)
        return;
    m_autoOcr = on;
    if (on) {
        maybeStartAutoOcr();
    } else {
        if (m_readState == ReadState::Reading && m_autoScan && !m_textMode && !m_copyAllWhenReady) {
            cancelPendingScan();
            m_readState = ReadState::Unread;
            m_autoScan = false;
        }
        if (!m_textMode && (!m_picked.isEmpty() || m_pillKind == PillKind::AutoReady || m_pillKind == PillKind::SelectionHint)) {
            m_picking = false;
            m_pickDirect = false;
            m_pickDragged = false;
            m_picked.clear();
            if (m_pillKind == PillKind::AutoReady || m_pillKind == PillKind::SelectionHint)
                clearPill();
            if (m_hwnd && ::GetCapture() == m_hwnd)
                ::ReleaseCapture();
            render();
        }
    }
    refreshCursor();
}

void PinWindow::setRecognizedLines(QList<RedactLine> lines, bool announce)
{
    cancelPendingScan();
    m_lines = std::move(lines);
    m_readState = ReadState::Ready;
    m_autoScan = false;
    if (std::exchange(m_copyAllWhenReady, false)) {
        copyAllRecognizedText();
        refreshCursor();
        return;
    }
    // TrackPopupMenuEx dispatches OCR replies in its nested loop. Keep the
    // words, but leave the menu's cursor and stacking order alone (#877).
    // This also covers a menu on a different pin on the same UI thread.
    if (!m_textMode && inMenuLoop())
        return;
    if (m_textMode) {
        showPill(PillKind::PickHint);
        render();
    } else if (announce && !m_lines.isEmpty() && !m_dragging && !m_picking && m_form == PinForm::Full) {
        showPill(PillKind::AutoReady);
        render();
    }
    refreshCursor();
}

void PinWindow::maybeStartAutoOcr()
{
    if (!m_autoOcr || m_readState != ReadState::Unread || m_form != PinForm::Full || !m_hwnd || m_image.isNull()
        || !ocrAvailable())
        return;
    const qint64 pixels = static_cast<qint64>(m_image.width()) * m_image.height();
    if (m_image.width() < 16 || m_image.height() < 10 || pixels > kAutoOcrMaxPixels)
        return;
    startReadLines(true);
}

void PinWindow::startReadLines(bool background)
{
    if (!m_hwnd || m_form != PinForm::Full || m_image.isNull() || !ocrAvailable())
        return;
    cancelPendingScan();
    m_readState = ReadState::Reading;
    m_autoScan = background;
    m_scanCancel = std::make_shared<std::atomic<bool>>(false);
    if (!background) {
        showPill(PillKind::Reading); // 识别文字中…, for as long as that takes
        render();
    }
    const std::weak_ptr<bool> alive = m_alive;
    const std::shared_ptr<std::atomic<bool>> cancel = m_scanCancel;
    const QString modelKey = m_host.ocrModelKey ? m_host.ocrModelKey() : QString();
    m_host.readLines(
        pinOnPage(m_image), dpr(),
        [this, alive, cancel, modelKey](QList<RedactLine> lines) {
            const auto token = alive.lock();
            if (!token || !*token || cancel->load(std::memory_order_acquire) || m_scanCancel != cancel)
                return;
            m_scanCancel.reset();
            m_readModelKey = modelKey;
            setRecognizedLines(std::move(lines), m_autoScan && m_autoOcr);
        },
        cancel);
}

void PinWindow::beginTextPick()
{
    if (!m_hwnd || m_form != PinForm::Full || m_textMode || m_image.isNull())
        return;
    if (m_readState == ReadState::Ready) {
        m_textMode = true;
        m_picked.clear();
        showPill(PillKind::PickHint);
        render();
        refreshCursor();
        return;
    }
    if (m_readState == ReadState::Reading) {
        m_textMode = true;
        m_autoScan = false; // promote background scan to interactive
        m_picked.clear();
        showPill(PillKind::Reading);
        render();
        refreshCursor();
        return;
    }
    if (!ocrAvailable())
        return;
    m_textMode = true;
    m_picked.clear();
    startReadLines(false);
}

void PinWindow::endTextPick()
{
    if (!m_textMode)
        return;
    m_textMode = false;
    m_picking = false;
    m_pickDirect = false;
    m_pickDragged = false;
    m_picked.clear();
    m_pickBand = {};
    if (m_readState == ReadState::Reading && !m_autoOcr && !m_copyAllWhenReady) {
        cancelPendingScan();
        m_readState = ReadState::Unread;
        m_autoScan = false;
    } else if (m_readState == ReadState::Reading && m_autoOcr && !m_copyAllWhenReady) {
        m_autoScan = true; // let the in-flight scan finish quietly for direct selection
    }
    if (!m_copyAllWhenReady)
        clearPill();
    if (m_hwnd && ::GetCapture() == m_hwnd)
        ::ReleaseCapture();
    render();
    refreshCursor();
}

void PinWindow::clearSelection()
{
    if (m_picked.isEmpty() && !m_picking)
        return;
    m_picking = false;
    m_pickDirect = false;
    m_pickDragged = false;
    m_picked.clear();
    m_pickBand = {};
    if (m_pillKind == PillKind::SelectionHint || m_pillKind == PillKind::AutoReady)
        clearPill();
    if (m_hwnd && ::GetCapture() == m_hwnd)
        ::ReleaseCapture();
    render();
}

void PinWindow::selectAllText()
{
    if (!m_hwnd || m_form != PinForm::Full || m_readState != ReadState::Ready || m_lines.isEmpty())
        return;
    m_picked = allPickedLines(m_lines);
    if (!m_picked.isEmpty()) {
        showPill(PillKind::SelectionHint);
        render();
    }
}

QString PinWindow::pickedText() const
{
    return ws::capture::pickedText(m_picked);
}

bool PinWindow::canMarkText() const
{
    return m_hwnd && m_form == PinForm::Full && hasPickedText() && m_translateBarState.mode != TranslateBarState::Mode::Busy;
}

bool PinWindow::markPickedText(TextMark style)
{
    if (!canMarkText())
        return false;
    QList<annot::Item> items;
    for (const auto& line : std::as_const(m_picked)) {
        const QRect box = line.box.toAlignedRect().intersected(QRect({}, m_imageSize));
        if (box.isEmpty())
            continue;
        annot::Item item;
        if (style == TextMark::Highlight) {
            item.kind = annot::Kind::Marker;
            item.style.markerMode = annot::MarkerMode::Rectangle;
            item.style.color = qRgb(255, 216, 0);
            item.style.markerOpacity = 38;
            item.points = {box.topLeft(), box.bottomRight() + QPoint(1, 1)};
        } else {
            const int width = std::clamp(qRound(box.height() / 13.0), 1, 5);
            const bool wave = style == TextMark::Wave && box.width() >= 5;
            const double amplitude = wave ? std::clamp(box.height() / 13.0, 1.0, 4.0) : 0.0;
            const double y = std::min<double>(box.bottom() + 1, m_imageSize.height() - amplitude - width / 2.0);
            item.kind = annot::Kind::Line;
            item.style.color = qRgb(230, 51, 65);
            item.style.width = width;
            item.style.lineMode = wave ? annot::LineMode::Spline : annot::LineMode::Straight;
            const int steps = wave ? std::max(2, qRound(box.width() / (amplitude * 2.5))) : 1;
            for (int i = 0; i <= steps; ++i)
                item.points.append({box.left() + 0.5 + (box.width() - 1.0) * i / steps, y + (i % 2 ? amplitude : -amplitude)});
        }
        items.push_back(std::move(item));
    }
    if (items.isEmpty())
        return false;
    auto& marks = m_marks[m_translationShown];
    if (!marks) {
        marks = std::make_unique<Marks>();
        marks->doc.canvas = m_imageSize;
        marks->doc.crop = QRect({}, m_imageSize);
        marks->doc.dpr = dpr();
    }
    marks->history.push(std::make_unique<annot::AddItems>(std::move(items)), marks->doc, ::GetTickCount64());
    marksChanged();
    return true;
}

bool PinWindow::canUndoTextMark(bool redo) const
{
    const auto& marks = m_marks[m_translationShown];
    return m_form == PinForm::Full && m_translateBarState.mode != TranslateBarState::Mode::Busy
        && marks && (redo ? marks->history.canRedo() : marks->history.canUndo());
}

void PinWindow::undoTextMark(bool redo)
{
    if (!canUndoTextMark(redo))
        return;
    auto& marks = *m_marks[m_translationShown];
    if (redo)
        marks.history.redo(marks.doc);
    else {
        // Undo restores nextId. A different new mark can reuse that ID.
        const auto change = marks.history.undo(marks.doc);
        for (auto id : change.ids)
            marks.strokes.remove(id);
    }
    marksChanged();
}

void PinWindow::marksChanged()
{
    ++m_revision;
    resetTextInteraction();
    render();
    refreshCursor();
}

bool PinWindow::copyPickedText()
{
    const QString text = pickedText();
    if (text.isEmpty() || !m_host.copyText)
        return false;
    m_host.copyText(text);
    showPill(PillKind::Copied);
    render();
    return true;
}

void PinWindow::copyAllWords(const QString& all)
{
    if (m_host.copyAllText)
        m_host.copyAllText(all);
    else if (m_host.copyText)
        m_host.copyText(all);
}

bool PinWindow::copyAllRecognizedText()
{
    if (!m_hwnd || m_form != PinForm::Full || m_image.isNull() || !m_host.copyText)
        return false;
    if (m_readState == ReadState::Ready) {
        const QString all = ws::capture::pickedText(allPickedLines(m_lines));
        if (!all.isEmpty()) {
            copyAllWords(all);
            showPill(PillKind::CopiedAll);
        } else {
            showPill(PillKind::NoText);
        }
        render();
        return true;
    }
    if (m_readState == ReadState::Reading) {
        m_copyAllWhenReady = true;
        m_autoScan = false;
        showPill(PillKind::Reading);
        render();
        return true;
    }
    if (!ocrAvailable())
        return false;
    m_copyAllWhenReady = true;
    startReadLines(false);
    return true;
}

void PinWindow::showCopiedAllPill()
{
    if (!m_hwnd || m_form != PinForm::Full)
        return;
    showPill(PillKind::CopiedAll);
    syncPills();
}

void PinWindow::updatePicked(QPoint cursor)
{
    const QPoint a = toImage(m_pickStart);
    const QPoint b = toImage(cursor);
    m_pickBand = QRect(QPoint(std::min(a.x(), b.x()), std::min(a.y(), b.y())), QPoint(std::max(a.x(), b.x()), std::max(a.y(), b.y())));
    m_picked = pickedLines(m_lines, QRectF(m_pickBand));
    render();
}

void PinWindow::updatePickedFlow(QPoint cursor)
{
    m_picked = pickedLinesFlow(m_lines, toImageF(m_pickStart), toImageF(cursor));
    render();
}

// ---- messages ------------------------------------------------------------------------------

LRESULT CALLBACK PinWindow::proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    auto* self = reinterpret_cast<PinWindow*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self)
        return ::DefWindowProcW(hwnd, message, wParam, lParam);
    return self->handle(message, wParam, lParam);
}

LRESULT PinWindow::handle(UINT message, WPARAM wParam, LPARAM lParam)
{
    const HWND hwnd = m_hwnd;
    const auto cursorNow = [this] {
        if (m_host.cursor)
            return m_host.cursor();
        POINT cursor {};
        ::GetCursorPos(&cursor);
        return QPoint(cursor.x, cursor.y);
    };
    const int reach = std::max(4, static_cast<int>(std::lround(10 * dpr())));
    switch (message) {
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE)
            m_altWheeled = false;
        if (m_host.focus) {
            // lParam: the window the focus came from (or goes to); null for another thread's.
            const auto other = reinterpret_cast<HWND>(lParam);
            DWORD process = 0;
            if (other)
                ::GetWindowThreadProcessId(other, &process);
            m_host.focus(this, LOWORD(wParam) != WA_INACTIVE, other && process == ::GetCurrentProcessId());
        }
        return 0;
    case WM_RBUTTONDOWN:
        if (m_host.input)
            m_host.input(this, PinInput::Press);
        break; // the menu comes with the button up (WM_CONTEXTMENU)
    case WM_MBUTTONDOWN:
        if (m_host.input)
            m_host.input(this, PinInput::Press);
        dismissAutoReadyPill();
        hideTranslateTip();
        m_press = cursorNow();
        m_moved = false;
        if (m_form == PinForm::Full && canScroll()) {
            m_middleDown = true;
            m_panning = false;
            m_panStartScroll = m_scroll;
            ::SetCapture(hwnd);
            return 0;
        }
        break;
    case WM_RBUTTONUP:
        if (m_host.input)
            m_host.input(this, PinInput::Release);
        break;
    case kEncoded:
        finishEncode(reinterpret_cast<const EncodeJob*>(lParam));
        return 0;
    case WM_SETCURSOR: {
        if (LOWORD(lParam) != HTCLIENT)
            break;
        const QPoint at = cursorNow();
        LPCWSTR shape = nullptr;
        if (m_form != PinForm::Full) {
            shape = IDC_HAND;
        } else if (m_textMode) {
            shape = m_readState == ReadState::Ready ? IDC_IBEAM : IDC_ARROW;
        } else if (m_closePressed || m_menuPressed || m_scrollDrag != 0
            || (m_corner == Corner::None && (closeButton().contains(at) || menuButton().contains(at) || hitScrollbar(at) != 0))) {
            shape = IDC_ARROW;
        } else if (m_picking) {
            shape = IDC_IBEAM;
        } else if (m_panning) {
            shape = IDC_HAND;
        } else {
            const Corner corner = m_corner != Corner::None ? m_corner : cornerAt(pictureRect(), at, reach);
            if (corner == Corner::TopLeft || corner == Corner::BottomRight)
                shape = IDC_SIZENWSE;
            else if (corner == Corner::TopRight || corner == Corner::BottomLeft)
                shape = IDC_SIZENESW;
            else if (!m_dragging && canScroll() && ::GetKeyState(VK_SHIFT) < 0)
                shape = IDC_HAND;
            else if (!m_dragging && canDirectSelect() && ::GetKeyState(VK_MENU) >= 0 && hitText(at))
                shape = IDC_IBEAM;
        }
        if (!shape)
            break;
        ::SetCursor(::LoadCursorW(nullptr, shape));
        return TRUE;
    }
    case WM_LBUTTONDOWN: {
        if (m_host.input)
            m_host.input(this, PinInput::Press);
        dismissAutoReadyPill();
        hideTranslateTip();
        const QPoint at = cursorNow();
        m_press = at;
        m_moved = false;
        m_clickOpened = false;
        m_swallowUp = false;
        if (m_form == PinForm::Full && m_textMode && m_readState == ReadState::Ready) {
            m_picking = true;
            m_pickDirect = false;
            m_pickDragged = true;
            m_pickStart = at;
            m_picked.clear();
            updatePicked(at);
            ::SetCapture(hwnd);
            return 0;
        }
        if (closeButton().contains(at)) { // closes on the button up, if still on it
            m_closePressed = true;
            m_closeHot = true;
            render();
            ::SetCapture(hwnd);
            return 0;
        }
        if (menuButton().contains(at)) { // its menu on the button up, if still on it
            m_menuPressed = true;
            m_menuHot = true;
            render();
            ::SetCapture(hwnd);
            return 0;
        }
        if (const int barId = hitScrollbar(at); barId != 0) {
            const std::vector<PinScrollbar> bars = pinScrollbars(pictureRect(), contentSize(), m_scroll, dpr());
            const bool horiz = barId == 2;
            for (const PinScrollbar& bar : bars) {
                if (bar.horizontal != horiz)
                    continue;
                m_scrollDrag = barId;
                m_scrollHot = barId;
                const int ptr = horiz ? at.x() : at.y();
                const int start = horiz ? bar.thumb.left() : bar.thumb.top();
                const int len = horiz ? bar.thumb.width() : bar.thumb.height();
                if (ptr >= start && ptr < start + len) {
                    m_scrollGrab = ptr - start;
                    render();
                } else {
                    m_scrollGrab = len / 2;
                    dragScrollbar(at);
                }
                ::SetCapture(hwnd);
                return 0;
            }
        }
        if (m_form == PinForm::Full) {
            m_corner = cornerAt(pictureRect(), at, reach);
            m_scrollResize = m_corner != Corner::None && canScroll();
            const bool shiftHeld = (wParam & MK_SHIFT) != 0 || ::GetKeyState(VK_SHIFT) < 0;
            if (m_corner == Corner::None && canScroll() && shiftHeld) {
                if (!m_picked.isEmpty())
                    clearSelection();
                m_panning = true;
                m_middleDown = false;
                m_panStartScroll = m_scroll;
                ::SetCapture(hwnd);
                refreshCursor();
                return 0;
            }
            if (m_corner == Corner::None && canDirectSelect() && ::GetKeyState(VK_MENU) >= 0 && hitText(at)) {
                m_picking = true;
                m_pickDirect = true;
                m_pickDragged = false;
                m_pickStart = at;
                if (!m_picked.isEmpty() || m_pillKind == PillKind::SelectionHint) {
                    m_picked.clear();
                    if (m_pillKind == PillKind::SelectionHint)
                        clearPill();
                    render();
                } else {
                    syncPills();
                }
                ::SetCapture(hwnd);
                return 0;
            }
            if (!m_picked.isEmpty())
                clearSelection();
            m_resizeStart = pictureRect();
        }
        m_grab = at - m_origin;
        m_dragging = true;
        ::SetCapture(hwnd);
        return 0;
    }
    case WM_MOUSEMOVE: {
        const bool wasTracking = m_tracking;
        const QPoint cur = cursorNow();
        updateCloseHover(cur);
        updateScrollHover(cur);
        if (m_translateActive) {
            if (!wasTracking && m_tracking) {
                m_translateBarGrace = false;
                ::KillTimer(hwnd, kTranslateBarHideTimer);
                syncTranslateChrome();
            }
            updateTranslateHover(cur);
        }
        if (m_scrollDrag != 0 && ::GetCapture() == hwnd) {
            dragScrollbar(cursorNow());
        } else if ((m_panning || m_middleDown) && ::GetCapture() == hwnd) {
            const QPoint at = cursorNow();
            if (!m_panning) {
                if ((at - m_press).manhattanLength() <= std::max(3, static_cast<int>(std::lround(3 * dpr()))))
                    return 0;
                m_panning = true;
                m_moved = true;
                refreshCursor();
            }
            scrollTo(m_panStartScroll - (at - m_press));
        } else if (m_closePressed || m_menuPressed) {
            // The button stays down on the close or the menu button; nothing moves.
        } else if (m_picking && ::GetCapture() == hwnd) {
            const QPoint at = cursorNow();
            if (m_pickDirect) {
                if (!m_pickDragged) {
                    if ((at - m_pickStart).manhattanLength() <= std::max(3, static_cast<int>(std::lround(3 * dpr()))))
                        return 0;
                    m_pickDragged = true;
                }
                updatePickedFlow(at);
            } else {
                updatePicked(at);
            }
        } else if (m_dragging && ::GetCapture() == hwnd) {
            const QPoint at = cursorNow();
            if (!m_moved && (at - m_press).manhattanLength() > std::max(3, static_cast<int>(std::lround(3 * dpr()))))
                m_moved = true;
            if (m_form == PinForm::Edge) {
                // A tab sits on its screen's top edge: dragged, it slides along
                // that edge, over the other tabs (#456); a click opens it.
                if (m_moved)
                    moveTo(edgeTabRect(at.x() - m_grab.x() + pictureRect().width() / 2, pictureRect().size(), workArea(), {}).topLeft());
            } else if (m_form == PinForm::Tile) {
                if (m_moved)
                    moveTo(at - m_grab);
            } else if (m_corner != Corner::None) {
                if (m_scrollResize) {
                    const int minPx = std::max(80, static_cast<int>(std::lround(160 * dpr())));
                    const QRect next = resizeViewportFromCorner(m_corner, m_resizeStart, contentSize(), at,
                        QSize(minPx, minPx), workArea().size());
                    if (next != pictureRect()) {
                        m_origin = next.topLeft();
                        m_customViewportCap = next.size();
                        clampScroll();
                        render();
                    }
                } else {
                    const Resized r = resizeFromCorner(m_corner, m_resizeStart, fullSize(), at, minZoom(),
                        maxAllowedZoom());
                    if (r.origin != m_origin || std::abs(r.zoom - m_zoom) > 1e-9) {
                        m_origin = r.origin;
                        m_zoom = r.zoom;
                        clampScroll();
                        render();
                    }
                }
            } else {
                moveTo(at - m_grab);
            }
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (m_host.input)
            m_host.input(this, PinInput::Release);
        if (m_scrollDrag != 0) {
            m_scrollDrag = 0;
            if (::GetCapture() == hwnd)
                ::ReleaseCapture();
            m_scrollHot = hitScrollbar(cursorNow());
            render();
            return 0;
        }
        if (m_panning && !m_middleDown) {
            m_panning = false;
            if (::GetCapture() == hwnd)
                ::ReleaseCapture();
            refreshCursor();
            return 0;
        }
        if (m_closePressed) {
            const bool on = closeButton().contains(cursorNow());
            m_closePressed = false;
            if (::GetCapture() == hwnd)
                ::ReleaseCapture();
            if (on) {
                close(); // the window is gone: nothing more of this
                return 0;
            }
            m_closeHot = false;
            if (!m_tracking) // it left while the button was down
                m_closeCorner = Corner::None;
            render();
            return 0;
        }
        if (m_menuPressed) {
            const QRect button = menuButton();
            const bool on = button.contains(cursorNow());
            m_menuPressed = false;
            m_menuHot = false; // the menu takes the mouse: lit again when it comes back
            if (::GetCapture() == hwnd)
                ::ReleaseCapture();
            if (!m_tracking)
                m_closeCorner = Corner::None;
            render();
            if (on && m_host.menu) // under the button, as a menu drops from what opened it; the pin may be closed by it
                m_host.menu(this, POINT {button.left(), button.bottom() + 1 + static_cast<int>(std::lround(4 * dpr()))});
            return 0;
        }
        if (m_picking) {
            const bool direct = m_pickDirect;
            const bool dragged = m_pickDragged;
            m_picking = false;
            m_pickDirect = false;
            m_pickDragged = false;
            m_pickBand = {};
            if (::GetCapture() == hwnd)
                ::ReleaseCapture();
            if (direct) {
                if (dragged && !m_picked.isEmpty()) {
                    showPill(PillKind::SelectionHint);
                } else if (m_pillKind == PillKind::SelectionHint) {
                    clearPill();
                }
                render();
            } else {
                const QString text = pickedText();
                if (!text.isEmpty() && m_host.copyText) {
                    m_host.copyText(text);
                    showPill(PillKind::Copied);
                } else {
                    showPill(PillKind::PickHint);
                }
                render();
            }
            return 0;
        }
        m_dragging = false;
        m_panning = false;
        m_middleDown = false;
        m_corner = Corner::None;
        m_scrollResize = false;
        if (::GetCapture() == hwnd)
            ::ReleaseCapture();
        settleEdgeTab();
        if (m_swallowUp) { // the double click's own button up: it collapsed the pin
            m_swallowUp = false;
        } else if (m_form != PinForm::Full && !m_moved) {
            expand();
            m_clickOpened = true;
        }
        return 0;
    case WM_MBUTTONUP:
        if (m_host.input)
            m_host.input(this, PinInput::Release);
        if (m_middleDown) {
            const bool panned = m_panning;
            m_middleDown = false;
            m_panning = false;
            if (::GetCapture() == hwnd)
                ::ReleaseCapture();
            refreshCursor();
            if (panned)
                return 0;
        }
        if (m_form == PinForm::Full)
            collapse(PinForm::Tile);
        else
            expand();
        return 0;
    case WM_MOUSELEAVE:
        m_tracking = false;
        hideTranslateTip();
        if (m_hoveredTranslateBlock != -1) {
            m_hoveredTranslateBlock = -1;
            render();
        }
        if (m_translateActive && m_translateBarState.mode == TranslateBarState::Mode::Ready && !m_translateBar.hovered()) {
            m_translateBarGrace = true;
            ::SetTimer(hwnd, kTranslateBarHideTimer, kTranslateBarGraceMs, nullptr);
        }
        if ((m_closeCorner != Corner::None && !m_closePressed && !m_menuPressed) || (m_scrollHot != 0 && m_scrollDrag == 0)) {
            if (!m_closePressed && !m_menuPressed) {
                m_closeCorner = Corner::None;
                m_closeHot = false;
                m_menuHot = false;
            }
            if (m_scrollDrag == 0)
                m_scrollHot = 0;
            render();
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (m_scrollDrag != 0) {
            m_scrollDrag = 0;
            m_scrollHot = 0;
            render();
        }
        if (m_closePressed || m_menuPressed) {
            m_closePressed = false;
            m_closeHot = false;
            m_menuPressed = false;
            m_menuHot = false;
            render();
        }
        m_dragging = false;
        m_panning = false;
        m_middleDown = false;
        m_corner = Corner::None;
        m_scrollResize = false;
        settleEdgeTab(); // a drag taken away (Alt+Tab): the tab rests where it got to
        if (m_picking) {
            m_picking = false;
            m_pickDirect = false;
            m_pickDragged = false;
            m_pickBand = {};
            render();
        }
        return 0;
    case WM_LBUTTONDBLCLK:
        // A tile double-clicked opened on the first click: that is all it does.
        if (m_form != PinForm::Full || m_clickOpened)
            return 0;
        if (menuButton().contains(cursorNow())) // clicked again at once: its button, not the picture's double click
            return handle(WM_LBUTTONDOWN, wParam, lParam);
        if (m_textMode) {
            if (m_readState == ReadState::Ready) {
                if (const auto line = pickedLineAt(m_lines, toImageF(cursorNow()), textHitPadding())) {
                    m_picked = {*line};
                    if (m_host.copyText) {
                        m_host.copyText(line->text);
                        showPill(PillKind::Copied);
                    }
                    render();
                }
            }
            return 0;
        }
        if (m_doubleClick == PinDoubleClick::None) {
            if (canDirectSelect()) {
                if (const auto line = pickedLineAt(m_lines, toImageF(cursorNow()), textHitPadding())) {
                    m_picked = {*line};
                    showPill(PillKind::SelectionHint);
                    render();
                }
            }
            return 0;
        }
        switch (m_doubleClick) {
        case PinDoubleClick::Reset:
            m_customViewportCap = {};
            if (std::abs(m_zoom - m_fitZoom) < 1e-9)
                m_scroll = {};
            setZoom(m_fitZoom, cursorNow()); // the size it was pinned at
            break;
        case PinDoubleClick::Close: close(); break;
        case PinDoubleClick::Collapse:
            collapse(PinForm::Tile);
            m_swallowUp = true;
            break;
        case PinDoubleClick::None: break;
        }
        return 0;
    case WM_TIMER:
        if (wParam == kHintTimer) {
            hintTick();
        } else if (wParam == kTranslateBarHideTimer) {
            ::KillTimer(hwnd, kTranslateBarHideTimer);
            m_translateBarGrace = false;
            syncTranslateChrome();
        } else if (wParam == kTranslateTipTimer) {
            ::KillTimer(hwnd, kTranslateTipTimer);
            if (m_pendingTipBlock >= 0 && m_pendingTipBlock == m_hoveredTranslateBlock)
                showTranslateTipFor(m_pendingTipBlock);
            m_pendingTipBlock = -1;
        } else if (wParam == kShimmerTimer) {
            shimmerTick();
        }
        return 0;
    case WM_MOUSEWHEEL: {
        if (m_host.input)
            m_host.input(this, PinInput::Key);
        const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        const bool ctrl = (GET_KEYSTATE_WPARAM(wParam) & MK_CONTROL) != 0;
        const bool shift = (GET_KEYSTATE_WPARAM(wParam) & MK_SHIFT) != 0;
        const bool alt = ::GetKeyState(VK_MENU) < 0;
        if (!ctrl && m_form == PinForm::Full && (alt || (shift && canScrollX()))) {
            if (alt)
                m_altWheeled = true;
            m_wheel = 0;
            if (canScroll()) {
                const int px = static_cast<int>(std::lround(delta * 108.0 * dpr() / WHEEL_DELTA));
                if (px != 0) {
                    if ((shift && canScrollX()) || !canScrollY())
                        scrollBy(QPoint(-px, 0));
                    else
                        scrollBy(QPoint(0, -px));
                }
            }
            return 0;
        }
        m_wheel += delta;
        const int steps = m_wheel / WHEEL_DELTA;
        m_wheel -= steps * WHEEL_DELTA;
        if (steps == 0)
            return 0;
        if (ctrl) {
            setOpacity(nextOpacity(m_opacity, steps));
        } else if (m_form == PinForm::Full) {
            const QPoint cursor(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)); // screen, physical
            setZoom(nextZoom(m_zoom, steps, maxAllowedZoom(), minZoom()), cursor);
        }
        return 0;
    }
    case WM_MOUSEHWHEEL: {
        if (m_form == PinForm::Full && canScrollX()) {
            if (m_host.input)
                m_host.input(this, PinInput::Key);
            const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            const int px = static_cast<int>(std::lround(delta * 108.0 * dpr() / WHEEL_DELTA));
            if (px != 0)
                scrollBy(QPoint(px, 0));
            return 0;
        }
        break;
    }
    case WM_SYSCOMMAND:
        if ((wParam & 0xFFF0) == SC_KEYMENU && m_altWheeled) {
            m_altWheeled = false;
            return 0;
        }
        break;
    case WM_SYSKEYUP:
    case WM_KEYUP:
        if (wParam == VK_MENU || wParam == VK_SHIFT)
            refreshCursor();
        break;
    case WM_SYSKEYDOWN: // Alt chords and F10 come here; what is not ours goes to Windows (Alt+F4)
    case WM_KEYDOWN: {
        if (wParam == VK_MENU || wParam == VK_SHIFT)
            refreshCursor();
        const bool ctrl = ::GetKeyState(VK_CONTROL) < 0;
        const bool shift = ::GetKeyState(VK_SHIFT) < 0;
        const bool alt = ::GetKeyState(VK_MENU) < 0;
        const QKeyCombination pressed = CaptureKeys::fromVirtualKey(static_cast<unsigned>(wParam), ctrl, shift, alt);
        const auto action = m_keys.triggered(KeyContext::PinWindow, pressed.key(), pressed.keyboardModifiers());
        if (!action && ctrl && !alt && !shift && (wParam == 'Z' || wParam == 'Y') && canUndoTextMark(wParam == 'Y')) {
            if (!(lParam & (1LL << 30)))
                undoTextMark(wParam == 'Y');
            return 0;
        }
        // ? or F1 shows or hides the key card (#343), unless F1 is one of the user's keys here.
        if (!action && !ctrl && !alt && (wParam == VK_F1 ? !shift : typesQuestionMark(static_cast<UINT>(wParam), lParam))) {
            if (m_host.toggleHints)
                m_host.toggleHints(this);
            return 0;
        }
        // Any other key takes the card away; Shift, Ctrl and Alt alone do not (Shift+/ is ?, Ctrl+wheel the opacity).
        if (wParam != VK_SHIFT && wParam != VK_CONTROL && wParam != VK_MENU) {
            dismissAutoReadyPill();
            if (m_host.input)
                m_host.input(this, PinInput::Key);
        }
        if (action) {
            switch (*action) {
            case KeyAction::PinClose:
                if (m_textMode)
                    endTextPick();
                else if (!m_picked.isEmpty())
                    clearSelection();
                else
                    close();
                break;
            case KeyAction::PinCopy:
                if (!m_picked.isEmpty() && m_host.copyText)
                    copyPickedText();
                else if (m_host.copy)
                    m_host.copy(this);
                break;
            case KeyAction::PinSave:
                if (m_host.save)
                    m_host.save(this);
                break;
            case KeyAction::PinRotateRight: rotate(true); break;
            case KeyAction::PinRotateLeft: rotate(false); break;
            case KeyAction::PinFlipHorizontal: flip(true); break;
            case KeyAction::PinFlipVertical: flip(false); break;
            case KeyAction::PinTextPick:
                if (m_textMode)
                    endTextPick();
                else if (!m_picked.isEmpty() && m_host.copyText)
                    copyPickedText();
                else
                    beginTextPick();
                break;
            case KeyAction::PinEdit: // as the menu: a whole picture only
                if (m_form == PinForm::Full && m_host.edit)
                    m_host.edit(this);
                break;
            case KeyAction::PinOcr:
                if (m_form == PinForm::Full && m_host.ocr)
                    m_host.ocr(this);
                break;
            case KeyAction::PinOcrCopy:
                if (m_form == PinForm::Full && m_host.ocrCopy)
                    m_host.ocrCopy(this);
                break;
            case KeyAction::PinFormula:
                if (m_form == PinForm::Full && m_host.formula)
                    m_host.formula(this);
                break;
            case KeyAction::PinHang: // as the menu: in any form
                if (m_host.hang)
                    m_host.hang(this);
                break;
            case KeyAction::PinCollage: // the same
                if (m_host.collage)
                    m_host.collage(this);
                break;
            case KeyAction::PinCollapseEdge:
                if (m_form == PinForm::Full)
                    collapse(PinForm::Edge);
                else
                    expand();
                break;
            case KeyAction::PinCollapse:
                if (m_form == PinForm::Full)
                    collapse(PinForm::Tile);
                else
                    expand();
                break;
            default:
                break;
            }
            return 0;
        }
        // Esc exits text-pick mode or clears direct selection whatever key closes the pin
        // (unless the user gave Esc to another action above).
        if (wParam == VK_ESCAPE && !ctrl && !shift && !alt) {
            if (m_textMode) {
                endTextPick();
                return 0;
            }
            if (!m_picked.isEmpty()) {
                clearSelection();
                return 0;
            }
        }
        if (message == WM_SYSKEYDOWN)
            break;
        if (ctrl && !shift && !alt && wParam == 'A' && m_form == PinForm::Full
            && m_readState == ReadState::Ready && !m_lines.isEmpty()) {
            selectAllText();
            return 0;
        }
        if (ctrl)
            break;
        if (wParam == VK_TAB && !shift && hasOtherSide()) { // the original under its translation, and back
            showOtherSide();
            return 0;
        }
        if (wParam == 'T' && shift && !ctrl && !alt && m_form == PinForm::Full) {
            if (hasOtherSide())
                showOtherSide();
            else if (m_host.translate)
                m_host.translate(this);
            return 0;
        }
        const int step = shift ? 10 : 1;
        switch (wParam) {
        case VK_LEFT:
            moveTo(m_origin + QPoint(-step, 0));
            return 0;
        case VK_RIGHT:
            moveTo(m_origin + QPoint(step, 0));
            return 0;
        case VK_UP:
            moveTo(m_origin + QPoint(0, -step));
            return 0;
        case VK_DOWN:
            moveTo(m_origin + QPoint(0, step));
            return 0;
        case VK_PRIOR:
            if (m_form == PinForm::Full && canScroll()) {
                const QSize view = pictureRect().size();
                if ((shift && canScrollX()) || !canScrollY())
                    scrollBy(QPoint(-std::max(1, static_cast<int>(std::lround(view.width() * 0.85))), 0));
                else
                    scrollBy(QPoint(0, -std::max(1, static_cast<int>(std::lround(view.height() * 0.85)))));
                return 0;
            }
            break;
        case VK_NEXT:
            if (m_form == PinForm::Full && canScroll()) {
                const QSize view = pictureRect().size();
                if ((shift && canScrollX()) || !canScrollY())
                    scrollBy(QPoint(std::max(1, static_cast<int>(std::lround(view.width() * 0.85))), 0));
                else
                    scrollBy(QPoint(0, std::max(1, static_cast<int>(std::lround(view.height() * 0.85)))));
                return 0;
            }
            break;
        case VK_HOME:
            if (m_form == PinForm::Full && canScroll()) {
                if ((shift && canScrollX()) || !canScrollY())
                    scrollTo(QPoint(0, m_scroll.y()));
                else
                    scrollTo(QPoint(m_scroll.x(), 0));
                return 0;
            }
            break;
        case VK_END:
            if (m_form == PinForm::Full && canScroll()) {
                const QPoint most = maxScroll();
                if ((shift && canScrollX()) || !canScrollY())
                    scrollTo(QPoint(most.x(), m_scroll.y()));
                else
                    scrollTo(QPoint(m_scroll.x(), most.y()));
                return 0;
            }
            break;
        case VK_OEM_PLUS:
        case VK_ADD:
            if (m_form == PinForm::Full)
                setZoom(nextZoom(m_zoom, 1, maxAllowedZoom(), minZoom()), pictureRect().center());
            return 0;
        case VK_OEM_MINUS:
        case VK_SUBTRACT:
            if (m_form == PinForm::Full)
                setZoom(nextZoom(m_zoom, -1, maxAllowedZoom(), minZoom()), pictureRect().center());
            return 0;
        default:
            break;
        }
        break;
    }
    case WM_CONTEXTMENU: {
        POINT at {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (at.x == -1 && at.y == -1) { // the menu key: by the picture's top left
            const QRect picture = pictureRect();
            at = {picture.x() + 8, picture.y() + 8};
        }
        if (m_host.menu)
            m_host.menu(this, at);
        return 0;
    }
    case WM_DPICHANGED:
        // Onto a monitor at another scale: the picture keeps its pixels and
        // its place, the border and shadow follow; not the system's rectangle.
        m_dpi = std::max<UINT>(96, HIWORD(wParam));
        updateViewportBase(pictureRect().center());
        clampScroll();
        updateFrame();
        render();
        return 0;
    case WM_NCDESTROY: {
        m_hintPill.destroy();
        m_textPill.destroy();
        m_translateBar.destroy();
        m_translateTip.destroy();
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        m_hwnd = nullptr;
        *m_alive = false;
        cancelPendingScan();
        if (m_encode) {
            m_encode->cancelled = true;
            m_encode.reset();
        }
        if (m_host.closing)
            m_host.closing(this);
        releasePixels(); // at once: the memory goes back now
        if (m_host.closed)
            m_host.closed(this);
        return ::DefWindowProcW(hwnd, message, wParam, lParam);
    }
    default:
        break;
    }
    return ::DefWindowProcW(hwnd, message, wParam, lParam);
}

} // namespace ws::capture
