// App at other programs' file dialogs, the folder menu and the drop pie.
#include "App.h"
#include "AppParts.h"
#include "UiFont.h"
#include "UiSize.h"
#include "AdminDialogHint.h"
#include "AdminTapHint.h"
#include "WebSearchProvider.h"
#include "platform/OcrFiles.h"
#include "AppCatalog.h"
#include "DialogBar.h"
#include "Favorites.h"
#include "FilePreview.h"
#include "QuickLook.h"
#include "DropPie.h"
#include "platform/ExplorerSelection.h"
#include "DropPieHelper.h"
#include "FolderMenu.h"
#include "History.h"
#include "IndexFolder.h"
#include "IndexService.h"
#include "KeyChord.h"
#include "Launcher.h"
#include "MovedPlugins.h"
#include "ProxyAddress.h"
#include "SearchEngine.h"
#include "SettingsCommand.h"
#include "SettingsEditor.h"
#include "SystemCatalog.h"
#include "Unc.h"
#include "WindowFrame.h"
#include "WinShunUri.h"
#include "platform/Credentials.h"
#include "platform/DialogJump.h"
#include "DialogMemory.h"
#include "DialogRuleStore.h"
#include "platform/ExternalPreview.h"
#include "platform/FileDialog.h"
#include "platform/FileManagers.h"
#include "platform/Foreground.h"
#include "platform/Http.h"
#include "platform/IdleTrim.h"
#include "platform/IniStore.h"
#include "platform/Integrity.h"
#include "platform/KeyListener.h"
#include "platform/MessageWindow.h"
#include "platform/PlainHotkeys.h"
#include "platform/ServiceDialogNav.h"
#include "platform/ServiceKeyListener.h"
#include "platform/Shell.h"
#include "platform/TypeToSearch.h"
#include "platform/SelectionMark.h"
#include "platform/TextCaret.h"
#include "platform/WindowEffects.h"
#include "platform/WindowGraphics.h"
#include "platform/HotkeyText.h"

#include <QDebug>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickWindow>

#include <windows.h>

#include <thread>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

using namespace appparts;

// The drop pie for the files selected in the window in front, by its
// shortcut, which a mouse gesture can send (GitHub #687: the gesture cannot
// hold a file with the left button and press the key).
void App::dropPieForSelection()
{
    // As administrator the pie is a helper's (the user's rights, to take
    // drops): what is selected is read here all the same, and handed to it.
    const bool helped = integrity::processElevated();
    if (helped ? !m_dropPieHelper : !m_dropPie)
        return;
    if (helped ? m_dropPieHelper->picking() : m_dropPie->picking()) { // its shortcut again: away
        if (helped)
            m_dropPieHelper->pick({}, {});
        else
            m_dropPie->cancel();
        return;
    }
    const HWND front = ::GetForegroundWindow();
    POINT at {};
    ::GetPhysicalCursorPos(&at);
    // Explorer is asked on a thread of its own: it may answer slowly.
    std::thread([self = QPointer(this), front, at] {
        const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        std::optional<std::vector<std::wstring>> files = explorerselection::selectedFiles(front);
        if (SUCCEEDED(com))
            ::CoUninitialize();
        QMetaObject::invokeMethod(QCoreApplication::instance(), [self, files = std::move(files), at] {
            if (!self)
                return;
            if (files && !files->empty()) {
                if (self->m_dropPie)
                    self->m_dropPie->openFor(at, *files);
                else if (self->m_dropPieHelper && !self->m_dropPieHelper->pick(at, *files))
                    self->m_messages->showNotification(tr("收藏圆盘"), tr("收藏圆盘还没准备好，请稍后再按一次。"));
                return;
            }
            qInfo().noquote() << u"Drop pie: its shortcut with %1"_s.arg(files ? u"nothing selected"_s : u"no file window in front"_s);
            // Not a balloon: a gesture drawn without selecting left one up for long (GitHub #687).
            self->showPointerNote(tr("先在文件夹里选中文件，再按快捷键"));
        }, Qt::QueuedConnection);
    }).detach();
}

