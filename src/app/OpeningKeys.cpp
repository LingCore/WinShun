#include "OpeningKeys.h"

#include <QCoreApplication>

#include <windows.h>

namespace ws {

namespace openingkeys {

bool typing(unsigned message, unsigned vk, bool repeat, int trigger, Qt::KeyboardModifiers held) noexcept
{
    if ((message != WM_KEYDOWN && message != WM_SYSKEYDOWN) || repeat)
        return false;
    const bool isTrigger = (trigger == Qt::Key_Control && (vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL))
        || (trigger == Qt::Key_Alt && (vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU))
        || (trigger == Qt::Key_Shift && (vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT));
    return !isTrigger || held != Qt::NoModifier;
}

} // namespace openingkeys

namespace {

bool isDown(int vk)
{
    return (::GetKeyState(vk) & 0x8000) != 0;
}

// The modifiers down besides the key `vk` itself.
Qt::KeyboardModifiers heldBesides(unsigned vk)
{
    Qt::KeyboardModifiers held;
    if (isDown(VK_CONTROL) && vk != VK_CONTROL && vk != VK_LCONTROL && vk != VK_RCONTROL)
        held |= Qt::ControlModifier;
    if (isDown(VK_MENU) && vk != VK_MENU && vk != VK_LMENU && vk != VK_RMENU)
        held |= Qt::AltModifier;
    if (isDown(VK_SHIFT) && vk != VK_SHIFT && vk != VK_LSHIFT && vk != VK_RSHIFT)
        held |= Qt::ShiftModifier;
    if (isDown(VK_LWIN) || isDown(VK_RWIN))
        held |= Qt::MetaModifier;
    return held;
}

} // namespace

OpeningKeys::OpeningKeys(QObject* parent)
    : QObject(parent)
{
}

OpeningKeys::~OpeningKeys()
{
    setActive(false);
}

void OpeningKeys::setWindow(QWindow* window)
{
    if (m_window == window)
        return;
    m_window = window;
    emit windowChanged();
}

void OpeningKeys::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    // Installed only for the wait: every message of the GUI thread passes a filter.
    if (QCoreApplication* app = QCoreApplication::instance()) {
        if (active)
            app->installNativeEventFilter(this);
        else
            app->removeNativeEventFilter(this);
    }
    emit activeChanged();
}

void OpeningKeys::setTrigger(int trigger)
{
    if (m_trigger == trigger)
        return;
    m_trigger = trigger;
    emit triggerChanged();
}

bool OpeningKeys::nativeEventFilter(const QByteArray&, void* message, qintptr*)
{
    const MSG* msg = static_cast<const MSG*>(message);
    if (!m_active || !msg || !m_window || !m_window->handle())
        return false;
    if (msg->message != WM_KEYDOWN && msg->message != WM_SYSKEYDOWN)
        return false;
    if (::GetAncestor(msg->hwnd, GA_ROOT) != reinterpret_cast<HWND>(m_window->winId()))
        return false;
    unsigned vk = static_cast<unsigned>(msg->wParam);
    if (vk == VK_PROCESSKEY) // an input method's: the key it was, by where it is on the keyboard
        vk = ::MapVirtualKeyW((static_cast<UINT>(msg->lParam) >> 16) & 0xFF, MAPVK_VSC_TO_VK_EX);
    const bool repeat = (msg->lParam & (LPARAM(1) << 30)) != 0;
    if (openingkeys::typing(msg->message, vk, repeat, m_trigger, heldBesides(vk)))
        emit typed();
    return false; // only watched
}

} // namespace ws

#include "moc_OpeningKeys.cpp"
