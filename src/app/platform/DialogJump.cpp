#include "DialogJump.h"

#include "FileDialog.h"
#include "BlenderFileDialog.h"
#include "DiagnosticLog.h"
#include "FileManagers.h"
#include "Foreground.h"
#include "Integrity.h"
#include "PathText.h"
#include "PulsePickerDialog.h"
#include "TessoaQuery.h"

#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QString>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <utility>

using namespace std::chrono_literals;
using namespace Qt::StringLiterals;

namespace ws {

namespace {

DialogJump* g_instance = nullptr; // for the WinEvent callbacks

// How long a window is awaited to become a file dialog (DialogJump::await),
// and the pauses between the looks at it when nothing happens in it: doubled
// each time, up to the longest; then, for a file dialog left behind, one a
// second. After its thread makes, shows or focuses a window it is looked at
// again a moment later, once for a burst.
constexpr auto kAwaitFor = 5s;
constexpr auto kFirstLook = 30ms;
constexpr auto kLongestLook = 800ms;
constexpr auto kBehindLook = 1s;
constexpr auto kAfterEvent = 15ms;
// How long the file managers may take to tell their folders before that is
// written down (Pulse alone may take 3.5 s: FileManagers.h).
constexpr auto kToldWithin = 6s;

bool hasClass(HWND hwnd, const wchar_t* name)
{
    wchar_t buffer[32] {};
    return hwnd && ::GetClassNameW(hwnd, buffer, static_cast<int>(std::size(buffer))) > 0 && ::wcscmp(buffer, name) == 0;
}

// A window that may become a file dialog once all of its controls are there.
bool dialogLike(HWND hwnd)
{
    return hasClass(hwnd, L"#32770") || hasClass(hwnd, L"TSelectFolderForm") || hasClass(hwnd, L"TSelectDirDlg")
        || hasClass(hwnd, pulsepicker::kWindowClass) || blenderdialog::mayBe(hwnd);
}

// A file dialog for the bar, including older, copy-only Tessoa pickers.
bool fileWindow(HWND hwnd)
{
    return filedialog::kind(hwnd) != filedialog::Kind::None || filedialog::isTessoaPicker(hwnd);
}

// A Tessoa picker has no native controls. Its short-lived command line
// client targets this very dialog; never try again without a target.
bool goToFolder(HWND dialog, const std::wstring& folder)
{
    if (filedialog::kind(dialog) == filedialog::Kind::Tessoa)
        return tessoa::navigate(dialog, folder, false, tessoa::Target::Picker);
    return filedialog::goTo(dialog, folder);
}

bool sameFolder(const std::wstring& a, const std::wstring& b)
{
    return pathtext::sameFolder(QString::fromStdWString(a), QString::fromStdWString(b));
}

// Local folder still reachable on disk; skip UNC and remote drives so a dead
// server never stalls a freshly opened file dialog.
bool reachableRememberedFolder(const std::wstring& folder)
{
    if (folder.size() < 3 || folder[1] != L':' || folder[2] != L'\\')
        return false;
    const std::wstring root = folder.substr(0, 3);
    if (::GetDriveTypeW(root.c_str()) == DRIVE_REMOTE)
        return false;
    const DWORD attrs = ::GetFileAttributesW(folder.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

QString className(HWND hwnd)
{
    wchar_t buffer[64] {};
    return hwnd && ::GetClassNameW(hwnd, buffer, static_cast<int>(std::size(buffer))) > 0 ? QString::fromWCharArray(buffer) : QString();
}

// A move of a dialog, in the diagnostics: whose dialog and of which kind, how
// it was asked for, how long it took, and how the dialog was left (in front?
// the keyboard focus where? the mouse held by something?). No folder, no
// name. A report that a file needs several clicks after Ctrl+G could not be
// repeated here and told none of this; the next one's package does.
QLatin1StringView kindName(HWND dialog)
{
    using Kind = filedialog::Kind;
    const Kind kind = filedialog::kind(dialog);
    return kind == Kind::Open ? "open"_L1 : kind == Kind::Save ? "save"_L1 : kind == Kind::Folder ? "folder"_L1
        : kind == Kind::Legacy ? "legacy"_L1 : kind == Kind::Browse ? "browse"_L1 : kind == Kind::Tessoa ? "tessoa"_L1 : "none"_L1;
}

// The file manager a folder was taken from, in the diagnostics: by its name
// in the settings.
QLatin1StringView managerId(filemanager::Kind kind)
{
    for (const auto& [named, id] : filemanager::kSettingNames) {
        if (named == kind)
            return QLatin1StringView(id);
    }
    return "unknown"_L1;
}

// `folder`: where it was to go. Whether the dialog then shows that folder is
// told too, where the dialog says where it is ("went" is only what the way
// taken answered): "the window flickers and does not go" on Windows 10 could
// not be repeated here either. `from`: whose folder it was, when a file
// manager's ("Ctrl+G goes to the wrong folder" told nothing of where it was
// read: GitHub #679).
void recordMove(QLatin1StringView how, HWND dialog, bool went, std::chrono::steady_clock::time_point began,
    const std::wstring& folder = {}, QLatin1StringView from = {})
{
    if (!diagnostics::enabled())
        return;
    GUITHREADINFO info {sizeof(GUITHREADINFO)};
    const DWORD thread = ::GetWindowThreadProcessId(dialog, nullptr);
    const bool known = thread && ::GetGUIThreadInfo(thread, &info);
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
    QJsonObject details {{u"how"_s, how}, {u"program"_s, foreground::programOf(dialog)}, {u"kind"_s, kindName(dialog)},
        {u"by_rule"_s, filedialog::byRule(dialog)}, {u"went"_s, went}, {u"ms"_s, static_cast<qint64>(took)},
        {u"in_front"_s, ::GetForegroundWindow() == dialog},
        {u"focus"_s, known ? className(info.hwndFocus) : u"?"_s},
        {u"capture"_s, known ? className(info.hwndCapture) : u"?"_s}};
    std::optional<bool> arrived;
    if (const std::wstring here = folder.empty() ? std::wstring() : filedialog::currentFolder(dialog); !here.empty()) {
        arrived = sameFolder(here, folder);
        details.insert(u"arrived"_s, *arrived);
    }
    if (!from.isEmpty())
        details.insert(u"from"_s, from);
    if (filedialog::kind(dialog) != filedialog::Kind::Tessoa) {
        const filedialog::MoveTrace trace = filedialog::lastMoveTrace();
        const auto stageEq = [](const char* s, const char* expect) {
            return s && std::string_view(s) == expect;
        };
        const bool addrSame = stageEq(trace.address.stage, "same");
        const bool addrWent = stageEq(trace.address.stage, "went");
        const bool nameWent = stageEq(trace.name.stage, "went");
        if (addrSame)
            details.insert(u"via"_s, u"same"_s);
        else if (addrWent)
            details.insert(u"via"_s, u"addr"_s);
        else if (nameWent)
            details.insert(u"via"_s, u"name"_s);

        const auto addStep = [&](const QString& prefix, const filedialog::MoveTrace::Step& s, bool withHadBox) {
            if (!s.stage || !s.stage[0])
                return;
            details.insert(prefix + u"_step"_s, QString::fromLatin1(s.stage));
            if (s.win32Error)
                details.insert(prefix + u"_err"_s, static_cast<qint64>(s.win32Error));
            if (s.setResult >= 0)
                details.insert(prefix + u"_lresult"_s, static_cast<qint64>(s.setResult));
            if (s.wantLen >= 0) {
                details.insert(prefix + u"_want"_s, s.wantLen);
                details.insert(prefix + u"_ascii"_s, s.wantAscii);
            }
            if (s.gotLen >= 0)
                details.insert(prefix + u"_got"_s, s.gotLen);
            if (s.beforeLen >= 0)
                details.insert(prefix + u"_before"_s, s.beforeLen);
            if (s.diff && s.diff[0])
                details.insert(prefix + u"_diff"_s, QString::fromLatin1(s.diff));
            details.insert(prefix + u"_vis"_s, s.boxVisible);
            if (!s.boxUnicode)
                details.insert(prefix + u"_unicode"_s, false);
            if (s.boxReadOnly)
                details.insert(prefix + u"_readonly"_s, true);
            if (s.boxDisabled)
                details.insert(prefix + u"_disabled"_s, true);
            if (s.boxLimit >= 0)
                details.insert(prefix + u"_limit"_s, s.boxLimit);
            if (withHadBox)
                details.insert(prefix + u"_had_box"_s, s.hadBox);
        };

        const bool failed = !went || (arrived && !*arrived);
        if (failed) {
            addStep(u"addr"_s, trace.address, true);
            addStep(u"name"_s, trace.name, false);
            addStep(u"file"_s, trace.file, false);
        } else {
            // Even when navigation succeeded, record compact target shape and
            // any address-bar failure that fell back to goByName (#932).
            if (addrSame || addrWent) {
                if (trace.address.wantLen >= 0) {
                    details.insert(u"addr_want"_s, trace.address.wantLen);
                    details.insert(u"addr_ascii"_s, trace.address.wantAscii);
                }
                if (addrWent)
                    details.insert(u"addr_had_box"_s, trace.address.hadBox);
            } else if (nameWent) {
                if (trace.address.stage && trace.address.stage[0])
                    addStep(u"addr"_s, trace.address, true);
                if (trace.name.wantLen >= 0) {
                    details.insert(u"name_want"_s, trace.name.wantLen);
                    details.insert(u"name_ascii"_s, trace.name.wantAscii);
                }
            }
        }
    }
    diagnostics::record(u"dialog-move"_s, std::move(details));
}

// A move asked for and not tried, which shows nothing: no file manager
// folder was found ("no-folder"), the dialog was not in front ("not-front"),
// it was hung ("hung") or still initializing ("not-ready"), or the file
// managers have not answered yet ("waiting").
void recordSkipped(QLatin1StringView how, HWND dialog, QLatin1StringView why)
{
    if (diagnostics::enabled())
        diagnostics::record(u"dialog-move-skipped"_s,
            {{u"how"_s, how}, {u"program"_s, foreground::programOf(dialog)}, {u"kind"_s, kindName(dialog)}, {u"why"_s, why}});
}

// For a move about to be asked of the worker: set once the file managers
// have told their folders. Still unset after kToldWithin, the move waits on
// a program that does not answer (or on a move before it that does), which
// shows nothing and so is written down. On the GUI thread; `context` ends the wait.
std::shared_ptr<std::atomic<bool>> watchTold(QObject* context, QLatin1StringView how, HWND dialog)
{
    auto told = std::make_shared<std::atomic<bool>>(false);
    QTimer::singleShot(kToldWithin, context, [told, how, dialog] {
        if (told->load())
            return;
        qWarning() << "A file dialog's move still waits for the file managers to tell their folders";
        recordSkipped(how, dialog, "waiting"_L1);
    });
    return told;
}

} // namespace

DialogJump::DialogJump(Callbacks callbacks)
    : m_callbacks(std::move(callbacks))
{
    g_instance = this;
    m_recheck.setSingleShot(true);
    QObject::connect(&m_recheck, &QTimer::timeout, &m_recheck, [this] { recheck(); });
    m_rememberTimer.setSingleShot(true);
    m_rememberTimer.setInterval(500ms);
    QObject::connect(&m_rememberTimer, &QTimer::timeout, &m_rememberTimer, [this] {
        if (m_rememberFolder && m_dialog && ::IsWindow(m_dialog) && !integrity::higherThanOurs(m_dialog)) {
            const HWND dialog = m_dialog;
            m_worker.post([this, dialog] { recordCurrentFolder(dialog); });
        }
    });
    // Out of context: delivered through this (the GUI) thread's message loop.
    m_foregroundHook = ::SetWinEventHook(
        EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, &DialogJump::onForeground, 0, 0, WINEVENT_OUTOFCONTEXT);
    follow(::GetForegroundWindow());
}

DialogJump::~DialogJump()
{
    stopAwaiting();
    if (m_foregroundHook)
        ::UnhookWinEvent(m_foregroundHook);
    if (m_locationHook)
        ::UnhookWinEvent(m_locationHook);
    if (m_dragHook)
        ::UnhookWinEvent(m_dragHook);
    g_instance = nullptr;
    setRegistered(false);
}

void CALLBACK DialogJump::onForeground(HWINEVENTHOOK, DWORD, HWND hwnd, LONG, LONG, DWORD, DWORD)
{
    if (!g_instance)
        return;
    // What is in front now goes first: File Explorer, taken to another folder
    // by a program, says it came to the front while the dialog stays there.
    // (None in front, between two: the one named.)
    const HWND foreground = ::GetForegroundWindow();
    g_instance->follow(foreground ? foreground : hwnd);
    // But a dialog the event names may not be in front: opened by a program
    // that may not take the front (a console program's, from Windows
    // Terminal), it stays behind, and when it does come up no event may come
    // (docs/pitfalls.md). So it is awaited, unless one in front is.
    if (foreground && hwnd && hwnd != foreground && g_instance->m_pending != foreground)
        g_instance->await(hwnd, false);
}

void CALLBACK DialogJump::onPending(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG object, LONG, DWORD, DWORD)
{
    if (!g_instance || !g_instance->m_pending)
        return;
    const HWND pending = g_instance->m_pending;
    QTimer& recheck = g_instance->m_recheck;
    if (event == EVENT_OBJECT_DESTROY) {
        if (hwnd == pending && object == OBJID_WINDOW)
            g_instance->stopAwaiting();
        return;
    }
    // In the dialog, a control made or shown (it may be the one still
    // missing) or the focus taken; not in the program's other windows on that
    // thread. Or the thread restacked its windows (named by the desktop): it
    // came up, which no foreground event says for a window opened behind
    // (docs/pitfalls.md), measured 3 ms after.
    const bool inDialog = hwnd == pending || ::IsChild(pending, hwnd);
    const bool look = (inDialog
                          && (event == EVENT_OBJECT_FOCUS
                              || ((event == EVENT_OBJECT_CREATE || event == EVENT_OBJECT_SHOW) && object == OBJID_WINDOW)))
        || (event == EVENT_OBJECT_REORDER && hwnd == ::GetDesktopWindow());
    if (look && (!recheck.isActive() || recheck.remainingTimeAsDuration() > kAfterEvent))
        recheck.start(kAfterEvent);
}

void CALLBACK DialogJump::onLocation(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG object, LONG, DWORD, DWORD)
{
    // The dialog's thread reordered the top-level windows (named by the
    // desktop): clicked into, the dialog came up, or with its program's
    // window, a click on the disabled owner of a modal one. No owner keeps
    // the bar above them (#95): it follows as for a move, unless it is still
    // right above the dialog (dialogRestacked).
    if (event == EVENT_OBJECT_REORDER && hwnd == ::GetDesktopWindow() && g_instance) {
        if (g_instance->m_callbacks.dialogRestacked)
            g_instance->m_callbacks.dialogRestacked();
        else if (g_instance->m_callbacks.dialogMoved)
            g_instance->m_callbacks.dialogMoved();
        return;
    }
    if (!g_instance || !hwnd)
        return;
    if (hwnd != g_instance->m_dialog) {
        // Navigating inside the dialog updates its child views / crumbs:
        // debounce a snapshot so we remember the user's manual folder choice.
        if (g_instance->m_rememberFolder && g_instance->m_dialog && event == EVENT_OBJECT_SHOW
            && ::IsChild(g_instance->m_dialog, hwnd)) {
            g_instance->m_rememberTimer.start();
        }
        return;
    }
    if (event == EVENT_SYSTEM_MOVESIZESTART || event == EVENT_SYSTEM_MOVESIZEEND) {
        if (g_instance->m_callbacks.dialogDragged)
            g_instance->m_callbacks.dialogDragged(event == EVENT_SYSTEM_MOVESIZESTART);
        return;
    }
    // The hook hears the whole thread: the caret, the cursor, every control.
    if (event != EVENT_OBJECT_SHOW && event != EVENT_OBJECT_HIDE && event != EVENT_OBJECT_LOCATIONCHANGE)
        return;
    if (object == OBJID_WINDOW && event == EVENT_OBJECT_HIDE && !::IsWindowVisible(hwnd)) {
        // Reusable dialogs (e.g. Qt/WPS) hide rather than destroy on close:
        // forget them so the next open triggers auto-jump as a fresh dialog.
        std::erase(g_instance->m_seen, hwnd);
        std::erase(g_instance->m_wentToManager, hwnd);
        if (g_instance->m_lastDialog == hwnd)
            g_instance->m_lastDialog = nullptr;
    }
    if (object == OBJID_WINDOW && g_instance->m_callbacks.dialogMoved)
        g_instance->m_callbacks.dialogMoved();
}

void DialogJump::follow(HWND foreground)
{
    if (isCompanion(foreground)) {
        // The bar, its preview, the clipboard: the dialog is still the one. Not
        // back from a file manager then, whatever is picked there: no going by itself after that.
        std::erase(m_wentToManager, m_lastDialog); // m_dialog: null since the file manager came up
        return;
    }
    const auto stale = [foreground](HWND dialog) {
        return dialog != foreground && (!::IsWindow(dialog) || !::IsWindowVisible(dialog));
    };
    if (m_probing && m_probing != foreground) {
        if (m_probingFromManager && !stale(m_probing)
            && std::ranges::find(m_wentToManager, m_probing) == m_wentToManager.end())
            m_wentToManager.push_back(m_probing);
        m_probing = nullptr;
        m_probingFromManager = false;
    }
    std::erase_if(m_wentToManager, stale);
    std::erase_if(m_seen, stale);
    if (m_lastDialog && stale(m_lastDialog))
        m_lastDialog = nullptr;
    // Left for a file manager, straight or by way of the taskbar, the task
    // switcher or the Start menu (each in front for a moment): on the way
    // back the dialog may go to the folder shown there.
    // Clover in front is a tab's Explorer window, or Clover's own (its tab
    // strip clicked). The window used is Clover's either way: the tab it
    // shows may be another by the time it is asked.
    const HWND root = ::GetAncestor(foreground, GA_ROOT);
    const bool clover = filemanager::cloverShownTab(root) != nullptr;
    if (clover || filemanager::kindOf(foreground).has_value()) {
        // Its folder is the one to go to, also once it is put away (GitHub #561).
        filemanager::noteUsed(clover ? root : foreground);
        if (m_autoJump && m_lastDialog && ::IsWindow(m_lastDialog)
            && std::ranges::find(m_wentToManager, m_lastDialog) == m_wentToManager.end())
            m_wentToManager.push_back(m_lastDialog);
    }
    const bool fromManager = std::erase(m_wentToManager, foreground) > 0;
    // Never attach to GUI-thread modal windows: following their drag on the
    // same thread caused linux.do #222. Our shell pickers now have their own
    // STA thread, so they can use the same navigation as other file dialogs.
    DWORD process = 0;
    const DWORD thread = foreground ? ::GetWindowThreadProcessId(foreground, &process) : 0;
    if (thread == ::GetCurrentThreadId() && process == ::GetCurrentProcessId()) {
        setDialog(nullptr, false);
        return;
    }
    // Elevated dialogs: the UI cannot send them navigation across UIPI, but
    // the index service's helper can (setDialog registers Ctrl+G and auto-jump
    // only when canFollow allows it); without the service, DialogBar copies
    // the path for manual paste, as for older Tessoa pickers.
    const bool fileDialog = fileWindow(foreground);
    qint64 awaitMs = 0;
    if (fileDialog && foreground == m_pending) {
        awaitMs = std::max<qint64>(0,
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - m_pendingSince).count());
        stopAwaiting(); // up, and an event said so this time
    }
    if (fileDialog && foreground != m_dialog)
        m_lastAwaitMs = awaitMs;
    else if (!fileDialog)
        m_lastAwaitMs = 0;
    setDialog(fileDialog ? foreground : nullptr, fromManager);
    if (fileDialog)
        return;
    // A dialog may come to the front before all of its controls are there:
    // some come seconds later (opened behind another window, on a slow drive).
    if (dialogLike(foreground)) {
        await(foreground, fromManager);
    } else if (filedialog::mayBeKingsoft(foreground) && !filedialog::probed(foreground)) {
        // WPS Office's own, asked through UI Automation: on the worker, as
        // that waits on the program.
        probeKingsoft(foreground, fromManager, true);
    }
}

void DialogJump::probeKingsoft(HWND hwnd, bool fromManager, bool allowRetry)
{
    if (m_probing == hwnd) {
        m_probingFromManager = m_probingFromManager || fromManager;
        return;
    }
    m_probing = hwnd;
    m_probingFromManager = fromManager;
    m_worker.post([this, hwnd, allowRetry] {
        if (filedialog::probe(hwnd) == filedialog::Kind::None) {
            const bool undecided = allowRetry && filedialog::mayBeKingsoft(hwnd) && !filedialog::probed(hwnd);
            QMetaObject::invokeMethod(&m_recheck, [this, hwnd, undecided] {
                const bool back = (m_probing == hwnd && m_probingFromManager)
                    || std::erase(m_wentToManager, hwnd) > 0;
                if (m_probing == hwnd) {
                    m_probing = nullptr;
                    m_probingFromManager = false;
                }
                if (undecided && ::GetForegroundWindow() == hwnd && m_dialog != hwnd) {
                    QTimer::singleShot(500ms, &m_recheck, [this, hwnd, back] {
                        if (::GetForegroundWindow() == hwnd && m_dialog != hwnd
                            && filedialog::mayBeKingsoft(hwnd) && !filedialog::probed(hwnd))
                            probeKingsoft(hwnd, back, false);
                    });
                }
            }, Qt::QueuedConnection);
            return;
        }
        QMetaObject::invokeMethod(&m_recheck, [this, hwnd] {
            const bool back = (m_probing == hwnd && m_probingFromManager)
                || std::erase(m_wentToManager, hwnd) > 0;
            if (m_probing == hwnd) {
                m_probing = nullptr;
                m_probingFromManager = false;
            }
            if (::GetForegroundWindow() == hwnd && m_dialog != hwnd)
                setDialog(hwnd, back);
        }, Qt::QueuedConnection);
    });
}

void DialogJump::await(HWND candidate, bool fromManager)
{
    DWORD process = 0;
    const DWORD thread = ::GetWindowThreadProcessId(candidate, &process);
    if (!thread || (thread == ::GetCurrentThreadId() && process == ::GetCurrentProcessId()) || isCompanion(candidate)
        || (!dialogLike(candidate) && !fileWindow(candidate)))
        return;
    const bool front = ::GetForegroundWindow() == candidate;
    if (candidate != m_pending) {
        // A file dialog left behind stays awaited over a window that is
        // neither in front nor a file dialog yet (a message box, say).
        if (m_pending && !front && ::IsWindow(m_pending) && !fileWindow(candidate) && fileWindow(m_pending))
            return;
        stopAwaiting();
        m_pending = candidate;
        m_pendingSince = std::chrono::steady_clock::now();
        m_pendingUntil = m_pendingSince + kAwaitFor;
        m_pendingStep = kFirstLook;
        m_pendingFront = front;
        // Out of context, its thread only, and only while awaited (onPending).
        m_pendingHook = ::SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_FOCUS, nullptr, &DialogJump::onPending,
            process, thread, WINEVENT_OUTOFCONTEXT);
    }
    m_pendingFromManager = m_pendingFromManager || fromManager;
    m_recheck.stop();
    recheck();
}

void DialogJump::recheck()
{
    const HWND dialog = m_pending;
    if (!dialog)
        return;
    if (!::IsWindow(dialog)) {
        stopAwaiting();
        return;
    }
    // Taken once in front with all a file dialog has; asked again each time,
    // as what the event named may since have become something else.
    const bool fileDialog = fileWindow(dialog);
    const bool front = ::GetForegroundWindow() == dialog;
    if (fileDialog && front) {
        const bool fromManager = std::erase(m_wentToManager, dialog) > 0 || m_pendingFromManager;
        m_lastAwaitMs = std::max<qint64>(0,
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - m_pendingSince).count());
        stopAwaiting();
        setDialog(dialog, fromManager);
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (front && !m_pendingFront) {
        // Up only now: the whole while again for its controls, from here.
        m_pendingUntil = now + kAwaitFor;
        m_pendingStep = kFirstLook;
    }
    m_pendingFront = front;
    if (now >= m_pendingUntil) {
        // Still no file dialog: none (a message box, say). A file dialog
        // behind is watched until it comes up or goes.
        if (!fileDialog) {
            if (hasClass(dialog, pulsepicker::kWindowClass)) {
                const bool elevated = integrity::higherThanOurs(dialog);
                const bool e101 = pulsepicker::edit(dialog, pulsepicker::kAddressEditId) != nullptr;
                const bool e102 = pulsepicker::edit(dialog, pulsepicker::kFileNameEditId) != nullptr;
                const bool e103 = pulsepicker::edit(dialog, pulsepicker::kSearchEditId) != nullptr;
                qWarning() << "Pulse picker window was not recognised after waiting: edits" << e101 << e102 << e103
                           << "elevated" << elevated;
                if (diagnostics::enabled()) {
                    diagnostics::record(u"pulse-picker-unrecognized"_s,
                        {{u"program"_s, foreground::programOf(dialog)}, {u"elevated"_s, elevated},
                            {u"in_front"_s, front}, {u"edit101"_s, e101}, {u"edit102"_s, e102}, {u"edit103"_s, e103}});
                }
            }
            stopAwaiting();
        } else {
            m_recheck.start(kBehindLook);
        }
        return;
    }
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(m_pendingUntil - now);
    m_recheck.start(std::min(m_pendingStep, left));
    m_pendingStep = std::min(m_pendingStep * 2, std::chrono::milliseconds(kLongestLook));
}

void DialogJump::stopAwaiting()
{
    m_recheck.stop();
    if (m_pendingHook) {
        ::UnhookWinEvent(m_pendingHook);
        m_pendingHook = nullptr;
    }
    m_pending = nullptr;
    m_pendingFromManager = false;
}

void DialogJump::setDialog(HWND dialog, bool fromManager)
{
    if (!dialog && !m_dialog)
        return;
    const HWND previous = m_dialog;
    if (dialog != m_dialog) {
        m_rememberTimer.stop();
        if (m_rememberFolder && previous && ::IsWindow(previous) && !integrity::higherThanOurs(previous))
            m_worker.post([this, previous] { recordCurrentFolder(previous); });
        for (HWINEVENTHOOK* hook : {&m_locationHook, &m_dragHook}) {
            if (*hook) {
                ::UnhookWinEvent(*hook);
                *hook = nullptr;
            }
        }
        m_dialog = dialog;
        if (dialog) {
            m_lastDialog = dialog;
            DWORD process = 0;
            const DWORD thread = ::GetWindowThreadProcessId(dialog, &process);
            // Shown, hidden, moved: a dialog comes to the front before it shows.
            m_locationHook = ::SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_LOCATIONCHANGE, nullptr,
                &DialogJump::onLocation, process, thread, WINEVENT_OUTOFCONTEXT);
            // Dragged or sized by its frame (with the mouse, or Alt+Space then
            // the arrow keys): the bar keeps out of the way till it is let go.
            m_dragHook = ::SetWinEventHook(EVENT_SYSTEM_MOVESIZESTART, EVENT_SYSTEM_MOVESIZEEND, nullptr,
                &DialogJump::onLocation, process, thread, WINEVENT_OUTOFCONTEXT);
        }
    }
    setRegistered(!m_hotkey.isEmpty() && canFollow(dialog));
    if (m_callbacks.dialogChanged)
        m_callbacks.dialogChanged(dialog);