// The folder menu's hotkey (GitHub #25). Over the launcher itself, the
// launcher goes first (as on Esc) and the menu is for the window Windows
// brings to the front after it: a window of ours in front could not have
// the keys taken for the menu (keyboard Raw Input, see KeyListener), and
// the user pressed the menu's key, not the launcher's. The launcher slides
// out: the menu waits for it to be gone.
void App::folderMenuHotkey()
{
    if (!m_folderMenu)
        return;
    if (m_folderMenu->isOpen() || !launcherShown() || !m_window->isActive()) {
        m_folderMenu->hotkeyPressed();
        return;
    }
    hideLauncher();
    auto wait = std::make_shared<std::function<void(int)>>();
    *wait = [this, wait](int left) {
        if (!m_folderMenu)
            return;
        if (m_window && m_window->isVisible() && left > 0) {
            QTimer::singleShot(30ms, this, [wait, left] { (*wait)(left - 1); });
            return;
        }
        m_folderMenu->hotkeyPressed();
    };
    (*wait)(20);
}

void App::applyFolderMenu()
{
    // On with File Explorer and the desktop both off too: Directory Opus may
    // ask for it (requested()). And with the double click off, for its
    // hotkey (GitHub #25).
    const bool on = m_settings.folderMenu != u"off" || !m_settings.folderMenuHotkey.trimmed().isEmpty();
    if (!on && m_folderMenu) {
        m_serviceKeyListener.reset();
        m_keyListener.reset(); // it tells the menu double clicks: gone first
        m_keyListenerMode = 0;
        delete m_folderMenuWindow;
        m_folderMenu.reset();
    } else if (on && !m_folderMenu) {
        auto menu = std::make_unique<FolderMenu>(m_history.get(), m_favorites.get());
        menu->setCatalogs(m_apps.get(), m_places.get());
        FolderMenu* rawMenu = menu.get();
        menu->setWindowFactory([this, rawMenu]() -> QWindow* {
            if (m_folderMenuWindow)
                return m_folderMenuWindow;
            if (!m_qml)
                return nullptr;
            QQmlComponent component(m_qml.get(), u"WinShun"_s, u"FolderMenuWindow"_s);
            QObject* object = component.createWithInitialProperties({{u"folderMenu"_s, QVariant::fromValue(rawMenu)}});
            auto* window = qobject_cast<QQuickWindow*>(object);
            if (!window) {
                qWarning().noquote() << component.errorString();
                delete object;
                return nullptr;
            }
            m_folderMenuWindow = window;
            win::attachIdleGraphics(window, 3s, 60s, [this] {
                if (m_qml)
                    m_qml->collectGarbage();
                if (m_idleTrim)
                    m_idleTrim->poke();
            });
            return window;
        });
        menu->setBlocked([this] { return clipboardInCharge(); }); // its keys over File Explorer
        menu->setDialogGo([this](HWND dialog, const QString& folder) { // the hotkey over a file dialog
            if (!m_dialogJump)
                return false;
            m_dialogJump->go(dialog, folder.toStdWString(), filedialog::Destination::Folder);
            return true;
        });
        menu->setHostedFolder([this](HWND frame, HWND control) { return hostedPlace(frame, control).value_or(QString()); });
        menu->setDialogOf([this](HWND window) -> HWND { // ... over the bar beside one: that dialog
            if (!m_dialogJump || !m_dialogJump->dialog() || !m_dialogJump->isCompanion(window))
                return nullptr;
            return m_dialogJump->dialog();
        });
        connect(menu.get(), &FolderMenu::openChanged, this, [this](bool open) {
            if (m_keyListener)
                m_keyListener->setMenuOpen(open);
            if (m_typing) // a letter typed in it is its own, not a search of the folder under it
                m_typing->setRouted(TypeToSearch::Router::FolderMenu, open);
        });
        connect(menu.get(), &FolderMenu::searchRequested, this, [this](const QString& folder) {
            showLauncher(folder.endsWith(u'\\') ? folder + u' ' : folder + u"\\ "_s);
        });
        connect(menu.get(), &FolderMenu::settingsRequested, this, [this] { showSettings(); });
        // Its own 菜单设置…: what it lists and how (favorites directly or in a submenu) is right there.
        connect(menu.get(), &FolderMenu::menuSettingsRequested, this, [this] { showSettingsFor(u"Launcher/FolderMenu"_s); });
        connect(menu.get(), &FolderMenu::pluginSettingsRequested, this, &App::showPluginSettings);
        connect(menu.get(), &FolderMenu::settingsPlaceRequested, this,
            [this](const QString& command) { showSettingsAt(winshunuri::parse(command)); });
        connect(menu.get(), &FolderMenu::notice, this, [this](const QString& text) {
            m_messages->showNotification(tr("文件夹菜单"), text);
        });
        connect(menu.get(), &FolderMenu::keysRequested, this, [this](const QString& command, const QString& name, quintptr window) {
            pressFavoriteKeys(command, name, reinterpret_cast<HWND>(window));
        });
        connect(menu.get(), &FolderMenu::pluginFavoriteRequested, this, &App::openPluginFavorite);
        connect(menu.get(), &FolderMenu::webPageRequested, this, [this](const QString& url) { m_launcher->openWebPage(url); });
        connect(menu.get(), &FolderMenu::appsExpandedRequested, this, [this](bool expanded) {
            if (std::exchange(m_settings.folderMenuAppsExpanded, expanded) == expanded)
                return;
            m_settings.save();
            if (m_settingsEditor)
                m_settingsEditor->setSettings(m_settings);
        });
        m_folderMenu = std::move(menu);
    }
    if (m_folderMenu) {
        m_folderMenu->setOptions(m_settings.folderMenu == u"auto", m_settings.folderMenuExplorer, m_settings.folderMenuDesktop,
            m_settings.folderMenuArke);
        m_folderMenu->setGroups(m_settings.folderMenuFavorites, m_settings.folderMenuRecent, m_settings.folderMenuWindows);
        m_folderMenu->setFavoriteKinds({m_settings.folderMenuFavoriteFolders, m_settings.folderMenuFavoriteFiles,
            m_settings.folderMenuFavoriteApps, m_settings.folderMenuFavoritePlaces, m_settings.folderMenuFavoriteCommands});
        m_folderMenu->setAppsExpanded(m_settings.folderMenuAppsExpanded);
        m_folderMenu->setInlineCounts(m_settings.folderMenuFavoritesInline, m_settings.folderMenuRecentInline, m_settings.folderMenuWindowsInline);
        m_folderMenu->setItems(m_settings.folderMenuItemSearch, m_settings.folderMenuItemCopyPath, m_settings.folderMenuItemCmd, m_settings.folderMenuItemPowerShell,
            m_settings.folderMenuItemFavorite, m_settings.folderMenuItemSettings);
        m_folderMenu->setListFiles(m_settings.folderMenuFiles);
        m_folderMenu->setRecordHistory(m_settings.recordHistory);
    }
}

