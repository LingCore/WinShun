// App's search window: shown, brought to the front, typed into without it, and hidden.
#include "App.h"
#include "AppParts.h"
#include "UiSize.h"
#include "AdminDialogHint.h"
#include "AdminTapHint.h"
#include "Clipboard.h"
#include "DialogBar.h"
#include "Diagnostics.h"
#include "DisplayDiagnostics.h"
#include "FilePreview.h"
#include "QuickLook.h"
#include "IndexFolder.h"
#include "IndexService.h"
#include "KeyChord.h"
#include "Launcher.h"
#include "LauncherNavigation.h"
#include "NameSearch.h"
#include "MovedPlugins.h"
#include "Placement.h"
#include "SavedFile.h"
#include "SeasonalTheme.h"
#include "Secrets.h"
#include "ShortcutAgain.h"
#include "SystemTheme.h"
#include "TextField.h"
#include "TriggerJournal.h"
#include "UpdatePackage.h"
#include "WindowFrame.h"
#include "WinShunUri.h"
#include "platform/Credentials.h"
#include "platform/DisplaySetup.h"
#include "platform/SecuritySetup.h"
#include "platform/ExternalPreview.h"
#include "platform/FileDialog.h"
#include "platform/FileManagers.h"
#include "platform/Foreground.h"
#include "platform/Http.h"
#include "platform/HardFaults.h"
#include "platform/HotPages.h"
#include "platform/IdleTrim.h"
#include "platform/IniStore.h"
#include "platform/MemoryReport.h"
#include "platform/Integrity.h"
#include "platform/KeyListener.h"
#include "platform/PlainHotkeys.h"
#include "platform/Paster.h"
#include "platform/Power.h"
#include "platform/SelectedText.h"
#include "platform/Shell.h"
#include "platform/SiteIcons.h"
#include "platform/TypeToSearch.h"
#include "platform/FolderViewHit.h"
#include "platform/SelectionMark.h"
#include "platform/TaskbarSearch.h"
#include "platform/TextCaret.h"
#include "platform/WindowEffects.h"
#include "platform/WindowGraphics.h"

#include <QClipboard>
#include <QCursor>
#include <QDateTime>
#include <QDebug>
#include <QJsonObject>
#include <QScopedValueRollback>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>

#include <windows.h>
#include <dwmapi.h>
#include <psapi.h>

#include <cmath>
#include <thread>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

using namespace appparts;

namespace {

// Of the pages in memory now, those no window has among its own yet
// (HotPages::learn takes them as what an opening or a use brought back),
// less the file index: that is most of the memory, a search reads it on its
// own threads, and it stays by its blocks. Any thread.
PageSet notKeptYet(PageSet resident, std::initializer_list<const HotPages*> known, const std::shared_ptr<FileIndex>& index)
{
    for (const HotPages* pages : known) {
        if (pages)
            resident = resident.without(pages->pages());
    }
    if (index) {
        const auto lock = index->longReadLock();
        resident = resident.without(PageSet::within(index->memoryBlocks()));
    }
    return resident;
}

} // namespace

void App::toggleLauncher(bool byShortcut, std::optional<std::uint64_t> pressedAt)
{
    const std::uint64_t at = pressedAt.value_or(::GetTickCount64());
    const auto decided = [this](const char* action, std::optional<TriggerWindow> coming = std::nullopt) {
        if (m_triggers)
            m_triggers->decided(action, coming);
    };
    // The clipboard in front: back into the box it came from, or over to searching.
    if (clipboardInCharge()) {
        // Pressed before it was there to be seen (GitHub #111): it stays.
        if (!seenBy(m_clipRevealedAt, at)) {
            decided("clipboard-stays");
            return;
        }
        if (m_clipboard->field()) {
            m_clipboard->dismiss();
            decided("clipboard-back");
            return;
        }
        hideClipboard();
    }
    // In front of a file dialog: into its search bar, and back.
    if (m_dialogBar && m_dialogBar->isShown()) {
        m_dialogBar->toggleFocus();
        decided("dialog-bar");
        return;
    }
    // Pressed again (ShortcutAgain): the box becomes the panel, as with Ctrl+E.
    // The tray and the command line say "toggle" and keep closing it. Not a
    // press made before it was there to be seen (seenBy): one that waited
    // behind a slow opening, or was made again because nothing came, closed
    // the launcher the first had just opened (GitHub #111).
    switch (shortcutAction(launcherShown(), m_window->isActive(), m_launcher->panel(),
        byShortcut && m_settings.shortcutAgain == u"panel", seenBy(m_launcherRevealedAt, at))) {
    case ShortcutAction::Hide:
        hideLauncher();
        decided("hide");
        break;
    case ShortcutAction::ExpandPanel:
        setPanel(true);
        decided("panel");
        break;
    case ShortcutAction::Raise:
        // Coming, or up already: to the front as it is, neither placed again nor closed.
        toFront(m_window);
        if (refuseFrontForTest() == RefuseFront::No)
            m_window->requestActivate();
        decided("raise");
        break;
    case ShortcutAction::Show:
        decided("show", TriggerWindow::Launcher);
        showLauncher();
        // Said after: expanded by hand, the footer tells the shortcut can do it (Launcher::tellExpandHint).
        m_launcher->setOpenedByShortcut(byShortcut, m_settings.shortcutAgain == u"panel");
        if (!m_launcherReveal.pending()) // up already (behind a window, sliding out): seen now
            openingSeen(TriggerWindow::Launcher);
        break;
    }
}

void App::beginTrigger(TriggerSource source, std::uint64_t pressedAt, std::optional<TriggerJournal::Told> told)
{
    if (!m_triggers)
        m_triggers = std::make_unique<TriggerJournal>();
    TriggerJournal::Context context;
    context.helper = m_keyListener && m_keyListener->serviceActive();
    // Emptied since a window was last seen (not just since the launcher's
    // last warming: IdleTrim::trimmed()).
    const qint64 trimmedAt = m_idleTrim ? m_idleTrim->lastTrim().atMs : 0;
    context.trimmed = trimmedAt > std::ranges::max(m_openingSeenMs);
    context.rawInput = rawInputState();
    context.told = told;
    // What the window needs to come up (HotPages) stayed when the rest was
    // given back; read back while this opening starts all the same (GitHub
    // #265): taken by Windows while memory was short, it is on the disk;
    // still in memory, that costs next to nothing. This window's first
    // opening since the memory was given back tells what else it uses, once
    // it is seen.
    const bool clipboard = source == TriggerSource::ClipboardHotkey || source == TriggerSource::WinV;
    const TriggerWindow window = clipboard ? TriggerWindow::Clipboard : TriggerWindow::Launcher;
    const std::size_t idx = static_cast<std::size_t>(window);
    const std::uint64_t lastActive = m_lastActivityMs[idx];
    const std::uint64_t idleMs = lastActive > 0 && pressedAt >= lastActive ? pressedAt - lastActive : 0;
    context.idleSec = lastActive > 0 ? static_cast<std::int64_t>(idleMs / 1000) : -1;
    const std::shared_ptr<HotPages>& pages = clipboard ? m_clipPages : m_launcherPages;
    const std::size_t hotBytes = pages ? pages->bytes() : 0;
    if (pages)
        context.hotMb = static_cast<int>(hotBytes >> 20);
    // Not on immediate warm reopens unless IdleTrim ran, the window sat idle
    // >= 15 s, or Windows silently trimmed the working set below the kept pages.
    bool shouldPrefetch = context.trimmed || idleMs >= 15'000;
    if (!shouldPrefetch && hotBytes > 0) {
        PROCESS_MEMORY_COUNTERS counters {};
        counters.cb = sizeof counters;
        shouldPrefetch = !::GetProcessMemoryInfo(::GetCurrentProcess(), &counters, sizeof counters)
            || counters.WorkingSetSize < hotBytes;
    }
    // The launcher: then what its first search reads of the file index too
    // (FileIndex::prefetchSearch), as the window comes. Given back with the
    // rest, or taken by Windows while it was short of memory, it came from
    // the disk a page at a time as the search went through it: 4.4 s on a
    // busy computer (GitHub #471).
    const std::shared_ptr<FileIndex> index = !clipboard && shouldPrefetch && m_index ? m_index->index() : nullptr;
    // And, while Windows is short of memory, what the use needs after that
    // (m_usePages): it stayed, unless Windows took it all the same.
    const PageSet use = !clipboard && shouldPrefetch && m_usePages && m_idleTrim && m_idleTrim->shortOfMemory()
        ? m_usePages->pages() : PageSet();
    if (shouldPrefetch) {
        // And Windows asked how many pages this process has read from the
        // disk so far, for the journal: what a slow opening waited for.
        context.hardFaultsAtPress = std::make_shared<std::atomic<std::int64_t>>(-1);
        std::thread([kept = hotBytes > 0 ? pages->pages() : PageSet(), use, index, hard = context.hardFaultsAtPress] {
            hard->store(memory::hardFaults());
            kept.prefetch();
            if (index) {
                const auto lock = index->longReadLock();
                index->prefetchSearch();
            }
            use.prefetch();
        }).detach();
    }
    m_recordPages = trimmedAt > m_openingSeenMs[idx] ? pages : nullptr;
    if (!clipboard)
        m_recordUse = m_recordPages != nullptr;
    m_triggers->begin(source, pressedAt, context);
}

