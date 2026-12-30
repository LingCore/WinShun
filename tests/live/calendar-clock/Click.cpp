#include "NativeFace.h"
#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <windows.ui.xaml.hosting.desktopwindowxamlsource.h>
#include <cstdio>
#include <string_view>

int main(int argc, char** argv)
{
    const std::string_view mode = argc > 1 ? argv[1] : "Tap";
    const bool twice = mode == "Twice", drag = mode == "Drag";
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
        bool correct = !drag;
        auto end = GetTickCount64() + 60000;
        if (drag) {
            parent.PointerReleased([&](auto const&, auto const&) {
                correct = true;
                end = GetTickCount64() + 600;
            });
        }
        outer.Tapped([&](auto const&, auto const&) { system++; });
        outer.DoubleTapped([&](auto const&, auto const&) { system++; });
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
        const bool adjacent = mode == "Adjacent";
        if (mode == "Popup" || mode == "Open" || mode == "Flyout" || adjacent) {
            test.sink = host;
            x::Controls::Grid bell;
            if (adjacent)
                outer.Children().Append(bell);
            for (int i = 0; i < 30; ++i) {
                MSG m;
                while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&m);
                    DispatchMessageW(&m);
                }
                Sleep(10);
            }
            using Tips = x::Controls::ToolTipService;
            auto visible = [&](int stage) {
                x::Controls::ToolTip tip;
                tip.Content(winrt::box_value(L"Wednesday, December 30, 2026"));
                const bool separate = mode == "Flyout" || adjacent;
                Tips::SetToolTip(parent, separate ? x::Controls::ToolTip() : tip);
                if (separate)
                    Tips::SetToolTip(outer, tip);
                if (stage && !test.apply(host, face))
                    throw winrt::hresult_error(E_FAIL);
                if (stage == 2)
                    test.clear();
                // Exercise a retained visual and the standard ToolTip.Opened path separately.
                x::Controls::Primitives::Popup popup;
                if (mode == "Popup") {
                    popup.XamlRoot(parent.XamlRoot());
                    popup.Child(tip);
                    popup.IsOpen(true);
                } else {
                    if (adjacent)
                        tip.PlacementTarget(bell);
                    else
                        tip.PlacementTarget(parent);
                    if (!tip.XamlRoot())
                        tip.XamlRoot(parent.XamlRoot());
                    tip.IsOpen(true);
                    if (separate && stage == 1) {
                        test.input->hovering = true;
                        PostMessageW(host, refresh, 0, 0);
                    }
                }
                const auto until = GetTickCount64() + 750;
                while (GetTickCount64() < until) {
                    MSG m;
                    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
                        if (m.hwnd == host && m.message == refresh && stage == 1) {
                            test.apply(host, face);
                            test.closeFlyout();
                        }
                        TranslateMessage(&m);
                        DispatchMessageW(&m);
                    }
                    Sleep(10);
                }
                const bool shown = (popup.IsOpen() || tip.IsOpen()) && tip.Visibility() == x::Visibility::Visible
                    && tip.ActualWidth() > 0 && tip.ActualHeight() > 0;
                if (stage == 1 && !adjacent && tip.IsOpen())
                    correct = false;
                tip.IsOpen(false);
                popup.IsOpen(false);
                popup.Child(nullptr);
                return shown;
            };
            const bool before = visible(0);
            const bool during = visible(1);
            const bool after = visible(2);
            printf("popup before=%d during=%d after=%d\n", before, during, after);
            src.Close();
            DestroyWindow(host);
            return before && (during == adjacent) && after && correct ? 0 : 7;
        }
        if (mode == "Tooltip") {
            test.sink = host;
            outer.UpdateLayout();
            using Tips = x::Controls::ToolTipService;
            auto initial = winrt::box_value(L"Clock");
            auto latest = winrt::box_value(L"New time");
            auto neighbor = winrt::box_value(L"Other");
            Tips::SetToolTip(outer, neighbor);
            Tips::SetToolTip(parent, initial);
            if (!test.apply(host, face))
                return 4;
            const bool hidden = !Tips::GetToolTip(parent);
            Tips::SetToolTip(parent, latest);
            const bool updated = test.apply(host, face) && !Tips::GetToolTip(parent);
            const bool isolated = Tips::GetToolTip(outer) == neighbor;
            test.clear();
            const bool restored = Tips::GetToolTip(parent) == latest;
            Tips::SetToolTip(parent, nullptr);
            test.icon = outer;
            const bool wrapper = test.apply(host, face) && !Tips::GetToolTip(outer);
            test.clear();
            const bool reset = Tips::GetToolTip(outer) == neighbor;
            printf("hidden=%d updated=%d isolated=%d restored=%d wrapper=%d reset=%d\n", hidden, updated, isolated,
                restored, wrapper, reset);
            src.Close();
            DestroyWindow(host);
            return hidden && updated && isolated && restored && wrapper && reset ? 0 : 6;
        }
        while (GetTickCount64() < end && IsWindow(host)) {
            MSG m;
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
                if (m.hwnd == host && m.message == link::clicked) {
                    auto expected = mode == "Right" ? link::Gesture::Context
                        : custom                    ? link::Gesture::DoubleTap
                                                    : link::Gesture::Tap;
                    correct &= static_cast<link::Gesture>(m.wParam) == expected;
                    custom++;
                    end = GetTickCount64() + GetDoubleClickTime() + 100;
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
        return correct && custom == (drag ? 0 : twice ? 2 : 1) && !system ? 0 : 5;
    } catch (winrt::hresult_error const& e) {
        wprintf(L"HR %08x %ls\n", unsigned(e.code()), e.message().c_str());
        return 8;
    }
}
