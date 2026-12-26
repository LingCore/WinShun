#include "Model.h"

#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iterator>
#include <sstream>

namespace deskbox {
namespace {

using winshun::Json;

std::string knownFolderUtf8(REFKNOWNFOLDERID id)
{
    PWSTR raw = nullptr;
    if (FAILED(::SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &raw)) || !raw)
        return {};
    std::wstring w(raw);
    ::CoTaskMemFree(raw);
    return winshun::utf8(w);
}

bool startsWithCaseInsensitive(const std::string& text, const char* prefix)
{
    const std::size_t n = std::strlen(prefix);
    if (text.size() < n)
        return false;
    for (std::size_t i = 0; i < n; ++i) {
        const char a = text[i] >= 'A' && text[i] <= 'Z' ? static_cast<char>(text[i] - 'A' + 'a') : text[i];
        const char b = prefix[i] >= 'A' && prefix[i] <= 'Z' ? static_cast<char>(prefix[i] - 'A' + 'a') : prefix[i];
        if (a != b)
            return false;
    }
    return true;
}

std::string normalizeExt(std::string ext)
{
    ext = winshun::trim(ext);
    while (!ext.empty() && ext.front() == '.')
        ext.erase(ext.begin());
    for (char& c : ext) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return ext;
}

bool writeFileAtomic(const std::filesystem::path& path, const std::string& content, std::string* error)
{
    std::error_code ec;
    if (path.has_parent_path())
        std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) {
        if (error)
            *error = "create_directories failed: " + ec.message();
        return false;
    }
    const std::filesystem::path tmp = path.parent_path() / (path.filename().wstring() + L".tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            if (error)
                *error = "cannot open temp file for writing";
            return false;
        }
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
        if (!out) {
            if (error)
                *error = "write to temp file failed";
            return false;
        }
    }
    if (!::MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD code = ::GetLastError();
        std::filesystem::remove(tmp, ec);
        if (error)
            *error = "MoveFileExW failed (" + std::to_string(code) + ")";
        return false;
    }
    return true;
}

} // namespace

std::string kindToString(BoxKind k)
{
    switch (k) {
    case BoxKind::Folder: return "folder";
    case BoxKind::Smart: return "smart";
    case BoxKind::Note: return "note";
    }
    return "folder";
}

BoxKind kindFromString(const std::string& s)
{
    if (s == "smart") return BoxKind::Smart;
    if (s == "note") return BoxKind::Note;
    return BoxKind::Folder;
}

std::string sortToString(SortBy s)
{
    switch (s) {
    case SortBy::Name: return "name";
    case SortBy::Modified: return "modified";
    case SortBy::Size: return "size";
    case SortBy::Type: return "type";
    }
    return "name";
}

SortBy sortFromString(const std::string& s)
{
    if (s == "modified") return SortBy::Modified;
    if (s == "size") return SortBy::Size;
    if (s == "type") return SortBy::Type;
    return SortBy::Name;
}

std::string viewToString(ViewMode v)
{
    switch (v) {
    case ViewMode::Inherit: return "inherit";
    case ViewMode::Grid: return "grid";
    case ViewMode::List: return "list";
    }
    return "inherit";
}

ViewMode viewFromString(const std::string& s)
{
    if (s == "grid") return ViewMode::Grid;
    if (s == "list") return ViewMode::List;
    return ViewMode::Inherit;
}

std::string resolveKnownPath(const std::string& raw)
{
    std::string trimmed = winshun::trim(raw);
    if (trimmed.empty())
        return {};

    struct Token {
        const char* name;
        KNOWNFOLDERID id;
    };
    static const Token kTokens[] = {
        {"%DESKTOP%", FOLDERID_Desktop},
        {"%DOWNLOADS%", FOLDERID_Downloads},
        {"%DOCUMENTS%", FOLDERID_Documents},
        {"%PICTURES%", FOLDERID_Pictures},
        {"%MUSIC%", FOLDERID_Music},
        {"%VIDEOS%", FOLDERID_Videos},
        {"%USERPROFILE%", FOLDERID_Profile},
    };
    for (const Token& tok : kTokens) {
        if (startsWithCaseInsensitive(trimmed, tok.name)) {
            const std::size_t n = std::strlen(tok.name);
            if (trimmed.size() == n || trimmed[n] == '\\' || trimmed[n] == '/') {
                const std::string base = knownFolderUtf8(tok.id);
                if (!base.empty())
                    return base + trimmed.substr(n);
            }
        }
    }

    // Also expand standard Windows environment variables if present.
    if (trimmed.find('%') != std::string::npos) {
        const std::wstring w = winshun::wide(trimmed);
        const DWORD needed = ::ExpandEnvironmentStringsW(w.c_str(), nullptr, 0);
        if (needed > 1 && needed < 32768) {
            std::wstring expanded(needed, L'\0');
            const DWORD wrote = ::ExpandEnvironmentStringsW(w.c_str(), expanded.data(), needed);
            if (wrote > 0 && wrote <= needed) {
                expanded.resize(wrote - 1);
                return winshun::utf8(expanded);
            }
        }
    }
    return trimmed;
}

