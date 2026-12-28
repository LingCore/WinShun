#include "Organizer.h"

#include <shellapi.h>
#include <shlobj.h>
#include <mutex>
#include <shobjidl.h>
#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <ctime>
#include <cstring>
#include <fstream>
#include <iterator>
#include <set>

namespace deskbox {
namespace {

using winshun::Json;
std::mutex operationMutex;

std::string identityOf(HANDLE file)
{
    BY_HANDLE_FILE_INFORMATION info {};
    if (!::GetFileInformationByHandle(file, &info)
        || (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT
            | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_OFFLINE))
        || (!info.nFileIndexHigh && !info.nFileIndexLow))
        return {};
    return std::to_string(info.dwVolumeSerialNumber) + "-" + std::to_string(info.nFileIndexHigh) + "-"
        + std::to_string(info.nFileIndexLow) + "-" + std::to_string(info.ftCreationTime.dwHighDateTime)
        + "-" + std::to_string(info.ftCreationTime.dwLowDateTime);
}

struct FileHandle {
    HANDLE value;
    explicit FileHandle(const std::filesystem::path& file, DWORD access = 0, DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)
        : value(::CreateFileW(file.c_str(), FILE_READ_ATTRIBUTES | access, share,
              nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)) {}
    ~FileHandle() { if (value != INVALID_HANDLE_VALUE) ::CloseHandle(value); }
    FileHandle(const FileHandle&) = delete;
    FileHandle& operator=(const FileHandle&) = delete;
};

// The same handle identifies and renames the file. No fallback to copying or
// replacing a destination if it appeared since the preview.
bool renameIdentified(const std::filesystem::path& from, const std::filesystem::path& to, const std::string& id)
{
    FileHandle source(from, DELETE);
    if (id.empty() || identityOf(source.value) != id)
        return false;
    const auto bytes = static_cast<DWORD>(to.native().size() * sizeof(wchar_t));
    std::vector<unsigned char> buffer(sizeof(FILE_RENAME_INFO) + bytes);
    auto* info = reinterpret_cast<FILE_RENAME_INFO*>(buffer.data());
    info->FileNameLength = bytes;
    std::memcpy(info->FileName, to.c_str(), bytes);
    if (!::SetFileInformationByHandle(source.value, FileRenameInfo, info, static_cast<DWORD>(buffer.size())))
        return false;
    ::SHChangeNotify(SHCNE_RENAMEITEM, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, from.c_str(), to.c_str());
    return true;
}

std::wstring lowerWide(std::wstring s)
{
    if (!s.empty())
        ::CharLowerBuffW(s.data(), static_cast<DWORD>(s.size()));
    return s;
}

std::string lowerAscii(std::string s)
{
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::wstring canonicalKey(const std::filesystem::path& p)
{
    return lowerWide(p.lexically_normal().wstring());
}

std::int64_t fileTimeToUnixSec(const FILETIME& ft) noexcept
{
    const std::uint64_t ticks = (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    constexpr std::uint64_t kEpochDiff = 116'444'736'000'000'000ULL;
    if (ticks < kEpochDiff)
        return 0;
    return static_cast<std::int64_t>((ticks - kEpochDiff) / 10'000'000ULL);
}

bool ruleMatchesFile(const OrganizeRule& rule, const std::wstring& fileName, const std::string& lowerExt,
    std::int64_t modifiedSec, std::int64_t nowSec)
{
    if (!rule.enabled)
        return false;
    if (rule.extensions.empty() && rule.namePattern.empty() && rule.olderThanDays <= 0)
        return false;
    if (!rule.extensions.empty()) {
        const bool extHit = std::ranges::any_of(rule.extensions, [&](const std::string& e) { return lowerAscii(e) == lowerExt; });
        if (!extHit)
            return false;
    }
    if (!rule.namePattern.empty()) {
        if (!wildcardMatch(fileName, winshun::wide(rule.namePattern)))
            return false;
    }
    if (rule.olderThanDays > 0 && nowSec > 0) {
        const std::int64_t ageSec = nowSec - modifiedSec;
        if (ageSec < static_cast<std::int64_t>(rule.olderThanDays) * 86'400LL)
            return false;
    }
    return true;
}

std::filesystem::path resolveTargetDir(const std::filesystem::path& sourceDir, const std::string& rawTarget)
{
    const std::string expanded = resolveKnownPath(rawTarget);
    if (expanded.empty())
        return {};
    std::filesystem::path target = winshun::fsPath(expanded);
    if (target.is_relative())
        target = sourceDir / target;
    return target.lexically_normal();
}

bool moveWithShell(const std::filesystem::path& from, const std::filesystem::path& to)
{
    using Microsoft::WRL::ComPtr;
    ComPtr<IFileOperation> op;
    if (FAILED(::CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&op))))
        return false;
    op->SetOperationFlags(FOF_NO_UI | FOFX_NOCOPYHOOKS | FOF_ALLOWUNDO | FOF_SILENT | FOF_NOCONFIRMATION | FOF_NOCONFIRMMKDIR);
    ComPtr<IShellItem> srcItem;
    ComPtr<IShellItem> dstFolder;
    if (FAILED(::SHCreateItemFromParsingName(from.c_str(), nullptr, IID_PPV_ARGS(&srcItem))))
        return false;
    if (FAILED(::SHCreateItemFromParsingName(to.parent_path().c_str(), nullptr, IID_PPV_ARGS(&dstFolder))))
        return false;
    if (FAILED(op->MoveItem(srcItem.Get(), dstFolder.Get(), to.filename().c_str(), nullptr)))
        return false;
    if (FAILED(op->PerformOperations()))
        return false;
    BOOL aborted = FALSE;
    if (SUCCEEDED(op->GetAnyOperationsAborted(&aborted)) && aborted)
        return false;
    return true;
}

bool moveFileSafe(const std::filesystem::path& from, const std::filesystem::path& to, bool useShellOp, std::string* error)
{
    if (useShellOp && moveWithShell(from, to))
        return true;
    if (::MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH))
        return true;
    if (error)
        *error = "MoveFileExW failed (" + std::to_string(::GetLastError()) + ")";
    return false;
}

bool saveUndoHistory(const std::filesystem::path& dataDir, const std::vector<UndoBatch>& batches)
{
    Json::Array arr;
    for (const UndoBatch& b : batches) {
        Json::Array moves;
        for (const UndoMove& m : b.moves)
            moves.push_back(Json::Object {{"from", m.from}, {"to", m.to}, {"identity", m.identity}});
        Json::Array dirs;
        for (const std::string& d : b.createdDirs)
            dirs.push_back(d);
        arr.push_back(Json::Object {
            {"id", b.id},
            {"desktop", b.desktop},
            {"storageParent", b.storageParent},
            {"timestampSec", static_cast<long long>(b.timestampSec)},
            {"moves", Json(std::move(moves))},
            {"createdDirs", Json(std::move(dirs))},
        });
    }
    const std::filesystem::path file = dataDir / L"undo.json";
    std::error_code ec;
    std::filesystem::create_directories(dataDir, ec);
    const std::filesystem::path tmp = dataDir / L"undo.json.tmp";
    const std::string dump = Json(Json::Object {{"batches", Json(std::move(arr))}}).dump();
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out)
            return false;
        out.write(dump.data(), static_cast<std::streamsize>(dump.size()));
        out.close();
        if (!out)
            return false;
    }
    return ::MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}

} // namespace

