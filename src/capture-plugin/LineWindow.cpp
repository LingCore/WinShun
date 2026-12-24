#include "LineWindow.h"

#include "Phosphor.h"

#include <QCoreApplication>
#include <QDir>
#include <QEasingCurve>
#include <QFontMetricsF>
#include <QImageReader>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>

#include <shlobj.h>
#include <shobjidl.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <thread>

using namespace Qt::StringLiterals;

namespace ws::captureplugin {

namespace line = capture::line;

namespace {

constexpr wchar_t kClassName[] = L"WinShun.Clothesline";
constexpr qint64 kDownMs = 200; // sliding down
constexpr qint64 kUpMs = 140; // and back up
constexpr qint64 kMoveMs = 180; // the cards making room
constexpr qint64 kArriveMs = 680; // a new card's drop and swing
constexpr qint64 kNudgeMs = 410; // a copied card's
constexpr qint64 kLeaveMs = 140; // a card taken down fading
constexpr qint64 kCopiedMs = 1200; // 已复制 under a card

double outCubic(double t)
{
    t = std::clamp(t, 0.0, 1.0);
    return 1 - std::pow(1 - t, 3);
}

double inOutSine(double t)
{
    t = std::clamp(t, 0.0, 1.0);
    return 0.5 - std::cos(t * 3.14159265358979323846) / 2;
}

double between(double from, double to, double t)
{
    return from + (to - from) * t;
}

// Windows' own curve for what comes in (0, 0, 0, 1), and one that starts at once for what goes.
const QEasingCurve& curve(bool down)
{
    static const QEasingCurve in = [] {
        QEasingCurve c(QEasingCurve::BezierSpline);
        c.addCubicBezierSegment({0, 0}, {0, 1}, {1, 1});
        return c;
    }();
    static const QEasingCurve out = [] {
        QEasingCurve c(QEasingCurve::BezierSpline);
        c.addCubicBezierSegment({0.3, 0}, {1, 1}, {1, 1});
        return c;
    }();
    return down ? in : out;
}

// The alpha of `image` blurred by a box of `radius`, three times: near enough a Gaussian.
void blurAlpha(QImage& image, int radius)
{
    if (radius < 1)
        return;
    const int w = image.width();
    const int h = image.height();
    std::vector<int> line(std::size_t(std::max(w, h)));
    std::vector<uchar> alpha(std::size_t(w) * h);
    for (int y = 0; y < h; ++y) {
        const QRgb* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = 0; x < w; ++x)
            alpha[std::size_t(y) * w + x] = uchar(qAlpha(row[x]));
    }
    const auto pass = [&](int count, int stride, uchar* data) {
        int sum = 0;
        for (int i = -radius; i <= radius; ++i)
            sum += data[std::clamp(i, 0, count - 1) * stride];
        for (int i = 0; i < count; ++i) {
            line[std::size_t(i)] = sum / (2 * radius + 1);
            sum += data[std::min(count - 1, i + radius + 1) * stride] - data[std::max(0, i - radius) * stride];
        }
        for (int i = 0; i < count; ++i)
            data[i * stride] = uchar(line[std::size_t(i)]);
    };
    for (int round = 0; round < 3; ++round) {
        for (int y = 0; y < h; ++y)
            pass(w, 1, alpha.data() + std::size_t(y) * w);
        for (int x = 0; x < w; ++x)
            pass(h, w, alpha.data() + x);
    }
    for (int y = 0; y < h; ++y) {
        QRgb* row = reinterpret_cast<QRgb*>(image.scanLine(y));
        for (int x = 0; x < w; ++x)
            row[x] = qRgba(0, 0, 0, alpha[std::size_t(y) * w + x]); // black: premultiplied as it is
    }
}

} // namespace

void LineWindow::drawIcon(QPainter& painter, const QString& name, const QRectF& box, const QColor& color)
{
    const std::optional<phosphor::Icon> icon = phosphor::forName(name);
    if (!icon)
        return;
    QFont font(icon->family);
    font.setPixelSize(std::max(1, int(std::lround(box.height() * phosphor::kScale))));
    painter.setFont(font);
    painter.setPen(color);
    painter.drawText(box, Qt::AlignCenter | Qt::TextDontClip, icon->text);
}

LineWindow::LineWindow(Hooks hooks, QObject* parent)
    : QObject(parent)
    , m_hooks(std::move(hooks))
{
    m_clock.start();
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &LineWindow::step);
    m_later.setSingleShot(true);
    connect(&m_later, &QTimer::timeout, this, [this] {
        if (visible())
            render(m_clock.elapsed());
    });
    m_zoomRest.setSingleShot(true);
    connect(&m_zoomRest, &QTimer::timeout, this, &LineWindow::zoomNow);
}

void LineWindow::setStyle(line::Style style)
{
    if (style == m_style)
        return;
    m_style = style;
    m_shadows.clear();
    m_hover = -1;
    zoomLater();
    if (visible())
        render(m_clock.elapsed());
}

void LineWindow::setZoom(bool on)
{
    m_zoomOn = on;
    if (!on) {
        m_zoomRest.stop();
        m_zoom.hide();
    }
}

// The pointer came to another card, or left: what was shown larger goes at
// once; the card it is on now is shown once the pointer has rested there
// (sooner when it came from one that was), not while a button is down, the
// card is dragged or the pointer is on its 取下.
void LineWindow::zoomLater()
{
    const bool warm = m_zoom.shown() != 0;
    m_zoomRest.stop();
    m_zoom.hide();
    if (m_zoomOn && m_revealed && m_hover >= 0 && !m_hoverClose && m_pressed < 0 && !m_dragging && !m_sorting)
        m_zoomRest.start(warm ? kZoomNextMs : kZoomRestMs);
}