std::string makeId(const char* prefix)
{
    static std::atomic<std::uint64_t> seq {1};
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::uint64_t n = seq.fetch_add(1, std::memory_order_relaxed);
    char buf[64];
    std::snprintf(buf, sizeof buf, "%s-%llx-%llu", prefix ? prefix : "id",
        static_cast<unsigned long long>(now & 0xFFFFFFFFULL), static_cast<unsigned long long>(n));
    return buf;
}

std::vector<OrganizeRule> defaultOrganizeRules(bool chinese)
{
    return {
        {
            .id = "r-docs",
            .name = chinese ? "文档资料" : "Documents",
            .enabled = true,
            .sourceFolder = "%DESKTOP%",
            .targetFolder = chinese ? "文档资料" : "Documents",
            .extensions = {"pdf", "doc", "docx", "xls", "xlsx", "ppt", "pptx", "txt", "md", "csv", "wps", "et", "dps"},
        },
        {
            .id = "r-images",
            .name = chinese ? "图片素材" : "Images",
            .enabled = true,
            .sourceFolder = "%DESKTOP%",
            .targetFolder = chinese ? "图片素材" : "Images",
            .extensions = {"png", "jpg", "jpeg", "webp", "gif", "bmp", "svg", "psd", "heic", "avif"},
        },
        {
            .id = "r-archives",
            .name = chinese ? "压缩包" : "Archives",
            .enabled = true,
            .sourceFolder = "%DESKTOP%",
            .targetFolder = chinese ? "压缩包" : "Archives",
            .extensions = {"zip", "7z", "rar", "tar", "gz", "xz", "bz2", "zst"},
        },
        {
            .id = "r-installers",
            .name = chinese ? "安装包" : "Installers",
            .enabled = true,
            .sourceFolder = "%DESKTOP%",
            .targetFolder = chinese ? "安装包" : "Installers",
            .extensions = {"msi", "msix", "appx", "iso"},
        },
        {
            .id = "r-media",
            .name = chinese ? "音视频" : "Media",
            .enabled = false,
            .sourceFolder = "%DESKTOP%",
            .targetFolder = chinese ? "音视频" : "Media",
            .extensions = {"mp4", "mkv", "mov", "avi", "mp3", "wav", "flac", "m4a"},
        },
    };
}

LayoutState defaultLayout(const RectI& workArea, bool chinese)
{
    LayoutState state;
    const int margin = 20;
    const int gap = 14;
    const int boxW = std::clamp(348, kMinBoxWidth, std::max(kMinBoxWidth, workArea.width() / 3));
    const int availH = std::max(kMinBoxHeight * 2 + gap, workArea.height() - margin * 2);
    const int boxH1 = std::clamp((availH - gap) / 2, kMinBoxHeight, 360);
    const int boxH2 = std::clamp((availH - gap) / 2, kMinBoxHeight, 320);
    const int x = std::max(workArea.left + margin, workArea.right - margin - boxW);
    const int y1 = workArea.top + margin;
    const int y2 = y1 + boxH1 + gap;

    // Box 1: Real-folder portal (Desktop + Downloads tabbed together!)
    Box portal;
    portal.id = "b-portal";
    portal.x = x;
    portal.y = y1;
    portal.width = boxW;
    portal.height = boxH1;
    portal.tabs.push_back(Tab {
        .id = "t-desktop",
        .title = chinese ? "桌面文件" : "Desktop",
        .kind = BoxKind::Folder,
        .folderPath = "%DESKTOP%",
        .sortBy = SortBy::Modified,
        .sortDesc = true,
    });
    portal.tabs.push_back(Tab {
        .id = "t-downloads",
        .title = chinese ? "下载" : "Downloads",
        .kind = BoxKind::Folder,
        .folderPath = "%DOWNLOADS%",
        .sortBy = SortBy::Modified,
        .sortDesc = true,
    });
    state.boxes.push_back(std::move(portal));

    // Box 2: WinShun-indexed Smart Box (Recent 7-day files + Scratchpad Note tab)
    Box smart;
    smart.id = "b-smart";
    smart.x = x;
    smart.y = y2;
    smart.width = boxW;
    smart.height = boxH2;
    smart.tabs.push_back(Tab {
        .id = "t-recent",
        .title = chinese ? "最近 7 天文件" : "Recent 7 Days",
        .kind = BoxKind::Smart,
        .smartQuery = "",
        .smartScope = "recent",
        .smartDays = 7,
        .smartLimit = 36,
        .sortBy = SortBy::Modified,
        .sortDesc = true,
        .viewMode = ViewMode::List,
    });
    smart.tabs.push_back(Tab {
        .id = "t-note",
        .title = chinese ? "随手记" : "Quick Note",
        .kind = BoxKind::Note,
    });
    state.boxes.push_back(std::move(smart));

    state.rules = defaultOrganizeRules(chinese);
    return state;
}