// 拖放圆盘: on unless switched off, and never while Win顺 runs as
// administrator, where drops from the user's programs cannot reach it (UIPI).
void App::applyDropPie()
{
    if (m_settings.dropPie && integrity::processElevated()) {
        if (!m_dropPieHelper) {
            auto notify = [this](const QString& title, const QString& text, std::function<void()> retry) {
                if (m_messages) m_messages->showNotification(title, text, std::move(retry));
            };
            m_dropPieHelper = std::make_unique<DropPieHelper>(m_favorites.get(), std::move(notify));
            m_dropPieHelper->setKeyTakenGate([this] { return keyTakenFirstTime(); });
        }
        m_dropPieHelper->update(m_settings);
    } else {
        m_dropPieHelper.reset();
    }
    const bool on = m_settings.dropPie && !integrity::processElevated();
    if (!on && m_dropPie && m_dropPie->inDrop()) {
        // Switched off from inside its drop (a dialog's loop): once it returns.
        QTimer::singleShot(100ms, this, &App::applyDropPie);
        return;
    }
    if (!on && m_dropPie) {
        m_serviceKeyListener.reset();
        m_keyListener.reset(); // it summons the pie: gone first
        m_keyListenerMode = 0;
        delete m_dropPieWindow;
        m_dropPie.reset();
    } else if (on && !m_dropPie) {
        if (!m_fileOperations)
            m_fileOperations = std::make_unique<piedrop::FileOperations>();
        // From any thread (a file operation's): shown on this one, if the
        // app is still there.
        auto notify = [this](const QString& title, const QString& text) {
            QMetaObject::invokeMethod(this, [this, title, text] {
                if (m_messages)
                    m_messages->showNotification(title, text);
            }, Qt::QueuedConnection);
        };
        auto pie = std::make_unique<DropPie>(m_favorites.get(), m_places.get(), m_fileOperations.get(), notify);
        pie->setRecentSource([this] {
            if (!m_history)
                return QList<recentfolders::TimedPath> {};
            const auto apps = m_apps ? m_apps->apps() : nullptr;
            return recentfolders::fromHistory(*m_history, apps.get());
        });
        QQmlComponent component(m_qml.get(), u"WinShun"_s, u"DropPieWindow"_s);
        QObject* object = component.createWithInitialProperties({{u"dropPie"_s, QVariant::fromValue(pie.get())}});
        auto* window = qobject_cast<QQuickWindow*>(object);
        if (!window) {
            qWarning().noquote() << component.errorString();
            delete object;
            return;
        }
        pie->setWindow(window);
        // Tab and Shift+Tab turn its pages, held by the key listener only
        // while it shows more than one (the listener is made anew at times:
        // looked for when asked).
        connect(pie.get(), &DropPie::pageKeysWanted, this, [this](bool on) {
            if (m_keyListener)
                m_keyListener->holdDragPages(on);
        });
        m_dropPieWindow = window;
        m_dropPie = std::move(pie);
        win::attachIdleGraphics(window, 3s, 60s, [this] {
            if (m_qml)
                m_qml->collectGarbage();
            if (m_idleTrim)
                m_idleTrim->poke();
        });
    }
}