void App::openingSeen(TriggerWindow window, bool deferWarmup, bool timedOut)
{
    if (m_triggers)
        m_triggers->seen(window, timedOut);
    m_openingSeenMs[static_cast<std::size_t>(window)] = QDateTime::currentMSecsSinceEpoch(); // IdleTrim::LastTrim's clock
    m_lastActivityMs[static_cast<std::size_t>(window)] = ::GetTickCount64();
    if (!deferWarmup)
        finishOpeningWarmup(window);
}

void App::finishDeferredLauncherRefresh()
{
    const bool shares = std::exchange(m_deferredSharesLook, false);
    if (!launcherShown())
        return;
    if (shares && m_index)
        m_index->shares().lookedAt(); // a WebDAV server stopped meanwhile shows as offline (GitHub #114)
    if (m_launcher)
        m_launcher->finishShownRefresh();
}

void App::finishOpeningWarmup(TriggerWindow window)
{
    // The file index's pages back, before the first search needs them
    // (IdleTrim, FileIndex::warm). Once the opening slide has finished, not
    // while the window comes in: tens of thousands of page faults on another
    // thread competed with the window's reveal and opening animation. Also
    // warm after 5+ min idle in case Windows aged out pages on its own.
    const bool isLauncher = window == TriggerWindow::Launcher;
    const std::shared_ptr<FileIndex> index = m_index ? m_index->index() : nullptr;
    const bool longIdle = isLauncher && std::exchange(m_launcherWasLongIdle, false);
    const bool shouldWarmPages = isLauncher && index
        && ((m_idleTrim && m_idleTrim->takeTrimmed()) || longIdle);
    const bool shouldWarmAccel = isLauncher && index && index->accelEligible() && !index->hasSearchAccel();
    // Its first opening since the memory was given back: what is in memory
    // now and was not kept came back for it, or for what ran meanwhile
    // (HotPages tells them apart). Snapshot BEFORE running deferred refreshes
    // or index warming so search buffers and SearchAccel do not bloat HotPages.
    const std::shared_ptr<HotPages>& own = window == TriggerWindow::Clipboard ? m_clipPages : m_launcherPages;
    if (m_recordPages && m_recordPages == own) {
        QPointer<App> self(this);
        std::thread([self, isLauncher, shouldWarmPages, shouldWarmAccel, pages = std::exchange(m_recordPages, nullptr),
                        launcher = m_launcherPages, clipboard = m_clipPages, bar = m_barPages, use = m_usePages,
                        index] {
            const PageSet resident = PageSet::resident();
            if (isLauncher && self)
                QMetaObject::invokeMethod(self, &App::finishDeferredLauncherRefresh, Qt::QueuedConnection);
            pages->pruneUncommitted();
            // Not what stayed for the use after the opening (m_usePages, while
            // Windows is short of memory): in memory now, it would pass for
            // what the opening brought back, and stay at all times from then on.
            pages->learn(notKeptYet(resident, {launcher.get(), clipboard.get(), bar.get(), use.get()}, index));
            if ((shouldWarmPages || shouldWarmAccel) && index) {
                const auto lock = index->longReadLock();
                if (shouldWarmPages)
                    index->warm();
                if (shouldWarmAccel)
                    warmSearchAccel(*index);
            }
        }).detach();
        return;
    }
    if (isLauncher)
        finishDeferredLauncherRefresh();
    if ((shouldWarmPages || shouldWarmAccel) && index) {
        std::thread([index, shouldWarmPages, shouldWarmAccel] {
            const auto lock = index->longReadLock();
            if (shouldWarmPages)
                index->warm();
            if (shouldWarmAccel)
                warmSearchAccel(*index);
        }).detach();
    }
}

// A double tap that came to nothing (KeyListener::Note): in the journal, a
// few an hour (JournalBudget). The key by name; nothing typed.
void App::journalTapNote(const KeyListener::Note& note)
{
    if (!m_tapNotes.take(true, ::GetTickCount64()))
        return;
    const bool alt = note.key == VK_LMENU || note.key == VK_RMENU;
    const bool shift = note.key == VK_LSHIFT || note.key == VK_RSHIFT;
    const bool right = note.key == VK_RCONTROL || note.key == VK_RMENU || note.key == VK_RSHIFT;
    QJsonObject details {
        {u"key"_s, QString::fromLatin1(alt ? "alt" : shift ? "shift" : "ctrl")},
        {u"side"_s, QString::fromLatin1(right ? "right" : "left")},
        {u"ms"_s, static_cast<qint64>(note.ms)},
    };
    if (note.kind == KeyListener::Note::Kind::NearMiss) {
        details.insert(u"reason"_s, QString::fromLatin1(DoubleTapDetector::name(note.miss)));
        if (note.by != DoubleTapDetector::Cause::None) // what spoiled it, never which key
            details.insert(u"by"_s, QString::fromLatin1(DoubleTapDetector::name(note.by)));
    } else
        details.insert(u"reason"_s, note.kind == KeyListener::Note::Kind::Late ? u"late"_s
                : note.kind == KeyListener::Note::Kind::Switched               ? u"window-switched"_s
                                                                               : u"set-aside"_s);
    if (m_tapNotes.skipped() > 0)
        details.insert(u"skipped"_s, m_tapNotes.skipped());
    diagnostics::record(note.kind == KeyListener::Note::Kind::NearMiss ? u"double-tap-near-miss"_s
                                                                       : u"double-tap-dropped"_s,
        details);
}

win::Front App::toFront(QWindow* window)
{
    QElapsedTimer timer;
    timer.start();
    win::Front front = win::Front::Refused;
    if (const RefuseFront refuse = window == m_window ? refuseFrontForTest() : RefuseFront::No; refuse == RefuseFront::No) {
        front = win::bringToFront(window, window == m_clipWindow ? win::ShellFlyout::Preserve : win::ShellFlyout::Dismiss);
    } else if (const HWND hwnd = reinterpret_cast<HWND>(window->winId()); ::GetForegroundWindow() == hwnd) {
        front = win::Front::Already; // clicked into meanwhile: Windows let it
    } else {
        // Shown, not in front; with "active", the active window of this
        // thread all the same, as a refused SetForegroundWindow leaves it.
        if (!::IsWindowVisible(hwnd))
            ::ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        if (refuse == RefuseFront::ActiveHere)
            ::SetActiveWindow(hwnd);
        qWarning() << "Could not bring the window to the front (WINSHUN_TEST_REFUSE_FRONT)";
    }
    const double frontMs = static_cast<double>(timer.nsecsElapsed()) / 1e6;
    if (m_triggers && m_triggers->open())
        m_triggers->front(front, frontMs);
    // For keys typed in the Start menu or a folder, with what was closed for
    // it: that is where their wait for the launcher goes when it is long.
    if (window == m_window && !m_handoff.surface.isEmpty() && frontMs >= m_handoff.front.value(u"ms"_s).toDouble()) {
        static constexpr const char* kHow[] {"already", "direct", "input", "refused"};
        const win::FrontWork work = win::lastFrontWork();
        m_handoff.front = {{u"how"_s, QString::fromLatin1(kHow[static_cast<int>(front)])},
            {u"ms"_s, std::round(frontMs * 10) / 10},
            {u"flyoutEscs"_s, work.flyoutEscs},
            {u"flyoutMs"_s, work.flyoutMs}};
        if (!work.view.isEmpty()) {
            m_handoff.front.insert(u"view"_s, work.view);
            m_handoff.front.insert(u"viewMs"_s, work.viewMs);
        }
    }
    if (front == win::Front::Refused)
        recordFrontRefused(window);
    if (window == m_window && front == win::Front::Refused) {
        watchStrandedLauncher();
        startLauncherRouting(); // GitHub #203: its keys through a hook of its own meanwhile
    } else if (window == m_window) {
        stopLauncherRouting(); // in front: its keys are its own again
    }
    return front;
}

App::RefuseFront App::refuseFrontForTest()
{
    static const RefuseFront refuse = [] {
        const QByteArray value = qgetenv("WINSHUN_TEST_REFUSE_FRONT");
        return value.isEmpty() || value == "0" ? RefuseFront::No
            : value == "active"                ? RefuseFront::ActiveHere
                                               : RefuseFront::Never;
    }();
    return refuse;
}

