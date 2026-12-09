#pragma once

#include <QCoreApplication>
#include <QKeyCombination>
#include <QString>
#include <QStringList>
#include <QStringView>
#include <Qt>

#include <array>
#include <cstddef>
#include <optional>

namespace ws {

// Customizable keyboard shortcuts inside the clipboard window (#530):
// both window actions (pin window, preview, find group) and entry actions
// (pin to screen, pin entry, edit, save as files, note, mask).
// Pure logic with no Win32 header dependency so rules are unit-tested on
// their own (tst_clipboardkeys) and shared by Settings, Clipboard, KeyRouter,
// and SettingsEditor.
enum class ClipKeyAction {
    ToggleWindowPin, // 钉住窗口 (default Ctrl+T)
    TogglePreview,   // 打开 / 关闭预览 (default Alt+P)
    FindGroup,       // 查找分组 (default Ctrl+G)
    PinImage,        // 贴到屏幕 (default F3)
    Pin,             // 固定 / 取消固定 (default Ctrl+P)
    Edit,            // 编辑图片 / 修改文字 (default Ctrl+E)
    SaveFiles,       // 保存为文件 (default Ctrl+S)
    EditNote,        // 加备注 / 改备注 (default none)
    Mask,            // 遮住 / 显示内容 (default none)
    TypeText,        // 模拟键盘逐字输入 (default none)
};

enum class ClipKeyScope { Window, Entry };

namespace clipkeys {

struct ActionInfo {
    ClipKeyAction action;
    const char* id; // WinShun.ini key: Clipboard/Keys/<id>
    ClipKeyScope scope;
    QKeyCombination key; // default (Qt::Key_unknown when unset by default)
    const char* name; // user-facing label
};

// In the order of ClipKeyAction.
inline constexpr std::array kActions {
    ActionInfo {ClipKeyAction::ToggleWindowPin, "ToggleWindowPin", ClipKeyScope::Window,
        QKeyCombination(Qt::ControlModifier, Qt::Key_T), QT_TRANSLATE_NOOP("ws::ClipboardKeys", "钉住窗口")},
    ActionInfo {ClipKeyAction::TogglePreview, "TogglePreview", ClipKeyScope::Window,
        QKeyCombination(Qt::AltModifier, Qt::Key_P), QT_TRANSLATE_NOOP("ws::ClipboardKeys", "打开 / 关闭预览")},
    ActionInfo {ClipKeyAction::FindGroup, "FindGroup", ClipKeyScope::Window,
        QKeyCombination(Qt::ControlModifier, Qt::Key_G), QT_TRANSLATE_NOOP("ws::ClipboardKeys", "查找分组")},
    ActionInfo {ClipKeyAction::PinImage, "PinImage", ClipKeyScope::Entry,
        QKeyCombination(Qt::Key_F3), QT_TRANSLATE_NOOP("ws::ClipboardKeys", "贴到屏幕")},
    ActionInfo {ClipKeyAction::Pin, "Pin", ClipKeyScope::Entry,
        QKeyCombination(Qt::ControlModifier, Qt::Key_P), QT_TRANSLATE_NOOP("ws::ClipboardKeys", "固定 / 取消固定")},
    ActionInfo {ClipKeyAction::Edit, "Edit", ClipKeyScope::Entry,
        QKeyCombination(Qt::ControlModifier, Qt::Key_E), QT_TRANSLATE_NOOP("ws::ClipboardKeys", "编辑图片 / 修改文字")},
    ActionInfo {ClipKeyAction::SaveFiles, "SaveFiles", ClipKeyScope::Entry,
        QKeyCombination(Qt::ControlModifier, Qt::Key_S), QT_TRANSLATE_NOOP("ws::ClipboardKeys", "保存为文件")},
    ActionInfo {ClipKeyAction::EditNote, "EditNote", ClipKeyScope::Entry,
        QKeyCombination(), QT_TRANSLATE_NOOP("ws::ClipboardKeys", "加备注 / 改备注")},
    ActionInfo {ClipKeyAction::Mask, "Mask", ClipKeyScope::Entry,
        QKeyCombination(), QT_TRANSLATE_NOOP("ws::ClipboardKeys", "遮住 / 显示内容")},
    ActionInfo {ClipKeyAction::TypeText, "TypeText", ClipKeyScope::Entry,
        QKeyCombination(), QT_TRANSLATE_NOOP("ws::ClipboardKeys", "逐字输入（模拟键盘）")},
};

inline constexpr std::size_t kCount = kActions.size();

constexpr const ActionInfo& info(ClipKeyAction action) { return kActions[static_cast<std::size_t>(action)]; }

inline const ActionInfo* byId(QStringView id)
{
    for (const ActionInfo& a : kActions) {
        if (id == QLatin1StringView(a.id))
            return &a;
    }
    return nullptr;
}

constexpr bool isModifierKey(int key)
{
    return key == Qt::Key_Shift || key == Qt::Key_Control || key == Qt::Key_Alt || key == Qt::Key_Meta
        || key == Qt::Key_AltGr || key == Qt::Key_CapsLock || key == Qt::Key_NumLock || key == Qt::Key_ScrollLock;
}

constexpr bool isFunctionKey(int key)
{
    return key >= Qt::Key_F1 && key <= Qt::Key_F24;
}

// Folds US shifted symbols back to their unshifted base key so Qt's active
// QKeyEvent, ShortcutCapture, and KeyRouter agree on Shift chords (e.g. Ctrl+Shift+1).
constexpr int unshiftedKey(int key, Qt::KeyboardModifiers mods)
{
    if (key == Qt::Key_Enter)
        return Qt::Key_Return;
    if (!(mods & Qt::ShiftModifier))
        return key;
    switch (key) {
    case Qt::Key_Exclam: return Qt::Key_1;
    case Qt::Key_At: return Qt::Key_2;
    case Qt::Key_NumberSign: return Qt::Key_3;
    case Qt::Key_Dollar: return Qt::Key_4;
    case Qt::Key_Percent: return Qt::Key_5;
    case Qt::Key_AsciiCircum: return Qt::Key_6;
    case Qt::Key_Ampersand: return Qt::Key_7;
    case Qt::Key_Asterisk: return Qt::Key_8;
    case Qt::Key_ParenLeft: return Qt::Key_9;
    case Qt::Key_ParenRight: return Qt::Key_0;
    case Qt::Key_AsciiTilde: return Qt::Key_QuoteLeft;
    case Qt::Key_Less: return Qt::Key_Comma;
    case Qt::Key_Greater: return Qt::Key_Period;
    case Qt::Key_Question: return Qt::Key_Slash;
    case Qt::Key_Colon: return Qt::Key_Semicolon;
    case Qt::Key_QuoteDbl: return Qt::Key_Apostrophe;
    case Qt::Key_BraceLeft: return Qt::Key_BracketLeft;
    case Qt::Key_BraceRight: return Qt::Key_BracketRight;
    case Qt::Key_Bar: return Qt::Key_Backslash;
    default: return key;
    }
}

// Keys both KeyRouter (virtual keys) and Qt's QKeyEvent hear consistently.
constexpr bool canHear(int key)
{
    return (key >= Qt::Key_A && key <= Qt::Key_Z) || (key >= Qt::Key_0 && key <= Qt::Key_9) || isFunctionKey(key)
        || key == Qt::Key_QuoteLeft || key == Qt::Key_Comma || key == Qt::Key_Period || key == Qt::Key_Slash
        || key == Qt::Key_Semicolon || key == Qt::Key_Apostrophe || key == Qt::Key_BracketLeft
        || key == Qt::Key_BracketRight || key == Qt::Key_Backslash;
}

// Win32 virtual-key codes, written out so no <windows.h> is needed here.
inline constexpr unsigned kVkF1 = 0x70, kVkOem1 = 0xBA, kVkOemComma = 0xBC, kVkOemPeriod = 0xBE, kVkOem2 = 0xBF,
                          kVkOem3 = 0xC0, kVkOem4 = 0xDB, kVkOem5 = 0xDC, kVkOem6 = 0xDD, kVkOem7 = 0xDE;

} // namespace clipkeys

class ClipboardKeys {
public:
    ClipboardKeys()
    {
        for (const clipkeys::ActionInfo& a : clipkeys::kActions)
            m_keys[static_cast<std::size_t>(a.action)] = a.key;
    }
    static ClipboardKeys defaults() { return {}; }

