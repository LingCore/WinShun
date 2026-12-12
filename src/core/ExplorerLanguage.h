#pragma once

#include <windows.h>

#include <string_view>

// The words Win顺 puts into Explorer itself (the right-click verbs of
// platform/ShellMenu.cpp and what the stub says when one runs, src/stub): they
// stand among Explorer's own, so they follow the language Windows is shown
// in, not the one Win顺 is set to (GitHub #190). The stub needs no Qt.
namespace ws::explorerlang {

enum class Language { Chinese, English, Russian };

constexpr Language resolve(LANGID id) noexcept
{
    switch (PRIMARYLANGID(id)) {
    case LANG_CHINESE: return Language::Chinese;
    case LANG_RUSSIAN: return Language::Russian;
    default: return Language::English;
    }
}

// The language Windows itself is shown in, not the first of the preferred
// languages (not QLocale::uiLanguages(): that can put English first on a
// Chinese Windows).
inline Language system() noexcept
{
    return resolve(::GetUserDefaultUILanguage());
}

inline bool windowsIsChinese() noexcept
{
    return system() == Language::Chinese;
}

constexpr std::wstring_view searchHereTitle(Language language) noexcept
{
    if (language == Language::Russian)
        return L"Искать здесь в WinShun";
    return language == Language::English ? L"Search here with WinShun" : L"用 Win顺 搜索此处";
}

constexpr std::wstring_view pasteFileTitle(Language language) noexcept
{
    if (language == Language::Russian)
        return L"Вставить как файл";
    return language == Language::English ? L"Paste as file" : L"粘贴为文件";
}

// On a file or a folder: the user's own commands that ask for it (GitHub #61).
constexpr std::wstring_view commandsTitle(Language language) noexcept
{
    if (language == Language::Russian)
        return L"Команды WinShun";
    return language == Language::English ? L"WinShun commands" : L"Win顺 命令";
}

// On a picture file, while the screenshot plugin is on (GitHub #128).
constexpr std::wstring_view pinPictureTitle(Language language) noexcept
{
    if (language == Language::Russian)
        return L"Закрепить на экране (WinShun)";
    return language == Language::English ? L"Pin to screen (WinShun)" : L"贴到屏幕（Win顺）";
}

// On a picture file, under the one above: onto the screenshot plugin's 晾衣绳.
constexpr std::wstring_view hangPictureTitle(Language language) noexcept
{
    if (language == Language::Russian)
        return L"Добавить на ленту (WinShun)";
    return language == Language::English ? L"Hang on clothesline (WinShun)" : L"挂到晾衣绳（Win顺）";
}

// The entry in 发送到 for the LAN transfer plugin (GitHub #180); the file is this and ".lnk".
constexpr std::wstring_view lanSendTitle(Language language) noexcept
{
    if (language == Language::Russian)
        return L"Передать по сети (WinShun)";
    return language == Language::English ? L"LAN transfer (WinShun)" : L"局域网传输（Win顺）";
}

} // namespace ws::explorerlang
