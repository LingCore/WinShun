#include "Install.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QTemporaryDir>
#include <QUuid>

#include <miniz.h>

#include <windows.h>

#include <cstring>
#include <memory>
#include <string>

using namespace Qt::StringLiterals;

namespace ws::plugin::install {

namespace {

bool isArchive(const QString& path)
{
    return path.endsWith(u".zip"_s, Qt::CaseInsensitive) || path.endsWith(u".wsplugin"_s, Qt::CaseInsensitive);
}

// The name of an entry, in Unicode: UTF-8 when its flag says so, else the
// OEM code page (Explorer's own "压缩" writes that).
QString entryName(const mz_zip_archive_file_stat& stat)
{
    const std::size_t length = std::strlen(stat.m_filename);
    if (stat.m_bit_flag & (1u << 11))
        return QString::fromUtf8(stat.m_filename, static_cast<qsizetype>(length));
    std::wstring wide(length + 1, L'\0');
    const int n = ::MultiByteToWideChar(CP_OEMCP, 0, stat.m_filename, static_cast<int>(length), wide.data(), static_cast<int>(wide.size()));
    return n > 0 ? QString::fromWCharArray(wide.data(), n) : QString::fromLatin1(stat.m_filename, static_cast<qsizetype>(length));
}

} // namespace

QString unpackArchive(const QByteArray& bytes, const QString& dir)
{
    if (bytes.size() > kMaxArchiveBytes)
        return u"压缩包超过 %1 MB"_s.arg(kMaxArchiveBytes >> 20);
    mz_zip_archive zip {};
    if (!mz_zip_reader_init_mem(&zip, bytes.constData(), static_cast<size_t>(bytes.size()), 0))
        return u"不是有效的 zip 压缩包"_s;
    struct End {
        mz_zip_archive* zip;
        ~End() { mz_zip_reader_end(zip); }
    } end {&zip};

    // The entries, and the one folder they all sit in, if any.
    struct Found {
        mz_uint index;
        QString name; // '/' separated, no leading one
        bool directory;
        quint64 size;
    };
    std::vector<Found> entries;
    quint64 total = 0;
    QString root; // "folder/" when every entry is under it
    bool firstEntry = true;
    bool manifestAtRoot = false;
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&zip); ++i) {
        mz_zip_archive_file_stat stat;
        if (!mz_zip_reader_file_stat(&zip, i, &stat))
            return u"压缩包的目录读不出来"_s;
        QString name = entryName(stat).replace(u'\\', u'/');
        while (name.startsWith(u'/'))
            name.remove(0, 1);
        if (name.isEmpty())
            continue;
        const bool directory = mz_zip_reader_is_file_a_directory(&zip, i) || name.endsWith(u'/');
        if (name.contains(u"../"_s) || name.contains(u"/.."_s) || name == u".."_s || name.contains(u':'))
            return u"压缩包里有越出文件夹的路径：%1"_s.arg(name);
        if (stat.m_uncomp_size > static_cast<quint64>(kMaxArchiveBytes) - total)
            return u"解压后超过 %1 MB"_s.arg(kMaxArchiveBytes >> 20);
        total += stat.m_uncomp_size;
        const qsizetype slash = name.indexOf(u'/');
        const QString top = slash < 0 ? QString() : name.left(slash + 1);
        if (firstEntry) {
            root = top;
            firstEntry = false;
        } else if (root != top)
            root.clear();
        if (name.compare(u"plugin.json"_s, Qt::CaseInsensitive) == 0)
            manifestAtRoot = true;
        entries.push_back({i, name, directory, stat.m_uncomp_size});
    }
    if (entries.empty())
        return u"压缩包是空的"_s;
    if (manifestAtRoot)
        root.clear(); // the manifest at the root: the folders beside it are the plugin's own
    bool manifest = manifestAtRoot;
    for (const Found& e : entries)
        manifest = manifest || (!root.isEmpty() && e.name.compare(root + u"plugin.json"_s, Qt::CaseInsensitive) == 0);
    if (!manifest)
        return u"压缩包里没有 plugin.json（要在最外层，或者在唯一的一个文件夹里）"_s;

    if (!QDir().mkpath(dir))
        return u"建不了临时文件夹 %1"_s.arg(QDir::toNativeSeparators(dir));
    quint64 extractedTotal = 0;
    for (const Found& e : entries) {
        const QString relative = root.isEmpty() ? e.name : e.name.mid(root.size());
        if (relative.isEmpty())
            continue;
        const QString target = dir + u'/' + relative;
        if (e.directory) {
            QDir().mkpath(target);
            continue;
        }
        QDir().mkpath(QFileInfo(target).path());
        QFile out(target);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return u"写不了 %1"_s.arg(QDir::toNativeSeparators(target));
        struct Sink {
            QFile* out;
            quint64* total;
            bool tooBig = false;
            bool writeFailed = false;
        } sink {&out, &extractedTotal};
        const auto writeChunk = [](void* opaque, mz_uint64, const void* buffer, size_t n) -> size_t {
            auto* s = static_cast<Sink*>(opaque);
            if (n > static_cast<quint64>(kMaxArchiveBytes) - *s->total) {
                s->tooBig = true;
                return 0;
            }
            if (s->out->write(static_cast<const char*>(buffer), static_cast<qint64>(n)) != static_cast<qint64>(n)) {
                s->writeFailed = true;
                return 0;
            }
            *s->total += n;
            return n;
        };
        const bool ok = mz_zip_reader_extract_to_callback(&zip, e.index, writeChunk, &sink, 0) != 0;
        out.close();
        if (!ok) {
            QFile::remove(target);
            if (sink.tooBig)
                return u"解压后超过 %1 MB"_s.arg(kMaxArchiveBytes >> 20);
            if (sink.writeFailed)
                return u"写不了 %1"_s.arg(QDir::toNativeSeparators(target));
            return u"解压 %1 失败"_s.arg(e.name);
        }
    }
    return {};
}


