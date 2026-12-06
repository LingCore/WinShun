#pragma once

#include "Clothesline.h"
#include "platform/Shell.h"

#include <QAbstractListModel>
#include <QByteArray>
#include <QImage>
#include <QObject>
#include <QPointer>
#include <QQuickWindow>
#include <QRect>
#include <QString>
#include <QTimer>
#include <QVariantList>

#include <windows.h>

#include <functional>
#include <vector>

class QQmlEngine;

namespace ws::captureplugin {

class LineThumbs;

// What hangs, for Clothesline.qml's Repeater, left to right.
class LineModel : public QAbstractListModel {
    Q_OBJECT

public:
    enum Role {
        IdRole = Qt::UserRole + 1,
        ThumbRole, // image://line/<id>
        WidthRole, // the picture's pixels
        HeightRole,
        KeptRole,
        FreshRole, // just hung: it drops onto the line and swings once
        LeavingRole, // being taken down: it fades before it goes
        WhenRole, // "14:32"
    };
    struct Row {
        capture::line::Item item;
        bool fresh = false;
        bool leaving = false;
    };

    using QAbstractListModel::QAbstractListModel;

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    const std::vector<Row>& rows() const { return m_rows; }
    // The store's order: rows gone are removed, new ones put in, the rest moved.
    void sync(const QList<capture::line::Item>& items, quint64 fresh = 0);
    void setLeaving(quint64 id);
    void settle(quint64 id); // it has swung: no longer fresh

private:
    std::vector<Row> m_rows;
};

// 晾衣绳's window (Clothesline.qml) and what it does: one transparent window
// along the top of the monitor the pointer is on, there only while the line
// is down, never taking the focus and letting the mouse through everywhere
// but on the cards. While it is up nothing of it is on the screen: the
// pointer is looked at a few times a second (less often while nobody is at
// the computer), and its resting at the middle of the top edge brings the
// line down (line::EdgeWatch). Down, the pointer's leaving takes it back up
// (line::AwayWatch). What a card does goes back to the app through Callbacks.
class LineHost : public QObject {
    Q_OBJECT
    Q_PROPERTY(QAbstractItemModel* model READ model CONSTANT FINAL)
    Q_PROPERTY(bool revealed READ revealed NOTIFY revealedChanged FINAL)
    // A card is being dragged out, or its menu is open: the line stays.
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged FINAL)

public:
    struct Callbacks {
        // Onto the clipboard and into the history, as a screenshot copied.
        std::function<void(const QImage&, const QByteArray& project)> copy;
        // Into the editing window, with its annotations when it has them.
        std::function<void(quint64 id, const QString& file, const QByteArray& project)> edit;
        // 贴到屏幕, its top left at `at` (physical).
        std::function<void(const QImage&, const QByteArray& project, QPoint at)> pin;
        std::function<void(const QImage&, double dpr, const QRect& where)> ocr;
        std::function<void(const QImage&)> saveAs;
        std::function<int(HWND, const std::vector<shell::MenuItem>&, POINT)> popupMenu;
        // A capture is under way, or a program is in full screen: the line keeps away.
        std::function<bool()> blocked;
        std::function<void()> settled; // files written or removed, the window hidden: memory can go back
    };

    LineHost(QQmlEngine& engine, QString folder, Callbacks callbacks, QObject* parent = nullptr);
    ~LineHost() override;

    // [Capture] Line, LineEdge, LinePeek, LineCount.
    void setOptions(bool on, bool edge, bool peek, int count);
    bool on() const { return m_on; }
    int count() const { return m_store.count(); }
    // A screenshot copied, saved or pinned: onto the line.
    void hang(const QImage& image, const QByteArray& project);
    // The tray menu's: down until the pointer has been on it and left, or up again.
    void toggle();
    // A capture starts: off the screen at once, not in the picture.
    bool hideNow(); // whether it was there

    QAbstractItemModel* model() { return &m_model; }
    bool revealed() const { return m_revealed; }
    bool busy() const { return m_dragging || m_menuOpen; }
    QQuickWindow* window() const { return m_window; } // for the preview's checks

    // ---- Clothesline.qml's ----
    Q_INVOKABLE double ropeY(double x, double width) const { return capture::line::ropeY(x, width); }
    Q_INVOKABLE QVariantList centres(int count, double width) const;
    Q_INVOKABLE QRectF cardRect(double centre, double width, int pictureWidth, int pictureHeight, double dpr) const
    {
        return capture::line::cardRect(centre, width, capture::line::cardSize({pictureWidth, pictureHeight}, dpr));
    }
    Q_INVOKABLE QSizeF thumbSize(int width, int height, double dpr) const;
    Q_INVOKABLE void copy(quint64 id);
    Q_INVOKABLE void edit(quint64 id);
    Q_INVOKABLE void menu(quint64 id);
    Q_INVOKABLE void takeDown(quint64 id);
    Q_INVOKABLE void swung(quint64 id) { m_model.settle(id); }
    Q_INVOKABLE QString fileUrl(quint64 id) const;
    Q_INVOKABLE void dragging(bool on);

signals:
    void revealedChanged();
    void busyChanged();
    void copied(quint64 id); // the card says 已复制

private:
    enum class Why { Edge, Peek, Asked };
    void tick();
    void pace();
    bool ensureWindow();
    void reveal(HMONITOR monitor, Why why);
    void tuck();
    void place(HMONITOR monitor);
    void setInput(bool on);
    std::vector<QRect> cardRects() const; // physical, on the screen
    void refresh(quint64 fresh = 0);
    // The picture and its project read off this thread, then `then` here.
    void withPicture(quint64 id, std::function<void(const QImage&, const QByteArray& project, const capture::line::Item&)> then);

    QQmlEngine& m_engine;
    Callbacks m_callbacks;
    capture::line::Store m_store;
    LineModel m_model;
    LineThumbs* m_thumbs = nullptr; // the engine's
    QPointer<QQuickWindow> m_window;
    QTimer m_timer;
    QTimer m_hide; // the window goes once it has slid up
    capture::line::EdgeWatch m_edgeWatch;
    capture::line::AwayWatch m_awayWatch;
    HMONITOR m_monitor = nullptr; // where the line is down
    QRect m_monitorRect; // physical
    double m_scale = 1.0;
    bool m_on = true;
    bool m_edge = true;
    bool m_peek = true;
    bool m_revealed = false;
    bool m_asked = false; // brought down on purpose: it waits for the pointer
    bool m_visited = false; // the pointer has been on it since
    qint64 m_askedUntil = 0;
    bool m_input = false; // the window takes the mouse (the pointer is on a card)
    bool m_dragging = false;
    bool m_menuOpen = false;
    bool m_loaded = false;
};

} // namespace ws::captureplugin
