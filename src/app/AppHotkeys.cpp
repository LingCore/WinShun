// App's shortcuts: registered, pressed, taken by another program; double taps and the actions they start.
#include "App.h"
#include "AppParts.h"
#include "UiLanguage.h"
#include "DoubleTapAction.h"
#include "TrayAction.h"
#include "UiSize.h"
#include "AdminDialogHint.h"
#include "AdminTapHint.h"
#include "platform/OcrPackage.h"
#include "AiBridge.h"
#include "AppCatalog.h"
#include "Backup.h"
#include "BackupFiles.h"
#include "ClipBackupFiles.h"
#include "ScoopInstall.h"
#include "ServiceUpdate.h"
#include "ClipStore.h"
#include "Clipboard.h"
#include "DialogBar.h"
#include "Diagnostics.h"
#include "DisplayDiagnostics.h"
#include "Favorites.h"
#include "FilePreview.h"
#include "QuickLook.h"
#include "DropPie.h"
#include "FolderMenu.h"
#include "HostedExplorer.h"
#include "Host.h"
#include "TranslateText.h"
#include "IndexFolder.h"
#include "KeyChord.h"
#include "KeyPresser.h"
#include "Launcher.h"
#include "LauncherNavigation.h"
#include "LoneAlt.h"
#include "McpServer.h"
#include "McpTools.h"
#include "Mojibake.h"
#include "MovedPlugins.h"
#include "PluginCommands.h"
#include "PluginSettings.h"
#include "PluginUpdates.h"
#include "SavedFile.h"
#include "Secrets.h"
#include "ServiceVolumeAccess.h"
#include "ShortcutAgain.h"
#include "HotkeyTiming.h"
#include "SettingsEditor.h"
#include "SystemCatalog.h"
#include "Tools.h"
#include "TriggerJournal.h"
#include "Unc.h"
#include "UpdatePackage.h"
#include "WebDav.h"
#include "WinShunUri.h"
#include "platform/Credentials.h"
#include "platform/DialogJump.h"
#include "platform/DisplaySetup.h"
#include "platform/SecuritySetup.h"
#include "platform/ExternalPreview.h"
#include "platform/FileDialog.h"
#include "platform/FileManagers.h"
#include "platform/FolderViewHit.h"
#include "platform/Foreground.h"
#include "platform/Http.h"
#include "platform/IniStore.h"
#include "platform/Integrity.h"
#include "platform/KeyListener.h"
#include "platform/MessageWindow.h"
#include "platform/PlainHotkeys.h"
#include "platform/PluginHotkeys.h"
#include "platform/PointerWatch.h"
#include "platform/Power.h"
#include "platform/SelectedText.h"
#include "CaptureSurfaceProtocol.h"
#include "platform/ServiceDialogNav.h"
#include "platform/ServiceKeyListener.h"
#include "platform/TypeToSearch.h"
#include "platform/Shell.h"
#include "SwitchPlugin.h"
#include "platform/TaskbarSearch.h"
#include "platform/WinV.h"
#include "PrintScreen.h" // restorePrintScreen
#include "platform/HotkeyText.h"
#include "FavoritesSettings.h"

#include <QClipboard>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QQuickWindow>

#include <windows.h>

#include <cmath>
#include <thread>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

using namespace appparts;

namespace {

constexpr int kHotkeyId = 1;

constexpr int kCommandHotkeys = 32;

constexpr int kFavoriteHotkeys = 32;

// The service's UIAccess listener answers within this of the key listener's
// start; until then a service that runs is waited for, not told of as missing.
constexpr qint64 kAdminTapSettleMs = 30000;

} // namespace

void App::applyKeyListener(bool force)
{
    if (m_keyListenerMode < 0) return;
    // Double clicks: for File Explorer and the desktop; Directory Opus says
    // so itself. Not when the menu is there for its hotkey alone.
    const bool clickMenu = m_folderMenu && m_settings.folderMenu != u"off"
        && (m_settings.folderMenuExplorer || m_settings.folderMenuDesktop || m_settings.folderMenuArke);
    const bool doubleClicks = clickMenu && m_settings.folderMenuDouble;
    const bool middleClicks = clickMenu && m_settings.folderMenuMiddle;
    // Plain hotkeys (F1, PrintScreen alone) of Win顺's or a plugin's: the
    // service's UIAccess listener holds them back over administrators'
    // windows and tells this one (GitHub #243), double tap or not.
    const std::vector<std::uint32_t> plainKeys = plainkeys::relayed();
    const bool doubleTap = m_settings.anyDoubleTap();
    // Typing surfaces keep the listener's Raw Input alive for Caps Lock's
    // release even when no gesture asks for the keyboard (GitHub #875).
    const bool typing = m_settings.taskbarStartTyping || m_settings.explorerTyping || m_settings.opusTyping
        || m_settings.oneCommanderTyping || m_settings.arkeTyping || m_settings.desktopTyping
        || (m_settings.pasteFileEnabled && m_settings.pasteFileCtrlV) || m_settings.spacePreview
        || (m_settings.dialogBar && m_settings.dialogTyping);
    const int listenTo = (doubleTap ? 1 : 0) | (doubleClicks ? 2 : 0) | (m_dropPie ? 4 : 0) | (middleClicks ? 8 : 0)
        | (plainKeys.empty() ? 0 : 16) | (typing ? 32 : 0);
    {
        const std::scoped_lock lock(m_tapExceptionsMutex);
        m_tapExceptions = m_settings.doubleCtrlExcludedApps;
    }
    if (force || listenTo != m_keyListenerMode) {
        m_serviceKeyListener.reset();
        m_keyListener.reset(); // the process's one mouse registration goes with it first
        m_keyListenerMode = listenTo;
        if (listenTo != 0) {
            // Called on the listener thread: hop to the GUI thread.
            KeyListener::Callbacks callbacks;
            callbacks.spacePassed = [this](HWND front, DWORD time) {
                // Keep ordinary typing in other applications off the GUI queue.
                if (!front || (!folderview::isOpusLister(front) && !folderview::isShellFileDialog(front)
                        && folderview::classifyWindow(front).surface == folderview::Surface::None))
                    return;
                QMetaObject::invokeMethod(this, [this, front, time] {
                    if (m_typing && m_settings.spacePreview)
                        m_typing->checkSpace(front, time);
                }, Qt::QueuedConnection);
            };
            if (typing)
                callbacks.capsLockReleased = [this](DWORD time) {
                    QMetaObject::invokeMethod(this, [this, time] {
                        if (m_typing)
                            m_typing->capsLockReleased(time);
                    }, Qt::QueuedConnection);
                };
            if (doubleTap)
                callbacks.doubleCtrl = [this](const KeyListener::Tap& tap) {
                    // A program made the taps: which keys came, for "it opens by itself".
                    // A few times a run (a key remapped to Ctrl makes every one).
                    static std::atomic<int> logged {0};
                    if (!tap.sent.empty() && logged.fetch_add(1) < 10)
                        qWarning().noquote() << "Double tap partly sent by a program:" << QString::fromStdString(tap.sent);
                    // Counted only by a release and press no finger makes
                    // that quick: held up by a program's slow hook (GitHub #111).
                    static std::atomic<int> queued {0};
                    if (tap.queuedMs && queued.fetch_add(1) < 10)
                        qWarning() << "Double tap: its first press seemed" << tap.queuedMs
                                   << "ms long, let go as the second was pressed: both waited behind a program's slow "
                                      "keyboard hook";
                    // With the tap's own time: how long it waited for the
                    // GUI thread, and whether the launcher was there to be
                    // seen before it (GitHub #111).
                    QMetaObject::invokeMethod(this, [this, tap] { onDoubleCtrl(tap); }, Qt::QueuedConnection);
                };
            if (doubleTap) // an administrator's window keeps its keys from this listener (GitHub #606)
                callbacks.keysUnseenIn = &integrity::higherThanOurs;
            if (doubleTap) // a browser would take the keyboard to its menu on a double Alt's taps
                callbacks.keepLoneAltFrom = [this](HWND window) {
                    wchar_t name[64] {};
                    const int length = ::GetClassNameW(window, name, static_cast<int>(std::size(name)));
                    if (length <= 0 || !loneAltTakesKeyboard({name, static_cast<std::size_t>(length)}))
                        return false;
                    // Where the double tap does nothing, Alt stays the program's.
                    const QString program = foreground::programOf(window);
                    const std::scoped_lock lock(m_tapExceptionsMutex);
                    return !m_tapExceptions.contains(program, Qt::CaseInsensitive);
                };
            if (doubleTap) // a double tap that came to nothing, for the journal
                callbacks.note = [this](const KeyListener::Note& note) {
                    QMetaObject::invokeMethod(this, [this, note] { journalTapNote(note); }, Qt::QueuedConnection);
                };
            if (FolderMenu* menu = doubleClicks ? m_folderMenu.get() : nullptr)
                callbacks.doubleClick = [menu](HWND window, POINT pt) { menu->doubleClicked(window, pt); };
            if (FolderMenu* menu = middleClicks ? m_folderMenu.get() : nullptr)
                callbacks.middleClick = [menu](HWND window, POINT pt) { menu->doubleClicked(window, pt, true); };
            if (DropPie* pie = m_dropPie.get()) {
                callbacks.dragMenu = [pie](POINT pt, HWND capture, DWORD pid) { pie->summoned(pt, capture, pid); };
                callbacks.leftButtonUp = [pie] { pie->buttonReleased(); };
                callbacks.dragMenuPage = [pie](bool back) { pie->pageKey(back); };
                // Another program's hotkey has the key: the pie never comes (GitHub #150).
                callbacks.dragKeyRefused = [this](unsigned, unsigned long error) {
                    QMetaObject::invokeMethod(this, [this, error] {
                        m_dropPieKeyRefused = error;
                        if (error == ERROR_HOTKEY_ALREADY_REGISTERED && m_messages && keyTakenFirstTime())
                            m_messages->showNotification(DropPie::keyTakenTitle(), DropPie::keyTakenText());
                    }, Qt::QueuedConnection);
                };
            }
            callbacks.plainHotkey = [this](std::uint32_t vk, bool sent) {
                QMetaObject::invokeMethod(this, [this, vk, sent] { onPlainHotkey(vk, sent); }, Qt::QueuedConnection);
            };
            callbacks.log = [](const std::string& line) { qWarning().noquote() << QString::fromStdString(line); };
            m_keyListener = std::make_unique<KeyListener>(std::move(callbacks));
            m_keyListenerMade.start();
            if ((doubleTap || !plainKeys.empty()) && m_keyListener->isActive())
                m_serviceKeyListener = std::make_unique<ServiceKeyListener>(m_keyListener->window(),
                    [this, listener = m_keyListener.get()](DWORD pid) {
                        listener->setServiceProcess(pid);
                        // Its first heartbeat follows at once: the settings'
                        // line about it is right again after that.
                        QMetaObject::invokeMethod(
                            this, [this] { QTimer::singleShot(1500ms, this, &App::refreshDoubleTapNote); }, Qt::QueuedConnection);
                    },
                    plainKeys);
        }
    }
    if (m_keyListener) {
        using Keys = KeyListener::Keys;
        using Side = DoubleTapDetector::Side;
        const auto pairOf = [](QStringView key) {
            return key == u"ctrl" ? Keys::Ctrl : key == u"alt" ? Keys::Alt : key == u"shift" ? Keys::Shift : Keys::None;
        };
        // The search's key and the clipboard's own: a pair with its side, or
        // one without a pair.
        const QString clipboard = m_settings.clipboardTapKey();
        const Keys search = m_settings.doubleCtrl ? pairOf(m_settings.doubleTapKey) : Keys::None;
        const Keys own = pairOf(tapkey::family(clipboard));
        const std::uint32_t other = tapkey::virtualKey(clipboard);
        m_keyListener->setOtherKey(other);
        m_keyListener->setKeys(search | own | (other ? Keys::Other : Keys::None));
        m_keyListener->setSide(Side::Both);
        if (search != Keys::None)
            m_keyListener->setSide(m_settings.doubleCtrlKey == u"left" ? Side::Left
                    : m_settings.doubleCtrlKey == u"right"            ? Side::Right
                                                                      : Side::Both,
                search);
        // Both on one pair: each keeps to its own side (onDoubleCtrl tells them apart).
        if (own != Keys::None)
            m_keyListener->setSide(own == search                    ? Side::Both
                    : tapkey::side(clipboard) == u'l'             ? Side::Left
                    : tapkey::side(clipboard) == u'r'             ? Side::Right
                                                                  : Side::Both,
                own);
    }
    // With double tap paused in games: whether a hidden pointer was Windows'
    // doing for typing, by the keys the listener saw (GameGuard, GitHub #111).
    if (m_keyListener && doubleTap && m_settings.doubleCtrlPauseInGames) {
        if (!m_pointerWatch)
            m_pointerWatch = std::make_unique<PointerWatch>([this](std::uint32_t atOrBefore) {
                return m_keyListener ? m_keyListener->keyDownAtOrBefore(atOrBefore) : std::nullopt;
            });
    } else {
        m_pointerWatch.reset();
    }
}