void LineWindow::zoomNow()
{
    if (!m_zoomOn || !m_revealed || !visible() || m_hover < 0 || m_hover >= int(m_cards.size()) || m_hoverClose || m_pressed >= 0 || m_dragging)
        return;
    const Hung& hung = m_cards[std::size_t(m_hover)];
    if (hung.leftAt >= 0 || !m_hooks.file)
        return;
    const QRect card = cardPixels(hung, hung.x).translated(m_rect.topLeft());
    const QRect picture = line::zoomRect(hung.card.picture, card, m_monitor, m_scale);
    const QString file = picture.isEmpty() ? QString() : m_hooks.file(hung.card.id);
    if (!file.isEmpty())
        m_zoom.show(hung.card.id, file, picture, m_scale);
}

LineWindow::~LineWindow()
{
    m_timer.stop();
    releaseSurface();
    if (m_hwnd) {
        ::SetWindowLongPtrW(m_hwnd, GWLP_USERDATA, 0);
        ::DestroyWindow(m_hwnd);
    }
}

int LineWindow::frameMs(double refreshRate)
{
    return std::max(8, int(std::lround(1000.0 / std::max(1.0, refreshRate))));
}

bool LineWindow::visible() const
{
    return m_hwnd && ::IsWindowVisible(m_hwnd);
}

bool LineWindow::ensureWindow()
{
    if (m_hwnd)
        return true;
    static const bool registered = [] {
        WNDCLASSEXW wc {};
        wc.cbSize = sizeof wc;
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = &LineWindow::proc;
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClassName;
        return ::RegisterClassExW(&wc) != 0;
    }();
    Q_UNUSED(registered);
    // Physical pixels whatever the thread's awareness is at the moment.
    const DPI_AWARENESS_CONTEXT previous = ::SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    m_hwnd = ::CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, kClassName,
        L"Win顺 截图晾衣绳", WS_POPUP, m_rect.x(), m_rect.y(), 1, 1, nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    if (previous)
        ::SetThreadDpiAwarenessContext(previous);
    if (!m_hwnd) {
        qWarning() << "Screen capture: no clothesline window, error" << ::GetLastError();
        return false;
    }
    m_input = false;
    ::SetWindowLongPtrW(m_hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    return true;
}

bool LineWindow::ensureSurface()
{
    if (m_dc && m_canvas.size() == m_rect.size())
        return true;
    releaseSurface();
    if (m_rect.isEmpty())
        return false;
    BITMAPINFO info {};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), m_rect.width(), -m_rect.height(), 1, 32, BI_RGB};
    void* bits = nullptr;
    const HDC screen = ::GetDC(nullptr);
    m_bitmap = ::CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    m_dc = ::CreateCompatibleDC(screen);
    ::ReleaseDC(nullptr, screen);
    if (!m_bitmap || !m_dc || !bits) {
        releaseSurface();
        return false;
    }
    m_oldBitmap = ::SelectObject(m_dc, m_bitmap);
    m_canvas = QImage(static_cast<uchar*>(bits), m_rect.width(), m_rect.height(), m_rect.width() * 4, QImage::Format_ARGB32_Premultiplied);
    return true;
}

void LineWindow::releaseSurface()
{
    m_canvas = {};
    if (m_dc) {
        if (m_oldBitmap)
            ::SelectObject(m_dc, m_oldBitmap);
        ::DeleteDC(m_dc);
    }
    if (m_bitmap)
        ::DeleteObject(m_bitmap);
    m_dc = nullptr;
    m_bitmap = nullptr;
    m_oldBitmap = nullptr;
}

void LineWindow::place(const QRect& monitor, double scale, double refreshRate)
{
    m_frameMs = frameMs(refreshRate);
    m_monitor = monitor;
    const QSize size = line::windowPixels(monitor.size(), scale);
    const QRect rect(monitor.x() + (monitor.width() - size.width()) / 2, monitor.y(), size.width(), size.height());
    if (rect == m_rect && qFuzzyCompare(scale, m_scale))
        return;
    if (!qFuzzyCompare(scale, m_scale))
        m_shadows.clear();
    m_places.clear(); // another screen: about its middle
    m_rect = rect;
    m_scale = scale;
    layout(false);
    askThumbs();
    if (visible() && ensureSurface()) {
        ::SetWindowPos(m_hwnd, HWND_TOPMOST, m_rect.x(), m_rect.y(), m_rect.width(), m_rect.height(), SWP_NOACTIVATE);
        render(m_clock.elapsed());
    }
}

void LineWindow::setCards(const QList<Card>& cards, quint64 fresh)
{
    sortEnd(false); // the row changes under a card being moved: back where it was first
    const qint64 now = m_clock.elapsed();
    // One taken down while the line is down, the rest as they were: they keep
    // to the places there were and the next comes under the pointer
    // (line::centresWithout), until the line has gone up. Anything else that
    // changes how many hang puts them about the middle again.
    if (m_revealed && visible() && m_cards.size() == std::size_t(cards.size()) + 1) {
        QList<double> places;
        int taken = -1;
        for (std::size_t i = 0; i < m_cards.size(); ++i) {
            places.append(m_cards[i].x);
            const qsizetype at = qsizetype(i) - (taken >= 0 ? 1 : 0);
            if (at < cards.size() && cards[at].id == m_cards[i].card.id)
                continue;
            taken = taken < 0 ? int(i) : int(m_cards.size()); // a second one that differs: not this case
        }
        m_places = taken >= 0 && taken < int(m_cards.size()) ? line::centresWithout(places, taken) : QList<double>();
    } else if (m_places.size() != cards.size()) {
        m_places.clear();
    }
    std::vector<Hung> next;
    next.reserve(std::size_t(cards.size()));
    for (const Card& card : cards) {
        const auto old = std::ranges::find(m_cards, card.id, [](const Hung& hung) { return hung.card.id; });
        Hung hung;
        if (old != m_cards.end()) {
            const bool changed = old->card.thumb != card.thumb || old->card.picture != card.picture;
            hung = std::move(*old);
            if (changed) {
                hung.thumb = {};
                hung.asked = {};
            }
            if (card.id == fresh && hung.arrivedAt < 0)
                hung.nudgedAt = now;
        } else {
            hung.x = -1; // placed by layout, not moved there
            if (card.id == fresh)
                hung.arrivedAt = now;
        }
        hung.card = card;
        next.push_back(std::move(hung));
    }
    m_cards = std::move(next);
    m_hover = -1;
    m_pressed = -1;
    zoomLater();
    layout(visible());
    askThumbs();
    if (visible()) {
        render(now);
        schedule();
    }
}

