#include "LineHost.h"

#include "IdleGraphics.h"
#include "platform/WindowEffects.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QImageWriter>
#include <QMutex>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickImageProvider>
#include <QSurfaceFormat>
#include <QUrl>

#include <shellscalingapi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <thread>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws::captureplugin {

namespace line = capture::line;

namespace {

constexpr int kDownMs = 33; // the pointer looked at while the line is down
constexpr int kRestingMs = 30; // and while it rests at the edge
constexpr int kWatchMs = 80; // while it is up
constexpr int kNobodyMs = 400; // and nobody has touched the computer for a while
constexpr DWORD kNobodyAfterMs = 5000;
constexpr qint64 kPeekMs = 2000; // a new picture is shown this long
constexpr qint64 kAskedMs = 6000; // brought down on purpose, it waits this long for the pointer
constexpr int kSlideMs = 220; // Clothesline.qml's way up, and a little
constexpr int kLeaveMs = 160; // a card taken down fades this long
constexpr int kReach = 28; // the pointer this near a card (logical px) is still at the line

enum MenuId { Copy = 1, Pin, Edit, Ocr, SaveAs, Keep, TakeDown, TakeAll };

qint64 nowMs()
{
    return qint64(::GetTickCount64());
}

QPoint pointer()
{
    POINT p {};
    ::GetCursorPos(&p);
    return {p.x, p.y};
}

bool anyButton()
{
    for (const int key : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2}) {
        if (::GetAsyncKeyState(key) & 0x8000)
            return true;
    }
    return false;
}

struct Monitor {
    QRect rect; // physical
    double scale = 1.0;
};

std::optional<Monitor> monitorFacts(HMONITOR monitor)
{
    MONITORINFO info {};
    info.cbSize = sizeof info;
    if (!monitor || !::GetMonitorInfoW(monitor, &info))
        return std::nullopt;
    UINT dpiX = 96;
    UINT dpiY = 96;
    if (FAILED(::GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) || dpiX == 0)
        dpiX = 96;
    return Monitor {QRect(info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right - info.rcMonitor.left,
                        info.rcMonitor.bottom - info.rcMonitor.top),
        dpiX / 96.0};
}

QImage readPng(const QString& path)
{
    QImageReader reader(path, "png");
    reader.setAllocationLimit(2048);
    return reader.read();
}

bool writePng(const QString& path, const QImage& image)
{
    QImageWriter writer(path, "png");
    writer.setQuality(50); // zlib level 4: a screen in a fraction of the time, a few percent larger
    return writer.write(image);
}

shell::MenuItem menuItem(int id, const QString& text, char16_t glyph = 0)
{
    shell::MenuItem item;
    item.id = id;
    item.text = text;
    if (glyph)
        item.glyph = QString(QChar(glyph));
    return item;
}

} // namespace

// The cards' pictures (image://line/<id>/<width>x<height>): the kept
// thumbnail, made the device pixels the card shows it at on its monitor. The
// size is in the address, not in Image.sourceSize: Qt multiplies that by the
// scale and rounds, and 85.33 logical px at 150% came back as 127 or 129
// pixels for a card 128 high, drawn stretched. Asked for off the GUI thread.
class LineThumbs : public QQuickImageProvider {
public:
    LineThumbs()
        : QQuickImageProvider(QQuickImageProvider::Image, QQuickImageProvider::ForceAsynchronousImageLoading)
    {
    }

    void set(QHash<QString, QString> files)
    {
        const QMutexLocker lock(&m_mutex);
        m_files = std::move(files);
    }

    QImage requestImage(const QString& id, QSize* size, const QSize&) override
    {
        const QStringList parts = id.split(u'/');
        const QStringList pixels = parts.value(1).split(u'x');
        const QSize wanted(pixels.value(0).toInt(), pixels.value(1).toInt());
        QString file;
        {
            const QMutexLocker lock(&m_mutex);
            file = m_files.value(parts.value(0));
        }
        QImage image = file.isEmpty() ? QImage() : readPng(file);
        if (!image.isNull() && !wanted.isEmpty() && wanted != image.size())
            image = image.scaled(wanted, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        if (size)
            *size = image.size();
        return image;
    }

private:
    QMutex m_mutex;
    QHash<QString, QString> m_files;
};

// ---- LineModel --------------------------------------------------------------------

int LineModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : int(m_rows.size());
}