// GitHub #203 (Windows 10, Explorer in front): the hotkey's grant, the empty
// input and the keys typed again were all refused there, and the log said
// only that. The rights of the program in front and Win顺's own (UIPI: a
// higher one there drops what Win顺 sends, SendInput telling nothing), a
// menu or move of its on (GUITHREADINFO's flags), its window hung, the
// foreground lock and how long since the last input; whether Win顺 may set
// the foreground now; and one more input that does nothing, sent now, with
// SendInput's word on it (the error cleared first) and whether it gave that
// right. No keys, titles, folders or file names.
void App::recordFrontRefused(QWindow* window)
{
    if (!m_frontRefusals.take(true, ::GetTickCount64()))
        return;
    const HWND front = ::GetForegroundWindow();
    DWORD pid = 0;
    const DWORD thread = front ? ::GetWindowThreadProcessId(front, &pid) : 0;
    wchar_t className[256] {};
    if (front)
        ::GetClassNameW(front, className, static_cast<int>(std::size(className)));
    GUITHREADINFO info {sizeof info};
    const bool infoRead = thread && ::GetGUIThreadInfo(thread, &info);
    DWORD lockTimeout = 0;
    const bool lockRead = ::SystemParametersInfoW(SPI_GETFOREGROUNDLOCKTIMEOUT, 0, &lockTimeout, 0);
    LASTINPUTINFO last {sizeof last};
    const bool lastRead = ::GetLastInputInfo(&last);
    const DWORD now = ::GetTickCount();
    const HWND hwnd = window ? reinterpret_cast<HWND>(window->winId()) : nullptr;
    ::SetLastError(0);
    const bool may = ::AllowSetForegroundWindow(::GetCurrentProcessId());
    const DWORD mayError = may ? 0 : ::GetLastError();
    INPUT nothing {};
    nothing.type = INPUT_MOUSE;
    nothing.mi.dwExtraInfo = kOwnInput;
    ::SetLastError(0);
    const UINT inserted = ::SendInput(1, &nothing, sizeof nothing);
    const DWORD insertError = ::GetLastError();
    const bool mayAfter = ::AllowSetForegroundWindow(::GetCurrentProcessId());
    QJsonObject details {
        {u"window"_s, window == m_window ? u"launcher"_s : window == m_clipWindow ? u"clipboard"_s : u"other"_s},
        {u"front_class"_s, QString::fromWCharArray(className)},
        {u"front_program"_s, front ? foreground::programOf(front) : QString()},
        {u"front_rights"_s, pid ? diagnostics::rightsOf(pid) : QJsonObject()},
        {u"own_rights"_s, diagnostics::rightsOf(0)},
        {u"front_hung"_s, front && ::IsHungAppWindow(front)},
        {u"front_flags"_s, infoRead ? u"0x%1"_s.arg(info.flags, 0, 16) : u"unknown"_s},
        {u"active_here"_s, hwnd && ::GetActiveWindow() == hwnd}, // refused, but the active window of its thread
        {u"lock_timeout_ms"_s, lockRead ? static_cast<qint64>(lockTimeout) : -1},
        {u"idle_ms"_s, lastRead ? static_cast<qint64>(now - last.dwTime) : -1},
        {u"may_set_front"_s, may},
        {u"may_set_front_error"_s, static_cast<qint64>(mayError)},
        {u"nothing_inserted"_s, static_cast<qint64>(inserted)},
        {u"nothing_error"_s, static_cast<qint64>(insertError)},
        {u"may_set_front_after"_s, mayAfter},
    };
    if (m_frontRefusals.skipped() > 0)
        details.insert(u"skipped"_s, m_frontRefusals.skipped());
    diagnostics::record(u"front-refused"_s, details);
}

void App::watchStrandedLauncher()
{
    // A button held now (the press on the box that asked for it) is not a
    // press elsewhere: only one that comes after.
    m_strandedPress = (::GetAsyncKeyState(VK_LBUTTON) | ::GetAsyncKeyState(VK_RBUTTON) | ::GetAsyncKeyState(VK_MBUTTON)) & 0x8000;
    m_strandedWatch.start();
}

void App::checkStrandedLauncher()
{
    // A refused activation may leave Qt active only in this thread, or may
    // never activate it at all (#140). Both need dismissal on an outside
    // click: a window that was never active gets no activeChanged(false).
    const HWND hwnd = m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    if (!hwnd || !m_window->isVisible() || m_launcherClosing || ::GetForegroundWindow() == hwnd) {
        m_strandedWatch.stop();
        return;
    }
    const bool down = (::GetAsyncKeyState(VK_LBUTTON) | ::GetAsyncKeyState(VK_RBUTTON) | ::GetAsyncKeyState(VK_MBUTTON)) & 0x8000;
    if (!down || m_strandedPress) {
        m_strandedPress = down;
        return;
    }
    m_strandedPress = true;
    // A press on a window of ours (the launcher, Win顺's box on the taskbar,
    // a menu of ours) is for that window; anywhere else (the rest of the
    // taskbar, which is in front already: no change of the front to hear
    // of) is a click elsewhere.
    POINT at {};
    ::GetCursorPos(&at);
    DWORD pid = 0;
    ::GetWindowThreadProcessId(::WindowFromPoint(at), &pid);
    if (pid == ::GetCurrentProcessId())
        return;
    m_strandedWatch.stop();
    qWarning().noquote() << "Launcher: not in front (Windows refused), a press elsewhere: as if it lost the focus";
    stopLauncherRouting(); // its router tells of the press too, unless Windows dropped its hook
    launcherLostFront();
    updateNumberKeys();
}

// Double tap works only while the keyboard's Raw Input comes to the
// listener's window (KeyListener): ok, none (gone; it is set aside on
// purpose while TypeToSearch holds keys, or a shortcut is recorded), other
// (another window of ours took it), unknown (Windows could not say).
const char* App::rawInputState() const
{
    if (!m_keyListener || !m_settings.anyDoubleTap())
        return "off";
    const KeyboardRawInput raw = keyboardRawInput();
    if (raw.error)
        return "unknown";
    if (!raw.registration)
        return "none";
    return raw.registration->hwndTarget == m_keyListener->window() ? "ok" : "other";
}

