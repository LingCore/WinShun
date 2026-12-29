#include "Model.h"

#include <shlobj.h>

#include <algorithm>
#include <array>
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
                return base.empty() ? std::string {} : base + trimmed.substr(n);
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

namespace {
constexpr std::string_view storagePrefix = "%DESKTOP%\\WinShun Boxes\\";
constexpr std::string_view categories[] = {"apps", "docs", "images", "folders", "others"};
}

std::string storageCategory(const Tab& tab)
{
    if (tab.kind != BoxKind::Folder || !tab.folderPath.starts_with(storagePrefix))
        return {};
    const auto key = tab.folderPath.substr(storagePrefix.size());
    return std::ranges::find(categories, key) != std::end(categories) ? key : std::string {};
}

void useNativeDesktop(LayoutState& state)
{
    state.version = std::max(state.version, 2);
    state.nativeDesktop = true;
    state.hideDesktopIcons = false;
    for (Box& box : state.boxes) {
        for (Tab& tab : box.tabs) {
            if (tab.kind == BoxKind::Folder && tab.folderPath == "%DESKTOP%"
                && std::ranges::find(categories, tab.filterMode) != std::end(categories)) {
                tab.folderPath = std::string(storagePrefix) + tab.filterMode;
                tab.filterMode.clear(); // Every file dropped in this real folder must remain reachable.
            }
        }
    }
}

