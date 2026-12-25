// App in other programs' places: the box on the taskbar, letters typed in folders, on the desktop and in Start, Space's
// preview.
#include "App.h"
#include "AppParts.h"
#include "DoubleTapAction.h"
#include "TrayAction.h"
#include "UiSize.h"
#include "AdminDialogHint.h"
#include "AdminTapHint.h"
#include "platform/OcrFiles.h"
#include "Backup.h"
#include "BackupFiles.h"
#include "ClipBackupFiles.h"
#include "Clipboard.h"
#include "DialogBar.h"
#include "Diagnostics.h"
#include "DisplayDiagnostics.h"
#include "FilePreview.h"
#include "QuickLook.h"
#include "FolderMenu.h"
#include "HostedExplorer.h"
#include "IndexFolder.h"
#include "IndexService.h"
#include "KeyChord.h"
#include "Launcher.h"
#include "MovedPlugins.h"
#include "Placement.h"
#include "SavedFile.h"
#include "Secrets.h"
#include "SettingsEditor.h"
#include "SystemTheme.h"
#include "TextField.h"
#include "UpdatePackage.h"
#include "WindowFrame.h"
#include "WinShunUri.h"
#include "platform/ComWorker.h"
#include "platform/Credentials.h"
#include "platform/DialogJump.h"
#include "platform/DisplaySetup.h"
#include "platform/SecuritySetup.h"
#include "platform/ExternalPreview.h"
#include "platform/FileDialog.h"
#include "platform/FileManagers.h"
#include "platform/Foreground.h"
#include "platform/Http.h"
#include "platform/IniStore.h"
#include "platform/MessageWindow.h"
#include "platform/PlainHotkeys.h"
#include "platform/ScreenScale.h"
#include "platform/Shell.h"
#include "platform/SiteIcons.h"
#include "platform/TypeToSearch.h"
#include "platform/FolderViewHit.h"
#include "platform/SelectionMark.h"
#include "platform/TaskbarSearch.h"
#include "platform/TextCaret.h"
#include "platform/WinV.h"
#include "platform/WindowEffects.h"
#include "platform/WindowGraphics.h"
#include "platform/HotkeyText.h"

#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QScopedValueRollback>
#include <QGuiApplication>
#include <QInputMethod>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStandardPaths>

#include <windows.h>

#include <cmath>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

using namespace appparts;

void App::applyTaskbar(bool initial)
{
    // As Win+V (applyClipboard): Explorer gives Win+S up, or takes it back,
    // when it next starts.
    m_winSRegistryFailed = !winv::reconcile(L'S', m_settings.taskbarWinS || m_settings.winShiftS, winKeyOrigin(initial));
    applyTaskbarHotkeys();

    applyTypeToSearch();
    applySearchBox();
}

void App::previewForProgram(HWND owner, const QString& path)
{
    m_externalPreview = true;
    applyQuickLook();
    m_quickLook->previewFile(owner, path);
}

void App::holdPreviewKeys(unsigned keys)
{
    if (!m_messages)
        return;
    // RegisterHotKey itself, not plainkeys: those are relayed past programs
    // run as administrator, and listening for that starts anew at each change.
    for (int i = 0; i < int(std::size(kPreviewHolds)); ++i) {
        const PreviewHold& hold = kPreviewHolds[i];
        ::UnregisterHotKey(m_messages->hwnd(), kPreviewHotkeyId + i);
        if (keys & hold.when)
            ::RegisterHotKey(m_messages->hwnd(), kPreviewHotkeyId + i, hold.modifiers | (hold.repeats ? 0u : MOD_NOREPEAT), hold.vk);
    }
}

// 空格预览 (GitHub #637): there while the setting is on, or once another
// program has asked for a preview. Its window is made the first time it is
// wanted.
void App::applyQuickLook()
{
    if (!m_settings.spacePreview && !m_externalPreview) {
        dropQuickLook();
        return;
    }
    if (m_quickLook) {
        m_quickLook->setSkipped(m_settings.spacePreviewFolders, m_settings.spacePreviewSkipTypes);
        return;
    }
    m_quickLook = std::make_unique<QuickLook>(statePath());
    m_quickLook->setSkipped(m_settings.spacePreviewFolders, m_settings.spacePreviewSkipTypes);
    FilePreview* preview = m_quickLook->preview();
    preview->setWindowFactory([this] { return createQuickLookWindow(); });
    preview->setDark(isDarkMode());
    preview->setTextExtensions(m_settings.contentExtensions);
    connect(m_quickLook.get(), &QuickLook::stateChanged, this, &App::tellTypingPreview);
    connect(m_quickLook.get(), &QuickLook::heldKeysChanged, this, &App::holdPreviewKeys);
    connect(m_quickLook.get(), &QuickLook::openRequested, this, [](const QString& path) { shell::open(path); });
    // Queued: turning it off deletes the object that asks.
    connect(m_quickLook.get(), &QuickLook::turnOffRequested, this, &App::turnOffSpacePreview, Qt::QueuedConnection);
}

void App::dropQuickLook()
{
    if (!m_quickLook)
        return;
    m_quickLook->close();
    delete m_quickLook->preview()->window(); // before what it shows goes
    m_quickLook.reset();
    m_quickLookFrame.reset();
}

// From File Explorer's crash on, Space and the bar by file dialogs were dead
// for a user until their switches had been turned off and on again. Why, is
// not known: killed, hung first, on a second desktop, Win顺 with the user's
// rights or an administrator's, they lived on here. So what the switches do
// is done for the user. A preview Arke asked for stays.
void App::renewFolderWatch()
{
    qInfo() << "File Explorer started again: the preview, typing in folders and the file dialogs' bar made anew";
    if (m_quickLook && !(m_quickLook->external() && m_quickLook->isShowing()))
        dropQuickLook();
    m_typing.reset();
    applyTypeToSearch();
    m_dialogJump.reset();
    dropDialogBar();
    applyDialogs();
}

void App::tellTypingPreview()
{
    // Another program's preview is not the hook's: its keys are hotkeys.
    const QuickLook* look = m_quickLook && !m_quickLook->external() ? m_quickLook.get() : nullptr;
    if (m_typing)
        m_typing->setPreview(look && look->isShowing(), look && look->hasTextPicked(), look && look->holdsFile(),
            look && look->hasText(), look && look->singleColumn(), look && look->canScroll(), look && look->canZoom());
}

// 关掉空格预览, pressed under a preview.
void App::turnOffSpacePreview()
{
    m_settings.spacePreview = false;
    m_settings.save();
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings);
    if (m_backup)
        m_backup->soon();
    applyTypeToSearch();
    if (m_messages && m_messages->trayVisible())
        m_messages->showNotification(tr("空格预览已关掉"), tr("想要时在 设置 › 系统整合 › 文件管理器 里重新打开。"));
}

