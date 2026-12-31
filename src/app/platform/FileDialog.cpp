#include "FileDialog.h"
#include "BlenderFileDialog.h"
#include "DialogRules.h"

#include "PathBoxDialog.h"
#include "PathText.h"
#include "PulsePickerDialog.h"
#include "SpacePreview.h"
#include "TessoaQuery.h"
#include "Win32Util.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDebug>
#include <QDir>
#include <QTimer>
#include <QScopeGuard>
#include <QString>

#include <ole2.h> // before uiautomation.h: WIN32_LEAN_AND_MEAN leaves it out of windows.h

#include <commctrl.h>
#include <knownfolders.h>
#include <shellapi.h>
#include <shlobj.h> // BFFM_SETSELECTIONW
#include <uiautomation.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <bitset>
#include <chrono>
#include <concepts>
#include <initializer_list>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;
using namespace std::chrono_literals;

namespace ws::filedialog {

namespace {

// Controls of the common file dialogs (dlgs.h).
constexpr int kFileNameEdit = 0x480; // edt1; a folder picker's "Folder:" box
constexpr int kFileNameCombo = 0x47C; // cmb13
constexpr int kFileTypeCombo = 0x470; // cmb1
constexpr int kBrowseTree = 0x3741; // SHBrowseForFolder's tree, in the old style (no BIF_NEWDIALOGSTYLE)

bool hasClass(HWND hwnd, const wchar_t* name)
{
    wchar_t buffer[64] {};
    return ::GetClassNameW(hwnd, buffer, static_cast<int>(std::size(buffer))) > 0 && ::wcscmp(buffer, name) == 0;
}

// Down a path of window classes, taking the first child of each; nullptr
// where one is missing.
HWND descend(HWND hwnd, std::initializer_list<const wchar_t*> classes)
{
    for (const wchar_t* name : classes) {
        if (!hwnd)
            break; // FindWindowEx would search the top-level windows
        hwnd = ::FindWindowExW(hwnd, nullptr, name, nullptr);
    }
    return hwnd;
}

// The address bar of a dialog of Windows Vista and later: crumbs, and a text
// box in their place while it is being edited.
HWND addressBar(HWND dialog)
{
    return descend(dialog, {L"WorkerW", L"ReBarWindow32", L"Address Band Root", L"msctls_progress32"});
}

HWND crumbBar(HWND dialog)
{
    return descend(addressBar(dialog), {L"Breadcrumb Parent", L"ToolbarWindow32"});
}

// The address bar's text box, shown or hidden; none until it is first made.
HWND addressBox(HWND dialog)
{
    return descend(addressBar(dialog), {L"ComboBoxEx32", L"ComboBox", L"Edit"});
}

struct CustomFileBoxes {
    HWND name = nullptr;
    HWND type = nullptr;
};

// The file name of the program a window belongs to ("acad.exe"); empty when
// it cannot be told. Asked of an elevated program too: the limited query right
// is granted across integrity levels.
std::wstring programOf(HWND window)
{
    DWORD pid = 0;
    if (!::GetWindowThreadProcessId(window, &pid))
        return {};
    const win32::UniqueHandle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    wchar_t image[1024] {};
    DWORD length = static_cast<DWORD>(std::size(image));
    if (!process.valid() || !::QueryFullProcessImageNameW(process.get(), 0, image, &length))
        return {};
    const std::wstring_view path(image, length);
    return std::wstring(path.substr(path.find_last_of(L'\\') + 1));
}

bool customCadProgram(HWND window)
{
    const std::wstring program = programOf(window);
    return win32::equalsIgnoreCase(program, L"acad.exe") || win32::equalsIgnoreCase(program, L"acadlt.exe");
}

// Autodesk's CNavDialog uses its own control IDs and view host. Match the
// roles: a file list, one editable combo below it, a file-type list below
// that, and OK/Cancel. An arbitrary Edit in a settings dialog is not enough.
// Upstream evidence and the runtime validation limit: docs/dialog-compatibility.md.
CustomFileBoxes customFileBoxes(HWND dialog)
{
    if (!hasClass(dialog, L"#32770") || !::GetDlgItem(dialog, IDOK) || !::GetDlgItem(dialog, IDCANCEL)
        || ::FindWindowExW(dialog, nullptr, L"DUIViewWndClassName", nullptr) || !customCadProgram(dialog))
        return {};
    std::vector<HWND> controls;
    ::EnumChildWindows(dialog, [](HWND child, LPARAM data) -> BOOL {
        reinterpret_cast<std::vector<HWND>*>(data)->push_back(child);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&controls));
    std::optional<LONG> listBottom;
    for (HWND control : controls) {
        RECT bounds {};
        if (hasClass(control, L"SysListView32") && ::IsWindowVisible(control) && ::GetWindowRect(control, &bounds))
            listBottom = listBottom ? std::max(*listBottom, bounds.bottom) : bounds.bottom;
    }
    if (!listBottom)
        return {};
    CustomFileBoxes boxes;
    RECT nameBounds {};
    for (HWND control : controls) {
        if (!hasClass(control, L"ComboBox") || !::IsWindowVisible(control) || !::IsWindowEnabled(control))
            continue;
        const HWND edit = ::FindWindowExW(control, nullptr, L"Edit", nullptr);
        RECT bounds {};
        if (!edit || (::GetWindowLongPtrW(edit, GWL_STYLE) & ES_READONLY)
            || !::GetWindowRect(edit, &bounds) || bounds.top < *listBottom)
            continue;
        if (boxes.name)
            return {}; // ambiguous: do not type into a search/filter field
        boxes.name = edit;
        nameBounds = bounds;
    }
    if (!boxes.name)
        return {};
    for (HWND control : controls) {
        RECT bounds {};
        if (hasClass(control, L"ComboBox") && ::IsWindowVisible(control) && ::IsWindowEnabled(control)
            && (::GetWindowLongPtrW(control, GWL_STYLE) & 3) == CBS_DROPDOWNLIST
            && ::GetWindowRect(control, &bounds) && bounds.top >= nameBounds.bottom) {
            if (boxes.type)
                return {};
            boxes.type = control;
        }
    }
    return boxes.type ? boxes : CustomFileBoxes {};
}

// The file name box: in an Open dialog (and the Windows XP style) a combo
// box with an edit field, or an edit field alone; in a Save dialog the first
// combo box with an edit field inside the dialog's view. A folder picker's
// is its "Folder:" box.
HWND fileNameBox(HWND dialog)
{
    if (const HWND combo = ::GetDlgItem(dialog, kFileNameCombo)) {
        const HWND list = hasClass(combo, L"ComboBoxEx32") ? ::FindWindowExW(combo, nullptr, L"ComboBox", nullptr) : combo;
        if (const HWND edit = list ? ::FindWindowExW(list, nullptr, L"Edit", nullptr) : nullptr)
            return edit;
    }
    if (const HWND view = descend(dialog, {L"DUIViewWndClassName", L"DirectUIHWND"})) {
        for (HWND sink = ::FindWindowExW(view, nullptr, L"FloatNotifySink", nullptr); sink;
            sink = ::FindWindowExW(view, sink, L"FloatNotifySink", nullptr)) {
            if (const HWND edit = descend(sink, {L"ComboBox", L"Edit"}))
                return edit;
        }
    }
    if (const HWND edit = ::GetDlgItem(dialog, kFileNameEdit))
        return edit;
    return customFileBoxes(dialog).name;
}

// A window that takes a folder in a box of its own (pathbox: Inno Setup's
// picker, Bandizip's, 7-Zip's and WinRAR's extraction windows). One known by
// the path its box held stays known while it lives: the user may be typing in
// the box, and the bar under the window is not to come and go with each key.
std::mutex g_folderBoxMutex;
std::vector<HWND> g_folderBoxes;

pathbox::Box folderBox(HWND dialog)
{
    bool known = false;
    {
        std::scoped_lock lock(g_folderBoxMutex);
        known = std::ranges::find(g_folderBoxes, dialog) != g_folderBoxes.end();
    }
    const pathbox::Box box = pathbox::find(dialog, known);
    if (box && !known) {
        std::scoped_lock lock(g_folderBoxMutex);
        std::erase_if(g_folderBoxes, [dialog](HWND seen) { return seen == dialog || !::IsWindow(seen); });
        g_folderBoxes.push_back(dialog);
    }
    return box;
}

thread_local MoveTrace t_moveTrace;

bool sendWith(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, DWORD_PTR* outResult = nullptr, DWORD* outError = nullptr)
{
    DWORD_PTR result = 0;
    ::SetLastError(0);
    const bool ok = ::SendMessageTimeoutW(hwnd, msg, wParam, lParam, SMTO_ABORTIFHUNG, 2000, &result) != 0;
    if (!ok && outError)
        *outError = ::GetLastError();
    if (outResult)
        *outResult = result;
    return ok;
}

bool send(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    return sendWith(hwnd, msg, wParam, lParam);
}

bool isHungWindow(HWND hwnd)
{
    const DWORD thread = hwnd ? ::GetWindowThreadProcessId(hwnd, nullptr) : 0;
    return thread && thread != ::GetCurrentThreadId() && ::IsHungAppWindow(hwnd);
}

bool isHungOrTimedOut(HWND dialog, DWORD error)
{
    return error == ERROR_TIMEOUT || isHungWindow(dialog);
}

bool isAscii(std::wstring_view text)
{
    return std::ranges::all_of(text, [](wchar_t ch) { return ch < 0x80; });
}

void captureBoxProps(HWND box, MoveTrace::Step& step, bool queryLimit = false)
{
    if (!box)
        return;
    step.boxVisible = ::IsWindowVisible(box) != FALSE;
    step.boxUnicode = ::IsWindowUnicode(box) != FALSE;
    step.boxReadOnly = (::GetWindowLongPtrW(box, GWL_STYLE) & ES_READONLY) != 0;
    step.boxDisabled = !::IsWindowEnabled(box);
    if (queryLimit) {
        DWORD_PTR limit = 0;
        if (::SendMessageTimeoutW(box, EM_GETLIMITTEXT, 0, 0, SMTO_ABORTIFHUNG, 250, &limit))
            step.boxLimit = static_cast<int>(std::min<DWORD_PTR>(limit, static_cast<DWORD_PTR>(INT_MAX)));
    }
}

// Privacy-safe classification of how a readback string differs from what was
// sent to an Edit control: never records any characters.
const char* describeMismatch(std::wstring_view want, std::wstring_view got, std::optional<std::wstring_view> before = std::nullopt)
{
    if (got.empty())
        return "empty";
    if (before && got == *before)
        return "unchanged";
    if (got.size() < want.size() && want.starts_with(got))
        return "truncated";
    if (got.size() > want.size() && got.starts_with(want))
        return "appended";
    if (got.size() < want.size())
        return "shorter";
    if (got.size() > want.size())
        return "longer";
    return "other";
}

// A dialog's accept button that opens rather than saves: "打开(&O)", "開啟",
// "&Open".
bool saysOpen(std::wstring label)
{
    std::erase(label, L'&');
    const auto has = [&label](std::wstring_view word) { return label.find(word) != std::wstring::npos; };
    return has(L"打开") || has(L"打開") || has(L"開啟") || ::_wcsnicmp(label.c_str(), L"Open", 4) == 0;
}

// What a control of another program holds: GetWindowText does not ask
// another program's controls (WM_GETTEXT). Each message waits `timeout` ms at most.
std::optional<std::wstring> readControlText(HWND hwnd, UINT timeout = 2000, DWORD* outError = nullptr)
{
    DWORD_PTR length = 0;
    ::SetLastError(0);
    if (!::SendMessageTimeoutW(hwnd, WM_GETTEXTLENGTH, 0, 0, SMTO_ABORTIFHUNG, timeout, &length)) {
        if (outError)
            *outError = ::GetLastError();
        return {};
    }
    std::wstring text(length + 1, L'\0');
    DWORD_PTR copied = 0;
    ::SetLastError(0);
    if (!::SendMessageTimeoutW(hwnd, WM_GETTEXT, text.size(), reinterpret_cast<LPARAM>(text.data()), SMTO_ABORTIFHUNG,
            timeout, &copied)) {
        if (outError)
            *outError = ::GetLastError();
        return {};
    }
    text.resize(std::min<std::size_t>(copied, length));
    return text;
}

std::wstring controlText(HWND hwnd, UINT timeout = 2000)
{
    return readControlText(hwnd, timeout).value_or(std::wstring());
}

// A window's own caption: the crumbs keep "Address: <folder>" in theirs.
std::wstring caption(HWND hwnd)
{
    std::wstring text(static_cast<std::size_t>(::GetWindowTextLengthW(hwnd)) + 1, L'\0');
    text.resize(static_cast<std::size_t>(::GetWindowTextW(hwnd, text.data(), static_cast<int>(text.size()))));
    return text;
}

bool setText(HWND hwnd, const std::wstring& text, DWORD_PTR* outResult = nullptr, DWORD* outError = nullptr)
{
    return sendWith(hwnd, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str()), outResult, outError);
}

bool setFileBoxText(HWND dialog, HWND box, const std::wstring& text, MoveTrace::Step* trace = nullptr,
    const char* setFailStage = "set-fail", const char* readFailStage = "verify-fail",
    const char* mismatchStage = "verify-mismatch", std::optional<std::wstring_view> before = std::nullopt)
{
    DWORD_PTR lresult = 0;
    DWORD err = 0;
    if (trace) {
        trace->wantLen = static_cast<int>(text.size());
        trace->wantAscii = isAscii(text);
        captureBoxProps(box, *trace);
    }
    if (!setText(box, text, &lresult, &err)) {
        if (trace) {
            trace->stage = setFailStage;
            trace->win32Error = err;
            captureBoxProps(box, *trace, true);
        }
        return false;
    }
    if (trace)
        trace->setResult = static_cast<long long>(lresult);
    const std::optional<std::wstring> read = readControlText(box, 2000, &err);
    if (!read) {
        if (trace) {
            trace->stage = readFailStage;
            trace->win32Error = err;
            captureBoxProps(box, *trace, true);
        }
        return false;
    }
    if (*read != text) {
        if (trace) {
            trace->stage = mismatchStage;
            trace->gotLen = static_cast<int>(read->size());
            trace->diff = describeMismatch(text, *read, before);
            captureBoxProps(box, *trace, true);
        }
        return false;
    }
    // WM_SETTEXT is not a user edit. A custom combo owner can keep its own
    // file-name model, updated only on CBN_EDITCHANGE (MFC's OnEditChange).
    if (customFileBoxes(dialog).name == box) {
        const HWND combo = ::GetParent(box);
        if (!sendWith(::GetParent(combo), WM_COMMAND, MAKEWPARAM(::GetDlgCtrlID(combo), CBN_EDITCHANGE),
                reinterpret_cast<LPARAM>(combo), nullptr, &err)) {
            if (trace) {
                trace->stage = "notify-fail";
                trace->win32Error = err;
            }
            return false;
        }
    }
    return true;
}

bool isFolder(const std::wstring& path)
{
    const DWORD attributes = ::GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring knownFolderPath(REFKNOWNFOLDERID id)
{
    PWSTR path = nullptr;
    if (FAILED(::SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &path)) || !path)
        return {};
    std::wstring result = path;
    ::CoTaskMemFree(path);
    return result;
}

std::wstring knownFolderDisplayName(REFKNOWNFOLDERID id)
{
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (FAILED(::SHGetKnownFolderIDList(id, KF_FLAG_DEFAULT, nullptr, &pidl)) || !pidl)
        return {};
    PWSTR name = nullptr;
    std::wstring result;
    if (SUCCEEDED(::SHGetNameFromIDList(pidl, SIGDN_NORMALDISPLAY, &name)) && name) {
        result = name;
        ::CoTaskMemFree(name);
    }
    ::ILFree(pidl);
    return result;
}

// Resolves localized known-folder breadcrumbs ("地址: 桌面", "Address: Desktop")
// that carry no drive letter or UNC path.
std::wstring knownFolderFromAddress(const QString& addressCaption)
{
    const QString label = pathtext::addressLabel(addressCaption);
    if (label.isEmpty() || label.contains(u'\\') || label.contains(u'/'))
        return {};
    const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const auto uninit = qScopeGuard([com] {
        if (SUCCEEDED(com))
            ::CoUninitialize();
    });
    static constexpr std::array kKnown {
        &FOLDERID_Desktop, &FOLDERID_Documents, &FOLDERID_Downloads, &FOLDERID_Pictures,
        &FOLDERID_Music, &FOLDERID_Videos, &FOLDERID_Profile, &FOLDERID_Objects3D,
    };
    for (const KNOWNFOLDERID* id : kKnown) {
        const std::wstring display = knownFolderDisplayName(*id);
        if (display.empty() || label.compare(QString::fromStdWString(display), Qt::CaseInsensitive) != 0)
            continue;
        const std::wstring path = knownFolderPath(*id);
        if (!path.empty() && isFolder(path))
            return QDir::toNativeSeparators(QString::fromStdWString(path)).toStdWString();
    }
    return {};
}

bool waitFor(std::predicate auto done, std::chrono::milliseconds limit, std::chrono::milliseconds interval = 5ms)
{
    const auto end = std::chrono::steady_clock::now() + limit;
    while (!done()) {
        if (std::chrono::steady_clock::now() >= end)
            return false;
        std::this_thread::sleep_for(interval);
    }
    return true;
}

HWND focusedControl(HWND dialog)
{
    GUITHREADINFO info {sizeof(GUITHREADINFO)};
    const DWORD thread = ::GetWindowThreadProcessId(dialog, nullptr);
    return thread && ::GetGUIThreadInfo(thread, &info) ? info.hwndFocus : nullptr;
}

enum class MoveResult { Went, Rejected, Unresponsive };

// Types the folder into the address bar, as in Explorer. Unlike the file
// name box, the address bar never accepts the dialog: in a folder picker,
// OK with a folder in the box would choose it and close the dialog. It goes
// in with a trailing backslash, which the address bar resolves only as a
// folder (a folder named "a.txt" is never taken for a file to open), and is
// checked again right before, as by the service's helper (DialogNav.cpp).
// Distinguishes a responsive rejection (safe to fall back to goByName) from an
// unresponsive/hung dialog (never fall back to goByName, which would stall for
// another 2 s and queue OK clicks into the frozen dialog).
MoveResult goByAddress(HWND dialog, const std::wstring& folder)
{
    MoveTrace::Step& step = t_moveTrace.address;
    step = {};
    if (isHungWindow(dialog)) {
        step.stage = "hung";
        return MoveResult::Unresponsive;
    }
    const HWND bar = addressBar(dialog);
    const HWND crumbs = crumbBar(dialog);
    if (!bar || !crumbs) {
        step.stage = "no-bar";
        return MoveResult::Rejected;
    }
    const HWND focus = focusedControl(dialog);
    const std::wstring shown = caption(crumbs); // "Address: <folder>"
    // The text box: shown while the user edits the address, else hidden
    // since an earlier edit (it takes a path and Enter just as well), else
    // not made yet. Only then a click past the last crumb, to make it: such
    // clicks have gone unanswered, for a reason not found (docs/pitfalls.md).
    // In a program that is not DPI aware the click makes the box but never
    // shows it, and the hidden box is taken all the same (docs/pitfalls.md).
    HWND box = addressBox(dialog);
    step.hadBox = box != nullptr;
    if (!box) {
        // In the dialog's own coordinates: a program that is not DPI aware has scaled ones.
        RECT client {};
        const DPI_AWARENESS_CONTEXT ours = ::SetThreadDpiAwarenessContext(::GetWindowDpiAwarenessContext(crumbs));
        ::GetClientRect(crumbs, &client);
        ::SetThreadDpiAwarenessContext(ours);
        const LPARAM at = MAKELPARAM(std::max<LONG>(client.right - 4, 0), client.bottom / 2);
        for (int attempt = 0; attempt < 3 && !box; ++attempt) {
            if (isHungWindow(dialog)) {
                step.stage = "hung-click";
                return MoveResult::Unresponsive;
            }
            ::PostMessageW(crumbs, WM_LBUTTONDOWN, MK_LBUTTON, at);
            ::PostMessageW(crumbs, WM_LBUTTONUP, 0, at);
            waitFor([&] { return (box = addressBox(dialog)) && ::IsWindowVisible(box); }, 300ms);
        }
        if (!box) {
            DWORD_PTR probe = 0;
            ::SetLastError(0);
            const bool alive = !isHungWindow(dialog)
                && ::SendMessageTimeoutW(crumbs, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 200, &probe) != 0;
            if (!alive) {
                step.stage = "no-box-unresponsive";
                step.win32Error = ::GetLastError();
                return MoveResult::Unresponsive;
            }
            step.stage = "no-box";
            return MoveResult::Rejected;
        }
    }
    captureBoxProps(box, step);
    // Enter only once the box holds the folder (still one) just typed: never
    // on what it held before.
    const std::wstring typed = folder.ends_with(L'\\') ? folder : folder + L'\\';
    step.wantLen = static_cast<int>(typed.size());
    step.wantAscii = isAscii(typed);
    if (!isFolder(folder)) {
        step.stage = "not-folder";
        step.win32Error = ::GetLastError();
        return MoveResult::Rejected;
    }
    DWORD_PTR lresult = 0;
    DWORD err = 0;
    if (!setText(box, typed, &lresult, &err)) {
        step.stage = "set-send-fail";
        step.win32Error = err;
        captureBoxProps(box, step, true);
        return isHungOrTimedOut(dialog, err) ? MoveResult::Unresponsive : MoveResult::Rejected;
    }
    step.setResult = static_cast<long long>(lresult);
    const std::optional<std::wstring> read = readControlText(box, 2000, &err);
    if (!read) {
        step.stage = "read-fail";
        step.win32Error = err;
        captureBoxProps(box, step, true);
        return isHungOrTimedOut(dialog, err) ? MoveResult::Unresponsive : MoveResult::Rejected;
    }
    if (*read != typed) {
        step.stage = "text-mismatch";
        step.gotLen = static_cast<int>(read->size());
        step.diff = describeMismatch(typed, *read);
        captureBoxProps(box, step, true);
        return MoveResult::Rejected;
    }
    if (!sendWith(box, WM_KEYDOWN, VK_RETURN, 0x001C0001, nullptr, &err)
        || !sendWith(box, WM_KEYUP, VK_RETURN, 0xC01C0001, nullptr, &err)) {
        step.stage = "enter-fail";
        step.win32Error = err;
        captureBoxProps(box, step, true);
        return isHungOrTimedOut(dialog, err) ? MoveResult::Unresponsive : MoveResult::Rejected;
    }
    // Gone there (or it was there already): the crumbs show it, and the text
    // box has closed, which leaves the keyboard focus on the crumbs. Back to
    // where it was (usually the file name); not if the user has gone on
    // meanwhile. To the bar: the dialog would take the front back. Into the
    // dialog itself (a click on a file while a slow folder was still being
    // listed: the wait above runs its full 1.5 s then): the focus is where
    // the click put it, and taking it away under the pointer costs the click
    // that was to open the file. Only a focus left in the address bar, or
    // nowhere, is ours to give back.
    if (!waitFor([&] { return !::IsWindowVisible(box) && caption(crumbs) != shown; }, 1500ms))
        qWarning() << "The file dialog had not shown the folder typed into its address bar after 1.5 s";
    const HWND now = focusedControl(dialog);
    if (focus && ::GetForegroundWindow() == dialog && now != focus && (!now || now == bar || ::IsChild(bar, now))
        && !::IsChild(bar, focus) && ::IsChild(dialog, focus) && ::IsWindowVisible(focus))
        send(dialog, WM_NEXTDLGCTL, reinterpret_cast<WPARAM>(focus), TRUE);
    step.stage = "went";
    return MoveResult::Went;
}

// The folder into the file name box, and OK opens it; then the name typed
// before comes back. With the trailing backslash a Save dialog cannot take it
// for a file name: a folder that is gone only gets an error message. The
// only way in the Windows XP style, which has no address bar; never in a
// folder picker, which would choose the folder and close.
MoveResult goByName(HWND dialog, const std::wstring& folder)
{
    using enum MoveResult;
    MoveTrace::Step& step = t_moveTrace.name;
    step = {};
    const HWND box = fileNameBox(dialog);
    const HWND ok = ::GetDlgItem(dialog, IDOK);
    const HWND crumbs = crumbBar(dialog);
    if (!box || !ok) {
        step.stage = !box ? "no-box" : "no-ok";
        return Rejected;
    }
    captureBoxProps(box, step);
    DWORD err = 0;
    const auto typed = readControlText(box, 2000, &err);
    if (!typed) {
        step.stage = "read-before-fail";
        step.win32Error = err;
        captureBoxProps(box, step, true);
        return isHungOrTimedOut(dialog, err) ? Unresponsive : Rejected;
    }
    step.beforeLen = static_cast<int>(typed->size());
    const std::wstring shown = crumbs ? caption(crumbs) : std::wstring();
    const std::wstring target = folder.ends_with(L'\\') ? folder : folder + L'\\';
    const int targetLen = static_cast<int>(target.size());
    const bool targetAscii = isAscii(target);
    step.wantLen = targetLen;
    step.wantAscii = targetAscii;
    if (!isFolder(folder)) {
        step.stage = "not-folder";
        step.win32Error = ::GetLastError();
        return Rejected;
    }
    if (!setFileBoxText(dialog, box, target, &step, "set-target-fail", "verify-target-fail", "verify-target-mismatch",
            std::wstring_view(*typed))) {
        if (isHungOrTimedOut(dialog, step.win32Error))
            return Unresponsive;
        if (::IsChild(dialog, box) && readControlText(box) == target)
            setFileBoxText(dialog, box, *typed);
        return Rejected;
    }
    if (!sendWith(dialog, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), reinterpret_cast<LPARAM>(ok), nullptr, &err)) {
        step.stage = "ok-fail";
        step.win32Error = err;
        if (isHungOrTimedOut(dialog, step.win32Error))
            return Unresponsive;
        if (::IsChild(dialog, box) && readControlText(box) == target)
            setFileBoxText(dialog, box, *typed);
        return Rejected;
    }
    // Both styles go there after OK returns and then clear the box: Windows
    // Vista's and later shows the folder in its crumbs, the Windows XP style
    // only empties the box (some 40 ms on). A name put back before the box is
    // cleared would be wiped right after (GitHub #932).
    if (crumbs) {
        if (waitFor([&] { return caption(crumbs) != shown; }, 1500ms) && controlText(box, 250) == target)
            waitFor([&] { return controlText(box, 250) != target; }, 250ms);
    } else {
        waitFor([&] { return controlText(box, 250) != target; }, 1500ms);
    }
    const auto now = readControlText(box, 2000, &err);
    if (!now) {
        step.stage = "read-after-fail";
        step.win32Error = err;
        captureBoxProps(box, step, true);
        return isHungOrTimedOut(dialog, err) ? Unresponsive : Rejected;
    }
    // A new nonempty edit made during the move is the user's to keep.
    if (!now->empty() && *now != target) {
        step.stage = "went";
        return Went;
    }
    if (!setFileBoxText(dialog, box, *typed, &step, "restore-set-fail", "restore-verify-fail", "restore-verify-mismatch",
            std::wstring_view(*now)))
        return isHungOrTimedOut(dialog, step.win32Error) ? Unresponsive : Rejected;
    step.wantLen = targetLen;
    step.wantAscii = targetAscii;
    step.stage = "went";
    return Went;
}