namespace {

// Unpacks the archive at `path` into `dir` (made here). The plugin.json may
// sit at the root or in one folder (as a zipped folder has it): the files
// land in `dir` either way. Empty on success, else why.
QString unpack(const QString& path, const QString& dir)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return u"打不开 %1"_s.arg(QDir::toNativeSeparators(path));
    if (file.size() > kMaxArchiveBytes)
        return u"压缩包超过 %1 MB"_s.arg(kMaxArchiveBytes >> 20);
    const QByteArray bytes = file.readAll();
    file.close();
    return unpackArchive(bytes, dir);
}

// Copies a folder's files into `to` (made here). Empty on success.
QString copyTree(const QString& from, const QString& to)
{
    if (!QDir().mkpath(to))
        return u"建不了 %1"_s.arg(QDir::toNativeSeparators(to));
    QDirIterator it(from, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QFileInfo info(it.next());
        const QString relative = QDir(from).relativeFilePath(info.filePath());
        const QString target = to + u'/' + relative;
        if (info.isDir()) {
            if (!QDir().mkpath(target))
                return u"建不了 %1"_s.arg(QDir::toNativeSeparators(target));
            continue;
        }
        QDir().mkpath(QFileInfo(target).path());
        if (!QFile::copy(info.filePath(), target))
            return u"复制不了 %1"_s.arg(QDir::toNativeSeparators(info.filePath()));
        ::SetFileAttributesW(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(target).utf16()), FILE_ATTRIBUTE_NORMAL);
    }
    return {};
}

// A new folder name under `parent` (the system's temporary folder when empty).
QString tempDir(const QString& parent)
{
    const QDir base = parent.isEmpty() ? QDir::temp() : QDir(parent);
    return base.filePath(u"WinShun-plugin-"_s + QUuid::createUuid().toString(QUuid::WithoutBraces).left(8));
}

// Reads the manifest of the plugin in `c.dir`; on failure `error` says why
// and the candidate's temporary folder goes.
void readManifest(Candidate& c)
{
    const QString manifestPath = c.dir + u"/plugin.json"_s;
    if (!QFileInfo::exists(manifestPath)) {
        c.error = u"这个文件夹里没有 plugin.json"_s;
        discard(c);
        return;
    }
    QString error;
    c.manifest = Manifest::load(manifestPath, &error);
    if (!c.manifest) {
        c.error = error;
        discard(c);
    }
}

} // namespace

