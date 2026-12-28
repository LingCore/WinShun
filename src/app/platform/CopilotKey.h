#pragma once

#include <qnamespace.h>
#include <windows.h>

#include <functional>
#include <thread>

namespace ws {

// Only for the launcher's dedicated key when RegisterHotKey reports an owner.
// Windows keyboards send Win+Shift+F23. Win+C is also an ordinary shortcut.
class CopilotKey {
public:
    enum class Action { Pass, Open, Consume };
    struct Press {
        bool taken = false;

        Action event(UINT vk, bool down, Qt::KeyboardModifiers held, bool alreadyDown = false)
        {
            if (vk != VK_F23)
                return Action::Pass;
            if (taken) {
                taken = down;
                return Action::Consume;
            }
            if (!down || alreadyDown || held != (Qt::MetaModifier | Qt::ShiftModifier))
                return Action::Pass;
            taken = true;
            return Action::Open;
        }
    };

    explicit CopilotKey(std::function<void(DWORD)> pressed);
    ~CopilotKey();
    DWORD error() const { return m_error; }

private:
    static LRESULT CALLBACK keyboardProc(int code, WPARAM message, LPARAM data);
    static void CALLBACK frontChanged(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);
    std::function<void(DWORD)> m_pressed;
    Press m_key;
    DWORD m_error = 0;
    DWORD m_threadId = 0;
    std::jthread m_thread;
};

} // namespace ws