// An exact visible name is still ambiguous when a file-type filter hides one
// of two siblings with hidden extensions. Check the on-disk candidates before
// asking the view for that label. Leave filtering and extension settings alone.
std::wstring uniqueFileLabel(const std::wstring& path, size_t slash)
{
    SHFILEINFOW info {};
    if (!::SHGetFileInfoW(path.c_str(), 0, &info, sizeof(info), SHGFI_DISPLAYNAME))
        return {};
    const std::wstring label = info.szDisplayName;
    const std::wstring leaf = path.substr(slash + 1);
    const auto dot = leaf.rfind(L'.');
    if (label.empty() || (!win32::equalsIgnoreCase(leaf, label) && !win32::equalsIgnoreCase(leaf.substr(0, dot), label)))
        return {};
    const std::wstring prefix = path.substr(0, slash + 1);
    WIN32_FIND_DATAW data {};
    const HANDLE search = ::FindFirstFileW((prefix + label + L".*").c_str(), &data);
    if (search == INVALID_HANDLE_VALUE)
        return {};
    const auto close = qScopeGuard([&] { ::FindClose(search); });
    bool found = false;
    do {
        if (win32::equalsIgnoreCase(data.cFileName, leaf))
            found = true;
        else if (!::SHGetFileInfoW((prefix + data.cFileName).c_str(), 0, &info, sizeof(info), SHGFI_DISPLAYNAME)
            || win32::equalsIgnoreCase(info.szDisplayName, label))
            return {};
    } while (::FindNextFileW(search, &data));
    return found && ::GetLastError() == ERROR_NO_MORE_FILES ? label : std::wstring();
}