void App::plainHotkeysChanged()
{
    m_plainHotkeysPending = false;
    if (m_keyListenerMode < 0)
        return;
    // Keys where there were none, or none left: the listener made, or let
    // go of, as applyKeyListener has it. Other keys: started anew with them.
    const std::vector<std::uint32_t> keys = plainkeys::relayed();
    if (keys.empty() == ((m_keyListenerMode & 16) == 0) && m_serviceKeyListener)
        m_serviceKeyListener->setKeys(keys);
    else
        applyKeyListener();
}

void App::onPlainHotkey(std::uint32_t vk, bool sent)
{
    const bool delivered = plainkeys::deliver(vk);
    // Which key, for "the screenshot key does nothing over that program"; a few times a run.
    static int logged = 0;
    if (logged < 10 || !delivered) {
        ++logged;
        qInfo().noquote() << u"Plain hotkey vk 0x%1 over an administrator's window, from the service's listener%2%3"_s
                                 .arg(vk, 2, 16, QChar(u'0'))
                                 .arg(sent ? u" (sent by a program)"_s : QString())
                                 .arg(delivered ? QString() : u": no longer registered here"_s);
    }
}

QString App::listenForCopilot()
{
    m_copilotKey = std::make_unique<CopilotKey>([this](DWORD time) {
        QMetaObject::invokeMethod(this, [this, time] {
            if (!m_copilotKey || recordingHotkey())
                return;
            const auto pressedAt = tickTime(time, ::GetTickCount64());
            beginTrigger(TriggerSource::Hotkey, pressedAt);
            toggleLauncher(true, pressedAt);
        }, Qt::QueuedConnection);
    });
    const DWORD error = m_copilotKey->error();
    if (!error)
        return {};
    m_copilotKey.reset();
    qWarning("Copilot key: listener installation failed (error %lu)", error);
    diagnostics::record(u"copilot-key"_s, {{u"stage"_s, u"install"_s}, {u"error"_s, static_cast<qint64>(error)}});
    return tr("无法监听 Copilot 键（错误 %1）。请重新录制或换一个快捷键。若仍有问题，请导出 WinShun-diagnostics.zip。").arg(error);
}

void App::applyHotkey()
{
    m_copilotKey.reset();
    m_messages->unregisterHotkey(kHotkeyId);
    m_messages->unregisterHotkey(kPanelHotkeyId);
    m_messages->unregisterHotkey(kSettingsHotkeyId);
    m_messages->unregisterHotkey(kDropPieHotkeyId);
    if (recordingHotkey())
        return; // the keys being pressed must reach the settings window
    const auto registerChord = [this](int id, const QString& raw, const QString& settingKey) {
        const QString chord = raw.trimmed();
        QString error;
        if (!chord.isEmpty() && !m_messages->registerHotkey(id, chord)) {
            const DWORD reason = ::GetLastError();
            UINT modifiers = 0;
            UINT vk = 0;
            if (!MessageWindow::parseHotkey(chord, &modifiers, &vk))
                error = tr("无法识别“%1”，请重新设置。").arg(chord);
            else if (id == kHotkeyId && reason == ERROR_HOTKEY_ALREADY_REGISTERED
                && hotkeys::isCopilot(chord) && hotkeyHolder(chord).isEmpty() && m_keyListenerMode >= 0)
                error = listenForCopilot();
            else
                error = hotkeyTakenMessage(chord);
        }
        noteApplyProblem(settingKey, error);
        if (!settingsShown() && !error.isEmpty() && !m_aiApplying)
            m_messages->showNotification(tr("快捷键不可用"), error);
        return error;
    };
    const QString hotkey = m_settings.hotkey.trimmed();
    const QString hotkeyError = registerChord(kHotkeyId, hotkey, u"Launcher/Hotkey"_s);
    // Over a program run as administrator only a hotkey with a modifier
    // comes (docs/pitfalls.md): the one AdminTapHint names.
    UINT hotkeyModifiers = 0;
    UINT hotkeyKey = 0;
    m_hotkeyOverAdmin = !m_copilotKey && !hotkey.isEmpty() && hotkeyError.isEmpty()
        && MessageWindow::parseHotkey(hotkey, &hotkeyModifiers, &hotkeyKey)
        && (hotkeyModifiers & (MOD_ALT | MOD_CONTROL | MOD_SHIFT | MOD_WIN)) != 0;
    const QString panelError = registerChord(kPanelHotkeyId, m_settings.panelHotkey, u"Launcher/PanelHotkey"_s);
    const QString settingsError = registerChord(kSettingsHotkeyId, m_settings.settingsHotkey, u"Launcher/SettingsHotkey"_s);
    const QString pieError = registerChord(kDropPieHotkeyId, m_settings.dropPie ? m_settings.dropPieHotkey : QString(),
        u"Favorites/DropPieHotkey"_s);
    if (m_settingsEditor) {
        m_settingsEditor->setHotkeyError(hotkeyError); // shown next to the shortcut
        m_settingsEditor->setPanelHotkeyError(panelError);
        m_settingsEditor->setSettingsHotkeyError(settingsError);
        m_settingsEditor->setDropPieHotkeyError(pieError);
    }
}

// A registered hotkey is Windows' to keep, and a program only learns that one
// is gone when its keys stop coming: after a sleep Alt+Space did nothing while
// the tray icon went on working (GitHub #736). Each is registered again; the
// ones Windows had let go are told, in the log and the diagnostics (which of
// "all along", "the keys were free" and "another program holds them" it was
// is what the next report needs). One another program holds is given its
// error as at start: the key's row in the settings and a notification, which
// say why it does not work. Not while keys are recorded: they are let go then.
void App::recheckHotkeys(const QString& when, bool recordAlways)
{
    if (!m_messages || recordingHotkey())
        return;
    QStringList restored;
    QStringList taken;
    qsizetype held = 0;
    for (const MessageWindow::HotkeyCheck& check : m_messages->recheckHotkeys()) {
        switch (check.state) {
        case hotkeycheck::State::Held: ++held; break;
        case hotkeycheck::State::Restored: restored.append(check.shortcut); break;
        case hotkeycheck::State::Taken: taken.append(check.shortcut); break;
        }
    }
    if (!recordAlways && restored.isEmpty() && taken.isEmpty())
        return;
    diagnostics::record(u"hotkeys-recheck"_s,
        {{u"when"_s, when}, {u"held"_s, static_cast<int>(held)}, {u"restored"_s, restored.join(u' ')},
            {u"taken"_s, taken.join(u' ')}});
    if (!restored.isEmpty() || !taken.isEmpty()) {
        qWarning().noquote() << "Hotkeys at" << when << ": gone and registered again:" << restored
                             << "- gone, another program holds them:" << taken;
    }
    if (!taken.isEmpty())
        applyRecordingHotkey(); // every family again: the ones that fail say so
}

void App::applyFolderMenuHotkey()
{
    m_messages->unregisterHotkey(kFolderMenuHotkeyId);
    if (recordingHotkey())
        return; // the keys being pressed must reach the settings window
    const QString hotkey = m_settings.folderMenuHotkey.trimmed();
    QString hotkeyError;
    if (!hotkey.isEmpty() && !m_messages->registerHotkey(kFolderMenuHotkeyId, hotkey)) {
        UINT modifiers = 0;
        UINT vk = 0;
        hotkeyError = MessageWindow::parseHotkey(hotkey, &modifiers, &vk)
            ? hotkeyTakenMessage(hotkey)
            : tr("无法识别“%1”，请重新设置。").arg(hotkey);
    }
    noteApplyProblem(u"Launcher/FolderMenuHotkey"_s, hotkeyError);
    if (m_settingsEditor)
        m_settingsEditor->setFolderMenuHotkeyError(hotkeyError); // shown next to the shortcut
    if (!settingsShown() && !hotkeyError.isEmpty() && !m_aiApplying)
        m_messages->showNotification(tr("快捷键不可用"), hotkeyError);
}

// 粘贴为纯文本 anywhere (GitHub #408), with the history on or off.
void App::applyPastePlainHotkey()
{
    m_messages->unregisterHotkey(kPastePlainHotkeyId);
    if (recordingHotkey())
        return; // the keys being pressed must reach the settings window
    const QString hotkey = m_settings.pastePlainHotkey.trimmed();
    QString hotkeyError;
    if (!hotkey.isEmpty() && !m_messages->registerHotkey(kPastePlainHotkeyId, hotkey)) {
        UINT modifiers = 0;
        UINT vk = 0;
        hotkeyError = MessageWindow::parseHotkey(hotkey, &modifiers, &vk)
            ? hotkeyTakenMessage(hotkey)
            : tr("无法识别“%1”，请重新设置。").arg(hotkey);
    }
    noteApplyProblem(u"Clipboard/PastePlainHotkey"_s, hotkeyError);
    if (m_settingsEditor)
        m_settingsEditor->setPastePlainHotkeyError(hotkeyError); // shown next to the shortcut
    if (!settingsShown() && !hotkeyError.isEmpty() && !m_aiApplying)
        m_messages->showNotification(tr("快捷键不可用"), hotkeyError);
}

void App::pressFavoriteKeys(const QString& command, const QString& name, HWND target)
{
    if (!m_keyPresser) {
        m_keyPresser = std::make_unique<KeyPresser>();
        connect(m_keyPresser.get(), &KeyPresser::failed, this, [this](const QString& title, const QString& why) {
            m_messages->showNotification(title, why);
        });
    }
    if (const std::optional<keychord::Chord> chord = keychord::ofCommand(command))
        m_keyPresser->press(*chord, target, name);
    else // written by a newer Win顺, or by hand
        m_messages->showNotification(tr("没有按下“%1”").arg(name), tr("这个快捷键读不了，请在“设置 › 收藏夹”里重新录制。"));
}

void App::applyClipboardHotkeys()
{
    m_messages->unregisterHotkey(kWinVHotkeyId);
    m_messages->unregisterHotkey(kClipboardHotkeyId);
    // The digits first: one that is the clipboard's hotkey now is let go of
    // before that is registered (and all of them while one is recorded).
    applyQuickPasteHotkeys();
    applyEntryHotkeys(); // after the digits, which they must not be
    if (recordingHotkey())
        return; // the keys being pressed must reach the settings window
    const bool winV = m_settings.clipboardWinV && m_messages->registerHotkey(kWinVHotkeyId, u"Win+V"_s);
    QString state = u"off"_s;
    if (m_settings.clipboardWinV) {
        state = winV ? u"on"_s : m_winVRegistryFailed ? u"failed"_s : u"waiting"_s; // waiting: Explorer still has it
    } else if (winv::releasedByExplorer(L'V')) {
        // A V that is not ours: Win+V is dead until it goes. Failed: taking it
        // out (还给 Windows, or ours as the switch went off) was not written.
        state = m_winVRegistryFailed ? u"failed"_s : u"blocked"_s;
    } else if (m_messages->registerHotkey(kWinVHotkeyId, u"Win+V"_s)) {
        m_messages->unregisterHotkey(kWinVHotkeyId); // nobody has it: Explorer takes it back when it restarts
        state = u"releasing"_s;
    }
    const QString hotkey = m_settings.clipboardHotkey.trimmed();
    QString hotkeyError;
    const bool custom = !hotkey.isEmpty() && m_messages->registerHotkey(kClipboardHotkeyId, hotkey);
    if (!hotkey.isEmpty() && !custom) {
        UINT modifiers = 0;
        UINT vk = 0;
        hotkeyError = MessageWindow::parseHotkey(hotkey, &modifiers, &vk)
            ? hotkeyTakenMessage(hotkey)
            : tr("无法识别“%1”，请重新设置。").arg(hotkey);
    }
    m_winVState = state;
    noteApplyProblem(u"Clipboard/Hotkey"_s, hotkeyError);
    m_clipboardShortcut = winV ? u"Win+V"_s : custom ? hotkey : QString();
    m_clipboard->setState(m_settings.clipboard, m_clipboardPaused, m_clipboardShortcut);
    if (m_settingsEditor) {
        m_settingsEditor->setWinVState(state, winv::canRestartExplorer());
        m_settingsEditor->setClipboardHotkeyError(hotkeyError);
    }
    if (!settingsShown() && !hotkeyError.isEmpty() && !m_aiApplying) {
        m_messages->showNotification(tr("快捷键不可用"), hotkeyError);
    }
}