bool wildcardMatch(const std::wstring& text, const std::wstring& pattern)
{
    const std::wstring s = lowerWide(text);
    const std::wstring p = lowerWide(pattern);
    std::size_t si = 0, pi = 0;
    std::size_t star = std::wstring::npos;
    std::size_t match = 0;
    while (si < s.size()) {
        if (pi < p.size() && (p[pi] == L'?' || p[pi] == s[si])) {
            ++si;
            ++pi;
        } else if (pi < p.size() && p[pi] == L'*') {
            star = pi++;
            match = si;
        } else if (star != std::wstring::npos) {
            pi = star + 1;
            si = ++match;
        } else {
            return false;
        }
    }
    while (pi < p.size() && p[pi] == L'*')
        ++pi;
    return pi == p.size();
}

std::filesystem::path uniqueDestination(const std::filesystem::path& targetDir, const std::wstring& fileName,
    const std::vector<std::filesystem::path>& reserved, bool* renamed)
{
    auto taken = [&](const std::filesystem::path& candidate) {
        std::error_code ec;
        if (std::filesystem::exists(candidate, ec))
            return true;
        const std::wstring key = canonicalKey(candidate);
        return std::ranges::any_of(reserved, [&](const std::filesystem::path& r) { return canonicalKey(r) == key; });
    };

    const std::filesystem::path first = targetDir / fileName;
    if (!taken(first)) {
        if (renamed) *renamed = false;
        return first;
    }

    const std::filesystem::path fn(fileName);
    const std::wstring stem = fn.stem().wstring();
    const std::wstring ext = fn.extension().wstring();
    for (int i = 2; i < 10'000; ++i) {
        const std::filesystem::path candidate = targetDir / (stem + L" (" + std::to_wstring(i) + L")" + ext);
        if (!taken(candidate)) {
            if (renamed) *renamed = true;
            return candidate;
        }
    }
    if (renamed) *renamed = true;
    return targetDir / (stem + L"-" + winshun::wide(makeId("f")) + ext);
}