// The keys and mouse buttons down now.
std::bitset<256> downKeys()
{
    std::bitset<256> down;
    for (int vk = 1; vk < 255; ++vk)
        down[static_cast<std::size_t>(vk)] = (::GetAsyncKeyState(vk) & 0x8000) != 0;
    return down;
}

// Whether the user has done something since this was made: a key or a button
// pressed, the wheel turned. Not the keys and buttons then held being let go
// (Ctrl of Ctrl+Enter or of Ctrl+click, GitHub #730), and not the pointer
// moved. Asked again and again, or once.
class NextPress {
public:
    bool happened()
    {
        const std::bitset<256> before = std::exchange(m_down, downKeys());
        const DWORD earlier = std::exchange(m_input, lastInput());
        const bool input = m_input != earlier;
        const POINT at = std::exchange(m_at, cursor());
        if ((m_down & ~before).any())
            return true;
        if ((m_held &= m_down).any())
            return false; // the gesture is not over yet: its keys repeat
        // No key changed and the pointer where it was: the wheel, or a tap
        // between two looks.
        return input && (before & ~m_down).none() && at.x == m_at.x && at.y == m_at.y;
    }

private:
    static DWORD lastInput()
    {
        LASTINPUTINFO input {sizeof(input)};
        ::GetLastInputInfo(&input);
        return input.dwTime;
    }
    static POINT cursor()
    {
        POINT at {};
        ::GetCursorPos(&at);
        return at;
    }

