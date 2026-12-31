// App's clipboard window: the keys it takes without the focus, the hold of its shortcut, shown and hidden.
#include "App.h"
#include "AppParts.h"
#include "DoubleTapAction.h"
#include "UiSize.h"
#include "BackupFiles.h"
#include "ClipImportJob.h"
#include "ClipStore.h"
#include "Clipboard.h"
#include "ClipboardDisplay.h"
#include "Diagnostics.h"
#include "DisplayDiagnostics.h"
#include "FilePreview.h"
#include "QuickLook.h"
#include "IndexFolder.h"
#include "KeyChord.h"
#include "Launcher.h"
#include "McpTools.h"
#include "MissingFiles.h"
#include "MovedPlugins.h"
#include "Placement.h"
#include "SavedFile.h"
#include "Secrets.h"
#include "ShortcutAgain.h"
#include "SettingsEditor.h"
#include "SystemTheme.h"
#include "TextField.h"
#include "TriggerJournal.h"
#include "Unc.h"
#include "WindowFrame.h"
#include "platform/ClipboardWatcher.h"
#include "platform/DisplaySetup.h"
#include "platform/SecuritySetup.h"
#include "platform/ExternalPreview.h"
#include "platform/FileManagers.h"
#include "platform/Foreground.h"
#include "platform/Http.h"
#include "platform/IdleTrim.h"
#include "platform/IniStore.h"
#include "platform/Integrity.h"
#include "platform/MessageWindow.h"
#include "platform/Paster.h"
#include "platform/Power.h"
#include "platform/ScreenScale.h"
#include "platform/SelectedText.h"
#include "CaptureSurfaceProtocol.h"
#include "platform/Shell.h"
#include "platform/SiteIcons.h"
#include "platform/TypeToSearch.h"
#include "platform/SelectionMark.h"
#include "platform/TextCaret.h"
#include "platform/WinV.h"
#include "platform/WindowEffects.h"
#include "platform/WindowGraphics.h"
#include "PrintScreen.h" // restorePrintScreen

#include <QClipboard>
#include <QCursor>
#include <QDateTime>
#include <QDebug>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>

#include <windows.h>

#include <cmath>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

using namespace appparts;

namespace {

// For another program to tell where its text caret is: longer, and the
// clipboard would open late; it opens by the mouse pointer then.
constexpr auto kCaretWait = 100ms;

} // namespace

// PrtScn taken over by a Win顺 before 0.17, whose value then is kept in
// [Capture] PrintScreenBefore: the screenshot plugin keeps it once the
// settings moved to it (MovedPlugins); until then, and without the plugin,
// it goes back to the Snipping Tool, so the key is not dead.
void App::restorePrintScreen()
{
    if (m_settings.capturePrintScreenBefore.isEmpty() || screenshotPluginOn())
        return;
    std::optional<DWORD> value;
    if (printscreen::decode(m_settings.capturePrintScreenBefore, &value) && !printscreen::write(value)) {
        qWarning() << "PrtScn: could not give it back to the Snipping Tool";
        return; // tried again at the next start
    }
    m_settings.capturePrintScreenBefore.clear();
    m_settings.save();
    if (m_settingsEditor) // its copy must not bring the old value back with its next change
        m_settingsEditor->setSettings(m_settings);
}

ClipboardWatcher::Options App::clipboardOptions() const
{
    return {.record = m_settings.clipboard && !m_clipboardPaused,
        .images = m_settings.clipboardImages,
        .excludedApps = m_settings.clipboardExcludedApps,
        .privateWindows = m_settings.clipboardPrivateWindows};
}

void App::applyClipboard(bool initial)
{
    // Explorer gives Win+V up (or gets it back) when it next starts. A V we
    // did not put there is not ours to take out (winv::reconcile).
    m_winVRegistryFailed = !winv::reconcile(L'V', m_settings.clipboardWinV, winKeyOrigin(initial));
    m_clipStore->setLimits({m_settings.clipboardMaxItems, m_settings.clipboardMaxDays}, QDateTime::currentMSecsSinceEpoch());
    m_clipStore->setKeepsPlaceOnPaste(m_settings.clipboardKeepPlace);
    m_clipStore->setKeepsDuplicates(m_settings.clipboardDuplicates);
    m_clipboard->items()->setMarksPasted(m_settings.clipboardKeepPlace);
    const bool reopening = m_settings.clipboard && !m_clipStore->isOpen();
    if (reopening && !m_clipStore->open(QDateTime::currentMSecsSinceEpoch()))
        qWarning() << "Clipboard history: cannot be kept";
    m_clipboard->setState(m_settings.clipboard, m_clipboardPaused, m_clipboardShortcut);
    m_clipWatcher->setOptions(clipboardOptions());
    m_missingFiles->setMode(m_settings.clipboard
            ? MissingFiles::modeOf(m_settings.clipboardMissingFiles) : MissingFiles::Mode::Keep);
    if (reopening && m_clipStore->isOpen())
        m_clipboard->resumeHistory();
    if (!m_settings.clipboard) {
        // A drag can still be inside OLE's nested loop. Retire the view and
        // history once it returns, without invalidating the drag's source.
        if (m_clipboard->dragging()) {
            QTimer::singleShot(100ms, this, [this] {
                if (!m_settings.clipboard)
                    applyClipboard();
            });
        } else {
            m_clipboard->setPinned(false);
            hideClipboard(false);
            m_clipPrewarming = false;
            m_clipReveal.cancel();
            m_clipboard->setWindow(nullptr);
            m_clipDisplay.reset();
            m_clipDisplayWanted = false;
            delete m_clipWindow.data();
            updateCompanions();
            m_clipFrame.reset();
            m_clipPlacement.reset();
            m_textCaret.reset();
            m_clipboard->suspendHistory();
            // An explicit import keeps its store until its last batch lands.
            if (!m_clipImport)
                m_clipStore->close();
            m_qml->trimComponentCache();
            m_idleTrim->poke();
        }
    }
    m_clipboard->historyChanged();
    if (m_settingsEditor)
        m_settingsEditor->setClipboardCount(m_clipStore->isOpen() ? static_cast<int>(m_clipStore->clips().size()) : -1);
    applyClipboardHotkeys();
}