// Where each card hangs now that this many do: those already there move over.
QList<double> LineWindow::places() const
{
    return !m_places.isEmpty() && m_places.size() == qsizetype(m_cards.size())
        ? m_places
        : line::centres(int(m_cards.size()), m_rect.width() / m_scale, m_near ? std::optional(*m_near / m_scale) : std::nullopt);
}

void LineWindow::setNear(std::optional<int> x)
{
    if (std::exchange(m_near, x) == x)
        return;
    m_places.clear();
    layout(visible());
}

double LineWindow::shownX(const Hung& hung, qint64 now) const
{
    return hung.movedAt >= 0 && now - hung.movedAt < kMoveMs
        ? between(hung.fromX, hung.x, outCubic(double(now - hung.movedAt) / double(kMoveMs)))
        : hung.x;
}

void LineWindow::layout(bool animate)
{
    const qint64 now = m_clock.elapsed();
    const QList<double> xs = places();
    for (std::size_t i = 0; i < m_cards.size(); ++i) {
        Hung& hung = m_cards[i];
        const double to = xs[qsizetype(i)];
        if (!animate || hung.x < 0) {
            hung.movedAt = -1;
        } else if (!qFuzzyCompare(hung.x + 1, to + 1)) {
            hung.fromX = shownX(hung, now); // from where it is, on its way or not
            hung.movedAt = now;
        } // else where it is going already: a move under way goes on
        hung.x = to;
    }
}

// The thumbnails at the pixels the cards show them, read and scaled off this thread.
void LineWindow::askThumbs()
{
    for (Hung& hung : m_cards) {
        const QSize want = line::thumbPixels(hung.card.picture, m_scale);
        if (want.isEmpty() || hung.thumb.size() == want || hung.asked == want)
            continue;
        hung.asked = want;
        QPointer<LineWindow> self(this);
        std::thread([self, id = hung.card.id, file = hung.card.thumb, want] {
            QImage image;
            try {
                QImageReader reader(file, "png");
                reader.setAllocationLimit(256);
                image = reader.read();
                if (!image.isNull() && image.size() != want)
                    image = image.scaled(want, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
                image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            } catch (...) {
                image = {};
            }
            QMetaObject::invokeMethod(qApp, [self, id, file, want, image = std::move(image)] {
                if (!self)
                    return;
                const auto hung = std::ranges::find(self->m_cards, id, [](const Hung& h) { return h.card.id; });
                if (hung == self->m_cards.end() || hung->asked != want || hung->card.thumb != file)
                    return;
                hung->thumb = image;
                if (self->visible())
                    self->render(self->m_clock.elapsed());
            }, Qt::QueuedConnection);
        }).detach();
    }
}

void LineWindow::setLeaving(quint64 id)
{
    const auto hung = std::ranges::find(m_cards, id, [](const Hung& h) { return h.card.id; });
    if (hung == m_cards.end() || hung->leftAt >= 0)
        return;
    hung->leftAt = m_clock.elapsed();
    schedule();
}

void LineWindow::sayCopied(quint64 id)
{
    const auto hung = std::ranges::find(m_cards, id, [](const Hung& h) { return h.card.id; });
    if (hung == m_cards.end())
        return;
    const qint64 now = m_clock.elapsed();
    hung->copiedUntil = now + kCopiedMs;
    if (hung->arrivedAt < 0)
        hung->nudgedAt = now;
    m_later.start(int(kCopiedMs) + 20);
    if (visible())
        render(now);
    schedule();
}

double LineWindow::slide(qint64 now) const
{
    const double to = m_revealed ? 1 : 0;
    if (m_slidAt < 0)
        return to;
    const double t = double(now - m_slidAt) / double(m_revealed ? kDownMs : kUpMs);
    if (t >= 1)
        return to;
    return between(m_slidFrom, to, curve(m_revealed).valueForProgress(std::max(0.0, t)));
}

void LineWindow::setRevealed(bool revealed)
{
    if (revealed == m_revealed)
        return;
    const qint64 now = m_clock.elapsed();
    m_slidFrom = visible() ? slide(now) : 0;
    m_revealed = revealed;
    m_slidAt = now;
    if (!revealed)
        zoomLater(); // going up: its larger picture with it
    if (revealed) {
        if (!ensureWindow() || !ensureSurface())
            return;
        if (m_hooks.look)
            m_look = m_hooks.look();
        m_shadows.clear(); // the look may be another
        if (!m_places.isEmpty()) { // coming down anew: about the middle, not where taking one down left them
            m_places.clear();
            layout(false);
        }
        askThumbs();
        ::SetWindowPos(m_hwnd, HWND_TOPMOST, m_rect.x(), m_rect.y(), m_rect.width(), m_rect.height(), SWP_NOACTIVATE);
        render(now); // its first picture before it is on the screen
        ::ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
    }
    schedule();
}

void LineWindow::hideNow()
{
    sortEnd(false);
    m_timer.stop();
    m_revealed = false;
    m_slidAt = -1;
    m_hover = -1;
    m_pressed = -1;
    zoomLater();
    if (m_hwnd)
        ::ShowWindow(m_hwnd, SW_HIDE);
    releaseSurface();
}

void LineWindow::setInput(bool on)
{
    if (!m_hwnd || m_input == on)
        return;
    m_input = on;
    const LONG_PTR style = ::GetWindowLongPtrW(m_hwnd, GWL_EXSTYLE);
    ::SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, on ? style & ~LONG_PTR(WS_EX_TRANSPARENT) : style | WS_EX_TRANSPARENT);
    // The pointer came to rest on a card before the window took the mouse:
    // no move comes to say so, and the card would look untouched (and never
    // show larger) until the mouse stirred. Where it is, looked at here.
    if (POINT pointer {}; on && ::GetCursorPos(&pointer))
        hoverAt(QPoint(pointer.x, pointer.y) - m_rect.topLeft());
    if (!on && m_hover >= 0) {
        m_hover = -1;
        m_hoverClose = false;
        zoomLater();
        if (visible())
            render(m_clock.elapsed());
    }
}

