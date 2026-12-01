#include "RecentFolders.h"

#include <QDir>

#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

using Microsoft::WRL::ComPtr;
using namespace Qt::StringLiterals;

namespace ws::recentfolders {

namespace {

// "C:\Users\me\file.txt" -> "C:\Users\me"; "C:\file.txt" -> "C:\".
QString parentOf(const QString& path)
{
    const qsizetype slash = path.lastIndexOf(u'\\');
    return slash < 0 ? QString() : path.left(slash == 2 ? 3 : slash);
}

qint64 fileTimeToUnixMs(const FILETIME& ft)
{
    ULARGE_INTEGER u {ft.dwLowDateTime, ft.dwHighDateTime};
    constexpr ULONGLONG kEpochDiff = 116444736000000000ULL; // 1601-01-01 to 1970-01-01 in 100 ns ticks
    return u.QuadPart > kEpochDiff ? static_cast<qint64>((u.QuadPart - kEpochDiff) / 10000ULL) : 0;
}

std::vector<TimedPath> timedShortcutsNewestFirst(const QString& folder, int max)
{
    struct Shortcut {
        std::wstring name;
        FILETIME written;
    };
    std::vector<Shortcut> found;
    const std::wstring base = QDir::toNativeSeparators(folder).toStdWString();
    WIN32_FIND_DATAW data {};
    const HANDLE find = ::FindFirstFileExW(
        (base + L"\\*.lnk").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE)
        return {};
    do {
        // The pattern also matches "*.lnkx" and the like by the 8.3 rule: the ending checked.
        const std::wstring_view name(data.cFileName);
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY || name.size() < 5
            || ::_wcsicmp(name.data() + name.size() - 4, L".lnk") != 0)
            continue;
        found.push_back({std::wstring(name), data.ftLastWriteTime});
    } while (::FindNextFileW(find, &data));
    ::FindClose(find);
    std::stable_sort(found.begin(), found.end(),
        [](const Shortcut& a, const Shortcut& b) { return ::CompareFileTime(&a.written, &b.written) > 0; });
    std::vector<TimedPath> paths;
    const int limit = std::max(0, max);
    paths.reserve(static_cast<std::size_t>(std::min<std::size_t>(found.size(), static_cast<std::size_t>(limit))));
    for (const Shortcut& s : found) {
        if (static_cast<int>(paths.size()) >= limit)
            break;
        paths.push_back({QString::fromStdWString(base + L"\\" + s.name), fileTimeToUnixMs(s.written)});
    }
    return paths;
}

// The folders of what Windows lists as opened lately, newest first: the
// shortcuts in the Recent folder, which the file dialogs of all programs add
// to (what they open and save), and File Explorer too (the folders opened
// in it). Empty while Windows keeps no such list. Needs COM.
QList<TimedPath> windowsRecentFolders(int max, const LocalDrives& drives)
{
    PWSTR dir = nullptr;
    if (FAILED(::SHGetKnownFolderPath(FOLDERID_Recent, KF_FLAG_DONT_VERIFY, nullptr, &dir)))
        return {};
    const QString recent = QString::fromWCharArray(dir);
    ::CoTaskMemFree(dir);
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    if (FAILED(::CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))
        || FAILED(link.As(&file)))
        return {};
    // Load and GetPath read the shortcut file alone (no Resolve): a target on
    // a server that is gone costs nothing here, and folderOf looks only at
    // local drives.
    std::wstring target(32768, L'\0');
    QList<TimedPath> folders;
    for (const TimedPath& shortcut : timedShortcutsNewestFirst(recent, 100)) {
        if (folders.size() >= max)
            break;
        const std::wstring name = shortcut.path.toStdWString();
        if (FAILED(file->Load(name.c_str(), STGM_READ))
            || link->GetPath(target.data(), static_cast<int>(target.size()), nullptr, 0) != S_OK)
            continue; // S_FALSE: no file behind it (Control Panel and the like)
        const QString folder = folderOf(QString::fromWCharArray(target.c_str()), drives);
        if (folder.isEmpty())
            continue;
        const bool seen = std::ranges::any_of(
            folders, [&](const TimedPath& existing) { return existing.path.compare(folder, Qt::CaseInsensitive) == 0; });
        if (!seen)
            folders.append({folder, shortcut.lastMs});
    }
    return folders;
}

QStringList interleaved(const QStringList& a, const QStringList& b, int max)
{
    QStringList out;
    for (qsizetype i = 0; out.size() < max && (i < a.size() || i < b.size()); ++i) {
        for (const QStringList* list : {&a, &b}) {
            if (i < list->size() && out.size() < max && !out.contains(list->at(i), Qt::CaseInsensitive))
                out.append(list->at(i));
        }
    }
    return out;
}

bool onlyOwnRecent()
{
    // For screenshots on a profile (tools/screenshots): WINSHUN_RECENT=own
    // leaves out Windows' list, which is this user's and not the profile's.
    wchar_t only[8] {};
    return ::GetEnvironmentVariableW(L"WINSHUN_RECENT", only, 8) > 0 && std::wstring_view(only) == L"own";
}

} // namespace

std::vector<QString> shortcutsNewestFirst(const QString& folder, int max)
{
    const std::vector<TimedPath> timed = timedShortcutsNewestFirst(folder, max);
    std::vector<QString> paths;
    paths.reserve(timed.size());
    for (const TimedPath& entry : timed)
        paths.push_back(entry.path);
    return paths;
}

