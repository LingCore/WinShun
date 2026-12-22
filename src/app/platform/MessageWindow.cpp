#include "MessageWindow.h"
#include "HotkeyText.h"

#include "MonoLogo.h"
#include "PlainHotkeys.h"
#include "TrayBadge.h"

#include <QDebug>
#include <QDeadlineTimer>
#include <QStringList>

#include <shellapi.h>

#include <algorithm>
#include <utility>

using namespace Qt::StringLiterals;

namespace ws {

namespace {

constexpr wchar_t kClassName[] = L"WinShun.MessageWindow";
constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kTrayId = 1;
constexpr UINT_PTR kHeldTimer = 1; // a plugin's notification held back: time to look again (showHeld)
constexpr UINT_PTR kTrayRetryTimer = 2; // Shell_NotifyIconW(NIM_ADD) failed at logon before Explorer was ready
constexpr UINT kTrayRetryDelaysMs[] = {1000, 2000, 4000, 8000, 15000};
constexpr ULONG_PTR kCopyDataTag = 0x5753484E; // "WSHN"
// The window Explorer's "search here" reaches (WinShunSearch.exe, src/stub).
constexpr wchar_t kSearchHereClass[] = L"WinShun.SearchHere";
constexpr ULONG_PTR kSearchHereTag = 0x57535348; // "WSSH"
constexpr ULONG_PTR kFolderMenuTag = 0x5753464D; // "WSFM"
constexpr ULONG_PTR kFolderMenuMiddleTag = 0x57534D43; // "WSMC": the same on a middle click
constexpr ULONG_PTR kLanSendTag = 0x57534C53; // "WSLS"
constexpr ULONG_PTR kPinPictureTag = 0x57535050; // "WSPP"
constexpr ULONG_PTR kHangPictureTag = 0x57534850; // "WSHP"
constexpr ULONG_PTR kRunCommandTag = 0x57535243; // "WSRC"
constexpr ULONG_PTR kUriTag = 0x57535552; // "WSUR": a winshun:// link as it came (core/WinShunUri.h)
constexpr ULONG_PTR kPreviewTag = 0x57535056; // "WSPV": the window asking, a new line, the file (WinShunSearch.exe --preview)

// A folder's full path as Explorer gives it: on a drive or a share, nothing
// that could be read as anything else.
bool isFolderPath(const QString& path)
{
    if (path.size() < 2 || path.size() > 32767
        || std::any_of(path.begin(), path.end(), [](QChar c) { return c.unicode() < 0x20 || c == u'"'; }))
        return false;
    const bool drive = path[0].isLetter() && path[0].unicode() < 128 && path[1] == u':'
        && (path.size() == 2 || path[2] == u'\\');
    const bool share = path.startsWith(u"\\\\") && path.size() > 2 && path[2] != u'\\' && path[2] != u'?'
        && path[2] != u'.';
    return drive || share;
}
constexpr wchar_t kAppIconResource[] = L"IDI_ICON1"; // resources/version.rc.in
// How long a second start waits for the running copy to take its command.
constexpr std::chrono::milliseconds kRunningInstanceWait {30000};

void copyTruncated(wchar_t* dest, std::size_t capacity, const QString& text)
{
    auto n = std::min<std::size_t>(capacity - 1, static_cast<std::size_t>(text.size()));
    if (n > 0 && n < static_cast<std::size_t>(text.size()) && text.at(static_cast<qsizetype>(n) - 1).isHighSurrogate())
        --n; // never half a pair
    std::memcpy(dest, text.utf16(), n * sizeof(wchar_t));
    dest[n] = 0;
}

} // namespace

MessageWindow::MessageWindow(Callbacks callbacks)
    : m_callbacks(std::move(callbacks))
{
    const HINSTANCE instance = ::GetModuleHandleW(nullptr);
    WNDCLASSEXW wc {sizeof(WNDCLASSEXW)};
    wc.lpfnWndProc = &MessageWindow::wndProc;
    wc.hInstance = instance;
    wc.lpszClassName = kClassName;
    ::RegisterClassExW(&wc);

    // A real (hidden) top-level window rather than HWND_MESSAGE: message-only
    // windows miss the "TaskbarCreated" broadcast.
    m_hwnd = ::CreateWindowExW(
        WS_EX_TOOLWINDOW, kClassName, L"WinShun", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, this);
    m_taskbarCreated = ::RegisterWindowMessageW(L"TaskbarCreated");
    // Let Explorer (medium integrity) reach us even if we run elevated. A
    // second start of Win顺 too: it runs with the user's normal rights
    // (GitHub #21), while this copy may be elevated (the 管理员直读 mode), and
    // its WM_COPYDATA would be dropped by UIPI otherwise. What it carries is
    // one of toggle, quit, settings (with a place: SettingsCommand.h) and query (App::handleCommand): no input
    // for anything, nothing run. Not the same window as "WinShun.SearchHere"
    // below, which has its own.
    ::ChangeWindowMessageFilterEx(m_hwnd, m_taskbarCreated, MSGFLT_ALLOW, nullptr);
    ::ChangeWindowMessageFilterEx(m_hwnd, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    // Open to WinShunSearch.exe, which runs with the user's normal rights:
    // it takes a folder to search in, files to pin or send, a command to run
    // that the user made, and a winshun:// link (which only types words
    // into the search box or shows the settings).
    WNDCLASSEXW searchHere {sizeof(WNDCLASSEXW)};
    searchHere.lpfnWndProc = &MessageWindow::searchHereProc;
    searchHere.hInstance = instance;
    searchHere.lpszClassName = kSearchHereClass;
    ::RegisterClassExW(&searchHere);
    m_searchHere = ::CreateWindowExW(
        0, kSearchHereClass, L"WinShun", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, this);
    ::ChangeWindowMessageFilterEx(m_searchHere, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    m_powerNotify = ::RegisterSuspendResumeNotification(m_hwnd, DEVICE_NOTIFY_WINDOW_HANDLE);

    loadIcon();
}

void MessageWindow::loadIcon()
{
    if (m_icon)
        ::DestroyIcon(m_icon);
    // The tray's icons are at the system's scaling (it changes only when the user signs in again).
    const UINT dpi = ::GetDpiForSystem();
    const int size = ::GetSystemMetricsForDpi(SM_CXSMICON, dpi);
    if (m_mono) {
        QImage image = monologo::image(size, monologo::taskbarInk());
        if (m_badge)
            image = traybadge::apply(image);
        m_icon = image.toHICON();
        return;
    }
    const auto base = static_cast<HICON>(::LoadImageW(::GetModuleHandleW(nullptr), kAppIconResource, IMAGE_ICON, size,
        ::GetSystemMetricsForDpi(SM_CYSMICON, dpi), LR_DEFAULTCOLOR));
    if (!m_badge || !base) {
        m_icon = base;
        return;
    }
    const QImage image = traybadge::apply(QImage::fromHICON(base));
    if (const HICON badged = image.isNull() ? nullptr : image.toHICON()) {
        ::DestroyIcon(base);
        m_icon = badged;
        return;
    }
    m_icon = base;
}

void MessageWindow::updateTrayIcon()
{
    loadIcon();
    if (!m_trayVisible)
        return;
    NOTIFYICONDATAW nid {sizeof(NOTIFYICONDATAW)};
    nid.hWnd = m_hwnd;
    nid.uID = kTrayId;
    nid.uFlags = NIF_ICON;
    nid.hIcon = m_icon;
    ::Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void MessageWindow::setTrayIconMono(bool mono)
{
    if (m_mono == mono)
        return;
    m_mono = mono;
    updateTrayIcon();
}

void MessageWindow::setTrayIconBadge(bool badge)
{
    if (m_badge == badge)
        return;
    m_badge = badge;
    updateTrayIcon();
}

MessageWindow::~MessageWindow()
{
    removeTrayIcon();
    if (m_powerNotify)
        ::UnregisterSuspendResumeNotification(m_powerNotify);
    if (m_searchHere)
        ::DestroyWindow(m_searchHere);
    if (m_hwnd)
        ::DestroyWindow(m_hwnd);
    if (m_icon)
        ::DestroyIcon(m_icon);
}

void MessageWindow::showTrayIcon(const QString& tooltip)
{
    m_tooltip = tooltip;
    m_trayRetryCount = 0;
    if (!addTrayIcon()) {
        const DWORD error = ::GetLastError();
        qWarning("WinShun: Shell_NotifyIconW(NIM_ADD) failed (error %lu); will retry", static_cast<unsigned long>(error));
        if (m_hwnd)
            ::SetTimer(m_hwnd, kTrayRetryTimer, kTrayRetryDelaysMs[0], nullptr);
    }
}

void MessageWindow::setTrayTooltip(const QString& tooltip)
{
    if (m_tooltip == tooltip)
        return;
    m_tooltip = tooltip;
    if (!m_trayVisible)
        return; // used when the icon is added
    NOTIFYICONDATAW nid {sizeof(NOTIFYICONDATAW)};
    nid.hWnd = m_hwnd;
    nid.uID = kTrayId;
    nid.uFlags = NIF_TIP | NIF_SHOWTIP;
    copyTruncated(nid.szTip, std::size(nid.szTip), m_tooltip);
    ::Shell_NotifyIconW(NIM_MODIFY, &nid);
}

bool MessageWindow::addTrayIcon()
{
    NOTIFYICONDATAW nid {sizeof(NOTIFYICONDATAW)};
    nid.hWnd = m_hwnd;
    nid.uID = kTrayId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = kTrayMessage;
    nid.hIcon = m_icon;
    copyTruncated(nid.szTip, std::size(nid.szTip), m_tooltip);
    m_trayVisible = ::Shell_NotifyIconW(NIM_ADD, &nid);
    if (m_trayVisible) {
        if (m_hwnd)
            ::KillTimer(m_hwnd, kTrayRetryTimer);
        m_trayRetryCount = 0;
        nid.uVersion = NOTIFYICON_VERSION_4;
        ::Shell_NotifyIconW(NIM_SETVERSION, &nid);
    }
    return m_trayVisible;
}

void MessageWindow::removeTrayIcon()
{
    if (m_hwnd)
        ::KillTimer(m_hwnd, kTrayRetryTimer);
    m_trayRetryCount = 0;
    if (!m_trayVisible)
        return;
    NOTIFYICONDATAW nid {sizeof(NOTIFYICONDATAW)};
    nid.hWnd = m_hwnd;
    nid.uID = kTrayId;
    ::Shell_NotifyIconW(NIM_DELETE, &nid);
    m_trayVisible = false;
}

void MessageWindow::showNotification(
    const QString& title, const QString& text, std::function<void()> onClick, const QString& owner, bool silent)
{
    const std::uint64_t now = ::GetTickCount64();
    if (!owner.isEmpty()) {
        if (const std::uint64_t until = m_turns.ownUpUntil(now)) {
            // Win顺's own is up: this one waits (the newest of those waiting).
            qInfo() << "Notification: a plugin's waits for Win顺's own to go";
            m_held = Held {title, text, std::move(onClick), owner, now, silent};
            holdUntil(until, now);
            return;
        }
        if (m_held) {
            qInfo() << "Notification: a newer plugin's goes first, the one waiting is dropped";
            dropHeld();
        }
    }
    m_onNotificationClick = std::move(onClick); // also when there is no tray icon to show it on
    if (!m_trayVisible)
        return;
    m_turns.shown(owner, now);
    NOTIFYICONDATAW nid {sizeof(NOTIFYICONDATAW)};
    nid.hWnd = m_hwnd;
    nid.uID = kTrayId;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_INFO | NIIF_RESPECT_QUIET_TIME | (silent ? NIIF_NOSOUND : 0);
    copyTruncated(nid.szInfoTitle, std::size(nid.szInfoTitle), title);
    // No text would take the balloon away instead (hideNotification): the title then.
    copyTruncated(nid.szInfo, std::size(nid.szInfo), text.trimmed().isEmpty() ? title : text);
    ::Shell_NotifyIconW(NIM_MODIFY, &nid);
}

// Its end may never be told (a balloon replaced, quiet hours): the timer
// looks again when Win顺's own goes at the latest, or the held one is out of date.
void MessageWindow::holdUntil(std::uint64_t until, std::uint64_t now)
{
    if (!m_held)
        return;
    const std::uint64_t at = std::min(until, m_held->since + kHeldMostMs);
    ::SetTimer(m_hwnd, kHeldTimer, static_cast<UINT>(at > now ? at - now + 50 : 50), nullptr);
}

void MessageWindow::showHeld()
{
    if (!m_held)
        return;
    const std::uint64_t now = ::GetTickCount64();
    if (now - m_held->since > kHeldMostMs) {
        qInfo() << "Notification: a plugin's held back too long, dropped";
        dropHeld();
        return;
    }
    if (const std::uint64_t until = m_turns.ownUpUntil(now)) {
        holdUntil(until, now); // another of Win顺's own came meanwhile
        return;
    }
    ::KillTimer(m_hwnd, kHeldTimer);
    Held held = std::move(*m_held);
    m_held.reset();
    showNotification(held.title, held.text, std::move(held.onClick), held.owner, held.silent);
}

void MessageWindow::dropHeld()
{
    m_held.reset();
    ::KillTimer(m_hwnd, kHeldTimer);
}

void MessageWindow::hideNotification()
{
    m_onNotificationClick = nullptr;
    m_turns.clear();
    dropHeld(); // a screenshot or a recording begins: not now, and later it is out of date
    if (!m_trayVisible)
        return;
    NOTIFYICONDATAW nid {sizeof(NOTIFYICONDATAW)};
    nid.hWnd = m_hwnd;
    nid.uID = kTrayId;
    nid.uFlags = NIF_INFO; // with no text: the balloon (Windows' toast of it) goes
    ::Shell_NotifyIconW(NIM_MODIFY, &nid);
}

bool MessageWindow::parseHotkey(const QString& shortcut, UINT* modifiers, UINT* vk)
{
    return hotkeys::parse(shortcut, modifiers, vk);
}

void MessageWindow::watchClipboard(bool on)
{
    if (on == m_clipboardWatched || !m_hwnd)
        return;
    m_clipboardWatched = on ? ::AddClipboardFormatListener(m_hwnd) != FALSE : (::RemoveClipboardFormatListener(m_hwnd), false);
}

bool MessageWindow::registerHotkey(int id, const QString& shortcut)
{
    UINT modifiers = 0;
    UINT vk = 0;
    if (!parseHotkey(shortcut, &modifiers, &vk))
        return false;
    if (!plainkeys::registerHotkey(m_hwnd, id, modifiers, vk)) // F1 alone also over administrators' windows (#243)
        return false;
    m_hotkeys.insert(id, hotkeys::normalized(shortcut));
    return true;
}

void MessageWindow::unregisterHotkey(int id)
{
    plainkeys::unregisterHotkey(m_hwnd, id);
    m_hotkeys.remove(id);
}

int MessageWindow::hotkeyHolder(const QString& shortcut) const
{
    const QString wanted = hotkeys::normalized(shortcut);
    return wanted.isEmpty() ? 0 : m_hotkeys.key(wanted, 0);
}

std::vector<MessageWindow::HotkeyCheck> MessageWindow::recheckHotkeys()
{
    std::vector<HotkeyCheck> checks;
    for (auto it = m_hotkeys.cbegin(); it != m_hotkeys.cend(); ++it) {
        UINT modifiers = 0;
        UINT vk = 0;
        if (!parseHotkey(it.value(), &modifiers, &vk))
            continue;
        HotkeyCheck& check = checks.emplace_back();
        check.id = it.key();
        check.shortcut = it.value();
        check.state = hotkeycheck::recheck(m_hwnd, check.id, modifiers, vk, &check.error);
    }
    return checks;
}

bool MessageWindow::sendToRunningInstance(const QString& command)
{
    // The running copy may still be starting: this window comes once the
    // launcher's is made, and its first start after an update is slow (the
    // antivirus reads every new file). Started from the installer's last page,
    // the command would be lost otherwise.
    const QDeadlineTimer deadline(kRunningInstanceWait);
    HWND target = ::FindWindowW(kClassName, nullptr);
    while (!target && !deadline.hasExpired()) {
        ::Sleep(100);
        target = ::FindWindowW(kClassName, nullptr);
    }
    if (!target)
        return false;
    DWORD pid = 0;
    ::GetWindowThreadProcessId(target, &pid);
    ::AllowSetForegroundWindow(pid); // we were just launched by the user, so we may pass that on
    COPYDATASTRUCT data {};
    data.dwData = kCopyDataTag;
    data.cbData = static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t));
    data.lpData = const_cast<void*>(static_cast<const void*>(command.utf16()));
    // Answered once it is done starting. Sent once: a send that timed out may
    // still arrive, and a toggle sent twice would undo itself.
    const auto timeout = static_cast<UINT>(std::max<qint64>(deadline.remainingTime(), 5000));
    DWORD_PTR result = 0;
    return ::SendMessageTimeoutW(target, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data), SMTO_NORMAL, timeout, &result)
        != 0;
}

LRESULT CALLBACK MessageWindow::wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* self = reinterpret_cast<MessageWindow*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self && self->m_hwnd == hwnd)
        return self->handle(msg, wParam, lParam);
    return ::DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK MessageWindow::searchHereProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    if (msg != WM_COPYDATA)
        return ::DefWindowProcW(hwnd, msg, wParam, lParam);
    auto* self = reinterpret_cast<MessageWindow*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
    if (!self || !data
        || (data->dwData != kSearchHereTag && data->dwData != kFolderMenuTag && data->dwData != kFolderMenuMiddleTag
            && data->dwData != kLanSendTag
            && data->dwData != kPinPictureTag && data->dwData != kHangPictureTag && data->dwData != kRunCommandTag
            && data->dwData != kUriTag && data->dwData != kPreviewTag)
        || !data->lpData
        || data->cbData < sizeof(wchar_t) || data->cbData > 32768 * sizeof(wchar_t))
        return FALSE;
    QString folder = QString::fromWCharArray(
        static_cast<const wchar_t*>(data->lpData), static_cast<qsizetype>(data->cbData / sizeof(wchar_t)));
    while (folder.endsWith(QChar(0)))
        folder.chop(1);
    if (data->dwData == kUriTag) { // the link as it came: read by the callback (core/WinShunUri.h)
        if (!self->m_callbacks.uri)
            return FALSE;
        self->m_callbacks.uri(folder);
        return TRUE;
    }
    if (data->dwData == kPreviewTag) { // the window asking, a new line, a file's or a folder's full path
        const qsizetype split = folder.indexOf(u'\n');
        const auto owner = reinterpret_cast<HWND>(static_cast<quintptr>(folder.left(split).toULongLong()));
        const QString path = split < 0 ? QString() : folder.mid(split + 1);
        if (!isFolderPath(path) || !self->m_callbacks.preview)
            return FALSE;
        self->m_callbacks.preview(owner, path);
        return TRUE;
    }
    if (data->dwData == kRunCommandTag) { // a command's id, a new line, a file's or a folder's full path
        const qsizetype split = folder.indexOf(u'\n');
        const QString id = folder.left(split);
        const QString path = split < 0 ? QString() : folder.mid(split + 1);
        const bool plain = !id.isEmpty() && id.size() <= 64
            && std::all_of(id.begin(), id.end(), [](QChar c) { return c.isLetterOrNumber() || c == u'-' || c == u'_'; });
        if (!plain || !isFolderPath(path) || !self->m_callbacks.runCommand)
            return FALSE;
        self->m_callbacks.runCommand(id, path);
        return TRUE;
    }
    if (data->dwData == kLanSendTag) { // full paths, a line each: files and folders alike
        QStringList files;
        for (const QString& file : folder.split(u'\n', Qt::SkipEmptyParts)) {
            if (!isFolderPath(file))
                return FALSE;
            files.append(file);
        }
        if (files.isEmpty() || !self->m_callbacks.lanSend)
            return FALSE;
        self->m_callbacks.lanSend(files);
        return TRUE;
    }
    if (data->dwData == kFolderMenuTag || data->dwData == kFolderMenuMiddleTag) {
        if (!self->m_callbacks.folderMenu)
            return FALSE;
        // The folder Opus shows; none in This PC, a collection, an FTP site (GitHub #416).
        self->m_callbacks.folderMenu(isFolderPath(folder) ? folder : QString(), data->dwData == kFolderMenuMiddleTag);
        return TRUE;
    }
    const auto& callback = data->dwData == kPinPictureTag ? self->m_callbacks.pinPicture // a file's full path
        : data->dwData == kHangPictureTag ? self->m_callbacks.hangPicture
                                          : self->m_callbacks.searchHere;
    if (!isFolderPath(folder) || !callback)
        return FALSE;
    callback(folder);
    return TRUE;
}