void App::toggleClipboard(std::optional<std::uint64_t> pressedAt)
{
    // Again in front: back to the field it was opened from, or hidden. Pinned
    // and up, it closes too, its keys here or not: after a paste they are the
    // program's again, so Esc goes there, and the key that opened it is the
    // one left to close it (GitHub #550). Not by a press made before it was
    // there to be seen (seenBy, GitHub #111): it comes, and stays.
    const bool visible = m_clipWindow && m_clipWindow->isVisible() && !m_clipPrewarming.load();
    const bool inCharge = clipboardInCharge();
    const bool pinnedUp = m_clipboard->pinned() && visible;
    switch (clipboardToggleAction(
        visible, inCharge, pinnedUp, m_clipReveal.pending(), seenBy(m_clipRevealedAt, pressedAt.value_or(::GetTickCount64())))) {
    case ClipboardToggleAction::Hide:
        // Told apart from the panel going by itself ("clipboard-hidden" says "asked" for both, GitHub #452).
        diagnostics::record(u"clipboard-shortcut-again"_s,
            {{u"shown_ms"_s, static_cast<qint64>(::GetTickCount64() - m_clipOver.at)}, {u"focus_taken"_s, m_clipOver.focusTaken},
                {u"pinned"_s, pinnedUp}, {u"routed"_s, static_cast<bool>(m_keyRouter)}});
        if (pinnedUp)
            m_clipboard->close(); // as Esc
        else
            m_clipboard->dismiss();
        if (m_triggers)
            m_triggers->decided("clipboard-back");
        return;
    case ClipboardToggleAction::CloseOrphaned:
        // Website feedback cad5f25b: never trap a visible unrouted/unactivated clipboard window on screen.
        diagnostics::record(u"clipboard-orphaned-toggle"_s,
            {{u"active"_s, m_clipWindow->isActive()}, {u"routed"_s, static_cast<bool>(m_keyRouter)},
                {u"clipboard_active"_s, m_clipboard->active()}});
        hideClipboard(false, "orphaned-toggle");
        if (m_triggers)
            m_triggers->decided("clipboard-back");
        return;
    case ClipboardToggleAction::Show:
        break;
    }
    if (m_triggers) // in front and still coming: it comes, as it is
        m_triggers->decided(inCharge ? "raise" : "show", TriggerWindow::Clipboard);
    showClipboard();
    if (m_clipWindow && !m_clipReveal.pending()) // up already
        openingSeen(TriggerWindow::Clipboard);
}

void App::watchCopies()
{
    if (m_messages)
        m_messages->watchClipboard(m_settings.clipboardFillSeconds > 0);
    if (m_settings.clipboardFillSeconds <= 0)
        m_copiedAt.invalidate();
}

// The clipboard changed (MessageWindow, while the setting is on). Another
// program's copy counts: what Win顺 puts there itself (a path copied from a
// row, an entry pasted from the history) is not asked about.
void App::copyNoticed()
{
    DWORD process = 0;
    if (const HWND owner = ::GetClipboardOwner())
        ::GetWindowThreadProcessId(owner, &process);
    if (process == ::GetCurrentProcessId())
        m_copiedAt.invalidate();
    else
        m_copiedAt.start();
}

// The words to open the search box with: one line copied within the
// setting's seconds, once (the next opening is empty again).
QString App::copiedJustNow()
{
    if (!m_copiedAt.isValid())
        return {};
    const bool fresh = m_copiedAt.elapsed() <= m_settings.clipboardFillSeconds * 1000ll;
    m_copiedAt.invalidate();
    return fresh ? searchFillOf(QGuiApplication::clipboard()->text()) : QString();
}

