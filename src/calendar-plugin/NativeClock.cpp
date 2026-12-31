// Windows XAML diagnostics extension for the shell's own clock. This module
// runs on the taskbar thread, without loading WinShun, Qt or any other DLL
// from the plugin. Only the existing date/time text blocks are styled.
#include "NativeFace.h"
#include <atomic>
#include <string_view>
#include <thread>
#include <vector>

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace {
struct ClockSite : winrt::implements<ClockSite, IObjectWithSite, IVisualTreeServiceCallback2, winrt::non_agile> {
    winrt::com_ptr<IUnknown> site;
    winrt::com_ptr<IXamlDiagnostics> diagnostics;
    winrt::com_ptr<IVisualTreeService> tree;
    DWORD taskbarThread {};
    HWND window {}, client {};
    ULONGLONG received {};
    ULONGLONG hoverUntil {};
    winrt::weak_ref<ToolTip> pendingTip;
    link::Face face {};
    std::vector<std::unique_ptr<NativeFace>> clocks;
    std::atomic<HRESULT> subscription {E_PENDING};
    link::SubscriptionRetry retry;
    HRESULT lookup = S_OK;
    InstanceHandle pendingTime {};
    int lookupRetries {};
    ULONGLONG nextLookup {};

    void subscribe()
    {
        // Advise calls back on this thread. Never wait here or race a cleared tree.
        subscription = E_PENDING;
        const auto hr = protect([&] {
            std::thread([self = get_strong(), service = tree]() noexcept {
                try {
                    winrt::init_apartment(winrt::apartment_type::multi_threaded);
                    const auto result = service->AdviseVisualTreeChange(self.get());
                    winrt::uninit_apartment();
                    self->subscription = result;
                } catch (...) {
                    self->subscription = winrt::to_hresult();
                }
            }).detach();
        });
        if (FAILED(hr))
            subscription = hr;
    }

    void reset()
    {
        if (window) {
            KillTimer(window, 1);
            KillTimer(window, 2);
        }
        hoverUntil = 0;
        pendingTip = nullptr;
        client = nullptr;
        for (auto& clock : clocks)
            clock->clear();
    }

    void update()
    {
        if (!client)
            return;
        if (!link::named(client, link::sender) || GetTickCount64() - received > 70000) {
            reset();
            return;
        }
        const auto now = GetTickCount64();
        if (clocks.empty() && tree && retry.due(subscription.load(), now))
            subscribe();
        if (pendingTime && now >= nextLookup && lookupRetries < 3) {
            ++lookupRetries;
            findTime(pendingTime);
        }
        link::NativeResult result(subscription.load(), lookup);
        for (auto& clock : clocks) {
            bool applied = false;
            auto hr = protect([&] { applied = clock->apply(client, face); });
            if (!applied)
                clock->clear();
            result.applied(applied, hr);
        }
        PostMessageW(client, link::status, result.packed(), result.active ? S_OK : result.code);
    }

    static LRESULT CALLBACK receive(HWND w, UINT msg, WPARAM wp, LPARAM lp)
    {
        if (msg == WM_NCCREATE)
            SetWindowLongPtrW(
                w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
        const auto self = reinterpret_cast<ClockSite*>(GetWindowLongPtrW(w, GWLP_USERDATA));
        if (!self)
            return DefWindowProcW(w, msg, wp, lp);
        if (msg == WM_COPYDATA) {
            const auto packet = reinterpret_cast<const COPYDATASTRUCT*>(lp);
            const auto from = reinterpret_cast<HWND>(wp);
            if (!packet || packet->dwData != link::format || !link::named(from, link::sender))
                return FALSE;
            if (!packet->cbData && from == self->client) {
                protect([&] { self->reset(); });
                return TRUE;
            }
            if (packet->cbData != sizeof(link::Face) || !packet->lpData)
                return FALSE;
            link::Face incoming;
            memcpy(&incoming, packet->lpData, sizeof(incoming));
            if (!incoming.valid())
                return FALSE;
            if (!self->client && !SetTimer(w, 1, 15000, nullptr))
                return FALSE;
            if (self->client != from)
                self->retry = {};
            self->received = GetTickCount64();
            self->client = from;
            self->face = incoming;
            PostMessageW(w, refresh, 0, 0);
            return TRUE;
        }
        if (msg == inspectTips || (msg == WM_TIMER && wp == 2)) {
            // Some builds report a ToolTip in the visual tree before its
            // popup is attached. Retry briefly only while over the clock.
            const auto now = GetTickCount64();
            if (msg == inspectTips && wp && self->client) {
                self->hoverUntil = now + 800;
                SetTimer(w, 2, 100, nullptr);
            }
            bool hovering = false;
            bool closed = false;
            for (auto& clock : self->clocks) {
                if (!clock->input->hovering)
                    continue;
                hovering = true;
                protect([&] {
                    clock->updateOuterTooltip(true);
                    if (clock->closeFlyout(self->pendingTip.get()))
                        closed = true;
                    else
                        clock->closeFlyout();
                });
            }
            self->pendingTip = nullptr;
            if (!hovering || closed || now >= self->hoverUntil)
                KillTimer(w, 2);
            return 0;
        }
        if (msg == WM_TIMER && wp == 1) {
            if (self->client && (!link::named(self->client, link::sender) || GetTickCount64() - self->received > 70000))
                protect([&] { self->reset(); });
            return 0;
        }
        if (msg == refresh) {
            protect([&] { self->update(); });
            return 0;
        }
        return DefWindowProcW(w, msg, wp, lp);
    }

    HRESULT STDMETHODCALLTYPE SetSite(IUnknown* value) noexcept override
    {
        return protect([&] {
            if (!value) {
                if (GetCurrentThreadId() == taskbarThread) {
                    reset();
                    clocks.clear();
                    pendingTime = 0;
                    lookup = S_OK;
                    retry = {};
                    if (window)
                        DestroyWindow(window);
                    window = nullptr;
                }
                if (tree)
                    tree->UnadviseVisualTreeChange(this);
                tree = nullptr;
                diagnostics = nullptr;
                site = nullptr;
                return;
            }
            DWORD pid {};
            taskbarThread = GetWindowThreadProcessId(FindWindowW(L"Shell_TrayWnd", nullptr), &pid);
            if (GetCurrentProcessId() != pid || taskbarThread != GetCurrentThreadId() || window)
                return;
            site.copy_from(value);
            diagnostics = site.as<IXamlDiagnostics>();
            tree = site.as<IVisualTreeService>();
            WNDCLASSW wc {};
            wc.hInstance = reinterpret_cast<HINSTANCE>(&__ImageBase);
            wc.lpfnWndProc = receive;
            wc.lpszClassName = link::receiver;
            if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
                return;
            window = CreateWindowExW(0, link::receiver, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, this);
            if (!window)
                return;
            subscribe();
        });
    }

    HRESULT STDMETHODCALLTYPE GetSite(REFIID iid, void** out) noexcept override
    {
        return site ? HRESULT(site.as(iid, out)) : E_FAIL;
    }

    // An Add can precede attachment to DateTimeIconContent. Revisit only a
    // named time block, with a small budget and never after its Remove.
    void findTime(InstanceHandle id)
    {
        bool found = false;
        lookup = protect([&] { found = remember(id); });
        pendingTime = found ? 0 : id;
        nextLookup = GetTickCount64() + 500;
    }

    bool remember(InstanceHandle id)
    {
        for (const auto& existing : clocks) {
            if (existing->handle == id)
                return true;
        }
        winrt::com_ptr<::IInspectable> object;
        winrt::check_hresult(diagnostics->GetIInspectableFromHandle(id, object.put()));
        auto time = object.try_as<TextBlock>();
        if (!time || time.Name() != L"TimeInnerTextBlock")
            return false;
        for (const auto& existing : clocks) {
            if (existing->time.get() == time)
                return true;
        }
        auto panel = x::Media::VisualTreeHelper::GetParent(time).try_as<x::Controls::Panel>();
        TextBlock date {nullptr};
        if (panel) {
            for (auto child : panel.Children()) {
                auto text = child.try_as<TextBlock>();
                if (text && text.Name() == L"DateInnerTextBlock")
                    date = text;
            }
        }
        auto parent = x::Media::VisualTreeHelper::GetParent(time).try_as<FrameworkElement>();
        for (int i = 0; i < 6 && parent; ++i) {
            if (winrt::get_class_name(parent) == L"SystemTray.DateTimeIconContent") {
                auto clock = std::make_unique<NativeFace>();
                clock->sink = window;
                clock->handle = id;
                clock->time = time;
                if (date)
                    clock->date = date;
                clock->surface = parent;
                protect([&] {
                    auto ancestor = parent;
                    for (int depth = 0; depth < 10; ++depth) {
                        ancestor = x::Media::VisualTreeHelper::GetParent(ancestor).try_as<FrameworkElement>();
                        if (!ancestor)
                            break;
                        const auto type = winrt::get_class_name(ancestor);
                        if (type == L"SystemTray.IconView" && !clock->icon.get())
                            clock->icon = ancestor;
                        else if (type == L"SystemTray.NotificationCenterButton" || type == L"SystemTray.OmniButton") {
                            clock->button = ancestor;
                            break;
                        } else if (type == L"SystemTray.SystemTrayFrame" || type == L"Taskbar.TaskbarFrame")
                            break;
                    }
                });
                clocks.push_back(std::move(clock));
                PostMessageW(window, refresh, 0, 0);
                return true;
            }
            parent = x::Media::VisualTreeHelper::GetParent(parent).try_as<FrameworkElement>();
        }
        return false;
    }

    HRESULT STDMETHODCALLTYPE OnVisualTreeChange(
        ParentChildRelation, VisualElement element, VisualMutationType change) noexcept override
    {
        protect([&] {
            if (GetCurrentThreadId() != taskbarThread || !window)
                return;
            if (change == Remove) {
                if (pendingTime == element.Handle) {
                    pendingTime = 0;
                    lookup = S_OK;
                }
                std::erase_if(clocks, [&](const auto& item) { return item->handle == element.Handle; });
            } else if (client && change == Add && element.Type
                && std::wstring_view(element.Type) == L"Windows.UI.Xaml.Controls.ToolTip") {
                PostMessageW(window, inspectTips, 0, 0);
                winrt::com_ptr<::IInspectable> object;
                if (SUCCEEDED(diagnostics->GetIInspectableFromHandle(element.Handle, object.put())) && object)
                    pendingTip = object.try_as<ToolTip>();
            } else if (change == Add && element.Name && std::wstring_view(element.Name) == L"TimeInnerTextBlock") {
                lookupRetries = 0;
                findTime(element.Handle);
            } else if (change == Add && client && element.Type
                && std::wstring_view(element.Type) == L"Windows.UI.Xaml.Controls.TextBlock"
                && (!element.Name || !*element.Name))
                remember(element.Handle);
        });
        SysFreeString(element.SrcInfo.FileName);
        SysFreeString(element.SrcInfo.Hash);
        SysFreeString(element.Type);
        SysFreeString(element.Name);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnElementStateChanged(InstanceHandle, VisualElementState, LPCWSTR) noexcept override
    {
        return S_OK;
    }
};

struct Factory : winrt::implements<Factory, IClassFactory> {
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID iid, void** out) noexcept override
    {
        if (outer)
            return CLASS_E_NOAGGREGATION;
        *out = nullptr;
        HRESULT result = E_FAIL;
        auto hr = protect([&] { result = winrt::make<ClockSite>().as(iid, out); });
        return FAILED(hr) ? hr : result;
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL) noexcept override { return S_OK; }
};
} // namespace

_Use_decl_annotations_ STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, LPVOID* out)
{
    *out = nullptr;
    if (clsid != link::clockClass)
        return CLASS_E_CLASSNOTAVAILABLE;
    HRESULT result = E_FAIL;
    auto hr = protect([&] { result = winrt::make<Factory>().as(iid, out); });
    return FAILED(hr) ? hr : result;
}
STDAPI DllCanUnloadNow()
{
    return S_FALSE;
}