void App::applyTypeToSearch()
{
    applyQuickLook();
    const TypeToSearch::Surfaces wanted {.startMenu = m_settings.taskbarStartTyping,
        .explorer = m_settings.explorerTyping,
        .opus = m_settings.opusTyping,
        .oneCommander = m_settings.oneCommanderTyping,
        .arke = m_settings.arkeTyping,
        .desktop = m_settings.desktopTyping,
        .pasteFile = m_settings.pasteFileEnabled && m_settings.pasteFileCtrlV,
        .preview = m_settings.spacePreview,
        .dialog = m_settings.dialogBar && m_settings.dialogTyping};
    if (m_typing && m_typing->surfaces() == wanted)
        return;
    m_typing.reset();
    if (wanted == TypeToSearch::Surfaces {})
        return;
    // Called on its thread: hop to the GUI thread.
    TypeToSearch::Callbacks callbacks;
    callbacks.typed = [this] { QMetaObject::invokeMethod(this, &App::startMenuTyped, Qt::QueuedConnection); };
    callbacks.typedInStart = [this](TypeToSearch::RequestId request) {
        QMetaObject::invokeMethod(this, [this, request] { startTyped(request); }, Qt::QueuedConnection);
    };
    callbacks.typedInExplorer = [this](HWND root, HWND tab, unsigned vk, TypeToSearch::RequestId request) {
        QMetaObject::invokeMethod(
            this,
            [this, root, tab, vk, request] {
                qInfo().noquote() << u"Explorer typing: key 0x%1 in window 0x%2"_s.arg(vk, 2, 16, QLatin1Char('0'))
                                         .arg(reinterpret_cast<quintptr>(root), 0, 16);
                folderTyped(root, tab, TypingIn::Explorer, request);
            },
            Qt::QueuedConnection);
    };
    callbacks.typedInOpus = [this](HWND root, HWND tab, unsigned vk, TypeToSearch::RequestId request) {
        QMetaObject::invokeMethod(
            this,
            [this, root, tab, vk, request] {
                qInfo().noquote() << u"Opus typing: key 0x%1 in window 0x%2, tab 0x%3"_s
                                         .arg(vk, 2, 16, QLatin1Char('0'))
                                         .arg(reinterpret_cast<quintptr>(root), 0, 16)
                                         .arg(reinterpret_cast<quintptr>(tab), 0, 16);
                folderTyped(root, tab, TypingIn::Opus, request);
            },
            Qt::QueuedConnection);
    };
    callbacks.typedInPane = [this](TypeToSearch::Pane pane, HWND root, unsigned vk, TypeToSearch::RequestId request) {
        const auto in = pane == TypeToSearch::Pane::Arke ? TypingIn::Arke : TypingIn::OneCommander;
        QMetaObject::invokeMethod(
            this,
            [this, root, in, vk, request] {
                qInfo().noquote() << u"%1 typing: key 0x%2 in window 0x%3"_s.arg(typingManager(in))
                                         .arg(vk, 2, 16, QLatin1Char('0'))
                                         .arg(reinterpret_cast<quintptr>(root), 0, 16);
                folderTyped(root, root, in, request);
            },
            Qt::QueuedConnection);
    };
    callbacks.typedOnDesktop = [this](HWND desktop, HWND focus, bool attached, unsigned vk, TypeToSearch::RequestId request) {
        QMetaObject::invokeMethod(
            this,
            [this, desktop, focus, attached, vk, request] {
                qInfo().noquote() << u"Desktop typing: key 0x%1%2"_s.arg(vk, 2, 16, QLatin1Char('0'))
                                         .arg(attached ? u" (desktop-attached)"_s : QString());
                desktopTyped(desktop, focus, attached, request);
            },
            Qt::QueuedConnection);
    };
    callbacks.typedInDialog = [this](HWND dialog, unsigned vk, TypeToSearch::RequestId request) {
        QMetaObject::invokeMethod(
            this,
            [this, dialog, vk, request] {
                qInfo().noquote() << u"Dialog typing: key 0x%1 in window 0x%2"_s.arg(vk, 2, 16, QLatin1Char('0'))
                                         .arg(reinterpret_cast<quintptr>(dialog), 0, 16);
                dialogTyped(dialog, request);
            },
            Qt::QueuedConnection);
    };
    callbacks.pastedInto = [this](HWND view) {
        QMetaObject::invokeMethod(this, [this, view] { pasteAsFile(view); }, Qt::QueuedConnection);
    };
    callbacks.preview = [this](spacepreview::Act act, HWND root, HWND tab, unsigned vk) {
        QMetaObject::invokeMethod(this, [this, act, root, tab, vk] {
            if (m_quickLook)
                m_quickLook->key(act, root, tab, vk);
        }, Qt::QueuedConnection);
    };
    callbacks.previewIgnored = [this](TypeToSearch::Callbacks::PreviewIgnored info) {
        QMetaObject::invokeMethod(this, [this, info = std::move(info)] {
            if (!m_quickLook)
                return;
            QJsonObject details {
                {u"surface"_s, QString::fromLatin1(info.surface)},
                {u"showing"_s, info.showing},
            };
            if (info.routed)
                details[u"routed"_s] = static_cast<int>(info.routed);
            if (info.modifiers)
                details[u"modifiers"_s] = static_cast<int>(info.modifiers);
            if (!info.focusClass.empty() || info.guiFlags || std::string_view(info.why) == "focus-not-items") {
                details[u"same_root"_s] = info.sameRoot;
                details[u"gui_flags"_s] = static_cast<int>(info.guiFlags);
                if (!info.focusClass.empty())
                    details[u"focus_class"_s] = QString::fromStdWString(info.focusClass);
                if (!info.parentClass.empty())
                    details[u"parent_class"_s] = QString::fromStdWString(info.parentClass);
            }
            m_quickLook->recordIgnored(QString::fromLatin1(info.why), std::move(details));
        }, Qt::QueuedConnection);
    };
    // The keys held for a launcher whose keys are routed to it (GitHub
    // #203): into it as the router's would go, ahead of those, which come
    // after them from the router's thread. Gone meanwhile: to no one.
    callbacks.handedOver = [this](std::vector<KeyRouter::Key> keys) {
        QMetaObject::invokeMethod(this, [this, keys = std::move(keys)] {
            for (const KeyRouter::Key& key : keys)
                launcherRoutedKey(key);
        }, Qt::QueuedConnection);
    };
    m_typing = std::make_unique<TypeToSearch>(wanted, std::move(callbacks));
    m_typing->setRouted(TypeToSearch::Router::Launcher, launcherRouted());
    m_typing->setRouted(TypeToSearch::Router::Clipboard, m_keyRouter != nullptr);
    m_typing->setRouted(TypeToSearch::Router::FolderMenu, m_folderMenu && m_folderMenu->isOpen());
    tellTypingDialog();
    tellTypingPreview();
}

// Typed in the file list of the dialog the bar is under (TypeToSearch, GitHub
// #686): into the bar, the keys following once it has the keyboard.
void App::dialogTyped(HWND dialog, std::uint64_t request)
{
    if (!m_typing || !m_typing->pending(request))
        return;
    const bool started = m_dialogBar && m_settings.dialogTyping && ::GetForegroundWindow() == dialog
        && m_dialogBar->startTyping(dialog, [this, request](bool ready) {
               if (!m_typing || !m_typing->pending(request))
                   return;
               if (ready)
                   m_typing->deliver();
               else
                   m_typing->giveBack(request);
           });
    if (!started) {
        qInfo() << "Dialog typing: the search bar cannot take it; the keys go back to the dialog";
        m_typing->giveBack(request);
    }
}

// The hook: the dialog whose file list takes typing now.
void App::tellTypingDialog()
{
    if (m_typing)
        m_typing->setDialog(m_dialogBar ? m_dialogBar->typingDialog() : nullptr);
}