void App::showClipboard()
{
    m_pendingSettings.reset();
    if (!m_clipWindow && !createClipWindow())
        return;
    SystemTheme::refreshSeasonalDate();
    reconcileScreenScale("clipboard");
    m_idleTrim->used(); // it never takes the focus, which would tell IdleTrim
    // Digits that are Win顺's own shortcuts stay so (KeyRouter passes them
    // on): their rows show the chord struck through.
    m_clipboard->setNumberKeysLeft(ownNumberDigits(m_settings.clipboardNumberKeys));
    if (m_keyRouter) // up already, over the program that keeps the focus
        return;
    if (m_clipboard->pinned() && m_clipWindow->isVisible() && !m_clipPrewarming.load()) {
        engageClipboard(); // where it is, over whatever is in front now
        return;
    }
    const bool prewarming = m_clipPrewarming.exchange(false); // up already, cloaked
    bool keepFocus = false; // where it is, with the program it pastes into
    if (!m_clipWindow->isVisible() || prewarming || !m_clipboard->active()) {
        m_clipWindow->setProperty("controllerEventsEnabled", true);
        m_clipWindow->setProperty("shellWidth", 0);
        m_clipDisplayWanted = false;
        m_clipRevealedAt.reset(); // there to be seen from its first frame on, however it went last (seenBy)
        // It pastes into what had the keyboard before it: a text field of
        // Win顺's own (read before the window takes the focus from it), or
        // else the window in front.
        QQuickItem* field = focusedField();
        m_clipboard->setField(field, field && field->window() == m_settingsWindow ? tr("输入框") : tr("搜索框"));
        // Task View (Win+Tab) in front: nothing of ours shows over it, and
        // there is nothing in it to paste into. Closed first, as Esc would;
        // the window it leaves in front is the one pasted into.
        const HWND foreground = win::closeShellView(::GetForegroundWindow());
        // What it opens over, for "clipboard-hidden": a game in exclusive full
        // screen leaves it for any window shown, and what its leaving does to
        // the front is told from the package (GitHub #452).
        const ForegroundFacts over = foreground::facts();
        m_clipOver = {.at = ::GetTickCount64(), .fullScreen = over.coversMonitor, .exclusive = over.exclusiveFullScreen};
        m_clipboard->setTarget(foreground);
        // As it opens, whatever closed it last (a close of Qt's own): pinned only when set so (打开时钉住).
        m_clipboard->setPinned(m_settings.clipboardKeepPinned);
        m_clipboard->setActive(true); // under the launcher's search box, it folds its rows away (Main.qml)
        m_clipboard->handleShown(); // the list alone again: its width as it opens
        const bool byCaret = m_settings.clipboardOpenAt == u"caret";
        const char* placedBy = "field"; // for the journal
        if (field && byCaret) {
            // Dropping down under the field's box (the launcher's search bar,
            // the bar by a file dialog, a box in the settings window).
            const QQuickItem* box = field->parentItem() ? field->parentItem() : field;
            m_clipPlacement->attach(QRectF(box->mapToGlobal(QPointF(0, 0)), box->size()).toAlignedRect());
        } else {
            // By the text caret in the program it pastes into, as Windows'
            // own clipboard opens; else by the mouse pointer, its top left
            // corner at the pointer's tip, as a menu. Or where its user last
            // put it (GitHub #376), on the monitor with the mouse as the
            // launcher: always the same place, the same size.
            const HWND target = paste::usableTarget(foreground);
            // A game in exclusive full screen has no caret to wait for.
            const bool overGame = panelTakesFocus(over);
            const std::optional<QRect> caret
                = target && byCaret && !overGame ? m_textCaret->find(target, kCaretWait) : std::nullopt;
            if (m_settings.clipboardOpenAt == u"last") {
                QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
                m_clipPlacement->placeOn(screen ? screen : QGuiApplication::primaryScreen());
                placedBy = "last";
            } else if (caret) {
                m_clipPlacement->attachNative(*caret);
                placedBy = "caret";
            } else {
                m_clipPlacement->attach(QRect(QCursor::pos(), QSize(1, 0)));
                placedBy = "pointer";
            }
            // As Windows' own: that program stays in front, whatever closes
            // without the focus stays open there (VS Code's command palette,
            // a browser's suggestions), the caret stays where the paste goes.
            // Search/Start must keep their input field too (#179). They can
            // cover ordinary topmost windows, so put the clipboard beside
            // the flyout instead of dismissing it to get the foreground.
            //
            // The caret was waited for: another window may be in front by
            // now (one that was only passing as the hotkey came). The keys
            // are routed from the one there now, and the paste goes to it;
            // over the earlier one the window would take no key at all
            // (GitHub #86).
            const HWND front = ::GetForegroundWindow();
            const HWND routed = front == foreground ? target : paste::usableTarget(front);
            if (front != foreground)
                m_clipboard->setTarget(front);
            const bool shellFlyout = win::isShellFlyout(front);
            m_clipDisplayWanted = shellFlyout && m_clipDisplay && m_clipDisplay->ready();
            // Over a game in exclusive full screen it takes the focus instead:
            // nothing shows over that screen, and Windows 10 leaves the game
            // there for a window that asks for nothing, the panel up unseen
            // with the game's keys (GitHub #452). Taking the focus brings the
            // game out of full screen, on every Windows alike; a paste or Esc
            // gives it the front back (Clipboard::dismiss).
            m_clipOver.focusTaken = overGame && routed && front == foreground;
            keepFocus = !m_clipOver.focusTaken && routed && (startKeyRouting(routed) || shellFlyout);
            if (m_clipOver.focusTaken)
                m_clipboard->setTargetLeft(true);
            if (shellFlyout && !m_clipDisplayWanted)
                avoidClipboardShellFlyout(front);
        }
        m_clipboard->handlePlaced(); // the preview, if left open: as wide as there is room for here
        // For "it opens in the wrong place": by the pointer where the caret
        // was asked for means that program told of none.
        diagnostics::record(u"clipboard-placed"_s,
            {{u"asked"_s, m_settings.clipboardOpenAt}, {u"by"_s, QLatin1StringView(placedBy)}, {u"over"_s, over.program}});
        // Draw as active from the first frame (ClipboardWindow.arriving) so Mica
        // does not fade in over 250 ms after activation.
        if (!keepFocus)
            m_clipWindow->setProperty("arriving", true);
        win::expectActivation(m_clipWindow);
        // Cloaked until its first frame: Windows would first put up the
        // window as it looked when it was hidden, then our repaint.
        win::setCloaked(m_clipWindow, true);
        m_clipReveal.begin();
        if (m_triggers)
            m_triggers->armed(TriggerWindow::Clipboard);
        m_clipReveal.arm();
    }
    if (keepFocus) {
        m_clipFrame->setNoActivate(true);
        m_clipWindow->setProperty("_q_showWithoutActivating", true);
        m_clipWindow->show();
        m_clipWindow->setProperty("_q_showWithoutActivating", QVariant());
        const HWND panel = reinterpret_cast<HWND>(m_clipWindow->winId());
        // STARTF_USESHOWWINDOW/SW_HIDE can override Qt's first show while
        // Qt already reports visible. Recover without activating the target.
        if (!::IsWindowVisible(panel))
            ::ShowWindow(panel, SW_SHOWNOACTIVATE);
        // On top of the other topmost windows, as an activated one would be.
        ::SetWindowPos(panel, HWND_TOPMOST, 0, 0, 0, 0,
                       SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        if (m_triggers)
            m_triggers->showDone();
        return;
    }
    // Never leave WS_EX_NOACTIVATE behind from a previous routed or shell-flyout opening (feedback cad5f25b).
    m_clipFrame->setNoActivate(false);
    m_clipWindow->show();
    const bool inFront = toFront(m_clipWindow) != win::Front::Refused;
    m_clipWindow->requestActivate();
    if (m_triggers)
        m_triggers->showDone();
    if (!m_clipOver.focusTaken) {
        // Without key routing or foreground activation, an unpinned topmost panel
        // cannot receive Esc or auto-hide on focus loss; hide it instead of stranding it.
        if (!inFront && !m_clipWindow->isActive())
            hideClipboard(true, "front-refused");
        return;
    }
    // In front, the game is asked off the screen: left to itself, a game may
    // keep the screen for seconds after losing the focus, the panel up behind
    // it unseen and its user pressing the shortcut again, which closes it
    // (GitHub #452). Minimized without a word to the game's thread waited for
    // (a game that is busy), and without activating anything: the panel keeps
    // the front. Esc or a paste brings the game back (Clipboard::dismiss).
    const HWND game = m_clipboard->target();
    const bool asked = inFront && game && !::IsIconic(game) && ::ShowWindowAsync(game, SW_SHOWMINNOACTIVE);
    diagnostics::record(u"clipboard-over-exclusive"_s, {{u"front"_s, inFront}, {u"minimize_asked"_s, asked}});
    // Refused the front: the game keeps its screen and its keys, and the
    // panel would stay up where nobody sees it.
    if (!inFront)
        hideClipboard(true, "front-refused");
}

bool App::takeClipboardFrontBack()
{
    // Gone already: Esc or a paste brought the game back (Clipboard::dismiss).
    if (!m_clipOver.focusTaken || !m_clipWindow || !m_clipWindow->isVisible() || m_clipPrewarming.load())
        return false;
    const HWND frontWindow = ::GetForegroundWindow();
    // Qt can deliver the queued deactivation after the native window recovered.
    if (frontWindow == reinterpret_cast<HWND>(m_clipWindow->winId()))
        return true;
    const HWND target = m_clipboard->target();
    const auto held = [](int vk) { return (::GetAsyncKeyState(vk) & 0x8000) != 0; };
    const FrontTaker taker = foreground::takerOf(frontWindow, target);
    LASTINPUTINFO last {sizeof last};
    const bool openingInputOnly = ::GetLastInputInfo(&last)
        && static_cast<std::int32_t>(last.dwTime - static_cast<DWORD>(m_clipOver.at))
            <= static_cast<std::int32_t>(kClipboardHotkeyReleaseMs);
    const bool shellFlyout = taker == FrontTaker::Other && win::isShellFlyout(frontWindow);
    const auto heldInput = static_cast<HeldInput>(
        (held(VK_LBUTTON) || held(VK_RBUTTON) || held(VK_MBUTTON) ? kHeldMouse : 0) | (held(VK_MENU) ? kHeldAlt : 0)
        | (held(VK_LWIN) || held(VK_RWIN) ? kHeldWin : 0));
    // The shortcut that opens it, as its settings name it ("Win+Alt+V").
    const auto openingShortcut = static_cast<HeldInput>(
        (m_clipboardShortcut.contains(u"Alt"_s, Qt::CaseInsensitive) ? kHeldAlt : 0)
        | (m_clipboardShortcut.contains(u"Win"_s, Qt::CaseInsensitive) ? kHeldWin : 0));
    const PanelFocusLoss loss {.focusTaken = true,
        .targetMinimized = target && ::IsIconic(target),
        .taker = taker,
        .inputHeld = heldSaysElsewhere(heldInput, openingShortcut),
        .openingInputOnly = openingInputOnly,
        .shownMs = ::GetTickCount64() - m_clipOver.at,
        .takenBack = m_clipOver.takenBack};
    if (shellFlyout || !panelTakesFrontBack(loss)) {
        diagnostics::record(u"clipboard-game-focus-loss"_s,
            {{u"taker"_s, QString::fromLatin1(frontTakerName(loss.taker))}, {u"shown_ms"_s, static_cast<qint64>(loss.shownMs)},
                {u"target_minimized"_s, loss.targetMinimized}, {u"input_held"_s, loss.inputHeld},
                {u"held"_s, QString::fromLatin1(heldInputName(heldInput))},
                {u"opening_input_only"_s, loss.openingInputOnly}, {u"shell_flyout"_s, shellFlyout},
                {u"taken_back"_s, loss.takenBack}});
        return false;
    }
    ++m_clipOver.takenBack;
    const bool front = toFront(m_clipWindow) != win::Front::Refused;
    diagnostics::record(u"clipboard-kept"_s,
        {{u"from"_s, u"inactive"_s}, {u"taker"_s, QString::fromLatin1(frontTakerName(loss.taker))},
            {u"shown_ms"_s, static_cast<qint64>(loss.shownMs)}, {u"over_exclusive"_s, m_clipOver.exclusive},
            {u"front"_s, front}});
    if (!front)
        return false; // refused: up where nobody sees it, with no keys
    m_clipWindow->requestActivate();
    return true;
}

bool App::clipboardInCharge() const
{
    return m_clipWindow && m_clipWindow->isVisible() && !m_clipPrewarming.load()
        && (m_clipWindow->isActive() || m_keyRouter || (m_clipDisplay && m_clipDisplay->active()
            && ::GetForegroundWindow() == m_clipDisplay->handle()));
}

void App::avoidClipboardShellFlyout(HWND foreground)
{
    const QRect rect = win::shellFlyoutBounds(foreground);
    if (rect.isEmpty())
        return;
    const HMONITOR monitor = ::MonitorFromWindow(foreground, MONITOR_DEFAULTTONEAREST);
    QScreen* screen = screenOf(monitor);
    MONITORINFO info {sizeof info};
    if (screen && ::GetMonitorInfoW(monitor, &info)) {
        const qreal scale = screen->devicePixelRatio();
        const int vertical = std::max(rect.top() - info.rcWork.top, info.rcWork.bottom - rect.y() - rect.height());
        if (vertical < m_clipWindow->minimumHeight() * scale + 12 * scale) {
            const int beside = std::max(rect.left() - info.rcWork.left, info.rcWork.right - rect.x() - rect.width());
            m_clipWindow->setProperty("shellWidth", std::max(240, int(std::floor(beside / scale)) - 12));
        }
    }
    m_clipPlacement->avoidNative(rect, screen);
}

bool App::startKeyRouting(HWND target)
{
    // An elevated program while Win顺 is not: Windows keeps the keys typed
    // there from the hook (UIPI). The clipboard takes the focus instead.
    if (integrity::higherThanOurs(target)) {
        diagnostics::record(u"clipboard-key-routing-skipped"_s, {{u"reason"_s, u"higher-integrity"_s}});
        return false;
    }
    const std::uint64_t run = ++m_keyRouterRun;
    // From the router's thread, in order; a key still on its way when the
    // routing has ended goes nowhere.
    const auto post = [this, run](auto call) {
        QMetaObject::invokeMethod(this, [this, run, call = std::move(call)] {
            if (m_keyRouter && m_keyRouterRun == run)
                call();
        }, Qt::QueuedConnection);
    };
    KeyRouter::Callbacks callbacks;
    callbacks.key = [this, post](const KeyRouter::Key& key) { post([this, key] { routedKey(key); }); };
    callbacks.clickedAway = [this, post](HWND hit) { // as a menu; not a click on a copied file's preview (a document's handler)
        post([this, hit] {
            if (!m_clipboard->filePreview()->owns(hit))
                hideClipboard(true, "clicked-away");
        });
    };
    callbacks.foregroundChanged = [this, post](HWND window) { post([this, window] { routedForeground(window); }); };
    callbacks.shiftTapped = [this, post] { post([this] { clipboardShiftTapped(); }); };
    callbacks.drained = [this] {
        QMetaObject::invokeMethod(this, [this] { reapDrainingRouters(); }, Qt::QueuedConnection);
    };
    const Qt::KeyboardModifier numberKeys = m_settings.clipboardNumberKeys == u"ctrl" ? Qt::ControlModifier
        : m_settings.clipboardNumberKeys == u"off"                                    ? Qt::NoModifier
                                                                                      : Qt::AltModifier;
    std::vector<KeyRouter::Chord> clipChords;
    for (const clipkeys::ActionInfo& a : clipkeys::kActions) {
        if (const auto vk = ClipboardKeys::toVirtualKey(m_settings.clipboardKeys.key(a.action)))
            clipChords.push_back(KeyRouter::Chord {vk->vk, vk->qtModifiers});
    }
    auto router = std::make_unique<KeyRouter>(
        target, m_clipDisplayWanted ? m_clipDisplay->handle() : reinterpret_cast<HWND>(m_clipWindow->winId()),
        std::move(callbacks), numberKeys, ownNumberDigits(m_settings.clipboardNumberKeys),
        KeyRouter::Policy::Clipboard, std::move(clipChords));
    diagnostics::record(u"clipboard-key-routing-start"_s,
        {{u"session"_s, static_cast<qint64>(run)}, {u"router"_s, router->diagnosticStatus()}});
    if (!router->isActive()) {
        qWarning() << "Clipboard: keyboard routing is unavailable";
        return false;
    }
    if (m_keyRouter)
        stopKeyRouting();
    m_keyRouter = std::move(router);
    updateDialogHotkey();
    m_keyRouterTarget = target;
    routeHoldDigits(); // the hold began with the hotkey's press, before this
    if (m_typing)
        m_typing->setRouted(TypeToSearch::Router::Clipboard, true); // its keys, typed over a folder too (GitHub #385)
    m_clipboard->setKeysRouted(true);
    return true;
}

void App::stopKeyRouting()
{
    // Its own window in front (activated), hidden, given up: the hook would
    // hear nothing more (docs/pitfalls.md), or nothing would be pasted into.
    if (m_hold || m_browseHotkey)
        endClipboardHold("unrouted");
    if (m_keyRouter) {
        // No key is taken any more; the releases of those it took still are
        // its own, for a moment. The router sheds mouse/foreground hooks and
        // exits on its own thread before callbacks.drained asks to reap it,
        // so the GUI thread (and the paste timer right after) never stalls.
        m_keyRouter->drain();
        diagnostics::record(u"clipboard-key-routing-stop"_s,
            {{u"session"_s, static_cast<qint64>(m_keyRouterRun)}, {u"router"_s, m_keyRouter->diagnosticStatus()}});
        m_drainingRouters.push_back(std::move(m_keyRouter));
        updateDialogHotkey();
        reapDrainingRouters();
        if (m_typing)
            m_typing->setRouted(TypeToSearch::Router::Clipboard, false);
    }
    m_keyRouterTarget = nullptr;
    if (m_clipFrame)
        m_clipFrame->setNoActivate(false);
    if (!m_clipboard->keysRouted())
        return;
    m_clipboard->setKeysRouted(false);
}

void App::reapDrainingRouters()
{
    const auto reap = [](std::vector<std::unique_ptr<KeyRouter>>& routers) {
        std::erase_if(routers, [](const std::unique_ptr<KeyRouter>& router) {
            return !router || router->isFinished();
        });
    };
    reap(m_drainingRouters);
    reap(m_launcherRouting.draining);
}

// What the window's own focus would do with the key: to the item that has
// the focus in it (not the active focus, the window has none), then up its
// parents until one takes it.
void App::routedKey(const KeyRouter::Key& key)
{
    if (!m_clipWindow || !m_clipWindow->isVisible())
        return;
    if (key.press && (key.vk == VK_APPS || (key.vk == VK_F10 && key.modifiers == Qt::ShiftModifier))) {
        emit m_clipboard->contextMenuKeyPressed(); // as the window's ContextMenu event (eventFilter)
        return;
    }
    if (key.press && key.vk == VK_F4 && key.modifiers.testFlag(Qt::AltModifier)) {
        m_clipboard->close(); // pinned or not; it closes, not the program behind
        return;
    }
    if (m_clipDisplay && m_clipDisplay->active()) {
        m_clipDisplay->key(key);
        return;
    }
    QQuickItem* item = m_clipWindow->contentItem();
    while (item->isFocusScope() && item->scopedFocusItem() && item->scopedFocusItem()->isEnabled())
        item = item->scopedFocusItem();
    QKeyEvent event(key.press ? QEvent::KeyPress : QEvent::KeyRelease, key.key, key.modifiers, key.scanCode, key.vk, 0,
                    key.text, key.autoRepeat);
    if (key.press && event.matches(QKeySequence::Paste) && textfield::pasteOneLine(item))
        return; // as eventFilter does for the window's own keys
    for (; item; item = item->parentItem()) {
        event.setAccepted(true);
        QCoreApplication::sendEvent(item, &event);
        if (event.isAccepted())
            break;
    }
}

void App::routedForeground(HWND window)
{
    // The target's reactivation (paste::reactivate): it has the front back.
    if (window == m_keyRouterTarget || paste::isStandIn(window))
        return;
    // Activated after all: from now on as any window with the focus, which
    // goes when it loses it. Only if it still is: the event may be old.
    const HWND clip = m_clipWindow ? reinterpret_cast<HWND>(m_clipWindow->winId()) : nullptr;
    const HWND display = m_clipDisplay && m_clipDisplay->active() ? m_clipDisplay->handle() : nullptr;
    if ((clip && window == clip) || (display && window == display)) {
        if (::GetForegroundWindow() == window)
            stopKeyRouting();
        return;
    }
    // A copied file's preview took it (a document's handler clicked, Word as
    // it starts): the program the keys come from, and a paste goes to, has
    // it back.
    if (m_clipboard->filePreview()->owns(window)) {
        if (m_keyRouterTarget && ::GetForegroundWindow() == window)
            ::SetForegroundWindow(m_keyRouterTarget);
        return;
    }
    // A window nobody can see took it: no switch to another program, as for
    // the launcher (launcherLostFront). WPS's table program, started by its
    // previewer for a copied .xlsx, activates three before it shows any. The
    // front goes back to the program the keys come from; a window that is to
    // be seen, should one come, is told of by itself. Not for ever.
    constexpr int kTakenBackMost = 8;
    if (!::IsWindowVisible(window) && m_clipOver.takenBack < kTakenBackMost) {
        const HWND front = ::GetForegroundWindow();
        const bool back = !front || ::GetAncestor(front, GA_ROOT) == m_keyRouterTarget; // gone again, or none for a moment
        if (back || (win::hiddenWindowInFront() && m_keyRouterTarget && ::SetForegroundWindow(m_keyRouterTarget))) {
            ++m_clipOver.takenBack;
            diagnostics::record(u"clipboard-kept"_s,
                {{u"from"_s, u"hidden-window"_s}, {u"by_itself"_s, back},
                    {u"shown_ms"_s, static_cast<qint64>(::GetTickCount64() - m_clipOver.at)},
                    {u"taken_back"_s, m_clipOver.takenBack}});
            return;
        }
    }
    // The game it opened over left full screen for it and minimized itself:
    // the front moved by the panel's own doing. It stays, with the focus (no
    // program left to route the keys from), and pastes into the game, which
    // comes back for it (paste::activate). GitHub #452.
    const PanelFrontMove move {.overFullScreen = m_clipOver.fullScreen || m_clipOver.exclusive,
        .targetMinimized = m_keyRouterTarget && ::IsIconic(m_keyRouterTarget),
        .keyPressed = m_keyRouter->keyPresses() > 0,
        .shownMs = ::GetTickCount64() - m_clipOver.at};
    if (leftFullScreenForPanel(move)) {
        stopKeyRouting();
        const bool front = toFront(m_clipWindow) != win::Front::Refused;
        diagnostics::record(u"clipboard-kept"_s,
            {{u"shown_ms"_s, static_cast<qint64>(move.shownMs)}, {u"over_exclusive"_s, m_clipOver.exclusive},
                {u"front"_s, front}});
        if (front) {
            m_clipWindow->requestActivate();
            m_clipboard->setTargetLeft(true); // Esc brings the game back
            return;
        }
        // Refused the front: neither routed nor active, it would stay up
        // with no way to its keys.
    }
    hideClipboard(true, "routed-front-moved"); // another program in front: as a menu
}

namespace {

// A hotkey's modifiers as the footer names them, in its own order: "Ctrl+Shift".
QString holdKeysOf(const QString& shortcut)
{
    QStringList keys;
    for (const QString& part : shortcut.split(u'+', Qt::SkipEmptyParts)) {
        const QString key = part.trimmed().toLower();
        if (key == u"ctrl" || key == u"control")
            keys << u"Ctrl"_s;
        else if (key == u"alt")
            keys << u"Alt"_s;
        else if (key == u"shift")
            keys << u"Shift"_s;
        else if (key == u"win" || key == u"meta")
            keys << u"Win"_s;
    }
    return keys.join(u'+');
}

} // namespace

void App::armClipboardHold(int hotkey, std::uint64_t pressedAt)
{
    m_browseHotkey = 0;
    if (m_hold || m_holdWatch)
        endClipboardHold("again");
    if (!m_settings.clipboardHoldToStep || (m_clipWindow && m_clipWindow->isVisible() && !m_clipPrewarming.load()))
        return; // off, or the window up already: a press as ever
    const QString shortcut = hotkey == kWinVHotkeyId ? u"Win+V"_s : m_settings.clipboardHotkey.trimmed();
    UINT modifiers = 0;
    UINT vk = 0;
    if (!MessageWindow::parseHotkey(shortcut, &modifiers, &vk) || !(modifiers & hotkeysteps::kModifiers))
        return; // nothing to hold
    // Over a program that keeps the keyboard, as showClipboard routes its
    // keys: else the window takes the keyboard, and the hook hears nothing.
    const HWND foreground = ::GetForegroundWindow();
    const HWND target = paste::usableTarget(foreground);
    // Whether the keys stayed down since the press: only so soon after it.
    const std::uint64_t now = ::GetTickCount64();
    const std::uint64_t late = now > pressedAt ? now - pressedAt : 0;
    if (late > hotkeysteps::kArmWithinMs) {
        diagnostics::record(u"clipboard-hold-skipped"_s, {{u"reason"_s, u"late"_s}, {u"ms"_s, static_cast<qint64>(late)}});
        return;
    }
    // An administrator's program, pasted into through the index service, or
    // a field of Win顺's own, which takes the paste as a click gives it
    // (GitHub #539): the window takes the keyboard there, and watches the
    // keys itself.
    const bool elevated = target && integrity::higherThanOurs(target) && m_settings.clipboardPasteElevated;
    const bool ownField = !target && focusedField();
    if (elevated || ownField) {
        m_hold.emplace(pressedAt);
        m_ownWatch.emplace(modifiers, vk, clipboardNumberMask());
        m_holdIntoField = ownField;
        m_holdPressedAt = pressedAt;
        m_holdHotkey = hotkey;
        m_holdModifiers = modifiers & hotkeysteps::kModifiers;
        m_holdVk = vk;
        m_holdLate = late;
        m_clipboard->beginSteps(holdKeysOf(shortcut));
        m_holdTimer.start();
        return;
    }
    if (!target || integrity::higherThanOurs(target)) {
        m_browseHotkey = hotkey;
        m_browseModifiers = modifiers & hotkeysteps::kModifiers;
        m_browseVk = vk;
        m_holdTimer.start();
        return;
    }
    const std::uint64_t run = ++m_holdRun;
    HoldWatch::Callbacks callbacks;
    callbacks.note = [this, run](hotkeysteps::Note note, std::uint32_t time) {
        if (m_holdWatch && m_holdRun == run)
            clipboardHoldNote(note, tickTime(time, ::GetTickCount64()));
    };
    callbacks.drained = [this, run] { // the watch's thread
        QMetaObject::invokeMethod(this, [this, run] {
            if (m_drainingWatchRun == run)
                m_drainingWatch.reset();
        }, Qt::QueuedConnection);
    };
    auto watch = std::make_unique<HoldWatch>(
        modifiers & hotkeysteps::kModifiers, vk, clipboardNumberMask(), std::move(callbacks));
    if (!watch->isActive()) { // let go already, or no hook
        diagnostics::record(u"clipboard-hold-skipped"_s,
            {{u"reason"_s, QString::fromLatin1(watch->inactiveReason())},
             {u"error"_s, static_cast<qint64>(watch->setupError())}, {u"ms"_s, static_cast<qint64>(late)}});
        return;
    }
    m_holdWatch = std::move(watch);
    m_hold.emplace(pressedAt);
    m_holdHotkey = hotkey;
    m_holdModifiers = modifiers & hotkeysteps::kModifiers;
    m_holdVk = vk;
    m_holdLate = late;
    m_clipboard->beginSteps(holdKeysOf(shortcut));
    m_holdTimer.start();
    routeHoldDigits();
}

void App::routeHoldDigits()
{
    if (!m_keyRouter)
        return;
    Qt::KeyboardModifiers held;
    if (m_hold && m_holdWatch) {
        held.setFlag(Qt::ControlModifier, m_holdModifiers & hotkeysteps::kCtrl);
        held.setFlag(Qt::AltModifier, m_holdModifiers & hotkeysteps::kAlt);
        held.setFlag(Qt::ShiftModifier, m_holdModifiers & hotkeysteps::kShift);
        held.setFlag(Qt::MetaModifier, m_holdModifiers & hotkeysteps::kWin);
    }
    m_keyRouter->setHoldModifiers(held);
}

bool App::clipboardStepPress(int hotkey)
{
    if (m_browseHotkey) {
        if (hotkey == m_browseHotkey && clipboardInCharge()) {
            emit m_clipboard->browseStepRequested();
            return true;
        }
        m_browseHotkey = 0;
    }
    if (!m_hold || hotkey != m_holdHotkey)
        return false;
    if (m_ownWatch) // no hook to tell of it first
        m_hold->note(m_ownWatch->pressed(), ::GetTickCount64());
    if (m_hold->press() == hotkeysteps::Hold::Press::Normal) {
        endClipboardHold("pressed-again"); // part of it let go first: closes, or raises, as ever
        return false;
    }
    m_clipboard->step();
    return true;
}

void App::clipboardHoldNote(hotkeysteps::Note note, std::uint64_t at)
{
    if (!m_hold)
        return;
    using Outcome = hotkeysteps::Hold::Outcome;
    switch (m_hold->note(note, at)) {
    case Outcome::None:
        return;
    case Outcome::Paste: { // as Enter on that row: the window goes, the paste keys to the program, past the hook
        const bool own = m_ownWatch.has_value() && !m_holdIntoField; // a field's window takes the front back itself
        const bool pasted = m_clipboard->finishSteps(m_holdWatch ? m_holdWatch->guardPaste() : nullptr);
        endClipboardHold(pasted ? "paste" : "gone");
        // Let go before Windows let the window to the front: it has no
        // focus to lose when the program gets the paste, and would stay up.
        if (own && pasted)
            hideClipboard();
        return;
    }
    case Outcome::Cancel: // nothing pasted; the window stays, on that row, until Esc again
        m_clipboard->endSteps();
        return;
    case Outcome::Close: // nothing was waiting to be pasted: Esc as ever
        endClipboardHold("escape");
        m_clipboard->close();
        return;
    case Outcome::End:
        endClipboardHold(note == hotkeysteps::Note::Other ? "other-key"
                : m_hold->cancelled()                      ? "cancelled"
                                                           : "browse");
        return;
    }
}

void App::checkClipboardHold()
{
    if (!m_hold && !m_browseHotkey) {
        m_holdTimer.stop();
        return;
    }
    const auto down = [](int vk) { return (::GetAsyncKeyState(vk) & 0x8000) != 0; };
    unsigned held = 0;
    if (down(VK_CONTROL))
        held |= hotkeysteps::kCtrl;
    if (down(VK_MENU))
        held |= hotkeysteps::kAlt;
    if (down(VK_SHIFT))
        held |= hotkeysteps::kShift;
    if (down(VK_LWIN) || down(VK_RWIN))
        held |= hotkeysteps::kWin;
    const bool keyDown = down(static_cast<int>(m_holdVk));
    const unsigned modifiers = held & m_holdModifiers;
    if (m_browseHotkey) {
        if ((held & m_browseModifiers) != m_browseModifiers || !clipboardInCharge()) {
            m_browseHotkey = 0;
            m_holdTimer.stop();
        }
        return;
    }
    using Held = hotkeysteps::Hold::Held;
    using Poll = hotkeysteps::Hold::Poll;
    if (m_ownWatch) {
        const std::uint64_t now = ::GetTickCount64();
        // The keys can be read once the window is in front, not while the
        // administrator's program still is. Never in front: another window
        // took it, nothing is held for this one.
        if (!clipboardInCharge()) {
            if (now > m_holdPressedAt + hotkeysteps::kDrainCapMs)
                endClipboardHold("no-keyboard");
            return;
        }
        const hotkeysteps::OwnWatch::Answer answer = m_ownWatch->keys(held, keyDown);
        const std::uint64_t at = m_ownWatch->seen() ? now : m_holdPressedAt;
        for (const hotkeysteps::Note note : {answer.note, answer.then}) {
            if (note != hotkeysteps::Note::None)
                clipboardHoldNote(note, at);
            if (!m_hold)
                return;
        }
        if (modifiers == m_holdModifiers && m_hold->poll(Held::Whole, now) == Poll::Hint)
            m_clipboard->holdFirst();
        return;
    }
    // Whole: the modifiers, its key tapped or held (#199: Win held, V let go).
    switch (m_hold->poll(modifiers == m_holdModifiers ? Held::Whole
                         : keyDown || modifiers      ? Held::Part
                                                     : Held::None,
        ::GetTickCount64())) {
    case Poll::None:
        return;
    case Poll::Hint: // letting go pastes the first entry, and the footer says so from now on
        m_clipboard->holdFirst();
        return;
    case Poll::Silent: // Windows dropped the hook (too slow once, the secure desktop): nothing pasted
        endClipboardHold("no-word");
        return;
    }
}

unsigned App::clipboardNumberMask() const
{
    const QString& keys = m_settings.clipboardNumberKeys;
    return keys == u"ctrl" ? hotkeysteps::kCtrl : keys == u"alt" ? hotkeysteps::kAlt : 0u;
}

void App::endClipboardHold(const char* why)
{
    m_browseHotkey = 0;
    m_holdIntoField = false;
    m_holdClickFrom.reset();
    m_holdTimer.stop();
    if (m_hold) {
        diagnostics::record(u"clipboard-hold-end"_s,
            {{u"why"_s, QString::fromLatin1(why)}, {u"steps"_s, m_hold->steps()},
             {u"heldMs"_s, static_cast<qint64>(m_hold->heldFor(::GetTickCount64()))},
             {u"lateMs"_s, static_cast<qint64>(m_holdLate)}});
        m_hold.reset();
    }
    m_ownWatch.reset();
    m_clipboard->endSteps();
    if (m_holdWatch) {
        // The keys as ever from here on; an Esc it took stays its own until
        // let go. Not destroyed here: this may be its window's message.
        m_holdWatch->drain();
        m_drainingWatch = std::move(m_holdWatch); // one still draining before it: gone
        m_drainingWatchRun = m_holdRun;
        QTimer::singleShot(std::chrono::milliseconds(hotkeysteps::kDrainCapMs), this,
            [this, run = m_drainingWatchRun] { capDrainingWatch(run); });
    }
    routeHoldDigits(); // a digit with those modifiers is the program's again
}

void App::capDrainingWatch(std::uint64_t run)
{
    if (m_drainingWatchRun != run || !m_drainingWatch)
        return;
    // Not while the paste keys go past it: a modifier put back halfway could
    // be left as the hand no longer has it.
    if (m_drainingWatch->pastePassing()) {
        QTimer::singleShot(std::chrono::milliseconds(50), this, [this, run] { capDrainingWatch(run); });
        return;
    }
    m_drainingWatch.reset(); // an Esc held that long is the program's again; a paste that long in coming goes unwatched
}

void App::clipboardShiftTapped()
{
    // The layout typed with: the program's in front, as KeyRouter types the
    // keys with it. Not a Chinese one: a Shift alone means nothing to it.
    // Taking the focus for the input method would close what closes without
    // it there (VS Code's quick open), and the paste would go nowhere.
    // Shift chosen for 字母直达 (GitHub #357): the tap is for the letters.
    if (m_settings.letterJump && m_settings.letterJumpKey == u"shift")
        return;
    const HKL layout = ::GetKeyboardLayout(::GetWindowThreadProcessId(::GetForegroundWindow(), nullptr));
    if (win::isChineseLayout(layout))
        emit m_clipboard->pinyinHintRequested();
}

void App::activateClipboard()
{
    if (!m_clipWindow || (!m_keyRouter && !m_clipboard->pinned()))
        return;
    if (m_clipDisplay && m_clipDisplay->active()) {
        m_clipDisplay->activate();
        return; // routedForeground retires routing once the peer owns focus
    }
    if (!m_keyRouter) // pinned, the keys elsewhere: it takes no focus until told
        m_clipFrame->setNoActivate(false);
    // Active first, then no longer drawn as active without being so: the
    // backdrop does not flicker. Keys pressed in between are its own already.
    win::bringToFront(m_clipWindow, win::ShellFlyout::Preserve);
    // Refused (bringToFront says so in the log; it knows at once, the window
    // is this thread's): the keys go on coming through the router. Stopped,
    // they would go back to the program, the window left neither routed nor
    // active.
    if (m_keyRouter && ::GetForegroundWindow() != reinterpret_cast<HWND>(m_clipWindow->winId()))
        return;
    m_clipWindow->requestActivate();
    stopKeyRouting();
}

void App::releaseClipboard(bool giveFocus)
{
    const bool hadFocus = m_clipWindow->isActive() || (m_clipDisplay && m_clipDisplay->active()
        && ::GetForegroundWindow() == m_clipDisplay->handle());
    stopKeyRouting();
    m_clipFrame->setNoActivate(true); // clicks paste into the program in front, which keeps the focus
    if (m_clipDisplay && m_clipDisplay->active()) m_clipDisplay->passive();
    if (giveFocus && hadFocus) {
        if (const HWND target = paste::usableTarget(m_clipboard->target()))
            paste::activate(target);
    }
}

void App::engageClipboard()
{
    if (!m_clipWindow || !m_clipWindow->isVisible())
        return;
    if (m_keyRouter) {
        if (paste::isForeground(m_keyRouterTarget)) {
            diagnostics::record(u"clipboard-key-routing-refresh"_s,
                {{u"session"_s, static_cast<qint64>(m_keyRouterRun)}, {u"router"_s, m_keyRouter->diagnosticStatus()}});
            m_keyRouter->refresh(); // a search-field click, still without taking the focus
            return;
        }
        stopKeyRouting(); // a stale foreground notification left it over a different window
    }
    // As when it opens over a program: that one keeps the focus, the keys
    // come here. Its own window in front (nothing else to paste into): it
    // takes the focus, and pastes where it did last.
    const HWND foreground = ::GetForegroundWindow();
    if (const HWND target = paste::usableTarget(foreground)) {
        m_clipWindow->setProperty("shellWidth", 0);
        m_clipboard->setTarget(target);
        const bool shellFlyout = win::isShellFlyout(foreground);
        if (startKeyRouting(target) || shellFlyout) {
            if (shellFlyout)
                avoidClipboardShellFlyout(foreground);
            m_clipFrame->setNoActivate(true);
            ::SetWindowPos(reinterpret_cast<HWND>(m_clipWindow->winId()), HWND_TOPMOST, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            return;
        }
    }
    m_clipFrame->setNoActivate(false);
    toFront(m_clipWindow);
    m_clipWindow->requestActivate();
}

void App::clipboardPinnedChanged()
{
    if (!m_clipWindow || !m_clipWindow->isVisible() || !m_clipboard->active() || m_clipPrewarming.load()
        || m_clipboard->closing()) // unpinned to go: no keys taken back for a moment
        return;
    // Pinned: it stays up, and the keys stay where they are. Typing goes on
    // searching it, as in one opened pinned (打开时钉住), until a paste or a
    // click elsewhere turns to the program (Clipboard::dismiss, hideClipboard).
    // Given back at the pin itself, the search went dead the moment the
    // window was told to stay (website feedback d1704914).
    if (!m_clipboard->pinned())
        engageClipboard(); // a menu again: clicking elsewhere hides it
}

void App::uncloakClipboard()
{
    if (!m_clipWindow)
        return;
    if (m_clipDisplayWanted && m_clipDisplay && m_clipDisplay->ready()) {
        m_clipWindow->setProperty("controllerEventsEnabled", false);
        if (m_clipDisplay->show()) {
            // The peer owns this opening; a fallback must not rearm input it may have cancelled.
            QMetaObject::invokeMethod(m_clipWindow, "cancelNumberHints");
            m_clipboard->setSeen(false); // this process's window stays cloaked: no file shown over it
            m_clipRevealedAt = ::GetTickCount64();
            openingSeen(TriggerWindow::Clipboard, false, m_clipReveal.timedOut());
            return; // the ordinary-process scene stays cloaked behind the peer
        }
    }
    if (std::exchange(m_clipDisplayWanted, false)) {
        m_clipWindow->setProperty("controllerEventsEnabled", true);
        emit m_clipboard->queryChanged();
        emit m_clipboard->placed();
        const HWND target = m_clipboard->target();
        stopKeyRouting();
        if (win::isShellFlyout(target)) avoidClipboardShellFlyout(target);
        const bool keepFocus = startKeyRouting(target) || win::isShellFlyout(target);
        m_clipFrame->setNoActivate(keepFocus);
    }
    // In as the launcher comes (弹出动画): faded in, a little from the box or
    // the caret it drops from (GitHub #377). Before the cloak goes, as there.
    if (m_clipWindow->isVisible() && !m_clipPrewarming.load()) {
        m_clipPlacement->slideIn([this] {
            if (m_clipRevealedAt)
                finishOpeningWarmup(TriggerWindow::Clipboard);
        });
    }
    win::setCloaked(m_clipWindow, false);
    if (m_clipWindow->isVisible() && !m_clipPrewarming.load()) {
        m_clipRevealedAt = ::GetTickCount64(); // there to be seen from now on (seenBy)
        m_clipboard->setSeen(true); // a copied file beside the list, a document's handler over it
        QMetaObject::invokeMethod(m_clipWindow, "presentNumberHints");
        openingSeen(TriggerWindow::Clipboard, m_clipPlacement->sliding(), m_clipReveal.timedOut());
    }
}

void App::clipboardFrontMoved()
{
    if (!m_clipFrontLent)
        return;
    const HWND front = ::GetForegroundWindow();
    if (!m_clipWindow || !m_clipWindow->isVisible() || m_keyRouter || front == reinterpret_cast<HWND>(m_clipWindow->winId())) {
        m_clipFrontLent = false; // gone, or in front again
        return;
    }
    if (!front || m_clipboard->filePreview()->owns(front))
        return; // none for a moment, or still the preview's
    m_clipFrontLent = false;
    hideClipboard(true, "lent-front-moved");
}

void App::hideClipboard(bool launcherToo, const char* why)
{
    if (m_clipboard->dragging())
        return;
    if (m_clipboard->pinned() && m_clipWindow && m_clipWindow->isVisible() && !m_clipPrewarming.load()) {
        releaseClipboard(false); // clicked elsewhere, another program in front, the launcher opened
        return;
    }
    if (m_keyRouter)
        m_keyRouter->drain(); // first: the keys go to the program from here on
    if (!m_clipWindow || !m_clipWindow->isVisible() || m_clipPrewarming.load()) {
        stopKeyRouting();
        return;
    }
    const bool underLauncher = clipboardUnderLauncher();
    // Why it went and over what it had opened (GitHub #452: "it shows, then
    // hides by itself"). No titles, no programs.
    const HWND target = m_clipboard->target();
    const bool targetMinimized = target && ::IsIconic(target);
    diagnostics::record(u"clipboard-hidden"_s,
        {{u"why"_s, QString::fromLatin1(why)},
            {u"shown_ms"_s, static_cast<qint64>(::GetTickCount64() - m_clipOver.at)},
            {u"routed"_s, static_cast<bool>(m_keyRouter)},
            {u"active"_s, m_clipWindow->isActive()},
            {u"over_full_screen"_s, m_clipOver.fullScreen},
            {u"over_exclusive"_s, m_clipOver.exclusive},
            {u"focus_taken"_s, m_clipOver.focusTaken},
            {u"target_minimized"_s, targetMinimized},
            {u"target_gone"_s, target && !::IsWindow(target)},
            // What kind of window has the front now: the game's, the shell's
            // (see FrontTaker).
            {u"front_taker"_s, QString::fromLatin1(frontTakerName(foreground::takerOf(::GetForegroundWindow(), target)))}});
    if (m_clipDisplay) m_clipDisplay->hide();
    m_clipDisplayWanted = false;
    // Out as the launcher goes (弹出动画): a picture of it fades where it was
    // (GitHub #377); the window itself goes at once, so the focus, the keys
    // and a paste go on as ever. Not when it was never seen, nor behind the
    // display (cloaked: fadeOutCopy shows nothing). Nor over a game that left
    // full screen for it (minimized itself, or lost the focus to it): that one
    // comes back next (a paste, Esc), and the picture would be over it as it
    // takes full screen again (GitHub #452).
    const bool overLeftFullScreen
        = m_clipOver.focusTaken || (targetMinimized && (m_clipOver.fullScreen || m_clipOver.exclusive));
    if (m_clipRevealedAt && m_settings.openAnimation && Placement::animationsOn() && !overLeftFullScreen) {
        const quint64 fadeSeq = ++m_clipFadeSeq;
        QPointer<App> self(this);
        if (win::fadeOutCopy(m_clipWindow, 120ms, [self, fadeSeq] {
                if (!self || fadeSeq != self->m_clipFadeSeq)
                    return;
                self->m_clipClosing = false;
                if (self->m_pendingSettings && !self->m_launcherClosing && !self->launcherShown()
                    && !(self->m_clipWindow && self->m_clipWindow->isVisible())) {
                    QMetaObject::invokeMethod(self, [self] {
                        if (!self)
                            return;
                        if (auto at = std::exchange(self->m_pendingSettings, {});
                            at && !self->m_launcherClosing && !self->m_clipClosing && !self->launcherShown()
                            && !(self->m_clipWindow && self->m_clipWindow->isVisible()))
                            self->showSettingsNow(*at);
                    }, Qt::QueuedConnection);
                }
            })) {
            m_clipClosing = true;
        }
    }
    m_clipWindow->hide();
    m_lastActivityMs[static_cast<std::size_t>(TriggerWindow::Clipboard)] = ::GetTickCount64();
    m_clipPlacement->settleSlide(); // caught coming in: at its place, its opacity whole
    m_clipRevealedAt.reset(); // only here: pinned, it stays up when it lets go of the keys
    stopKeyRouting(); // hidden first: no inactive backdrop on the way out
    m_clipReveal.cancel();
    win::setCloaked(m_clipWindow, false);
    m_clipFrontLent = false;
    m_clipboard->setActive(false); // the launcher's rows come back
    m_clipboard->handleHidden();
    // Gone without going back to the search box (pasted elsewhere, clicked
    // away): the launcher goes too.
    if (launcherToo && underLauncher && m_window && !m_window->isActive() && !m_launcher->pinned())
        hideLauncher();
}

bool App::clipboardUnderLauncher() const
{
    const QQuickItem* field = m_clipboard->field();
    return m_clipboard->active() && field && field->window() == m_window;
}

// The first frame a window draws sets up the graphics device, shaders and
// glyphs: drawn ahead, as for the launcher (see prewarmLauncher).
void App::prewarmClipboard()
{
    if (!m_settings.clipboard || (m_clipWindow && m_clipWindow->isVisible()))
        return;
    if (!m_clipWindow && !createClipWindow())
        return;
    m_clipPlacement->placeOn(QGuiApplication::primaryScreen()); // drawn at that scale
    m_clipPrewarming = true;
    win::setCloaked(m_clipWindow, true);
    m_clipWindow->setProperty("_q_showWithoutActivating", true);
    m_clipWindow->show();
    m_clipWindow->setProperty("_q_showWithoutActivating", QVariant());
    QTimer::singleShot(2s, this, &App::finishClipPrewarm); // should no frame come
}

void App::finishClipPrewarm()
{
    if (!m_clipPrewarming.exchange(false))
        return;
    m_clipWindow->hide();
    win::setCloaked(m_clipWindow, false);
    // Menus use PopupReveal (cloaked until first frame), so avoid creating an
    // extra idle D3D11 device + VRAM for Clipboard's ContextMenu at boot.
}

} // namespace ws
