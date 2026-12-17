#pragma once

#include "FrontKeeper.h"
#include "PreviewHelper.h"

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QRect>
#include <QUuid>

#include <chrono>
#include <memory>
#include <optional>

namespace ws {

// Shows a file through its shell preview handler (IPreviewHandler: what
// Explorer's preview pane uses for Word, Excel, PowerPoint, PDF, mail,
// fonts…), for the preview window (FilePreview).
//
// The handler runs out of process (the system's surrogate, prevhost.exe,
// as for Explorer) and draws into a window of ours: a borderless popup that
// never takes the focus, laid over the preview window's content area, on a
// thread of its own (an STA with its own message loop). Not a child of the
// preview window: a child of another thread joins that thread's input
// queue, and a handler that hangs would then freeze the launcher's keys
// too. A handler that does not answer in time (kTimeout) counts as failed:
// failed() and the thread is left behind (a new one serves the next file),
// never waited for, and that handler is not tried again while Win顺 runs.
// The class factories stay (locked) while previews come, so Word or Excel
// starts once, not for every file; a minute without a preview lets them go.
// One whose program has gone meanwhile is started again, the file still shown.
//
// With a `startHelper` that starts one, all of this is in a process with the
// user's own rights (PreviewHelper: Win顺 run as administrator), and this
// passes on what is asked and how it went.
class PreviewHost : public QObject {
    Q_OBJECT

public:
    explicit PreviewHost(PreviewHelper::Start startHelper = {});
    ~PreviewHost() override;

    // The preview handler registered for the file's type, if any (the
    // registry; any thread); none once it was given up on for not answering.
    static std::optional<QUuid> handlerFor(const QString& path);
    static bool gaveUpOn(const QString& path); // ... which is why there is none
    static void tryAgain(const QString& path); // 重试: it is asked once more

    // `ticket` names the request in failed(). The rectangle is in physical
    // pixels on the screen; `window`: the preview window, which the popup
    // goes just above. `dark`: the colours the handler is asked to use, for
    // those that take them (IPreviewHandlerVisuals).
    void show(quint64 ticket, const QString& path, const QUuid& handler, int left, int top, int right, int bottom,
        HWND window, bool dark);
    void move(int left, int top, int right, int bottom);
    void hide(); // and the handler unloaded
    // The popup, a window in it, or one of the handler's program (Word
    // taking the focus as it starts).
    bool owns(HWND window) const;
    std::optional<QRect> visibleRect() const;
    HWND popup() const;

    // Why the last file that failed did: where its handler stopped, with the
    // error it gave there (an HRESULT), or that it did not answer in time.
    struct Failure {
        enum Step { Starting, Making, Giving, Drawing, NoAnswer } step = Starting;
        long error = 0;
    };
    Failure failure() const { return m_failure; }

    // The end of it: the handler unloaded and the programs kept for the next
    // file let go, waited for (the helper's process only; Win顺 does not wait).
    void finish(std::chrono::milliseconds atMost);

signals:
    void shown(quint64 ticket); // the popup is up, the file in it
    void failed(quint64 ticket);

private:
    struct Worker;
    std::shared_ptr<Worker> worker();
    bool useHelper();
    void dropHelper();
    void showHere(const PreviewHelper::Request& request);
    void answered(quint64 ticket);
    void fail(quint64 ticket, Failure why);
    void timedOut();
    void lieOver(HWND window, HWND popup); // `window` watched (keepPopupOver); nullptr: none

    std::shared_ptr<Worker> m_worker;
    PreviewHelper::Start m_startHelper;
    std::unique_ptr<PreviewHelper> m_helper;
    HWND m_helperPopup = nullptr; // the helper's popup, once it told of it
    QTimer m_helperIdle; // no preview for a while: the helper goes
    PreviewHelper::Request m_request; // the last one
    Failure m_failure;
    HWND m_over = nullptr; // the window watched
    FrontKeeper m_front; // as a file is let go
    QTimer m_watchdog;
    quint64 m_waiting = 0; // the ticket the watchdog waits on
    QElapsedTimer m_since; // since show(): the handler's program counts as ours for a few seconds
    QString m_server; // the program that serves it ("excel.exe"), see owns()
    QUuid m_handler; // its handler: one that hangs is not tried again (handlerFor)
};

} // namespace ws
