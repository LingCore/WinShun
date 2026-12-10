#include "CopyQFiles.h"

#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QVariantMap>

#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <memory>
#include <optional>

using namespace Qt::StringLiterals;

namespace ws::copyq {

namespace {

constexpr qint32 kMaxItems = 100'000; // CopyQ's own limit for a tab
constexpr qint32 kMaxTypes = 1000; // MIME types in one item
constexpr qint64 kMaxExport = 1024ll * 1024 * 1024;
constexpr qint64 kMaxDataFile = 256ll * 1024 * 1024;
constexpr auto kStream = QDataStream::Qt_4_7; // as CopyQ writes

struct TabFile {
    QString prefix; // "copyq", or "copyq-<session>"
    QString name;
};

std::optional<TabFile> tabFile(const QString& fileName)
{
    static const QRegularExpression shape(u"^(copyq.*?)_tab_([A-Za-z0-9+=-]+)\\.dat$"_s);
    const QRegularExpressionMatch match = shape.match(fileName);
    if (!match.hasMatch())
        return std::nullopt;
    QByteArray base64 = match.captured(2).toLatin1();
    base64.replace('-', '/'); // a file name cannot have the slash
    return TabFile {match.captured(1), QString::fromUtf8(QByteArray::fromBase64(base64))};
}

QStringList tabFiles(const QString& folder)
{
    QStringList files = QDir(folder).entryList({u"copyq*_tab_*.dat"_s}, QDir::Files, QDir::Name);
    files.removeIf([](const QString& name) { return !tabFile(name); });
    return files;
}

// How many items the bytes of a tab say they have.
int countOf(const QByteArray& start)
{
    QDataStream in(start);
    in.setVersion(kStream);
    qint32 count = 0;
    in >> count;
    return in.status() == QDataStream::Ok ? std::clamp<qint32>(count, 0, kMaxItems) : 0;
}

// A tab of the itemencrypted plugin starts with its name for itself, as a QString.
bool encrypted(const QByteArray& start)
{
    QByteArray mark;
    for (const char c : QByteArrayView("CopyQ_encrypted_tab")) {
        mark.append('\0');
        mark.append(c);
    }
    return start.mid(4, mark.size()) == mark;
}

Tab fromFile(const QString& path)
{
    Tab tab;
    const QFileInfo info(path);
    tab.name = tabFile(info.fileName()).value_or(TabFile {{}, info.completeBaseName()}).name;
    tab.file = path;
    tab.changed = info.lastModified().toMSecsSinceEpoch();
    QFile file(path);
    const QByteArray start = file.open(QIODevice::ReadOnly) ? file.read(64) : QByteArray();
    tab.locked = encrypted(start);
    tab.items = tab.locked ? 0 : countOf(start);
    return tab;
}

// The order of the tabs as CopyQ shows them: [Options] tabs of its settings,
// which are beside the tabs, or (since 17.0.0) in %APPDATA%.
QStringList tabOrder(const QString& folder, const QString& prefix)
{
    const QString ini = prefix + u".ini"_s;
    for (const QString& path : {folder + u'/' + ini, folder + u'/' + prefix + u'/' + ini,
             qEnvironmentVariable("APPDATA") + u'/' + prefix + u'/' + ini}) {
        if (!QFile::exists(path))
            continue;
        const QStringList tabs = QSettings(path, QSettings::IniFormat).value(u"Options/tabs"_s).toStringList();
        if (!tabs.isEmpty())
            return tabs;
    }
    return {};
}

Tab fromExport(const QVariantMap& map)
{
    Tab tab;
    tab.name = map.value(u"name"_s).toString();
    tab.data = map.value(u"data"_s).toByteArray();
    tab.locked = encrypted(tab.data);
    tab.items = tab.locked ? 0 : countOf(tab.data);
    return tab;
}

Open exported(const QString& path, std::vector<Tab>& out)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > kMaxExport)
        return Open::NotCopyQ;
    QDataStream in(&file);
    in.setVersion(kStream);
    QByteArray header;
    in >> header;
    if (header.startsWith("CopyQ v5"))
        return Open::Password;
    if (header.startsWith("CopyQ v4")) {
        QVariantMap settings; // and the list of tabs; each follows by itself
        in >> settings;
        while (in.status() == QDataStream::Ok && !in.atEnd()) {
            QVariantMap tab;
            in >> tab;
            if (in.status() == QDataStream::Ok)
                out.push_back(fromExport(tab));
        }
    } else if (header.startsWith("CopyQ v3")) {
        QVariantMap all;
        in >> all;
        const QVariantList tabs = all.value(u"tabs"_s).toList();
        for (const QVariant& tab : tabs)
            out.push_back(fromExport(tab.toMap()));
    } else if (header.startsWith("CopyQ v2") || header.startsWith("CopyQ v1")) { // one tab: its name, its items
        Tab tab;
        in >> tab.name;
        tab.data = file.readAll();
        tab.items = countOf(tab.data);
        out.push_back(std::move(tab));
    } else {
        return Open::NotCopyQ;
    }
    return out.empty() ? Open::NotCopyQ : Open::Ok;
}

