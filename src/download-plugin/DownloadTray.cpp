#include "DownloadTray.h"

#include <QCoreApplication>
#include <QFile>
#include <shellapi.h>
#include <windowsx.h>
#include <utility>

using namespace Qt::StringLiterals;

namespace downloads {
namespace {
constexpr wchar_t className[] = L"WinShunDownloadTray";
constexpr UINT callback = WM_APP + 1;
constexpr UINT iconId = 1;

NOTIFYICONDATAW identity(HWND window)
{
    NOTIFYICONDATAW data {sizeof data};
    data.hWnd = window;
    data.uID = iconId;
    return data;
}

HICON loadIcon()
{
    // Use the extension's Phosphor download icon, distinct from the launcher.
    QFile file(QCoreApplication::applicationDirPath() + u"/browser/icon32.png"_s);
    if (!file.open(QIODevice::ReadOnly))
        return nullptr;
    auto png = file.readAll();
    return CreateIconFromResourceEx(reinterpret_cast<PBYTE>(png.data()), DWORD(png.size()),
                                    TRUE, 0x30000, 32, 32, LR_DEFAULTCOLOR);
}
} // namespace

DownloadTray::DownloadTray()
{
    retry.setSingleShot(true);
    QObject::connect(&retry, &QTimer::timeout, [this] { publish(); });
}

DownloadTray::~DownloadTray()
{
    hide();
    if (window)
        DestroyWindow(window);
    if (icon)
        DestroyIcon(icon);
}

void DownloadTray::hide()
{
    if (model.tooltip.isEmpty())
        return;
    retry.stop();
    if (menuOpen)
        EndMenu();
    if (registered) {
        auto data = identity(window);
        Shell_NotifyIconW(NIM_DELETE, &data);
        registered = false;
    }
    if (window)
        SetWindowTextW(window, L"");
    model = {};
}

void DownloadTray::display(Model next)
{
    const bool changed = next.tooltip != model.tooltip;
    model = std::move(next);
    if ((registered && changed) || (!registered && !retry.isActive()))
        publish();
}

void DownloadTray::publish()
{
    if (model.tooltip.isEmpty())
        return;
    if (!window) {
        WNDCLASSW wc {};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = handle;
        wc.lpszClassName = className;
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return;
        // A message-only window misses Explorer's TaskbarCreated broadcast.
        taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
        window = CreateWindowExW(WS_EX_TOOLWINDOW, className, L"", WS_POPUP,
            0, 0, 0, 0, nullptr, nullptr, wc.hInstance, this);
        if (!window)
            return;
    }
    if (!icon)
        icon = loadIcon();
    auto data = identity(window);
    data.uFlags = NIF_TIP | NIF_SHOWTIP;
    const auto tip = model.tooltip.left(std::size(data.szTip) - 1);
    data.szTip[tip.toWCharArray(data.szTip)] = 0;
    if (registered && !Shell_NotifyIconW(NIM_MODIFY, &data))
        registered = false;
    if (!registered) {
        data.uFlags |= NIF_ICON | NIF_MESSAGE;
        data.hIcon = icon;
        data.uCallbackMessage = callback;
        // A DPI change can also send TaskbarCreated with the old icon intact.
        if (!icon || (!Shell_NotifyIconW(NIM_ADD, &data) && !Shell_NotifyIconW(NIM_MODIFY, &data))) {
            retry.start(2000);
            return;
        }
        data.uVersion = NOTIFYICON_VERSION_4;
        if (!Shell_NotifyIconW(NIM_SETVERSION, &data)) {
            Shell_NotifyIconW(NIM_DELETE, &data);
            retry.start(2000);
            return;
        }
        registered = true;
    }
    retry.stop();
    SetWindowTextW(window, data.szTip);
}

void DownloadTray::menu(POINT anchor)
{
    if (menuOpen)
        return;
    const HMENU items = CreatePopupMenu();
    if (!items)
        return;
    const auto bulk = model.resume ? ResumeAll : PauseAll;
    AppendMenuW(items, MF_STRING, Manage, qUtf16Printable(model.manage));
    AppendMenuW(items, MF_STRING, History, qUtf16Printable(model.history));
    AppendMenuW(items, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(items, MF_STRING, bulk, qUtf16Printable(model.bulk));
    if (anchor.x == -1 && anchor.y == -1)
        GetCursorPos(&anchor);
    menuOpen = true;
    SetForegroundWindow(window);
    const int command = TrackPopupMenuEx(items, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON |
        TPM_WORKAREA | TPM_RIGHTALIGN | TPM_BOTTOMALIGN, anchor.x, anchor.y, window, nullptr);
    PostMessageW(window, WM_NULL, 0, 0);
    DestroyMenu(items);
    menuOpen = false;
    if (registered && clicked && (command == Manage || command == History || command == bulk))
        clicked(Action(command));
}

LRESULT CALLBACK DownloadTray::handle(HWND hwnd, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_NCCREATE)
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    auto* self = reinterpret_cast<DownloadTray*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self && message && message == self->taskbarCreated && !self->model.tooltip.isEmpty()) {
        self->registered = false;
        self->retry.start(100);
        return 0;
    }
    if (self && message == callback && self->registered && HIWORD(l) == iconId) {
        switch (LOWORD(l)) {
        case NIN_SELECT:
        case NIN_KEYSELECT:
            if (self->clicked)
                self->clicked(Toggle);
            break;
        case WM_CONTEXTMENU:
            self->menu({GET_X_LPARAM(w), GET_Y_LPARAM(w)});
            break;
        }
        return 0;
    }
    if (message == WM_CLOSE)
        return 0;
    return DefWindowProcW(hwnd, message, w, l);
}

} // namespace downloads
