#pragma once

#include <QAbstractNativeEventFilter>
#include <QObject>
#include <QPointer>
#include <QVariantList>
#include <QWindow>
#include <QtQml/qqmlregistration.h>

#include <windows.h>
#include <objidl.h>
#include <wrl/client.h>

namespace ws {

// Files and folders dropped on a window from File Explorer, and web links
// from a browser where they are wanted (acceptsLinks).
//
// With the user's normal rights: an OLE drop target of our own, registered
// in place of Qt's, which takes both. Run as administrator, Windows (UIPI)
// lets no OLE drag from a lower process reach Win顺, so only files can come,
// the older way, let through: the window takes WM_DROPFILES (DragAcceptFiles,
// with no OLE drop target registered, which would be asked instead) and lets
// that message and the two that carry its data in from below
// (ChangeWindowMessageFilterEx). No feedback while dragging then: only the
// drop is told. A browser's link cannot be dragged in at all
// (linksSupported: the page says so).
class FileDropTarget : public QObject, public QAbstractNativeEventFilter {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QWindow* window READ window WRITE setWindow NOTIFY windowChanged FINAL)
    Q_PROPERTY(bool acceptsLinks READ acceptsLinks WRITE setAcceptsLinks NOTIFY acceptsLinksChanged FINAL)
    Q_PROPERTY(bool linksSupported READ linksSupported CONSTANT FINAL)

public:
    explicit FileDropTarget(QObject* parent = nullptr);
    ~FileDropTarget() override;

    QWindow* window() const { return m_window; }
    void setWindow(QWindow* window);
    bool acceptsLinks() const { return m_acceptsLinks; }
    void setAcceptsLinks(bool on);
    bool linksSupported() const;

    bool nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) override;

    // An OLE drag's data let go at `at` (screen pixels): what was taken of it.
    DWORD take(IDataObject* data, POINTL at, DWORD allowed);
    // What would be: DROPEFFECT_NONE, COPY (files) or LINK.
    DWORD offered(IDataObject* data, DWORD allowed) const;

signals:
    void windowChanged();
    void acceptsLinksChanged();
    // "file:///…" for each, and where in the window (logical pixels).
    void dropped(const QVariantList& urls, qreal x, qreal y);
    void linkDropped(const QString& url, const QString& title);

private:
    void accept(); // once the window has its HWND, and again each time it is shown

    QPointer<QWindow> m_window;
    Microsoft::WRL::ComPtr<IDropTarget> m_target;
    bool m_acceptsLinks = false;
};

} // namespace ws