namespace {

// A custom parent is chosen by the user and must already exist. Check each
// component again before use, even if the layout came from a backup.
bool localStorageParent(const std::filesystem::path& parent)
{
    const auto drive = parent.root_name().wstring();
    if (!parent.is_absolute() || drive.size() != 2 || drive[1] != L':'
        || ::GetDriveTypeW(parent.root_path().c_str()) != DRIVE_FIXED)
        return false;
    auto path = parent.root_path();
    for (const auto& part : parent.relative_path()) {
        const auto& name = part.native();
        if (name.empty() || name.back() == L'.' || name.back() == L' ' || name.find(L':') != std::wstring::npos
            || _wcsicmp(name.c_str(), L"WinShun Boxes") == 0)
            return false;
        path /= part;
        const DWORD attrs = ::GetFileAttributesW(path.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
            return false;
    }
    return true;
}

} // namespace

std::filesystem::path storageRoot(const std::string& parent, const std::filesystem::path& desktop)
{
    const auto base = parent.empty() ? desktop : winshun::fsPath(parent);
    return base.is_absolute() ? base / L"WinShun Boxes" : std::filesystem::path();
}

std::optional<std::string> chosenStorageParent(const std::string& selected)
{
    if (selected.empty() || selected.find('\0') != std::string::npos)
        return std::nullopt;
    auto path = winshun::fsPath(selected).make_preferred();
    if (!path.has_filename() && path != path.root_path())
        path = path.parent_path();
    // Picking the existing collection must not make WinShun Boxes inside itself.
    if (_wcsicmp(path.filename().c_str(), L"WinShun Boxes") == 0)
        path = path.parent_path();
    const auto desktop = winshun::fsPath(resolveKnownPath("%DESKTOP%"));
    if (!desktop.empty() && _wcsicmp(path.c_str(), desktop.c_str()) == 0)
        return std::string();
    if (!localStorageParent(path))
        return std::nullopt;
    const auto parent = winshun::utf8(path.wstring());
    const auto root = storageRoot(parent, {});
    for (auto key : categories) {
        if (!safeStorageDirectory(root / winshun::wide(std::string(key)), false, parent))
            return std::nullopt;
    }
    return parent;
}

std::string resolveTabPath(const Tab& tab, const std::string& parent)
{
    // Keep the stable legacy category token in the layout. Never expand
    // environment variables in a literal directory returned by the picker.
    const auto key = storageCategory(tab);
    if (parent.empty() || key.empty())
        return resolveKnownPath(tab.folderPath);
    const auto root = storageRoot(parent, {});
    return root.empty() ? std::string() : winshun::utf8((root / winshun::wide(key)).wstring());
}

// Never follow an existing junction for either component we manage. The known
// Desktop itself can legitimately be redirected. Do not create it if missing.
bool safeStorageDirectory(const std::filesystem::path& folder, bool create, const std::string& parent)
{
    const auto root = folder.parent_path();
    if (!folder.is_absolute() || root.filename() != L"WinShun Boxes"
        || std::ranges::find(categories, winshun::utf8(folder.filename().wstring())) == std::end(categories))
        return false;
    if (!parent.empty() && (parent.find('\0') != std::string::npos
            || root.parent_path() != winshun::fsPath(parent) || !localStorageParent(root.parent_path())))
        return false;
    for (const auto& part : {root, folder}) {
        DWORD attrs = ::GetFileAttributesW(part.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) {
            const DWORD err = ::GetLastError();
            if (err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND)
                return false;
            if (!create)
                return true;
            if (!::CreateDirectoryW(part.c_str(), nullptr) && ::GetLastError() != ERROR_ALREADY_EXISTS)
                return false;
            attrs = ::GetFileAttributesW(part.c_str());
        }
        if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
            return false;
    }
    return true;
}

LayoutState defaultLayout(const RectI& workArea, bool chinese)
{
    LayoutState state = categorizedDesktopLayout(workArea, chinese);
    useNativeDesktop(state);
    return state;
}

LayoutState categorizedDesktopLayout(const RectI& workArea, bool chinese)
{
    LayoutState state;
    const int margin = kScreenMargin;
    const int gap = kSnapGap;
    const int availW = std::max(kMinBoxWidth * 2 + gap, workArea.width() - margin * 2);
    const int availH = std::max(kMinBoxHeight * 2 + gap, workArea.height() - margin * 2);
    const int colW = std::clamp(348, kMinBoxWidth, std::max(kMinBoxWidth, (availW - gap) / 3));
    const int topH = std::clamp((availH - gap) / 2, kMinBoxHeight, 360);
    const int botH = std::clamp(availH - topH - gap, kMinBoxHeight, 340);

    const int rightX = std::max(workArea.left + margin, workArea.right - margin - colW);
    const int leftColX = std::max(workArea.left + margin, rightX - gap - colW);
    const int topY = workArea.top + margin;
    const int botY = topY + topH + gap;

    // 1. Software shortcuts (Desktop apps & links, non-destructive filter!)
    Box apps;
    apps.id = "b-cat-apps";
    apps.x = leftColX;
    apps.y = topY;
    apps.width = colW;
    apps.height = topH;
    apps.tabs.push_back(Tab {
        .id = "t-cat-apps",
        .title = chinese ? "常用软件" : "Apps & Shortcuts",
        .kind = BoxKind::Folder,
        .folderPath = "%DESKTOP%",
        .filterMode = "apps",
        .sortBy = SortBy::Name,
    });
    state.boxes.push_back(std::move(apps));

    // 2. Desktop files (Documents + Images + Other files tabbed together)
    Box files;
    files.id = "b-cat-files";
    files.x = rightX;
    files.y = topY;
    files.width = colW;
    files.height = topH;
    files.tabs.push_back(Tab {
        .id = "t-cat-docs",
        .title = chinese ? "文档资料" : "Documents",
        .kind = BoxKind::Folder,
        .folderPath = "%DESKTOP%",
        .filterMode = "docs",
        .sortBy = SortBy::Modified,
        .sortDesc = true,
    });
    files.tabs.push_back(Tab {
        .id = "t-cat-images",
        .title = chinese ? "图片素材" : "Images",
        .kind = BoxKind::Folder,
        .folderPath = "%DESKTOP%",
        .filterMode = "images",
        .sortBy = SortBy::Modified,
        .sortDesc = true,
    });
    files.tabs.push_back(Tab {
        .id = "t-cat-others",
        .title = chinese ? "其他文件" : "Other Files",
        .kind = BoxKind::Folder,
        .folderPath = "%DESKTOP%",
        .filterMode = "others",
        .sortBy = SortBy::Modified,
        .sortDesc = true,
    });
    state.boxes.push_back(std::move(files));

    // 3. Desktop folders + Downloads
    Box folders;
    folders.id = "b-cat-folders";
    folders.x = leftColX;
    folders.y = botY;
    folders.width = colW;
    folders.height = botH;
    folders.tabs.push_back(Tab {
        .id = "t-cat-folders",
        .title = chinese ? "桌面文件夹" : "Folders",
        .kind = BoxKind::Folder,
        .folderPath = "%DESKTOP%",
        .filterMode = "folders",
        .sortBy = SortBy::Name,
    });
    folders.tabs.push_back(Tab {
        .id = "t-cat-downloads",
        .title = chinese ? "下载" : "Downloads",
        .kind = BoxKind::Folder,
        .folderPath = "%DOWNLOADS%",
        .sortBy = SortBy::Modified,
        .sortDesc = true,
    });
    state.boxes.push_back(std::move(folders));

    // 4. Smart recent files + Quick Note
    Box smart;
    smart.id = "b-cat-smart";
    smart.x = rightX;
    smart.y = botY;
    smart.width = colW;
    smart.height = botH;
    smart.tabs.push_back(Tab {
        .id = "t-cat-recent",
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
        .id = "t-cat-note",
        .title = chinese ? "随手记" : "Quick Note",
        .kind = BoxKind::Note,
    });
    state.boxes.push_back(std::move(smart));

    state.rules = defaultOrganizeRules(chinese);
    return state;
}

bool matchesCategoryFilter(const std::string& filterMode, bool isFolder, const std::wstring& lowerExt)
{
    if (filterMode.empty())
        return true;
    if (filterMode == "folders")
        return isFolder;
    if (isFolder)
        return false;

    auto inSet = [&](std::initializer_list<const wchar_t*> list) {
        for (const wchar_t* e : list) {
            if (lowerExt == e)
                return true;
        }
        return false;
    };
    const bool isApp = inSet({L"lnk", L"url", L"exe", L"bat", L"cmd", L"appref-ms"});
    const bool isDoc = inSet({L"pdf", L"doc", L"docx", L"xls", L"xlsx", L"ppt", L"pptx", L"txt", L"md", L"csv", L"rtf", L"wps", L"et", L"dps", L"json", L"xml"});
    const bool isImg = inSet({L"png", L"jpg", L"jpeg", L"webp", L"gif", L"bmp", L"svg", L"psd", L"heic", L"avif", L"ico", L"tif", L"tiff"});
    if (filterMode == "apps") return isApp;
    if (filterMode == "docs") return isDoc;
    if (filterMode == "images") return isImg;
    if (filterMode == "others") return !isApp && !isDoc && !isImg;
    return true;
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

std::vector<RectI> fitBoxRects(const std::vector<Box>& boxes, const std::vector<RectI>& workAreas)
{
    std::vector<RectI> original, fitted;
    if (boxes.size() != workAreas.size())
        return {};
    std::map<std::array<int, 4>, std::vector<std::size_t>> groups;
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        const auto& b = boxes[i];
        const auto& work = workAreas[i];
        original.push_back({b.x, b.y, b.x + b.width, b.y + (b.collapsed ? kCollapsedHeight : b.height)});
        fitted.push_back(clampBoxRect(original.back(), work, b.collapsed));
        if (!b.edgeDock)
            groups[{work.left, work.top, work.right, work.bottom}].push_back(i);
    }

    // Clamping each window separately can stack whole rows on top of one
    // another. Fit the group only along an axis that lost its separation.
    for (const auto& [bounds, indices] : groups) {
        const auto fitAxis = [&](int RectI::*start, int RectI::*end, int lo, int hi) {
            bool collided = false;
            int first = original[indices.front()].*start;
            int last = original[indices.front()].*end;
            for (const auto i : indices) {
                first = std::min(first, original[i].*start);
                last = std::max(last, original[i].*end);
                for (const auto j : indices) {
                    if (original[i].*end <= original[j].*start && fitted[i].*end > fitted[j].*start)
                        collided = true;
                }
            }
            if (!collided || last <= first || hi <= lo)
                return;
            const double span = static_cast<double>(last) - first;
            const double ratio = std::min(1.0, (hi - lo) / span);
            const int origin = std::clamp(first, lo, std::max(lo, hi - static_cast<int>(std::lround(span * ratio))));
            const auto project = [&](int x) {
                return origin + static_cast<int>(std::lround((static_cast<double>(x) - first) * ratio));
            };
            for (const auto i : indices) {
                auto& r = fitted[i];
                r.*start = project(original[i].*start);
                r.*end = project(original[i].*end);
                r = clampBoxRect(r, workAreas[i], boxes[i].collapsed);
            }
        };
        fitAxis(&RectI::left, &RectI::right, bounds[0], bounds[2]);
        fitAxis(&RectI::top, &RectI::bottom, bounds[1], bounds[3]);
    }
    return fitted;
}

RectI snapBoxRect(RectI rect, const RectI& workArea, const std::vector<RectI>& siblings, MoveSnap options, bool* didSnap)
{
    const auto [snapGrid, collapsed, gap] = options;
    const int w = std::max(kMinBoxWidth, rect.width());
    // Rounded physical edges can differ by one logical pixel after a drag.
    const int h = collapsed ? kCollapsedHeight : std::max(kMinBoxHeight, rect.height());
    int x = rect.left;
    int y = rect.top;

    bool snappedX = false;
    bool snappedY = false;
    int bestDistX = kSnapEdge + 1;
    int bestDistY = kSnapEdge + 1;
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

    // Screen work-area edges (flush edge or compact outer margin).
    trySnapX(workArea.left);
    trySnapX(workArea.left + kScreenMargin);
    trySnapX(workArea.right - w);
    trySnapX(workArea.right - w - kScreenMargin);
    trySnapY(workArea.top);
    trySnapY(workArea.top + kScreenMargin);
    trySnapY(workArea.bottom - h);
    trySnapY(workArea.bottom - h - kScreenMargin);

    // Sibling boxes: align edges or dock at the requested distance.
    for (const RectI& s : siblings) {
        trySnapX(s.left);
        trySnapX(s.right - w);
        trySnapX(s.right + gap);
        trySnapX(s.left - w - gap);

        trySnapY(s.top);
        trySnapY(s.bottom - h);
        trySnapY(s.bottom + gap);
        trySnapY(s.top - h - gap);
    }

    if (snappedX)
        x = bestX;
    if (snappedY)
        y = bestY;
    if (didSnap)
        *didSnap = snappedX || snappedY;

    if (snapGrid) {
        if (!snappedX)
            x = workArea.left + static_cast<int>(std::lround(static_cast<double>(x - workArea.left) / kSnapGrid)) * kSnapGrid;
        if (!snappedY)
            y = workArea.top + static_cast<int>(std::lround(static_cast<double>(y - workArea.top) / kSnapGrid)) * kSnapGrid;
    }

    return clampBoxRect(RectI {x, y, x + w, y + h}, workArea, collapsed);
}

RectI snapResizeRect(RectI rect, int resizeMask, const RectI& workArea, const std::vector<RectI>& siblings,
    int gap, bool* didSnap)
{
    // resizeMask bits: 1=left, 2=right, 4=bottom
    bool snapped = false;

    if ((resizeMask & 1) != 0) {
        int best = rect.left;
        int bestDist = kSnapEdge + 1;
        auto consider = [&](int t) {
            if (rect.right - t < kMinBoxWidth) return;
            const int d = std::abs(rect.left - t);
            if (d < bestDist) { bestDist = d; best = t; }
        };
        consider(workArea.left);
        consider(workArea.left + kScreenMargin);
        for (const RectI& s : siblings) {
            consider(s.left);
            consider(s.right + gap);
        }
        if (bestDist <= kSnapEdge) { rect.left = best; snapped = true; }
    }
    if ((resizeMask & 2) != 0) {
        int best = rect.right;
        int bestDist = kSnapEdge + 1;
        auto consider = [&](int t) {
            if (t - rect.left < kMinBoxWidth) return;
            const int d = std::abs(rect.right - t);
            if (d < bestDist) { bestDist = d; best = t; }
        };
        consider(workArea.right);
        consider(workArea.right - kScreenMargin);
        for (const RectI& s : siblings) {
            consider(s.right);
            consider(s.left - gap);
        }
        if (bestDist <= kSnapEdge) { rect.right = best; snapped = true; }
    }
    if ((resizeMask & 4) != 0) {
        int best = rect.bottom;
        int bestDist = kSnapEdge + 1;
        auto consider = [&](int t) {
            if (t - rect.top < kMinBoxHeight) return;
            const int d = std::abs(rect.bottom - t);
            if (d < bestDist) { bestDist = d; best = t; }
        };
        consider(workArea.bottom);
        consider(workArea.bottom - kScreenMargin);
        for (const RectI& s : siblings) {
            consider(s.bottom);
            consider(s.top - gap);
        }
        if (bestDist <= kSnapEdge) { rect.bottom = best; snapped = true; }
    }
    if (didSnap)
        *didSnap = snapped;
    return clampBoxRect(rect, workArea, false);
}

bool moveActiveTab(Box& box, int slot)
{
    const int from = box.activeTab;
    const int count = static_cast<int>(box.tabs.size());
    if (box.locked || from < 0 || from >= count || slot < 0 || slot > count || slot == from || slot == from + 1)
        return false;
    auto first = box.tabs.begin();
    if (slot < from)
        std::rotate(first + slot, first + from, first + from + 1);
    else
        std::rotate(first + from, first + from + 1, first + slot);
    box.activeTab = slot < from ? slot : slot - 1;
    return true;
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

bool mergeBoxIntoBox(LayoutState& state, const std::string& sourceBoxId, const std::string& targetBoxId)
{
    if (sourceBoxId == targetBoxId)
        return false;
    auto srcIt = std::ranges::find(state.boxes, sourceBoxId, &Box::id);
    auto dstIt = std::ranges::find(state.boxes, targetBoxId, &Box::id);
    if (srcIt == state.boxes.end() || dstIt == state.boxes.end() || srcIt->tabs.empty())
        return false;
    const int baseIndex = static_cast<int>(dstIt->tabs.size());
    const int srcActive = std::clamp(srcIt->activeTab, 0, static_cast<int>(srcIt->tabs.size()) - 1);
    for (Tab& t : srcIt->tabs)
        dstIt->tabs.push_back(std::move(t));
    dstIt->activeTab = baseIndex + srcActive;
    state.boxes.erase(srcIt);
    return true;
}

std::optional<std::string> splitTabToNewBox(LayoutState& state, const std::string& sourceBoxId, const std::string& tabId, int x, int y)
{
    auto srcIt = std::ranges::find(state.boxes, sourceBoxId, &Box::id);
    if (srcIt == state.boxes.end() || srcIt->tabs.size() < 2)
        return std::nullopt;
    auto tabIt = std::ranges::find(srcIt->tabs, tabId, &Tab::id);
    if (tabIt == srcIt->tabs.end())
        return std::nullopt;

    Box created;
    created.id = makeId("b");
    created.x = x;
    created.y = y;
    created.width = srcIt->width;
    created.height = srcIt->height;
    created.accentHex = srcIt->accentHex;
    created.tabs.push_back(std::move(*tabIt));

    srcIt->tabs.erase(tabIt);
    if (srcIt->activeTab >= static_cast<int>(srcIt->tabs.size()))
        srcIt->activeTab = static_cast<int>(srcIt->tabs.size()) - 1;

    const std::string newId = created.id;
    state.boxes.push_back(std::move(created));
    return newId;
}

std::string nearestDockEdge(const RectI& rect, const RectI& workArea)
{
    const int dTop = std::abs(rect.top - workArea.top);
    const int dLeft = std::abs(rect.left - workArea.left);
    const int dRight = std::abs(workArea.right - rect.right);
    if (dTop <= dLeft && dTop <= dRight)
        return "top";
    return dRight <= dLeft ? "right" : "left";
}

RectI edgeCapsuleRect(const RectI& expandedRect, const RectI& workArea, const std::string& dockEdge)
{
    constexpr int kCapsuleThick = 24;
    constexpr int kCapsuleLong = 136;
    if (dockEdge == "top") {
        const int w = std::clamp(expandedRect.width(), 120, 220);
        const int x = std::clamp(expandedRect.left + (expandedRect.width() - w) / 2, workArea.left + 8, std::max(workArea.left + 8, workArea.right - 8 - w));
        return RectI {x, workArea.top, x + w, workArea.top + kCapsuleThick};
    }
    const int h = std::clamp(kCapsuleLong, 96, std::max(96, workArea.height() - 32));
    const int y = std::clamp(expandedRect.top + (expandedRect.height() - h) / 2, workArea.top + 8, std::max(workArea.top + 8, workArea.bottom - 8 - h));
    if (dockEdge == "left")
        return RectI {workArea.left, y, workArea.left + kCapsuleThick, y + h};
    return RectI {workArea.right - kCapsuleThick, y, workArea.right, y + h};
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
    if (!t.manualOrders.empty()) {
        Json::Object orders;
        for (const auto& [folder, paths] : t.manualOrders) {
            Json::Array items;
            for (const auto& path : paths)
                items.emplace_back(winshun::utf8(path));
            orders.emplace(winshun::utf8(folder), std::move(items));
        }
        o["manualOrders"] = std::move(orders);
    }
    if (!t.folderPath.empty()) o["folderPath"] = t.folderPath;
    if (!t.filterMode.empty()) o["filterMode"] = t.filterMode;
    if (!t.smartQuery.empty()) o["smartQuery"] = t.smartQuery;
    if (!t.smartScope.empty()) o["smartScope"] = t.smartScope;
    o["smartDays"] = t.smartDays;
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
    t.filterMode = j["filterMode"].toString();
    t.smartQuery = j["smartQuery"].toString();
    t.smartScope = j["smartScope"].isString() && !j["smartScope"].toString().empty() ? j["smartScope"].toString() : "all";
    // Older writers omitted zero but always stored positive values, including the 7-day default.
    t.smartDays = static_cast<int>(std::clamp(j["smartDays"].toInt(t.kind == BoxKind::Smart ? 0 : 7), 0ll, 3650ll));
    t.smartLimit = static_cast<int>(std::clamp(j["smartLimit"].toInt(40), 5ll, 200ll));
    t.notePath = j["notePath"].toString();
    t.sortBy = sortFromString(j["sortBy"].toString());
    t.sortDesc = j["sortDesc"].toBool(false);
    t.viewMode = viewFromString(j["viewMode"].toString());
    for (const auto& [folder, items] : j["manualOrders"].toObject()) {
        FilePaths paths;
        for (const auto& item : items.toArray()) {
            if (!item.toString().empty())
                paths.push_back(winshun::wide(item.toString()));
        }
        if (!paths.empty())
            t.manualOrders.emplace(winshun::wide(folder), std::move(paths));
    }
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
        {"edgeDock", b.edgeDock},
        {"privacy", b.privacy},
        {"locked", b.locked},
        {"activeTab", b.activeTab},
        {"tabs", Json(std::move(tabs))},
    };
    if (!b.accentHex.empty())
        o["accentHex"] = b.accentHex;
    if (!b.dockEdge.empty())
        o["dockEdge"] = b.dockEdge;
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
    b.edgeDock = j["edgeDock"].toBool(false);
    b.dockEdge = j["dockEdge"].toString();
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
    Json::Array icons;
    for (const auto& [path, pos] : s.desktopIcons)
        icons.emplace_back(Json::Object {{"path", winshun::utf8(path)}, {"x", pos.x}, {"y", pos.y}});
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
        {"externalFolders", s.externalFolders},
        {"nativeDesktop", s.nativeDesktop},
        {"storageParent", s.storageParent},
        {"hideDesktopIcons", s.hideDesktopIcons},
        {"nativeDesktopOfferShown", s.nativeDesktopOfferShown},
        {"onboardingShown", s.onboardingShown},
        {"desktopIcons", Json(std::move(icons))},
        {"boxes", Json(std::move(boxes))},
        {"rules", Json(std::move(rules))},
    });
}

