#include "PluginHotkeys.h"
#include "ShortcutAgain.h"
#include "HotkeyText.h"
#include "PlainHotkeys.h"

#include <algorithm>
#include <utility>

using namespace Qt::StringLiterals;

namespace ws {
namespace {
constexpr wchar_t kClass[] = L"WinShun.PluginHotkeys";
}

PluginHotkeys::PluginHotkeys(Pressed pressed) : m_pressed(std::move(pressed))
{
    WNDCLASSW type {};
    type.lpfnWndProc = windowProc;
    type.hInstance = ::GetModuleHandleW(nullptr);
    type.lpszClassName = kClass;
    ::RegisterClassW(&type);
    m_window = ::CreateWindowExW(0, kClass, L"", 0, 0, 0, 0, 0,
        HWND_MESSAGE, nullptr, type.hInstance, this);
}

PluginHotkeys::~PluginHotkeys()
{
    if (m_window) {
        if (!m_suspended) {
            for (const auto& [id, key] : m_keys)
                plainkeys::unregisterHotkey(m_window, id);
        }
        ::DestroyWindow(m_window);
    }
}

int PluginHotkeys::allocateId()
{
    // Do not immediately reuse retired IDs: WM_HOTKEY may already be queued.
    while (m_keys.contains(m_nextId))
        m_nextId = m_nextId == 0xBFFF ? 1 : m_nextId + 1;
    const int id = m_nextId;
    m_nextId = m_nextId == 0xBFFF ? 1 : m_nextId + 1;
    return id;
}

QString PluginHotkeys::holder(const QString& keys) const
{
    const QString wanted = hotkeys::normalized(keys);
    const auto held = std::ranges::find_if(m_keys, [&](const auto& entry) { return entry.second.normalized == wanted; });
    return wanted.isEmpty() || held == m_keys.end() ? QString() : held->second.owner;
}

bool PluginHotkeys::valid(const QStringList& keys)
{
    return keys.size() <= 32 && std::ranges::all_of(keys, [](const QString& key) { return key.size() <= 64; });
}

bool PluginHotkeys::allowed(const QString& key)
{
    return hotkeys::allowed(key) || hotkeys::normalized(key) == u"printscreen";
}

QJsonObject PluginHotkeys::replace(const QString& owner, const QStringList& keys)
{
    QJsonObject errors;
    if (!valid(keys)) {
        errors.insert(u"invalid"_s, int(ERROR_INVALID_PARAMETER));
        return errors; // malformed requests do not release existing keys
    }
    // One key the recorder would not take (capture.ini edited by hand:
    // Shift+Enter) is that key's error; the others are registered all the same.
    QStringList wanted;
    for (const QString& key : keys)
        wanted.append(allowed(key) ? hotkeys::normalized(key) : QString());
    for (auto it = m_keys.begin(); it != m_keys.end();) {
        if (it->second.owner == owner && !wanted.contains(it->second.normalized)) {
            if (!m_suspended)
                plainkeys::unregisterHotkey(m_window, it->first);
            it = m_keys.erase(it);
        } else {
            ++it;
        }
    }
    QStringList seen;
    for (qsizetype i = 0; i < keys.size(); ++i) {
        if (wanted[i].isEmpty()) {
            errors.insert(keys[i], int(ERROR_INVALID_PARAMETER));
            continue;
        }
        if (seen.contains(wanted[i])) {
            // Spelled as the one that holds it, the key is this owner's; an
            // error under that spelling would say the holder failed too.
            if (!keys.first(i).contains(keys[i]))
                errors.insert(keys[i], int(ERROR_HOTKEY_ALREADY_REGISTERED));
            continue;
        }
        seen.append(wanted[i]);
        const auto existing = std::ranges::find_if(m_keys, [&](const auto& entry) {
            return entry.second.owner == owner && entry.second.normalized == wanted[i];
        });
        if (existing != m_keys.end()) {
            existing->second.text = keys[i];
            continue;
        }
        if (m_suspended) {
            const bool takenByOther = std::ranges::any_of(m_keys, [&](const auto& entry) {
                return entry.second.owner != owner && entry.second.normalized == wanted[i];
            });
            if (takenByOther) {
                errors.insert(keys[i], int(ERROR_HOTKEY_ALREADY_REGISTERED));
            } else {
                m_keys.emplace(allocateId(), Key {owner, keys[i], wanted[i]});
            }
            continue;
        }
        UINT modifiers = 0, vk = 0;
        hotkeys::parse(wanted[i], &modifiers, &vk);
        const int id = allocateId();
        // F1 or PrintScreen alone: also over administrators' windows (#243).
        if (!m_window || !plainkeys::registerHotkey(m_window, id, modifiers, vk)) {
            errors.insert(keys[i], int(m_window ? ::GetLastError() : ERROR_INVALID_WINDOW_HANDLE));
        } else {
            m_keys.emplace(id, Key {owner, keys[i], wanted[i]});
        }
    }
    return errors;
}

void PluginHotkeys::remove(const QString& owner)
{
    replace(owner, {});
}

void PluginHotkeys::letGo(const QStringList& keys)
{
    QStringList wanted;
    for (const QString& key : keys)
        wanted.append(hotkeys::normalized(key));
    std::erase_if(m_keys, [&](const auto& entry) {
        if (!wanted.contains(entry.second.normalized))
            return false;
        if (!m_suspended)
            plainkeys::unregisterHotkey(m_window, entry.first);
        return true;
    });
}

std::map<QString, QJsonObject> PluginHotkeys::setSuspended(bool suspended)
{
    std::map<QString, QJsonObject> failed;
    if (m_suspended == suspended)
        return failed;
    m_suspended = suspended;
    if (suspended) {
        if (m_window) {
            for (const auto& [id, key] : m_keys)
                plainkeys::unregisterHotkey(m_window, id);
        }
        return failed;
    }
    std::map<int, Key> previous = std::move(m_keys);
    m_keys.clear();
    for (const auto& [oldId, key] : previous) {
        UINT modifiers = 0, vk = 0;
        hotkeys::parse(key.normalized, &modifiers, &vk);
        const int id = allocateId();
        if (!m_window || !plainkeys::registerHotkey(m_window, id, modifiers, vk)) {
            failed[key.owner].insert(key.text, int(m_window ? ::GetLastError() : ERROR_INVALID_WINDOW_HANDLE));
        } else {
            m_keys.emplace(id, key);
        }
    }
    return failed;
}

LRESULT CALLBACK PluginHotkeys::windowProc(HWND window, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(l);
        ::SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* self = reinterpret_cast<PluginHotkeys*>(::GetWindowLongPtrW(window, GWLP_USERDATA));
    if (self && message == WM_HOTKEY) {
        const auto time = static_cast<std::uint32_t>(::GetMessageTime());
        if (!self->m_suspended && self->m_presses.press(HIWORD(l), time)) {
            plainkeys::maskShiftTap(l);
            const auto it = self->m_keys.find(static_cast<int>(w));
            if (it != self->m_keys.end() && self->m_pressed) {
                const Key key = it->second; // the callback may replace the registrations
                self->m_pressed(key.owner, key.text, tickTime(time, ::GetTickCount64()));
            }
        }
        return 0;
    }
    return ::DefWindowProcW(window, message, w, l);
}
} // namespace ws