OrganizePlan planOrganize(const std::vector<OrganizeRule>& rules, std::int64_t nowUnixSec)
{
    OrganizePlan plan;
    const std::int64_t now = nowUnixSec > 0 ? nowUnixSec : static_cast<std::int64_t>(std::time(nullptr));

    // Collect distinct source folders referenced by enabled rules.
    std::vector<std::filesystem::path> sources;
    std::set<std::wstring> seenSources;
    for (const OrganizeRule& r : rules) {
        if (!r.enabled)
            continue;
        const std::string rawSrc = r.sourceFolder.empty() ? "%DESKTOP%" : r.sourceFolder;
        const std::string resolved = resolveKnownPath(rawSrc);
        if (resolved.empty())
            continue;
        const std::filesystem::path p = winshun::fsPath(resolved).lexically_normal();
        const std::wstring key = canonicalKey(p);
        if (seenSources.insert(key).second)
            sources.push_back(p);
    }

    std::vector<std::filesystem::path> reservedTargets;
    std::set<std::wstring> claimedSources;

    for (const std::filesystem::path& srcDir : sources) {
        const std::wstring pattern = (srcDir / L"*").wstring();
        WIN32_FIND_DATAW fd {};
        HANDLE h = ::FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (h == INVALID_HANDLE_VALUE)
            continue;

        const std::wstring srcKey = canonicalKey(srcDir);
        do {
            const std::wstring name(fd.cFileName);
            if (name == L"." || name == L"..")
                continue;
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
                ++plan.skippedReparse;
                continue;
            }
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
                continue;
            if ((fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0
                || lowerWide(name) == L"desktop.ini") {
                ++plan.skippedSystem;
                continue;
            }

            const std::filesystem::path fullPath = (srcDir / name).lexically_normal();
            if (claimedSources.contains(canonicalKey(fullPath)))
                continue;

            std::string ext = winshun::utf8(fullPath.extension().wstring());
            if (!ext.empty() && ext.front() == '.')
                ext.erase(ext.begin());
            ext = lowerAscii(ext);
            const std::int64_t mtime = fileTimeToUnixSec(fd.ftLastWriteTime);

            bool matched = false;
            for (const OrganizeRule& r : rules) {
                const std::string ruleSrcRaw = r.sourceFolder.empty() ? "%DESKTOP%" : r.sourceFolder;
                const std::filesystem::path ruleSrc = winshun::fsPath(resolveKnownPath(ruleSrcRaw)).lexically_normal();
                if (canonicalKey(ruleSrc) != srcKey)
                    continue;
                if (!ruleMatchesFile(r, name, ext, mtime, now))
                    continue;
                const std::filesystem::path targetDir = resolveTargetDir(srcDir, r.targetFolder);
                if (targetDir.empty() || canonicalKey(targetDir) == srcKey)
                    continue;

                // Never organize into a symlink/junction target directory.
                const DWORD targetAttrs = ::GetFileAttributesW(targetDir.c_str());
                if (targetAttrs != INVALID_FILE_ATTRIBUTES && (targetAttrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
                    ++plan.skippedReparse;
                    matched = true;
                    break;
                }

                bool renamed = false;
                const std::filesystem::path dstPath = uniqueDestination(targetDir, name, reservedTargets, &renamed);
                reservedTargets.push_back(dstPath);
                claimedSources.insert(canonicalKey(fullPath));
                plan.moves.push_back(PlannedMove {
                    .from = fullPath,
                    .to = dstPath,
                    .ruleId = r.id,
                    .ruleName = r.name,
                    .renamedForCollision = renamed,
                });
                matched = true;
                break;
            }
            if (!matched)
                ++plan.skippedUnmatched;
        } while (::FindNextFileW(h, &fd));
        ::FindClose(h);
    }
    return plan;
}

OrganizePlan planNativeDesktop(const LayoutState& layout, const std::filesystem::path& desktop)
{
    OrganizePlan plan;
    plan.nativeDesktop = true;
    plan.desktop = desktop;
    plan.storageParent = layout.storageParent;
    if (!layout.nativeDesktop || !desktop.is_absolute())
        return plan;
    const auto storage = storageRoot(layout.storageParent, desktop);
    std::map<std::string, std::string> categories;
    for (const auto& box : layout.boxes) {
        for (const auto& tab : box.tabs) {
            const auto key = storageCategory(tab);
            if (key.empty() || key == "folders")
                continue;
            if (!safeStorageDirectory(storage / winshun::wide(key), false, layout.storageParent)) {
                plan.storageUnavailable = true;
                return plan;
            }
            categories.emplace(key, tab.title);
        }
    }
    std::vector<std::filesystem::path> reserved;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(desktop, ec), end; !ec && it != end; it.increment(ec)) {
        const auto& file = it->path();
        const auto name = file.filename().wstring();
        auto ext = lowerWide(file.extension().wstring());
        if (!ext.empty())
            ext.erase(0, 1);
        if (lowerWide(name) == L"desktop.ini" || name.starts_with(L"~$") || ext == L"tmp" || ext == L"part"
            || ext == L"crdownload" || ext == L"download" || layout.desktopIcons.contains(file.wstring()))
            continue;
        const auto category = std::ranges::find_if(categories, [&](const auto& entry) {
            return matchesCategoryFilter(entry.first, false, ext);
        });
        if (category == categories.end())
            continue;
        const auto folder = storage / winshun::wide(category->first);
        const auto id = identityOf(FileHandle(file).value);
        if (id.empty())
            continue;
        bool renamed = false;
        const auto target = uniqueDestination(folder, name, reserved, &renamed);
        reserved.push_back(target);
        plan.moves.push_back({file, target, category->first, category->second, renamed, id});
    }
    return plan;
}

