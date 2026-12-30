#include "NativeFace.h"
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <windows.ui.xaml.hosting.desktopwindowxamlsource.h>
#include <cstdio>
int main()
{
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    try {
        auto mgr = x::Hosting::WindowsXamlManager::InitializeForCurrentThread();
        WNDCLASSW wc {};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = DefWindowProcW;
        wc.lpszClassName = link::sender;
        RegisterClassW(&wc);
        auto host = CreateWindowExW(0, link::sender, L"Calendar input test 920", WS_OVERLAPPEDWINDOW, 450, 240, 450,
            255, nullptr, nullptr, wc.hInstance, nullptr);
        x::Hosting::DesktopWindowXamlSource src;
        auto native = src.as<IDesktopWindowXamlSourceNative>();
        winrt::check_hresult(native->AttachToWindow(host));
        HWND pane {};
        native->get_WindowHandle(&pane);
        SetWindowPos(pane, nullptr, 0, 0, 420, 190, SWP_SHOWWINDOW);
        x::Controls::Grid outer;
        x::Controls::StackPanel parent;
        outer.Children().Append(parent);
        int system = 0, custom = 0;
        outer.Tapped([&](auto const&, auto const&) { system++; });
        outer.RightTapped([&](auto const&, auto const&) { system++; });
        TextBlock time, date;
        time.FontSize(32);
        date.FontSize(24);
        time.Text(L"08:00");
        date.Text(L"12/30");
        parent.Background(x::Media::SolidColorBrush({255, 35, 40, 45}));
        time.Foreground(x::Media::SolidColorBrush({255, 255, 255, 255}));
        date.Foreground(time.Foreground());
        parent.Children().Append(time);
        parent.Children().Append(date);
        src.Content(outer);
        NativeFace test;
        test.time = time;
        test.date = date;
        test.surface = parent;
        link::Face face {L"10:10", L"12/30", 0, 0};
        ShowWindow(host, SW_SHOW);
        auto end = GetTickCount64() + 60000;
        while (GetTickCount64() < end && IsWindow(host)) {
            MSG m;
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
                if (m.hwnd == host && m.message == link::clicked) {
                    custom++;
                    end = GetTickCount64() + 450;
                }
                TranslateMessage(&m);
                DispatchMessageW(&m);
            }
            if (!test.board && !test.apply(host, face))
                return 4;
            Sleep(10);
        }
        printf("WinShun=%d Windows=%d\n", custom, system);
        test.clear();
        src.Close();
        DestroyWindow(host);
        return custom == 1 && !system ? 0 : 5;
    } catch (winrt::hresult_error const& e) {
        wprintf(L"HR %08x %ls\n", unsigned(e.code()), e.message().c_str());
        return 8;
    }
}
