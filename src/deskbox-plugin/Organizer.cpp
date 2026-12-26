#include "Organizer.h"

#include <shellapi.h>
#include <shobjidl.h>
#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <ctime>
#include <fstream>
#include <iterator>
#include <set>

namespace deskbox {
namespace {

using winshun::Json;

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
            moves.push_back(Json::Object {{"from", m.from}, {"to", m.to}});
        Json::Array dirs;
        for (const std::string& d : b.createdDirs)
            dirs.push_back(d);
        arr.push_back(Json::Object {
            {"id", b.id},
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

OrganizeResult executeOrganizePlan(const OrganizePlan& plan, const std::filesystem::path& dataDir, bool useShellOp)
{
    OrganizeResult res;
    if (plan.moves.empty())
        return res;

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
        auto history = loadUndoHistory(dataDir);
        history.push_back(std::move(batch));
        if (history.size() > 20)
            history.erase(history.begin(), history.begin() + static_cast<std::ptrdiff_t>(history.size() - 20));
        saveUndoHistory(dataDir, history);
    }
    return res;
}

std::vector<UndoBatch> loadUndoHistory(const std::filesystem::path& dataDir)
{
    std::vector<UndoBatch> out;
    const std::filesystem::path file = dataDir / L"undo.json";
    std::ifstream in(file, std::ios::binary);
    if (!in)
        return out;
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto parsed = Json::parse(text);
    if (!parsed || !parsed->isObject())
        return out;
    for (const Json& bj : (*parsed)["batches"].toArray()) {
        if (!bj.isObject())
            continue;
        UndoBatch b;
        b.id = bj["id"].toString();
        b.timestampSec = bj["timestampSec"].toInt(0);
        for (const Json& mj : bj["moves"].toArray()) {
            const std::string from = mj["from"].toString();
            const std::string to = mj["to"].toString();
            if (!from.empty() && !to.empty())
                b.moves.push_back(UndoMove {from, to});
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

UndoResult undoLastOrganize(const std::filesystem::path& dataDir)
{
    UndoResult res;
    auto history = loadUndoHistory(dataDir);
    if (history.empty())
        return res;
    const UndoBatch batch = std::move(history.back());
    history.pop_back();
    res.batchId = batch.id;

    // Reverse order of moves.
    for (auto it = batch.moves.rbegin(); it != batch.moves.rend(); ++it) {
        const std::filesystem::path current = winshun::fsPath(it->to);
        const std::filesystem::path orig = winshun::fsPath(it->from);
        std::error_code ec;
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