bool LineWindow::moving(qint64 now) const
{
    if (m_slidAt >= 0 && now - m_slidAt < (m_revealed ? kDownMs : kUpMs))
        return true;
    return std::ranges::any_of(m_cards, [now](const Hung& hung) {
        return (hung.arrivedAt >= 0 && now - hung.arrivedAt < kArriveMs) || (hung.nudgedAt >= 0 && now - hung.nudgedAt < kNudgeMs)
            || (hung.movedAt >= 0 && now - hung.movedAt < kMoveMs) || (hung.leftAt >= 0 && now - hung.leftAt < kLeaveMs);
    });
}

void LineWindow::schedule()
{
    if (visible() && !m_timer.isActive() && (m_slidAt >= 0 || moving(m_clock.elapsed())))
        m_timer.start(m_frameMs);
}

void LineWindow::step()
{
    const qint64 now = m_clock.elapsed();
    if (!visible()) {
        m_timer.stop();
        return;
    }
    render(now);
    if (moving(now))
        return;
    m_timer.stop();
    m_slidAt = -1;
    for (Hung& hung : m_cards) {
        hung.arrivedAt = -1;
        hung.nudgedAt = -1;
        hung.movedAt = -1;
    }
    if (!m_revealed) { // slid up: off the screen, its picture let go of
        ::ShowWindow(m_hwnd, SW_HIDE);
        releaseSurface();
        if (m_hooks.hidden)
            m_hooks.hidden();
    } else {
        render(now); // at rest: every card exactly in its place
    }
}

LineWindow::Pose LineWindow::pose(const Hung& hung, qint64 now) const
{
    Pose pose;
    if (hung.arrivedAt >= 0) {
        const double e = double(now - hung.arrivedAt);
        if (e < 200)
            pose.drop = -36 * (1 - outCubic(e / 200));
        if (e < 260)
            pose.swing = between(9, -5, inOutSine(e / 260));
        else if (e < 480)
            pose.swing = between(-5, 2.5, inOutSine((e - 260) / 220));
        else if (e < kArriveMs)
            pose.swing = between(2.5, 0, inOutSine((e - 480) / 200));
    } else if (hung.nudgedAt >= 0) {
        const double e = double(now - hung.nudgedAt);
        if (e < 90)
            pose.swing = 3 * outCubic(e / 90);
        else if (e < 260)
            pose.swing = between(3, -1.5, inOutSine((e - 90) / 170));
        else if (e < kNudgeMs)
            pose.swing = between(-1.5, 0, inOutSine((e - 260) / 150));
    }
    if (hung.leftAt >= 0)
        pose.opacity = std::clamp(1 - double(now - hung.leftAt) / double(kLeaveMs), 0.0, 1.0);
    return pose;
}

QRect LineWindow::cardPixels(const Hung& hung, double x) const
{
    const QRectF card = line::cardRect(x, m_rect.width() / m_scale, line::cardSize(hung.card.picture, m_scale, m_style), m_style);
    return {int(std::lround(card.x() * m_scale)), int(std::lround(card.y() * m_scale)), int(std::lround(card.width() * m_scale)),
        int(std::lround(card.height() * m_scale))};
}

QRect LineWindow::closePixels(const QRect& card) const
{
    const int size = int(std::lround(20 * m_scale));
    const int inset = int(std::lround(4 * m_scale));
    return {card.right() + 1 - inset - size, card.top() + inset, size, size};
}

std::vector<QRect> LineWindow::cardRects() const
{
    std::vector<QRect> result;
    const int above = int(std::lround((line::fit(m_style).below + line::fit(m_style).clipAbove) * m_scale));
    for (const Hung& hung : m_cards) {
        if (hung.leftAt >= 0)
            continue;
        QRect card = cardPixels(hung, hung.x);
        card.setTop(card.top() - above); // the clip is the card's too
        result.push_back(card.translated(m_rect.topLeft()));
    }
    return result;
}

int LineWindow::cardAt(QPoint at) const
{
    const int above = int(std::lround((line::fit(m_style).below + line::fit(m_style).clipAbove) * m_scale));
    const auto on = [&](int i) {
        const Hung& hung = m_cards[std::size_t(i)];
        return hung.leftAt < 0 && cardPixels(hung, hung.x).adjusted(0, -above, 0, 0).contains(at);
    };
    if (m_hover >= 0 && m_hover < int(m_cards.size()) && on(m_hover))
        return m_hover; // the one on top where two overlap
    for (int i = int(m_cards.size()) - 1; i >= 0; --i) {
        if (on(i))
            return i;
    }
    return -1;
}

// A card's shadow: soft and close under it, a little more of it under the pointer.
const QImage& LineWindow::shadow(QSize card, bool lifted)
{
    const quint64 key = (quint64(card.width()) << 33) | (quint64(card.height()) << 1) | quint64(lifted);
    const auto found = m_shadows.constFind(key);
    if (found != m_shadows.constEnd())
        return *found;
    const bool glass = m_style == line::Style::Glass;
    const int margin = int(std::lround((glass ? (lifted ? 28 : 20) : (lifted ? 20 : 14)) * m_scale));
    QImage image(card + QSize(2 * margin, 2 * margin), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0, 0, 0, glass ? (lifted ? 82 : 54) : (lifted ? 96 : 72)));
        const double radius = (glass ? 7 : 3) * m_scale;
        painter.drawRoundedRect(QRect(QPoint(margin, margin), card), radius, radius);
    }
    blurAlpha(image, std::max(1, margin / 3));
    return *m_shadows.insert(key, image);
}

