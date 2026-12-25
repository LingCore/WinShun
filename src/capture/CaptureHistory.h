#pragma once

#include <QByteArray>
#include <QImage>
#include <QRect>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>
#include <thread>
#include <vector>

namespace ws::capture {

// A capture taken, as , and . in the overlay bring it back (截图历史, as in
// PixPin and Snipaste): every monitor's frozen picture, where the selection
// was, and the annotations over it, editable again.
struct HistoryShot {
    struct Screen {
        QRect rect; // physical, virtual desktop
        qreal dpr = 1;
        QImage image; // rect.size()
    };
    QString id; // its folder's name: when it was taken, ms since the epoch
    std::vector<Screen> screens;
    int screen = -1; // the selection's, an index into screens
    QRect selection; // physical, that monitor's own
    // The selection was over several monitors (GitHub #409): `screen` is -1,
    // and `selection` and the annotations are on their picture together (the
    // box round all of them, physical, 0,0 at its top left).
    bool spans = false;
    QByteArray document; // the annotations' doc.json, on that monitor's whole picture; empty: none

    // Shown on monitors where `monitors` are now (physical, virtual desktop),
    // each by its own picture: the same ones, wherever they are listed.
    bool fits(const std::vector<QRect>& monitors) const;
};

// Lightweight metadata read from meta.json without decoding full-screen PNGs.
struct HistorySummary {
    QString id;
    QSize selectionSize;
    qint64 createdMs = 0;
    bool annotated = false;
};

// The last captures on the disk, a folder each (<id>\: meta.json, a PNG per
// monitor, doc.json), newest kept, up to the limit. Written off the GUI
// thread, one after another (a capture's frames take a few hundred ms to
// encode); a folder is renamed into place once whole, so one cut short
// (the program ended meanwhile) is never read, and goes with the next write.
class CaptureHistory {
public:
    CaptureHistory() = default;
    ~CaptureHistory(); // the writes under way finish first
    CaptureHistory(const CaptureHistory&) = delete;
    CaptureHistory& operator=(const CaptureHistory&) = delete;

    void setFolder(const QString& folder) { m_folder = folder; }
    QString folder() const { return m_folder; }
    // How many are kept: 0, none, and the ones there are deleted (after the
    // writes under way).
    void setLimit(int count);
    int limit() const { return m_limit; }
    bool enabled() const { return m_limit > 0 && !m_folder.isEmpty(); }

    // Their ids, newest first, as on the disk now.
    QStringList ids() const;
    // Optional notification once a background write (and its HistoryShot
    // pixel buffers) has finished. Called on the writer thread.
    void setOnWritten(std::function<void()> callback) { m_onWritten = std::move(callback); }
    // Kept, the oldest beyond the limit deleted; `replaces`, a capture brought
    // back and taken again (the same pictures), goes too.
    void add(HistoryShot shot, const QString& replaces = {});
    // Read back, its pictures decoded: blocking (the caller's own thread).
    static std::optional<HistoryShot> read(const QString& folder, const QString& id);
    // Read lightweight metadata only (no PNG decoding).
    static std::optional<HistorySummary> readSummary(const QString& folder, const QString& id);
    // Removes a single saved shot folder safely (flushes pending writes first).
    bool remove(const QString& id);
    // Removes all saved shot folders in `m_folder` without disabling history.
    void clear();
    // Waits for the writes under way (tests).
    void flush();

private:
    // On the writing thread: the shot's folder, then the ones over the limit.
    static void write(const QString& folder, const HistoryShot& shot);
    static void prune(const QString& folder, int limit, const QString& replaces);

    QString m_folder;
    int m_limit = 10;
    std::function<void()> m_onWritten;
    std::jthread m_writer; // each write joins the one before it
};

// Rendered output of a saved HistoryShot for pinning back onto the screen
// (single monitor or spanning multiple monitors, with annotations composed
// and packed as an editable project).
struct RenderedHistoryShot {
    QImage image;
    QByteArray project;
    QPoint origin; // physical, virtual desktop
};

std::optional<RenderedHistoryShot> renderHistoryShot(const HistoryShot& shot);

} // namespace ws::capture
