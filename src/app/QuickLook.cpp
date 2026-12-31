#include "QuickLook.h"

#include "DiagnosticLog.h"
#include "FilePreview.h"
#include "PreviewPlacement.h"
#include "platform/ComWorker.h"
#include "platform/ExplorerSelection.h"
#include "platform/FileManagers.h"
#include "platform/FolderViewHit.h"
#include "platform/Foreground.h"
#include "platform/IniStore.h"
#include "platform/KeyRouter.h" // kOwnInput

#include <QClipboard>
#include <QCursor>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QQuickWindow>
#include <QScreen>

#include <windows.h>
#include <dwmapi.h>

#include <algorithm>
#include <chrono>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

namespace {

// While a preview is up: how often to look whether another file was clicked,
// or another window came to the front.
constexpr auto kWatchEvery = 150ms;
// Arke answers with every item selected: with thousands, asked this much less
// often than an answer takes, up to a second apart.
constexpr int kAnswersPerWatch = 10;
constexpr auto kWatchSlowest = 1000ms;
// An arrow typed: Explorer has moved its selection by then.
constexpr auto kAfterKey = 30ms;
// Space given back to it (giveSpaceBack): asked so often, each time after twice
// as long, whether it has selected a file. An empty folder has none.
constexpr int kAsksAfterSpace = 3;
// A video or a document let go of the file before Delete reaches Explorer.
constexpr auto kLetGo = 250ms;
constexpr int kHintTimes = 3;
// Space pressed and no word of what is selected: the worker waits on
// something (Explorer is given up after half a second and a bit).
constexpr auto kAnswerLate = 4s;
// A preview just shown is on the screen by then.
constexpr auto kSeenBy = 500ms;

void sendOwnKey(WORD vk, bool extended)
{
    INPUT keys[2] {};
    keys[0].type = INPUT_KEYBOARD;
    keys[0].ki.wVk = vk;
    keys[0].ki.wScan = static_cast<WORD>(::MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    keys[0].ki.dwFlags = extended ? KEYEVENTF_EXTENDEDKEY : 0;
    keys[0].ki.dwExtraInfo = kOwnInput;
    keys[1] = keys[0];
    keys[1].ki.dwFlags |= KEYEVENTF_KEYUP;
    ::SendInput(2, keys, sizeof(INPUT));
}

bool modifierHeld()
{
    return ((::GetAsyncKeyState(VK_CONTROL) | ::GetAsyncKeyState(VK_SHIFT) | ::GetAsyncKeyState(VK_MENU)
                | ::GetAsyncKeyState(VK_LWIN) | ::GetAsyncKeyState(VK_RWIN))
               & 0x8000)
        != 0;
}

QScreen* screenOfWindow(HWND window)
{
    const HMONITOR monitor = ::MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    for (QScreen* screen : QGuiApplication::screens())
        if (const auto* native = screen->nativeInterface<QNativeInterface::QWindowsScreen>();
            native && native->handle() == monitor)
            return screen;
    return QGuiApplication::primaryScreen();
}

// The files a pinned preview goes on with when `front` is a folder window: its
// tab (Explorer) or file display (Opus), null for the desktop; none: it is not.
std::optional<HWND> filesOf(HWND front)
{
    if (folderview::desktopHostOf(front) == folderview::DesktopHost::Shell)
        return HWND(nullptr);
    if (folderview::isOpusLister(front)) {
        const HWND view = folderview::opusTypingView(front);
        return view ? std::optional(view) : std::nullopt;
    }
    if (folderview::isShellFileDialog(front)) {
        const HWND view = folderview::dialogFileView(front);
        return view ? std::optional(view) : std::nullopt;
    }
    wchar_t name[32] {};
    ::GetClassNameW(front, name, int(std::size(name)));
    if (std::wstring_view(name) != L"CabinetWClass")
        return std::nullopt;
    const HWND tab = ::FindWindowExW(front, nullptr, L"ShellTabWindowClass", nullptr);
    return tab ? std::optional(tab) : std::nullopt;
}

// Where a pinned preview goes, `width` wide before: beside the folder window
// `root`; with none (the desktop, `tab` null), at the right of `screen`.
QRect paneFor(HWND root, HWND tab, QScreen* screen, int width)
{
    if (tab)
        screen = screenOfWindow(root);
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    const QRect area = screen->availableGeometry();
    QRect folder = area;
    RECT frame {};
    MONITORINFO monitor {sizeof monitor};
    if (tab && SUCCEEDED(::DwmGetWindowAttribute(root, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof frame))
        && ::GetMonitorInfoW(::MonitorFromWindow(root, MONITOR_DEFAULTTONEAREST), &monitor)) {
        const qreal scale = screen->devicePixelRatio(); // Qt: a screen's origin in pixels, its size scaled
        folder = QRect(screen->geometry().x() + qRound((frame.left - monitor.rcMonitor.left) / scale),
            screen->geometry().y() + qRound((frame.top - monitor.rcMonitor.top) / scale),
            qRound((frame.right - frame.left) / scale), qRound((frame.bottom - frame.top) / scale));
    }
    return paneBeside(area, folder, width);
}

} // namespace

QuickLook::QuickLook(QString stateFile, QObject* parent)
    : QObject(parent)
    , m_stateFile(std::move(stateFile))
    , m_preview(std::make_unique<FilePreview>(u"quicklook"_s, false))
    , m_reader(std::make_shared<explorerselection::Reader>())
    , m_worker(std::make_unique<ComWorker>(ComWorker::Apartment::SingleThreaded, [reader = m_reader] { reader->clear(); }))
{
    m_preview->setStandalone(nullptr);
    m_preview->setEnlarged(ini::Store::of(m_stateFile).value(u"QuickLook/Enlarged"_s).toBool());
    connect(m_preview.get(), &FilePreview::enlargedChanged, this, [this] {
        ini::Store::of(m_stateFile).setValue(u"QuickLook/Enlarged"_s, m_preview->enlarged());
    });
    // Where its user moved the window, the next times too (GitHub #691).
    if (const ini::Store& state = ini::Store::of(m_stateFile); state.value(u"QuickLook/SpotX"_s).isValid())
        m_preview->setSpot(QPointF(state.value(u"QuickLook/SpotX"_s).toDouble(), state.value(u"QuickLook/SpotY"_s).toDouble()));
    connect(m_preview.get(), &FilePreview::spotChosen, this, [this](const QPointF& spot) {
        ini::Store::of(m_stateFile).setValue(u"QuickLook/SpotX"_s, spot.x());
        ini::Store::of(m_stateFile).setValue(u"QuickLook/SpotY"_s, spot.y());
    });
    connect(m_preview.get(), &FilePreview::contentChanged, this, &QuickLook::stateChanged);
    connect(m_preview.get(), &FilePreview::selectionChanged, this, &QuickLook::stateChanged);
    connect(this, &QuickLook::stateChanged, this, &QuickLook::holdKeys);
    connect(m_preview.get(), &FilePreview::closedByUser, this, &QuickLook::close);
    connect(m_preview.get(), &FilePreview::openRequested, this, [this](const QString& path) {
        closeWithReason("open-file");
        emit openRequested(path);
    });
    m_watch.setInterval(kWatchEvery);
    connect(&m_watch, &QTimer::timeout, this, &QuickLook::watch);
}

QuickLook::~QuickLook() = default;

bool QuickLook::isShowing() const
{
    return m_waiting || m_preview->isOpen();
}

bool QuickLook::hasText() const
{
    return m_preview->isOpen() && m_preview->hasText();
}

bool QuickLook::hasTextPicked() const
{
    return m_preview->isOpen() && m_preview->hasSelection();
}

bool QuickLook::holdsFile() const
{
    const FilePreview::Kind kind = m_preview->kind();
    return m_preview->isOpen()
        && (kind == FilePreview::Video || kind == FilePreview::Audio || kind == FilePreview::Handler || kind == FilePreview::Pages);
}

bool QuickLook::singleColumn() const
{
    return m_preview->isOpen() && m_singleColumn;
}

bool QuickLook::canScroll() const
{
    return m_preview->isOpen() && m_preview->canScroll();
}

bool QuickLook::canZoom() const
{
    return m_preview->isOpen() && m_preview->canZoom();
}

void QuickLook::key(spacepreview::Act act, HWND root, HWND tab, unsigned vk)
{
    switch (act) {
    case spacepreview::Act::Show:
        open(root, tab);
        break;
    case spacepreview::Act::Close:
        // Pinned: Enter opens the file and the pane stays; Space in another
        // folder window shows that one's file.
        if (m_pinned && vk == VK_RETURN)
            break;
        if (m_pinned && vk == VK_SPACE && root != m_root) {
            m_root = root;
            m_tab = tab;
            look();
            break;
        }
        // If the hook thought a preview was still showing after it closed
        // (desynced m_previewState), recover and open instead of silently
        // dropping Space (#831), unless it closed moments ago.
        if (vk == VK_SPACE && !isShowing() && root) {
            const qint64 closedAgo = m_closedAt.isValid() ? m_closedAt.elapsed() : -1;
            const bool recover = !m_closedAt.isValid() || closedAgo > 250;
            journal(u"stale-showing"_s, {{u"closed_ms_ago"_s, closedAgo}, {u"recovered"_s, recover}});
            if (recover)
                open(root, tab);
            break;
        }
        closeWithReason("key");
        break;
    case spacepreview::Act::Follow:
        if (isShowing()) {
            if (m_pinned && root != m_root) {
                m_root = root;
                m_tab = tab;
            }
            QTimer::singleShot(kAfterKey, this, &QuickLook::look);
        }
        break;
    case spacepreview::Act::Copy:
        if (const QString text = m_preview->selectedText(); !text.isEmpty())
            QGuiApplication::clipboard()->setText(text);
        break;
    case spacepreview::Act::SelectAll:
        m_preview->selectAll();
        break;
    case spacepreview::Act::Release:
        typeAfterClosing(vk);
        break;
    case spacepreview::Act::Step:
        if (isShowing()) {
            if (m_pinned && root != m_root) {
                m_root = root;
                m_tab = tab;
            }
            stepSelection(vk);
        }
        break;
    case spacepreview::Act::Scroll:
        switch (vk) {
        case 'J':
        case 'N':
        case VK_DOWN: m_preview->scroll(FilePreview::LineDown); break;
        case 'K':
        case 'P':
        case VK_UP: m_preview->scroll(FilePreview::LineUp); break;
        case 'D':
        case VK_NEXT: m_preview->scroll(FilePreview::PageDown); break;
        case 'U':
        case VK_PRIOR: m_preview->scroll(FilePreview::PageUp); break;
        case VK_LEFT: m_preview->scroll(FilePreview::LineLeft); break;
        case VK_RIGHT: m_preview->scroll(FilePreview::LineRight); break;
        case VK_HOME: m_preview->scroll(FilePreview::Top); break;
        case VK_END: m_preview->scroll(FilePreview::Bottom); break;
        default: break;
        }
        break;
    case spacepreview::Act::Zoom:
        if (spacepreview::zoomInKey(vk))
            m_preview->zoom(FilePreview::ZoomIn);
        else if (spacepreview::zoomOutKey(vk))
            m_preview->zoom(FilePreview::ZoomOut);
        else if (spacepreview::zoomResetKey(vk))
            m_preview->zoom(FilePreview::ZoomReset);
        break;
    case spacepreview::Act::None:
        break;
    }
}

void QuickLook::previewFile(HWND owner, const QString& path)
{
    if (!::IsWindow(owner)) // asked with no window in front: the desktop's, then
        owner = ::GetShellWindow();
    const bool follows = filemanager::kindOf(owner) == filemanager::Kind::Arke;
    const bool here = isShowing() && m_external && m_root == owner;
    if (here && (follows || path.compare(m_asked, Qt::CaseInsensitive) == 0)) {
        close();
        return;
    }
    if (!here) { // another file for the same window changes what is shown, not the window
        close();
        ++m_session;
        m_external = true;
        m_follows = follows;
        m_root = owner;
        m_tab = follows ? owner : nullptr;
        m_rootInFront = true;
        m_waiting = true;
        m_lookAgain = false;
        if (std::exchange(m_hint, false)) // about Space in File Explorer: not this one's
            emit hintChanged();
        m_preview->setStandalone(screenOfWindow(owner));
    }
    m_asked = path;
    m_looking = true; // what is asked for next waits for this
    m_worker->post([this, reader = m_reader, path, follows, session = m_session] {
        if (follows)
            reader->startAt(path.toStdWString()); // of several selected, this one
        const QFileInfo info(path);
        explorerselection::Item item;
        item.path = path.toStdWString();
        item.name = (info.fileName().isEmpty() ? path : info.fileName()).toStdWString(); // a drive has no name
        item.folder = info.isDir();
        QMetaObject::invokeMethod(this, [this, session, item] { looked(session, item); }, Qt::QueuedConnection);
    });
    emit stateChanged();
}

void QuickLook::heldKey(unsigned vk)
{
    if (!externalInFront()) // a hotkey already queued when the user switched windows
        return;
    if (vk == VK_ESCAPE)
        close();
    else if (vk == 'C')
        key(spacepreview::Act::Copy, m_root, m_tab, vk);
    else if (vk == 'A')
        key(spacepreview::Act::SelectAll, m_root, m_tab, vk);
    else if (spacepreview::scrollKey(vk))
        key(spacepreview::Act::Scroll, m_root, m_tab, vk);
    else if (spacepreview::zoomKey(vk))
        key(spacepreview::Act::Zoom, m_root, m_tab, vk);
    else
        typeAfterClosing(vk); // Delete, F2
}

bool QuickLook::externalInFront() const
{
    if (!m_external || !isShowing())
        return false;
    const HWND front = ::GetForegroundWindow();
    return front && (front == m_root || m_preview->owns(front));
}

void QuickLook::holdKeys()
{
    unsigned keys = 0;
    if (externalInFront())
        keys = HoldEscape | (holdsFile() ? HoldFileKeys : 0u) | (hasTextPicked() ? HoldCopy : 0u)
            | (hasText() ? HoldSelectAll : 0u) | (canScroll() ? HoldScroll : 0u) | (canZoom() ? HoldZoom : 0u);
    if (std::exchange(m_held, keys) != keys)
        emit heldKeysChanged(keys);
}

void QuickLook::open(HWND root, HWND tab)
{
    if (m_external)
        close(); // a pane attached to Arke does not carry over to Explorer
    ++m_session;
    m_external = m_follows = false;
    m_watch.setInterval(kWatchEvery);
    m_root = root;
    m_tab = tab;
    m_waiting = true;
    m_lookAgain = false;
    m_afterSpace = 0;
    m_buttonWasDown = false;
    m_rootInFront = true;
    m_singleColumn = false;
    m_openedAt.restart();
    // The desktop spans every monitor: the one the pointer is on.
    QScreen* screen = tab ? screenOfWindow(root) : QGuiApplication::screenAt(QCursor::pos());
    m_preview->setStandalone(screen ? screen : QGuiApplication::primaryScreen());
    emit stateChanged();
    look();
    QTimer::singleShot(kAnswerLate, this, [this, session = m_session] {
        if (session == m_session && m_waiting)
            journal(u"no-answer"_s);
    });
}

// Space taken and no preview to be seen: where that ended, for the diagnostics
// (two reports, after File Explorer had crashed and after Windows' Photos, and
// nothing in the package to tell by). Throttle bursts, not the rest of the
// run: the failure being reported may be hours after the first one (#875).
void QuickLook::journal(const QString& step, QJsonObject details)
{
    // A rejected press never set m_tab. Its source comes from the hook,
    // not the previous preview (which may have been on another surface).
    const QString surface = details.value(u"surface"_s).toString(m_tab ? u"folder"_s : u"desktop"_s);
    auto& last = m_journaled[step + u'/' + surface];
    if (last.isValid() && last.elapsed() < 10000)
        return;
    last.start();
    details[u"step"_s] = step;
    details[u"desktop"_s] = surface == u"desktop";
    // A desktop organizer can own the focused list while Explorer answers
    // for the desktop with an empty selection (#898). Never log its title.
    if (surface == u"desktop" && step == u"nothing-selected" && m_root && m_root == ::GetForegroundWindow()) {
        GUITHREADINFO gui {sizeof gui};
        if (::GetGUIThreadInfo(::GetWindowThreadProcessId(m_root, nullptr), &gui) && gui.hwndFocus) {
            details[u"focus_program"_s] = foreground::programOf(gui.hwndFocus);
            wchar_t name[64] {};
            if (::GetClassNameW(gui.hwndFocus, name, static_cast<int>(std::size(name))))
                details[u"focus_class"_s] = QString::fromWCharArray(name);
        }
    }
    diagnostics::record(u"space-preview"_s, std::move(details));
}

void QuickLook::recordIgnored(const QString& why, QJsonObject details)
{
    // Settings takes the foreground before diagnostics are exported (#875).
    // Keep the latest report even when the journal suppresses a repeat.
    m_lastIgnored = details;
    m_lastIgnored[u"why"_s] = why;
    m_ignoredAt.restart();
    journal(u"ignored:"_s + why, std::move(details));
}

QJsonObject QuickLook::diagnosticStatus() const
{
    const QQuickWindow* window = m_preview ? m_preview->window() : nullptr;
    QJsonObject ignored = m_lastIgnored;
    if (m_ignoredAt.isValid())
        ignored[u"ms_ago"_s] = m_ignoredAt.elapsed();
    return {
        {u"showing"_s, isShowing()},
        {u"last_ignored"_s, ignored},
        {u"last_closed"_s, m_lastClosed},
        {u"last_open_ms_ago"_s, m_openedAt.isValid() ? m_openedAt.elapsed() : -1},
        {u"waiting"_s, m_waiting},
        {u"looking"_s, m_looking},
        {u"pinned"_s, m_pinned},
        {u"external"_s, m_external},
        {u"preview_open"_s, m_preview && m_preview->isOpen()},
        {u"preview_reading"_s, m_preview && m_preview->reading()},
        {u"preview_kind"_s, m_preview ? static_cast<int>(m_preview->kind()) : -1},
        {u"window_exists"_s, window != nullptr},
        {u"window_visible"_s, window != nullptr && window->isVisible()},
    };
}

void QuickLook::close()
{
    closeWithReason("asked");
}

void QuickLook::closeWithReason(const char* why)
{
    const bool was = isShowing();
    const bool hadRoot = m_root != nullptr;
    // By the time Settings exports diagnostics the preview has usually closed,
    // leaving only a hidden window and an empty kind (feedback b92dad7a).
    if (was) {
        const QQuickWindow* window = m_preview->window();
        const HWND hwnd = window && window->handle() ? reinterpret_cast<HWND>(window->winId()) : nullptr;
        const bool topmost = hwnd && (::GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
        m_lastClosed = {{u"reason"_s, QString::fromLatin1(why ? why : "asked")},
            {u"kind"_s, static_cast<int>(m_preview->kind())}, {u"waiting"_s, m_waiting},
            {u"reading"_s, m_preview->reading()}, {u"external"_s, m_external},
            {u"opened_ms"_s, m_openedAt.isValid() ? m_openedAt.elapsed() : -1},
            {u"visible"_s, hwnd && ::IsWindowVisible(hwnd)}, {u"exposed"_s, window && window->isExposed()},
            {u"topmost"_s, topmost}, {u"preview_cloaked"_s, m_preview->cloaked()},
            {u"reveal_pending"_s, m_preview->revealPending()}, {u"reveal_timed_out"_s, m_preview->revealTimedOut()},
            {u"on_monitor"_s, hwnd && ::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL)}};
        RECT r {};
        if (hwnd && ::GetWindowRect(hwnd, &r))
            m_lastClosed[u"rect"_s] = QJsonArray {int(r.left), int(r.top), int(r.right - r.left), int(r.bottom - r.top)};
        if (hwnd && m_root && ::IsWindow(m_root)) {
            bool aboveRoot = false;
            for (HWND below = ::GetWindow(hwnd, GW_HWNDNEXT); below; below = ::GetWindow(below, GW_HWNDNEXT)) {
                if (below == m_root) {
                    aboveRoot = true;
                    break;
                }
            }
            m_lastClosed[u"z_above_root"_s] = aboveRoot;
        }
        DWORD cloaked = 0;
        if (hwnd && SUCCEEDED(::DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof cloaked))) {
            m_lastClosed[u"cloaked"_s] = cloaked != 0;
            m_lastClosed[u"cloaked_bits"_s] = static_cast<int>(cloaked);
        }
    }
    ++m_session;
    m_waiting = false;
    m_lookAgain = false;
    m_external = m_follows = false;
    m_singleColumn = false;
    m_root = m_tab = nullptr;
    m_watch.stop();
    m_watch.setInterval(kWatchEvery);
    m_preview->close();
    if (was || hadRoot)
        m_closedAt.restart();
    if (std::exchange(m_pinned, false))
        emit pinnedChanged();
    if (was)
        emit stateChanged();
}