namespace {

bool differentDrive(const std::filesystem::path& from, const std::filesystem::path& to)
{
    return _wcsicmp(from.root_name().c_str(), to.root_name().c_str()) != 0;
}

// Remember which file Windows actually created. A same-sized replacement
// between CopyFileEx and reopening the destination must not count as our copy.
struct CopyTarget {
    const std::atomic<bool>* stopping;
    BY_HANDLE_FILE_INFORMATION info {};

    static DWORD CALLBACK progress(LARGE_INTEGER, LARGE_INTEGER, LARGE_INTEGER, LARGE_INTEGER,
        DWORD stream, DWORD reason, HANDLE, HANDLE target, LPVOID context)
    {
        auto& copy = *static_cast<CopyTarget*>(context);
        if (copy.stopping && *copy.stopping)
            return PROGRESS_CANCEL;
        if (stream == 1 && reason == CALLBACK_STREAM_SWITCH && !::GetFileInformationByHandle(target, &copy.info))
            return PROGRESS_CANCEL;
        return PROGRESS_CONTINUE;
    }

    bool matches(HANDLE file) const
    {
        BY_HANDLE_FILE_INFORMATION now {};
        return ::GetFileInformationByHandle(file, &now) && info.dwVolumeSerialNumber == now.dwVolumeSerialNumber
            && info.nFileIndexHigh == now.nFileIndexHigh && info.nFileIndexLow == now.nFileIndexLow;
    }
};

// Across drives a rename cannot preserve the file ID. Lock the source while
// copying, then verify it again under a delete handle. Never remove it until
// the new copy is flushed, held against replacement and recorded for undo.
template<class Record>
bool copyIdentified(const std::filesystem::path& from, const std::filesystem::path& to,
    const std::string& expected, const std::atomic<bool>* stopping, Record record)
{
    CopyTarget target {stopping};
    FILE_BASIC_INFO before {};
    LARGE_INTEGER size {};
    {
        FileHandle source(from, GENERIC_READ, FILE_SHARE_READ);
        if (expected.empty() || identityOf(source.value) != expected
            || !::GetFileInformationByHandleEx(source.value, FileBasicInfo, &before, sizeof(before))
            || (before.FileAttributes & FILE_ATTRIBUTE_READONLY) || !::GetFileSizeEx(source.value, &size)
            || !::CopyFileExW(from.c_str(), to.c_str(), CopyTarget::progress, &target, nullptr, COPY_FILE_FAIL_IF_EXISTS))
            return false;
    }
    FileHandle source(from, DELETE, FILE_SHARE_READ);
    FileHandle copy(to, GENERIC_WRITE, FILE_SHARE_READ);
    const auto newId = identityOf(copy.value);
    FILE_BASIC_INFO after {};
    LARGE_INTEGER copied {};
    if (newId.empty() || !target.matches(copy.value) || identityOf(source.value) != expected
        || !::GetFileInformationByHandleEx(source.value, FileBasicInfo, &after, sizeof(after))
        || after.ChangeTime.QuadPart != before.ChangeTime.QuadPart
        || !::GetFileSizeEx(copy.value, &copied) || copied.QuadPart != size.QuadPart
        || !::FlushFileBuffers(copy.value) || !record(newId))
        return false; // If either copy might have changed, preserve both.
    FILE_DISPOSITION_INFO disposition {TRUE};
    return ::SetFileInformationByHandle(source.value, FileDispositionInfo, &disposition, sizeof(disposition)) != FALSE;
}

} // namespace

