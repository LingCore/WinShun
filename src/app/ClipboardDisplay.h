#pragma once

#include "ClipboardDisplayProtocol.h"
#include "platform/KeyRouter.h"

#include <QJsonArray>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMutex>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QThreadPool>

#include <atomic>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

class QQuickWindow;

namespace ws {
class Clipboard;
class FileIconProvider;
class Placement;

// A display-only peer. The store, native clipboard, plugins and paste actions
// remain in the ordinary GUI process. Only a service-launched peer may connect.
class ClipboardDisplay : public QObject {
    Q_OBJECT
public:
    ClipboardDisplay(Clipboard* clipboard, QQuickWindow* window, Placement* placement, bool probe = false, QObject* parent = nullptr);
    ~ClipboardDisplay() override;

    bool ready() const { return m_ready; }
    bool active() const { return m_active; }
    bool uiAccess() const { return m_ready && !m_probe; }
    HWND handle() const { return m_handle; }
    void start();
    bool show();
    void hide();
    void activate();
    void passive();
    void key(const KeyRouter::Key& key);
    void event(const QString& name, const QJsonArray& arguments = {});
    QString probeOutput() { return m_probe ? QString::fromUtf8(m_probeChild.readAll()) : QString(); }

signals:
    void available();
    void lost();
    void geometryEdited(const QRect& geometry);
    void focusLost();

private slots:
    void schedule();
    void synchronize();
    void listChanged();

private:
    void accept();
    void receive();
    void dispatch(const QJsonObject& message);
    void send(const QJsonObject& message);
    void disconnectPeer();
    void lease(const std::wstring& pipe);

    Clipboard* m_clipboard;
    QQuickWindow* m_window;
    const HWND m_sourceWindow;
    Placement* m_placement;
    QLocalServer m_server;
    QPointer<QLocalSocket> m_socket;
    clipdisplay::Decoder m_decoder;
    QTimer m_update;
    // What the display was last sent of the list: the rows it holds (the
    // list's top and those around m_wantedRow), by their place.
    struct Rows {
        int count = -1;
        int selected = 0;
        int keptLeft = 0;
        int revision = 0;
        std::vector<std::pair<int, QJsonObject>> rows;
        friend bool operator==(const Rows&, const Rows&) = default;
    };
    Rows m_rows;
    int m_wantedRow = 0; // the row the display's view last asked for
    int m_revision = 0; // up as entries come, go or move
    bool m_rowsAsked = false;
    bool m_ready = false;
    bool m_active = false;
    HWND m_handle = nullptr;
    QString m_pipe;
    std::atomic<DWORD> m_peerPid {0};
    HANDLE m_stop = nullptr;
    std::thread m_lease;
    const bool m_probe;
    QProcess m_probeChild;
    // The display's icons: made and encoded on threads of their own, with one
    // cache for all its requests. A job reaches this object only through the
    // link, which the destructor clears first: one stuck in the shell (a hung
    // thumbnail cache) is not waited for, and answers no one when it ends.
    struct IconLink {
        QMutex mutex;
        ClipboardDisplay* display = nullptr;
    };
    const std::shared_ptr<IconLink> m_iconLink = std::make_shared<IconLink>();
    const std::shared_ptr<FileIconProvider> m_iconProvider;
    std::unique_ptr<QThreadPool> m_icons = std::make_unique<QThreadPool>();
    int m_imageRequests = 0;
};

// Runs before the normal App / instance mutex / plugin runtime. Production
// requires a UIAccess token and an authenticated parent pipe. A medium-token
// probe can exercise the UI transport, but is never reported as UIAccess.
bool clipboardDisplayRequested(const QStringList& arguments);
int runClipboardDisplay(const QStringList& arguments);

} // namespace ws