    QKeyCombination key(ClipKeyAction action) const { return m_keys[static_cast<std::size_t>(action)]; }
    void set(ClipKeyAction action, QKeyCombination key) { m_keys[static_cast<std::size_t>(action)] = normalized(key); }
    bool has(ClipKeyAction action) const { return key(action).key() != Qt::Key_unknown; }
    bool operator==(const ClipboardKeys&) const = default;

    static QKeyCombination normalized(QKeyCombination c)
    {
        if (c.key() == Qt::Key_unknown)
            return {};
        const Qt::KeyboardModifiers mods = c.keyboardModifiers()
            & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);
        const int base = clipkeys::unshiftedKey(c.key(), mods);
        return QKeyCombination(mods, Qt::Key(base));
    }

    bool matches(ClipKeyAction action, int qtKey, Qt::KeyboardModifiers modifiers) const
    {
        const QKeyCombination k = key(action);
        if (k.key() == Qt::Key_unknown)
            return false;
        const Qt::KeyboardModifiers mods = modifiers & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);
        return k.keyboardModifiers() == mods && k.key() == clipkeys::unshiftedKey(qtKey, mods);
    }

    std::optional<ClipKeyAction> triggered(int qtKey, Qt::KeyboardModifiers modifiers) const
    {
        for (const clipkeys::ActionInfo& a : clipkeys::kActions) {
            if (matches(a.action, qtKey, modifiers))
                return a.action;
        }
        return std::nullopt;
    }

    static QString format(QKeyCombination combination)
    {
        combination = normalized(combination);
        const int k = combination.key();
        if (k == Qt::Key_unknown)
            return {};
        QString keyText;
        if ((k >= Qt::Key_A && k <= Qt::Key_Z) || (k >= Qt::Key_0 && k <= Qt::Key_9)) {
            keyText = QString(QChar(static_cast<char16_t>(k)));
        } else if (clipkeys::isFunctionKey(k)) {
            keyText = QLatin1StringView("F") + QString::number(k - Qt::Key_F1 + 1);
        } else {
            switch (k) {
            case Qt::Key_QuoteLeft: keyText = QString(QChar(u'`')); break;
            case Qt::Key_Comma: keyText = QString(QChar(u',')); break;
            case Qt::Key_Period: keyText = QString(QChar(u'.')); break;
            case Qt::Key_Slash: keyText = QString(QChar(u'/')); break;
            case Qt::Key_Semicolon: keyText = QString(QChar(u';')); break;
            case Qt::Key_Apostrophe: keyText = QString(QChar(u'\'')); break;
            case Qt::Key_BracketLeft: keyText = QString(QChar(u'[')); break;
            case Qt::Key_BracketRight: keyText = QString(QChar(u']')); break;
            case Qt::Key_Backslash: keyText = QString(QChar(u'\\')); break;
            default: return {};
            }
        }
        const Qt::KeyboardModifiers mods = combination.keyboardModifiers();
        QString out;
        if (mods.testFlag(Qt::ControlModifier))
            out += QLatin1StringView("Ctrl+");
        if (mods.testFlag(Qt::AltModifier))
            out += QLatin1StringView("Alt+");
        if (mods.testFlag(Qt::ShiftModifier))
            out += QLatin1StringView("Shift+");
        if (mods.testFlag(Qt::MetaModifier))
            out += QLatin1StringView("Meta+");
        out += keyText;
        return out;
    }

    QString text(ClipKeyAction action) const
    {
        return format(key(action));
    }

    QString portable(ClipKeyAction action) const
    {
        return format(key(action));
    }

    static std::optional<QKeyCombination> parse(const QString& text)
    {
        const QString trimmed = text.trimmed();
        if (trimmed.isEmpty())
            return QKeyCombination();
        const QStringList parts = trimmed.split(QChar(u'+'));
        if (parts.isEmpty())
            return std::nullopt;
        Qt::KeyboardModifiers mods;
        for (qsizetype i = 0; i + 1 < parts.size(); ++i) {
            const QString mod = parts[i].trimmed().toLower();
            Qt::KeyboardModifier bit = Qt::NoModifier;
            if (mod == QLatin1StringView("ctrl") || mod == QLatin1StringView("control"))
                bit = Qt::ControlModifier;
            else if (mod == QLatin1StringView("alt"))
                bit = Qt::AltModifier;
            else if (mod == QLatin1StringView("shift"))
                bit = Qt::ShiftModifier;
            else if (mod == QLatin1StringView("meta") || mod == QLatin1StringView("win"))
                bit = Qt::MetaModifier;
            else
                return std::nullopt;
            if (mods.testFlag(bit))
                return std::nullopt;
            mods |= bit;
        }
        const QString last = parts.last().trimmed();
        if (last.isEmpty())
            return std::nullopt;
        int parsedKey = Qt::Key_unknown;
        if (last.size() == 1) {
            const char16_t ch = last.at(0).unicode();
            if (ch >= u'a' && ch <= u'z')
                parsedKey = Qt::Key_A + int(ch - u'a');
            else if (ch >= u'A' && ch <= u'Z')
                parsedKey = Qt::Key_A + int(ch - u'A');
            else if (ch >= u'0' && ch <= u'9')
                parsedKey = Qt::Key_0 + int(ch - u'0');
            else {
                switch (ch) {
                case u'`': parsedKey = Qt::Key_QuoteLeft; break;
                case u',': parsedKey = Qt::Key_Comma; break;
                case u'.': parsedKey = Qt::Key_Period; break;
                case u'/': parsedKey = Qt::Key_Slash; break;
                case u';': parsedKey = Qt::Key_Semicolon; break;
                case u'\'': parsedKey = Qt::Key_Apostrophe; break;
                case u'[': parsedKey = Qt::Key_BracketLeft; break;
                case u']': parsedKey = Qt::Key_BracketRight; break;
                case u'\\': parsedKey = Qt::Key_Backslash; break;
                case u'!': parsedKey = Qt::Key_Exclam; break;
                case u'@': parsedKey = Qt::Key_At; break;
                case u'#': parsedKey = Qt::Key_NumberSign; break;
                case u'$': parsedKey = Qt::Key_Dollar; break;
                case u'%': parsedKey = Qt::Key_Percent; break;
                case u'^': parsedKey = Qt::Key_AsciiCircum; break;
                case u'&': parsedKey = Qt::Key_Ampersand; break;
                case u'*': parsedKey = Qt::Key_Asterisk; break;
                case u'(': parsedKey = Qt::Key_ParenLeft; break;
                case u')': parsedKey = Qt::Key_ParenRight; break;
                case u'~': parsedKey = Qt::Key_AsciiTilde; break;
                case u'<': parsedKey = Qt::Key_Less; break;
                case u'>': parsedKey = Qt::Key_Greater; break;
                case u'?': parsedKey = Qt::Key_Question; break;
                case u':': parsedKey = Qt::Key_Colon; break;
                case u'"': parsedKey = Qt::Key_QuoteDbl; break;
                case u'{': parsedKey = Qt::Key_BraceLeft; break;
                case u'}': parsedKey = Qt::Key_BraceRight; break;
                case u'|': parsedKey = Qt::Key_Bar; break;
                default: return std::nullopt;
                }
            }
        } else if (last.at(0) == QChar(u'F') || last.at(0) == QChar(u'f')) {
            bool ok = false;
            const int n = QStringView(last).sliced(1).toInt(&ok);
            if (!ok || n < 1 || n > 24)
                return std::nullopt;
            parsedKey = Qt::Key_F1 + (n - 1);
        } else {
            return std::nullopt;
        }
        return normalized(QKeyCombination(mods, Qt::Key(parsedKey)));
    }

    // Why `candidate` clashes with the clipboard's own number-paste keys (Alt+1..9 / Ctrl+1..9).
    static std::optional<QString> numberKeyConflict(QKeyCombination candidate, QStringView numberKeys)
    {
        candidate = normalized(candidate);
        const int k = candidate.key();
        if (k < Qt::Key_1 || k > Qt::Key_9)
            return std::nullopt;
        const Qt::KeyboardModifiers mods = candidate.keyboardModifiers();
        const bool ctrl = mods.testFlag(Qt::ControlModifier);
        const bool alt = mods.testFlag(Qt::AltModifier);
        if (numberKeys == u"alt" && alt && !ctrl)
            return tr("已被面板内数字键粘贴（Alt+1–9）使用");
        if (numberKeys == u"ctrl" && ctrl && !alt)
            return tr("已被面板内数字键粘贴（Ctrl+1–9）使用");
        return std::nullopt;
    }

    // Why `candidate` cannot be assigned to `action`, in words for the user;
    // std::nullopt when valid. Clearing (Qt::Key_unknown) is always valid.
    std::optional<QString> problem(ClipKeyAction action, QKeyCombination candidate, QStringView numberKeys = u"alt") const
    {
        candidate = normalized(candidate);
        const int k = candidate.key();
        if (k == Qt::Key_unknown)
            return std::nullopt;
        for (const clipkeys::ActionInfo& other : clipkeys::kActions) {
            if (other.action != action && key(other.action) == candidate)
                return tr("已被“%1”使用").arg(QCoreApplication::translate("ws::ClipboardKeys", other.name));
        }
        const Qt::KeyboardModifiers mods = candidate.keyboardModifiers();
        const bool ctrl = mods.testFlag(Qt::ControlModifier);
        const bool alt = mods.testFlag(Qt::AltModifier);
        const bool shift = mods.testFlag(Qt::ShiftModifier);
        const bool meta = mods.testFlag(Qt::MetaModifier);
        if (meta || k == Qt::Key_Print || clipkeys::isModifierKey(k))
            return tr("剪贴板里不支持这个键");
        if (!clipkeys::canHear(k)) {
            if (k == Qt::Key_Escape || k == Qt::Key_Return || k == Qt::Key_Tab || k == Qt::Key_Backtab
                || k == Qt::Key_Space || k == Qt::Key_Backspace || k == Qt::Key_Delete || k == Qt::Key_Left
                || k == Qt::Key_Right || k == Qt::Key_Up || k == Qt::Key_Down || k == Qt::Key_PageUp
                || k == Qt::Key_PageDown || k == Qt::Key_Plus || k == Qt::Key_Equal || k == Qt::Key_Minus
                || k == Qt::Key_Underscore)
                return tr("剪贴板里这个键已经有用处");
            return tr("剪贴板里不支持这个键");
        }
        if (!ctrl && !alt && !clipkeys::isFunctionKey(k))
            return tr("剪贴板里直接打字用于搜索，请带上 Ctrl 或 Alt，或使用功能键");
        if (reserved(k, ctrl, alt, shift))
            return tr("剪贴板里这个键已经有用处");
        if (const auto clash = numberKeyConflict(candidate, numberKeys))
            return clash;
        return std::nullopt;
    }

    struct VirtualKey {
        unsigned modifiers = 0; // RegisterHotKey MOD_ bits: Alt=1, Ctrl=2, Shift=4, Win=8
        unsigned vk = 0;
        Qt::KeyboardModifiers qtModifiers;
        bool operator==(const VirtualKey&) const = default;
    };

    static std::optional<VirtualKey> toVirtualKey(QKeyCombination combination)
    {
        combination = normalized(combination);
        const int key = combination.key();
        unsigned vk = 0;
        if (key >= Qt::Key_A && key <= Qt::Key_Z)
            vk = 'A' + unsigned(key - Qt::Key_A);
        else if (key >= Qt::Key_0 && key <= Qt::Key_9)
            vk = '0' + unsigned(key - Qt::Key_0);
        else if (key >= Qt::Key_F1 && key <= Qt::Key_F24)
            vk = clipkeys::kVkF1 + unsigned(key - Qt::Key_F1);
        else {
            switch (key) {
            case Qt::Key_QuoteLeft: vk = clipkeys::kVkOem3; break;
            case Qt::Key_Comma: vk = clipkeys::kVkOemComma; break;
            case Qt::Key_Period: vk = clipkeys::kVkOemPeriod; break;
            case Qt::Key_Slash: vk = clipkeys::kVkOem2; break;
            case Qt::Key_Semicolon: vk = clipkeys::kVkOem1; break;
            case Qt::Key_Apostrophe: vk = clipkeys::kVkOem7; break;
            case Qt::Key_BracketLeft: vk = clipkeys::kVkOem4; break;
            case Qt::Key_BracketRight: vk = clipkeys::kVkOem6; break;
            case Qt::Key_Backslash: vk = clipkeys::kVkOem5; break;
            default: return std::nullopt;
            }
        }
        const Qt::KeyboardModifiers mods = combination.keyboardModifiers()
            & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);
        VirtualKey result {0, vk, mods};
        if (mods.testFlag(Qt::AltModifier))
            result.modifiers |= 1;
        if (mods.testFlag(Qt::ControlModifier))
            result.modifiers |= 2;
        if (mods.testFlag(Qt::ShiftModifier))
            result.modifiers |= 4;
        if (mods.testFlag(Qt::MetaModifier))
            result.modifiers |= 8;
        return result;
    }

private:
    static QString tr(const char* text) { return QCoreApplication::translate("ws::ClipboardKeys", text); }

    static bool reserved(int k, bool ctrl, bool alt, bool shift)
    {
        if (k == Qt::Key_F10 && !ctrl && !alt) // F10 (menu bar) and Shift+F10 (context menu)
            return true;
        if (k == Qt::Key_F4 && alt && !ctrl) // Alt+F4 closes the window
            return true;
        if (ctrl && !alt && !shift) {
            switch (k) {
            case Qt::Key_A: // select all
            case Qt::Key_C: // copy
            case Qt::Key_V: // paste in search field
            case Qt::Key_X: // cut in search field
            case Qt::Key_Z: // undo
            case Qt::Key_Y: // redo in search field
            case Qt::Key_0: // reset UI/picture zoom
                return true;
            default:
                break;
            }
        }
        return false;
    }

    std::array<QKeyCombination, clipkeys::kCount> m_keys;
};

} // namespace ws