static OrganizeResult executeNativePlan(const OrganizePlan& plan, const std::filesystem::path& dataDir,
    const std::atomic<bool>* stopping)
{
    OrganizeResult res;
    bool readable = false;
    auto history = loadUndoHistory(dataDir, &readable);
    if (!readable) {
        res.failed = static_cast<int>(plan.moves.size());
        res.lastError = "undo.json";
        return res;
    }
    UndoBatch batch;
    batch.id = makeId("native");
    batch.desktop = winshun::utf8(plan.desktop.wstring());
    batch.storageParent = plan.storageParent;
    batch.timestampSec = static_cast<std::int64_t>(std::time(nullptr));
    for (const auto& m : plan.moves) {
        if (m.identity.empty() || m.from.parent_path() != plan.desktop
            || m.to.parent_path().parent_path() != storageRoot(plan.storageParent, plan.desktop)
            || !safeStorageDirectory(m.to.parent_path(), false, plan.storageParent) || ::GetFileAttributesW(m.to.c_str()) != INVALID_FILE_ATTRIBUTES) {
            ++res.failed;
            continue;
        }
        batch.moves.push_back({winshun::utf8(m.from.wstring()), winshun::utf8(m.to.wstring()), m.identity});
    }
    if (!batch.moves.empty()) {
        history.push_back(batch);
        if (!saveUndoHistory(dataDir, history)) {
            res.failed = static_cast<int>(plan.moves.size());
            res.lastError = "undo.json";
            return res;
        }
        for (auto& move : history.back().moves) {
            const auto from = winshun::fsPath(move.from);
            const auto to = winshun::fsPath(move.to);
            const auto record = [&](const std::string& id) {
                move.identity = id;
                if (saveUndoHistory(dataDir, history))
                    return true;
                res.lastError = "undo.json";
                return false;
            };
            if ((!stopping || !*stopping) && safeStorageDirectory(to.parent_path(), true, plan.storageParent)
                && (differentDrive(from, to) ? copyIdentified(from, to, move.identity, stopping, record)
                                             : renameIdentified(from, to, move.identity))) {
                res.completed.push_back(move);
                ++res.moved;
            } else {
                ++res.failed;
            }
        }
        if (res.completed.empty())
            history.pop_back();
        else {
            res.batchId = batch.id;
            history.back().moves = res.completed;
        }
        // The durable intent remains recoverable even if this final write fails.
        if (!saveUndoHistory(dataDir, history))
            res.lastError = "undo.json";
    }
    if (res.failed && res.lastError.empty())
        res.lastError = "Check names, file locks and folder permissions";
    return res;
}

