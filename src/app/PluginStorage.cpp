#include "PluginStorage.h"

#include <QCoreApplication>
#include <QSaveFile>
#include <QScopeGuard>
#include <QStorageInfo>
#include <QTemporaryFile>

#include <windows.h>
#include <sddl.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <memory>
#include <vector>

namespace ws::pluginstorage {
namespace {
namespace fs = std::filesystem;

struct Tree {
    QStringList dirs;
    QStringList files;
    qint64 bytes = 0;
};

bool plain(const QString& path)
{
    const DWORD attr = ::GetFileAttributesW(QDir::toNativeSeparators(path).toStdWString().c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_REPARSE_POINT);
}

bool scan(const QString& path, Tree& tree)
{
    if (path.isEmpty())
        return false;
    const fs::path root(path.toStdWString());
    std::error_code ec;
    if (!fs::exists(root, ec))
        return !ec;
    if (!plain(path))
        return false;
    for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        const QString entry = QString::fromStdWString(it->path().wstring());
        if (!plain(entry))
            return false;
        const QString name = QDir::fromNativeSeparators(entry.mid(path.size()));
        if (it->is_directory(ec)) {
            tree.dirs.append(name);
        } else if (!ec) {
            const auto bytes = it->file_size(ec);
            if (ec)
                return false;
            tree.files.append(name);
            tree.bytes += static_cast<qint64>(bytes);
        }
    }
    return !ec;
}

// No inherited write access for other local accounts, even at a drive root.
bool createPrivate(const QString& path)
{
    // An elevated process can create files owned by Administrators.
    // Grant the account explicitly so its normal token can still update.
    alignas(TOKEN_USER) BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD length = 0;
    LPWSTR user = nullptr;
    if (!::GetTokenInformation(GetCurrentProcessToken(), TokenUser, buffer, sizeof(buffer), &length)
        || !::ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer)->User.Sid, &user))
        return false;
    const std::wstring acl = std::wstring(L"D:P(A;OICI;FA;;;") + user + L")(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)";
    ::LocalFree(user);
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(
            acl.c_str(), SDDL_REVISION_1, &descriptor, nullptr))
        return false;
    SECURITY_ATTRIBUTES security {sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
    const bool created = ::CreateDirectoryW(QDir::toNativeSeparators(path).toStdWString().c_str(), &security);
    ::LocalFree(descriptor);
    return created;
}

bool save(const QString& path, const QByteArray& bytes)
{
    QSaveFile out(path);
    return out.open(QIODevice::WriteOnly) && out.write(bytes) == bytes.size() && out.commit();
}

struct Close {
    void operator()(HANDLE h) const { ::CloseHandle(h); }
};
using Handle = std::unique_ptr<void, Close>;

