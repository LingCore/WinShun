#pragma once

#include "HotkeyPresses.h"
#include "HotkeyRecheck.h"
#include "NotificationTurns.h"

#include <QHash>
#include <QString>

#include <windows.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace ws {

// A hidden native window that receives what Qt does not handle for us:
// tray icon events, RegisterHotKey hotkeys, commands from a second instance
// of the app (WM_COPYDATA), drives coming and going (WM_DEVICECHANGE) and
// Windows resuming. It also restores the tray icon when Explorer restarts.
//
// Beside it, a second hidden window ("WinShun.SearchHere") takes a folder
// from Explorer's "search here" (WinShunSearch.exe --search-here, run with
// the user's normal rights, GitHub #20). It alone is open to programs that
// are not elevated, and it takes what that program is run for (a folder or
// file path, a winshun:// link): the commands above (quit, settings) stay
// closed to them.
class MessageWindow {
public:
    struct Callbacks {
        // `time`: when the click or the key press was made, on the 32-bit
        // tick clock (GetMessageTime), not when it got here: a busy moment
        // may hold it up, and whether a window was there to be seen by
        // then decides what a press does (ShortcutAgain, GitHub #111).
        std::function<void(std::uint32_t time)> trayActivated; // left click
        std::function<void(std::uint32_t time)> trayMiddleClicked; // middle click
        std::function<void()> trayMenuRequested; // right click
        std::function<void()> trayMenuSoon; // the right button pressed on the icon: the menu is coming
        std::function<void(int id, std::uint32_t time)> hotkeyPressed;
        std::function<void(const QString&)> commandReceived;
        std::function<void(const QString& folder)> searchHere; // "D:\Work", "\\nas\docs"
        // A double click (or with `middle` a middle click) on blank space in
        // Directory Opus showing `folder`, empty for none (This PC):
        // WinShunSearch.exe --folder-menu (--folder-menu-middle), run by Opus.
        std::function<void(const QString& folder, bool middle)> folderMenu;
        // Files chosen in Explorer's 发送到 › 局域网传输 (WinShunSearch.exe --lan-send, GitHub #180).
        std::function<void(const QStringList& files)> lanSend;
        // Explorer's Win顺 命令 › on a file or a folder (GitHub #61): the command's id (what
        // follows "winshun-command:") and the full path it is run with.
        std::function<void(const QString& id, const QString& path)> runCommand;
        // Explorer's 贴到屏幕（Win顺）on a picture file (GitHub #128): its full path.
        std::function<void(const QString& file)> pinPicture;
        // Explorer's 挂到晾衣绳（Win顺）on a picture file: its full path.
        std::function<void(const QString& file)> hangPicture;
        // A winshun:// link (GitHub #358; WinShunSearch.exe --uri "<link>", the protocol ShellMenu.cpp
        // registers), as it came: the callback reads it (core/WinShunUri.h).
        std::function<void(const QString& link)> uri;
        // Another program's preview of a file (WinShunSearch.exe --preview: Arke's 空格键用的预览程序,
        // a button in Total Commander): its window in front then (may be none), and the full path.
        std::function<void(HWND owner, const QString& path)> preview;
        std::function<void()> sessionEnding; // Windows is logging off / shutting down
        std::function<LRESULT(WPARAM, LPARAM)> deviceChange; // WM_DEVICECHANGE (see VolumeNotifier)
        std::function<void()> shellRestarted; // Explorer started again (its taskbar is back)
        std::function<void()> resumed; // from sleep or hibernation
        // Going to sleep, back from it, fonts added or removed (WM_POWERBROADCAST,
        // WM_FONTCHANGE): what the diagnostics record notes of how windows draw.
        std::function<void(UINT message, WPARAM wParam)> drawingMessage;
        // Something was put on the clipboard, while watchClipboard() is on.
        std::function<void()> clipboardChanged;
    };

    explicit MessageWindow(Callbacks callbacks);
    ~MessageWindow();

    MessageWindow(const MessageWindow&) = delete;
    MessageWindow& operator=(const MessageWindow&) = delete;

    HWND hwnd() const noexcept { return m_hwnd; }