    if (dialog && (m_autoJump || m_rememberFolder) && canFollow(dialog)
        && !(m_callbacks.keptOut && m_callbacks.keptOut(dialog))) {
        std::erase_if(m_seen, [dialog](HWND seen) { return seen != dialog && (!::IsWindow(seen) || !::IsWindowVisible(seen)); });
        const bool first = std::ranges::find(m_seen, dialog) == m_seen.end();
        if (first)
            m_seen.push_back(dialog);
        const bool ownBox = first && filedialog::hasFolderBox(dialog);
        const bool doAuto = m_autoJump && jumptargets::goesByItself(first, fromManager, m_atOpen, ownBox);
        const bool doRemember = jumptargets::remembersOnOpen(first, m_rememberFolder, ownBox);
        if (doAuto) {
            m_worker.post([this, dialog, first = first && !fromManager, doRemember,
                              told = watchTold(&m_recheck, "auto"_L1, dialog)] {
                autoJump(dialog, first, doRemember, *told);
            });
        } else if (doRemember) {
            m_worker.post([this, dialog] { rememberJump(dialog); });
        }
    }
}

void DialogJump::setHotkey(const QString& shortcut)
{
    if (m_hotkey != shortcut) {
        setRegistered(false);
        m_hotkey = shortcut;
        m_warned = false;
    }
    refreshElevated();
}

