#include "PinManager.h"

#include "PictureSave.h"
#include "PictureWrite.h"
#include "platform/Shell.h"

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QThread>

#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;

namespace ws::capture {

namespace {

enum MenuCommand {
    CopyCommand = 1,
    SaveCommand,
    SaveSourceCommand,
    SaveAsCommand,
    SavePdfCommand,
    EditCommand,
    OcrCommand,
    TopmostCommand,
    ClickThroughCommand,
    CloseCommand,
    CloseAllCommand,
    PickTextCommand,
    RotateRightCommand,
    RotateLeftCommand,
    FlipHorizontalCommand,
    FlipVerticalCommand,
    CollapseTileCommand,
    CollapseEdgeCommand,
    ExpandCommand,
    CloseOthersCommand,
    HideAllCommand,
    AllTopmostCommand,
    OtherSideCommand,
    CopyTranslationCommand,
    CopyBlockTranslationCommand,
    TranslateCommand,
    RetranslateCommand,
    CopyPictureCommand,
    OcrCopyCommand,
    OcrTableCommand,
    FormulaCommand,
    CloseGroupCommand,
    NewGroupMoveCommand,
    ShowAllGroupsCommand,
    CopyFileCommand,
    HangCommand,
    FrameCommand,
    CollageCommand,
    PutAwayCommand,
    PutOthersAwayCommand,
    ShowPutAwayCommand,
    HighlightTextCommand,
    UnderlineTextCommand,
    WaveTextCommand,
    UndoMarkCommand,
    RedoMarkCommand
};

constexpr int kMoveGroupBase = 1000;
constexpr int kSwitchGroupBase = 2000;
constexpr int kOpacityBase = 3000; // + the tenths, 1 to 10 (Ctrl+wheel's steps)

// 透明度: the steps most wanted, and the pin's own when the wheel put it between them.
shell::MenuItem opacityMenu(int percent)
{
    const QString name = PinManager::tr("透明度");
    shell::MenuItem menu {0, percent < 100 ? PinManager::tr("透明度 %1%").arg(percent) : name};
    menu.glyph = u"ph:drop-half"_s;
    std::vector<int> steps {100, 80, 60, 40, 20};
    if (std::ranges::find(steps, percent) == steps.end()) {
        steps.push_back(percent);
        std::ranges::sort(steps, std::greater {});
    }
    for (const int step : steps)
        menu.children.push_back({kOpacityBase + step / 10, u"%1%"_s.arg(step), step == percent});
    menu.children.push_back(shell::MenuItem::separator());
    shell::MenuItem wheel {0, PinManager::tr("按住 Ctrl 滚动滚轮可微调"), false, false};
    wheel.secondary = true;
    menu.children.push_back(std::move(wheel));
    return menu;
}

shell::MenuItem command(int id, QString text, char16_t glyph, bool checked = false, bool enabled = true)
{
    shell::MenuItem item {id, std::move(text), checked, enabled};
    item.glyph = QString(QChar(glyph));
    return item;
}

} // namespace

PinManager::PinManager(Callbacks callbacks, QObject* parent)
    : QObject(parent)
    , m_callbacks(std::move(callbacks))
{
    // Polled, not hooked: a keyboard hook would sit in front of every key in
    // the system (and the double-Ctrl launcher is KeyListener's); this reads
    // Ctrl without touching it, and runs only while a pin is click-through.
    m_watch.setInterval(40);
    m_watch.setTimerType(Qt::CoarseTimer);
    connect(&m_watch, &QTimer::timeout, this, &PinManager::watch);
    m_hintTimer.setSingleShot(true);
    connect(&m_hintTimer, &QTimer::timeout, this, &PinManager::syncHints);
    m_hintClock.start();
    m_keepTimer.setSingleShot(true);
    m_keepTimer.setInterval(600);
    m_keepTimer.setTimerType(Qt::CoarseTimer);
    connect(&m_keepTimer, &QTimer::timeout, this, &PinManager::syncKept);
    m_keepPool.setMaxThreadCount(1);
    m_keepPool.setExpiryTimeout(10'000);
    m_keepPool.setThreadPriority(QThread::LowPriority);
}

PinManager::~PinManager()
{
    // The pins go with the manager, not by the user's hand: they stay kept,
    // as they are now.
    m_keepTimer.stop();
    syncKept();
    m_ending = true;
    m_keepPool.waitForDone();
    drainKept();
    if (m_store)
        m_store->save();
    m_card.reset();
    m_hintPin = nullptr;
    m_pins.clear(); // their windows destroyed without telling anyone
    m_closing.clear();
}

PinWindow* PinManager::pin(const QImage& image, QPoint origin, bool screenshot, QByteArray project,
    std::optional<QList<RedactLine>> recognizedLines)
{
    return add(image, origin, screenshot, std::move(project), std::nullopt, std::move(recognizedLines), true);
}

PinWindow* PinManager::pinFitted(const QImage& image, QPoint origin, QPoint anchor, bool screenshot, QString text,
    std::optional<QList<RedactLine>> recognizedLines)
{
    const bool hasWords = !text.isEmpty();
    PinWindow* pin = add(image, origin, screenshot, {}, anchor, std::move(recognizedLines), !hasWords);
    if (pin && hasWords)
        pin->setCopiedText(std::move(text));
    return pin;
}

PinWindow* PinManager::add(const QImage& image, QPoint origin, bool screenshot, QByteArray project, std::optional<QPoint> fitAbout,
    std::optional<QList<RedactLine>> recognizedLines, bool announceLines, const pinkeep::State* kept)
{
    if (image.isNull())
        return nullptr;
    PinWindow::Host host;
    host.changed = [this](PinWindow*) { keepSoon(); };
    host.closing = [this](PinWindow* pin) {
        if (m_callbacks.closing)
            m_callbacks.closing(pin);
    };
    host.closed = [this](PinWindow* pin) { closed(pin); };
    host.menu = [this](PinWindow* pin, POINT at) { showMenu(pin, at); };
    host.copy = [this](PinWindow* pin) {
        if (!pin->copiedText().isEmpty() && m_callbacks.copyText)
            m_callbacks.copyText(pin->copiedText()); // the words, as they were copied
        else if (m_callbacks.copy)
            m_callbacks.copy(pin->image(), pin->screenshot());
    };
    host.save = [this](PinWindow* pin) {
        if (!pin->sourcePath().isEmpty()) {
            if (m_callbacks.saveSource)
                m_callbacks.saveSource(pin, pin->image(), pin->sourcePath());
            else if (m_callbacks.save)
                m_callbacks.save(pin->image(), {pin->sourcePath()});
            return;
        }
        if (m_callbacks.save)
            m_callbacks.save(pin->image(), {});
    };
    host.edit = [this](PinWindow* pin) {
        hintStop(pin);
        if (m_callbacks.edit)
            m_callbacks.edit(pin);
    };
    host.ocr = [this](PinWindow* pin) { readWords(pin); };
    host.ocrCopy = [this](PinWindow* pin) { copyWords(pin); };
    host.hang = [this](PinWindow* pin) { hang(pin); };
    host.collage = [this](PinWindow* pin) { collage(pin); };
    host.formula = [this](PinWindow* pin) {
        if (m_callbacks.formula)
            m_callbacks.formula(pin->readableImage(), pin->pictureRect());
    };
    host.translate = [this](PinWindow* pin) {
        if (m_callbacks.translate)
            m_callbacks.translate(pin);
    };
    host.retranslate = [this](PinWindow* pin, const QString& target) {
        if (m_callbacks.retranslate)
            m_callbacks.retranslate(pin, target);
        else if (m_callbacks.translate)
            m_callbacks.translate(pin);
    };
    host.openTranslateSetup = m_callbacks.openTranslateSetup;
    host.chooseTranslateTarget = [this](PinWindow* pin, QPoint screenAnchor) {
        if (!pin || !contains(pin))
            return;
        const std::array<std::pair<QString, QString>, 9> targets {{
            {QString(), tr("自动（中⇄英，日/韩→中）")},
            {u"zh"_s, tr("中文")},
            {u"en"_s, tr("英文")},
            {u"ja"_s, tr("日文")},
            {u"ko"_s, tr("韩文")},
            {u"fr"_s, tr("法文")},
            {u"de"_s, tr("德文")},
            {u"es"_s, tr("西班牙文")},
            {u"ru"_s, tr("俄文")},
        }};
        std::vector<shell::MenuItem> items;
        const QString cur = pin->translateTarget().trimmed().toLower();
        for (int i = 0; i < static_cast<int>(targets.size()); ++i) {
            const bool checked = (targets[i].first.isEmpty() && (cur.isEmpty() || cur == u"auto"))
                || (!targets[i].first.isEmpty() && cur == targets[i].first);
            items.push_back(command(100 + i, targets[i].second, 0, checked));
        }
        const HWND hwnd = pin->hwnd();
        m_menuPin = pin;
        const POINT pt {screenAnchor.x(), screenAnchor.y()};
        const int chosen = m_callbacks.popupMenu ? m_callbacks.popupMenu(hwnd, items, pt) : shell::popupMenu(hwnd, items, pt);
        m_menuPin = nullptr;
        if (!contains(pin))
            return;
        if (chosen >= 100 && chosen < 100 + static_cast<int>(targets.size())) {
            const QString target = targets[static_cast<std::size_t>(chosen - 100)].first;
            if (m_callbacks.retranslate)
                m_callbacks.retranslate(pin, target);
            else if (m_callbacks.translate)
                m_callbacks.translate(pin);
        }
    };
    host.dark = m_callbacks.dark;
    host.accent = m_callbacks.accent;
    host.edge = m_callbacks.edge;
    host.pillRadius = m_callbacks.pillRadius;
    host.copyText = m_callbacks.copyText;
    if (m_callbacks.copyText) {
        host.copyAllText = [this](const QString& all) { m_callbacks.copyText(m_mergeLines ? ocrMergeLines(all) : all); };
    }
    host.readLines = m_callbacks.readLines;
    host.ocrAvailable = m_callbacks.ocrAvailable;
    host.ocrModelKey = m_callbacks.ocrModelKey;
    host.takenTabs = [this](const PinWindow* self) {
        std::vector<QRect> tabs;
        for (const auto& p : m_pins) {
            if (p.get() != self && !p->groupHidden()) {
                if (const std::optional<QRect> tab = p->edgeTab())
                    tabs.push_back(*tab);
            }
        }
        return tabs;
    };
    host.released = [this](PinWindow* pin) {
        hintStop(pin); // collapsed
        if (m_callbacks.closed)
            m_callbacks.closed(); // its pixels can go back to Windows
    };
    host.focus = [this](PinWindow* pin, bool focused, bool fromOwnWindow) {
        if (focused)
            wake(pin);
        hintFocus(pin, focused, fromOwnWindow);
    };
    host.input = [this](PinWindow* pin, PinInput input) {
        wake(pin);
        hintInput(pin, input);
    };
    host.toggleHints = [this](PinWindow* pin) { hintToggle(pin); };
    if (m_hidden && !kept)
        setAllHidden(false); // a new pin: they are wanted back
    // PinWindow's pinPixels handles both RGB32 grabs and transparent corners.
    // The screenshot flag identifies the source, not the pixel format.
    auto pin = kept
        ? std::make_unique<PinWindow>(image, origin, std::move(host), std::nullopt, kept->framed,
              PinWindow::Kept {kept->zoom, kept->fitZoom, kept->opacity, kept->topmost, kept->scroll})
        : std::make_unique<PinWindow>(image, origin, std::move(host), fitAbout, m_framed);
    pin->setScreenshot(screenshot);
    pin->setProject(std::move(project));
    pin->setDoubleClick(m_doubleClick);
    pin->setKeys(m_keys);
    pin->setGroupId(kept ? m_groups.normalizePinGroup(kept->group) : m_groups.targetGroupForNewPin());
    if (!pin->hwnd())
        return nullptr;
    if (recognizedLines)
        pin->setRecognizedLines(std::move(*recognizedLines), announceLines && m_autoOcr);
    if (kept)
        m_asleep.insert(pin.get()); // a pin that came back reads its words when first used (wake)
    else
        pin->setAutoOcr(m_autoOcr);
    m_pins.push_back(std::move(pin));
    keepSoon();
    return m_pins.back().get();
}

std::vector<PinWindow*> PinManager::all() const
{
    std::vector<PinWindow*> pins;
    pins.reserve(m_pins.size());
    for (const auto& p : m_pins)
        pins.push_back(p.get());
    return pins;
}

bool PinManager::contains(const PinWindow* pin) const
{
    return std::ranges::any_of(m_pins, [pin](const auto& p) { return p.get() == pin; });
}

bool PinManager::hasHistoryPin(quint64 historyId) const
{
    return findHistoryPin(historyId) != nullptr;
}

PinWindow* PinManager::findHistoryPin(quint64 historyId) const
{
    if (historyId == 0)
        return nullptr;
    const auto it = std::ranges::find_if(m_pins, [historyId](const auto& p) { return p->historyId() == historyId; });
    return it == m_pins.end() ? nullptr : it->get();
}

bool PinManager::revealHistoryPin(quint64 historyId)
{
    PinWindow* pin = findHistoryPin(historyId);
    if (!pin)
        return false;
    if (pin->groupHidden())
        switchGroup(pin->groupId());
    if (m_hidden)
        setAllHidden(false);
    if (pin->putAway()) {
        pin->setPutAway(false);
        syncHints();
    }
    if (const HWND hwnd = pin->hwnd()) {
        ::SetWindowPos(hwnd, pin->topmost() ? HWND_TOPMOST : HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        ::SetForegroundWindow(hwnd);
    }
    return true;
}

bool PinManager::anyClickThrough() const
{
    return std::ranges::any_of(m_pins, [](const auto& p) { return p->clickThrough() && !p->groupHidden(); });
}

void PinManager::clearClickThrough()
{
    for (const auto& p : m_pins)
        p->setClickThrough(false);
    setWatching();
}

void PinManager::setWatching()
{
    if (anyClickThrough()) {
        if (!m_watch.isActive()) {
            m_watch.start();
            qInfo() << "Screen capture: pin watcher on (a click-through pin)";
        }
    } else if (m_watch.isActive()) {
        m_watch.stop();
        qInfo() << "Screen capture: pin watcher off (no click-through pin)";
    }
}

void PinManager::watch()
{
    const bool ctrl = (::GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    // The pins' pixels are physical whatever the thread's awareness.
    const DPI_AWARENESS_CONTEXT previous = ::SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    POINT cursor {};
    ::GetCursorPos(&cursor);
    if (previous)
        ::SetThreadDpiAwarenessContext(previous);
    for (const auto& p : m_pins) {
        if (!p->groupHidden())
            p->updateReachable(ctrl, QPoint(cursor.x, cursor.y), p.get() == m_menuPin);
    }
}

void PinManager::closeAll()
{
    // Each close takes it out of m_pins (closed()): from a copy of the list.
    std::vector<PinWindow*> all;
    for (const auto& p : m_pins)
        all.push_back(p.get());
    for (PinWindow* p : all)
        p->close();
}

void PinManager::closeOthers(const PinWindow* keep)
{
    std::vector<PinWindow*> others;
    for (const auto& p : m_pins) {
        if (p.get() != keep && !p->groupHidden() && !p->putAway())
            others.push_back(p.get());
    }
    for (PinWindow* p : others)
        p->close();
}

void PinManager::closeActiveGroup()
{
    if (m_groups.showingAll()) {
        closeAll();
        return;
    }
    std::vector<PinWindow*> targets;
    for (const auto& p : m_pins) {
        if (m_groups.normalizePinGroup(p->groupId()) == m_groups.activeGroupId())
            targets.push_back(p.get());
    }
    for (PinWindow* p : targets)
        p->close();
}

// ---- pin groups (#451) ------------------------------------------------------------------------

void PinManager::syncGroupVisibility()
{
    for (const auto& p : m_pins) {
        const QString normalized = m_groups.normalizePinGroup(p->groupId());
        if (normalized != p->groupId())
            p->setGroupId(normalized);
        p->setGroupHidden(!m_groups.isPinVisibleInActiveView(normalized));
    }
    if (m_hintPin && m_hintPin->groupHidden())
        m_hints.stop();
    setWatching();
    syncHints();
    keepSoon(); // a pin's group is kept with it
}

void PinManager::loadGroups(const QString& serialized, const QString& activeToken)
{
    m_groups.loadGroups(serialized);
    m_groups.setActiveStateToken(activeToken);
    syncGroupVisibility();
}

std::optional<PinGroup> PinManager::createGroup(const QString& name, PinWindow* movePin, QString* error)
{
    const std::optional<PinGroup> created = m_groups.createGroup(name, error);
    if (!created)
        return std::nullopt;
    if (movePin && contains(movePin)) {
        movePin->setGroupId(created->id);
        syncGroupVisibility();
        if (!m_groups.showingAll() && created->id != m_groups.activeGroupId()) {
            if (m_callbacks.groupNotice)
                m_callbacks.groupNotice(tr("已新建分组「%1」并移入贴图").arg(created->name));
        } else {
            movePin->note(tr("已移至「%1」").arg(created->name));
        }
    }
    if (m_callbacks.groupsChanged)
        m_callbacks.groupsChanged();
    return created;
}

bool PinManager::renameGroup(const QString& id, const QString& name, QString* error)
{
    if (!m_groups.renameGroup(id, name, error))
        return false;
    if (m_callbacks.groupsChanged)
        m_callbacks.groupsChanged();
    return true;
}

bool PinManager::deleteGroup(const QString& id)
{
    if (!m_groups.deleteGroup(id))
        return false;
    // Non-destructive: rescue pins in the deleted group back into the default group.
    for (const auto& p : m_pins) {
        if (p->groupId() == id)
            p->setGroupId({});
    }
    syncGroupVisibility();
    if (m_callbacks.groupsChanged)
        m_callbacks.groupsChanged();
    return true;
}

void PinManager::switchGroup(const QString& id)
{
    m_groups.setActiveGroup(id);
    if (m_hidden)
        setAllHidden(false);
    syncGroupVisibility();
    if (m_callbacks.groupsChanged)
        m_callbacks.groupsChanged();
}

void PinManager::showAllGroups()
{
    m_groups.setShowingAll(true);
    if (m_hidden)
        setAllHidden(false);
    syncGroupVisibility();
    if (m_callbacks.groupsChanged)
        m_callbacks.groupsChanged();
}

std::optional<QString> PinManager::cycleGroup()
{
    const std::optional<QString> next = m_groups.nextGroupId();
    if (!next)
        return std::nullopt;
    switchGroup(*next);
    return *next;
}

void PinManager::movePinToGroup(PinWindow* pin, const QString& groupId)
{
    if (!pin || !contains(pin))
        return;
    const QString target = m_groups.normalizePinGroup(groupId);
    if (pin->groupId() == target)
        return;
    pin->setGroupId(target);
    syncGroupVisibility();
    const QString label = m_groups.nameOf(target);
    if (pin->groupHidden()) {
        if (m_callbacks.groupNotice)
            m_callbacks.groupNotice(tr("已移至分组「%1」").arg(label));
    } else {
        pin->note(tr("已移至「%1」").arg(label));
    }
}

int PinManager::pinCountInGroup(const QString& groupId) const
{
    const QString target = m_groups.normalizePinGroup(groupId);
    return static_cast<int>(std::ranges::count_if(m_pins, [&](const auto& p) {
        return m_groups.normalizePinGroup(p->groupId()) == target;
    }));
}

int PinManager::visiblePinCount() const
{
    return static_cast<int>(std::ranges::count_if(m_pins, [](const auto& p) { return !p->groupHidden(); }));
}

void PinManager::setAllHidden(bool hidden)
{
    m_hidden = hidden;
    for (const auto& p : m_pins)
        p->setAllHidden(hidden);
    if (hidden)
        m_hints.stop();
    syncHints();
}

void PinManager::putAway(PinWindow* pin)
{
    if (!pin || !contains(pin))
        return;
    hintStop(pin);
    pin->setPutAway(true);
    syncHints();
    if (noneInSight() && !m_noneLeftTold && m_callbacks.noneLeft) {
        m_noneLeftTold = true;
        m_callbacks.noneLeft();
    }
}

void PinManager::putOthersAway(const PinWindow* keep)
{
    for (const auto& p : m_pins) {
        if (p.get() == keep || p->groupHidden())
            continue;
        hintStop(p.get());
        p->setPutAway(true);
    }
    syncHints();
}

int PinManager::putAwayCount() const
{
    return static_cast<int>(std::ranges::count_if(m_pins, [](const auto& p) { return p->putAway() && !p->groupHidden(); }));
}

void PinManager::showPutAway()
{
    for (const auto& p : m_pins) {
        if (!p->groupHidden())
            p->setPutAway(false);
    }
    if (m_hidden)
        setAllHidden(false);
    syncHints();
}

bool PinManager::noneInSight() const
{
    return m_hidden || (putAwayCount() > 0 && putAwayCount() == visiblePinCount());
}

void PinManager::toggleAll()
{
    if (noneInSight())
        showPutAway();
    else
        setAllHidden(true);
}

void PinManager::restyle()
{
    for (const auto& p : m_pins)
        p->restyle();
    syncHints(); // the card in the new colours
}

bool PinManager::allTopmost() const
{
    return !m_pins.empty() && std::ranges::all_of(m_pins, [](const auto& p) { return p->topmost(); });
}

void PinManager::setAllTopmost(bool on)
{
    for (const auto& p : m_pins)
        p->setTopmost(on);
}

void PinManager::setDoubleClick(PinDoubleClick action)
{
    m_doubleClick = action;
    for (const auto& p : m_pins)
        p->setDoubleClick(action);
}

void PinManager::setKeys(const CaptureKeys& keys)
{
    m_keys = keys;
    for (const auto& p : m_pins)
        p->setKeys(keys);
    syncHints();
}

void PinManager::setKeyHints(bool on)
{
    m_hints.setEnabled(on);
    syncHints();
}

void PinManager::setAutoOcr(bool on)
{
    m_autoOcr = on;
    for (const auto& p : m_pins) {
        if (!on || !m_asleep.contains(p.get()))
            p->setAutoOcr(on);
    }
}

void PinManager::setFramed(bool on)
{
    if (m_framed == on)
        return;
    m_framed = on;
    for (const auto& p : m_pins)
        p->setFramed(on);
}

// ---- the key card (GitHub #343) ---------------------------------------------------------------

void PinManager::hintFocus(PinWindow* pin, bool focused, bool fromOwnWindow)
{
    if (focused) {
        // The same round goes on (PinHintPolicy rule 3) for the pin back from its
        // own menu or another of the app's windows, and for the pin with the
        // focus told so again (a second WM_ACTIVATE, no WA_INACTIVE between).
        m_hints.focus(m_hintClock.elapsed(), pin == m_lastHintPin && (fromOwnWindow || pin == m_hintPin));
        m_hintPin = pin;
        m_lastHintPin = pin;
        if (pin->form() != PinForm::Full)
            m_hints.stop(); // a tile or a tab: the card's keys are not its keys
    } else if (pin == m_hintPin) {
        m_hints.blur();
        m_hintPin = nullptr;
    }
    syncHints();
}

void PinManager::hintInput(PinWindow* pin, PinInput input)
{
    if (pin != m_hintPin)
        return;
    const qint64 now = m_hintClock.elapsed();
    switch (input) {
    case PinInput::Press: m_hints.press(now); break;
    case PinInput::Release: m_hints.release(now); break;
    case PinInput::Key: m_hints.input(now); break;
    }
    syncHints();
    // Told before the pin acts on it: once it has (moved, zoomed, collapsed, closed), the card again.
    QMetaObject::invokeMethod(this, &PinManager::syncHints, Qt::QueuedConnection);
}

void PinManager::hintToggle(PinWindow* pin)
{
    if (pin->form() != PinForm::Full)
        return;
    if (pin != m_hintPin) { // keys go to the pin with the focus, which should have said so
        m_hints.focus(m_hintClock.elapsed(), false);
        m_hintPin = pin;
        m_lastHintPin = pin;
    }
    m_hints.toggle();
    syncHints();
}

void PinManager::hintStop(const PinWindow* pin)
{
    if (pin != m_lastHintPin) // the round is the last focused pin's, the focus there or away
        return;
    m_hints.stop();
    syncHints();
}

void PinManager::syncHints()
{
    const qint64 now = m_hintClock.elapsed();
    m_hints.tick(now);
    // The focus comes in a pin's constructor, before it is one of m_pins: shown later.
    PinWindow* pin = m_hintPin && contains(m_hintPin) ? m_hintPin : nullptr;
    bool shown = false;
    if (pin && m_hints.shown() && !m_hidden && pin->form() == PinForm::Full && pin->hwnd()) {
        const bool ocr = m_callbacks.readLines && m_callbacks.ocrAvailable && m_callbacks.ocrAvailable();
        const std::vector<PinKeyRow> rows = pinKeyRows(m_keys, ocr, pin->hasOtherSide(), pin->translationShown(), canHang(), pin->canScroll());
        const PinKeyCard::Look look = m_callbacks.keyCardLook ? m_callbacks.keyCardLook()
                                                              : PinKeyCard::Look::fallback(m_callbacks.dark && m_callbacks.dark());
        MONITORINFO monitor {};
        monitor.cbSize = sizeof monitor;
        if (::GetMonitorInfoW(::MonitorFromWindow(pin->hwnd(), MONITOR_DEFAULTTONEAREST), &monitor)) {
            const RECT& w = monitor.rcWork;
            if (!m_card)
                m_card = std::make_unique<PinKeyCard>();
            shown = m_card->show(rows, QRect(w.left, w.top, w.right - w.left, w.bottom - w.top), pin->pictureRect(),
                pin->dpr(), look);
        }
    }
    if (!shown)
        m_card.reset(); // its window and pixels go with it
    const qint64 next = m_hints.nextDeadline();
    if (next >= 0)
        m_hintTimer.start(static_cast<int>(std::clamp<qint64>(next - now, 0, 60'000)));
    else
        m_hintTimer.stop();
}

void PinManager::closed(PinWindow* pin)
{
    if (pin == m_lastHintPin) { // its round is over (rule 6)
        m_lastHintPin = nullptr;
        m_hints.stop();
        if (pin == m_hintPin) {
            m_hints.blur();
            m_hintPin = nullptr;
        }
        syncHints();
    }
    // Called from inside its window procedure: deleted once that returns.
    const auto found = std::ranges::find(m_pins, pin, &std::unique_ptr<PinWindow>::get);
    if (found == m_pins.end())
        return;
    // Closed: not one that comes back. (A content on its way to disk goes when it arrives.)
    m_asleep.erase(pin);
    if (const auto kept = m_kept.find(pin); kept != m_kept.end()) {
        if (m_store)
            m_store->remove(kept->second.id);
        m_kept.erase(kept);
    }
    m_closing.push_back(std::move(*found));
    m_pins.erase(found);
    setWatching();
    QMetaObject::invokeMethod(this, [this] {
        m_closing.clear();
        if (m_callbacks.closed)
            m_callbacks.closed();
    }, Qt::QueuedConnection);
}

void PinManager::copyWords(PinWindow* pin)
{
    if (!pin)
        return;
    // Copied text pinned (#388) or a translated pin currently showing its
    // translation: copy the exact text directly without re-running OCR.
    if (!pin->copiedText().isEmpty() && m_callbacks.copyText) {
        m_callbacks.copyText(pin->copiedText());
        pin->showCopiedAllPill();
    } else if (pin->hasOtherSide() && pin->translationShown() && !pin->translatedWords().isEmpty() && m_callbacks.copyText) {
        m_callbacks.copyText(pin->translatedWords());
        pin->showCopiedAllPill();
    } else if (pin->copyAllRecognizedText()) {
        return;
    } else if (m_callbacks.ocrCopy) {
        m_callbacks.ocrCopy(pin->readableImage(), pin->dpr(), pin->pictureRect());
    }
}

void PinManager::readWords(PinWindow* pin)
{
    if (pin->hasOtherSide() && !pin->translatedWords().isEmpty() && m_callbacks.ocrTranslated)
        m_callbacks.ocrTranslated(pin->readableOriginal(), pin->dpr(), pin->pictureRect(), pin->translatedWords());
    else if (m_callbacks.ocr)
        m_callbacks.ocr(pin->readableImage(), pin->dpr(), pin->pictureRect());
}

bool PinManager::canHang() const
{
    return m_callbacks.hang && m_callbacks.lineAvailable && m_callbacks.lineAvailable();
}

void PinManager::hang(PinWindow* pin)
{
    if (canHang() && !pin->image().isNull())
        m_callbacks.hang(pin->image(), pin->project());
}

void PinManager::collage(PinWindow* pin)
{
    if (m_callbacks.collage && !pin->image().isNull())
        m_callbacks.collage(pin->image(), pin->pictureRect());
}

void PinManager::showMenu(PinWindow* pin, POINT at)
{
    const bool ocrAvailable = m_callbacks.ocrAvailable && m_callbacks.ocrAvailable();
    const QString ocr = ocrAvailable ? tr("识别文字") : tr("识别文字（安装增强识别…）");
    const bool full = pin->form() == PinForm::Full;
    // The key after a tab; nothing when the action has none.
    const auto hint = [this](KeyAction action) { return m_keys.has(action) ? u"\t"_s + m_keys.text(action) : QString(); };
    auto turn = command(0, tr("旋转与翻转"), 0xE777);
    turn.children = {
        command(RotateRightCommand, tr("向右转 90°") + hint(KeyAction::PinRotateRight), 0xE72C),
        command(RotateLeftCommand, tr("向左转 90°") + hint(KeyAction::PinRotateLeft), 0xE777),
        command(FlipHorizontalCommand, tr("左右翻转") + hint(KeyAction::PinFlipHorizontal), 0xE8DE),
        command(FlipVerticalCommand, tr("上下翻转") + hint(KeyAction::PinFlipVertical), 0xE8CB),
    };
    auto collapse = command(0, tr("收起"), 0xE73F);
    collapse.children = {
        command(CollapseTileCommand, tr("收成小块") + hint(KeyAction::PinCollapse), 0xE73F),
        command(CollapseEdgeCommand, tr("收到屏幕顶边") + hint(KeyAction::PinCollapseEdge), 0xE74A),
    };
    const std::vector<PinGroup> groupList = m_groups.groups();
    const QString pinGroup = m_groups.normalizePinGroup(pin->groupId());
    auto groupMenu = command(0, tr("分组"), 0xE8B7); // Folder / Group
    for (int i = 0; i < static_cast<int>(groupList.size()); ++i) {
        const PinGroup& g = groupList[static_cast<std::size_t>(i)];
        groupMenu.children.push_back(command(kMoveGroupBase + i, g.name, 0xE8B7, pinGroup == g.id));
    }
    groupMenu.children.push_back(shell::MenuItem::separator());
    groupMenu.children.push_back(command(NewGroupMoveCommand, tr("新建分组并移入…"), 0xE710)); // Add
    if (m_groups.hasCustomGroups()) {
        groupMenu.children.push_back(shell::MenuItem::separator());
        auto switchMenu = command(0, tr("切换当前分组"), 0xE8AB); // Switch
        for (int i = 0; i < static_cast<int>(groupList.size()); ++i) {
            const PinGroup& g = groupList[static_cast<std::size_t>(i)];
            const int n = pinCountInGroup(g.id);
            const QString label = n > 0 ? tr("%1（%2）").arg(g.name).arg(n) : g.name;
            switchMenu.children.push_back(
                command(kSwitchGroupBase + i, label, 0xE8B7, !m_groups.showingAll() && m_groups.activeGroupId() == g.id));
        }
        switchMenu.children.push_back(shell::MenuItem::separator());
        switchMenu.children.push_back(command(ShowAllGroupsCommand,
            tr("显示全部分组（%1）").arg(count()), 0xE8A9, m_groups.showingAll()));
        groupMenu.children.push_back(std::move(switchMenu));
    }

    auto all = command(0, tr("全部贴图"), 0xE8A9);
    all.children = {
        command(HideAllCommand, noneInSight() ? tr("显示全部贴图") : tr("隐藏全部贴图"), 0xE890),
        command(AllTopmostCommand, tr("全部置顶"), 0xE718, allTopmost()),
    };
    if (m_groups.hasCustomGroups() && !m_groups.showingAll())
        all.children.push_back(command(CloseGroupCommand, tr("关闭当前分组（%1）").arg(m_groups.nameOf(m_groups.activeGroupId())), 0xE8BB));
    all.children.push_back(command(CloseAllCommand, tr("关闭全部贴图"), 0xE8BB));
    // Copied words pinned (GitHub #388) or text currently highlighted on the pin:
    // 复制 takes the text, with 复制图片 offered right beside it.
    const bool words = !pin->copiedText().isEmpty();
    const bool picked = full && pin->hasPickedText();
    const QString copyLabel = picked ? tr("复制选中文字") : words ? tr("复制文字") : tr("复制");
    std::vector<shell::MenuItem> items {command(CopyCommand, copyLabel + hint(KeyAction::PinCopy), 0xE8C8)};
    const bool undo = pin->canUndoTextMark();
    const bool redo = pin->canUndoTextMark(true);
    if (pin->canMarkText() || undo || redo) {
        shell::MenuItem marks {0, tr("标注文字")};
        marks.glyph = u"ph:highlighter"_s;
        auto add = [&](int id, const QString& text, const QString& glyph) {
            shell::MenuItem mark {id, text};
            mark.glyph = glyph;
            marks.children.push_back(std::move(mark));
        };
        if (pin->canMarkText()) {
            add(HighlightTextCommand, tr("高亮"), u"ph:highlighter"_s);
            add(UnderlineTextCommand, tr("下划线"), u"ph:text-underline"_s);
            add(WaveTextCommand, tr("波浪线"), u"ph:wave-sine"_s);
            if (undo || redo)
                marks.children.push_back(shell::MenuItem::separator());
        }
        if (undo)
            add(UndoMarkCommand, tr("撤销标注") + u"\tCtrl+Z"_s, u"ph:arrow-counter-clockwise"_s);
        if (redo)
            add(RedoMarkCommand, tr("重做标注") + u"\tCtrl+Y"_s, u"ph:arrow-clockwise"_s);
        items.push_back(std::move(marks));
    }
    if (picked && words)
        items.push_back(command(OcrCopyCommand, tr("复制全部文字") + hint(KeyAction::PinOcrCopy), 0xE8C8));
    if (picked || words)
        items.push_back(command(CopyPictureCommand, tr("复制图片"), 0xE8C8));
    if (m_callbacks.copyFile) { // for a folder or the desktop to paste as a file, a chat to take as an attachment (#589)
        shell::MenuItem asFile {CopyFileCommand, tr("复制为文件")};
        asFile.glyph = u"ph:file-image"_s;
        items.push_back(std::move(asFile));
    }
    if (canHang()) { // where it goes, beside copying and saving
        shell::MenuItem onLine {HangCommand, tr("挂到晾衣绳") + hint(KeyAction::PinHang)};
        onLine.glyph = u"ph:coat-hanger"_s;
        items.push_back(std::move(onLine));
    }
    if (m_callbacks.collage) { // 拼图 (#802): with other pictures into one
        shell::MenuItem together {CollageCommand, tr("加入拼图") + hint(KeyAction::PinCollage)};
        together.glyph = u"ph:images"_s;
        items.push_back(std::move(together));
    }
    const bool hasSource = !pin->sourcePath().isEmpty();
    if (hasSource) {
        items.push_back(command(SaveSourceCommand,
            tr("保存到原文件（%1）").arg(shortFileName(pin->sourcePath())) + hint(KeyAction::PinSave), 0xE74E));
        items.push_back(command(SaveCommand, tr("保存到“屏幕截图”"), 0xE74E));
    } else {
        items.push_back(command(SaveCommand, tr("保存到“屏幕截图”") + hint(KeyAction::PinSave), 0xE74E));
    }
    items.push_back(command(SaveAsCommand, tr("另存为…"), 0xE74E));
    {
        shell::MenuItem savePdf {SavePdfCommand, tr("保存为 PDF…")};
        savePdf.glyph = u"ph:file-pdf"_s;
        items.push_back(std::move(savePdf));
    }
    items.push_back(shell::MenuItem::separator());
    const QString blockText = full ? pin->blockTranslationAt(QPoint(at.x, at.y)) : QString();
    if (full && pin->hasOtherSide()) { // 截图翻译 (#191): the translation is one side, the original the other
        items.push_back(command(OtherSideCommand, (pin->translationShown() ? tr("显示原文") : tr("显示译文")) + u"\tTab"_s, 0xE8C1));
        if (!blockText.isEmpty())
            items.push_back(command(CopyBlockTranslationCommand, tr("复制此段译文"), 0xE8C8));
        items.push_back(command(CopyTranslationCommand, tr("复制全部译文"), 0xE8C8));
        if (m_callbacks.retranslate || m_callbacks.translate)
            items.push_back(command(RetranslateCommand, tr("重新翻译"), 0xE72C));
        items.push_back(shell::MenuItem::separator());
    }
    if (full) {
        items.push_back(command(EditCommand, tr("编辑与裁剪") + hint(KeyAction::PinEdit), 0xE70F));
        // A pin of 截图翻译: its words and their translation as text, to check, put right and copy.
        const bool both = pin->hasOtherSide() && !pin->translatedWords().isEmpty() && m_callbacks.ocrTranslated && ocrAvailable;
        items.push_back(command(OcrCommand, (both ? tr("原文和译文") : ocr) + hint(KeyAction::PinOcr), 0xE8A5));
        if (!words)
            items.push_back(command(OcrCopyCommand, tr("复制全部文字") + hint(KeyAction::PinOcrCopy), 0xE8C8));
        if (!words && m_callbacks.ocrTable) {
            shell::MenuItem asTable {OcrTableCommand, tr("复制为表格"), false, ocrAvailable};
            asTable.glyph = u"ph:table"_s;
            items.push_back(std::move(asTable));
        }
        if (m_callbacks.formula) {
            shell::MenuItem formula {FormulaCommand, tr("识别公式") + hint(KeyAction::PinFormula)};
            formula.glyph = u"ph:function"_s;
            items.push_back(std::move(formula));
        }
        if (m_callbacks.translate && !pin->hasOtherSide())
            items.push_back(command(TranslateCommand, tr("翻译") + u"\tShift+T"_s, 0xE8C1, false, ocrAvailable));
        items.push_back(command(PickTextCommand, tr("选择文字") + hint(KeyAction::PinTextPick), 0xE8D2,
            pin->textMode(), (ocrAvailable && pin->canPickText()) || pin->hasRecognizedLines()));
        items.push_back(shell::MenuItem::separator());
        items.push_back(std::move(turn));
        items.push_back(std::move(collapse));
        items.push_back(shell::MenuItem::separator());
        items.push_back(command(TopmostCommand, tr("置顶"), 0xE718, pin->topmost()));
        items.push_back(command(ClickThroughCommand, tr("鼠标穿透（按住 Ctrl 可操作）"), 0xE7C9, pin->clickThrough()));
        shell::MenuItem frame {FrameCommand, tr("边框和阴影"), pin->framed()};
        frame.glyph = u"ph:square"_s;
        items.push_back(std::move(frame));
        items.push_back(opacityMenu(static_cast<int>(std::lround(pin->opacity() * 100))));
    } else {
        items.push_back(command(ExpandCommand, tr("展开"), 0xE740));
        items.push_back(shell::MenuItem::separator());
        items.push_back(command(TopmostCommand, tr("置顶"), 0xE718, pin->topmost()));
    }
    items.push_back(shell::MenuItem::separator());
    items.push_back(std::move(groupMenu));
    items.push_back(command(PutAwayCommand, tr("隐藏"), 0xED1A));
    const int away = putAwayCount();
    items.push_back(command(PutOthersAwayCommand, tr("隐藏其他"), 0xED1A, false, visiblePinCount() - away > 1));
    if (away > 0)
        items.push_back(command(ShowPutAwayCommand, tr("显示隐藏的贴图（%1）").arg(away), 0xE890));
    items.push_back(shell::MenuItem::separator());
    items.push_back(command(CloseCommand, tr("关闭") + hint(KeyAction::PinClose), 0xE8BB));
    items.push_back(command(CloseOthersCommand, tr("关闭其他"), 0xE8BB));
    items.push_back(std::move(all));
    const HWND hwnd = pin->hwnd();
    m_menuPin = pin; // the pin keeps the mouse while its menu is up
    const int chosen = m_callbacks.popupMenu ? m_callbacks.popupMenu(hwnd, items, at) : shell::popupMenu(hwnd, items, at);
    m_menuPin = nullptr;
    // The pin may have gone while the menu was up (the tray closed them all).
    if (std::ranges::find(m_pins, pin, &std::unique_ptr<PinWindow>::get) == m_pins.end())
        return;
    switch (chosen) {
    case CopyCommand:
        if (picked)
            pin->copyPickedText();
        else if (words && m_callbacks.copyText)
            m_callbacks.copyText(pin->copiedText());
        else if (m_callbacks.copy)
            m_callbacks.copy(pin->image(), pin->screenshot());
        break;
    case HighlightTextCommand: pin->markPickedText(PinWindow::TextMark::Highlight); break;
    case UnderlineTextCommand: pin->markPickedText(PinWindow::TextMark::Underline); break;
    case WaveTextCommand: pin->markPickedText(PinWindow::TextMark::Wave); break;
    case UndoMarkCommand: pin->undoTextMark(); break;
    case RedoMarkCommand: pin->undoTextMark(true); break;
    case CopyPictureCommand:
        if (m_callbacks.copy)
            m_callbacks.copy(pin->image(), pin->screenshot());
        break;
    case CopyFileCommand:
        if (m_callbacks.copyFile)
            m_callbacks.copyFile(pin->image());
        break;
    case HangCommand:
        hang(pin);
        break;
    case CollageCommand:
        collage(pin);
        break;
    case SaveSourceCommand:
        if (!pin->sourcePath().isEmpty()) {
            if (m_callbacks.saveSource)
                m_callbacks.saveSource(pin, pin->image(), pin->sourcePath());
            else if (m_callbacks.save)
                m_callbacks.save(pin->image(), {pin->sourcePath()});
        }
        break;
    case SaveCommand:
        if (m_callbacks.save)
            m_callbacks.save(pin->image(), {});
        break;
    case SaveAsCommand:
    case SavePdfCommand: {
        const bool pdf = chosen == SavePdfCommand;
        const QString source = pin->sourcePath();
        const SavePrefs prefs = m_callbacks.savePrefs ? m_callbacks.savePrefs() : SavePrefs();
        SaveFormat format = pdf ? SaveFormat::Pdf : source.isEmpty() ? prefs.format : SaveFormat::Png;
        if (!pdf && !source.isEmpty()) { // as the file it came from
            const QString suffix = QFileInfo(source).suffix().toLower();
            if (suffix == u"jpg" || suffix == u"jpeg" || suffix == u"jpe" || suffix == u"jfif")
                format = SaveFormat::Jpeg;
            else if (suffix == u"webp")
                format = SaveFormat::Webp;
            else if (suffix == u"bmp" || suffix == u"dib")
                format = SaveFormat::Bmp;
            else if (suffix == u"tif" || suffix == u"tiff")
                format = SaveFormat::Tiff;
        }
        const QImage image = pin->image();
        const auto target = choosePictureSavePath(hwnd, pdf ? tr("保存为 PDF") : tr("另存为"), format,
            source.isEmpty() ? QString() : QFileInfo(source).completeBaseName(),
            prefs.nameFormat, image);
        if (!target.path.isEmpty() && m_callbacks.save && std::ranges::find(m_pins, pin, &std::unique_ptr<PinWindow>::get) != m_pins.end())
            m_callbacks.save(image, target);
        break;
    }
    case EditCommand:
        hintStop(pin);
        if (m_callbacks.edit)
            m_callbacks.edit(pin);
        break;
    case OcrCommand:
        readWords(pin);
        break;
    case OcrCopyCommand:
        copyWords(pin);
        break;
    case OcrTableCommand:
        if (m_callbacks.ocrTable)
            m_callbacks.ocrTable(pin->readableImage(), pin->dpr(), pin->pictureRect());
        break;
    case FormulaCommand:
        if (m_callbacks.formula)
            m_callbacks.formula(pin->readableImage(), pin->pictureRect());
        break;
    case OtherSideCommand:
        pin->showOtherSide();
        break;
    case TranslateCommand:
        if (m_callbacks.translate)
            m_callbacks.translate(pin);
        break;
    case RetranslateCommand:
        if (m_callbacks.retranslate)
            m_callbacks.retranslate(pin, pin->translateTarget());
        else if (m_callbacks.translate)
            m_callbacks.translate(pin);
        break;
    case CopyBlockTranslationCommand:
        if (!blockText.isEmpty() && m_callbacks.copyText) {
            m_callbacks.copyText(blockText);
            pin->note(tr("已复制此段译文"));
        }
        break;
    case CopyTranslationCommand:
        if (m_callbacks.copyText) {
            m_callbacks.copyText(pin->translatedWords());
            pin->note(tr("已复制全部译文"));
        }
        break;
    case PickTextCommand:
        if (pin->textMode())
            pin->endTextPick();
        else
            pin->beginTextPick();
        break;
    case RotateRightCommand:
        pin->rotate(true);
        break;
    case RotateLeftCommand:
        pin->rotate(false);
        break;
    case FlipHorizontalCommand:
        pin->flip(true);
        break;
    case FlipVerticalCommand:
        pin->flip(false);
        break;
    case CollapseTileCommand:
        pin->collapse(PinForm::Tile);
        break;
    case CollapseEdgeCommand:
        pin->collapse(PinForm::Edge);
        break;
    case ExpandCommand:
        pin->expand();
        break;
    case TopmostCommand:
        pin->setTopmost(!pin->topmost());
        break;
    case ClickThroughCommand:
        pin->setClickThrough(!pin->clickThrough());
        setWatching();
        break;
    case FrameCommand:
        pin->setFramed(!pin->framed());
        break;
    case CloseCommand:
        pin->close();
        break;
    case CloseOthersCommand:
        closeOthers(pin);
        break;
    case CloseGroupCommand:
        closeActiveGroup();
        break;
    case CloseAllCommand:
        closeAll();
        break;
    case HideAllCommand:
        toggleAll();
        break;
    case PutAwayCommand:
        putAway(pin);
        break;
    case PutOthersAwayCommand:
        putOthersAway(pin);
        break;
    case ShowPutAwayCommand:
        showPutAway();
        break;
    case AllTopmostCommand:
        setAllTopmost(!allTopmost());
        break;
    case NewGroupMoveCommand:
        if (m_callbacks.requestNewGroup)
            m_callbacks.requestNewGroup(pin);
        break;
    case ShowAllGroupsCommand:
        showAllGroups();
        break;
    default:
        if (chosen >= kMoveGroupBase && chosen < kMoveGroupBase + static_cast<int>(groupList.size())) {
            movePinToGroup(pin, groupList[static_cast<std::size_t>(chosen - kMoveGroupBase)].id);
        } else if (chosen >= kSwitchGroupBase && chosen < kSwitchGroupBase + static_cast<int>(groupList.size())) {
            switchGroup(groupList[static_cast<std::size_t>(chosen - kSwitchGroupBase)].id);
        } else if (chosen > kOpacityBase && chosen <= kOpacityBase + 10) {
            pin->setOpacity((chosen - kOpacityBase) / 10.0);
        }
        break;
    }
}

// ---- the pins come back (GitHub #629, pinkeep) ----------------------------------------------

namespace {

pinkeep::State keptState(const PinWindow& pin)
{
    pinkeep::State state;
    state.origin = pin.openOrigin();
    state.zoom = pin.fullZoom();
    state.fitZoom = pin.pinnedZoom();
    state.opacity = pin.opacity();
    state.scroll = pin.fullScroll();
    state.topmost = pin.topmost();
    state.clickThrough = pin.clickThrough();
    state.framed = pin.framed();
    state.screenshot = pin.screenshot();
    state.translationShown = pin.hasOtherSide() && pin.translationShown();
    state.form = pin.form();
    if (const std::optional<QRect> tab = pin.edgeTab())
        state.tab = tab->topLeft();
    state.group = pin.groupId();
    state.sourcePath = pin.sourcePath();
    return state;
}

// The monitors' work areas, physical.
std::vector<QRect> workAreas()
{
    std::vector<QRect> areas;
    const DPI_AWARENESS_CONTEXT previous = ::SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ::EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
        MONITORINFO info {sizeof info};
        if (::GetMonitorInfoW(monitor, &info)) {
            const RECT& w = info.rcWork;
            reinterpret_cast<std::vector<QRect>*>(data)->emplace_back(w.left, w.top, w.right - w.left, w.bottom - w.top);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&areas));
    if (previous)
        ::SetThreadDpiAwarenessContext(previous);
    return areas;
}

} // namespace

void PinManager::setKeepFolder(const QString& folder)
{
    if (folder.isEmpty()) {
        if (!m_store)
            return;
        m_keepTimer.stop();
        m_store->clear(); // not kept any more: nothing of them stays on the disk
        m_store.reset();
        m_kept.clear();
        return;
    }
    if (m_store && m_store->folder().compare(QDir::cleanPath(folder), Qt::CaseInsensitive) == 0)
        return;
    m_store = std::make_unique<pinkeep::Store>(folder);
    m_kept.clear();
    // The pins from before are still in the folder until restoreKept() has
    // brought them back: the list is read there, or by the first pin kept.
    keepSoon();
}

void PinManager::keepSoon()
{
    // Not restarted by each change: a drag tells of every pixel.
    if (m_store && !m_ending && !m_keepTimer.isActive())
        m_keepTimer.start();
}

void PinManager::flushKept()
{
    if (!m_store)
        return;
    m_keepTimer.stop();
    syncKept();
    m_keepPool.waitForDone();
    drainKept();
    m_store->save();
}

void PinManager::syncKept()
{
    if (!m_store || m_ending)
        return;
    if (!m_restoreAsked) { // nobody asked for the pins from before: they stay in the list, for the next start
        m_restoreAsked = true;
        m_store->load();
    }
    for (const auto& owned : m_pins) {
        PinWindow* pin = owned.get();
        if (!pin->hwnd())
            continue;
        KeptPin& kept = m_kept[pin];
        const pinkeep::State state = keptState(*pin);
        const bool translated = pin->hasOtherSide();
        const bool shownIsOriginal = !(translated && pin->translationShown());
        if (kept.id == 0)
            kept.id = m_store->add(state, pin->imageSize(), QDateTime::currentMSecsSinceEpoch());
        else
            m_store->setState(kept.id, state);
        if (kept.writing || (kept.revision == pin->revision() && kept.twoSides == translated))
            continue;
        pinkeep::Content content;
        // A collapsed pin holds its picture as PNG bytes already.
        if (shownIsOriginal && !pin->packed().isEmpty())
            content.png = pin->packed();
        else
            content.picture = pin->originalImage();
        if (content.png.isEmpty() && content.picture.isNull())
            continue; // being packed: at the next look
        content.translated = pin->translatedImage();
        content.project = pin->project();
        content.text = pin->copiedText();
        content.words = pin->translatedWords();
        const QSize size = pin->imageSize();
        const quint64 revision = pin->revision();
        kept.writing = true;
        const pinkeep::Files files = m_store->reserve(kept.id, content);
        m_keepPool.start([this, work = m_keptWork, pin, id = kept.id, revision, translated, files, size, content = std::move(content)] {
            KeptWork::Written written {pin, id, revision, translated, files, size, pinkeep::write(files, content)};
            {
                const std::scoped_lock lock(work->mutex);
                work->written.push_back(std::move(written));
            }
            // The manager outlives its pool's work (its destructor waits for it).
            QMetaObject::invokeMethod(this, &PinManager::drainKept, Qt::QueuedConnection);
        });
    }
    m_store->save();
}

void PinManager::drainKept()
{
    std::vector<KeptWork::Written> written;
    std::vector<KeptWork::Read> read;
    {
        const std::scoped_lock lock(m_keptWork->mutex);
        written.swap(m_keptWork->written);
        read.swap(m_keptWork->read);
    }
    bool again = false;
    for (const KeptWork::Written& done : written) {
        const auto kept = m_kept.find(done.pin);
        const bool there = kept != m_kept.end() && kept->second.id == done.id;
        if (there)
            kept->second.writing = false;
        if (!m_store) {
            // Not kept any more: the folder was cleared, this came after.
            pinkeep::Store(QFileInfo(done.files.picture).absolutePath()).discard(done.files);
            continue;
        }
        if (!done.ok) {
            qWarning() << "Screen capture: a pin's picture could not be kept in" << m_store->folder();
            m_store->discard(done.files);
            continue; // revision stays unadvanced so the next save or shutdown retries without a tight loop
        }
        if (there) {
            kept->second.revision = done.revision;
            kept->second.twoSides = done.twoSides;
        }
        m_store->written(done.id, done.files, done.size);
        // Changed again while that was written (turned twice in a row).
        if (there) {
            const auto pin = std::ranges::find(m_pins, done.pin, &std::unique_ptr<PinWindow>::get);
            again = again || (pin != m_pins.end()
                && ((*pin)->revision() != kept->second.revision || (*pin)->hasOtherSide() != kept->second.twoSides));
        }
    }
    if (m_ending)
        return;
    for (KeptWork::Read& back : read) {
        bringBack(back.item, std::move(back.content));
        if (--m_restoring == 0) {
            syncGroupVisibility();
            if (const auto done = std::exchange(m_restored, {}))
                done();
        }
    }
    if (again)
        keepSoon();
}

void PinManager::restoreKept(std::function<void()> done)
{
    if (!m_store || m_restoreAsked) {
        if (done)
            done();
        return;
    }
    m_restoreAsked = true;
    m_store->load();
    const QList<pinkeep::Item> items = m_store->items();
    if (items.isEmpty()) {
        if (done)
            done();
        return;
    }
    m_restored = std::move(done);
    m_restoring = int(items.size());
    for (const pinkeep::Item& item : items) {
        m_keepPool.start([this, work = m_keptWork, item] {
            KeptWork::Read back {item, pinkeep::read(item.files)};
            {
                const std::scoped_lock lock(work->mutex);
                work->read.push_back(std::move(back));
            }
            QMetaObject::invokeMethod(this, &PinManager::drainKept, Qt::QueuedConnection);
        });
    }
}

void PinManager::bringBack(const pinkeep::Item& item, pinkeep::Content content)
{
    if (!m_store || !m_store->find(item.id))
        return; // not kept any more
    if (content.picture.isNull()) {
        qWarning() << "Screen capture: a kept pin's picture does not read, pin" << item.id;
        m_store->remove(item.id);
        return;
    }
    pinkeep::State state = item.state;
    // Its monitor may be gone, or another size: somewhere it can be taken hold of.
    const QSize shown(std::max(1, int(std::lround(content.picture.width() * state.zoom))),
        std::max(1, int(std::lround(content.picture.height() * state.zoom))));
    state.origin = pinkeep::reachable(QRect(state.origin, shown), workAreas());
    PinWindow* pin = add(content.picture, state.origin, state.screenshot, std::move(content.project), std::nullopt, std::nullopt,
        false, &state);
    if (!pin) {
        m_store->remove(item.id);
        return;
    }
    if (!content.text.isEmpty())
        pin->setCopiedText(std::move(content.text));
    if (!state.sourcePath.isEmpty())
        pin->setSourcePath(state.sourcePath);
    if (!content.translated.isNull() && pin->setTranslation(content.translated, content.words, pin->revision())
        && !state.translationShown)
        pin->showOtherSide();
    if (state.form != PinForm::Full) {
        pin->collapse(state.form);
        if (state.form == PinForm::Edge)
            pin->placeTab(state.tab);
    }
    if (state.clickThrough)
        pin->setClickThrough(true);
    // On disk as it is: nothing to write until it changes.
    m_kept[pin] = KeptPin {item.id, pin->revision(), pin->hasOtherSide(), false};
    pin->setGroupHidden(!m_groups.isPinVisibleInActiveView(pin->groupId()));
    pin->setAllHidden(m_hidden);
    pin->setShown(true); // without the focus: nobody asked for it just now
    setWatching();
}

void PinManager::wake(PinWindow* pin)
{
    if (m_asleep.erase(pin) > 0)
        pin->setAutoOcr(m_autoOcr);
}

} // namespace ws::capture

#include "moc_PinManager.cpp"
