#pragma once

#include "Win32Util.h"

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUuid>

#include <functional>
#include <memory>

class QWinEventNotifier;

namespace ws {

// PreviewHost in a process of its own, with the user's normal rights, for a
// Win顺 run as administrator (管理员直读) on a desktop that is not. Windows does
// not let a program run so use a class registered for the user alone, as WPS
// registers its previewers (0x80040154, "not registered": every document was
// its bare text), and the previewer started with the user's rights instead
// cannot draw into an administrator's window. So both are over there, as they
// are in Explorer: the handlers and the popup they draw in. This is Win顺's
// end of it: what PreviewHost is asked goes there, how it went comes back.
//
// The process is WinShun.exe --preview-helper, with no settings, window or QML of
// its own. It ends when told to, or as Win顺 does.
class PreviewHelper : public QObject {
    Q_OBJECT

public:
    struct Request {
        quint64 ticket = 0;
        QString path;
        QUuid handler;
        RECT rect {};
        HWND window = nullptr; // the preview window, which the popup goes just above
        bool dark = false;
    };
    // Starts the program with these arguments and the user's rights; an
    // invalid handle when none is needed, or it could not be.
    using Start = std::function<win32::UniqueHandle(const QString& arguments)>;

    // Its process, started; null when `start` started none.
    static std::unique_ptr<PreviewHelper> make(const Start& start);
    ~PreviewHelper() override; // told to end, not waited for: it lets go of Word first

    void show(const Request& request); // once it answers, when that is still to come
    void move(const RECT& rect);
    void scroll(int action);
    void hide();
    void kill(); // it hangs
    bool answered() const { return m_window != nullptr; }

signals:
    void shown(quint64 ticket, HWND popup, const QUuid& usedHandler);
    void failed(quint64 ticket, int step, unsigned detail, long error); // PreviewHost::Failure
    void gone(); // it ended by itself: good for nothing from here on

private:
    PreviewHelper(HWND inbox, win32::UniqueHandle process);
    static LRESULT CALLBACK inboxProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    void hear(UINT message, WPARAM wParam, LPARAM lParam);
    void send();
    bool ours(HWND window) const; // of that process: anyone may send a message

    HWND m_inbox; // its answers come here
    win32::UniqueHandle m_process;
    std::unique_ptr<QWinEventNotifier> m_ended;
    HWND m_window = nullptr; // where it listens, once it does
    QByteArray m_request; // not sent yet
    QUuid m_lastFallback; // handler that opened the next kShown when it differed from the requested one
};

// The process (it needs a QCoreApplication): `arguments` as PreviewHelper gave
// them, "--preview-helper <process id> <window>". Its exit code.
int runPreviewHelper(const QStringList& arguments);

} // namespace ws