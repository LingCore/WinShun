#include "AiSettings.h"

#include "WebShortcut.h"
#include "PreviewShortcut.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <utility>

using namespace Qt::StringLiterals;

namespace ws::aisettings {

namespace {

QString translated(const char* source)
{
    return QCoreApplication::translate("AiSettings", source);
}

// ---- what AI may write in --------------------------------------------------------
//
// Whatever AI sends reaches the user's eyes on the card and the notice, and
// the settings file: so it is short, one line, and plain.

constexpr qsizetype kMaxNameChars = 260; // a name, a keyword, a program (MAX_PATH)
constexpr qsizetype kMaxPathChars = 1024; // a folder path, a web address
constexpr qsizetype kMaxItemsPerChange = 50;

// Control characters (line breaks, tabs), format characters (right-to-left
// marks that make text read as another), line and paragraph separators,
// stray surrogates: none of them belongs in a name or an address.
bool hasHiddenChars(const QString& text)
{
    for (qsizetype i = 0; i < text.size(); ++i) {
        char32_t c = text[i].unicode();
        if (text[i].isHighSurrogate() && i + 1 < text.size() && text[i + 1].isLowSurrogate())
            c = QChar::surrogateToUcs4(text[i], text[i + 1]), ++i;
        switch (QChar::category(c)) {
        case QChar::Other_Control:
        case QChar::Other_Format:
        case QChar::Other_Surrogate:
        case QChar::Separator_Line:
        case QChar::Separator_Paragraph:
            return true;
        default:
            break;
        }
    }
    return false;
}

// An error for text AI wrote (`what` names it), or empty.
QString textProblem(const QString& text, qsizetype maxChars, const QString& what)
{
    if (text.size() > maxChars)
        return u"%1 is longer than %2 characters."_s.arg(what).arg(maxChars);
    if (hasHiddenChars(text))
        return u"%1 has a control, line-break or invisible direction character; write it as plain text."_s.arg(what);
    return {};
}

// ---- the table -----------------------------------------------------------------
//
// Titles are what the settings page says (the user sees them on the card);
// each is written out as QT_TRANSLATE_NOOP so that lupdate finds it.

struct Head {
    const char* key;
    const char* title;
    const char* section;
    int tab;
    const char* about;
};

Entry base(const Head& head, Type type)
{
    Entry e;
    e.key = QString::fromLatin1(head.key);
    e.title = head.title;
    e.section = QString::fromLatin1(head.section);
    e.tab = head.tab;
    e.about = QString::fromUtf8(head.about);
    e.type = type;
    if (e.section == u"paste_file") // a card of the 插件 page, not a row the search finds
        e.rowTitle = "";
    return e;
}

Entry boolean(const Head& head, bool Settings::* field, Effect effect = Effect::Now, Widens widens = Widens::No)
{
    Entry e = base(head, Type::Bool);
    e.effect = effect;
    e.widens = widens;
    e.field = field;
    return e;
}

// A switch that shows AI more once it is on: turning it on asks the user.
Entry recording(const Head& head, bool Settings::* field)
{
    return boolean(head, field, Effect::Now, Widens::TurnOn);
}

Entry choice(const Head& head, QString Settings::* field, std::vector<Choice> choices, Effect effect = Effect::Now,
    Widens widens = Widens::No)
{
    Entry e = base(head, Type::Choice);
    e.effect = effect;
    e.widens = widens;
    e.choices = std::move(choices);
    e.field = field;
    return e;
}

// A whole number as `field` holds it, between `min` and `max`; with a
// `zeroLabel`, 0 is allowed as well; with an `allLabel`, -1 is allowed too.
Entry integer(const Head& head, int Settings::* field, int min, int max, const char* zeroLabel = nullptr,
    const char* zeroMeaning = nullptr, const char* allLabel = nullptr, const char* allMeaning = nullptr)
{
    Entry e = base(head, Type::Int);
    e.min = min;
    e.max = max;
    e.zeroLabel = zeroLabel;
    if (zeroMeaning)
        e.zeroMeaning = QString::fromUtf8(zeroMeaning); // "only when Win顺 starts"
    e.allLabel = allLabel;
    if (allMeaning)
        e.allMeaning = QString::fromUtf8(allMeaning);
    e.field = field;
    return e;
}

// A size limit in MB for one kind of file (ContentSizeLimits::Kind).
Entry sizeMB(const Head& head, std::size_t kind)
{
    Entry e = base(head, Type::Number);
    e.min = 1.0 / 1024; // 1 KB
    e.max = 4096;
    e.field = Entry::SizeLimit {kind};
    return e;
}

Entry hotkey(const Head& head, QString Settings::* field)
{
    Entry e = base(head, Type::Hotkey);
    e.field = field;
    return e;
}

Entry readOnlyText(const Head& head, QString Settings::* field)
{
    Entry e = base(head, Type::Text);
    e.access = Access::ReadOnly;
    e.field = field;
    return e;
}

Entry list(const Head& head, QStringList Settings::* field, ListKind kind, Widens widens = Widens::No)
{
    Entry e = base(head, Type::List);
    e.list = kind;
    e.widens = widens;
    e.field = field;
    return e;
}

// A setting AI never sees: kept here so that the tests can say so.
Entry hidden(const char* key)
{
    Entry e;
    e.key = QString::fromLatin1(key);
    e.access = Access::Hidden;
    return e;
}

// One long table, filled once: optimizing it took the compiler twelve seconds.
#pragma optimize("", off)
std::vector<Entry> buildCatalog()
{
    std::vector<Entry> t;
    const auto add = [&t](Entry e) -> Entry& { return t.emplace_back(std::move(e)); };

    // ---- 快捷键 ----
    add(boolean({"Launcher/DoubleCtrl", QT_TRANSLATE_NOOP("AiSettings", "双击 Ctrl、Alt 或 Shift 打开"), "shortcuts", 0,
                    "Tapping Ctrl twice quickly (or Alt or Shift, Launcher/DoubleTapKey) opens the search window. Turn off if it fires by accident or clashes with another program."},
        &Settings::doubleCtrl));
    add(choice({"Launcher/DoubleTapKey", QT_TRANSLATE_NOOP("AiSettings", "双击哪个键"), "shortcuts", 0,
                   "Which key is tapped twice to open the search window. Alt when another program already takes double Ctrl (Listary, PowerToys' Find My Mouse, the Pulse file manager's quick search); its first tap may light up the menu bar of the program in front for a moment. Shift when the user wants it: a Chinese input method that switches between Chinese and English on a lone Shift switches twice (back where it was); typing a capital letter never counts."},
        &Settings::doubleTapKey,
        {{u"ctrl"_s, u"the Ctrl key"_s, "Ctrl"}, {u"alt"_s, u"the Alt key"_s, "Alt"}, {u"shift"_s, u"the Shift key"_s, "Shift"}}));
    add(choice({"Launcher/DoubleCtrlKey", QT_TRANSLATE_NOOP("AiSettings", "用哪一边"), "shortcuts", 0,
                   "Which of the two keys (left or right Ctrl, Alt or Shift, as Launcher/DoubleTapKey says) counts for the double tap. Use one side only when another program (PowerToys' Find My Mouse) uses the same double tap."},
        &Settings::doubleCtrlKey,
        {{u"both"_s, u"either key (the same one twice)"_s, QT_TRANSLATE_NOOP("AiSettings", "左右都行")},
            {u"left"_s, u"only the left one"_s, QT_TRANSLATE_NOOP("AiSettings", "左边")},
            {u"right"_s, u"only the right one"_s, QT_TRANSLATE_NOOP("AiSettings", "右边")}}));
    add(boolean({"Launcher/DoubleCtrlPauseInGames", QT_TRANSLATE_NOOP("AiSettings", "玩游戏时不响应双击 Ctrl、Alt 或 Shift"), "shortcuts", 0,
                    "The double tap does nothing while a game has the mouse or runs in exclusive full screen (crouching in a shooter taps Ctrl twice)."},
        &Settings::doubleCtrlPauseInGames));
    add(boolean({"Launcher/DoubleCtrlPauseInFullScreen", QT_TRANSLATE_NOOP("AiSettings", "任何程序全屏时都不响应双击 Ctrl、Alt 或 Shift"), "shortcuts", 0,
                    "The double tap does nothing over any full-screen window (videos, presentations)."},
        &Settings::doubleCtrlPauseInFullScreen));
    add(list({"Launcher/DoubleCtrlExcludedApps", QT_TRANSLATE_NOOP("AiSettings", "在这些程序里不响应双击 Ctrl、Alt 或 Shift"), "shortcuts", 0,
                 "Program files (like TheFinals.exe) in front of which the double tap does nothing."},
        &Settings::doubleCtrlExcludedApps, ListKind::Programs));
    add(hotkey({"Launcher/Hotkey", QT_TRANSLATE_NOOP("AiSettings", "快捷键"), "shortcuts", 0,
                   "A keyboard shortcut that opens the search window, written like Alt+Space or Ctrl+Alt+F. Empty: none. If another program already holds it the change is not kept."},
        &Settings::hotkey));
    add(hotkey({"Launcher/PanelHotkey", QT_TRANSLATE_NOOP("AiSettings", "直接打开搜索面板"), "shortcuts", 0,
                   "A keyboard shortcut that opens the full search panel directly, written like Ctrl+Alt+F. Empty: none."},
        &Settings::panelHotkey));
    add(hotkey({"Launcher/SettingsHotkey", QT_TRANSLATE_NOOP("AiSettings", "打开设置"), "shortcuts", 0,
                   "A keyboard shortcut that opens or toggles Win顺's settings window directly, written like Alt+X. Empty: none."},
        &Settings::settingsHotkey));
    add(choice({"Launcher/ShortcutAgain", QT_TRANSLATE_NOOP("AiSettings", "再次按下快捷键时"), "shortcuts", 0,
                   "What the shortcut that opens the search window (the custom key or the double tap) does when the window is already open and in front. Pressing it once more expands the window to the search panel with the typed words kept, and a third press closes it; or the window closes at once. Behind another window it only comes to the front."},
        &Settings::shortcutAgain,
        {{u"close"_s, u"closes the window"_s, QT_TRANSLATE_NOOP("AiSettings", "关闭 Win顺")},
            {u"panel"_s, u"expands the window to the search panel"_s, QT_TRANSLATE_NOOP("AiSettings", "展开为搜索面板")}}));

    // ---- 系统整合: 任务栏 ----
    add(boolean({"Taskbar/SearchBox", QT_TRANSLATE_NOOP("AiSettings", "在任务栏使用 Win顺"), "taskbar", 0,
                    "Shows Win顺's own search box on the taskbar (Windows 10 1809+ and Windows 11), alongside or in the place of Windows' search."},
        &Settings::taskbarSearchBox));
    add(choice({"Taskbar/SearchBoxStyle", QT_TRANSLATE_NOOP("AiSettings", "搜索框样式"), "taskbar", 0,
                   "The widest form the taskbar search box takes."},
        &Settings::taskbarSearchBoxStyle,
        {{u"box"_s, u"a search box you can type in"_s, QT_TRANSLATE_NOOP("AiSettings", "搜索框")},
            {u"label"_s, u"an icon with the word 搜索"_s, QT_TRANSLATE_NOOP("AiSettings", "图标和标签")},
            {u"icon"_s, u"a search icon only, like a taskbar button"_s, QT_TRANSLATE_NOOP("AiSettings", "仅图标")}}));
    add(choice({"Taskbar/SearchBoxSide", QT_TRANSLATE_NOOP("AiSettings", "搜索框位置"), "taskbar", 0,
                   "Which end of the taskbar the search box goes to."},
        &Settings::taskbarSearchBoxSide,
        {{u"auto"_s, u"the taskbar's left end while its icons are centred, beside the tray while they are at the left"_s,
             QT_TRANSLATE_NOOP("AiSettings", "自动")},
            {u"tray"_s, u"always beside the tray, also with centred icons"_s, QT_TRANSLATE_NOOP("AiSettings", "托盘旁")}}));
    add(boolean({"Taskbar/WinS", QT_TRANSLATE_NOOP("AiSettings", "用 Win+S 打开 Win顺"), "taskbar", 0,
                    "Win+S opens Win顺 over the taskbar instead of Windows' search. Takes effect when File Explorer restarts."},
        &Settings::taskbarWinS, Effect::ExplorerRestart));
    add(boolean({"Taskbar/StartMenuTyping", QT_TRANSLATE_NOOP("AiSettings", "在开始菜单里打字，也用 Win顺 搜索"), "taskbar", 0,
                    "Typing in the Start menu searches with Win顺 instead of Windows."},
        &Settings::taskbarStartTyping));
    const std::vector<Choice> trayChoices {
        {u"launcher"_s, u"opens or toggles the search box"_s, QT_TRANSLATE_NOOP("AiSettings", "打开搜索框")},
        {u"panel"_s, u"opens or toggles the full search panel"_s, QT_TRANSLATE_NOOP("AiSettings", "打开完整搜索面板")},
        {u"clipboard"_s, u"opens or toggles the clipboard history"_s, QT_TRANSLATE_NOOP("AiSettings", "打开剪贴板")},
        {u"settings"_s, u"opens Win顺's settings window"_s, QT_TRANSLATE_NOOP("AiSettings", "打开设置")},
        {u"screenshots"_s, u"opens screenshot history in the launcher (requires the screenshot plugin)"_s,
            QT_TRANSLATE_NOOP("AiSettings", "打开截图历史")},
        {u"pause_clipboard"_s, u"pauses or resumes clipboard history recording"_s,
            QT_TRANSLATE_NOOP("AiSettings", "暂停 / 恢复记录剪贴板")},
        {u"none"_s, u"does nothing"_s, QT_TRANSLATE_NOOP("AiSettings", "无操作")}};
    add(choice({"Taskbar/TrayLeftAction", QT_TRANSLATE_NOOP("AiSettings", "左键单击托盘图标"), "taskbar", 0,
                   "What a left click on Win顺's notification-area icon does."},
        &Settings::trayLeftAction, trayChoices));
    add(choice({"Taskbar/TrayMiddleAction", QT_TRANSLATE_NOOP("AiSettings", "中键单击托盘图标"), "taskbar", 0,
                   "What a middle click on Win顺's notification-area icon does."},
        &Settings::trayMiddleAction, trayChoices));

    // ---- 系统整合: 文件管理器、资源管理器、对话框 ----
    {
        Entry& e = add(choice({"Launcher/FileManager", QT_TRANSLATE_NOOP("AiSettings", "用哪个文件管理器打开文件夹"), "files_and_dialogs", 1,
                                  "The file manager that opens folders and shows a file in its folder. Only one installed on this PC can be chosen (see facts.file_managers); custom needs the user's own command lines, which only the user can set."},
            &Settings::fileManager,
            {{u"explorer"_s, u"Windows File Explorer"_s, QT_TRANSLATE_NOOP("AiSettings", "资源管理器")},
                {u"totalcmd"_s, u"Total Commander"_s, "Total Commander"},
                {u"dopus"_s, u"Directory Opus"_s, "Directory Opus"},
                {u"xyplorer"_s, u"XYplorer"_s, "XYplorer"},
                {u"pulse"_s, u"Pulse, an open-source file manager"_s, "Pulse"},
                {u"onecommander"_s, u"OneCommander"_s, "OneCommander"},
                {u"arke"_s, u"Arke, an open-source file manager"_s, "Arke"},
                {u"rustyfiles"_s, u"Rustyfiles, an open-source file manager"_s, "Rustyfiles"},
                {u"tessoa"_s, u"Tessoa, a file manager with file application API 1 or later"_s, "Tessoa"},
                {u"custom"_s, u"a program with the user's own command lines"_s, QT_TRANSLATE_NOOP("AiSettings", "其他（自定义）")}}));
        e.check = [](const State& s, const QString& value, const Env& env) -> QString {
            if (value == u"custom" && s.settings.fileManagerOpenCommand.isEmpty())
                return u"'custom' needs the command line that opens a folder, which only the user can set: ask them to fill it in under 设置 → 打开 Win顺 → 其他文件管理器的命令."_s;
            if (env.fileManagerAvailable && !env.fileManagerAvailable(value))
                return u"%1 is not installed on this PC."_s.arg(value);
            return {};
        };
    }
    add(readOnlyText({"Launcher/FileManagerOpenCommand", QT_TRANSLATE_NOOP("AiSettings", "其他文件管理器的命令"), "files_and_dialogs", 1,
                         "The command line that opens a folder with the 'custom' file manager, {path} standing for the folder. A command is a program that runs: AI can read it and not change it."},
        &Settings::fileManagerOpenCommand));
    add(readOnlyText({"Launcher/FileManagerRevealCommand", QT_TRANSLATE_NOOP("AiSettings", "其他文件管理器：显示所在位置的命令"), "files_and_dialogs", 1,
                         "The command line that shows a file selected in its folder with the 'custom' file manager. AI can read it and not change it."},
        &Settings::fileManagerRevealCommand));
    add(boolean({"Launcher/OpenInOriginTab", QT_TRANSLATE_NOOP("AiSettings", "从文件管理器呼出时在原标签页打开"), "files_and_dialogs", 1,
                    "When WinShun is opened by shortcut or double-tap from a file manager window, opening a folder or revealing a single item (Ctrl+Enter) navigates that window's current tab in place instead of opening in the default file manager."},
        &Settings::openInOriginTab));
    add(boolean({"Launcher/ExplorerMenu", QT_TRANSLATE_NOOP("AiSettings", "资源管理器右键“用 Win顺 搜索此处”"), "files_and_dialogs", 1,
                    "Adds 用 Win顺 搜索此处 to the right-click menu of folders in File Explorer."},
        &Settings::explorerMenu));
    add(boolean({"Launcher/ExplorerPinPicture", QT_TRANSLATE_NOOP("AiSettings", "资源管理器右键“贴到屏幕（Win顺）”"), "files_and_dialogs", 1,
                    "Adds 贴到屏幕（Win顺） to the right-click menu of picture files in File Explorer while the screenshot plugin is on."},
        &Settings::explorerPinPicture));
    add(boolean({"Launcher/ExplorerHangPicture", QT_TRANSLATE_NOOP("AiSettings", "资源管理器右键“挂到晾衣绳（Win顺）”"), "files_and_dialogs", 1,
                    "Adds 挂到晾衣绳（Win顺） under 贴到屏幕 in the right-click menu of picture files in File Explorer while the screenshot plugin is on: "
                    "the picture hangs on the screenshot clothesline at the top of the screen."},
        &Settings::explorerHangPicture));
    add(boolean({"Launcher/UriProtocol", QT_TRANSLATE_NOOP("AiSettings", "winshun:// 链接"), "files_and_dialogs", 1,
                    "Lets winshun:// links open Win顺: winshun://search/<words> opens the search box with the words typed, "
                    "winshun://settings opens the settings. Links never open or run files."},
        &Settings::uriProtocol));
    add(boolean({"Launcher/ExplorerTyping", QT_TRANSLATE_NOOP("AiSettings", "在资源管理器里直接打字搜索"), "files_and_dialogs", 1,
                    "Typing in a File Explorer folder window searches that folder with Win顺, instead of Explorer's jump to a name by its first letters."},
        &Settings::explorerTyping));
    add(boolean({"Launcher/ExplorerTypingFrame", QT_TRANSLATE_NOOP("AiSettings", "给选中的文件加框"), "files_and_dialogs", 1,
                    "While typing in File Explorer, the file Explorer selects for the result picked with the arrow keys "
                    "gets a thin line in the accent colour around it; off, only Explorer's own faint selection. On by default."},
        &Settings::explorerTypingFrame));
    add(boolean({"Launcher/DesktopTyping", QT_TRANSLATE_NOOP("AiSettings", "在桌面上直接打字搜索"), "files_and_dialogs", 1,
                    "Typing with the desktop in front (its icons focused) opens Win顺 to search the whole PC, instead of the "
                    "desktop's jump to an icon by its first letters. Off by default."},
        &Settings::desktopTyping));
    add(boolean({"Launcher/SpacePreview", QT_TRANSLATE_NOOP("AiSettings", "按空格预览文件"), "files_and_dialogs", 1,
                    "Space on a file selected in File Explorer, Directory Opus or on the desktop shows it in a preview window (as macOS Quick Look); "
                    "Space or Esc closes it, the arrows move through the files. Left to QuickLook or Seer while one runs. On by default."},
        &Settings::spacePreview));
    add(boolean({"Launcher/SpacePreviewFolders", QT_TRANSLATE_NOOP("AiSettings", "文件夹也预览"), "files_and_dialogs", 1,
                    "Off: Space on a selected folder opens no preview. An open preview still follows the selection onto folders. On by default."},
        &Settings::spacePreviewFolders));
    add(list({"Launcher/SpacePreviewSkipTypes", QT_TRANSLATE_NOOP("AiSettings", "不预览的文件类型"), "files_and_dialogs", 1,
                 "File extensions (without dot, like exe or lnk) Space opens no preview for. An open preview still follows the selection onto them. Empty by default."},
        &Settings::spacePreviewSkipTypes, ListKind::Extensions));
    add(boolean({"Launcher/OpusTyping",QT_TRANSLATE_NOOP("AiSettings", "在 Directory Opus 里直接打字搜索"),
                    "files_and_dialogs", 1,
                    "In a Directory Opus file display, letters and digits open Win顺 to search that tab's folder. "
                    "Off by default and independent of Explorer typing. Punctuation, shortcuts, menus and edit fields "
                    "stay in Opus."},
        &Settings::opusTyping));
    add(boolean({"Launcher/OneCommanderTyping", QT_TRANSLATE_NOOP("AiSettings", "在 OneCommander 里直接打字搜索"),
                    "files_and_dialogs", 1,
                    "In a OneCommander file list, letters and digits open Win顺 to search the folder of that pane, "
                    "instead of OneCommander's own filter by the first letters. Off by default and independent of "
                    "Explorer and Opus typing. Punctuation, shortcuts, menus, the sidebar and edit fields stay in "
                    "OneCommander."},
        &Settings::oneCommanderTyping));
    add(boolean({"Launcher/ArkeTyping", QT_TRANSLATE_NOOP("AiSettings", "在 Arke 里直接打字搜索"),
                    "files_and_dialogs", 1,
                    "In an Arke file list, letters and digits open Win顺 to search the active pane's folder. "
                    "Off by default. Edit fields, the sidebar, shortcuts and punctuation stay in Arke."},
        &Settings::arkeTyping));
    add(boolean({"Launcher/EverythingCompat", QT_TRANSLATE_NOOP("AiSettings", "让其他软件把 Win顺 当作 Everything 搜索"),
                    "files_and_dialogs", 1,
                    "Win顺 answers the queries programs send to Everything (its IPC window): Directory Opus, Total "
                    "Commander, es.exe and tools built on the Everything SDK then search Win顺's index with Everything not "
                    "installed. Off by default. While Everything itself runs, it goes on answering. Any program on this "
                    "PC can then ask for the names of indexed files."},
        &Settings::everythingCompat));
    {
        Entry& e = add(choice({"Launcher/OpusTypingScope", QT_TRANSLATE_NOOP("AiSettings", "Directory Opus 里打字搜索的范围"),
                                  "files_and_dialogs", 1,
                                  "What typing in a Directory Opus file display searches: that tab's folder (the words go after its path, the folder's results first), or the whole PC with nothing before the words."},
            &Settings::opusTypingScope,
            {{u"folder"_s, u"the tab's folder first"_s, QT_TRANSLATE_NOOP("AiSettings", "当前文件夹")},
                {u"all"_s, u"the whole PC, no folder before the words"_s, QT_TRANSLATE_NOOP("AiSettings", "整个电脑")}}));
        e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "在 Directory Opus 里搜索的范围");
    }
    add(choice({"Launcher/FolderTyping", QT_TRANSLATE_NOOP("AiSettings", "在文件夹里打字时"), "files_and_dialogs", 1,
                   "What typing in a File Explorer or Directory Opus folder window lists. The folder and its subfolders come first and the rest of the PC under them (like Listary), only that folder with its subfolders, or only what lies directly in that folder (no subfolders). Ctrl+Shift+D goes through the three for one search."},
        &Settings::folderTyping,
        {{u"first"_s, u"that folder's results first, then everywhere else"_s, QT_TRANSLATE_NOOP("AiSettings", "当前文件夹优先")},
            {u"only"_s, u"only that folder and its subfolders"_s, QT_TRANSLATE_NOOP("AiSettings", "只搜当前文件夹")},
            {u"level"_s, u"only what lies directly in that folder, not its subfolders"_s, QT_TRANSLATE_NOOP("AiSettings", "只搜这一层")}}));
    add(choice({"Launcher/FolderMenu", QT_TRANSLATE_NOOP("AiSettings", "双击空白处弹出文件夹菜单"), "files_and_dialogs", 2,
                   "A double click on blank space in a File Explorer folder or on the desktop brings up a menu of favorite and recent folders (like Listary's). 'auto' leaves it to Listary while Listary runs."},
        &Settings::folderMenu,
        {{u"auto"_s, u"on (not while Listary runs, which does the same)"_s, QT_TRANSLATE_NOOP("AiSettings", "开")},
            {u"on"_s, u"on always, also while Listary runs (both menus may come up)"_s, QT_TRANSLATE_NOOP("AiSettings", "一直开")},
            {u"off"_s, u"off"_s, QT_TRANSLATE_NOOP("AiSettings", "关")}}));
    add(boolean({"Launcher/FolderMenuExplorer", QT_TRANSLATE_NOOP("AiSettings", "在资源管理器的空白处双击"), "files_and_dialogs", 2,
                    "The folder menu comes up on a double click in File Explorer's folders."},
        &Settings::folderMenuExplorer));
    add(boolean({"Launcher/FolderMenuDesktop", QT_TRANSLATE_NOOP("AiSettings", "在桌面的空白处双击"), "files_and_dialogs", 2,
                    "The folder menu comes up on a double click on the desktop."},
        &Settings::folderMenuDesktop));
    add(boolean({"Launcher/FolderMenuArke", QT_TRANSLATE_NOOP("AiSettings", "在 Arke 的空白处双击"), "files_and_dialogs", 2,
                    "The folder menu comes up on a double click (or middle click, as set) on blank space in an Arke file list, "
                    "should Arke be installed."},
        &Settings::folderMenuArke));
    add(boolean({"Launcher/FolderMenuDouble", QT_TRANSLATE_NOOP("AiSettings", "用鼠标左键双击打开文件夹菜单"), "files_and_dialogs", 2,
                    "Open the enabled blank-space folder menu with a double click of the left mouse button. On by default; with it off the menu can still come from the middle button or the hotkey."},
        &Settings::folderMenuDouble));
    add(boolean({"Launcher/FolderMenuMiddle", QT_TRANSLATE_NOOP("AiSettings", "同时用中键打开文件夹菜单"), "files_and_dialogs", 2,
                    "Also open the enabled blank-space folder menu with the middle mouse button. Off by default."},
        &Settings::folderMenuMiddle));
    add(boolean({"Launcher/FolderMenuFavorites", QT_TRANSLATE_NOOP("AiSettings", "菜单里列出收藏的文件夹"), "files_and_dialogs", 2,
                    "The folder menu lists the favorite folders. At least one of the three groups stays on."},
        &Settings::folderMenuFavorites));
    add(boolean({"Launcher/FolderMenuRecent", QT_TRANSLATE_NOOP("AiSettings", "菜单里列出最近的文件夹"), "files_and_dialogs", 2,
                    "The folder menu lists recently opened folders. At least one of the three groups stays on."},
        &Settings::folderMenuRecent));
    add(boolean({"Launcher/FolderMenuWindows", QT_TRANSLATE_NOOP("AiSettings", "菜单里列出别的窗口里的文件夹"), "files_and_dialogs", 2,
                    "The folder menu lists the folders open in other file manager windows. At least one of the three groups stays on."},
        &Settings::folderMenuWindows));
    add(boolean({"Launcher/FolderMenuFavoriteFolders", QT_TRANSLATE_NOOP("AiSettings", "文件夹菜单的收藏夹显示文件夹"), "files_and_dialogs", 2,
                    "Include favorite folders in the folder menu's Favorites group. At least one of the five favorite kinds stays on."},
        &Settings::folderMenuFavoriteFolders));
    add(boolean({"Launcher/FolderMenuFavoriteFiles", QT_TRANSLATE_NOOP("AiSettings", "文件夹菜单的收藏夹显示文件"), "files_and_dialogs", 2,
                    "Include favorite files in the folder menu's Favorites group. At least one of the five favorite kinds stays on."},
        &Settings::folderMenuFavoriteFiles));
    add(boolean({"Launcher/FolderMenuFavoriteApps", QT_TRANSLATE_NOOP("AiSettings", "文件夹菜单的收藏夹显示应用"), "files_and_dialogs", 2,
                    "Include favorite apps in the folder menu's Favorites group. Turn off to hide favorite apps completely from the folder menu; at least one of the five favorite kinds stays on."},
        &Settings::folderMenuFavoriteApps));
    add(boolean({"Launcher/FolderMenuFavoritePlaces", QT_TRANSLATE_NOOP("AiSettings", "文件夹菜单的收藏夹显示系统设置"), "files_and_dialogs", 2,
                    "Include favorite Windows and Win顺 settings places in the folder menu's Favorites group. At least one of the five favorite kinds stays on."},
        &Settings::folderMenuFavoritePlaces));
    add(boolean({"Launcher/FolderMenuFavoriteCommands", QT_TRANSLATE_NOOP("AiSettings", "文件夹菜单的收藏夹显示自定义命令"), "files_and_dialogs", 2,
                    "Include favorite custom commands, web addresses and plugin features in the folder menu's Favorites group. At least one of the five favorite kinds stays on."},
        &Settings::folderMenuFavoriteCommands));
    add(boolean({"Launcher/FolderMenuAppsExpanded", QT_TRANSLATE_NOOP("AiSettings", "文件夹菜单里展开收藏的应用"), "files_and_dialogs", 2,
                    "Whether the collapsible Apps section inside the folder menu's Favorites is expanded. Can also be toggled directly inside the folder menu."},
        &Settings::folderMenuAppsExpanded));
    add(integer({"Launcher/FolderMenuFavoritesInline", QT_TRANSLATE_NOOP("AiSettings", "收藏夹显示方式"), "files_and_dialogs", 2,
                    "How the folder menu displays favorites: 0 keeps them in a submenu, 1..20 lists the first N directly at the top level with the rest under More, and -1 lists all of them directly (Listary-style)."},
        &Settings::folderMenuFavoritesInline, 1, Settings::kFolderMenuInlineMax,
        QT_TRANSLATE_NOOP("AiSettings", "二级菜单"), "submenu", QT_TRANSLATE_NOOP("AiSettings", "全部"), "all directly"));
    add(integer({"Launcher/FolderMenuRecentInline", QT_TRANSLATE_NOOP("AiSettings", "最近的文件夹显示方式"), "files_and_dialogs", 2,
                    "How the folder menu displays recent folders: 0 keeps them in a submenu, 1..20 lists the first N directly at the top level with the rest under More, and -1 lists all of them directly."},
        &Settings::folderMenuRecentInline, 1, Settings::kFolderMenuInlineMax,
        QT_TRANSLATE_NOOP("AiSettings", "二级菜单"), "submenu", QT_TRANSLATE_NOOP("AiSettings", "全部"), "all directly"));
    add(integer({"Launcher/FolderMenuWindowsInline", QT_TRANSLATE_NOOP("AiSettings", "已打开的文件夹显示方式"), "files_and_dialogs", 2,
                    "How the folder menu displays folders open in other windows: 0 keeps them in a submenu, 1..20 lists the first N directly at the top level with the rest under More, and -1 lists all of them directly."},
        &Settings::folderMenuWindowsInline, 1, Settings::kFolderMenuInlineMax,
        QT_TRANSLATE_NOOP("AiSettings", "二级菜单"), "submenu", QT_TRANSLATE_NOOP("AiSettings", "全部"), "all directly"));
    add(boolean({"Launcher/FolderMenuItemSearch", QT_TRANSLATE_NOOP("AiSettings", "文件夹菜单里有“在此搜索”"), "files_and_dialogs", 2,
                    "The folder menu offers this action under its lists. On by default."},
        &Settings::folderMenuItemSearch));
    add(boolean({"Launcher/FolderMenuItemCopyPath", QT_TRANSLATE_NOOP("AiSettings", "文件夹菜单里有“复制路径”"), "files_and_dialogs", 2,
                    "The folder menu offers Copy path under its lists: puts the folder's full path on the clipboard as plain text. Not shown where there is no folder path (This PC). On by default."},
        &Settings::folderMenuItemCopyPath));
    add(boolean({"Launcher/FolderMenuItemCmd", QT_TRANSLATE_NOOP("AiSettings", "文件夹菜单里有“在此打开命令提示符”"), "files_and_dialogs", 2,
                    "The folder menu offers this action under its lists. On by default."},
        &Settings::folderMenuItemCmd));
    add(boolean({"Launcher/FolderMenuItemPowerShell", QT_TRANSLATE_NOOP("AiSettings", "文件夹菜单里有“在此打开 PowerShell”"), "files_and_dialogs", 2,
                    "The folder menu offers this action under its lists. On by default."},
        &Settings::folderMenuItemPowerShell));
    add(boolean({"Launcher/FolderMenuItemFavorite", QT_TRANSLATE_NOOP("AiSettings", "文件夹菜单里有“收藏这个文件夹”"), "files_and_dialogs", 2,
                    "The folder menu offers this action under its lists. On by default."},
        &Settings::folderMenuItemFavorite));
    add(boolean({"Launcher/FolderMenuItemSettings", QT_TRANSLATE_NOOP("AiSettings", "文件夹菜单里有“在菜单末尾显示 Win顺 设置”"), "files_and_dialogs", 2,
                    "The folder menu offers this action under its lists. On by default."},
        &Settings::folderMenuItemSettings));
    add(boolean({"Launcher/FolderMenuFiles", QT_TRANSLATE_NOOP("AiSettings", "文件夹菜单的子列也列出文件"), "files_and_dialogs", 2,
                    "A folder's column in the folder menu lists the files in it after its folders; a click or Enter opens one. Not in Open or Save dialogs. Off by default."},
        &Settings::folderMenuFiles));
    add(boolean({"Favorites/DropPie", QT_TRANSLATE_NOOP("AiSettings", "拖文件时按 ` 键或点中键，弹出收藏圆盘"), "favorites", -1,
                    "While dragging files or folders (File Explorer, the desktop, file managers), pressing the key left of 1 (` and ~ on most keyboards, · in a Chinese input method; it is the key's place that counts, not what is printed on it) or clicking the middle button, with them held (no need to move), brings up the favorite folders round the pointer, eight to a page (Tab turns to the next page, Shift+Tab to the one before). Moving toward one and letting go drops the files there: moved within a drive, copied to another, Ctrl copies and Shift moves. Does nothing while Win顺 runs as administrator."},
        &Settings::dropPie));
    add(hotkey({"Favorites/DropPieHotkey", QT_TRANSLATE_NOOP("AiSettings", "对选中的文件弹出收藏圆盘"), "favorites", -1,
                   "A shortcut that brings up the favorite folders round the pointer for the files selected in File Explorer, on the desktop, in Directory Opus or Arke: a click moves or copies them there. Mouse gesture tools can send it. Empty: none. Needs Favorites/DropPie."},
        &Settings::dropPieHotkey));
    add(hotkey({"Launcher/FolderMenuHotkey", QT_TRANSLATE_NOOP("AiSettings", "用快捷键弹出文件夹菜单"), "files_and_dialogs", 2,
                   "A shortcut that brings up the folder menu in whatever window is in front, like Ctrl+Alt+D. Empty: none."},
        &Settings::folderMenuHotkey));
    add(boolean({"Launcher/DialogJump", QT_TRANSLATE_NOOP("AiSettings", "转到文件管理器的文件夹"), "files_and_dialogs", 3,
                    "Use the dialog shortcut (Ctrl+G by default) to go to the folder open in the file manager."},
        &Settings::dialogJump));
    add(boolean({"Launcher/DialogBar", QT_TRANSLATE_NOOP("AiSettings", "对话框旁的搜索框"), "files_and_dialogs", 3,
                    "A search bar beside Open and Save dialogs."},
        &Settings::dialogBar));
    {
        Entry& e = add(choice({"Launcher/DialogBarPlace", QT_TRANSLATE_NOOP("AiSettings", "对话框旁搜索框的位置"), "files_and_dialogs", 3,
                                  "Where the dialog search bar goes."},
            &Settings::dialogBarPlace,
            {{u"auto"_s, u"below the dialog, beside it when there is no room"_s, QT_TRANSLATE_NOOP("AiSettings", "自动")},
                {u"below"_s, u"below the dialog"_s, QT_TRANSLATE_NOOP("AiSettings", "下方")},
                {u"left"_s, u"left of the dialog"_s, QT_TRANSLATE_NOOP("AiSettings", "左边")},
                {u"right"_s, u"right of the dialog"_s, QT_TRANSLATE_NOOP("AiSettings", "右边")}}));
        e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "搜索框的位置");
    }
    {
        Entry& e = add(boolean({"Launcher/DialogBarFolderOnly", QT_TRANSLATE_NOOP("AiSettings", "对话框旁的搜索框只搜当前文件夹"), "files_and_dialogs", 3,
                                   "The dialog search bar searches only the folder the dialog shows and its subfolders. Off: as Launcher/DialogBarFolderFirst says. Ctrl+Shift+D in the bar switches it and keeps the choice."},
            &Settings::dialogBarFolderOnly));
        e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "搜索的范围");
    }
    {
        Entry& e = add(boolean({"Launcher/DialogBarFolderFirst", QT_TRANSLATE_NOOP("AiSettings", "对话框旁的搜索框当前文件夹优先"), "files_and_dialogs", 3,
                                   "Unless it searches only the dialog's folder (Launcher/DialogBarFolderOnly): on, what lies in that folder and its subfolders comes first, then everywhere else (favorites stay on top); off (the default), the whole PC in match order, as the search box."},
            &Settings::dialogBarFolderFirst));
        e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "搜索的范围");
    }
    {
        Entry& e = add(boolean({"Launcher/DialogBarSuggestions", QT_TRANSLATE_NOOP("AiSettings", "点进对话框旁的搜索框就列出常用位置"), "files_and_dialogs", 3,
                                   "Clicked into with nothing typed, the dialog search bar lists the enabled suggestion sources. Off: nothing until typing (or the Down key)."},
            &Settings::dialogBarSuggestions));
        e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "点进来就列出常用位置");
    }
    {
        Entry& e = add(boolean({"Launcher/DialogBarHover", QT_TRANSLATE_NOOP("AiSettings", "鼠标停在对话框旁的搜索框上就展开列表"), "files_and_dialogs", 3,
                                   "The pointer resting on the dialog search bar (its box, or its Favorites and Recent buttons) opens that list without taking the focus from the dialog; moving away closes it. Off by default."},
            &Settings::dialogBarHover));
        e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "鼠标停上去就展开列表");
    }
    {
        Entry& e = add(boolean({"Launcher/DialogTyping", QT_TRANSLATE_NOOP("AiSettings", "在打开和另存为窗口里直接打字搜索"), "files_and_dialogs", 3,
                                   "Typing in the file list of an Open or Save dialog goes into the dialog search bar (the dialog's folder first) instead of the list's jump to a name by its first letters; needs the dialog search bar (Launcher/DialogBar)."},
            &Settings::dialogTyping));
        e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "在文件列表里直接打字搜索");
    }
    {
        Entry& e = add(boolean({"Launcher/DialogBarSuggestOpen", QT_TRANSLATE_NOOP("AiSettings", "对话框常用位置列出已打开的文件夹"), "files_and_dialogs", 3,
                                   "Include folders currently open in file managers in the dialog search bar's empty-query list. Off: never listed there, even on Down."},
            &Settings::dialogBarSuggestOpen));
        e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "常用位置里列出的内容");
    }
    {
        Entry& e = add(boolean({"Launcher/DialogBarSuggestClipboard", QT_TRANSLATE_NOOP("AiSettings", "对话框常用位置列出剪贴板路径"), "files_and_dialogs", 3,
                                   "Include a file or folder path from the clipboard in the dialog search bar's empty-query list. Off: never listed there, even on Down."},
            &Settings::dialogBarSuggestClipboard));
        e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "常用位置里列出的内容");
    }
    {
        Entry& e = add(boolean({"Launcher/DialogBarSuggestFavorites", QT_TRANSLATE_NOOP("AiSettings", "对话框常用位置列出收藏夹"), "files_and_dialogs", 3,
                                   "Include favorites in the dialog search bar's empty-query list. Off: never listed there, even on Down."},
            &Settings::dialogBarSuggestFavorites));
        e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "常用位置里列出的内容");
    }
    {
        Entry& e = add(boolean({"Launcher/DialogBarSuggestRecent", QT_TRANSLATE_NOOP("AiSettings", "对话框常用位置列出最近使用的文件夹"), "files_and_dialogs", 3,
                                   "Include recently used folders in the dialog search bar's empty-query list. Off: never listed there, even on Down."},
            &Settings::dialogBarSuggestRecent));
        e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "常用位置里列出的内容");
    }
    {
        Entry& e = add(boolean({"Launcher/DialogAutoJump", QT_TRANSLATE_NOOP("AiSettings", "对话框自动转到文件管理器的文件夹"), "files_and_dialogs", 3,
                                   "Open and Save dialogs go to the folder open in the file manager by themselves, without a shortcut."},
            &Settings::dialogAutoJump));
        e.after = [](State& s) { s.settings.dialogAutoJumpAsked = true; }; // chosen here (a real change): not asked again under the bar
    }
    add(choice({"Launcher/DialogAutoJumpWhen", QT_TRANSLATE_NOOP("AiSettings", "什么时候转"), "files_and_dialogs", 3,
                   "When a dialog goes to the file manager's folder by itself."},
        &Settings::dialogAutoJumpWhen,
        {{u"open"_s, u"as soon as the dialog comes up"_s, QT_TRANSLATE_NOOP("AiSettings", "打开时")},
            {u"back"_s, u"when the user comes back to the dialog from the file manager"_s, QT_TRANSLATE_NOOP("AiSettings", "切回来时")}}));
    add(boolean({"Launcher/DialogRememberFolder", QT_TRANSLATE_NOOP("AiSettings", "按程序记住上次打开的文件夹"), "files_and_dialogs", 3,
                    "Remember the last folder each program used in Open/Save dialogs and automatically jump there next time (file manager auto-jump takes precedence when active)."},
        &Settings::dialogRememberFolder));
    add(list({"Launcher/DialogBarExcludedApps", QT_TRANSLATE_NOOP("AiSettings", "在这些程序的对话框里停用"), "files_and_dialogs", 3,
                 "Program files (like notepad.exe) whose file dialogs are left alone: no search bar under them, and they do "
                 "not go to a folder by themselves (the jump shortcut still works if enabled)."},
        &Settings::dialogBarExcludedApps, ListKind::Programs));

    // ---- 常规: 开机启动; 结果列表: 使用记录 ----
    {
        Entry e = base({"Launcher/Autostart", QT_TRANSLATE_NOOP("AiSettings", "开机时自动启动"), "general", -1,
                           "Starts Win顺 when the user signs in to Windows (a task in the Task Scheduler). Not a line of the settings file."},
            Type::Bool);
        e.access = Access::AlwaysAsk;
        e.field = &State::autostart;
        add(std::move(e));
    }
    add(boolean({"Launcher/History", QT_TRANSLATE_NOOP("AiSettings", "记住搜索和打开过的项目"), "results", 2,
                    "Remembers what was opened: listed when nothing is typed, and ranked first among matches."},
        &Settings::recordHistory));
    add(boolean({"Launcher/RememberAdmin", QT_TRANSLATE_NOOP("AiSettings", "记住以管理员身份运行"), "results", 2,
                    "A program last run as administrator from Win顺 (Ctrl+Shift+Enter) runs so again on Enter, until it is "
                    "run with normal rights from its menu. Needs Launcher/History."},
        &Settings::rememberAdmin));
    add(boolean({"Launcher/QueryHistoryHover", QT_TRANSLATE_NOOP("AiSettings", "鼠标停在历史按钮上就展开"), "results", 2,
                    "Resting the pointer on the search box's history button opens the list of earlier searches; moving away "
                    "closes it, a click on the button keeps it. Needs Launcher/History. Off by default."},
        &Settings::queryHistoryHover));

    // ---- 外观 ----
    add(boolean({"Appearance/ScopeButton", QT_TRANSLATE_NOOP("AiSettings", "范围标签"), "appearance", -1,
                    "true: the launcher's scopes (全部, 文件, 内容) are one button showing the current one; a click or Tab goes to the next. "
                    "Off: the tabs side by side."},
        &Settings::scopeButton));
    add(boolean({"Appearance/OpenAnimation", QT_TRANSLATE_NOOP("AiSettings", "弹出动画"), "appearance", -1,
                    "true: the search box fades in rising a little from the taskbar's side, and the clipboard "
                    "dropping a little from where it opens; both fade out. "
                    "false: they appear and disappear at once. Never animated while Windows' animation effects are off."},
        &Settings::openAnimation));
    add(choice({"Appearance/SearchShadow", QT_TRANSLATE_NOOP("AiSettings", "搜索框阴影"), "appearance", -1,
                   "The shadow around the search box; the search panel and the other windows keep theirs. light: smaller and paler "
                   "(Windows 11 with round corners; elsewhere none). none: no shadow, and the search box square: "
                   "Windows rounds only the windows it shadows."},
        &Settings::searchShadow,
        {{u"standard"_s, u"standard shadow"_s, QT_TRANSLATE_NOOP("AiSettings", "标准")},
            {u"light"_s, u"light shadow"_s, QT_TRANSLATE_NOOP("AiSettings", "浅")},
            {u"none"_s, u"no shadow"_s, QT_TRANSLATE_NOOP("AiSettings", "无")}}));
    add(boolean({"Appearance/HoverTips", QT_TRANSLATE_NOOP("AiSettings", "悬停提示"), "appearance", -1,
                    "true: resting the mouse on an icon or button (subject to the chosen tip categories) shows a line saying what it is. "
                    "false: no non-essential tips; an \"i\" in the settings still shows its words, and a cut-off name still shows in full."},
        &Settings::hoverTips));
    {
        Entry& e = add(boolean({"Appearance/HoverTipsInterface", QT_TRANSLATE_NOOP("AiSettings", "悬停提示：界面与按钮"), "appearance", -1,
                                   "Show hover tips on UI chrome, toolbar buttons, type strip extensions, and shortcut key hints while Appearance/HoverTips is on. At least one of the three tip categories stays on."},
            &Settings::hoverTipsInterface));
        e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "显示哪些悬停提示");
    }
    {
        Entry& e = add(boolean({"Appearance/HoverTipsActions", QT_TRANSLATE_NOOP("AiSettings", "悬停提示：结果行操作"), "appearance", -1,
                                   "Show hover tips on search result and clipboard row action buttons and full timestamps while Appearance/HoverTips is on. At least one of the three tip categories stays on."},
            &Settings::hoverTipsActions));
        e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "显示哪些悬停提示");
    }
    {
        Entry& e = add(boolean({"Appearance/HoverTipsPaths", QT_TRANSLATE_NOOP("AiSettings", "悬停提示：路径与详情"), "appearance", -1,
                                   "Show full-path hover tips on folder menu items, and the path-and-dates tip over favorite and picture tiles, while Appearance/HoverTips is on (cut-off names always show). At least one of the three tip categories stays on."},
            &Settings::hoverTipsPaths));
        e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "显示哪些悬停提示");
    }
    add(boolean({"Appearance/RememberWindowSize", QT_TRANSLATE_NOOP("AiSettings", "记住辅助窗口大小"), "appearance", -1,
                    "true: the settings window, the screenshot plugin's settings and picture text search open at the size their user last "
                    "dragged them to, maximized if they were left so, the next run too. false: each run they open at their default size "
                    "(a size dragged out lasts while it runs) and what was saved is forgotten. "
                    "Either way a double click on such a window's edge gives it its default size."},
        &Settings::rememberWindowSize));
    add(choice({"Appearance/SettingsEdgeScroll", QT_TRANSLATE_NOOP("AiSettings", "设置页滚轮触边翻页"), "appearance", -1,
                   "Whether scrolling past the top or bottom of a Settings page switches to the previous or next tab/page, and how firm the trigger is."},
        &Settings::settingsEdgeScroll,
        {{u"off"_s, u"never switch pages by overscrolling"_s, QT_TRANSLATE_NOOP("AiSettings", "关闭")},
            {u"light"_s, u"switch after about 2 settled notches"_s, QT_TRANSLATE_NOOP("AiSettings", "轻快")},
            {u"standard"_s, u"switch after about 3 settled notches with a short dwell guard"_s, QT_TRANSLATE_NOOP("AiSettings", "标准")},
            {u"steady"_s, u"switch after about 5 settled notches with a longer dwell guard"_s, QT_TRANSLATE_NOOP("AiSettings", "稳重")}}));
    add(choice({"Appearance/Theme", QT_TRANSLATE_NOOP("AiSettings", "主题"), "appearance", -1, "Light or dark windows."},
        &Settings::theme,
        {{u"system"_s, u"follow Windows' light or dark mode"_s, QT_TRANSLATE_NOOP("AiSettings", "跟随系统")},
            {u"light"_s, u"light"_s, QT_TRANSLATE_NOOP("AiSettings", "浅色")},
            {u"dark"_s, u"dark"_s, QT_TRANSLATE_NOOP("AiSettings", "深色")}}));
    add(choice({"Appearance/Transparency", QT_TRANSLATE_NOOP("AiSettings", "透明效果"), "appearance", -1,
                   "Mica: the window background shows the desktop wallpaper's colour (Windows 11, with the drawing mode on graphics card). Machines with little memory start with it off."},
        &Settings::transparency,
        {{u"on"_s, u"on"_s, QT_TRANSLATE_NOOP("AiSettings", "开")}, {u"off"_s, u"off"_s, QT_TRANSLATE_NOOP("AiSettings", "关")}}));
    add(choice({"Appearance/Corners", QT_TRANSLATE_NOOP("AiSettings", "圆角"), "appearance", -1,
                   "Round corners (Windows 11's look; on Windows 10 only buttons, inputs and cards are rounded because window frames stay square) or square ones."},
        &Settings::corners,
        {{u"round"_s, u"round corners"_s, QT_TRANSLATE_NOOP("AiSettings", "圆角")},
            {u"square"_s, u"square corners"_s, QT_TRANSLATE_NOOP("AiSettings", "直角")}}));
    add(choice({"Appearance/UiStyle", QT_TRANSLATE_NOOP("AiSettings", "界面风格"), "appearance", -1,
                   "The look of every window: Windows 11's own, Win顺's brand colours, raised keys, or liquid glass with an Acrylic backdrop."},
        &Settings::uiStyle,
        {{u"fluent"_s, u"Windows 11's own look"_s, QT_TRANSLATE_NOOP("AiSettings", "精修原生")},
            {u"brand"_s, u"Win顺's brand colours"_s, QT_TRANSLATE_NOOP("AiSettings", "品牌色彩")},
            {u"tactile"_s, u"raised keys, light depth"_s, QT_TRANSLATE_NOOP("AiSettings", "轻拟物质感")},
            {u"liquid"_s, u"liquid glass, Acrylic backdrop, clear highlights"_s, QT_TRANSLATE_NOOP("AiSettings", "液态玻璃")}}));
    add(choice({"Appearance/SeasonalTheme", QT_TRANSLATE_NOOP("AiSettings", "节日装饰"), "appearance", -1,
                   "Subtle Christmas and Spring Festival search-bar mascot and festive logo overlays; auto enables them during holiday windows only."},
        &Settings::seasonalTheme,
        {{u"auto"_s, u"automatic during Christmas and Spring Festival"_s, QT_TRANSLATE_NOOP("AiSettings", "自动")},
            {u"off"_s, u"never show seasonal decorations"_s, QT_TRANSLATE_NOOP("AiSettings", "关闭")}}));
    add(boolean({"Appearance/SeasonalFullTheme", QT_TRANSLATE_NOOP("AiSettings", "完整节日主题"), "appearance", -1,
                    "Switch the full window palette to the warm Christmas or Spring Festival theme during active holiday windows, restoring the normal style afterward."},
        &Settings::seasonalFullTheme));
    add(integer({"Appearance/GlassTransparency", QT_TRANSLATE_NOOP("AiSettings", "透明程度"), "appearance", -1,
                    "Liquid glass transparency of the whole window, search row and status bar included. 50 is the theme default; higher reveals more background. Requires transparency on."},
        &Settings::glassTransparency, 0, 100));
    add(integer({"Appearance/GlassClarity", QT_TRANSLATE_NOOP("AiSettings", "卡片清晰度"), "appearance", -1,
                    "Liquid glass reading surface opacity. 50 is the theme default; higher makes cards more opaque."},
        &Settings::glassClarity, 0, 100));
    add(choice({"Appearance/UiSize", QT_TRANSLATE_NOOP("AiSettings", "界面大小"), "appearance", -1,
                   "Type and row heights of the search box, search panel, settings, clipboard and dialog bar (also Ctrl++/Ctrl+-/Ctrl+0). Dense: one small line per result."},
        &Settings::uiSize,
        {{u"dense"_s, u"one small line per result"_s, QT_TRANSLATE_NOOP("AiSettings", "密集")},
            {u"compact"_s, u"smaller type and rows"_s, QT_TRANSLATE_NOOP("AiSettings", "紧凑")},
            {u"standard"_s, u"the usual size"_s, QT_TRANSLATE_NOOP("AiSettings", "标准")},
            {u"roomy"_s, u"larger type and rows"_s, QT_TRANSLATE_NOOP("AiSettings", "宽松")}}));
    add(choice({"Appearance/TaskbarIcon", QT_TRANSLATE_NOOP("AiSettings", "任务栏图标"), "appearance", -1,
                   "The icon in the notification area and the taskbar search box: in Win顺's colours, or one colour that follows the taskbar's light or dark."},
        &Settings::taskbarIcon,
        {{u"color"_s, u"in colour"_s, QT_TRANSLATE_NOOP("AiSettings", "彩色")},
            {u"mono"_s, u"one colour, black or white as the taskbar is"_s, QT_TRANSLATE_NOOP("AiSettings", "单色")}}));
    add(choice({"Appearance/Language", QT_TRANSLATE_NOOP("AiSettings", "语言"), "appearance", -1, "The language Win顺 is shown in."},
        &Settings::language,
        {{u"system"_s, u"the language Windows is shown in"_s, QT_TRANSLATE_NOOP("AiSettings", "跟随系统")},
            {u"zh"_s, u"Simplified Chinese"_s, "简体中文"},
            {u"zh_TW"_s, u"Traditional Chinese (Taiwan)"_s, "繁體中文"},
            {u"en"_s, u"English"_s, "English"},
            {u"ru"_s, u"Russian"_s, "Русский"}}));

    // ---- 搜索范围 ----
    {
        // GitHub #52. Changing it prunes the index or reads whole disks again.
        Entry& e = add(choice({"Index/Scope", QT_TRANSLATE_NOOP("AiSettings", "索引哪些地方"), "scope", 0,
                                  "How much of the PC's disks the index holds. 'folders' indexes only Index/Folders, while the disks are walked (no index service, not as administrator: with either, the disks are read whole all the same; so too while the index service is installed and not disabled but not running for the moment); 'drives' every fixed disk whole. Changing it drops what is outside or reads the disks again, so every change asks the user."},
            &Settings::indexScope,
            {{u"auto"_s, u"only the chosen folders when there is no index service (not installed or disabled) and Win顺 runs without administrator rights, or when Index/Access is walk; else whole disks"_s, QT_TRANSLATE_NOOP("AiSettings", "自动")},
                {u"drives"_s, u"every fixed disk, whole"_s, QT_TRANSLATE_NOOP("AiSettings", "整个磁盘")},
                {u"folders"_s, u"only the folders in Index/Folders (whole disks in administrator mode, and while the index service is in use, or installed and not disabled)"_s, QT_TRANSLATE_NOOP("AiSettings", "只索引选中的文件夹")}}));
        e.access = Access::AlwaysAsk;
    }
    add(list({"Index/Folders", QT_TRANSLATE_NOOP("AiSettings", "索引的文件夹"), "scope", 0,
                 "The folders indexed when Index/Scope comes to folders (full paths on this PC's own disks like D:\\Work; a drive's root like E:\\ is that whole drive). Network folders go in 网络共享 instead. Never set, it is the account's known folders (desktop, documents, downloads and the like) as they are at each start, kept for good the first time only the chosen folders are indexed. Putting one in makes its files searchable, so that asks the user every time."},
        &Settings::indexFolders, ListKind::LocalFolders, Widens::Grow));
    add(integer({"Index/FolderVerifyHours", QT_TRANSLATE_NOOP("AiSettings", "定时核对"), "scope", 0,
                    "Hours between two walks of each chosen folder (Index/Folders), done once the user has been away from the PC for a while; a folder whose walk took long waits longer. 0: only when Win顺 starts."},
        &Settings::folderVerifyHours, 1, 24 * 7, QT_TRANSLATE_NOOP("AiSettings", "只在启动时"), "only when Win顺 starts"));
    add(boolean({"Index/FollowIndexedLinks", QT_TRANSLATE_NOOP("AiSettings", "自动收录指向已索引磁盘的目录链接"), "scope", 0,
                    "When on, directory junctions and symbolic links (mklink) pointing to folders on already-indexed disks are also indexed under their link paths (excluding system/hidden links, loops, whole-disk links, and tool folders). Off by default so files appear once at their real path; links to unindexed drives/volumes/shares and folders explicitly added to Index/Folders are still indexed."},
        &Settings::followIndexedLinks));
    add(list({"Index/ExcludedPaths", QT_TRANSLATE_NOOP("AiSettings", "不搜索的文件夹"), "scope", 0,
                 "Folders (full paths like D:\\Games) that are left out of the index: nothing in them is found. Taking one out makes its files searchable again, so that asks the user every time."},
        &Settings::excludedPaths, ListKind::Folders, Widens::Shrink));
    add(list({"Index/ExcludedNames", QT_TRANSLATE_NOOP("AiSettings", "跳过的文件夹名称"), "scope", 1,
                 "Folder names (like node_modules) that are skipped wherever they are. Taking one out makes what it holds searchable again, so that asks the user every time."},
        &Settings::excludedNames, ListKind::Names, Widens::Shrink));
    add(list({"Index/ExcludedTypes", QT_TRANSLATE_NOOP("AiSettings", "跳过的文件类型"), "scope", 1,
                 "File extensions (without dot, like bak) whose files never appear in search results, names or content; the files stay in the index, so it takes effect at once. Taking one out makes those files show again, so that asks the user every time."},
        &Settings::excludedTypes, ListKind::Extensions, Widens::Shrink));
    add(list({"Index/ExcludedFileNames", QT_TRANSLATE_NOOP("AiSettings", "跳过的文件名"), "scope", 1,
                 "File names whose files never appear in search results, names or content, with * and ? as wildcards, any case (like ~$*, the lock files Office and WPS leave next to an open document); folders are not affected, and the files stay in the index, so it takes effect at once. A name typed in the search box that is one of them shows those files all the same. Taking one out makes those files show again, so that asks the user every time."},
        &Settings::excludedFileNames, ListKind::FileNames, Widens::Shrink));
    add(recording({"Index/IncludeRemovableDrives", QT_TRANSLATE_NOOP("AiSettings", "包括 U 盘和移动硬盘"), "scope", 2,
                    "Also indexes USB sticks and external drives while they are plugged in. Turning it on makes their files searchable, so that asks the user."},
        &Settings::includeRemovableDrives));
    add(recording({"Index/SearchOwnData", QT_TRANSLATE_NOOP("AiSettings", "也搜索 Win顺 自己的数据文件夹"), "scope", 0,
                    "Also finds by name what is in Win顺's own data folder (clipboard pictures, logs, settings, the index). Its files are never searched by content. Turning it on makes those names searchable, so that asks the user."},
        &Settings::searchOwnData));
    add(boolean({"Index/RescanOnStartup", QT_TRANSLATE_NOOP("AiSettings", "启动时检查文件变化"), "scope", 2,
                    "Checks for files changed while Win顺 was not running, each time it starts."},
        &Settings::rescanOnStartup));
    {
        Entry& e = add(choice({"Index/Access", QT_TRANSLATE_NOOP("AiSettings", "索引方式"), "scope", 2,
                                  "How the index reads NTFS drives. 'direct' (administrator mode) restarts Win顺 with other rights and so is set by the user in the settings window only."},
            &Settings::indexAccess,
            {{u"auto"_s, u"directly when running as administrator, else through the index service, else by walking the folders"_s, QT_TRANSLATE_NOOP("AiSettings", "自动")},
                {u"service"_s, u"through the index service (WinShunService.exe)"_s, QT_TRANSLATE_NOOP("AiSettings", "索引服务")},
                {u"walk"_s, u"by walking the folders (slow, no service)"_s, QT_TRANSLATE_NOOP("AiSettings", "遍历文件夹")},
                {u"direct"_s, u"administrator mode (Win顺 runs as administrator): only the user can switch to or from it"_s, QT_TRANSLATE_NOOP("AiSettings", "管理员直读")}}));
        e.access = Access::AlwaysAsk;
        e.check = [](const State& s, const QString& value, const Env& env) -> QString {
            if (value == s.settings.indexAccess)
                return {}; // so already
            // Win顺 started with administrator rights restarts itself without
            // them when the mode is not direct, and the answer to this call
            // would never arrive.
            if (env.isElevated && env.isElevated())
                return u"Win顺 is running with administrator rights just now, and changing how the index reads the drives would restart it: the user changes it in 设置 → 搜索范围 → 磁盘 → 索引方式."_s;
            // Crossing the line to or from administrator mode restarts Win顺
            // (UAC asks), and the answer to this call would never arrive.
            if (value == u"direct" || s.settings.indexAccess == u"direct") {
                QString why = u"Changing to or from 'direct' (administrator mode) restarts Win顺 with other rights, which AI cannot do; the user sets it in 设置 → 搜索范围 → 磁盘 → 索引方式."_s;
                if (value == u"direct" && env.isAdministrator && !env.isAdministrator())
                    why += u" It also needs an administrator account, which this one is not."_s;
                return why;
            }
            return {};
        };
    }

    // ---- 结果列表 ----
    add(choice({"Results/Sort", QT_TRANSLATE_NOOP("AiSettings", "排序"), "results", 0,
                   "How 文件 and 文件夹 order what they find."},
        &Settings::sort,
        {{u"match"_s, u"best match first"_s, QT_TRANSLATE_NOOP("AiSettings", "最匹配的在前")},
            {u"newest"_s, u"most recently written first"_s, QT_TRANSLATE_NOOP("AiSettings", "最新的在前")},
            {u"oldest"_s, u"oldest first"_s, QT_TRANSLATE_NOOP("AiSettings", "最旧的在前")},
            {u"name"_s, u"by file name, A to Z"_s, QT_TRANSLATE_NOOP("AiSettings", "按名称")},
            {u"folder"_s, u"by the folder each is in, A to Z"_s, QT_TRANSLATE_NOOP("AiSettings", "按所在文件夹")},
            {u"type"_s, u"by file type (extension), then name"_s, QT_TRANSLATE_NOOP("AiSettings", "按类型")},
            {u"largest"_s, u"largest files first"_s, QT_TRANSLATE_NOOP("AiSettings", "大的在前")},
            {u"smallest"_s, u"smallest files first"_s, QT_TRANSLATE_NOOP("AiSettings", "小的在前")},
            {u"opened"_s, u"most opened from WinShun first (by count), the rest best match"_s, QT_TRANSLATE_NOOP("AiSettings", "打开最多的在前")}}));
    add(choice({"Results/KindOrder", QT_TRANSLATE_NOOP("AiSettings", "文件和文件夹的顺序"), "results", 0,
                   "Which of files and folders 全部 and 文件 list first, or both as one list."},
        &Settings::kindOrder,
        {{u"files"_s, u"the files found, then the folders"_s, QT_TRANSLATE_NOOP("AiSettings", "文件在前")},
            {u"folders"_s, u"the folders found, then the files"_s, QT_TRANSLATE_NOOP("AiSettings", "文件夹在前")},
            {u"mixed"_s, u"files and folders together, each where the chosen order puts it"_s,
                QT_TRANSLATE_NOOP("AiSettings", "混合")}}));
    add(list({"Results/PreferredTypes", QT_TRANSLATE_NOOP("AiSettings", "优先显示的文件类型"), "results", 0,
                 "File extensions (without dot, like exe) listed before others that match about as well; the first among those named just what was typed."},
        &Settings::preferredTypes, ListKind::Extensions));
    add(list({"Results/PreferredFolders", QT_TRANSLATE_NOOP("AiSettings", "优先显示的文件夹"), "results", 0,
                 "Folders (full paths like D:\\Work, subfolders included) whose files and folders are listed before those found elsewhere, when ordered best match first. Only a name that is exactly what was typed goes before them."},
        &Settings::preferredFolders, ListKind::Folders));
    add(choice({"Results/StartList", QT_TRANSLATE_NOOP("AiSettings", "不输入时显示"), "results", 1,
                   "What the search box lists while nothing is typed."},
        &Settings::startList,
        {{u"opened"_s, u"what was opened last"_s, QT_TRANSLATE_NOOP("AiSettings", "最近打开")},
            {u"modified"_s, u"the files written last"_s, QT_TRANSLATE_NOOP("AiSettings", "最近修改")},
            {u"none"_s, u"no recent items (favorites follow their own setting)"_s,
                QT_TRANSLATE_NOOP("AiSettings", "不显示最近项目")}}));
    add(list({"Results/NewestFolders", QT_TRANSLATE_NOOP("AiSettings", "最近修改只看这些文件夹"), "results", 1,
                 "With StartList modified: folders (full paths like D:\\Work, subfolders included) whose files alone are listed. Empty: files from anywhere."},
        &Settings::newestFolders, ListKind::Folders));
    add(integer({"Results/RecentItems", QT_TRANSLATE_NOOP("AiSettings", "最近打开的数量"), "results", 1,
                    "How many recently opened items are listed before typing."},
        &Settings::recentItems, 1, 200));
    add(choice({"Results/HomeApps", QT_TRANSLATE_NOOP("AiSettings", "任务栏搜索框里的常用应用"), "results", 1,
                   "The row of app icons over the recent items in the search box opened from the taskbar, while nothing is typed."},
        &Settings::homeApps,
        {{u"frequent"_s, u"the apps opened most"_s, QT_TRANSLATE_NOOP("AiSettings", "打开最多的")},
            {u"favorites"_s, u"the user's favorite apps, in the favorites' order"_s, QT_TRANSLATE_NOOP("AiSettings", "收藏的应用")},
            {u"none"_s, u"no row of apps"_s, QT_TRANSLATE_NOOP("AiSettings", "不显示常用应用")}}));
    add(boolean({"Results/FavoritesOnStart",QT_TRANSLATE_NOOP("AiSettings", "不输入时显示收藏"), "results", 1,
                    "Show favorites before typing. Turning this off keeps their names and keywords searchable."},
        &Settings::favoritesOnStart));
    add(choice({"Results/FavoriteStyle", QT_TRANSLATE_NOOP("AiSettings", "收藏的样式"), "results", 1,
                   "How favorites appear before typing: list rows, icon tiles with names, or compact icon-only tiles whose names show on hover. Held a moment and dragged, a tile moves to another place in the favorites' order."},
        &Settings::favoriteStyle,
        {{u"list"_s, u"rows like the rest"_s, QT_TRANSLATE_NOOP("AiSettings", "列表")},
            {u"tiles"_s, u"grid of icons with their names under them"_s, QT_TRANSLATE_NOOP("AiSettings", "图标")},
            {u"icons"_s, u"compact grid of icons without permanent names; hover shows the name"_s, QT_TRANSLATE_NOOP("AiSettings", "仅图标")}}));
    add(integer({"Results/FavoriteTileLines", QT_TRANSLATE_NOOP("AiSettings", "收藏图标最多显示行数"), "results", 1,
                    "With the favorites as icons, how many lines of them show at once; the rest scroll by the wheel. Fewer where the screen has no room."},
        &Settings::favoriteTileLines, 1, 10));
    add(boolean({"Results/DoubleClickToOpen", QT_TRANSLATE_NOOP("AiSettings", "双击打开结果"), "results", 2,
                    "A click on a result only selects it; a double click (or Enter) opens it. Off: a click opens it."},
        &Settings::doubleClickToOpen));
    add(boolean({"Results/ClickPreviews", QT_TRANSLATE_NOOP("AiSettings", "单击预览"), "results", 2,
                    "With Results/DoubleClickToOpen on: a click on a result also shows its preview (as a middle click does); a double click or Enter still opens it."},
        &Settings::clickPreviews));
    add(boolean({"Results/DefaultSystemMenu", QT_TRANSLATE_NOOP("AiSettings", "默认使用系统右键菜单"), "results", 1,
                    "Right-clicking a file or folder opens the Windows shell context menu directly, and Shift+right-click opens WinShun's menu; rows without a shell menu (apps, plugins) still open WinShun's menu."},
        &Settings::defaultSystemMenu));
    add(boolean({"Results/TabEntersFavoriteFolder", QT_TRANSLATE_NOOP("AiSettings", "Tab 进入收藏文件夹"), "results", 1,
                    "In All, Tab browses a favorite folder the list selected by itself (such as the first row). Off by default: Tab switches search scopes there. A folder the user moved to with the arrow keys or clicked is always browsed by Tab, Ctrl+Backspace goes back. Shift+Tab and plugin/web completion keep their usual behavior."},
        &Settings::tabEntersFavoriteFolder));
    add(boolean({"Results/SearchApps", QT_TRANSLATE_NOOP("AiSettings", "搜索应用"), "results", 1,
                    "All also finds apps (Start menu programs, Store apps). Off: All finds files, folders and content only."},
        &Settings::searchApps));
    add(boolean({"Results/SearchWindows", QT_TRANSLATE_NOOP("AiSettings", "列出已打开的窗口"), "results", 1,
                    "All also lists open windows whose program or title matches (marked Open; Enter switches to the window). A window "
                    "found by its program's name comes first, one found only by its title after the apps. Off: no window rows. "
                    "Needs Results/SearchApps."},
        &Settings::searchWindows));
    add(boolean({"Results/SearchSystem", QT_TRANSLATE_NOOP("AiSettings", "搜索系统设置"), "results", 1,
                    "All also finds Windows settings pages, Control Panel items and system switches (\"关蓝牙\", \"音量 30\"). Off: All finds files, folders and content only."},
        &Settings::searchSystem));
    add(boolean({"Results/MatchChineseVariants", QT_TRANSLATE_NOOP("AiSettings", "简繁体互认"), "results", 1,
                    "Match simplified and traditional Chinese characters in names. Quoted words and file contents stay literal."},
        &Settings::matchChineseVariants));
    add(boolean({"Results/RegexMode", QT_TRANSLATE_NOOP("AiSettings", "正则模式"), "results", 1,
                    "Every word typed is a regular expression: on names in All and Files, on the text of files in Content (Ctrl+R in the search box toggles it). A single word can be one with regex: before it either way."},
        &Settings::regexMode));
    add(choice({"Results/FuzzyMode", QT_TRANSLATE_NOOP("AiSettings", "模糊匹配（FZF）"), "results", 1,
                    "Independent FZF subsequence matching (e.g. nsrch -> NameSearch.cpp, vcode -> Visual Studio Code). Off: deterministic search only (explicit fz:/fuzzy: still works). Fallback: normal search stays untouched and falls back to FZF (>=3 chars) on 0 hits, plus word-boundary FZF for apps. On: always includes FZF (>=3 chars) ranked strictly below normal hits."},
        &Settings::fuzzyMode,
        {{u"off"_s, u"deterministic search only; explicit fz:/fuzzy: prefix still works"_s,
             QT_TRANSLATE_NOOP("AiSettings", "关闭")},
            {u"fallback"_s, u"only fall back to FZF when normal search finds nothing (and word-boundary FZF for apps)"_s,
                QT_TRANSLATE_NOOP("AiSettings", "无结果时")},
            {u"on"_s, u"always include FZF matches ranked strictly below normal matches"_s,
                QT_TRANSLATE_NOOP("AiSettings", "始终开启")}}));
    add(boolean({"Results/ShowModified", QT_TRANSLATE_NOOP("AiSettings", "显示修改日期"), "results", 1,
                    "Each result says when the file was last written."},
        &Settings::showModified));
    add(boolean({"Results/ShowModifiedTime", QT_TRANSLATE_NOOP("AiSettings", "较早的日期也显示时间"), "results", 1,
                    "Include the local modification time on older dates in result rows."},
        &Settings::showModifiedTime));
    add(boolean({"Results/ShowFileSize", QT_TRANSLATE_NOOP("AiSettings", "显示文件大小"), "results", 1,
                    "Show file sizes in compact search results alongside the modification date when enabled. "
                    "Off by default; size sorting always shows sizes. Folders and unknown sizes stay blank."},
        &Settings::showFileSize));
    add(boolean({"Results/LiveRefresh", QT_TRANSLATE_NOOP("AiSettings", "窗口开着时自动刷新结果"), "results", 1,
                    "While the search window is open, the list searches again by itself when files are added, renamed, "
                    "removed or rewritten (once a second at most; the selected row stays). Not the 内容 tab, apps or a "
                    "plugin's command list. On by default. Off: the list shows what was found when it was last searched, "
                    "until the window is opened again or the words change."},
        &Settings::liveRefresh));
    add(boolean({"Results/TypeCounts", QT_TRANSLATE_NOOP("AiSettings", "类型标签显示数量"), "results", 3,
                    "Each file type chip under the search box in Files says how many of the typed query's matches are "
                    "of that type. On by default."},
        &Settings::typeCounts));
    add(boolean({"Results/TypeKeywordSpace", QT_TRANSLATE_NOOP("AiSettings", "搜索前缀后按空格直接筛选"), "results", 3,
                    "Typing a space right after a file type's or a quick filter's search prefix, as the first word in the "
                    "search box, puts its colon in (\"doc\" then space becomes \"doc: \") and so narrows the search to it; "
                    "a second space takes the colon back. Off by default: a word that happens to be a prefix stays a word."},
        &Settings::typeKeywordSpace));
    add(boolean({"Results/Thumbnails", QT_TRANSLATE_NOOP("AiSettings", "显示图片缩略图"), "results", 1,
                    "A picture, video or PDF shows its thumbnail as its icon."},
        &Settings::thumbnails));
    add(list({"Results/RowActions", QT_TRANSLATE_NOOP("AiSettings", "结果行按钮"), "results", 1,
                 "The buttons at the right end of a result's row, in the order they show, left to right: admin (run as "
                 "administrator), reveal (open location), terminal, copy (the file), copyPath, delete (clicked twice, to "
                 "the Recycle Bin), preview, copyName, favorite (add to or remove from the favorites), rename (rename "
                 "in place, or set an alias on an app), properties (Windows Properties sheet). The first six "
                 "are the default. A button shows only on rows it applies to; one left out is still in the right-click "
                 "menu. An empty list: no buttons."},
        &Settings::rowActions, ListKind::RowActions));
    add(choice({"Results/PreviewWith", QT_TRANSLATE_NOOP("AiSettings", "预览文件"), "results", 1,
                   "Which viewer the result preview uses."},
        &Settings::previewWith,
        {{u"auto"_s, u"QuickLook or Seer when one runs in the background, else Win顺's own preview"_s, QT_TRANSLATE_NOOP("AiSettings", "自动")},
            {u"builtin"_s, u"always Win顺's own preview"_s, QT_TRANSLATE_NOOP("AiSettings", "内置预览")}}));
    {
        Entry e = base({"Results/PreviewHotkey", QT_TRANSLATE_NOOP("AiSettings", "预览快捷键"), "results", 1,
            "Local shortcut to toggle a result's preview. Space, a function key, or an unused Ctrl/Alt chord; empty disables it. Shift+Space still types a space."}, Type::Text);
        e.field = &Settings::previewHotkey;
        e.check = [](const State& s, const QString& value, const Env&) {
            if (value.isEmpty())
                return QString();
            if (s.settings.fileHotkeyTaken(previewkeys::normalized(value)))
                return u"This shortcut is already used for a file action."_s;
            if (!previewkeys::allowed(value))
                return u"Use Space, a function key or an unused Ctrl/Alt chord; navigation and editing shortcuts are reserved."_s;
            if (previewkeys::usedGlobally(value, s.settings.activeGlobalHotkeys()))
                return u"This shortcut is already used by a global action."_s;
            return QString();
        };
        e.after = [](State& s) {
            if (!s.settings.previewHotkey.isEmpty())
                s.settings.previewHotkey = previewkeys::normalized(s.settings.previewHotkey);
        };
        add(std::move(e));
    }
    for (const bool reveal : {false, true}) {
        Entry e = base({reveal ? "Results/RevealHotkey" : "Results/OpenHotkey",
            reveal ? QT_TRANSLATE_NOOP("AiSettings", "打开所在位置的备用键") : QT_TRANSLATE_NOOP("AiSettings", "打开结果的备用键"), "results", 2,
            reveal ? "An extra shortcut to show a result in its folder in the launcher only. Ctrl+Enter still works. Empty disables the extra key."
                   : "A second local shortcut that opens the selected result as Enter does. A function key or an unused Ctrl/Alt chord; never Space; empty (the default) for none."}, Type::Text);
        const auto field = reveal ? &Settings::revealHotkey : &Settings::openHotkey;
        const auto normalize = reveal ? previewkeys::normalizedReveal : previewkeys::normalizedOpen;
        e.field = field;
        e.check = [field, normalize](const State& s, const QString& value, const Env&) {
            if (value.isEmpty())
                return QString();
            const QString normal = normalize(value);
            if (normal.isEmpty())
                return u"Use a function key or an unused Ctrl/Alt chord; Space, navigation and editing shortcuts are reserved."_s;
            if (previewkeys::usedGlobally(value, s.settings.activeGlobalHotkeys()))
                return u"This shortcut is already used by a global action."_s;
            if (normal == s.settings.previewHotkey)
                return u"This shortcut is the preview's."_s;
            if ((field != &Settings::openHotkey && normal == s.settings.openHotkey)
                || s.settings.fileHotkeyTaken(normal, &(s.settings.*field)))
                return u"This shortcut is already used for a file action."_s;
            return QString();
        };
        e.after = [field, normalize](State& s) { s.settings.*field = normalize(s.settings.*field); };
        add(std::move(e));
    }
    add(choice({"Results/Terminal", QT_TRANSLATE_NOOP("AiSettings", "在终端中打开"), "results", 2,
                   "Which terminal a result's 在终端中打开 starts in its folder. One not installed opens the command prompt."},
        &Settings::terminal,
        {{u"cmd"_s, u"Command Prompt"_s, QT_TRANSLATE_NOOP("AiSettings", "命令提示符")},
            {u"powershell"_s, u"Windows PowerShell"_s, QT_TRANSLATE_NOOP("AiSettings", "Windows PowerShell")},
            {u"pwsh"_s, u"PowerShell 7"_s, QT_TRANSLATE_NOOP("AiSettings", "PowerShell 7")},
            {u"wt"_s, u"Windows Terminal with its default profile"_s, QT_TRANSLATE_NOOP("AiSettings", "Windows 终端（默认配置）")},
            {u"gitbash"_s, u"Git Bash"_s, QT_TRANSLATE_NOOP("AiSettings", "Git Bash")},
            {u"wsl"_s, u"WSL, the default Linux distribution"_s, QT_TRANSLATE_NOOP("AiSettings", "WSL")},
            {u"custom"_s, u"Results/TerminalCommand, run in the folder; {query} is the folder"_s, QT_TRANSLATE_NOOP("AiSettings", "自定义命令")}}));
    {
        Entry e = base({"Results/TerminalCommand", QT_TRANSLATE_NOOP("AiSettings", "自定义终端命令"), "results", 2,
            "The command line Results/Terminal custom runs in the folder, {query} for the folder (quoted as one argument), e.g. C:\\msys64\\msys2_shell.cmd -ucrt64 -here."}, Type::Text);
        e.field = &Settings::terminalCommand;
        add(std::move(e));
    }
    add(boolean({"Launcher/SearchLogo", QT_TRANSLATE_NOOP("AiSettings", "搜索框显示 Logo"), "results", 2,
                    "The Logo at the left end of the search box, the clipboard's and the bar by file dialogs too. Off: plainer boxes; drag it by the small bar at its top, open the settings with Ctrl+, or the tray icon, and a pinned box shows a pin at its right end."},
        &Settings::searchLogo));
    add(integer({"Launcher/ClearAfterMinutes", QT_TRANSLATE_NOOP("AiSettings", "重新打开时清空搜索"), "results", 2,
                    "Minutes the search box stays closed before the next opening starts over with nothing typed and the scope set to 全部: "
                    "-1 keeps the last words selected, 0 clears on every opening, and 1..1440 clears after being closed at least that many minutes. "
                    "The settings window offers never, 1, 5, 10, 30 minutes and every opening."},
        &Settings::clearAfterMinutes, 1, 1440,
        QT_TRANSLATE_NOOP("AiSettings", "每次打开"), "every opening",
        QT_TRANSLATE_NOOP("AiSettings", "不清空"), "never"));
    add(choice({"Launcher/OpenMode", QT_TRANSLATE_NOOP("AiSettings", "默认打开形态"), "results", 2,
                   "How the launcher opens by default: small search box, search panel, or full-screen search panel."},
        &Settings::openMode,
        {{u"box"_s, u"small search box"_s, QT_TRANSLATE_NOOP("AiSettings", "小搜索框")},
            {u"panel"_s, u"search panel"_s, QT_TRANSLATE_NOOP("AiSettings", "搜索面板")},
            {u"fullscreen"_s, u"full-screen search panel"_s, QT_TRANSLATE_NOOP("AiSettings", "全屏面板")}}));
    add(boolean({"Launcher/AutoPanelForContent", QT_TRANSLATE_NOOP("AiSettings", "内容与文件夹搜索自动展开面板"), "results", 2,
                    "Automatically open the full search panel for Explorer folder search or when switching to the 内容 tab from the small box."},
        &Settings::autoPanelForContent));
    add(boolean({"Launcher/ReopenWhereLeft", QT_TRANSLATE_NOOP("AiSettings", "回到上次的位置"), "results", 2,
                    "When the search box opens again with the same words, the row it was left on is selected and the list is as far down as it was, instead of starting on the first row."},
        &Settings::reopenWhereLeft));
    add(boolean({"Launcher/KeepPinned", QT_TRANSLATE_NOOP("AiSettings", "钉住搜索框"), "results", 2,
                    "The search box is pinned from the start, as after Ctrl+T: it stays up when a result is opened or another window is clicked, and closes on Esc. Ctrl+T still unpins it until WinShun starts again."},
        &Settings::keepPinned));
    add(boolean({"Launcher/PinnedCloses", QT_TRANSLATE_NOOP("AiSettings", "打开后收起"), "results", 2,
                    "Only with Launcher/KeepPinned on: another window clicked still leaves the search box where it is, but it closes once something is opened from it. In the settings window this is the third choice of 钉住搜索框, 打开后收起."},
        &Settings::pinnedCloses));
    add(boolean({"Launcher/PinnedOnTop", QT_TRANSLATE_NOOP("AiSettings", "钉住时在最前"), "results", 2,
                    "Pinned (Ctrl+T), the search box stays over every other window, except what is opened from it (a file, a program), which comes up in front. Off: another window clicked covers it like any window, and the shortcut brings it back to the front."},
        &Settings::pinnedOnTop));
    add(boolean({"Launcher/EnglishOnOpen", QT_TRANSLATE_NOOP("AiSettings", "打开时切换为英文输入"), "results", 2,
                    "Each time the search box opens, a Chinese input method there goes into its English mode, so letters and pinyin initials go straight into the search. Switching back in the box is kept for that opening; on closing it is put back as it was. A few input methods ignore the switch; pinyin typed in Chinese mode is searched while it is still being composed, so it is not needed for that."},
        &Settings::englishOnOpen));
    add(integer({"Launcher/ClipboardFill", QT_TRANSLATE_NOOP("AiSettings", "打开时填入刚复制的文字"), "results", 2,
                    "Seconds: one line of text copied in another program at most that long before the search box is opened "
                    "becomes its words, all selected so typing replaces them. 0: never. The settings window offers 3, 5 and 10."},
        &Settings::clipboardFillSeconds, 1, 60, QT_TRANSLATE_NOOP("AiSettings", "关闭"), "never"));
    add(choice({"Results/NumberKeys", QT_TRANSLATE_NOOP("AiSettings", "用数字键直接打开"), "results", 2,
                   "Which modifier with 1…9 opens the nth result."},
        &Settings::numberKeys,
        {{u"ctrl"_s, u"Ctrl+1…9"_s, "Ctrl+1…9"}, {u"alt"_s, u"Alt+1…9"_s, "Alt+1…9"},
            {u"off"_s, u"none"_s, QT_TRANSLATE_NOOP("AiSettings", "不用")}}));
    add(choice({"Results/NumberHints", QT_TRANSLATE_NOOP("AiSettings", "序号提示"), "results", 2,
                   "When the row shortcut hints show in the search box, clipboard, and dialog bar: 1…9 when number keys "
                   "are on, or passive letter previews when number keys are off and 字母直达 is on."},
        &Settings::numberHints,
        {{u"held"_s, u"while the modifier key is held"_s, QT_TRANSLATE_NOOP("AiSettings", "按住修饰键时")},
            {u"always"_s, u"always"_s, QT_TRANSLATE_NOOP("AiSettings", "一直显示")},
            {u"off"_s, u"never"_s, QT_TRANSLATE_NOOP("AiSettings", "不显示")}}));
    add(boolean({"Results/LetterJump", QT_TRANSLATE_NOOP("AiSettings", "字母直达"), "results", 2,
                    "Tapping a key by itself (Results/LetterJumpKey) puts a letter on every row in view of the search box "
                    "and the clipboard; the letter opens (pastes) its row. In the search box Shift+letter picks the row and "
                    "puts letters on its buttons (open location, terminal, copy, copy path, delete twice); in the clipboard "
                    "it pastes as plain text. The tap again or Esc leaves. The letters and their order are chosen in the "
                    "settings window."},
        &Settings::letterJump));
    add(choice({"Results/LetterJumpKey", QT_TRANSLATE_NOOP("AiSettings", "字母直达用的键"), "results", 2,
                   "The key tapped by itself for 字母直达: the number keys' modifier (Ctrl when they are off), or Ctrl, Alt or "
                   "Shift. Shift also switches a Chinese input method in the search box."},
        &Settings::letterJumpKey,
        {{u"auto"_s, u"same as the number keys"_s, QT_TRANSLATE_NOOP("AiSettings", "跟数字键一样")},
            {u"ctrl"_s, u"Ctrl"_s, "Ctrl"}, {u"alt"_s, u"Alt"_s, "Alt"}, {u"shift"_s, u"Shift"_s, "Shift"}}));
    add(boolean({"Results/LetterJumpLauncherOnOpen", QT_TRANSLATE_NOOP("AiSettings", "启动器打开即直达"), "results", 2,
                    "With 字母直达 on: the search box, opened with nothing typed, shows the letters at once, as if the key "
                    "had been tapped; a letter opens its row and Esc closes. To type words, tap the key first."},
        &Settings::letterJumpLauncherOnOpen));
    add(boolean({"Results/LetterJumpClipboardOnOpen", QT_TRANSLATE_NOOP("AiSettings", "剪贴板打开即直达"), "results", 2,
                    "With 字母直达 on: the clipboard opens with the letters showing; a letter pastes its entry and Esc "
                    "closes. To search, tap the key first."},
        &Settings::letterJumpClipboardOnOpen));
    add(boolean({"Results/LetterJumpDialogBarOnOpen", QT_TRANSLATE_NOOP("AiSettings", "对话框搜索栏进入即直达"), "results", 2,
                    "With 字母直达 on: going into the search bar under an Open or Save dialog with the double tap shows the "
                    "letters at once; a letter takes the dialog to its row. A click into the bar types as ever."},
        &Settings::letterJumpDialogBarOnOpen));
    add(integer({"Results/LetterJumpOnOpenDelayMs", QT_TRANSLATE_NOOP("AiSettings", "自动直达延迟（毫秒）"), "results", 2,
                    "Milliseconds after the panel becomes visible before entering letter jump automatically. Shared by the "
                    "launcher, clipboard and dialog bar. 0: immediate; 1000: one second. Range: 0..5000. Typing or "
                    "clicking during the wait keeps that opening a search."},
        &Settings::letterJumpOnOpenDelayMs, 0, 5000));

    // ---- 搜索范围 › 文件内容 ----
    add(recording({"Content/Enabled", QT_TRANSLATE_NOOP("AiSettings", "文件内容搜索"), "content", 4,
                    "Searching inside files: the 内容 tab. Off: names only, and no file is read for its text. Turning it on lets the contents of files be searched (also by AI), so that asks the user."},
        &Settings::contentSearch));
    add(recording({"Content/Documents", QT_TRANSLATE_NOOP("AiSettings", "搜索文档"), "content", 4,
                    "Adds all supported document formats to content search and indexing. Extensions explicitly listed in Content/Extensions still apply when off. Turning it on makes document text searchable, so that asks the user."},
        &Settings::contentDocuments));
    add(list({"Content/Extensions", QT_TRANSLATE_NOOP("AiSettings", "搜索这些文件类型"), "content", 4,
                 "Extensions to search and index, including individual document formats (e.g. txt, docx, xlsx). To select just some document formats, turn off Content/Documents."},
        &Settings::contentExtensions, ListKind::ContentExtensions));
    add(recording({"Content/IncludeSystemFolders", QT_TRANSLATE_NOOP("AiSettings", "也搜索系统和程序文件夹"), "content", 4,
                    "Content search also looks in system, program and tool folders (node_modules, .git…): slower and noisier. Turning it on asks the user."},
        &Settings::contentInLowPriority));
    add(boolean({"Content/Index", QT_TRANSLATE_NOOP("AiSettings", "建立内容索引"), "content", 4,
                    "Builds an index of the files' texts for faster content search. Reading every file takes minutes the first time and some disk space."},
        &Settings::contentIndex));
    {
        Entry& e = add(boolean({"Content/IndexPaused", QT_TRANSLATE_NOOP("AiSettings", "暂停建立内容索引"), "content", 4,
                                   "Holds the content index: no file is read for it until this is off again, across restarts too; what it holds is kept and searched, and reading goes on from there. For a laptop running hot. Only while Content/Index is on (off clears it)."},
            &Settings::contentIndexPaused));
        e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "建立内容索引"); // its 暂停 / 继续 under that row
    }
    add(boolean({"Content/IndexWhenIdle", QT_TRANSLATE_NOOP("AiSettings", "只在电脑空闲时建立索引"), "content", 4,
                    "The content index reads large batches of files (the first build, a folder copied in) only once nobody has used the computer for 5 minutes, on mains power with nothing full screen, and stops when someone does: what was read stays, the rest waits for the next idle time. A few files saved meanwhile are read at once as ever. For a laptop running hot."},
        &Settings::contentIndexWhenIdle));
    add(sizeMB({"Content/MaxFileSizeMB", QT_TRANSLATE_NOOP("AiSettings", "文本和日志的大小上限"), "content", 4,
                   "Plain text and log files larger than this are not searched, in MB (1 KB is 0.001)."},
        ContentSizeLimits::Text));
    add(sizeMB({"Content/MaxCodeFileSizeMB", QT_TRANSLATE_NOOP("AiSettings", "源代码的大小上限"), "content", 4,
                   "Source code files larger than this are not searched, in MB."},
        ContentSizeLimits::Code));
    add(sizeMB({"Content/MaxDataFileSizeMB", QT_TRANSLATE_NOOP("AiSettings", "数据和网页的大小上限"), "content", 4,
                   "Data files and web pages larger than this are not searched, in MB."},
        ContentSizeLimits::Data));
    add(sizeMB({"Content/MaxDocumentFileSizeMB", QT_TRANSLATE_NOOP("AiSettings", "文档的大小上限"), "content", 4,
                   "Word, Excel, PowerPoint and PDF files larger than this are not searched, in MB."},
        ContentSizeLimits::Document));

    // ---- 网页搜索 ----
    add(boolean({"WebSearch/Suggestions", QT_TRANSLATE_NOOP("AiSettings", "网页搜索建议"), "web", -1,
                    "Shows a site's search suggestions under a keyword's search; only the words typed after the keyword go out, to that site."},
        &Settings::webSuggestions));
    add(boolean({"WebSearch/Fallback", QT_TRANSLATE_NOOP("AiSettings", "没有结果时用网页搜索"), "web", -1,
                    "When nothing on this PC matches what was typed in 全部, lists a row that searches the first site of the web search list for it."},
        &Settings::webFallback));
    {
        Entry e = base({"WebSearch/Shortcuts", QT_TRANSLATE_NOOP("AiSettings", "网页搜索关键词"), "web", -1,
                           "Keywords that open or search a web page from the search box: 'gh' opens GitHub, 'gh WinShun' searches it. Change with add ({keyword, name?, url, home?}; url is an http(s) address, %s where the searched words go) or remove (keywords). A keyword another shortcut or a favorite has is refused."},
            Type::WebShortcuts);
        e.access = Access::AlwaysAsk;
        e.field = &Settings::webShortcuts;
        add(std::move(e));
    }

    // ---- 剪贴板 ----
    add(recording({"Clipboard/Enabled", QT_TRANSLATE_NOOP("AiSettings", "记录剪贴板历史"), "clipboard", 0,
                    "Keeps a history of what is copied (the Win+V page). Turning it on starts recording what the user copies, so that asks the user."},
        &Settings::clipboard));
    add(recording({"Clipboard/Images", QT_TRANSLATE_NOOP("AiSettings", "记录图片"), "clipboard", 0,
                    "The clipboard history keeps copied pictures too (independent of Win顺 screenshots when the screenshot plugin is on). Turning it on starts recording them, so that asks the user."},
        &Settings::clipboardImages));
    add(recording({"Clipboard/PrivateWindows", QT_TRANSLATE_NOOP("AiSettings", "记录浏览器无痕窗口里的复制"), "clipboard", 0,
                    "The clipboard history keeps what is copied in a browser's private window too (InPrivate, incognito; not Firefox's, whose private copies cannot be told from passwords). Passwords copied from the browser's password manager or a password program stay out. Turning it on starts recording them, so that asks the user."},
        &Settings::clipboardPrivateWindows));
    add(boolean({"Clipboard/CopySound", QT_TRANSLATE_NOOP("AiSettings", "复制提示音"), "clipboard", 0,
                    "A soft sound as something is copied and taken into the clipboard history, so the user hears that the copy worked. Windows' system sounds volume sets how loud."},
        &Settings::clipboardCopySound));
    add(choice({"Clipboard/Screenshots", QT_TRANSLATE_NOOP("AiSettings", "记录截图"), "clipboard", 0,
                   "Which Win顺 screenshots (from the winshun.capture plugin) are recorded in the clipboard history (and screenshot history). Independent of Clipboard/Images. Recording more than before asks the user."},
        &Settings::clipboardScreenshots,
        {{u"all"_s, u"copied, pinned and saved screenshots are all recorded"_s, QT_TRANSLATE_NOOP("AiSettings", "全部")},
            {u"copied"_s, u"only screenshots explicitly copied are recorded; pinning or saving does not record them"_s,
                QT_TRANSLATE_NOOP("AiSettings", "仅复制时")},
            {u"off"_s, u"Win顺 screenshots are not recorded in clipboard history (copying still writes the system clipboard)"_s,
                QT_TRANSLATE_NOOP("AiSettings", "不记录")}},
        Effect::Now, Widens::More));
    add(choice({"Clipboard/ClickAction", QT_TRANSLATE_NOOP("AiSettings", "单击一条时"), "clipboard", 0,
                   "What a click on a row of the clipboard history does."},
        &Settings::clipboardClickAction,
        {{u"none"_s, u"only selects the row without opening preview; a double click or Enter pastes"_s,
             QT_TRANSLATE_NOOP("AiSettings", "仅选中")},
            {u"select"_s, u"picks the row and previews it; a double click or Enter pastes"_s, QT_TRANSLATE_NOOP("AiSettings", "预览")},
            {u"copy"_s, u"copies it to the clipboard and closes the window, without pasting"_s,
                QT_TRANSLATE_NOOP("AiSettings", "复制")},
            {u"paste"_s, u"pastes it at once, as Windows' own clipboard history does"_s,
                QT_TRANSLATE_NOOP("AiSettings", "粘贴")}}));
    add(boolean({"Clipboard/PlainByDefault", QT_TRANSLATE_NOOP("AiSettings", "默认粘贴为纯文本"), "clipboard", 0,
                    "Pasting words from the history (a click, Enter, Alt+1-9, the quick paste keys) drops their formatting; "
                    "Shift+Enter or the menu's keep-formatting entry keeps it. Files and pictures paste as they are."},
        &Settings::clipboardPlainByDefault));
    add(boolean({"Clipboard/TypeTextPaste", QT_TRANSLATE_NOOP("AiSettings", "用模拟键盘逐字输入粘贴文字"), "clipboard", 0,
                    "Type plain text into the target window keystroke by keystroke via SendInput instead of Ctrl+V "
                    "(for paste-disabled fields, remote desktops, or VMs; up to 2000 characters)."},
        &Settings::clipboardTypeTextPaste));
    add(boolean({"Clipboard/KeepPlace", QT_TRANSLATE_NOOP("AiSettings", "粘贴后保持位置"), "clipboard", 0,
                    "Pasting an entry from the history leaves it where it is in the list; off: it moves to the top."},
        &Settings::clipboardKeepPlace));
    add(boolean({"Clipboard/KeepPinned", QT_TRANSLATE_NOOP("AiSettings", "打开时钉住"), "clipboard", 0,
                    "The clipboard window opens pinned, as after Ctrl+T: it stays up after a paste, so several entries can be pasted one after another, and closes on Esc. Ctrl+T unpins it for that opening."},
        &Settings::clipboardKeepPinned));
    add(boolean({"Clipboard/KeepDuplicates", QT_TRANSLATE_NOOP("AiSettings", "保留重复项"), "clipboard", 0,
                    "Copying again what was copied before adds a new entry on top and leaves the old one where it is "
                    "(Ditto's allow duplicates); off: the old entry moves to the top. On, the same thing copied twice in a row is two entries too; "
                    "only a repeat within half a second is the same copy."},
        &Settings::clipboardDuplicates));
    add(boolean({"Clipboard/PreviewRestore", QT_TRANSLATE_NOOP("AiSettings", "剪贴板再次打开时恢复预览"), "clipboard", 0,
                    "A side preview left open when the clipboard window closes opens again with it next time; off: it closes with the window."},
        &Settings::clipboardPreviewRestore));
    add(boolean({"Clipboard/LinkTitles", QT_TRANSLATE_NOOP("AiSettings", "链接显示网页标题"), "clipboard", 0,
                    "Looking at a copied link's preview in the clipboard history asks that address for its page and shows the page's "
                    "title and description; the link's row then lists the title and the address. Nothing is asked for when a link is copied. "
                    "Off: no page is asked for, and links are listed, previewed and searched by their address alone, also those whose "
                    "title is known already or came with the copy (Edge)."},
        &Settings::clipboardLinkTitles));
    add(boolean({"Clipboard/MaskSecrets", QT_TRANSLATE_NOOP("AiSettings", "自动遮住密钥和令牌"), "clipboard", 0,
                    "A text copied that holds an API key or a token (sk-…, ghp_…, AKIA…, a JWT, a private key, NAME_KEY=value) is "
                    "listed in the clipboard history with the key cut down to its first and last four characters, for a screen that "
                    "is shared or recorded. It is still pasted whole; Show content on the entry shows it. Applies to what is copied "
                    "from then on. Off by default."},
        &Settings::clipboardMaskSecrets));
    add(integer({"Appearance/MaxRows", QT_TRANSLATE_NOOP("AiSettings", "搜索框显示行数"), "appearance", -1,
                    "The most result rows the search box shows before its list scrolls; fewer where the screen has no room below it."},
        &Settings::maxRows, 4, 20));
    add(choice({"Clipboard/UiSize", QT_TRANSLATE_NOOP("AiSettings", "剪贴板大小"), "clipboard", 0,
                   "Type and row heights of the clipboard window alone: follows the interface size, or its own (dense: one line per entry)."},
        &Settings::clipboardUiSize,
        {{u"follow"_s, u"the same as the interface size"_s, QT_TRANSLATE_NOOP("AiSettings", "跟随界面大小")},
            {u"dense"_s, u"one small line per entry"_s, QT_TRANSLATE_NOOP("AiSettings", "密集")},
            {u"compact"_s, u"smaller type and rows"_s, QT_TRANSLATE_NOOP("AiSettings", "紧凑")},
            {u"standard"_s, u"the usual size"_s, QT_TRANSLATE_NOOP("AiSettings", "标准")},
            {u"roomy"_s, u"larger type and rows"_s, QT_TRANSLATE_NOOP("AiSettings", "宽松")}}));
    add(boolean({"Clipboard/Simple", QT_TRANSLATE_NOOP("AiSettings", "简洁样式"), "clipboard", 0,
                    "As Windows' own clipboard: each entry shows only what was copied (no type sign, source, time, screenshot tag or picture name), "
                    "the window's buttons and its footer are hidden; their shortcuts still work."},
        &Settings::clipboardSimple));
    add(boolean({"Clipboard/HoverPreview", QT_TRANSLATE_NOOP("AiSettings", "悬停预览"), "clipboard", 0,
                    "Show a preview when hovering over a clipboard entry. Manual preview remains available."},
        &Settings::clipboardHoverPreview));
    add(boolean({"Clipboard/RowButtons", QT_TRANSLATE_NOOP("AiSettings", "显示行内按钮"), "clipboard", 0,
                    "Show action buttons on the selected or hovered clipboard entry."},
        &Settings::clipboardRowButtons));
    add(choice({"Clipboard/PictureSize", QT_TRANSLATE_NOOP("AiSettings", "图片缩略图"), "clipboard", 0,
                   "How large a picture's thumbnail is in the clipboard list, and with it how high its row."},
        &Settings::clipboardPictureSize,
        {{u"small"_s, u"on a row as high as any other entry's"_s, QT_TRANSLATE_NOOP("AiSettings", "小")},
            {u"standard"_s, u"on a taller row"_s, QT_TRANSLATE_NOOP("AiSettings", "标准")},
            {u"large"_s, u"large enough to make out the details"_s, QT_TRANSLATE_NOOP("AiSettings", "大")}}));
    add(choice({"Clipboard/OpenAt", QT_TRANSLATE_NOOP("AiSettings", "剪贴板打开位置"), "clipboard", 0,
                   "Where the clipboard window opens."},
        &Settings::clipboardOpenAt,
        {{u"caret"_s, u"by the text caret, or under the focused field of Win顺's"_s, QT_TRANSLATE_NOOP("AiSettings", "输入光标旁")},
            {u"pointer"_s, u"beside the mouse pointer"_s, QT_TRANSLATE_NOOP("AiSettings", "鼠标指针旁")},
            {u"last"_s, u"where it was last moved to, on the monitor with the mouse"_s, QT_TRANSLATE_NOOP("AiSettings", "上次的位置")}}));
    add(boolean({"Clipboard/PauseInFullScreen", QT_TRANSLATE_NOOP("AiSettings", "全屏时不响应剪贴板快捷键"), "clipboard", 0,
                    "Pause global clipboard opening hotkeys over a full-screen application. Recording and menu actions stay available."},
        &Settings::clipboardPauseInFullScreen));
    add(boolean({"Clipboard/FlipAbove", QT_TRANSLATE_NOOP("AiSettings", "开在光标上方时翻转"), "clipboard", 0,
                    "Opened above the text caret, the window turns upside down: the newest entry next to the caret. Off, it is laid out as under the caret: the search box stays at the top."},
        &Settings::clipboardFlipAbove));
    add(choice({"Clipboard/SearchBoxSide", QT_TRANSLATE_NOOP("AiSettings", "搜索框位置"), "clipboard", 0,
                   "Which end of the clipboard window the search box is at."},
        &Settings::clipboardSearchBoxSide,
        {{u"near"_s, u"by the caret"_s, QT_TRANSLATE_NOOP("AiSettings", "靠近光标")},
            {u"far"_s, u"away from the caret"_s, QT_TRANSLATE_NOOP("AiSettings", "远离光标")}}));
    add(boolean({"Clipboard/SearchBox", QT_TRANSLATE_NOOP("AiSettings", "显示搜索框"), "clipboard", 0,
                    "The clipboard window's search box. Off, typing searches nothing; the row keeps its buttons (pin, show/hide, groups)."},
        &Settings::clipboardSearchBox));
    add(list({"Clipboard/ExcludedApps", QT_TRANSLATE_NOOP("AiSettings", "不记录这些程序复制的内容"), "clipboard", 0,
                 "Program files (like KeePass.exe) whose copies are never kept in the history. Taking one out starts recording its copies, so that asks the user every time."},
        &Settings::clipboardExcludedApps, ListKind::Programs, Widens::Shrink));
    add(boolean({"Clipboard/WinV", QT_TRANSLATE_NOOP("AiSettings", "用 Win+V 打开，代替 Windows 自带的剪贴板"), "clipboard", 1,
                    "Win+V opens Win顺's clipboard instead of Windows' own. Takes effect when File Explorer restarts."},
        &Settings::clipboardWinV, Effect::ExplorerRestart));
    add(hotkey({"Clipboard/Hotkey", QT_TRANSLATE_NOOP("AiSettings", "另设快捷键"), "clipboard", 1,
                   "Another shortcut that opens the clipboard history, written like Ctrl+Alt+V. Empty: none."},
        &Settings::clipboardHotkey));
    std::vector<Choice> tapKeys {{u""_s, u"none"_s, QT_TRANSLATE_NOOP("AiSettings", "关闭")},
        {u"ctrl"_s, u"either Ctrl"_s, "Ctrl"}, {u"alt"_s, u"either Alt"_s, "Alt"}, {u"shift"_s, u"either Shift"_s, "Shift"},
        {u"lctrl"_s, u"the left Ctrl only"_s, QT_TRANSLATE_NOOP("AiSettings", "左 Ctrl")},
        {u"rctrl"_s, u"the right Ctrl only"_s, QT_TRANSLATE_NOOP("AiSettings", "右 Ctrl")},
        {u"lalt"_s, u"the left Alt only"_s, QT_TRANSLATE_NOOP("AiSettings", "左 Alt")},
        {u"ralt"_s, u"the right Alt only"_s, QT_TRANSLATE_NOOP("AiSettings", "右 Alt")},
        {u"lshift"_s, u"the left Shift only"_s, QT_TRANSLATE_NOOP("AiSettings", "左 Shift")},
        {u"rshift"_s, u"the right Shift only"_s, QT_TRANSLATE_NOOP("AiSettings", "右 Shift")},
        {u"capslock"_s, u"Caps Lock"_s, "Caps Lock"}, {u"insert"_s, u"Insert"_s, "Insert"},
        {u"scrolllock"_s, u"Scroll Lock"_s, "Scroll Lock"}};
    for (const char* f : {"F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12"})
        tapKeys.push_back({QString::fromLatin1(f).toLower(), QString::fromLatin1(f), f});
    add(choice({"Clipboard/DoubleTap", QT_TRANSLATE_NOOP("AiSettings", "双击按键打开"), "clipboard", 1,
                   "Tapping this key twice quickly opens the clipboard history, beside the double tap that opens the search window (Launcher/DoubleTapKey): while that one is on, its key and side (Launcher/DoubleCtrlKey) stay its own and cannot be used here. An F key that is already a hotkey somewhere will not work. Empty (the default): none."},
        &Settings::clipboardDoubleTap, std::move(tapKeys)));
    add(hotkey({"Clipboard/PastePlainHotkey", QT_TRANSLATE_NOOP("AiSettings", "粘贴为纯文本的快捷键"), "clipboard", 1,
                   "A shortcut that works in any program, as PureText: what the clipboard holds is pasted as plain text "
                   "(no fonts, colours or links) into the window in front, and the clipboard keeps that plain text. "
                   "Works with the clipboard history off too. Written like Ctrl+Alt+V; empty (the default): none."},
        &Settings::pastePlainHotkey));
    add(boolean({"Clipboard/HoldToStep", QT_TRANSLATE_NOOP("AiSettings", "按住连按快捷键，松开粘贴"), "clipboard", 1,
                    "As Ditto: with the modifiers of the shortcut that opened the clipboard (Ctrl, Alt, Shift or Win) "
                    "still held, each further press of its key moves the selection one entry down, and letting go pastes "
                    "that entry. Held about a second without a further press, letting go pastes the first entry; Esc "
                    "while holding pastes nothing. On, pressing the shortcut again while holding no longer closes the panel."},
        &Settings::clipboardHoldToStep));
    add(boolean({"Clipboard/PasteElevated", QT_TRANSLATE_NOOP("AiSettings", "粘贴到以管理员身份运行的程序"), "clipboard", 1,
                    "Into a program run as administrator, the index service presses the paste keys (Windows drops the "
                    "ones Win顺 sends there). Off: the entry is only copied and the user presses Ctrl+V. Needs the index service."},
        &Settings::clipboardPasteElevated));
    add(list({"Clipboard/ShiftInsertApps", QT_TRANSLATE_NOOP("AiSettings", "用 Shift+Insert 粘贴的程序"), "clipboard", 1,
                 "Extra program files (like motty.exe) where clipboard paste sends Shift+Insert instead of Ctrl+V. "
                 "Common terminals (Xshell, MobaXterm/MoTTY, PuTTY, mintty, KiTTY, SecureCRT) already use Shift+Insert automatically."},
        &Settings::clipboardShiftInsertApps, ListKind::Programs));
    add(choice({"Clipboard/NumberKeys", QT_TRANSLATE_NOOP("AiSettings", "面板内数字键粘贴"), "clipboard", 1,
                   "Which modifier with 1…9 pastes the nth row while the clipboard panel is open."},
        &Settings::clipboardNumberKeys,
        {{u"alt"_s, u"Alt+1…9"_s, "Alt+1…9"}, {u"ctrl"_s, u"Ctrl+1…9"_s, "Ctrl+1…9"},
            {u"off"_s, u"none"_s, QT_TRANSLATE_NOOP("AiSettings", "不用")}}));
    add(choice({"Clipboard/QuickPaste", QT_TRANSLATE_NOOP("AiSettings", "不打开面板直接粘贴"), "clipboard", 1,
                   "Global 1…9 shortcuts paste the first nine entries of All, respecting pinned-first order, "
                   "regardless of the last search or category. Overrides these shortcuts in other programs "
                   "(such as browser tab switching). Suspended while WinShun has focus or its clipboard panel is open."},
        &Settings::clipboardQuickPaste,
        {{u"off"_s, u"disabled"_s, QT_TRANSLATE_NOOP("AiSettings", "关闭")},
            {u"ctrl"_s, u"Ctrl+1…9"_s, "Ctrl+1…9"}, {u"alt"_s, u"Alt+1…9"_s, "Alt+1…9"}}));
    add(integer({"Clipboard/MaxItems", QT_TRANSLATE_NOOP("AiSettings", "最多保留"), "clipboard", 2,
                    "How many entries the history keeps (pinned and grouped ones aside); the oldest go first."},
        &Settings::clipboardMaxItems, 10, 100000, QT_TRANSLATE_NOOP("AiSettings", "不限"), "no limit"));
    add(integer({"Clipboard/MaxDays", QT_TRANSLATE_NOOP("AiSettings", "保留时间"), "clipboard", 2,
                    "How many days an entry is kept after it was last copied or pasted."},
        &Settings::clipboardMaxDays, 1, 3650, QT_TRANSLATE_NOOP("AiSettings", "不限"), "no limit"));
    add(choice({"Clipboard/MissingFiles", QT_TRANSLATE_NOOP("AiSettings", "已不存在的文件记录"), "clipboard", 2,
                   "History entries of copied files that were deleted or moved since (never pinned or grouped ones): left "
                   "as they are, marked as gone; hidden from the list (a search still finds them, and they still count "
                   "toward the limit); or removed from the history once two checks ten minutes apart find them gone."},
        &Settings::clipboardMissingFiles,
        {{u"keep"_s, u"left as they are"_s, QT_TRANSLATE_NOOP("AiSettings", "不处理")},
            {u"hide"_s, u"hidden"_s, QT_TRANSLATE_NOOP("AiSettings", "自动隐藏")},
            {u"clean"_s, u"removed"_s, QT_TRANSLATE_NOOP("AiSettings", "自动清理")}}));

    // ---- 截图历史 (the screenshot is the plugin winshun.capture's, its settings its own) ----
    {
        Entry e = base({"Capture/Keyword", QT_TRANSLATE_NOOP("AiSettings", "截图历史的关键词"), "clipboard", 0,
                           "The word typed first in the search box (with a space after it) that lists the screenshots of the clipboard history, while the screenshot plugin (winshun.capture) is on. One word, no spaces or quotes; not one a web search or a favorite has."},
            Type::Text);
        e.field = &Settings::captureKeyword;
        e.check = [](const State& s, const QString& value, const Env& env) -> QString {
            if (value.isEmpty())
                return u"The keyword must not be empty."_s;
            if (!isValidWebKeyword(value))
                return u"The keyword must not have spaces or quotes."_s;
            if (const QString problem = textProblem(value, kMaxNameChars, u"The keyword"_s); !problem.isEmpty())
                return problem;
            const KeywordClaim claim = keywordClaim(value, s.settings.webShortcutsInUse(), -1, {}, env.keywordOwner);
            if (claim.by == KeywordClaim::By::WebShortcut)
                return u"The keyword '%1' is already the web search '%2'."_s.arg(value, claim.owner);
            if (claim.by == KeywordClaim::By::Favorite)
                return u"The keyword '%1' is already the favorite '%2'."_s.arg(value, claim.owner);
            return {};
        };
        add(std::move(e));
    }

    // ---- 粘贴为文件 (the 插件 page's card) ----
    add(boolean({"PasteFile/Enabled", QT_TRANSLATE_NOOP("AiSettings", "粘贴为文件"), "paste_file", 0,
                    "Pastes the words or the picture on the clipboard into a folder as a new file (.txt, .csv, .json, .html, .png and so on, told from what it holds), named after its first line or the time, ready to be renamed. Off until turned on."},
        &Settings::pasteFileEnabled));
    {
        // One of the two ways to it stays on (SettingsEditor, Settings::load): off is PasteFile/Enabled's.
        const auto oneStaysOn = [](bool Settings::* other) {
            return [other](const State& s, const QString& value, const Env&) -> QString {
                if (value == u"false" && !(s.settings.*other))
                    return u"Ctrl+V or the menu's verb stays on; to turn 粘贴为文件 off, set PasteFile/Enabled to false."_s;
                return {};
            };
        };
        Entry& ctrlV = add(boolean({"PasteFile/CtrlV", QT_TRANSLATE_NOOP("AiSettings", "在资源管理器和桌面按 Ctrl+V"), "paste_file", 0,
                                       "Ctrl+V in a File Explorer folder or on the desktop pastes words or a picture as a file. Copied files are left to Explorer's own paste. This or the menu's verb stays on."},
            &Settings::pasteFileCtrlV));
        ctrlV.check = oneStaysOn(&Settings::pasteFileMenu);
        Entry& menu = add(boolean({"PasteFile/Menu", QT_TRANSLATE_NOOP("AiSettings", "右键菜单里的“粘贴为文件”"), "paste_file", 0,
                                      "Adds 粘贴为文件 to the right-click menu of a folder's blank space and the desktop's (on Windows 11 under 显示更多选项). This or Ctrl+V stays on."},
            &Settings::pasteFileMenu));
        menu.check = oneStaysOn(&Settings::pasteFileCtrlV);
    }

    // ---- 常规 ----
    add(boolean({"Update/Automatic", QT_TRANSLATE_NOOP("AiSettings", "自动检查更新"), "general", -1,
                    "Checks for new versions of Win顺 at start and every 10 minutes, and marks it on the tray icon and in the search box. Installing stays the user's click."},
        &Settings::autoUpdate));
    add(boolean({"Update/Notify", QT_TRANSLATE_NOOP("AiSettings", "有新版本时弹出通知"), "general", -1,
                    "A notification too when a new version of Win顺 is out, at most once in three days. An important update is notified even when this is off."},
        &Settings::updateNotify));
    add(boolean({"Update/Plugins", QT_TRANSLATE_NOOP("AiSettings", "自动更新插件"), "general", -1,
                    "Plugin updates that ask for no new permissions are installed by themselves (a running plugin's when the user is away and it is idle), and come along when Win顺 updates."},
        &Settings::pluginAutoUpdate));
    add(boolean({"Update/UsageReport", QT_TRANSLATE_NOOP("AiSettings", "发送匿名统计"), "general", -1,
                    "Once a day tells lcstp.com that this computer still uses Win顺, to count the users: a one-way hash of the computer's ID, the version and the Windows version. No files or personal information."},
        &Settings::usageReport));
    {
        add(choice({"Launcher/Renderer", QT_TRANSLATE_NOOP("AiSettings", "界面绘制方式"), "general", -1,
                                  "How the windows are drawn. The graphics card (d3d11) is smoother and costs about 50 MB more memory; software is for machines with little memory. Needs Win顺 to restart."},
            &Settings::renderer,
            {{u"software"_s, u"drawn by the processor, less memory"_s, QT_TRANSLATE_NOOP("AiSettings", "处理器绘制")},
                {u"d3d11"_s, u"drawn by the graphics card, smoother"_s, QT_TRANSLATE_NOOP("AiSettings", "显卡加速")}},
            Effect::AppRestart));
    }

    // Rows the settings window has merged: found by the merged row's title.
    for (Entry& e : t) {
        if (e.key == u"Taskbar/SearchBox")
            e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "任务栏上的 Win顺");
        else if (e.key == u"Launcher/FolderMenu")
            e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "在空白处弹出文件夹快捷菜单");
        else if (e.key == u"Launcher/FolderMenuDouble" || e.key == u"Launcher/FolderMenuMiddle")
            e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "触发方式");
        else if (e.key == u"Launcher/FolderMenuExplorer" || e.key == u"Launcher/FolderMenuDesktop" || e.key == u"Launcher/FolderMenuArke")
            e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "触发位置");
        else if (e.key.startsWith(u"Launcher/FolderMenuItem"))
            e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "菜单里的操作");
        else if (e.key == u"Launcher/FolderMenuFavorites" || e.key == u"Launcher/FolderMenuRecent" || e.key == u"Launcher/FolderMenuWindows")
            e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "菜单里列出的内容");
        else if ((e.key.startsWith(u"Launcher/FolderMenuFavorite") && e.key != u"Launcher/FolderMenuFavoritesInline")
            || e.key == u"Launcher/FolderMenuAppsExpanded")
            e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "收藏夹里显示的类型");
        else if (e.key == u"Results/ShowModifiedTime")
            e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "较早的日期也显示具体时间");
        else if (e.key == u"Clipboard/PreviewRestore") // titled as the search box's row of that name
            e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "再次打开时恢复预览");
        else if (e.key == u"Launcher/FolderMenuFiles") // on the folder menu's page
            e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "文件夹的子列也列出文件");
        else if (e.key == u"Results/TerminalCommand") // the box under the terminal's choice
            e.rowTitle = QT_TRANSLATE_NOOP("AiSettings", "在终端中打开");
    }

    // ---- never seen: paths and shares (what leaves the PC), AI's own switches, plugins, bookkeeping ----
    for (const char* key : {"Backup/Folder", "Backup/Keep", // fewer copies deletes the older ones
             "Index/Folder", "Capture/PrintScreenBefore", "Launcher/DialogAutoJumpAsked", "Index/FolderHintDismissed",
             "Launcher/AdminTapHinted", "Launcher/AdminDialogHinted", "Launcher/TessoaPickerHinted", "Launcher/RustyfilesStateHinted", "Launcher/ServiceUpdateHinted",
             "Launcher/NoGraphicsDriverHinted",
             "Favorites/DropPieKeyTakenTold",
             "Launcher/FolderMenuOpusBefore", "Launcher/FolderMenuOpusMiddleBefore",
             "Launcher/FolderMenuOpusSingleMiddleBefore", "Mcp/Enabled", "Mcp/AllowOpen", "Mcp/Clipboard", "Mcp/Screenshot",
             "Mcp/ExcludedPaths", "Mcp/Plugins", "Mcp/PluginActions", "Mcp/Settings", "Plugins/DeveloperMode",
             "Sync/Enabled", "Sync/Favorites", // what it sends to other computers, and takes from them
             "Proxy/Mode", "Proxy/Address"}) // where every request goes: not for AI to turn
        add(hidden(key));
    // Where the 捐赠 button stands: the user's to move, after the author's word that comes with it.
    add(hidden("Appearance/DonateOnGleaningPage"));
    add(hidden("Gleaning/SeenWorks")); // which works the 拾穗计划 page has shown: bookkeeping
    return t;
}
#pragma optimize("", on)