OrganizeResult executeOrganizePlan(const OrganizePlan& plan, const std::filesystem::path& dataDir, bool useShellOp,
    const std::atomic<bool>* stopping)
{
    OrganizeResult res;
    if (plan.moves.empty())
        return res;

    const std::lock_guard lock(operationMutex);
    if (plan.nativeDesktop)
        return executeNativePlan(plan, dataDir, stopping);

    bool readable = false;
    auto history = loadUndoHistory(dataDir, &readable);
    if (!readable) {
        res.failed = static_cast<int>(plan.moves.size());
        res.lastError = "undo.json";
        return res;
    }

    // Ensure COM STA is initialized on the caller thread so IFileOperation works
    // and registers moves with Explorer's Ctrl+Z undo stack.
    struct ComGuard {
        HRESULT hr = E_FAIL;
        explicit ComGuard(bool enable)
        {
            if (enable)
                hr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        }
        ~ComGuard()
        {
            if (SUCCEEDED(hr))
                ::CoUninitialize();
        }
    };
    const ComGuard comGuard(useShellOp);

    UndoBatch batch;
    batch.id = makeId("u");
    batch.timestampSec = static_cast<std::int64_t>(std::time(nullptr));

    std::set<std::wstring> createdSet;
    for (const PlannedMove& m : plan.moves) {
        std::error_code ec;
        const std::filesystem::path targetDir = m.to.parent_path();
        const bool existedBefore = std::filesystem::exists(targetDir, ec);
        if (!existedBefore) {
            std::filesystem::create_directories(targetDir, ec);
            if (ec) {
                ++res.failed;
                res.lastError = "create_directories failed: " + ec.message();
                continue;
            }
            if (createdSet.insert(canonicalKey(targetDir)).second)
                batch.createdDirs.push_back(winshun::utf8(targetDir.wstring()));
        }

        // Re-verify destination didn't appear between plan and execution.
        std::filesystem::path finalDst = m.to;
        if (std::filesystem::exists(finalDst, ec))
            finalDst = uniqueDestination(targetDir, m.to.filename().wstring(), {});

        std::string err;
        if (moveFileSafe(m.from, finalDst, useShellOp, &err)) {
            ++res.moved;
            batch.moves.push_back(UndoMove {
                .from = winshun::utf8(m.from.wstring()),
                .to = winshun::utf8(finalDst.wstring()),
            });
        } else {
            ++res.failed;
            res.lastError = err;
        }
    }

    if (!batch.moves.empty()) {
        res.batchId = batch.id;
        history.push_back(std::move(batch));
        // Native moves also carry recovery information. Never expire that
        // information as a side effect of organizing by a custom rule.
        const auto ordinary = [](const UndoBatch& b) { return !b.id.starts_with("native-"); };
        if (std::ranges::count_if(history, ordinary) > 20)
            history.erase(std::ranges::find_if(history, ordinary));
        if (!saveUndoHistory(dataDir, history))
            res.lastError = "undo.json";
    }
    return res;
}

