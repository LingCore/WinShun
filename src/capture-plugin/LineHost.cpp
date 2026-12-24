#include "LineHost.h"

#include "FileClip.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QImageWriter>
#include <QPointer>
#include <QSaveFile>

#include <shellscalingapi.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <thread>

using namespace Qt::StringLiterals;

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
constexpr int kLeaveMs = 160; // a card taken down fades, then goes

enum MenuId { Copy = 1, Pin, Edit, Ocr, SaveAs, SavePdf, Keep, TakeDown, TakeAll, CopyFile, Collage };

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

// The key that has to be held for the edge is down, or none has to be.
bool keyHeld(line::Key key)
{
    switch (key) {
    case line::Key::Ctrl:
        return (::GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    case line::Key::Shift:
        return (::GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    case line::Key::None:
        break;
    }
    return true;
}

struct Monitor {
    QRect rect; // physical
    double scale = 1.0;
    double refresh = 60.0;
};

// `refresh`: asked for only when the line is placed there; it is not free, and the pointer is looked at often.
std::optional<Monitor> monitorFacts(HMONITOR monitor, bool refresh = false)
{
    MONITORINFOEXW info {};
    info.cbSize = sizeof info;
    if (!monitor || !::GetMonitorInfoW(monitor, &info))
        return std::nullopt;
    UINT dpiX = 96;
    UINT dpiY = 96;
    if (FAILED(::GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) || dpiX == 0)
        dpiX = 96;
    DEVMODEW mode {};
    mode.dmSize = sizeof mode;
    const bool known = refresh && ::EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1;
    return Monitor {QRect(info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right - info.rcMonitor.left,
                        info.rcMonitor.bottom - info.rcMonitor.top),
        dpiX / 96.0, known ? double(mode.dmDisplayFrequency) : 60.0};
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

// Writes into a sibling temp file and commits atomically so replacing an
// existing card never leaves a half-written PNG behind.
bool writePngAtomic(const QString& path, const QImage& image)
{
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly))
        return false;
    QImageWriter writer(&out, "png");
    writer.setQuality(50);
    return writer.write(image) && out.commit();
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

LineHost::LineHost(QString folder, Callbacks callbacks, QObject* parent)
    : QObject(parent)
    , m_callbacks(std::move(callbacks))
    , m_store(std::move(folder))
    , m_window(LineWindow::Hooks {
          .click = [this](quint64 id) { copy(id); },
          .doubleClick = [this](quint64 id) { activate(id); },
          .menu = [this](quint64 id) { this->menu(id); },
          .close = [this](quint64 id) { takeDown(id); },
          .file = [this](quint64 id) {
              const line::Item* item = m_store.find(id);
              return item ? item->file : QString();
          },
          .move = [this](quint64 id, int index) {
              if (m_store.move(id, index))
                  refresh();
          },
          .dragging = [this](bool on) { m_dragging = on; },
          .look = [this] { return m_callbacks.look ? m_callbacks.look() : LineWindow::Look {}; },
          .hidden = [this] {
              if (m_callbacks.settled)
                  m_callbacks.settled();
          },
          .frame = [this] {
              if (m_frame)
                  m_frame();
          },
      })
{
    m_timer.setTimerType(Qt::CoarseTimer);
    connect(&m_timer, &QTimer::timeout, this, &LineHost::tick);
}

LineHost::~LineHost()
{
    m_timer.stop();
}

void LineHost::setKey(line::Key key)
{
    if (std::exchange(m_key, key) != key)
        m_edgeWatch.reset();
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
    m_loaded = m_loaded || m_store.load();
    m_store.setLimit(count);
    refresh();
    // For "it does not come down at the edge": what it goes by.
    const QString state = u"edge %1, key %2, %3 hung%4"_s.arg(edge ? u"on"_s : u"off"_s).arg(int(m_key)).arg(m_store.count())
                              .arg(m_loaded ? QString() : u", its list held by another program"_s);
    if (std::exchange(m_toldState, state) != state)
        qInfo().noquote() << "Screen capture: the line," << state;
    pace();
}

void LineHost::refresh(quint64 fresh)
{
    QList<LineWindow::Card> cards;
    for (const line::Item& item : m_store.items())
        cards.append({item.id, item.size, item.thumb, QDateTime::fromMSecsSinceEpoch(item.createdMs).toString(u"HH:mm"_s), item.kept});
    m_window.setCards(cards, fresh);
}

// How often the pointer is looked at: often while the line is down or the
// pointer rests at the edge; a few times a second while it is up, and
// hardly at all while nobody is at the computer.
void LineHost::pace()
{
    if (!m_revealed && !(m_on && m_edge && m_store.count() > 0)) {
        m_timer.stop();
        m_hangerWatch.reset();
        m_hanger.hideNow();
        return;
    }
    int interval = kWatchMs;
    if (m_revealed) {
        interval = kDownMs;
    } else if (m_edgeWatch.resting() || m_hangerWatch.showing()) {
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
    QElapsedTimer spent;
    spent.start();
    look();
    ++m_watched.looks;
    m_watched.ns += spent.nsecsElapsed();
}

void LineHost::lookAtEdge(const Mouse& mouse, qint64 now)
{
    const QPoint at = mouse.at;
    const HMONITOR monitor = ::MonitorFromPoint(POINT {at.x(), at.y()}, MONITOR_DEFAULTTONULL);
    const std::optional<Monitor> facts = monitorFacts(monitor);
    if (!facts) {
        m_edgeWatch.reset();
        return;
    }
    const auto blocked = [this] { return m_callbacks.blocked && m_callbacks.blocked(); };
    if (m_hangerWatch.showing()) {
        switch (m_hangerWatch.feed(at, mouse.button, now)) {
        case line::HangerWatch::Now::Stay:
            break;
        case line::HangerWatch::Now::Gone:
            m_hangerSpent = true;
            m_hanger.hide();
            break;
        case line::HangerWatch::Now::Down:
            if (blocked()) {
                m_hanger.hide();
                break;
            }
            reveal(monitor, Why::Edge, at);
            m_calledFrom = at;
            break;
        }
        return;
    }
    const bool open = ::MonitorFromPoint(POINT {at.x(), facts->rect.top() - 1}, MONITOR_DEFAULTTONULL) != nullptr;
    QRect band = line::edgeBand(facts->rect, facts->scale, open);
    const bool middle = line::restBand(facts->rect, facts->scale, open).contains(at);
    // Holding the key says what is wanted: no hanger to go to first.
    const bool atOnce = middle || m_key != line::Key::None;
    if (!band.contains(at))
        m_hangerSpent = false;
    // Asked only with the pointer there: what is in front takes a few calls to find out.
    else if ((m_hangerSpent && !atOnce) || blocked())
        band = {};
    const int still = std::max(1, int(std::lround(6 * facts->scale)));
    if (!m_edgeWatch.feed({at, mouse.button, now, band, still, !band.contains(at) || keyHeld(m_key),
            atOnce ? line::EdgeWatch::kRestMs : line::EdgeWatch::kSideRestMs}))
        return;
    if (atOnce) {
        reveal(monitor, Why::Edge, middle ? std::nullopt : std::optional(at));
        m_calledFrom = at;
        return;
    }
    const QRect hanger = line::hangerRect(at, facts->rect, facts->scale);
    m_hangerWatch.show(at, hanger, facts->rect, facts->scale, now);
    m_hanger.show(hanger, facts->scale, m_callbacks.look ? m_callbacks.look() : LineWindow::Look {});
}

void LineHost::look()
{
    const Mouse mouse = m_mouse ? m_mouse() : Mouse {pointer(), anyButton()};
    const QPoint at = mouse.at;
    const qint64 now = nowMs();
    if (!m_revealed) {
        lookAtEdge(mouse, now);
        pace();
        return;
    }

    // The mouse goes through the window everywhere but on a card: the window
    // spans the screen, and what is under the rest of it is someone's title bar.
    const std::vector<QRect> cards = m_window.cardRects();
    const int grip = std::max(1, int(std::lround(4 * m_scale)));
    const bool over = std::ranges::any_of(cards, [&](const QRect& card) { return card.adjusted(-grip, -grip, grip, grip).contains(at); });
    if (!busy())
        m_window.setInput(over);
    // At the line: by the cards, or anywhere above them up to the top of the
    // screen; and where a card was just taken down, until the pointer moves on.
    const QRect zone = line::reachZone(cards, m_monitorRect, m_scale);
    // Called from aside of what hangs: there, and on the way to the cards, is at the line too (GitHub #620).
    if (const std::optional<QPoint> from = std::exchange(m_calledFrom, std::nullopt))
        m_takenWatch.taken(line::approachZone(*from, zone, m_scale));
    const bool inside = m_takenWatch.at(at, zone);
    if (inside)
        m_visited = true;
    const bool waiting = m_asked && !m_visited && now < m_askedUntil;
    if (m_awayWatch.feed(inside, busy() || waiting, now))
        tuck();
}

void LineHost::place(HMONITOR monitor)
{
    const std::optional<Monitor> facts = monitorFacts(monitor, true);
    if (!facts)
        return;
    m_monitor = monitor;
    m_monitorRect = facts->rect;
    m_scale = facts->scale;
    m_window.place(facts->rect, facts->scale, facts->refresh);
}

void LineHost::reveal(HMONITOR monitor, Why why, std::optional<QPoint> near)
{
    if (!m_on)
        return;
    m_hangerWatch.reset();
    m_hanger.hide();
    if (!m_revealed || monitor != m_monitor) {
        place(monitor);
        m_window.setNear(near ? std::optional(near->x() - m_window.rect().x()) : std::nullopt);
    }
    m_awayWatch.reset();
    m_edgeWatch.reset();
    m_takenWatch.reset();
    m_calledFrom.reset();
    const qint64 now = nowMs();
    if (why == Why::Peek)
        m_awayWatch.holdUntil(now + kPeekMs);
    m_asked = why == Why::Asked;
    m_visited = false;
    m_askedUntil = now + kAskedMs;
    m_revealed = true;
    m_window.setInput(false);
    m_window.setRevealed(true);
    pace();
}

void LineHost::tuck()
{
    if (!std::exchange(m_revealed, false))
        return;
    m_asked = false;
    m_awayWatch.reset();
    m_edgeWatch.reset();
    m_window.setInput(false);
    m_window.setRevealed(false);
    pace();
}

bool LineHost::hideNow()
{
    m_asked = false;
    m_awayWatch.reset();
    m_edgeWatch.reset();
    m_revealed = false;
    const bool shown = m_window.visible() || m_hanger.visible();
    m_hangerWatch.reset();
    m_hanger.hideNow();
    m_window.setInput(false);
    m_window.hideNow();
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

void LineHost::hang(const QImage& image, const QByteArray& project, bool show)
{
    if (!m_on || image.isNull())
        return;
    m_loaded = m_loaded || m_store.load();
    if (!m_loaded) {
        qWarning("Screen capture: another program holds the line's list, the picture is not hung");
        return;
    }
    const line::Item item = m_store.reserve(image.size(), !project.isEmpty(), QDateTime::currentMSecsSinceEpoch());
    QPointer<LineHost> self(this);
    std::thread([self, item, image, project, show] {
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
        QMetaObject::invokeMethod(qApp, [self, item, ok, show] {
            if (!self)
                return;
            if (!ok || !self->m_on) {
                qWarning().noquote() << "Screen capture: a picture could not be hung on the line";
                self->m_store.discard(item);
                return;
            }
            self->m_store.add(item);
            const bool peek = !self->m_revealed && (self->m_peek || show) && !(self->m_callbacks.blocked && self->m_callbacks.blocked());
            if (peek) { // where it will be seen: on the pointer's monitor, before the card is made
                const QPoint at = pointer();
                self->place(::MonitorFromPoint(POINT {at.x(), at.y()}, MONITOR_DEFAULTTONEAREST));
            }
            self->refresh(item.id);
            if (self->m_revealed)
                self->m_awayWatch.holdUntil(nowMs() + kPeekMs);
            else if (peek)
                self->reveal(self->m_monitor, Why::Peek);
            self->pace();
            if (self->m_callbacks.settled)
                self->m_callbacks.settled();
        }, Qt::QueuedConnection);
    }).detach();
}

void LineHost::replace(quint64 id, const QImage& image, const QByteArray& project, bool show)
{
    if (!m_on || image.isNull())
        return;
    m_loaded = m_loaded || m_store.load();
    if (!m_loaded) {
        qWarning("Screen capture: another program holds the line's list, the picture is not updated");
        return;
    }
    const std::optional<line::Replacement> prep = m_store.prepareReplace(id, image.size(), !project.isEmpty());
    if (!prep) {
        hang(image, project, show);
        return;
    }
    QPointer<LineHost> self(this);
    std::thread([self, prep = *prep, image, project, show] {
        bool ok = false;
        try {
            QDir().mkpath(QFileInfo(prep.file).absolutePath());
            ok = writePngAtomic(prep.file, image) && writePng(prep.thumb, line::thumbnail(image));
            if (ok && !prep.project.isEmpty()) {
                QFile out(prep.project);
                ok = out.open(QIODevice::WriteOnly) && out.write(project) == project.size();
            }
        } catch (...) {
            ok = false;
        }
        QMetaObject::invokeMethod(qApp, [self, prep, image, project, ok, show] {
            if (!self)
                return;
            if (!ok || !self->m_on) {
                qWarning().noquote() << "Screen capture: a picture on the line could not be updated";
                self->m_store.discardReplace(prep);
                return;
            }
            if (!self->m_store.applyReplace(prep)) {
                self->m_store.discardReplace(prep);
                self->hang(image, project, show);
                return;
            }
            const bool peek = !self->m_revealed && (self->m_peek || show) && !(self->m_callbacks.blocked && self->m_callbacks.blocked());
            if (peek) {
                const QPoint at = pointer();
                self->place(::MonitorFromPoint(POINT {at.x(), at.y()}, MONITOR_DEFAULTTONEAREST));
            }
            self->refresh(prep.id);
            if (self->m_revealed)
                self->m_awayWatch.holdUntil(nowMs() + kPeekMs);
            else if (peek)
                self->reveal(self->m_monitor, Why::Peek);
            self->pace();
            if (self->m_callbacks.settled)
                self->m_callbacks.settled();
        }, Qt::QueuedConnection);
    }).detach();
}

void LineHost::peekCard(quint64 id)
{
    if (!m_on || !m_store.find(id))
        return;
    const bool peek = !m_revealed && !(m_callbacks.blocked && m_callbacks.blocked());
    if (peek) {
        const QPoint at = pointer();
        place(::MonitorFromPoint(POINT {at.x(), at.y()}, MONITOR_DEFAULTTONEAREST));
    }
    refresh(id);
    if (m_revealed)
        m_awayWatch.holdUntil(nowMs() + kPeekMs);
    else if (peek)
        reveal(m_monitor, Why::Peek);
    pace();
}

void LineHost::copy(quint64 id)
{
    if (!m_store.find(id))
        return;
    withPicture(id, [this, id](const QImage& image, const QByteArray& project, const line::Item&) {
        if (m_callbacks.copy) {
            m_callbacks.copy(image, project);
            m_window.sayCopied(id);
        }
    });
}

void LineHost::edit(quint64 id)
{
    if (!m_store.find(id))
        return;
    withPicture(id, [this, id](const QImage& image, const QByteArray& project, const line::Item&) {
        if (m_callbacks.edit)
            m_callbacks.edit(id, image, project);
    });
    tuck();
}

QRect LineHost::cardAt(QPoint at) const
{
    const std::vector<QRect> cards = m_window.cardRects();
    const auto under = std::ranges::find_if(cards, [&](const QRect& card) { return card.contains(at); });
    return under == cards.end() ? QRect(at, QSize(1, 1)) : *under;
}

// 贴到屏幕: under the line, in the middle of its monitor; a picture larger than the monitor from its corner.
void LineHost::pinToScreen(quint64 id)
{
    withPicture(id, [this, monitor = m_monitorRect, scale = m_scale](const QImage& image, const QByteArray& project, const line::Item&) {
        const int below = int(std::lround(line::panelHeight(monitor.width() / scale) * scale));
        const QPoint origin(monitor.x() + std::max(0, (monitor.width() - image.width()) / 2),
            monitor.y() + std::max(0, std::min(below, monitor.height() - image.height())));
        if (m_callbacks.pin)
            m_callbacks.pin(image, project, origin);
    });
}

void LineHost::readText(quint64 id, QRect card)
{
    withPicture(id, [this, card, scale = m_scale](const QImage& image, const QByteArray&, const line::Item&) {
        if (m_callbacks.ocr)
            m_callbacks.ocr(image, scale, card);
    });
    tuck();
}

void LineHost::activate(quint64 id)
{
    switch (m_doubleClick) {
    case DoubleClick::Edit:
        edit(id);
        break;
    case DoubleClick::Pin:
        pinToScreen(id);
        break;
    case DoubleClick::Ocr:
        readText(id, cardAt(pointer()));
        break;
    }
}

void LineHost::menu(quint64 id)
{
    const line::Item* found = m_store.find(id);
    if (!found || !m_window.handle() || !m_callbacks.popupMenu || m_menuOpen)
        return;
    const bool kept = found->kept;
    shell::MenuItem copyItem = menuItem(Copy, tr("复制"), 0xE8C8);
    copyItem.isDefault = true;
    shell::MenuItem keepItem = menuItem(Keep, kept ? tr("取消固定") : tr("固定在绳上"), kept ? 0xE77A : 0xE718);
    shell::MenuItem fileItem = menuItem(CopyFile, tr("复制为文件"));
    fileItem.glyph = u"ph:file-image"_s;
    shell::MenuItem pdfItem = menuItem(SavePdf, tr("保存为 PDF…"));
    pdfItem.glyph = u"ph:file-pdf"_s;
    shell::MenuItem collageItem = menuItem(Collage, tr("加入拼图"));
    collageItem.glyph = u"ph:images"_s;
    const std::vector<shell::MenuItem> items {copyItem,
        fileItem,
        menuItem(Pin, tr("贴到屏幕")),
        collageItem,
        menuItem(Edit, tr("编辑"), 0xE70F),
        menuItem(Ocr, tr("识别文字"), 0xE8D2),
        menuItem(SaveAs, tr("另存为…"), 0xE74E),
        pdfItem,
        shell::MenuItem::separator(),
        keepItem,
        menuItem(TakeDown, tr("取下"), 0xE74D),
        menuItem(TakeAll, tr("全部取下（固定的留下）"))};

    const QPoint at = pointer();
    const QRect card = cardAt(at);
    const HWND window = m_window.handle();
    const HWND before = ::GetForegroundWindow();
    m_menuOpen = true;
    const int chosen = m_callbacks.popupMenu(window, items, POINT {at.x(), at.y()});
    m_menuOpen = false;
    // The menu took the front for its own window, which never has the focus: back to the program that had it.
    if (before && ::IsWindow(before) && ::GetForegroundWindow() == window)
        ::SetForegroundWindow(before);

    switch (chosen) {
    case Copy:
        copy(id);
        break;
    case CopyFile:
        // Stage to an independent folder so taking down or evicting the card never breaks Ctrl+V (#589).
        if (const line::Item* item = m_store.find(id)) {
            const bool copied = m_callbacks.copyFile ? m_callbacks.copyFile(item->file) : copyFileToClipboard(item->file);
            if (copied)
                m_window.sayCopied(id);
        }
        break;
    case Pin:
        pinToScreen(id);
        break;
    case Collage:
        withPicture(id, [this, card](const QImage& image, const QByteArray&, const line::Item&) {
            if (m_callbacks.collage)
                m_callbacks.collage(image, card);
        });
        tuck();
        break;
    case Edit:
        edit(id);
        break;
    case Ocr:
        readText(id, card);
        break;
    case SaveAs:
        withPicture(id, [this](const QImage& image, const QByteArray&, const line::Item&) {
            if (m_callbacks.saveAs)
                m_callbacks.saveAs(image);
        });
        tuck();
        break;
    case SavePdf:
        withPicture(id, [this](const QImage& image, const QByteArray&, const line::Item&) {
            if (m_callbacks.savePdf)
                m_callbacks.savePdf(image);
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
    // The pointer is on the card that goes: it has not left the line, though
    // from here that card is no longer one of those the line reaches by.
    if (m_revealed)
        m_takenWatch.taken(line::reachZone(m_window.cardRects(), m_monitorRect, m_scale));
    m_window.setLeaving(id);
    QTimer::singleShot(kLeaveMs, this, [this, id] {
        m_store.remove(id);
        refresh();
        if (m_callbacks.settled)
            m_callbacks.settled();
        if (m_store.count() == 0)
            tuck();
    });
}

} // namespace ws::captureplugin

#include "moc_LineHost.cpp"
