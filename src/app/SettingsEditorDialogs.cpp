#include "SettingsEditor.h"
#include "platform/HotkeyText.h"

using namespace Qt::StringLiterals;

namespace ws {

void SettingsEditor::setDialogBar(bool on)
{
    if (m_settings.dialogBar == on)
        return;
    m_settings.dialogBar = on;
    commit();
}

void SettingsEditor::setDialogBarPlace(const QString& place)
{
    if (m_settings.dialogBarPlace == place)
        return;
    m_settings.dialogBarPlace = place;
    commit();
}

QString SettingsEditor::dialogBarScope() const
{
    if (m_settings.dialogBarFolderOnly)
        return u"only"_s;
    return m_settings.dialogBarFolderFirst ? u"first"_s : u"all"_s;
}

void SettingsEditor::setDialogBarScope(const QString& scope)
{
    if (scope != u"all" && scope != u"first" && scope != u"only")
        return;
    if (scope == dialogBarScope())
        return;
    m_settings.dialogBarFolderOnly = scope == u"only";
    if (!m_settings.dialogBarFolderOnly)
        m_settings.dialogBarFolderFirst = scope == u"first";
    commit();
}

void SettingsEditor::setDialogBarSuggestions(bool on)
{
    if (m_settings.dialogBarSuggestions == on)
        return;
    m_settings.dialogBarSuggestions = on;
    commit();
}

void SettingsEditor::setDialogBarSuggestOpen(bool on)
{
    if (m_settings.dialogBarSuggestOpen == on)
        return;
    m_settings.dialogBarSuggestOpen = on;
    commit();
}

void SettingsEditor::setDialogBarSuggestClipboard(bool on)
{
    if (m_settings.dialogBarSuggestClipboard == on)
        return;
    m_settings.dialogBarSuggestClipboard = on;
    commit();
}

void SettingsEditor::setDialogBarSuggestFavorites(bool on)
{
    if (m_settings.dialogBarSuggestFavorites == on)
        return;
    m_settings.dialogBarSuggestFavorites = on;
    commit();
}

void SettingsEditor::setDialogBarSuggestRecent(bool on)
{
    if (m_settings.dialogBarSuggestRecent == on)
        return;
    m_settings.dialogBarSuggestRecent = on;
    commit();
}

void SettingsEditor::setDialogBarHover(bool on)
{
    if (m_settings.dialogBarHover == on)
        return;
    m_settings.dialogBarHover = on;
    commit();
}

void SettingsEditor::setDialogTyping(bool on)
{
    if (m_settings.dialogTyping == on)
        return;
    m_settings.dialogTyping = on;
    commit();
}

void SettingsEditor::setDialogJump(bool on)
{
    if (m_settings.dialogJump == on)
        return;
    m_settings.dialogJump = on;
    m_dialogJumpHotkeyError.clear();
    commit();
}

QString SettingsEditor::dialogJumpHotkeyError() const
{
    if (!m_settings.dialogJump)
        return {};
    if (m_settings.dialogJumpHotkeyTaken(m_settings.dialogJumpHotkey))
        return tr("这个快捷键用于输入或其他操作，请换一个");
    return m_dialogJumpHotkeyError;
}

void SettingsEditor::setDialogJumpHotkey(const QString& shortcut)
{
    const QString value = shortcut.trimmed().isEmpty() ? Settings::defaults().dialogJumpHotkey : shortcut.trimmed();
    m_dialogJumpHotkeyError.clear();
    UINT modifiers = 0, vk = 0;
    if (!Settings::dialogJumpHotkeyAllowed(value) || m_settings.dialogJumpHotkeyTaken(value)
        || (m_hotkeyProbe && hotkeys::parse(value, &modifiers, &vk) && !m_hotkeyProbe(modifiers, vk)))
        m_dialogJumpHotkeyError = tr("%1 不可用，仍使用 %2。请换一个组合键。").arg(value, m_settings.dialogJumpHotkey);
    if (!m_dialogJumpHotkeyError.isEmpty() || value == m_settings.dialogJumpHotkey) {
        emit changed();
        return;
    }
    m_settings.dialogJumpHotkey = value;
    commit();
}

} // namespace ws
