#include "RawKeys.h"

#include <QDebug>

namespace ws::captureplugin {

namespace {

constexpr USHORT kGenericDesktop = 0x01;
constexpr USHORT kKeyboard = 0x06;
constexpr wchar_t kClassName[] = L"WinShunCaptureKeys";

static_assert(kListenedModifiers == (MOD_ALT | MOD_CONTROL | MOD_SHIFT | MOD_WIN)); // GameGuard.h's ListenedKey

bool isDown(int vk) noexcept
{
    return (::GetAsyncKeyState(vk) & 0x8000) != 0;
}

} // namespace

RawKeys::RawKeys(Pressed pressed)
    : m_pressed(std::move(pressed))
{
    WNDCLASSW wc {};
    wc.lpfnWndProc = windowProc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.lpszClassName = kClassName;
    ::RegisterClassW(&wc); // once a process; again it fails, and the class is there
    m_window = ::CreateWindowExW(0, kClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    if (!m_window) {
        qWarning() << "Screen capture: no window for the keys, error" << ::GetLastError();
        return;
    }
    ::SetWindowLongPtrW(m_window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    // Sink: the keys of the program in front too, which is the point.
    const RAWINPUTDEVICE keyboard {kGenericDesktop, kKeyboard, RIDEV_INPUTSINK, m_window};
    m_active = ::RegisterRawInputDevices(&keyboard, 1, sizeof keyboard);
    if (!m_active)
        qWarning() << "Screen capture: no raw keyboard input for the keys, error" << ::GetLastError();
}

RawKeys::~RawKeys()
{
    if (m_active) {
        const RAWINPUTDEVICE remove {kGenericDesktop, kKeyboard, RIDEV_REMOVE, nullptr};
        ::RegisterRawInputDevices(&remove, 1, sizeof remove);
    }
    if (m_window)
        ::DestroyWindow(m_window);
}

void RawKeys::setKeys(std::vector<ListenedKey> keys)
{
    m_keys = std::move(keys);
    // Down as the listening begins (a key held through the change of the
    // front window): its repeats are not a press.
    const DWORD now = ::GetTickCount();
    for (const ListenedKey& key : m_keys) {
        if (isDown(static_cast<int>(key.vk)))
            m_presses.down(key.vk, now);
    }
}

void RawKeys::input(const RAWKEYBOARD& key, DWORD time)
{
    const unsigned vk = key.VKey;
    if (vk == 0 || vk >= 0xFF || !isListenedKey(m_keys, vk)) // 0xFF: the fake key some keys come with (Print Screen's shift)
        return;
    if (key.Flags & RI_KEY_BREAK) {
        m_presses.up(vk);
        return;
    }
    if (!m_presses.down(vk, time))
        return; // the repeat of a key held
    unsigned held = 0;
    if (isDown(VK_MENU))
        held |= MOD_ALT;
    if (isDown(VK_CONTROL))
        held |= MOD_CONTROL;
    if (isDown(VK_SHIFT))
        held |= MOD_SHIFT;
    if (isDown(VK_LWIN) || isDown(VK_RWIN))
        held |= MOD_WIN;
    if (const auto id = listenedKeyPressed(m_keys, vk, held); id && m_pressed)
        m_pressed(*id, time);
}

LRESULT CALLBACK RawKeys::windowProc(HWND hwnd, UINT message, WPARAM w, LPARAM l)
{
    auto* self = reinterpret_cast<RawKeys*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self && message == WM_INPUT) {
        RAWINPUT raw {};
        UINT size = sizeof raw;
        if (::GetRawInputData(reinterpret_cast<HRAWINPUT>(l), RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER)) != static_cast<UINT>(-1)
            && raw.header.dwType == RIM_TYPEKEYBOARD)
            self->input(raw.data.keyboard, static_cast<DWORD>(::GetMessageTime()));
    }
    return ::DefWindowProcW(hwnd, message, w, l);
}

} // namespace ws::captureplugin