namespace {

// The bar's word for an elevated dialog it can only copy for (#104). The
// service navigates for the copy of Win顺 it was installed with or from
// (installed, or a portable copy that installed it), so installing it helps
// any copy without one; one installed by another copy keeps it for that one.
QString copyOnlyHint(ServiceDialogNav::Reach reach)
{
    using Reach = ServiceDialogNav::Reach;
    return reach == Reach::OtherCopy ? u"other"_s : reach == Reach::NoService ? u"service"_s : QString();
}

} // namespace

void App::dropDialogBar()
{
    if (!m_dialogBar)
        return;
    if (m_dialogPreview) {
        m_dialogPreview->close();
        delete m_dialogPreview->window();
    }
    delete m_barWindow;
    m_dialogBar.reset();
    m_dialogPreview.reset();
    m_dialogPreviewFrame.reset();
    tellTypingDialog();
    updateCompanions();
}

void App::applyDialogs()
{
    if (m_settings.dialogBar && !m_dialogBar) {
        if (!m_dialogEngine)
            m_dialogEngine = std::make_unique<SearchEngine>(m_index.get(), m_apps.get(), m_places.get());
        m_dialogBar = std::make_unique<DialogBar>(m_dialogEngine.get(), m_history.get(),
            m_favorites.get(), [this](HWND dialog, std::wstring path, filedialog::Destination destination) {
                // An elevated dialog goes through the service helper (to the
                // folder, a file's name in the box, never Open: #353); a failure
                // falls back to copying the path. A normal one is driven directly.
                if (integrity::higherThanOurs(dialog)) {
                    const std::size_t slash = path.find_last_of(L'\\');
                    const bool file = destination != filedialog::Destination::Folder && slash != std::wstring::npos;
                    std::wstring folder = file ? path.substr(0, slash == 2 ? 3 : slash) : path;
                    const bool reveal = destination == filedialog::Destination::FileLocation;
                    const QString copyPath = QString::fromStdWString(reveal ? folder : path);
                    if (!(m_serviceNav && m_serviceNav->available())) {
                        // A copy-only bar copies by itself; this one still
                        // thought the service could (not told yet that it
                        // went): copy here, never nothing at all.
                        if (m_dialogBar)
                            m_dialogBar->copyPathFallback(dialog, copyPath);
                        return;
                    }
                    std::wstring name = file && !reveal ? path.substr(slash + 1) : std::wstring();
                    m_serviceNav->navigate(dialog, std::move(folder), std::move(name), [this, dialog, copyPath](bool ok) {
                        if (ok)
                            return;
                        QMetaObject::invokeMethod(this, [this, dialog, copyPath] {
                            if (m_dialogBar)
                                m_dialogBar->copyPathFallback(dialog, copyPath);
                        }, Qt::QueuedConnection);
                    });
                    return;
                }
                if (m_dialogJump)
                    m_dialogJump->go(dialog, std::move(path), destination);
            });
        m_dialogBar->setStateFile(Settings::dataDir() + u"\\state.ini"_s);
        m_dialogPreview = std::make_unique<FilePreview>(u"dialogpreview"_s, false);
        m_dialogPreview->setWindowFactory([this] { return createDialogPreviewWindow(); });
        m_dialogPreview->setBuiltInOnly(m_settings.previewWith == u"builtin");
        m_dialogPreview->setDark(isDarkMode());
        m_dialogPreview->setTextExtensions(m_settings.contentExtensions);
        m_dialogPreview->setEnlarged(ini::Store::of(statePath()).value(u"DialogBar/PreviewEnlarged"_s).toBool());
        connect(m_dialogPreview.get(), &FilePreview::enlargedChanged, this, [this] {
            if (m_dialogPreview)
                ini::Store::of(statePath()).setValue(u"DialogBar/PreviewEnlarged"_s, m_dialogPreview->enlarged());
        });
        connect(m_dialogPreview.get(), &FilePreview::openRequested, this, [this](const QString& path) {
            if (m_dialogPreview)
                m_dialogPreview->close();
            shell::open(path);
        });
        m_dialogBar->setPreview(m_dialogPreview.get());
        connect(m_dialogBar.get(), &DialogBar::excludeAppRequested, this, &App::excludeFromDialogBar);
        connect(m_dialogBar.get(), &DialogBar::typingDialogChanged, this, &App::tellTypingDialog);
        connect(m_dialogBar.get(), &DialogBar::hoverRequested, this, [this](bool on) {
            if (std::exchange(m_settings.dialogBarHover, on) == on)
                return;
            m_settings.save();
            if (m_settingsEditor)
                m_settingsEditor->setSettings(m_settings);
        });
        connect(m_dialogBar.get(), &DialogBar::folderOnlyRequested, this, [this](bool on) {
            if (std::exchange(m_settings.dialogBarFolderOnly, on) == on)
                return;
            m_settings.save();
            if (m_settingsEditor)
                m_settingsEditor->setSettings(m_settings);
        });
        connect(m_dialogBar.get(), &DialogBar::suggestionsRequested, this, [this](bool on) {
            if (std::exchange(m_settings.dialogBarSuggestions, on) == on)
                return;
            m_settings.save();
            if (m_settingsEditor)
                m_settingsEditor->setSettings(m_settings);
        });
        connect(m_dialogBar.get(), &DialogBar::settingsRequested, this, [this] { showSettings(); });
        connect(m_dialogBar.get(), &DialogBar::uiSizeStepRequested, this, [this](int delta) { stepUiSize(delta, true); });
        connect(m_dialogBar.get(), &DialogBar::autoJumpAnswered, this, &App::answerAutoJump);
        connect(m_dialogBar.get(), &DialogBar::historyRecorded, this, [this] {
            if (m_launcher)
                m_launcher->markHistoryDirty();
            if (m_settingsEditor && m_history && m_launcher)
                m_settingsEditor->setHistoryCount(
                    static_cast<int>(m_history->items().size()) + m_launcher->queryHistoryCount());
        });
    } else if (!m_settings.dialogBar) {
        dropDialogBar();
    }
    if (m_dialogBar) {
        m_dialogBar->setRecordHistory(m_settings.recordHistory);
        m_dialogBar->setFuzzyMode(m_settings.fuzzyMode);
        m_dialogBar->setMatchChineseVariants(m_settings.matchChineseVariants);
        m_dialogBar->setPreferredFolders(m_settings.preferredFolders);
        m_dialogBar->setApps(m_apps.get());
        m_dialogBar->setExcludedFiles(m_settings.excludedTypes, m_settings.excludedFileNames);
        m_dialogBar->setKinds(m_settings.namedFileTypes(), m_settings.folderKeyword, m_settings.quickFilters);
        m_dialogBar->setTypeKeywordSpace(m_settings.typeKeywordSpace);
        m_dialogBar->setExcludedApps(m_settings.dialogBarExcludedApps);
        m_dialogBar->setPlace(m_settings.dialogBarPlace);
        m_dialogBar->setScope(m_settings.dialogBarFolderOnly, m_settings.dialogBarFolderFirst);
        m_dialogBar->setSuggestOnFocus(m_settings.dialogBarSuggestions);
        m_dialogBar->setHover(m_settings.dialogBarHover);
        m_dialogBar->setSuggestionSources({m_settings.dialogBarSuggestOpen, m_settings.dialogBarSuggestClipboard,
            m_settings.dialogBarSuggestFavorites, m_settings.dialogBarSuggestRecent});
        m_dialogBar->setResultOptions(m_settings.showModified, m_settings.thumbnails, m_settings.numberKeys);
        m_dialogBar->setPreviewHotkey(m_settings.previewHotkey);
        m_dialogBar->setPreviewFollowsPointer(m_settings.previewFollowsPointer);
        m_dialogBar->setSearchLogo(m_settings.searchLogo);
        m_dialogBar->setNumberHints(m_settings.numberHints);
        m_dialogBar->setLetterJump(m_settings.letterJump, m_settings.letterJumpKey, m_settings.letterJumpKeys);
        m_dialogBar->setLetterJumpOnOpen(m_settings.letterJumpDialogBarOnOpen);
        m_dialogBar->setLetterJumpOnOpenDelayMs(m_settings.letterJumpOnOpenDelayMs);
        m_dialogBar->results()->setShowModifiedTime(m_settings.showModifiedTime);
        m_dialogBar->setAskAutoJump(!m_settings.dialogAutoJump && !m_settings.dialogAutoJumpAsked);
        m_dialogBar->setCopyOnlyHint(copyOnlyHint(m_serviceNav ? m_serviceNav->reach() : ServiceDialogNav::Reach::NoService));
        m_dialogBar->setElevatedNavAvailable(m_serviceNav && m_serviceNav->available());
    }

    const bool followDialogs = m_settings.dialogJump || m_settings.dialogBar || m_settings.dialogAutoJump
        || m_settings.dialogRememberFolder;
    if (m_settings.dialogRememberFolder && !m_dialogMemory) {
        m_dialogMemory = std::make_unique<DialogMemory>(Settings::dataDir() + u"/dialog-folders.json"_s);
        m_dialogMemory->load();
    }
    if (followDialogs && !m_serviceNav) {
        // The background pipe client that asks the service to navigate elevated
        // dialogs (#104); it tells us when that ability appears or goes.
        m_serviceNav = std::make_unique<ServiceDialogNav>([this](ServiceDialogNav::Reach reach) { // worker thread
            QMetaObject::invokeMethod(this, [this, reach] {
                if (m_dialogBar) {
                    m_dialogBar->setCopyOnlyHint(copyOnlyHint(reach));
                    m_dialogBar->setElevatedNavAvailable(reach == ServiceDialogNav::Reach::Available);
                }
                if (m_dialogJump)
                    m_dialogJump->refreshElevated();
            }, Qt::QueuedConnection);
        });
    }
    if (followDialogs)
        dialogRules(); // before the first look at the window in front
    if (followDialogs && !m_dialogJump) {
        DialogJump::Callbacks callbacks;
        callbacks.setHotkey = [this](const QString& shortcut) {
            if (shortcut.isEmpty())
                m_messages->unregisterHotkey(kDialogJumpHotkeyId);
            else if (!m_messages->registerHotkey(kDialogJumpHotkeyId, shortcut))
                return false;
            if (m_dialogBar)
                m_dialogBar->setJumpHotkey(shortcut);
            return true;
        };
        callbacks.dialogChanged = [this](HWND dialog) {
            // An elevated dialog just came up: re-probe so the bar knows at
            // once whether it can jump or must fall back to copy. Tessoa's
            // picker cannot be driven by the service helper at all, so never
            // suggest installing the service for it; handle it via tessoaPickerFront.
            const bool tessoaPicker = dialog && filedialog::isTessoaPicker(dialog);
            const bool elevated = dialog && integrity::higherThanOurs(dialog);
            if (dialog && m_serviceNav && elevated && !tessoaPicker) {
                m_serviceNav->refresh();
                // Once that answer has come: a word if nothing can take it anywhere (GitHub #216).
                QTimer::singleShot(1500ms, this, [this, dialog] { adminDialogFront(dialog); });
            }
            if (tessoaPicker && (filedialog::kind(dialog) != filedialog::Kind::Tessoa || elevated))
                tessoaPickerFront(dialog);
            if (m_dialogBar) {
                const bool created = dialog && !m_barWindow && createBarWindow();
                if (!dialog || m_barWindow) {
                    if (dialog)
                        barComing();
                    m_dialogBar->setDialog(dialog, dialog && m_dialogJump ? m_dialogJump->lastAwaitMs() : 0, created);
                }
            }
            if (dialog && m_typing)
                m_typing->checkFront();
        };
        callbacks.dialogMoved = [this] {
            if (m_dialogBar)
                m_dialogBar->dialogMoved();
        };
        callbacks.dialogRestacked = [this] {
            if (m_dialogBar)
                m_dialogBar->dialogRestacked();
        };
        callbacks.dialogDragged = [this](bool dragged) {
            if (m_dialogBar)
                m_dialogBar->dialogDragged(dragged);
        };
        callbacks.keptOut = [this](HWND dialog) {
            return m_settings.dialogBarExcludedApps.contains(foreground::programOf(dialog), Qt::CaseInsensitive);
        };
        callbacks.autoJumped = [this](HWND dialog, std::wstring from) { // on DialogJump's thread
            QMetaObject::invokeMethod(this, [this, dialog, from = QString::fromStdWString(from)] {
                if (m_dialogBar)
                    m_dialogBar->setOrigin(dialog, from);
            }, Qt::QueuedConnection);
        };
        callbacks.copyPickerPath = [this](HWND dialog, std::wstring path) {
            QMetaObject::invokeMethod(this, [this, dialog, path = QString::fromStdWString(path)] {
                if (m_dialogBar && ::GetForegroundWindow() == dialog && filedialog::kind(dialog) == filedialog::Kind::Tessoa)
                    m_dialogBar->copyPathFallback(dialog, path);
            }, Qt::QueuedConnection);
        };
        callbacks.elevatedNavAvailable = [this] { return m_serviceNav && m_serviceNav->available(); };
        callbacks.navigateElevated = [this](HWND dialog, std::wstring folder) { // may be the worker thread
            if (m_serviceNav)
                m_serviceNav->navigate(dialog, std::move(folder), {}, {});
        };
        callbacks.ownsCompanion = [this](HWND window) {
            return (m_dialogPreview && m_dialogPreview->owns(window))
                || (m_quickLook && m_quickLook->preview() && m_quickLook->preview()->owns(window));
        };
        callbacks.rememberedFolder = [this](const QString& program) -> std::wstring {
            return m_dialogMemory ? m_dialogMemory->folderFor(program).toStdWString() : std::wstring();
        };
        callbacks.rememberFolder = [this](const QString& program, const std::wstring& folder) {
            if (m_dialogMemory)
                m_dialogMemory->remember(program, QString::fromStdWString(folder));
        };
        m_dialogJump = std::make_unique<DialogJump>(std::move(callbacks));
        updateCompanions();
    } else if (!followDialogs) {
        m_dialogJump.reset();
        m_serviceNav.reset();
    }
    if (m_dialogJump) {
        updateDialogHotkey();
        m_dialogJump->setAutoJump(m_settings.dialogAutoJump, m_settings.dialogAutoJumpWhen != u"back");
        m_dialogJump->setRememberFolder(m_settings.dialogRememberFolder);
    }
    // Turned on with a file dialog in front: under it at once.
    if (m_dialogBar && !m_barWindow && m_dialogJump && m_dialogJump->dialog() && createBarWindow())
        m_dialogBar->setDialog(m_dialogJump->dialog(), m_dialogJump->lastAwaitMs(), true);
}

