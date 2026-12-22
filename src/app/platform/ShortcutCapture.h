#pragma once

#include <qnamespace.h>

#include <windows.h>

#include <atomic>
#include <bitset>
#include <functional>
#include <memory>
#include <thread>

class QWindow;

namespace ws {

// While the settings window records a shortcut, its key presses are taken
// straight from the keyboard, the way PowerToys' shortcut boxes do it: a
// low-level keyboard hook sees them before Windows, Qt or any other program
// acts on them, and keeps them from all three. Otherwise Qt keeps Alt+Space
// to itself (it opens the system menu), Alt+F4 closes the window, Win+E
// opens Explorer, and a combination another program registered (PowerToys
// Run and Copilot like Alt+Space) starts that program instead of being
// recorded. Recorded, it fails to register and the settings say it is taken.
//
// Every key press in the system waits on such a hook, which is why the
// double Ctrl uses Raw Input instead (see KeyListener). This one lives only
// while a shortcut is being recorded, and passes keys straight on unless the
// recording window is in the foreground.
//
// While a process takes the keyboard's Raw Input, Windows never calls its
// low-level keyboard hook first in line, which it is: KeyListener's is set
// aside for as long as the capture lives (the double Ctrl rests meanwhile).
// The screenshot plugin, a process of its own, lets go of its own instead.
class ShortcutCapture {
public:
    struct Key {
        int key; // Qt::Key
        Qt::KeyboardModifiers modifiers; // held before the key: QKeyEvent turns a modifier's own bit round
        bool press;
        bool autoRepeat;
        quint32 scanCode; // as QKeyEvent has it: 0x100 on an extended key (the right Ctrl, Alt)
    };

    // Called on the capture thread before the hook comes; what it gives is let go of after the hook went.
    using Aside = std::function<std::shared_ptr<void>()>;

    // `onKey` runs on the capture thread; post to the GUI thread from it.
    ShortcutCapture(HWND window, std::function<void(const Key&)> onKey, const Aside& aside);
    ~ShortcutCapture();

    ShortcutCapture(const ShortcutCapture&) = delete;
    ShortcutCapture& operator=(const ShortcutCapture&) = delete;

    bool isActive() const noexcept { return m_active.load(); }

private:
    static LRESULT CALLBACK hookProc(int code, WPARAM wParam, LPARAM lParam);
    bool handle(WPARAM message, const KBDLLHOOKSTRUCT& event); // true: swallowed
    bool isDown(UINT vk) const;
    Qt::KeyboardModifiers modifiers() const;

    HWND m_window;
    std::function<void(const Key&)> m_onKey;
    std::bitset<256> m_taken; // keys held whose press was swallowed; only touched on the capture thread
    std::atomic<DWORD> m_threadId {0};
    std::atomic<bool> m_active {false};
    std::jthread m_thread;
};

// A capture for the recorders in `window` (HotkeyRecorder.qml): its keys come
// to it as ordinary key events, on the GUI thread, while `recording` says so.
// Null when the hook could not be set: Qt's own key events then, which lack
// Alt+Space.
std::unique_ptr<ShortcutCapture> captureForWindow(QWindow* window, std::function<bool()> recording, const ShortcutCapture::Aside& aside);
// Win顺's own, with KeyListener's Raw Input set aside (ShortcutCaptureAside.cpp).
std::unique_ptr<ShortcutCapture> captureForWindow(QWindow* window, std::function<bool()> recording);

} // namespace ws
