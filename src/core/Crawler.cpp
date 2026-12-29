#include "Crawler.h"

#include "TextUtil.h"
#include "Unc.h"
#include "Win32Util.h"
#include "Wtf8.h"

#include <windows.h>
#include <winioctl.h>

#include <algorithm>
#include <condition_variable>
#include <cstddef>
#include <cstring>
#include <cwctype>
#include <mutex>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <utility>

namespace ws {

namespace {

// \\.\E: with no access rights: asking the drivers about it needs none.
win32::UniqueHandle openVolume(wchar_t letter)
{
    const wchar_t path[] = {L'\\', L'\\', L'.', L'\\', letter, L':', 0};
    return win32::UniqueHandle(::CreateFileW(
        path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
}

// The one disk a volume is on; none for a volume across several.
std::optional<DWORD> diskOf(HANDLE volume)
{
    VOLUME_DISK_EXTENTS extents {}; // room for one: a volume across disks fails with ERROR_MORE_DATA
    DWORD bytes = 0;
    if (::DeviceIoControl(volume, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, &extents, sizeof extents, &bytes,
            nullptr)
        && extents.NumberOfDiskExtents == 1)
        return extents.Extents[0].DiskNumber;
    return std::nullopt;
}

// "E:,F:" in an environment variable names that drive letter.
bool listedIn(const wchar_t* variable, wchar_t letter)
{
    wchar_t value[256] {};
    if (::GetEnvironmentVariableW(variable, value, 256) == 0)
        return false;
    const std::wstring_view listed(value);
    for (std::size_t at = 0; (at = listed.find(L':', at)) != std::wstring_view::npos; ++at) {
        if (at > 0 && std::towupper(listed[at - 1]) == letter)
            return true;
    }
    return false;
}

// Same physical disk as Windows' system volume (or that volume itself).
// Returns std::nullopt when volume/disk extents cannot be queried yet (e.g. a
// partition still mounting or empty media), false only when definitely another disk.
// `volume` may be null: opened only when the drive letter differs from Windows'.
std::optional<bool> sameDiskAsSystem(wchar_t letter, HANDLE volume)
{
    wchar_t windows[MAX_PATH] {};
    if (::GetSystemWindowsDirectoryW(windows, MAX_PATH) < 2 || windows[1] != L':')
        return std::nullopt;
    const auto system = static_cast<wchar_t>(std::towupper(windows[0]));
    if (system == letter)
        return true;
    win32::UniqueHandle owned;
    if (!volume || volume == INVALID_HANDLE_VALUE) {
        owned = openVolume(letter);
        if (!owned.valid())
            return std::nullopt;
        volume = owned.get();
    }
    const std::optional<DWORD> disk = diskOf(volume);
    if (!disk)
        return std::nullopt;
    const win32::UniqueHandle systemVolume = openVolume(system);
    if (!systemVolume.valid())
        return std::nullopt;
    const std::optional<DWORD> sysDisk = diskOf(systemVolume.get());
    if (!sysDisk)
        return std::nullopt;
    return *disk == *sysDisk;
}

VolumeLocality probeVolumeLocality(wchar_t letter, UINT type, bool portableOs)
{
    if (listedIn(L"WINSHUN_EXTERNAL", letter))
        return VolumeLocality::External;
    if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE)
        return VolumeLocality::Local;
    wchar_t windows[MAX_PATH] {};
    const bool sameLetter
        = ::GetSystemWindowsDirectoryW(windows, MAX_PATH) >= 2 && windows[1] == L':' && std::towupper(windows[0]) == letter;
    if (sameLetter)
        return VolumeLocality::Local;
    if (type == DRIVE_REMOVABLE)
        return classifyVolumeLocality({type, false, sameDiskAsSystem(letter, nullptr), true, portableOs});
    const win32::UniqueHandle volume = openVolume(letter);
    if (!volume.valid())
        return VolumeLocality::Local;
    alignas(STORAGE_DEVICE_DESCRIPTOR) std::byte buffer[1024] {};
    STORAGE_PROPERTY_QUERY query {StorageDeviceProperty, PropertyStandardQuery, {}};
    DWORD bytes = 0;
    if (!::DeviceIoControl(volume.get(), IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof query, buffer, sizeof buffer,
            &bytes, nullptr)
        || bytes < offsetof(STORAGE_DEVICE_DESCRIPTOR, RawPropertiesLength))
        return VolumeLocality::Local;
    const auto* device = reinterpret_cast<const STORAGE_DEVICE_DESCRIPTOR*>(buffer);
    // UASP enclosures (USB to SATA or NVMe) too: Windows' uaspstor.inf sets
    // BusType 7, BusTypeUsb (stornvme.inf 17, storahci.inf 11).
    // Not SD or MMC: a tablet's own storage is eMMC, and cards say removable.
    // Nor NVMe in a Thunderbolt enclosure: it says nothing of where it is, and
    // the controllers above some laptops' own disks say they can be unplugged.
    const bool removableBusOrMedia
        = device->BusType == BusTypeUsb || device->BusType == BusType1394 || device->RemovableMedia != FALSE;
    if (!removableBusOrMedia)
        return VolumeLocality::Local;
    return classifyVolumeLocality({type, false, sameDiskAsSystem(letter, volume.get()), true, portableOs});
}

} // namespace

bool classifyExternalVolume(const VolumeExternalFacts& facts) noexcept
{
    if (facts.driveType != DRIVE_FIXED && facts.driveType != DRIVE_REMOVABLE)
        return false;
    if (facts.onSystemDisk)
        return false;
    if (facts.driveType == DRIVE_REMOVABLE)
        return true;
    return facts.removableBusOrMedia;
}

VolumeLocality classifyVolumeLocality(const VolumeLocalityFacts& facts) noexcept
{
    if (facts.driveType != DRIVE_FIXED && facts.driveType != DRIVE_REMOVABLE)
        return VolumeLocality::Local;
    if (facts.sameLetterAsSystem || facts.samePhysicalDiskAsSystem == true)
        return VolumeLocality::Local;
    if (facts.driveType == DRIVE_REMOVABLE) {
        if (!facts.samePhysicalDiskAsSystem.has_value() && facts.portableOs)
            return VolumeLocality::Unknown;
        return VolumeLocality::External;
    }
    if (!facts.removableBusOrMedia)
        return VolumeLocality::Local;
    if (!facts.samePhysicalDiskAsSystem.has_value())
        return VolumeLocality::Unknown;
    return VolumeLocality::External;
}

bool isSystemDiskVolume(std::wstring_view root)
{
    if (root.size() < 2 || root[1] != L':')
        return false;
    const auto letter = static_cast<wchar_t>(std::towupper(root[0]));
    return sameDiskAsSystem(letter, nullptr) == true;
}

bool isPortableOperatingSystem()
{
    DWORD value = 0;
    DWORD size = sizeof value;
    return ::RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control", L"PortableOperatingSystem",
               RRF_RT_REG_DWORD, nullptr, &value, &size)
        == ERROR_SUCCESS
        && value != 0;
}

bool isExternalVolume(std::wstring_view root)
{
    if (root.size() < 2 || root[1] != L':')
        return false;
    const auto letter = static_cast<wchar_t>(std::towupper(root[0]));
    if (listedIn(L"WINSHUN_EXTERNAL", letter))
        return true;
    const wchar_t dir[] = {letter, L':', L'\\', 0};
    const UINT type = ::GetDriveTypeW(dir);
    if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE)
        return false;
    return probeVolumeLocality(letter, type, false) != VolumeLocality::Local;
}