// ---- keys ------------------------------------------------------------------------

// Sections and plugins' own sections are never AI's, whatever their keys.
bool neverVisible(const QString& key)
{
    return key.startsWith(u"Plugin.", Qt::CaseInsensitive) || key.startsWith(u"Mcp/", Qt::CaseInsensitive)
        || key.startsWith(u"Shares/", Qt::CaseInsensitive) || key.startsWith(u"Network/", Qt::CaseInsensitive);
}

// ---- values ----------------------------------------------------------------------

constexpr double kMegabyte = 1024.0 * 1024.0;

QJsonObject shortcutJson(const WebShortcut& w)
{
    return {{u"keyword"_s, w.keyword}, {u"name"_s, w.name}, {u"url"_s, w.url}, {u"home"_s, w.home}, {u"suggest"_s, w.suggest},
        {u"icon"_s, w.icon}};
}

WebShortcut shortcutOf(const QJsonObject& o)
{
    WebShortcut w;
    w.keyword = o.value(u"keyword"_s).toString();
    w.name = o.value(u"name"_s).toString();
    w.url = o.value(u"url"_s).toString();
    w.home = o.value(u"home"_s).toString();
    w.suggest = o.value(u"suggest"_s).toString();
    w.icon = o.value(u"icon"_s).toString();
    return w;
}

