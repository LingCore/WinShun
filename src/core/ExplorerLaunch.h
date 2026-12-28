#pragma once

#include <ole2.h>
#include <exdisp.h>
#include <shldisp.h>
#include <shlguid.h>
#include <shlobj.h>
#include <wrl/client.h>

#include <string>

namespace ws::explorer {

using Microsoft::WRL::ComPtr;

// Owner of a BSTR.
class Bstr {
public:
    Bstr() = default;
    explicit Bstr(const wchar_t* s)
        : m_p(s ? ::SysAllocString(s) : nullptr)
    {
    }
    Bstr(const Bstr&) = delete;
    Bstr& operator=(const Bstr&) = delete;
    ~Bstr() { ::SysFreeString(m_p); }
    operator BSTR() const noexcept { return m_p; }
    BSTR* out() noexcept { return &m_p; }

private:
    BSTR m_p = nullptr;
};

// The Application object of an Explorer window: its shell view -> the view's
// background -> Application. Null for a window without a folder view.
inline ComPtr<IShellDispatch2> applicationOf(IDispatch* window)
{
    ComPtr<IServiceProvider> services;
    ComPtr<IShellBrowser> browser;
    ComPtr<IShellView> view;
    ComPtr<IDispatch> background;
    ComPtr<IShellFolderViewDual> folderView;
    ComPtr<IDispatch> application;
    ComPtr<IShellDispatch2> shell;
    if (FAILED(window->QueryInterface(IID_PPV_ARGS(&services)))
        || FAILED(services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser)))
        || FAILED(browser->QueryActiveShellView(&view))
        || FAILED(view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&background)))
        || FAILED(background.As(&folderView)) || FAILED(folderView->get_Application(&application))
        || FAILED(application.As(&shell)))
        return nullptr;
    return shell;
}

// Explorer's own Application object: the desktop's, else any folder
// window's. An Explorer that has run for long can drop its desktop from
// ShellWindows while its folder windows stay (see pitfalls). Null when
// there is no Explorer window at all.
inline ComPtr<IShellDispatch2> explorerApplication()
{
    ComPtr<IShellWindows> windows;
    if (FAILED(::CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows))))
        return nullptr;
    VARIANT desktop {};
    desktop.vt = VT_I4;
    desktop.lVal = CSIDL_DESKTOP;
    VARIANT none {};
    long hwnd = 0;
    ComPtr<IDispatch> found;
    if (windows->FindWindowSW(&desktop, &none, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &found) == S_OK && found)
        if (ComPtr<IShellDispatch2> shell = applicationOf(found.Get()))
            return shell;
    long count = 0;
    if (FAILED(windows->get_Count(&count)))
        return nullptr;
    for (long i = 0; i < count; ++i) {
        VARIANT index {};
        index.vt = VT_I4;
        index.lVal = i;
        ComPtr<IDispatch> window;
        if (windows->Item(index, &window) == S_OK && window)
            if (ComPtr<IShellDispatch2> shell = applicationOf(window.Get()))
                return shell;
    }
    return nullptr;
}

// Launch through the desktop shell, as opening an item in Explorer does.
// Besides keeping normal rights when we are elevated, this gives apps the
// shell as their caller (Foxit warns about an unsigned direct caller, #64).
// This preserves the shell's file associations and security checks.
inline HRESULT execute(const std::wstring& file, const std::wstring& args, const std::wstring& dir)
{
    const ComPtr<IShellDispatch2> shell = explorerApplication();
    if (!shell)
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

    const Bstr target(file.c_str());
    const Bstr arguments(args.empty() ? nullptr : args.c_str());
    const Bstr directory(dir.empty() ? nullptr : dir.c_str());
    VARIANT parameters {};
    if (arguments) {
        parameters.vt = VT_BSTR;
        parameters.bstrVal = arguments; // still owned by `arguments`
    }
    VARIANT workDir {};
    if (directory) {
        workDir.vt = VT_BSTR;
        workDir.bstrVal = directory; // still owned by `directory`
    }
    VARIANT verb {};
    VARIANT show {};
    show.vt = VT_I4;
    show.lVal = SW_SHOWNORMAL;
    return shell->ShellExecute(target, parameters, workDir, verb, show);
}

} // namespace ws::explorer
