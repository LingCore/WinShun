#pragma once

#include "DocExtractor.h"

#include <QImage>
#include <QString>

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>
#include <vector>

class QQuickImageProvider;

namespace ws {

// Draws the pages of the PDF in a preview (GitHub #813) on a thread of its
// own, started with the first of them: every one is asked of the document
// reader's process (DocExtractor::PageReader), so neither the window nor the
// thread files are read on waits for it. The page the view is at comes first,
// then its neighbours; what has scrolled away before its turn is not drawn.
//
// Its pictures are "image://<scheme>/<name()>" (imageProvider).
class PdfPageRenderer {
public:
    using Part = extractproto::PagePart;
    struct Document {
        std::unique_ptr<DocExtractor::PageReader> reader;
        // The same file again, after a page ended the reader's process.
        std::function<DocExtractor::Opened(const std::function<bool()>& cancelled)> reopen;
        // The page to go on looking for the words from; none: found, or not looked for.
        std::optional<std::uint32_t> findFrom;
    };
    // The first of the words, `y` (0..1) down that page. From the drawing thread.
    using Found = std::function<void(quint64 serial, int page, double y)>;

    explicit PdfPageRenderer(Found found = {});
    ~PdfPageRenderer(); // waits for the page being drawn to be given up
    PdfPageRenderer(const PdfPageRenderer&) = delete;
    PdfPageRenderer& operator=(const PdfPageRenderer&) = delete;

    // Its pages from now on; the one before it is let go of (on the thread:
    // ending its process takes a moment). Returns what its pictures' names
    // begin with.
    quint64 open(Document document);
    void close();
    // The page the view is at: what is nearest to it is drawn first.
    void setCurrentPage(int page) { m_current = page; }

    class Job;
    struct ParsedName {
        quint64 serial = 0;
        Part part;
        bool thumbnail = false;
    };
    // `done` is called once, from any thread and not to be waited in, with the
    // picture (null: it cannot be drawn, or the document is another now),
    // unless cancel() said it will not be. `thumbnail`: queued behind main-view
    // page draws so scrolling never stalls on sidebar thumbnails.
    std::shared_ptr<Job> draw(quint64 serial, const Part& part, std::function<void(QImage)> done, bool thumbnail = false);
    bool cancel(const std::shared_ptr<Job>& job);

    static QString name(quint64 serial, const Part& part, bool thumbnail = false);
    static std::optional<ParsedName> parseName(const QString& name);
    // For a QML engine, which owns it.
    static QQuickImageProvider* imageProvider(std::shared_ptr<PdfPageRenderer> renderer);
    // What the reader drew, as a picture that keeps those bytes.
    static QImage picture(std::shared_ptr<const void> pixels, const Part& part);

private:
    struct Open; // the document, as the thread has it
    void run(const std::stop_token& stop);
    QImage drawNow(Open& open, const Part& part, const std::function<bool()>& cancelled);
    static void finish(Job& job, QImage picture);

    const Found m_found;
    std::atomic<quint64> m_serial {0};
    std::atomic<int> m_current {0};
    std::mutex m_mutex; // the rest
    std::condition_variable_any m_wake;
    std::vector<std::shared_ptr<Job>> m_jobs; // not begun
    Document m_next;
    bool m_changed = false; // m_next is to be taken over
    std::jthread m_thread; // last: ends before the rest goes
};

} // namespace ws
