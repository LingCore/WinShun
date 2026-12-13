#include "RecentFolders.h"

#include <QDir>

#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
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

DWORD attributesOf(const QString& path)
{
    return ::GetFileAttributesW(reinterpret_cast<const wchar_t*>(path.utf16()));
}

qint64 fileTimeToUnixMs(const FILETIME& ft)
{
    ULARGE_INTEGER u {ft.dwLowDateTime, ft.dwHighDateTime};
    constexpr ULONGLONG kEpochDiff = 116444736000000000ULL; // 1601-01-01 to 1970-01-01 in 100 ns ticks
    return u.QuadPart > kEpochDiff ? static_cast<qint64>((u.QuadPart - kEpochDiff) / 10000ULL) : 0;
}

std::vector<TimedPath> timedShortcutsNewestFirst(const QString& folder, int max)
{
    struct Found {
        std::wstring name;
        FILETIME written;
    };
    std::vector<Found> found;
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
        [](const Found& a, const Found& b) { return ::CompareFileTime(&a.written, &b.written) > 0; });
    std::vector<TimedPath> paths;
    const std::size_t limit = std::min<std::size_t>(found.size(), static_cast<std::size_t>(std::max(0, max)));
    paths.reserve(limit);
    for (std::size_t i = 0; i < limit; ++i)
        paths.push_back({QString::fromStdWString(base + L"\\" + found[i].name), fileTimeToUnixMs(found[i].written)});
    return paths;
}

// Windows' Recent folder: the shortcuts the file dialogs of all programs add
// to (what they open and save), and File Explorer too. Empty while Windows
// keeps no such list.
QString windowsRecentFolder()
{
    PWSTR dir = nullptr;
    if (FAILED(::SHGetKnownFolderPath(FOLDERID_Recent, KF_FLAG_DONT_VERIFY, nullptr, &dir)))
        return {};
    const QString recent = QString::fromWCharArray(dir);
    ::CoTaskMemFree(dir);
    return recent;
}

// What shortcut files point at, read from the files alone (no Resolve): a
// target on a server that is gone costs nothing here.
class ShortcutTargets {
public:
    // Empty: no file behind it (Control Panel and the like). nullopt: the
    // shortcut could not be read (being written, say).
    std::optional<QString> of(const QString& shortcut)
    {
        if (!m_file) {
            if (FAILED(::CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_link)))
                || FAILED(m_link.As(&m_file)))
                return std::nullopt;
            m_buffer.assign(32768, L'\0');
        }
        if (FAILED(m_file->Load(reinterpret_cast<const wchar_t*>(shortcut.utf16()), STGM_READ)))
            return std::nullopt;
        if (m_link->GetPath(m_buffer.data(), static_cast<int>(m_buffer.size()), nullptr, 0) != S_OK)
            return QString();
        return QString::fromWCharArray(m_buffer.c_str());
    }

private:
    ComPtr<IShellLinkW> m_link;
    ComPtr<IPersistFile> m_file;
    std::wstring m_buffer;
};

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

Reader::Reader(QString shortcuts)
    : m_shortcuts(std::move(shortcuts))
{
}

QString Reader::folderOf(const QString& path, const LocalDrives& drives, const Known& before, bool& file)
{
    file = false;
    if (!drives.contain(path))
        return {};
    auto known = m_known.attributes.constFind(path);
    if (known == m_known.attributes.cend()) {
        const auto was = before.attributes.constFind(path);
        known = m_known.attributes.insert(path, was != before.attributes.cend() ? *was : attributesOf(path));
    }
    if (*known == INVALID_FILE_ATTRIBUTES)
        return {};
    if (*known & FILE_ATTRIBUTE_DIRECTORY)
        return path;
    file = true;
    return parentOf(path);
}

QList<TimedPath> Reader::shortcutFolders(
    int max, const LocalDrives& drives, const Known& before, const ListFile& listFile, QList<TimedPath>& files)
{
    const QString directory = m_shortcuts.isEmpty() ? windowsRecentFolder() : m_shortcuts;
    if (directory.isEmpty() || (m_shortcuts.isEmpty() && onlyOwnRecent()))
        return {};
    ShortcutTargets targets;
    QList<TimedPath> folders;
    for (const TimedPath& file : timedShortcutsNewestFirst(directory, 100)) {
        if (folders.size() >= max)
            break;
        Shortcut shortcut;
        if (const auto was = before.shortcuts.constFind(file.path);
            was != before.shortcuts.cend() && was->writtenMs == file.lastMs) {
            shortcut = *was;
        } else if (std::optional<QString> target = targets.of(file.path)) {
            shortcut = {file.lastMs, std::move(*target)};
        } else {
            continue; // the next read tries again
        }
        m_known.shortcuts.insert(file.path, shortcut);
        bool isFile = false;
        const QString folder = folderOf(shortcut.target, drives, before, isFile);
        if (folder.isEmpty())
            continue;
        if (isFile && listFile && listFile(shortcut.target))
            files.append({shortcut.target, file.lastMs});
        const bool seen = std::ranges::any_of(
            folders, [&](const TimedPath& existing) { return existing.path.compare(folder, Qt::CaseInsensitive) == 0; });
        if (!seen)
            folders.append({folder, file.lastMs});
    }
    return folders;
}

QStringList Reader::read(const QList<TimedPath>& history, int max, const ListFile& listFile, QStringList* files)
{
    if (max <= 0)
        return {};
    const LocalDrives drives;
    const Known before = std::exchange(m_known, {});
    // The folders of what was opened through Win顺 (or the folders themselves).
    QList<TimedPath> ours;
    QList<TimedPath> ourFiles;
    for (const TimedPath& item : history) {
        if (ours.size() >= max)
            break;
        bool isFile = false;
        const QString path = QDir::toNativeSeparators(item.path);
        const QString folder = folderOf(path, drives, before, isFile);
        if (folder.isEmpty())
            continue;
        if (isFile && listFile && listFile(path))
            ourFiles.append({path, item.lastMs});
        const auto existing = std::ranges::find_if(
            ours, [&](const TimedPath& e) { return e.path.compare(folder, Qt::CaseInsensitive) == 0; });
        if (existing == ours.end())
            ours.append({folder, item.lastMs});
        else if (item.lastMs > existing->lastMs)
            existing->lastMs = item.lastMs;
    }
    QList<TimedPath> windowsFiles;
    const QList<TimedPath> windows = shortcutFolders(max, drives, before, listFile, windowsFiles);
    if (files)
        *files = mergeRecent(windowsFiles, ourFiles, max);
    return mergeRecent(windows, ours, max);
}

void Reader::recheck()
{
    const LocalDrives drives;
    for (auto it = m_known.attributes.begin(); it != m_known.attributes.end(); ++it)
        it.value() = drives.contain(it.key()) ? attributesOf(it.key()) : INVALID_FILE_ATTRIBUTES;
}

} // namespace ws::recentfolders