void App::updateDialogHotkey()
{
    if (!m_dialogJump)
        return;
    // The clipboard can keep the file dialog in front while routing its
    // keys. A registered chord would take precedence over its own bindings.
    const bool enabled = m_settings.dialogJump && !recordingHotkey() && !m_keyRouter && !clipboardInCharge()
        && !m_settings.dialogJumpHotkeyTaken(m_settings.dialogJumpHotkey);
    m_dialogJump->setHotkey(enabled ? m_settings.dialogJumpHotkey : QString());
    if (m_dialogBar)
        m_dialogBar->setJumpHotkey(m_dialogJump->registered() ? m_settings.dialogJumpHotkey : QString());
}

void App::answerAutoJump(const QString& when)
{
    m_settings.dialogAutoJumpAsked = true;
    m_settings.dialogAutoJump = when == u"open" || when == u"back";
    if (m_settings.dialogAutoJump)
        m_settings.dialogAutoJumpWhen = when;
    m_settings.save();
    applySettings(false);
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings);
}

void App::excludeFromDialogBar(const QString& app)
{
    if (app.isEmpty() || m_settings.dialogBarExcludedApps.contains(app, Qt::CaseInsensitive))
        return;
    m_settings.dialogBarExcludedApps.append(app);
    m_settings.save();
    applySettings(false);
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings);
}