void App::pasteAsFile(HWND view)
{
    const std::wstring stub =
        QDir::toNativeSeparators(QCoreApplication::applicationDirPath() + u"/WinShunSearch.exe"_s).toStdWString();
    // The window as a number (main.cpp's --paste-file-in); what it says, it takes from Windows.
    const std::wstring args = L"--paste-file-in " + std::to_wstring(reinterpret_cast<std::uintptr_t>(view));
    if (!shell::startUnelevated(stub, args).valid())
        qWarning() << "Paste as file: WinShunSearch.exe did not start, error" << ::GetLastError();
}

void App::applySearchBox()
{
    const bool wanted = m_settings.taskbarSearchBox && taskbar::SearchBox::supported();
    if (wanted && !m_searchBox) {
        // Called on the box's thread: over to the GUI thread.
        taskbar::SearchBox::Callbacks callbacks;
        callbacks.pressed = [this](const taskbar::SearchBox::Press& press) {
            QMetaObject::invokeMethod(this, [this, press] { searchBoxPressed(press); }, Qt::QueuedConnection);
        };
        callbacks.dragged = [this](int anchor, int at) {
            QMetaObject::invokeMethod(this, [this, anchor, at] {
                if (m_launcher->inTaskbarBox())
                    emit m_launcher->selectionRequested(anchor, at);
            }, Qt::QueuedConnection);
        };
        callbacks.shownChanged = [this](taskbar::SearchBox::Hidden why) {
            QMetaObject::invokeMethod(this, [this, why] { setSearchBoxShown(why); }, Qt::QueuedConnection);
        };
        callbacks.caretMoved = [this] {
            QMetaObject::invokeMethod(this, [this] {
                if (m_launcher->inTaskbarBox())
                    QGuiApplication::inputMethod()->update(Qt::ImCursorRectangle);
            }, Qt::QueuedConnection);
        };
        callbacks.formChanged = [this](std::optional<taskbar::Form> form) {
            QMetaObject::invokeMethod(this, [this, form] { setSearchBoxForm(form); }, Qt::QueuedConnection);
        };
        callbacks.classicChanged = [this](bool classic) {
            QMetaObject::invokeMethod(this, [this, classic] { setClassicTaskbar(classic); }, Qt::QueuedConnection);
        };
        m_searchBox = std::make_unique<taskbar::SearchBox>(std::move(callbacks), taskbar::SearchBox::Look {});
        // Until the box has measured it (classicChanged).
        m_classicTaskbar = taskbar::classicTaskList(::FindWindowW(L"Shell_TrayWnd", nullptr)) != nullptr;
        if (m_settingsEditor)
            m_settingsEditor->setClassicTaskbar(m_classicTaskbar);
        setSearchBoxShown(taskbar::SearchBox::Hidden::Pending);
        setSearchBoxForm(std::nullopt);
        updateSearchBoxLook();
    } else if (!wanted && m_searchBox) {
        if (m_launcher->inTaskbarBox())
            hideLauncher();
        m_searchBox.reset();
        setSearchBoxShown(taskbar::SearchBox::Hidden::Pending);
        setSearchBoxForm(std::nullopt);
    }
}

void App::setClassicTaskbar(bool classic)
{
    if (m_classicTaskbar == classic)
        return;
    m_classicTaskbar = classic;
    if (m_settingsEditor)
        m_settingsEditor->setClassicTaskbar(classic);
}

void App::setSearchBoxShown(taskbar::SearchBox::Hidden why)
{
    using Hidden = taskbar::SearchBox::Hidden;
    if (!m_searchBox)
        why = Hidden::Pending; // a late word from a box gone since
    const bool shown = why == Hidden::None;
    m_searchBoxShown = shown;
    m_searchBoxHidden = why;
    if (m_settingsEditor)
        m_settingsEditor->setSearchBoxShown(searchBoxHiddenName(why));
    if (!shown && m_launcher->inTaskbarBox())
        hideLauncher(); // what is typed there would be out of sight
}

void App::setSearchBoxForm(std::optional<taskbar::Form> form)
{
    if (!m_searchBox)
        form.reset(); // a late word from a box gone since
    m_searchBoxForm = form;
    if (m_settingsEditor)
        m_settingsEditor->setSearchBoxForm(searchBoxFormName(form));
    const bool wide = form == taskbar::Form::Box;
    // Narrowed under what is being typed (the taskbar filled up): on in the
    // launcher's own field, the box looking open. Not back the other way
    // while it is open, under the user's hands.
    if (wide || !m_searchBox || !m_launcher->inTaskbarBox() || m_launcherClosing)
        return;
    m_launcher->setInTaskbarBox(false);
    m_searchBox->setText({.active = true});
    updateSearchBoxLook();
}

void App::updateSearchBoxLook()
{
    if (!m_searchBox)
        return;
    const QColor accent = SystemTheme::accentColor();
    taskbar::SearchBox::Look look;
    look.name = tr("Win顺 搜索").toStdWString();
    // One short line, typing there or not: the launcher's tabs say what it
    // searches (the scope's words here changed with it, a fade each time).
    look.placeholder = tr("想搜索什么…").toStdWString();
    look.label = tr("搜索").toStdWString();
    look.accent = RGB(accent.red(), accent.green(), accent.blue());
    // A 界面风格 that marks its search field in colours of its own (a caret
    // colour: brand, tactile) marks the box so too, its caret and selection;
    // otherwise (fluent) the box keeps the accent at the taskbar's light or
    // dark alpha, as Windows' own box.
    const QColor caret = SystemTheme::nativeColor("caret", Qt::transparent);
    look.caret = caret.rgba();
    look.selection = caret.alpha() ? SystemTheme::nativeColor("textSelection", Qt::transparent).rgba() : 0;
    // Its fill, edge and corner as the style's search field, where it has its own (brand, tactile).
    look.fill = SystemTheme::nativeColor("searchBoxFill", Qt::transparent).rgba();
    look.edge = SystemTheme::nativeColor("searchBoxEdge", Qt::transparent).rgba();
    look.radius = SystemTheme::nativeReal("searchBoxRadius", -1);
    look.styleDark = SystemTheme::nativeLook().value(u"dark"_s).toBool();
    look.monoIcon = m_settings.taskbarIcon == u"mono";
    look.roundedCorners = win::roundedCorners();
    using Style = taskbar::SearchBox::Style;
    look.style = m_settings.taskbarSearchBoxStyle == u"icon" ? Style::Icon
        : m_settings.taskbarSearchBoxStyle == u"label"       ? Style::Label
                                                             : Style::Box;
    look.side = m_settings.taskbarSearchBoxSide == u"tray" ? taskbar::Side::Tray : taskbar::Side::Auto;
    m_searchBox->setLook(std::move(look));
}

void App::searchBoxPressed(const taskbar::SearchBox::Press& press)
{
    if (!m_window || !m_searchBox)
        return;
    // Pinned, a window of its own (not over the box, see showLauncher): the
    // box opens and closes it as double Ctrl does. In front a moment ago
    // (the press took the focus from it): hidden; else to the front.
    if (m_launcher->pinned() && launcherShown() && !m_launcherOverBox) {
        const bool wasInFront = m_window->isActive()
            || (m_pinnedLostToBox.isValid() && m_pinnedLostToBox.elapsed() < 500);
        m_pinnedLostToBox.invalidate();
        if (wasInFront)
            hideLauncher();
        else
            showLauncherInBox();
        return;
    }
    if (!launcherShown() || !m_launcherOverBox) {
        showLauncherInBox();
        return;
    }
    if (!m_launcher->inTaskbarBox()) { // its label or icon alone: a button, pressed again
        hideLauncher();
        return;
    }
    // Open over it already: the press took the keyboard (see m_boxPressGrace).
    // Back to the launcher, the caret where the box was pressed.
    m_boxPressGrace.stop();
    if (win::bringToFront(m_window) == win::Front::Refused)
        watchStrandedLauncher();
    m_window->requestActivate();
    if (press.at)
        emit m_launcher->caretRequested(*press.at, press.word);
}