// 玻璃丝: a clear thread, hardly there, a light upper edge and a dark lower
// one so it shows on white and on black, fading out towards the screen's
// edges. 麻绳: tan, a few turns of its strands, a light upper edge.
void LineWindow::drawRope(QPainter& painter, double logicalWidth) const
{
    const double s = m_scale;
    const double width = logicalWidth * s;
    const double top = line::ropeY(0, logicalWidth) * s;
    const double low = line::ropeY(logicalWidth / 2, logicalWidth) * s;
    QPainterPath path;
    path.moveTo(-20 * s, top);
    path.quadTo(width / 2.0, 2 * low - top, width + 20 * s, top);
    painter.setBrush(Qt::NoBrush);
    const auto strand = [&](double lift, QPen pen) {
        pen.setCapStyle(Qt::FlatCap);
        painter.save();
        painter.translate(0, lift * s);
        painter.setPen(pen);
        painter.drawPath(path);
        painter.restore();
    };
    if (m_style == line::Style::Glass) {
        const auto fading = [&](QColor color) {
            QLinearGradient across(0, 0, width, 0);
            QColor none = color;
            none.setAlpha(0);
            across.setColorAt(0, none);
            across.setColorAt(0.14, color);
            across.setColorAt(0.86, color);
            across.setColorAt(1, none);
            return QBrush(across);
        };
        // No stroke under a pixel and a half wide: a hair of a line this near
        // level is all steps where it crosses from one row of pixels to the next.
        const auto wide = [s](double logical) { return std::max(1.5, logical * s); };
        strand(1.0, QPen(fading(QColor(0, 0, 0, 46)), wide(1.6)));
        strand(0, QPen(fading(QColor(255, 255, 255, 70)), wide(2.6)));
        strand(-0.2, QPen(fading(QColor(255, 255, 255, 190)), wide(1.3)));
        return;
    }
    strand(1, QPen(QColor(0, 0, 0, 56), 3 * s));
    strand(0, QPen(QColor(0xB8, 0x93, 0x5A), 3 * s));
    QPen turns(QColor(0x8A, 0x6A, 0x3B, 60), 3 * s);
    turns.setDashPattern({1.5 / 3, 8.5 / 3}); // in pen widths
    strand(0, turns);
    strand(-0.7, QPen(QColor(0xEB, 0xD6, 0xAC, 120), std::max(1.5, 1.2 * s)));
}

// What holds a card to the rope, over the rope and the card's top: the
// accent for a kept one. 玻璃丝: a small flat white clip. 麻绳木夹: a wooden
// peg, its two halves lit from the left, the wire spring across it.
void LineWindow::drawClip(QPainter& painter, const QRect& card, bool kept) const
{
    const double s = m_scale;
    const line::Fit fit = line::fit(m_style);
    const QRectF clip(card.x() + card.width() / 2.0 - fit.clipWidth * s / 2, card.top() - (fit.below + fit.clipAbove) * s, fit.clipWidth * s,
        fit.clipHeight * s);
    if (m_style == line::Style::Glass) {
        const double hair = std::max(1.0, s) / 2;
        painter.setPen(kept ? QPen(Qt::NoPen) : QPen(QColor(0, 0, 0, 51), hair));
        painter.setBrush(kept ? m_look.accent : QColor(255, 255, 255, 224));
        painter.drawRoundedRect(clip, 3 * s, 3 * s);
        return;
    }
    const auto peg = [&](const QRectF& r) { // straight down, then drawn in towards its tip
        QPainterPath path;
        path.moveTo(r.left(), r.top());
        path.lineTo(r.right(), r.top());
        path.lineTo(r.right(), r.top() + r.height() * 0.78);
        path.lineTo(r.left() + r.width() * 0.72, r.bottom());
        path.lineTo(r.left() + r.width() * 0.28, r.bottom());
        path.lineTo(r.left(), r.top() + r.height() * 0.78);
        path.closeSubpath();
        return path;
    };
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 64));
    painter.drawPath(peg(clip.translated(0, s)));
    const QColor wood = kept ? m_look.accent : QColor(0xDD, 0xB6, 0x78);
    QLinearGradient across(clip.left(), 0, clip.right(), 0);
    across.setColorAt(0, kept ? wood.lighter(128) : QColor(0xE9, 0xCB, 0x96));
    across.setColorAt(0.30, wood);
    across.setColorAt(0.455, wood);
    across.setColorAt(0.46, kept ? wood.darker(154) : QColor(0xA8, 0x7C, 0x42));
    across.setColorAt(0.54, kept ? wood.darker(154) : QColor(0xA8, 0x7C, 0x42));
    across.setColorAt(0.545, wood);
    across.setColorAt(0.75, wood);
    across.setColorAt(1, kept ? wood.darker(118) : QColor(0xC7, 0x9C, 0x5C));
    painter.setBrush(across);
    painter.drawPath(peg(clip));
    const QRectF spring(clip.left() - s, clip.top() + 8 * s, clip.width() + 2 * s, 3 * s);
    QLinearGradient down(0, spring.top(), 0, spring.bottom());
    down.setColorAt(0, QColor(0xD5, 0xD9, 0xDE));
    down.setColorAt(0.55, QColor(0x8B, 0x90, 0x97));
    down.setColorAt(1, QColor(0x8B, 0x90, 0x97));
    painter.setBrush(down);
    painter.drawRoundedRect(spring, 1.5 * s, 1.5 * s);
}