QStringList stringsOf(const QJsonValue& v)
{
    QStringList out;
    for (const QJsonValue& item : v.toArray())
        out.push_back(item.toString());
    return out;
}

// ---- lists -----------------------------------------------------------------------

QString folderKey(QString path)
{
    path = QDir::toNativeSeparators(path.trimmed());
    while (path.size() > 3 && path.endsWith(u'\\'))
        path.chop(1);
    if (path.size() == 2 && path[1] == u':')
        path += u'\\'; // "D:" is "D:\", the whole drive
    return path.toCaseFolded();
}

bool isFolderList(ListKind kind)
{
    return kind == ListKind::Folders || kind == ListKind::LocalFolders;
}

bool containsItem(const QStringList& list, const QString& item, ListKind kind)
{
    if (isFolderList(kind)) {
        const QString key = folderKey(item);
        return std::ranges::any_of(list, [&](const QString& other) { return folderKey(other) == key; });
    }
    return list.contains(item, Qt::CaseInsensitive);
}

void appendUnique(QStringList& list, const QString& item, ListKind kind)
{
    if (!containsItem(list, item, kind))
        list.push_back(item);
}

// One change as the model gave it: set the value (a list: replace it), or
// add items to a list, or take items out of it.
struct Change {
    enum class Kind { Set, Add, Remove };
    QString key;
    Kind kind = Kind::Set;
    QJsonValue value; // Set: the value; Add and Remove: an item or an array of them
};