void App::showLauncherInBox()
{
    const std::optional<RECT> box = m_searchBox ? m_searchBox->rect() : std::nullopt;
    if (!box) {
        showLauncher({}, taskbar::locate(false));
        return;
    }
    showLauncher({}, taskbar::locateAt({(box->left + box->right) / 2, box->top}), true);
}

void App::mirrorField(
    const QString& text, int cursor, int selectionStart, int selectionEnd, const QString& composition)
{
    m_fieldShown.active = true;
    m_fieldShown.text = text.toStdWString();
    m_fieldShown.cursor = cursor;
    m_fieldShown.selectionStart = selectionStart;
    m_fieldShown.selectionEnd = selectionEnd;
    m_fieldShown.composition = composition.toStdWString();
    if (m_searchBox && m_launcher->inTaskbarBox() && !m_launcherClosing) // closing: the box is idle already
        m_searchBox->setText(m_fieldShown);
}

std::optional<QRectF> App::boxCaretInField() const
{
    const std::optional<RECT> caret = m_searchBox ? m_searchBox->caret() : std::nullopt;
    if (!caret || !m_window || !m_searchField)
        return std::nullopt;
    // Physical pixels on the screen to the window's logical ones, then the field's.
    POINT origin {};
    ::ClientToScreen(reinterpret_cast<HWND>(m_window->winId()), &origin);
    const qreal scale = m_window->devicePixelRatio();
    const QPointF inWindow((caret->left - origin.x) / scale, (caret->top - origin.y) / scale);
    return QRectF(m_searchField->mapFromScene(inWindow), QSizeF(1, (caret->bottom - caret->top) / scale));
}

void App::startMenuTyped()
{
    // Over the taskbar, where the Start menu was (showing it closes the
    // Start menu, see win::bringToFront), over Win顺's box if it is there;
    // the keys follow once it is ready for them.
    beginHandoff(u"start"_s);
    if (m_searchBoxShown)
        showLauncherInBox();
    else
        showLauncher({}, taskbar::locate(false));
    deliverTyping(); // pinned and up already: it may be now
}

// Typed in the Start menu: the launcher, unless a text box of the menu's own
// has the keyboard (a pinned folder's or a tile group's name being changed),
// which keeps its keys. Asked off the GUI thread: the menu's answer may wait.
void App::startTyped(std::uint64_t request)
{
    if (!m_typing || !m_typing->pending(request))
        return;
    if (!m_typingWorker)
        m_typingWorker = std::make_unique<ComWorker>();
    m_typingWorker->post([this, request] {
        const DWORD process = folderview::startMenuTextFocus();
        // Not the program's behind, should UI Automation still name its box.
        const bool own = process && foreground::isSearchHost(foreground::programOfProcess(process));
        QMetaObject::invokeMethod(
            this,
            [this, request, own] {
                if (!m_typing || !m_typing->pending(request))
                    return;
                if (own) {
                    qInfo() << "Start typing: a text box of the Start menu's has the keyboard; the keys go back to it";
                    m_typing->giveBack(request, true);
                    return;
                }
                startMenuTyped();
            },
            Qt::QueuedConnection);
    });
}

void App::beginHandoff(const QString& surface)
{
    if (m_deliverTyping)
        m_handoff.outcome = u"replaced"_s; // asked for again before the keys went
    endHandoff(); // the last one's, should its watch still be on
    m_deliverTyping = true;
    m_handoff = {.surface = surface, .asked = std::chrono::steady_clock::now()};
}

void App::deliverTyping()
{
    using Clock = std::chrono::steady_clock;
    using std::chrono::milliseconds;
    if (!m_deliverTyping)
        return;
    if (!m_typing || !m_window) { // gone meanwhile: nothing left to wait for
        m_typingCap.stop();
        m_deliverTyping = false;
        m_handoff.outcome = u"gone"_s;
        endHandoff();
        return;
    }
    // Ready as a user's typing would find it (searchtyping::handoff): active,
    // its field Qt's focus object (the one with the window's input method
    // context), its first frame on the screen. In front too, which the hook
    // waits for as it types (GitHub #66).
    const Clock::time_point now = Clock::now();
    const HWND window = reinterpret_cast<HWND>(m_window->winId());
    const QObject* focus = QGuiApplication::focusObject();
    const searchtyping::LauncherState state {
        .active = m_window->isActive(),
        .fieldFocused = focus && (focus == m_searchField || focus->objectName() == u"panelSearchField"),
        // Drawn and kept from view for the rows of these very keys (TypedRows): as revealed.
        .revealed = m_window->isVisible() && !m_launcherReveal.pending() && !m_prewarming.load()
            && (!isCloaked(window) || m_typedRows == TypedRows::Awaited),
        .preparing = m_launcherOpening,
        .routed = launcherRouted(),
    };
    const auto note = [now](Clock::time_point& at, bool came) {
        if (came && at == Clock::time_point {})
            at = now;
    };
    note(m_handoff.active, state.active);
    note(m_handoff.focused, state.active && state.fieldFocused);
    note(m_handoff.revealed, state.revealed);
    note(m_handoff.routed, state.routed);
    // Since it took typing: active, or (refused the front) its keys routed to it.
    const Clock::time_point took = state.routed ? m_handoff.routed : m_handoff.active;
    const bool wasActive = took != Clock::time_point {};
    std::optional<unsigned> sinceActive;
    if (wasActive)
        sinceActive = static_cast<unsigned>(std::chrono::duration_cast<milliseconds>(now - took).count());
    const searchtyping::Handoff handoff = searchtyping::handoff(state, sinceActive);
    if (handoff == searchtyping::Handoff::Wait) {
        // Never active: the hook's hold has dropped the keys by then.
        const Clock::time_point until
            = wasActive ? took + milliseconds(searchtyping::kHandoffCapMs)
                        : m_handoff.asked + milliseconds(searchtyping::kWaitForLauncherMs);
        if (!wasActive && now >= until) {
            m_deliverTyping = false;
            m_handoff.outcome = u"never-active"_s;
            endHandoff();
            return;
        }
        m_typingCap.start(std::max(1, static_cast<int>(std::chrono::ceil<milliseconds>(until - now).count())));
        return;
    }
    m_typingCap.stop();
    m_deliverTyping = false;
    m_handoff.delivered = now;
    m_handoff.outcome = state.routed ? u"routed"_s : handoff == searchtyping::Handoff::Deliver ? u"ready"_s : u"cap"_s;
    QStringList missing;
    if (!state.active)
        missing << u"active"_s;
    if (!state.fieldFocused)
        missing << u"focused"_s;
    if (!state.revealed)
        missing << u"revealed"_s;
    m_handoff.missing = missing.join(u',');
    m_handoff.inFront = ::GetForegroundWindow() == window;
    // Routed, the keys go as the layout of the window in front types them.
    m_handoff.layout = static_cast<quint32>(reinterpret_cast<quintptr>(::GetKeyboardLayout(
        state.routed ? ::GetWindowThreadProcessId(::GetForegroundWindow(), nullptr) : 0)));
    if (state.routed) {
        // Refused the front, its keys come through its router: the keys held
        // go to it as they are, never typed again (refused too, GitHub #203).
        // No input method composes them, nor the ones after (KeyRouter).
        m_typing->handOver();
    } else {
        applyLettersOnOpen(/*forceRecheck=*/true); // ahead of the keys, including any async TSF reset during reveal wait
        m_typing->deliver();
    }
    m_keysWatch->start(window);
    m_handoffWatch.start();
}

