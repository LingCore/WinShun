#pragma once

#include <string_view>

namespace ws {

// Whether a lone tap of Alt in a window of class `name` takes the keyboard
// from what is being typed in and a second tap does not bring it back:
// browsers and whatever else is built on Chromium move it to their menu
// button, where it stays. A double Alt of Win顺's is two such taps to the
// program in front: the clipboard then found no text caret there, opened by
// the mouse pointer instead, and its paste went nowhere (0.81.0).
//
// Such a window is not given a lone Alt (KeyListener: a key that means
// nothing goes down and up while Alt is held; F10 still reaches its menu).
// A Win32 menu bar and Office give the keyboard back on the second tap, and
// keep their Alt.
constexpr bool loneAltTakesKeyboard(std::wstring_view name) noexcept
{
    return name.starts_with(L"Chrome_WidgetWin_");
}

} // namespace ws