QVariant LineModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || std::size_t(index.row()) >= m_rows.size())
        return {};
    const Row& row = m_rows[std::size_t(index.row())];
    switch (role) {
    case IdRole:
        return QVariant::fromValue(row.item.id);
    case ThumbRole:
        return u"image://line/%1"_s.arg(row.item.id);
    case WidthRole:
        return row.item.size.width();
    case HeightRole:
        return row.item.size.height();
    case KeptRole:
        return row.item.kept;
    case FreshRole:
        return row.fresh;
    case LeavingRole:
        return row.leaving;
    case WhenRole:
        return QDateTime::fromMSecsSinceEpoch(row.item.createdMs).toString(u"HH:mm"_s);
    default:
        return {};
    }
}

QHash<int, QByteArray> LineModel::roleNames() const
{
    return {{IdRole, "itemId"}, {ThumbRole, "thumb"}, {WidthRole, "pictureWidth"}, {HeightRole, "pictureHeight"},
        {KeptRole, "kept"}, {FreshRole, "fresh"}, {LeavingRole, "leaving"}, {WhenRole, "when"}};
}

void LineModel::sync(const QList<line::Item>& items, quint64 fresh)
{
    for (int i = int(m_rows.size()) - 1; i >= 0; --i) {
        const quint64 id = m_rows[std::size_t(i)].item.id;
        if (std::ranges::none_of(items, [id](const line::Item& item) { return item.id == id; })) {
            beginRemoveRows({}, i, i);
            m_rows.erase(m_rows.begin() + i);
            endRemoveRows();
        }
    }
    for (int i = 0; i < int(items.size()); ++i) {
        const line::Item& item = items[i];
        const auto at = std::ranges::find(m_rows, item.id, [](const Row& row) { return row.item.id; });
        if (at == m_rows.end()) {
            beginInsertRows({}, i, i);
            m_rows.insert(m_rows.begin() + i, Row {item, item.id == fresh, false});
            endInsertRows();
            continue;
        }
        const int from = int(at - m_rows.begin());
        if (from != i) {
            beginMoveRows({}, from, from, {}, i);
            Row row = std::move(*at);
            m_rows.erase(at);
            m_rows.insert(m_rows.begin() + i, std::move(row));
            endMoveRows();
        }
        Row& row = m_rows[std::size_t(i)];
        if (row.item.kept != item.kept) {
            row.item = item;
            emit dataChanged(index(i), index(i), {KeptRole});
        }
    }
}

void LineModel::setLeaving(quint64 id)
{
    const auto at = std::ranges::find(m_rows, id, [](const Row& row) { return row.item.id; });
    if (at == m_rows.end() || at->leaving)
        return;
    at->leaving = true;
    const QModelIndex changed = index(int(at - m_rows.begin()));
    emit dataChanged(changed, changed, {LeavingRole});
}

void LineModel::settle(quint64 id)
{
    const auto at = std::ranges::find(m_rows, id, [](const Row& row) { return row.item.id; });
    if (at == m_rows.end() || !at->fresh)
        return;
    at->fresh = false;
    const QModelIndex changed = index(int(at - m_rows.begin()));
    emit dataChanged(changed, changed, {FreshRole});
}

// ---- LineHost ---------------------------------------------------------------------

LineHost::LineHost(QQmlEngine& engine, QString folder, Callbacks callbacks, QObject* parent)
    : QObject(parent)
    , m_engine(engine)
    , m_callbacks(std::move(callbacks))
    , m_store(std::move(folder))
{
    m_thumbs = new LineThumbs;
    m_engine.addImageProvider(u"line"_s, m_thumbs); // the engine's from here on
    m_timer.setTimerType(Qt::CoarseTimer);
    connect(&m_timer, &QTimer::timeout, this, &LineHost::tick);
    m_hide.setSingleShot(true);
    m_hide.setInterval(kSlideMs);
    connect(&m_hide, &QTimer::timeout, this, [this] {
        if (m_revealed || !m_window)
            return;
        m_window->hide();
        if (m_callbacks.settled)
            m_callbacks.settled();
    });
}

LineHost::~LineHost()
{
    m_timer.stop();
    delete m_window.data();
    m_engine.removeImageProvider(u"line"_s);
}

