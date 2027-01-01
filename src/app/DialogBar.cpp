#include "DialogBar.h"

#include "DiagnosticLog.h"
#include "FilePreview.h"
#include "PathText.h"
#include "PreviewShortcut.h"
#include "Query.h"
#include "RecentFolders.h"
#include "SearchEngine.h"
#include "platform/IniStore.h"
#include "platform/Integrity.h"
#include "platform/DialogOwner.h"
#include "platform/WindowEffects.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QCursor>
#include <QDateTime>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonObject>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QScreen>
#include <QStyleHints>
#include <QTimeZone>

#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <optional>
#include <tuple>
#include <utility>

using Microsoft::WRL::ComPtr;
using namespace std::chrono_literals;
using namespace Qt::StringLiterals;

namespace ws {

namespace {

using recentfolders::LocalDrives;

constexpr int kGap = 4; // logical pixels between the dialog and the bar
constexpr int kMinWidth = 480;
constexpr int kSideWidth = 480; // beside the dialog
constexpr int kTaskbarWidth = 800; // at most, over the taskbar: the tray and the clock stay in view (#362)
constexpr int kMinDialogHeight = 400; // made shorter down to this (logical pixels), then moved up
constexpr int kMinDialogWidth = 640; // made narrower down to this, then moved aside
constexpr int kMaxExplorer = 5; // suggestions of each kind
constexpr int kMaxAllRecent = 10; // recent folders shown in the mixed All view
constexpr int kMaxRecent = 20; // recent folders gathered for the dedicated Recent view (matches FolderMenu)
constexpr int kMaxListed = 200; // of a folder whose path is typed
constexpr int kAppProgramsShown = 5; // the programs of the apps a name finds (dialogbar::appPrograms)

int minimumPanelHeight()
{
    return DialogBar::metrics().barHeight + DialogBar::kListChrome + 2 * DialogBar::metrics().barRow;
}

// The tag of a folder open in a file manager. The others by their own names.
QString managerName(filemanager::Kind kind)
{
    switch (kind) {
    case filemanager::Kind::TotalCommander:
        return u"Total Commander"_s;
    case filemanager::Kind::DirectoryOpus:
        return u"Directory Opus"_s;
    case filemanager::Kind::XYplorer:
        return u"XYplorer"_s;
    case filemanager::Kind::Pulse:
        return u"Pulse"_s;
    case filemanager::Kind::OneCommander:
        return u"OneCommander"_s;
    case filemanager::Kind::Tessoa:
        return u"Tessoa"_s;
    case filemanager::Kind::Arke:
        return u"Arke"_s;
    case filemanager::Kind::Rustyfiles:
        return u"Rustyfiles"_s;
    case filemanager::Kind::Custom: // cannot be asked: never among them
    case filemanager::Kind::Explorer:
        break;
    }
    return DialogBar::tr("资源管理器");
}

QString favoriteTag(const QString& keyword, const QString& group = {})
{
    if (!group.isEmpty() && !keyword.isEmpty())
        return DialogBar::tr("%1 · %2").arg(group, keyword);
    if (!group.isEmpty())
        return DialogBar::tr("收藏 · %1").arg(group);
    return keyword.isEmpty() ? DialogBar::tr("收藏") : DialogBar::tr("收藏 · %1").arg(keyword);
}

QScreen* screenOf(HMONITOR monitor)
{
    for (QScreen* screen : QGuiApplication::screens()) {
        const auto* native = screen->nativeInterface<QNativeInterface::QWindowsScreen>();
        if (native && native->handle() == monitor)
            return screen;
    }
    return QGuiApplication::primaryScreen();
}

// A window's visible frame, the work area of its screen and the whole
// screen, in physical pixels.
struct Placing {
    RECT frame;
    RECT work;
    RECT monitor;
    QScreen* screen;
};

std::optional<Placing> placingOf(HWND hwnd)
{
    RECT frame {};
    if (FAILED(::DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof frame)))
        ::GetWindowRect(hwnd, &frame);
    const HMONITOR monitor = ::MonitorFromRect(&frame, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info {sizeof info};
    if (!::GetMonitorInfoW(monitor, &info))
        return std::nullopt;
    return Placing {frame, info.rcWork, info.rcMonitor, screenOf(monitor)};
}

// Another program's strip by a dialog, topmost as the bar is and put up after
// it: where that one is, the bar would be under it, unseen. Pulse's own jump
// bar under other programs' Open and Save dialogs (on by default; seen with
// Pulse 1.0.62) is the one known.
constexpr const wchar_t* kPulseStripClass = L"Pulse.DialogJump";

// `at` with the strip against its dialog taken for part of the dialog. `taken`:
// the room seen taken over and under this dialog, kept for as long as it is
// the one followed: Pulse takes its strip down while the dialog is not in
// front (the bar being typed in), and the bar stays where it is.
Placing aroundStrips(Placing at, dialogbar::Taken& taken)
{
    const dialogbar::Box frame {at.frame.left, at.frame.top, at.frame.right, at.frame.bottom};
    const int slack = qRound(2 * kGap * at.screen->devicePixelRatio());
    for (HWND strip = nullptr; (strip = ::FindWindowExW(nullptr, strip, kPulseStripClass, nullptr));) {
        RECT r {};
        if (!::IsWindowVisible(strip) || !::GetWindowRect(strip, &r))
            continue;
        dialogbar::keepTaken(taken, dialogbar::takenByStrip(frame, {r.left, r.top, r.right, r.bottom}, slack));
    }
    at.frame.top -= taken.above;
    at.frame.bottom += taken.below;
    return at;
}

// The bar and at least two rows fit on that side of the dialog as it is.
// Beside it, the bar goes up as far as the list needs.
bool fitsBy(const Placing& at, DialogBar::Place side)
{
    const qreal scale = at.screen->devicePixelRatio();
    switch (side) {
    case DialogBar::Place::Left:
        return at.frame.left - qRound((kGap + kSideWidth) * scale) >= at.work.left;
    case DialogBar::Place::Right:
        return at.frame.right + qRound((kGap + kSideWidth) * scale) <= at.work.right;
    default:
        return at.frame.bottom + qRound((kGap + minimumPanelHeight()) * scale) <= at.work.bottom;
    }
}

// Where the bar's top goes under the dialog (barTopUnder), as place() puts it.
// `ask`: the room kept for the line that asks under the bar (logical pixels).
std::optional<int> barTopUnder(const Placing& at, int ask = 0)
{
    const qreal scale = at.screen->devicePixelRatio();
    return dialogbar::barTopUnder(at.frame.bottom, at.work.bottom, at.monitor.bottom, qRound(kGap * scale),
        qRound(DialogBar::metrics().barHeight * scale), qRound(ask * scale));
}

// Where the bar goes now: below (Auto or set) while the bar itself fits there,
// the list opening upward; a side set if it fits there; else where it is if
// that still fits, else the first that fits of below, right and left; below
// if none does (chooseSide). Under another program's strip (`stripUnder`) with
// nothing but a taskbar left, a bar free to pick goes beside instead.
DialogBar::Place sideFor(const Placing& at, DialogBar::Place set, DialogBar::Place current, bool stripUnder)
{
    const qreal scale = at.screen->devicePixelRatio();
    const bool under = dialogbar::fitsUnder(at.frame.bottom, at.work.bottom, at.monitor.bottom, qRound(kGap * scale),
        qRound(DialogBar::metrics().barHeight * scale), stripUnder && set == DialogBar::Place::Auto);
    return dialogbar::chooseSide(under, at.work.bottom - at.frame.bottom, at.frame.left - at.work.left,
        at.work.right - at.frame.right, qRound((kGap + minimumPanelHeight()) * scale),
        qRound((kGap + kSideWidth) * scale), set, current);
}

// Along one axis: the frame from `first` to `last`, the work area from
// `start` to `end`, and `room` wanted between `last` and `end`. Shorter
// first, `first` staying, down to `minimum`; then moved toward `start`. The
// new `first` and `last`. (Negated, for room before `first`.)
std::pair<int, int> roomAlong(int first, int last, int start, int end, int room, int minimum, bool resizable)
{
    int length = last - first;
    if (resizable)
        length = std::min({length, std::max(end - room - first, minimum), end - start - room});
    const int moved = std::max(start, std::min(first, end - room - length));
    return {moved, moved + length};
}

// "C:\Users\me\file.txt" -> "C:\Users\me"; "C:\file.txt" -> "C:\".
QString parentOf(const QString& path)
{
    const qsizetype slash = path.lastIndexOf(u'\\');
    return slash < 0 ? QString() : path.left(slash == 2 ? 3 : slash);
}

QString nameOf(const QString& path)
{
    const QString trimmed = path.endsWith(u'\\') && path.size() > 3 ? path.chopped(1) : path;
    const qsizetype slash = trimmed.lastIndexOf(u'\\');
    return slash < 0 || slash == trimmed.size() - 1 ? trimmed : trimmed.mid(slash + 1);
}

QString withSlash(const QString& folder)
{
    return folder.endsWith(u'\\') ? folder : folder + u'\\';
}

// "D:\Projects\" -> "D:\Projects"; a drive's "C:\" stays.
QString withoutSlash(QString folder)
{
    while (folder.size() > 3 && folder.endsWith(u'\\'))
        folder.chop(1);
    return folder;
}

// A folder with another folder above it for the dialog to show: not a drive,
// nor a share's top ("\\server\share"; "\\server" is no folder to go to).
bool hasFolderAbove(const QString& folder)
{
    const QString trimmed = withoutSlash(folder);
    const QString parent = parentOf(trimmed);
    if (parent.isEmpty() || parent.size() >= trimmed.size())
        return false;
    if (parent.startsWith(u"\\\\"_s))
        return parent.count(u'\\') >= 3;
    return parent.size() >= 3 && parent[1] == u':';
}

DWORD attributesOf(const QString& path)
{
    return ::GetFileAttributesW(reinterpret_cast<const wchar_t*>(path.utf16()));
}

// The path on the clipboard: of the (first) file or folder copied in File
// Explorer, or one copied as text if the text is short (a path, not a book).
// Nothing while another program holds the clipboard: no waiting for it.
QString clipboardPath()
{
    if (const HWND owner = ::GetClipboardOwner(); owner && ::IsHungAppWindow(owner))
        return {};
    const bool files = ::IsClipboardFormatAvailable(CF_HDROP);
    if ((!files && !::IsClipboardFormatAvailable(CF_UNICODETEXT)) || !::OpenClipboard(nullptr))
        return {};
    QString path;
    if (files) {
        if (const auto drop = static_cast<HDROP>(::GetClipboardData(CF_HDROP))) {
            std::wstring name(::DragQueryFileW(drop, 0, nullptr, 0) + 1, L'\0');
            name.resize(::DragQueryFileW(drop, 0, name.data(), static_cast<UINT>(name.size())));
            path = pathtext::pathFromText(QString::fromStdWString(name));
        }
    } else if (const HANDLE data = ::GetClipboardData(CF_UNICODETEXT); data && ::GlobalSize(data) <= 64 * 1024) {
        if (const auto* chars = static_cast<const wchar_t*>(::GlobalLock(data))) {
            path = pathtext::pathFromText(QString::fromWCharArray(
                chars, static_cast<qsizetype>(::wcsnlen(chars, ::GlobalSize(data) / sizeof(wchar_t)))));
            ::GlobalUnlock(data);
        }
    }
    ::CloseClipboard();
    return path;
}

// The program file of a window's process, "notepad.exe".
QString programOf(HWND hwnd)
{
    DWORD pid = 0;
    ::GetWindowThreadProcessId(hwnd, &pid);
    const HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return {};
    std::wstring path(32768, L'\0');
    DWORD size = static_cast<DWORD>(path.size());
    const bool ok = ::QueryFullProcessImageNameW(process, 0, path.data(), &size);
    ::CloseHandle(process);
    if (!ok)
        return {};
    path.resize(size);
    return QString::fromStdWString(path.substr(path.find_last_of(L'\\') + 1));
}

QLatin1StringView kindName(filedialog::Kind kind)
{
    using Kind = filedialog::Kind;
    return kind == Kind::Open ? "open"_L1 : kind == Kind::Save ? "save"_L1 : kind == Kind::Folder ? "folder"_L1
        : kind == Kind::Legacy ? "legacy"_L1 : kind == Kind::Browse ? "browse"_L1 : kind == Kind::Tessoa ? "tessoa"_L1 : "none"_L1;
}

} // namespace

DialogBar::DialogBar(SearchEngine* engine, History* history, Favorites* favorites, Mover mover, QObject* parent)
    : QObject(parent)
    , m_engine(engine)
    , m_history(history)
    , m_favorites(favorites)
    , m_mover(std::move(mover))
{
    s_instance = this;
    if (m_favorites) {
        connect(m_favorites, &Favorites::changed, this, [this] {
            if (!m_window || !m_window->isVisible())
                return;
            lookAround(); // refresh hasFavorites / m_favoritesThere even while searching
            if (!m_query.trimmed().isEmpty())
                relist(); // the favorites first
        });
    }
    connect(m_engine, &SearchEngine::resultsReady, this,
        [this](quint64 id, const SearchResults& results, qint64, qint64) { onResults(id, results); });
    m_listHold.setSingleShot(true);
    m_listHold.setInterval(60ms);
    connect(&m_listHold, &QTimer::timeout, this, [this] { // not clicked into
        if (!m_listHeld || m_clickSeen)
            return;
        m_listHeld = false;
        if (m_window && m_window->isVisible())
            place();
    });
    m_typingWait.setSingleShot(true);
    m_typingWait.setInterval(500ms); // refused the front: the keys go back to the dialog
    connect(&m_typingWait, &QTimer::timeout, this, [this] { finishTyping(false); });
    // A dialog can take 300 ms to move and the bar another 300 ms to paint.
    // Check once even if no frame made it to the reveal callback (#932).
    m_openCheck.setSingleShot(true);
    connect(&m_openCheck, &QTimer::timeout, this, [this] { recordOpeningState(false); });
    m_moveTimeout.setSingleShot(true);
    m_moveTimeout.setInterval(300ms); // it is busy, or keeps to a size of its own
    connect(&m_moveTimeout, &QTimer::timeout, this, [this] {
        if (m_openDiag.dialog == m_dialog)
            m_openDiag.moveTimeout = true;
        m_movingTo.reset();
        if (m_inFront)
            follow();
    });
    m_flashTimer.setSingleShot(true);
    m_flashTimer.setInterval(1800ms);
    connect(&m_flashTimer, &QTimer::timeout, this, [this] {
        if (m_statusFlash.isEmpty())
            return;
        m_statusFlash.clear();
        emit statusFlashChanged();
    });
}

void DialogBar::flash(const QString& message)
{
    m_statusFlash = message;
    m_flashTimer.start();
    emit statusFlashChanged();
}

DialogBar::~DialogBar()
{
    if (s_instance == this)
        s_instance = nullptr;
}

void DialogBar::setWindow(QQuickWindow* window)
{
    m_window = window;
    m_visibility.setWindow(window);
    m_visibility.setOnRevealed([this](qint64 revealMs, bool timedOut) {
        if (!m_dialog || m_openDiag.dialog != m_dialog || m_openDiag.recorded)
            return;
        m_openDiag.recorded = true;
        if (!diagnostics::enabled())
            return;
        diagnostics::record(u"dialog-bar"_s, QJsonObject {
            {u"program"_s, m_dialogApp},
            {u"kind"_s, kindName(m_kind)},
            {u"elevated"_s, m_elevated},
            {u"hung"_s, ::IsHungAppWindow(m_dialog) != FALSE},
            {u"await_ms"_s, m_openDiag.awaitMs},
            {u"visible_ms"_s, std::max<qint64>(0, m_openDiag.visibleMs)},
            {u"make_room"_s, m_openDiag.makeRoom},
            {u"move_timeout"_s, m_openDiag.moveTimeout},
            {u"first_window"_s, m_openDiag.firstWindow},
            {u"bar_reveal_ms"_s, revealMs},
            {u"bar_reveal_timeout"_s, timedOut},
        });
    });
    // The list opens while the bar has the focus: what is offered, as of now.
    connect(window, &QWindow::activeChanged, this, [this] {
        if (!m_window)
            return;
        const bool active = m_window->isActive();
        if (!active && previewOwnsForeground()) {
            // Clicked into a COM preview handler (Office/PDF) or QuickLook/Seer:
            // keep the bar list and preview alive, and hand focus right back for
            // windows of our own (same as AppLauncherWindow).
            if (m_preview->foregroundIsOurs()) {
                QMetaObject::invokeMethod(this, [this] {
                    if (m_window && m_window->isVisible() && !m_window->isActive())
                        win::bringToFront(m_window);
                }, Qt::QueuedConnection);
            }
            return;
        }
        // Clicked in while the pointer had its list up (peek): that list stays
        // as it is, and the click lands where it was made.
        const bool peeked = active && std::exchange(m_peek, false);
        // Clicked into: the list waits for the button to come up. Opening
        // above the box, it moves the box down before the window has moved
        // up, and the click would land on a row. The click comes just after
        // the window is active; without one, the list opens a moment later.
        // Typed into (startTyping), no click comes and the words are on their way.
        m_listHeld = active && !peeked && !m_typingReady;
        m_clickSeen = false;
        m_releaseQueued = false;
        if (!active) {
            closePreview();
            m_suggestionsAsked = false; // asked for this time (↓), not the next
            m_typedIn = false;
            resetQuickView();
        }
        if (m_listHeld)
            m_listHold.start();
        else
            m_listHold.stop();
        if (active && !peeked && (m_query.trimmed().isEmpty() || m_kind == filedialog::Kind::Tessoa)) {
            if (!m_typingReady && m_query.trimmed().isEmpty())
                showSuggestions();
            lookAround();
        }
        if (m_window->isVisible())
            place();
        if (peeked)
            emit peekingChanged();
        if (active && m_typingReady) // queued: the box has the keys by then (onActiveChanged in QML)
            QMetaObject::invokeMethod(this, [this] { finishTyping(true); }, Qt::QueuedConnection);
    });
    window->installEventFilter(this); // the button coming up
}

void DialogBar::setRecordHistory(bool on)
{
    if (m_recordHistory == on)
        return;
    const bool hadRecent = hasRecent();
    m_recordHistory = on;
    if (!m_recordHistory) {
        m_recent.clear();
        m_recentFiles.clear();
        recentChanged();
        ensureQuickViewAvailable();
    }
    if (hasRecent() != hadRecent)
        emit quickViewsChanged();
    if (m_recordHistory && m_dialog)
        lookAround();
    if (m_window && m_window->isActive() && m_query.trimmed().isEmpty())
        showSuggestions();
}

void DialogBar::historyCleared()
{
    if (!m_recent.isEmpty()) {
        const bool hadRecent = hasRecent();
        m_recent.clear();
        m_recentFiles.clear();
        recentChanged();
        ensureQuickViewAvailable();
        if (hasRecent() != hadRecent)
            emit quickViewsChanged();
        if (m_window && m_window->isActive() && m_query.trimmed().isEmpty())
            showSuggestions();
    }
    if (m_dialog && !hidden())
        lookAround();
}

void DialogBar::refreshSuggestions()
{
    lookAround();
}

void DialogBar::setExcludedApps(const QStringList& apps)
{
    m_excludedApps = apps;
    if (m_inFront)
        follow();
}

void DialogBar::setPlace(const QString& name)
{
    const Place place = name == u"below" ? Place::Below
        : name == u"left"                ? Place::Left
        : name == u"right"               ? Place::Right
                                         : Place::Auto;
    if (place == m_place)
        return;
    m_place = place;
    if (m_window && m_window->isVisible())
        this->place();
}

bool DialogBar::hidden() const
{
    return m_dialog
        && (m_dialog == m_hiddenUnder
            || (!m_dialogApp.isEmpty() && m_excludedApps.contains(m_dialogApp, Qt::CaseInsensitive)));
}

bool DialogBar::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_window && m_listHeld) {
        if (event->type() == QEvent::MouseButtonPress) {
            m_clickSeen = true;
            m_listHold.stop();
        } else if (event->type() == QEvent::MouseButtonRelease && !m_releaseQueued) {
            m_releaseQueued = true;
            QMetaObject::invokeMethod(this, [this] { // once the click is through
                m_releaseQueued = false;
                if (!m_listHeld)
                    return;
                m_listHeld = false;
                if (m_window && m_window->isVisible())
                    place();
            }, Qt::QueuedConnection);
        }
    }
    return QObject::eventFilter(watched, event);
}