// What one written item is as the settings window would keep it (SettingsEditor's
// add functions: their helpers are Settings'), possibly several (extensions);
// empty with `error` set when it is none.
QStringList normalizedItems(ListKind kind, const QString& raw, QString& error)
{
    switch (kind) {
    case ListKind::Programs: {
        static const QRegularExpression notInAFileName(u"[*?<>|\":]"_s);
        const QString app = Settings::programFileName(raw);
        if (app.isEmpty() || app.contains(notInAFileName)) {
            error = u"'%1' is not a program file name; write one like KeePass.exe."_s.arg(raw);
            return {};
        }
        return {app};
    }
    case ListKind::Extensions:
    case ListKind::ContentExtensions: {
        QStringList extensions = kind == ListKind::Extensions ? Settings::fileExtensions(raw) : Settings::contentExtensionList(raw);
        static const QRegularExpression notInAnExtension(u"[\\\\/:*?]"_s);
        extensions.removeIf([](const QString& ext) { return ext.contains(notInAnExtension); });
        if (extensions.isEmpty())
            error = u"'%1' is not a file extension; write one like pdf, without a dot."_s.arg(raw);
        return extensions;
    }
    case ListKind::FileNames: {
        const QStringList patterns = Settings::fileNamePatterns(raw);
        if (patterns.isEmpty())
            error = u"'%1' is not a file name; write one like ~$* or Thumbs.db, without a folder."_s.arg(raw);
        return patterns;
    }
    case ListKind::RowActions: {
        const QString id = rowactions::known(raw);
        if (id.isEmpty()) {
            QStringList all;
            for (const QStringView known : rowactions::kKnown)
                all.append(known.toString());
            error = u"'%1' is not a row button; the buttons are %2."_s.arg(raw, all.join(u", "_s));
            return {};
        }
        return {id};
    }
    case ListKind::Names: {
        const QString name = Settings::excludedFolderName(raw);
        if (name.isEmpty()) {
            error = u"A name must not be empty."_s;
            return {};
        }
        return {name};
    }
    case ListKind::Folders:
    case ListKind::LocalFolders: {
        QString path = QDir::toNativeSeparators(raw.trimmed());
        const bool full = path.startsWith(u'%') || path.startsWith(u"\\\\"_s)
            || (path.size() >= 3 && path[0].isLetter() && path[1] == u':' && path[2] == u'\\');
        if (!full || path.contains(u"\\..\\"_s) || path.endsWith(u"\\.."_s)) {
            error = u"'%1' is not a full folder path; write one like D:\\Games."_s.arg(raw);
            return {};
        }
        if (kind == ListKind::LocalFolders && Settings::isNetworkPath(path)) {
            error = u"'%1' is a network place: shares are indexed by 网络共享 (设置 → 搜索范围 → 网络共享), which the user adds in the settings window."_s.arg(raw);
            return {};
        }
        while (path.size() > 3 && path.endsWith(u'\\'))
            path.chop(1);
        return {path};
    }
    }
    return {};
}

