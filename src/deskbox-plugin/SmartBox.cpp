#include "SmartBox.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <utility>

namespace deskbox {
namespace {

using winshun::Json;

bool recentOnly(const Tab& t)
{
    return t.smartScope == "recent" && t.smartQuery.empty();
}

// Filters out noisy system/cache/log files (e.g. ntuser.dat, qq-log, AppData temp files)
// from the default "Recent 7 Days" Smart Box when the user hasn't typed an explicit query.
bool isRecentNoiseFile(const std::wstring& fullPath, const std::wstring& name, const std::wstring& lowerExt)
{
    std::wstring lowPath = fullPath;
    if (!lowPath.empty())
        ::CharLowerBuffW(lowPath.data(), static_cast<DWORD>(lowPath.size()));
    std::wstring lowName = name;
    if (!lowName.empty())
        ::CharLowerBuffW(lowName.data(), static_cast<DWORD>(lowName.size()));

    for (const wchar_t* badDir : {L"\\appdata\\", L"\\programdata\\", L"\\windows\\", L"\\$recycle.bin\\",
             L"\\temp\\", L"\\tmp\\", L"\\cache\\", L"\\caches\\", L"\\.git\\", L"\\node_modules\\"}) {
        if (lowPath.find(badDir) != std::wstring::npos)
            return true;
    }
    if (lowName.starts_with(L"ntuser.") || lowName.starts_with(L"nt_msg") || lowName.starts_with(L"qq-log")
        || lowName.starts_with(L"~$") || lowName == L"desktop.ini" || lowName == L"thumbs.db") {
        return true;
    }
    for (const wchar_t* badExt : {L"dat", L"log", L"tmp", L"etl", L"ini", L"db", L"db-wal", L"db-shm",
             L"wal", L"shm", L"lock", L"lck", L"pf", L"regtrans-ms", L"blf", L"lnk", L"bak", L"swp"}) {
        if (lowerExt == badExt)
            return true;
    }
    return false;
}

// Parse ISO 8601 ("2026-12-26T10:00:00Z" or local) or Unix epoch seconds from Win顺 tool results.
std::int64_t parseModified(const Json& v)
{
    if (v.isNumber())
        return v.toInt(0);
    const std::string s = v.toString();
    if (s.size() < 10)
        return 0;
    int y = 0, m = 0, d = 0, hh = 0, mm = 0, ss = 0;
    if (sscanf_s(s.c_str(), "%d-%d-%dT%d:%d:%d", &y, &m, &d, &hh, &mm, &ss) < 3)
        return 0;
    std::tm tm {};
    tm.tm_year = y - 1900;
    tm.tm_mon = m - 1;
    tm.tm_mday = d;
    tm.tm_hour = hh;
    tm.tm_min = mm;
    tm.tm_sec = ss;
    return static_cast<std::int64_t>(std::mktime(&tm));
}

} // namespace

SmartRequest smartRequest(const Tab& t)
{
    if (recentOnly(t)) {
        Json::Object args {{"limit", std::min(200, t.smartLimit * 4)}};
        if (t.smartDays > 0)
            args["days"] = t.smartDays;
        return {"recent_files", Json(std::move(args))};
    }
    Json::Object args {{"query", t.smartQuery.empty() ? "*" : t.smartQuery}, {"limit", t.smartLimit}};
    if (t.smartScope == "files" || t.smartScope == "folders")
        args["kind"] = t.smartScope;
    return {"search_files", Json(std::move(args))};
}

std::vector<FileEntry> smartEntries(const Tab& t, const Json& answer)
{
    const bool filterRecentNoise = recentOnly(t);
    std::vector<FileEntry> entries;
    const Json& arr = answer["items"].isArray() ? answer["items"] : answer["results"];
    for (const Json& row : arr.toArray()) {
        const std::string pathStr = row["path"].toString();
        if (pathStr.empty())
            continue;
        const std::filesystem::path p = winshun::fsPath(pathStr);
        FileEntry e;
        e.fullPath = p.wstring();
        e.name = row["name"].isString() && !row["name"].toString().empty()
            ? winshun::wide(row["name"].toString())
            : p.filename().wstring();
        e.isFolder = row["is_folder"].toBool(false) || row["kind"].toString() == "folder";
        if (!e.isFolder) {
            std::wstring ext = p.extension().wstring();
            if (!ext.empty() && ext.front() == L'.')
                ext.erase(ext.begin());
            if (!ext.empty())
                ::CharLowerBuffW(ext.data(), static_cast<DWORD>(ext.size()));
            e.ext = std::move(ext);
        }
        if (filterRecentNoise && !e.isFolder && isRecentNoiseFile(e.fullPath, e.name, e.ext))
            continue;
        e.sizeBytes = static_cast<std::uint64_t>(std::max(0ll, row["size"].toInt(0)));
        e.modifiedSec = parseModified(row["modified"]);
        entries.push_back(std::move(e));
        if (static_cast<int>(entries.size()) >= t.smartLimit)
            break;
    }
    return entries;
}

} // namespace deskbox
