#pragma once

#include "Clothesline.h"
#include "platform/Shell.h"

#include "LineHanger.h"
#include "LineWindow.h"

#include <QByteArray>
#include <QImage>
#include <QObject>
#include <QRect>
#include <QString>
#include <QElapsedTimer>
#include <QTimer>

#include <windows.h>

#include <functional>
#include <optional>
#include <vector>

namespace ws::captureplugin {

// 晾衣绳 for the plugin: what hangs (line::Store), its window (LineWindow, a
// native layered one along the top of the monitor the pointer is on, there
// only while the line is down) and when it comes and goes. While it is up
// nothing of it is on the screen: the pointer is looked at a few times a
// second (less often while nobody is at the computer), and its resting at
// the middle of the top edge brings the line down (line::EdgeWatch). To
// either side it brings the hanger (LineHanger), and the pointer's moving
// down to that the line, its row there. With a key to hold the whole edge
// brings it down at once, but only while the key is down. Down,
// the mouse goes through the window everywhere but on a card, and the
// pointer's leaving takes it back up (line::AwayWatch). What a card does
// goes back to the app through Callbacks.
class LineHost : public QObject {
    Q_OBJECT

public:
    struct Callbacks {
        // Onto the clipboard and into the history, as a screenshot copied.
        std::function<void(const QImage&, const QByteArray& project)> copy;
        // Stages an existing image file to an independent folder and copies it as a file; true on success.
        std::function<bool(const QString& file)> copyFile;
        // Into the editing window, with its picture and annotations (read off the GUI thread).
        std::function<void(quint64 id, const QImage& image, const QByteArray& project)> edit;
        // 贴到屏幕, its top left at `at` (physical).
        std::function<void(const QImage&, const QByteArray& project, QPoint at)> pin;
        std::function<void(const QImage&, double dpr, const QRect& where)> ocr;
        std::function<void(const QImage&)> saveAs;
        std::function<void(const QImage&)> savePdf;
        // 加入拼图 (#802): into the 拼图 window; `where` the card was (physical).
        std::function<void(const QImage&, const QRect& where)> collage;
        std::function<int(HWND, const std::vector<shell::MenuItem>&, POINT)> popupMenu;
        // A capture is under way, or a program is in full screen: the line keeps away.
        std::function<bool()> blocked;
        std::function<void()> settled; // files written or removed, the window hidden: memory can go back
        std::function<LineWindow::Look()> look; // the 界面风格's colours and font, each time it comes down
    };

    LineHost(QString folder, Callbacks callbacks, QObject* parent = nullptr);
    ~LineHost() override;

    // [Capture] Line, LineEdge, LinePeek, LineCount.
    void setOptions(bool on, bool edge, bool peek, int count);
    // The edge brings it down only while this key is held ([Capture] LineKey).
    void setKey(capture::line::Key key);
    // What a double click on a picture does ([Capture] LineDoubleClick): into the
    // editing window (the default), onto the screen as a pin, or its words read.
    enum class DoubleClick { Edit, Pin, Ocr };
    void setDoubleClick(DoubleClick action) { m_doubleClick = action; }
    // The pointer resting on a picture shows it at its own size ([Capture] LineZoom, GitHub #596).
    void setZoom(bool on) { m_window.setZoom(on); }
    // 玻璃丝 or 麻绳木夹 ([Capture] LineStyle).
    void setStyle(capture::line::Style style) { m_window.setStyle(style); }
    const LineWindow& window() const { return m_window; } // for the preview's checks
    bool on() const { return m_on; }
    int count() const { return m_store.count(); }
    bool contains(quint64 id) const { return m_store.find(id) != nullptr; }
    // A screenshot copied, saved or pinned: onto the line. `show`: asked for
    // by the user (Explorer's 挂到晾衣绳), so the line comes down to show it
    // even with [Capture] LinePeek off.
    void hang(const QImage& image, const QByteArray& project, bool show = false);
    // Replaces an existing card on the line in place (keeping its position and
    // kept state), falling back to hang() if the card was removed meanwhile.
    void replace(quint64 id, const QImage& image, const QByteArray& project, bool show = true);
    // Briefly shows the line and nudges `id` when nothing changed on edit.
    void peekCard(quint64 id);
    // The tray menu's: down until the pointer has been on it and left, or up again.
    void toggle();
    // A capture starts: off the screen at once, not in the picture.
    bool hideNow(); // whether it was there

    bool revealed() const { return m_revealed; }
    bool busy() const { return m_dragging || m_menuOpen; }
    HWND handle() const { return m_window.handle(); } // for the preview's checks
    bool hangerShown() const { return m_hangerWatch.showing(); }
    // The mouse as the preview plays it, in place of the real one: where, and whether a button is down.
    struct Mouse {
        QPoint at;
        bool button = false;
    };
    void playMouse(std::function<Mouse()> mouse) { m_mouse = std::move(mouse); }
    void onFrame(std::function<void()> frame) { m_frame = std::move(frame); }
    // How many times the pointer was looked at, and how long that took in all (the preview measures it).
    struct Watched {
        qint64 looks = 0;
        qint64 ns = 0;
    };
    Watched watched() const { return m_watched; }

    void copy(quint64 id);
    void edit(quint64 id);
    void activate(quint64 id); // a double click
    void menu(quint64 id);
    void takeDown(quint64 id);

private:
    enum class Why { Edge, Peek, Asked };
    void tick();
    void look(); // at the pointer: what tick() does
    void lookAtEdge(const Mouse& mouse, qint64 now); // while it is up
    void pace();
    // `near`: called from there, off the middle; the row hangs there.
    void reveal(HMONITOR monitor, Why why, std::optional<QPoint> near = std::nullopt);
    void tuck();
    void place(HMONITOR monitor);
    void refresh(quint64 fresh = 0);
    void pinToScreen(quint64 id);
    void readText(quint64 id, QRect card);
    QRect cardAt(QPoint at) const; // the card under a point of the screen, or the point itself
    // The picture and its project read off this thread, then `then` here.
    void withPicture(quint64 id, std::function<void(const QImage&, const QByteArray& project, const capture::line::Item&)> then);

    Callbacks m_callbacks;
    capture::line::Store m_store;
    LineWindow m_window;
    LineHanger m_hanger;
    std::function<Mouse()> m_mouse;
    std::function<void()> m_frame;
    Watched m_watched;
    QTimer m_timer;
    capture::line::EdgeWatch m_edgeWatch;
    capture::line::HangerWatch m_hangerWatch;
    bool m_hangerSpent = false; // it showed and was not wanted: not again before the pointer has left the edge
    capture::line::AwayWatch m_awayWatch;
    capture::line::TakenWatch m_takenWatch;
    HMONITOR m_monitor = nullptr; // where the line is down
    QRect m_monitorRect; // physical
    double m_scale = 1.0;
    bool m_on = true;
    bool m_edge = true;
    bool m_peek = true;
    capture::line::Key m_key = capture::line::Key::None;
    bool m_revealed = false;
    bool m_asked = false; // brought down on purpose: it waits for the pointer
    bool m_visited = false; // the pointer has been on it since
    std::optional<QPoint> m_calledFrom; // the edge brought it down with the pointer here; taken at the next look
    qint64 m_askedUntil = 0;
    bool m_dragging = false;
    bool m_menuOpen = false;
    bool m_loaded = false;
    QString m_toldState; // in the log (setOptions)
    DoubleClick m_doubleClick = DoubleClick::Edit;
};

} // namespace ws::captureplugin