bool DialogBar::isShown() const
{
    return m_window && m_window->isVisible() && m_dialog;
}

void DialogBar::recordOpeningState(bool replaced)
{
    if (!diagnostics::enabled())
        return;
    auto state = m_visibility.openingState();
    state.insert(u"program"_s, m_dialogApp);
    state.insert(u"kind"_s, kindName(m_kind));
    state.insert(u"elapsed_ms"_s, std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - m_openDiag.attachedAt).count());
    state.insert(u"replaced"_s, replaced);
    state.insert(u"revealed"_s, m_openDiag.recorded);
    state.insert(u"following"_s, m_inFront);
    state.insert(u"hidden"_s, hidden());
    state.insert(u"dragged"_s, m_dragged);
    state.insert(u"dialog_exists"_s, ::IsWindow(m_dialog) != FALSE);
    state.insert(u"dialog_visible"_s, ::IsWindowVisible(m_dialog) != FALSE);
    state.insert(u"dialog_front"_s, ::GetForegroundWindow() == m_dialog);
    state.insert(u"hung"_s, ::IsHungAppWindow(m_dialog) != FALSE);
    diagnostics::record(u"dialog-bar-check"_s, std::move(state));
}

void DialogBar::setDialog(HWND dialog, qint64 awaitMs, bool firstWindow)
{
    if (dialog && dialog != m_dialog && m_openCheck.isActive()) {
        m_openCheck.stop();
        recordOpeningState(true);
    }
    m_inFront = dialog != nullptr;
    m_dragged = false; // let go of while not in front: no word of it comes
    if (!dialog) {
        hideWindow(); // the same dialog coming back finds the bar as it was
        return;
    }
    if (dialog != m_dialog) {
        closePreview();
        m_currentRow = -1;
        finishTyping(false);
        m_typedIn = false;
        if (std::exchange(m_peek, false))
            emit peekingChanged();
        // Files listed for the dialog before (it may have opened them): not
        // until this one's kind is known (lookAround).
        if (!m_recentFiles.isEmpty()) {
            m_recentFiles.clear();
            recentChanged();
        }
        m_dialog = dialog;
        m_openDiag = {
            .dialog = dialog,
            .attachedAt = std::chrono::steady_clock::now(),
            .awaitMs = awaitMs,
            .firstWindow = firstWindow,
        };
        if (diagnostics::enabled())
            m_openCheck.start(800ms);
        m_pickerFolder.clear();
        m_dialogApp = programOf(dialog);
        m_side = m_place == Place::Auto ? Place::Below : m_place;
        m_taken = {};
        m_movingTo.reset();
        m_moveTimeout.stop();
        const filedialog::Kind kind = filedialog::kind(dialog);
        const bool opens = filedialog::opensFiles(dialog, kind);
        const bool elevated = integrity::higherThanOurs(dialog);
        const bool tessoa = filedialog::isTessoaPicker(dialog);
        const bool copyOnly = tessoa ? (kind != filedialog::Kind::Tessoa || elevated) : (elevated && !m_elevatedNavAvailable);
        if (kind != m_kind || opens != m_opens || copyOnly != m_copyOnly || elevated != m_elevated || tessoa != m_tessoa) {
            m_kind = kind;
            m_opens = opens;
            m_copyOnly = copyOnly;
            m_tessoa = tessoa;
            m_elevated = elevated;
            emit dialogKindChanged();
        }
        m_pathCopied = false;
        emit copyStateChanged();
        emit originChanged(); // that of another dialog, if any
        m_extensions.clear();
        m_requestId = 0;
        m_listPending = false;
        m_held.reset();
        if (!m_query.isEmpty()) {
            m_query.clear();
            emit queryChanged();
        }
        resetQuickView();
        m_results.clear();
        m_tags.clear();
        m_nothingFound = false;
        emit resultsReplaced();
    }
    if (m_preview && m_preview->isOpen() && (!m_window || !m_window->isActive()) && !previewOwnsForeground())
        closePreview();
    if (!hidden())
        lookAround(); // Explorer may show another folder by now
    updateAsking();
    follow();
    // Pulse puts its strip up as the dialog comes to the front, often after the
    // bar is placed: looked for again shortly (only while Pulse runs).
    if (::FindWindowW(kPulseStripClass, nullptr)) {
        for (const int ms : {50, 100, 150, 200, 300, 450, 700, 1000, 1500})
            QTimer::singleShot(ms, this, &DialogBar::lookForStrip);
    }
}

