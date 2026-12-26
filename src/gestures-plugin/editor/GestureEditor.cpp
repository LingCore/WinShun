#include "GestureEditor.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QWindow>

#include <windows.h>
#include <dwmapi.h>

#include <algorithm>
#include <vector>

using namespace Qt::StringLiterals;

namespace ws::shell {
// src/app/platform/ShellDialogs.cpp: the standard "open file" and "choose a folder" dialogs (modal); empty when cancelled.
QString pickFile(HWND owner, const QString& title, const std::vector<std::pair<QString, QString>>& filters);
QString pickFolder(HWND owner, const QString& title, const QString& start);
}

namespace ws::gestureseditor {

namespace {

struct Text {
    Q_DECLARE_TR_FUNCTIONS(GesturesEditor)
};

constexpr int kPendingMost = 16; // saved lines waiting for their answer, at most (one may never get it)

QString onOff(bool on)
{
    return on ? u"1"_s : u"0"_s;
}

QStringList toList(const std::vector<std::wstring>& programs)
{
    QStringList out;
    for (const std::wstring& program : programs)
        out << qstr(program);
    return out;
}

constexpr QLatin1StringView kGroupScopePrefix("group:");

bool isGroupScope(const QString& scope)
{
    return scope.startsWith(kGroupScopePrefix);
}

std::string groupIdOf(const QString& scope)
{
    return scope.mid(kGroupScopePrefix.size()).toStdString();
}

bool hasApp(const gestures::Rule& rule, const std::wstring& app)
{
    return std::ranges::find(rule.apps, app) != rule.apps.end();
}

bool matchesScope(const gestures::Rule& rule, const QString& scope)
{
    if (scope.isEmpty())
        return rule.apps.empty() && rule.group.empty();
    if (isGroupScope(scope))
        return rule.group == groupIdOf(scope);
    return rule.group.empty() && hasApp(rule, wstr(scope));
}

void remember(QStringList& pending, const QString& value)
{
    pending << value;
    while (pending.size() > kPendingMost)
        pending.removeFirst();
}

// The name of a key as an action's keys write it ("F5", "Left", "="); empty for one that has none.
QString keyName(int key, bool shift)
{
    if (key >= Qt::Key_A && key <= Qt::Key_Z)
        return QString(QChar(key));
    if (key >= Qt::Key_0 && key <= Qt::Key_9)
        return QString(QChar(key));
    if (key >= Qt::Key_F1 && key <= Qt::Key_F24)
        return u"F%1"_s.arg(key - Qt::Key_F1 + 1);
    switch (key) {
    case Qt::Key_Left: return u"Left"_s;
    case Qt::Key_Right: return u"Right"_s;
    case Qt::Key_Up: return u"Up"_s;
    case Qt::Key_Down: return u"Down"_s;
    case Qt::Key_Home: return u"Home"_s;
    case Qt::Key_End: return u"End"_s;
    case Qt::Key_PageUp: return u"PgUp"_s;
    case Qt::Key_PageDown: return u"PgDn"_s;
    case Qt::Key_Return:
    case Qt::Key_Enter: return u"Enter"_s;
    case Qt::Key_Escape: return u"Esc"_s;
    case Qt::Key_Tab:
    case Qt::Key_Backtab: return u"Tab"_s;
    case Qt::Key_Space: return u"Space"_s;
    case Qt::Key_Backspace: return u"Backspace"_s;
    case Qt::Key_Delete: return u"Delete"_s;
    case Qt::Key_Insert: return u"Insert"_s;
    case Qt::Key_Menu: return u"Menu"_s;
    case Qt::Key_Print: return u"PrintScreen"_s;
    case Qt::Key_VolumeUp: return u"VolumeUp"_s;
    case Qt::Key_VolumeDown: return u"VolumeDown"_s;
    case Qt::Key_VolumeMute: return u"Mute"_s;
    case Qt::Key_MediaTogglePlayPause:
    case Qt::Key_MediaPlay: return u"PlayPause"_s;
    case Qt::Key_MediaNext: return u"NextTrack"_s;
    case Qt::Key_MediaPrevious: return u"PrevTrack"_s;
    case Qt::Key_Back: return u"BrowserBack"_s;
    case Qt::Key_Forward: return u"BrowserForward"_s;
    case Qt::Key_Minus: case Qt::Key_Equal: case Qt::Key_Comma: case Qt::Key_Period: case Qt::Key_Slash:
    case Qt::Key_Semicolon: case Qt::Key_BracketLeft: case Qt::Key_BracketRight: case Qt::Key_QuoteLeft:
    case Qt::Key_Apostrophe: case Qt::Key_Backslash:
        return QString(QChar(key));
    default: break;
    }
    // With Shift held Qt names the key by what it types: the key as it is on a US keyboard.
    if (key > 0 && key < 128) {
        const int shiftedDigit = QStringLiteral(")!@#$%^&*(").indexOf(QChar(key));
        if (shiftedDigit >= 0)
            return QString(QChar(u'0' + shiftedDigit));
        static const QString from = QStringLiteral("_+{}|:\"<>?~");
        static const QString to = QStringLiteral("-=[]\\;',./`");
        if (const int at = from.indexOf(QChar(key)); at >= 0)
            return QString(to[at]);
        if (key == Qt::Key_Plus && shift)
            return u"="_s;
    }
    return {};
}

struct WindowPrograms {
    QStringList names;
    DWORD own = 0;
};

BOOL CALLBACK collectWindow(HWND window, LPARAM parameter)
{
    auto* found = reinterpret_cast<WindowPrograms*>(parameter);
    if (!::IsWindowVisible(window) || ::GetWindowTextLengthW(window) == 0)
        return TRUE;
    if (::GetWindowLongW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)
        return TRUE;
    BOOL cloaked = FALSE;
    if (SUCCEEDED(::DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked)
        return TRUE;
    DWORD pid = 0;
    ::GetWindowThreadProcessId(window, &pid);
    if (!pid || pid == found->own)
        return TRUE;
    if (HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t path[MAX_PATH * 2];
        DWORD length = sizeof path / sizeof path[0];
        if (::QueryFullProcessImageNameW(process, 0, path, &length)) {
            const QString full = QString::fromWCharArray(path, static_cast<qsizetype>(length));
            const QString name = full.mid(full.lastIndexOf(u'\\') + 1).toLower();
            // The shell's own hosts have windows no one chooses a gesture for.
            static const QStringList hosts {u"applicationframehost.exe"_s, u"textinputhost.exe"_s, u"searchhost.exe"_s,
                u"startmenuexperiencehost.exe"_s, u"shellexperiencehost.exe"_s, u"lockapp.exe"_s};
            if (!name.isEmpty() && !hosts.contains(name) && !found->names.contains(name))
                found->names << name;
        }
        ::CloseHandle(process);
    }
    return TRUE;
}

} // namespace

GestureEditor::GestureEditor(QObject* parent)
    : QObject(parent)
    , m_rules(this)
{
    m_saveLater.setSingleShot(true);
    m_saveLater.setInterval(0);
    connect(&m_saveLater, &QTimer::timeout, this, &GestureEditor::saveRules);
    connect(&m_rules, &RulesModel::edited, this, &GestureEditor::rulesEdited);
    m_rules.setRules(gestures::defaultRules());
    m_rules.setButtons(m_buttons);
    rebuildPrograms();
}

QStringList GestureEditor::buttons() const
{
    QStringList out;
    for (const gestures::MouseButton b : m_buttons)
        out << QString::fromLatin1(gestures::buttonId(b));
    return out;
}

bool GestureEditor::hasButton(const QString& id) const
{
    const auto btn = gestures::buttonById(id.toStdString());
    return btn && gestures::hasTriggerButton(m_buttons, *btn);
}

void GestureEditor::toggleButton(const QString& id)
{
    const auto btn = gestures::buttonById(id.toStdString());
    if (!btn || !gestures::isTriggerButton(*btn))
        return;
    std::vector<gestures::MouseButton> next = m_buttons;
    if (gestures::hasTriggerButton(next, *btn)) {
        if (next.size() <= 1)
            return; // always keep at least one trigger button enabled
        std::erase(next, *btn);
    } else {
        next.push_back(*btn);
        next = gestures::parseTriggerButtons(gestures::formatTriggerButtons(next));
    }
    if (next == m_buttons)
        return;
    m_buttons = std::move(next);
    m_rules.setButtons(m_buttons);
    emit buttonsChanged();
    saveButtons();
}

QVariantList GestureEditor::categories() const
{
    QVariantList out;
    for (const gestures::Category category : {gestures::Category::Page, gestures::Category::Tabs, gestures::Category::Window,
             gestures::Category::Text, gestures::Category::Mouse, gestures::Category::WinShun, gestures::Category::System}) {
        QVariantList items;
        QString icon;
        for (const gestures::BuiltinInfo& b : gestures::builtins()) {
            if (b.category != category)
                continue;
            const gestures::Action action = gestures::builtinAction(b.builtin);
            if (icon.isEmpty())
                icon = actionIcon(action);
            items.append(QVariantMap {{u"id"_s, QString::fromLatin1(b.id)}, {u"title"_s, qstr(m_chinese ? b.zh : b.en)},
                // Where a mouse action goes is said on its row, not on every line here.
                {u"note"_s, category == gestures::Category::Mouse ? QString() : builtinNote(b.builtin)}});
        }
        out.append(QVariantMap {{u"title"_s, qstr(gestures::categoryTitle(category, m_chinese))}, {u"icon"_s, icon}, {u"items"_s, items}});
    }
    return out;
}

QVariantList GestureEditor::places() const
{
    QVariantList out;
    for (const gestures::Place& place : gestures::places())
        out.append(QVariantMap {{u"target"_s, qstr(place.target)}, {u"title"_s, qstr(m_chinese ? place.zh : place.en)}});
    return out;
}

void GestureEditor::setChinese(bool chinese)
{
    if (m_chinese == chinese)
        return;
    m_chinese = chinese;
    m_rules.setChinese(chinese);
    emit chineseChanged();
}

void GestureEditor::setTrail(bool on)
{
    if (m_trail == on)
        return;
    m_trail = on;
    remember(m_pendingTrail, onOff(on));
    emit trailChanged();
    emit saveRequested({{u"trail"_s, on}});
}

void GestureEditor::setHints(bool on)
{
    if (m_hints == on)
        return;
    m_hints = on;
    remember(m_pendingHints, onOff(on));
    emit hintsChanged();
    emit saveRequested({{u"hints"_s, on}});
}

void GestureEditor::setFullScreen(bool on)
{
    if (m_fullScreen == on)
        return;
    m_fullScreen = on;
    remember(m_pendingFullScreen, onOff(on));
    emit fullScreenChanged();
    emit saveRequested({{u"fullScreen"_s, on}});
}

void GestureEditor::setBar(bool on)
{
    if (m_bar == on)
        return;
    m_bar = on;
    remember(m_pendingBar, onOff(on));
    const bool none = std::ranges::none_of(m_rules.saved(), [](const gestures::Rule& r) { return gestures::barNumber(r.on) != 0; });
    if (on && none) {
        for (gestures::Rule& rule : gestures::defaultBarRules())
            m_rules.add(std::move(rule), false);
        m_saveLater.stop();
        saveRules();
    }
    emit barChanged();
    emit saveRequested({{u"bar"_s, on}});
}

void GestureEditor::setBarOnly(bool on)
{
    if (m_barOnly == on)
        return;
    if (on)
        setBar(true); // also create the usual buttons on first use
    m_barOnly = on;
    remember(m_pendingBarOnly, onOff(on));
    emit barOnlyChanged();
    emit saveRequested({{u"barOnly"_s, on}});
}

int GestureEditor::addBarButton()
{
    m_rules.discardProvisional();
    const auto count = std::ranges::count_if(m_rules.rules(), [](const gestures::Rule& r) { return gestures::barNumber(r.on) != 0; });
    if (count >= gestures::kMaxBarButtons)
        return -1;
    m_rules.renumberBar();
    gestures::Rule rule;
    rule.on = gestures::barTrigger(static_cast<int>(count) + 1);
    return m_rules.add(std::move(rule), true);
}

void GestureEditor::moveBarButton(int row, int by)
{
    const auto& rules = m_rules.rules();
    std::vector<int> rows; // the bar's, in order
    for (std::size_t i = 0; i < rules.size(); ++i) {
        if (gestures::barNumber(rules[i].on) && static_cast<int>(i) != m_rules.provisionalRow())
            rows.push_back(static_cast<int>(i));
    }
    const auto at = std::ranges::find(rows, row);
    if (at == rows.end())
        return;
    const auto to = (at - rows.begin()) + by;
    if (to < 0 || to >= static_cast<std::ptrdiff_t>(rows.size()))
        return;
    const int other = rows[static_cast<std::size_t>(to)];
    const gestures::Rule mine = rules[static_cast<std::size_t>(row)];
    const gestures::Rule theirs = rules[static_cast<std::size_t>(other)];
    m_rules.setAction(row, theirs.action, theirs.name);
    m_rules.setAction(other, mine.action, mine.name);
}

void GestureEditor::removeBarButton(int row)
{
    m_rules.removeAt(row);
    m_rules.renumberBar();
}

void GestureEditor::setPaused(bool on)
{
    if (m_paused == on)
        return;
    m_paused = on;
    remember(m_pendingPaused, onOff(on));
    emit pausedChanged();
    emit pauseRequested(on);
}

void GestureEditor::setBrightnessStep(int step)
{
    const int clamped = std::clamp(step, 1, 25);
    if (m_brightnessStep == clamped)
        return;
    m_brightnessStep = clamped;
    remember(m_pendingBrightnessStep, QString::number(clamped));
    emit brightnessStepChanged();
    emit saveRequested({{u"brightnessStep"_s, clamped}});
}

void GestureEditor::setCornersInExcluded(bool on)
{
    if (m_cornersInExcluded == on)
        return;
    m_cornersInExcluded = on;
    remember(m_pendingCornersInExcluded, onOff(on));
    emit cornersInExcludedChanged();
    emit saveRequested({{u"cornersInExcluded"_s, on}});
}

void GestureEditor::setAltDrag(bool on)
{
    if (m_altDrag == on)
        return;
    m_altDrag = on;
    remember(m_pendingAltDrag, onOff(on));
    emit altDragChanged();
    QJsonObject out {{u"altDrag"_s, on}};
    if (on && m_altResize && m_dragCombo == m_resizeCombo) {
        const auto cur = gestures::parseDragComboOr(m_dragCombo.toStdString(), gestures::kDefaultMoveCombo);
        const auto other = gestures::parseDragComboOr(m_resizeCombo.toStdString(), gestures::kDefaultResizeCombo);
        const QString resolved = QString::fromStdString(gestures::formatDragCombo(gestures::nonConflictingDragCombo(cur, other)));
        if (resolved != m_dragCombo) {
            m_dragCombo = resolved;
            remember(m_pendingDragCombo, resolved);
            emit dragComboChanged();
            out.insert(u"dragCombo"_s, resolved);
        }
    }
    emit saveRequested(out);
}

void GestureEditor::setDragCombo(const QString& combo)
{
    const auto parsed = gestures::parseDragCombo(combo.toStdString());
    if (!parsed)
        return;
    const QString canonical = QString::fromStdString(gestures::formatDragCombo(*parsed));
    if (canonical == m_dragCombo)
        return;
    if (m_altDrag && m_altResize && canonical == m_resizeCombo)
        return;
    m_dragCombo = canonical;
    remember(m_pendingDragCombo, canonical);
    emit dragComboChanged();
    emit saveRequested({{u"dragCombo"_s, canonical}});
}

void GestureEditor::setAltResize(bool on)
{
    if (m_altResize == on)
        return;
    m_altResize = on;
    remember(m_pendingAltResize, onOff(on));
    emit altResizeChanged();
    QJsonObject out {{u"altResize"_s, on}};
    if (on && m_altDrag && m_resizeCombo == m_dragCombo) {
        const auto cur = gestures::parseDragComboOr(m_resizeCombo.toStdString(), gestures::kDefaultResizeCombo);
        const auto other = gestures::parseDragComboOr(m_dragCombo.toStdString(), gestures::kDefaultMoveCombo);
        const QString resolved = QString::fromStdString(gestures::formatDragCombo(gestures::nonConflictingDragCombo(cur, other)));
        if (resolved != m_resizeCombo) {
            m_resizeCombo = resolved;
            remember(m_pendingResizeCombo, resolved);
            emit resizeComboChanged();
            out.insert(u"resizeCombo"_s, resolved);
        }
    }
    emit saveRequested(out);
}

void GestureEditor::setResizeCombo(const QString& combo)
{
    const auto parsed = gestures::parseDragCombo(combo.toStdString());
    if (!parsed)
        return;
    const QString canonical = QString::fromStdString(gestures::formatDragCombo(*parsed));
    if (canonical == m_resizeCombo)
        return;
    if (m_altDrag && m_altResize && canonical == m_dragCombo)
        return;
    m_resizeCombo = canonical;
    remember(m_pendingResizeCombo, canonical);
    emit resizeComboChanged();
    emit saveRequested({{u"resizeCombo"_s, canonical}});
}

void GestureEditor::setCornerDelay(int ms)
{
    const int clamped = gestures::clampCornerDwell(ms);
    if (m_cornerDelay == clamped)
        return;
    m_cornerDelay = clamped;
    remember(m_pendingCornerDelay, QString::number(clamped));
    emit cornerDelayChanged();
    emit saveRequested({{u"cornerDelay"_s, clamped}});
}

// An answer to what was saved, or a change from elsewhere? `incoming` that is what this window
// has now, an older value it saved, or what the plugin said before, is not a change; anything else is.
bool GestureEditor::accept(QStringList& pending, QString& heard, const QString& incoming, const QString& current)
{
    if (incoming == heard)
        return false;
    heard = incoming;
    if (incoming == current) {
        if (const qsizetype at = pending.lastIndexOf(incoming); at >= 0)
            pending = pending.mid(at + 1);
        return false;
    }
    if (const qsizetype at = pending.indexOf(incoming); at >= 0) {
        pending = pending.mid(at + 1);
        return false;
    }
    pending.clear();
    return true;
}

void GestureEditor::applyState(const QJsonObject& state, bool first)
{
    if (state.contains(u"rules"_s)) {
        std::optional<gestures::RulesData> parsed = gestures::parseRulesData(state.value(u"rules"_s).toString().toStdString());
        std::vector<gestures::Rule> rules = parsed ? std::move(parsed->rules) : gestures::defaultRules();
        std::vector<gestures::AppGroup> groups = parsed ? std::move(parsed->groups) : std::vector<gestures::AppGroup> {};
        const QString incoming = QString::fromStdString(gestures::rulesJson(rules, groups));
        const QString current = QString::fromStdString(gestures::rulesJson(m_rules.saved(), m_groups));
        if (first) {
            m_pendingRules.clear();
            m_heardRules = incoming;
        }
        if (first || accept(m_pendingRules, m_heardRules, incoming, current)) {
            m_groups = std::move(groups);
            m_rules.setRules(std::move(rules));
            ++m_revision;
            emit revisionChanged();
            rebuildPrograms();
        }
    }
    if (state.contains(u"buttons"_s)) {
        const std::vector<gestures::MouseButton> parsed = gestures::parseTriggerButtons(state.value(u"buttons"_s).toString().toStdString());
        const QString incoming = QString::fromStdString(gestures::formatTriggerButtons(parsed));
        const QString current = QString::fromStdString(gestures::formatTriggerButtons(m_buttons));
        if (first) {
            m_pendingButtons.clear();
            m_heardButtons = incoming;
        }
        if (first || accept(m_pendingButtons, m_heardButtons, incoming, current)) {
            m_buttons = parsed;
            m_rules.setButtons(m_buttons);
            emit buttonsChanged();
        }
    }
    if (state.contains(u"exclude"_s)) {
        const QStringList incoming = toList(gestures::programList(wstr(state.value(u"exclude"_s).toString())));
        if (first) {
            m_pendingExclude.clear();
            m_heardExclude = incoming.join(u';');
        }
        if (first || accept(m_pendingExclude, m_heardExclude, incoming.join(u';'), m_excluded.join(u';'))) {
            m_excluded = incoming;
            emit excludedChanged();
        }
    }
    const auto flag = [&](const char* key, bool& value, QStringList& pending, QString& heard, void (GestureEditor::*changed)()) {
        const QString name = QString::fromLatin1(key);
        if (!state.value(name).isBool())
            return;
        const bool incoming = state.value(name).toBool();
        if (first) {
            pending.clear();
            heard = onOff(incoming);
        }
        if ((first || accept(pending, heard, onOff(incoming), onOff(value))) && value != incoming) {
            value = incoming;
            emit(this->*changed)();
        }
    };
    flag("trail", m_trail, m_pendingTrail, m_heardTrail, &GestureEditor::trailChanged);
    flag("hints", m_hints, m_pendingHints, m_heardHints, &GestureEditor::hintsChanged);
    flag("fullScreen", m_fullScreen, m_pendingFullScreen, m_heardFullScreen, &GestureEditor::fullScreenChanged);
    flag("bar", m_bar, m_pendingBar, m_heardBar, &GestureEditor::barChanged);
    flag("barOnly", m_barOnly, m_pendingBarOnly, m_heardBarOnly, &GestureEditor::barOnlyChanged);
    flag("paused", m_paused, m_pendingPaused, m_heardPaused, &GestureEditor::pausedChanged);
    flag("cornersInExcluded", m_cornersInExcluded, m_pendingCornersInExcluded, m_heardCornersInExcluded,
        &GestureEditor::cornersInExcludedChanged);
    flag("altDrag", m_altDrag, m_pendingAltDrag, m_heardAltDrag, &GestureEditor::altDragChanged);
    flag("altResize", m_altResize, m_pendingAltResize, m_heardAltResize, &GestureEditor::altResizeChanged);
    const auto comboSetting = [&](const char* key, gestures::DragCombo fallback, QString& value, QStringList& pending, QString& heard,
                                  void (GestureEditor::*changed)()) {
        const QString name = QString::fromLatin1(key);
        if (!state.contains(name))
            return;
        const QString incoming = QString::fromStdString(
            gestures::formatDragCombo(gestures::parseDragComboOr(state.value(name).toString().toStdString(), fallback)));
        if (first) {
            pending.clear();
            heard = incoming;
        }
        if ((first || accept(pending, heard, incoming, value)) && value != incoming) {
            value = incoming;
            emit(this->*changed)();
        }
    };
    comboSetting("dragCombo", gestures::kDefaultMoveCombo, m_dragCombo, m_pendingDragCombo, m_heardDragCombo, &GestureEditor::dragComboChanged);
    comboSetting("resizeCombo", gestures::kDefaultResizeCombo, m_resizeCombo, m_pendingResizeCombo, m_heardResizeCombo,
        &GestureEditor::resizeComboChanged);
    if (state.value(u"cornerDelay"_s).isDouble()) {
        const int incoming = gestures::clampCornerDwell(state.value(u"cornerDelay"_s).toInt(gestures::kDefaultCornerDwellMs));
        const QString text = QString::number(incoming);
        if (first) {
            m_pendingCornerDelay.clear();
            m_heardCornerDelay = text;
        }
        if ((first || accept(m_pendingCornerDelay, m_heardCornerDelay, text, QString::number(m_cornerDelay)))
            && m_cornerDelay != incoming) {
            m_cornerDelay = incoming;
            emit cornerDelayChanged();
        }
    }
    if (state.value(u"brightnessStep"_s).isDouble()) {
        const int incoming = std::clamp(state.value(u"brightnessStep"_s).toInt(5), 1, 25);
        const QString text = QString::number(incoming);
        if (first) {
            m_pendingBrightnessStep.clear();
            m_heardBrightnessStep = text;
        }
        if ((first || accept(m_pendingBrightnessStep, m_heardBrightnessStep, text, QString::number(m_brightnessStep)))
            && m_brightnessStep != incoming) {
            m_brightnessStep = incoming;
            emit brightnessStepChanged();
        }
    }
    // Only the plugin knows this one (nothing here saves it): taken as it comes.
    if (state.value(u"taken"_s).isArray()) {
        QStringList taken;
        for (const QJsonValue& on : state.value(u"taken"_s).toArray())
            taken << on.toString();
        if (taken != m_taken) {
            m_taken = taken;
            emit takenChanged();
        }
    }
}

void GestureEditor::useSample()
{
    std::vector<gestures::Rule> rules = gestures::defaultRules();
    const auto add = [&](const char* on, gestures::Action action, std::vector<std::wstring> apps = {}, gestures::Zone where = gestures::Zone::Anywhere,
                         std::string group = {}) {
        gestures::Rule rule;
        rule.on = on;
        rule.action = std::move(action);
        rule.apps = std::move(apps);
        rule.group = std::move(group);
        rule.where = where;
        rules.push_back(std::move(rule));
    };
    m_groups = {
        {.id = "browsers", .name = m_chinese ? L"浏览器" : L"Browsers",
            .apps = {L"chrome.exe", L"msedge.exe", L"centbrowser.exe"}},
    };
    add("UD", gestures::builtinAction(gestures::Builtin::Refresh), {}, gestures::Zone::Anywhere, "browsers");
    add("LR", gestures::builtinAction(gestures::Builtin::CloseTab), {}, gestures::Zone::Anywhere, "browsers");
    add("UD", gestures::keysAction(L"Ctrl+Shift+R"), {L"centbrowser.exe"});
    rules.back().name = m_chinese ? L"清空缓存并硬性加载" : L"Hard reload";
    add("L", gestures::keysAction(L"Ctrl+Z"), {L"photoshop.exe"});
    add("R", gestures::keysAction(L"Ctrl+Shift+Z"), {L"photoshop.exe"});
    add("DR", gestures::Action {}, {L"photoshop.exe"});
    add(gestures::kWheelUp.data(), gestures::keysAction(L"Ctrl+="), {L"photoshop.exe"});
    add("ctrl:wheel:up", gestures::keysAction(L"Ctrl+="));
    add("D+l", gestures::builtinAction(gestures::Builtin::ReopenTab));
    add("r:+l", gestures::builtinAction(gestures::Builtin::CloseTab));
    add("r:+k:Q", gestures::builtinAction(gestures::Builtin::CloseTab));
    add("x1:U", gestures::builtinAction(gestures::Builtin::NewTab));
    add("shift:L", gestures::builtinAction(gestures::Builtin::PrevTab));
    add("shift:R", gestures::builtinAction(gestures::Builtin::NextTab));
    add("9", gestures::openAction(L"shell:Downloads")); // a slant (GitHub #616)
    add("3", gestures::runAction(L"ipconfig /all"));
    add("7", gestures::builtinAction(gestures::Builtin::QrCode));
    add("1", gestures::builtinAction(gestures::Builtin::Screenshot));
    add("DRUL", gestures::builtinAction(gestures::Builtin::ReadText)); // a square
    add("DLUR", gestures::builtinAction(gestures::Builtin::PinPicture));
    add("ctrl:U", gestures::keysAction(L"Ctrl+Up"));
    rules.back().name = L"上移段落"; // its own words for the hint (GitHub #472)
    add("cw", gestures::builtinAction(gestures::Builtin::Shutdown), {}, gestures::Zone::BottomRight);
    add("corner:tl", gestures::builtinAction(gestures::Builtin::TaskView));
    add("corner:br", gestures::openAction(L"C:\\Windows\\System32\\notepad.exe"));
    add("edge:top", gestures::builtinAction(gestures::Builtin::Mute));
    add("edge:right", gestures::typeAction(L"Hello, world"));
    add("edgewheel:left:up", gestures::builtinAction(gestures::Builtin::VolumeUp));
    add("edgewheel:left:down", gestures::builtinAction(gestures::Builtin::VolumeDown));
    add("edgewheel:right:up", gestures::builtinAction(gestures::Builtin::BrightnessUp));
    add("edgewheel:right:down", gestures::builtinAction(gestures::Builtin::BrightnessDown));
    for (const auto& [keys, builtin] : {std::pair {L"Ctrl+Alt+T", gestures::Builtin::Translate}, std::pair {L"Ctrl+Alt+G", gestures::Builtin::WebSearch}}) {
        gestures::Rule rule;
        rule.on = gestures::keyTrigger(keys);
        rule.selection = true;
        rule.action = gestures::builtinAction(builtin);
        rules.push_back(std::move(rule));
    }
    for (gestures::Rule& rule : gestures::defaultBarRules())
        rules.push_back(std::move(rule));
    m_bar = true;
    emit barChanged();
    m_taken = {u"key:Ctrl+Alt+G"_s}; // as if another program held it
    emit takenChanged();
    m_buttons = {gestures::MouseButton::Right, gestures::MouseButton::X1};
    m_rules.setButtons(m_buttons);
    emit buttonsChanged();
    m_rules.setRules(std::move(rules));
    m_excluded = {u"mstsc.exe"_s, u"vmware.exe"_s};
    ++m_revision;
    emit excludedChanged();
    emit revisionChanged();
    rebuildPrograms();
}

void GestureEditor::rulesEdited()
{
    ++m_revision;
    emit revisionChanged();
    rebuildPrograms();
    m_saveLater.start();
}

void GestureEditor::saveRules()
{
    const QString json = QString::fromStdString(gestures::rulesJson(m_rules.saved(), m_groups));
    remember(m_pendingRules, json);
    emit saveRequested({{u"rules"_s, json}});
}

void GestureEditor::saveButtons()
{
    const QString text = QString::fromStdString(gestures::formatTriggerButtons(m_buttons));
    remember(m_pendingButtons, text);
    emit saveRequested({{u"buttons"_s, text}});
}

void GestureEditor::saveExcluded()
{
    const QString text = m_excluded.join(u';');
    remember(m_pendingExclude, text);
    emit saveRequested({{u"exclude"_s, text}});
}

void GestureEditor::rebuildPrograms()
{
    QStringList names;
    QList<int> counts;
    std::vector<int> groupCounts(m_groups.size(), 0);
    const std::vector<gestures::Rule> saved = m_rules.saved();
    const auto note = [&](const QString& name, int more) {
        const qsizetype at = names.indexOf(name);
        if (at < 0) {
            names << name;
            counts << more;
        } else {
            counts[at] += more;
        }
    };
    for (const gestures::Rule& rule : saved) {
        const gestures::TriggerKind kind = gestures::triggerKind(rule.on);
        if (kind != gestures::TriggerKind::Gesture && kind != gestures::TriggerKind::Wheel)
            continue;
        if (!rule.group.empty()) {
            for (std::size_t i = 0; i < m_groups.size(); ++i) {
                if (m_groups[i].id == rule.group) {
                    ++groupCounts[i];
                    break;
                }
            }
            continue;
        }
        for (const std::wstring& app : rule.apps)
            note(qstr(app), 1);
    }
    for (const QString& name : std::as_const(m_added))
        note(name, 0);

    QVariantList groupList;
    for (std::size_t i = 0; i < m_groups.size(); ++i) {
        const gestures::AppGroup& g = m_groups[i];
        const QString id = QString::fromStdString(g.id);
        groupList.append(QVariantMap {
            {u"id"_s, id},
            {u"scope"_s, QString(kGroupScopePrefix) + id},
            {u"name"_s, qstr(g.name)},
            {u"apps"_s, toList(g.apps)},
            {u"count"_s, groupCounts[i]},
        });
    }
    if (groupList != m_groupEntries) {
        m_groupEntries = groupList;
        emit groupsChanged();
    }

    QVariantList list;
    for (qsizetype i = 0; i < names.size(); ++i) {
        const std::wstring program = wstr(names[i]);
        QVariantList memberGroups;
        for (const gestures::AppGroup& g : m_groups) {
            if (gestures::listed(g.apps, program)) {
                const QString id = QString::fromStdString(g.id);
                memberGroups.append(QVariantMap {
                    {u"id"_s, id},
                    {u"scope"_s, QString(kGroupScopePrefix) + id},
                    {u"name"_s, qstr(g.name)},
                });
            }
        }
        list.append(QVariantMap {{u"name"_s, names[i]}, {u"count"_s, counts[i]}, {u"groupRefs"_s, memberGroups}});
    }
    if (list != m_programs) {
        m_programs = list;
        emit programsChanged();
    }
}

int GestureEditor::addOrFind(const QString& on, int where, bool selection, const QString& app)
{
    const auto& rules = m_rules.rules();
    int row = -1;
    for (std::size_t i = 0; i < rules.size(); ++i) {
        const gestures::Rule& r = rules[i];
        if (r.on == on.toStdString() && static_cast<int>(r.where) == where && r.selection == selection && matchesScope(r, app)) {
            row = static_cast<int>(i);
            break;
        }
    }
    const bool created = row < 0;
    if (created) {
        gestures::Rule rule;
        rule.on = on.toStdString();
        rule.where = static_cast<gestures::Zone>(where);
        rule.selection = selection;
        if (isGroupScope(app))
            rule.group = groupIdOf(app);
        else if (!app.isEmpty())
            rule.apps = {wstr(app)};
        row = m_rules.add(std::move(rule), true);
        rebuildPrograms();
    } else {
        m_rules.discardProvisional();
        // The one that was provisional may have been above: its row is looked up again.
        for (std::size_t i = 0; i < m_rules.rules().size(); ++i) {
            const gestures::Rule& r = m_rules.rules()[i];
            if (r.on == on.toStdString() && static_cast<int>(r.where) == where && r.selection == selection && matchesScope(r, app)) {
                row = static_cast<int>(i);
                break;
            }
        }
    }
    emit ruleFocused(row, created);
    return row;
}

void GestureEditor::discardProvisional()
{
    m_rules.discardProvisional();
    rebuildPrograms();
}

namespace {

std::optional<std::wstring> nameOf(const QVariant& name)
{
    return name.isValid() && !name.isNull() ? std::optional(wstr(name.toString())) : std::nullopt;
}

} // namespace

void GestureEditor::setAction(int row, const QString& kind, const QString& value, const QString& app, const QVariant& name)
{
    if (!app.isEmpty() && !isGroupScope(app))
        row = m_rules.isolate(row, wstr(app));
    m_rules.setAction(row, makeAction(kind, value), nameOf(name));
}

void GestureEditor::setName(int row, const QString& name, const QString& app)
{
    const auto& rules = m_rules.rules();
    if (row < 0 || row >= static_cast<int>(rules.size())
        || rules[static_cast<std::size_t>(row)].name == gestures::cleanName(wstr(name)))
        return; // not a copy of its own for the program over nothing
    if (!app.isEmpty() && !isGroupScope(app))
        row = m_rules.isolate(row, wstr(app));
    m_rules.setName(row, wstr(name));
}

void GestureEditor::setWhere(int row, int zone, const QString& app)
{
    if (!app.isEmpty() && !isGroupScope(app))
        row = m_rules.isolate(row, wstr(app));
    m_rules.setWhere(row, static_cast<gestures::Zone>(zone));
}

QVariantList GestureEditor::zoneChoices(int row) const
{
    QVariantList out;
    const auto& rules = m_rules.rules();
    if (row < 0 || row >= static_cast<int>(rules.size()))
        return out;
    static const char* const icons[] = {"ph:monitor", "ph:arrow-up-left", "ph:arrow-up-right", "ph:arrow-down-left", "ph:arrow-down-right"};
    for (const gestures::Zone zone : {gestures::Zone::Anywhere, gestures::Zone::TopLeft, gestures::Zone::TopRight,
             gestures::Zone::BottomLeft, gestures::Zone::BottomRight}) {
        gestures::Rule probe = rules[static_cast<std::size_t>(row)];
        if (probe.where == zone)
            continue;
        probe.where = zone;
        if (const int other = m_rules.find(probe); other >= 0 && other != row)
            continue;
        const QString text = zone == gestures::Zone::Anywhere ? Text::tr("任何位置")
                                                               : Text::tr("从%1开始画").arg(qstr(gestures::zoneTitle(zone, m_chinese)));
        out.append(QVariantMap {{u"text"_s, text}, {u"glyph"_s, QString::fromLatin1(icons[static_cast<int>(zone)])}, {u"zone"_s, static_cast<int>(zone)}});
    }
    return out;
}

void GestureEditor::setTriggerButton(int row, const QString& buttonId, const QString& app)
{
    const gestures::MouseButton btn = buttonId.isEmpty()
        ? gestures::MouseButton::Any
        : gestures::buttonById(buttonId.toStdString()).value_or(gestures::MouseButton::Any);
    if (!app.isEmpty() && !isGroupScope(app))
        row = m_rules.isolate(row, wstr(app));
    m_rules.setTriggerButton(row, btn);
}

QVariantList GestureEditor::buttonChoices(int row) const
{
    QVariantList out;
    const auto& rules = m_rules.rules();
    if (row < 0 || row >= static_cast<int>(rules.size()))
        return out;
    const auto parsed = gestures::parseGestureTrigger(rules[static_cast<std::size_t>(row)].on);
    if (!parsed)
        return out;
    const auto iconOf = [](gestures::MouseButton b) -> QString {
        switch (b) {
        case gestures::MouseButton::Right: return u"ph:mouse-right-click"_s;
        case gestures::MouseButton::Middle: return u"ph:mouse-middle-click"_s;
        case gestures::MouseButton::X1:
        case gestures::MouseButton::X2: return u"ph:mouse"_s;
        default: return u"ph:mouse-simple"_s;
        }
    };
    for (const gestures::MouseButton cand : {gestures::MouseButton::Any, gestures::MouseButton::Right,
             gestures::MouseButton::Middle, gestures::MouseButton::X1, gestures::MouseButton::X2}) {
        if (parsed->trigger == cand)
            continue;
        const std::string nextOn = gestures::formatGestureTrigger(cand, parsed->stroke, parsed->chord, parsed->modifiers, parsed->chordKey);
        if (nextOn.empty())
            continue;
        gestures::Rule probe = rules[static_cast<std::size_t>(row)];
        probe.on = nextOn;
        if (const int other = m_rules.find(probe); other >= 0 && other != row)
            continue;
        const QString text = cand == gestures::MouseButton::Any
            ? Text::tr("任意按键")
            : Text::tr("仅%1").arg(qstr(gestures::buttonTitle(cand, m_chinese)));
        out.append(QVariantMap {{u"text"_s, text}, {u"glyph"_s, iconOf(cand)}, {u"button"_s, QString::fromLatin1(gestures::buttonId(cand))}});
    }
    return out;
}

void GestureEditor::remove(int row, const QString& app)
{
    if (app.isEmpty() || isGroupScope(app))
        m_rules.removeAt(row);
    else
        m_rules.removeApp(row, wstr(app));
}

int GestureEditor::slotRow(const QString& on, const QString& app) const
{
    const auto& rules = m_rules.rules();
    for (std::size_t i = 0; i < rules.size(); ++i) {
        const gestures::Rule& r = rules[i];
        if (r.on == on.toStdString() && r.where == gestures::Zone::Anywhere && !r.selection && matchesScope(r, app))
            return static_cast<int>(i);
    }
    return -1;
}

QVariantMap GestureEditor::slot(const QString& on, const QString& app) const
{
    const int row = slotRow(on, app);
    if (row < 0)
        return {{u"has"_s, false}, {u"kind"_s, u"none"_s}, {u"title"_s, QString()}, {u"icon"_s, u"ph:plus"_s}, {u"note"_s, QString()},
            {u"id"_s, QString()}, {u"flags"_s, QString()}, {u"name"_s, QString()}};
    const QModelIndex index = m_rules.index(row);
    return {{u"has"_s, true}, {u"kind"_s, m_rules.data(index, RulesModel::KindRole)},
        {u"title"_s, m_rules.data(index, RulesModel::ActionTitleRole)}, {u"icon"_s, m_rules.data(index, RulesModel::ActionIconRole)},
        {u"note"_s, m_rules.data(index, RulesModel::ActionNoteRole)}, {u"id"_s, m_rules.data(index, RulesModel::ActionIdRole)},
        {u"flags"_s, m_rules.data(index, RulesModel::ActionFlagsRole)}, {u"name"_s, m_rules.data(index, RulesModel::NameRole)}};
}

void GestureEditor::setSlot(const QString& on, const QString& app, const QString& kind, const QString& value,
    const QVariant& name)
{
    const gestures::Action action = makeAction(kind, value);
    const auto parsedWheel = gestures::parseWheelTrigger(on.toStdString());
    const bool plainWheel = parsedWheel && parsedWheel->modifiers == 0;
    int row = slotRow(on, app);
    // A corner, an edge, or a modifier-wheel rule with nothing to do is not kept.
    if (action.kind == gestures::Action::Kind::Nothing && app.isEmpty() && !plainWheel) {
        if (row >= 0)
            m_rules.removeAt(row);
        return;
    }
    if (row >= 0) {
        if (!app.isEmpty() && !isGroupScope(app))
            row = m_rules.isolate(row, wstr(app));
        m_rules.setAction(row, action, nameOf(name));
        return;
    }
    gestures::Rule rule;
    rule.on = on.toStdString();
    if (isGroupScope(app))
        rule.group = groupIdOf(app);
    else if (!app.isEmpty())
        rule.apps = {wstr(app)};
    rule.action = action;
    if (const auto words = nameOf(name))
        rule.name = gestures::cleanName(*words);
    m_rules.add(std::move(rule), false);
}

void GestureEditor::setSlotName(const QString& on, const QString& app, const QString& name)
{
    if (const int row = slotRow(on, app); row >= 0)
        setName(row, name, app);
}

void GestureEditor::clearSlot(const QString& on, const QString& app)
{
    const int row = slotRow(on, app);
    if (row < 0)
        return;
    if (!app.isEmpty() && !isGroupScope(app))
        m_rules.removeApp(row, wstr(app));
    else
        m_rules.removeAt(row);
}

QVariantList GestureEditor::modifierWheelSlots(const QString& app) const
{
    QVariantList out;
    for (const gestures::Rule& r : m_rules.rules()) {
        if (r.where != gestures::Zone::Anywhere || r.selection)
            continue;
        if (!matchesScope(r, app))
            continue;
        const auto w = gestures::parseWheelTrigger(r.on);
        if (!w || w->modifiers == 0)
            continue;
        const QString keys = qstr(gestures::modifiersTitle(w->modifiers));
        const QString dir = w->up ? Text::tr("向上滚") : Text::tr("向下滚");
        const QString title = w->trigger == gestures::MouseButton::Any
            ? QString(u"%1 + %2"_s).arg(keys, dir)
            : QString(u"%1 + %2 + %3"_s).arg(keys, qstr(gestures::buttonTitle(w->trigger, m_chinese)), dir);
        out.append(QVariantMap {
            {u"trigger"_s, QString::fromStdString(r.on)},
            {u"title"_s, title},
        });
    }
    return out;
}

QString GestureEditor::wheelTrigger(bool ctrl, bool shift, bool alt, bool up) const
{
    const gestures::Modifiers mods = static_cast<gestures::Modifiers>(
        (ctrl ? gestures::kModCtrl : 0) | (shift ? gestures::kModShift : 0) | (alt ? gestures::kModAlt : 0));
    return QString::fromStdString(gestures::formatWheelTrigger(gestures::MouseButton::Any, up, mods));
}

QString GestureEditor::normalizeProgram(const QString& text) const
{
    const std::vector<std::wstring> list = gestures::programList(wstr(text));
    return list.empty() ? QString() : qstr(list.front());
}

QString GestureEditor::addProgram(const QString& name)
{
    const QString program = normalizeProgram(name);
    if (program.isEmpty())
        return {};
    bool known = m_added.contains(program);
    for (const QVariant& entry : std::as_const(m_programs))
        known = known || entry.toMap().value(u"name"_s).toString() == program;
    if (!known)
        m_added << program;
    rebuildPrograms();
    return program;
}

void GestureEditor::removeProgram(const QString& app)
{
    const std::wstring program = wstr(app);
    for (int row = static_cast<int>(m_rules.rules().size()) - 1; row >= 0; --row) {
        if (hasApp(m_rules.rules()[static_cast<std::size_t>(row)], program))
            m_rules.removeApp(row, program);
    }
    m_added.removeAll(app);
    rebuildPrograms();
}

QString GestureEditor::addGroup(const QString& name)
{
    const std::wstring cleaned = gestures::cleanName(wstr(name));
    if (cleaned.empty())
        return {};
    std::string id;
    for (int n = 1;; ++n) {
        std::string candidate = "g" + std::to_string(n);
        if (std::ranges::none_of(m_groups, [&](const gestures::AppGroup& g) { return g.id == candidate; })) {
            id = std::move(candidate);
            break;
        }
    }
    m_groups.push_back(gestures::AppGroup {.id = id, .name = cleaned, .apps = {}});
    rulesEdited();
    return QString(kGroupScopePrefix) + QString::fromStdString(id);
}

bool GestureEditor::renameGroup(const QString& id, const QString& name)
{
    const std::wstring cleaned = gestures::cleanName(wstr(name));
    if (cleaned.empty())
        return false;
    const std::string key = id.toStdString();
    const auto it = std::ranges::find_if(m_groups, [&](const gestures::AppGroup& g) { return g.id == key; });
    if (it == m_groups.end() || it->name == cleaned)
        return false;
    it->name = cleaned;
    rulesEdited();
    return true;
}

void GestureEditor::removeGroup(const QString& id)
{
    const std::string key = id.toStdString();
    const auto it = std::ranges::find_if(m_groups, [&](const gestures::AppGroup& g) { return g.id == key; });
    if (it == m_groups.end())
        return;
    m_rules.discardProvisional();
    for (int row = static_cast<int>(m_rules.rules().size()) - 1; row >= 0; --row) {
        if (m_rules.rules()[static_cast<std::size_t>(row)].group == key)
            m_rules.removeAt(row);
    }
    m_groups.erase(it);
    rulesEdited();
}

void GestureEditor::addAppToGroup(const QString& id, const QString& program)
{
    const std::string key = id.toStdString();
    const auto it = std::ranges::find_if(m_groups, [&](const gestures::AppGroup& g) { return g.id == key; });
    if (it == m_groups.end())
        return;
    bool changed = false;
    for (const std::wstring& app : gestures::programList(wstr(program))) {
        if (std::ranges::find(it->apps, app) == it->apps.end()) {
            it->apps.push_back(app);
            changed = true;
        }
    }
    if (changed)
        rulesEdited();
}

void GestureEditor::removeAppFromGroup(const QString& id, const QString& program)
{
    const std::string key = id.toStdString();
    const auto it = std::ranges::find_if(m_groups, [&](const gestures::AppGroup& g) { return g.id == key; });
    if (it == m_groups.end())
        return;
    if (std::erase(it->apps, wstr(program)) > 0)
        rulesEdited();
}

void GestureEditor::addExcluded(const QString& program)
{
    bool changed = false;
    for (const std::wstring& name : gestures::programList(wstr(program))) {
        const QString text = qstr(name);
        if (!m_excluded.contains(text)) {
            m_excluded << text;
            changed = true;
        }
    }
    if (!changed)
        return;
    emit excludedChanged();
    saveExcluded();
}

void GestureEditor::removeExcluded(const QString& program)
{
    if (m_excluded.removeAll(program) == 0)
        return;
    emit excludedChanged();
    saveExcluded();
}

void GestureEditor::restoreDefaults()
{
    std::vector<gestures::Rule> rules = gestures::defaultRules();
    if (m_bar) { // on, it has its usual buttons
        for (gestures::Rule& rule : gestures::defaultBarRules())
            rules.push_back(std::move(rule));
    }
    m_rules.setRules(std::move(rules));
    m_groups.clear();
    m_added.clear();
    ++m_revision;
    emit revisionChanged();
    rebuildPrograms();
    m_saveLater.stop();
    saveRules();
}

QStringList GestureEditor::visiblePrograms() const
{
    WindowPrograms found;
    found.own = ::GetCurrentProcessId();
    ::EnumWindows(&collectWindow, reinterpret_cast<LPARAM>(&found));
    found.names.sort();
    return found.names;
}

QString GestureEditor::browseFile(const QString& title)
{
    const HWND owner = m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    return ws::shell::pickFile(owner, title, {{Text::tr("所有文件"), u"*.*"_s}});
}

QString GestureEditor::browseFolder(const QString& title)
{
    const HWND owner = m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    return ws::shell::pickFolder(owner, title, QString());
}

QString GestureEditor::keyText(int key, int modifiers, quint32 scanCode) const
{
    Q_UNUSED(scanCode)
    const QString name = keyName(key, modifiers & Qt::ShiftModifier);
    if (name.isEmpty())
        return {};
    QStringList parts;
    if (modifiers & Qt::MetaModifier)
        parts << u"Win"_s;
    if (modifiers & Qt::ControlModifier)
        parts << u"Ctrl"_s;
    if (modifiers & Qt::AltModifier)
        parts << u"Alt"_s;
    if (modifiers & Qt::ShiftModifier)
        parts << u"Shift"_s;
    parts << name;
    const QString text = parts.join(u'+');
    return keysValid(text) ? text : QString();
}

bool GestureEditor::keysValid(const QString& text) const
{
    return gestures::keysAction(wstr(text)).kind == gestures::Action::Kind::Keys;
}

QString GestureEditor::addShortcut(const QString& keys)
{
    gestures::Rule rule;
    rule.on = gestures::keyTrigger(wstr(keys));
    if (rule.on.empty())
        return Text::tr("这个键不能用：同时按住 Ctrl、Alt 或 Win，或者用 F1–F24");
    rule.selection = true;
    if (const int row = m_rules.find(rule); row >= 0) {
        emit shortcutFocused(row);
        return {};
    }
    rule.action = gestures::builtinAction(gestures::Builtin::Translate);
    emit shortcutFocused(m_rules.add(std::move(rule), false));
    return {};
}

QString GestureEditor::setShortcut(int row, const QString& keys)
{
    const auto& rules = m_rules.rules();
    if (row < 0 || row >= static_cast<int>(rules.size()))
        return {};
    gestures::Rule probe = rules[static_cast<std::size_t>(row)];
    probe.on = gestures::keyTrigger(wstr(keys));
    if (probe.on.empty())
        return Text::tr("这个键不能用：同时按住 Ctrl、Alt 或 Win，或者用 F1–F24");
    if (const int other = m_rules.find(probe); other >= 0 && other != row)
        return Text::tr("%1 已经设过了").arg(keys);
    m_rules.setTrigger(row, probe.on);
    return {};
}

void GestureEditor::setRecording(bool recording)
{
    if (m_recording == recording)
        return;
    m_recording = recording;
    emit recordingRequested(recording);
}

} // namespace ws::gestureseditor

#include "moc_GestureEditor.cpp"
