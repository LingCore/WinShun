#pragma once

#include "plugin/runner/Json.h"
#include <algorithm>
#include <cstdio>
#include <deque>
#include <sstream>
#include <string_view>

namespace clockreport {
inline std::string ascii(std::wstring_view token)
{
    std::string result;
    for (auto ch : token)
        result.push_back(ch <= 127 ? static_cast<char>(ch) : '?');
    return result;
}

inline std::string hexCode(unsigned long code)
{
    char value[16] {};
    std::snprintf(value, sizeof(value), "0x%08lX", code);
    return value;
}

// UIA IDs can include app names and paths. Return a constant token only.
inline std::string label(std::wstring_view value)
{
    for (std::wstring_view token : {L"TimeInnerTextBlock", L"DateInnerTextBlock", L"DateTimeIconContent",
             L"NotificationCenterButton", L"DateTimeButton", L"ClockButton", L"TrayClockWClass", L"OmniButton",
             L"SystemTrayFrame", L"TaskbarFrame", L"SystemTrayIcon", L"IconView", L"TextBlock", L"DateTime", L"Clock",
             L"SystemTray", L"TrayNotifyWnd", L"DesktopWindowXamlSource", L"Taskbar"})
        if (value.find(token) != value.npos)
            return ascii(token);
    return {};
}

inline std::string events(const std::string& tail)
{
    std::istringstream lines(tail);
    std::deque<std::string> kept;
    for (std::string line; std::getline(lines, line);) {
        if (line.size() > 4096 || line.find("calendar-clock") == line.npos)
            continue;
        const auto entry = ws::plugin::json::parse(line);
        if (!entry || (*entry)["event"].toString() != "calendar-clock")
            continue;
        const auto& details = (*entry)["details"];
        const auto& stage = details["stage"].toString();
        constexpr std::string_view stages[] = {"connected", "retry", "taskbar-created", "native", "layout", "active"};
        if (std::find(std::begin(stages), std::end(stages), stage) == std::end(stages))
            continue;
        const auto& time = (*entry)["time"].toString();
        std::string row;
        if (time.size() == 24 && time.find_first_not_of("0123456789-:.TZ") == time.npos)
            row = time + " ";
        row += stage;
        for (auto key : {"code", "slot", "attempt", "wait_ms", "count", "surface_w", "surface_h", "xaml_w", "xaml_h",
                 "vertical", "has_date", "fallback"}) {
            const auto& v = details[key];
            if (v.isBool())
                row += std::string(" ") + key + (v.toBool() ? "=1" : "=0");
            else if (v.isNumber() && v.toNumber() >= INT32_MIN && v.toNumber() <= INT32_MAX)
                row += std::string(" ") + key + "="
                    + (std::string_view(key) == "code" ? hexCode(static_cast<unsigned long>(v.toInt()))
                                                       : std::to_string(v.toInt()));
        }
        const auto& phase = details["phase"].toString();
        constexpr std::string_view phases[] = {"connect", "subscribe", "find", "detached", "apply", "status", "timeout"};
        if (std::find(std::begin(phases), std::end(phases), phase) != std::end(phases))
            row += " phase=" + phase;
        kept.push_back(row + "\n");
        if (kept.size() > 32)
            kept.pop_front();
    }
    std::string result;
    for (const auto& row : kept)
        result += row;
    return result;
}
} // namespace clockreport