LocalDrives::LocalDrives()
{
    const DWORD present = ::GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (!(present & (1u << i)))
            continue;
        const wchar_t root[] {static_cast<wchar_t>(L'A' + i), L':', L'\\', L'\0'};
        const UINT type = ::GetDriveTypeW(root);
        if (type != DRIVE_REMOTE && type != DRIVE_NO_ROOT_DIR && type != DRIVE_UNKNOWN)
            m_mask |= 1u << i;
    }
}

bool LocalDrives::contain(const QString& path) const
{
    if (path.size() < 3 || path[1] != u':' || path[2] != u'\\')
        return false;
    const char16_t letter = path[0].toUpper().unicode();
    return letter >= u'A' && letter <= u'Z' && (m_mask & (1u << (letter - u'A')));
}

QString folderOf(const QString& path, const LocalDrives& drives)
{
    const DWORD attributes
        = drives.contain(path) ? ::GetFileAttributesW(reinterpret_cast<const wchar_t*>(path.utf16())) : INVALID_FILE_ATTRIBUTES;
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return {};
    return (attributes & FILE_ATTRIBUTE_DIRECTORY) ? path : parentOf(path);
}

QStringList mergeRecent(const QList<TimedPath>& windows, const QList<TimedPath>& ours, int max)
{
    if (max <= 0)
        return {};
    const auto normalized = [](QString path) {
        while (path.size() > 3 && (path.endsWith(u'\\') || path.endsWith(u'/')))
            path.chop(1);
        return path;
    };
    struct Entry {
        QString path;
        qint64 lastMs = 0;
        bool fromOurs = false;
        qsizetype order = 0;
    };
    std::vector<Entry> merged;
    merged.reserve(static_cast<std::size_t>(windows.size() + ours.size()));
    const auto add = [&](const TimedPath& item, bool fromOurs, qsizetype order) {
        const QString path = normalized(item.path);
        if (path.isEmpty())
            return;
        const auto existing = std::ranges::find_if(
            merged, [&](const Entry& e) { return e.path.compare(path, Qt::CaseInsensitive) == 0; });
        if (existing != merged.end()) {
            if (item.lastMs > existing->lastMs) {
                existing->lastMs = item.lastMs;
                existing->fromOurs = fromOurs;
                existing->order = order;
            } else if (item.lastMs == existing->lastMs && fromOurs && !existing->fromOurs) {
                existing->fromOurs = true;
                existing->order = order;
            }
            return;
        }
        merged.push_back({path, std::max<qint64>(0, item.lastMs), fromOurs, order});
    };
    for (qsizetype i = 0; i < ours.size(); ++i)
        add(ours[i], true, i);
    for (qsizetype i = 0; i < windows.size(); ++i)
        add(windows[i], false, i);

    std::vector<Entry> timed;
    QStringList untimedWindows;
    QStringList untimedOurs;
    for (const Entry& e : merged) {
        if (e.lastMs > 0)
            timed.push_back(e);
        else if (e.fromOurs)
            untimedOurs.append(e.path);
        else
            untimedWindows.append(e.path);
    }
    std::ranges::stable_sort(timed, [](const Entry& a, const Entry& b) {
        if (a.lastMs != b.lastMs)
            return a.lastMs > b.lastMs;
        if (a.fromOurs != b.fromOurs)
            return a.fromOurs;
        return a.order < b.order;
    });

    QStringList out;
    out.reserve(std::min<qsizetype>(max, static_cast<qsizetype>(merged.size())));
    for (const Entry& e : timed) {
        if (out.size() >= max)
            return out;
        out.append(e.path);
    }
    if (out.size() < max) {
        const QStringList tail = interleaved(untimedWindows, untimedOurs, max - static_cast<int>(out.size()));
        out.append(tail);
    }
    return out;
}

QStringList recent(const QList<TimedPath>& history, int max)
{
    if (max <= 0)
        return {};
    const LocalDrives drives;
    // The folders of what was opened through Win顺 (or the folders themselves).
    QList<TimedPath> ours;
    for (const TimedPath& item : history) {
        if (ours.size() >= max)
            break;
        const QString folder = folderOf(QDir::toNativeSeparators(item.path), drives);
        if (folder.isEmpty())
            continue;
        const auto existing = std::ranges::find_if(
            ours, [&](const TimedPath& e) { return e.path.compare(folder, Qt::CaseInsensitive) == 0; });
        if (existing == ours.end())
            ours.append({folder, item.lastMs});
        else if (item.lastMs > existing->lastMs)
            existing->lastMs = item.lastMs;
    }
    if (onlyOwnRecent())
        return mergeRecent({}, ours, max);
    return mergeRecent(windowsRecentFolders(max, drives), ours, max);
}

QStringList recent(const QStringList& history, int max)
{
    if (max <= 0)
        return {};
    const LocalDrives drives;
    QStringList ours;
    for (const QString& item : history) {
        if (ours.size() >= max)
            break;
        const QString folder = folderOf(QDir::toNativeSeparators(item), drives);
        if (!folder.isEmpty() && !ours.contains(folder, Qt::CaseInsensitive))
            ours.append(folder);
    }
    if (onlyOwnRecent())
        return ours;
    QStringList winFolders;
    for (const TimedPath& entry : windowsRecentFolders(max, drives))
        winFolders.append(entry.path);
    return interleaved(winFolders, ours, max);
}

} // namespace ws::recentfolders
