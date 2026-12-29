#include "SettingsEditor.h"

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
    commit();
}

} // namespace ws