LRESULT MessageWindow::handle(UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == kTrayMessage) {
        switch (LOWORD(lParam)) {
        case NIN_SELECT:
        case NIN_KEYSELECT:
            // Posted, it carries the click's time; sent from Explorer's
            // thread, it has none of its own (GetMessageTime is the last
            // posted message's), and is handled as it comes.
            if (m_callbacks.trayActivated)
                m_callbacks.trayActivated(
                    ::InSendMessage() ? ::GetTickCount() : static_cast<std::uint32_t>(::GetMessageTime()));
            break;
        case WM_MBUTTONUP:
            if (m_callbacks.trayMiddleClicked)
                m_callbacks.trayMiddleClicked(
                    ::InSendMessage() ? ::GetTickCount() : static_cast<std::uint32_t>(::GetMessageTime()));
            break;
        case WM_RBUTTONDOWN: // the menu comes with the button's release
            if (m_callbacks.trayMenuSoon)
                m_callbacks.trayMenuSoon();
            break;
        case WM_CONTEXTMENU:
            if (m_callbacks.trayMenuRequested)
                m_callbacks.trayMenuRequested();
            break;
        case NIN_BALLOONUSERCLICK: {
            // Taken out first: the action may show a notification of its own.
            // Right after a plugin's replaced another owner's, which one was
            // clicked cannot be told: nothing runs rather than another's.
            // (Win顺's own newest: its action, which only ever does Win顺's
            // own harmless things, runs.)
            auto action = std::exchange(m_onNotificationClick, nullptr);
            const bool unclear = m_turns.clickUnclear(::GetTickCount64());
            m_turns.clear(); // clicked away
            if (unclear && action) {
                qInfo() << "Notification: clicked right after one of another owner's was replaced, nothing done";
            } else if (action) {
                qInfo() << "Notification: clicked, running its action";
                action();
            } else {
                qInfo() << "Notification: clicked, nothing to do";
            }
            showHeld();
            break;
        }
        case NIN_BALLOONSHOW:
            qInfo() << "Notification: shown";
            break;
        case NIN_BALLOONHIDE: // closed with its cross, or taken away
        case NIN_BALLOONTIMEOUT: // gone by itself: it is not kept in the Action Center, so no click can come later
            // A newer one may already have replaced this one's action: only
            // the newest's end clears it (one replaced may tell its end, right
            // then, or never: NotificationTurns).
            if (m_turns.ended(::GetTickCount64())) {
                if (m_onNotificationClick)
                    qInfo() << "Notification: gone, its click action dropped";
                m_onNotificationClick = nullptr;
            }
            showHeld();
            break;
        default:
            break;
        }
        return 0;
    }
    if (msg == m_taskbarCreated && m_taskbarCreated != 0) {
        m_trayVisible = false;
        m_turns.clear(); // the notifications went with the old taskbar
        m_onNotificationClick = nullptr;
        dropHeld();
        m_trayRetryCount = 0;
        if (!addTrayIcon() && m_hwnd)
            ::SetTimer(m_hwnd, kTrayRetryTimer, kTrayRetryDelaysMs[0], nullptr);
        if (m_callbacks.shellRestarted)
            m_callbacks.shellRestarted();
        return 0;
    }
    switch (msg) {
    case WM_TIMER:
        if (wParam == kHeldTimer) {
            ::KillTimer(m_hwnd, kHeldTimer);
            showHeld(); // Win顺's own has gone by now, its end told or not
            return 0;
        }
        if (wParam == kTrayRetryTimer) {
            ::KillTimer(m_hwnd, kTrayRetryTimer);
            if (!m_trayVisible && !addTrayIcon()) {
                ++m_trayRetryCount;
                if (m_trayRetryCount < static_cast<int>(std::size(kTrayRetryDelaysMs)))
                    ::SetTimer(m_hwnd, kTrayRetryTimer, kTrayRetryDelaysMs[m_trayRetryCount], nullptr);
                else
                    qWarning("WinShun: tray icon still unavailable after %d retries (error %lu)", m_trayRetryCount,
                        static_cast<unsigned long>(::GetLastError()));
            }
            return 0;
        }
        return ::DefWindowProcW(m_hwnd, msg, wParam, lParam);
    case WM_SETTINGCHANGE: // the taskbar light or dark, high contrast: the one-colour icon in its new ink
        if (m_mono)
            updateTrayIcon();
        return ::DefWindowProcW(m_hwnd, msg, wParam, lParam);
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (wParam && m_callbacks.sessionEnding)
            m_callbacks.sessionEnding(); // the process may be terminated right after this returns
        return 0;
    case WM_CLOSE:
        // The installer and uninstaller ask a running copy to go this way
        // (installer/WinShun.iss). Quit as with --quit, saving the index;
        // DefWindowProc would only destroy this window and leave the app running.
        if (m_callbacks.commandReceived)
            m_callbacks.commandReceived(u"quit"_s);
        return 0;
    case WM_DEVICECHANGE:
        return m_callbacks.deviceChange ? m_callbacks.deviceChange(wParam, lParam) : TRUE;
    case WM_POWERBROADCAST:
        if (m_callbacks.drawingMessage)
            m_callbacks.drawingMessage(msg, wParam);
        if (wParam == PBT_APMRESUMEAUTOMATIC && m_callbacks.resumed)
            m_callbacks.resumed(); // whether or not someone is at the keyboard
        return TRUE;
    case WM_FONTCHANGE:
        if (m_callbacks.drawingMessage)
            m_callbacks.drawingMessage(msg, wParam);
        return 0;
    case WM_CLIPBOARDUPDATE:
        if (m_clipboardWatched && m_callbacks.clipboardChanged)
            m_callbacks.clipboardChanged();
        return 0;
    case WM_HOTKEY: // posted when the keys were pressed
        // Those registered here work once a press, however long held (the keys of
        // a preview, App::holdPreviewKeys, are not among them: some repeat).
        if (m_hotkeys.contains(static_cast<int>(wParam))
            && !m_hotkeyPresses.press(HIWORD(lParam), static_cast<std::uint32_t>(::GetMessageTime())))
            return 0;
        plainkeys::maskShiftTap(lParam);
        if (m_callbacks.hotkeyPressed)
            m_callbacks.hotkeyPressed(static_cast<int>(wParam), static_cast<std::uint32_t>(::GetMessageTime()));
        return 0;
    case WM_COPYDATA: {
        const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
        if (!data || data->dwData != kCopyDataTag || !data->lpData || data->cbData < sizeof(wchar_t))
            return FALSE;
        const auto chars = static_cast<qsizetype>(data->cbData / sizeof(wchar_t));
        QString command = QString::fromWCharArray(static_cast<const wchar_t*>(data->lpData), chars);
        while (command.endsWith(QChar(0)))
            command.chop(1);
        if (m_callbacks.commandReceived)
            m_callbacks.commandReceived(command);
        return TRUE;
    }
    default:
        return ::DefWindowProcW(m_hwnd, msg, wParam, lParam);
    }
}

} // namespace ws