void App::showLauncher(const QString& asked, const std::optional<taskbar::Spot>& spot, bool inBox, QScreen* on, HWND avoid,
    bool inside, const RECT& orInto, bool asPanel)
{
    if (!m_window)
        return;
    m_pendingSettings.reset();
    m_launcher->setOpenedByShortcut(false, false); // toggleLauncher says it when a shortcut did
    SystemTheme::refreshSeasonalDate();
    {
        const QString holiday = SystemTheme::seasonalHoliday();
        const QString key = seasonal::holidayKey(holiday);
        const bool shouldPrompt = !inBox && !holiday.isEmpty() && !key.isEmpty()
            && !m_settings.seasonalFullTheme && m_settings.seasonalPrompted != key;
        m_launcher->setSeasonalPromptPending(shouldPrompt);
    }
    reconcileScreenScale("launcher");
    // Opened for nothing in particular just after a copy (GitHub #171): the
    // copy is what is searched, selected so that typing replaces it.
    const bool openAsPanel = asPanel || (!avoid && !inBox && !spot && m_settings.openMode != u"box");
    const bool mayFill = asked.isEmpty() && !avoid && !asPanel && !(m_launcher->pinned() && launcherShown());
    const QString query = mayFill ? copiedJustNow() : asked;
    const bool filled = asked.isEmpty() && !query.isEmpty();
    // show()/activation and forceActiveFocus() emit signals synchronously.
    // They may call deliverTyping before handleShown selects the old words
    // or caretRequested places the caret; replay then loses the first key.
    // The typing callers deliver again after this preparation has finished.
    QScopedValueRollback opening(m_launcherOpening, true);
    m_typedRows = TypedRows::No; // showFolderSearch sets it after
    m_typedRowsCap.stop();
    m_namesRevealWait.stop();
    m_deferredSharesLook = false;
    {
        const std::uint64_t nowTick = ::GetTickCount64();
        const std::uint64_t lastLauncher = m_lastActivityMs[static_cast<std::size_t>(TriggerWindow::Launcher)];
        m_launcherWasLongIdle = lastLauncher > 0 && nowTick >= lastLauncher && (nowTick - lastLauncher) >= 300'000;
    }
    m_launcher->setFolderSearch(avoid && (inside || !::IsRectEmpty(&orInto)));
    cancelTypingSelection();
    hideSelectionMark();
    m_typingOrigin = {}; // opened anew: set again by typingFolderKnown when that is why
    if (!query.isEmpty())
        m_launcher->setTypingFolder({}); // a path given ("search here") is searched alone, as typed (GitHub #110)
    hideClipboard(false); // from under its search box: searching again
    // Each time it is asked for, pinned and up already too: English once its
    // field has the focus (lettersOnOpen). A click into it is not asked for.
    armLettersOnOpen();
    m_boxPressGrace.stop();
    m_launcherShown.start();
    m_launcherShownHandle = reinterpret_cast<HWND>(m_window->winId());
    m_frontTakenBack = 0;
    m_pinnedStacking.inFront();
    applyLauncherPin(); // left not topmost by a pin of before, perhaps
    m_idleTrim->used();
    const HWND front = ::GetForegroundWindow();
    DWORD frontPid = 0;
    if (front)
        ::GetWindowThreadProcessId(front, &frontPid);
    const bool externalFront = front && frontPid != ::GetCurrentProcessId();
    m_launchFileView = nullptr;
    if (externalFront && !launcherShown() && !inBox && !spot) {
        GUITHREADINFO info {sizeof info};
        if (::GetGUIThreadInfo(0, &info) && info.hwndActive == front && info.hwndFocus) {
            const auto hit = folderview::classify(info.hwndFocus, {}, true);
            if (hit.root == front && !hit.hosted
                && (hit.surface == folderview::Surface::Desktop || hit.surface == folderview::Surface::Explorer)) {
                m_launchFileView = hit.view;
                m_launchFilePid = frontPid;
            }
        }
    }
    // Optional: when opened by shortcut or double-tap from a file manager
    // window, remember it so opening a folder or Ctrl+Enter revealing a single
    // item navigates that window's current tab in place.
    if (m_settings.openInOriginTab && externalFront && !avoid && !inBox && !spot && asked.isEmpty()) {
        const HWND frame = folderview::frameOf(front);
        const HWND cloverTab = filemanager::cloverShownTab(frame);
        const HWND target = cloverTab ? cloverTab : frame;
        const folderview::Hit hit = target ? folderview::classifyWindow(target) : folderview::Hit {};
        DWORD targetPid = 0;
        if (hit.surface == folderview::Surface::Explorer && !hit.hosted
            && ::GetWindowThreadProcessId(target, &targetPid) && targetPid) {
            m_typingOrigin = {target, hit.tab ? hit.tab : target, TypingIn::Explorer, {}, filemanager::Kind::Explorer, targetPid};
        } else if (const std::optional<filemanager::Kind> manager = frame ? filemanager::kindOf(frame) : std::nullopt;
            manager && *manager != filemanager::Kind::Custom && ::GetWindowThreadProcessId(frame, &targetPid) && targetPid) {
            m_typingOrigin = {frame, frame, TypingIn::Explorer, {}, *manager, targetPid};
        }
    }
    if (!launcherShown()) { // what a screenshot of the history pastes into (jt, Enter)
        if (front != reinterpret_cast<HWND>(m_window->winId()))
            m_launcherTarget = front;
        m_runContextWindow = externalFront ? front : nullptr;
        ++m_contextFolderAsk;
        m_launcher->resetContextFolder();
    } else if (externalFront) {
        m_runContextWindow = front;
        ++m_contextFolderAsk;
        m_launcher->resetContextFolder();
    } else if (!query.isEmpty()) {
        ++m_contextFolderAsk;
        m_launcher->resetContextFolder();
    }
    if (m_launcher->pinned() && launcherShown()) {
        m_index->shares().lookedAt(); // a WebDAV server stopped meanwhile shows as offline (GitHub #114)
        if (openAsPanel && !m_launcher->panel())
            setPanel(true, false);
        // Pinned and up already, without the focus (or under another topmost
        // window): to the front where it stands, the words as they are. Not
        // placed again: that would take a window dragged aside back to its
        // spot, or the field into the taskbar's box.
        if (!query.isEmpty())
            m_launcher->setQuery(query);
        toFront(m_window);
        if (refuseFrontForTest() == RefuseFront::No)
            m_window->requestActivate();
        // Asked for with words or as the panel: shown anew. Else only back
        // in front, its list as it was left (Launcher::handleBroughtForward).
        if (query.isEmpty() && !asPanel)
            m_launcher->handleBroughtForward();
        else
            m_launcher->handleShown();
        QMetaObject::invokeMethod(m_window, "presentNumberHints");
        if (!query.isEmpty())
            emit m_launcher->caretRequested(static_cast<int>(query.size()), false);
        if (m_triggers)
            m_triggers->showDone();
        lettersOnOpen(); // active and focused already, nothing else to come
        return;
    }
    const bool wasClosing = std::exchange(m_launcherClosing, false); // back from on its way out
    m_launcher->setClosing(false);
    // Opened anew (not back from on its way out, not up already): as at its
    // first opening, if so set. Still hidden or cloaked until the rows for
    // it are drawn, so the old words and rows are never seen.
    if (!wasClosing && (!m_window->isVisible() || m_prewarming.load())
        && Settings::shouldClearSearchOnOpen(m_settings.clearAfterMinutes, m_launcherClosedEpochMs,
            QDateTime::currentMSecsSinceEpoch())) {
        m_launcher->startOver();
    }
    // Nor there to be seen until then, however it went last (seenBy, GitHub #111).
    if (!m_window->isVisible() || m_prewarming.load())
        m_launcherRevealedAt.reset();
    const bool wasInBox = m_launcher->inTaskbarBox();
    // Pinned, it stays while the user works elsewhere: a window of its own,
    // with its own field, the box idle (see launcherPinnedChanged).
    m_launcherOverBox = inBox && m_searchBox && !m_launcher->pinned();
    // A narrow taskbar box has its input inside the popup, but still keeps
    // the taskbar's full start page. The preference itself stays unchanged.
    m_launcher->setPureSearch(m_settings.pureSearch && !m_launcherOverBox);
    m_launcher->setInTaskbarBox(m_launcherOverBox && m_searchBox->wide());
    updateSearchBoxLook();
    if (m_searchBox && !m_launcher->inTaskbarBox()) // opened elsewhere: the box is idle; over it, it looks open
        m_searchBox->setText({.active = m_launcherOverBox});
    else if (m_searchBox && wasClosing && wasInBox) // the field has not changed, nor said so again
        m_searchBox->setText(m_fieldShown);
    // On the monitor asked for, else the one under the mouse (both the search
    // box and the search panel, GitHub #759).
    QScreen* targetScreen = on ? on : QGuiApplication::screenAt(QCursor::pos());
    targetScreen = targetScreen ? targetScreen : QGuiApplication::primaryScreen();
    if (openAsPanel) {
        if (m_launcher->panel()) {
            // Reopened while still in panel mode (e.g. during slide-out): follow the cursor's screen too.
            if (!m_window->isVisible() || m_prewarming.load() || wasClosing)
                m_placement->placePanelOn(targetScreen);
        } else {
            setPanel(true, true, targetScreen); // lay out the full panel before its first visible frame
        }
    }
    if (m_launcher->panel()) {
        // Up as the panel (asked for again while it is): as it is.
    } else if (spot) {
        m_placement->attachTaskbar(*spot);
    } else {
        // On the monitor asked for, else the one under the mouse; where the
        // user last put it (see Placement).
        QScreen* screen = targetScreen;
        RECT bounds {};
        const auto native = [](const RECT& r) { return QRect(r.left, r.top, r.right - r.left, r.bottom - r.top); };
        if (avoid && ::GetWindowRect(avoid, &bounds)) {
            // Over an Opus file list: its lister's other lists and client
            // area are where it may reach when the list is too small for it.
            // Into Explorer's (orInto): within its window's client area.
            const bool orIntoList = !::IsRectEmpty(&orInto);
            const HWND root = inside || orIntoList ? ::GetAncestor(avoid, GA_ROOT) : nullptr;
            RECT client {};
            const bool framed = root && ::GetClientRect(root, &client)
                && ::ClientToScreen(root, reinterpret_cast<POINT*>(&client.left))
                && ::ClientToScreen(root, reinterpret_cast<POINT*>(&client.right));
            m_placement->avoidNative(orIntoList ? native(orInto) : native(bounds), screen, inside || orIntoList,
                inside && !orIntoList ? native(folderview::opusFileLists(root)) : QRect(), framed ? native(client) : QRect(), {},
                orIntoList);
        } else
            m_placement->placeOn(screen);
    }
    if (!query.isEmpty())
        m_launcher->setQuery(query);

    const bool prewarming = m_prewarming.exchange(false); // up already, cloaked
    if (wasClosing) {
        // Back from where it got to on its way out.
        if (!m_window->isActive()) {
            m_window->setProperty("arriving", true);
            win::expectActivation(m_window);
        }
        m_placement->slideIn();
    } else if (!m_window->isVisible() || prewarming) {
        // Shown cloaked: Windows would first put up the window as it looked
        // when it was hidden (old selection, old rows), then our repaint.
        // Revealed once a frame with the refreshed results is drawn.
        // Draw as active from the first frame (Main.arriving) so Mica does not
        // fade in over 250 ms after activation.
        m_window->setProperty("arriving", true);
        win::expectActivation(m_window);
        win::setCloaked(m_window, true);
        ++m_revealArmSeq;
        m_launcherReveal.begin();
    }
    m_window->show();
    toFront(m_window);
    m_launcherFrontTick = ::GetTickCount(); // input after this is not its own empty one (logLauncherLostFront)
    if (refuseFrontForTest() == RefuseFront::No)
        m_window->requestActivate();
    const bool cloakedReveal = m_launcherReveal.pending();
    if (cloakedReveal)
        m_deferredSharesLook = true;
    else
        m_index->shares().lookedAt();
    m_launcher->handleShown(cloakedReveal); // selects all that is typed; defers cold background refresh while cloaked
    if (!cloakedReveal)
        QMetaObject::invokeMethod(m_window, "presentNumberHints");
    if (!query.isEmpty() && !filled) // typed for the user (a folder, --query): words go after it
        emit m_launcher->caretRequested(static_cast<int>(query.size()), false);
    if (m_triggers)
        m_triggers->showDone();
    if (m_launcherReveal.pending()) {
        if (!m_launcher->waitingForNames())
            armReveal(); // rows already on screen, or 内容 refreshes in the background
        else
            m_namesRevealWait.start(); // cap how long we stay cloaked waiting for a cold search
    }
    lettersOnOpen(); // back from on its way out: it may have kept its focus
}