bool DialogJump::canFollow(HWND dialog) const
{
    if (!dialog)
        return false;
    // Older Tessoa pickers have no navigation API; API 3 pickers work at the
    // same integrity level only (the service helper does not drive Tessoa).
    if (filedialog::isTessoaPicker(dialog))
        return filedialog::kind(dialog) == filedialog::Kind::Tessoa && !integrity::higherThanOurs(dialog);
    if (!integrity::higherThanOurs(dialog))
        return true;
    return m_callbacks.elevatedNavAvailable && m_callbacks.elevatedNavAvailable();
}

bool DialogJump::elevatedNav(HWND dialog) const
{
    return dialog && integrity::higherThanOurs(dialog) && !filedialog::isTessoaPicker(dialog)
        && m_callbacks.navigateElevated && m_callbacks.elevatedNavAvailable && m_callbacks.elevatedNavAvailable();
}

void DialogJump::refreshElevated()
{
    setRegistered(!m_hotkey.isEmpty() && canFollow(m_dialog));
}

void DialogJump::setRegistered(bool on)
{
    if (on == m_registered)
        return;
    if (!on) {
        m_callbacks.setHotkey({});
        m_registered = false;
        return;
    }
    m_registered = m_callbacks.setHotkey(m_hotkey);
    if (!m_registered && !std::exchange(m_warned, true)) {
        const DWORD error = ::GetLastError();
        qWarning("DialogJump: RegisterHotKey failed (Windows error %lu)", error);
        diagnostics::record(u"dialog-hotkey-failed"_s, {{u"win32_error"_s, static_cast<qint64>(error)}});
    }
}