void App::endHandoff()
{
    using Clock = std::chrono::steady_clock;
    m_handoffWatch.stop();
    const LauncherKeysWatch::Seen seen = m_keysWatch ? m_keysWatch->stop() : LauncherKeysWatch::Seen {};
    if (m_handoff.surface.isEmpty())
        return;
    // From the first key of the hold (the hook's), unless that is a later
    // hold's already; -1: did not come.
    const TypeToSearch::Timing timing = m_typing ? m_typing->timing() : TypeToSearch::Timing {};
    const bool sameHold = timing.firstKey != Clock::time_point {} && timing.firstKey <= m_handoff.asked;
    const Clock::time_point from = sameHold ? timing.firstKey : m_handoff.asked;
    const auto ms = [from](Clock::time_point at) {
        return at == Clock::time_point {} ? -1
                                          : static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(at - from).count());
    };
    const InputMethodInfo inputMethod = activeInputMethod(); // TSF's, off the keys' way (a moment after)
    const quint32 layout = m_handoff.layout ? m_handoff.layout : static_cast<quint32>(inputMethod.layout);
    QJsonObject details {
        {u"surface"_s, m_handoff.surface},
        {u"outcome"_s, m_handoff.outcome},
        {u"missing"_s, m_handoff.missing},
        {u"inFront"_s, m_handoff.inFront},
        {u"presses"_s, sameHold && timing.sent != Clock::time_point {} ? timing.presses : -1},
        {u"hkl"_s, u"0x%1"_s.arg(layout, 8, 16, u'0')},
        {u"tip"_s, QString::fromStdWString(inputMethod.service)},
        {u"tipName"_s, QString::fromStdWString(inputMethod.name)},
        {u"askedMs"_s, ms(m_handoff.asked)},
        {u"activeMs"_s, ms(m_handoff.active)},
        {u"focusedMs"_s, ms(m_handoff.focused)},
        {u"revealedMs"_s, ms(m_handoff.revealed)},
        {u"routedMs"_s, ms(m_handoff.routed)},
        {u"deliveredMs"_s, ms(m_handoff.delivered)},
        {u"sentMs"_s, ms(sameHold ? timing.sent : Clock::time_point {})},
        {u"keyMs"_s, ms(seen.key)},
        {u"imeTook"_s, seen.imeTook},
        {u"keyDowns"_s, seen.keys},
        {u"compositionMs"_s, ms(seen.composition)},
        {u"candidatesMs"_s, ms(seen.candidates)},
        {u"preeditMs"_s, ms(seen.preedit)},
        {u"textMs"_s, ms(seen.text)},
        {u"drawnMs"_s, ms(seen.drawn)},
    };
    if (!m_handoff.placed.isEmpty())
        details.insert(u"placed"_s, m_handoff.placed);
    if (!m_handoff.front.isEmpty())
        details.insert(u"front"_s, m_handoff.front);
    m_handoff = {};
    diagnostics::record(u"typing-handoff"_s, details);
}

void App::armLettersOnOpen()
{
    m_lettersSettleTimer.stop();
    m_lettersGuardStep = 0;
    m_lettersGuardRetries = 0;
    if (!m_settings.englishOnOpen) {
        m_lettersPending = false;
        m_lettersGuard = false;
        return;
    }
    win::prepareTextInput();
    m_lettersPending = true;
    m_lettersGuard = true;
    const auto schedule = win::lettersSettleSchedule(m_lettersFirstActivation);
    if (!schedule.empty())
        m_lettersSettleTimer.start(schedule.front());
}

void App::disarmLettersGuard()
{
    m_lettersGuard = false;
    m_lettersSettleTimer.stop();
}

void App::lettersOnOpen()
{
    applyLettersOnOpen(false);
}

void App::recheckLettersOnOpen()
{
    applyLettersOnOpen(true);
}

void App::advanceLettersGuard()
{
    if (!m_lettersGuard)
        return;
    applyLettersOnOpen(true);
    if (!m_lettersGuard)
        return;
    const auto schedule = win::lettersSettleSchedule(m_lettersFirstActivation);
    ++m_lettersGuardStep;
    if (static_cast<std::size_t>(m_lettersGuardStep) < schedule.size()) {
        m_lettersSettleTimer.start(schedule[static_cast<std::size_t>(m_lettersGuardStep)]);
    } else {
        m_lettersFirstActivation = false;
        disarmLettersGuard();
    }
}

// Once an opening, when its field (the box's or the panel's) has the focus:
// Qt has given the window its input method context by then. A brief settle
// guard also catches cold-boot async TSF initialization pushing Chinese back
// before any user key arrives; any fresh key press (including Shift) disarms
// the guard immediately so switching back to Chinese in the box is never
// undone. Only Win顺's own context (this thread's): the program it came from
// keeps its input method as it was.
void App::applyLettersOnOpen(bool forceRecheck)
{
    if ((!m_lettersPending && (!forceRecheck || !m_lettersGuard)) || !m_window || !m_window->isActive())
        return;
    const QObject* focus = QGuiApplication::focusObject();
    if (!focus || (focus != m_searchField && focus->objectName() != u"panelSearchField"))
        return;
    const HWND hwnd = reinterpret_cast<HWND>(m_window->winId());
    if (!m_lettersPending) {
        if (m_lettersGuardRetries >= win::kMaxLettersGuardRetries || !win::inputModeNeedsLetters(hwnd))
            return;
    }
    QScopedValueRollback switching(m_switchingLetters, true);
    const win::LettersSwitch done = win::switchToLetters(hwnd);
    if (!done.context)
        return; // none yet: when it has one
    const bool wasPending = std::exchange(m_lettersPending, false);
    if (!wasPending)
        ++m_lettersGuardRetries;
    m_lettersSwitch = win::mergeLettersSwitch(m_lettersSwitch, done);
    if (!done.changed)
        return;
    qInfo().noquote() << u"Input method to English on opening%1: open %2 -> %3, conversion 0x%4 -> 0x%5"_s
                             .arg(wasPending ? QString() : u" (settle guard)"_s)
                             .arg(int(done.before.open))
                             .arg(int(done.after.open))
                             .arg(done.before.conversion, 0, 16)
                             .arg(done.after.conversion, 0, 16);
}

void App::restoreLauncherInputMode()
{
    if (!m_lettersPending)
        m_lettersFirstActivation = false;
    m_lettersPending = false;
    disarmLettersGuard();
    win::restoreInputMode(std::exchange(m_lettersSwitch, {}));
}

