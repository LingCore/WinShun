#pragma once

#include "PdfPageRenderer.h"

#include <QAbstractListModel>
#include <QList>
#include <QPointF>
#include <QRect>
#include <QSize>
#include <QSizeF>
#include <QString>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

#include <memory>
#include <vector>

namespace ws {

// The pages of the PDF in a preview (GitHub #813), laid out one under another
// for PdfPreview.qml. It knows where each page is, so the view is as long as
// the whole document from the start; its rows are only the pages in sight and
// a little before and after them, so a document of thousands costs no more
// than one of three.
//
// Every edge is on a whole device pixel (m_*: device pixels), and a page's
// picture has exactly the pixels it is shown on. While the size changes (the
// wheel zooms, an edge is dragged) the pictures there are are stretched, and
// drawn anew once it rests. A page too large to be drawn whole at its size is
// drawn as far as it is in sight (partSource), over a coarser whole.
//
// The view says how large it is and where it is (setView, moveTo); what
// changes the layout returns where it is to be then, so that what was looked
// at stays where it was. QML's sizes and positions are logical pixels.
class PdfPageModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by FilePreview")
    Q_PROPERTY(int pageCount READ pageCount NOTIFY opened FINAL)
    Q_PROPERTY(quint64 serial READ serial NOTIFY opened FINAL)
    Q_PROPERTY(int currentPage READ currentPage NOTIFY currentPageChanged FINAL) // from 1; 0: no document
    Q_PROPERTY(qreal contentWidth READ contentWidth NOTIFY laidOut FINAL)
    Q_PROPERTY(qreal contentHeight READ contentHeight NOTIFY laidOut FINAL)
    Q_PROPERTY(qreal zoom READ zoom NOTIFY laidOut FINAL) // 1: as wide as the view

public:
    enum Role {
        PageRole = Qt::UserRole + 1, // from 1
        XRole,
        YRole,
        WidthRole,
        HeightRole,
        SourceRole, // the whole page
        PartSourceRole, // the part of it in sight, drawn sharper
        PartRole, // ... where on the page it is: a rectangle of 0..1
    };
    static constexpr qreal kLeastZoom = 0.25;
    static constexpr qreal kMostZoom = 8;

    struct Document {
        std::vector<extractproto::PageSize> sizes;
        quint64 serial = 0; // PdfPageRenderer::open's
        QString scheme; // of its pictures
        // Where it opens: the page, and how far down it (0..1; a word found there).
        int page = 0;
        qreal down = 0;
        // That page, drawn already at some width: shown until it is drawn at its own.
        QString firstSource;
        QSize firstSize;
    };

    explicit PdfPageModel(std::shared_ptr<PdfPageRenderer> renderer, QObject* parent = nullptr);

    void open(Document document);
    void close();
    // The words were found further on (PdfPageRenderer::Found): there, unless
    // its user has gone somewhere already.
    void found(quint64 serial, int page, qreal down);

    int pageCount() const { return static_cast<int>(m_document.sizes.size()); }
    quint64 serial() const { return m_document.serial; }
    int currentPage() const { return m_current + 1; }
    qreal contentWidth() const { return m_width / m_dpr; }
    qreal contentHeight() const { return m_height / m_dpr; }
    qreal zoom() const { return m_zoom; }
    // The view the last document was shown in: likely the next one's too.
    qreal viewWidth() const { return m_view.width() / m_dpr; }
    qreal viewScale() const { return m_dpr; }

    // The view's size. Returns the content position that keeps what is at the
    // top of the view there (or shows the place the document opens at).
    Q_INVOKABLE QPointF setView(qreal width, qreal height, qreal dpr);
    // `zoom` times as wide as the view, what is at `x`, `y` in the view staying there.
    Q_INVOKABLE QPointF zoomTo(qreal zoom, qreal x, qreal y);
    // The view scrolled to that content position.
    Q_INVOKABLE void moveTo(qreal contentX, qreal contentY);
    // Jumps to 1-based `page`, returning the content position for the view.
    Q_INVOKABLE QPointF jumpToPage(int page);
    // Proportional thumbnail size (logical, on whole device pixels) and image URL for 0-based `page`.
    Q_INVOKABLE QSizeF thumbnailSize(int page, qreal maxWidth, qreal maxHeight, qreal dpr) const;
    Q_INVOKABLE QString thumbnailSource(int page, qreal width, qreal height, qreal dpr) const;

    // As high as all its pages in a view `width` wide, up to `most` (logical).
    qreal heightFor(qreal width, qreal dpr, qreal most) const;
    // The picture of a page shown `shown` pixels large: as large, unless that is too much for one.
    static QSize pictureSize(QSize shown);
    // How wide a page is made for a view `width` wide (logical), in pixels.
    static QSize pageSize(const extractproto::PageSize& size, qreal width, qreal dpr, qreal zoom = 1);

    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : static_cast<int>(m_rows.size()); }
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

signals:
    void opened(); // another document, or none
    void laidOut(); // sizes and places are others
    void currentPageChanged();
    void placeWanted(QPointF content); // found(): the view is to go there

private:
    struct Row {
        QString source;
        QString partSource;
        QSize partOf; // the page's size the part was drawn for
        QRect part; // of that
    };
    struct Place { // on a page, whatever its size: the part of it (0..1), and pixels before or beyond it
        int page = 0;
        qreal down = 0;
        qreal beyond = 0;
    };

    void layOut();
    int pageAt(qreal y) const; // the last one that begins at or above it
    QRect pageRect(int page) const;
    qreal left(int page) const;
    Place placeAt(qreal y) const;
    qreal positionOf(const Place& place) const;
    QPointF clamped(QPointF at) const;
    QPointF opening() const; // where the document opens
    void updateRows(); // the pages in sight and around it
    void moved(); // m_at is another
    QString sourceFor(int page) const;
    bool updatePart(int page, Row& row) const; // true: another part
    void settle(); // the pictures at the size and place there is now

    const std::shared_ptr<PdfPageRenderer> m_renderer;
    Document m_document;
    qreal m_dpr = 1;
    QSize m_view;
    qreal m_zoom = 1;
    std::vector<QSize> m_sizes; // of each page
    std::vector<qreal> m_tops;
    qreal m_width = 0; // of it all
    qreal m_height = 0;
    QPointF m_at; // the view's top left corner
    int m_openAt = 0; // the page it opens at, or the one the words were found on since
    qreal m_openDown = 0;
    bool m_untouched = true; // where it opened: its user has not scrolled or zoomed
    int m_current = -1;
    int m_first = 0; // the page of row 0
    QList<Row> m_rows;
    bool m_settled = false; // the pictures are for this layout
    bool m_drawn = false; // ... or were, since the document opened
    QTimer m_settle;
};

} // namespace ws