// CopyQ writes the common beginnings of MIME types as one hex digit.
QString expandedType(const QString& stored)
{
    static const char16_t* const kBeginnings[] {u"", u"application/x-copyq-owner-window-title", u"application/x-copyq-item-notes",
        u"application/x-copyq-", u"text/plain", u"text/html", u"text/uri-list", u"image/", u"text/", u"application/", u"audio/",
        u"video/"};
    bool ok = false;
    const int id = stored.left(1).toInt(&ok, 16);
    if (!ok || id < 0 || id >= static_cast<int>(std::size(kBeginnings)))
        return {};
    return QString::fromUtf16(kBeginnings[id]) + stored.mid(1);
}

// A large item's bytes, kept in a file of its own; the item has its path.
// Not there (the folder was copied from another computer): the same place
// under items\ beside the tab.
QByteArray dataFile(const QString& stored, const QString& tabFolder)
{
    QString path = QDir::fromNativeSeparators(stored);
    if (tabFolder.isEmpty() || !path.endsWith(u".dat"_s))
        return {};
    if (!QFile::exists(path)) {
        const QStringList parts = path.split(u'/');
        if (parts.size() < 4)
            return {};
        path = tabFolder + u"/items/"_s + parts.mid(parts.size() - 4).join(u'/');
    }
    QFile file(path);
    return file.open(QIODevice::ReadOnly) && file.size() <= kMaxDataFile ? file.readAll() : QByteArray();
}

bool readItem(QDataStream& in, const QString& tabFolder, Item& item, bool& locked)
{
    qint32 version = 0;
    in >> version;
    if (in.status() != QDataStream::Ok)
        return false;
    if (version == -3) { // encrypted
        qint32 size = 0;
        QByteArray bytes;
        in >> size >> bytes;
        locked = true;
        return in.status() == QDataStream::Ok;
    }
    if (version == -2) {
        qint32 types = 0;
        in >> types;
        if (in.status() != QDataStream::Ok || types < 0 || types > kMaxTypes)
            return false;
        for (qint32 i = 0; i < types; ++i) {
            QString stored;
            bool compressed = false;
            QByteArray bytes;
            in >> stored >> compressed >> bytes;
            QString type = expandedType(stored);
            if (in.status() != QDataStream::Ok || type.isEmpty())
                return false;
            if (type.startsWith(u"FILE:"_s)) {
                type = type.mid(5);
                bytes = dataFile(QString::fromUtf8(bytes), tabFolder);
            } else if (compressed) {
                bytes = qUncompress(bytes);
            }
            item.insert(type, bytes);
        }
        return true;
    }
    // CopyQ before 2.6: how many types, each name whole and its bytes compressed.
    if (version < 0 || version > kMaxTypes)
        return false;
    for (qint32 i = 0; i < version; ++i) {
        QString type;
        QByteArray bytes;
        in >> type >> bytes;
        if (in.status() != QDataStream::Ok)
            return false;
        item.insert(type, bytes.isEmpty() ? bytes : qUncompress(bytes));
    }
    return true;
}

QStringList runningCopyQ()
{
    QStringList programs;
    const HANDLE snapshot = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return programs;
    PROCESSENTRY32W entry {};
    entry.dwSize = sizeof entry;
    for (BOOL more = ::Process32FirstW(snapshot, &entry); more; more = ::Process32NextW(snapshot, &entry)) {
        if (::_wcsicmp(entry.szExeFile, L"copyq.exe") != 0)
            continue;
        if (const HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID)) {
            wchar_t path[MAX_PATH * 2] {};
            DWORD length = static_cast<DWORD>(std::size(path));
            if (::QueryFullProcessImageNameW(process, 0, path, &length))
                programs.append(QDir::fromNativeSeparators(QString::fromWCharArray(path, static_cast<qsizetype>(length))));
            ::CloseHandle(process);
        }
    }
    ::CloseHandle(snapshot);
    return programs;
}

// Where an installed CopyQ keeps its tabs: since 17.0.0, and before.
QStringList installedFolders()
{
    QStringList folders;
    if (const QString local = qEnvironmentVariable("LOCALAPPDATA"); !local.isEmpty())
        folders << local + u"/copyq/copyq"_s;
    if (const QString roaming = qEnvironmentVariable("APPDATA"); !roaming.isEmpty())
        folders << roaming + u"/copyq"_s;
    return folders;
}

