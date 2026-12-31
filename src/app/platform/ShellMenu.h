#pragma once

#include <QList>
#include <QString>

#include <string>

// Explorer's right-click verbs and the winshun:// protocol, run by WinShunSearch.exe (src/stub):
// "用 Win顺 搜索此处" (GitHub #20) on a folder, in a folder's empty space,
// and on a drive (--search-here "<folder>", which hands the folder to
// Win顺); "粘贴为文件" in a folder's empty space and the desktop's
// (--paste-file "<folder>", which pastes the clipboard there as a file
// without Win顺). Classic verbs under HKCU\Software\Classes: no
// administrator needed, the same for an installed and a portable copy; on
// Windows 11 they are under "显示更多选项" (Shift+right-click). They name the
// copy that set them; a copy moved or updated sets them again at its next
// start.
namespace ws::shellmenu {

// Sets the verbs, titled in the language Windows is shown in (not Win顺's own:
// they stand among Explorer's, core/ExplorerLanguage.h), pointing at the
// WinShunSearch.exe beside this program (`on`), or removes the ones this copy
// set (`!on`; another copy's stay). Writes only what differs; Explorer is told
// when anything did.
void apply(bool on);

// The winshun:// links (GitHub #358; core/WinShunUri.h): the protocol under HKCU\Software\Classes\winshun
// runs this copy's WinShunSearch.exe --uri "<link>", which hands the link to Win顺 (a search typed, or
// the settings). `!on` removes it when this copy set it, or the copy that did is gone (another copy's
// stays). Not for a build without the stub; writes only what differs, Windows is told when anything did.
void applyUriProtocol(bool on);

// The same for 粘贴为文件.
void applyPasteFile(bool on);

// 贴到屏幕（Win顺）on a picture file (GitHub #128; --pin-picture "<file>", which hands the file
// to Win顺 for the screenshot plugin to pin). Under SystemFileAssociations\.<extension>\shell for
// each of kPinnablePictureExtensions, so that it stands with the file type's own verbs at the top
// of the menu and runs for .webp, .heic and .avif too. This copy's verbs where earlier versions
// put them (*\shell, SystemFileAssociations\image) go either way. With several pictures chosen
// Explorer runs it once a file, and each is pinned.
void applyPinPicture(bool on);

// 挂到晾衣绳（Win顺）on a picture file, right under 贴到屏幕 (--hang-picture "<file>", which hands
// the file to Win顺 for the screenshot plugin to hang on its 晾衣绳). On the same extensions, in a
// key named so that it comes next after 贴到屏幕's: Explorer lists a key's verbs by their names.
void applyHangPicture(bool on);

// Win顺 命令 › on a file or a folder (GitHub #61): the user's own commands that ask to be there
// (Favorite::fileMenu), each run with the path as its {query}: WinShunSearch.exe --run-command
// <id> "<path>", which hands both to Win顺. A cascade under *\shell and Directory\shell, made
// again when the commands differ from what is written; none: the entry goes.
struct MenuCommand {
    QString id; // what follows "winshun-command:" in the favorite's path
    QString title; // its name
    friend bool operator==(const MenuCommand&, const MenuCommand&) = default;
};
void applyCommands(const QList<MenuCommand>& commands);

// 发送到 › 局域网传输（Win顺）(GitHub #180): a shortcut in the user's SendTo folder to this copy's
// WinShunSearch.exe --lan-send, which Explorer runs once with every file chosen (a verb would run
// once a file). There while the LAN transfer plugin is on; `!on` removes this copy's, and one
// whose program is gone.
void applyLanSend(bool on);
// Same, targeting a specific SendTo directory (for isolated tests).
void applyLanSendIn(const std::wstring& folder, bool on);
// Off the GUI thread: IShellLinkW::SetPath can call ntshrui!NetShareEnum and block for 40 s on
// stalled Server/SMB pipes. Coalesces rapid toggles and keeps only value copies so exit never blocks.
void applyLanSendAsync(bool on);

} // namespace ws::shellmenu
