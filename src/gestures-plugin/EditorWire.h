// What the settings window may save, read by the plugin (EditorHost) from the
// window's "save" lines: the plugin's declared settings the window edits, by
// their keys in package/plugin.json. One list for both sides, so that a
// setting the window gains is not dropped on its way to Win顺 (GitHub #604:
// the trigger buttons chosen there were never kept).
#pragma once

#include "winshun.h"

#include <array>

namespace gestures {

// Text settings: the rules' JSON, the trigger buttons ("right,middle"), the programs left alone ("a.exe;b.exe"),
// and the window move/resize combos ("alt+middle", "alt+right").
inline constexpr std::array kSavedTexts {"rules", "buttons", "exclude", "dragCombo", "resizeCombo"};
inline constexpr std::array kSavedFlags {"trail", "hints", "fullScreen", "bar", "barOnly", "cornersInExcluded", "altDrag", "altResize"};
inline constexpr std::array kSavedNumbers {"brightnessStep", "cornerDelay"};

// The settings in a "save" line, each of its own type; anything else in the
// line is left out. An empty object when it holds none.
inline winshun::Json savedValues(const winshun::Json& message)
{
    winshun::Json values = winshun::Json::Object {};
    for (const char* key : kSavedTexts) {
        if (message[key].isString())
            values.set(key, message[key].toString());
    }
    for (const char* key : kSavedFlags) {
        if (message[key].isBool())
            values.set(key, message[key].toBool());
    }
    for (const char* key : kSavedNumbers) {
        if (message[key].isNumber())
            values.set(key, static_cast<long long>(message[key].toInt()));
    }
    return values;
}

} // namespace gestures