bool App::startLauncherRouting()
{
    const HWND front = ::GetForegroundWindow();
    const HWND target = front ? ::GetAncestor(front, GA_ROOT) : nullptr;
    if (launcherRouted() && m_launcherRouting.target == target)
        return true; // there already (asked for again)
    stopLauncherRouting();
    DWORD pid = 0;
    if (target)
        ::GetWindowThreadProcessId(target, &pid);
    // Nothing in front, or a window of Win顺's: nothing to route from. The
    // Start menu (its keys wait for the launcher, which it gives way to) and
    // the shell's other flyouts keep their own ways.
    //
    // The taskbar is a window as any other here (GitHub #299; it was left
    // out, a press on Win顺's box "coming back with that press"). The Start
    // menu, typed in and closed for the launcher, hands the front back to
    // the window before it, and with everything minimized, or the taskbar
    // clicked last, that is the taskbar. Over it Windows refuses a Win顺 run
    // as administrator the front from then on (after an input sent, after
    // Alt, with the lock taken off: all refused, measured 2026-11-12): the
    // launcher went as for a click elsewhere 230 ms after it came, the
    // letters with it, and shown again by a press on the box it took none.
    // This is only come to once the front was refused; in front after all,
    // the routing ends by itself (launcherRoutedForeground).
    if (!m_window || !target || pid == ::GetCurrentProcessId() || win::isShellFlyout(target))
        return false;
    // An elevated program while Win顺 is not: Windows keeps the keys typed
    // there from the hook (UIPI).
    if (integrity::higherThanOurs(target)) {
        diagnostics::record(u"launcher-key-routing-skipped"_s, {{u"reason"_s, u"higher-integrity"_s}});
        return false;
    }
    const std::uint64_t run = ++m_launcherRouting.run;
    // From the router's thread, in order; a key still on its way when the
    // routing has ended goes nowhere.
    const auto post = [this, run](auto call) {
        QMetaObject::invokeMethod(this, [this, run, call = std::move(call)] {
            if (m_launcherRouting.router && m_launcherRouting.run == run)
                call();
        }, Qt::QueuedConnection);
    };
    KeyRouter::Callbacks callbacks;
    callbacks.key = [this, post](const KeyRouter::Key& key) { post([this, key] { launcherRoutedKey(key); }); };
    callbacks.clickedAway = [this, post](HWND) { post([this] { launcherClickedAway(); }); };
    callbacks.foregroundChanged = [this, post](HWND) { post([this] { launcherRoutedForeground(); }); };
    callbacks.drained = [this] {
        QMetaObject::invokeMethod(this, [this] { reapDrainingRouters(); }, Qt::QueuedConnection);
    };
    const Qt::KeyboardModifier numberKeys = m_settings.numberKeys == u"ctrl" ? Qt::ControlModifier
        : m_settings.numberKeys == u"alt"                                     ? Qt::AltModifier
                                                                              : Qt::NoModifier;
    auto router = std::make_unique<KeyRouter>(target, reinterpret_cast<HWND>(m_window->winId()), std::move(callbacks),
        numberKeys, ownNumberDigits(m_settings.numberKeys));
    const QString program = foreground::programOf(target);
    diagnostics::record(u"launcher-key-routing-start"_s,
        {{u"session"_s, static_cast<qint64>(run)}, {u"front_program"_s, program},
            {u"router"_s, router->diagnosticStatus()}});
    if (!router->isActive()) {
        qWarning() << "Launcher: keyboard routing is unavailable";
        return false;
    }
    m_launcherRouting.router = std::move(router);
    m_launcherRouting.target = target;
    if (m_typing)
        m_typing->setRouted(TypeToSearch::Router::Launcher, true);
    m_launcher->setKeysRouted(true);
    qWarning().noquote() << "Launcher: refused the front, its keys routed to it while" << program << "keeps the focus";
    return true;
}

void App::stopLauncherRouting()
{
    if (m_typing)
        m_typing->setRouted(TypeToSearch::Router::Launcher, false);
    m_launcherRouting.target = nullptr;
    if (!m_launcherRouting.router)
        return;
    // No key is taken any more; the releases of those it took still are its
    // own, for a moment.
    m_launcherRouting.router->drain();
    diagnostics::record(u"launcher-key-routing-stop"_s,
        {{u"session"_s, static_cast<qint64>(m_launcherRouting.run)},
            {u"router"_s, m_launcherRouting.router->diagnosticStatus()}});
    m_launcherRouting.draining.push_back(std::move(m_launcherRouting.router));
    reapDrainingRouters();
    m_launcher->setKeysRouted(false);
}

// A key routed to the launcher, or held for it and handed over: as the
// clipboard's (routedKey), to the item that has the focus in it (the window
// has no active focus, or only in this thread), then up its parents until
// one takes it.
void App::launcherRoutedKey(const KeyRouter::Key& key)
{
    if (!m_window || !m_window->isVisible() || m_launcherClosing)
        return;
    if (key.press && key.vk == VK_F4 && key.modifiers.testFlag(Qt::AltModifier)) {
        hideLauncher(); // closes it, not the program behind
        return;
    }
    if (key.press && (key.vk == VK_APPS || (key.vk == VK_F10 && key.modifiers == Qt::ShiftModifier))) {
        // As the window's ContextMenu event (eventFilter): Shift+Menu asks for the shell's menu.
        if (!m_launcher->systemMenuBusy())
            emit m_launcher->contextMenuKeyPressed(key.vk == VK_APPS && key.modifiers.testFlag(Qt::ShiftModifier));
        return;
    }
    QQuickItem* item = m_window->contentItem();
    while (item->isFocusScope() && item->scopedFocusItem() && item->scopedFocusItem()->isEnabled())
        item = item->scopedFocusItem();
    QKeyEvent event(key.press ? QEvent::KeyPress : QEvent::KeyRelease, key.key, key.modifiers, key.scanCode, key.vk, 0,
                    key.text, key.autoRepeat);
    if (key.press && event.matches(QKeySequence::Paste) && textfield::pasteOneLine(item))
        return; // as eventFilter does for the window's own keys
    for (; item; item = item->parentItem()) {
        event.setAccepted(true);
        QCoreApplication::sendEvent(item, &event);
        if (event.isAccepted())
            break;
    }
}

// Another window came to the front while the launcher's keys were routed to
// it (its router's event; looked at as of now, the event may be old).
void App::launcherRoutedForeground()
{
    const HWND front = ::GetForegroundWindow();
    const HWND root = front ? ::GetAncestor(front, GA_ROOT) : nullptr;
    // That window still (told again after the refusal), or none for a moment,
    // or its reactivation's stand-in (paste::reactivate, a copy made over it).
    if (!root || root == m_launcherRouting.target || paste::isStandIn(root))
        return;
    stopLauncherRouting();
    // In front itself after all (a click on it): as any window with the
    // focus from now on. Anything else: as when it loses the focus.
    if (m_window && root != reinterpret_cast<HWND>(m_window->winId()))
        launcherLostFront();
}

// A button pressed outside Win顺's windows while the launcher's keys were
// routed to it: the window it went to had the front all along, no change of
// the front tells of it. As when the launcher loses the focus: it goes,
// unless pinned (it stays, the keys that window's again).
void App::launcherClickedAway()
{
    stopLauncherRouting();
    launcherLostFront();
}

QQuickItem* App::focusedField() const
{
    auto* window = qobject_cast<QQuickWindow*>(QGuiApplication::focusWindow());
    if (!window || window == m_clipWindow || reinterpret_cast<HWND>(window->winId()) != ::GetForegroundWindow())
        return nullptr; // the clipboard's own search box included
    QQuickItem* item = window->activeFocusItem();
    return textfield::takesTyping(item) ? item : nullptr;
}

// The field's window comes to the front again, which hides the clipboard as
// any window would (see createClipWindow); the field gets the keyboard back
// with it (Clipboard waits for that). The launcher under it stays.
void App::returnToField(QQuickItem* field)
{
    QQuickWindow* window = field->window();
    if (!window)
        return;
    // The dialog bar shows only while its dialog (or a window of ours) is in
    // front: should it be gone, the dialog first, then the bar as soon as it
    // is up again (see createBarWindow).
    if (window == m_barWindow && m_dialogBar && !m_barWindow->isVisible()) {
        m_barFocusDeadline.setRemainingTime(1s);
        m_dialogBar->back();
        return;
    }
    win::bringToFront(window);
    window->requestActivate();
}

void App::armReveal()
{
    m_namesRevealWait.stop();
    // Let Qt.callLater handlers (Main.qml's settleRows) finish sizing the
    // window before FrameReveal accepts the next rendered frame.
    const quint64 seq = ++m_revealArmSeq;
    QMetaObject::invokeMethod(this, [this, seq] {
        if (seq == m_revealArmSeq && m_launcherReveal.pending()) {
            if (m_triggers)
                m_triggers->armed(TriggerWindow::Launcher);
            m_launcherReveal.arm();
        }
    }, Qt::QueuedConnection);
}