// The items as written, each plain, short, and normalised, in order. A list's
// own value (`wholeList`) is an array; add and remove may name one item.
QStringList parsedItems(const Entry& e, const QJsonValue& v, bool wholeList, QString& error)
{
    QStringList raw;
    if (v.isString() && !wholeList) {
        raw.push_back(v.toString());
    } else if (v.isString()) {
        error = u"A list's value is an array of strings; to put in one item and keep the rest use add."_s;
        return {};
    } else if (v.isArray()) {
        if (v.toArray().size() > kMaxItemsPerChange) {
            error = u"At most %1 items in one change."_s.arg(kMaxItemsPerChange);
            return {};
        }
        for (const QJsonValue& item : v.toArray()) {
            if (!item.isString()) {
                error = u"Items must be strings."_s;
                return {};
            }
            raw.push_back(item.toString());
        }
    } else {
        error = wholeList ? u"Must be an array of strings."_s : u"Must be a string or an array of strings."_s;
        return {};
    }
    const qsizetype longest = isFolderList(e.list) ? kMaxPathChars : kMaxNameChars;
    QStringList out;
    for (const QString& r : raw) {
        if (error = textProblem(r, longest, u"An item"_s); !error.isEmpty())
            return {};
        for (const QString& item : normalizedItems(e.list, r, error))
            appendUnique(out, item, e.list);
        if (!error.isEmpty())
            return {};
    }
    return out;
}

