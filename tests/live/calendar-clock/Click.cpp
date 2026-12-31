#include "NativeFace.h"
#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>
#include <winrt/Windows.UI.Xaml.Documents.h>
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
        if (mode == "CenterAlign") {
            test.sink = host;
            x::Controls::StackPanel inner;
            outer.Children().Clear();
            outer.Children().Append(parent);
            parent.Children().Clear();
            parent.Children().Append(inner);
            inner.Children().Append(time);
            inner.Children().Append(date);
            inner.HorizontalAlignment(x::HorizontalAlignment::Right);
            time.HorizontalAlignment(x::HorizontalAlignment::Right);
            date.HorizontalAlignment(x::HorizontalAlignment::Right);
            time.TextAlignment(x::TextAlignment::Right);
            date.TextAlignment(x::TextAlignment::Right);
            for (int i = 0; i < 10; ++i) {
                MSG m;
                while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&m);
                    DispatchMessageW(&m);
                }
                Sleep(10);
            }
            outer.UpdateLayout();

            link::Face defaultFace {L"15:31", L"12/31 \u5468\u56db", 0, 0, 0};
            if (!test.apply(host, defaultFace))
                return 16;
            outer.UpdateLayout();
            const bool keptDefault = time.TextAlignment() == x::TextAlignment::Right
                && date.TextAlignment() == x::TextAlignment::Right
                && time.HorizontalAlignment() == x::HorizontalAlignment::Right
                && inner.HorizontalAlignment() == x::HorizontalAlignment::Right;

            link::Face centerFace {L"15:31", L"12/31 \u5468\u56db", 0, 0, 1};
            if (!test.apply(host, centerFace))
                return 17;
            outer.UpdateLayout();
            const bool centered = time.TextAlignment() == x::TextAlignment::Center
                && date.TextAlignment() == x::TextAlignment::Center
                && time.HorizontalAlignment() == x::HorizontalAlignment::Center
                && date.HorizontalAlignment() == x::HorizontalAlignment::Center
                && inner.HorizontalAlignment() == x::HorizontalAlignment::Center;

            if (!test.apply(host, defaultFace))
                return 18;
            outer.UpdateLayout();
            const bool restoredByDefault = time.TextAlignment() == x::TextAlignment::Right
                && date.TextAlignment() == x::TextAlignment::Right
                && time.HorizontalAlignment() == x::HorizontalAlignment::Right
                && inner.HorizontalAlignment() == x::HorizontalAlignment::Right;

            test.clear();
            outer.UpdateLayout();
            const bool restoredByClear = time.TextAlignment() == x::TextAlignment::Right
                && inner.HorizontalAlignment() == x::HorizontalAlignment::Right
                && time.Text() == L"08:00";
            printf("centerAlign keptDefault=%d centered=%d restoredByDefault=%d restoredByClear=%d\n",
                keptDefault, centered, restoredByDefault, restoredByClear);
            src.Close();
            DestroyWindow(host);
            return keptDefault && centered && restoredByDefault && restoredByClear ? 0 : 19;
        }
        if (mode == "Vertical") {
            test.sink = host;
            SetWindowPos(host, nullptr, 450, 240, 88, 320, SWP_NOZORDER);
            SetWindowPos(pane, nullptr, 0, 0, 60, 260, SWP_SHOWWINDOW);
            parent.Height(36); // simulate a fixed-height taskbar clock container
            time.FontSize(12);
            date.FontSize(12);
            for (int i = 0; i < 20; ++i) {
                MSG m;
                while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&m);
                    DispatchMessageW(&m);
                }
                Sleep(10);
            }
            outer.UpdateLayout();
            const auto rootSize = parent.XamlRoot().Size();
            link::Face verticalFace {L"09:47", L"12/31 \u5468\u56db", 0, 0};
            if (!test.apply(host, verticalFace))
                return 13;
            outer.UpdateLayout();
            const double width = date.ActualWidth();
            const double height = date.ActualHeight();
            const double parentHeight = parent.ActualHeight();
            const bool wrapped = date.TextWrapping() == x::TextWrapping::Wrap;
            const bool centered = date.TextAlignment() == x::TextAlignment::Center;
            const bool fitsWidth = width <= rootSize.Width - 6.0 && width > 0;
            // Two wrapped lines at 12pt take noticeably more height than one (~16px vs ~32px),
            // and the container must expand past its original 36px fixed height to avoid clipping.
            const bool multiLine = height >= 26.0;
            const bool expandedContainer = parentHeight > 45.0;
            test.clear();
            outer.UpdateLayout();
            const bool restoredWrap = date.TextWrapping() == x::TextWrapping::NoWrap;
            const bool restoredText = date.Text() == L"12/30";
            const bool restoredHeight = parent.Height() == 36.0;
            printf("vertical root=%.0fx%.0f date=%.1fx%.1f parentH=%.1f wrapped=%d centered=%d fits=%d multi=%d expanded=%d restoredWrap=%d restoredText=%d restoredH=%d\n",
                rootSize.Width, rootSize.Height, width, height, parentHeight, wrapped, centered, fitsWidth, multiLine,
                expandedContainer, restoredWrap, restoredText, restoredHeight);
            src.Close();
            DestroyWindow(host);
            return wrapped && centered && fitsWidth && multiLine && expandedContainer && restoredWrap && restoredText
                    && restoredHeight
                ? 0
                : 14;
        }
        if (mode == "TimeOnly") {
            test.sink = host;
            test.date = nullptr;
            outer.UpdateLayout();
            link::Face oneLine {L"08:38:21", L"12/31", 0, 0};
            const bool applied = test.apply(host, oneLine);
            const bool updated = applied && time.Text() == L"08:38:21";
            test.clear();
            const bool restored = time.Text() == L"08:00";
            printf("timeOnly applied=%d updated=%d restored=%d\n", applied, updated, restored);
            src.Close();
            DestroyWindow(host);
            return applied && updated && restored ? 0 : 15;
        }
        if (mode == "SingleLine") {
            test.sink = host;
            outer.UpdateLayout();
            link::Face oneLine {L"12:34:56", L"", 0, 0};
            if (!test.apply(host, oneLine))
                return 9;
            const bool collapsedFirst = date.Visibility() == x::Visibility::Collapsed;
            const bool tabular = x::Documents::Typography::GetNumeralAlignment(time) == x::FontNumeralAlignment::Tabular;
            // Simulate Explorer forcing DateInnerTextBlock back to Visible on a tick.
            date.Visibility(x::Visibility::Visible);
            const bool reapplied = test.apply(host, oneLine) && date.Visibility() == x::Visibility::Collapsed;
            test.clear();
            const bool restoredVis = date.Visibility() == x::Visibility::Visible;
            const bool restoredText = time.Text() == L"08:00";
            const bool restoredNum = x::Documents::Typography::GetNumeralAlignment(time) == x::FontNumeralAlignment::Normal;
            printf("collapsedFirst=%d tabular=%d reapplied=%d restoredVis=%d restoredText=%d restoredNum=%d\n",
                collapsedFirst, tabular, reapplied, restoredVis, restoredText, restoredNum);
            src.Close();
            DestroyWindow(host);
            return collapsedFirst && tabular && reapplied && restoredVis && restoredText && restoredNum ? 0 : 10;
        }
        if (mode == "OuterTip") {
            test.sink = host;
            test.button = outer;
            x::Controls::Grid bell;
            outer.Children().Append(bell);
            // Attach ToolTip directly to outer button (as Windows 11 NotificationCenterButton does),
            // leaving parent/icon without a local ToolTip.
            outer.UpdateLayout();
            using Tips = x::Controls::ToolTipService;
            x::Controls::ToolTip outerTip;
            outerTip.Content(winrt::box_value(L"Wednesday, December 30, 2026"));
            Tips::SetToolTip(outer, outerTip);
            auto checkOpen = [&](bool hoverClock) {
                test.setHovering(hoverClock);
                outerTip.PlacementTarget(outer);
                if (!outerTip.XamlRoot())
                    outerTip.XamlRoot(parent.XamlRoot());
                outerTip.IsOpen(true);
                for (int i = 0; i < 15; ++i) {
                    MSG m;
                    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
                        if (m.hwnd == host && m.message == refresh)
                            test.apply(host, face);
                        TranslateMessage(&m);
                        DispatchMessageW(&m);
                    }
                    Sleep(10);
                }
                const bool visible = outerTip.IsOpen() && outerTip.Visibility() == x::Visibility::Visible;
                outerTip.IsOpen(false);
                return visible;
            };
            const bool before = checkOpen(true);
            if (!test.apply(host, face))
                return 11;
            // Suppress immediately before opening when hovering the clock (without polling closeFlyout).
            const bool duringClock = checkOpen(true);
            // Moving away from clock onto sibling bell should allow the outer tooltip again.
            const bool duringBell = checkOpen(false);
            test.clear();
            const bool after = checkOpen(true);
            printf("outerTip before=%d duringClock=%d duringBell=%d after=%d\n", before, duringClock, duringBell, after);
            src.Close();
            DestroyWindow(host);
            return before && !duringClock && duringBell && after ? 0 : 12;
        }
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