// The rows of the words typed in a file manager are in the box, which was
// kept from view for them (TypedRows): seen with its next frame, at the
// height they give it.
void App::typedRowsShown()
{
    // Whether its first frame has been drawn or not (the keys go into it
    // kHandoffCapMs after it is active all the same): a frame from now on,
    // which has the rows and the height they give it. With longer for that
    // frame than an opening gets: revealed before it, the window showed its
    // empty first frame in the size of the rows.
    qInfo().noquote() << u"Folder typing: the key's rows are in after %1 ms, seen with the frame after next"_s.arg(m_typedRowsClock.elapsed());
    m_typedRows = TypedRows::Settling;
    m_typedRowsCap.stop();
    ++m_revealArmSeq;
    m_launcherReveal.begin(kTypedRowsFrame);
    armReveal();
}

void App::revealLauncher()
{
    if (!m_window)
        return;
    m_namesRevealWait.stop();
    if (m_typedRows != TypedRows::No)
        qInfo().noquote() << u"Folder typing: a frame after %1 ms, state %2"_s.arg(m_typedRowsClock.elapsed()).arg(int(m_typedRows));
    if (m_typedRows == TypedRows::FirstFrame && launcherShown()) { // the rows are not in yet (typedRowsShown)
        // Drawn, and ready for the keys typed: they go into it now, and it
        // is seen with their rows (typedRowsShown), or after kTypedRowsCap.
        m_typedRows = TypedRows::Awaited;
        m_typedRowsCap.start();
        deliverTyping();
        return;
    }
    if (m_typedRows == TypedRows::Settling && launcherShown()) {
        m_typedRows = TypedRows::No;
        ++m_revealArmSeq;
        m_launcherReveal.begin(kTypedRowsFrame);
        armReveal();
        return;
    }
    m_typedRows = TypedRows::No;
    m_typedRowsCap.stop();
    // Slide in before revealing, unless it was hidden before its first frame.
    if (m_window->isVisible()) {
        m_placement->slideIn([this] {
            if (m_launcherRevealedAt)
                finishOpeningWarmup(TriggerWindow::Launcher);
        });
    }
    win::setCloaked(m_window, false);
    if (launcherShown()) {
        m_launcherRevealedAt = ::GetTickCount64(); // there to be seen from now on (seenBy)
        QMetaObject::invokeMethod(m_window, "presentNumberHints");
        openingSeen(TriggerWindow::Launcher, m_placement->sliding(), m_launcherReveal.timedOut());
    }
    deliverTyping(); // asked for by typing elsewhere: the keys, if they waited for its first frame
}

bool App::launcherShown() const
{
    return m_window && m_window->isVisible() && !m_launcherClosing && !m_prewarming.load();
}

// The first frame a window draws sets up the graphics device, shaders and
// glyphs. Drawn once ahead, cloaked and without taking the focus, so the first
// open is as quick as later ones (which reuse all that: it is kept while the
// window is hidden).
void App::prewarmLauncher()
{
    win::prepareTextInput(); // also for the tray menu, which takes the focus
    if (!m_window || m_window->isVisible())
        return;
    m_prewarming = true;
    win::setCloaked(m_window, true);
    m_window->setProperty("_q_showWithoutActivating", true);
    m_window->show();
    m_window->setProperty("_q_showWithoutActivating", QVariant());
    QTimer::singleShot(2s, this, &App::finishPrewarm); // should no frame come
}

void App::finishPrewarm()
{
    if (!m_prewarming.exchange(false))
        return;
    m_window->hide();
    win::setCloaked(m_window, false);
    // Menus use PopupReveal (cloaked until first frame), so avoid creating an
    // extra idle D3D11 device + VRAM for Launcher's ContextMenu at boot.
}

// The launcher lost the front just after it was asked for, and goes: said
// in the log, with what took it and whether any input came since it was
// put in front (a click or a key elsewhere: the user's doing; none: the
// other program's, a window of its own up or the front taken back with an
// empty SendInput, which counts as input too). Before, it just went, with
// no word anywhere, and a double Ctrl seemed to do nothing (GitHub #111).
// Twenty a run at most.
void App::launcherLostFront()
{
    // Clicking elsewhere or switching apps dismisses the launcher, like a
    // menu; the clipboard under its search box goes with it (see there).
    // Not a press on Win顺's box on the taskbar: that brings it back. Nor
    // the press that just brought it back: Qt may hear of the taskbar
    // taking the focus for it only after that (it slid back up while on
    // its way out). Those leave no window in front (or the taskbar, the
    // pointer on the box), nor does the Start menu closing as it opens
    // over it; another window in front (a click on it, on the desktop,
    // on the rest of the taskbar) dismisses it at once, however soon
    // after it opened.
    if (!m_window || !m_window->isVisible() || m_launcherClosing || clipboardUnderLauncher())
        return;
    // Its keys routed to it, the window it was refused over still in front
    // (GitHub #203): nothing was lost. Qt can say so all the same (active
    // only in Win顺), and Windows 10 tells of that window coming to the front
    // again after the refusal. A press elsewhere is the router's to tell.
    if (launcherRouted() && ::GetAncestor(::GetForegroundWindow(), GA_ROOT) == m_launcherRouting.target)
        return;
    if (m_launcher->contentPane()->modalOperation() || m_launcher->contentPane()->ownsForeground())
        return;
    // The preview (Alt+P) took the focus for a moment: a handler's
    // window of ours (handed back at once), or QuickLook's or Seer's
    // (which hand it back themselves). The launcher stays.
    if (m_preview->ownsForeground()) {
        if (m_preview->foregroundIsOurs())
            QMetaObject::invokeMethod(this, [this] {
                if (m_window && m_window->isVisible() && !m_window->isActive())
                    win::bringToFront(m_window);
            }, Qt::QueuedConnection);
        return;
    }
    // A window nobody can see has the front: not a click elsewhere, not a
    // switch to another program. A plugin's process, started as its keyword
    // was typed, whose toolkit activated the window it made hidden (Tk does:
    // GitHub #242). The launcher stays and takes the front back, after this
    // thread has heard all of the change; should that window have shown
    // itself by then, or Windows refuse, it is lost as to any other.
    // Told of one loss twice (Qt's activeChanged, the foreground hook): once.
    constexpr int kTakenBackMost = 3;
    if (m_takingFrontBack)
        return;
    if (win::hiddenWindowInFront() && m_frontTakenBack < kTakenBackMost) {
        ++m_frontTakenBack;
        m_takingFrontBack = true;
        qInfo() << "Launcher: a hidden window of another program took the front; taking it back";
        QMetaObject::invokeMethod(this, [this] {
            m_takingFrontBack = false;
            if (!m_window || !m_window->isVisible() || ::GetForegroundWindow() == reinterpret_cast<HWND>(m_window->winId()))
                return; // gone meanwhile, or in front again by itself
            if (!win::hiddenWindowInFront()) {
                launcherLostFront(); // a window to be seen by now, or another's: the user's doing after all
                return;
            }
            if (win::bringToFront(m_window, win::ShellFlyout::Preserve) == win::Front::Refused) {
                m_frontTakenBack = kTakenBackMost;
                launcherLostFront();
            }
        }, Qt::QueuedConnection);
        return;
    }
    // A command of the shell's menu that keeps the launcher (删除,
    // say) runs, or just did: its dialogs, owned by a hidden window
    // of ours, take the focus and hand it back (Launcher::
    // runSystemMenu); another program's window ends that.
    if (m_launcher->systemCommandRunning()) {
        DWORD pid = 0;
        ::GetWindowThreadProcessId(::GetForegroundWindow(), &pid);
        if (pid == ::GetCurrentProcessId())
            return;
        m_launcher->systemCommandDone();
    }
    if (m_launcher->pinned()) { // stays up until Esc: over every window, or among them (PinnedStacking)
        m_launchFileView = nullptr;
        if (m_pinnedStacking.lostFront(PinnedStacking::Clock::now()))
            applyLauncherPin(); // not to what it opened: a click elsewhere
        cancelTypingSelection();
        hideSelectionMark();
        m_typingOrigin = {}; // used elsewhere now: a folder opened later is not for that tab
        m_boxPressGrace.stop();
        // A press on Win顺's box took the focus: that press hides it
        // (searchBoxPressed), as double Ctrl would.
        if (m_searchBox && m_searchBox->underPointer())
            m_pinnedLostToBox.start();
        else
            m_pinnedLostToBox.invalidate();
        return;
    }
    const bool justShown = m_launcherShown.isValid() && m_launcherShown.elapsed() < 500;
    const bool onBox = m_searchBox && m_searchBox->underPointer();
    const HWND front = ::GetForegroundWindow();
    const bool elsewhere = front && front != reinterpret_cast<HWND>(m_window->winId())
        && !(onBox && taskbar::isTaskbar(front)) && !win::isShellFlyout(front);
    if (m_searchBox && m_launcherOverBox && !elsewhere && (justShown || onBox))
        m_boxPressGrace.start();
    else {
        logLauncherLostFront(front);
        hideLauncher();
    }
}

