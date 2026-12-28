#pragma once

#include "FrontKeeper.h"
#include "PreviewHelper.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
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
    // True for Windows' built-in plain-text previewer ({1531d583-...}), which
    // ignores dark mode and is always superseded by WinShun's built-in text view.
    static bool isPlainTextHandler(const QUuid& clsid) noexcept;
    static bool gaveUpOn(const QString& path); // ... which is why there is none
    static void tryAgain(const QString& path); // 重试: it is asked once more

    // `ticket` names the request in failed(). The rectangle is in physical
    // pixels on the screen; `window`: the preview window, which the popup
    // goes just above. `dark`: the colours the handler is asked to use, for
    // those that take them (IPreviewHandlerVisuals).
    void show(quint64 ticket, const QString& path, const QUuid& handler, int left, int top, int right, int bottom,
        HWND window, bool dark);
    void move(int left, int top, int right, int bottom);
    enum class Scroll : int { LineDown, LineUp, PageDown, PageUp, LineLeft, LineRight, Top, Bottom };
    // Scroll/page the hosted document handler without taking keyboard focus (#795).
    bool scroll(Scroll action);
    void hide(); // and the handler unloaded
    // The popup, a window in it, or one of the handler's program (Word
    // taking the focus as it starts).
    bool owns(HWND window) const;
    std::optional<QRect> visibleRect() const;
    HWND popup() const;

    // Why the last file that failed did: where its handler stopped, with the
    // error it gave there (an HRESULT), or that it did not answer in time.
    struct Failure {
        enum Step { Starting, Making, Giving, SettingWindow, Drawing, NoAnswer, AreaNotReady } step = Starting;
        long error = 0;
        enum Detail : unsigned {
            NoDetail = 0,
            TriedStream = 1u << 0,
            TriedFile = 1u << 1,
            TriedItem = 1u << 2,
            Retried = 1u << 3,
            TriedAlternate = 1u << 4,
        };
        unsigned detail = NoDetail;
        bool viaHelper = false;
    };
    // Registry metadata for a type's preview handler (never user paths or file names).
    struct HandlerInfo {
        QString extension; // ".docx"
        QString progId;
        QUuid clsid;
        QString name; // CLSID default value
        QString server; // LocalServer32 or DllSurrogate executable basename
        QString inproc; // InprocServer32 DLL basename
        QString localServer; // LocalServer32 executable basename
        QString appId;
        QString surrogate; // DllSurrogate basename, "dllhost.exe" when empty REG_SZ, "" when absent
        QString scope; // comma-joined hkcu/hklm/hkcu-wow64/hklm-wow64, or "missing"
        QString hkcuShellex; // CLSID directly under HKCU\Software\Classes\<ext>\shellex
        QString hklmShellex; // CLSID directly under HKLM\Software\Classes\<ext>\shellex
        std::optional<bool> serverFileExists; // local drive target exists; nullopt when bare/remote/absent
        bool isWps() const;
    };
    static HandlerInfo inspect(const QString& pathOrExtension, const QUuid& knownClsid = {}, bool checkFile = true);
    // Healthy registered alternate preview handlers for `pathOrExtension` besides `primary`
    // (HKCU/HKLM shellex, OpenWithProgids, and intact Microsoft Office previewers for Office types).
    static QList<QUuid> alternateHandlers(const QString& pathOrExtension, const QUuid& primary, bool checkFile = true);
    static QString stepName(Failure::Step step);
    static QStringList initAttempts(unsigned detail);
    static bool missingRegistration(const Failure& failure);
    static QString failureMessage(const Failure& failure, const HandlerInfo& info, bool skippedEarlier = false);
    static QString noHandlerMessage(const HandlerInfo& info);
    static QJsonObject handlerJson(const HandlerInfo& info);
    static QJsonObject failureJson(const Failure& failure, const HandlerInfo& info, bool elevated);
    // Registered Windows preview handlers under HKLM/HKCU ...\CurrentVersion\PreviewHandlers
    // (CLSID + display name + registry view; no file paths or user data), for diagnostics (#764).
    static QJsonArray registeredPreviewers();

    Failure failure() const { return m_failure; }
    QUuid lastHandler() const { return m_handler; }

    // The end of it: the handler unloaded and the programs kept for the next
    // file let go, waited for (the helper's process only; Win顺 does not wait).
    void finish(std::chrono::milliseconds atMost);

signals:
    void shown(quint64 ticket); // the popup is up, the file in it
    void failed(quint64 ticket);
    void fallbackUsed(const QString& path, const QUuid& primary, const QUuid& alternate);

private:
    struct Worker;
    std::shared_ptr<Worker> worker();
    bool useHelper();
    void dropHelper();
    void showHere(const PreviewHelper::Request& request);
    void answered(quint64 ticket, const QUuid& usedHandler = {});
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