std::optional<LayoutState> layoutFromJson(const Json& j)
{
    if (!j.isObject() || !j["boxes"].isArray())
        return std::nullopt;
    LayoutState s;
    s.version = static_cast<int>(j["version"].toInt(1));
    s.hidden = j["hidden"].toBool(false);
    s.privacyMode = j["privacyMode"].toBool(false);
    s.externalFolders = j["externalFolders"].toBool(false);
    s.nativeDesktop = j["nativeDesktop"].toBool(false);
    s.storageParent = j["storageParent"].toString();
    s.hideDesktopIcons = !s.nativeDesktop && j["hideDesktopIcons"].toBool(false);
    s.nativeDesktopOfferShown = j["nativeDesktopOfferShown"].toBool(false);
    // Existing pre-v1.3 layout files default onboardingShown to true so upgrading users aren't interrupted.
    s.onboardingShown = j["onboardingShown"].isBool() ? j["onboardingShown"].toBool() : true;
    for (const Json& icon : j["desktopIcons"].toArray()) {
        const auto path = winshun::wide(icon["path"].toString());
        if (!path.empty() && icon["x"].isNumber() && icon["y"].isNumber())
            s.desktopIcons[path] = {static_cast<int>(icon["x"].toInt()), static_cast<int>(icon["y"].toInt())};
    }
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
    if (!std::filesystem::exists(file, ec)) {
        if (error && ec)
            *error = "cannot query layout file";
        return std::nullopt;
    }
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
        *error = "layout JSON has no box list";
    return state;
}