// Any thread with COM: the folder 360文件夹's tab shows (folderview::Hit::hosted).
std::optional<QString> App::hostedPlace(HWND frame, HWND control) const
{
    QElapsedTimer clock;
    clock.start();
    const hostedexplorer::Shown shown = hostedexplorer::shown(frame, control);
    const std::shared_ptr<FileIndex> index = m_index ? m_index->index() : nullptr;
    const std::optional<QString> place = hostedexplorer::place(shown, index.get());
    qInfo().noquote() << u"360文件夹: %1 names listed, folder %2, %3 ms"_s.arg(shown.names.size())
                             .arg(place ? (place->isEmpty() ? u"(the whole PC)"_s : u"known"_s) : u"not told"_s)
                             .arg(clock.elapsed());
    return place;
}

QString App::typingManager(TypingIn in)
{
    switch (in) {
    case TypingIn::Explorer: return u"explorer"_s;
    case TypingIn::Opus: return u"dopus"_s;
    case TypingIn::OneCommander: return u"onecommander"_s;
    case TypingIn::Arke: return u"arke"_s;
    }
    Q_UNREACHABLE();
}

void App::folderTyped(HWND root, HWND tab, TypingIn in, std::uint64_t request)
{
    if (!m_typing || !m_typing->pending(request))
        return;
    // Explorer's COM, Opus's DOpusRT query and UI Automation in OneCommander or Arke
    // can wait on the file manager: on a worker of its own, never the GUI
    // thread. The hook holds keys meanwhile.
    if (!m_typingWorker)
        m_typingWorker = std::make_unique<ComWorker>();
    m_typingWorker->post([this, root, tab, in, request] {
        QElapsedTimer clock;
        clock.start();
        // Opus's tab without a folder on disk (This PC, a library, FTP): known
        // all the same, and searched as the whole PC (GitHub #82); so is
        // OneCommander's pane. Arke requires a real folder and a matching list.
        // 360文件夹's tab: told by what it shows
        // (hostedexplorer::place).
        std::optional<std::wstring> place;
        RECT list {};
        bool notFileList = false;
        filemanager::ArkeTypingOutcome arkeOutcome;
        bool recordArkeSkip = false;
        if (in == TypingIn::OneCommander || in == TypingIn::Arke) {
            // What has its keyboard first: typed in its sidebar or on a
            // toolbar, the keys are its (and the next ones, TypeToSearch).
            const auto typing = in == TypingIn::Arke ? filemanager::arkeTyping(root, &arkeOutcome)
                                                     : filemanager::oneCommanderTyping(root);
            if (typing) {
                place = typing->folder;
                list = typing->list;
            } else if (in == TypingIn::Arke) {
                // Only engage the 2 s elsewhere cooldown when UIA confirmed
                // focus is on another Arke control (Edit, sidebar, menu...),
                // not on transient cold-UIA or IPC misses (#856).
                notFileList = arkeOutcome.elsewhere;
                recordArkeSkip = true;
            } else {
                notFileList = true;
            }
        } else if (in == TypingIn::Opus) {
            place = filemanager::opusPlace(tab);
        } else if (folderview::classifyWindow(root).hosted) {
            if (const std::optional<QString> hosted = hostedPlace(root, tab))
                place = hosted->toStdWString();
        } else {
            place = filemanager::explorerPlace(tab);
        }
        const QString folder = QString::fromStdWString(place.value_or(std::wstring()));
        const bool known = place.has_value(); // with no folder: This PC and the like, the whole PC is searched (#82, #329)
        const qint64 elapsedMs = clock.elapsed();
        if (recordArkeSkip) {
            qInfo().noquote() << u"arke typing skipped (%1, type=%2, attempts=%3, elsewhere=%4, %5 ms)"_s
                                     .arg(QString::fromLatin1(arkeOutcome.why))
                                     .arg(arkeOutcome.controlType)
                                     .arg(arkeOutcome.attempts)
                                     .arg(arkeOutcome.elsewhere ? u"true"_s : u"false"_s)
                                     .arg(elapsedMs);
        } else {
            qInfo().noquote() << typingManager(in) << "typing:"
                              << (notFileList ? u"not in a file list, %1 ms"_s.arg(elapsedMs)
                                              : u"folder \"%1\"%2 %3 ms"_s.arg(folder, known ? QString() : u" (none)"_s).arg(elapsedMs));
        }
        QMetaObject::invokeMethod(
            this,
            [this, root, tab, in, request, known, folder, list, notFileList, recordArkeSkip, arkeOutcome, elapsedMs] {
                if (recordArkeSkip) {
                    const QString why = QString::fromLatin1(arkeOutcome.why);
                    if (!m_arkeTypingSkipped.contains(why)) {
                        m_arkeTypingSkipped.insert(why);
                        diagnostics::record(u"arke-typing-skipped"_s,
                            {{u"why"_s, why},
                                {u"elsewhere"_s, arkeOutcome.elsewhere},
                                {u"control_type"_s, static_cast<qint64>(arkeOutcome.controlType)},
                                {u"attempts"_s, arkeOutcome.attempts},
                                {u"folder_known"_s, arkeOutcome.folderKnown},
                                {u"label_empty"_s, arkeOutcome.labelEmpty},
                                {u"ms"_s, elapsedMs}});
                    }
                }
                typingFolderKnown(root, tab, in, request, known, folder, list, notFileList);
            },
            Qt::QueuedConnection);
    });
}

// Typed on the desktop (GitHub #314): the launcher as its hotkey opens it,
// nothing before the words, which follow once it is ready for them. On the
// native shell desktop (`!attached`) this runs with zero delay; on a third-party
// window anchored to the desktop layer (`attached`: desktop organizer canvas or
// fence), UIA is checked off the GUI thread first so typing inside a rename
// field, search box or desktop sticky note gets its keys back.
void App::desktopTyped(HWND desktop, HWND focus, bool attached, std::uint64_t request)
{
    if (!m_typing || !m_typing->pending(request))
        return;
    if (!m_settings.desktopTyping || !m_window || ::GetForegroundWindow() != desktop) {
        qInfo() << "Desktop typing: the desktop is no longer in front; the keys go back to it";
        m_typing->giveBack(request);
        return;
    }
    if (!attached) {
        beginHandoff(u"desktop"_s);
        showLauncher();
        deliverTyping(); // pinned and up already: it may be now
        return;
    }
    if (!m_typingWorker)
        m_typingWorker = std::make_unique<ComWorker>();
    m_typingWorker->post([this, desktop, focus, request] {
        QElapsedTimer clock;
        clock.start();
        const bool allowed = folderview::desktopFocusAllowsTyping(desktop, focus);
        qInfo().noquote() << u"Desktop typing (attached): %1 %2 ms"_s
                                 .arg(allowed ? u"allowed"_s : u"text/menu focused, giving back"_s)
                                 .arg(clock.elapsed());
        QMetaObject::invokeMethod(
            this,
            [this, desktop, request, allowed] {
                if (!m_typing || !m_typing->pending(request))
                    return;
                if (!allowed || !m_settings.desktopTyping || !m_window || ::GetForegroundWindow() != desktop) {
                    m_typing->giveBack(request, !allowed);
                    return;
                }
                beginHandoff(u"desktop"_s);
                showLauncher();
                deliverTyping();
            },
            Qt::QueuedConnection);
    });
}

