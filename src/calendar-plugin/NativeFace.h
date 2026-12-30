#pragma once

#include <unknwn.h>
#include <windows.h>
#include <ocidl.h>
#include <xamlOM.h>
#undef GetCurrentTime
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Input.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Input.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Media.Animation.h>

#include "ClockLink.h"
#include <algorithm>
#include <memory>

namespace {
namespace link = ws::calendar::link;
namespace x = winrt::Windows::UI::Xaml;
namespace anim = x::Media::Animation;
using x::FrameworkElement;
using x::Controls::TextBlock;
using x::Input::PointerRoutedEventArgs;
constexpr UINT refresh = WM_APP + 1;

// All shell callbacks, including the XAML delegates, must return normally.
template <class F> HRESULT guarded(F& f) noexcept
{
    __try {
        return f();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return E_UNEXPECTED;
    }
}

template <class F> HRESULT protect(F&& f) noexcept
{
    auto run = [&]() -> HRESULT {
        try {
            f();
            return S_OK;
        } catch (...) {
            return winrt::to_hresult();
        }
    };
    return guarded(run);
}

// A discrete override leaves the shell's local value/binding in place.
// Stopping it reveals what Explorer is currently displaying, even when the
// system time, format, theme or date changed while we were connected.
void overrideValue(const anim::Storyboard& board, const TextBlock& block, const wchar_t* property,
    const winrt::Windows::Foundation::IInspectable& value)
{
    anim::DiscreteObjectKeyFrame frame;
    frame.KeyTime({std::chrono::milliseconds(0)});
    frame.Value(value);
    anim::ObjectAnimationUsingKeyFrames animation;
    animation.EnableDependentAnimation(true);
    animation.KeyFrames().Append(frame);
    anim::Storyboard::SetTarget(animation, block);
    anim::Storyboard::SetTargetProperty(animation, property);
    board.Children().Append(animation);
}

void line(const anim::Storyboard& board, const TextBlock& block, const wchar_t* text, const link::Face& face)
{
    if (!*text) {
        overrideValue(board, block, L"Visibility", winrt::box_value(x::Visibility::Collapsed));
        return;
    }
    overrideValue(board, block, L"Text", winrt::box_value(winrt::hstring(text)));
    if (face.font) {
        x::Media::FontFamily font(face.font == 1 ? L"Consolas" : L"Microsoft YaHei UI");
        overrideValue(board, block, L"FontFamily", font);
    }
    if (face.tone) {
        const bool dark = block.ActualTheme() == x::ElementTheme::Dark;
        using winrt::Windows::UI::Color;
        const auto color = face.tone == 1 ? (dark ? Color {255, 131, 206, 255} : Color {255, 0, 84, 154})
                                          : (dark ? Color {255, 134, 228, 203} : Color {255, 0, 100, 80});
        overrideValue(board, block, L"Foreground", x::Media::SolidColorBrush(color));
    }
}

struct NativeFace {
    InstanceHandle handle {};
    winrt::weak_ref<TextBlock> time, date;
    winrt::weak_ref<FrameworkElement> surface;
    anim::Storyboard board {nullptr};
    winrt::event_token down {}, up {}, cancelled {}, tap {}, doubleTap {}, contextTap {};
    int64_t timeChange {}, dateChange {};
    HWND sink {};
    link::Face last {};
    x::ElementTheme theme {};
    struct Press {
        UINT32 pointer = 0;
        HWND owner = nullptr;
    };
    std::shared_ptr<Press> input = std::make_shared<Press>();

    void clear() noexcept
    {
        *input = {};
        if (timeChange)
            protect([&] {
                if (auto value = time.get())
                    value.UnregisterPropertyChangedCallback(TextBlock::TextProperty(), timeChange);
            });
        if (dateChange)
            protect([&] {
                if (auto value = date.get())
                    value.UnregisterPropertyChangedCallback(TextBlock::TextProperty(), dateChange);
            });
        timeChange = dateChange = 0;
        protect([&] {
            if (auto target = surface.get()) {
                if (down.value)
                    target.PointerPressed(down);
                if (up.value)
                    target.PointerReleased(up);
                if (cancelled.value)
                    target.PointerCanceled(cancelled);
                if (tap.value)
                    target.Tapped(tap);
                if (doubleTap.value)
                    target.DoubleTapped(doubleTap);
                if (contextTap.value)
                    target.RightTapped(contextTap);
            }
        });
        down = up = cancelled = tap = doubleTap = contextTap = {};
        protect([&] {
            if (board)
                board.Stop();
        });
        board = nullptr;
    }

    void connectInput(const FrameworkElement& target)
    {
        // PointerReleased does not tell us who owns the gesture. Only open
        // after consuming it here. The second click raises DoubleTapped
        // instead of Tapped, and a drag may produce no tap at all.
        const auto gesture = [press = input](link::Gesture kind) {
            return [press, kind](auto const&, auto const& args) noexcept {
                protect([&] {
                    if (!link::named(press->owner, link::sender))
                        return;
                    args.Handled(true);
                    PostMessageW(press->owner, link::clicked, static_cast<WPARAM>(kind), 0);
                });
            };
        };
        tap = target.Tapped(gesture(link::Gesture::Tap));
        doubleTap = target.DoubleTapped(gesture(link::Gesture::DoubleTap));
        contextTap = target.RightTapped(gesture(link::Gesture::Context));
        down = target.PointerPressed([press = input](auto const& sender, const PointerRoutedEventArgs& args) noexcept {
            protect([&] {
                if (!link::named(press->owner, link::sender))
                    return;
                auto info = args.GetCurrentPoint(sender.template as<x::UIElement>()).Properties();
                if (!info.IsLeftButtonPressed() && !info.IsRightButtonPressed())
                    return;
                press->pointer = args.Pointer().PointerId();
                args.Handled(true);
            });
        });
        up = target.PointerReleased([press = input](auto const&, const PointerRoutedEventArgs& args) noexcept {
            protect([&] {
                if (!press->pointer || args.Pointer().PointerId() != press->pointer)
                    return;
                press->pointer = 0;
                if (!link::named(press->owner, link::sender))
                    return;
                args.Handled(true);
            });
        });
        cancelled = target.PointerCanceled([press = input](auto const&, auto const&) noexcept { press->pointer = 0; });
    }

    bool apply(HWND client, const link::Face& face)
    {
        const auto top = time.get(), bottom = date.get();
        const auto target = surface.get();
        if (!top || !bottom || !target || !target.XamlRoot())
            return false;
        input->owner = client;
        if (board && last == face && (!face.tone || theme == top.ActualTheme()) && top.Text() == face.time
            && (!face.date[0] || bottom.Text() == face.date))
            return true;
        if (board)
            board.Stop();
        board = anim::Storyboard();
        line(board, top, face.time, face);
        line(board, bottom, face.date, face);
        board.Begin();
        board.SkipToFill();
        // Some versions set Text directly every second. Reapply after the
        // shell's setter returns, never inside a dependency property callback.
        if (sink && !timeChange) {
            auto notify = [w = sink](auto const&, auto const&) noexcept { PostMessageW(w, refresh, 0, 0); };
            timeChange = top.RegisterPropertyChangedCallback(TextBlock::TextProperty(), notify);
            dateChange = bottom.RegisterPropertyChangedCallback(TextBlock::TextProperty(), notify);
        }
        if (!down.value)
            connectInput(target);
        last = face;
        theme = top.ActualTheme();
        return true;
    }
    ~NativeFace() { clear(); }
};
} // namespace
