#pragma once

#include <windows.h>

#include <string_view>

// The words Win顺 puts into Explorer itself (the right-click verbs of
// platform/ShellMenu.cpp and what the stub says when one runs, src/stub): they
// stand among Explorer's own, so they follow the language Windows is shown
// in, not the one Win顺 is set to (GitHub #190). The stub needs no Qt.
namespace ws::explorerlang {

enum class Language { Chinese, ChineseTraditional, English, Russian };

constexpr Language resolve(LANGID id) noexcept
{
    switch (PRIMARYLANGID(id)) {
    case LANG_CHINESE: {
        const WORD sub = SUBLANGID(id);
        if (sub == SUBLANG_CHINESE_TRADITIONAL || sub == SUBLANG_CHINESE_HONGKONG || sub == SUBLANG_CHINESE_MACAU)
            return Language::ChineseTraditional;
        return Language::Chinese;
    }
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
    const Language lang = system();
    return lang == Language::Chinese || lang == Language::ChineseTraditional;
}

constexpr std::wstring_view searchHereTitle(Language language) noexcept
{
    switch (language) {
    case Language::ChineseTraditional: return L"用 Win順 搜尋此處";
    case Language::Russian: return L"Искать здесь в WinShun";
    case Language::English: return L"Search here with WinShun";
    case Language::Chinese: return L"用 Win顺 搜索此处";
    }
    return L"Search here with WinShun";
}

constexpr std::wstring_view pasteFileTitle(Language language) noexcept
{
    switch (language) {
    case Language::ChineseTraditional: return L"貼上為檔案";
    case Language::Russian: return L"Вставить как файл";
    case Language::English: return L"Paste as file";
    case Language::Chinese: return L"粘贴为文件";
    }
    return L"Paste as file";
}

// On a file or a folder: the user's own commands that ask for it (GitHub #61).
constexpr std::wstring_view commandsTitle(Language language) noexcept
{
    switch (language) {
    case Language::ChineseTraditional: return L"Win順 命令";
    case Language::Russian: return L"Команды WinShun";
    case Language::English: return L"WinShun commands";
    case Language::Chinese: return L"Win顺 命令";
    }
    return L"WinShun commands";
}

// On a picture file, while the screenshot plugin is on (GitHub #128).
constexpr std::wstring_view pinPictureTitle(Language language) noexcept
{
    switch (language) {
    case Language::ChineseTraditional: return L"貼到螢幕（Win順）";
    case Language::Russian: return L"Закрепить на экране (WinShun)";
    case Language::English: return L"Pin to screen (WinShun)";
    case Language::Chinese: return L"贴到屏幕（Win顺）";
    }
    return L"Pin to screen (WinShun)";
}

// On a picture file, under the one above: onto the screenshot plugin's 晾衣绳.
constexpr std::wstring_view hangPictureTitle(Language language) noexcept
{
    switch (language) {
    case Language::ChineseTraditional: return L"掛到晾衣繩（Win順）";
    case Language::Russian: return L"Добавить на ленту (WinShun)";
    case Language::English: return L"Hang on clothesline (WinShun)";
    case Language::Chinese: return L"挂到晾衣绳（Win顺）";
    }
    return L"Hang on clothesline (WinShun)";
}

// The entry in 发送到 for the LAN transfer plugin (GitHub #180); the file is this and ".lnk".
constexpr std::wstring_view lanSendTitle(Language language) noexcept
{
    switch (language) {
    case Language::ChineseTraditional: return L"區域網路傳輸（Win順）";
    case Language::Russian: return L"Передать по сети (WinShun)";
    case Language::English: return L"LAN transfer (WinShun)";
    case Language::Chinese: return L"局域网传输（Win顺）";
    }
    return L"LAN transfer (WinShun)";
}

} // namespace ws::explorerlang