    DWORD m_input = lastInput();
    POINT m_at = cursor();
    std::bitset<256> m_down = downKeys();
    std::bitset<256> m_held = m_down;
};

// Selecting the Shell row can make Save return that path even after WM_SETTEXT
// restores the displayed draft. Mark its screen bounds without taking selection
// or focus. The short-lived frame (until `lifetimeMs`, or the next press)
// belongs to our GUI thread and passes input through.
void showFileHighlight(HWND dialog, HWND view, RECT row, RECT viewport, NextPress since, int lifetimeMs)
{
    QMetaObject::invokeMethod(qApp, [=]() mutable {
        RECT now {};
        if (::GetForegroundWindow() != dialog || !::IsChild(dialog, view) || since.happened()
            || !::GetWindowRect(view, &now) || !::EqualRect(&now, &viewport))
            return;
        static const ATOM frameClass = [] {
            WNDCLASSW wc {};
            wc.lpfnWndProc = ::DefWindowProcW;
            wc.hInstance = ::GetModuleHandleW(nullptr);
            wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_HIGHLIGHT + 1);
            wc.lpszClassName = L"WinShun.DialogFileHighlight";
            return ::RegisterClassW(&wc);
        }();
        if (!frameClass)
            return;
        const int w = row.right - row.left, h = row.bottom - row.top;
        const int rim = std::max(2, ::MulDiv(2, ::GetDpiForWindow(dialog), 96));
        if (w <= 2 * rim || h <= 2 * rim)
            return;
        const HWND frame = ::CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT,
            MAKEINTATOM(frameClass), L"", WS_POPUP, row.left, row.top, w, h, nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        if (!frame)
            return;
        const HRGN outer = ::CreateRectRgn(0, 0, w, h);
        const HRGN inner = ::CreateRectRgn(rim, rim, w - rim, h - rim);
        const bool shaped = outer && inner && ::CombineRgn(outer, outer, inner, RGN_DIFF) != ERROR && ::SetWindowRgn(frame, outer, FALSE);
        ::DeleteObject(inner);
        if (!shaped) {
            ::DeleteObject(outer);
            ::DestroyWindow(frame);
            return;
        }
        ::SetLayeredWindowAttributes(frame, 0, 235, LWA_ALPHA);
        ::SetWindowPos(frame, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        auto* timer = new QTimer(qApp);
        QObject::connect(timer, &QObject::destroyed, [frame] { ::DestroyWindow(frame); });
        QObject::connect(timer, &QTimer::timeout, timer, [=, end = QDeadlineTimer(lifetimeMs)]() mutable {
            RECT now {};
            if (end.hasExpired() || ::GetForegroundWindow() != dialog || since.happened()
                || !::GetWindowRect(view, &now) || !::EqualRect(&now, &viewport))
                timer->deleteLater();
        });
        timer->start(50);
    }, Qt::QueuedConnection);
}

// The Shell file list only. The dialog also has a navigation tree and other
// lists with rows that can have the same display name.
HWND shellView(HWND dialog)
{
    HWND view = nullptr;
    ::EnumChildWindows(dialog, [](HWND child, LPARAM data) -> BOOL {
        if (!hasClass(child, L"SHELLDLL_DefView") || !::IsWindowVisible(child))
            return TRUE;
        *reinterpret_cast<HWND*>(data) = child;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&view));
    return view;
}

ComPtr<IUIAutomation> automationClient()
{
    ComPtr<IUIAutomation> uia;
    if (FAILED(::CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia)))
        && FAILED(::CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))))
        return {};
    ComPtr<IUIAutomation2> timed;
    if (SUCCEEDED(uia.As(&timed))) {
        timed->put_ConnectionTimeout(1000);
        timed->put_TransactionTimeout(1000);
    }
    return uia;
}

ComPtr<IUIAutomationElement> findShellItem(IUIAutomation* uia, HWND view, const std::wstring& label)
{
    ComPtr<IUIAutomationElement> root;
    if (FAILED(uia->ElementFromHandle(view, &root)) || !root)
        return {};
    VARIANT available {};
    available.vt = VT_BOOL;
    available.boolVal = VARIANT_TRUE;
    ComPtr<IUIAutomationCondition> containers;
    ComPtr<IUIAutomationElement> list;
    ComPtr<IUIAutomationItemContainerPattern> items;
    if (FAILED(uia->CreatePropertyCondition(UIA_IsItemContainerPatternAvailablePropertyId, available, &containers))
        || FAILED(root->FindFirst(TreeScope_Subtree, containers.Get(), &list)) || !list
        || FAILED(list->GetCurrentPatternAs(UIA_ItemContainerPatternId, IID_PPV_ARGS(&items))) || !items)
        return {};

    VARIANT name {};
    name.vt = VT_BSTR;
    name.bstrVal = ::SysAllocString(label.c_str());
    const auto clear = qScopeGuard([&] { ::VariantClear(&name); });
    ComPtr<IUIAutomationElement> item, duplicate;
    if (!name.bstrVal || FAILED(items->FindItemByProperty(nullptr, UIA_NamePropertyId, name, &item)) || !item
        || FAILED(items->FindItemByProperty(item.Get(), UIA_NamePropertyId, name, &duplicate)) || duplicate)
        return {};
    ComPtr<IUIAutomationVirtualizedItemPattern> virtualItem;
    if (SUCCEEDED(item->GetCurrentPatternAs(UIA_VirtualizedItemPatternId, IID_PPV_ARGS(&virtualItem))) && virtualItem)
        virtualItem->Realize();
    return item;
}

// SHBrowseForFolder's dialog ("浏览文件夹", from VBA macros and
// Shell.Application.BrowseForFolder): a tree of folders and OK, no address
// bar. The tree sits in a control of its own (BIF_NEWDIALOGSTYLE) or right
// in the dialog.
HWND browseTree(HWND dialog)
{
    if (const HWND tree = descend(dialog, {L"SHBrowseForFolder ShellNameSpace Control", L"SysTreeView32"}))
        return tree;
    const HWND tree = ::GetDlgItem(dialog, kBrowseTree);
    return tree && hasClass(tree, L"SysTreeView32") ? tree : nullptr;
}

// The tree opened at the folder and the folder selected, as the program
// itself would from its callback: OK then picks it. Both messages take the
// path as a pointer into the dialog's own memory, so it is written there
// first (the dialog's program has our rights or less: DialogJump leaves an
// elevated one alone).
bool goByTree(HWND dialog, const std::wstring& folder)
{
    DWORD process = 0;
    if (!::GetWindowThreadProcessId(dialog, &process))
        return false;
    const HANDLE handle = ::OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_WRITE, FALSE, process);
    if (!handle)
        return false;
    const SIZE_T bytes = (folder.size() + 1) * sizeof(wchar_t);
    void* remote = ::VirtualAllocEx(handle, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    bool answered = true;
    bool went = false;
    if (remote && ::WriteProcessMemory(handle, remote, folder.c_str(), bytes, nullptr)) {
        const LPARAM path = reinterpret_cast<LPARAM>(remote);
        // Expanded first, so that the selection, made last, is where the
        // tree scrolls to.
        answered = send(dialog, BFFM_SETEXPANDED, TRUE, path) && send(dialog, BFFM_SETSELECTIONW, TRUE, path);
        went = answered;
    }
    // Unanswered (hung): it may still read the path later; a few bytes are
    // left there rather than freed under it.
    if (remote && answered)
        ::VirtualFreeEx(handle, remote, 0, MEM_RELEASE);
    ::CloseHandle(handle);
    return went;
}