void DialogBar::lookForStrip()
{
    const std::optional<Placing> at = m_inFront && m_dialog ? placingOf(m_dialog) : std::nullopt;
    if (!at)
        return;
    const dialogbar::Taken before = m_taken;
    aroundStrips(*at, m_taken);
    if (m_taken != before)
        follow();
}

void DialogBar::dialogMoved()
{
    if (m_inFront)
        follow();
}

void DialogBar::dialogRestacked()
{
    // Its thread put windows in another Z-order, which it does often (a click
    // into it, a menu, an editor raising its panels): the bar is topmost
    // (win::followDialog) and stays where it is. A whole follow() only when it
    // is not showing so, or when the dialog is topmost too and no longer right
    // under it (it came up over the bar). Moves, shows and hides come as
    // events of their own.
    const auto topmost = [](HWND hwnd) { return (::GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0; };
    const HWND bar = m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    const bool stacked = bar && topmost(bar)
        && (m_elevated || !topmost(m_dialog) || ::GetWindow(m_dialog, GW_HWNDPREV) == bar);
    if (m_inFront && bar && m_visibility.isRevealed() && !m_dragged && !m_movingTo && stacked)
        return;
    dialogMoved();
}

void DialogBar::dialogDragged(bool dragged)
{
    m_dragged = dragged;
    if (dragged)
        hideWindow();
    else if (m_inFront)
        follow(); // where it was let go
}

void DialogBar::setOrigin(HWND dialog, const QString& from)
{
    m_originDialog = dialog;
    m_origin = from;
    emit originChanged();
}

void DialogBar::follow()
{
    if (!m_window || !m_dialog)
        return;
    // A dialog comes to the front before it shows; it may be minimised.
    if (m_dragged || hidden() || !::IsWindow(m_dialog) || !::IsWindowVisible(m_dialog) || ::IsIconic(m_dialog)) {
        hideWindow();
        return;
    }
    if (m_openDiag.dialog == m_dialog && m_openDiag.visibleMs < 0) {
        m_openDiag.visibleMs = std::max<qint64>(0,
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - m_openDiag.attachedAt).count());
    }
    makeRoom();
    if (m_restoring == m_dialog && ::IsZoomed(m_dialog) && m_moveTimeout.isActive()) {
        hideWindow(); // till it is restored
        return;
    }
    if (m_movingTo) { // the bar shows where it goes once the dialog is there
        const std::optional<Placing> at = placingOf(m_dialog);
        if (at && !::EqualRect(&at->frame, &*m_movingTo)) {
            hideWindow();
            return;
        }
        m_movingTo.reset();
        m_moveTimeout.stop();
    }
    place();
    showWindow();
}