void App::applyQuickPasteHotkeys()
{
    if (!m_messages)
        return;
    // Only what changes is let go of or registered: one unregistered for a
    // moment, even to be registered again at once, lets that chord through
    // to the program in front (a browser's Ctrl+4 goes to its fourth tab,
    // GitHub #195). One still held is let go of only once it is up (at most
    // kDrainCapMs): its auto-repeats would be a fresh press there (#175).
    const QString& keys = m_settings.clipboardQuickPaste;
    const bool recording = recordingHotkey();
    const bool wanted = !recording && m_settings.clipboard && (keys == u"ctrl" || keys == u"alt");
    const QString modifier = keys == u"ctrl" ? u"Ctrl"_s : u"Alt"_s;
    const bool suspended = quickPasteSuspended();
    m_quickPasteSuspended = suspended;
    const unsigned own = wanted ? ownNumberDigits(keys) : 0;
    const bool sameChord = m_quickPasteChord == keys;
    const auto down = [](int vk) { return (::GetAsyncKeyState(vk) & 0x8000) != 0; };
    const int heldModifier = m_quickPasteChord == u"alt" ? VK_MENU : VK_CONTROL;
    const bool waitedEnough = m_quickPasteHeldSince.isValid()
        && m_quickPasteHeldSince.elapsed() >= static_cast<qint64>(hotkeysteps::kDrainCapMs);
    // Those registered: kept, held on to, or let go of.
    unsigned held = 0;
    m_quickPasteKeys = 0;
    for (int n = 1; n <= 9; ++n) {
        const unsigned bit = 1u << n;
        if (!(m_quickPasteRegistered & bit))
            continue;
        if (wanted && !(own & bit) && sameChord && !suspended) { // as it is
            m_quickPasteKeys |= bit;
        } else if (!waitedEnough && down(heldModifier) && down('0' + n)) {
            held |= bit; // pastes nothing, until let go
        } else {
            m_messages->unregisterHotkey(kQuickPasteHotkeyId + n);
            m_quickPasteRegistered &= ~bit;
        }
    }
    // The rest: registered, or found taken. Another chord only once the old
    // one's digits are all let go of.
    QStringList unavailable;
    for (int n = 1; wanted && (sameChord || !held) && n <= 9; ++n) {
        const unsigned bit = 1u << n;
        if (m_quickPasteRegistered & bit)
            continue;
        const QString chord = modifier + u'+' + QString::number(n);
        if ((own & bit) || !m_messages->registerHotkey(kQuickPasteHotkeyId + n, chord)) {
            unavailable.append(chord);
        } else if (suspended) {
            m_messages->unregisterHotkey(kQuickPasteHotkeyId + n); // free: the window in front has them
        } else {
            m_quickPasteRegistered |= bit;
            m_quickPasteKeys |= bit;
        }
    }
    if (!m_quickPasteRegistered)
        m_quickPasteChord.clear();
    else if (sameChord || !held)
        m_quickPasteChord = keys;
    if (!held) {
        m_quickPasteHeldSince.invalidate();
    } else if (!std::exchange(m_quickPasteRetrying, true)) {
        if (!m_quickPasteHeldSince.isValid())
            m_quickPasteHeldSince.start();
        QTimer::singleShot(std::chrono::milliseconds(hotkeysteps::kPollMs), this, [this] {
            m_quickPasteRetrying = false;
            applyQuickPasteHotkeys();
        });
    }
    // For a report (GitHub #195): a window of ours active with another
    // program in front (no longer suspending), the clipboard active with its
    // window hidden, a digit held on to. Written as it begins and ends.
    const QWindow* focus = QGuiApplication::focusWindow();
    DWORD pid = 0;
    ::GetWindowThreadProcessId(::GetForegroundWindow(), &pid);
    const bool foregroundOurs = pid == ::GetCurrentProcessId();
    const bool staleActive = m_clipboard->active() && !(m_clipWindow && m_clipWindow->isVisible());
    const bool odd = held || (focus && !foregroundOurs) || staleActive;
    const QString state = u"%1 %2 %3 %4"_s.arg(m_quickPasteKeys).arg(held).arg(suspended).arg(odd);
    if ((odd || m_quickPasteOdd) && state != std::exchange(m_quickPasteLogged, state)) {
        m_quickPasteOdd = odd;
        diagnostics::record(u"clipboard-quick-paste-keys"_s,
            {{u"keys"_s, static_cast<qint64>(m_quickPasteKeys)}, {u"held"_s, static_cast<qint64>(held)},
             {u"suspended"_s, suspended}, {u"chord"_s, keys}, {u"recording"_s, recording},
             {u"focus"_s, focus ? QString::fromLatin1(focus->metaObject()->className()) + u' ' + focus->objectName() : QString()},
             {u"clipboardActive"_s, m_clipboard->active()}, {u"clipboardShown"_s, !staleActive},
             {u"foregroundOurs"_s, foregroundOurs}});
    }
    const QString error = unavailable.isEmpty() ? QString()
        : tr("%1 已被其他快捷键占用，这几条无法直接粘贴；其余数字仍可用。可更换组合键，或调整冲突的快捷键。")
              .arg(unavailable.join(tr("、")));
    noteApplyProblem(u"Clipboard/QuickPaste"_s, error);
    if (m_settingsEditor) {
        m_settingsEditor->setClipboardQuickPasteError(error);
        if (QGuiApplication::focusWindow())
            m_settingsEditor->refreshNumberKeys();
    }
}

namespace {

// An entry as the settings name it beside its shortcut: its note, else its
// first line (dots for one kept from view); what it is, under that.
std::pair<QString, QString> entryLabel(const Clip& clip)
{
    const auto shortened = [](QString text) {
        text = text.trimmed().section(u'\n', 0, 0).trimmed();
        return text.size() > 30 ? text.left(30) + u'…' : text; // one line in the settings' row
    };
    QString what;
    switch (clip.kind) {
    case ClipKind::Image:
        what = App::tr("图片 %1 × %2").arg(clip.width).arg(clip.height);
        break;
    case ClipKind::Files: {
        const QStringList files = clip.files();
        what = files.size() == 1 ? App::tr("文件") : App::tr("%Ln 个文件", nullptr, static_cast<int>(files.size()));
        break;
    }
    case ClipKind::Link:
        what = App::tr("链接");
        break;
    case ClipKind::Path:
        what = App::tr("路径");
        break;
    default:
        what = App::tr("文字 · %Ln 字", nullptr, static_cast<int>(std::min<qint64>(clip.textLength, std::numeric_limits<int>::max())));
        break;
    }
    QString title;
    if (!clip.note.isEmpty())
        title = clip.note;
    else if (clip.masked)
        title = u"\u2022\u2022\u2022\u2022\u2022\u2022"_s;
    else if (clip.kind == ClipKind::Files)
        title = QFileInfo(clip.files().value(0)).fileName();
    else if (clip.kind == ClipKind::Image && clip.searchText().trimmed().isEmpty())
        title = App::tr("图片");
    else
        title = shortened(clip.kind == ClipKind::Image ? clip.searchText() : clip.text);
    return {title.isEmpty() ? what : title, what};
}

} // namespace

void App::applyEntryHotkeys()
{
    if (!m_messages || !m_clipStore || !m_clipboard)
        return;
    const bool recording = recordingHotkey();
    // Wanted: every entry's keys, while the history is on and none recorded.
    std::vector<std::pair<qint64, QString>> wanted;
    if (!recording && m_settings.clipboard && m_clipStore->isOpen())
        wanted = m_clipboard->entryHotkeys();
    const auto wants = [&](qint64 clip) {
        return std::ranges::find(wanted, clip, &std::pair<qint64, QString>::first);
    };
    // Let go of those gone or changed; the rest stay registered as they are.
    std::erase_if(m_entryHotkeys, [&](const EntryHotkey& h) {
        const auto w = wants(h.clip);
        if (w != wanted.end() && w->second == h.keys)
            return false;
        m_messages->unregisterHotkey(h.id);
        return true;
    });
    if (recording) // the keys being pressed must reach the settings window; told again once done
        return;
    // Win顺's own shortcuts, a plugin command's among them: an entry's keys are never one of them.
    QStringList own = m_settings.globalHotkeys();
    for (const Settings::CommandHotkey& h : std::as_const(m_commandHotkeys))
        own.append(h.keys);
    if (m_settings.clipboardQuickPaste == u"ctrl" || m_settings.clipboardQuickPaste == u"alt") {
        const QString modifier = m_settings.clipboardQuickPaste == u"ctrl" ? u"Ctrl"_s : u"Alt"_s;
        for (int n = 1; n <= 9; ++n)
            own.append(modifier + u'+' + QString::number(n));
    }
    QHash<qint64, QString> errors;
    for (const auto& [clip, keys] : wanted) {
        if (std::ranges::find(m_entryHotkeys, clip, &EntryHotkey::clip) != m_entryHotkeys.end())
            continue;
        if (own.contains(keys, Qt::CaseInsensitive)) {
            errors.insert(clip, tr("%1 已是 Win顺 自己的快捷键，请换一个。").arg(keys));
            continue;
        }
        int id = kEntryHotkeyId;
        while (id < kEntryHotkeyId + kEntryHotkeys && std::ranges::find(m_entryHotkeys, id, &EntryHotkey::id) != m_entryHotkeys.end())
            ++id;
        if (id == kEntryHotkeyId + kEntryHotkeys) {
            errors.insert(clip, tr("最多 %1 条内容可以设快捷键，这一条没有生效。").arg(kEntryHotkeys));
            continue;
        }
        if (!m_messages->registerHotkey(id, keys)) {
            UINT modifiers = 0;
            UINT vk = 0;
            errors.insert(clip, MessageWindow::parseHotkey(keys, &modifiers, &vk)
                    ? hotkeyTakenMessage(keys)
                    : tr("无法识别“%1”，请重新设置。").arg(keys));
            continue;
        }
        m_entryHotkeys.push_back({id, clip, keys});
    }
    // Told once: what did not work before is not news.
    QStringList fresh;
    for (auto it = errors.cbegin(); it != errors.cend(); ++it) {
        if (m_entryHotkeyErrors.value(it.key()) != it.value())
            fresh.append(it.value());
    }
    m_entryHotkeyErrors = std::move(errors);
    QStringList all;
    for (const QString& error : std::as_const(m_entryHotkeyErrors))
        all.append(error);
    all.sort();
    noteApplyProblem(u"Clipboard/EntryHotkeys"_s, all.join(u' '));
    if (m_settingsEditor)
        m_settingsEditor->setClipboardEntryHotkeys(entryHotkeyRows());
    if (!settingsShown() && !fresh.isEmpty() && !m_aiApplying)
        m_messages->showNotification(tr("剪贴板条目的快捷键不可用"), fresh.join(u'\n'));
}

void App::applyPluginHotkeysSuspended()
{
    if (!m_pluginKeyRelay)
        return;
    const bool recording = recordingHotkey();
    const auto failed = m_pluginKeyRelay->setSuspended(recording);
    for (const auto& [owner, errors] : failed) {
        if (owner != kCommandKeysOwner && owner != kFavoriteKeysOwner)
            setPluginHotkeyErrors(owner, errors);
    }
}