void LineHost::setOptions(bool on, bool edge, bool peek, int count)
{
    m_on = on;
    m_edge = edge;
    m_peek = peek;
    if (!m_on) {
        hideNow();
        m_timer.stop();
        return;
    }
    if (!std::exchange(m_loaded, true))
        m_store.load();
    m_store.setLimit(count);
    refresh();
    pace();
}

QVariantList LineHost::centres(int count, double width) const
{
    QVariantList result;
    for (const double x : line::centres(count, width))
        result.append(x);
    return result;
}

QSizeF LineHost::thumbSize(int width, int height, double dpr) const
{
    const QSize pixels = line::thumbPixels({width, height}, dpr);
    return dpr > 0 ? QSizeF(pixels.width() / dpr, pixels.height() / dpr) : QSizeF();
}

void LineHost::refresh(quint64 fresh)
{
    const QList<line::Item> items = m_store.items();
    QHash<QString, QString> files;
    for (const line::Item& item : items)
        files.insert(QString::number(item.id), item.thumb);
    m_thumbs->set(std::move(files));
    m_model.sync(items, fresh);
}

// How often the pointer is looked at: often while the line is down or the
// pointer rests at the edge; a few times a second while it is up, and
// hardly at all while nobody is at the computer.
void LineHost::pace()
{
    if (!m_revealed && !(m_on && m_edge && m_store.count() > 0)) {
        m_timer.stop();
        return;
    }
    int interval = kWatchMs;
    if (m_revealed) {
        interval = kDownMs;
    } else if (m_edgeWatch.resting()) {
        interval = kRestingMs;
    } else {
        LASTINPUTINFO last {};
        last.cbSize = sizeof last;
        if (::GetLastInputInfo(&last) && ::GetTickCount() - last.dwTime > kNobodyAfterMs)
            interval = kNobodyMs;
    }
    if (!m_timer.isActive() || m_timer.interval() != interval)
        m_timer.start(interval);
}

void LineHost::tick()
{
    const QPoint at = pointer();
    const qint64 now = nowMs();
    if (!m_revealed) {
        const POINT point {at.x(), at.y()};
        const HMONITOR monitor = ::MonitorFromPoint(point, MONITOR_DEFAULTTONULL);
        QRect band;
        if (const std::optional<Monitor> facts = monitorFacts(monitor)) {
            const POINT above {at.x(), facts->rect.top() - 1};
            band = line::restBand(facts->rect, facts->scale, ::MonitorFromPoint(above, MONITOR_DEFAULTTONULL) != nullptr);
            // Asked only with the pointer there: what is in front takes a few calls to find out.
            if (band.contains(at) && m_callbacks.blocked && m_callbacks.blocked())
                band = {};
            const int still = std::max(1, int(std::lround(6 * facts->scale)));
            if (m_edgeWatch.feed({at, anyButton(), now, band, still})) {
                reveal(monitor, Why::Edge);
                return;
            }
        } else {
            m_edgeWatch.reset();
        }
        pace();
        return;
    }

    const std::vector<QRect> cards = cardRects();
    const int grip = std::max(1, int(std::lround(4 * m_scale)));
    const bool over = std::ranges::any_of(cards, [&](const QRect& card) { return card.adjusted(-grip, -grip, grip, grip).contains(at); });
    if (!busy())
        setInput(over);
    // At the line: by the cards, or anywhere above them up to the top of the screen.
    QRect zone;
    for (const QRect& card : cards)
        zone = zone.united(card);
    if (zone.isNull()) // nothing hangs: where the hint is
        zone = QRect(m_monitorRect.x() + m_monitorRect.width() / 3, m_monitorRect.y(), m_monitorRect.width() / 3,
            int(std::lround(96 * m_scale)));
    const int reach = int(std::lround(kReach * m_scale));
    zone.adjust(-reach, 0, reach, reach);
    zone.setTop(m_monitorRect.top());
    const bool inside = zone.contains(at);
    if (inside)
        m_visited = true;
    const bool waiting = m_asked && !m_visited && now < m_askedUntil;
    if (m_awayWatch.feed(inside, busy() || waiting, now))
        tuck();
}