void LineWindow::render(qint64 now)
{
    if (!m_hwnd || !ensureSurface())
        return;
    const double s = m_scale;
    const int width = m_canvas.width();
    const int edge = std::max(1, int(std::lround(s)));
    m_canvas.fill(Qt::transparent);
    QPainter painter(&m_canvas);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform | QPainter::TextAntialiasing);
    painter.translate(0, -std::lround((1 - slide(now)) * m_canvas.height()));

    const double logicalWidth = width / s;
    const double low = line::ropeY(logicalWidth / 2, logicalWidth) * s;
    drawRope(painter, logicalWidth);
    const bool glass = m_style == line::Style::Glass;
    // 玻璃丝's captions and 取下 are a dark veil with white words on whatever is under them, as over a film.
    const QColor veil(24, 24, 24, 184);

    QFont words(m_look.font);
    words.setPixelSize(std::max(1, int(std::lround(m_look.textSize * s))));
    const auto chip = [&](const QRectF& box) { // a caption's box: the card's fill, the grey edge
        if (glass) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(veil);
            painter.drawRoundedRect(box, box.height() / 2, box.height() / 2);
            return;
        }
        painter.setPen(Qt::NoPen);
        painter.setBrush(m_look.card);
        painter.drawRoundedRect(box, m_look.chipRadius * s, m_look.chipRadius * s);
        painter.setPen(QPen(m_look.edge, edge));
        painter.setBrush(Qt::NoBrush);
        const double half = edge / 2.0;
        painter.drawRoundedRect(box.adjusted(half, half, -half, -half), m_look.chipRadius * s - half, m_look.chipRadius * s - half);
    };

    if (m_cards.empty()) { // brought down from the tray menu with nothing on it yet
        const QString hint = tr("截图时点工具条上的衣架按钮，图就挂在这里");
        const double textWidth = std::ceil(QFontMetricsF(words).horizontalAdvance(hint));
        const QRectF box(std::round((width - textWidth) / 2 - 12 * s), std::round(low + 16 * s), textWidth + 24 * s, std::round(32 * s));
        chip(box);
        painter.setFont(words);
        painter.setPen(glass ? QColor(Qt::white) : m_look.subtext);
        painter.drawText(box, Qt::AlignCenter, hint);
    }

    const auto draw = [&](int index) {
        const Hung& hung = m_cards[std::size_t(index)];
        const Pose pose = this->pose(hung, now);
        if (pose.opacity <= 0)
            return;
        const bool held = m_sorting && index == m_pressed; // with the pointer, lifted as one under it is
        const QRect card = cardPixels(hung, held ? m_sortX : shownX(hung, now));
        const bool hovered = index == m_hover && hung.leftAt < 0 && !m_dragging;
        painter.save();
        painter.setOpacity(pose.opacity * (m_dragging && index == m_pressed ? 0.5 : 1.0));
        if (pose.drop != 0)
            painter.translate(0, std::lround(pose.drop * s));
        if (pose.swing != 0) { // about where the clip holds the rope
            const QPointF pivot(card.x() + card.width() / 2.0, card.top() - line::fit(m_style).below * s);
            painter.translate(pivot);
            painter.rotate(pose.swing);
            painter.translate(-pivot);
        }
        const QImage& under = shadow(card.size(), hovered);
        const int margin = (under.width() - card.width()) / 2;
        painter.drawImage(card.topLeft() - QPoint(margin, margin) + QPoint(0, int(std::lround((glass ? (hovered ? 10 : 6) : (hovered ? 6 : 4)) * s))), under);

        const double half = edge / 2.0;
        if (glass) {
            // The picture bare, its corners rounded; a hair of grey round it, outside, tells white from white.
            const double radius = 7 * s;
            painter.setPen(QPen(QColor(128, 128, 128, hovered ? 115 : 66), edge));
            painter.setBrush(m_look.card);
            painter.drawRoundedRect(QRectF(card).adjusted(-half, -half, half, half), radius + half, radius + half);
            if (!hung.thumb.isNull()) {
                QPainterPath round;
                round.addRoundedRect(card, radius, radius);
                painter.save();
                painter.setClipPath(round, Qt::IntersectClip);
                painter.drawImage(QPoint(card.x() + (card.width() - hung.thumb.width()) / 2, card.y() + (card.height() - hung.thumb.height()) / 2),
                    hung.thumb);
                painter.restore();
            }
        } else {
            // A print: the paper's white border, its corners hardly rounded.
            const double radius = 3 * s;
            QColor rim = m_look.edge;
            if (!hovered)
                rim.setAlphaF(rim.alphaF() * 0.7f);
            painter.setPen(Qt::NoPen);
            painter.setBrush(m_look.card);
            painter.drawRoundedRect(card, radius, radius);
            painter.setPen(QPen(rim, edge));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(card).adjusted(half, half, -half, -half), radius - half, radius - half);
            if (!hung.thumb.isNull()) // in the middle on a whole pixel: its own pixels, one for one, while it hangs still
                painter.drawImage(QPoint(card.x() + (card.width() - hung.thumb.width()) / 2, card.y() + (card.height() - hung.thumb.height()) / 2),
                    hung.thumb);
        }
        drawClip(painter, card, hung.card.kept);

        if (hovered && !held) { // 取下
            const QRectF button = closePixels(card);
            painter.setPen(m_hoverClose || glass ? QPen(Qt::NoPen) : QPen(m_look.edge, edge));
            painter.setBrush(m_hoverClose ? m_look.danger : glass ? veil : m_look.card);
            painter.drawEllipse(button.adjusted(half, half, -half, -half));
            const double icon = 12 * s;
            drawIcon(painter, u"x"_s, QRectF(button.center().x() - icon / 2, button.center().y() - icon / 2, icon, icon),
                m_hoverClose || glass ? QColor(Qt::white) : m_look.text);
        }

        painter.restore();

        // Under the card: 已复制, or its size and when it was taken. Not swung with
        // the card: words turned a degree or two land on other pixels every frame
        // and tremble. It stays where the card hangs at rest.
        const bool copied = hung.copiedUntil >= 0 && now < hung.copiedUntil;
        if ((hovered || copied) && hung.leftAt < 0 && !m_dragging && !m_sorting) {
            painter.setOpacity(pose.opacity);
            const QString text = copied ? tr("已复制")
                                        : tr("%1 × %2 · %3").arg(hung.card.picture.width()).arg(hung.card.picture.height()).arg(hung.card.when);
            const double icon = copied ? 14 * s : 0;
            const double gap = copied ? 4 * s : 0;
            const double textWidth = std::ceil(QFontMetricsF(words).horizontalAdvance(text));
            const double pad = (glass ? 10 : 8) * s;
            const double boxWidth = textWidth + icon + gap + 2 * pad;
            const QRectF box(std::round(card.x() + (card.width() - boxWidth) / 2), card.bottom() + 1 + std::round(6 * s), boxWidth, std::round(24 * s));
            chip(box);
            if (copied)
                drawIcon(painter, u"check"_s, QRectF(box.x() + pad, box.center().y() - icon / 2, icon, icon), glass ? QColor(0x6C, 0xCB, 0x5F) : m_look.success);
            painter.setFont(words);
            painter.setPen(glass ? QColor(Qt::white) : m_look.text);
            painter.drawText(QRectF(box.x() + pad + icon + gap, box.y(), textWidth, box.height()), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextDontClip, text);
            painter.setOpacity(1);
        }
    };
    for (int i = 0; i < int(m_cards.size()); ++i) {
        if (i != m_hover)
            draw(i);
    }
    if (m_hover >= 0 && m_hover < int(m_cards.size()))
        draw(m_hover); // on top of its neighbours
    painter.end();
    present();
}