void App::applyCommandHotkeys()
{
    if (!m_pluginHost || !m_pluginKeyRelay)
        return;
    const plugin::Catalog& catalog = m_pluginHost->catalog();
    const bool recording = recordingHotkey();
    const auto normalizedKeys = [](const Settings::CommandHotkey& h) { return hotkeys::normalized(h.keys); };
    QHash<QString, QString> errors;
    QList<Settings::CommandHotkey> wanted;
    QStringList titles; // of `wanted`: what each is called on its card
    // None while a shortcut is recorded: the keys being pressed must reach the settings window.
    if (!recording) {
        // Win顺's own shortcuts: a command's keys are never one of them.
        QStringList own;
        for (const QString& keys : m_settings.globalHotkeys())
            own.append(hotkeys::normalized(keys));
        if (m_settings.clipboard && (m_settings.clipboardQuickPaste == u"ctrl" || m_settings.clipboardQuickPaste == u"alt")) {
            for (int n = 1; n <= 9; ++n)
                own.append(hotkeys::normalized(m_settings.clipboardQuickPaste + u'+' + QString::number(n)));
        }
        for (const Settings::CommandHotkey& h : m_settings.commandHotkeys()) {
            // Of a plugin not installed (yet) or not running, or a command a
            // newer version dropped: kept in the settings, nothing to
            // register and nothing to say.
            const plugin::Entry* entry = catalog.find(h.plugin);
            if (!entry || !entry->manifest || !catalog.enabled(h.plugin))
                continue;
            const auto command = std::ranges::find(entry->manifest->commands, h.command, &plugin::Command::id);
            if (command == entry->manifest->commands.end())
                continue;
            const QString row = h.plugin + u'/' + h.command;
            const QString keys = normalizedKeys(h);
            // The plugin keeps these very keys for this command itself: one
            // shortcut, not two asking Windows for the same keys.
            if (const auto kept = m_pluginCommandKeys.constFind(h.plugin);
                    kept != m_pluginCommandKeys.cend() && !keys.isEmpty() && hotkeys::normalized(kept->value(h.command)) == keys)
                continue;
            const qsizetype holder = std::ranges::find(wanted, keys, normalizedKeys) - wanted.begin();
            if (command->shortcutRuns.isEmpty() && catalog.keywordsOf(h.plugin, h.command).isEmpty())
                errors.insert(row, tr("这个命令现在没有可用的关键字，快捷键打不开它，请先设好关键字。"));
            else if (own.contains(keys))
                errors.insert(row, tr("%1 已是 Win顺 自己的快捷键，请换一个。").arg(h.keys));
            else if (m_clipStore && m_clipStore->isOpen() && m_clipStore->hotkeyEntry(h.keys) != 0)
                errors.insert(row, tr("%1 已用于剪贴板里的一条内容，请换一个。").arg(h.keys));
            else if (holder < wanted.size())
                errors.insert(row, tr("%1 已用于“%2”，请换一个。").arg(h.keys, titles.at(holder)));
            else if (std::ranges::any_of(m_favoriteHotkeys, [&](const FavoriteHotkey& f) { return hotkeys::normalized(f.keys) == keys; }))
                errors.insert(row, tr("%1 已用于收藏夹里的一项，请换一个。").arg(h.keys));
            else if (wanted.size() == kCommandHotkeys)
                errors.insert(row, tr("最多 %1 个命令可以设快捷键，这一个没有生效。").arg(kCommandHotkeys));
            else {
                const QString title = command->title.pick(m_language);
                titles.append(title.isEmpty() ? entry->manifest->name.pick(m_language) : title);
                wanted.append(h);
            }
        }
    }
    QStringList keys;
    for (const Settings::CommandHotkey& h : std::as_const(wanted))
        keys.append(h.keys);
    // Only what changed is let go of or registered (PluginHotkeys::replace).
    const QJsonObject failed = m_pluginKeyRelay->replace(kCommandKeysOwner, keys);
    wanted.removeIf([&](const Settings::CommandHotkey& h) {
        const auto code = failed.constFind(h.keys);
        if (code == failed.constEnd())
            return false;
        errors.insert(h.plugin + u'/' + h.command, code->toInt() == int(ERROR_INVALID_PARAMETER)
                ? tr("无法识别“%1”，请重新设置。").arg(h.keys)
                : hotkeyTakenMessage(h.keys));
        return true;
    });
    m_commandHotkeys = std::move(wanted);
    if (recording)
        return; // let go of for the recording: what was said of them stands
    updateScreenshotPlugin(); // the screenshot's shortcuts the settings name
    // Told once: what did not work before is not news.
    QStringList fresh;
    QStringList all;
    for (auto it = errors.cbegin(); it != errors.cend(); ++it) {
        if (m_commandHotkeyErrors.value(it.key()) != it.value())
            fresh.append(it.value());
        all.append(it.value());
    }
    all.sort();
    m_commandHotkeyErrors = std::move(errors);
    noteApplyProblem(u"Plugins/CommandHotkeys"_s, all.join(u' '));
    if (m_settingsEditor)
        m_settingsEditor->plugins()->setCommandHotkeyErrors(m_commandHotkeyErrors);
    if (!settingsShown() && !fresh.isEmpty() && !m_aiApplying)
        m_messages->showNotification(tr("插件命令的快捷键不可用"), fresh.join(u'\n'));
}

bool App::recordingHotkey() const
{
    return (m_settingsEditor && m_settingsEditor->recordingHotkey()) || (m_launcher && m_launcher->recordingHotkey());
}

void App::applyRecordingHotkey()
{
    applyHotkey();
    applyClipboardHotkeys();
    applyTaskbarHotkeys();
    applyFolderMenuHotkey();
    applyPastePlainHotkey();
    applyPluginHotkeysSuspended();
    applyCommandHotkeys();
    applyFavoriteHotkeys(); // last: a favorite's keys are not a command's
    updateDialogHotkey();
}

void App::applyFavoriteHotkeys()
{
    // Not while the app is still being made (the plugins are set up before
    // its message window is): it is asked again once they are read.
    if (!m_pluginKeyRelay || !m_favorites || !m_messages)
        return;
    const bool recording = recordingHotkey();
    QHash<QString, QString> errors;
    QList<FavoriteHotkey> wanted;
    QStringList names; // of `wanted`
    // None while a shortcut is recorded: the keys being pressed must reach the settings window.
    if (!recording) {
        QStringList own;
        for (const QString& keys : m_settings.globalHotkeys())
            own.append(hotkeys::normalized(keys));
        if (m_settings.clipboard && (m_settings.clipboardQuickPaste == u"ctrl" || m_settings.clipboardQuickPaste == u"alt")) {
            for (int n = 1; n <= 9; ++n)
                own.append(hotkeys::normalized(m_settings.clipboardQuickPaste + u'+' + QString::number(n)));
        }
        for (const Favorite& f : m_favorites->items()) {
            if (f.hotkey.isEmpty() || f.pressesKeys())
                continue;
            const QString row = f.path.toCaseFolded();
            const QString keys = hotkeys::normalized(f.hotkey);
            const qsizetype holder
                = std::ranges::find(wanted, keys, [](const FavoriteHotkey& h) { return hotkeys::normalized(h.keys); }) - wanted.begin();
            if (keys.isEmpty())
                errors.insert(row, tr("无法识别“%1”，请重新设置。").arg(f.hotkey));
            else if (own.contains(keys))
                errors.insert(row, tr("%1 已是 Win顺 自己的快捷键，请换一个。").arg(f.hotkey));
            else if (m_clipStore && m_clipStore->isOpen() && m_clipStore->hotkeyEntry(f.hotkey) != 0)
                errors.insert(row, tr("%1 已用于剪贴板里的一条内容，请换一个。").arg(f.hotkey));
            else if (std::ranges::any_of(m_commandHotkeys, [&](const Settings::CommandHotkey& h) { return hotkeys::normalized(h.keys) == keys; }))
                errors.insert(row, tr("%1 已用于一个插件命令，请换一个。").arg(f.hotkey));
            else if (holder < wanted.size())
                errors.insert(row, tr("%1 已用于“%2”，请换一个。").arg(f.hotkey, names.at(holder)));
            else if (wanted.size() == kFavoriteHotkeys)
                errors.insert(row, tr("最多 %1 个收藏可以设快捷键，这一个没有生效。").arg(kFavoriteHotkeys));
            else {
                names.append(f.name);
                wanted.append({f.path, f.hotkey});
            }
        }
    }
    QStringList keys;
    for (const FavoriteHotkey& h : std::as_const(wanted))
        keys.append(h.keys);
    // Only what changed is let go of or registered (PluginHotkeys::replace).
    const QJsonObject failed = m_pluginKeyRelay->replace(kFavoriteKeysOwner, keys);
    wanted.removeIf([&](const FavoriteHotkey& h) {
        const auto code = failed.constFind(h.keys);
        if (code == failed.constEnd())
            return false;
        errors.insert(h.path.toCaseFolded(), code->toInt() == int(ERROR_INVALID_PARAMETER)
                ? tr("无法识别“%1”，请重新设置。").arg(h.keys)
                : hotkeyTakenMessage(h.keys));
        return true;
    });
    m_favoriteHotkeys = std::move(wanted);
    if (recording)
        return; // let go of for the recording: what was said of them stands
    // Told once: what did not work before is not news.
    QStringList fresh;
    QStringList all;
    for (auto it = errors.cbegin(); it != errors.cend(); ++it) {
        if (m_favoriteHotkeyErrors.value(it.key()) != it.value())
            fresh.append(it.value());
        all.append(it.value());
    }
    all.sort();
    m_favoriteHotkeyErrors = std::move(errors);
    noteApplyProblem(u"Favorites/Hotkeys"_s, all.join(u' '));
    if (m_settingsEditor)
        m_settingsEditor->favorites()->setHotkeyErrors(m_favoriteHotkeyErrors);
    // Recorded over a result's row, the box itself says why (savingHotkey).
    if (!settingsShown() && !fresh.isEmpty() && !m_aiApplying && !(m_launcher && m_launcher->savingHotkey()))
        m_messages->showNotification(tr("收藏的快捷键不可用"), fresh.join(u'\n'));
}

void App::openPluginFavorite(const QString& path)
{
    const qsizetype at = m_favorites ? m_favorites->indexOf(path) : -1;
    if (at < 0 || !m_launcher)
        return;
    SearchResults rows {pluginFavoriteRow(m_favorites->items()[at])};
    m_launcher->fillPluginFavorites(rows);
    // A command kept: the launcher with its keyword typed, as its row's Enter.
    if (const QString words = m_launcher->performPluginFavorite(rows.first()); !words.isEmpty()) {
        m_launcher->setScope(Launcher::All);
        showLauncher(words);
    }
}

void App::favoriteHotkey(const QString& keys)
{
    const auto pressed = std::ranges::find(m_favoriteHotkeys, keys, &FavoriteHotkey::keys);
    const qsizetype index = pressed == m_favoriteHotkeys.end() || !m_favorites ? -1 : m_favorites->indexOf(pressed->path);
    if (index < 0 || !m_launcher || !m_window)
        return; // gone since it was registered: the next apply lets its keys go
    const Favorite favorite = m_favorites->items()[index]; // a copy: opening it may change the list
    const std::uint64_t at = ::GetTickCount64();
    beginTrigger(TriggerSource::Hotkey, at);
    if (favorite.kind != Favorite::Kind::Folder) {
        if (m_triggers)
            m_triggers->decided("favorite");
        if (favorite.kind == Favorite::Kind::Plugin)
            openPluginFavorite(favorite.path);
        else
            m_launcher->openFavoriteAway(favorite.path);
        return;
    }
    const QString typed = navigation::browseQuery(favorite.path);
    // Pressed again with the box still in that folder: it closes what it
    // opened, as the launcher's own shortcut does. Not a press made before
    // the window was there to be seen (seenBy, GitHub #111).
    if (launcherShown() && !clipboardInCharge() && m_window->isActive()
        && m_launcher->query().startsWith(typed, Qt::CaseInsensitive) && seenBy(m_launcherRevealedAt, at)) {
        hideLauncher();
        if (m_triggers)
            m_triggers->decided("hide");
        return;
    }
    if (clipboardInCharge())
        hideClipboard();
    if (m_triggers)
        m_triggers->decided("favorite", TriggerWindow::Launcher);
    m_launcher->browseNewest(favorite.path);
    showLauncher(typed);
    if (!m_launcherReveal.pending())
        openingSeen(TriggerWindow::Launcher);
}

void App::setPluginHotkeyErrors(const QString& owner, const QJsonObject& errors)
{
    const QString prefix = owner + u'/';
    m_settingHotkeyErrors.removeIf([&](QHash<QString, QString>::iterator it) { return it.key().startsWith(prefix); });
    for (auto it = errors.constBegin(); it != errors.constEnd(); ++it) {
        const QString key = hotkeys::normalized(it.key());
        m_settingHotkeyErrors.insert(prefix + (key.isEmpty() ? it.key().trimmed() : key), it->toInt() == int(ERROR_INVALID_PARAMETER)
                ? tr("无法识别“%1”，请重新设置。").arg(it.key())
                : hotkeyTakenMessage(it.key()));
    }
    if (m_settingsEditor)
        m_settingsEditor->plugins()->setSettingHotkeyErrors(m_settingHotkeyErrors);
}

QString App::hotkeyHolder(const QString& keys) const
{
    if (m_copilotKey && hotkeys::isCopilot(keys))
        return tr("“呼出搜索框”");
    if (const int id = m_messages ? m_messages->hotkeyHolder(keys) : 0) {
        if (id == kHotkeyId)
            return tr("“呼出搜索框”");
        if (id == kPanelHotkeyId)
            return tr("“搜索面板”");
        if (id == kSettingsHotkeyId)
            return tr("“打开设置”");
        if (id == kDropPieHotkeyId)
            return tr("“收藏圆盘”");
        if (id == kWinVHotkeyId || id == kClipboardHotkeyId)
            return tr("“剪贴板”");
        if (id == kFolderMenuHotkeyId)
            return tr("“文件夹菜单”");
        if (id == kPastePlainHotkeyId)
            return tr("“粘贴为纯文本”");
        if (id > kQuickPasteHotkeyId && id <= kQuickPasteHotkeyId + 9)
            return tr("剪贴板的数字粘贴");
        if (id >= kEntryHotkeyId && id < kEntryHotkeyId + kEntryHotkeys)
            return tr("剪贴板里的一条内容");
        return tr("Win顺 的另一项功能");
    }
    const QString owner = m_pluginKeyRelay ? m_pluginKeyRelay->holder(keys) : QString();
    if (owner.isEmpty() || !m_pluginHost)
        return {};
    const QString normal = hotkeys::normalized(keys);
    if (owner == kFavoriteKeysOwner) {
        for (const FavoriteHotkey& h : m_favoriteHotkeys) {
            if (const qsizetype at = m_favorites ? m_favorites->indexOf(h.path) : -1; at >= 0 && hotkeys::normalized(h.keys) == normal)
                return tr("收藏“%1”").arg(m_favorites->items()[at].name);
        }
        return tr("Win顺 的另一项功能");
    }
    // A command's name: a shortcut of its own, or one its plugin keeps.
    const auto commandNamed = [&](const QString& id, const QString& commandId) {
        const plugin::Entry* entry = m_pluginHost->catalog().find(id);
        if (!entry || !entry->manifest)
            return QString();
        const auto command = std::ranges::find(entry->manifest->commands, commandId, &plugin::Command::id);
        if (command == entry->manifest->commands.end())
            return QString();
        const QString title = command->title.pick(m_language);
        return u"“%1”"_s.arg(title.isEmpty() ? entry->manifest->name.pick(m_language) : title);
    };
    if (owner == kCommandKeysOwner) {
        for (const Settings::CommandHotkey& h : m_commandHotkeys) {
            if (hotkeys::normalized(h.keys) == normal)
                return commandNamed(h.plugin, h.command);
        }
        return tr("Win顺 的另一项功能");
    }
    if (const auto kept = m_pluginCommandKeys.constFind(owner); kept != m_pluginCommandKeys.cend()) {
        for (auto it = kept->cbegin(); it != kept->cend(); ++it) {
            if (hotkeys::normalized(it.value()) == normal)
                return commandNamed(owner, it.key());
        }
    }
    const plugin::Entry* entry = m_pluginHost->catalog().find(owner);
    return entry && entry->manifest ? tr("插件“%1”").arg(entry->manifest->name.pick(m_language)) : QString();
}

