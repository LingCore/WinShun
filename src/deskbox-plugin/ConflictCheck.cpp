#include "ConflictCheck.h"

#include <shlobj.h>
#include <tlhelp32.h>
#include <windows.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>

namespace deskbox {
namespace {

struct OrganizerSignature {
    const wchar_t* exeLower;
    const char* zhName;
    const char* enName;
};

// Known competing desktop organizers (live wallpaper tools like Wallpaper Engine
// or Lively are intentionally excluded because they do not hide/organize icons).
constexpr OrganizerSignature kOrganizers[] = {
    {L"coodesker.exe", "\u9177\u5446\u684c\u9762 (Coodesker)", "Coodesker"},
    {L"coodesker64.exe", "\u9177\u5446\u684c\u9762 (Coodesker)", "Coodesker"},
    {L"fences.exe", "Stardock Fences", "Stardock Fences"},
    {L"sddisplay.exe", "Stardock Fences", "Stardock Fences"},
    {L"deskbox.exe", "DeskBox", "DeskBox"},
    {L"pecofence.exe", "PecoFence", "PecoFence"},
    {L"desktopmgr.exe", "\u817e\u8baf\u684c\u9762\u6574\u7406", "Tencent Desktop Organizer"},
    {L"desktopmgr64.exe", "\u817e\u8baf\u684c\u9762\u6574\u7406", "Tencent Desktop Organizer"},
    {L"qdesk.exe", "\u817e\u8baf\u684c\u9762\u6574\u7406", "Tencent Desktop Organizer"},
    {L"360desktop.exe", "360 \u684c\u9762\u52a9\u624b", "360 Desktop Assistant"},
    {L"360desklite.exe", "360 \u684c\u9762\u52a9\u624b", "360 Desktop Assistant"},
    {L"xiaozhidesktop.exe", "\u5c0f\u667a\u684c\u9762", "XiaoZhi Desktop"},
    {L"xiaozhidesk.exe", "\u5c0f\u667a\u684c\u9762", "XiaoZhi Desktop"},
    {L"witchdrawer.exe", "WitchDrawer", "WitchDrawer"},
    {L"nofences.exe", "NoFences", "NoFences"},
    {L"nimiplaces.exe", "Nimi Places", "Nimi Places"},
    {L"kdesk.exe", "\u91d1\u5c71\u684c\u9762", "Kingsoft Desktop"},
};

std::string trimAscii(std::string_view sv)
{
    std::size_t a = 0;
    while (a < sv.size() && (sv[a] == ' ' || sv[a] == '\t' || sv[a] == '\r' || sv[a] == '\n'))
        ++a;
    std::size_t b = sv.size();
    while (b > a && (sv[b - 1] == ' ' || sv[b - 1] == '\t' || sv[b - 1] == '\r' || sv[b - 1] == '\n'))
        --b;
    return std::string(sv.substr(a, b - a));
}

std::string lowerAscii(std::string s)
{
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::filesystem::path winShunIniPath()
{
    PWSTR raw = nullptr;
    if (SUCCEEDED(::SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_DEFAULT, nullptr, &raw)) && raw) {
        std::filesystem::path p(raw);
        ::CoTaskMemFree(raw);
        p /= L"WinShun";
        p /= L"WinShun.ini";
        return p;
    }
    return {};
}

} // namespace

std::string matchOrganizerProcessName(std::wstring_view exeName, bool chinese)
{
    if (exeName.empty())
        return {};
    std::wstring low(exeName);
    for (wchar_t& c : low) {
        if (c >= L'A' && c <= L'Z')
            c = static_cast<wchar_t>(c - L'A' + L'a');
    }
    for (const OrganizerSignature& sig : kOrganizers) {
        if (low == sig.exeLower)
            return chinese ? sig.zhName : sig.enName;
    }
    return {};
}

bool parseWinShunFolderMenuConflict(std::string_view iniContent)
{
    // Defaults in Win顺 Settings.h: FolderMenu=off (opt-in), FolderMenuDesktop=true, FolderMenuDouble=true.
    bool folderMenuActive = false;
    bool onDesktop = true;
    bool doubleClick = true;

    std::size_t pos = 0;
    while (pos < iniContent.size()) {
        std::size_t nl = iniContent.find('\n', pos);
        if (nl == std::string_view::npos)
            nl = iniContent.size();
        const std::string line = trimAscii(iniContent.substr(pos, nl - pos));
        pos = nl + 1;
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[')
            continue;
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        const std::string key = lowerAscii(trimAscii(std::string_view(line).substr(0, eq)));
        const std::string val = lowerAscii(trimAscii(std::string_view(line).substr(eq + 1)));
        if (key == "foldermenu") {
            folderMenuActive = !val.empty() && val != "off" && val != "false" && val != "0";
        } else if (key == "foldermenudesktop") {
            onDesktop = (val == "true" || val == "1");
        } else if (key == "foldermenudouble") {
            doubleClick = (val == "true" || val == "1");
        }
    }
    return folderMenuActive && onDesktop && doubleClick;
}

ConflictReport detectDesktopConflicts(bool doubleClickHideEnabled, bool chinese)
{
    ConflictReport report;

    // 1. Read-only process snapshot for competing desktop organizers.
    HANDLE snap = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe {};
        pe.dwSize = sizeof(pe);
        std::set<std::string> seen;
        if (::Process32FirstW(snap, &pe)) {
            do {
                const std::string hit = matchOrganizerProcessName(pe.szExeFile, chinese);
                if (!hit.empty() && seen.insert(hit).second)
                    report.thirdPartyApps.push_back(hit);
            } while (::Process32NextW(snap, &pe));
        }
        ::CloseHandle(snap);
    }

    // 2. Read-only WinShun.ini check for desktop double-click FolderMenu overlap.
    if (doubleClickHideEnabled) {
        const std::filesystem::path ini = winShunIniPath();
        if (!ini.empty()) {
            std::ifstream in(ini, std::ios::binary);
            if (in) {
                const std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                report.winShunFolderMenuDblClick = parseWinShunFolderMenuConflict(content);
            }
        }
    }

    return report;
}

} // namespace deskbox
