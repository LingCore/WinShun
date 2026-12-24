#pragma once

#include "Hdr.h"
#include "SavePrefs.h"

#include <QDateTime>
#include <QImage>
#include <QString>

#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace ws::capture {

// Windows' "Screenshots" folder (Pictures\Screenshots, or where the user
// moved it), created when missing.
QString screenshotsFolder();

// The companion HDR (.jxr) path alongside a saved screenshot picture.
QString companionHdrPath(const QString& picturePath);

struct AutoSaveOutcome {
    QString path;
    QString error;
    // Short diagnostic stage (no paths or filenames): empty on success, or
    // "folder", "mkdir", "write", "hdr", "exception".
    QString stage;
    SaveFormat format = SaveFormat::Png;
};

// Writes `image` (and optional companion HDR .jxr) into `prefs.folder` (or the
// system Screenshots folder when empty) using `prefs.format` (falling back to
// PNG when too large for JPEG/WebP) and `prefs.nameFormat` with a unique suffix
// so existing files are never overwritten.
AutoSaveOutcome writeScreenshotToFolder(const QImage& image, const SavePrefs& prefs, const QString& sourceApp = {},
    const HdrPixels* hdr = nullptr, const QDateTime& when = {});

// Off-GUI-thread serial queue for automatic screenshot saves (#853).
// Starts a below-normal worker on demand, drains queued captures in order so
// rapid back-to-back shots never collide on filenames, exits when idle (no
// resident thread or stack), and flushes all pending saves on destruction.
class AutoSaveQueue {
public:
    struct Task {
        QImage image;
        SavePrefs prefs;
        QString sourceApp;
        std::shared_ptr<const HdrPixels> hdr;
        std::function<void(AutoSaveOutcome)> done;
    };

    AutoSaveQueue() = default;
    ~AutoSaveQueue() { flush(); }
    AutoSaveQueue(const AutoSaveQueue&) = delete;
    AutoSaveQueue& operator=(const AutoSaveQueue&) = delete;

    void enqueue(Task task);
    void flush();

private:
    static void runOne(Task task);

    std::mutex m_mutex;
    std::deque<Task> m_queue;
    bool m_running = false;
    std::jthread m_worker;
};

} // namespace ws::capture