namespace {

bool backupDirectory(const std::filesystem::path& dir)
{
    const DWORD attrs = ::GetFileAttributesW(dir.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) && !(attrs & FILE_ATTRIBUTE_REPARSE_POINT);
}

bool snapshotName(std::wstring_view name)
{
    // layout-YYYYMMDD-HHMMSS, optionally followed by a collision number.
    const auto digits = [](std::wstring_view part) {
        return !part.empty() && std::ranges::all_of(part, [](wchar_t c) { return c >= L'0' && c <= L'9'; });
    };
    return name.size() >= 22 && name.starts_with(L"layout-") && digits(name.substr(7, 8))
        && name[15] == L'-' && digits(name.substr(16, 6))
        && (name.size() == 22 || (name[22] == L'-' && digits(name.substr(23))));
}

} // namespace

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
    std::filesystem::create_directories(dir, ec);
    if (ec || !backupDirectory(dir)) {
        if (error)
            *error = "backup directory unavailable or redirected";
        return std::nullopt;
    }
    for (int i = 2; std::filesystem::exists(target, ec); ++i)
        target = dir / (std::wstring(stamp) + L"-" + std::to_wstring(i) + L".json");
    if (!saveLayoutFile(target, state, error))
        return std::nullopt;

    // Retain the latest 20 backups.
    auto backups = listLayoutBackups(dataDir);
    // Never immediately prune the file just written if the clock went back.
    std::erase_if(backups, [&](const BackupInfo& item) { return item.path == target; });
    for (std::size_t i = 19; i < backups.size(); ++i)
        std::filesystem::remove(backups[i].path, ec);
    return target;
}