void DialogJump::noteSent(HWND dialog, const std::wstring& folder, const std::wstring& front)
{
    if (const auto it = std::ranges::find(m_sentTo, dialog, &decltype(m_sentTo)::value_type::first); it != m_sentTo.end())
        it->second = {folder, front};
    else
        m_sentTo.emplace_back(dialog, jumptargets::Sent {folder, front});
}

void DialogJump::autoJump(HWND dialog, bool first, bool fallbackRemember, std::atomic<bool>& told)
{
    const bool elevated = integrity::higherThanOurs(dialog);
    if (elevated && !elevatedNav(dialog)) {
        told = true; // not asked
        return;
    }
    const std::vector<filemanager::Folder> folders = filemanager::openFolders();
    told = true;
    // Tessoa may have only background tabs with a path (Home in front).
    // Keep those for Ctrl+G, never silently change a Save dialog to one.
    if (folders.empty() || folders.front().manualOnly) {
        if (fallbackRemember) {
            rememberJump(dialog);
            return;
        }
        recordSkipped("auto"_L1, dialog, "no-folder"_L1);
        return;
    }
    const std::wstring folder = elevated ? folders.front().path : jumptargets::destination(folders.front().path, false);
    std::erase_if(m_sentTo, [dialog](const auto& sent) {
        return sent.first != dialog && (!::IsWindow(sent.first) || !::IsWindowVisible(sent.first));
    });
    if (first)
        std::erase_if(m_sentTo, [dialog](const auto& sent) { return sent.first == dialog; });
    // Back from a file manager: to the folder in front there, each time,
    // whether the user went to it there or picked a window already showing
    // it (GitHub #334: the second folder picked was not gone to). Not to the
    // one the dialog was sent to last, though: the file manager only looked
    // at, the dialog stays where the user has taken it since.
    const auto sent = std::ranges::find(m_sentTo, dialog, &decltype(m_sentTo)::value_type::first);
    if (!first && sent != m_sentTo.end() && sameFolder(sent->second.folder, folder))
        return;
    if (elevated) {
        // We cannot read the elevated dialog's current folder across UIPI; the
        // helper navigates it (a no-op if it is already there). No "go back"
        // origin, since we never read where it was.
        m_callbacks.navigateElevated(dialog, folder);
        noteSent(dialog, folder, folder);
        return;
    }
    if (::IsHungAppWindow(dialog)) {
        recordSkipped("auto"_L1, dialog, "hung"_L1);
        return;
    }
    filedialog::waitForFront(dialog);
    if (first && !filedialog::waitForLocation(dialog)) {
        // Still initializing (white-screened / empty crumbs) or hung: do not
        // click its address bar or fall back to its file name box.
        recordSkipped("auto"_L1, dialog, ::IsHungAppWindow(dialog) ? "hung"_L1 : "not-ready"_L1);
        return;
    }
    if (::GetForegroundWindow() != dialog) {
        recordSkipped("auto"_L1, dialog, "not-front"_L1);
        return; // the user has gone on
    }
    if (::IsHungAppWindow(dialog)) {
        recordSkipped("auto"_L1, dialog, "hung"_L1);
        return;
    }
    const std::wstring from = filedialog::currentFolder(dialog);
    if (sameFolder(from, folder)) {
        noteSent(dialog, folder, folder); // there already: as good as sent
        return;
    }
    const auto began = std::chrono::steady_clock::now();
    const bool went = goToFolder(dialog, folder);
    recordMove("auto"_L1, dialog, went, began, folder, managerId(folders.front().shownIn));
    if (!went) {
        qWarning() << "The file dialog did not go to the file manager's folder by itself";
        return;
    }
    noteSent(dialog, folder, folder);
    if (m_rememberFolder && m_callbacks.rememberFolder)
        m_callbacks.rememberFolder(foreground::programOf(dialog), folder);
    if (m_callbacks.autoJumped)
        m_callbacks.autoJumped(dialog, from);
}