// ---- changing one value -------------------------------------------------------------

QString allowedChoices(const Entry& e)
{
    QStringList values;
    for (const Choice& c : e.choices)
        values.push_back(c.value);
    return values.join(u", "_s);
}

QString setList(const Entry& e, State& s, const Change& c)
{
    QString error;
    const QStringList given = parsedItems(e, c.value, c.kind == Change::Kind::Set, error);
    if (!error.isEmpty())
        return error;
    QStringList list = e.items(s);
    switch (c.kind) {
    case Change::Kind::Set:
        list = given;
        break;
    case Change::Kind::Add:
        for (const QString& item : given)
            appendUnique(list, item, e.list);
        break;
    case Change::Kind::Remove:
        list.removeIf([&](const QString& item) { return containsItem(given, item, e.list); });
        break;
    }
    e.setItems(s, list);
    return {};
}

QString addShortcut(State& s, const QJsonObject& o, const Env& env)
{
    WebShortcuts& shortcuts = s.settings.webShortcuts;
    static const QStringList known {u"keyword"_s, u"name"_s, u"url"_s, u"home"_s};
    for (const QString& field : o.keys()) {
        if (!known.contains(field))
            return u"Unknown field '%1' (use keyword, name, url, home)."_s.arg(field);
    }
    for (const QString& field : known) {
        if (o.contains(field) && !o.value(field).isString())
            return u"'%1' must be a string."_s.arg(field);
    }
    WebShortcut w;
    w.keyword = o.value(u"keyword"_s).toString().trimmed();
    if (w.keyword.isEmpty())
        return u"A web shortcut needs a keyword."_s;
    if (!isValidWebKeyword(w.keyword))
        return u"The keyword '%1' must not have spaces or quotes."_s.arg(w.keyword);
    if (const QString problem = textProblem(w.keyword, kMaxNameChars, u"The keyword"_s); !problem.isEmpty())
        return problem;
    const QString name = o.value(u"name"_s).toString().trimmed();
    if (const QString problem = textProblem(name, kMaxNameChars, u"The name"_s); !problem.isEmpty())
        return problem;
    for (const QString& field : {u"url"_s, u"home"_s}) {
        if (const QString problem = textProblem(o.value(field).toString(), kMaxPathChars, u"The "_s + field); !problem.isEmpty())
            return problem;
    }
    const bool history = env.screenshotHistory && env.screenshotHistory();
    const KeywordClaim claim = keywordClaim(w.keyword, shortcuts, -1, history ? s.settings.captureKeyword : QString(), env.keywordOwner);
    switch (claim.by) {
    case KeywordClaim::By::WebShortcut:
        return u"The keyword '%1' is already the web search '%2'; remove that first to replace it."_s.arg(w.keyword, claim.owner);
    case KeywordClaim::By::Favorite:
        return u"The keyword '%1' is already the favorite '%2'."_s.arg(w.keyword, claim.owner);
    case KeywordClaim::By::Capture:
        return u"The keyword '%1' is already the screenshot history's."_s.arg(w.keyword);
    case KeywordClaim::By::Nobody:
        break;
    }
    // Only pages: a link of another scheme could start a program.
    const auto web = [](const QString& text) {
        const QString url = normalizeWebUrl(text);
        return url.startsWith(u"https://", Qt::CaseInsensitive) || url.startsWith(u"http://", Qt::CaseInsensitive) ? url : QString();
    };
    w.url = web(o.value(u"url"_s).toString());
    if (w.url.isEmpty())
        return u"The url must be an http:// or https:// address; put %s where the searched words go, or leave it out for a plain page."_s;
    w.home = web(o.value(u"home"_s).toString());
    if (w.home.isEmpty() && !o.value(u"home"_s).toString().trimmed().isEmpty())
        return u"The home must be an http:// or https:// address."_s;
    w.suggest = knownSuggestUrl(w.url);
    w.name = name.isEmpty() ? defaultWebShortcutName(w) : name; // the site's name, as the settings window does
    shortcuts.push_back(w);
    return {};
}