// Where a portable one at `program` would.
QStringList portableFolders(const QString& program)
{
    const QString beside = QFileInfo(program).absolutePath() + u"/config"_s;
    return {beside, beside + u"/copyq"_s};
}

} // namespace

QString dataFolderIn(const QStringList& folders)
{
    for (const QString& folder : folders) {
        if (!tabFiles(folder).isEmpty())
            return QDir::toNativeSeparators(folder);
    }
    return {};
}

QString dataFolder()
{
    QStringList folders;
    // A portable copy is where its program is: the one running, first.
    for (const QString& program : runningCopyQ())
        folders << portableFolders(program);
    return dataFolderIn(folders + installedFolders());
}

QString runningFor(const QString& folder)
{
    const auto among = [&folder](const QStringList& folders) {
        const QString wanted = QDir::cleanPath(QDir::fromNativeSeparators(folder));
        return std::ranges::any_of(folders, [&](const QString& other) {
            return QDir::cleanPath(QDir::fromNativeSeparators(other)).compare(wanted, Qt::CaseInsensitive) == 0;
        });
    };
    for (const QString& program : runningCopyQ()) {
        const QStringList own = portableFolders(program);
        // An installed one keeps nothing beside its program.
        if (among(own) || (among(installedFolders()) && dataFolderIn(own).isEmpty()))
            return program;
    }
    return {};
}

bool exportAll(const QString& program, const QString& file)
{
    QProcess copyq;
    // Forward slashes: CopyQ reads a backslash in an argument as an escape.
    copyq.start(program, {u"exportData"_s, QDir::fromNativeSeparators(file)});
    if (!copyq.waitForFinished(60'000)) {
        copyq.kill();
        copyq.waitForFinished(1000);
        return false;
    }
    return copyq.exitStatus() == QProcess::NormalExit && copyq.exitCode() == 0 && QFileInfo(file).size() > 0;
}

bool isCopyQ(const QString& path)
{
    const QFileInfo info(path);
    if (info.isDir())
        return !tabFiles(path).isEmpty();
    if (tabFile(info.fileName()))
        return true;
    QFile file(path);
    // An export begins with "CopyQ v…" as a QByteArray: its length, then it.
    return file.open(QIODevice::ReadOnly) && file.read(11) == QByteArray("\0\0\0\x08" "CopyQ v", 11);
}

Open tabs(const QString& path, std::vector<Tab>& out)
{
    out.clear();
    const QFileInfo info(path);
    if (info.isDir()) {
        const QString folder = QDir::fromNativeSeparators(info.absoluteFilePath());
        const QStringList files = tabFiles(folder);
        if (files.isEmpty())
            return Open::NotCopyQ;
        for (const QString& name : files)
            out.push_back(fromFile(folder + u'/' + name));
        const QStringList order = tabOrder(folder, tabFile(files.first())->prefix);
        const auto place = [&order](const Tab& tab) {
            const qsizetype at = order.indexOf(tab.name);
            return at < 0 ? order.size() : at;
        };
        std::ranges::stable_sort(out, {}, place);
        return Open::Ok;
    }
    if (tabFile(info.fileName())) {
        out.push_back(fromFile(info.absoluteFilePath()));
        return Open::Ok;
    }
    return exported(path, out);
}

bool read(const Tab& tab, const std::function<bool(Item&&)>& take, int* locked)
{
    QFile file(tab.file);
    std::unique_ptr<QDataStream> in;
    if (!tab.file.isEmpty()) {
        if (!file.open(QIODevice::ReadOnly))
            return false;
        in = std::make_unique<QDataStream>(&file);
    } else {
        in = std::make_unique<QDataStream>(tab.data);
    }
    in->setVersion(kStream);
    qint32 count = 0;
    *in >> count;
    if (in->status() != QDataStream::Ok || count < 0)
        return false;
    // An exported file brings its bytes along and no files of its own.
    const QString folder = tab.file.isEmpty() ? QString() : QDir::fromNativeSeparators(QFileInfo(tab.file).absolutePath());
    for (qint32 i = 0; i < std::min(count, kMaxItems); ++i) {
        Item item;
        bool itemLocked = false;
        if (!readItem(*in, folder, item, itemLocked))
            return false;
        if (itemLocked) {
            if (locked)
                ++*locked;
            continue;
        }
        if (!take(std::move(item)))
            break;
    }
    return true;
}

QString shownName(const QString& name)
{
    static const QRegularExpression after(u"\\s*[(（]&\\w[)）]"_s);
    QString shown = name;
    shown.remove(after);
    shown.replace(u"&&"_s, u"\u0001"_s);
    shown.remove(u'&');
    shown.replace(u'\u0001', u'&');
    shown = shown.trimmed();
    return shown.isEmpty() ? name : shown;
}

} // namespace ws::copyq