void DialogJump::rememberJump(HWND dialog)
{
    if (!m_callbacks.rememberedFolder)
        return;
    const bool elevated = integrity::higherThanOurs(dialog);
    if (elevated && !elevatedNav(dialog))
        return;
    const QString program = foreground::programOf(dialog);
    if (program.isEmpty())
        return;
    const std::wstring remembered = m_callbacks.rememberedFolder(program);
    if (!reachableRememberedFolder(remembered)) {
        if (!remembered.empty())
            recordSkipped("remember"_L1, dialog, "unreachable"_L1);
        return;
    }
    const std::wstring folder = elevated ? remembered : jumptargets::destination(remembered, false);
    if (elevated) {
        m_callbacks.navigateElevated(dialog, folder);
        return;
    }
    if (::IsHungAppWindow(dialog)) {
        recordSkipped("remember"_L1, dialog, "hung"_L1);
        return;
    }
    filedialog::waitForFront(dialog);
    if (!filedialog::waitForLocation(dialog)) {
        recordSkipped("remember"_L1, dialog, ::IsHungAppWindow(dialog) ? "hung"_L1 : "not-ready"_L1);
        return;
    }
    if (::GetForegroundWindow() != dialog || ::IsHungAppWindow(dialog)) {
        recordSkipped("remember"_L1, dialog, ::IsHungAppWindow(dialog) ? "hung"_L1 : "not-front"_L1);
        return;
    }
    const std::wstring from = filedialog::currentFolder(dialog);
    if (sameFolder(from, folder))
        return;
    const auto began = std::chrono::steady_clock::now();
    const bool went = goToFolder(dialog, folder);
    recordMove("remember"_L1, dialog, went, began, folder);
    if (went && m_callbacks.autoJumped)
        m_callbacks.autoJumped(dialog, from);
}