void QuickLook::setSkipped(bool folders, const QStringList& types)
{
    m_folders = folders;
    m_skipTypes = types;
}

void QuickLook::togglePin()
{
    if (!m_preview->isOpen() || !canPin())
        return;
    m_pinned = !m_pinned;
    if (m_pinned) {
        const QQuickWindow* window = m_preview->window();
        m_preview->pin(paneFor(m_root, m_tab, m_preview->screen(), window ? window->width() : 640));
    } else {
        m_preview->unpin();
    }
    emit pinnedChanged();
}

void QuickLook::look()
{
    if (!isShowing())
        return;
    if (m_looking) { // one question at a time; this one once that is answered
        m_lookAgain = true;
        return;
    }
    m_looking = true;
    m_worker->post([this, reader = m_reader, tab = m_tab, session = m_session] {
        QElapsedTimer clock;
        clock.start();
        std::optional<explorerselection::Item> item = reader->read(tab);
        const int took = static_cast<int>(clock.elapsed());
        const bool unanswered = !item && reader->unanswered();
        QMetaObject::invokeMethod(
            this, [this, session, item = std::move(item), took, unanswered] { looked(session, item, took, unanswered); },
            Qt::QueuedConnection);
    });
}

void QuickLook::looked(quint64 session, std::optional<explorerselection::Item> item, int tookMs, bool unanswered)
{
    m_looking = false;
    const bool again = std::exchange(m_lookAgain, false);
    if (session != m_session) {
        if (again)
            look();
        return;
    }
    if (m_follows)
        m_watch.setInterval(std::clamp(std::chrono::milliseconds(tookMs * kAnswersPerWatch), kWatchEvery, kWatchSlowest));
    if (item) {
        FilePreview::Item shown;
        shown.path = QString::fromStdWString(item->path);
        shown.archiveMember = QString::fromStdWString(item->archiveMember);
        shown.name = shown.archiveMember.isEmpty() ? QFileInfo(shown.path).fileName() : shown.archiveMember.section(u'\\', -1);
        if (shown.name.isEmpty()) // a drive, or nothing on disk
            shown.name = QString::fromStdWString(item->name);
        shown.isDir = item->folder;
        if (shown.path.isEmpty())
            shown.message = tr("“%1”不是电脑上的文件，没法预览").arg(shown.name);
        const bool layoutChanged = std::exchange(m_singleColumn, item->singleColumn) != item->singleColumn;
        if (m_waiting) {
            // Not a kind to open (another program's asking is), or a thing the user
            // did not pick themselves with nothing to show (此电脑 on the desktop).
            if ((!m_external && spacepreview::skipped(shown.archiveMember.isEmpty() ? shown.path : shown.name, shown.isDir, m_skipTypes, m_folders))
                || (m_afterSpace > 0 && shown.path.isEmpty())) {
                journal(u"skipped"_s, {{u"folder"_s, shown.isDir}, {u"after_space"_s, m_afterSpace}});
                closeWithReason("skipped");
                return;
            }
            m_waiting = false;
            if (!m_external)
                countForHint();
            m_preview->show(shown);
            m_watch.start();
            emit stateChanged();
            QTimer::singleShot(kSeenBy, this, [this, session] {
                if (session != m_session || !m_preview->isOpen())
                    return;
                const QQuickWindow* window = m_preview->window();
                const HWND hwnd = window && window->handle() ? reinterpret_cast<HWND>(window->winId()) : nullptr;
                if (!hwnd) {
                    journal(u"no-window"_s, {{u"kind"_s, static_cast<int>(m_preview->kind())}, {u"reading"_s, m_preview->reading()}});
                    return;
                }
                DWORD cloaked = 0;
                ::DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
                const bool topmost = (::GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
                if (!::IsWindowVisible(hwnd) || cloaked || !topmost)
                    journal(u"not-on-screen"_s, {{u"window"_s, ::IsWindow(hwnd) != FALSE}, {u"visible"_s, ::IsWindowVisible(hwnd) != FALSE},
                        {u"cloaked"_s, static_cast<int>(cloaked)}, {u"topmost"_s, topmost},
                        {u"preview_cloaked"_s, m_preview->cloaked()}, {u"reveal_pending"_s, m_preview->revealPending()}});
            });
        } else {
            m_preview->follow(shown);
            if (layoutChanged)
                emit stateChanged();
        }
    } else if (m_waiting) {
        if (!unanswered && giveSpaceBack())
            return;
        journal(unanswered ? u"no-view"_s : u"nothing-selected"_s, {{u"milliseconds"_s, tookMs}});
        closeWithReason(unanswered ? "no-view" : "nothing-selected"); // nothing selected: nothing to show
        return;
    }
    // Nothing selected while open (a click on blank space): what is shown stays.
    if (again)
        look();
}

void QuickLook::watch()
{
    const auto noteEarlyClose = [this](const QString& why, HWND front = nullptr) {
        if (m_pinned || !m_openedAt.isValid() || m_openedAt.elapsed() >= 2000)
            return;
        QJsonObject details {{u"why"_s, why}, {u"ms"_s, m_openedAt.elapsed()}};
        if (front) {
            wchar_t cls[64] {};
            if (::GetClassNameW(front, cls, static_cast<int>(std::size(cls))) > 0)
                details[u"front_class"_s] = QString::fromWCharArray(cls);
            details[u"front_program"_s] = foreground::programOf(front);
        }
        journal(u"closed-by-watch"_s, std::move(details));
    };
    const auto gone = [this] { return !::IsWindow(m_root) || ::IsIconic(m_root) || !::IsWindowVisible(m_root); };
    if (!m_preview->isOpen() || (!m_pinned && gone()) || (m_follows && !::IsWindow(m_root))) {
        const char* why = !m_preview->isOpen() ? "watch-not-open" : "watch-root-gone";
        noteEarlyClose(!m_preview->isOpen() ? u"not-open"_s : u"root-gone"_s);
        closeWithReason(why);
        return;
    }
    if (m_external)
        holdKeys();
    const HWND front = ::GetForegroundWindow();
    if (m_follows && !front)
        return;
    if (front && !m_preview->owns(front)) {
        // One nobody can see: no switch to another program. WPS's table program
        // takes the front as it starts for a preview, not known for the
        // previewer's until its page is there.
        if (!::IsWindowVisible(front))
            return;
        m_rootInFront = front == m_root;
    }
    if (front && front != m_root) {
        if (m_preview->owns(front)) {
            // A click into a document: the keys go back to the files, once the
            // button is up (taken during a drag, the drag would end). Not to
            // them when clicked from another program (pinned).
            if (m_rootInFront && !gone() && !((::GetAsyncKeyState(VK_LBUTTON) | ::GetAsyncKeyState(VK_RBUTTON)) & 0x8000))
                ::SetForegroundWindow(m_root);
        } else if (m_pinned) {
            if (m_external)
                return; // keep Arke's last selection without polling or switching to another file manager
            // Kept over other programs; in another folder window, its files from now on.
            const std::optional<HWND> files = filesOf(front);
            if (!files)
                return;
            m_root = front;
            m_tab = *files;
            m_rootInFront = true;
        } else if (m_external ? ::GetAncestor(front, GA_ROOTOWNER) != m_root // its own menus and dialogs: still there
                              : m_tab || folderview::desktopHostOf(front) != folderview::DesktopHost::Shell) {
            noteEarlyClose(u"front-changed"_s, front);
            closeWithReason("watch-front-changed");
            return;
        }
    }
    if (gone())
        return; // pinned: what is shown stays
    if (m_external && !m_follows)
        return;
    if (folderview::isOpusLister(m_root)) {
        watchOpus();
        return;
    }
    if (m_tab) { // another tab of the window brought up, or a dialog recreated its file view
        if (folderview::isShellFileDialog(m_root)) {
            if (!::IsWindow(m_tab) || !::IsWindowVisible(m_tab))
                if (const HWND view = folderview::dialogFileView(m_root))
                    m_tab = view;
        } else if (const HWND active = ::FindWindowExW(m_root, nullptr, L"ShellTabWindowClass", nullptr)) {
            m_tab = active;
        }
    }
    look();
}

// Opus is asked by starting its dopusrt.exe, so not at every tick as Explorer
// is: when the other pane or another tab has the keyboard, and after a click
// (a key that moves the selection comes from the hook).
void QuickLook::watchOpus()
{
    const bool down = ((::GetAsyncKeyState(VK_LBUTTON) | ::GetAsyncKeyState(VK_RBUTTON)) & 0x8001) != 0; // or since asked last
    const bool clicked = std::exchange(m_buttonWasDown, down) && !down;
    const HWND view = folderview::opusTypingView(m_root); // none during a menu or a drag
    const bool moved = view && view != m_tab;
    if (moved)
        m_tab = view;
    if (moved || clicked)
        look();
}

// Left / Right in a single-column list (Explorer Details / Content, Opus Details;
// GitHub #762): the file manager does not move its selection on Left / Right, so
// send Up / Down instead (marked kOwnInput so our hook passes it through).
void QuickLook::stepSelection(unsigned vk)
{
    if (!isShowing() || ::GetForegroundWindow() != m_root)
        return;
    if (modifierHeld())
        return;
    sendOwnKey(vk == VK_LEFT ? VK_UP : VK_DOWN, true);
    QTimer::singleShot(kAfterKey, this, &QuickLook::look);
}

// Nothing selected: Space is the file manager's then, and selects the file with
// the focus (in a folder just opened its first), as it does without Win顺. Taken
// from it, the key did nothing at all (GitHub #815). It gets it after all (as
// Win顺's own, which our hook passes on), and what it selects is shown. False:
// asked often enough, or another window is in front by now.
bool QuickLook::giveSpaceBack()
{
    if (m_external || m_afterSpace >= kAsksAfterSpace || ::GetForegroundWindow() != m_root || modifierHeld())
        return false;
    if (m_afterSpace == 0)
        sendOwnKey(VK_SPACE, false);
    QTimer::singleShot(kAfterKey * (1 << m_afterSpace), this, &QuickLook::look);
    ++m_afterSpace;
    return true;
}

// Delete or F2 with a video or a document open: Explorer would say the file
// is in use. Closed first, the key typed again a moment later (as Win顺's
// own, which no hook of ours takes).
void QuickLook::typeAfterClosing(unsigned vk)
{
    const HWND root = m_root;
    closeWithReason("release");
    QTimer::singleShot(kLetGo, this, [root, vk] {
        if (::GetForegroundWindow() != root)
            return;
        sendOwnKey(static_cast<WORD>(vk), vk == VK_DELETE);
    });
}

void QuickLook::countForHint()
{
    ini::Store& state = ini::Store::of(m_stateFile);
    const int shown = state.value(u"QuickLook/Previews"_s).toInt();
    const bool hint = shown < kHintTimes && !state.value(u"QuickLook/HintDone"_s).toBool();
    if (hint)
        state.setValue(u"QuickLook/Previews"_s, shown + 1);
    if (std::exchange(m_hint, hint) != hint)
        emit hintChanged();
}

void QuickLook::dismissHint()
{
    ini::Store::of(m_stateFile).setValue(u"QuickLook/HintDone"_s, true);
    if (std::exchange(m_hint, false))
        emit hintChanged();
}

void QuickLook::turnOff()
{
    dismissHint();
    close();
    emit turnOffRequested();
}

} // namespace ws

#include "moc_QuickLook.cpp"