void App::typingFolderKnown(HWND root, HWND tab, TypingIn in, std::uint64_t request, bool known, const QString& folder,
    const RECT& list, bool notFileList)
{
    if (!m_typing || !m_typing->pending(request))
        return;
    // Neither a folder on disk nor a place to search the whole PC from (the
    // Recycle Bin, a search's results, the Control Panel): the keys were
    // Explorer's after all, which jumps by them as it would have. This PC,
    // Home and Quick access (and in Opus any tab without a folder) are
    // `known` with no folder: the whole PC is searched (GitHub #82, #329).
    const auto explorerTab = [root]() -> HWND {
        GUITHREADINFO focus {sizeof focus};
        const bool items = ::GetGUIThreadInfo(::GetWindowThreadProcessId(root, nullptr), &focus)
            && searchtyping::focusOf(static_cast<unsigned>(focus.flags), true) == searchtyping::Focus::ItemsView;
        return items ? folderview::classify(focus.hwndFocus, {}).tab : nullptr;
    };
    // The single-HWND managers were checked just now by folderTyped.
    const bool pane = in == TypingIn::OneCommander || in == TypingIn::Arke;
    const bool sameFocus = ::GetForegroundWindow() == root
        && (pane ? root : in == TypingIn::Opus ? folderview::opusTypingView(root) : explorerTab()) == tab;
    const bool on = in == TypingIn::Arke ? m_settings.arkeTyping
        : in == TypingIn::OneCommander ? m_settings.oneCommanderTyping
        : in == TypingIn::Opus                   ? m_settings.opusTyping
                                                 : m_settings.explorerTyping;
    if (!known || !on || !m_window || !sameFocus) {
        qInfo() << "Folder typing: no folder or focus changed; give back to the original view only";
        m_typing->giveBack(request, notFileList);
        return;
    }
    // The folder typed, the words to come after it (as Explorer's "search
    // here", GitHub #20); on the monitor of that window, which need not be
    // the mouse's. The keys follow once the launcher is ready for them.
    beginHandoff(in == TypingIn::Opus ? u"opus"_s : typingManager(in));
    showFolderSearch(root, tab, in, folder, list);
    deliverTyping(); // pinned and up already: it may be now
}

void App::showFolderSearch(HWND root, HWND tab, TypingIn in, const QString& folder, const RECT& paneList)
{
    const bool opus = in == TypingIn::Opus;
    // Typed in Opus, the box sits in the corner of its file list (as Listary's
    // does) rather than over it, and may search the whole PC (GitHub #82).
    // No folder there (This PC and the like): the whole PC too.
    const bool everywhere = folder.isEmpty() || (opus && m_settings.opusTypingScope == u"all");
    const QString prefix = everywhere ? QString() : folder.endsWith(u'\\') ? folder + u' ' : folder + u"\\ "_s;
    // On the monitor of the list typed in (a lister over two may have the other on the other).
    // Folder typing uses a compact panel in the file list's bottom-right
    // corner, even when there is space beside the window (GitHub #234).
    // OneCommander or Arke: the file list typed in, as UI Automation told it (none:
    // the window had the focus itself, the box goes beside the window).
    const RECT list = in == TypingIn::Explorer ? folderview::explorerTypingCorner(root, tab) : paneList;
    // Pinned and up, or the panel: where it is (showLauncher).
    const QString kept = m_launcher->pinned() && launcherShown() ? u"pinned"_s : m_launcher->panel() ? u"panel"_s : QString();
    m_launcher->awaitTyping(prefix); // the key typed follows: nothing listed before it
    showLauncher(prefix, {}, false, screenOf(::MonitorFromWindow(opus ? tab : root, MONITOR_DEFAULTTONEAREST)), opus ? tab : root, opus,
        list);
    // Opened anew: not to be seen until the rows of the key typed are in it
    // (revealLauncher), so it comes up once, as tall as it will be. Seen
    // empty first, it grew a moment later, and a window without Mica
    // (Windows 10) showed black where it had grown until its next frame
    // (GitHub #234).
    m_typedRows = m_launcherReveal.pending() ? TypedRows::FirstFrame : TypedRows::No;
    m_typedRowsClock.start();
    qInfo() << "Folder typing: the box is" << (m_typedRows == TypedRows::No ? "up already" : "kept from view for the key's rows");
    m_typingOrigin = {root, tab, in, folder}; // after showLauncher, which clears it
    // For the journal's typing-handoff: how it was placed, the window typed
    // in, its file list and the work area (screen pixels), the box where Qt
    // put it (its pixels on that screen). No titles, no folders.
    const auto rectOf = [](const RECT& r) {
        return QJsonArray {int(r.left), int(r.top), int(r.right - r.left), int(r.bottom - r.top)};
    };
    QJsonObject placed {{u"by"_s, !kept.isEmpty()   ? kept
                                 : !m_placement->avoiding() ? u"home"_s
                                 : m_placement->avoidingInside() ? u"list"_s
                                                                 : u"beside"_s}};
    RECT bounds {};
    if (::GetWindowRect(root, &bounds))
        placed.insert(u"window"_s, rectOf(bounds));
    if (!opus && !::IsRectEmpty(&list))
        placed.insert(u"list"_s, rectOf(list));
    MONITORINFO monitor {sizeof monitor};
    if (::GetMonitorInfoW(::MonitorFromWindow(root, MONITOR_DEFAULTTONEAREST), &monitor))
        placed.insert(u"work"_s, rectOf(monitor.rcWork));
    if (m_window) {
        const QRect box = m_window->geometry();
        placed.insert(u"box"_s, QJsonArray {box.x(), box.y(), box.width(), box.height()});
        placed.insert(u"scale"_s, m_window->devicePixelRatio());
    }
    m_handoff.placed = placed;
    // What is found in that folder first, then elsewhere (or there alone, as
    // set: Launcher::setFolderTypingOnly), as Listary lists it (GitHub #110).
    // After showLauncher too, which forgets the folder typed in before.
    m_launcher->setTypingFolder(prefix);
    followTypingSelection();
}

void App::resolveRunContextFolder()
{
    if (!m_launcher || !launcherShown())
        return;
    const HWND window = m_runContextWindow;
    const HWND root = window && ::IsWindow(window) ? folderview::frameOf(window) : nullptr;
    if (!root)
        return;
    const folderview::Hit hit = folderview::classifyWindow(root);
    if (hit.surface == folderview::Surface::Desktop) {
        const QString desktop = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
        if (!desktop.isEmpty())
            m_launcher->setContextFolder(QDir::toNativeSeparators(desktop));
        return;
    }
    const bool explorer = hit.surface == folderview::Surface::Explorer;
    const std::optional<filemanager::Kind> manager = explorer ? std::nullopt : filemanager::kindOf(root);
    // Custom is never a window's kind (kindOf). Pulse is read on the worker: its
    // session may be waited for, a few seconds right after going somewhere.
    if (!explorer && !manager)
        return;
    const std::uint64_t ask = ++m_contextFolderAsk;
    if (!m_typingWorker)
        m_typingWorker = std::make_unique<ComWorker>();
    m_typingWorker->post([this, hit, explorer, root, ask] {
        const QString folder = explorer
            ? (hit.hosted ? hostedPlace(hit.root, hit.tab).value_or(QString())
                          : QString::fromStdWString(filemanager::explorerFolder(hit.tab)))
            : QString::fromStdWString(filemanager::frontFolder(root));
        if (folder.isEmpty())
            return;
        QMetaObject::invokeMethod(
            this,
            [this, ask, folder] {
                if (ask == m_contextFolderAsk && m_launcher && launcherShown())
                    m_launcher->setContextFolder(folder);
            },
            Qt::QueuedConnection);
    });
}

void App::cancelTypingSelection()
{
    m_typingSelectionTimer.stop();
    m_typingSelection.request_stop();
    m_typingSelection = std::stop_source {};
}