void DialogJump::recordCurrentFolder(HWND dialog)
{
    if (!m_rememberFolder || !m_callbacks.rememberFolder || !dialog || !::IsWindow(dialog)
        || integrity::higherThanOurs(dialog) || ::IsHungAppWindow(dialog))
        return;
    const QString program = foreground::programOf(dialog);
    if (program.isEmpty())
        return;
    const std::wstring current = filedialog::currentFolder(dialog);
    if (!current.empty())
        m_callbacks.rememberFolder(program, current);
}

void DialogJump::jump()
{
    const HWND dialog = m_dialog;
    if (!dialog || !::IsWindow(dialog))
        return;
    const bool elevated = integrity::higherThanOurs(dialog);
    if (elevated && !elevatedNav(dialog))
        return;
    if (isCompanion(::GetForegroundWindow()))
        ::SetForegroundWindow(dialog); // ours is in front, so it may hand that on
    m_worker.post([this, dialog, elevated, told = watchTold(&m_recheck, "hotkey"_L1, dialog)] {
        std::vector<std::wstring> folders;
        std::vector<filemanager::Kind> shownIn;
        for (const auto& folder : filemanager::openFolders()) {
            folders.push_back(elevated ? folder.path : jumptargets::destination(folder.path, false));
            shownIn.push_back(folder.shownIn);
        }
        *told = true;
        if (folders.empty()) {
            recordSkipped("hotkey"_L1, dialog, "no-folder"_L1);
            return;
        }
        std::erase_if(m_sentTo, [dialog](const auto& sent) {
            return sent.first != dialog && (!::IsWindow(sent.first) || !::IsWindowVisible(sent.first));
        });
        const auto last = std::ranges::find(m_sentTo, dialog, &decltype(m_sentTo)::value_type::first);
        const jumptargets::Sent sent = last != m_sentTo.end() ? last->second : jumptargets::Sent {};
        if (elevated) {
            // Where it is cannot be read across UIPI: taken as where it was sent.
            const std::wstring folder = jumptargets::next(folders, {}, sent);
            m_callbacks.navigateElevated(dialog, folder); // the helper drives it
            noteSent(dialog, folder, folders.front());
            if (m_rememberFolder && m_callbacks.rememberFolder)
                m_callbacks.rememberFolder(foreground::programOf(dialog), folder);
            return;
        }
        filedialog::waitForFront(dialog);
        // Pressed again where the last press (or its going by itself) left
        // it: the next window's or tab's folder (GitHub #553).
        const std::wstring folder = jumptargets::next(folders, filedialog::currentFolder(dialog), sent);
        const auto began = std::chrono::steady_clock::now();
        const bool went = goToFolder(dialog, folder);
        const auto from = shownIn[std::ranges::find(folders, folder) - folders.begin()]; // next() is one of them
        recordMove("hotkey"_L1, dialog, went, began, folder, managerId(from));
        if (went) {
            noteSent(dialog, folder, folders.front());
            if (m_rememberFolder && m_callbacks.rememberFolder)
                m_callbacks.rememberFolder(foreground::programOf(dialog), folder);
        } else {
            qWarning() << "Dialog shortcut: the file dialog did not go to the folder";
        }
    });
}