// Hold the verified files against writes and replacement until the switch.
// Delete by handle so a different file can never be removed by name.
Handle lock(const QString& path, bool source)
{
    HANDLE h = ::CreateFileW(QDir::toNativeSeparators(path).toStdWString().c_str(), GENERIC_READ | (source ? DELETE : 0),
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return {};
    Handle held(h);
    BY_HANDLE_FILE_INFORMATION info {};
    if (!::GetFileInformationByHandle(h, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        return {};
    return held;
}

bool verify(HANDLE a, HANDLE b, const std::function<void(DWORD)>& advance)
{
    QByteArray left(512 * 1024, Qt::Uninitialized), right(left.size(), Qt::Uninitialized);
    for (;;) {
        DWORD n = 0, m = 0;
        if (!::ReadFile(a, left.data(), DWORD(left.size()), &n, nullptr)
            || !::ReadFile(b, right.data(), DWORD(right.size()), &m, nullptr) || n != m
            || std::memcmp(left.constData(), right.constData(), n) != 0)
            return false;
        if (!n)
            return true;
        advance(n);
    }
}

bool removeDirs(const QString& root, const QStringList& dirs)
{
    for (auto it = dirs.crbegin(); it != dirs.crend(); ++it)
        QDir().rmdir(root + *it);
    return !QFileInfo::exists(root) || QDir().rmdir(root);
}
} // namespace

qint64 size(const QString& path)
{
    Tree tree;
    return scan(path, tree) ? tree.bytes : -1;
}

static Result prepare(const QString& data, const QString& source, const QString& target, Tree& tree)
{
    const QString original = defaultFolder(data);
    const bool reset = target == original;
    if (source.isEmpty() || target.size() < 4 || target.at(1) != u':' || target.at(2) != u'/'
        || !QDir::isAbsolutePath(target) || target != QDir::cleanPath(target)
        || (!reset && !target.endsWith(u"/WinShun/plugins")) || target.startsWith(u"//"))
        return Result::Unavailable;
    const auto overlaps = [](const QString& a, const QString& b) {
        return (a + u'/').startsWith(b + u'/', Qt::CaseInsensitive);
    };
    if (overlaps(target, source) || overlaps(source, target)
        || (!reset && overlaps(target, QDir::fromNativeSeparators(data)))
        || overlaps(target, QCoreApplication::applicationDirPath() + u"/plugins"_s))
        return Result::Conflict;
    if (::GetDriveTypeW(target.left(3).toStdWString().c_str()) != DRIVE_FIXED)
        return Result::Conflict;
    for (QString dir = target; dir.size() > 3; dir = QFileInfo(dir).path()) {
        if (QFileInfo::exists(dir) && !plain(dir))
            return Result::Conflict;
    }
    if (!scan(source, tree))
        return Result::Unavailable;
    if (tree.files.contains(marker, Qt::CaseInsensitive) && source == original)
        return Result::Conflict;
    if (QFileInfo::exists(target))
        return Result::Conflict;
    QString parent = QFileInfo(target).path();
    if (!QFileInfo::exists(parent))
        parent = QFileInfo(parent).path();
    const QStorageInfo disk(parent);
    if (disk.fileSystemType() != "NTFS")
        return Result::Conflict;
    if (!disk.isReady() || disk.isReadOnly())
        return Result::Unavailable;
    if (disk.bytesAvailable() < tree.bytes)
        return Result::Space;
    QTemporaryFile probe(QDir(parent).filePath(u".winshun-write-XXXXXX"_s));
    return probe.open() ? Result::Ok : Result::Unavailable;
}

Result check(const QString& data, const QString& target)
{
    Tree tree;
    return prepare(data, folder(data), target, tree);
}

Result move(const QString& data, const QString& target, const Progress& progress)
{
    const QString source = folder(data);
    const bool reset = target == defaultFolder(data);
    Tree tree;
    if (const auto result = prepare(data, source, target, tree); result != Result::Ok)
        return result;
    if (!QDir().mkpath(data) || !QDir().mkpath(QFileInfo(target).path()) || !createPrivate(target))
        return Result::Unavailable;

    QStringList made, copied;
    bool committed = false;
    const auto rollback = qScopeGuard([&] {
        if (committed)
            return;
        for (const QString& name : copied)
            QFile::remove(target + name);
        removeDirs(target, made);
    });
    for (const QString& dir : tree.dirs) {
        if (!QDir().mkdir(target + dir))
            return Result::Copy;
        made.append(dir);
    }
    qint64 done = 0;
    int last = -1;
    const auto advance = [&](qint64 bytes) {
        done += bytes;
        const int percent = int(std::min<qint64>(99, done * 50 / std::max<qint64>(1, tree.bytes)));
        if (percent != last && progress)
            progress(percent);
        last = percent;
    };
    advance(0);
    std::vector<Handle> originals, copies;
    for (const QString& name : tree.files) {
        const QString from = source + name, to = target + name;
        if (name == marker) {
            originals.push_back(lock(from, true));
            if (!originals.back())
                return Result::Copy;
            continue;
        }
        if (!plain(from) || !QFile::copy(from, to))
            return Result::Copy;
        copied.append(name);
        originals.push_back(lock(from, true));
        copies.push_back(lock(to, false));
        advance(QFileInfo(to).size());
        if (!originals.back() || !copies.back() || !verify(originals.back().get(), copies.back().get(), advance))
            return Result::Copy;
    }
    // A plugin editor or a sync client might have added a file during
    // the copy. Don't leave a split tree behind in that case.
    Tree current;
    if (!scan(source, current) || current.files != tree.files || current.dirs != tree.dirs || current.bytes != tree.bytes)
        return Result::Copy;
    const QString location = locationFile(data);
    if (reset) {
        if (!QFile::remove(location))
            return Result::Copy;
    } else {
        const QByteArray token = QUuid::createUuid().toByteArray();
        if (!save(target + marker, token))
            return Result::Copy;
        copied.append(marker);
        if (!save(location, token + '\n' + target.toUtf8()))
            return Result::Copy;
    }
    committed = true;
    FILE_DISPOSITION_INFO disposition {TRUE};
    for (auto& handle : originals)
        ::SetFileInformationByHandle(handle.get(), FileDispositionInfo, &disposition, sizeof(disposition));
    originals.clear();
    if (progress)
        progress(100);
    return removeDirs(source, tree.dirs) ? Result::Ok : Result::Cleanup;
}
} // namespace ws::pluginstorage