void CALLBACK App::foregroundChanged(HWINEVENTHOOK, DWORD, HWND window, LONG, LONG, DWORD, DWORD)
{
    // After what this thread is told of the change (WM_ACTIVATE, Qt's
    // activeChanged): a launcher that heard of it is no longer active here.
    if (!g_launcherApp)
        return;
    QMetaObject::invokeMethod(g_launcherApp, [window] {
        App* app = g_launcherApp;
        if (app)
            app->adminTapFront(window);
        if (app)
            app->clipboardFrontMoved();
        if (app && app->m_quickLook && app->m_quickLook->external())
            app->m_quickLook->holdKeys();
        // Another program's window in front while Qt still has one of ours
        // active (no focusWindowChanged comes): the digits are its again.
        if (app && app->quickPasteSuspended() != app->m_quickPasteSuspended)
            app->applyQuickPasteHotkeys();
        if (!app || !app->m_window || !app->m_window->isVisible() || !app->m_window->isActive())
            return;
        DWORD pid = 0;
        const HWND front = ::GetForegroundWindow();
        if (!front || (::GetWindowThreadProcessId(front, &pid), pid == ::GetCurrentProcessId()))
            return;
        if (app->launcherRouted() && ::GetAncestor(front, GA_ROOT) == app->m_launcherRouting.target)
            return; // the window it was refused over, its keys routed to it (GitHub #203): nothing lost
        if (!app->m_launcher->pinned())
            qWarning().noquote() << "Launcher: active only in Win顺, another program's window in front: as if it lost the focus";
        app->launcherLostFront();
        app->updateNumberKeys();
    }, Qt::QueuedConnection);
}

void App::logLauncherLostFront(HWND front)
{
    static constexpr qint64 kJustShownMs = 1500;
    // Opened by typing in a folder window, it is said whenever it goes: with
    // File Explorer's preview pane open it went by itself now and then, well
    // after it came (GitHub #566). A click elsewhere has a button down as
    // the front changes; a window that took the front itself has none, and
    // the last key may be long ago.
    const HWND typedIn = m_typingOrigin.root && ::IsWindow(m_typingOrigin.root) ? ::GetAncestor(m_typingOrigin.root, GA_ROOT) : nullptr;
    if (!m_launcherShown.isValid() || (!typedIn && m_launcherShown.elapsed() > kJustShownMs) || m_launcherLostFrontLogged >= 20)
        return;
    ++m_launcherLostFrontLogged;
    LASTINPUTINFO last {sizeof last};
    const bool known = ::GetLastInputInfo(&last);
    const bool input = !known || static_cast<std::int32_t>(last.dwTime - m_launcherFrontTick) > 0;
    QString what = u"no window"_s;
    if (front) {
        wchar_t className[256] {};
        ::GetClassNameW(front, className, static_cast<int>(std::size(className)));
        what = QString::fromWCharArray(className) + u" (" + foreground::programOf(front) + u')';
    }
    QString typed;
    if (typedIn) {
        const bool button = (::GetAsyncKeyState(VK_LBUTTON) | ::GetAsyncKeyState(VK_RBUTTON) | ::GetAsyncKeyState(VK_MBUTTON)) & 0x8000;
        typed = u"- typed in a folder window, %1, mouse button %2, last input %3 ms ago "_s
                    .arg(front && ::GetAncestor(front, GA_ROOT) == typedIn ? u"which took the front"_s : u"another took the front"_s,
                        button ? u"down"_s : u"up"_s)
                    .arg(known ? static_cast<qint64>(::GetTickCount() - last.dwTime) : qint64(-1));
    }
    qWarning().noquote() << "Launcher: lost the front" << m_launcherShown.elapsed() << "ms after it was asked for, to"
                         << what << (input ? "- input since" : "- no input since") << typed << "- it goes";
    // What its own window was at that moment: a launcher that comes and has
    // the front taken back at once, again and again (website feedback
    // 913dc470, after the displays changed five times in a minute: "it comes
    // but nothing answers the mouse"), is there to be seen or is not, on a
    // screen or off them all, under the pointer that clicked or not. The log
    // line above says none of it.
    const auto hwnd = reinterpret_cast<HWND>(m_window->winId());
    RECT rect {};
    ::GetWindowRect(hwnd, &rect);
    POINT pointer {};
    ::GetCursorPos(&pointer);
    DWORD cloaked = 0;
    ::DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
    wchar_t under[128] {};
    ::GetClassNameW(::GetAncestor(::WindowFromPoint(pointer), GA_ROOT), under, 128);
    const bool button = (::GetAsyncKeyState(VK_LBUTTON) | ::GetAsyncKeyState(VK_RBUTTON) | ::GetAsyncKeyState(VK_MBUTTON)) & 0x8000;
    diagnostics::record(u"launcher-lost-front"_s,
        {{u"after_ms"_s, m_launcherShown.elapsed()},
            {u"to"_s, what},
            {u"input_since"_s, input},
            {u"button_down"_s, button},
            {u"window_visible"_s, ::IsWindowVisible(hwnd) != FALSE},
            {u"window_enabled"_s, ::IsWindowEnabled(hwnd) != FALSE},
            {u"window_minimized"_s, ::IsIconic(hwnd) != FALSE},
            {u"window_cloaked"_s, static_cast<int>(cloaked)},
            {u"window_on_a_screen"_s, ::MonitorFromRect(&rect, MONITOR_DEFAULTTONULL) != nullptr},
            {u"window_size"_s, u"%1x%2"_s.arg(rect.right - rect.left).arg(rect.bottom - rect.top)},
            {u"handle_as_shown"_s, hwnd == m_launcherShownHandle},
            {u"qt_visible"_s, m_window->isVisible()},
            {u"qt_exposed"_s, m_window->isExposed()},
            {u"pointer_in_window"_s, ::PtInRect(&rect, pointer) != FALSE},
            {u"window_under_pointer"_s, QString::fromWCharArray(under)},
            {u"screens"_s, static_cast<int>(QGuiApplication::screens().size())}});
}

void App::hideLauncher()
{
    ++m_contextFolderAsk;
    m_launchFileView = nullptr;
    m_runContextWindow = nullptr;
    if (m_launcher)
        m_launcher->resetContextFolder();
    cancelTypingSelection();
    hideSelectionMark();
    m_typingOrigin = {}; // whatever opened it, that opening is over
    stopLauncherRouting(); // the keys are the window's in front again
    if (!m_window || !m_window->isVisible() || m_launcherClosing)
        return;
    learnLauncherUse();
    if (m_launcher->systemMenuOpen())
        ::EndMenu(); // the shell's menu over it (Shift+right-click) goes with it: double Ctrl, say
    m_launcherHidden.start();
    m_launcherClosedEpochMs = QDateTime::currentMSecsSinceEpoch();
    m_boxPressGrace.stop();
    m_namesRevealWait.stop();
    m_deferredSharesLook = false;
    restoreLauncherInputMode(); // while it may still have the focus (an input method shared by all programs follows)
    if (std::exchange(m_deliverTyping, false)) {
        // Going before the keys typed for it went (they wait for it to be
        // ready, deliverTyping): once it was active, the hook has them as it
        // did before that wait, asking for the launcher again from the Start
        // menu (GitHub #66). Not ready: they go once it says it is again,
        // shown anew, never into it as it is now (GitHub #103). Never active,
        // its hold gives up on them.
        m_typingCap.stop();
        const bool wasActive = m_handoff.active != std::chrono::steady_clock::time_point {};
        m_handoff.outcome = wasActive ? u"hidden"_s : u"hidden-before-active"_s;
        if (wasActive && m_typing) {
            m_handoff.delivered = std::chrono::steady_clock::now();
            m_typing->deliver(false);
        }
    }
    endHandoff();
    m_launcher->closePreview(); // at once, not after the slide
    if (clipboardUnderLauncher())
        hideClipboard(false);
    // Pinned and minimized (GitHub #418), closed from its taskbar button: back
    // to its size and place unseen and not made active, then hidden. Hidden
    // minimized, it would come back so, and be placed where it is not.
    if (const HWND hwnd = reinterpret_cast<HWND>(m_window->winId()); ::IsIconic(hwnd)) {
        win::setCloaked(m_window, true); // dropped as it is hidden
        ::ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        finishHidingLauncher();
        return;
    }
    // Slid out, unless it was never seen (still waiting for its first frame).
    if (m_launcherReveal.pending() || m_prewarming.load() || m_typedRows == TypedRows::Awaited) {
        finishHidingLauncher();
        return;
    }
    m_launcherClosing = true;
    m_launcher->setClosing(true);
    // The box idle at once; the launcher keeps its look (in the box: no
    // field) until it is gone.
    if (m_searchBox && m_launcherOverBox) {
        m_searchBox->setText({}); // the placeholder again
        updateSearchBoxLook();
    }
    m_placement->slideOut([this] {
        if (m_launcherClosing)
            finishHidingLauncher();
    });
}