QString setShortcuts(State& s, const Change& c, const Env& env)
{
    if (c.kind == Change::Kind::Set)
        return u"Web shortcuts are changed with add or remove, not value."_s;
    const QJsonArray given = c.value.isArray() ? c.value.toArray() : QJsonArray {c.value};
    if (given.size() > kMaxItemsPerChange)
        return u"At most %1 shortcuts in one change."_s.arg(kMaxItemsPerChange);
    for (const QJsonValue& item : given) {
        if (c.kind == Change::Kind::Add) {
            if (!item.isObject())
                return u"Each shortcut to add is an object {keyword, name?, url, home?}."_s;
            if (const QString error = addShortcut(s, item.toObject(), env); !error.isEmpty())
                return error;
        } else {
            const QString keyword = (item.isObject() ? item.toObject().value(u"keyword"_s) : item).toString().trimmed();
            if (keyword.isEmpty())
                return u"Each shortcut to remove is its keyword."_s;
            if (const QString problem = textProblem(keyword, kMaxNameChars, u"The keyword"_s); !problem.isEmpty())
                return problem;
            s.settings.webShortcuts.removeIf([&](const WebShortcut& w) { return w.keyword.compare(keyword, Qt::CaseInsensitive) == 0; });
        }
    }
    return {};
}

// `value` is the new value, or what is added or taken out; empty `error`
// when it is applied.
QString applyChange(const Entry& e, State& s, const Change& c, const Env& env)
{
    if (e.type == Type::WebShortcuts)
        return setShortcuts(s, c, env);
    if (e.type == Type::List)
        return setList(e, s, c);
    if (c.kind != Change::Kind::Set)
        return u"This setting takes a value, not add or remove."_s;
    const QJsonValue& v = c.value;
    switch (e.type) {
    case Type::Bool:
        if (!v.isBool())
            return u"Must be true or false."_s;
        if (e.check) {
            if (const QString error = e.check(s, v.toBool() ? u"true"_s : u"false"_s, env); !error.isEmpty())
                return error;
        }
        e.setFlag(s, v.toBool());
        break;
    case Type::Choice: {
        if (!v.isString())
            return u"Must be one of: %1."_s.arg(allowedChoices(e));
        const QString given = v.toString().trimmed();
        const auto it = std::ranges::find_if(e.choices, [&](const Choice& ch) { return ch.value.compare(given, Qt::CaseInsensitive) == 0; });
        if (it == e.choices.end())
            return u"'%1' is not one of: %2."_s.arg(v.toString(), allowedChoices(e));
        if (e.check) {
            if (const QString error = e.check(s, it->value, env); !error.isEmpty())
                return error;
        }
        e.setText(s, it->value);
        break;
    }
    case Type::Int: {
        QStringList allowed;
        if (e.allLabel)
            allowed << u"-1 (%1)"_s.arg(e.allMeaning);
        if (e.zeroLabel)
            allowed << u"0 (%1)"_s.arg(e.zeroMeaning);
        allowed << u"a whole number from %1 to %2"_s.arg(int(e.min)).arg(int(e.max));
        const QString range = allowed.size() == 1 ? allowed.first()
            : allowed.size() == 2                 ? u"%1 or %2"_s.arg(allowed[0], allowed[1])
                                                  : u"%1, %2 or %3"_s.arg(allowed[0], allowed[1], allowed[2]);
        if (!v.isDouble() || v.toDouble() != std::floor(v.toDouble()))
            return u"Must be %1."_s.arg(range);
        const double d = v.toDouble();
        if (!((e.allLabel && d == -1) || (e.zeroLabel && d == 0) || (d >= e.min && d <= e.max)))
            return u"%1 is out of range: must be %2."_s.arg(d).arg(range);
        e.setInteger(s, static_cast<int>(d));
        break;
    }
    case Type::Number: {
        const double d = v.toDouble(std::nan(""));
        if (!v.isDouble() || !std::isfinite(d) || d < e.min || d > e.max)
            return u"Must be a number of MB from 0.001 (1 KB) to 4096."_s;
        e.setNumber(s, roundedSizeMB(d)); // to whole KB under 1 MB, else hundredths of a MB: what the settings window keeps
        break;
    }
    case Type::Text:
    case Type::Hotkey: {
        if (!v.isString())
            return u"Must be a string."_s;
        const QString text = v.toString().trimmed();
        if (e.type == Type::Hotkey && !text.isEmpty()) {
            // The settings window's recorder takes no more than this.
            if (!Settings::hotkeyAllowed(text))
                return u"'%1' is not a shortcut AI may set: hold Ctrl, Alt or Win with a key (like Alt+Space, Ctrl+Alt+D or Win+V), use a function key F1 to F24, or Shift with a letter, a digit or Space (Shift+A; that capital is then no longer typed). Bare keys and Shift with Enter, Tab or a navigation key are refused."_s.arg(text);
            if (env.hotkeyValid && !env.hotkeyValid(text))
                return u"'%1' is not a shortcut Win顺 can use; write one like Alt+Space, Ctrl+Alt+D or Win+V."_s.arg(text);
        }
        if (e.check) {
            if (const QString error = e.check(s, text, env); !error.isEmpty())
                return error;
        }
        e.setText(s, text);
        break;
    }
    case Type::List:
    case Type::WebShortcuts:
        break; // above
    }
    return {};
}

// ---- how a value reads to the user ------------------------------------------------

QString sizeText(double mb)
{
    if (mb < 1)
        return u"%1 KB"_s.arg(std::llround(mb * 1024));
    return u"%1 MB"_s.arg(QString::number(mb, 'f', mb == std::floor(mb) ? 0 : 2));
}

QString none()
{
    return QCoreApplication::translate("AiSettings", "（无）");
}

QString textOf(const Entry& e, const QJsonValue& v)
{
    switch (e.type) {
    case Type::Bool:
        return v.toBool() ? QCoreApplication::translate("AiSettings", "开") : QCoreApplication::translate("AiSettings", "关");
    case Type::Choice: {
        const auto it = std::ranges::find_if(e.choices, [&](const Choice& c) { return c.value == v.toString(); });
        return it != e.choices.end() ? translated(it->label) : v.toString();
    }
    case Type::Int:
        if (e.allLabel && v.toInt() == -1)
            return translated(e.allLabel);
        return e.zeroLabel && v.toInt() == 0 ? translated(e.zeroLabel) : QString::number(v.toInt());
    case Type::Number:
        return sizeText(v.toDouble());
    case Type::Text:
    case Type::Hotkey:
        return v.toString().isEmpty() ? none() : v.toString();
    case Type::List: {
        const QStringList list = stringsOf(v);
        return list.isEmpty() ? none() : list.join(u", "_s);
    }
    case Type::WebShortcuts: {
        QStringList keywords;
        for (const QJsonValue& w : v.toArray())
            keywords.push_back(w.toObject().value(u"keyword"_s).toString());
        return keywords.isEmpty() ? none() : keywords.join(u", "_s);
    }
    }
    return {};
}

// "+ a, b" or "− c, 还有 2 项": the items while they fit a few lines, then
// how many more; nothing for none.
QString summary(const QString& mark, const QStringList& items)
{
    if (items.isEmpty())
        return {};
    constexpr qsizetype budget = 160;
    QStringList shown;
    qsizetype used = 0;
    for (const QString& item : items) {
        const QString text = item.size() > budget ? item.left(budget - 1) + u"…"_s : item;
        if (!shown.isEmpty() && used + text.size() > budget)
            break;
        shown.push_back(text);
        used += text.size() + 2;
    }
    QString out = mark + u' ' + shown.join(u", "_s);
    if (const qsizetype rest = items.size() - shown.size(); rest > 0)
        out += u"，"_s + QCoreApplication::translate("AiSettings", "还有 %n 项", nullptr, static_cast<int>(rest));
    return out;
}

// What a web shortcut says of itself: its keyword, name and addresses, all of
// what is applied, so that the card hides nothing.
QString shortcutText(const QJsonObject& o)
{
    QString text = u"%1 (%2) → %3"_s.arg(o.value(u"keyword"_s).toString(), o.value(u"name"_s).toString(), o.value(u"url"_s).toString());
    if (const QString home = o.value(u"home"_s).toString(); !home.isEmpty())
        text += u" · "_s + QCoreApplication::translate("AiSettings", "主页 %1").arg(home);
    return text;
}

// What a list or the web shortcuts lost and gained, as two short lines (items
// whose name is there before and after are neither); empty for the rest.
void fillDiff(Item& item)
{
    const Entry& e = *item.entry;
    QStringList added;
    QStringList removed;
    if (e.type == Type::List) {
        const QStringList was = stringsOf(item.oldValue);
        const QStringList now = stringsOf(item.newValue);
        for (const QString& entry : now) {
            if (!was.contains(entry))
                added.push_back(entry);
        }
        for (const QString& entry : was) {
            if (!now.contains(entry))
                removed.push_back(entry);
        }
    } else if (e.type == Type::WebShortcuts) {
        const auto objects = [](const QJsonValue& v) {
            QList<QJsonObject> out;
            for (const QJsonValue& w : v.toArray())
                out.push_back(w.toObject());
            return out;
        };
        const auto has = [](const QList<QJsonObject>& list, const QString& keyword) {
            return std::ranges::any_of(list, [&](const QJsonObject& o) { return o.value(u"keyword"_s).toString() == keyword; });
        };
        const QList<QJsonObject> was = objects(item.oldValue);
        const QList<QJsonObject> now = objects(item.newValue);
        for (const QJsonObject& o : now) {
            if (!has(was, o.value(u"keyword"_s).toString()))
                added.push_back(shortcutText(o));
        }
        for (const QJsonObject& o : was) {
            if (!has(now, o.value(u"keyword"_s).toString()))
                removed.push_back(u"%1 (%2)"_s.arg(o.value(u"keyword"_s).toString(), o.value(u"name"_s).toString()));
        }
    } else {
        return;
    }
    item.removedText = summary(u"−"_s, removed);
    item.addedText = summary(u"+"_s, added);
    item.diffText = QStringList {item.removedText, item.addedText}.join(u'\n').trimmed();
}

// Whether `after` shows AI more than `before` did.
bool widensAccess(const Entry& e, const QJsonValue& before, const QJsonValue& after)
{
    switch (e.widens) {
    case Widens::Shrink: {
        const QStringList was = stringsOf(before);
        const QStringList now = stringsOf(after);
        return std::ranges::any_of(was, [&](const QString& item) { return !containsItem(now, item, e.list); });
    }
    case Widens::TurnOn:
        return !before.toBool() && after.toBool();
    case Widens::Grow: {
        const QStringList was = stringsOf(before);
        const QStringList now = stringsOf(after);
        return std::ranges::any_of(now, [&](const QString& item) { return !containsItem(was, item, e.list); });
    }
    case Widens::More: {
        const auto indexOf = [&](const QJsonValue& value) {
            const QString s = value.toString();
            for (std::size_t i = 0; i < e.choices.size(); ++i) {
                if (e.choices[i].value == s)
                    return static_cast<int>(i);
            }
            return -1;
        };
        const int was = indexOf(before);
        const int now = indexOf(after);
        return was >= 0 && now >= 0 && now < was;
    }
    case Widens::No:
        break;
    }
    return false;
}

QString typeName(Type t)
{
    switch (t) {
    case Type::Bool:
        return u"bool"_s;
    case Type::Choice:
        return u"choice"_s;
    case Type::Int:
        return u"integer"_s;
    case Type::Number:
        return u"number"_s;
    case Type::Text:
        return u"text"_s;
    case Type::Hotkey:
        return u"hotkey"_s;
    case Type::List:
        return u"list"_s;
    case Type::WebShortcuts:
        return u"web_shortcuts"_s;
    }
    return {};
}

QString listItemsName(ListKind k)
{
    switch (k) {
    case ListKind::Programs:
        return u"program file names such as KeePass.exe"_s;
    case ListKind::Extensions:
    case ListKind::ContentExtensions:
        return u"file extensions without the dot, such as pdf"_s;
    case ListKind::Names:
        return u"folder names such as node_modules"_s;
    case ListKind::FileNames:
        return u"file names or patterns with * and ? such as ~$*"_s;
    case ListKind::Folders:
        return u"full folder paths such as D:\\Games"_s;
    case ListKind::LocalFolders:
        return u"full paths of folders on this PC's own disks such as D:\\Work (no network paths)"_s;
    case ListKind::RowActions:
        return u"row button names (admin, reveal, terminal, copy, copyPath, delete, preview, copyName, favorite, rename, properties), in the order they show"_s;
    }
    return {};
}

} // namespace

// ---- the table's public face ---------------------------------------------------------

bool Entry::flag(const State& s) const
{
    if (const auto* member = std::get_if<bool Settings::*>(&field))
        return s.settings.*(*member);
    return s.*std::get<bool State::*>(field);
}

const QString& Entry::text(const State& s) const
{
    return s.settings.*std::get<QString Settings::*>(field);
}

int Entry::integer(const State& s) const
{
    return s.settings.*std::get<int Settings::*>(field);
}

double Entry::number(const State& s) const
{
    return s.settings.contentMaxSizeMB[std::get<SizeLimit>(field).kind];
}

const QStringList& Entry::items(const State& s) const
{
    return s.settings.*std::get<QStringList Settings::*>(field);
}

const WebShortcuts& Entry::shortcuts(const State& s) const
{
    return s.settings.*std::get<WebShortcuts Settings::*>(field);
}

void Entry::setFlag(State& s, bool value) const
{
    if (const auto* member = std::get_if<bool Settings::*>(&field))
        s.settings.*(*member) = value;
    else
        s.*std::get<bool State::*>(field) = value;
}

void Entry::setText(State& s, const QString& value) const
{
    s.settings.*std::get<QString Settings::*>(field) = value;
}

void Entry::setInteger(State& s, int value) const
{
    s.settings.*std::get<int Settings::*>(field) = value;
}

void Entry::setNumber(State& s, double value) const
{
    s.settings.contentMaxSizeMB[std::get<SizeLimit>(field).kind] = value;
}

void Entry::setItems(State& s, const QStringList& value) const
{
    const auto member = std::get<QStringList Settings::*>(field);
    if (member == &Settings::indexFolders && s.settings.*member != value)
        s.settings.indexFoldersChosen = true; // set now, as the file will have it
    s.settings.*member = value;
}

void Entry::setShortcuts(State& s, const WebShortcuts& value) const
{
    s.settings.*std::get<WebShortcuts Settings::*>(field) = value;
}

QString Entry::titleText() const
{
    return title ? translated(title) : key;
}

QString Entry::rowTitleText() const
{
    if (rowTitle)
        return *rowTitle ? translated(rowTitle) : QString();
    return title ? translated(title) : QString();
}

QString Section::titleText() const
{
    return translated(title);
}

const std::vector<Section>& sections()
{
    static const std::vector<Section> all {
        {u"general"_s, QT_TRANSLATE_NOOP("AiSettings", "常规"), u"general"_s},
        {u"shortcuts"_s, QT_TRANSLATE_NOOP("AiSettings", "快捷键与双击 Ctrl、Alt 或 Shift"), u"keys"_s},
        {u"appearance"_s, QT_TRANSLATE_NOOP("AiSettings", "外观"), u"appearance"_s},
        {u"scope"_s, QT_TRANSLATE_NOOP("AiSettings", "搜索范围"), u"scope"_s},
        {u"content"_s, QT_TRANSLATE_NOOP("AiSettings", "文件内容搜索"), u"scope"_s},
        {u"results"_s, QT_TRANSLATE_NOOP("AiSettings", "结果列表"), u"results"_s},
        {u"taskbar"_s, QT_TRANSLATE_NOOP("AiSettings", "任务栏"), u"integration"_s},
        {u"files_and_dialogs"_s, QT_TRANSLATE_NOOP("AiSettings", "文件管理器与对话框"), u"integration"_s},
        {u"favorites"_s, QT_TRANSLATE_NOOP("AiSettings", "收藏夹"), u"favorites"_s},
        {u"clipboard"_s, QT_TRANSLATE_NOOP("AiSettings", "剪贴板"), u"clipboard"_s},
        {u"web"_s, QT_TRANSLATE_NOOP("AiSettings", "网页搜索"), u"plugins"_s},
        {u"paste_file"_s, QT_TRANSLATE_NOOP("AiSettings", "粘贴为文件"), u"plugins"_s},
    };
    return all;
}

const Section* sectionOf(const QString& id)
{
    // Ids of sections merged into another since (winshun://settings/advanced
    // links, AI clients that remember them): that one.
    static constexpr std::pair<QStringView, QStringView> merged[] {{u"advanced", u"general"}, {u"startup", u"general"}};
    QStringView wanted = id;
    for (const auto& [was, now] : merged) {
        if (wanted.compare(was, Qt::CaseInsensitive) == 0)
            wanted = now;
    }
    for (const Section& s : sections()) {
        if (s.id.compare(wanted, Qt::CaseInsensitive) == 0)
            return &s;
    }
    return nullptr;
}

const std::vector<Section>& otherPages()
{
    static const std::vector<Section> all {
        {u"plugins"_s, QT_TRANSLATE_NOOP("AiSettings", "插件"), u"plugins"_s},
        {u"ai"_s, QT_TRANSLATE_NOOP("AiSettings", "AI 助手"), u"ai"_s},
        {u"guide"_s, QT_TRANSLATE_NOOP("AiSettings", "功能一览"), u"guide"_s},
        {u"health"_s, QT_TRANSLATE_NOOP("AiSettings", "运行状况"), u"health"_s},
    };
    return all;
}

const std::vector<Entry>& catalog()
{
    static const std::vector<Entry> all = buildCatalog();
    return all;
}

PlaceList settingsPlaces(const QString& settings, const QString& icon)
{
    // What else people call a page: the headings on it that are no option
    // (更新, 备份), so that "备份设置" leads there. By the section's or page's id.
    static constexpr std::pair<QStringView, QStringView> kWords[] {
        {u"general", u"通用 更新 升级 开机启动 自启动 备份 恢复 还原 网络 代理 存储 诊断 日志 update startup backup restore proxy diagnostics"},
        {u"shortcuts", u"快捷键 热键 双击 组合键 呼出 hotkey keyboard"},
        {u"appearance", u"主题 皮肤 颜色 质感 尺寸 布局 字体 图标 语言 theme color font language"},
        {u"scope", u"索引 文件夹 排除 磁盘 网络共享 WSL index folders drives"},
        {u"content", u"全文搜索 内容索引 文件内容 content"},
        {u"results", u"搜索结果 排序 预览 使用记录 历史 文件类型 筛选 sort preview history"},
        {u"taskbar", u"任务栏 托盘 系统搜索 tray"},
        {u"files_and_dialogs", u"资源管理器 文件夹菜单 对话框 explorer dialogs"},
        {u"favorites", u"收藏 快捷访问 favorites"},
        {u"clipboard", u"剪切板 粘贴板 复制 粘贴 clipboard"},
        {u"web", u"搜索引擎 网址 web"},
        {u"paste_file", u"粘贴成文件 paste"},
        {u"plugins", u"扩展 插件库 plugins extensions"},
        {u"ai", u"MCP 人工智能 命令行 ai"},
        {u"guide", u"帮助 怎么用 使用说明 教程 help guide"},
        {u"health", u"性能 内存 资源 占用 health performance memory"},
    };
    // What asks for the settings at all (SearchEngine's pluginSettingsQuery).
    const QStringList forSettings {u"设置"_s, u"配置"_s, u"settings"_s, u"config"_s};
    PlaceList places;
    const auto add = [&](const QString& key, const QString& name, const QString& origin, QStringList words, const QString& command) {
        PlaceInfo place;
        place.name = name;
        place.key = u"winshun/settings/"_s + key;
        place.command = command;
        place.kind = AppKind::Tool;
        place.icon = icon;
        place.origin = origin;
        words += forSettings;
        words.removeAll(QString());
        words.removeDuplicates();
        place.ownKeywords = std::move(words);
        places.push_back(std::move(place));
    };
    const auto area = [&](const Section& s) {
        QStringList words {s.id, QString::fromUtf8(s.title)}; // the Chinese name, whatever the language
        for (const auto& [id, more] : kWords) {
            if (id == s.id)
                words += more.toString().split(u' ');
        }
        add(s.id, u"%1 › %2"_s.arg(settings, s.titleText()), translated(QT_TRANSLATE_NOOP("AiSettings", "设置页")), std::move(words),
            kSettingsPlaceCommand.toString() + s.id);
    };
    for (const Section& s : sections())
        area(s);
    for (const Section& s : otherPages())
        area(s);
    for (const Entry& e : catalog()) {
        const Section* of = sectionOf(e.section);
        if (!of || !visible(e) || !e.title || e.rowTitleText().isEmpty())
            continue;
        // Named by itself, its page said beside it: a row's name is cut short where it is long.
        add(u"option/"_s + e.key, e.titleText(), u"%1 › %2"_s.arg(settings, of->titleText()), {QString::fromUtf8(e.title)},
            kSettingsOptionCommand.toString() + e.key);
    }
    return places;
}