bool App::createBarWindow()
{
    QQmlComponent component(m_qml.get(), u"WinShun"_s, u"DialogBarWindow"_s);
    QObject* object = component.createWithInitialProperties({{u"bar"_s, QVariant::fromValue(m_dialogBar.get())}});
    auto* window = qobject_cast<QQuickWindow*>(object);
    if (!window) {
        qWarning().noquote() << component.errorString();
        delete object;
        return false;
    }
    // Its list opens and changes length with the rows: on Windows 10 every
    // such resize flashed black for a frame, as the box typed open in a
    // folder did (GitHub #234), until the window had alpha as well.
    win::keepAlpha(window);
    window->create();
    styleWindow(window);
    win::setDarkFrame(window, isDarkMode());
    window->installEventFilter(this); // the Menu key, pasting into the box
    // Gone back to from the clipboard (returnToField): into the box as
    // soon as the bar is up again with its dialog, once it is done showing.
    connect(window, &QWindow::visibleChanged, this, [this](bool visible) {
        if (!visible || std::exchange(m_barFocusDeadline, {}).hasExpired())
            return;
        QMetaObject::invokeMethod(this, [this] {
            if (m_barWindow && m_barWindow->isVisible() && !m_barWindow->isActive()) {
                win::bringToFront(m_barWindow);
                m_barWindow->requestActivate();
            }
        }, Qt::QueuedConnection);
    });
    connect(window, &QWindow::activeChanged, this, &App::updateNumberKeys);
    m_barWindow = window;
    m_dialogBar->setWindow(window);
    if (m_dialogPreview)
        m_dialogPreview->setLauncherWindow(window);
    win::attachIdleGraphics(window, 3s, 60s, [this] {
        if (m_qml)
            m_qml->collectGarbage();
        if (m_idleTrim)
            m_idleTrim->poke();
    });
    // Made for DialogJump's first look at the window in front, before it is
    // there: then applyDialogs() does this.
    updateCompanions();
    return true;
}

DialogRuleStore& App::dialogRules()
{
    if (!m_dialogRules) {
        m_dialogRules = std::make_unique<DialogRuleStore>(Settings::dataDir());
        connect(m_dialogRules.get(), &DialogRuleStore::status, this, [this](const QString& text, bool done) {
            if (m_settingsEditor)
                m_settingsEditor->setDialogRuleStatus(text, !done);
        });
        // A window just learned is usually the one in front: taken now, not
        // when it next comes to the front.
        connect(m_dialogRules.get(), &DialogRuleStore::changed, this, [this] {
            if (m_dialogJump)
                m_dialogJump->lookAgain();
        });
    }
    return *m_dialogRules;
}

void App::updateCompanions()
{
    if (!m_dialogJump)
        return;
    std::vector<HWND> windows;
    for (QWindow* window : {static_cast<QWindow*>(m_barWindow), static_cast<QWindow*>(m_clipWindow)}) {
        if (window)
            windows.push_back(reinterpret_cast<HWND>(window->winId()));
    }
    m_dialogJump->setCompanions(std::move(windows));
}

} // namespace ws