// WPS Office's own file dialog. Its address bar shows crumbs, and a text box
// in their place once the space after them is clicked (KcfdLocSpaceButton);
// Enter there goes, as in Explorer. A folder it cannot go to gets a message
// box of its own ("输入位置有误").
namespace kingsoft {

// The programs of WPS Office that show it.
constexpr const wchar_t* kPrograms[] {L"wps.exe", L"et.exe", L"wpp.exe", L"wpspdf.exe", L"wpsoffice.exe"};

// What probe() found for each window it asked (None: not one).
std::mutex g_mutex;
std::vector<std::pair<HWND, Kind>> g_known;

std::optional<Kind> known(HWND hwnd)
{
    std::scoped_lock lock(g_mutex);
    const auto it = std::ranges::find(g_known, hwnd, &std::pair<HWND, Kind>::first);
    return it != g_known.end() ? std::optional(it->second) : std::nullopt;
}

bool isOne(HWND dialog)
{
    const std::optional<Kind> k = known(dialog);
    return k && *k != Kind::None;
}

void remember(HWND hwnd, Kind k)
{
    std::scoped_lock lock(g_mutex);
    std::erase_if(g_known, [hwnd](const auto& seen) { return seen.first == hwnd || !::IsWindow(seen.first); });
    g_known.emplace_back(hwnd, k);
}

// The dialog through UI Automation, made for each use: given up on soon
// should the program hang.
class Dialog {
public:
    explicit Dialog(HWND hwnd)
    {
        m_uia = automationClient();
        if (!m_uia || FAILED(m_uia->ElementFromHandle(hwnd, &m_root)) || !m_root)
            return;
        m_root->get_CurrentProcessId(&m_process);
    }

    explicit operator bool() const { return m_root != nullptr; }
    IUIAutomationElement* root() const { return m_root.Get(); }

    // The first under `in` (the dialog) of that class, as Qt names its widgets.
    ComPtr<IUIAutomationElement> find(const wchar_t* className, IUIAutomationElement* in = nullptr,
        TreeScope scope = TreeScope_Descendants) const
    {
        ComPtr<IUIAutomationElement> found;
        ComPtr<IUIAutomationCondition> condition;
        if (byClass(className, condition))
            (in ? in : m_root.Get())->FindFirst(scope, condition.Get(), &found);
        return found;
    }

    // What has the keyboard focus, if in the dialog's program.
    ComPtr<IUIAutomationElement> focused() const
    {
        ComPtr<IUIAutomationElement> element;
        int process = 0;
        if (FAILED(m_uia->GetFocusedElement(&element)) || !element || FAILED(element->get_CurrentProcessId(&process))
            || process != m_process)
            return nullptr;
        return element;
    }

    bool focusIn(const wchar_t* className) const
    {
        const ComPtr<IUIAutomationElement> element = focused();
        return element && classOf(element.Get()) == className;
    }

    // Open (or Save, Select…): the first push button of the row at the bottom, before Cancel.
    ComPtr<IUIAutomationElement> acceptButton() const
    {
        const ComPtr<IUIAutomationElement> row = find(L"kd::KDDialogButtonBox");
        return row ? find(L"kd::KDButton", row.Get(), TreeScope_Children) : nullptr;
    }

    // In the box for the file name: an edit field in a combo box.
    ComPtr<IUIAutomationElement> nameBox() const
    {
        const ComPtr<IUIAutomationElement> filter = find(L"KcfdFilterWidget");
        return filter ? find(L"kd::KDTextField", filter.Get()) : nullptr;
    }

    static std::wstring classOf(IUIAutomationElement* element) { return text(element, &IUIAutomationElement::get_CurrentClassName); }
    static std::wstring nameOf(IUIAutomationElement* element) { return text(element, &IUIAutomationElement::get_CurrentName); }

    static bool setValue(IUIAutomationElement* element, const std::wstring& value)
    {
        ComPtr<IUIAutomationValuePattern> pattern;
        if (FAILED(element->GetCurrentPatternAs(UIA_ValuePatternId, IID_PPV_ARGS(&pattern))) || !pattern)
            return false;
        BSTR text = ::SysAllocStringLen(value.data(), static_cast<UINT>(value.size()));
        const bool ok = SUCCEEDED(pattern->SetValue(text));
        ::SysFreeString(text);
        return ok;
    }

    static bool invoke(IUIAutomationElement* element)
    {
        ComPtr<IUIAutomationInvokePattern> pattern;
        return SUCCEEDED(element->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(&pattern))) && pattern
            && SUCCEEDED(pattern->Invoke());
    }

private:
    bool byClass(const wchar_t* className, ComPtr<IUIAutomationCondition>& condition) const
    {
        VARIANT value;
        ::VariantInit(&value);
        value.vt = VT_BSTR;
        value.bstrVal = ::SysAllocString(className);
        const bool ok = SUCCEEDED(m_uia->CreatePropertyCondition(UIA_ClassNamePropertyId, value, &condition));
        ::VariantClear(&value);
        return ok;
    }

    static std::wstring text(IUIAutomationElement* element, HRESULT (STDMETHODCALLTYPE IUIAutomationElement::*get)(BSTR*))
    {
        BSTR value = nullptr;
        if (!element || FAILED((element->*get)(&value)) || !value)
            return {};
        std::wstring result(value, ::SysStringLen(value));
        ::SysFreeString(value);
        return result;
    }

    ComPtr<IUIAutomation> m_uia;
    ComPtr<IUIAutomationElement> m_root;
    int m_process = 0;
};

std::optional<Kind> probe(HWND hwnd)
{
    const Dialog dialog(hwnd);
    if (!dialog)
        return std::nullopt;
    // Until Qt has its accessibility up (the first question turns it on), the
    // window answers for itself: "Qt5QWindowIcon". Wait longer on cold start
    // and return nullopt if Qt has not reported a widget class yet, so a slow
    // first open is not permanently cached as non-dialog.
    std::wstring name;
    waitFor([&] {
        name = Dialog::classOf(dialog.root());
        return !name.empty() && !name.starts_with(L"Qt");
    }, 1000ms);
    if (name.empty() || name.starts_with(L"Qt"))
        return std::nullopt;
    if (name != L"KcfdFileDialog")
        return Kind::None;
    // Its buttons may come a moment after it is in front.
    ComPtr<IUIAutomationElement> accept;
    waitFor([&] { return (accept = dialog.acceptButton()) != nullptr; }, 500ms);
    const std::wstring label = accept ? Dialog::nameOf(accept.Get()) : std::wstring(); // "保存(S)", "打开(O)"
    return saysOpen(label) ? Kind::Open : Kind::Save;
}

bool goTo(HWND hwnd, const std::wstring& folder)
{
    if (!isFolder(folder))
        return false; // spared its message box
    const Dialog dialog(hwnd);
    if (!dialog)
        return false;
    const ComPtr<IUIAutomationElement> before = dialog.focused(); // usually the file name
    ComPtr<IUIAutomationElement> box = dialog.find(L"KcfdLocNavigationLineEdit");
    if (!box) {
        if (const ComPtr<IUIAutomationElement> space = dialog.find(L"KcfdLocSpaceButton"))
            Dialog::invoke(space.Get());
        waitFor([&] { return (box = dialog.find(L"KcfdLocNavigationLineEdit")) != nullptr; }, 500ms);
    }
    if (!box)
        return false;
    // Enter goes to whatever has the focus: never with it elsewhere, as in the
    // file name box, where it would save. Right after opening, Qt may take a
    // moment to reflect SetFocus in UIA or finish initial focus to the name box.
    constexpr const wchar_t* kBox = L"KcfdLocNavigationLineEdit";
    box->SetFocus();
    if (!waitFor([&] { return dialog.focusIn(kBox); }, 250ms)) {
        if (::GetForegroundWindow() != hwnd)
            return false;
        box->SetFocus();
        if (!waitFor([&] { return dialog.focusIn(kBox); }, 250ms))
            return false;
    }
    if (!Dialog::setValue(box.Get(), folder) || ::GetForegroundWindow() != hwnd || !dialog.focusIn(kBox))
        return false;
    ::PostMessageW(hwnd, WM_KEYDOWN, VK_RETURN, 0x001C0001);
    ::PostMessageW(hwnd, WM_KEYUP, VK_RETURN, 0xC01C0001);
    // Gone there: the crumbs are back. The focus then is on the space after
    // them; to the file name, where it was or where the user goes on from the
    // bar, unless the user has gone on meanwhile.
    const bool gone = waitFor([&] { return !dialog.find(kBox); }, 1500ms);
    if (gone && ::GetForegroundWindow() == hwnd && dialog.focusIn(L"KcfdLocSpaceButton")) {
        const ComPtr<IUIAutomationElement> name =
            before && Dialog::classOf(before.Get()) == L"kd::KDTextField" ? before : dialog.nameBox();
        if (name)
            name->SetFocus();
    }
    return gone;
}

bool waitForLocation(HWND hwnd)
{
    const Dialog dialog(hwnd);
    return dialog && waitFor([&] { return dialog.find(L"kd::KDBreadcrumb") != nullptr; }, 1500ms);
}

bool setFileName(HWND hwnd, const std::wstring& name)
{
    const Dialog dialog(hwnd);
    const ComPtr<IUIAutomationElement> box = dialog ? dialog.nameBox() : nullptr;
    if (!box || !Dialog::setValue(box.Get(), name))
        return false;
    box->SetFocus();
    return true;
}

// Invoke waits while the program handles the press, which a message box of
// its own may hold up: given up on after a second, the press goes on.
bool accept(HWND hwnd)
{
    const Dialog dialog(hwnd);
    const ComPtr<IUIAutomationElement> button = dialog ? dialog.acceptButton() : nullptr;
    return button && Dialog::invoke(button.Get());
}

} // namespace kingsoft