// Once for each dialog: should the bar and two rows not fit by it on its
// screen (Place), it gets smaller there, its far edge staying: shorter for
// below, down to kMinDialogHeight; narrower for a side, down to
// kMinDialogWidth. Then it moves for the rest. Windows keeps a dialog's size
// for each program, so the next one comes up fitting. Maximised, it stays,
// unless it has no button to restore it with: Windows keeps that for the
// program too (once one was snapped to the top of the screen, say), and each
// of its dialogs comes up so, no edge to be dragged and the bar over its
// title. Restored first, then made room by. What the user does with it after
// stays.
void DialogBar::makeRoom()
{
    if (m_elevated) // never resize or move an elevated dialog's window across UIPI
        return;
    std::erase_if(m_roomMade, [](HWND dialog) { return !::IsWindow(dialog); });
    if (std::ranges::find(m_roomMade, m_dialog) != m_roomMade.end())
        return;
    if (::IsZoomed(m_dialog)) {
        if (m_restoring == m_dialog && m_moveTimeout.isActive())
            return; // on its way
        if (m_restoring == m_dialog || (::GetWindowLongPtrW(m_dialog, GWL_STYLE) & WS_MAXIMIZEBOX)) {
            m_roomMade.push_back(m_dialog); // the user's to restore, or it would not be
            return;
        }
        // Its size as restored is not known before: the bar shows once it is.
        m_restoring = m_dialog;
        if (m_openDiag.dialog == m_dialog)
            m_openDiag.makeRoom = u"restore"_s;
        m_moveTimeout.start();
        ::ShowWindowAsync(m_dialog, SW_SHOWNOACTIVATE);
        return;
    }
    m_roomMade.push_back(m_dialog);
    const std::optional<Placing> at = placingOf(m_dialog);
    RECT window {};
    if (!at || !::GetWindowRect(m_dialog, &window))
        return;
    const Placing around = aroundStrips(*at, m_taken); // the dialog's own frame is what moves
    if (m_place == Place::Auto
        && (barTopUnder(around) || fitsBy(around, Place::Right) || fitsBy(around, Place::Left)))
        return;
    const Place side = m_place == Place::Auto ? Place::Below : m_place;
    if (fitsBy(around, side))
        return;
    const RECT& frame = at->frame;
    const RECT& work = at->work;
    const qreal scale = at->screen->devicePixelRatio();
    const auto physical = [scale](int logical) { return qRound(logical * scale); };
    // An XP-style one may not lay itself out again.
    const bool resizable = ::GetWindowLongPtrW(m_dialog, GWL_STYLE) & WS_THICKFRAME;
    // A logical pixel more than fitsBy() wants: a dialog unaware of DPI
    // comes out a physical pixel off what it is given.
    const int below = physical(kGap + minimumPanelHeight() + 1) + m_taken.below;
    const int beside = physical(kGap + kSideWidth + 1);
    RECT to = frame;
    if (side == Place::Below) {
        std::tie(to.top, to.bottom) = roomAlong(frame.top, frame.bottom, work.top, work.bottom, below,
            physical(kMinDialogHeight), resizable);
    } else if (side == Place::Right) {
        std::tie(to.left, to.right) = roomAlong(frame.left, frame.right, work.left, work.right, beside,
            physical(kMinDialogWidth), resizable);
    } else {
        const auto [right, left] = roomAlong(-frame.right, -frame.left, -work.right, -work.left, beside,
            physical(kMinDialogWidth), resizable);
        to.left = -left;
        to.right = -right;
    }
    if (::EqualRect(&to, &frame))
        return;
    m_movingTo = to;
    if (m_openDiag.dialog == m_dialog)
        m_openDiag.makeRoom = u"resize"_s;
    m_moveTimeout.start();
    // The window's rect has borders the frame has not: each edge goes as far.
    // Not waiting for the dialog's thread: it moves, the bar follows.
    const int left = window.left + to.left - frame.left;
    const int top = window.top + to.top - frame.top;
    ::SetWindowPos(m_dialog, nullptr, left, top, window.right + to.right - frame.right - left,
        window.bottom + to.bottom - frame.bottom - top,
        SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
}

void DialogBar::toggleFocus()
{
    if (!isShown())
        return;
    if (m_window->isActive()) {
        back();
        return;
    }
    win::bringToFront(m_window);
    m_window->requestActivate();
    emit enteredByKey();
    if (m_visibility.isRevealed())
        QMetaObject::invokeMethod(m_window, "presentNumberHints");
}

void DialogBar::back()
{
    if (m_dialog && ::IsWindow(m_dialog))
        ::SetForegroundWindow(m_dialog); // ours is in front, so it may hand that on
}

QString DialogBar::explorerName() const
{
    return m_explorer.isEmpty() ? QString() : nameOf(m_explorer.constFirst());
}

QString DialogBar::explorerSource() const
{
    return m_explorerKinds.isEmpty() ? QString() : managerName(m_explorerKinds.constFirst());
}

QString DialogBar::originName() const
{
    return m_originDialog == m_dialog && !m_origin.isEmpty() ? nameOf(m_origin) : QString();
}

void DialogBar::setQuery(const QString& query)
{
    if (m_pathCopied && !query.isEmpty()) {
        m_pathCopied = false;
        emit copyStateChanged();
    }
    if (query == m_query)
        return;
    m_query = query;
    if (!m_query.trimmed().isEmpty())
        resetQuickView();
    emit queryChanged();
    m_held.reset(); // typed on: a key held for the rows before is not for these
    relist();
}

void DialogBar::resetQuickView()
{
    setQuickViewShown(dialogbar::QuickView::All);
}

// The view shown. The tabs chosen over 收藏 and 最近 stay chosen (GitHub #708).
void DialogBar::setQuickViewShown(dialogbar::QuickView view)
{
    if (m_quickView != view) {
        m_quickView = view;
        emit quickViewChanged();
    }
}

void DialogBar::setStateFile(const QString& file)
{
    m_stateFile = file;
    const ini::Store& state = ini::Store::of(m_stateFile);
    m_favoriteChoice = state.value(u"DialogBar/FavoriteGroup"_s).toString();
    const QString beforeRecent = m_recentGroup;
    m_recentGroup = state.value(u"DialogBar/RecentTab"_s).toString() == u"files" ? u"files"_s : QString();
    rebuildFavoriteGroups();
    if (m_recentGroup != beforeRecent)
        emit recentGroupChanged();
}

void DialogBar::setHover(bool on)
{
    if (on == m_hover)
        return;
    m_hover = on;
    if (!on)
        unpeek();
    emit resultOptionsChanged();
}

void DialogBar::peek(QuickView view)
{
    if (!m_hover || !isShown() || m_window->isActive() || m_dragged)
        return;
    const auto requested = static_cast<dialogbar::QuickView>(view);
    if (m_query.trimmed().isEmpty()) {
        const bool any = requested == dialogbar::QuickView::Favorites ? hasFavorites()
            : requested == dialogbar::QuickView::Recent             ? hasRecent()
                                                                    : m_suggestOnFocus && m_suggestSources.any();
        if (!any)
            return; // nothing to list there: as it is
        setQuickViewShown(requested);
    }
    const bool was = std::exchange(m_peek, true);
    if (!was)
        emit peekingChanged();
    if (m_query.trimmed().isEmpty())
        showSuggestions();
    if (!was)
        lookAround(); // Explorer may show another folder by now
    place();
}

void DialogBar::unpeek()
{
    if (!std::exchange(m_peek, false))
        return;
    if (m_window && !m_window->isActive()) {
        resetQuickView();
        if (m_window->isVisible())
            place();
    }
    emit peekingChanged();
}

void DialogBar::armTyping(HWND dialog)
{
    if (std::exchange(m_typingDialog, dialog) != dialog)
        emit typingDialogChanged();
}

void DialogBar::clearTyped()
{
    m_held.reset();
    if (!m_query.isEmpty()) {
        ++m_listings;
        m_requestId = 0;
        m_query.clear();
        emit queryChanged();
    }
    if (!m_browsed.isEmpty()) {
        m_browsed.clear();
        emit browsedFolderChanged();
    }
    resetQuickView();
    setRows({}, {}, {});
}

bool DialogBar::startTyping(HWND dialog, std::function<void(bool ready)> ready)
{
    if (!dialog || dialog != m_typingDialog || !isShown() || m_window->flags().testFlag(Qt::WindowDoesNotAcceptFocus))
        return false;
    finishTyping(false); // one still waiting
    clearTyped(); // a new search, as typing in a folder's window
    m_typedIn = true;
    m_typingReady = std::move(ready);
    m_typingWait.start();
    if (m_window->isActive()) {
        QMetaObject::invokeMethod(this, [this] { finishTyping(true); }, Qt::QueuedConnection);
    } else {
        win::bringToFront(m_window);
        m_window->requestActivate();
    }
    return true;
}

void DialogBar::finishTyping(bool ready)
{
    if (!m_typingReady)
        return;
    m_typingWait.stop();
    const auto done = std::exchange(m_typingReady, nullptr);
    ready = ready && m_window && m_window->isActive();
    if (!ready)
        m_typedIn = false;
    done(ready);
}

void DialogBar::ensureQuickViewAvailable()
{
    if ((m_quickView == dialogbar::QuickView::Favorites && !hasFavorites())
        || (m_quickView == dialogbar::QuickView::Recent && !hasRecent()))
        resetQuickView();
}

bool DialogBar::showGroupStrip() const noexcept
{
    if (!m_window || !((m_window->isActive() && !m_listHeld) || m_peek || previewOwnsForeground()) || !m_query.trimmed().isEmpty())
        return false;
    return (m_quickView == dialogbar::QuickView::Favorites && !m_favoriteGroups.isEmpty())
        || (m_quickView == dialogbar::QuickView::Recent && !m_recentFiles.isEmpty());
}

QVariantList DialogBar::recentGroups() const
{
    if (m_recentFiles.isEmpty())
        return {};
    return {QVariantMap {{u"id"_s, QString()}, {u"name"_s, tr("文件夹")}, {u"count"_s, static_cast<int>(m_recent.size())}},
        QVariantMap {{u"id"_s, u"files"_s}, {u"name"_s, tr("文件")}, {u"count"_s, static_cast<int>(m_recentFiles.size())}}};
}

void DialogBar::recentChanged()
{
    emit recentGroupsChanged();
}

void DialogBar::setRecentGroup(const QString& groupId)
{
    const QString next = groupId == u"files" ? groupId : QString();
    if (next == m_recentGroup)
        return;
    m_recentGroup = next;
    if (!m_stateFile.isEmpty())
        ini::Store::of(m_stateFile).setValue(u"DialogBar/RecentTab"_s, next);
    emit recentGroupChanged();
    if (m_quickView == dialogbar::QuickView::Recent && m_query.trimmed().isEmpty()) {
        showSuggestions();
        if (m_window && m_window->isVisible())
            place();
    }
}

void DialogBar::stepGroup(int delta)
{
    if (!showGroupStrip())
        return;
    const bool favorites = m_quickView == dialogbar::QuickView::Favorites;
    const QVariantList groups = favorites ? m_favoriteGroups : recentGroups();
    const QString current = favorites ? m_favoriteGroup : m_recentGroup;
    qsizetype at = 0;
    for (qsizetype i = 0; i < groups.size(); ++i) {
        if (groups[i].toMap().value(u"id"_s).toString() == current)
            at = i;
    }
    const qsizetype count = groups.size(); // round and round
    const QString next = groups[((at + delta) % count + count) % count].toMap().value(u"id"_s).toString();
    if (favorites)
        setFavoriteGroup(next);
    else
        setRecentGroup(next);
}

void DialogBar::rebuildFavoriteGroups()
{
    QVariantList next;
    const FavoriteGroupList storeGroups = m_favorites ? m_favorites->groups() : FavoriteGroupList();
    if (!storeGroups.isEmpty() && !m_favoritesThere.isEmpty()) {
        QHash<QString, int> counts;
        int ungrouped = 0;
        for (const QString& gid : std::as_const(m_favoriteGroupIds)) {
            if (gid.isEmpty())
                ++ungrouped;
            else
                ++counts[gid];
        }
        bool anyGrouped = false;
        for (const FavoriteGroup& g : storeGroups) {
            if (counts.value(g.id, 0) > 0) {
                anyGrouped = true;
                break;
            }
        }
        if (anyGrouped) {
            next.append(QVariantMap {{u"id"_s, QString()}, {u"name"_s, tr("全部")}, {u"count"_s, static_cast<int>(m_favoritesThere.size())}});
            for (const FavoriteGroup& g : storeGroups) {
                const int c = counts.value(g.id, 0);
                if (c > 0)
                    next.append(QVariantMap {{u"id"_s, g.id}, {u"name"_s, g.name}, {u"count"_s, c}});
            }
            if (ungrouped > 0)
                next.append(QVariantMap {{u"id"_s, kUngroupedFavoriteFilter.toString()}, {u"name"_s, tr("未分组")}, {u"count"_s, ungrouped}});
        }
    }
    // The group chosen, where it has something to list here; else all of them.
    const bool listed = std::ranges::any_of(next, [&](const QVariant& item) {
        return item.toMap().value(u"id"_s).toString() == m_favoriteChoice;
    });
    QString nextSelected = listed ? m_favoriteChoice : QString();
    const bool groupsChanged = next != m_favoriteGroups;
    const bool selChanged = nextSelected != m_favoriteGroup;
    m_favoriteGroups = std::move(next);
    m_favoriteGroup = std::move(nextSelected);
    if (groupsChanged)
        emit favoriteGroupsChanged();
    if (selChanged)
        emit favoriteGroupChanged();
}

void DialogBar::setFavoriteGroup(const QString& groupId)
{
    QString next;
    if (!m_favoriteGroups.isEmpty() && !groupId.isEmpty()) {
        const bool valid = std::ranges::any_of(m_favoriteGroups, [&](const QVariant& item) {
            return item.toMap().value(u"id"_s).toString() == groupId;
        });
        if (valid)
            next = groupId;
    }
    if (next == m_favoriteGroup)
        return;
    m_favoriteGroup = next;
    m_favoriteChoice = next;
    if (!m_stateFile.isEmpty())
        ini::Store::of(m_stateFile).setValue(u"DialogBar/FavoriteGroup"_s, next);
    emit favoriteGroupChanged();
    if (m_quickView == dialogbar::QuickView::Favorites && m_query.trimmed().isEmpty()) {
        showSuggestions();
        if (m_window && m_window->isVisible())
            place();
    }
}

void DialogBar::toggleQuickView(QuickView view)
{
    const auto requested = static_cast<dialogbar::QuickView>(view);
    const bool available = requested == dialogbar::QuickView::Favorites ? hasFavorites()
        : requested == dialogbar::QuickView::Recent                     ? hasRecent()
                                                                        : true;
    const dialogbar::QuickView next = dialogbar::toggleQuickView(m_quickView, requested, available);
    // Keyboard toggle (Alt+B / Alt+R) right after double-Ctrl opens immediately
    // without waiting out the mouse-click hold; a mouse click on the button from
    // an unfocused bar lets the queued post-release place() expand smoothly.
    if (m_listHeld && !m_clickSeen) {
        m_listHeld = false;
        m_listHold.stop();
    }
    const bool queryWasNonEmpty = !m_query.isEmpty();
    if (next == m_quickView && !queryWasNonEmpty)
        return;
    setQuickViewShown(next);
    if (queryWasNonEmpty) {
        ++m_listings;
        m_requestId = 0;
        m_held.reset();
        m_query.clear();
        if (!m_browsed.isEmpty()) {
            m_browsed.clear();
            emit browsedFolderChanged();
        }
        emit queryChanged();
    }
    if (m_inFront && isShown() && !m_window->isActive() && !m_window->flags().testFlag(Qt::WindowDoesNotAcceptFocus)) {
        win::bringToFront(m_window);
        m_window->requestActivate();
    }
    showSuggestions();
    if (m_quickView != dialogbar::QuickView::All)
        lookAround();
}

void DialogBar::setPreview(FilePreview* preview)
{
    m_preview = preview;
}

void DialogBar::setJumpHotkey(const QString& shortcut)
{
    if (m_jumpHotkey == shortcut)
        return;
    m_jumpHotkey = shortcut;
    emit resultOptionsChanged();
}

void DialogBar::setPreviewHotkey(const QString& shortcut)
{
    const QString value = shortcut.isEmpty() ? QString() : previewkeys::normalized(shortcut);
    if ((!shortcut.isEmpty() && value.isEmpty()) || m_previewHotkey == value)
        return;
    m_previewHotkey = value;
    m_previewSequence = QKeySequence::fromString(value, QKeySequence::PortableText);
    emit resultOptionsChanged();
}

bool DialogBar::isPreviewKey(int key, int modifiers) const
{
    return previewkeys::matches(m_previewSequence, key, modifiers);
}

bool DialogBar::takesSpacePreview(int key, int modifiers, bool queryEmpty, bool selectionMoved) const
{
    if (key != Qt::Key_Space)
        return false;
    if ((Qt::KeyboardModifiers(modifiers) & ~Qt::KeypadModifier) != Qt::NoModifier)
        return false;
    return previewkeys::spacePreviews(m_previewHotkey == u"Space", true, queryEmpty, selectionMoved);
}

bool DialogBar::previewOpen() const
{
    return m_preview && m_preview->isOpen();
}

bool DialogBar::previewOwnsForeground() const
{
    return m_preview && m_preview->ownsForeground();
}

void DialogBar::togglePreview(int row)
{
    if (!m_preview)
        return;
    m_preview->forgetClosedExternal();
    const SearchResult* r = m_results.at(row);
    std::optional<FilePreview::Item> item;
    if (r && !r->isApp() && !r->missing && !r->offline && !r->path.isEmpty()) {
        FilePreview::Item shown {r->path, r->name, r->isDir};
        if (!m_query.trimmed().isEmpty() && m_browsed.isEmpty())
            shown.words = parseQuery(kinds().words).highlights;
        item = std::move(shown);
    }
    if (m_preview->isOpen()) {
        if (!item || m_preview->isShowing(item->path))
            m_preview->close();
        else
            m_preview->show(*item);
        return;
    }
    if (!item) {
        flash(r ? tr("这一行没有可预览的文件") : tr("没有选中的结果"));
        return;
    }
    m_preview->show(*item);
}

bool DialogBar::closePreview()
{
    if (!m_preview)
        return false;
    m_preview->forgetClosedExternal();
    if (!m_preview->isOpen())
        return false;
    m_preview->close();
    return true;
}

void DialogBar::chooseRow(int row)
{
    m_currentRow = row;
    followPreview();
}

void DialogBar::followPreview()
{
    if (!m_preview || !m_preview->isOpen())
        return;
    if (m_results.count() == 0 && !m_preview->showsElsewhere()) {
        m_preview->close();
        return;
    }
    const SearchResult* r = m_results.at(m_currentRow);
    std::optional<FilePreview::Item> item;
    if (r && !r->isApp() && !r->missing && !r->offline && !r->path.isEmpty()) {
        FilePreview::Item shown {r->path, r->name, r->isDir};
        if (!m_query.trimmed().isEmpty() && m_browsed.isEmpty())
            shown.words = parseQuery(kinds().words).highlights;
        item = std::move(shown);
    }
    m_preview->follow(item);
}

void DialogBar::previewHover(int row)
{
    if (!m_previewFollowsPointer || !m_preview || !m_preview->isOpen() || row < 0 || row >= m_results.count())
        return;
    const SearchResult* r = m_results.at(row);
    std::optional<FilePreview::Item> item;
    if (r && !r->isApp() && !r->missing && !r->offline && !r->path.isEmpty()) {
        FilePreview::Item shown {r->path, r->name, r->isDir};
        if (!m_query.trimmed().isEmpty() && m_browsed.isEmpty())
            shown.words = parseQuery(kinds().words).highlights;
        item = std::move(shown);
    }
    m_preview->follow(item);
}

void DialogBar::previewPointerMoved()
{
    if (m_previewFollowsPointer && m_preview)
        m_preview->postponeHandler();
}

QRectF DialogBar::previewWindowArea() const
{
    const QQuickWindow* window = m_preview && m_preview->isOpen() ? m_preview->window() : nullptr;
    return window && window->isVisible() ? QRectF(window->geometry()) : QRectF();
}

bool DialogBar::copyPreviewSelection()
{
    const QString text = m_preview && m_preview->isOpen() ? m_preview->selectedText() : QString();
    if (text.isEmpty())
        return false;
    QGuiApplication::clipboard()->setText(text);
    return true;
}

bool DialogBar::previewTakesSelectAll() const
{
    if (!m_preview || !m_preview->isOpen() || !m_preview->hasText())
        return false;
    if (m_preview->textInteracted())
        return true;
    if (const QQuickWindow* window = m_preview->window(); window && window->isVisible()
        && window->geometry().contains(QCursor::pos()))
        return true;
    return false;
}

bool DialogBar::selectAllPreviewText()
{
    return m_preview && m_preview->isOpen() && m_preview->hasText() && m_preview->selectAll();
}

void DialogBar::clearPreviewTextInteracted()
{
    if (m_preview)
        m_preview->clearTextInteracted();
}

bool DialogBar::scrollPreview(int action)
{
    if (!m_preview || !m_preview->isOpen() || !m_preview->canScroll())
        return false;
    return m_preview->scroll(static_cast<FilePreview::ScrollAction>(action));
}

bool DialogBar::previewTakesZoom() const
{
    if (m_preview && m_preview->isOpen() && m_preview->canZoom()) {
        if (const QQuickWindow* window = m_preview->window(); window && window->isVisible()
            && window->geometry().contains(QCursor::pos()))
            return true;
    }
    return false;
}

bool DialogBar::zoomPreview(int action)
{
    if (!m_preview || !m_preview->isOpen() || !m_preview->canZoom())
        return false;
    return m_preview->zoom(static_cast<FilePreview::ZoomAction>(action));
}

void DialogBar::setResultOptions(bool showModified, bool thumbnails, const QString& numberKeys)
{
    m_results.setThumbnails(thumbnails);
    const QString keys = numberKeys == u"off" ? QString() : numberKeys;
    if (showModified == m_showModified && keys == m_numberKeys)
        return;
    m_showModified = showModified;
    m_numberKeys = keys;
    emit resultOptionsChanged();
}

void DialogBar::setSearchLogo(bool on)
{
    if (on == m_searchLogo)
        return;
    m_searchLogo = on;
    emit resultOptionsChanged();
}

void DialogBar::setNumberHints(const QString& hints)
{
    if (hints == m_numberHints)
        return;
    m_numberHints = hints;
    emit resultOptionsChanged();
}

void DialogBar::setLetterJump(bool on, const QString& key, const QString& keys)
{
    if (on == m_letterJump && key == m_letterJumpKey && keys == m_letterJumpKeys)
        return;
    m_letterJump = on;
    m_letterJumpKey = key;
    m_letterJumpKeys = keys;
    emit resultOptionsChanged();
}

void DialogBar::setLetterJumpOnOpen(bool on)
{
    if (on == m_letterJumpOnOpen)
        return;
    m_letterJumpOnOpen = on;
    emit resultOptionsChanged();
}

void DialogBar::setLetterJumpOnOpenDelayMs(int delayMs)
{
    if (m_letterJumpOnOpenDelayMs == delayMs)
        return;
    m_letterJumpOnOpenDelayMs = delayMs;
    emit resultOptionsChanged();
}

void DialogBar::setNumberKeysLeft(unsigned digits)
{
    if (digits == m_numberKeysLeft)
        return;
    m_numberKeysLeft = digits;
    emit resultOptionsChanged();
}

void DialogBar::pressNumber(int number)
{
    if (number < 1 || number > 9 || m_numberKeys.isEmpty() || holdUntilShown(number, false))
        return;
    emit numberPressed(number);
}

bool DialogBar::holdUntilShown(int number, bool open)
{
    if (!m_listPending)
        return false;
    m_held = {number, open};
    return true;
}

void DialogBar::setScope(bool folderOnly, bool folderFirst)
{
    if (m_folderOnly == folderOnly && m_folderFirst == folderFirst)
        return;
    // Alone, the folder is searched the same either way: only the way back differs.
    const bool searchChanges = m_folderOnly != folderOnly || !folderOnly;
    m_folderOnly = folderOnly;
    if (std::exchange(m_folderFirst, folderFirst) != folderFirst)
        emit scopeChanged();
    refreshScope();
    if (searchChanges && m_dialog && !m_query.trimmed().isEmpty())
        relist();
}

void DialogBar::toggleFolderOnly()
{
    setScope(!m_folderOnly, m_folderFirst);
    emit folderOnlyRequested(m_folderOnly);
}

void DialogBar::setSuggestOnFocus(bool on)
{
    if (m_suggestOnFocus == on)
        return;
    m_suggestOnFocus = on;
    if (m_window && m_window->isActive() && m_query.trimmed().isEmpty())
        showSuggestions(); // the list as it is to be: up, or gone
}

void DialogBar::setSuggestionSources(SuggestionSources sources)
{
    if (m_suggestSources == sources)
        return;
    const bool hadFavorites = hasFavorites();
    const bool hadRecent = hasRecent();
    const bool newlyEnabled = (sources.clipboard && !m_suggestSources.clipboard)
        || (sources.favorites && !m_suggestSources.favorites)
        || (sources.recent && !m_suggestSources.recent);
    m_suggestSources = sources;
    if (!m_suggestSources.favorites) {
        m_favoritesThere.clear();
        m_favoriteGroupIds.clear();
        rebuildFavoriteGroups();
    }
    if (!m_suggestSources.recent) {
        m_recent.clear();
        m_recentFiles.clear();
        recentChanged();
    }
    if (!m_suggestSources.any())
        m_suggestionsAsked = false;
    ensureQuickViewAvailable();
    if (hasFavorites() != hadFavorites || hasRecent() != hadRecent)
        emit quickViewsChanged();
    if (newlyEnabled && m_dialog)
        lookAround(); // scan sources skipped while disabled
    if (m_window && m_window->isActive() && m_query.trimmed().isEmpty())
        showSuggestions();
}

bool DialogBar::askSuggestions()
{
    if (!dialogbar::canAskSuggestions(m_suggestSources, m_suggestOnFocus, m_suggestionsAsked, m_query, m_quickView))
        return false;
    m_suggestionsAsked = true;
    showSuggestions();
    return true;
}

QString DialogBar::scopeName() const
{
    return m_scopeFolder.isEmpty() ? QString() : nameOf(m_scopeFolder);
}

QString DialogBar::currentFolder() const
{
    if (m_tessoa)
        return m_pickerFolder; // never wait for Tessoa's pipe on the GUI thread
    return m_dialog ? QString::fromStdWString(filedialog::currentFolder(m_dialog)) : QString();
}

// Where the dialog is now: it may have gone elsewhere since the last look.
void DialogBar::refreshScope()
{
    // Not read at all while the whole PC is searched.
    m_dialogFolder = m_folderOnly || m_folderFirst || m_typedIn ? currentFolder() : QString();
    const QString folder = m_folderOnly ? m_dialogFolder : QString();
    if (folder == m_scopeFolder)
        return;
    m_scopeFolder = folder;
    emit scopeChanged();
}

void DialogBar::relist()
{
    ++m_listings; // one on its way is for what was typed before
    m_listPending = true;
    refreshScope();
    const pathtext::TypedPath typed = pathtext::splitTyped(m_query);
    if (typed.folder != m_browsed) {
        m_browsed = typed.folder;
        emit browsedFolderChanged();
    }
    if (m_query.trimmed().isEmpty())
        showSuggestions();
    else if (!typed.folder.isEmpty())
        browse(typed);
    else
        search();
}

void DialogBar::setKinds(const FileTypes& types, const QString& folderKeyword, const QuickFilters& filters)
{
    if (types == m_fileTypes && folderKeyword == m_folderKeyword && filters == m_quickFilters)
        return;
    m_fileTypes = types;
    m_folderKeyword = folderKeyword;
    m_quickFilters = filters;
    if (m_dialog && !m_query.trimmed().isEmpty())
        relist(); // a keyword typed may mean something else now
}

QString DialogBar::keywordSpaceCompletion(const QString& text) const
{
    if (!m_typeKeywordSpace)
        return {};
    return keywordCompleted(text, m_fileTypes, m_folderKeyword, m_quickFilters);
}

dialogbar::KindQuery DialogBar::kinds() const
{
    return dialogbar::kindQuery(m_query, m_fileTypes, m_folderKeyword, m_quickFilters, foldersOnly());
}

void DialogBar::search()
{
    // Its keywords, as the launcher's box reads them (GitHub #552): ":doc
    // 报告" files of that kind, ":folder" folders, a quick filter's narrows
    // the rest; named alone, they list what they let through.
    const dialogbar::KindQuery named = kinds();
    SearchEngine::Request request;
    request.text = named.words;
    // The whole PC as anywhere: the bar is mostly for going elsewhere (GitHub
    // #507). Chosen in the settings, where the dialog is first, then
    // everywhere else, as typing in a folder's window (当前文件夹优先), the
    // box ours (favorites and their keywords as anywhere); or only there
    // (GitHub #286). Typed into from the dialog's file list: where it is
    // first, whatever is chosen but that folder alone.
    dialogbar::SearchScope scope = dialogbar::searchScope(m_folderOnly, m_folderFirst || m_typedIn, m_dialogFolder);
    request.currentFolder = std::move(scope.currentFolder);
    request.currentFolderOnly = scope.currentFolderOnly;
    request.ownBox = true;
    // A folder picker: folders alone (each its own best, not those of the
    // best matches of all); where to save: folders first.
    request.scope = foldersOnly() || named.scope == Scope::Folders ? Scope::Folders : Scope::Files;
    request.extensions = named.extensions;
    request.typeFolders = named.typeFolders;
    request.conditions = named.conditions;
    request.browse = named.named();
    if (m_favorites && !m_folderOnly) {
        const QString& raw = named.named() ? named.words : m_query;
        if (const qsizetype at = typedFolderKeyword(m_favorites->items(), raw); at >= 0) {
            const Favorite& fav = m_favorites->items()[at];
            request.text = folderKeywordWords(fav, raw);
            request.currentFolder = fav.path;
            request.currentFolderOnly = true;
            request.browse = true;
        }
    }
    request.kindOrder = m_kind == filedialog::Kind::Save ? KindOrder::FoldersFirst : KindOrder::FilesFirst;
    request.preferredFolders = m_preferredFolders;
    request.excludedTypes = m_excludedTypes;
    request.excludedFileNames = m_excludedFileNames;
    request.matchChineseVariants = m_matchChineseVariants;
    request.fuzzyMode = m_fuzzyMode;
    if (m_recordHistory && m_history) {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        request.history = m_history->ranked(named.words, now);
        request.historyAffinity = m_history->affinities(named.words, now);
    }
    if (m_favorites) {
        request.favorites = m_favorites->items();
        request.favoriteGroups = m_favorites->groups();
    }
    m_requestId = m_engine->submit(std::move(request));
}

bool DialogBar::ofFileType(const SearchResult& r) const
{
    return dialogbar::hasExtension(r.name, m_extensions);
}

void DialogBar::onResults(quint64 id, const SearchResults& results)
{
    if (id == 0 || id != m_requestId)
        return; // the launcher's, or superseded
    SearchResults rows;
    for (const SearchResult& r : results) {
        if (!r.isApp() && !r.missing && (r.isDir || !foldersOnly()))
            rows.append(r);
    }
    // The favorites before all (the engine puts the first few first; here
    // all of them), then what is in the dialog's folder; files of the type
    // the Open dialog shows first, where to save (a Save dialog) folders
    // first, files after (to save over).
    std::function<bool(const SearchResult&)> shownType;
    if (!m_extensions.isEmpty())
        shownType = [this](const SearchResult& r) { return ofFileType(r); };
    dialogbar::arrangeFound(rows, shownType, m_kind == filedialog::Kind::Save);
    QStringList tags;
    for (const SearchResult& r : std::as_const(rows))
        tags.append(r.favorite ? favoriteTag(r.favoriteKeyword, r.favoriteGroup) : QString());
    // A dialog that takes programs (打开方式 › 在电脑上选择应用): an app's
    // name finds its program, before all, tagged with what the app is called.
    const dialogbar::KindQuery named = kinds();
    if (const auto apps = m_apps ? m_apps->apps() : nullptr;
        apps && (m_kind == filedialog::Kind::Open || m_kind == filedialog::Kind::Legacy) && !foldersOnly() && !named.named()
        && m_extensions.contains(u"exe"_s)) {
        dialogbar::AppPrograms programs
            = dialogbar::appPrograms(*apps, named.words, m_extensions, m_fuzzyMode, kAppProgramsShown, m_scopeFolder,
                m_matchChineseVariants);
        for (qsizetype i = programs.rows.size() - 1; i >= 0; --i) {
            SearchResult& program = programs.rows[i];
            const QFileInfo file(program.path);
            if (!file.isFile())
                continue; // uninstalled since, its shortcut left behind
            program.size = file.size();
            program.modified = static_cast<std::uint32_t>(std::max<qint64>(0, file.lastModified(QTimeZone::UTC).toSecsSinceEpoch()));
            for (qsizetype row = rows.size() - 1; row >= 0; --row) { // found by its own name too: once, as the app's
                if (pathtext::samePath(rows[row].path, program.path)) {
                    rows.removeAt(row);
                    tags.removeAt(row);
                }
            }
            rows.prepend(std::move(program));
            tags.prepend(programs.names[i]);
            ++m_foundAppPrograms;
        }
    }
    const ParsedQuery parsed = parseQuery(named.words); // not its keywords: they name no part of a name
    // Nothing is named as typed and every row a guess: a line over the list
    // says so, else they pass for hits and Enter takes the dialog to one. Not
    // with a program found by its name, first in the list: that one is a hit.
    const Approximation approximation = m_foundAppPrograms > 0 ? Approximation::None : approximationOf(rows);
    setRows(std::move(rows), std::move(tags), parsed.highlights, false, parsed.fuzzyHighlights, approximation);
}

void DialogBar::browse(const pathtext::TypedPath& typed)
{
    m_requestId = 0; // the search's results are for what was typed before
    const int listing = m_listings;
    const bool foldersOnly = this->foldersOnly();
    m_lister.post([this, listing, typed, foldersOnly] {
        if (listing != m_listings)
            return; // typed on
        SearchResults rows = pathtext::listTyped(typed, foldersOnly, kMaxListed);
        QMetaObject::invokeMethod(this, [this, listing, typed, rows = std::move(rows)]() mutable {
            if (listing != m_listings)
                return;
            // Folders first (as Explorer lists them), then files of the Open dialog's type.
            if (!m_extensions.isEmpty())
                std::ranges::stable_partition(rows, [this](const SearchResult& r) { return r.isDir || ofFileType(r); });
            QStringList tags(rows.size());
            if (!rows.isEmpty() && typed.name.isEmpty() && rows.constFirst().path == typed.folder)
                tags.first() = tr("输入的路径");
            setRows(std::move(rows), std::move(tags), parseQuery(typed.name).highlights);
        }, Qt::QueuedConnection);
    });
}

QString DialogBar::approximateLead() const
{
    return m_approximation == Approximation::None ? QString() : tr("没找到");
}

QString DialogBar::approximateNote() const
{
    switch (m_approximation) {
    case Approximation::Fuzzy:
        return tr("下面是相近的：");
    case Approximation::Reading:
        return tr("下面是读音相近的：");
    case Approximation::None:
        break;
    }
    return {};
}

void DialogBar::setRows(SearchResults rows, QStringList tags, const QStringList& highlights, bool refresh,
    const QStringList& fuzzyHighlights, Approximation approximation)
{
    m_listPending = false;
    // Then a key pressed for these rows: once the view has them (resultsReplaced).
    const auto deliverHeld = qScopeGuard([this] {
        if (const auto held = std::exchange(m_held, std::nullopt))
            emit heldKey(held->first, held->second);
    });
    // Where the dialog is: going there changes nothing.
    const QString here = currentFolder();
    if (!here.isEmpty()) {
        for (qsizetype i = 0; i < rows.size(); ++i) {
            if (rows[i].isDir && pathtext::sameFolder(rows[i].path, here))
                tags[i] = tr("当前位置");
        }
    }
    // A look around that found nothing new: the selection stays.
    const int appPrograms = std::exchange(m_foundAppPrograms, 0); // onResults': the first rows of these
    bool same = refresh && !m_nothingFound && approximation == m_approximation && tags == m_tags && rows.size() == m_results.count();
    for (qsizetype i = 0; same && i < rows.size(); ++i) {
        const SearchResult* shown = m_results.at(static_cast<int>(i));
        same = shown && shown->path == rows[i].path && shown->isDir == rows[i].isDir;
    }
    if (same)
        return;
    m_nothingFound = rows.isEmpty();
    m_approximation = approximation;
    m_appPrograms = appPrograms;
    m_tags = std::move(tags);
    m_results.assign(std::move(rows), highlights, fuzzyHighlights, m_matchChineseVariants);
    emit resultsReplaced();
    if (m_preview && m_preview->isOpen())
        QMetaObject::invokeMethod(this, &DialogBar::followPreview, Qt::QueuedConnection);
    if (m_window && m_window->isVisible())
        place();
}

void DialogBar::showSuggestions(bool refresh)
{
    m_requestId = 0;
    if (!suggesting()) { // until something is typed, or ↓ asks for them (GitHub #417, #438)
        setRows({}, {}, {}, refresh);
        return;
    }
    dialogbar::SuggestionInputs inputs;
    inputs.explorer = m_explorer;
    inputs.explorerTags.reserve(m_explorer.size());
    for (qsizetype i = 0; i < m_explorer.size(); ++i)
        inputs.explorerTags.append(managerName(m_explorerKinds.value(i)));
    inputs.clipboard = m_clipboard;
    inputs.clipboardIsDir = m_clipboardIsDir;
    inputs.clipboardTag = tr("剪贴板");
    const bool filterByGroup = m_quickView == dialogbar::QuickView::Favorites && !m_favoriteGroup.isEmpty();
    inputs.favorites.reserve(m_favoritesThere.size());
    inputs.favoriteTags.reserve(m_favoritesThere.size());
    for (qsizetype i = 0; i < m_favoritesThere.size(); ++i) {
        if (filterByGroup) {
            const QString gid = m_favoriteGroupIds.value(i);
            const bool match = m_favoriteGroup == kUngroupedFavoriteFilter ? gid.isEmpty() : gid == m_favoriteGroup;
            if (!match)
                continue;
        }
        const SearchResult& f = m_favoritesThere[i];
        inputs.favorites.append(f);
        inputs.favoriteTags.append(favoriteTag(f.favoriteKeyword, f.favoriteGroup));
    }
    inputs.recent = m_recent;
    inputs.recentFiles = m_recentFiles;
    inputs.showRecentFiles = !m_recentGroup.isEmpty() && !m_recentFiles.isEmpty();
    inputs.recentTag = tr("最近");
    inputs.foldersOnly = foldersOnly();
    inputs.maxExplorer = kMaxExplorer;
    inputs.maxAllRecent = kMaxAllRecent;
    dialogbar::SuggestionList list = dialogbar::buildSuggestions(inputs, m_suggestSources, nameOf, m_quickView);
    setRows(std::move(list.rows), std::move(list.tags), {}, refresh);
    if (m_window && m_window->isVisible() && showGroupStrip() != (m_groupStripHeight > 0))
        place();
}

void DialogBar::lookAround()
{
    const int lookup = ++m_lookups;
    struct Found {
        QStringList explorer;
        QList<filemanager::Kind> explorerKinds;
        bool firstManualOnly = false;
        QStringList recent;
        SearchResults favorites;
        QStringList favoriteGroupIds;
        QString clipboard;
        bool clipboardIsDir = false;
        QStringList extensions;
        QStringList recentFiles;
    };
    const HWND dialog = m_dialog;
    const bool foldersOnly = this->foldersOnly();
    const bool listFiles = m_opens && !foldersOnly; // the recent ones: files too
    const bool recordHistory = m_recordHistory;
    const SuggestionSources sources = m_suggestSources;
    QList<recentfolders::TimedPath> history;
    if (recordHistory && sources.recent && m_history) {
        const auto apps = m_apps ? m_apps->apps() : nullptr;
        history = recentfolders::fromHistory(*m_history, apps.get());
    }
    FavoriteList favorites = m_favorites && sources.favorites ? m_favorites->items() : FavoriteList();
    FavoriteGroupList favoriteGroups = m_favorites && sources.favorites ? m_favorites->groups() : FavoriteGroupList();
    const bool picker = m_kind == filedialog::Kind::Tessoa && !m_copyOnly;
    const QString dialogProgram = m_dialogApp;
    m_worker.post([this, lookup, dialog, dialogProgram, picker, foldersOnly, listFiles, recordHistory, sources,
                      history = std::move(history), favorites = std::move(favorites),
                      favoriteGroups = std::move(favoriteGroups)] {
        if (lookup != m_lookups)
            return; // another is on its way
        const auto startedAt = std::chrono::steady_clock::now();
        const auto msSince = [](std::chrono::steady_clock::time_point t) {
            return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t).count();
        };
        if (picker) {
            // Refresh the search scope before other file managers answer (some
            // may take seconds). A newer lookup or a different dialog wins.
            const QString folder = QString::fromStdWString(filedialog::currentFolder(dialog));
            QMetaObject::invokeMethod(this, [this, lookup, dialog, folder] {
                if (lookup != m_lookups || dialog != m_dialog || folder == m_pickerFolder)
                    return;
                m_pickerFolder = folder;
                if (m_folderOnly || m_folderFirst || m_typedIn)
                    relist();
            }, Qt::QueuedConnection);
        }
        Found found;
        // Open file manager folders also power the quick-jump button and auto-jump prompt.
        auto stepAt = std::chrono::steady_clock::now();
        for (const filemanager::Folder& folder : filemanager::openFolders()) {
            if (found.explorer.isEmpty())
                found.firstManualOnly = folder.manualOnly;
            found.explorer.append(QString::fromStdWString(folder.path));
            found.explorerKinds.append(folder.shownIn);
        }
        const qint64 openFoldersMs = msSince(stepAt);
        const LocalDrives drives;
        stepAt = std::chrono::steady_clock::now();
        if (dialog)
            found.extensions = pathtext::filterExtensions(QString::fromStdWString(filedialog::fileType(dialog)));
        const qint64 fileTypeMs = msSince(stepAt);
        stepAt = std::chrono::steady_clock::now();
        if (recordHistory && sources.recent) {
            m_recentReader.recheck(); // this list may wait: whether each is there, asked now
            // Beside a dialog that opens files, the files used lately that it
            // shows too, apart from the folders (GitHub #686).
            std::function<bool(const QString&)> listFile;
            if (listFiles) {
                listFile = [&found](const QString& path) {
                    return found.extensions.isEmpty() || dialogbar::hasExtension(path, found.extensions);
                };
            }
            found.recent = m_recentReader.read(history, kMaxRecent, listFile, listFiles ? &found.recentFiles : nullptr);
        }
        const qint64 recentMs = msSince(stepAt);
        stepAt = std::chrono::steady_clock::now();
        if (sources.favorites) {
            for (const Favorite& f : favorites) { // one on a network drive or share is kept unasked
                if (!f.isFileOrFolder() || (foldersOnly && f.kind != Favorite::Kind::Folder))
                    continue;
                const bool isDir = f.kind == Favorite::Kind::Folder;
                if (drives.contain(f.path)) {
                    const DWORD attributes = attributesOf(f.path);
                    if (attributes == INVALID_FILE_ATTRIBUTES || bool(attributes & FILE_ATTRIBUTE_DIRECTORY) != isDir)
                        continue;
                }
                const QString groupName = favoriteGroupName(favoriteGroups, f.group);
                SearchResult r;
                r.path = f.path;
                r.name = f.name;
                r.isDir = isDir;
                r.favorite = true;
                r.favoriteKeyword = f.keyword;
                r.favoriteGroup = groupName;
                found.favorites.append(r);
                found.favoriteGroupIds.append(groupName.isEmpty() ? QString() : f.group);
            }
        }
        const qint64 favoritesMs = msSince(stepAt);
        stepAt = std::chrono::steady_clock::now();
        if (sources.clipboard) {
            const QString path = clipboardPath();
            const DWORD attributes = drives.contain(path) ? attributesOf(path) : INVALID_FILE_ATTRIBUTES;
            if (attributes != INVALID_FILE_ATTRIBUTES) {
                found.clipboardIsDir = foldersOnly || (attributes & FILE_ATTRIBUTE_DIRECTORY);
                found.clipboard = (attributes & FILE_ATTRIBUTE_DIRECTORY) || !foldersOnly ? path : parentOf(path);
            }
        }
        const qint64 clipboardMs = msSince(stepAt);
        const qint64 totalMs = msSince(startedAt);
        if (totalMs >= 200 && diagnostics::enabled()) {
            diagnostics::record(u"dialog-bar-slow-look"_s, QJsonObject {
                {u"program"_s, dialogProgram},
                {u"total_ms"_s, totalMs},
                {u"open_folders_ms"_s, openFoldersMs},
                {u"file_type_ms"_s, fileTypeMs},
                {u"recent_ms"_s, recentMs},
                {u"favorites_ms"_s, favoritesMs},
                {u"clipboard_ms"_s, clipboardMs},
            });
        }

        QMetaObject::invokeMethod(this, [this, lookup, dialog, found = std::move(found)] {
            if (lookup != m_lookups)
                return;
            const bool hadFavorites = hasFavorites();
            const bool hadRecent = hasRecent();
            const bool changed = found.explorer != m_explorer || found.explorerKinds != m_explorerKinds
                || found.firstManualOnly != m_firstManualOnly;
            m_explorer = found.explorer;
            m_explorerKinds = found.explorerKinds;
            m_firstManualOnly = found.firstManualOnly;
            if (m_recent != found.recent || m_recentFiles != found.recentFiles) {
                m_recent = found.recent;
                m_recentFiles = found.recentFiles;
                recentChanged();
            }
            m_favoritesThere = found.favorites;
            m_favoriteGroupIds = found.favoriteGroupIds;
            m_clipboard = found.clipboard;
            m_clipboardIsDir = found.clipboardIsDir;
            if (dialog == m_dialog)
                m_extensions = found.extensions;
            rebuildFavoriteGroups();
            ensureQuickViewAvailable();
            if (hasFavorites() != hadFavorites || hasRecent() != hadRecent)
                emit quickViewsChanged();
            if (changed) {
                emit explorerChanged();
                updateAsking();
            }
            if (m_query.trimmed().isEmpty() && m_window && (m_window->isActive() || m_peek))
                showSuggestions(true);
        }, Qt::QueuedConnection);
    });
}