std::vector<UndoBatch> loadUndoHistory(const std::filesystem::path& dataDir, bool* readable)
{
    if (readable)
        *readable = false;
    std::vector<UndoBatch> out;
    const std::filesystem::path file = dataDir / L"undo.json";
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        std::error_code ec;
        if (readable)
            *readable = !std::filesystem::exists(file, ec) && !ec;
        return out;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto parsed = Json::parse(text);
    if (!parsed || !(*parsed)["batches"].isArray())
        return out;
    if (readable)
        *readable = true;
    for (const Json& bj : (*parsed)["batches"].toArray()) {
        if (!bj.isObject())
            continue;
        UndoBatch b;
        b.id = bj["id"].toString();
        b.desktop = bj["desktop"].toString();
        b.storageParent = bj["storageParent"].toString();
        b.timestampSec = bj["timestampSec"].toInt(0);
        for (const Json& mj : bj["moves"].toArray()) {
            const std::string from = mj["from"].toString();
            const std::string to = mj["to"].toString();
            if (!from.empty() && !to.empty())
                b.moves.push_back(UndoMove {from, to, mj["identity"].toString()});
        }
        for (const Json& dj : bj["createdDirs"].toArray()) {
            if (dj.isString() && !dj.toString().empty())
                b.createdDirs.push_back(dj.toString());
        }
        if (!b.moves.empty())
            out.push_back(std::move(b));
    }
    return out;
}

UndoResult undoLastOrganize(const std::filesystem::path& dataDir, const std::atomic<bool>* stopping)
{
    const std::lock_guard lock(operationMutex);
    UndoResult res;
    auto history = loadUndoHistory(dataDir);
    if (history.empty())
        return res;
    const UndoBatch batch = std::move(history.back());
    history.pop_back();
    res.batchId = batch.id;

    UndoBatch retry = batch;
    retry.moves.clear();
    // Reverse order of moves.
    for (auto it = batch.moves.rbegin(); it != batch.moves.rend(); ++it) {
        const std::filesystem::path current = winshun::fsPath(it->to);
        const std::filesystem::path orig = winshun::fsPath(it->from);
        std::error_code ec;
        if (!it->identity.empty()) {
            // Older desktop batches had no parent: only the original desktop was allowed.
            if ((!batch.desktop.empty() && winshun::fsPath(batch.desktop) != orig.parent_path())
                || (!batch.storageParent.empty() && batch.desktop.empty())
                || current.parent_path().parent_path() != storageRoot(batch.storageParent, orig.parent_path())) {
                ++res.failed;
                retry.moves.push_back(*it);
                continue;
            }
            if (identityOf(FileHandle(orig).value) == it->identity)
                continue; // Interrupted before this move, or already restored.
            if ((!stopping || !*stopping) && safeStorageDirectory(current.parent_path(), false, batch.storageParent)
                && (differentDrive(current, orig) ? copyIdentified(current, orig, it->identity, stopping, [](const auto&) { return true; })
                                                  : renameIdentified(current, orig, it->identity))) {
                ++res.restored;
            } else {
                ++res.failed;
                retry.moves.push_back(*it);
                res.lastError = "Check original name, identity and folder permissions";
            }
            continue;
        }
        if (!std::filesystem::exists(current, ec)) {
            ++res.skipped;
            continue;
        }
        if (orig.has_parent_path())
            std::filesystem::create_directories(orig.parent_path(), ec);
        std::filesystem::path restoreTarget = orig;
        if (std::filesystem::exists(restoreTarget, ec))
            restoreTarget = uniqueDestination(orig.parent_path(), orig.filename().wstring(), {});

        std::string err;
        if (moveFileSafe(current, restoreTarget, false, &err)) {
            ++res.restored;
        } else {
            ++res.failed;
            res.lastError = err;
        }
    }

    if (!retry.moves.empty()) {
        std::ranges::reverse(retry.moves);
        history.push_back(std::move(retry));
    }

    // Remove directories that were created by this batch ONLY if they are now empty
    // and not reparse points.
    for (auto it = batch.createdDirs.rbegin(); it != batch.createdDirs.rend(); ++it) {
        const std::filesystem::path dir = winshun::fsPath(*it);
        const DWORD attrs = ::GetFileAttributesW(dir.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
            continue;
        std::error_code ec;
        if (std::filesystem::is_directory(dir, ec) && std::filesystem::is_empty(dir, ec)) {
            if (::RemoveDirectoryW(dir.c_str()))
                ++res.removedEmptyDirs;
        }
    }

    saveUndoHistory(dataDir, history);
    return res;
}

} // namespace deskbox
