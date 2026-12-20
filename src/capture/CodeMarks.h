#pragma once

#include "QrCode.h"

#include <QImage>
#include <QList>
#include <QObject>
#include <QRect>
#include <QTimer>

namespace ws::capture {

// The QR codes in a capture's selection, looked for without being asked:
// each gets a small button by it (CaptureCodeMarks.qml), and the toolbar has
// its 二维码 only with one there (CaptureSession::refreshCodeButton). Once the
// selection has held still for kSettleMs the pixels inside it are read on a
// thread of its own, as Q reads them: what Q would find is found here. A
// selection too small to hold a code is not read.
class CodeMarks : public QObject {
    Q_OBJECT

public:
    static constexpr int kSettleMs = 120; // past a held arrow key's steps; found before the hand is at the toolbar
    static constexpr int kSmallest = 40; // px: a side shorter than this holds no code a screen shows
    static constexpr int kMost = 5; // more than a glance can choose from: only the first are marked

    explicit CodeMarks(QObject* parent = nullptr);

    // The selection is `rect` of `picture` (its pixels). The same again
    // changes nothing; moved or sized, the codes still whole inside it stay
    // while it is read again.
    void watch(const QImage& picture, const QRect& rect);
    // No selection: nothing marked, a reading under way is for nothing.
    void clear();
    // The codes of the selection watched, boxes in the picture's pixels.
    const QList<QrCode>& codes() const { return m_codes; }

signals:
    void changed();

private:
    void read();
    void show(QList<QrCode> codes);

    QTimer m_settle;
    QImage m_picture;
    QRect m_rect;
    int m_ticket = 0; // the reading whose answer is wanted
    QList<QrCode> m_codes;
};

} // namespace ws::capture