void LineWindow::present()
{
    if (!m_hwnd || !m_dc)
        return;
    POINT to {m_rect.x(), m_rect.y()};
    SIZE size {m_rect.width(), m_rect.height()};
    POINT from {0, 0};
    BLENDFUNCTION blend {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    if (!::UpdateLayeredWindow(m_hwnd, nullptr, &to, &size, m_dc, &from, 0, &blend, ULW_ALPHA))
        qWarning() << "Screen capture: the clothesline could not be drawn, error" << ::GetLastError();
    if (m_hooks.frame)
        m_hooks.frame();
}

// Which card the pointer is on, and whether on its 取下.
void LineWindow::hoverAt(QPoint at)
{
    const int hover = cardAt(at);
    const bool close = hover >= 0 && closePixels(cardPixels(m_cards[std::size_t(hover)], m_cards[std::size_t(hover)].x)).contains(at);
    if (hover == m_hover && close == m_hoverClose)
        return;
    m_hover = hover;
    m_hoverClose = close;
    zoomLater();
    if (visible())
        render(m_clock.elapsed());
}

void LineWindow::pointerMoved(QPoint at, bool leftDown)
{
    if (m_sorting) {
        sortTo(at);
        return;
    }
    if (!m_tracking) {
        TRACKMOUSEEVENT track {sizeof track, TME_LEAVE, m_hwnd, 0};
        m_tracking = ::TrackMouseEvent(&track);
    }
    hoverAt(at);
    if (!leftDown || m_pressed < 0 || m_pressed >= int(m_cards.size()) || m_pressedClose || m_dragging)
        return;
    // Moved with the button down: along the rope to another place, or down
    // off it, its file going with the pointer. One that is fading has no place.
    const bool settled = std::ranges::none_of(m_cards, [](const Hung& hung) { return hung.leftAt >= 0; });
    switch (line::pull(m_pressedAt, at, m_scale, settled ? int(m_cards.size()) : 1, false)) {
    case line::Pull::Along:
        sortStart(at);
        break;
    case line::Pull::Out:
        dragOut(m_cards[std::size_t(m_pressed)].card.id);
        break;
    case line::Pull::None:
        break;
    }
}

void LineWindow::sortStart(QPoint at)
{
    m_sorting = true;
    m_sortBefore.clear();
    for (const Hung& hung : m_cards)
        m_sortBefore.push_back(hung.card.id);
    const Hung& held = m_cards[std::size_t(m_pressed)];
    m_sortGrab = m_pressedAt.x() / m_scale - shownX(held, m_clock.elapsed());
    m_hover = m_pressed;
    m_hoverClose = false;
    zoomLater();
    if (m_hooks.dragging)
        m_hooks.dragging(true); // the line stays down, and the window keeps the mouse
    ::SetCapture(m_hwnd);
    sortTo(at);
}

void LineWindow::sortTo(QPoint at)
{
    if (m_pressed < 0 || m_pressed >= int(m_cards.size())) {
        sortEnd(false);
        return;
    }
    if (line::pull(m_pressedAt, at, m_scale, int(m_cards.size()), true) == line::Pull::Out) {
        // Off the rope: the row as it was, and the file with the pointer.
        const int back = sortEnd(false);
        if (back >= 0) {
            m_pressed = back;
            dragOut(m_cards[std::size_t(back)].card.id);
        }
        return;
    }
    const QList<double> spots = places();
    m_sortX = std::clamp(at.x() / m_scale - m_sortGrab, spots.first(), spots.last());
    const int slot = line::slotAt(spots, m_sortX);
    if (slot != m_pressed) { // the others make room
        Hung held = std::move(m_cards[std::size_t(m_pressed)]);
        m_cards.erase(m_cards.begin() + m_pressed);
        m_cards.insert(m_cards.begin() + slot, std::move(held));
        m_pressed = m_hover = slot;
        layout(true);
    }
    render(m_clock.elapsed());
    schedule();
}

int LineWindow::sortEnd(bool keep)
{
    if (!std::exchange(m_sorting, false))
        return -1;
    if (::GetCapture() == m_hwnd)
        ::ReleaseCapture();
    const qint64 now = m_clock.elapsed();
    const quint64 id = m_pressed >= 0 && m_pressed < int(m_cards.size()) ? m_cards[std::size_t(m_pressed)].card.id : 0;
    if (!keep) {
        std::ranges::stable_sort(m_cards, {}, [this](const Hung& hung) {
            return std::ranges::find(m_sortBefore, hung.card.id) - m_sortBefore.begin();
        });
        layout(true);
    }
    const auto held = std::ranges::find(m_cards, id, [](const Hung& hung) { return hung.card.id; });
    const int index = held == m_cards.end() ? -1 : int(held - m_cards.begin());
    bool moved = false;
    if (index >= 0) { // from where the pointer left it into its place
        held->fromX = m_sortX;
        held->movedAt = now;
        moved = keep && std::size_t(index) < m_sortBefore.size() && m_sortBefore[std::size_t(index)] != id;
    }
    m_sortBefore.clear();
    m_pressed = -1;
    m_hover = keep ? index : -1;
    if (m_hooks.dragging)
        m_hooks.dragging(false);
    if (visible()) {
        render(now);
        schedule();
    }
    if (moved && m_hooks.move)
        m_hooks.move(id, index); // last: the cards are set anew from it
    return index;
}

// The picture's file as Explorer would hand it over: a chat, a document, an
// upload box or a folder takes it as a file. Copied only, never moved: it
// stays on the line.
void LineWindow::dragOut(quint64 id)
{
    const QString file = m_hooks.file ? QDir::toNativeSeparators(m_hooks.file(id)) : QString();
    if (file.isEmpty())
        return;
    Microsoft::WRL::ComPtr<IShellItem> item;
    Microsoft::WRL::ComPtr<IDataObject> data;
    if (FAILED(::SHCreateItemFromParsingName(reinterpret_cast<const wchar_t*>(file.utf16()), nullptr, IID_PPV_ARGS(&item)))
        || FAILED(item->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data)))) {
        qWarning() << "Screen capture: the picture's file could not be handed to a drag";
        return;
    }
    m_dragging = true;
    zoomLater();
    if (m_hooks.dragging)
        m_hooks.dragging(true);
    render(m_clock.elapsed());
    DWORD effect = DROPEFFECT_NONE;
    ::SHDoDragDrop(m_hwnd, data.Get(), nullptr, DROPEFFECT_COPY, &effect); // until the button is let go
    m_dragging = false;
    m_pressed = -1;
    m_hover = -1;
    if (m_hooks.dragging)
        m_hooks.dragging(false);
    if (visible())
        render(m_clock.elapsed());
}

