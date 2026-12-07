#pragma once

#include "SmartRedact.h"

#include <QList>
#include <QPointF>
#include <QRectF>
#include <QString>

// The OCR window's picture beside its words (OcrPanel.qml): which characters
// of the words stand where in the picture, so that what is selected in the
// words is marked on the picture, and a drag over the picture selects the
// words under it. The words can be edited; a character keeps its place in
// the picture through that as long as it is still there. Plain C++ on plain
// values, so the tests run it without the reader or a window.
namespace ws::capture {

class OcrTextMap {
public:
    // One line the reader found (image px) and where its text starts in the
    // words: `line.text` is words[at, at + line.text.size()).
    struct Run {
        int at = 0;
        RedactLine line;
    };

    OcrTextMap() = default;
    // `words`: as read, a line break between the lines; `runs` in their order in it.
    OcrTextMap(const QString& words, const QList<Run>& runs);

    // No character of the words has a place in the picture.
    bool isEmpty() const { return m_runs.isEmpty(); }

    // The words as they are now. What stayed keeps its place: all before and
    // after the change, and in between when only spaces and line breaks were
    // added or taken away (合并换行).
    void edited(const QString& now);

    // Where characters [from, to) of the words as they are now stand in the
    // picture, image px: one box for each line's part (two where words
    // between them were taken out), in reading order.
    QList<QRectF> boxes(int from, int to) const;

    // The place in the words (as they are now: between two characters, 0 to
    // their length) nearest `point` of the picture, as a click in a text
    // editor puts its cursor: on a line's left half of a character before it,
    // else after it; beside or between the lines, at the nearest line's
    // nearest end. -1 without places.
    int positionAt(QPointF point) const;

    // Whether `point` is on a line's words (within `padding` image px): the text cursor is shown there.
    bool textAt(QPointF point, double padding = 2.0) const;

private:
    struct Placed {
        QRectF box; // the line's, image px
        int from = 0; // its characters in the words as read: [from, to)
        int to = 0;
        int row = 0; // the line of the words it is on
        bool upright = false; // read top to bottom: no place for each character
        QList<double> edges; // to - from + 1 of them, 0 (the line's start) to 1; empty when upright
        QRectF glyph(int index) const; // of the character at `index` of the words as read
    };
    struct Row {
        double top = 0;
        double bottom = 0;
        int first = 0; // in m_runs
        int count = 0;
    };

    int runAt(int index) const; // the run a character of the words as read is in; -1: a space or break between them
    int nowBefore(int read) const; // the place in the words now of the place before character `read` as read
    int nowAfter(int read) const; // and of the place after character `read - 1`

    QList<Placed> m_runs; // in reading order
    QList<Row> m_rows;
    QString m_now;
    QList<int> m_origin; // for each character now, its index in the words as read; -1: typed since
};

} // namespace ws::capture