bool LineHost::ensureWindow()
{
    if (m_window)
        return true;
    QQmlComponent component(&m_engine, u"WinShun"_s, u"Clothesline"_s);
    QObject* object = component.createWithInitialProperties({{u"host"_s, QVariant::fromValue<QObject*>(this)}});
    auto* window = qobject_cast<QQuickWindow*>(object);
    if (!window) {
        qWarning().noquote() << "Screen capture: no clothesline window:" << component.errorString();
        delete object;
        return false;
    }
    QSurfaceFormat format = window->format();
    format.setAlphaBufferSize(8); // nothing but the rope and the cards is drawn
    window->setFormat(format);
    window->setFlag(Qt::WindowTransparentForInput, true);
    m_input = false;
    window->create();
    win::disableTransitions(window);
    capture::releaseIdleGraphics(window, 20s, [this] {
        if (m_callbacks.settled)
            m_callbacks.settled();
    });
    m_window = window;
    return true;
}

// Along the top of the monitor, a whole number of logical px each way
// (line::windowPixels). Twice when the monitor's scale is another: the first
// takes the window there, where Windows and Qt size it by its old scale.
void LineHost::place(HMONITOR monitor)
{
    const std::optional<Monitor> facts = monitorFacts(monitor);
    if (!facts || !m_window)
        return;
    m_monitor = monitor;
    m_monitorRect = facts->rect;
    m_scale = facts->scale;
    const QSize size = line::windowPixels(facts->rect.size(), facts->scale);
    const auto handle = reinterpret_cast<HWND>(m_window->winId());
    const int x = facts->rect.x() + (facts->rect.width() - size.width()) / 2;
    for (int pass = 0; pass < 2; ++pass) {
        ::SetWindowPos(handle, HWND_TOPMOST, x, facts->rect.y(), size.width(), size.height(), SWP_NOACTIVATE);
        RECT now {};
        if (::GetWindowRect(handle, &now) && now.right - now.left == size.width() && now.bottom - now.top == size.height())
            break;
    }
}