bool volumeSelected(std::wstring_view root, const std::optional<std::vector<std::wstring>>& selected)
{
    return !selected || std::any_of(selected->begin(), selected->end(),
        [&](const std::wstring& wanted) { return win32::equalsIgnoreCase(root, wanted); });
}

std::vector<VolumeInfo> listLocalVolumes(bool includeRemovable, const std::vector<std::wstring>& untouched,
    const std::optional<std::vector<std::wstring>>& selected, std::vector<UnreadyVolume>* unready)
{
    std::vector<VolumeInfo> volumes;
    if (unready)
        unready->clear();
    const bool portableOs = isPortableOperatingSystem();
    const DWORD mask = ::GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (!(mask & (1u << i)))
            continue;
        const auto letter = static_cast<wchar_t>(L'A' + i);
        const wchar_t root[] = {letter, L':', L'\\', 0};
        if (!volumeSelected(std::wstring_view(root, 2), selected))
            continue; // do not open or wake a disk the user left out
        if (std::any_of(untouched.begin(), untouched.end(),
                [&](const std::wstring& u) { return win32::equalsIgnoreCase(u, std::wstring_view(root, 2)); }))
            continue;
        const UINT type = ::GetDriveTypeW(root);
        if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE)
            continue;
        const VolumeLocality locality
            = includeRemovable ? VolumeLocality::Local : probeVolumeLocality(letter, type, portableOs);
        if (!includeRemovable && locality == VolumeLocality::External)
            continue; // nothing of ours holds it then: it ejects as it would without Win顺
        if (listedIn(L"WINSHUN_UNREADY", letter)) {
            if (unready)
                unready->push_back({std::wstring(root, 2), ERROR_NOT_READY});
            continue;
        }
        DWORD serial = 0;
        wchar_t fileSystem[MAX_PATH + 1] = {};
        if (!::GetVolumeInformationW(root, nullptr, 0, &serial, nullptr, nullptr, fileSystem, MAX_PATH + 1)) {
            if (unready)
                unready->push_back({std::wstring(root, 2), ::GetLastError()});
            continue; // no media, or not ready
        }
        // Mounted & ready, yet extents still could not match the system disk:
        // keep excluding unknown USB/removable bridges when external drives are off.
        if (!includeRemovable && locality != VolumeLocality::Local)
            continue;
        volumes.push_back({std::wstring(root, 2), serial, std::wstring_view(fileSystem) == L"NTFS"});
    }
    return volumes;
}

bool volumeReadyNow(std::wstring_view root)
{
    if (root.size() < 2 || root[1] != L':')
        return false;
    const auto letter = static_cast<wchar_t>(std::towupper(root[0]));
    if (listedIn(L"WINSHUN_UNREADY", letter))
        return false;
    if (!driveLetterExists(root))
        return false;
    const wchar_t dir[] = {letter, L':', L'\\', 0};
    DWORD serial = 0;
    wchar_t fileSystem[MAX_PATH + 1] = {};
    return ::GetVolumeInformationW(dir, nullptr, 0, &serial, nullptr, nullptr, fileSystem, MAX_PATH + 1) != FALSE;
}

bool driveLetterExists(std::wstring_view root)
{
    if (root.size() < 2 || root[1] != L':')
        return false;
    const auto letter = static_cast<wchar_t>(std::towupper(root[0]));
    return letter >= L'A' && letter <= L'Z' && (::GetLogicalDrives() & (1u << (letter - L'A')));
}

bool hasDirectoryLink(std::wstring_view path, std::wstring_view ancestor)
{
    if (path.size() < 3 || path[1] != L':' || path[2] != L'\\')
        return false;
    std::size_t at = std::max<std::size_t>(2, ancestor.size());
    while (at < path.size()) {
        const auto slash = path.find(L'\\', at + 1);
        const auto end = slash == std::wstring_view::npos ? path.size() : slash;
        WIN32_FIND_DATAW data{};
        const std::wstring part(path.substr(0, end));
        const HANDLE found = ::FindFirstFileW(win32::longPath(part).c_str(), &data);
        if (found == INVALID_HANDLE_VALUE)
            return false;
        ::FindClose(found);
        if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            && IsReparseTagNameSurrogate(data.dwReserved0))
            return true;
        if (slash == std::wstring_view::npos)
            break;
        at = slash;
    }
    return false;
}