QString App::hotkeyTakenMessage(const QString& keys) const
{
    const QString who = hotkeyHolder(keys);
    return who.isEmpty() ? tr("“%1” 已被其他程序或系统占用，请换一个。").arg(keys)
                         : tr("“%1” 已用于%2，请换一个。").arg(keys, who);
}

void App::setPluginCommandKeys(const QString& id, const QHash<QString, QString>& commands)
{
    const auto had = m_pluginCommandKeys.constFind(id);
    if (had == m_pluginCommandKeys.cend() ? commands.isEmpty() : *had == commands)
        return;
    if (commands.isEmpty())
        m_pluginCommandKeys.remove(id);
    else
        m_pluginCommandKeys.insert(id, commands);
    // A copy of those keys recorded on the plugin's card says nothing more,
    // and kept, would be a second shortcut once the plugin's own is changed.
    bool dropped = false;
    for (PluginConfig& config : m_settings.plugins) {
        if (config.id != id)
            continue;
        dropped = config.hotkeys.removeIf([&](const std::pair<QString, QString>& h) {
            const QString own = hotkeys::normalized(commands.value(h.first));
            return !own.isEmpty() && own == hotkeys::normalized(h.second);
        }) > 0 || dropped;
    }
    if (dropped) {
        m_settings.save();
        if (m_settingsEditor)
            m_settingsEditor->setSettings(m_settings);
    }
    if (m_settingsEditor)
        m_settingsEditor->plugins()->setOwnShortcuts(m_pluginCommandKeys);
    applyCommandHotkeys();
}

void App::commandHotkey(const QString& keys)
{
    const auto pressed = std::ranges::find(m_commandHotkeys, keys, &Settings::CommandHotkey::keys);
    if (pressed == m_commandHotkeys.end() || !m_pluginHost || !m_launcher || !m_window)
        return;
    // A command that says what its shortcut runs (the screenshot's 开始截图):
    // that, at once, as Enter on its row, no search box in between (#647).
    if (const QString item = shortcutRuns(m_pluginHost->catalog(), pressed->plugin, pressed->command); !item.isEmpty()) {
        const QString link = u"winshun:plugin/%1/%2/%3"_s.arg(pressed->plugin, pressed->command, item);
        beginTrigger(TriggerSource::Hotkey, ::GetTickCount64());
        if (m_triggers)
            m_triggers->decided("command");
        m_launcher->performPluginLink(link);
        return;
    }
    const QString keyword = m_pluginHost->catalog().keywordsOf(pressed->plugin, pressed->command).value(0);
    if (keyword.isEmpty())
        return; // gone since it was registered: the next apply says so
    const QString typed = keyword + u' ';
    const std::uint64_t at = ::GetTickCount64();
    beginTrigger(TriggerSource::Hotkey, at);
    // Pressed again with its keyword still typed: it closes what it opened,
    // as the launcher's own shortcut does. Not a press made before the
    // window was there to be seen (seenBy, GitHub #111).
    if (launcherShown() && !clipboardInCharge() && m_window->isActive()
        && m_launcher->query().startsWith(typed, Qt::CaseInsensitive) && seenBy(m_launcherRevealedAt, at)) {
        hideLauncher();
        if (m_triggers)
            m_triggers->decided("hide");
        return;
    }
    // Translate's and the like: the words selected in the program in front
    // come along (GitHub #725). Read before the search box takes the front.
    const plugin::Command* command = commandOf(m_pluginHost->catalog(), pressed->plugin, pressed->command);
    DWORD front = 0;
    ::GetWindowThreadProcessId(::GetForegroundWindow(), &front);
    if (command && command->shortcutTakesSelection && front != ::GetCurrentProcessId()) {
        // With nothing selected, and in a program slow to answer Ctrl+C, the
        // box opens first; words that come later go into it if it still
        // stands as opened.
        const auto open = [self = QPointer<App>(this), typed, asked = ++m_selectionAsk,
                              opened = std::make_shared<bool>(false)](const QString& words) {
            if (!self || asked != self->m_selectionAsk) // a later press reads for itself
                return;
            if (!std::exchange(*opened, true)) {
                self->openCommand(typed, words);
            } else if (!words.isEmpty() && self->m_launcher->query() == typed
                && (self->launcherShown() || self->m_launcherReveal.pending())) {
                self->m_launcher->setQuery(typed + words);
                self->selectWords(typed, words);
            }
        };
        selection::run({{u"copy"_s, true}},
            [open](const mcp::ToolResult& result) { open(result.structured.value(u"text"_s).toString().simplified()); },
            [open] { open({}); });
        return;
    }
    openCommand(typed, {});
}

void App::openCommand(const QString& typed, const QString& words)
{
    if (!m_launcher || !m_window)
        return;
    if (clipboardInCharge())
        hideClipboard();
    if (m_triggers)
        m_triggers->decided("command", TriggerWindow::Launcher);
    showLauncher(typed + words);
    if (!words.isEmpty())
        selectWords(typed, words);
    if (!m_launcherReveal.pending())
        openingSeen(TriggerWindow::Launcher);
}

// The words that came with a command's shortcut selected, so that typing
// replaces them: backwards, and from the start, so that a long text does not
// scroll the keyword out of sight.
void App::selectWords(const QString& typed, const QString& words)
{
    emit m_launcher->selectionRequested(0, 0);
    emit m_launcher->selectionRequested(static_cast<int>(typed.size() + words.size()), static_cast<int>(typed.size()));
}

QVariantList App::entryHotkeyRows() const
{
    QVariantList rows;
    if (!m_clipStore || !m_clipStore->isOpen())
        return rows;
    std::vector<const Clip*> listed;
    for (const Clip& c : m_clipStore->clips()) {
        if (!c.hotkey.isEmpty() || c.id == m_entryHotkeyPending)
            listed.push_back(&c);
    }
    // In the order they were first copied: rows that stay put as entries are pasted.
    std::ranges::sort(listed, {}, &Clip::id);
    for (const Clip* c : listed) {
        const auto [title, detail] = entryLabel(*c);
        const QString error = m_entryHotkeyRefused.first == c->id ? m_entryHotkeyRefused.second
                                                                   : m_entryHotkeyErrors.value(c->id);
        rows.append(QVariantMap {{u"id"_s, c->id}, {u"title"_s, title}, {u"detail"_s, detail},
            {u"hotkey"_s, c->hotkeyText()}, {u"local"_s, c->panelOnly()}, {u"error"_s, error}});
    }
    return rows;
}

void App::showEntryHotkeySettings(qint64 id)
{
    const Clip* clip = m_clipStore->isOpen() ? m_clipStore->clip(id) : nullptr;
    if (!clip)
        return;
    m_entryHotkeyPending = clip->hotkey.isEmpty() ? id : 0;
    m_entryHotkeyRefused = {};
    if (m_settingsEditor)
        m_settingsEditor->setClipboardEntryHotkeys(entryHotkeyRows());
    showSettings([id](QQuickWindow* window) {
        QMetaObject::invokeMethod(window, "showClipboardEntryHotkey", Q_ARG(QVariant, QVariant(id)));
    });
}

void App::setEntryHotkey(qint64 id, const QString& hotkey)
{
    const QString keys = hotkey.trimmed();
    const Clip* clip = m_clipStore->isOpen() ? m_clipStore->clip(id) : nullptr;
    if (!clip)
        return;
    m_entryHotkeyRefused = {};
    // Keys another entry has, or one of Win顺's own: refused, and said why beside it.
    if (const qint64 other = m_clipStore->hotkeyEntry(keys); other != 0 && other != id) {
        m_entryHotkeyRefused = {id, tr("%1 已用于“%2”，请换一个，或先去掉那一条的快捷键。")
                                        .arg(keys, entryLabel(*m_clipStore->clip(other)).first)};
    } else if (!keys.isEmpty()
        && (m_settings.globalHotkeys().contains(keys, Qt::CaseInsensitive)
            || std::ranges::any_of(m_commandHotkeys, [&](const Settings::CommandHotkey& h) {
                   return hotkeys::normalized(h.keys) == hotkeys::normalized(keys);
               })
            || std::ranges::any_of(m_favoriteHotkeys, [&](const FavoriteHotkey& f) {
                   return hotkeys::normalized(f.keys) == hotkeys::normalized(keys);
               }))) {
        m_entryHotkeyRefused = {id, tr("%1 已是 Win顺 自己的快捷键，请换一个。").arg(keys)};
    } else {
        if (keys.isEmpty() && m_entryHotkeyPending == id)
            m_entryHotkeyPending = 0;
        if (!keys.isEmpty())
            m_entryHotkeyPending = 0; // listed for its keys now
        m_clipStore->setHotkey(id, keys);
        m_clipboard->historyChanged(); // its row, its group (固定), and applyEntryHotkeys
    }
    if (m_settingsEditor)
        m_settingsEditor->setClipboardEntryHotkeys(entryHotkeyRows());
}

bool App::quickPasteSuspended() const
{
    if (m_clipboard->active())
        return true; // over the program in front too: its rows have the digits (KeyRouter)
    if (!QGuiApplication::focusWindow())
        return false;
    DWORD pid = 0;
    ::GetWindowThreadProcessId(::GetForegroundWindow(), &pid);
    return pid == ::GetCurrentProcessId();
}

void App::applyTaskbarHotkeys()
{
    m_messages->unregisterHotkey(kWinSHotkeyId);
    m_messages->unregisterHotkey(kScreenClipHotkeyId);
    if (recordingHotkey())
        return; // the keys being pressed must reach the settings window
    const bool wanted = m_settings.taskbarWinS || m_settings.winShiftS;
    const bool winS = wanted && m_messages->registerHotkey(kWinSHotkeyId, u"Win+S"_s);
    QString state = u"off"_s;
    if (wanted) {
        state = winS ? (m_settings.taskbarWinS ? u"on"_s : u"lent"_s) : m_winSRegistryFailed ? u"failed"_s : u"waiting"_s; // waiting: Explorer still has it
    } else if (winv::releasedByExplorer(L'S')) {
        // An S that is not ours: Win+S and Win+Shift+S are dead until it goes.
        // Failed: taking it out (还给 Windows, or ours) was not written.
        state = m_winSRegistryFailed ? u"failed"_s : u"blocked"_s;
    } else if (m_messages->registerHotkey(kWinSHotkeyId, u"Win+S"_s)) {
        m_messages->unregisterHotkey(kWinSHotkeyId); // nobody has it: Explorer takes it back when it restarts
        state = u"releasing"_s;
    }
    // Explorer let go of every Win+S key, the screen capture's too: started
    // from here while Win+S is ours. Not while it goes back (releasing):
    // held as the new Explorer starts, it would be gone for good, Explorer
    // registers its keys once.
    // A plugin's shortcut (the screenshot's), if it is that very chord, wins.
    const QString screenClip = hotkeys::normalized(u"Win+Shift+S"_s);
    const bool pluginHas = std::ranges::any_of(m_pluginHotkeys, [&](const auto& entry) {
        return std::ranges::any_of(entry.second, [&](const QString& key) { return hotkeys::normalized(key) == screenClip; });
    });
    if (winS && !pluginHas)
        m_messages->registerHotkey(kScreenClipHotkeyId, u"Win+Shift+S"_s);
    m_winSState = state;
    if (m_settingsEditor)
        m_settingsEditor->setWinSState(state, winv::canRestartExplorer());
}

void App::openWindowsSearch()
{
    // The shell's own item for it: SearchHost on Windows 11, the search app on Windows 10.
    shell::openUrl(u"shell:::{2559a1f8-21d7-11d4-bdaf-00c04f60b9f0}"_s);
}

QString App::winShiftSState() const
{
    if (m_restartingExplorer)
        return u"busy"_s;
    if (m_winSState == u"on")
        return u"taken"_s;
    return m_winSState == u"lent" || m_winSState == u"waiting" ? m_winSState : u"windows"_s;
}