void DialogBar::choose(int row, bool open)
{
    const SearchResult* item = m_results.at(row);
    if (!item || item->isApp())
        return;
    if (item->isDir) {
        // Ctrl+Enter is "show in folder" here as in the launcher: the folder
        // above, with this one marked in it. Enter goes into the folder.
        if (!open && canRevealFile() && hasFolderAbove(item->path))
            goTo(withoutSlash(item->path), filedialog::Destination::FileLocation);
        else
            goTo(item->path, filedialog::Destination::Folder);
        return;
    }
    goTo(item->path, open && canOpen() ? filedialog::Destination::OpenFile : filedialog::Destination::FileName);
}

void DialogBar::chooseExplorer()
{
    if (!m_explorer.isEmpty())
        goTo(m_explorer.constFirst(), filedialog::Destination::Folder);
}

void DialogBar::setAskAutoJump(bool on)
{
    if (on == m_askAutoJump)
        return;
    m_askAutoJump = on;
    updateAsking();
}

void DialogBar::setElevatedNavAvailable(bool on)
{
    if (on == m_elevatedNavAvailable)
        return;
    m_elevatedNavAvailable = on;
    // The service cannot navigate a Tessoa picker at any API level.
    const bool copyOnly = m_tessoa ? (m_kind != filedialog::Kind::Tessoa || m_elevated) : (m_elevated && !on);
    const bool copyOnlyChanged = copyOnly != m_copyOnly;
    m_copyOnly = copyOnly;
    emit dialogKindChanged(); // copyOnly / elevatedJump / canOpen for the current dialog
    if (copyOnlyChanged) {
        m_pathCopied = false;
        emit copyStateChanged();
        updateAsking();
        if (m_window && m_window->isVisible())
            place();
    }
}