RectI clampBoxRect(RectI rect, const RectI& workArea, bool collapsed)
{
    const int maxW = std::max(kMinBoxWidth, workArea.width());
    const int maxH = std::max(kMinBoxHeight, workArea.height());
    int w = std::clamp(rect.width(), kMinBoxWidth, maxW);
    int h = collapsed ? kCollapsedHeight : std::clamp(rect.height(), kMinBoxHeight, maxH);
    int x = std::clamp(rect.left, workArea.left, std::max(workArea.left, workArea.right - w));
    int y = std::clamp(rect.top, workArea.top, std::max(workArea.top, workArea.bottom - h));
    return RectI {x, y, x + w, y + h};
}

RectI snapBoxRect(RectI rect, const RectI& workArea, const std::vector<RectI>& siblings, bool snapGrid, int grid, int edgeDist)
{
    int w = std::max(kMinBoxWidth, rect.width());
    int h = std::max(kCollapsedHeight, rect.height());
    int x = rect.left;
    int y = rect.top;

    bool snappedX = false;
    bool snappedY = false;
    int bestDistX = edgeDist + 1;
    int bestDistY = edgeDist + 1;
    int bestX = x;
    int bestY = y;

    auto trySnapX = [&](int candidate) {
        const int dist = std::abs(x - candidate);
        if (dist < bestDistX) {
            bestDistX = dist;
            bestX = candidate;
            snappedX = true;
        }
    };
    auto trySnapY = [&](int candidate) {
        const int dist = std::abs(y - candidate);
        if (dist < bestDistY) {
            bestDistY = dist;
            bestY = candidate;
            snappedY = true;
        }
    };

    // Screen work-area edges (with comfortable outer margin or flush edge).
    trySnapX(workArea.left);
    trySnapX(workArea.left + 16);
    trySnapX(workArea.right - w);
    trySnapX(workArea.right - w - 16);
    trySnapY(workArea.top);
    trySnapY(workArea.top + 16);
    trySnapY(workArea.bottom - h);
    trySnapY(workArea.bottom - h - 16);

    // Sibling boxes: align edges or dock with a neat 12px gap.
    constexpr int kGap = 12;
    for (const RectI& s : siblings) {
        trySnapX(s.left);
        trySnapX(s.right - w);
        trySnapX(s.right + kGap);
        trySnapX(s.left - w - kGap);

        trySnapY(s.top);
        trySnapY(s.bottom - h);
        trySnapY(s.bottom + kGap);
        trySnapY(s.top - h - kGap);
    }

    if (snappedX)
        x = bestX;
    if (snappedY)
        y = bestY;

    if (snapGrid && grid > 1) {
        if (!snappedX)
            x = workArea.left + static_cast<int>(std::lround(static_cast<double>(x - workArea.left) / grid)) * grid;
        if (!snappedY)
            y = workArea.top + static_cast<int>(std::lround(static_cast<double>(y - workArea.top) / grid)) * grid;
    }

    return clampBoxRect(RectI {x, y, x + w, y + h}, workArea, h == kCollapsedHeight);
}

bool mergeTabIntoBox(LayoutState& state, const std::string& sourceBoxId, const std::string& tabId, const std::string& targetBoxId)
{
    if (sourceBoxId == targetBoxId)
        return false;
    auto srcIt = std::ranges::find(state.boxes, sourceBoxId, &Box::id);
    auto dstIt = std::ranges::find(state.boxes, targetBoxId, &Box::id);
    if (srcIt == state.boxes.end() || dstIt == state.boxes.end())
        return false;
    auto tabIt = std::ranges::find(srcIt->tabs, tabId, &Tab::id);
    if (tabIt == srcIt->tabs.end())
        return false;
    Tab moved = std::move(*tabIt);
    srcIt->tabs.erase(tabIt);
    dstIt->tabs.push_back(std::move(moved));
    dstIt->activeTab = static_cast<int>(dstIt->tabs.size()) - 1;
    if (srcIt->tabs.empty()) {
        state.boxes.erase(srcIt);
    } else if (srcIt->activeTab >= static_cast<int>(srcIt->tabs.size())) {
        srcIt->activeTab = static_cast<int>(srcIt->tabs.size()) - 1;
    }
    return true;
}

