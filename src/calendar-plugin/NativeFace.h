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
#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>
#include <winrt/Windows.UI.Xaml.Documents.h>
#include <winrt/Windows.UI.Xaml.Input.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Media.Animation.h>

#include "ClockLink.h"
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <limits>
#include <memory>

namespace {
namespace link = ws::calendar::link;
namespace x = winrt::Windows::UI::Xaml;
namespace anim = x::Media::Animation;
using x::FrameworkElement;
using x::Controls::TextBlock;
using x::Controls::ToolTip;
using x::Input::PointerRoutedEventArgs;
constexpr UINT refresh = WM_APP + 1;
constexpr UINT inspectTips = WM_APP + 2;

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
void overrideValue(const anim::Storyboard& board, const FrameworkElement& block, const wchar_t* property,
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

void line(const anim::Storyboard& board, const TextBlock& block, const wchar_t* text, const link::Face& face,
    bool vertical, double maxWidth)
{
    if (!*text) {
        overrideValue(board, block, L"Visibility", winrt::box_value(x::Visibility::Collapsed));
        return;
    }
    overrideValue(board, block, L"Text", winrt::box_value(winrt::hstring(text)));
    overrideValue(board, block, L"(Typography.NumeralAlignment)", winrt::box_value(x::FontNumeralAlignment::Tabular));
    const bool hasNewline = wcschr(text, L'\n') != nullptr;
    const bool centered = face.align == 1 || (vertical && maxWidth > 0.0) || hasNewline;
    if (centered) {
        overrideValue(board, block, L"TextAlignment", winrt::box_value(x::TextAlignment::Center));
        overrideValue(board, block, L"HorizontalAlignment", winrt::box_value(x::HorizontalAlignment::Center));
    }
    if ((vertical && maxWidth > 0.0) || hasNewline) {
        overrideValue(board, block, L"MaxLines", winrt::box_value(int32_t(0)));
    }
    if (vertical && maxWidth > 0.0) {
        overrideValue(board, block, L"TextWrapping", winrt::box_value(x::TextWrapping::Wrap));
        overrideValue(board, block, L"MaxWidth", winrt::box_value(maxWidth));
    }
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
    winrt::weak_ref<FrameworkElement> surface, icon, button, inputHost;
    anim::Storyboard board {nullptr};
    anim::Storyboard tooltip {nullptr};
    anim::Storyboard popup {nullptr};
    anim::Storyboard outerTooltip {nullptr};
    anim::Storyboard outerPopup {nullptr};
    winrt::weak_ref<ToolTip> popupTip, outerPopupTip;
    winrt::event_token opened {}, outerOpened {};
    winrt::weak_ref<FrameworkElement> tipOwner;
    int64_t tipChange {};
    bool tipReported = false;
    winrt::event_token down {}, up {}, cancelled {}, tap {}, doubleTap {}, contextTap {}, contextRequested {};
    winrt::event_token entered {}, exited {}, themeChanged {}, sizeChanged {};
    int64_t timeChange {}, dateChange {}, dateVisChange {};
    HWND sink {};
    link::Face last {};
    x::ElementTheme theme {};
    bool lastVertical = false;
    int lastMaxWidth = 0;
    bool layoutReported = false;
    struct Press {
        UINT32 pointer = 0;
        UINT32 middle = 0;
        HWND owner = nullptr;
        bool hovering = false;
    };
    std::shared_ptr<Press> input = std::make_shared<Press>();
    std::shared_ptr<NativeFace*> selfRef = std::make_shared<NativeFace*>(this);

    void clear() noexcept
    {
        *input = {};
        if (timeChange)
            protect([&] {
                if (auto value = time.get())
                    value.UnregisterPropertyChangedCallback(TextBlock::TextProperty(), timeChange);
            });
        if (themeChanged.value)
            protect([&] {
                if (auto value = time.get())
                    value.ActualThemeChanged(themeChanged);
            });
        if (sizeChanged.value)
            protect([&] {
                if (auto value = surface.get())
                    value.SizeChanged(sizeChanged);
            });
        if (dateChange)
            protect([&] {
                if (auto value = date.get())
                    value.UnregisterPropertyChangedCallback(TextBlock::TextProperty(), dateChange);
            });
        if (dateVisChange)
            protect([&] {
                if (auto value = date.get())
                    value.UnregisterPropertyChangedCallback(x::UIElement::VisibilityProperty(), dateVisChange);
            });
        timeChange = dateChange = dateVisChange = 0;
        themeChanged = sizeChanged = {};
        lastVertical = false;
        lastMaxWidth = 0;
        layoutReported = false;
        protect([&] {
            if (auto target = inputHost.get()) {
                if (entered.value)
                    target.PointerEntered(entered);
                if (exited.value)
                    target.PointerExited(exited);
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
                if (contextRequested.value)
                    target.ContextRequested(contextRequested);
            }
        });
        inputHost = nullptr;
        down = up = cancelled = tap = doubleTap = contextTap = contextRequested = {};
        entered = exited = {};
        protect([&] {
            if (board)
                board.Stop();
        });
        board = nullptr;
        protect([&] {
            if (auto owner = tipOwner.get(); owner && tipChange)
                owner.UnregisterPropertyChangedCallback(x::Controls::ToolTipService::ToolTipProperty(), tipChange);
        });
        tipChange = 0;
        tipOwner = nullptr;
        tipReported = false;
        protect([&] {
            if (tooltip)
                tooltip.Stop();
        });
        tooltip = nullptr;
        releasePopup();
        updateOuterTooltip(false);
    }

    void releasePopup() noexcept
    {
        protect([&] {
            if (auto tip = popupTip.get(); tip && opened.value)
                tip.Opened(opened);
        });
        opened = {};
        popupTip = nullptr;
        protect([&] {
            if (popup)
                popup.Stop();
        });
        popup = nullptr;
    }

    void releaseOuterPopup() noexcept
    {
        protect([&] {
            if (auto tip = outerPopupTip.get(); tip && outerOpened.value)
                tip.Opened(outerOpened);
        });
        outerOpened = {};
        outerPopupTip = nullptr;
        protect([&] {
            if (outerPopup)
                outerPopup.Stop();
        });
        outerPopup = nullptr;
    }

    // The outer notification/clock button can host a ToolTip shared with a
    // sibling notification icon. Mask it only while hovering the clock itself,
    // and release it immediately when the pointer leaves or the plugin stops.
    void updateOuterTooltip(bool hide) noexcept
    {
        if (!hide || !input->owner) {
            protect([&] {
                if (outerTooltip)
                    outerTooltip.Stop();
            });
            outerTooltip = nullptr;
            releaseOuterPopup();
            return;
        }
        protect([&] {
            auto btn = button.get();
            if (!btn)
                return;
            using Tips = x::Controls::ToolTipService;
            auto value = Tips::GetToolTip(btn);
            if (!value)
                return;
            if (auto tip = value.try_as<ToolTip>()) {
                if (outerPopupTip.get() == tip && outerPopup && tip.Visibility() == x::Visibility::Collapsed) {
                    if (tip.IsOpen())
                        tip.IsOpen(false);
                    return;
                }
                releaseOuterPopup();
                outerPopupTip = tip;
                if (sink)
                    outerOpened = tip.Opened([w = sink](auto const&, auto const&) noexcept { PostMessageW(w, inspectTips, 0, 0); });
                outerPopup = anim::Storyboard();
                overrideValue(outerPopup, tip, L"Visibility", winrt::box_value(x::Visibility::Collapsed));
                outerPopup.Begin();
                outerPopup.SkipToFill();
                if (tip.IsOpen())
                    tip.IsOpen(false);
                return;
            }
            if (outerTooltip)
                outerTooltip.Stop();
            outerTooltip = anim::Storyboard();
            overrideValue(outerTooltip, btn, L"(ToolTipService.ToolTip)", nullptr);
            outerTooltip.Begin();
            outerTooltip.SkipToFill();
        });
    }

    void setHovering(bool on) noexcept
    {
        if (input->hovering == on)
            return;
        input->hovering = on;
        updateOuterTooltip(on);
        if (sink && link::named(input->owner, link::sender)) {
            PostMessageW(input->owner, link::approach, on ? 1 : 0, 0);
            if (on)
                PostMessageW(sink, inspectTips, 1, 0);
        }
    }

    void suppressPopup(const ToolTip& tip)
    {
        if (popupTip.get() == tip && popup && tip.Visibility() == x::Visibility::Collapsed)
            return;
        releasePopup();
        // Explorer can retain the control and open it independently of the
        // attached property. Collapse it before layout, then close it after
        // XAML has finished dispatching Opened, outside the tree callback.
        popupTip = tip;
        if (sink)
            opened = tip.Opened([w = sink](auto const&, auto const&) noexcept { PostMessageW(w, refresh, 0, 0); });
        popup = anim::Storyboard();
        overrideValue(popup, tip, L"Visibility", winrt::box_value(x::Visibility::Collapsed));
        popup.Begin();
        popup.SkipToFill();
        if (sink && !tipReported) {
            PostMessageW(input->owner, link::tipStatus, 1, tip.Visibility() == x::Visibility::Collapsed);
            tipReported = true;
        }
    }

    void hideTooltip(const FrameworkElement& clock)
    {
        using Tips = x::Controls::ToolTipService;
        // The tooltip can be on the content or on its individual tray icon.
        // Outer shared button tooltips are masked only while hovering the clock.
        auto owner = tipOwner.get();
        if (!owner) {
            owner = Tips::GetToolTip(clock) ? clock : icon.get();
            if (!owner || !Tips::GetToolTip(owner))
                return;
            tipOwner = owner;
            if (sink) {
                tipChange = owner.RegisterPropertyChangedCallback(Tips::ToolTipProperty(),
                    [w = sink](auto const&, auto const&) noexcept { PostMessageW(w, refresh, 0, 0); });
            }
        }
        auto value = Tips::GetToolTip(owner);
        if (!value)
            return;
        if (auto tip = value.try_as<ToolTip>()) {
            suppressPopup(tip);
            return;
        }
        // Mask the attached value without replacing the shell's binding.
        // Stopping the animation reveals the latest value, even after a tick.
        if (tooltip)
            tooltip.Stop();
        tooltip = anim::Storyboard();
        overrideValue(tooltip, owner, L"(ToolTipService.ToolTip)", nullptr);
        tooltip.Begin();
        tooltip.SkipToFill();
        if (sink && !tipReported) {
            PostMessageW(input->owner, link::tipStatus, 0, !Tips::GetToolTip(owner));
            tipReported = true;
        }
    }

    void connectInput(const FrameworkElement& target)
    {
        inputHost = target;
        entered = target.PointerEntered([ref = selfRef](auto const&, auto const&) noexcept {
            protect([&] {
                if (auto* self = *ref)
                    self->setHovering(true);
            });
        });
        exited = target.PointerExited([ref = selfRef](auto const&, auto const&) noexcept {
            protect([&] {
                if (auto* self = *ref)
                    self->setHovering(false);
            });
        });
        // PointerReleased does not tell us who owns the gesture. Only open
        // after consuming it here. The second click raises DoubleTapped
        // instead of Tapped, and a drag may produce no tap at all.
        const auto gesture = [press = input](link::Gesture kind) {
            return [press, kind](auto const&, auto const& args) noexcept {
                protect([&] {
                    if (!link::named(press->owner, link::sender))
                        return;
                    // Shift+Click passes straight through to Windows' native
                    // Notification Center so users always keep mouse access.
                    if (kind != link::Gesture::Context && (GetKeyState(VK_SHIFT) & 0x8000))
                        return;
                    args.Handled(true);
                    PostMessageW(press->owner, link::clicked, static_cast<WPARAM>(kind), 0);
                });
            };
        };
        tap = target.Tapped(gesture(link::Gesture::Tap));
        doubleTap = target.DoubleTapped(gesture(link::Gesture::DoubleTap));
        contextTap = target.RightTapped(gesture(link::Gesture::Context));
        contextRequested = target.ContextRequested([press = input](auto const&, const x::Input::ContextRequestedEventArgs& args) noexcept {
            protect([&] {
                if (!link::named(press->owner, link::sender))
                    return;
                args.Handled(true);
            });
        });
        down = target.PointerPressed([press = input](auto const& sender, const PointerRoutedEventArgs& args) noexcept {
            protect([&] {
                if (!link::named(press->owner, link::sender))
                    return;
                auto info = args.GetCurrentPoint(sender.template as<x::UIElement>()).Properties();
                if (info.IsMiddleButtonPressed()) {
                    press->middle = args.Pointer().PointerId();
                    args.Handled(true);
                    return;
                }
                if (info.IsLeftButtonPressed() && (GetKeyState(VK_SHIFT) & 0x8000))
                    return;
                if (!info.IsLeftButtonPressed() && !info.IsRightButtonPressed())
                    return;
                press->pointer = args.Pointer().PointerId();
                args.Handled(true);
            });
        });
        up = target.PointerReleased([press = input](auto const&, const PointerRoutedEventArgs& args) noexcept {
            protect([&] {
                const auto id = args.Pointer().PointerId();
                if (press->middle && id == press->middle) {
                    press->middle = 0;
                    if (!link::named(press->owner, link::sender))
                        return;
                    args.Handled(true);
                    PostMessageW(press->owner, link::clicked, static_cast<WPARAM>(link::Gesture::NotificationCenter), 0);
                    return;
                }
                if (!press->pointer || id != press->pointer)
                    return;
                press->pointer = 0;
                if (!link::named(press->owner, link::sender))
                    return;
                args.Handled(true);
            });
        });
        cancelled = target.PointerCanceled([press = input](auto const&, auto const&) noexcept {
            press->pointer = 0;
            press->middle = 0;
        });
    }

    // The outer button may create a different ToolTip at hover time. Match
    // its placement to this clock, without changing the shared button.
    bool closeFlyout(const ToolTip& tip)
    {
        const auto clock = surface.get();
        if (!clock || !tip || !tip.IsOpen() || !input->owner || tip.XamlRoot() != clock.XamlRoot())
            return false;
        using Tree = x::Media::VisualTreeHelper;
        const auto placement = tip.PlacementTarget();
        auto node = placement.try_as<x::DependencyObject>();
        bool matches = false;
        for (int i = 0; !matches && node && i < 6; ++i) {
            matches = node == clock || node == icon.get();
            if (!matches)
                node = Tree::GetParent(node);
        }
        if (!matches && input->hovering) {
            matches = !placement || (button.get() && placement == button.get());
            auto ancestor = clock.as<x::DependencyObject>();
            for (int i = 0; !matches && ancestor && i < 12; ++i) {
                ancestor = Tree::GetParent(ancestor);
                matches = ancestor && ancestor == placement;
            }
        }
        if (!matches)
            return false;
        tip.IsOpen(false);
        if (sink)
            PostMessageW(input->owner, link::tipStatus, 3, !tip.IsOpen());
        return true;
    }

    void closeFlyout()
    {
        const auto clock = surface.get();
        if (!clock || !clock.XamlRoot() || !input->owner)
            return;
        for (const auto& window : x::Media::VisualTreeHelper::GetOpenPopupsForXamlRoot(clock.XamlRoot())) {
            const auto child = window.Child();
            if (child && closeFlyout(child.try_as<ToolTip>()))
                return;
        }
    }

    bool apply(HWND client, const link::Face& face)
    {
        const auto top = time.get(), bottom = date.get();
        const auto target = surface.get();
        if (!top || !target || !target.XamlRoot())
            return false;
        input->owner = client;
        protect([&] {
            hideTooltip(target);
            updateOuterTooltip(input->hovering);
            if (auto tip = popupTip.get(); tip && tip.IsOpen()) {
                tip.IsOpen(false);
                if (sink)
                    PostMessageW(client, link::tipStatus, 2, !tip.IsOpen());
            }
            if (auto tip = outerPopupTip.get(); tip && input->hovering && tip.IsOpen()) {
                tip.IsOpen(false);
                if (sink)
                    PostMessageW(client, link::tipStatus, 2, !tip.IsOpen());
            }
        });
        const auto rootSize = target.XamlRoot().Size();
        const bool vertical = rootSize.Height > rootSize.Width && rootSize.Width > 0.0f;
        const int maxWidth = vertical ? std::clamp(int(rootSize.Width - 8.0f), 24, 200) : 0;
        const bool bottomMatches = !bottom
            || (!face.date[0] ? bottom.Visibility() == x::Visibility::Collapsed
                              : (bottom.Visibility() == x::Visibility::Visible && bottom.Text() == face.date));
        if (board && last == face && lastVertical == vertical && lastMaxWidth == maxWidth
            && (!face.tone || theme == top.ActualTheme()) && top.Text() == face.time && bottomMatches)
            return true;
        const bool layoutChanged = !layoutReported || lastVertical != vertical || lastMaxWidth != maxWidth;
        if (board)
            board.Stop();
        board = anim::Storyboard();
        const auto host = x::Media::VisualTreeHelper::GetParent(top).try_as<FrameworkElement>();
        const bool multiline = vertical || wcschr(face.time, L'\n') != nullptr
            || (bottom && wcschr(face.date, L'\n') != nullptr);
        if (multiline) {
            // Allow fixed-height taskbar clock containers to grow vertically for wrapped/multi-line text.
            const auto autoHeight = winrt::box_value(std::numeric_limits<double>::quiet_NaN());
            if (!std::isnan(target.Height()))
                overrideValue(board, target, L"Height", autoHeight);
            if (host && host != target && !std::isnan(host.Height()))
                overrideValue(board, host, L"Height", autoHeight);
        }
        if ((face.align == 1 || vertical) && host && host != target)
            overrideValue(board, host, L"HorizontalAlignment", winrt::box_value(x::HorizontalAlignment::Center));
        line(board, top, face.time, face, vertical, double(maxWidth));
        if (bottom)
            line(board, bottom, face.date, face, vertical, double(maxWidth));
        board.Begin();
        board.SkipToFill();
        // Some versions set Text or Visibility directly on ticks. Reapply
        // asynchronously after the shell's setter returns.
        if (sink && !timeChange) {
            auto notify = [w = sink](auto const&, auto const&) noexcept { PostMessageW(w, refresh, 0, 0); };
            timeChange = top.RegisterPropertyChangedCallback(TextBlock::TextProperty(), notify);
            if (bottom) {
                dateChange = bottom.RegisterPropertyChangedCallback(TextBlock::TextProperty(), notify);
                dateVisChange = bottom.RegisterPropertyChangedCallback(x::UIElement::VisibilityProperty(), notify);
            }
            themeChanged = top.ActualThemeChanged(notify);
            sizeChanged = target.SizeChanged(notify);
        }
        if (!down.value)
            connectInput(target);
        last = face;
        theme = top.ActualTheme();
        lastVertical = vertical;
        lastMaxWidth = maxWidth;
        if (layoutChanged) {
            layoutReported = true;
            const WPARAM wp = (vertical ? 1u : 0u) | (bottom ? 2u : 0u)
                | (WPARAM(std::clamp(int(rootSize.Width), 0, 0x3FFF)) << 2)
                | (WPARAM(std::clamp(int(rootSize.Height), 0, 0x3FFF)) << 16);
            const LPARAM lp = LPARAM(std::clamp(int(target.ActualWidth()), 0, 0xFFFF))
                | (LPARAM(std::clamp(int(target.ActualHeight()), 0, 0xFFFF)) << 16);
            PostMessageW(client, link::layoutInfo, wp, lp);
        }
        return true;
    }
    ~NativeFace()
    {
        *selfRef = nullptr;
        clear();
    }
};
} // namespace
