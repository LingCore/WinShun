#pragma once

#include "plugin/runner/Json.h"

#include <windows.h>

#include <algorithm>
#include <charconv>
#include <string_view>

namespace report {
using ws::plugin::json::Value;
using Object = Value::Object;

inline unsigned long long millis(FILETIME time)
{
    return ((static_cast<unsigned long long>(time.dwHighDateTime) << 32) | time.dwLowDateTime) / 10000;
}

inline unsigned long long utc()
{
    FILETIME now {};
    GetSystemTimeAsFileTime(&now);
    return millis(now);
}

// The journal also contains unrelated app messages. Never copy raw lines,
// arbitrary strings, window titles, file names or unrecognised fields.
inline std::string eventLine(const std::string& line, unsigned long long start)
{
    const auto event = ws::plugin::json::parse(line);
    if (!event)
        return {};
    const auto& name = (*event)["event"].toString();
    if (name != "dialog-move" && name != "dialog-move-skipped" && name != "dialog-bar"
        && name != "dialog-bar-check" && name != "rustyfiles-state-off" && name != "dialog-bar-slow-look")
        return {};
    const auto& stamp = (*event)["time"].toString();
    if (stamp.size() != 24 || stamp.back() != 'Z')
        return {};
    const auto digits = [&](size_t pos, size_t count) {
        unsigned short n = 0;
        const auto p = stamp.data() + pos;
        return std::from_chars(p, p + count, n).ptr == p + count ? n : static_cast<unsigned short>(0);
    };
    SYSTEMTIME time {digits(0, 4), digits(5, 2), 0, digits(8, 2), digits(11, 2), digits(14, 2), digits(17, 2), digits(20, 3)};
    FILETIME ft {};
    if (!SystemTimeToFileTime(&time, &ft) || millis(ft) + 60000 < start || millis(ft) > utc() + 1000)
        return {};
    Object result {{"event", name}, {"ms", static_cast<long long>(millis(ft)) - static_cast<long long>(start)}};
    const auto& details = (*event)["details"];
    const auto metric = [&](const std::string& key) {
        const auto& value = details[key.c_str()];
        if (value.isBool() || (value.isNumber() && value.toNumber() >= -1 && value.toNumber() <= 0xffffffffu))
            result.emplace(key, value);
    };
    for (const auto key : {"went", "arrived", "in_front", "hung", "by_rule", "elevated", "first_window", "visible_ms",
             "await_ms", "move_timeout", "bar_reveal_ms", "bar_reveal_timeout", "elapsed_ms", "revealed", "following",
             "hidden", "dialog_visible", "dialog_front", "native_visible", "qt_visible", "centre_hit", "on_screen",
             "cloaked", "topmost", "pending", "dialog_exists", "dragged", "bar_front", "replaced"})
        metric(key);
    if (details["ms"].isNumber())
        result.emplace("duration_ms", details["ms"]);
    const auto label = [&](const std::string& key, std::initializer_list<std::string_view> allowed) {
        const auto& value = details[key.c_str()];
        if (value.isString())
            result.emplace(key, std::ranges::find(allowed, value.toString()) != allowed.end() ? value.toString() : "other");
    };
    label("program", {"msedge.exe", "chrome.exe", "firefox.exe", "explorer.exe"});
    label("how", {"auto", "remember", "hotkey", "bar-folder", "bar-file", "bar-file-location"});
    label("from", {"rustyfiles", "explorer", "pulse", "arke", "tessoa", "dopus", "tc", "xyplorer"});
    label("kind", {"open", "save", "folder", "legacy", "browse", "tessoa", "none"});
    label("why", {"hung", "not-ready", "no-folder", "waiting", "not-front", "unreachable"});
    label("via", {"addr", "same", "name"});
    label("make_room", {"none", "restore", "resize"});
    for (const auto key : {"focus", "capture"})
        label(key, {"Edit", "ToolbarWindow32", "DirectUIHWND", "Button", "ComboBox", "SysListView32", "", "?"});
    for (const std::string prefix : {"addr_", "name_", "file_"}) {
        for (const auto field : {"err", "lresult", "want", "ascii", "got", "before", "vis", "unicode", "readonly",
                 "disabled", "limit", "had_box"})
            metric(prefix + field);
        label(prefix + "diff", {"empty", "unchanged", "truncated", "appended", "shorter", "longer", "other"});
        label(prefix + "step", {"same", "went", "hung", "no-bar", "hung-click", "no-box-unresponsive", "no-box",
            "not-folder", "set-send-fail", "read-fail", "text-mismatch", "enter-fail", "no-ok", "read-before-fail",
            "ok-fail", "read-after-fail", "no-dialog", "no-kind", "tessoa", "set-fail", "verify-fail", "verify-mismatch",
            "notify-fail", "set-target-fail", "verify-target-fail", "verify-target-mismatch", "restore-set-fail",
            "restore-verify-fail", "restore-verify-mismatch"});
    }
    return ws::plugin::json::write(result);
}
} // namespace report
