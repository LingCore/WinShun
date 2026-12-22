#include "CompareTool.h"

#include "CommandLaunch.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <windows.h>

using namespace Qt::StringLiterals;

namespace ws::comparetool {

namespace {

constexpr qint64 kKeptSecs = 60 * 60;

// A program's path as its installer wrote it, for the user or the machine,
// by a 64-bit or a 32-bit installer. Empty when it is not there (any more).
QString registered(const wchar_t* key, const wchar_t* value)
{
    for (const HKEY root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
        for (const DWORD view : {RRF_SUBKEY_WOW6464KEY, RRF_SUBKEY_WOW6432KEY}) {
            wchar_t text[MAX_PATH * 2] {};
            DWORD size = sizeof text - sizeof(wchar_t);
            if (::RegGetValueW(root, key, value, RRF_RT_REG_SZ | view, nullptr, text, &size) != ERROR_SUCCESS)
                continue;
            if (const QString path = QString::fromWCharArray(text); QFileInfo(path).isFile())
                return QDir::toNativeSeparators(path);
        }
    }
    return {};
}

QString beyondCompare()
{
    for (const wchar_t* key : {L"SOFTWARE\\Scooter Software\\Beyond Compare", L"SOFTWARE\\Scooter Software\\Beyond Compare 5",
             L"SOFTWARE\\Scooter Software\\Beyond Compare 4", L"SOFTWARE\\Scooter Software\\Beyond Compare 3"}) {
        if (const QString path = registered(key, L"ExePath"); !path.isEmpty())
            return path;
    }
    return commandlaunch::resolveProgram(u"BCompare.exe"_s); // a portable one on PATH
}

QString winMerge()
{
    const QString path = registered(L"SOFTWARE\\Thingamahoochie\\WinMerge", L"Executable");
    return path.isEmpty() ? commandlaunch::resolveProgram(u"WinMergeU.exe"_s) : path;
}

// Its installers, for the user or for all, write no path of their own.
QString visualStudioCode()
{
    for (const QString& folder : {qEnvironmentVariable("LOCALAPPDATA") + u"\\Programs"_s, qEnvironmentVariable("ProgramFiles")}) {
        if (const QString path = folder + u"\\Microsoft VS Code\\Code.exe"_s; QFileInfo(path).isFile())
            return path;
    }
    return {};
}

bool write(const QString& path, const QString& text)
{
    QFile file(path);
    const QByteArray bytes = "\xEF\xBB\xBF" + text.toUtf8();
    return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && file.write(bytes) == bytes.size() && file.flush();
}

} // namespace

std::optional<Tool> installed()
{
    if (const QString path = beyondCompare(); !path.isEmpty())
        return Tool {u"Beyond Compare"_s, path, {}};
    if (const QString path = winMerge(); !path.isEmpty())
        return Tool {u"WinMerge"_s, path, u"/u "_s}; // not into its list of recent files: these are temporary
    if (const QString path = visualStudioCode(); !path.isEmpty())
        return Tool {u"VS Code"_s, path, u"--diff "_s};
    return std::nullopt;
}

QString arguments(const Tool& tool, const QString& left, const QString& right)
{
    return tool.options + u'"' + QDir::toNativeSeparators(left) + u"\" \""_s + QDir::toNativeSeparators(right) + u'"';
}

QStringList writePair(const QString& folder, const QString& leftName, const QString& left, const QString& rightName,
    const QString& right)
{
    QDir dir(folder);
    if (!dir.mkpath(u"."_s))
        return {};
    const QDateTime now = QDateTime::currentDateTime();
    for (const QFileInfo& old : dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
        if (!old.isJunction() && old.lastModified().secsTo(now) > kKeptSecs)
            QDir(old.filePath()).removeRecursively();
    }
    const QString pair = QString::number(now.toMSecsSinceEpoch());
    if (!dir.mkdir(pair) || !dir.cd(pair))
        return {};
    const QStringList files {dir.filePath(leftName), dir.filePath(rightName)};
    if (write(files[0], left) && write(files[1], right))
        return files;
    dir.removeRecursively();
    return {};
}

} // namespace ws::comparetool