// The launcher goes, having been used for the first time since the memory
// was given back: what is in memory now and was not kept came back for this
// use (or for what ran meanwhile; HotPages tells them apart over two such
// uses). Less what its opening needs, which m_launcherPages has, and the
// file index, which is kept by its blocks.
void App::learnLauncherUse()
{
    if (!std::exchange(m_recordUse, false) || !m_launcher || m_launcher->query().isEmpty())
        return; // nothing typed: the opening alone
    std::thread([pages = m_usePages, launcher = m_launcherPages, clipboard = m_clipPages, bar = m_barPages,
                    index = m_index ? m_index->index() : nullptr] {
        const PageSet resident = PageSet::resident();
        pages->pruneUncommitted();
        pages->learn(notKeptYet(resident, {launcher.get(), clipboard.get(), bar.get(), pages.get()}, index));
    }).detach();
}

// A file dialog came to the front, and the bar is about to come under it:
// nothing was pressed for it, so this is its "press". What it needs to come
// up is read back ahead, as for the launcher and the clipboard (beginTrigger):
// stayed when the rest was given back, unless Windows took it all the same.
void App::barComing()
{
    if (!m_barWindow || !m_barPages || (m_dialogBar && m_dialogBar->isShown()))
        return;
    const std::uint64_t now = ::GetTickCount64();
    const std::uint64_t idleMs = m_barShownTick ? now - m_barShownTick : 0;
    m_barShownTick = now;
    const qint64 trimmedAt = m_idleTrim ? m_idleTrim->lastTrim().atMs : 0;
    const bool trimmed = trimmedAt > m_barSeenMs;
    if (m_idleTrim)
        m_idleTrim->used(); // it may come without ever taking the focus, which would tell IdleTrim
    if ((trimmed || idleMs >= 15'000) && m_barPages->bytes() > 0)
        std::thread([kept = m_barPages->pages()] { kept.prefetch(); }).detach();
    // Its first frame from now on tells what else it uses (barSeen).
    if (!std::exchange(m_recordBar, trimmed) && trimmed) {
        connect(m_barWindow, &QQuickWindow::frameSwapped, this, &App::barSeen,
            static_cast<Qt::ConnectionType>(Qt::QueuedConnection | Qt::SingleShotConnection));
    }
    if (!trimmed)
        m_barSeenMs = QDateTime::currentMSecsSinceEpoch();
}

// The bar drew the frame it was shown for, the first time since the memory
// was given back: what is in memory now and no window keeps yet came back
// for it (or for what ran meanwhile; HotPages tells them apart over two).
void App::barSeen()
{
    m_barSeenMs = QDateTime::currentMSecsSinceEpoch();
    if (!std::exchange(m_recordBar, false))
        return;
    std::thread([pages = m_barPages, launcher = m_launcherPages, clipboard = m_clipPages, use = m_usePages,
                    index = m_index ? m_index->index() : nullptr] {
        const PageSet resident = PageSet::resident();
        pages->pruneUncommitted();
        pages->learn(notKeptYet(resident, {launcher.get(), clipboard.get(), pages.get(), use.get()}, index));
    }).detach();
}

void App::finishHidingLauncher()
{
    // Gone, no longer on its way out: what comes next is a new opening. Not
    // earlier (hideLauncher): brought back while it slid out, it was seen
    // all along, and a press after that closes it.
    m_launcherRevealedAt.reset();
    m_launcherClosing = false;
    m_launcher->setClosing(false);
    m_launcherOverBox = false;
    if (m_launcher->inTaskbarBox()) {
        m_launcher->setInTaskbarBox(false);
        if (m_searchBox) {
            m_searchBox->setText({});
            updateSearchBoxLook();
        }
    }
    if (!m_window || !m_window->isVisible())
        return;
    m_window->hide();
    m_lastActivityMs[static_cast<std::size_t>(TriggerWindow::Launcher)] = ::GetTickCount64();
    ++m_revealArmSeq;
    m_namesRevealWait.stop();
    m_deferredSharesLook = false;
    m_launcherReveal.cancel();
    m_typedRows = TypedRows::No;
    m_typedRowsCap.stop();
    win::setCloaked(m_window, false); // hidden before its first frame: drop the cloak
    m_launcher->handleHidden();
    if (m_launcher->panel())
        setPanel(false); // the next opening is the box (hidden: nothing to see of it)
    if (m_pendingSettings && !m_clipClosing) {
        // Queued so Placement::slideOut() finishes resetting the hidden
        // launcher's opacity before Settings opens.
        QMetaObject::invokeMethod(this, [this] {
            if (auto at = std::exchange(m_pendingSettings, {});
                at && !m_launcherClosing && !m_clipClosing && !launcherShown())
                showSettingsNow(*at);
        }, Qt::QueuedConnection);
    }
}

void App::showSearchPanel()
{
    showLauncher({}, {}, false, nullptr, nullptr, false, {}, true);
}

void App::togglePanel()
{
    if (m_window && m_window->isVisible() && !m_launcherClosing)
        setPanel(!m_launcher->panel());
}

void App::applyLauncherPin()
{
    if (!m_window || !m_window->handle())
        return;
    win::setTaskbarWindow(m_window, m_launcher->pinned() && !m_prewarming.load());
    win::setOnTop(m_window, m_pinnedStacking.onTop(m_launcher->pinned(), m_settings.pinnedOnTop));
    if (m_preview)
        m_preview->restack(); // with it: beside it still, and covered when it is
}

// Pinned, it stays as something is opened from it. What was opened is what
// the user asked to see: the launcher (and its preview) stands back among the
// other windows for it, kept over them or not, and is over them again once
// it is in front itself (PinnedStacking).
void App::launcherOpenedSomething()
{
    if (!launcherShown() || !m_launcher->pinned())
        return;
    m_pinnedStacking.opened(PinnedStacking::Clock::now());
    applyLauncherPin();
}

void App::launcherPinnedChanged()
{
    applyLauncherPin();
    // Over the box, its field drawn there: pinned, the window is one of its
    // own (it stays while the user works elsewhere, and can be dragged
    // away), so the field comes back into it and the box goes idle. Where it
    // stands, it stays; the next press on the box brings it to the front.
    if (!m_launcher->pinned() || !launcherShown() || !m_launcherOverBox)
        return;
    if (m_launcher->inTaskbarBox())
        m_launcher->setInTaskbarBox(false);
    if (m_searchBox) {
        m_searchBox->setText({});
        updateSearchBoxLook();
    }
    m_launcherOverBox = false;
    m_launcher->setPureSearch(m_settings.pureSearch);
}

void App::setPanel(bool on, bool opening, QScreen* target)
{
    if (!m_window || on == m_launcher->panel())
        return;
    const auto armPanelUncloak = [this] {
        auto connection = std::make_shared<QMetaObject::Connection>();
        const auto uncloak = [this, connection] {
            QObject::disconnect(*connection);
            if (m_window && !m_launcherReveal.pending() && !m_prewarming.load())
                win::setCloaked(m_window, false);
        };
        *connection = connect(m_frame.get(), &WindowFrame::frameShown, this, uncloak);
        QTimer::singleShot(250ms, this, uncloak); // should no frame come
        m_frame->afterNextFrame();
    };
    if (on) {
        if (!opening && (!m_window->isVisible() || m_launcherClosing || m_launcherReveal.pending() || m_prewarming.load()))
            return;
        // Over Win顺's box on the taskbar: the field comes back into the
        // window, the box goes idle (the panel is a window of its own).
        if (m_launcher->inTaskbarBox())
            m_launcher->setInTaskbarBox(false);
        if (m_searchBox && m_launcherOverBox) {
            m_searchBox->setText({});
            updateSearchBoxLook();
        }
        m_launcherOverBox = false;
        // Expanding an already-visible box into the larger panel: cloak across
        // the native resize until the first panel frame is composed by DWM,
        // avoiding a stretched/blank intermediate frame.
        const bool seen = !opening && m_window->isVisible() && !m_launcherClosing && !m_launcherReveal.pending()
            && !m_prewarming.load();
        if (seen)
            win::setCloaked(m_window, true);
        m_launcher->setPanel(true); // Main.qml lets go of the window's size and lays the panel out
        applySearchShadow(); // the standard one before adding WS_THICKFRAME so style flags settle in one direction
        m_frame->setResizable(true);
        m_placement->enterPanel(target ? target : m_window->screen()); // one move and resize: the panel's size at its spot
        if (seen)
            armPanelUncloak();
        return;
    }
    // Back to the box. A window made smaller shows its last frame cut until
    // it draws the next (pitfalls: the type strip): cloaked meanwhile, and
    // seen again once a frame of the box is on the screen.
    const std::optional<taskbar::Spot> spot = m_placement->taskbarSpot();
    const bool seen = m_window->isVisible() && !m_launcherClosing && !m_launcherReveal.pending() && !m_prewarming.load();
    if (seen)
        win::setCloaked(m_window, true);
    m_placement->leavePanel();
    m_frame->setResizable(false);
    m_launcher->setPanel(false); // Main.qml: the box's size again, before it is placed
    applySearchShadow();
    if (spot)
        m_placement->attachTaskbar(*spot);
    else
        m_placement->placeOn(m_window->screen() ? m_window->screen() : QGuiApplication::primaryScreen());
    if (seen)
        armPanelUncloak();
}

} // namespace ws