std::wstring directoryLinkTarget(std::wstring_view path)
{
    const win32::UniqueHandle h(::CreateFileW(win32::longPath(path).c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!h.valid())
        return {};
    // REPARSE_DATA_BUFFER (ntifs.h, not in the user-mode headers): the tag,
    // then four offsets and lengths in bytes into the path buffer, which
    // follows them (a symbolic link has its flags in between).
    std::vector<std::uint32_t> buffer(MAXIMUM_REPARSE_DATA_BUFFER_SIZE / sizeof(std::uint32_t));
    DWORD bytes = 0;
    if (!::DeviceIoControl(h.get(), FSCTL_GET_REPARSE_POINT, nullptr, 0, buffer.data(),
            static_cast<DWORD>(buffer.size() * sizeof(std::uint32_t)), &bytes, nullptr)
        || bytes < 16)
        return {};
    const auto* data = reinterpret_cast<const std::byte*>(buffer.data());
    const auto word = [&](std::size_t at) {
        std::uint16_t v = 0;
        std::memcpy(&v, data + at, sizeof v);
        return v;
    };
    const std::uint32_t tag = buffer[0];
    bool relative = false;
    std::size_t pathBuffer = 16;
    if (tag == IO_REPARSE_TAG_SYMLINK) {
        if (bytes < 20)
            return {};
        relative = buffer[4] & 1; // SYMLINK_FLAG_RELATIVE
        pathBuffer = 20;
    } else if (tag != IO_REPARSE_TAG_MOUNT_POINT) {
        return {};
    }
    const std::size_t offset = word(8);
    const std::size_t length = word(10);
    if (length == 0 || pathBuffer + offset + length > bytes)
        return {};
    std::wstring target(length / sizeof(wchar_t), L'\0');
    std::memcpy(target.data(), data + pathBuffer + offset, target.size() * sizeof(wchar_t));

    if (relative) {
        // "..\data", from the folder the link is in.
        const std::size_t slash = path.find_last_of(L'\\');
        if (slash == std::wstring_view::npos)
            return {};
        const std::wstring joined = std::wstring(path.substr(0, slash + 1)) + target;
        wchar_t full[32768];
        const DWORD n = ::GetFullPathNameW(joined.c_str(), static_cast<DWORD>(std::size(full)), full, nullptr);
        if (n == 0 || n >= std::size(full))
            return {};
        target.assign(full, n);
    } else if (target.starts_with(L"\\??\\UNC\\")) {
        target = L"\\\\" + target.substr(8);
    } else if (target.starts_with(L"\\??\\Volume{")) {
        // A volume mounted in a folder: by its drive letter, when it has one.
        const std::size_t end = target.find(L'\\', 4);
        const std::wstring volume = L"\\\\?\\" + target.substr(4, end == std::wstring::npos ? std::wstring::npos : end - 4) + L'\\';
        const std::wstring rest = end == std::wstring::npos ? std::wstring() : target.substr(end + 1);
        wchar_t names[1024] = {};
        DWORD needed = 0;
        if (::GetVolumePathNamesForVolumeNameW(volume.c_str(), names, static_cast<DWORD>(std::size(names)), &needed)) {
            for (const wchar_t* name = names; *name; name += std::wcslen(name) + 1) {
                if (std::wcslen(name) == 3 && name[1] == L':') {
                    target = std::wstring(name) + rest;
                    break;
                }
            }
        }
        if (target.starts_with(L"\\??\\"))
            target = volume + rest;
    } else if (target.starts_with(L"\\??\\")) {
        target.erase(0, 4);
    } else {
        return {};
    }
    while (target.size() > 2 && target.back() == L'\\')
        target.pop_back();
    if (target.size() >= 2 && target[1] == L':')
        target[0] = static_cast<wchar_t>(std::towupper(target[0]));
    return target;
}

VolumePlacement placementOf(std::wstring_view root)
{
    VolumePlacement p;
    const std::wstring path = L"\\\\.\\" + std::wstring(root);
    const win32::UniqueHandle h(::CreateFileW(
        path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
    if (!h.valid())
        return p;
    VOLUME_DISK_EXTENTS extents {}; // room for one: a volume across disks fails with ERROR_MORE_DATA
    DWORD bytes = 0;
    if (::DeviceIoControl(h.get(), IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, &extents, sizeof extents, &bytes,
            nullptr)
        && extents.NumberOfDiskExtents == 1)
        p.disk = extents.Extents[0].DiskNumber;
    STORAGE_PROPERTY_QUERY query {StorageDeviceSeekPenaltyProperty, PropertyStandardQuery, {}};
    DEVICE_SEEK_PENALTY_DESCRIPTOR penalty {};
    if (::DeviceIoControl(h.get(), IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof query, &penalty, sizeof penalty, &bytes,
            nullptr)
        && bytes >= sizeof penalty)
        p.seeks = penalty.IncursSeekPenalty;
    // For testing on a machine without one: WINSHUN_SPINNING=D:,E: counts
    // those volumes as on a hard disk.
    wchar_t spinning[256] {};
    if (!p.seeks && ::GetEnvironmentVariableW(L"WINSHUN_SPINNING", spinning, 256) > 0 && root.size() >= 2) {
        const std::wstring_view listed(spinning);
        for (std::size_t at = 0; (at = listed.find(L':', at)) != std::wstring_view::npos; ++at) {
            if (at > 0 && std::towupper(listed[at - 1]) == std::towupper(root[0]))
                p.seeks = true;
        }
    }
    return p;
}

std::vector<std::vector<std::size_t>> readingGroups(
    const std::vector<VolumeInfo>& volumes, const std::vector<std::size_t>& which)
{
    std::vector<std::vector<std::size_t>> groups;
    std::vector<std::pair<std::uint32_t, std::size_t>> disks; // disk, its group
    for (const std::size_t i : which) {
        const VolumePlacement p = placementOf(volumes[i].root);
        if (!p.seeks && p.disk == ~0u) {
            groups.push_back({i});
            continue;
        }
        const auto it = std::find_if(disks.begin(), disks.end(), [&](const auto& d) { return d.first == p.disk; });
        if (it != disks.end()) {
            groups[it->second].push_back(i);
        } else {
            disks.emplace_back(p.disk, groups.size());
            groups.push_back({i});
        }
    }
    return groups;
}

namespace {

// `path` is `dir` or something in it.
bool atOrUnder(std::wstring_view path, std::wstring_view dir)
{
    return path.size() >= dir.size() && (path.size() == dir.size() || path[dir.size()] == L'\\')
        && win32::equalsIgnoreCase(path.substr(0, dir.size()), dir);
}

bool listed(const std::vector<std::wstring>& folders, std::wstring_view path)
{
    return std::ranges::any_of(folders, [&](const std::wstring& f) {
        return f.size() == path.size() && win32::equalsIgnoreCase(f, path);
    });
}

} // namespace

bool OwnFolders::holds(std::wstring_view path) const
{
    const auto in = [path](std::wstring_view dir) { return !dir.empty() && atOrUnder(path, dir); };
    return (in(data) && !in(plugins)) || in(index);
}

Crawler::Crawler(CrawlRules rules)
    : m_rules(std::move(rules))
{
    for (const std::wstring& kept : m_rules.keptPaths) {
        std::vector<std::wstring> arounds; // the excluded folders it is in (a path listed twice is one)
        for (const std::wstring& excluded : m_rules.excludedPaths) {
            if (atOrUnder(kept, excluded) && !listed(arounds, excluded))
                arounds.push_back(excluded);
        }
        if (arounds.size() != 1 || arounds.front().size() == kept.size() || listed(m_kept, kept))
            continue; // not excluded, excluded by more than its own folder, or the excluded folder itself
        m_kept.push_back(kept);
        // The folders on the way: the excluded one, then each one down to the kept one's.
        for (std::size_t end = arounds.front().size(); end != std::wstring::npos && end < kept.size();
             end = kept.find(L'\\', end + 1)) {
            if (const std::wstring_view way = std::wstring_view(kept).substr(0, end); !listed(m_ways, way))
                m_ways.emplace_back(way);
        }
    }
}

bool Crawler::holdsOnlyTheWay(std::wstring_view folder) const
{
    return listed(m_ways, folder);
}

bool Crawler::mayHoldOnlyTheWay(std::wstring_view name) const
{
    return std::ranges::any_of(m_ways, [&](const std::wstring& way) {
        return way.size() > name.size() && way[way.size() - name.size() - 1] == L'\\'
            && win32::equalsIgnoreCase(std::wstring_view(way).substr(way.size() - name.size()), name);
    });
}

std::uint8_t Crawler::attributeFlags(unsigned long attributes) noexcept
{
    std::uint8_t flags = 0;
    if (attributes & FILE_ATTRIBUTE_DIRECTORY)
        flags |= EntryFlag::Directory;
    if (attributes & FILE_ATTRIBUTE_HIDDEN)
        flags |= EntryFlag::Hidden;
    if (attributes & (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS))
        flags |= EntryFlag::Offline;
    // A folder that is a reparse point (a junction, a symbolic link, a mount;
    // a cloud folder too): what it leads to is not under it in the index
    // unless it is walked, so the index cannot call it empty (GitHub #460).
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) && (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
        flags |= EntryFlag::Offline;
    return flags;
}

bool Crawler::shouldDescend(unsigned long attributes, unsigned long reparseTag) noexcept
{
    if (!(attributes & FILE_ATTRIBUTE_DIRECTORY))
        return false;
    // Junctions, symlinks and mount points would index things twice or loop.
    // Cloud-sync folders (OneDrive) are reparse points too, but not surrogates.
    return !isDirectoryLink(attributes, reparseTag);
}

bool Crawler::isDirectoryLink(unsigned long attributes, unsigned long reparseTag) noexcept
{
    return (attributes & FILE_ATTRIBUTE_DIRECTORY) && (attributes & FILE_ATTRIBUTE_REPARSE_POINT)
        && IsReparseTagNameSurrogate(reparseTag);
}

namespace {

// "C:\a\.svn\pristine" ends with the tail ".svn\pristine".
bool endsWithTail(std::wstring_view path, std::wstring_view tail)
{
    return path.size() > tail.size() && path[path.size() - tail.size() - 1] == L'\\'
        && win32::equalsIgnoreCase(path.substr(path.size() - tail.size()), tail);
}

bool matchesNameRule(std::wstring_view rule, std::wstring_view fullPath, std::wstring_view name)
{
    return rule.find(L'\\') == std::wstring_view::npos ? win32::equalsIgnoreCase(rule, name)
                                                       : endsWithTail(fullPath, rule);
}

} // namespace

bool Crawler::isExcludedDir(std::wstring_view fullPath, std::wstring_view name) const
{
    for (const auto& n : m_rules.excludedNames) {
        if (matchesNameRule(n, fullPath, name))
            return true;
    }
    if (holdsOnlyTheWay(fullPath))
        return false; // excluded, but a kept folder is in it
    if (std::ranges::any_of(m_rules.excludedPaths, [&](const std::wstring& p) { return win32::equalsIgnoreCase(p, fullPath); }))
        return true;
    if (m_ways.empty())
        return false;
    // In a folder that holds only the way to a kept one: the rest of the way, or the kept one.
    const std::size_t slash = fullPath.find_last_of(L'\\');
    return slash != std::wstring_view::npos && holdsOnlyTheWay(fullPath.substr(0, slash)) && !listed(m_kept, fullPath);
}

bool Crawler::isExcludedPath(std::wstring_view fullPath) const
{
    // Check every ancestor folder ("C:\a", "C:\a\b", ...) and the path itself;
    // on a share, from the server and share roots on ("\\nas", "\\nas\docs", "\\nas\docs\a", ...).
    const bool share = unc::isUnc(fullPath);
    if (share) {
        const auto excludedRoot = [&](std::wstring_view root) {
            return !root.empty() && !holdsOnlyTheWay(root)
                && std::ranges::any_of(m_rules.excludedPaths, [&](const std::wstring& p) { return win32::equalsIgnoreCase(p, root); });
        };
        const std::wstring_view hostName = unc::host(fullPath);
        const std::wstring_view server = hostName.empty() ? std::wstring_view() : fullPath.substr(0, 2 + hostName.size());
        if (excludedRoot(server))
            return true;
        if (unc::isServer(fullPath))
            return false;
        const std::size_t start = unc::shareRoot(fullPath).size();
        // A whole share ("\\nas\docs": a drive mapped to it excluded whole).
        // By its path alone: a name rule is for the folders in it.
        if (excludedRoot(fullPath.substr(0, std::min(start, fullPath.size()))))
            return true;
        if (start >= fullPath.size())
            return false;
        std::size_t pos = start;
        while (pos != std::wstring_view::npos) {
            const std::size_t end = fullPath.find(L'\\', pos + 1);
            const std::wstring_view prefix = fullPath.substr(0, end);
            const std::wstring_view name = prefix.substr(pos + 1);
            if (!name.empty() && isExcludedDir(prefix, name))
                return true;
            pos = end;
        }
        return false;
    }
    std::size_t start = fullPath.find(L'\\');
    // A whole drive ("C:") excluded.
    const std::wstring_view drive = fullPath.substr(0, start);
    if (drive.size() == 2 && drive[1] == L':' && isExcludedDir(drive, drive))
        return true;
    if (start >= fullPath.size())
        return false;
    while (start != std::wstring_view::npos) {
        const std::size_t end = fullPath.find(L'\\', start + 1);
        const std::wstring_view prefix = fullPath.substr(0, end);
        const std::wstring_view name = prefix.substr(start + 1);
        if (!name.empty() && isExcludedDir(prefix, name))
            return true;
        start = end;
    }
    return false;
}

std::uint8_t Crawler::dirPriorityFlags(std::wstring_view fullPath, std::wstring_view name) const
{
    // Dot-folders (.git, .vscode, .cache, ...) hold tool data, not documents.
    if (name.size() > 1 && name[0] == L'.')
        return EntryFlag::LowPriority;
    return isToolFolder(fullPath, name) ? EntryFlag::LowPriority : 0;
}

bool Crawler::isToolFolder(std::wstring_view fullPath, std::wstring_view name) const
{
    return std::ranges::any_of(m_rules.lowPriorityNames, [&](const std::wstring& n) { return matchesNameRule(n, fullPath, name); })
        || std::ranges::any_of(m_rules.lowPriorityPaths, [&](const std::wstring& p) { return win32::equalsIgnoreCase(p, fullPath); });
}

namespace {

constexpr std::size_t kDirReadBytes = 64 * 1024;

std::uint32_t recordNumber(LARGE_INTEGER fileId) noexcept
{
    // The low 48 bits of an NTFS file id; ids past 32 bits are left unknown.
    const auto record = static_cast<std::uint64_t>(fileId.QuadPart) & 0xFFFF'FFFF'FFFFull;
    return record <= 0xFFFF'FFFFull ? static_cast<std::uint32_t>(record) : 0;
}

} // namespace

void Crawler::addToListing(DirListing& out, const Root& dir, std::string_view name, std::wstring_view wideName,
    std::uint8_t flags, bool descend, std::uint32_t record, FileTime modified, FileSize size, FileTime created) const
{
    flags |= dir.inheritedFlags;
    if (flags & EntryFlag::Directory) {
        out.scratchPath.assign(dir.path).append(1, L'\\').append(wideName);
        if (isExcludedDir(out.scratchPath, wideName))
            return;
        flags |= dirPriorityFlags(out.scratchPath, wideName);
    } else {
        if (!m_ways.empty() && holdsOnlyTheWay(dir.path))
            return; // its files are what the exclusion is for
        descend = false;
    }
    const auto offset = static_cast<std::uint32_t>(out.names.size());
    if (name.empty())
        wtf8::append(out.names, wtf8::view(wideName));
    else
        out.names.append(name);
    const auto length = static_cast<std::uint16_t>(out.names.size() - offset);
    const auto wideOffset = static_cast<std::uint32_t>(out.wideNames.size());
    if (descend)
        out.wideNames.append(wideName);
    out.items.push_back({offset, length, flags, descend, wideOffset,
        static_cast<std::uint32_t>(out.wideNames.size() - wideOffset), record, modified,
        flags & EntryFlag::Directory ? kUnknownSize : size, created});
}

// Returns false when the directory could not be read (access denied, gone):
// the caller then leaves what the index already has untouched.
bool Crawler::listDirectory(const Root& dir, DirListing& out) const
{
    out.clear();
    std::wstring path = win32::longPath(dir.path);
    if (dir.path.size() == 2)
        path.push_back(L'\\'); // a volume root
    const win32::UniqueHandle h(::CreateFileW(path.c_str(), FILE_LIST_DIRECTORY | SYNCHRONIZE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS,
        nullptr));
    if (!h.valid())
        return false;
    out.readBuffer.resize(kDirReadBytes / sizeof(std::uint64_t)); // 8-byte aligned, as the records need

    // The same directory read FindFirstFile does, plus each child's file id.
    FILE_INFO_BY_HANDLE_CLASS request = FileIdBothDirectoryRestartInfo;
    for (;;) {
        if (!::GetFileInformationByHandleEx(h.get(), request, out.readBuffer.data(), kDirReadBytes))
            return ::GetLastError() == ERROR_NO_MORE_FILES;
        request = FileIdBothDirectoryInfo;
        const auto* p = reinterpret_cast<const std::byte*>(out.readBuffer.data());
        for (;;) {
            const auto* info = reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(p);
            const std::wstring_view name(info->FileName, info->FileNameLength / sizeof(wchar_t));
            if (name != L"." && name != L"..") {
                // For reparse points, EaSize holds the reparse tag.
                const std::size_t before = out.items.size();
                addToListing(out, dir, {}, name, attributeFlags(info->FileAttributes),
                    shouldDescend(info->FileAttributes, info->EaSize), recordNumber(info->FileId),
                    fileTimeOf(info->LastWriteTime.QuadPart), packSize(static_cast<std::uint64_t>(info->EndOfFile.QuadPart)),
                    fileTimeOf(info->CreationTime.QuadPart));
                // Kept (not excluded): scratchPath is its full path.
                if (out.items.size() > before && isDirectoryLink(info->FileAttributes, info->EaSize))
                    out.links.push_back(out.scratchPath);
            }
            if (info->NextEntryOffset == 0)
                break;
            p += info->NextEntryOffset;
        }
    }
}

namespace {

bool foldedLess(std::string_view a, std::string_view b) noexcept
{
    const std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < n; ++i) {
        const unsigned char x = text::fold(a[i]);
        const unsigned char y = text::fold(b[i]);
        if (x != y)
            return x < y;
    }
    return a.size() < b.size();
}

// The children a directory already has in the index, found by name ignoring
// ASCII case. One sorted array per walker thread, reused for every directory:
// a node-based map allocated per child and left megabytes of freed nodes in
// the heap after each walk. Names that differ only in case (case-sensitive
// folders) each keep their own entry; so do a file and a folder of one name,
// which a share has while what is gone from it is only noted (GitHub #227).
class ChildMap {
public:
    // Sorting buys logarithmic name lookup only above this size. Small
    // directories are common; a bounded linear scan avoids sorting each one.
    static constexpr std::size_t kLinearLookupLimit = 16;

    void assign(const FileIndex& index, EntryId dir, bool exactCase)
    {
        m_exactCase = exactCase;
        m_children.clear();
        for (EntryId c = index.entry(dir).firstChild(); c != kNoEntry; c = index.entry(c).nextSibling)
            m_children.push_back({index.name(c), c, index.scan(c).isDir()});
        m_sorted = m_children.size() > kLinearLookupLimit;
        if (m_sorted)
            std::sort(m_children.begin(), m_children.end(), byName);
    }

    // Takes the child that is `name`, a folder or a file as it is, in this
    // very spelling: asked first for every name of a listing, so that none
    // loses its entry to another name of the same listing (GitHub #227).
    EntryId takeSame(std::string_view name, bool folder) { return take(name, folder, true); }

    // Takes the child `name` has become: spelled otherwise in its case
    // (renamed, case only), or a file where a folder was, or back. Never one
    // that differs in both, which is another item.
    EntryId takeChanged(std::string_view name, bool folder) { return take(name, folder, false); }

    template <typename F> void forEachLeft(F&& f) const
    {
        for (const Child& c : m_children) {
            if (c.id != kNoEntry)
                f(c.id);
        }
    }

private:
    struct Child {
        std::string_view name;
        EntryId id;
        bool folder = false;
    };
    static bool byName(const Child& a, const Child& b) noexcept { return foldedLess(a.name, b.name); }

    // Of several that fit (a share keeps what is gone from it until that is
    // believed, so a name can be there twice), the same one every time: the
    // oldest. Another one each time would be filled again at each reading.
    EntryId take(std::string_view name, bool folder, bool same)
    {
        auto pick = m_children.end();
        const auto consider = [&](auto it) {
            if (it->id == kNoEntry)
                return; // taken already
            if (foldedLess(it->name, name) || foldedLess(name, it->name))
                return;
            const bool spelled = it->name == name;
            const bool kind = it->folder == folder;
            const bool fits = same ? spelled && kind : spelled != kind && (spelled || !m_exactCase);
            // A rename before a replacement: it keeps what the folder holds.
            if (fits && (pick == m_children.end() || kind > (pick->folder == folder)
                            || (kind == (pick->folder == folder) && it->id < pick->id)))
                pick = it;
        };
        if (m_sorted) {
            const auto [first, last] =
                std::equal_range(m_children.begin(), m_children.end(), Child {name, kNoEntry}, byName);
            for (auto it = first; it != last; ++it)
                consider(it);
        } else {
            for (auto it = m_children.begin(); it != m_children.end(); ++it)
                consider(it);
        }
        return pick == m_children.end() ? kNoEntry : std::exchange(pick->id, kNoEntry);
    }

    std::vector<Child> m_children;
    bool m_exactCase = false;
    bool m_sorted = false;
};

// Takes items out of the index, or only notes them in `deferred` (see sync()).
struct Remover {
    FileIndex& index;
    std::vector<EntryId>* deferred;

    void operator()(EntryId id) const
    {
        if (deferred)
            deferred->push_back(id);
        else
            index.remove(id);
    }
};

void removeChildren(FileIndex& index, EntryId dir, const Remover& remove)
{
    std::vector<EntryId> children;
    for (EntryId c = index.entry(dir).firstChild(); c != kNoEntry; c = index.entry(c).nextSibling)
        children.push_back(c);
    for (const EntryId c : children)
        remove(c);
}

// Applies one directory listing to the index. Caller holds the write lock.
void reconcile(FileIndex& index, const Crawler::Root& dir, const DirListing& listing, ChildMap& existing,
    std::vector<EntryId>& matched, std::vector<Crawler::Root>& subdirs, const Remover& remove,
    std::vector<EntryId>* changedFiles = nullptr, std::vector<EntryId>* addedFiles = nullptr)
{
    if (dir.id >= index.slotCount() || index.scan(dir.id).isDeleted())
        return;
    existing.assign(index, dir.id, !unc::wslDistribution(dir.path).empty());

    // Each name's own entry first, then what a name has become.
    matched.assign(listing.items.size(), kNoEntry);
    for (std::size_t i = 0; i < listing.items.size(); ++i) {
        const auto& item = listing.items[i];
        matched[i] = existing.takeSame(listing.name(item), item.flags & EntryFlag::Directory);
    }
    for (std::size_t i = 0; i < listing.items.size(); ++i) {
        const auto& item = listing.items[i];
        const std::string_view name = listing.name(item);
        const bool isDir = item.flags & EntryFlag::Directory;
        EntryId id = matched[i] != kNoEntry ? matched[i] : existing.takeChanged(name, isDir);
        if (id != kNoEntry) {
            if (index.scan(id).isDir() != isDir) {
                // A file became a folder or vice versa. With removals
                // deferred, the old one stays beside the new one till then.
                remove(id);
                id = kNoEntry;
            } else {
                if (index.name(id) != name)
                    index.move(id, dir.id, name); // renamed, case only
                index.setFlags(id, item.flags);
                if (!item.descend && index.entry(id).firstChild() != kNoEntry)
                    removeChildren(index, id, remove); // turned into a junction
            }
        }
        const bool existed = id != kNoEntry;
        bool fileChanged = false;
        if (existed && !isDir && changedFiles) {
            const FileTime oldModified = index.modified(id);
            const FileSize oldSize = index.size(id);
            fileChanged = (oldModified == 0 && item.modified != 0)
                || (item.modified != 0 && oldModified != item.modified)
                || (item.size != kUnknownSize && (oldSize == kUnknownSize || oldSize != item.size));
        }
        if (!existed)
            id = item.stored != DirListing::kNotStored ? index.addStored(dir.id, item.stored, item.flags)
                                                       : index.add(dir.id, name, item.flags);
        index.setModified(id, item.modified);
        index.setCreated(id, item.created);
        if (!isDir && item.size != kUnknownSize)
            index.setSize(id, item.size); // not known here (an old service): what the index has stays
        if (!isDir) {
            if (!existed && addedFiles)
                addedFiles->push_back(id);
            else if (fileChanged && changedFiles)
                changedFiles->push_back(id);
        }
        if (isDir && dir.volume != kNoEntry && item.record != 0)
            index.setFolderRecord(dir.volume, item.record, id);
        if (item.descend) {
            std::wstring path;
            path.reserve(dir.path.size() + 1 + item.wideLength);
            path.append(dir.path).append(1, L'\\').append(listing.wideName(item));
            subdirs.push_back({id, std::move(path), static_cast<std::uint8_t>(item.flags & EntryFlag::Inherited),
                dir.volume, item.record});
        }
    }
    existing.forEachLeft(remove); // gone from disk
}

} // namespace

bool Crawler::sync(FileIndex& index, std::vector<Root> roots, int threads, bool lowPriority, std::stop_token stop,
    const Lister& list) const
{
    return sync(index, std::move(roots), threads, lowPriority, stop, list, nullptr, nullptr);
}

bool Crawler::sync(FileIndex& index, std::vector<Root> roots, int threads, bool lowPriority, std::stop_token stop,
    const Lister& list, std::vector<EntryId>* deferRemovals, SyncStats* stats, const Gate* gate) const
{
    struct Shared {
        std::mutex mutex;
        std::condition_variable_any cv;
        std::vector<Root> stack; // LIFO: depth-first keeps the pending set small
        int busy = 0;
        SyncStats stats;
    } shared;
    const bool trackContent = stats && stats->trackContent;
    shared.stats.trackContent = trackContent;
    const Remover remove {index, deferRemovals}; // used under the write lock only
    shared.stack = std::move(roots);

    auto worker = [&] {
        if (lowPriority)
            ::SetThreadPriority(::GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);

        DirListing listing;
        ChildMap existing;
        std::vector<EntryId> matched; // scratch of reconcile(), kept for its capacity
        std::vector<Root> subdirs;
        std::vector<EntryId> changedFiles;
        std::vector<EntryId> addedFiles;
        for (;;) {
            if (gate && !gate->enter(stop))
                break;
            Root task;
            bool took = false;
            {
                std::unique_lock lock(shared.mutex);
                shared.cv.wait(lock, stop, [&] { return !shared.stack.empty() || shared.busy == 0; });
                if (!stop.stop_requested() && !shared.stack.empty()) {
                    task = std::move(shared.stack.back());
                    shared.stack.pop_back();
                    ++shared.busy;
                    took = true;
                }
            }
            if (!took) {
                if (gate)
                    gate->leave(std::nullopt);
                break;
            }

            const bool listed = list ? list(task, listing) : listDirectory(task, listing);
            if (listed) {
                auto lock = index.writeLock();
                reconcile(index, task, listing, existing, matched, subdirs, remove,
                    trackContent ? &changedFiles : nullptr, trackContent ? &addedFiles : nullptr);
            }

            {
                std::lock_guard lock(shared.mutex);
                for (auto& s : subdirs)
                    shared.stack.push_back(std::move(s));
                --shared.busy;
                ++(listed ? shared.stats.listed : shared.stats.failed);
                shared.stats.items += listed ? listing.items.size() : 0;
                if (listed && stats) {
                    for (std::wstring& link : listing.links)
                        shared.stats.links.push_back(std::move(link));
                    if (!changedFiles.empty())
                        shared.stats.changedFiles.insert(
                            shared.stats.changedFiles.end(), changedFiles.begin(), changedFiles.end());
                    if (!addedFiles.empty())
                        shared.stats.addedFiles.insert(
                            shared.stats.addedFiles.end(), addedFiles.begin(), addedFiles.end());
                }
            }
            subdirs.clear();
            changedFiles.clear();
            addedFiles.clear();
            shared.cv.notify_all();
            if (gate)
                gate->leave(listed ? listing.items.size() : 0);
        }
        shared.cv.notify_all();

        if (lowPriority)
            ::SetThreadPriority(::GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
    };

    {
        std::vector<std::jthread> pool;
        const int n = std::max(1, threads);
        pool.reserve(n);
        for (int i = 0; i < n; ++i)
            pool.emplace_back(worker);
    } // joins
    if (stats)
        *stats = std::move(shared.stats);
    return !stop.stop_requested();
}

PathProbe probePath(const std::wstring& path)
{
    PathProbe p;
    WIN32_FIND_DATAW fd;
    const win32::UniqueFind find(
        ::FindFirstFileExW(win32::longPath(path).c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0));
    if (find.valid()) {
        p.attributes = fd.dwFileAttributes;
        p.reparseTag = fd.dwReserved0;
        p.modified = fileTimeOf(win32::ticks(fd.ftLastWriteTime));
        p.created = fileTimeOf(win32::ticks(fd.ftCreationTime));
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            p.size = packSize((static_cast<std::uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow);
    }
    return p;
}

namespace {

constexpr std::size_t kApplyBatch = 256; // changes applied per write lock

std::pair<std::wstring_view, std::wstring_view> splitPath(std::wstring_view path)
{
    const std::size_t slash = path.find_last_of(L'\\');
    if (slash == std::wstring_view::npos)
        return {path, {}};
    return {path.substr(0, slash), path.substr(slash + 1)};
}

bool isUnder(std::wstring_view path, std::wstring_view dir)
{
    return path.size() > dir.size() && path[dir.size()] == L'\\'
        && win32::equalsIgnoreCase(path.substr(0, dir.size()), dir);
}

} // namespace

void applyChanges(FileIndex& index, const std::vector<FsChange>& changes, const Crawler& crawler, std::stop_token stop,
    const Crawler::Lister& list, std::vector<std::wstring>* links, ChangeNotification* notify)
{
    using Kind = FsChange::Kind;
    // Written to (GitHub #114: a share's watcher tells of writes, and local
    // non-USN volumes when content indexing is on): a file's size and time
    // once, as told last. Not a folder's own (each name change in it brings
    // one), nor of what the index has not got (its Added does it).
    std::vector<bool> lastWrite(changes.size(), false); // the last Modified of its path
    if (std::ranges::any_of(changes, [](const FsChange& c) { return c.kind == Kind::Modified; })) {
        std::unordered_set<std::wstring_view> later;
        for (std::size_t k = changes.size(); k-- > 0;)
            lastWrite[k] = changes[k].kind == Kind::Modified && later.insert(changes[k].path).second;
    }
    std::size_t i = 0;
    while (i < changes.size()) {
        if (stop.stop_requested())
            return; // what is left, the next pass reads (each probe can wait on a server)
        std::size_t end = std::min(changes.size(), i + kApplyBatch);
        if (end < changes.size() && changes[end - 1].kind == Kind::RenamedFrom)
            ++end; // keep rename pairs in one batch

        // Which writes are to files the index has, batch by batch (a read
        // lock no longer than that, and the batches before seen).
        std::vector<bool> written(end - i, false);
        if (std::find(lastWrite.begin() + i, lastWrite.begin() + end, true) != lastWrite.begin() + end) {
            const auto lock = index.readLock();
            for (std::size_t k = i; k < end; ++k) {
                if (!lastWrite[k])
                    continue;
                const EntryId id = index.findPath(changes[k].path);
                if (id == kNoEntry)
                    continue;
                const EntryScan& e = index.scan(id);
                if (e.flags & (EntryFlag::Directory | EntryFlag::Root))
                    continue;
                if (notify && notify->watchWrites && !notify->watchWrites(index, e))
                    continue;
                written[k - i] = true;
            }
        }

        // File system probes happen before taking the lock.
        std::vector<PathProbe> probes(end - i);
        for (std::size_t k = i; k < end; ++k) {
            if (stop.stop_requested())
                return;
            if (changes[k].kind == Kind::Added || (changes[k].kind == Kind::RenamedTo && !changes[k].moveOnly)
                || written[k - i])
                probes[k - i] = probePath(changes[k].path);
        }

        std::vector<Crawler::Root> newDirs;
        {
            auto lock = index.writeLock();

            const auto removePath = [&](const std::wstring& path) {
                const EntryId id = index.pathForUpdate(path);
                if (id != kNoEntry && !(index.scan(id).flags & EntryFlag::Root))
                    index.remove(id);
            };

            const auto addPath = [&](const std::wstring& path, const PathProbe& p) {
                if (p.attributes == INVALID_FILE_ATTRIBUTES)
                    return; // already gone again
                for (const auto& dir : newDirs) {
                    if (isUnder(path, dir.path))
                        return; // the subtree walk below picks it up
                }
                const auto [parentPath, name] = splitPath(path);
                const EntryId parent = index.pathForUpdate(parentPath);
                if (parent == kNoEntry || name.empty())
                    return;
                const std::string utf8 = wtf8::fromUtf16(wtf8::view(name));
                if (index.childForUpdate(parent, utf8, !unc::wslDistribution(path).empty()) != kNoEntry)
                    return;
                auto flags = static_cast<std::uint8_t>(
                    Crawler::attributeFlags(p.attributes) | (index.scan(parent).flags & EntryFlag::Inherited));
                if (flags & EntryFlag::Directory)
                    flags |= crawler.dirPriorityFlags(path, name);
                const EntryId id = index.add(parent, utf8, flags);
                index.setModified(id, p.modified);
                index.setCreated(id, p.created);
                index.setSize(id, p.size);
                if (Crawler::shouldDescend(p.attributes, p.reparseTag))
                    newDirs.push_back({id, path, static_cast<std::uint8_t>(flags & EntryFlag::Inherited)});
                else if (links && Crawler::isDirectoryLink(p.attributes, p.reparseTag))
                    links->push_back(path);
                else if (notify && !(flags & EntryFlag::Directory))
                    notify->closed.push_back(id);
            };

            const auto movePath = [&](const std::wstring& from, const std::wstring& to) {
                const EntryId id = index.pathForUpdate(from);
                if (id == kNoEntry)
                    return false;
                const auto [parentPath, name] = splitPath(to);
                const EntryId parent = index.pathForUpdate(parentPath);
                if (parent == kNoEntry || name.empty())
                    return false;
                const std::string utf8 = wtf8::fromUtf16(wtf8::view(name));
                const EntryId existing = index.childForUpdate(parent, utf8, !unc::wslDistribution(to).empty());
                if (existing != kNoEntry && existing != id)
                    index.remove(existing); // replaced an existing item
                return index.move(id, parent, utf8);
            };

            const auto writtenTo = [&](const std::wstring& path, const PathProbe& p, bool fromRename) {
                if (p.attributes == INVALID_FILE_ATTRIBUTES || (p.attributes & FILE_ATTRIBUTE_DIRECTORY))
                    return; // gone again (its Removed comes), or a folder after all
                const EntryId id = index.pathForUpdate(path);
                if (id == kNoEntry || (index.scan(id).flags & (EntryFlag::Directory | EntryFlag::Root)))
                    return;
                const bool changed = !fromRename || index.modified(id) != p.modified || index.size(id) != p.size;
                index.setModified(id, p.modified);
                index.setSize(id, p.size);
                if (notify) {
                    if (changed)
                        notify->written.push_back(id);
                    notify->closed.push_back(id);
                }
            };

            for (std::size_t k = i; k < end; ++k) {
                const FsChange& c = changes[k];
                switch (c.kind) {
                case Kind::Removed:
                    removePath(c.path);
                    break;
                case Kind::RenamedFrom:
                    if (k + 1 < end && changes[k + 1].kind == Kind::RenamedTo
                        && movePath(c.path, changes[k + 1].path)) {
                        ++k;
                        // A file saved by a rename (a temporary file, a
                        // download's .part): its size and time as it is now.
                        writtenTo(changes[k].path, probes[k - i], true);
                        break;
                    }
                    removePath(c.path);
                    break;
                case Kind::Added:
                case Kind::RenamedTo:
                    if (!c.moveOnly) // GitHub #52: the move could not be made, and nothing comes instead
                        addPath(c.path, probes[k - i]);
                    break;
                case Kind::Modified:
                    if (written[k - i])
                        writtenTo(c.path, probes[k - i], false);
                    break;
                case Kind::Overflow:
                    break;
                }
            }
        }

        if (!newDirs.empty()) {
            std::vector<std::pair<EntryId, std::wstring>> made;
            if (!list) {
                for (const Crawler::Root& dir : newDirs)
                    made.emplace_back(dir.id, dir.path);
            }
            // A folder moved in or copied may hold links too.
            Crawler::SyncStats stats;
            stats.trackContent = notify != nullptr;
            crawler.sync(index, std::move(newDirs), 1, !list, stop, list, nullptr, (links || notify) ? &stats : nullptr);
            if (links)
                links->insert(links->end(), std::make_move_iterator(stats.links.begin()), std::make_move_iterator(stats.links.end()));
            if (notify) {
                notify->written.insert(notify->written.end(), stats.changedFiles.begin(), stats.changedFiles.end());
                notify->closed.insert(notify->closed.end(), stats.changedFiles.begin(), stats.changedFiles.end());
                notify->closed.insert(notify->closed.end(), stats.addedFiles.begin(), stats.addedFiles.end());
            }
            // A junction is a folder first and a link a moment later (mklink
            // /j): seen in between, it was gone into. What came through it
            // goes, and it is a link (GitHub #364).
            for (const auto& [id, path] : made) {
                if (const PathProbe p = probePath(path); Crawler::isDirectoryLink(p.attributes, p.reparseTag)) {
                    {
                        auto lock = index.writeLock();
                        if (id < index.slotCount() && !index.scan(id).isDeleted() && index.scan(id).isDir())
                            removeChildren(index, id, Remover {index, nullptr});
                    }
                    if (links)
                        links->push_back(path);
                }
            }
        }
        i = end;
    }
}

namespace {

// Whether an index name (UTF-8) is `wide`, ignoring case as NTFS does.
bool sameName(std::string_view utf8, const std::string& wideAsUtf8, std::wstring_view wide)
{
    if (text::equalsIgnoreAsciiCase(utf8, wideAsUtf8))
        return true;
    if (std::all_of(utf8.begin(), utf8.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; }))
        return false; // ASCII only: the comparison above was complete
    std::u16string decoded;
    wtf8::decodeAppend(decoded, utf8);
    return win32::equalsIgnoreCase(wtf8::wview(decoded), wide);
}

} // namespace

std::size_t removeExcluded(FileIndex& index, const CrawlRules& rules)
{
    std::size_t removed = 0;
    for (const std::wstring& path : rules.excludedPaths) {
        const EntryId id = index.pathForUpdate(path);
        if (id != kNoEntry && index.scan(id).isDir() && !(index.scan(id).flags & EntryFlag::Root))
            removed += index.remove(id);
    }
    if (rules.excludedNames.empty())
        return removed;

    // Folders named like a rule's last segment; then the whole rule (a tail
    // such as ".svn\pristine") is checked on their path.
    const Crawler names(CrawlRules {{}, rules.excludedNames, {}, {}});
    struct Segment {
        std::wstring wide;
        std::string utf8;
    };
    std::vector<Segment> lastSegments;
    for (const std::wstring& rule : rules.excludedNames) {
        std::wstring last = rule.substr(rule.find_last_of(L'\\') + 1);
        std::string utf8 = wtf8::fromUtf16(wtf8::view(last));
        lastSegments.push_back({std::move(last), std::move(utf8)});
    }
    std::vector<EntryId> doomed;
    for (std::size_t c = 0; c < index.chunkCount(); ++c) {
        const auto entries = index.scanChunk(c);
        for (std::size_t i = 0; i < entries.size(); ++i) {
            const EntryScan& e = entries[i];
            if (!e.isDir() || (e.flags & (EntryFlag::Deleted | EntryFlag::Root)))
                continue;
            const std::string_view name = index.name(e);
            if (std::none_of(lastSegments.begin(), lastSegments.end(),
                    [&](const Segment& s) { return sameName(name, s.utf8, s.wide); }))
                continue;
            const auto id = static_cast<EntryId>((c << FileIndex::kChunkBits) + i);
            const std::wstring path = index.wpath(id);
            if (names.isExcludedDir(path, std::wstring_view(path).substr(path.find_last_of(L'\\') + 1)))
                doomed.push_back(id);
        }
    }
    for (const EntryId id : doomed)
        removed += index.remove(id); // one inside another: removed with it already, so 0
    return removed;
}

} // namespace ws
