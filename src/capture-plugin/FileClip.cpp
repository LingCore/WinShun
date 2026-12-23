#include "FileClip.h"

#include "FileNameTemplate.h"
#include "Geometry.h"
#include "PictureWrite.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QPointer>

#include <thread>
#include <utility>

#include <windows.h>
#include <ole2.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

using namespace Qt::StringLiterals;

namespace ws::captureplugin {

bool copyFileToClipboard(const QString& path)
{
    const QString file = QDir::toNativeSeparators(path);
    if (file.isEmpty() || !QFileInfo(file).isFile())
        return false;
    // The file's own data object, as Explorer's Copy has it (the file list,
    // the shell's id list, "copy" as the effect); kept by Windows after this
    // program is gone.
    Microsoft::WRL::ComPtr<IShellItem> item;
    Microsoft::WRL::ComPtr<IDataObject> data;
    if (FAILED(::SHCreateItemFromParsingName(reinterpret_cast<const wchar_t*>(file.utf16()), nullptr, IID_PPV_ARGS(&item)))
        || FAILED(item->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data))))
        return false;
    if (FAILED(::OleSetClipboard(data.Get())))
        return false;
    ::OleFlushClipboard();
    return true;
}

int dropOldCopies(const QString& folder, qint64 olderThanMs)
{
    const QDir dir(folder);
    if (folder.isEmpty() || !dir.exists())
        return 0;
    const QDateTime limit = QDateTime::currentDateTime().addMSecs(-olderThanMs);
    int gone = 0;
    for (const QFileInfo& info : dir.entryInfoList(QDir::Files | QDir::NoSymLinks | QDir::NoDotAndDotDot)) {
        if (info.lastModified() < limit && QFile::remove(info.absoluteFilePath()))
            ++gone;
    }
    return gone;
}

int sweepHandoffFiles(const QString& folder, quint64 activePid)
{
    const QDir dir(folder);
    if (folder.isEmpty() || !dir.exists())
        return 0;
    const QString keepPrefix = activePid != 0 ? QString::number(activePid) + u'-' : QString();
    int gone = 0;
    for (const QFileInfo& info : dir.entryInfoList(QDir::Files | QDir::NoSymLinks | QDir::NoDotAndDotDot)) {
        const QString suffix = info.suffix();
        if (suffix.compare(u"wimg"_s, Qt::CaseInsensitive) != 0
            && suffix.compare(u"wsproj"_s, Qt::CaseInsensitive) != 0)
            continue;
        if (!keepPrefix.isEmpty() && info.fileName().startsWith(keepPrefix))
            continue;
        if (QFile::remove(info.absoluteFilePath()))
            ++gone;
    }
    return gone;
}

QString stageFileCopy(const QString& sourceFile, const QString& folder)
{
    const QFileInfo info(sourceFile);
    if (!info.isFile() || folder.isEmpty() || !QDir().mkpath(folder))
        return {};
    dropOldCopies(folder, kCopyKeptMs);
    const QDir dir(folder);
    const QString suffix = info.suffix().isEmpty() ? u".png"_s : u"."_s + info.suffix();
    const QString target = dir.filePath(capture::uniqueScreenshotFileName({}, {QDateTime::currentDateTime(), {}, {}},
        [&](const QString& name) { return dir.exists(name); }, suffix));
    if (!QFile::copy(sourceFile, target))
        return {};
    return target;
}

QString writePictureCopy(const QImage& image, const QString& folder)
{
    if (image.isNull() || folder.isEmpty() || !QDir().mkpath(folder))
        return {};
    dropOldCopies(folder, kCopyKeptMs);
    const QDir dir(folder);
    const QString file = dir.filePath(capture::screenshotFileName(QDateTime::currentDateTime(), [&](const QString& name) { return dir.exists(name); }));
    if (const QString error = capture::writeImageFile(image, file); !error.isEmpty()) {
        qWarning() << "Screen capture: the picture to copy as a file was not written";
        return {};
    }
    return file;
}

void copyPictureAsFile(QObject* context, const QImage& image, const QString& folder, std::function<void(const QString& file)> done)
{
    std::thread([context = QPointer<QObject>(context), image, folder, done = std::move(done)]() mutable {
        const QString file = writePictureCopy(image, folder);
        QMetaObject::invokeMethod(qApp, [context, file, done = std::move(done)] {
            if (!context)
                return;
            const bool taken = !file.isEmpty() && copyFileToClipboard(file);
            if (!file.isEmpty() && !taken)
                QFile::remove(file);
            if (done)
                done(taken ? file : QString());
        }, Qt::QueuedConnection);
    }).detach();
}

} // namespace ws::captureplugin