void DialogBar::setCopyOnlyHint(const QString& hint)
{
    if (hint == m_copyOnlyHint)
        return;
    m_copyOnlyHint = hint;
    emit dialogKindChanged();
}

// The room for the question the bar may ask (logical pixels), kept for as long
// as it is not answered, whether or not a folder of Explorer's is found yet:
// those are looked for after the bar is placed and the dialog made room by, and
// the bar would jump, or cover the dialog's buttons, as the first is found.
int DialogBar::askRoom() const
{
    return m_askAutoJump && !m_copyOnly ? s_metrics.askHeight : 0;
}

void DialogBar::updateAsking()
{
    const bool asking = !m_copyOnly && m_askAutoJump && m_dialog && !hidden() && !m_explorer.isEmpty() && !m_firstManualOnly;
    if (asking == m_asking)
        return;
    m_asking = asking;
    emit askingChanged();
    if (m_window && m_window->isVisible())
        place();
}

void DialogBar::answerAutoJump(const QString& when)
{
    if (!m_asking)
        return;
    setAskAutoJump(false);
    emit autoJumpAnswered(when);
    if (when == u"open")
        chooseExplorer(); // what it would have done
    else
        back(); // the click made the bar active: the dialog has the focus again
}

void DialogBar::goBack()
{
    if (originName().isEmpty())
        return;
    const QString origin = std::exchange(m_origin, QString());
    emit originChanged();
    goTo(origin, filedialog::Destination::Folder, false);
}