    void showTrayIcon(const QString& tooltip);
    void setTrayTooltip(const QString& tooltip); // the language changed
    // The tray icon in one colour, the taskbar's (monologo), or Win顺's own
    // colours; the one-colour icon follows the taskbar's light or dark mode.
    void setTrayIconMono(bool mono);
    // A red dot in the bottom-right corner of the tray icon when an update is
    // ready to be noticed (Updater::badge).
    void setTrayIconBadge(bool badge);
    // `onClick`: what a click on this notification does (GitHub #99). Every
    // call replaces the one before it, and none clears it, so a click never
    // runs what an earlier notification asked for. `owner`: whose it is,
    // empty for Win顺's own, else a plugin's id (GitHub #113). Win顺's own
    // win: a plugin's waits while one of Win顺's is up and is shown when it
    // goes, its end told or not (NotificationTurns: about 8 seconds at
    // most; the newest waiting; after kHeldMostMs it is dropped). A click
    // right after a plugin's replaced another owner's runs nothing, as which
    // one was clicked cannot be told. Runs on the GUI thread.
    void showNotification(const QString& title, const QString& text, std::function<void()> onClick = {}, const QString& owner = {},
        bool silent = false);
    // The one on the screen, if any; a plugin's waiting is dropped too (it
    // goes before a screenshot or a recording).
    void hideNotification();
    // Whether the tray icon is there: without it no notification shows.
    bool trayVisible() const noexcept { return m_trayVisible; }
    // A plugin's held back longer than this is out of date and dropped.
    static constexpr std::uint64_t kHeldMostMs = 60000;

    // Tells every change of the clipboard (clipboardChanged), by whichever
    // program; off, nothing is asked of Windows. Nothing is read here.
    void watchClipboard(bool on);
    bool registerHotkey(int id, const QString& shortcut); // "Alt+Space", "Ctrl+Shift+F"
    void unregisterHotkey(int id);
    // The id these keys are registered under here (however spelled); 0: none.
    int hotkeyHolder(const QString& shortcut) const;

    // What became of the hotkeys registered here: each is registered again
    // (hotkeycheck::recheck), and the ones Windows had let go are told. Not
    // to be called while the keys are being recorded (they are let go then).
    struct HotkeyCheck {
        int id = 0;
        QString shortcut; // as hotkeys::normalized spells it
        hotkeycheck::State state = hotkeycheck::State::Held;
        DWORD error = 0; // Taken: what RegisterHotKey said
    };
    std::vector<HotkeyCheck> recheckHotkeys();

    // Returns true when another instance received the command.
    static bool sendToRunningInstance(const QString& command);
    static bool parseHotkey(const QString& shortcut, UINT* modifiers, UINT* vk);

private:
    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK searchHereProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT handle(UINT msg, WPARAM wParam, LPARAM lParam);
    bool addTrayIcon();
    void removeTrayIcon();
    void loadIcon(); // m_icon, as m_mono and m_badge say
    void updateTrayIcon();

    Callbacks m_callbacks;
    HWND m_hwnd = nullptr;
    HWND m_searchHere = nullptr;
    HICON m_icon = nullptr;
    bool m_mono = false;
    bool m_badge = false;
    HPOWERNOTIFY m_powerNotify = nullptr; // so that resuming is told on every kind of standby
    bool m_clipboardWatched = false;
    QString m_tooltip;
    std::function<void()> m_onNotificationClick; // of the last showNotification()
    NotificationTurns m_turns; // whose is up
    // A plugin's, held back while one of Win顺's own is up.
    struct Held {
        QString title;
        QString text;
        std::function<void()> onClick;
        QString owner;
        std::uint64_t since = 0; // GetTickCount64
        bool silent = false;
    };
    std::optional<Held> m_held = std::nullopt;
    void holdUntil(std::uint64_t until, std::uint64_t now); // the timer that shows it (showHeld) once Win顺's own goes
    void showHeld(); // the plugin's held back, once Win顺's own is gone
    void dropHeld();
    bool m_trayVisible = false;
    int m_trayRetryCount = 0;
    UINT m_taskbarCreated = 0;
    QHash<int, QString> m_hotkeys; // registered, by id, as hotkeys::normalized spells them
    HotkeyPresses m_hotkeyPresses; // one held down is one press
};

} // namespace ws