PlaceList featurePlaces(const QString& icon)
{
    PlaceList places;
    const auto add = [&](QStringView id, const char* name, const char* how, QStringView words, QStringView command) {
        PlaceInfo place;
        place.name = translated(name);
        place.key = kHelpPlaceKeyPrefix.toString() + id.toString();
        place.command = command.toString();
        place.kind = AppKind::Tool;
        place.icon = icon;
        place.origin = translated(how);
        QStringList kw = words.toString().split(u' ', Qt::SkipEmptyParts);
        kw.prepend(QString::fromUtf8(name));
        kw.removeDuplicates();
        place.ownKeywords = std::move(kw);
        places.push_back(std::move(place));
    };
    add(u"space-preview", QT_TRANSLATE_NOOP("AiSettings", "按空格快速预览文件"),
        QT_TRANSLATE_NOOP("AiSettings", "在资源管理器、桌面或对话框选中文件按空格预览，搜索框里按 Alt+P"),
        u"空格 预览 快速查看 不打开 看图片 看文档 看PDF 看视频 quicklook space preview alt+p",
        u"winshun:settings/option/Launcher/SpacePreview");
    add(u"search-panel", QT_TRANSLATE_NOOP("AiSettings", "展开完整搜索面板（Ctrl+E）"),
        QT_TRANSLATE_NOOP("AiSettings", "搜索框按 Ctrl+E 展开，按类型、时间、大小、位置筛选，支持分栏预览和大图浏览"),
        u"搜索面板 大面板 展开 筛选 排序 大图 缩略图 分栏 预览 快捷筛选 ctrl+e f11 panel filter",
        u"winshun:settings/option/Launcher/PanelHotkey");
    add(u"search-syntax", QT_TRANSLATE_NOOP("AiSettings", "搜索语法与精确筛选"),
        QT_TRANSLATE_NOOP("AiSettings", "支持 ext:pdf、dm:7d、size:>10mb、:folder、拼音与同音字、正则等组合条件"),
        u"语法 搜索语法 筛选 条件 扩展名 后缀 日期 大小 正则 regex ext dm size folder syntax",
        u"winshun:settings/syntax");
    add(u"content-search", QT_TRANSLATE_NOOP("AiSettings", "搜文件里的文字（全文搜索）"),
        QT_TRANSLATE_NOOP("AiSettings", "在搜索框按 Tab 切到“内容”，搜索 Word、Excel、PDF、代码和文本里的字"),
        u"内容 搜内容 全文 正文 文件里的字 文档 word excel pdf wps 表格 文本 content fulltext",
        u"winshun:settings/option/Content/Enabled");
    add(u"clipboard", QT_TRANSLATE_NOOP("AiSettings", "剪贴板历史"),
        QT_TRANSLATE_NOOP("AiSettings", "保存复制过的文字、图片和文件，支持分组、固定、拼音搜索和纯文本粘贴"),
        u"剪贴板 剪切板 粘贴板 历史 复制 粘贴 纯文本 分组 win+v clipboard paste history",
        u"winshun:settings/option/Clipboard/Enabled");
    add(u"dialog-bar", QT_TRANSLATE_NOOP("AiSettings", "“打开 / 另存为”对话框快速跳转"),
        QT_TRANSLATE_NOOP("AiSettings", "对话框旁多一个搜索框，直接打字搜路径，按 Ctrl+G 跳到资源管理器正开着的文件夹"),
        u"对话框 打开 另存为 保存 跳转 文件选择 ctrl+g dialog open save jump",
        u"winshun:settings/option/Launcher/DialogBar");
    add(u"folder-menu", QT_TRANSLATE_NOOP("AiSettings", "双击空白处弹出常用文件夹菜单"),
        QT_TRANSLATE_NOOP("AiSettings", "在资源管理器或桌面空白处双击，快速打开收藏、最近和已打开的文件夹"),
        u"双击 空白处 文件夹菜单 常用文件夹 中键 桌面 资源管理器 folder menu double click",
        u"winshun:settings/option/Launcher/FolderMenu");
    add(u"explorer-typing", QT_TRANSLATE_NOOP("AiSettings", "在资源管理器里直接打字搜索"),
        QT_TRANSLATE_NOOP("AiSettings", "在文件夹窗口的文件列表里直接打拼音或关键词定位并搜索文件"),
        u"资源管理器 直接打字 拼音定位 文件夹搜索 explorer typing",
        u"winshun:settings/option/Launcher/ExplorerTyping");
    add(u"drop-pie", QT_TRANSLATE_NOOP("AiSettings", "拖文件时弹出收藏圆盘"),
        QT_TRANSLATE_NOOP("AiSettings", "拖动文件时按 ` 键或点中键，松手即可移动或复制到收藏文件夹"),
        u"圆盘 收藏圆盘 拖放 拖拽 移动文件 复制文件 归档 中键 drop pie drag",
        u"winshun:settings/option/Favorites/DropPie");
    add(u"favorites-commands", QT_TRANSLATE_NOOP("AiSettings", "收藏夹与自定义命令"),
        QT_TRANSLATE_NOOP("AiSettings", "点搜索框星标或按 Alt+B 管理收藏，可给文件、文件夹和命令设关键词或快捷键"),
        u"收藏 收藏夹 星标 关键词 自定义命令 快捷启动 alt+b favorites command",
        u"winshun:settings/favorites");
    add(u"taskbar-search", QT_TRANSLATE_NOOP("AiSettings", "任务栏搜索框与 Win+S"),
        QT_TRANSLATE_NOOP("AiSettings", "在 Windows 任务栏放一个 Win顺 搜索框，或用 Win+S 直接唤出"),
        u"任务栏 搜索框 win+s 托盘 开始菜单 taskbar tray",
        u"winshun:settings/option/Taskbar/SearchBox");
    add(u"shortcuts-overview", QT_TRANSLATE_NOOP("AiSettings", "修改快捷键与按键一览"),
        QT_TRANSLATE_NOOP("AiSettings", "修改双击 Ctrl / Alt / Shift 或组合键，查看所有快捷键和搜索语法"),
        u"快捷键 热键 按键 双击 ctrl alt shift 呼出 唤出 冲突 copilot shortcut hotkey",
        u"winshun:settings/shortcuts");
    add(u"capture", QT_TRANSLATE_NOOP("AiSettings", "截图、长截图、录屏、贴图与识字"),
        QT_TRANSLATE_NOOP("AiSettings", "安装“截图与录屏”插件即可截图、标注打码、长截图、录屏、贴图、OCR 与翻译"),
        u"截图 长截图 录屏 gif 贴图 标注 打码 二维码 识别文字 ocr 翻译 screenshot capture pin record",
        u"winshun:settings/plugin/winshun.capture");
    add(u"plugin-library", QT_TRANSLATE_NOOP("AiSettings", "插件库（翻译、桌面盒子、手势、验证码等）"),
        QT_TRANSLATE_NOOP("AiSettings", "在插件库按需安装官方与社区插件：翻译、桌面盒子、鼠标手势、日历、压缩包搜索等"),
        u"插件 插件库 扩展 翻译 本地模型 按意思找 桌面盒子 手势 验证码 农历 日历 压缩包 同步 云备份 置顶 窗内定位 plugins gallery",
        u"winshun:settings/plugins");
    add(u"ai-mcp-cli", QT_TRANSLATE_NOOP("AiSettings", "AI 助手（MCP）与命令行 ws"),
        QT_TRANSLATE_NOOP("AiSettings", "让 Claude、Cursor 等 AI 助手搜你的文件，或在终端里用 ws 命令搜索"),
        u"ai mcp 人工智能 命令行 终端 ws claude cursor codex cli",
        u"winshun:settings/ai");
    add(u"backup-sync", QT_TRANSLATE_NOOP("AiSettings", "设置备份、迁移与换电脑"),
        QT_TRANSLATE_NOOP("AiSettings", "自动备份设置与收藏，一键导出迁移，或配合云备份插件同步到 WebDAV / GitHub"),
        u"备份 恢复 迁移 换电脑 导入 导出 同步 backup restore migrate export",
        u"winshun:settings/general");
    return places;
}

const Entry* find(const QString& key)
{
    const QString wanted = key.trimmed();
    for (const Entry& e : catalog()) {
        if (e.key.compare(wanted, Qt::CaseInsensitive) == 0)
            return &e;
    }
    return nullptr;
}

const char* effectName(Effect effect)
{
    switch (effect) {
    case Effect::Now:
        return "now";
    case Effect::ExplorerRestart:
        return "explorer_restart";
    case Effect::AppRestart:
        return "app_restart";
    }
    return "now";
}

QJsonValue valueOf(const Entry& e, const State& s)
{
    switch (e.type) {
    case Type::Bool:
        return e.flag(s);
    case Type::Choice:
    case Type::Text:
    case Type::Hotkey:
        return e.text(s);
    case Type::Int:
        return e.integer(s);
    case Type::Number:
        return e.number(s);
    case Type::List:
        return QJsonArray::fromStringList(e.items(s));
    case Type::WebShortcuts: {
        QJsonArray out;
        for (const WebShortcut& w : e.shortcuts(s))
            out.push_back(shortcutJson(w));
        return out;
    }
    }
    return {};
}

void restore(const Entry& e, State& s, const QJsonValue& v)
{
    switch (e.type) {
    case Type::Bool:
        e.setFlag(s, v.toBool());
        break;
    case Type::Choice:
    case Type::Text:
    case Type::Hotkey:
        e.setText(s, v.toString());
        break;
    case Type::Int:
        e.setInteger(s, v.toInt());
        break;
    case Type::Number:
        e.setNumber(s, v.toDouble());
        break;
    case Type::List:
        e.setItems(s, stringsOf(v));
        break;
    case Type::WebShortcuts: {
        WebShortcuts list;
        for (const QJsonValue& w : v.toArray())
            list.push_back(shortcutOf(w.toObject()));
        e.setShortcuts(s, list);
        break;
    }
    }
}

// ---- reading ---------------------------------------------------------------------------

namespace {

QJsonObject entryJson(const Entry& e, const State& current, const State& defaults, bool hasDefault)
{
    QJsonObject o {{u"key"_s, e.key}, {u"title"_s, e.titleText()}, {u"section"_s, e.section}, {u"type"_s, typeName(e.type)},
        {u"value"_s, valueOf(e, current)}, {u"writable"_s, e.writable()},
        {u"effect"_s, QString::fromLatin1(effectName(e.effect))}, {u"about"_s, e.about}};
    if (hasDefault)
        o.insert(u"default"_s, valueOf(e, defaults));
    if (e.access == Access::AlwaysAsk || e.widens != Widens::No) {
        o.insert(u"ask_always"_s, e.access == Access::AlwaysAsk ? u"every change asks the user, even when AI may change settings by itself"_s
                : e.widens == Widens::Shrink                    ? u"taking items out asks the user, even when AI may change settings by itself"_s
                : e.widens == Widens::Grow                      ? u"putting items in asks the user, even when AI may change settings by itself"_s
                : e.widens == Widens::More                      ? u"recording more than before asks the user, even when AI may change settings by itself"_s
                                                                : u"turning it on asks the user, even when AI may change settings by itself"_s);
    }
    if (e.type == Type::Choice) {
        QJsonArray choices;
        for (const Choice& c : e.choices)
            choices.push_back(QJsonObject {{u"value"_s, c.value}, {u"meaning"_s, c.meaning}, {u"label"_s, translated(c.label)}});
        o.insert(u"choices"_s, choices);
    }
    if (e.type == Type::Int || e.type == Type::Number) {
        o.insert(u"min"_s, e.min);
        o.insert(u"max"_s, e.max);
        if (e.type == Type::Number)
            o.insert(u"unit"_s, u"MB"_s);
        if (!e.zeroMeaning.isEmpty())
            o.insert(u"zero_means"_s, e.zeroMeaning);
        if (!e.allMeaning.isEmpty())
            o.insert(u"minus_one_means"_s, e.allMeaning);
    }
    if (e.type == Type::List)
        o.insert(u"items_are"_s, listItemsName(e.list));
    return o;
}

// Every word in the haystack (case folded): the key, titles in both
// languages, section, description, choices.
bool matchesWords(const Entry& e, const QStringList& words)
{
    QString hay = e.key + u' ' + QString::fromUtf8(e.title ? e.title : "") + u' ' + e.titleText() + u' ' + e.section + u' ' + e.about;
    for (const Choice& c : e.choices)
        hay += u' ' + c.value + u' ' + c.meaning + u' ' + QString::fromUtf8(c.label) + u' ' + translated(c.label);
    hay = hay.toCaseFolded();
    return std::ranges::all_of(words, [&](const QString& w) { return hay.contains(w); });
}

bool inSections(const Entry& e, const QStringList& wanted)
{
    if (wanted.isEmpty())
        return true;
    const Section* section = sectionOf(e.section);
    return std::ranges::any_of(wanted, [&](const QString& w) {
        const QString t = w.trimmed();
        return e.section.compare(t, Qt::CaseInsensitive) == 0 || (section && sectionOf(t) == section)
            || (section && (QString::fromUtf8(section->title).contains(t) || section->titleText().contains(t, Qt::CaseInsensitive)));
    });
}

} // namespace

QJsonObject describe(const State& current, const Query& query)
{
    State defaults;
    defaults.settings = Settings::defaults();
    QStringList words;
    for (const QString& w : query.words.toCaseFolded().split(QRegularExpression(u"\\s+"_s), Qt::SkipEmptyParts))
        words.push_back(w);
    QStringList keys;
    for (const QString& k : query.keys)
        keys.push_back(k.trimmed().toCaseFolded());

    QJsonArray list;
    QStringList used;
    for (const Entry& e : catalog()) {
        if (!visible(e) || neverVisible(e.key))
            continue;
        if (!keys.isEmpty() && !keys.contains(e.key.toCaseFolded()))
            continue;
        if (!inSections(e, query.sections) || !matchesWords(e, words))
            continue;
        // Autostart is no setting of the file: no default of Settings to compare with.
        const bool hasDefault = e.key != u"Launcher/Autostart";
        const QJsonObject o = entryJson(e, current, defaults, hasDefault);
        if (query.changedOnly && (!hasDefault || o.value(u"value"_s) == o.value(u"default"_s)))
            continue;
        list.push_back(o);
        if (!used.contains(e.section))
            used.push_back(e.section);
    }
    QJsonArray sectionList;
    for (const Section& s : sections()) {
        if (used.contains(s.id))
            sectionList.push_back(QJsonObject {{u"id"_s, s.id}, {u"title"_s, s.titleText()}});
    }
    return {{u"settings"_s, list}, {u"sections"_s, sectionList}};
}

// ---- changing ----------------------------------------------------------------------------

bool Plan::changed() const
{
    return std::ranges::any_of(items, [](const Item& i) { return i.changed; });
}

bool Plan::askAlways() const
{
    return std::ranges::any_of(items, [](const Item& i) { return i.changed && i.askAlways; });
}

QJsonObject itemJson(const Item& item)
{
    const Entry& e = *item.entry;
    const Section* section = sectionOf(e.section);
    return {{u"key"_s, e.key}, {u"title"_s, e.titleText()}, {u"row_title"_s, e.rowTitleText()}, {u"section"_s, e.section},
        {u"page"_s, section ? QJsonValue(section->page) : QJsonValue()}, {u"tab"_s, e.tab}, {u"old"_s, item.oldValue}, {u"new"_s, item.newValue},
        {u"old_text"_s, item.oldText}, {u"new_text"_s, item.newText}, {u"removed_text"_s, item.removedText},
        {u"added_text"_s, item.addedText}, {u"diff_text"_s, item.diffText}, {u"changed"_s, item.changed},
        {u"ask_always"_s, item.askAlways}, {u"effect"_s, QString::fromLatin1(effectName(e.effect))},
        {u"is_list"_s, e.type == Type::List || e.type == Type::WebShortcuts}};
}

namespace {

// {key, value | add | remove} as the model wrote it.
QString parseChange(const QJsonObject& o, Change& change)
{
    static const QStringList fields {u"key"_s, u"value"_s, u"add"_s, u"remove"_s};
    for (const QString& f : o.keys()) {
        if (!fields.contains(f))
            return u"Unknown field '%1': a change is {key, value} or {key, add} or {key, remove}."_s.arg(f);
    }
    if (!o.value(u"key"_s).isString() || o.value(u"key"_s).toString().trimmed().isEmpty())
        return u"Every change needs a 'key' (from get_settings)."_s;
    change.key = o.value(u"key"_s).toString().trimmed();
    const int given = int(o.contains(u"value"_s)) + int(o.contains(u"add"_s)) + int(o.contains(u"remove"_s));
    if (given != 1)
        return u"A change has exactly one of 'value', 'add' or 'remove'."_s;
    if (o.contains(u"value"_s)) {
        change.kind = Change::Kind::Set;
        change.value = o.value(u"value"_s);
    } else if (o.contains(u"add"_s)) {
        change.kind = Change::Kind::Add;
        change.value = o.value(u"add"_s);
    } else {
        change.kind = Change::Kind::Remove;
        change.value = o.value(u"remove"_s);
    }
    return {};
}

} // namespace

namespace {

// Win顺's own shortcuts, as they are after the batch, are all different: a key
// taken twice would be held by the first only, and the other setting would
// look set and do nothing.
void checkHotkeysDiffer(Plan& plan)
{
    static const QStringList own {u"Launcher/Hotkey"_s, u"Launcher/PanelHotkey"_s, u"Launcher/SettingsHotkey"_s,
        u"Launcher/FolderMenuHotkey"_s, u"Clipboard/Hotkey"_s, u"Clipboard/PastePlainHotkey"_s, u"Favorites/DropPieHotkey"_s};
    for (const Item& item : plan.items) {
        const QString wanted = Settings::normalizedHotkey(item.newValue.toString());
        if (!item.changed || item.entry->type != Type::Hotkey || wanted.isEmpty())
            continue;
        for (const QString& key : own) {
            const Entry* other = find(key);
            if (!other || key.compare(item.entry->key, Qt::CaseInsensitive) == 0)
                continue;
            if (Settings::normalizedHotkey(other->text(plan.result)) == wanted) {
                plan.problems.push_back(u"%1: '%2' is already the shortcut of '%3' (%4); a shortcut can have one use."_s.arg(
                    item.entry->key, item.newValue.toString(), other->titleText(), key));
                break;
            }
        }
    }
}

// The folder menu keeps one way to open it and one place to open it in, as the
// settings window does (GitHub #196): a batch that turns the last off is refused.
void checkFolderMenuOneLeft(Plan& plan)
{
    const auto changed = [&plan](const QString& key) {
        return std::any_of(plan.items.begin(), plan.items.end(), [&key](const Item& item) { return item.changed && item.entry->key == key; });
    };
    const Settings& s = plan.result.settings;
    if (!s.folderMenuDouble && !s.folderMenuMiddle && (changed(u"Launcher/FolderMenuDouble"_s) || changed(u"Launcher/FolderMenuMiddle"_s)))
        plan.problems.push_back(u"Launcher/FolderMenuDouble, Launcher/FolderMenuMiddle: at least one of them stays on."_s);
    // Arke's alone would not do: the program may not be there.
    if (!s.folderMenuExplorer && !s.folderMenuDesktop && (changed(u"Launcher/FolderMenuExplorer"_s) || changed(u"Launcher/FolderMenuDesktop"_s)))
        plan.problems.push_back(u"Launcher/FolderMenuExplorer, Launcher/FolderMenuDesktop: at least one of them stays on."_s);
    if (!s.folderMenuFavoriteFolders && !s.folderMenuFavoriteFiles && !s.folderMenuFavoriteApps
        && !s.folderMenuFavoritePlaces && !s.folderMenuFavoriteCommands
        && (changed(u"Launcher/FolderMenuFavoriteFolders"_s) || changed(u"Launcher/FolderMenuFavoriteFiles"_s)
            || changed(u"Launcher/FolderMenuFavoriteApps"_s) || changed(u"Launcher/FolderMenuFavoritePlaces"_s)
            || changed(u"Launcher/FolderMenuFavoriteCommands"_s))) {
        plan.problems.push_back(
            u"Launcher/FolderMenuFavoriteFolders, Launcher/FolderMenuFavoriteFiles, Launcher/FolderMenuFavoriteApps, "
            u"Launcher/FolderMenuFavoritePlaces, Launcher/FolderMenuFavoriteCommands: at least one of them stays on."_s);
    }
    if (!s.hoverTipsInterface && !s.hoverTipsActions && !s.hoverTipsPaths
        && (changed(u"Appearance/HoverTipsInterface"_s) || changed(u"Appearance/HoverTipsActions"_s)
            || changed(u"Appearance/HoverTipsPaths"_s))) {
        plan.problems.push_back(
            u"Appearance/HoverTipsInterface, Appearance/HoverTipsActions, Appearance/HoverTipsPaths: "
            u"at least one of them stays on (turn off Appearance/HoverTips to disable all non-essential hover tips)."_s);
    }
}

} // namespace

Plan makePlan(const State& current, const QJsonArray& changes, const Env& env)
{
    Plan plan;
    plan.result = current;
    if (changes.isEmpty())
        plan.problems.push_back(u"No changes given."_s);
    QStringList seen;
    int n = 0;
    for (const QJsonValue& value : changes) {
        const QString at = u"change %1"_s.arg(++n);
        if (!value.isObject()) {
            plan.problems.push_back(u"%1: must be an object {key, value}."_s.arg(at));
            continue;
        }
        Change change;
        if (const QString error = parseChange(value.toObject(), change); !error.isEmpty()) {
            plan.problems.push_back(u"%1: %2"_s.arg(at, error));
            continue;
        }
        const Entry* e = find(change.key);
        if (!e || !visible(*e) || neverVisible(e->key)) { // a hidden key is told as one that does not exist
            plan.problems.push_back(u"%1: unknown setting '%2'; keys come from get_settings."_s.arg(at, change.key));
            continue;
        }
        if (!e->writable()) {
            plan.problems.push_back(u"%1 (%2): can only be read, not changed by AI; the user changes it in the settings window."_s.arg(at, e->key));
            continue;
        }
        if (seen.contains(e->key, Qt::CaseInsensitive)) {
            plan.problems.push_back(u"%1 (%2): the same setting twice in one call; combine them."_s.arg(at, e->key));
            continue;
        }
        seen.push_back(e->key);
        Item item;
        item.entry = e;
        item.oldValue = valueOf(*e, current);
        if (const QString error = applyChange(*e, plan.result, change, env); !error.isEmpty()) {
            plan.problems.push_back(u"%1 (%2): %3"_s.arg(at, e->key, error));
            continue;
        }
        item.newValue = valueOf(*e, plan.result);
        item.changed = item.oldValue != item.newValue;
        if (item.changed && e->after)
            e->after(plan.result); // what the settings window's own setter does besides
        item.oldText = textOf(*e, item.oldValue);
        item.newText = textOf(*e, item.newValue);
        fillDiff(item);
        item.askAlways = e->access == Access::AlwaysAsk || (item.changed && widensAccess(*e, item.oldValue, item.newValue));
        plan.items.push_back(std::move(item));
    }
    checkHotkeysDiffer(plan);
    checkFolderMenuOneLeft(plan);
    return plan;
}

} // namespace ws::aisettings