void DialogBar::copyPathFallback(HWND dialog, const QString& path)
{
    // Also comes late (the service's helper may take ~12 s to give up): only
    // while that dialog is still the one in front. setDialog(nullptr) keeps
    // m_dialog for its coming back, so that alone is no proof; the clipboard
    // and the foreground of whatever the user went on to are left alone.
    if (!m_inFront || dialog != m_dialog || !dialog || !::IsWindow(dialog))
        return;
    QGuiApplication::clipboard()->setText(QDir::toNativeSeparators(path));
    m_pathCopied = true;
    emit copyStateChanged();
    setQuery({});
    ::SetForegroundWindow(dialog);
}

bool DialogBar::canRevealFile() const
{
    // A user-defined rule can have a single field for both folder and name.
    return m_dialog && !m_copyOnly && !foldersOnly() && m_kind != filedialog::Kind::None && !filedialog::byRule(m_dialog);
}

void DialogBar::goTo(QString path, filedialog::Destination destination, bool record)
{
    closePreview();
    const HWND dialog = m_dialog;
    if (!dialog || !::IsWindow(dialog) || !m_mover)
        return;
    const QString native = QDir::toNativeSeparators(path);
    if (record && m_recordHistory && !native.isEmpty()) {
        QString recorded = native;
        if (destination == filedialog::Destination::FileLocation) {
            const QString parent = parentOf(native);
            if (!parent.isEmpty())
                recorded = parent;
        } else if (destination == filedialog::Destination::Folder) {
            while (recorded.size() > 3 && recorded.endsWith(u'\\'))
                recorded.chop(1);
        }
        if (m_history) {
            const QString typed = m_browsed.isEmpty() ? m_query : QString();
            m_history->record(recorded, typed, QDateTime::currentMSecsSinceEpoch());
            emit historyRecorded();
        }
        // As the next look around lists them: the folder, and beside a dialog
        // that opens files the file used too; not one on a network drive,
        // there for a moment and then gone.
        const bool file = m_opens && !foldersOnly()
            && (destination == filedialog::Destination::OpenFile || destination == filedialog::Destination::FileName);
        const QString folder = destination == filedialog::Destination::Folder ? recorded : parentOf(native);
        if (m_suggestSources.recent && LocalDrives().contain(folder)) {
            const bool hadRecent = hasRecent();
            dialogbar::prependRecent(m_recent, folder, kMaxRecent);
            if (file)
                dialogbar::prependRecent(m_recentFiles, native, kMaxRecent);
            recentChanged();
            if (hasRecent() != hadRecent)
                emit quickViewsChanged();
        }
    }
    if (m_copyOnly) {
        copyPathFallback(dialog, path);
        return;
    }
    setQuery({}); // as it was before typing; the list closes as the dialog takes the focus
    ::SetForegroundWindow(dialog); // ours is in front, so it may hand that on
    m_mover(dialog, native.toStdWString(), destination);
}

// The list follows (Favorites::changed): the favorites first.
void DialogBar::setFavorite(const QString& path, bool isDir, bool on)
{
    if (path.isEmpty() || !m_favorites)
        return;
    if (!on) {
        m_favorites->remove(path);
        return;
    }
    m_favorites->add(favoriteForPath(path, isDir));
}

void DialogBar::enter(int row)
{
    const SearchResult* r = m_results.at(row);
    if (r && !r->isApp())
        setQuery(r->isDir ? withSlash(r->path) : r->path);
}

void DialogBar::up()
{
    const pathtext::TypedPath typed = pathtext::splitTyped(m_query);
    if (typed.folder.isEmpty())
        return;
    if (!typed.name.isEmpty()) { // "D:\Projects\Wo" -> "D:\Projects\"
        setQuery(withSlash(typed.folder));
        return;
    }
    const QString parent = parentOf(typed.folder); // "D:\Projects" -> "D:\"
    if (!parent.isEmpty() && parent != typed.folder && !pathtext::splitTyped(withSlash(parent)).folder.isEmpty())
        setQuery(withSlash(parent));
}

QVariantList DialogBar::menuItems(int row) const
{
    // Glyphs: Segoe Fluent Icons / MDL2 Assets.
    const auto entry = [](Action action, const QString& text, const QString& shortcut, const QString& glyph) {
        return QVariantMap {
            {u"action"_s, static_cast<int>(action)},
            {u"text"_s, text},
            {u"shortcut"_s, shortcut},
            {u"glyph"_s, glyph},
        };
    };
    const QVariantMap separator {{u"separator"_s, true}};
    const auto isPinned = [this](const QString& path) { return m_favorites && m_favorites->contains(path); };
    QVariantList items;

    if (row < 0) { // the bar's own
        const QString current = currentFolder();
        if (!current.isEmpty()) {
            const bool pinned = isPinned(current);
            items.append(pinned ? entry(UnpinCurrent, tr("从收藏夹移除“%1”").arg(nameOf(current)), {}, u"\uE8D9"_s)
                                : entry(PinCurrent, tr("收藏“%1”").arg(nameOf(current)), {}, u"\uE734"_s));
        }
        if (m_folderOnly)
            items.append(entry(ToggleFolderOnly, m_folderFirst ? tr("也搜其他位置") : tr("搜索整个电脑"), u"Ctrl+Shift+D"_s,
                u"\uE721"_s)); // Search
        else if (!current.isEmpty())
            items.append(entry(ToggleFolderOnly, tr("只搜“%1”里面").arg(nameOf(current)), u"Ctrl+Shift+D"_s, u"\uE8B7"_s)); // Folder
        if (m_suggestSources.any()) {
            items.append(entry(ToggleSuggestions, m_suggestOnFocus ? tr("点进来时不列出常用位置") : tr("点进来就列出常用位置"), {},
                u"\uE81C"_s)); // History
            items.append(entry(ToggleHover, m_hover ? tr("鼠标停上去时不展开") : tr("鼠标停上去就展开"), {}, u"ph:cursor"_s));
        }
        items.append(separator);
        items.append(entry(HideHere, tr("这次不显示"), {}, u"\uE711"_s)); // Cancel
        if (!m_dialogApp.isEmpty())
            items.append(entry(HideInApp, tr("在 %1 中不再显示").arg(m_dialogApp), {}, u"\uED1A"_s)); // Hide
        items.append(separator);
        items.append(entry(OpenSettings, tr("设置"), {}, u"\uE713"_s));
        return items;
    }

    const SearchResult* r = m_results.at(row);
    if (!r || r->isApp())
        return {};
    // Enter opens a file where the dialog opens files; Ctrl+Enter only goes there (#353).
    if (!r->isDir && canOpen()) {
        items.append(entry(GoAndOpen, tr("打开"), u"Enter"_s, u"\uE8E5"_s)); // OpenFile
        items.append(entry(Go, tr("转到"), u"Ctrl+Enter"_s, u"\uE8A5"_s)); // Document
    } else {
        items.append(entry(Go, tr("转到"), u"Enter"_s, r->isDir ? u"\uE8B7"_s : u"\uE8A5"_s)); // Folder, Document
    }
    if (canRevealFile() && (!r->isDir || hasFolderAbove(r->path)))
        items.append(entry(RevealFile, tr("转到所在文件夹（保留文件名）"), r->isDir ? u"Ctrl+Enter"_s : QString(), u"ph:folder-open"_s));
    if (r->isDir && r->path.compare(m_browsed, Qt::CaseInsensitive) != 0)
        items.append(entry(Enter, tr("在列表中展开"), u"Tab"_s, QChar(0xE76C))); // ChevronRight
    if (m_preview && !r->missing && !r->offline && !r->path.isEmpty())
        items.append(entry(Preview, tr("预览"), m_previewHotkey, u"\uE890"_s)); // View
    items.append(entry(CopyPath, tr("复制路径"), u"Ctrl+Shift+C"_s, QChar(0xE8C8))); // Copy
    items.append(separator);
    if (isPinned(r->path))
        items.append(entry(Unpin, tr("从收藏夹移除"), {}, u"\uE8D9"_s)); // Unfavorite
    else
        items.append(entry(Pin, tr("加入收藏夹"), {}, u"\uE734"_s)); // FavoriteStar
    if (const QString folder = r->isDir ? QString() : parentOf(r->path); !folder.isEmpty() && !isPinned(folder))
        items.append(entry(PinFolder, tr("收藏所在的文件夹"), {}, u"\uE8B7"_s)); // Folder
    return items;
}