Json toJson(const Tab& t)
{
    Json::Object o {
        {"id", t.id},
        {"title", t.title},
        {"kind", kindToString(t.kind)},
        {"sortBy", sortToString(t.sortBy)},
        {"sortDesc", t.sortDesc},
        {"viewMode", viewToString(t.viewMode)},
    };
    if (!t.folderPath.empty()) o["folderPath"] = t.folderPath;
    if (!t.smartQuery.empty()) o["smartQuery"] = t.smartQuery;
    if (!t.smartScope.empty()) o["smartScope"] = t.smartScope;
    if (t.smartDays > 0) o["smartDays"] = t.smartDays;
    if (t.smartLimit > 0) o["smartLimit"] = t.smartLimit;
    if (!t.notePath.empty()) o["notePath"] = t.notePath;
    return Json(std::move(o));
}

Tab tabFromJson(const Json& j)
{
    Tab t;
    t.id = j["id"].toString();
    if (t.id.empty()) t.id = makeId("t");
    t.title = j["title"].toString();
    t.kind = kindFromString(j["kind"].toString());
    t.folderPath = j["folderPath"].toString();
    t.smartQuery = j["smartQuery"].toString();
    t.smartScope = j["smartScope"].isString() && !j["smartScope"].toString().empty() ? j["smartScope"].toString() : "all";
    t.smartDays = static_cast<int>(std::clamp(j["smartDays"].toInt(7), 0ll, 3650ll));
    t.smartLimit = static_cast<int>(std::clamp(j["smartLimit"].toInt(40), 5ll, 200ll));
    t.notePath = j["notePath"].toString();
    t.sortBy = sortFromString(j["sortBy"].toString());
    t.sortDesc = j["sortDesc"].toBool(false);
    t.viewMode = viewFromString(j["viewMode"].toString());
    return t;
}

Json toJson(const Box& b)
{
    Json::Array tabs;
    for (const Tab& t : b.tabs)
        tabs.push_back(toJson(t));
    Json::Object o {
        {"id", b.id},
        {"x", b.x},
        {"y", b.y},
        {"width", b.width},
        {"height", b.height},
        {"collapsed", b.collapsed},
        {"privacy", b.privacy},
        {"locked", b.locked},
        {"activeTab", b.activeTab},
        {"tabs", Json(std::move(tabs))},
    };
    if (!b.accentHex.empty())
        o["accentHex"] = b.accentHex;
    return Json(std::move(o));
}

Box boxFromJson(const Json& j)
{
    Box b;
    b.id = j["id"].toString();
    if (b.id.empty()) b.id = makeId("b");
    b.x = static_cast<int>(j["x"].toInt(40));
    b.y = static_cast<int>(j["y"].toInt(40));
    b.width = std::max(kMinBoxWidth, static_cast<int>(j["width"].toInt(340)));
    b.height = std::max(kMinBoxHeight, static_cast<int>(j["height"].toInt(280)));
    b.collapsed = j["collapsed"].toBool(false);
    b.privacy = j["privacy"].toBool(false);
    b.locked = j["locked"].toBool(false);
    b.accentHex = j["accentHex"].toString();
    b.activeTab = static_cast<int>(j["activeTab"].toInt(0));
    for (const Json& tj : j["tabs"].toArray()) {
        if (tj.isObject())
            b.tabs.push_back(tabFromJson(tj));
    }
    if (b.activeTab < 0 || b.activeTab >= static_cast<int>(b.tabs.size()))
        b.activeTab = 0;
    return b;
}

Json toJson(const OrganizeRule& r)
{
    Json::Array exts;
    for (const std::string& e : r.extensions)
        exts.push_back(e);
    Json::Object o {
        {"id", r.id},
        {"name", r.name},
        {"enabled", r.enabled},
        {"sourceFolder", r.sourceFolder},
        {"targetFolder", r.targetFolder},
        {"extensions", Json(std::move(exts))},
    };
    if (!r.namePattern.empty()) o["namePattern"] = r.namePattern;
    if (r.olderThanDays > 0) o["olderThanDays"] = r.olderThanDays;
    return Json(std::move(o));
}