void DialogJump::go(HWND dialog, std::wstring path, filedialog::Destination destination)
{
    if (!dialog || integrity::higherThanOurs(dialog))
        return;
    m_worker.post([this, dialog, path = std::move(path), destination] {
        const bool inFront = filedialog::waitForFront(dialog); // from the bar, it was just handed the front
        const auto began = std::chrono::steady_clock::now();
        if (filedialog::kind(dialog) == filedialog::Kind::Tessoa) {
            // The bar cannot tell Open from Save here, and Tessoa always leaves
            // confirmation to the user.
            // - Folder: --open-window=<folder> (preserves any typed Save As name).
            // - FileLocation ("Go to folder, keep file name"): for a file, open
            //   its parent folder with --open-window so the Save As draft name
            //   stays untouched; for a folder (Ctrl+Enter), reveal it in its parent.
            // - FileName / OpenFile: --reveal-window=<file> selects it in place.
            std::wstring target;
            bool reveal = false;
            if (destination == filedialog::Destination::Folder) {
                target = jumptargets::destination(path, false);
            } else if (destination == filedialog::Destination::FileLocation) {
                const QFileInfo info(QString::fromStdWString(path));
                if (info.isDir()) {
                    target = path;
                    reveal = true;
                } else {
                    const QString parent = QDir::toNativeSeparators(info.isRoot() ? info.filePath() : info.path());
                    target = jumptargets::destination(parent.toStdWString(), false);
                }
            } else {
                target = path;
                reveal = true;
            }
            const bool went = inFront && !target.empty()
                && tessoa::navigate(dialog, target, reveal, tessoa::Target::Picker);
            recordMove(destination == filedialog::Destination::FileLocation ? "bar-file-location"_L1
                    : destination == filedialog::Destination::Folder        ? "bar-folder"_L1
                                                                            : "bar-file"_L1,
                dialog, went, began, reveal ? std::wstring() : target);
            if (!went && ::GetForegroundWindow() == dialog && m_callbacks.copyPickerPath) {
                qWarning() << "Tessoa's picker did not accept navigation from the search bar; copying the path instead";
                m_callbacks.copyPickerPath(dialog, path);
            }
            return;
        }
        if (destination == filedialog::Destination::FileLocation) {
            if (!inFront) {
                // No move was attempted. lastMoveTrace() still describes the previous request.
                recordSkipped("bar-file-location"_L1, dialog, "not-front"_L1);
                return;
            }
            const bool went = filedialog::revealFile(dialog, path);
            recordMove("bar-file-location"_L1, dialog, went, began);
            if (went && m_rememberFolder && m_callbacks.rememberFolder) {
                const QFileInfo info(QString::fromStdWString(path));
                const QString folder = QDir::toNativeSeparators(info.isDir() ? info.filePath() : info.path());
                m_callbacks.rememberFolder(foreground::programOf(dialog), folder.toStdWString());
            }
            return;
        }
        if (destination == filedialog::Destination::Folder) {
            const std::wstring dest = jumptargets::destination(path, false);
            const bool went = filedialog::goTo(dialog, dest);
            recordMove("bar-folder"_L1, dialog, went, began, dest);
            if (went && m_rememberFolder && m_callbacks.rememberFolder)
                m_callbacks.rememberFolder(foreground::programOf(dialog), dest);
            if (!went)
                qWarning() << "The file dialog did not go to a folder found in it";
            return;
        }
        const bool open = destination == filedialog::Destination::OpenFile;
        const bool went = filedialog::goToFile(dialog, path, open);
        if (went && m_rememberFolder && m_callbacks.rememberFolder) {
            const QFileInfo info(QString::fromStdWString(path));
            const QString folder = QDir::toNativeSeparators(info.isDir() ? info.filePath() : info.path());
            m_callbacks.rememberFolder(foreground::programOf(dialog), folder.toStdWString());
        }
        if (!open || !went) // on successful Open the dialog is gone
            recordMove("bar-file"_L1, dialog, went, began);
        if (!went)
            qWarning() << "The file dialog did not take a file found in it";
    });
}

} // namespace ws