void DialogBar::trigger(int row, int action)
{
    switch (action) {
    case Go:
        choose(row);
        break;
    case GoAndOpen:
        choose(row, true);
        break;
    case RevealFile:
        if (const SearchResult* r = m_results.at(row); r && !r->isApp() && canRevealFile() && (!r->isDir || hasFolderAbove(r->path)))
            goTo(withoutSlash(r->path), filedialog::Destination::FileLocation); // a file's or a folder's
        break;
    case Enter:
        enter(row);
        break;
    case Preview:
        togglePreview(row);
        break;
    case CopyPath:
        if (const SearchResult* r = m_results.at(row); r && !r->isApp())
            QGuiApplication::clipboard()->setText(r->path);
        break;
    case Pin:
    case Unpin:
        if (const SearchResult* r = m_results.at(row); r && !r->isApp())
            setFavorite(r->path, r->isDir, action == Pin);
        break;
    case PinFolder:
        if (const SearchResult* r = m_results.at(row); r && !r->isApp() && !r->isDir)
            setFavorite(parentOf(r->path), true, true);
        break;
    case PinCurrent:
    case UnpinCurrent:
        if (m_dialog)
            setFavorite(currentFolder(), true, action == PinCurrent);
        break;
    case ToggleFolderOnly:
        toggleFolderOnly();
        break;
    case ToggleSuggestions:
        setSuggestOnFocus(!m_suggestOnFocus);
        emit suggestionsRequested(m_suggestOnFocus);
        break;
    case ToggleHover:
        setHover(!m_hover);
        emit hoverRequested(m_hover);
        break;
    case HideHere:
        m_hiddenUnder = m_dialog;
        back();
        hideWindow();
        break;
    case HideInApp:
        if (!m_dialogApp.isEmpty()) {
            back();
            emit excludeAppRequested(m_dialogApp); // and the app's settings come back with it
        }
        break;
    case OpenSettings:
        emit settingsRequested();
        break;
    default:
        break;
    }
}

QRectF DialogBar::screenArea(QPointF globalPos) const
{
    QScreen* screen = QGuiApplication::screenAt(globalPos.toPoint());
    if (!screen && m_window)
        screen = m_window->screen();
    return screen ? QRectF(screen->availableGeometry()) : QRectF();
}

void DialogBar::prepareMenuWindow(QWindow* menu) const
{
    if (!menu)
        return;
    // Showing it must not take the focus from the bar, which keeps handling the keys.
    menu->setProperty("_q_showWithoutActivating", true);
    menu->setTransientParent(nullptr);
    win::followOwner(reinterpret_cast<HWND>(menu->winId()), nullptr);
    menu->setFlag(Qt::WindowStaysOnTopHint, false);
    menu->setTransientParent(m_window);
    const bool dark = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
    win::styleFramelessWindow(menu);
    win::setDarkFrame(menu, dark);
    win::followOwner(reinterpret_cast<HWND>(menu->winId()), reinterpret_cast<HWND>(m_window->winId()));
}

void DialogBar::showWindow()
{
    m_visibility.show(m_dialog, m_elevated);
    if (m_preview && m_preview->isOpen())
        m_preview->restack();
    // Its file list takes typing while the bar is under it; an elevated
    // dialog's keys the hook would not see (UIPI).
    armTyping(m_elevated || m_copyOnly ? nullptr : m_dialog);
}

void DialogBar::hideWindow()
{
    closePreview();
    finishTyping(false);
    armTyping(nullptr);
    if (std::exchange(m_peek, false))
        emit peekingChanged();
    resetQuickView();
    m_visibility.hide();
}

// By the dialog's visible frame (physical pixels), on the side sideFor()
// picks. Under it: as wide as the dialog, over the taskbar where the work
// area ends (barTopUnder, #362: kTaskbarWidth at most there); above it when
// not even that fits, else over
// its top edge. Beside it: level with its top, or higher
// where the list would not fit below. The list, while the bar has the focus,
// opens below, or above where there is more room.
void DialogBar::setUiSize(const QString& size)
{
    const uisize::Metrics metrics = uisize::metrics(size);
    if (metrics.barHeight == s_metrics.barHeight && metrics.barRow == s_metrics.barRow)
        return;
    s_metrics = metrics;
    if (s_instance) {
        emit s_instance->metricsChanged();
        s_instance->m_roomMade.clear(); // made for the old height
        s_instance->place();
    }
}

void DialogBar::place()
{
    if (!m_window || !m_dialog)
        return;
    std::optional<Placing> at = placingOf(m_dialog);
    if (!at)
        return;
    at = aroundStrips(*at, m_taken);
    const RECT& frame = at->frame;
    const RECT& work = at->work;
    QScreen* screen = at->screen;
    const qreal scale = screen->devicePixelRatio();
    const QPoint origin = screen->geometry().topLeft(); // the same in logical and physical pixels
    const auto physical = [scale](int logical) { return qRound(logical * scale); };
    const auto logical = [scale](int physical) { return static_cast<int>(physical / scale); };

    m_side = sideFor(*at, m_place, m_side, m_taken.below > 0);
    const int gap = physical(kGap);
    const int bar = physical(s_metrics.barHeight);
    const int askPx = physical(s_metrics.askHeight);
    // Room for the line that asks, with the bar kept under the dialog: where it has none (the dialog low on
    // the screen) it is not asked this time, rather than lie over the dialog's buttons or send the bar off
    // to a side, far from them. Beside the dialog it has room (in the work area, else above the bar).
    bool askFits = true;
    int width = 0;
    int x = 0;
    int barTop = 0;
    if (m_side == Place::Below) {
        // Over the taskbar where the work area ends (#362), the line that asks too.
        if (const std::optional<int> under = barTopUnder(*at, askRoom())) {
            barTop = *under;
        } else {
            askFits = false;
            if (const std::optional<int> bare = barTopUnder(*at))
                barTop = *bare;
            else
                barTop = frame.top - gap - bar >= work.top ? frame.top - gap - bar : std::max<int>(work.top, frame.top);
        }
        width = std::min<int>(std::max<int>(frame.right - frame.left, physical(kMinWidth)), work.right - work.left);
        if (barTop + bar + (askFits ? physical(askRoom()) : 0) > work.bottom)
            width = std::min(width, physical(kTaskbarWidth));
        x = std::clamp<int>(frame.left, work.left, work.right - width);
    } else {
        width = std::min<int>(physical(kSideWidth), work.right - work.left);
        x = std::clamp<int>(m_side == Place::Right ? frame.right + gap : frame.left - gap - width, work.left,
            work.right - width);
        barTop = dialogbar::barTopBeside(frame.bottom, work.top, work.bottom, bar); // by its buttons
    }
    if (askFits != m_askFits) {
        m_askFits = askFits;
        emit askingChanged();
    }

    const int groupBar = showGroupStrip() ? kGroupStripHeight : 0;
    const int noteBar = groupBar == 0 && m_approximation != Approximation::None ? kNoteHeight : 0; // typed, so no pills
    const int wanted = (m_window->isActive() && !m_listHeld) || m_peek || previewOwnsForeground()
        ? std::min(m_results.count(), kMaxRows) : 0;
    const auto fit = [stripBar = groupBar + noteBar](int room) {
        return std::max(0, (room - kListChrome - stripBar) / s_metrics.barRow);
    };
    // Over the taskbar (#362; the bar is topmost, as the taskbar): down to the screen's bottom edge.
    const bool overTaskbar = barTop + bar > work.bottom;
    int bottom = overTaskbar ? at->monitor.bottom : work.bottom;
    const int fitBelow = fit(logical(work.bottom - barTop - bar));
    const int fitAbove = fit(logical(barTop - work.top));
    int rows = std::min(wanted, fitBelow);
    bool above = false;
    if (wanted > fitBelow && fitAbove > fitBelow) {
        rows = std::min(wanted, fitAbove);
        above = true;
    }
    const int shownGroupBar = rows > 0 ? groupBar : 0;
    const int shownNote = rows > 0 ? noteBar : 0;
    // The list (with optional group strip or note), or the line that asks (asking): below, else above.
    const int list = (rows > 0 ? kListChrome + rows * s_metrics.barRow : 0) + shownGroupBar + shownNote;
    const bool asked = asking();
    const int extra = list > 0 ? list : asked ? s_metrics.askHeight : 0;
    if (list == 0 && asked) {
        // Under the dialog it has room (askFits): under the bar, over the taskbar if need be. Beside it
        // nothing is covered: below the bar in the work area, else above it.
        above = m_side != Place::Below && dialogbar::askGoesAbove(barTop + bar, askPx, work.bottom);
        if (!above && barTop + bar + askPx > work.bottom)
            bottom = at->monitor.bottom;
    }
    const int top = above ? barTop - physical(extra) : barTop;
    if (rows != m_rows || shownGroupBar != m_groupStripHeight || shownNote != m_noteHeight || above != m_listAbove) {
        m_rows = rows;
        m_groupStripHeight = shownGroupBar;
        m_noteHeight = shownNote;
        m_listAbove = above;
        emit layoutChanged();
    }
    if (rows == 0 && m_preview && m_preview->isOpen() && !m_preview->showsElsewhere())
        closePreview();
    // In logical pixels, as Qt takes them back: from the screen's origin,
    // scaled. Qt rounds the position and the size to physical pixels each,
    // which may put an edge a pixel past the work area's: moved in by one.
    QRect geometry(origin.x() + qRound((x - origin.x()) / scale), origin.y() + qRound((top - origin.y()) / scale),
        qRound(width / scale), s_metrics.barHeight + extra);
    const auto start = [scale](int from, int at) { return from + qRound((at - from) * scale); };
    const auto end = [&](int from, int at, int size) { return start(from, at) + qRound(size * scale); };
    for (int i = 0; i < 2 && end(origin.x(), geometry.x(), geometry.width()) > work.right; ++i)
        geometry.translate(-1, 0);
    for (int i = 0; i < 2 && start(origin.x(), geometry.x()) < work.left; ++i)
        geometry.translate(1, 0);
    for (int i = 0; i < 2 && end(origin.y(), geometry.y(), geometry.height()) > bottom; ++i)
        geometry.translate(0, -1);
    for (int i = 0; i < 2 && start(origin.y(), geometry.y()) < work.top; ++i)
        geometry.translate(0, 1);
    if (m_window->geometry() != geometry)
        m_window->setGeometry(geometry);
}

} // namespace ws

#include "moc_DialogBar.cpp"