QString App::takeWinShiftS()
{
    if (m_restartingExplorer)
        return winShiftSState();
    const auto keep = [this](bool on) {
        m_settings.winShiftS = on;
        m_settings.save();
        if (m_settingsEditor)
            m_settingsEditor->setSettings(m_settings);
        m_winSRegistryFailed = !winv::reconcile(L'S', m_settings.taskbarWinS || on);
        applyTaskbarHotkeys();
    };
    if (!m_settings.winShiftS)
        keep(true);
    if (m_winSRegistryFailed) {
        qWarning() << "Win+Shift+S: Explorer's DisabledHotkeys could not be written";
        keep(false);
        return u"failed"_s;
    }
    if (m_winSState == u"waiting" && winv::canRestartExplorer())
        restartExplorer();
    return winShiftSState();
}

void App::giveBackWinShiftS()
{
    if (!m_settings.winShiftS || m_restartingExplorer)
        return;
    if (!m_settings.taskbarWinS) {
        giveBackWinKey(u"S"_s);
        return;
    }
    m_settings.winShiftS = false; // Win+S stays Win顺's, and so does the letter
    m_settings.save();
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings);
}

void App::toggleAtTaskbar(bool clicked)
{
    if (launcherShown() && m_window->isActive()) {
        hideLauncher();
        return;
    }
    // Clicking the button took the keyboard from the launcher, which went
    // away for it: that click closes the launcher, it does not open it
    // again. The button's program starts on the release, 0.1–0.3 s later.
    if (clicked && m_launcherHidden.isValid() && m_launcherHidden.elapsed() < 500)
        return;
    if (!clicked && m_searchBoxShown) // Win+S: into Win顺's box, as Windows' own goes into its box
        showLauncherInBox();
    else
        showLauncher({}, taskbar::locate(clicked));
}

void App::startScreenClip()
{
    // Not started from here, where it would run elevated: the taskbar
    // button's program starts it with the user's rights, as Explorer does.
    const QString button = QCoreApplication::applicationDirPath() + u"/WinShunSearch.exe"_s;
    if (QFileInfo::exists(button))
        shell::run(u'"' + QDir::toNativeSeparators(button) + u"\" --screenclip"_s);
    else
        shell::openUrl(u"ms-screenclip:///?source=HotKey"_s);
}

void App::clipCaptured(const ClipCapture& capture)
{
    if (!m_settings.clipboard || m_clipboardPaused)
        return; // turned off since the watcher read it
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    std::optional<ClipStore::AddDeduplicated> dedup;
    const qint64 id = m_clipStore->add(capture, now, &dedup);
    if (id != 0 && dedup && !capture.initial) {
        diagnostics::record(u"clipboard-dedup"_s, {
            {u"kind"_s, static_cast<int>(capture.kind)},
            {u"text_len"_s, static_cast<qint64>(capture.text.size())},
            {u"keeps_duplicates"_s, m_settings.clipboardDuplicates},
            {u"pinned"_s, dedup->group == ClipStore::kPinned},
            {u"grouped"_s, dedup->group != 0},
            {u"masked"_s, dedup->masked},
            {u"has_note"_s, dedup->hasNote},
            {u"age_ms"_s, std::max<qint64>(0, now - dedup->previousUsed)},
        });
    }
    m_clipboard->historyChanged();
    if (m_settingsEditor)
        m_settingsEditor->setClipboardCount(static_cast<int>(m_clipStore->clips().size()));
    if (!capture.initial) // what was there already as the watching began is no copy
        soundCopy();
}

void App::soundCopy()
{
    if (m_settings.clipboardCopySound && m_settings.clipboard && !m_clipboardPaused && m_copySound.due(CopySound::userIdle()))
        CopySound::play();
}

void App::restartExplorer()
{
    if (m_restartingExplorer)
        return;
    m_restartingExplorer = true;
    releaseWinChordsForExplorer();
    // Seconds of waiting for Explorer to end and to start again: not on the
    // GUI thread.
    if (m_explorerRestart.joinable())
        m_explorerRestart.join(); // the last one, over already
    m_explorerRestart = std::jthread([self = QPointer<App>(this)] {
        const bool back = winv::restartExplorer();
        QMetaObject::invokeMethod(qApp, [self, back] {
            if (self)
                self->explorerRestarted(back);
        }, Qt::QueuedConnection);
    });
}

void App::releaseWinChordsForExplorer()
{
    const std::pair<int, QString> ours[] = {
        {kHotkeyId, m_settings.hotkey},
        {kPanelHotkeyId, m_settings.panelHotkey},
        {kSettingsHotkeyId, m_settings.settingsHotkey},
        {kDropPieHotkeyId, m_settings.dropPieHotkey},
        {kFolderMenuHotkeyId, m_settings.folderMenuHotkey},
        {kClipboardHotkeyId, m_settings.clipboardHotkey},
        {kPastePlainHotkeyId, m_settings.pastePlainHotkey},
        {kWinVHotkeyId, u"Win+V"_s},
        {kWinSHotkeyId, u"Win+S"_s},
        {kScreenClipHotkeyId, u"Win+Shift+S"_s},
    };
    for (const auto& [id, chord] : ours) {
        UINT modifiers = 0;
        UINT vk = 0;
        if (!MessageWindow::parseHotkey(chord.trimmed(), &modifiers, &vk) || !(modifiers & MOD_WIN) || (vk != 'S' && vk != 'V'))
            continue;
        // A letter in DisabledHotkeys is one Explorer leaves alone.
        if (!winv::releasedByExplorer(static_cast<wchar_t>(vk)))
            m_messages->unregisterHotkey(id);
    }
    // The plugins' too (a screenshot on Win+Shift+S): held, the new Explorer
    // would not get them. The plugin asks for them again when it next applies its keys.
    if (m_pluginKeyRelay && !winv::releasedByExplorer(L'S'))
        m_pluginKeyRelay->letGo({u"Win+S"_s, u"Win+Shift+S"_s});
    if (m_pluginKeyRelay && !winv::releasedByExplorer(L'V'))
        m_pluginKeyRelay->letGo({u"Win+V"_s});
}

void App::giveBackWinKey(const QString& letter)
{
    const wchar_t key = letter == u"V" ? L'V' : letter == u"S" ? L'S' : L'\0';
    if (key == L'\0')
        return;
    if (key == L'S' && m_settings.winShiftS) {
        m_settings.winShiftS = false;
        m_settings.save();
        if (m_settingsEditor)
            m_settingsEditor->setSettings(m_settings);
    }
    const bool ok = winv::giveBack(key);
    if (key == L'V') {
        m_winVRegistryFailed = !ok;
        applyClipboardHotkeys();
    } else {
        m_winSRegistryFailed = !ok;
        applyTaskbarHotkeys();
    }
    if (ok && winv::canRestartExplorer())
        restartExplorer();
}

void App::applyWinKeyedHotkeys()
{
    applyHotkey();
    applyFolderMenuHotkey();
    applyPastePlainHotkey();
}

void App::explorerRestarted(bool back)
{
    m_restartingExplorer = false;
    if (!back && winv::canRestartExplorer()) {
        m_messages->showNotification(tr("没能重启资源管理器"), tr("注销后重新登录 Windows 也能生效。"));
    } else if (!back) {
        m_messages->showNotification(tr("资源管理器没有重新启动"),
            tr("按 Ctrl+Shift+Esc 打开任务管理器，选“运行新任务”，输入 explorer 启动它；注销后重新登录也行。"));
    }
    // Win+V and Win+S are free once the old Explorer is gone; the new one
    // also says when it is up (shellRestarted).
    applyClipboardHotkeys();
    applyTaskbarHotkeys();
    if (!back)
        applyWinKeyedHotkeys(); // no new Explorer to race
}

// The pie's key held by another program's hotkey: told the first time only,
// ever; the diagnostics keep it (drop_pie, GitHub #150).
bool App::keyTakenFirstTime()
{
    // No tray icon: nothing would show (MessageWindow), so not told yet.
    if (m_settings.dropPieKeyTakenTold || !m_messages || !m_messages->trayVisible())
        return false;
    m_settings.dropPieKeyTakenTold = true;
    m_settings.save();
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings); // its copy must not forget it with its next change
    return true;
}

void App::updateNumberKeys()
{
    updateNumberKeyHook();
    const unsigned own = ownNumberDigits(m_settings.numberKeys);
    m_launcher->setNumberKeysLeft(own);
    if (m_dialogBar)
        m_dialogBar->setNumberKeysLeft(own);
}

// The window in front decides: the launcher's and the bar's number keys, or
// the clipboard's when it took the focus (over a program that keeps it, its
// KeyRouter takes them). Asked again each time, as programs start and end:
// no hook while no other program holds one of the digits.
void App::updateNumberKeyHook()
{
    const QWindow* front = QGuiApplication::focusWindow();
    const QString keys = !front ? QString()
        : front == m_window || (front == m_barWindow && m_dialogBar) ? m_settings.numberKeys
        : front == m_clipWindow && m_settings.clipboard        ? m_settings.clipboardNumberKeys
                                                                : QString();
    const auto modifier = keys == u"alt" ? numberkeys::Modifier::Alt : numberkeys::Modifier::Ctrl;
    const unsigned digits
        = keys == u"ctrl" || keys == u"alt" ? numberkeys::heldMask(modifier) & ~ownNumberDigits(keys) : 0u;
    // One Windows refused (no hook) is tried again.
    if (m_numberKeyHook && m_numberKeyHook->isActive() && m_numberKeyHook->modifier() == modifier
        && m_numberKeyHook->digits() == digits)
        return;
    if (m_numberKeyHook && m_numberKeyHook->isActive()) {
        // A digit it took still down (Ctrl+1 opened a row and hid the
        // launcher) stays its own until let go: alone, its repeats would be
        // the other program's hotkey. One still draining before it: gone.
        m_numberKeyHook->drain();
        m_drainingNumberKeyHook = std::move(m_numberKeyHook);
        m_drainingNumberKeyRun = m_numberKeyRun;
        QTimer::singleShot(2s, this, [this, run = m_drainingNumberKeyRun] {
            if (m_drainingNumberKeyRun == run)
                m_drainingNumberKeyHook.reset(); // a key held that long is the program's again
        });
    }
    m_numberKeyHook.reset(); // one Windows refused
    if (!digits)
        return;
    const std::uint64_t run = ++m_numberKeyRun;
    m_numberKeyHook = std::make_unique<numberkeys::Hook>(modifier, digits,
        [this](const numberkeys::Hook::Key& key) {
            QMetaObject::invokeMethod(this, [this, key] { numberKeyHooked(key); }, Qt::QueuedConnection);
        },
        [this, run] {
            QMetaObject::invokeMethod(this, [this, run] {
                if (m_drainingNumberKeyRun == run)
                    m_drainingNumberKeyHook.reset();
            }, Qt::QueuedConnection);
        });
}

// As the window's own key, to the item with the focus in it.
void App::numberKeyHooked(const numberkeys::Hook::Key& key)
{
    QWindow* window = QGuiApplication::focusWindow();
    if (!m_numberKeyHook || !window)
        return;
    QKeyEvent event(key.press ? QEvent::KeyPress : QEvent::KeyRelease, Qt::Key_0 + key.digit, key.modifiers,
                    key.scanCode, key.vk, 0, QString(), key.autoRepeat);
    QCoreApplication::sendEvent(window, &event);
}

unsigned App::ownNumberDigits(const QString& keys) const
{
    if (keys != u"ctrl" && keys != u"alt")
        return 0;
    QStringList own = m_settings.globalHotkeys();
    for (const auto& [plugin, shortcuts] : m_pluginHotkeys) // the screenshot's, say
        own << shortcuts;
    const QString modifier = keys == u"ctrl" ? u"Ctrl"_s : u"Alt"_s;
    unsigned digits = 0;
    for (int n = 1; n <= 9; ++n) {
        UINT modifiers = 0, vk = 0;
        MessageWindow::parseHotkey(modifier + u'+' + QString::number(n), &modifiers, &vk);
        const bool mine = std::ranges::any_of(own, [&](const QString& shortcut) {
            UINT otherModifiers = 0, otherVk = 0;
            return MessageWindow::parseHotkey(shortcut, &otherModifiers, &otherVk) && modifiers == otherModifiers
                && vk == otherVk;
        });
        if (mine)
            digits |= 1u << n;
    }
    return digits;
}

void App::updateDoubleTapActions()
{
    if (!m_settingsEditor)
        return;
    QVariantList actions;
    for (const auto& [id, keys] : m_pluginTapActions) {
        const plugin::Entry* plugin = m_pluginHost ? m_pluginHost->catalog().find(id) : nullptr;
        const QString name = plugin && plugin->manifest ? plugin->manifest->name.pick(m_language) : id;
        for (const QString& key : keys)
            actions.append(QVariantMap {{u"value"_s, doubletap::encode(id, key)},
                {u"text"_s, name + u" · "_s + key}});
    }
    m_settingsEditor->setDoubleTapPluginActions(actions);
}