std::optional<Candidate> inspect(const QString& path, const QString& unpackParent)
{
    const QFileInfo info(path);
    if (!info.exists())
        return std::nullopt;
    Candidate c;
    c.source = QDir::toNativeSeparators(info.absoluteFilePath());
    if (info.isDir()) {
        c.dir = info.absoluteFilePath();
    } else if (isArchive(path)) {
        c.archive = true;
        c.dir = tempDir(unpackParent);
        c.error = unpack(info.absoluteFilePath(), c.dir);
        if (!c.error.isEmpty()) {
            discard(c);
            return c;
        }
    } else {
        c.error = u"要的是插件文件夹，或 .zip / .wsplugin 压缩包"_s;
        return c;
    }
    readManifest(c);
    return c;
}

std::optional<Candidate> adopt(const QString& dir)
{
    const QFileInfo info(dir);
    if (!info.isDir())
        return std::nullopt;
    Candidate c;
    c.source = QDir::toNativeSeparators(info.absoluteFilePath());
    c.dir = info.absoluteFilePath();
    c.archive = true; // ours to move in and to remove
    readManifest(c);
    return c;
}

Obstacle obstacle(const QString& userDir, const QString& id)
{
    const QString target = QDir(userDir).filePath(id);
    if (const QFileInfo info(target); info.isJunction() || info.isSymLink())
        return Obstacle::Link;
    if (QFileInfo::exists(target) && !QFileInfo::exists(target + u"/plugin.json"_s))
        return Obstacle::Foreign;
    return Obstacle::None;
}

QString asideName(const QString& userDir, const QString& id)
{
    const QString base = u"%1.old-%2"_s.arg(id, QDateTime::currentDateTime().toString(u"yyyyMMdd-HHmmss"_s));
    QString name = base;
    for (int n = 2; QFileInfo::exists(QDir(userDir).filePath(name)); ++n)
        name = u"%1-%2"_s.arg(base).arg(n);
    return name;
}

QString place(const Candidate& candidate, const QString& userDir, QString* error, const QString& asideForeignTo)
{
    const auto fail = [&](const QString& why) {
        if (error)
            *error = why;
        return QString();
    };
    if (!candidate.manifest)
        return fail(candidate.error.isEmpty() ? u"不是可用的插件"_s : candidate.error);
    if (!QDir().mkpath(userDir))
        return fail(u"建不了 %1"_s.arg(QDir::toNativeSeparators(userDir)));
    const QString target = QDir(userDir).filePath(candidate.manifest->id);
    const QString sourceDir = QDir::cleanPath(candidate.dir);
    if (QDir::cleanPath(target).compare(sourceDir, Qt::CaseInsensitive) == 0)
        return QDir::toNativeSeparators(target); // installing what is installed: nothing to move
    // A link is a plugin in development: the old folder's removal after the
    // swap must never reach what the link points to (the source code).
    if (const QFileInfo targetInfo(target); targetInfo.isJunction() || targetInfo.isSymLink())
        return fail(u"%1 是链接（开发中的插件？），没有替换；要更新先删掉这个链接"_s.arg(QDir::toNativeSeparators(target)));
    if (QFileInfo::exists(target) && !QFileInfo::exists(target + u"/plugin.json"_s)) {
        // Not an installed plugin: left alone, unless the user, asked, said
        // to put it aside -- renamed beside, never deleted (GitHub #253).
        if (asideForeignTo.isEmpty() || asideForeignTo.contains(u'/') || asideForeignTo.contains(u'\\'))
            return fail(u"%1 不是已安装的插件文件夹，为保留其中的数据，没有覆盖"_s.arg(QDir::toNativeSeparators(target)));
        const QString asideTo = QDir(userDir).filePath(asideForeignTo);
        if (QFileInfo::exists(asideTo))
            return fail(u"%1 已经存在，没有把原来的文件夹改成这个名字"_s.arg(QDir::toNativeSeparators(asideTo)));
        if (!QDir().rename(target, asideTo))
            return fail(u"改不了 %1 的名字：它里面的程序可能还在运行"_s.arg(QDir::toNativeSeparators(target)));
    }
    // What is there goes aside first, and comes back if the new one cannot
    // be put in place.
    QTemporaryDir backup(QDir(userDir).filePath(u".winshun-update-XXXXXX"_s));
    if (!backup.isValid())
        return fail(u"建不了插件更新的临时文件夹"_s);
    const QString aside = backup.filePath(u"plugin"_s);
    const bool had = QFileInfo::exists(target);
    if (had && !QDir().rename(target, aside))
        return fail(u"换不掉原来的 %1：它的程序可能还在运行"_s.arg(QDir::toNativeSeparators(target)));
    // Move directly only when the unpacked folder already sits inside the same
    // app-data hierarchy as `userDir`; renaming from %TEMP% (e.g. C:\Windows\Temp
    // under an elevated host) preserves the temp folder's DACL on NTFS instead
    // of inheriting `userDir`'s, which can deny a restricted plugin runner error 5.
    const auto underFolder = [](const QString& path, const QString& root) {
        const QString cleanPath = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
        const QString cleanRoot = QDir::cleanPath(QFileInfo(root).absoluteFilePath());
        return !cleanRoot.isEmpty() && cleanPath.size() > cleanRoot.size()
            && cleanPath.startsWith(cleanRoot, Qt::CaseInsensitive) && cleanPath[cleanRoot.size()] == u'/';
    };
    const QString appRoot = QFileInfo(QDir::cleanPath(userDir)).absolutePath();
    const bool sameHierarchy = underFolder(candidate.dir, userDir)
        || (QFileInfo(userDir).fileName().compare(u"plugins"_s, Qt::CaseInsensitive) == 0 && underFolder(candidate.dir, appRoot));
    QString why;
    if (candidate.archive && sameHierarchy && QDir().rename(candidate.dir, target))
        why.clear(); // moved in one go
    else
        why = copyTree(candidate.dir, target);
    if (!why.isEmpty()) {
        QDir(target).removeRecursively();
        if (had && !QDir().rename(aside, target)) {
            backup.setAutoRemove(false); // retain the old version if rollback fails
            return fail(why + u"；原来的插件保留在 %1"_s.arg(QDir::toNativeSeparators(aside)));
        }
        return fail(why);
    }
    return QDir::toNativeSeparators(target);
}

