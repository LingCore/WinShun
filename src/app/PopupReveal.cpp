#include "PopupReveal.h"

#include "DiagnosticLog.h"
#include "platform/WindowEffects.h"
#include "platform/WindowGraphics.h"

#include <QJsonObject>
#include <QRegularExpression>

namespace ws {

using namespace std::chrono_literals;

namespace {
// A frame that does not come is waited for this long, then the window is
// seen as it is. Long enough for a first frame on a slow graphics card: a
// frame never comes only when nothing draws at all.
constexpr std::chrono::milliseconds kWait = 2s;
// Slower than this to be seen (or drawn ahead) goes into the diagnostics: a
// frame of a window already drawn takes a few ms, a first one some 50.
constexpr qint64 kSlowMs = 150;

QString nameOf(const QQuickWindow* window)
{
    if (!window->objectName().isEmpty())
        return window->objectName();
    // Its QML type ("ContextMenu_QMLTYPE_54" is ContextMenu).
    static const QRegularExpression suffix(QStringLiteral(R"((_QML(TYPE)?_\d+)+$)"));
    return QString::fromLatin1(window->metaObject()->className()).remove(suffix);
}
} // namespace

PopupReveal::PopupReveal(QObject* parent)
    : QObject(parent)
    , m_wait(kWait)
{
    m_idleTrim.setSingleShot(true);
    m_idleTrim.setInterval(3s);
    connect(&m_idleTrim, &QTimer::timeout, this, [this] {
        if (m_window && !m_window->isVisible())
            win::trimD3d11Device(m_window);
    });
    m_idleRelease.setSingleShot(true);
    m_idleRelease.setInterval(60s);
    connect(&m_idleRelease, &QTimer::timeout, this, [this] {
        if (m_window && !m_window->isVisible())
            win::releaseWindowGraphics(m_window);
    });
}

PopupReveal::~PopupReveal()
{
    uncloak();
}

void PopupReveal::setWindow(QQuickWindow* window)
{
    if (window == m_window)
        return;
    uncloak();
    if (m_window)
        disconnect(m_window, nullptr, this, nullptr);
    m_idleTrim.stop();
    m_idleRelease.stop();
    m_window = window;
    if (window) {
        m_reveal.setWindow(window, m_wait, [this] { revealed(); });
        // Hidden before its frame (dismissed at once, the launcher gone):
        // never left cloaked, nor taken for drawn ahead. Also schedule idle
        // D3D11 trim + graphics release so unused menus do not hold a GPU device.
        connect(window, &QWindow::visibleChanged, this, [this](bool visible) {
            if (visible) {
                m_idleTrim.stop();
                m_idleRelease.stop();
                return;
            }
            setPrewarming(false);
            uncloak();
            m_idleTrim.start();
            m_idleRelease.start();
        });
    }
    emit windowChanged();
}

void PopupReveal::setWait(std::chrono::milliseconds wait)
{
    m_wait = wait;
}

void PopupReveal::show()
{
    if (!m_window)
        return;
    // Up already, it is drawn anew where it is, as before; being drawn ahead,
    // it is shown for real now: seen with a frame of what it shows now.
    const bool up = m_window->isVisible() && !m_prewarming;
    setPrewarming(false);
    if (!up)
        begin();
    m_window->show();
}

void PopupReveal::prewarm()
{
    if (!m_window || m_window->isVisible())
        return;
    setPrewarming(true);
    begin();
    const QVariant activating = m_window->property("_q_showWithoutActivating");
    m_window->setProperty("_q_showWithoutActivating", true);
    m_window->show();
    m_window->setProperty("_q_showWithoutActivating", activating);
}

void PopupReveal::begin()
{
    if (!m_window->handle())
        m_window->create(); // cloaked before it is ever seen
    if (!m_cloaked) {
        win::setCloaked(m_window, true);
        m_cloaked = true;
    }
    m_firstFrame = !m_window->isSceneGraphInitialized();
    m_shown.start();
    // Armed before it is shown: the first frame is synchronized as it is
    // shown, and is the one waited for.
    m_reveal.begin(m_wait);
    m_reveal.arm();
}

void PopupReveal::revealed()
{
    // How long it was waited for, when that was long: a user's right-click
    // menu stayed blank for seconds on a PC whose windows draw their first
    // frame slowly, and the diagnostics said nothing of it.
    if (const qint64 ms = m_shown.elapsed(); m_window && (ms >= kSlowMs || m_reveal.timedOut())) {
        diagnostics::record(QStringLiteral("popup-slow"), {{QStringLiteral("window"), nameOf(m_window)},
            {QStringLiteral("ms"), ms}, {QStringLiteral("first_frame"), m_firstFrame},
            {QStringLiteral("prewarm"), m_prewarming}, {QStringLiteral("timed_out"), m_reveal.timedOut()}});
    }
    if (m_prewarming && m_window) {
        m_window->hide(); // uncloaked as it goes (visibleChanged)
        return;
    }
    uncloak();
}

void PopupReveal::uncloak()
{
    m_reveal.cancel();
    if (!m_cloaked)
        return;
    m_cloaked = false;
    if (m_window)
        win::setCloaked(m_window, false);
}

void PopupReveal::setPrewarming(bool on)
{
    if (m_prewarming == on)
        return;
    m_prewarming = on;
    emit prewarmingChanged();
}

} // namespace ws

#include "moc_PopupReveal.cpp"