bool App::notifyPluginHotkey(const QString& owner, const QString& key, std::uint64_t pressedAt)
{
    const auto sent = ::GetTickCount64();
    const bool accepted = m_pluginHost && m_pluginHost->notify(owner, u"hotkey"_s,
        HotkeyTiming::notification(key, static_cast<qint64>(pressedAt), static_cast<qint64>(sent)), true);
    // The host can say when it queued a notification, not when the plugin acted on it.
    const auto done = ::GetTickCount64();
    if (pressedAt <= sent && m_pluginHotkeyNotes.take(!accepted || done - pressedAt >= 100, done)) {
        diagnostics::record(u"plugin-hotkey"_s, {{u"plugin"_s, owner}, {u"accepted"_s, accepted},
            {u"host_queue_ms"_s, static_cast<qint64>(sent - pressedAt)}, {u"notify_ms"_s, static_cast<qint64>(done - sent)}});
    }
    return accepted;
}

bool App::invokePluginAction(QStringView encoded, std::uint64_t pressedAt)
{
    const auto action = doubletap::decode(encoded);
    if (action.plugin.isEmpty())
        return false;
    const auto found = m_pluginTapActions.find(action.plugin);
    return m_pluginHost && found != m_pluginTapActions.end() && found->second.contains(action.key)
        && notifyPluginHotkey(action.plugin, action.key, pressedAt);
}

void App::runTrayAction(const QString& action, std::uint64_t pressedAt)
{
    if (action == trayaction::kNone)
        return;
    if (action == trayaction::kLauncher) {
        beginTrigger(TriggerSource::Tray, pressedAt);
        toggleLauncher(false, pressedAt);
        return;
    }
    if (action == trayaction::kPanel) {
        beginTrigger(TriggerSource::Tray, pressedAt);
        panelHotkey(pressedAt);
        return;
    }
    if (action == trayaction::kClipboard) {
        beginTrigger(TriggerSource::Tray, pressedAt);
        toggleClipboard(pressedAt);
        return;
    }
    if (action == trayaction::kSettings) {
        showSettings();
        return;
    }
    if (action == trayaction::kScreenshots) {
        const QString keyword = screenshotKeyword();
        if (keyword.isEmpty()) {
            m_messages->showNotification(tr("截图历史暂不可用"),
                tr("请启用截图插件，并在“剪贴板”中确认截图历史关键词。"));
            return;
        }
        m_launcher->setScope(Launcher::All);
        showLauncher(keyword + u' ');
        return;
    }
    if (action == trayaction::kPauseClipboard) {
        if (!m_settings.clipboard) {
            m_messages->showNotification(tr("剪贴板历史未开启"),
                tr("可在“剪贴板”设置中开启记录剪贴板历史。"));
            return;
        }
        setClipboardPaused(!m_clipboardPaused);
        m_messages->showNotification(
            m_clipboardPaused ? tr("已暂停记录剪贴板") : tr("已恢复记录剪贴板"),
            m_clipboardPaused ? tr("再次点击托盘图标或从托盘菜单可恢复记录。")
                              : tr("复制的内容会重新记入剪贴板历史。"));
        return;
    }
    if (!invokePluginAction(action, pressedAt)) {
        m_messages->showNotification(tr("托盘图标动作暂不可用"),
            tr("请启用对应插件，并在“系统整合 › 任务栏”中重新选择托盘点击操作。"));
    }
}

void App::onDoubleCtrl(const KeyListener::Tap& tap)
{
    const std::uint64_t now = ::GetTickCount64();
    const std::uint64_t pressedAt = tickTime(tap.time, now);
    // Which listener told of it, and when: late by the listener, or by this
    // thread (queue_ms), GitHub #111.
    beginTrigger(TriggerSource::DoubleTap, pressedAt,
        TriggerJournal::Told {tap.from == KeyListener::Tap::From::Helper  ? "helper"
                : tap.from == KeyListener::Tap::From::OwnBackup ? "own-backup"
                                                                : "own",
            static_cast<std::int64_t>(static_cast<std::int32_t>(tap.toldAt - tap.time)), tap.queuedMs, tap.keys,
            tap.firstPress ? std::optional(tap.time - *tap.firstPress) : std::nullopt});
    ForegroundFacts facts = foreground::facts();
    // Hidden by Windows as the user typed ("hide pointer while typing"),
    // not by a game: the mouse is not taken (GitHub #111).
    if (facts.cursorHidden && m_pointerWatch)
        facts.cursorHiddenByTyping = m_pointerWatch->hiddenByTyping();
    const IgnoreReason reason = doubleCtrlIgnoreReason(facts,
        {m_settings.doubleCtrlPauseInGames, m_settings.doubleCtrlPauseInFullScreen, m_settings.doubleCtrlExcludedApps});
    if (reason == IgnoreReason::None) {
        if (tapkey::matches(m_settings.clipboardTapKey(), tap.key) || m_settings.doubleTapAction == u"clipboard") {
            toggleClipboard(tickTime(tap.firstPress.value_or(tap.time), now));
            return;
        }
        if (m_settings.doubleTapAction != u"launcher") {
            m_triggers->decided("plugin-action");
            if (!invokePluginAction(m_settings.doubleTapAction, pressedAt)) {
                m_messages->showNotification(tr("双击动作暂不可用"),
                    tr("请启用对应插件，并在“快捷键”的双击设置中重新选择动作。"));
            }
            return;
        }
        // Pressed again or not by where it began (seenBy): a double tap made
        // again just before the launcher came, as nothing had, ends after it,
        // and judged by its release it closed what had just come (GitHub
        // #111). By its release when its first press is not known (an older
        // UIAccess listener's word).
        toggleLauncher(true, tickTime(tap.firstPress.value_or(tap.time), now));
        return;
    }
    // Nothing shown over a game. The log says why, for "double Ctrl does nothing".
    static const char* const why[] {"", "it is in the list", "it is full screen", "it is in exclusive full screen",
        "it has taken the mouse (cursor hidden by it, and confined, captured or full screen)"};
    static const char* const names[] {"", "listed", "full-screen", "exclusive-full-screen", "mouse-taken"};
    m_triggers->ignored(names[static_cast<int>(reason)],
        static_cast<std::uint8_t>((facts.coversMonitor ? TriggerJournal::kCovers : 0)
            | (facts.exclusiveFullScreen ? TriggerJournal::kExclusive : 0)
            | (facts.cursorHidden ? TriggerJournal::kHidden : 0) | (facts.cursorConfined ? TriggerJournal::kConfined : 0)
            | (facts.cursorCaptured ? TriggerJournal::kCaptured : 0)
            | (facts.cursorHiddenByTyping ? TriggerJournal::kTyping : 0)),
        facts.program);
    const QString key = facts.program + u' ' + QString::number(static_cast<int>(reason));
    if (!m_doubleCtrlIgnoredLogged.contains(key)) {
        m_doubleCtrlIgnoredLogged.append(key);
        qWarning().noquote() << "Double Ctrl ignored over" << facts.program << "as"
                             << why[static_cast<int>(reason)];
    }
}

// ---- double tap over a program run as administrator (AdminTapHint) ------------

namespace {

// The program's own name for itself ("注册表编辑器", "微信"): its file
// description, else its file name without ".exe".
QString programTitle(HWND window, const std::shared_ptr<const AppList>& apps)
{
    DWORD pid = 0;
    ::GetWindowThreadProcessId(window, &pid);
    const win32::UniqueHandle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!process.valid())
        return {};
    wchar_t path[MAX_PATH] {};
    DWORD size = MAX_PATH;
    if (!::QueryFullProcessImageNameW(process.get(), 0, path, &size))
        return {};
    QString title;
    DWORD ignored = 0;
    if (const DWORD bytes = ::GetFileVersionInfoSizeW(path, &ignored); bytes > 0) {
        std::vector<char> info(bytes);
        struct Translation {
            WORD language;
            WORD codePage;
        };
        Translation* translations = nullptr;
        UINT length = 0;
        if (::GetFileVersionInfoW(path, 0, bytes, info.data())
            && ::VerQueryValueW(info.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&translations), &length)
            && length >= sizeof(Translation)) {
            wchar_t key[64];
            ::swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\FileDescription", translations[0].language,
                translations[0].codePage);
            wchar_t* description = nullptr;
            if (::VerQueryValueW(info.data(), key, reinterpret_cast<void**>(&description), &length) && length > 1)
                title = programLabel(QString::fromWCharArray(description).trimmed(), [&] {
                    return apps ? startMenuNameOf(*apps, QString::fromWCharArray(path, static_cast<int>(size))) : QString();
                });
        }
    }
    return title.isEmpty() ? QFileInfo(QString::fromWCharArray(path, static_cast<int>(size))).completeBaseName() : title;
}

} // namespace

// The service's UIAccess listener for the double tap's key; an old one (from
// before double Alt or Shift); a service that runs and has not answered yet;
// one stopped or disabled; none. An elevated Win顺 hears every key itself.
admintap::Listener App::tapListener() const
{
    using admintap::Listener;
    if (integrity::processElevated() || (m_keyListener && m_keyListener->serviceTells()))
        return Listener::Hears;
    if (m_keyListener && m_keyListener->serviceActive())
        return Listener::Old;
    const ntfs::ServiceState state = ntfs::ServiceVolumeAccess::state();
    return state == ntfs::ServiceState::NotInstalled ? Listener::None
        : state == ntfs::ServiceState::Disabled || state == ntfs::ServiceState::Stopped ? Listener::Off
                                                                                        : Listener::Connecting;
}

// Windows gives the keys typed over an administrator's window to no program
// with normal rights: without the index service's listener a double tap does
// nothing there and says nothing (GitHub #695). The settings say why.
void App::refreshDoubleTapNote()
{
    if (!m_settingsEditor)
        return;
    using admintap::Listener;
    const bool settled = m_keyListenerMade.isValid() && m_keyListenerMade.elapsed() >= kAdminTapSettleMs;
    const Listener listener = m_keyListener && m_settings.anyDoubleTap() ? tapListener() : Listener::Hears;
    if (!admintap::unheardThere(listener, settled)) {
        m_settingsEditor->setDoubleTapNote({});
        return;
    }
    QString why;
    if (listener == Listener::None) {
        why = !userIsAdministrator() ? tr("这个账户装不了索引服务（需要管理员权限）。")
            : !QFile::exists(QCoreApplication::applicationDirPath() + u"/WinShunService.exe"_s)
            ? tr("这份 Win顺 是“只为我安装”的，不带索引服务。")
            : tr("还没装索引服务，装上就好。");
    } else {
        why = listener == Listener::Off ? tr("索引服务没有在运行（可能被优化或安全软件停用了）。")
            : listener == Listener::Old ? tr("索引服务的版本太旧。")
                                        : tr("索引服务在运行，但没有接上按键监听。可以在“常规 › 诊断日志”导出诊断日志发给作者。");
    }
    m_settingsEditor->setDoubleTapNote(
        tr("任务管理器、注册表编辑器这类管理员窗口在前面时，Windows 不让普通程序听到按键：%1组合键在那些窗口里照常能用。").arg(why));
}

// Any window came to the front: one of a program run as administrator is
// looked at once it has stayed there a moment (adminTapCheck). Nothing to
// look at when there is nothing to say: no double tap, Win顺 elevated (it
// hears every key), or said already.
void App::adminTapFront(HWND window)
{
    if (!m_settings.anyDoubleTap() || m_adminTapShownThisRun || integrity::processElevated()
        || m_settings.adminTapHinted.size() >= admintap::kMostPrograms) {
        m_adminTapDwell.stop();
        return;
    }
    m_adminTapWindow = window;
    m_adminTapDwell.start();
}