std::vector<BackupInfo> listLayoutBackups(const std::filesystem::path& dataDir)
{
    std::vector<BackupInfo> out;
    const std::filesystem::path dir = dataDir / L"backups";
    std::error_code ec;
    if (!backupDirectory(dir))
        return out;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const auto& entry = *it;
        if (entry.path().extension() != L".json" || !snapshotName(entry.path().stem().wstring()))
            continue;
        const auto attrs = ::GetFileAttributesW(entry.path().c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
            continue;
        const auto loaded = loadLayoutFile(entry.path());
        if (!loaded)
            continue;
        BackupInfo info;
        info.name = winshun::utf8(entry.path().stem().wstring());
        info.path = entry.path();
        info.boxCount = static_cast<int>(loaded->boxes.size());
        info.modified = entry.last_write_time(ec);
        if (!ec)
            out.push_back(std::move(info));
    }
    std::ranges::sort(out, [](const BackupInfo& a, const BackupInfo& b) {
        const auto stamp = [](const BackupInfo& item) { return std::string_view(item.name).substr(0, 22); };
        if (stamp(a) != stamp(b))
            return stamp(a) > stamp(b);
        if (a.modified != b.modified)
            return a.modified > b.modified;
        if (a.name.size() != b.name.size())
            return a.name.size() > b.name.size();
        return a.name > b.name;
    });
    return out;
}

} // namespace deskbox