// The dialogs known by what they are made of; the user's own rules
// (DialogRules) come after, for windows that are none of these.
Kind knownKind(HWND hwnd)
{
    if (!hwnd)
        return Kind::None;
    if (folderBox(hwnd) || isPulsePicker(hwnd))
        return Kind::Folder;
    if (hasClass(hwnd, L"tessoa.picker") && isTessoaPicker(hwnd))
        return Kind::Tessoa;
    if (blenderdialog::isOne(hwnd)) {
        const auto mode = reinterpret_cast<quintptr>(::GetPropW(hwnd, L"WinShun.Blender.Mode.v1"));
        return mode == 1 ? Kind::Open : mode == 3 ? Kind::Folder : Kind::Save;
    }
    if (!hasClass(hwnd, L"#32770"))
        return kingsoft::known(hwnd).value_or(Kind::None);
    // Windows Vista and later: IFileDialog, and GetOpenFileName without a hook.
    if (::FindWindowExW(hwnd, nullptr, L"DUIViewWndClassName", nullptr)) {
        if (!crumbBar(hwnd))
            return Kind::None;
        const HWND combo = ::GetDlgItem(hwnd, kFileNameCombo);
        if (combo && hasClass(combo, L"ComboBoxEx32"))
            return Kind::Open;
        // A folder picker names the folder in a plain edit field; a Save
        // dialog keeps its file name box inside the view.
        return ::GetDlgItem(hwnd, kFileNameEdit) ? Kind::Folder : Kind::Save;
    }
    // The Windows XP style, still shown for GetOpenFileName with a hook or template.
    if (::FindWindowExW(hwnd, nullptr, L"SHELLDLL_DefView", nullptr) && fileNameBox(hwnd) && ::GetDlgItem(hwnd, IDOK))
        return Kind::Legacy;
    if (customFileBoxes(hwnd).name)
        return Kind::Legacy;
    if (browseTree(hwnd) && ::GetDlgItem(hwnd, IDOK))
        return Kind::Browse;
    return Kind::None;
}

} // namespace

Kind kind(HWND hwnd)
{
    const Kind known = knownKind(hwnd);
    return known != Kind::None || !dialogrules::any() ? known : dialogrules::kind(hwnd);
}

bool byRule(HWND hwnd)
{
    return dialogrules::any() && knownKind(hwnd) == Kind::None && dialogrules::isOne(hwnd);
}

bool hasFolderBox(HWND hwnd)
{
    return static_cast<bool>(folderBox(hwnd));
}

bool isPulsePicker(HWND hwnd)
{
    return pulsepicker::isOne(hwnd);
}

bool mayBeKingsoft(HWND hwnd)
{
    wchar_t name[64] {};
    if (!hwnd || !::GetClassNameW(hwnd, name, static_cast<int>(std::size(name))))
        return false;
    const std::wstring_view className(name); // "Qt5QWindowIcon"
    if (!className.starts_with(L"Qt") || !className.ends_with(L"QWindowIcon") || !::GetWindow(hwnd, GW_OWNER))
        return false;
    const std::wstring program = programOf(hwnd);
    return std::ranges::any_of(kingsoft::kPrograms, [&](const wchar_t* p) { return win32::equalsIgnoreCase(program, p); });
}

bool isTessoaPicker(HWND hwnd)
{
    if (!hwnd || ::GetAncestor(hwnd, GA_ROOT) != hwnd)
        return false;
    // Tessoa 0.33.1+ identifies pickers at creation, even without an owner.
    // Only a worker about to navigate asks the running process for API 3.
    if (hasClass(hwnd, L"tessoa.picker"))
        return win32::equalsIgnoreCase(programOf(hwnd), L"tessoa.exe");
    // Older versions: the owner must be another program's window.
    const HWND owner = ::GetWindow(hwnd, GW_OWNER);
    DWORD process = 0;
    DWORD caller = 0;
    if (!owner || !::GetWindowThreadProcessId(hwnd, &process) || !::GetWindowThreadProcessId(owner, &caller) || process == caller)
        return false;
    return win32::equalsIgnoreCase(programOf(hwnd), L"tessoa.exe");
}

bool probed(HWND hwnd)
{
    return kingsoft::known(hwnd).has_value();
}

Kind probe(HWND hwnd)
{
    if (const std::optional<Kind> k = kingsoft::known(hwnd))
        return *k;
    if (!mayBeKingsoft(hwnd))
        return Kind::None;
    const std::optional<Kind> k = kingsoft::probe(hwnd);
    if (k && ::IsWindow(hwnd))
        kingsoft::remember(hwnd, *k);
    return k.value_or(Kind::None);
}

std::wstring currentFolder(HWND dialog)
{
    if (hasClass(dialog, L"tessoa.picker") && isTessoaPicker(dialog))
        return tessoa::currentFolder(dialog).toStdWString();
    if (blenderdialog::isOne(dialog))
        return blenderdialog::currentFolder(dialog);
    if (const pathbox::Box box = folderBox(dialog))
        return pathbox::folder(box);
    const HWND crumbs = kingsoft::isOne(dialog) ? nullptr : crumbBar(dialog);
    if (!crumbs)
        return {};
    const QString text = QString::fromStdWString(caption(crumbs));
    if (const QString path = pathtext::folderFromAddress(text); !path.isEmpty())
        return path.toStdWString();
    return knownFolderFromAddress(text);
}

std::wstring fileType(HWND dialog)
{
    const CustomFileBoxes custom = customFileBoxes(dialog);
    if ((kind(dialog) != Kind::Open && !custom.name) || kingsoft::isOne(dialog) || byRule(dialog))
        return {};
    const HWND types = custom.type ? custom.type : ::GetDlgItem(dialog, kFileTypeCombo);
    return types && hasClass(types, L"ComboBox") ? controlText(types) : std::wstring();
}

bool waitForFront(HWND dialog)
{
    return waitFor([dialog] { return ::GetForegroundWindow() == dialog && focusedControl(dialog); }, 1000ms);
}

bool waitForLocation(HWND dialog)
{
    if (!dialog || !::IsWindow(dialog) || isHungWindow(dialog))
        return false;
    if (blenderdialog::isOne(dialog) || hasClass(dialog, L"tessoa.picker"))
        return true;
    if (folderBox(dialog) || isPulsePicker(dialog))
        return true;
    if (kingsoft::isOne(dialog))
        return kingsoft::waitForLocation(dialog);
    if (byRule(dialog))
        return true; // where it is cannot be told: nothing to wait for
    const HWND crumbs = crumbBar(dialog);
    if (!crumbs) {
        const Kind k = kind(dialog);
        return k == Kind::Legacy || k == Kind::Browse;
    }
    bool hung = false;
    const bool ready = waitFor([dialog, crumbs, &hung] {
        if (isHungWindow(dialog)) {
            hung = true;
            return true;
        }
        // Check the kernel-stored caption first (no cross-process message) so we
        // do not poll TB_BUTTONCOUNT while the dialog is still initializing.
        if (caption(crumbs).empty())
            return false;
        DWORD_PTR buttons = 0;
        return ::SendMessageTimeoutW(crumbs, TB_BUTTONCOUNT, 0, 0, SMTO_ABORTIFHUNG, 500, &buttons) && buttons > 0;
    }, 1500ms, 25ms);
    return ready && !hung;
}

MoveTrace lastMoveTrace()
{
    return t_moveTrace;
}

namespace {

MoveResult moveToFolder(HWND dialog, const std::wstring& folder)
{
    using enum MoveResult;
    const auto result = [](bool went) { return went ? Went : Rejected; };
    t_moveTrace = {};
    if (!dialog || !::IsWindow(dialog) || isHungWindow(dialog)) {
        t_moveTrace.address.stage = !dialog || !::IsWindow(dialog) ? "no-dialog" : "hung";
        return Unresponsive;
    }
    // Written into the window's own box, and no Enter: that would accept
    // the window, rather than let the user review it.
    if (const pathbox::Box box = folderBox(dialog))
        return result(pathbox::setFolder(box, folder));
    if (!isFolder(folder)) {
        t_moveTrace.address.stage = "not-folder";
        t_moveTrace.address.win32Error = ::GetLastError();
        t_moveTrace.address.wantLen = static_cast<int>(folder.size());
        t_moveTrace.address.wantAscii = isAscii(folder);
        return Rejected; // gone (or a file): nothing is typed anywhere
    }
    if (isPulsePicker(dialog))
        return result(pulsepicker::goTo(dialog, folder));
    const Kind k = kind(dialog);
    if (blenderdialog::isOne(dialog))
        return result(blenderdialog::goTo(dialog, folder));
    if (byRule(dialog))
        return result(dialogrules::goTo(dialog, folder));
    if (k == Kind::Legacy)
        return goByName(dialog, folder);
    if (k == Kind::Browse)
        return result(goByTree(dialog, folder));
    if (k == Kind::None || k == Kind::Tessoa) {
        t_moveTrace.address.stage = k == Kind::None ? "no-kind" : "tessoa";
        return Rejected; // Tessoa pickers are driven via tessoa::navigate in DialogJump
    }
    if (kingsoft::isOne(dialog))
        return result(kingsoft::goTo(dialog, folder));
    if (pathtext::sameFolder(QString::fromStdWString(currentFolder(dialog)), QString::fromStdWString(folder))) {
        t_moveTrace.address.stage = "same";
        t_moveTrace.address.wantLen = static_cast<int>(folder.size());
        t_moveTrace.address.wantAscii = isAscii(folder);
        return Went;
    }
    const auto address = goByAddress(dialog, folder);
    if (address != Rejected || k == Kind::Folder)
        return address;
    qWarning() << "The file dialog's address bar did not take the folder: through the file name box instead";
    return goByName(dialog, folder);
}

} // namespace

bool goTo(HWND dialog, const std::wstring& folder)
{
    return moveToFolder(dialog, folder) == MoveResult::Went;
}

bool setFileName(HWND dialog, const std::wstring& name)
{
    t_moveTrace.file = {};
    if (!::IsWindow(dialog) || isHungWindow(dialog)) {
        t_moveTrace.file.stage = ::IsWindow(dialog) ? "hung" : "no-dialog";
        return false;
    }
    if (blenderdialog::isOne(dialog))
        return blenderdialog::setFileName(dialog, name);
    if (folderBox(dialog) || isPulsePicker(dialog) || kind(dialog) == Kind::Tessoa)
        return false;
    if (kingsoft::isOne(dialog))
        return kingsoft::setFileName(dialog, name);
    if (byRule(dialog))
        return dialogrules::setFileName(dialog, name);
    const HWND box = fileNameBox(dialog);
    if (!box) {
        t_moveTrace.file.stage = "no-box";
        return false;
    }
    if (!setFileBoxText(dialog, box, name, &t_moveTrace.file))
        return false;
    t_moveTrace.file.stage = "went";
    send(dialog, WM_NEXTDLGCTL, reinterpret_cast<WPARAM>(box), TRUE); // which also selects the name
    return true;
}