void App::followTypingSelection()
{
    cancelTypingSelection();
    if (m_typingOrigin.tab && !m_typingOrigin.shortcutManager && m_typingOrigin.in == TypingIn::Explorer)
        m_typingSelectionTimer.start();
}

void App::placeSelectionMark(const std::optional<RECT>& bounds)
{
    // Above the window typed in as a whole: Clover's, which holds Explorer's in a tab.
    const HWND over = m_typingOrigin.root && ::IsWindow(m_typingOrigin.root) ? ::GetAncestor(m_typingOrigin.root, GA_ROOT) : nullptr;
    if (!over || !m_typingOrigin.tab || m_typingOrigin.shortcutManager || m_typingOrigin.in != TypingIn::Explorer
        || !launcherShown() || !m_settings.explorerTypingFrame) {
        hideSelectionMark();
        return;
    }
    if (!m_selectionMark)
        m_selectionMark = std::make_unique<win::SelectionMark>();
    // Scrolled out of sight: hidden until it is back (the timer goes on).
    if (bounds)
        m_selectionMark->show(*bounds, over);
    else
        m_selectionMark->hide();
    if (!m_selectionMarkTimer.isActive())
        m_selectionMarkTimer.start();
}

void App::followSelectionMark()
{
    const TypingOrigin origin = m_typingOrigin;
    if (!origin.tab || origin.shortcutManager || origin.in != TypingIn::Explorer || !launcherShown() || !m_typingWorker
        || !m_settings.explorerTypingFrame) {
        hideSelectionMark();
        return;
    }
    // Not while a menu of the launcher's is open, nor twice at once.
    if (m_selectionMarkAsked || !m_window || ::GetForegroundWindow() != reinterpret_cast<HWND>(m_window->winId()))
        return;
    m_selectionMarkAsked = true;
    m_typingWorker->post([this, origin, stop = m_typingSelection.get_token()] {
        const auto bounds = stop.stop_requested() ? std::nullopt : folderview::explorerSelectedItem(origin.root, origin.tab);
        QMetaObject::invokeMethod(this, [this, stop, bounds] {
            m_selectionMarkAsked = false;
            if (!stop.stop_requested() && m_selectionMarkTimer.isActive())
                placeSelectionMark(bounds);
        }, Qt::QueuedConnection);
    });
}

void App::hideSelectionMark()
{
    m_selectionMarkTimer.stop();
    if (m_selectionMark)
        m_selectionMark->hide();
}

bool App::revealInTypingTab(const QString& path)
{
    // When invoked by shortcut with openInOriginTab, navigate the originating
    // file manager window regardless of the default file manager setting.
    // A drive has nothing above it to select it in: open the drive there.
    const QFileInfo info(path);
    if (m_typingOrigin.shortcutManager) {
        if (info.isRoot())
            return openInTypingTab(QDir::toNativeSeparators(info.filePath()));
        return openInTypingTab(QDir::toNativeSeparators(info.absolutePath()), QDir::toNativeSeparators(path));
    }
    // Opus, OneCommander and Arke keep the originating pane. Explorer follows the
    // chosen manager. A drive has nothing above it to select it in.
    if ((m_typingOrigin.in == TypingIn::Explorer && shell::fileManager() != filemanager::Kind::Explorer) || info.isRoot())
        return false;
    return openInTypingTab(QDir::toNativeSeparators(info.absolutePath()), QDir::toNativeSeparators(path));
}

bool App::openInTypingTab(const QString& folder, const QString& select)
{
    cancelTypingSelection();
    hideSelectionMark();
    const TypingOrigin from = std::exchange(m_typingOrigin, {});
    if (!from.tab)
        return false;
    const HWND root = ::IsWindow(from.tab) ? folderview::frameOf(from.tab) : nullptr;
    DWORD pid = 0;
    if (!root || root != from.root || (from.pid && (!::GetWindowThreadProcessId(root, &pid) || pid != from.pid))) {
        qWarning() << "Folder typing: the tab typed in is gone; the folder opens in a new window";
        return false;
    }
    if (!m_typingWorker)
        m_typingWorker = std::make_unique<ComWorker>();
    if (from.shortcutManager) {
        const filemanager::Kind manager = *from.shortcutManager;
        // Explorer and Opus /acmd need the originating window in front before
        // navigating; other managers either activate on success or bring
        // themselves forward (avoid flashing an unsupported peer before fallback).
        if (manager == filemanager::Kind::Explorer || manager == filemanager::Kind::DirectoryOpus)
            ::SetForegroundWindow(root);
        else if (from.pid)
            ::AllowSetForegroundWindow(from.pid);
        m_typingWorker->post([from, manager, path = QDir::toNativeSeparators(folder), select = QDir::toNativeSeparators(select)] {
            DWORD currentPid = 0;
            if (::GetWindowThreadProcessId(from.root, &currentPid) && currentPid == from.pid
                && filemanager::goToInWindow(manager, from.root, from.tab, path.toStdWString(), select.toStdWString()))
                return;
            if (select.isEmpty())
                shell::open(path);
            else
                shell::reveal(select);
        });
        return true;
    }
    // Back to the front first (allowed: the launcher is in front), as Esc
    // does; the tab goes there on the worker that asks the file manager its folder,
    // which waits until it shows it: a key typed at once, asked behind it,
    // searches the new folder.
    ::SetForegroundWindow(root);
    if (from.in == TypingIn::OneCommander || from.in == TypingIn::Arke) {
        // Its active pane, the one typed in (its focus moved nowhere since:
        // the launcher had it). A file is selected in its folder.
        m_typingWorker->post([from, path = QDir::toNativeSeparators(folder), select] {
            // OneCommander's own interface selects a file in its folder but goes INTO a folder
            // it is given: for a folder to show, the folder above is what it can be told.
            const QString target = select.isEmpty() || QFileInfo(select).isDir() ? path : select;
            const bool opened = from.in == TypingIn::Arke
                ? filemanager::goToInArkeWindow(from.root, path.toStdWString(), select.toStdWString())
                : filemanager::goToInOneCommanderWindow(from.root, target.toStdWString());
            if (!opened) {
                qWarning() << typingManager(from.in) << "typing: cannot navigate the original pane";
                if (select.isEmpty())
                    shell::open(path);
                else
                    shell::reveal(select);
            }
        });
        return true;
    }
    if (from.in == TypingIn::Opus) {
        m_typingWorker->post([from, path = QDir::toNativeSeparators(folder), select] {
            if (!filemanager::goToInOpusView(from.root, from.tab, path.toStdWString(), select.toStdWString())) {
                qWarning()
                    << "Opus typing: cannot navigate the original view; open through the chosen file manager";
                if (select.isEmpty())
                    shell::open(path);
                else
                    shell::reveal(select);
            }
        });
        return true;
    }
    m_typingWorker->post([tab = from.tab, path = QDir::toNativeSeparators(folder), select] {
        QElapsedTimer clock;
        clock.start();
        if (filemanager::goToKeepingFocus(tab, path.toStdWString(), select.toStdWString())) {
            qInfo().noquote() << u"Explorer typing: the tab went to \"%1\", %2 ms"_s.arg(path).arg(clock.elapsed());
            return;
        }
        qWarning() << "Explorer typing: the tab is not among the shell's windows; a new window instead";
        if (select.isEmpty())
            shell::open(path);
        else
            shell::reveal(select);
    });
    return true;
}

} // namespace ws
