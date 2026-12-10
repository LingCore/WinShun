#pragma once

#include <QString>
#include <QStringView>
#include <qnamespace.h>

#include <cstdint>

namespace ws::tapkey {

// The key whose double tap opens the clipboard, as the settings keep it:
// "ctrl", "alt", "shift" (either of the two), "lctrl", "rctrl", "lalt",
// "ralt", "lshift", "rshift" (that one), "capslock", "insert", "scrolllock",
// "f1" to "f24". Keys that type nothing and move nothing when tapped.

// "ctrl", "alt" or "shift" for either key of a pair or one of it; empty for the rest.
inline QStringView family(QStringView key)
{
    for (const QStringView pair : {QStringView(u"ctrl"), QStringView(u"alt"), QStringView(u"shift")}) {
        if (key == pair || (key.size() == pair.size() + 1 && (key.front() == u'l' || key.front() == u'r') && key.mid(1) == pair))
            return pair;
    }
    return {};
}

// u'l' or u'r' for one key of a pair; 0 for either, and for a key without a pair.
inline char16_t side(QStringView key)
{
    const QStringView pair = family(key);
    return !pair.isEmpty() && key.size() > pair.size() ? key.front().unicode() : char16_t(0);
}

// The virtual key of one without a pair; 0 for a modifier, or no key at all.
inline std::uint32_t virtualKey(QStringView key)
{
    if (key == u"capslock")
        return 0x14; // VK_CAPITAL
    if (key == u"insert")
        return 0x2D; // VK_INSERT
    if (key == u"scrolllock")
        return 0x91; // VK_SCROLL
    if (key.size() < 2 || key.size() > 3 || key.front() != u'f' || key[1] == u'0')
        return 0;
    bool number = false;
    const uint n = key.mid(1).toUInt(&number);
    return number && n >= 1 && n <= 24 ? 0x70 + n - 1 : 0; // VK_F1…
}

inline bool valid(QStringView key)
{
    return !family(key).isEmpty() || virtualKey(key) != 0;
}

// Whether a double tap of the physical key `vk` (VK_LCONTROL, VK_RMENU,
// VK_CAPITAL…) is `key`'s.
inline bool matches(QStringView key, std::uint32_t vk)
{
    const QStringView pair = family(key);
    if (pair.isEmpty())
        return vk != 0 && vk == virtualKey(key);
    const std::uint32_t left = pair == u"ctrl" ? 0xA2 : pair == u"alt" ? 0xA4 : 0xA0; // the right one next
    return (vk == left && side(key) != u'r') || (vk == left + 1 && side(key) != u'l');
}

// Whether one press could be both `key`'s and the search's double tap:
// `searchKey` ctrl, alt or shift, `searchSide` both, left or right.
inline bool overlaps(QStringView key, QStringView searchKey, QStringView searchSide)
{
    if (family(key).isEmpty() || family(key) != searchKey)
        return false;
    const char16_t s = side(key);
    return s == 0 || searchSide == u"both" || (s == u'l' && searchSide == u"left") || (s == u'r' && searchSide == u"right");
}

// The key a press names, by Qt's key and the scan code as QKeyEvent has it
// (0x100 on an extended one: the right Ctrl and Alt; the right Shift is
// 0x36); empty for a key that cannot be double tapped.
inline QString fromPress(int key, std::uint32_t scanCode)
{
    switch (key) {
    case Qt::Key_Control:
        return scanCode & 0x100 ? QStringLiteral("rctrl") : QStringLiteral("lctrl");
    case Qt::Key_Alt:
    case Qt::Key_AltGr:
        return scanCode & 0x100 ? QStringLiteral("ralt") : QStringLiteral("lalt");
    case Qt::Key_Shift:
        return (scanCode & 0xFF) == 0x36 ? QStringLiteral("rshift") : QStringLiteral("lshift");
    case Qt::Key_CapsLock:
        return QStringLiteral("capslock");
    case Qt::Key_Insert:
        return QStringLiteral("insert");
    case Qt::Key_ScrollLock:
        return QStringLiteral("scrolllock");
    default:
        break;
    }
    if (key >= Qt::Key_F1 && key <= Qt::Key_F24)
        return QStringLiteral("f%1").arg(key - Qt::Key_F1 + 1);
    return {};
}

} // namespace ws::tapkey
