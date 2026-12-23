#pragma once

#include "PinTools.h"

#include <QByteArray>
#include <QImage>
#include <QList>
#include <QPoint>
#include <QRect>
#include <QSize>
#include <QString>

#include <vector>

namespace ws::capture::pinkeep {

// The pins on the screen come back after Win顺 starts again (GitHub #629): an
// update, a restart of the computer or a crash took every pin with it, the
// ones sorted into groups too. Each pin's pictures and where and how it
// shows are written into one folder of the plugin's data as it is made and
// as it changes, and taken out when it is closed. The parts here need no
// window: what is kept (State, Content), the folder and its list (Store),
// the files' reading and writing (off the GUI thread), and where a pin goes
// when its monitor is no longer there (reachable). PinManager does the rest.

// How a pin shows, besides its pictures.
struct State {
    QPoint origin; // the picture's top left in full (where a tile opens), physical, virtual desktop
    double zoom = 1.0;
    double fitZoom = 1.0; // what 复位 goes back to
    double opacity = 1.0;
    QPoint scroll; // viewport scroll offset in zoomed pixels, when scrollable
    bool topmost = true;
    bool clickThrough = false;
    bool framed = true;
    bool screenshot = true;
    bool translationShown = false; // of a pin with two sides: which one shows
    PinForm form = PinForm::Full;
    QPoint tab; // a tab on the top edge: its top left
    QString group; // empty: the default group
    QString sourcePath; // the picture file it saves back to (#427)

    bool operator==(const State&) const = default;
};

// A pin's pictures and words: written once, and again only when they change
// (edited, turned, flipped, translated).
struct Content {
    QImage picture; // the picture as it was taken, or its PNG bytes (a collapsed pin keeps only those)
    QByteArray png;
    QImage translated; // 截图翻译: the other side; null: none
    QByteArray project; // the annotations, to edit again
    QString text; // copied words pinned (#388)
    QString words; // the translation as text
};

// One content's files, full paths; empty: none of that kind.
struct Files {
    QString picture;
    QString translated;
    QString project;
    QString text;
    QString words;

    bool operator==(const Files&) const = default;
};

struct Item {
    quint64 id = 0;
    State state;
    Files files; // no picture: not written yet, and not in the list on disk
    QSize size; // the picture's pixels
    qint64 createdMs = 0;
};

// The folder and its list (index.json), in the order the pins were made.
// Only what the list names, and plain files of its own naming directly in the
// folder, are ever deleted.
class Store {
public:
    explicit Store(QString folder);

    const QString& folder() const { return m_folder; }
    // Whether a list is there at all: asked before anything of the pins is made.
    static bool present(const QString& folder);
    // What index.json names, less what has no picture any more; files of
    // ours that it does not name (a write cut short) are taken away. One
    // held by another program (HeldFile.h): none this time, and neither the
    // list nor the files are touched, for the next start.
    void load();
    const QList<Item>& items() const { return m_items; }
    const Item* find(quint64 id) const;

    // A new pin's item. Not on disk until its content is written().
    quint64 add(const State& state, QSize size, qint64 nowMs);
    // False: not there, or as it was.
    bool setState(quint64 id, const State& state);
    // Names for a content of this pin, which the caller writes off the GUI
    // thread (write()) and then reports: written() or discard().
    Files reserve(quint64 id, const Content& content);
    // The content is on disk: the item's files are these now, the ones
    // before them gone. A pin closed meanwhile: these go too.
    void written(quint64 id, const Files& files, QSize size);
    void discard(const Files& files);
    bool remove(quint64 id);
    void clear();

    // The list to disk when it changed since the last time.
    void save();
    bool dirty() const { return m_dirty; }

private:
    bool m_held = false; // see load()
    void removeFiles(const Files& files) const;
    bool removeOwn(const QString& path) const;

    QString m_folder;
    QList<Item> m_items;
    quint64 m_nextId = 1;
    quint64 m_nextFile = 1;
    bool m_dirty = false;
};

// The content into its files (the pictures as PNG, fast to write); false:
// the picture could not be written, and what was is taken away again.
bool write(const Files& files, const Content& content);
// And back. A null picture: the file is gone or does not decode.
Content read(const Files& files);

// Where a pin kept at `picture` (physical) goes on the monitors there are
// now (their work areas): where it was while enough of it shows on one of
// them to take hold of, else onto the nearest one.
inline constexpr int kHold = 64; // physical px of it that have to show, each way
QPoint reachable(const QRect& picture, const std::vector<QRect>& monitors);

} // namespace ws::capture::pinkeep