bool accept(HWND dialog)
{
    if (!::IsWindow(dialog) || isHungWindow(dialog))
        return false;
    if (blenderdialog::isOne(dialog))
        return blenderdialog::accept(dialog);
    if (folderBox(dialog) || isPulsePicker(dialog) || kind(dialog) == Kind::Tessoa)
        return false;
    if (kingsoft::isOne(dialog))
        return kingsoft::accept(dialog);
    if (byRule(dialog))
        return dialogrules::accept(dialog);
    const HWND ok = ::GetDlgItem(dialog, IDOK);
    return ok && ::PostMessageW(dialog, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), reinterpret_cast<LPARAM>(ok));
}

bool goToFile(HWND dialog, const std::wstring& path, bool open)
{
    t_moveTrace = {};
    const std::size_t slash = path.find_last_of(L'\\');
    bool named = false;
    if (slash == std::wstring::npos || blenderdialog::isOne(dialog) || (open && byRule(dialog))) {
        named = setFileName(dialog, path);
    } else {
        const std::wstring folder = path.substr(0, slash == 2 ? 3 : slash); // "C:\" for a file at the root
        // A responsive rejection can take the full path. On timeout, stop
        // here: another WM_SETTEXT could overwrite the draft on recovery (#932).
        const auto move = moveToFolder(dialog, folder);
        if (move == MoveResult::Unresponsive)
            return false;
        named = move == MoveResult::Went ? setFileName(dialog, path.substr(slash + 1)) : setFileName(dialog, path);
    }
    return named && (!open || accept(dialog));
}

bool revealFile(HWND dialog, const std::wstring& path)
{
    t_moveTrace = {};
    const auto slash = path.find_last_of(L'\\');
    if (!::IsWindow(dialog) || isHungWindow(dialog) || slash == std::wstring::npos || slash + 1 == path.size() || byRule(dialog))
        return false;
    const std::wstring folder = path.substr(0, slash == 2 ? 3 : slash);
    const HWND box = fileNameBox(dialog);
    if (!crumbBar(dialog) || !box)
        return goTo(dialog, folder); // legacy and app-specific folder navigation

    NextPress sinceAsked;
    const auto original = readControlText(box);
    if (!original || !goTo(dialog, folder))
        return false;
    const auto stillHere = [&] {
        return ::GetForegroundWindow() == dialog && ::IsChild(dialog, box)
            && pathtext::sameFolder(QString::fromStdWString(currentFolder(dialog)), QString::fromStdWString(folder));
    };
    if (!waitFor([&] { return stillHere() || ::GetForegroundWindow() != dialog; }, 1000ms, 50ms) || !stillHere())
        return true; // navigation was dispatched; never mark a row in a different folder
    if (!original->empty() && !sinceAsked.happened() && readControlText(box) == L"" && !setFileName(dialog, *original))
        return false;

    const std::wstring label = uniqueFileLabel(path, slash);
    const bool folderRow = isFolder(path);
    const auto uia = label.empty() ? nullptr : automationClient();
    if (!uia)
        return true;
    // Navigation, enumeration and layout of virtual items complete separately.
    // Retry until the row has a real on-screen rectangle or the user leaves.
    waitFor([&] {
        if (!stillHere())
            return true;
        const HWND view = shellView(dialog);
        const auto item = view ? findShellItem(uia.Get(), view, label) : nullptr;
        if (!item)
            return false;
        ComPtr<IUIAutomationScrollItemPattern> scroll;
        if (SUCCEEDED(item->GetCurrentPatternAs(UIA_ScrollItemPatternId, IID_PPV_ARGS(&scroll))) && scroll)
            scroll->ScrollIntoView();
        RECT row {}, viewport {}, visible {};
        if (FAILED(item->get_CurrentBoundingRectangle(&row)) || !::GetWindowRect(view, &viewport)
            || !::IntersectRect(&visible, &row, &viewport))
            return false;
        // Framed, never selected, a folder too: with a folder selected in the list, Save goes
        // INTO it instead of saving (tst_filedialog revealInSaveDialog). The frame of a folder
        // stays until the next press, so that it is seen where it sits among the others.
        showFileHighlight(dialog, view, visible, viewport, NextPress(), folderRow ? 8000 : 1500);
        return true;
    }, 1000ms, 80ms);
    return true;
}

bool opensFiles(HWND dialog, Kind kind)
{
    if (kind == Kind::Open)
        return true;
    if (kind != Kind::Legacy)
        return false;
    // A button's caption is kept by Windows: read without a message to a
    // program that may be busy (measured across programs). One that keeps
    // its own (answering WM_GETTEXT itself) is asked, briefly: this runs on
    // the GUI thread as the dialog comes to the front.
    const HWND ok = ::GetDlgItem(dialog, IDOK);
    if (!ok)
        return false;
    wchar_t label[64] {};
    if (::GetWindowTextW(ok, label, static_cast<int>(std::size(label))) > 0)
        return saysOpen(label);
    return saysOpen(controlText(ok, 250));
}

namespace {

std::wstring takeBstr(BSTR text)
{
    if (!text)
        return {};
    std::wstring result(text, ::SysStringLen(text));
    ::SysFreeString(text);
    return result;
}

std::wstring cachedTextProperty(IUIAutomationElement* element, PROPERTYID propertyId)
{
    VARIANT val {};
    if (FAILED(element->GetCachedPropertyValue(propertyId, &val)))
        return {};
    std::wstring result;
    if (val.vt == VT_BSTR && val.bstrVal)
        result.assign(val.bstrVal, ::SysStringLen(val.bstrVal));
    ::VariantClear(&val);
    return result;
}

struct ItemFields {
    std::wstring displayName;
    std::wstring directPath; // System.ItemPathDisplay
    std::wstring folderPath; // System.ItemFolderPathDisplay
    std::wstring itemType;   // System.ItemTypeText
};

ItemFields readItemFields(IUIAutomation* uia, IUIAutomationElement* item)
{
    ItemFields fields;
    BSTR name = nullptr;
    if (SUCCEEDED(item->get_CurrentName(&name)))
        fields.displayName = takeBstr(name);
    ComPtr<IUIAutomationCacheRequest> cache;
    ComPtr<IUIAutomationCondition> all;
    ComPtr<IUIAutomationElementArray> children;
    if (FAILED(uia->CreateCacheRequest(&cache)) || FAILED(uia->CreateTrueCondition(&all)))
        return fields;
    cache->AddProperty(UIA_AutomationIdPropertyId);
    cache->AddProperty(UIA_NamePropertyId);
    cache->AddProperty(UIA_ValueValuePropertyId);
    if (FAILED(item->FindAllBuildCache(TreeScope_Children, all.Get(), cache.Get(), &children)) || !children)
        return fields;
    int count = 0;
    if (FAILED(children->get_Length(&count)))
        return fields;
    for (int i = 0; i < count; ++i) {
        ComPtr<IUIAutomationElement> child;
        if (FAILED(children->GetElement(i, &child)) || !child)
            continue;
        BSTR idBstr = nullptr;
        if (FAILED(child->get_CachedAutomationId(&idBstr)))
            continue;
        const std::wstring id = takeBstr(idBstr);
        if (id != L"System.ItemPathDisplay" && id != L"System.ItemFolderPathDisplay" && id != L"System.ItemTypeText"
            && id != L"System.ItemNameDisplay")
            continue;
        std::wstring value = cachedTextProperty(child.Get(), UIA_ValueValuePropertyId);
        if (value.empty()) {
            BSTR childName = nullptr;
            if (SUCCEEDED(child->get_CachedName(&childName)))
                value = takeBstr(childName);
        }
        if (value.empty())
            continue;
        if (id == L"System.ItemPathDisplay")
            fields.directPath = std::move(value);
        else if (id == L"System.ItemFolderPathDisplay")
            fields.folderPath = std::move(value);
        else if (id == L"System.ItemTypeText")
            fields.itemType = std::move(value);
        else if (id == L"System.ItemNameDisplay" && fields.displayName.empty())
            fields.displayName = std::move(value);
    }
    return fields;
}

bool listIsSingleColumn(IUIAutomation* uia, IUIAutomationElement* list, HWND view, bool isDirectUi)
{
    if (!isDirectUi)
        return (::GetWindowLongPtrW(view, GWL_STYLE) & LVS_TYPEMASK) == LVS_REPORT;
    VARIANT headerType {};
    headerType.vt = VT_I4;
    headerType.lVal = UIA_HeaderControlTypeId;
    ComPtr<IUIAutomationCondition> isHeader;
    ComPtr<IUIAutomationElement> header;
    RECT bounds {};
    if (SUCCEEDED(uia->CreatePropertyCondition(UIA_ControlTypePropertyId, headerType, &isHeader)) && isHeader
        && SUCCEEDED(list->FindFirst(TreeScope_Children, isHeader.Get(), &header)) && header
        && SUCCEEDED(header->get_CurrentBoundingRectangle(&bounds)) && !::IsRectEmpty(&bounds))
        return true;
    // Content view has no column header, but arranges multiple items in a single column.
    ComPtr<IUIAutomationGridPattern> grid;
    int rows = 0, cols = 0;
    if (SUCCEEDED(list->GetCurrentPatternAs(UIA_GridPatternId, IID_PPV_ARGS(&grid))) && grid
        && SUCCEEDED(grid->get_CurrentRowCount(&rows)) && SUCCEEDED(grid->get_CurrentColumnCount(&cols)))
        return cols == 1 && rows > 1;
    return false;
}

std::optional<SelectedItem> resolveInFolder(const std::wstring& folder, const std::wstring& displayName,
    const std::wstring& itemType, const QStringList& filterExts, bool singleColumn)
{
    if (folder.empty() || displayName.empty() || displayName.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos)
        return std::nullopt;
    const std::wstring prefix = folder.ends_with(L'\\') ? folder : folder + L'\\';
    WIN32_FIND_DATAW data {};
    const HANDLE search = ::FindFirstFileExW((prefix + displayName + L'*').c_str(), FindExInfoBasic, &data,
        FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (search == INVALID_HANDLE_VALUE)
        return std::nullopt;
    const auto close = qScopeGuard([&] { ::FindClose(search); });

    const QString targetName = QString::fromStdWString(displayName);
    std::vector<spacepreview::DialogCandidate> candidates;
    do {
        const std::wstring_view entry(data.cFileName);
        if (entry == L"." || entry == L"..")
            continue;
        const bool same = win32::equalsIgnoreCase(entry, displayName);
        const bool prefixed = entry.size() > displayName.size() && entry[displayName.size()] == L'.'
            && win32::equalsIgnoreCase(entry.substr(0, displayName.size()), displayName);
        if (!same && !prefixed)
            continue;
        std::wstring full = prefix;
        full += entry;
        SHFILEINFOW info {};
        QString shown = QString::fromWCharArray(entry.data(), static_cast<qsizetype>(entry.size()));
        if (::SHGetFileInfoW(full.c_str(), 0, &info, sizeof(info), SHGFI_DISPLAYNAME) && info.szDisplayName[0])
            shown = QString::fromWCharArray(info.szDisplayName);
        candidates.push_back({
            .path = QString::fromStdWString(full),
            .fileName = QString::fromWCharArray(entry.data(), static_cast<qsizetype>(entry.size())),
            .displayName = std::move(shown),
            .folder = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0,
        });
    } while (::FindNextFileW(search, &data));

    if (candidates.size() > 1 && !itemType.empty()) {
        for (spacepreview::DialogCandidate& c : candidates) {
            SHFILEINFOW info {};
            const std::wstring wpath = c.path.toStdWString();
            if (::SHGetFileInfoW(wpath.c_str(), 0, &info, sizeof(info), SHGFI_TYPENAME) && info.szTypeName[0])
                c.typeName = QString::fromWCharArray(info.szTypeName);
        }
    }

    const std::optional<spacepreview::DialogCandidate> picked = spacepreview::pickDialogCandidate(
        targetName, QString::fromStdWString(itemType), filterExts, candidates);
    if (!picked)
        return std::nullopt;
    return SelectedItem {
        .path = picked->path.toStdWString(),
        .name = displayName,
        .folder = picked->folder,
        .singleColumn = singleColumn,
    };
}

} // namespace

struct SelectionReader::Impl {
    ComPtr<IUIAutomation> uia;
    HWND view = nullptr;
    ComPtr<IUIAutomationElement> list;
    ComPtr<IUIAutomationSelectionPattern> selection;
    bool isDirectUi = false;