OrganizeRule ruleFromJson(const Json& j)
{
    OrganizeRule r;
    r.id = j["id"].toString();
    if (r.id.empty()) r.id = makeId("r");
    r.name = j["name"].toString();
    r.enabled = j["enabled"].toBool(true);
    r.sourceFolder = j["sourceFolder"].toString();
    r.targetFolder = j["targetFolder"].toString();
    r.namePattern = j["namePattern"].toString();
    r.olderThanDays = static_cast<int>(std::clamp(j["olderThanDays"].toInt(0), 0ll, 3650ll));
    for (const Json& ej : j["extensions"].toArray()) {
        const std::string ext = normalizeExt(ej.toString());
        if (!ext.empty())
            r.extensions.push_back(ext);
    }
    return r;
}

Json toJson(const LayoutState& s)
{
    Json::Array boxes;
    for (const Box& b : s.boxes)
        boxes.push_back(toJson(b));
    Json::Array rules;
    for (const OrganizeRule& r : s.rules)
        rules.push_back(toJson(r));
    return Json(Json::Object {
        {"version", s.version},
        {"hidden", s.hidden},
        {"privacyMode", s.privacyMode},
        {"hideDesktopIcons", s.hideDesktopIcons},
        {"boxes", Json(std::move(boxes))},
        {"rules", Json(std::move(rules))},
    });
}

std::optional<LayoutState> layoutFromJson(const Json& j)
{
    if (!j.isObject())
        return std::nullopt;
    LayoutState s;
    s.version = static_cast<int>(j["version"].toInt(1));
    s.hidden = j["hidden"].toBool(false);
    s.privacyMode = j["privacyMode"].toBool(false);
    s.hideDesktopIcons = j["hideDesktopIcons"].toBool(false);
    for (const Json& bj : j["boxes"].toArray()) {
        if (!bj.isObject())
            continue;
        Box b = boxFromJson(bj);
        if (!b.tabs.empty())
            s.boxes.push_back(std::move(b));
    }
    for (const Json& rj : j["rules"].toArray()) {
        if (rj.isObject())
            s.rules.push_back(ruleFromJson(rj));
    }
    return s;
}

bool saveLayoutFile(const std::filesystem::path& file, const LayoutState& state, std::string* error)
{
    return writeFileAtomic(file, toJson(state).dump(), error);
}

std::optional<LayoutState> loadLayoutFile(const std::filesystem::path& file, std::string* error)
{
    std::error_code ec;
    if (!std::filesystem::exists(file, ec))
        return std::nullopt;
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        if (error)
            *error = "cannot open layout file";
        return std::nullopt;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string problem;
    const auto parsed = Json::parse(text, &problem);
    if (!parsed) {
        if (error)
            *error = "invalid layout JSON: " + problem;
        return std::nullopt;
    }
    auto state = layoutFromJson(*parsed);
    if (!state && error)
        *error = "layout JSON is not an object";
    return state;
}

std::optional<std::filesystem::path> createLayoutBackup(const std::filesystem::path& dataDir, const LayoutState& state, std::string* error)
{
    const std::time_t t = std::time(nullptr);
    std::tm tm {};
    ::localtime_s(&tm, &t);
    wchar_t stamp[32];
    std::wcsftime(stamp, std::size(stamp), L"layout-%Y%m%d-%H%M%S", &tm);
    const std::filesystem::path dir = dataDir / L"backups";
    std::filesystem::path target = dir / (std::wstring(stamp) + L".json");
    std::error_code ec;
    for (int i = 2; std::filesystem::exists(target, ec); ++i)
        target = dir / (std::wstring(stamp) + L"-" + std::to_wstring(i) + L".json");
    if (!saveLayoutFile(target, state, error))
        return std::nullopt;

    // Retain the latest 20 backups.
    auto backups = listLayoutBackups(dataDir);
    if (backups.size() > 20) {
        for (std::size_t i = 20; i < backups.size(); ++i)
            std::filesystem::remove(backups[i].path, ec);
    }
    return target;
}

std::vector<BackupInfo> listLayoutBackups(const std::filesystem::path& dataDir)
{
    std::vector<BackupInfo> out;
    const std::filesystem::path dir = dataDir / L"backups";
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec))
        return out;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec) || entry.path().extension() != L".json")
            continue;
        BackupInfo info;
        info.name = winshun::utf8(entry.path().stem().wstring());
        info.path = entry.path();
        if (const auto loaded = loadLayoutFile(entry.path()))
            info.boxCount = static_cast<int>(loaded->boxes.size());
        out.push_back(std::move(info));
    }
    std::ranges::sort(out, [](const BackupInfo& a, const BackupInfo& b) { return a.name > b.name; });
    return out;
}

} // namespace deskbox
