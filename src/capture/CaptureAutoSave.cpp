#include "CaptureAutoSave.h"

#include "FileNameTemplate.h"
#include "Geometry.h"
#include "PictureWrite.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFileInfo>

#include <knownfolders.h>
#include <shlobj.h>
#include <windows.h>

using namespace Qt::StringLiterals;

namespace ws::capture {

QString screenshotsFolder()
{
    PWSTR path = nullptr;
    QString folder;
    if (SUCCEEDED(::SHGetKnownFolderPath(FOLDERID_Screenshots, KF_FLAG_CREATE, nullptr, &path)))
        folder = QString::fromWCharArray(path);
    ::CoTaskMemFree(path);
    if (folder.isEmpty()) {
        if (SUCCEEDED(::SHGetKnownFolderPath(FOLDERID_Pictures, KF_FLAG_CREATE, nullptr, &path)))
            folder = QDir(QString::fromWCharArray(path)).filePath(u"Screenshots"_s);
        ::CoTaskMemFree(path);
        if (!folder.isEmpty())
            QDir().mkpath(folder);
    }
    return QDir::toNativeSeparators(folder);
}

QString companionHdrPath(const QString& picturePath)
{
    const QFileInfo info(picturePath);
    return QDir::toNativeSeparators(info.dir().filePath(info.completeBaseName() + u".jxr"_s));
}

AutoSaveOutcome writeScreenshotToFolder(const QImage& image, const SavePrefs& prefs, const QString& sourceApp,
    const HdrPixels* hdr, const QDateTime& when)
{
    AutoSaveOutcome out;
    out.format = fittingFormat(prefs.format, image.size());
    const QString folder = prefs.folder.isEmpty() ? screenshotsFolder() : prefs.folder;
    if (folder.isEmpty()) {
        out.stage = u"folder"_s;
        out.error = QCoreApplication::translate("ws::capture::Capture", "找不到“屏幕截图”文件夹");
        return out;
    }
    const QFileInfo folderInfo(folder);
    if ((folderInfo.exists() && !folderInfo.isDir()) || (!folderInfo.exists() && !QDir().mkpath(folder))) {
        out.stage = u"mkdir"_s;
        out.error = QCoreApplication::translate("ws::capture::Capture", "无法创建文件夹 %1")
                        .arg(QDir::toNativeSeparators(folder));
        return out;
    }
    const QDir dir(folder);
    const QDateTime ts = when.isValid() ? when : QDateTime::currentDateTime();
    out.path = QDir::toNativeSeparators(dir.filePath(uniqueScreenshotFileName(
        prefs.nameFormat, {ts, image.size(), sourceApp},
        [&](const QString& name) {
            const QString full = dir.filePath(name);
            return QFileInfo::exists(full) || (hdr && QFileInfo::exists(companionHdrPath(full)));
        },
        fileExtension(out.format))));
    if (out.format != prefs.format)
        qInfo() << "Screenshot: too long for the chosen format, saved as PNG:" << image.size();
    out.error = writeImageFile(image, out.path);
    if (!out.error.isEmpty()) {
        out.stage = u"write"_s;
        return out;
    }
    if (hdr && !isPdfExtension(out.path) && !writeJxr(companionHdrPath(out.path), *hdr)) {
        out.stage = u"hdr"_s;
        out.error = QCoreApplication::translate("ws::capture::Capture", "截图已保存，但 HDR 图片没能保存到 %1")
                        .arg(companionHdrPath(out.path));
    }
    return out;
}

void AutoSaveQueue::enqueue(Task task)
{
    if (task.image.isNull())
        return;
    std::jthread previous;
    {
        std::scoped_lock lock(m_mutex);
        m_queue.push_back(std::move(task));
        if (m_running)
            return;
        m_running = true;
        previous = std::move(m_worker);
    }
    m_worker = std::jthread([this, previous = std::move(previous)]() mutable {
        try {
            if (previous.joinable())
                previous.join();
            ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
            for (;;) {
                Task next;
                {
                    std::scoped_lock lock(m_mutex);
                    if (m_queue.empty()) {
                        m_running = false;
                        return;
                    }
                    next = std::move(m_queue.front());
                    m_queue.pop_front();
                }
                runOne(std::move(next));
            }
        } catch (...) {
            std::scoped_lock lock(m_mutex);
            m_running = false;
        }
    });
}

void AutoSaveQueue::flush()
{
    std::jthread worker;
    {
        std::scoped_lock lock(m_mutex);
        worker = std::move(m_worker);
    }
    if (worker.joinable())
        worker.join();
}

void AutoSaveQueue::runOne(Task task)
{
    AutoSaveOutcome outcome;
    try {
        outcome = writeScreenshotToFolder(task.image, task.prefs, task.sourceApp, task.hdr.get());
    } catch (...) {
        outcome.stage = u"exception"_s;
        outcome.error = QCoreApplication::translate("ws::capture::Capture", "无法保存到 %1")
                            .arg(QDir::toNativeSeparators(task.prefs.folder));
    }
    // Release pixel buffers before notifying so IdleTrim sees the freed memory.
    task.image = {};
    task.hdr.reset();
    if (task.done)
        task.done(std::move(outcome));
}

} // namespace ws::capture
