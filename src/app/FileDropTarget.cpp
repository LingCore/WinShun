#include "FileDropTarget.h"

#include "platform/DropData.h"
#include "platform/Integrity.h"

#include <QCoreApplication>
#include <QUrl>

#include <ole2.h>
#include <shellapi.h>
#include <wrl/implements.h>

#include <string>

namespace ws {

namespace {

constexpr UINT kCopyGlobalData = 0x0049; // WM_COPYGLOBALDATA: how WM_DROPFILES carries its data across

QVariantList fileUrls(const QStringList& paths)
{
    QVariantList urls;
    for (const QString& path : paths)
        urls.append(QUrl::fromLocalFile(path));
    return urls;
}

// Ours in place of Qt's: asked by OLE, answered by its FileDropTarget.
class OleTarget
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IDropTarget> {
public:
    explicit OleTarget(FileDropTarget* owner) : m_owner(owner) { }

    STDMETHODIMP DragEnter(IDataObject* data, DWORD, POINTL, DWORD* effect) override
    {
        m_offered = m_owner ? m_owner->offered(data, *effect) : DROPEFFECT_NONE;
        *effect = m_offered;
        return S_OK;
    }
    STDMETHODIMP DragOver(DWORD, POINTL, DWORD* effect) override
    {
        *effect &= m_offered;
        return S_OK;
    }
    STDMETHODIMP DragLeave() override
    {
        m_offered = DROPEFFECT_NONE;
        return S_OK;
    }
    STDMETHODIMP Drop(IDataObject* data, DWORD, POINTL at, DWORD* effect) override
    {
        *effect = m_owner ? m_owner->take(data, at, *effect) : DROPEFFECT_NONE;
        m_offered = DROPEFFECT_NONE;
        return S_OK;
    }

private:
    QPointer<FileDropTarget> m_owner;
    DWORD m_offered = DROPEFFECT_NONE;
};

} // namespace

FileDropTarget::FileDropTarget(QObject* parent)
    : QObject(parent)
{
    QCoreApplication::instance()->installNativeEventFilter(this);
}

FileDropTarget::~FileDropTarget()
{
    if (m_target && m_window && m_window->handle())
        ::RevokeDragDrop(reinterpret_cast<HWND>(m_window->winId()));
    if (QCoreApplication* app = QCoreApplication::instance())
        app->removeNativeEventFilter(this);
}

void FileDropTarget::setWindow(QWindow* window)
{
    if (m_window == window)
        return;
    if (m_window)
        disconnect(m_window, nullptr, this, nullptr);
    m_window = window;
    if (m_window) {
        connect(m_window, &QWindow::visibleChanged, this, [this](bool visible) {
            if (visible)
                accept();
        });
        if (m_window->isVisible())
            accept();
    }
    emit windowChanged();
}

void FileDropTarget::setAcceptsLinks(bool on)
{
    if (m_acceptsLinks == on)
        return;
    m_acceptsLinks = on;
    emit acceptsLinksChanged();
}

bool FileDropTarget::linksSupported() const
{
    return !integrity::processElevated();
}

void FileDropTarget::accept()
{
    if (!m_window)
        return;
    const auto hwnd = reinterpret_cast<HWND>(m_window->winId());
    ::RevokeDragDrop(hwnd); // Qt's, or ours of the last time
    if (linksSupported()) {
        m_target = Microsoft::WRL::Make<OleTarget>(this);
        if (m_target && SUCCEEDED(::RegisterDragDrop(hwnd, m_target.Get())))
            return;
        m_target.Reset(); // the older way, files at least
    }
    // Qt's OLE drop target would be asked first, and an OLE drag from
    // Explorer never gets to it; without one, Explorer sends WM_DROPFILES.
    ::DragAcceptFiles(hwnd, TRUE);
    for (const UINT message : {static_cast<UINT>(WM_DROPFILES), static_cast<UINT>(WM_COPYDATA), kCopyGlobalData})
        ::ChangeWindowMessageFilterEx(hwnd, message, MSGFLT_ALLOW, nullptr);
}

DWORD FileDropTarget::offered(IDataObject* data, DWORD allowed) const
{
    if (!dropdata::files(data).isEmpty())
        return allowed & DROPEFFECT_COPY ? DROPEFFECT_COPY : allowed & DROPEFFECT_LINK;
    if (m_acceptsLinks && dropdata::link(data))
        return allowed & DROPEFFECT_LINK ? DROPEFFECT_LINK : allowed & DROPEFFECT_COPY;
    return DROPEFFECT_NONE; // never a move: the source keeps what it has
}

DWORD FileDropTarget::take(IDataObject* data, POINTL at, DWORD allowed)
{
    const DWORD effect = offered(data, allowed);
    if (!m_window || effect == DROPEFFECT_NONE)
        return DROPEFFECT_NONE;
    if (const QStringList paths = dropdata::files(data); !paths.isEmpty()) {
        POINT point {at.x, at.y};
        ::ScreenToClient(reinterpret_cast<HWND>(m_window->winId()), &point);
        const qreal ratio = m_window->devicePixelRatio();
        // After this call returns: the handler may open a dialog, and the
        // program dragged from waits for Drop to come back.
        QMetaObject::invokeMethod(this, [this, urls = fileUrls(paths), x = point.x / ratio, y = point.y / ratio] {
            emit dropped(urls, x, y);
        }, Qt::QueuedConnection);
    } else if (const auto link = dropdata::link(data)) {
        QMetaObject::invokeMethod(this, [this, link = *link] { emit linkDropped(link.url, link.title); },
            Qt::QueuedConnection);
    }
    return effect;
}

bool FileDropTarget::nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result)
{
    if (eventType != "windows_generic_MSG" || !m_window)
        return false;
    const auto* msg = static_cast<const MSG*>(message);
    if (msg->message != WM_DROPFILES || msg->hwnd != reinterpret_cast<HWND>(m_window->winId()))
        return false;
    const auto drop = reinterpret_cast<HDROP>(msg->wParam);
    QStringList paths;
    const UINT count = ::DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < count; ++i) {
        const UINT length = ::DragQueryFileW(drop, i, nullptr, 0);
        std::wstring path(length, L'\0');
        if (length == 0 || ::DragQueryFileW(drop, i, path.data(), length + 1) != length)
            continue;
        paths.append(QString::fromStdWString(path));
    }
    POINT at {};
    ::DragQueryPoint(drop, &at); // in the window's client area, device pixels
    ::DragFinish(drop);
    const qreal ratio = m_window->devicePixelRatio();
    if (!paths.isEmpty())
        emit dropped(fileUrls(paths), at.x / ratio, at.y / ratio);
    if (result) // none for a posted message, which WM_DROPFILES is
        *result = 0;
    return true;
}

} // namespace ws

#include "moc_FileDropTarget.cpp"
