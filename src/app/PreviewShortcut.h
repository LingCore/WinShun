#pragma once

#include "platform/HotkeyText.h"

#include <QKeySequence>
#include <QStringList>
#include <algorithm>

namespace ws::previewkeys {

// Local to the search window. Space is opt-in; Shift+Space stays available
// for entering a separator. Navigation and existing editing commands stay usable.
inline QString normalized(const QString& shortcut)
{
    const QString normal = hotkeys::normalized(shortcut);
    if (normal.isEmpty())
        return {};
    const QStringList parts = normal.split(u'+');
    const QString& key = parts.last();
    const bool ctrl = parts.contains(u"ctrl");
    const bool alt = parts.contains(u"alt");
    if (parts.contains(u"win") || key == u"tab" || key == u"enter" || key == u"printscreen" || hotkeys::navigationKey(key).vk)
        return {};
    if (key == u"space" && normal != u"space")
        return {};
    if (key != u"space" && !hotkeys::allowed(normal))
        return {};
    // Shift and a letter makes a global hotkey; here it is the search box's capital.
    if (!ctrl && !alt && parts.size() > 1 && (key.size() == 1 || key == u"space"))
        return {};
    if (alt && key == u"f4")
        return {};
    if (normal == u"shift+f10")
        return {};
    if (ctrl && !alt && key.size() == 1 && QStringView(u"acdefrstvxyz").contains(key))
        return {};
    if (normal == u"ctrl+j" || normal == u"ctrl+k" || normal == u"ctrl+n" || normal == u"ctrl+p"
        || normal == u"ctrl+u" || normal == u"ctrl+,")
        return {};
    if ((ctrl || alt) && key.size() == 1 && key.front().isDigit())
        return {};
    // The window's zoom (SearchKeys.uiZoomAction): Ctrl+- smaller, Ctrl+= larger, with Shift too. With Alt (AltGr) they are free.
    if (ctrl && !alt && (key == u"-" || key == u"="))
        return {};
    const QKeySequence sequence = QKeySequence::fromString(normal, QKeySequence::PortableText);
    return sequence.count() == 1 ? sequence.toString(QKeySequence::PortableText) : QString();
}

inline bool allowed(const QString& shortcut)
{
    return !normalized(shortcut).isEmpty();
}

// A second key for Enter on a result (GitHub #293: one the left hand has
// without leaving the letters). As the preview's, but never Space: that
// separates the words of every search.
inline QString normalizedOpen(const QString& shortcut)
{
    const QString normal = normalized(shortcut);
    return normal == u"Space" ? QString() : normal;
}

// Keep the location key out of the row menu, rename and full-screen shortcuts.
inline QString normalizedReveal(const QString& shortcut)
{
    const QString key = normalizedOpen(shortcut);
    return key == u"Ctrl+O" || key == u"F2" || key == u"F11" || key == u"Ctrl+Shift+F10" ? QString() : key;
}

inline bool matches(const QKeySequence& sequence, int key, int modifiers) noexcept
{
    const auto mods = Qt::KeyboardModifiers(modifiers) & ~Qt::KeypadModifier;
    return !sequence.isEmpty() && sequence[0] == QKeyCombination(mods, Qt::Key(key));
}

// Whether a plain Space press opens or closes the preview instead of typing a
// space into the search box.
// - `hotkeyIsSpace`: Settings::previewHotkey is "Space".
// - `emptyAllowed`: DialogBar allows Space on an empty box regardless of the
//   configured preview hotkey (GitHub #836); Launcher only when hotkeyIsSpace.
// - `queryEmpty`: the box has no typed text.
// - `selectionMoved`: the user moved the selection or opened a preview since
//   the last character typed.
inline constexpr bool spacePreviews(bool hotkeyIsSpace, bool emptyAllowed, bool queryEmpty, bool selectionMoved) noexcept
{
    if (queryEmpty && (emptyAllowed || hotkeyIsSpace))
        return true;
    return hotkeyIsSpace && selectionMoved;
}

inline bool usedGlobally(const QString& shortcut, const QStringList& shortcuts)
{
    const QString normal = hotkeys::normalized(shortcut);
    return !normal.isEmpty() && std::ranges::any_of(shortcuts, [&](const QString& other) {
        return normal == hotkeys::normalized(other);
    });
}

} // namespace ws::previewkeys