    // Cache of the last resolved item so 150 ms polling avoids disk I/O while unchanged.
    bool hasLast = false;
    HWND lastDialog = nullptr;
    std::wstring lastFolder;
    std::wstring lastDisplayName;
    std::wstring lastDirectPath;
    std::wstring lastItemType;
    std::optional<SelectedItem> lastItem;

    void clearView()
    {
        view = nullptr;
        list.Reset();
        selection.Reset();
        isDirectUi = false;
    }

    void clearCache()
    {
        hasLast = false;
        lastDialog = nullptr;
        lastFolder.clear();
        lastDisplayName.clear();
        lastDirectPath.clear();
        lastItemType.clear();
        lastItem.reset();
    }

    bool bindView(HWND targetView)
    {
        if (view == targetView && list && selection)
            return true;
        clearView();
        if (!uia)
            uia = automationClient();
        if (!uia)
            return false;
        isDirectUi = hasClass(targetView, L"DirectUIHWND");
        ComPtr<IUIAutomationElement> host;
        if (FAILED(uia->ElementFromHandle(targetView, &host)) || !host)
            return false;
        if (isDirectUi) {
            VARIANT cls {};
            cls.vt = VT_BSTR;
            cls.bstrVal = ::SysAllocString(L"UIItemsView");
            const auto freeCls = qScopeGuard([&] { ::VariantClear(&cls); });
            ComPtr<IUIAutomationCondition> isList;
            if (!cls.bstrVal || FAILED(uia->CreatePropertyCondition(UIA_ClassNamePropertyId, cls, &isList))
                || FAILED(host->FindFirst(TreeScope_Subtree, isList.Get(), &list)) || !list)
                return false;
        } else {
            list = host;
        }
        if (FAILED(list->GetCurrentPatternAs(UIA_SelectionPatternId, IID_PPV_ARGS(&selection))) || !selection) {
            list.Reset();
            return false;
        }
        view = targetView;
        return true;
    }
};

SelectionReader::SelectionReader() : m_impl(std::make_unique<Impl>()) {}

SelectionReader::~SelectionReader() = default;

void SelectionReader::clear()
{
    m_impl->clearView();
    m_impl->clearCache();
    m_impl->uia.Reset();
    m_unanswered = false;
}

std::optional<SelectedItem> SelectionReader::read(HWND dialog, HWND view)
{
    if (!dialog || !::IsWindow(dialog) || ::IsHungAppWindow(dialog) || !view || !::IsWindow(view)
        || !::IsWindowVisible(view)) {
        m_unanswered = true;
        m_impl->clearView();
        m_impl->clearCache();
        return std::nullopt;
    }

    ComPtr<IUIAutomationElementArray> chosen;
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!m_impl->bindView(view)) {
            m_unanswered = true;
            return std::nullopt;
        }
        if (SUCCEEDED(m_impl->selection->GetCurrentSelection(&chosen)) && chosen)
            break;
        m_impl->clearView();
    }
    if (!chosen) {
        m_unanswered = true;
        return std::nullopt;
    }
    m_unanswered = false;

    int count = 0;
    if (FAILED(chosen->get_Length(&count)) || count <= 0)
        return std::nullopt;

    ComPtr<IUIAutomationElement> picked;
    if (count == 1) {
        chosen->GetElement(0, &picked);
    } else {
        const int inspect = std::min(count, 64);
        for (int i = 0; i < inspect; ++i) {
            ComPtr<IUIAutomationElement> candidate;
            BOOL focused = FALSE;
            if (SUCCEEDED(chosen->GetElement(i, &candidate)) && candidate
                && SUCCEEDED(candidate->get_CurrentHasKeyboardFocus(&focused)) && focused) {
                picked = std::move(candidate);
                break;
            }
        }
        if (!picked)
            chosen->GetElement(0, &picked);
    }
    if (!picked)
        return std::nullopt;

    const bool singleColumn = listIsSingleColumn(m_impl->uia.Get(), m_impl->list.Get(), view, m_impl->isDirectUi);
    const ItemFields fields = readItemFields(m_impl->uia.Get(), picked.Get());
    if (fields.displayName.empty())
        return std::nullopt;

    std::wstring folder;
    if (!fields.folderPath.empty() && isFolder(fields.folderPath))
        folder = fields.folderPath;
    else
        folder = currentFolder(dialog);

    if (m_impl->hasLast && m_impl->lastDialog == dialog && m_impl->lastFolder == folder
        && m_impl->lastDisplayName == fields.displayName && m_impl->lastDirectPath == fields.directPath
        && m_impl->lastItemType == fields.itemType) {
        if (m_impl->lastItem)
            m_impl->lastItem->singleColumn = singleColumn;
        return m_impl->lastItem;
    }

    std::optional<SelectedItem> result;
    if (!fields.directPath.empty()) {
        if (const DWORD attrs = ::GetFileAttributesW(fields.directPath.c_str()); attrs != INVALID_FILE_ATTRIBUTES) {
            result = SelectedItem {
                .path = fields.directPath,
                .name = fields.displayName,
                .folder = (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0,
                .singleColumn = singleColumn,
            };
        }
    }
    if (!result && !folder.empty()) {
        const QStringList filterExts = pathtext::filterExtensions(QString::fromStdWString(fileType(dialog)));
        result = resolveInFolder(folder, fields.displayName, fields.itemType, filterExts, singleColumn);
        // The shell's Desktop view merges user Desktop and Public Desktop.
        if (!result) {
            const std::wstring userDesktop = knownFolderPath(FOLDERID_Desktop);
            if (!userDesktop.empty()
                && pathtext::sameFolder(QString::fromStdWString(folder), QString::fromStdWString(userDesktop))) {
                const std::wstring publicDesktop = knownFolderPath(FOLDERID_PublicDesktop);
                if (!publicDesktop.empty())
                    result = resolveInFolder(publicDesktop, fields.displayName, fields.itemType, filterExts, singleColumn);
            }
        }
    } else if (!result && folder.empty()) {
        // Virtual location (This PC, Recycle Bin, inside an archive): report name with empty path.
        result = SelectedItem {
            .path = {},
            .name = fields.displayName,
            .folder = false,
            .singleColumn = singleColumn,
        };
    }

    m_impl->hasLast = true;
    m_impl->lastDialog = dialog;
    m_impl->lastFolder = std::move(folder);
    m_impl->lastDisplayName = fields.displayName;
    m_impl->lastDirectPath = fields.directPath;
    m_impl->lastItemType = fields.itemType;
    m_impl->lastItem = result;
    return result;
}

} // namespace ws::filedialog