void App::adminTapCheck()
{
    using namespace admintap;
    const HWND front = ::GetForegroundWindow();
    if (!front || front != m_adminTapWindow || !m_keyListener)
        return;
    Facts f;
    f.level = integrity::levelOf(front);
    if (f.level != kAdministratorLevel)
        return; // the usual case: not even logged
    f.elevated = integrity::elevated(front);
    f.doubleTap = m_settings.anyDoubleTap() && m_keyListener->isActive();
    f.listener = tapListener();
    f.settled = m_keyListenerMade.isValid() && m_keyListenerMade.elapsed() >= kAdminTapSettleMs;
    f.trayShown = m_messages && m_messages->trayVisible();
    f.program = foreground::programOf(front);
    f.ignoredThere = doubleCtrlIgnoreReason(foreground::facts(),
                         {m_settings.doubleCtrlPauseInGames, m_settings.doubleCtrlPauseInFullScreen,
                             m_settings.doubleCtrlExcludedApps})
        != IgnoreReason::None;
    f.shownThisRun = m_adminTapShownThisRun;
    f.shown = m_settings.adminTapHinted;
    const Verdict verdict = decide(f);
    // Both a portable copy and an all-users installed copy with WinShunService.exe
    // beside it offer to install the service from the row under 索引方式; only a
    // portable copy's own service offers an in-place update from there.
    // Looked for once a run (it does not come or go under a running copy):
    // this is on the GUI thread, every time an administrator's window takes
    // the front, and a disk once took 39 s to answer.
    static const bool shipped = QFile::exists(QCoreApplication::applicationDirPath() + u"/WinShunService.exe"_s);
    const bool canInstall = userIsAdministrator() && shipped
        && (f.listener != Listener::Old || !Settings::portableFolder().isEmpty());
    const Advice advice = advise(m_settings.doubleCtrl && m_settings.doubleTapAction == u"launcher" && m_hotkeyOverAdmin,
        fixFor(f.listener, canInstall));
    // Each program and verdict once a run, in the log and the journal.
    if (const QString seen = f.program.toLower() + u' ' + QLatin1StringView(name(verdict)); !m_adminTapLogged.contains(seen)) {
        m_adminTapLogged.push_back(seen);
        diagnostics::record(u"admin-tap-hint"_s,
            {{u"program"_s, f.program}, {u"verdict"_s, QLatin1StringView(name(verdict))},
                {u"listener"_s, QLatin1StringView(name(f.listener))}, {u"fix"_s, QLatin1StringView(name(advice.fix))},
                {u"hotkey"_s, advice.hotkey}});
        const QString line = u"Double tap over %1 (run as administrator): %2; service listener %3, fix %4, hotkey %5"_s.arg(
            f.program, QLatin1StringView(name(verdict)), QLatin1StringView(name(f.listener)),
            QLatin1StringView(name(advice.fix)), advice.hotkey ? m_settings.hotkey.trimmed() : u"none"_s);
        if (verdict == Verdict::Show)
            qWarning().noquote() << line;
        else
            qInfo().noquote() << line;
    }
    if (verdict != Verdict::Show)
        return;
    m_adminTapShownThisRun = true;
    m_settings.adminTapHinted = remember(m_settings.adminTapHinted, f.program);
    m_settings.save();
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings); // its copy must not forget it with its next change
    m_backup->soon();

    const QString tap = doubleCtrlName();
    const QString hotkey = m_settings.hotkey.trimmed();
    QString text;
    if (advice.hotkey) {
        text = advice.fix == Fix::Install
            ? tr("它在最前面时，Win顺 收不到%1，可以改按 %2。点这里去装上索引服务，%1 就也能用了。").arg(tap, hotkey)
            : advice.fix == Fix::Update
            ? tr("它在最前面时，Win顺 收不到%1，可以改按 %2。点这里去更新索引服务，%1 就也能用了。").arg(tap, hotkey)
            : tr("它在最前面时，Win顺 收不到%1，请改按 %2。").arg(tap, hotkey);
    } else {
        text = advice.fix == Fix::Install
            ? tr("它在最前面时，Win顺 收不到%1。点这里去装上索引服务就好；也可以在设置里加一个快捷键。").arg(tap)
            : advice.fix == Fix::Update
            ? tr("它在最前面时，Win顺 收不到%1。点这里去更新索引服务就好；也可以在设置里加一个快捷键。").arg(tap)
            : tr("它在最前面时，Win顺 收不到%1。点这里设一个快捷键（比如 Alt+Space），在它前面也能用。").arg(tap);
    }
    std::function<void()> onClick;
    if (advice.click == Click::Service) {
        // The row with the install button, under 索引方式.
        onClick = [this] {
            showSettings([this](QQuickWindow* window) {
                refreshIndexAccess(); // a window made just now knows nothing yet of this copy (portable: that row shown)
                QMetaObject::invokeMethod(window, "showPlace", Q_ARG(QVariant, QVariant(u"indexService"_s)));
            });
        };
    }
    else if (advice.click == Click::Hotkey)
        onClick = [this] { showSettingsFor(u"Launcher/Hotkey"_s); };
    QString who = programTitle(front, m_apps->apps());
    if (who.isEmpty())
        who = f.program;
    m_messages->showNotification(tr("“%1”以管理员身份运行").arg(shortTitle(who)), text, std::move(onClick));
}

// A file dialog of a program run as administrator, in front a moment: when
// nothing can take it anywhere (no service for this copy), said once per
// program, a few at most, one a run (AdminDialogHint.h, GitHub #216). The
// bar's own line says so too, but only with it on and only under it.
void App::adminDialogFront(HWND dialog)
{
    using namespace admindialog;
    if (!dialog || !::IsWindow(dialog) || !::IsWindowVisible(dialog) || !integrity::higherThanOurs(dialog)
        || !m_dialogJump || m_dialogJump->dialog() != dialog)
        return;
    Facts f;
    f.following = m_settings.dialogJump || m_settings.dialogBar || m_settings.dialogAutoJump;
    const ServiceDialogNav::Reach reach = m_serviceNav ? m_serviceNav->reach() : ServiceDialogNav::Reach::NoService;
    f.reach = reach == ServiceDialogNav::Reach::Available ? Reach::Service
        : reach == ServiceDialogNav::Reach::OtherCopy     ? Reach::OtherCopy
                                                          : Reach::NoService;
    f.serviceInstalled = ntfs::ServiceVolumeAccess::state() != ntfs::ServiceState::NotInstalled;
    // Any copy with WinShunService.exe beside it (portable or all-users install)
    // offers the install button under 索引方式 on an administrator's account.
    f.canInstall = userIsAdministrator()
        && QFile::exists(QCoreApplication::applicationDirPath() + u"/WinShunService.exe"_s);
    f.administrator = userIsAdministrator();
    f.program = foreground::programOf(dialog);
    f.shownThisRun = m_adminDialogShownThisRun;
    f.trayShown = m_messages && m_messages->trayVisible();
    f.shown = m_settings.adminDialogHinted;
    const Verdict verdict = decide(f);
    const Fix fix = fixFor(f);
    if (const QString seen = f.program.toLower() + u' ' + QLatin1StringView(name(verdict)); !m_adminDialogLogged.contains(seen)) {
        m_adminDialogLogged.push_back(seen);
        diagnostics::record(u"admin-dialog-hint"_s,
            {{u"program"_s, f.program}, {u"verdict"_s, QLatin1StringView(name(verdict))},
                {u"fix"_s, QLatin1StringView(name(fix))}});
        const QString line = u"File dialog of %1 (run as administrator): %2, fix %3"_s.arg(
            f.program, QLatin1StringView(name(verdict)), QLatin1StringView(name(fix)));
        if (verdict == Verdict::Show)
            qWarning().noquote() << line;
        else
            qInfo().noquote() << line;
    }
    if (verdict != Verdict::Show)
        return;
    m_adminDialogShownThisRun = true;
    m_settings.adminDialogHinted = remember(m_settings.adminDialogHinted, f.program);
    m_settings.save();
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings); // its copy must not forget it with its next change
    m_backup->soon();

    QString text;
    std::function<void()> onClick;
    if (fix == Fix::Install) {
        text = tr("它的对话框 Win顺 转不过去，只能复制路径。点这里装上索引服务（只要一次管理员权限），就能直接转过去；以管理员身份运行 Win顺 也行。");
        onClick = [this] { // the row with the install button, under 索引方式
            showSettings([this](QQuickWindow* window) {
                refreshIndexAccess(); // a window made just now knows nothing yet of this copy (portable: that row shown)
                QMetaObject::invokeMethod(window, "showPlace", Q_ARG(QVariant, QVariant(u"indexService"_s)));
            });
        };
    } else if (fix == Fix::OtherCopy) {
        text = tr("它的对话框 Win顺 转不过去，只能复制路径：这台电脑的索引服务属于另一份 Win顺。以管理员身份运行这一份 Win顺 就能转过去。");
    } else {
        text = tr("它的对话框 Win顺 转不过去，只能复制路径。以管理员身份运行 Win顺 就能转过去。");
    }
    QString who = programTitle(dialog, m_apps->apps());
    if (who.isEmpty())
        who = f.program;
    m_messages->showNotification(tr("“%1”以管理员身份运行").arg(admintap::shortTitle(who)), text, std::move(onClick));
}

// Older or elevated Tessoa Open or Save window, shown in place of Windows' for
// a program (filedialog::isTessoaPicker): nothing can take it to a folder, so
// Ctrl+G and going by itself do nothing there, and the bar under it only copies
// paths and says why. In the log and the journal once a program a run. Told
// once ever in a notification when it matters (Ctrl+G or going by itself is on)
// and the bar is not there to say so, after a moment in front, if the tray icon
// is there to show it.
void App::tessoaPickerFront(HWND dialog)
{
    const HWND owner = ::GetWindow(dialog, GW_OWNER);
    const QString program = owner ? foreground::programOf(owner) : QString(); // "Weixin.exe"
    const bool following = m_settings.dialogJump || m_settings.dialogAutoJump;
    const auto barSays = [this, dialog] {
        return m_settings.dialogBar
            && !m_settings.dialogBarExcludedApps.contains(foreground::programOf(dialog), Qt::CaseInsensitive);
    };
    if (const QString seen = program.toLower(); !m_tessoaPickerLogged.contains(seen)) {
        m_tessoaPickerLogged.push_back(seen);
        const bool bar = barSays();
        diagnostics::record(u"tessoa-picker"_s, {{u"program"_s, program}, {u"following"_s, following}, {u"bar"_s, bar}});
        const QString line = u"File dialog of %1: Tessoa's own window (Tessoa takes over Open and Save). It cannot be "
                             u"taken to a folder: no jump shortcut, no going by itself; %2"_s.arg(
                                 program.isEmpty() ? u"a program"_s : program,
                                 bar ? u"the bar under it copies paths"_s : u"no bar under it (off for it)"_s);
        if (following) // what was asked for does not happen: in the log as it is by default
            qWarning().noquote() << line;
        else
            qInfo().noquote() << line;
    }
    if (!following || m_settings.tessoaPickerHinted || barSays())
        return;
    QTimer::singleShot(1000ms, this, [this, dialog, program] {
        if (m_settings.tessoaPickerHinted || !m_messages || !m_dialogJump || m_dialogJump->dialog() != dialog
            || !::IsWindowVisible(dialog))
            return;
        // No tray icon, nowhere to show it: the warning above is the record,
        // and it is not counted as told (asked again with the next one).
        if (!m_messages->trayVisible())
            return;
        m_settings.tessoaPickerHinted = true;
        m_settings.save();
        if (m_settingsEditor)
            m_settingsEditor->setSettings(m_settings); // its copy must not forget it with its next change
        m_backup->soon();
        // Short: a Windows notification shows about four lines of it.
        const QString text = program.isEmpty()
            ? tr("点 Tessoa 窗口里的“改用系统窗口”，就能转过去。")
            : tr("点 Tessoa 窗口里的“改用系统窗口”，或在 Tessoa 设置的安装页把 %1 加入“不接管的程序”，就能转过去。")
                  .arg(program);
        m_messages->showNotification(tr("Tessoa 的窗口不能自动跳转"), text);
    });
}

// A Rustyfiles window was asked what it shows (for Ctrl+G, the bar's
// suggestions, the folder menu) and its state pipe is off (GitHub #549): its
// folders are left out. In the log and the journal once a run; told once ever
// in a notification, if the tray icon is there to show it (else asked again
// with the next one).
void App::rustyfilesStateOff()
{
    if (!std::exchange(m_rustyfilesOffLogged, true)) {
        diagnostics::record(u"rustyfiles-state-off"_s);
        qInfo().noquote() << u"Rustyfiles: what its windows show cannot be read while its Settings > Advanced > "
                             u"\"Let scripts read the open folders\" is off"_s;
    }
    if (m_settings.rustyfilesStateHinted || !m_messages || !m_messages->trayVisible())
        return;
    m_settings.rustyfilesStateHinted = true;
    m_settings.save();
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings); // its copy must not forget it with its next change
    m_backup->soon();
    m_messages->showNotification(tr("读取 Rustyfiles 打开的文件夹"),
        tr("在 Rustyfiles 的“设置 › 高级”里打开“Let scripts read the open folders”，对话框跳转和建议就能用上它打开的文件夹。"));
}

// The panel's own hotkey (GitHub #206). Pressed again with the panel up and
// in front, it closes it, as the launcher's does (GitHub #330: it stayed,
// only Esc closed it); with the small box up it makes that the panel; behind
// another window it comes forward. A press made before it was there to be
// seen leaves it (seenBy, GitHub #111).
void App::panelHotkey(std::optional<std::uint64_t> pressedAt)
{
    const std::uint64_t at = pressedAt.value_or(::GetTickCount64());
    const bool up = launcherShown() && m_window && !clipboardInCharge();
    if (up && shortcutAction(true, m_window->isActive(), m_launcher->panel(), true, seenBy(m_launcherRevealedAt, at)) == ShortcutAction::Hide) {
        hideLauncher();
        if (m_triggers)
            m_triggers->decided("hide");
        return;
    }
    if (m_triggers)
        m_triggers->decided("panel", TriggerWindow::Launcher);
    showSearchPanel();
    if (!m_launcherReveal.pending())
        openingSeen(TriggerWindow::Launcher);
}

void App::settingsHotkey()
{
    if (m_settingsWindow && m_settingsWindow->isVisible()
        && !(m_settingsWindow->windowState() & Qt::WindowMinimized)
        && m_settingsWindow->isActive()) {
        m_settingsWindow->close();
        return;
    }
    showSettings();
}

} // namespace ws
