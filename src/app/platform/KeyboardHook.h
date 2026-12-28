#pragma once

#include "OwnInput.h"

#include <QCoreApplication>
#include <QtLogging>
#include <windows.h>

#include <array>
#include <atomic>
#include <string>
#include <utility>

namespace ws::keyboardhook {

// Number key hooks (including a draining one) already forward passed keys
// to KeyListener. A simultaneous Copilot hook must not forward them twice.
inline std::atomic_uint numberHooks {0};

inline bool held(int vk)
{
    return (::GetAsyncKeyState(vk) & 0x8000) != 0;
}

inline Qt::KeyboardModifiers heldModifiers()
{
    Qt::KeyboardModifiers modifiers;
    if (held(VK_SHIFT))
        modifiers |= Qt::ShiftModifier;
    if (held(VK_CONTROL))
        modifiers |= Qt::ControlModifier;
    if (held(VK_MENU))
        modifiers |= Qt::AltModifier;
    if (held(VK_LWIN) || held(VK_RWIN))
        modifiers |= Qt::MetaModifier;
    return modifiers;
}

// In place of a key taken: the modifier held was not pressed alone.
inline void sendMask()
{
    std::array<INPUT, 2> keys {};
    for (INPUT& key : keys) {
        key.type = INPUT_KEYBOARD;
        key.ki.wVk = kMaskKey;
        key.ki.dwExtraInfo = kOwnInput;
    }
    keys[1].ki.dwFlags = KEYEVENTF_KEYUP;
    ::SendInput(static_cast<UINT>(keys.size()), keys.data(), sizeof(INPUT));
}

// KeyboardRawInputAside's lines, on the GUI thread (see ShortcutCapture's).
inline void logRawInput(bool warning, const std::string& line)
{
    static const bool info = qEnvironmentVariableIsSet("WINSHUN_LOG_INFO");
    if (!warning && !info)
        return;
    auto write = [warning, line] {
        if (warning)
            qWarning("Keyboard hook: %s", line.c_str());
        else
            qInfo("Keyboard hook: %s", line.c_str());
    };
    if (QCoreApplication* app = QCoreApplication::instance())
        QMetaObject::invokeMethod(app, std::move(write), Qt::QueuedConnection);
    else
        write();
}

} // namespace ws::keyboardhook