void LineHost::reveal(HMONITOR monitor, Why why)
{
    if (!m_on || !ensureWindow())
        return;
    if (!m_revealed || monitor != m_monitor)
        place(monitor);
    m_hide.stop();
    m_awayWatch.reset();
    m_edgeWatch.reset();
    const qint64 now = nowMs();
    if (why == Why::Peek)
        m_awayWatch.holdUntil(now + kPeekMs);
    m_asked = why == Why::Asked;
    m_visited = false;
    m_askedUntil = now + kAskedMs;
    if (!m_window->isVisible()) {
        // Out of sight until it has drawn: no frame of the last time it was down.
        win::setCloaked(m_window, true);
        connect(m_window, &QQuickWindow::frameSwapped, this, [window = m_window] {
            if (window)
                win::setCloaked(window, false);
        }, Qt::ConnectionType(Qt::QueuedConnection | Qt::SingleShotConnection));
        m_window->setProperty("_q_showWithoutActivating", true);
        m_window->show();
        m_window->setProperty("_q_showWithoutActivating", QVariant());
    }
    ::SetWindowPos(reinterpret_cast<HWND>(m_window->winId()), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    if (!std::exchange(m_revealed, true))
        emit revealedChanged();
    pace();
}

void LineHost::tuck()
{
    if (!std::exchange(m_revealed, false))
        return;
    m_asked = false;
    m_awayWatch.reset();
    m_edgeWatch.reset();
    setInput(false);
    emit revealedChanged();
    m_hide.start();
    pace();
}

bool LineHost::hideNow()
{
    m_hide.stop();
    m_asked = false;
    m_awayWatch.reset();
    m_edgeWatch.reset();
    if (std::exchange(m_revealed, false))
        emit revealedChanged();
    const bool shown = m_window && m_window->isVisible();
    if (shown) {
        setInput(false);
        m_window->hide();
    }
    pace();
    return shown;
}

void LineHost::toggle()
{
    if (m_revealed) {
        tuck();
        return;
    }
    if (!m_on)
        return;
    const QPoint at = pointer();
    reveal(::MonitorFromPoint(POINT {at.x(), at.y()}, MONITOR_DEFAULTTONEAREST), Why::Asked);
}

// The mouse goes through the window everywhere but on a card: the window
// spans the screen, and what is under the rest of it is someone's title bar.
void LineHost::setInput(bool on)
{
    if (!m_window || m_input == on)
        return;
    m_input = on;
    m_window->setFlag(Qt::WindowTransparentForInput, !on);
    if (m_window->isVisible())
        ::SetWindowPos(reinterpret_cast<HWND>(m_window->winId()), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

std::vector<QRect> LineHost::cardRects() const
{
    std::vector<QRect> result;
    if (!m_window)
        return result;
    RECT frame {};
    if (!::GetWindowRect(reinterpret_cast<HWND>(m_window->winId()), &frame))
        return result;
    const double width = (frame.right - frame.left) / m_scale;
    std::vector<const LineModel::Row*> hanging;
    for (const LineModel::Row& row : m_model.rows())
        hanging.push_back(&row);
    const QList<double> xs = line::centres(int(hanging.size()), width);
    const double above = line::kCardBelowRope + line::kClipAbove; // the clip is the card's too
    for (std::size_t i = 0; i < hanging.size(); ++i) {
        if (hanging[i]->leaving)
            continue;
        QRectF card = line::cardRect(xs[qsizetype(i)], width, line::cardSize(hanging[i]->item.size, m_scale));
        card.setTop(card.top() - above);
        result.push_back(QRectF(frame.left + card.x() * m_scale, frame.top + card.y() * m_scale, card.width() * m_scale,
            card.height() * m_scale).toAlignedRect());
    }
    return result;
}

void LineHost::withPicture(quint64 id, std::function<void(const QImage&, const QByteArray&, const line::Item&)> then)
{
    const line::Item* found = m_store.find(id);
    if (!found || !then)
        return;
    QPointer<LineHost> self(this);
    std::thread([self, item = *found, then = std::move(then)]() mutable {
        QImage image;
        QByteArray project;
        try {
            image = readPng(item.file);
            if (!item.project.isEmpty()) {
                QFile in(item.project);
                if (in.open(QIODevice::ReadOnly))
                    project = in.readAll();
            }
        } catch (...) {
            image = {};
        }
        QMetaObject::invokeMethod(qApp, [self, image = std::move(image), project = std::move(project), item, then = std::move(then)] {
            if (self && !image.isNull())
                then(image, project, item);
        }, Qt::QueuedConnection);
    }).detach();
}

void LineHost::hang(const QImage& image, const QByteArray& project)
{
    if (!m_on || image.isNull())
        return;
    if (!std::exchange(m_loaded, true))
        m_store.load();
    const line::Item item = m_store.reserve(image.size(), !project.isEmpty(), QDateTime::currentMSecsSinceEpoch());
    QPointer<LineHost> self(this);
    std::thread([self, item, image, project] {
        bool ok = false;
        try {
            QDir().mkpath(QFileInfo(item.file).absolutePath());
            ok = writePng(item.file, image) && writePng(item.thumb, line::thumbnail(image));
            if (ok && !item.project.isEmpty()) {
                QFile out(item.project);
                ok = out.open(QIODevice::WriteOnly) && out.write(project) == project.size();
            }
        } catch (...) {
            ok = false;
        }
        QMetaObject::invokeMethod(qApp, [self, item, ok] {
            if (!self)
                return;
            if (!ok || !self->m_on) {
                qWarning().noquote() << "Screen capture: a picture could not be hung on the line";
                self->m_store.discard(item);
                return;
            }
            self->m_store.add(item);
            self->refresh(item.id);
            if (self->m_revealed) {
                self->m_awayWatch.holdUntil(nowMs() + kPeekMs);
            } else if (self->m_peek && !(self->m_callbacks.blocked && self->m_callbacks.blocked())) {
                const QPoint at = pointer();
                self->reveal(::MonitorFromPoint(POINT {at.x(), at.y()}, MONITOR_DEFAULTTONEAREST), Why::Peek);
            }
            self->pace();
            if (self->m_callbacks.settled)
                self->m_callbacks.settled();
        }, Qt::QueuedConnection);
    }).detach();
}

void LineHost::copy(quint64 id)
{
    if (!m_store.find(id))
        return;
    emit copied(id); // said at the click: reading the file takes a moment
    withPicture(id, [this](const QImage& image, const QByteArray& project, const line::Item&) {
        if (m_callbacks.copy)
            m_callbacks.copy(image, project);
    });
}

void LineHost::edit(quint64 id)
{
    const line::Item* item = m_store.find(id);
    if (!item)
        return;
    QByteArray project;
    if (!item->project.isEmpty()) {
        QFile in(item->project);
        if (in.open(QIODevice::ReadOnly))
            project = in.readAll();
    }
    if (m_callbacks.edit)
        m_callbacks.edit(id, item->file, project);
    tuck();
}

void LineHost::menu(quint64 id)
{
    const line::Item* found = m_store.find(id);
    if (!found || !m_window || !m_callbacks.popupMenu || m_menuOpen)
        return;
    const bool kept = found->kept;
    shell::MenuItem copyItem = menuItem(Copy, tr("复制"), 0xE8C8);
    copyItem.isDefault = true;
    shell::MenuItem keepItem = menuItem(Keep, kept ? tr("取消固定") : tr("固定在绳上"), kept ? 0xE77A : 0xE718);
    const std::vector<shell::MenuItem> items {copyItem,
        menuItem(Pin, tr("贴到屏幕")),
        menuItem(Edit, tr("编辑"), 0xE70F),
        menuItem(Ocr, tr("识别文字"), 0xE8D2),
        menuItem(SaveAs, tr("另存为…"), 0xE74E),
        shell::MenuItem::separator(),
        keepItem,
        menuItem(TakeDown, tr("取下"), 0xE74D),
        menuItem(TakeAll, tr("全部取下（固定的留下）"))};

    const QPoint at = pointer();
    const std::vector<QRect> cards = cardRects();
    const auto under = std::ranges::find_if(cards, [&](const QRect& card) { return card.contains(at); });
    const QRect card = under == cards.end() ? QRect(at, QSize(1, 1)) : *under;
    const HWND before = ::GetForegroundWindow();
    m_menuOpen = true;
    emit busyChanged();
    const int chosen = m_callbacks.popupMenu(reinterpret_cast<HWND>(m_window->winId()), items, POINT {at.x(), at.y()});
    m_menuOpen = false;
    emit busyChanged();
    // The menu took the front for its own window, which never has the focus: back to the program that had it.
    if (before && ::IsWindow(before) && ::GetForegroundWindow() == reinterpret_cast<HWND>(m_window->winId()))
        ::SetForegroundWindow(before);

    switch (chosen) {
    case Copy:
        copy(id);
        break;
    case Pin:
        withPicture(id, [this, monitor = m_monitorRect, scale = m_scale](const QImage& image, const QByteArray& project, const line::Item&) {
            // Under the line, in the middle of its monitor; a picture larger than the monitor from its corner.
            const int below = int(std::lround(line::panelHeight(monitor.width() / scale) * scale));
            const QPoint origin(monitor.x() + std::max(0, (monitor.width() - image.width()) / 2),
                monitor.y() + std::max(0, std::min(below, monitor.height() - image.height())));
            if (m_callbacks.pin)
                m_callbacks.pin(image, project, origin);
        });
        break;
    case Edit:
        edit(id);
        break;
    case Ocr:
        withPicture(id, [this, card, scale = m_scale](const QImage& image, const QByteArray&, const line::Item&) {
            if (m_callbacks.ocr)
                m_callbacks.ocr(image, scale, card);
        });
        tuck();
        break;
    case SaveAs:
        withPicture(id, [this](const QImage& image, const QByteArray&, const line::Item&) {
            if (m_callbacks.saveAs)
                m_callbacks.saveAs(image);
        });
        tuck();
        break;
    case Keep:
        if (m_store.setKept(id, !kept))
            refresh();
        break;
    case TakeDown:
        takeDown(id);
        break;
    case TakeAll:
        m_store.clear(false);
        refresh();
        if (m_callbacks.settled)
            m_callbacks.settled();
        if (m_store.count() == 0)
            tuck();
        break;
    default:
        break;
    }
}

void LineHost::takeDown(quint64 id)
{
    if (!m_store.find(id))
        return;
    m_model.setLeaving(id);
    QTimer::singleShot(kLeaveMs, this, [this, id] {
        m_store.remove(id);
        refresh();
        if (m_callbacks.settled)
            m_callbacks.settled();
        if (m_store.count() == 0)
            tuck();
    });
}

QString LineHost::fileUrl(quint64 id) const
{
    const line::Item* item = m_store.find(id);
    return item ? QUrl::fromLocalFile(item->file).toString() : QString();
}

void LineHost::dragging(bool on)
{
    if (m_dragging == on)
        return;
    m_dragging = on;
    emit busyChanged();
}

} // namespace ws::captureplugin