LRESULT CALLBACK LineWindow::proc(HWND hwnd, UINT message, WPARAM w, LPARAM l)
{
    auto* self = reinterpret_cast<LineWindow*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return self ? self->handle(message, w, l) : ::DefWindowProcW(hwnd, message, w, l);
}

LRESULT LineWindow::handle(UINT message, WPARAM w, LPARAM l)
{
    const QPoint at(GET_X_LPARAM(l), GET_Y_LPARAM(l));
    // What a hook does may change the cards: the card's number is taken first, the hook called last.
    const auto idAt = [&](int index) { return index >= 0 && index < int(m_cards.size()) ? m_cards[std::size_t(index)].card.id : quint64(0); };
    switch (message) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_MOUSEMOVE:
        pointerMoved(at, (w & MK_LBUTTON) != 0);
        return 0;
    case WM_MOUSELEAVE:
        m_tracking = false;
        if (m_hover >= 0 && !m_dragging && !m_sorting) {
            m_hover = -1;
            m_hoverClose = false;
            zoomLater();
            if (visible())
                render(m_clock.elapsed());
        }
        return 0;
    case WM_RBUTTONDOWN: // its menu is coming: nothing over it
        m_zoomRest.stop();
        m_zoom.hide();
        return 0;
    case WM_LBUTTONDOWN:
        m_pressed = cardAt(at);
        m_pressedAt = at;
        zoomLater(); // the card is being taken: its larger picture is in the way, until the pointer comes to it anew
        m_pressedClose = m_pressed >= 0 && closePixels(cardPixels(m_cards[std::size_t(m_pressed)], m_cards[std::size_t(m_pressed)].x)).contains(at);
        return 0;
    case WM_CAPTURECHANGED: // taken from us with a card held: the row as it was
        sortEnd(false);
        return 0;
    case WM_LBUTTONUP: {
        if (m_sorting) { // let go of where it is: its place now, and no click
            sortEnd(true);
            hoverAt(at);
            return 0;
        }
        const int pressed = std::exchange(m_pressed, -1);
        if (m_dragging || pressed < 0 || cardAt(at) != pressed)
            return 0;
        const quint64 id = idAt(pressed);
        const bool close = m_pressedClose && closePixels(cardPixels(m_cards[std::size_t(pressed)], m_cards[std::size_t(pressed)].x)).contains(at);
        if (close ? bool(m_hooks.close) : bool(m_hooks.click))
            (close ? m_hooks.close : m_hooks.click)(id);
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        m_pressed = -1; // the button's release after this is not another click
        const int index = cardAt(at);
        if (index < 0)
            return 0;
        const quint64 id = idAt(index);
        const bool close = closePixels(cardPixels(m_cards[std::size_t(index)], m_cards[std::size_t(index)].x)).contains(at);
        if (close ? bool(m_hooks.close) : bool(m_hooks.doubleClick))
            (close ? m_hooks.close : m_hooks.doubleClick)(id);
        return 0;
    }
    case WM_RBUTTONUP: {
        const quint64 id = idAt(cardAt(at));
        if (id && m_hooks.menu)
            m_hooks.menu(id);
        return 0;
    }
    default:
        return ::DefWindowProcW(m_hwnd, message, w, l);
    }
}

} // namespace ws::captureplugin

#include "moc_LineWindow.cpp"