void discard(Candidate& candidate)
{
    if (candidate.archive && !candidate.dir.isEmpty() && QFileInfo::exists(candidate.dir))
        QDir(candidate.dir).removeRecursively();
    candidate.dir.clear();
}

QString remove(const QString& userDir, const QString& dataRoot, const QString& id, bool data)
{
    if (!validPluginId(id))
        return u"不是插件 id"_s;
    const QString dataDir = QDir(dataRoot.isEmpty() ? userDir : dataRoot).filePath(id + u".data"_s);
    if (data && QFileInfo::exists(dataDir + u"/plugin.json"_s))
        return u"数据文件夹 %1 中有另一个插件，为保留它，没有删除"_s.arg(QDir::toNativeSeparators(dataDir));
    const QString folder = QDir(userDir).filePath(id);
    if (QFileInfo::exists(folder)) {
        // Renamed out of the way first, then removed. Deleting in place
        // stopped at a file held open (its program running, a library not
        // unloaded yet), with plugin.json gone and the rest left: a folder
        // that was no plugin and could not be installed over (GitHub #253).
        // The rename fails as a whole instead, the plugin staying installed
        // to be removed again later.
        QTemporaryDir holder(QDir(userDir).filePath(u".winshun-remove-XXXXXX"_s));
        if (!holder.isValid())
            return u"建不了删插件的临时文件夹"_s;
        const QString aside = holder.filePath(u"plugin"_s);
        if (!QDir().rename(folder, aside))
            return u"删不掉 %1：它的程序可能还在运行"_s.arg(QDir::toNativeSeparators(folder));
        if (!QDir(aside).removeRecursively())
            holder.setAutoRemove(false); // out of the way of a reinstall; swept at the next start (updates::prepare)
    }
    if (data) {
        if (QFileInfo::exists(dataDir) && !QDir(dataDir).removeRecursively())
            return u"插件已删除，它的数据 %1 删不掉"_s.arg(QDir::toNativeSeparators(dataDir));
    }
    return {};
}

QStringList unconfirmed(const Manifest& manifest, const QStringList& confirmed)
{
    QStringList out;
    for (const QString& name : manifest.permissions.names()) {
        if (!confirmed.contains(name, Qt::CaseInsensitive))
            out.push_back(name);
    }
    return out;
}

} // namespace ws::plugin::install
