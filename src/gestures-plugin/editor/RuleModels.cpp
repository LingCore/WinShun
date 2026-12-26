#include "RuleModels.h"

#include <QCoreApplication>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace ws::gestureseditor {

namespace {

struct Text {
    Q_DECLARE_TR_FUNCTIONS(GesturesEditor)
};

QString strokeWords(std::string_view stroke)
{
    if (stroke == gestures::kClockwise)
        return Text::tr("顺时针画圈");
    if (stroke == gestures::kCounterClockwise)
        return Text::tr("逆时针画圈");
    QStringList parts;
    for (const char c : stroke) {
        switch (c) {
        case 'L': parts << Text::tr("向左"); break;
        case 'R': parts << Text::tr("向右"); break;
        case 'U': parts << Text::tr("向上"); break;
        case 'D': parts << Text::tr("向下"); break;
        case '9': parts << Text::tr("向右上"); break; // one straight slanted stroke (#616)
        case '3': parts << Text::tr("向右下"); break;
        case '1': parts << Text::tr("向左下"); break;
        case '7': parts << Text::tr("向左上"); break;
        default: break;
        }
    }
    return parts.join(Text::tr("，再"));
}

QString gestureWords(const std::string& on, bool chinese)
{
    const auto parsed = gestures::parseGestureTrigger(on);
    if (!parsed)
        return strokeWords(on);
    const QString stroke = strokeWords(parsed->stroke);
    const QString trigger = parsed->trigger == gestures::MouseButton::Any ? QString() : qstr(gestures::buttonTitle(parsed->trigger, chinese));
    const QString chord = parsed->chord == gestures::MouseButton::Any ? QString() : qstr(gestures::buttonTitle(parsed->chord, chinese));
    const QString chordKey = QString::fromStdString(parsed->chordKey);
    const QString keys = qstr(gestures::modifiersTitle(parsed->modifiers)); // "Shift", "Ctrl+Alt"; empty for none
    if (parsed->stroke.empty() && !chordKey.isEmpty()) {
        if (!keys.isEmpty())
            return trigger.isEmpty() ? Text::tr("按住 %1 和手势键，再按 %2").arg(keys, chordKey)
                                     : Text::tr("按住 %1 和%2，再按 %3").arg(keys, trigger, chordKey);
        if (!trigger.isEmpty())
            return Text::tr("按住%1，再按 %2").arg(trigger, chordKey);
        return Text::tr("按住手势键，再按 %1").arg(chordKey);
    }
    if (parsed->stroke.empty() && !chord.isEmpty()) {
        if (!keys.isEmpty())
            return trigger.isEmpty() ? Text::tr("按住 %1 和手势键，再点%2").arg(keys, chord)
                                     : Text::tr("按住 %1 和%2，再点%3").arg(keys, trigger, chord);
        if (!trigger.isEmpty())
            return Text::tr("按住%1，再点%2").arg(trigger, chord);
        return Text::tr("按住手势键，再点%1").arg(chord);
    }
    QString body = stroke;
    if (!chord.isEmpty())
        body = Text::tr("%1，再点%2").arg(body, chord);
    else if (!chordKey.isEmpty())
        body = Text::tr("%1，再按 %2").arg(body, chordKey);
    if (!keys.isEmpty())
        return trigger.isEmpty() ? Text::tr("按住 %1，%2").arg(keys, body) : Text::tr("按住 %1 和%2，%3").arg(keys, trigger, body);
    if (!trigger.isEmpty())
        return Text::tr("按住%1，%2").arg(trigger, body);
    return body;
}

QString triggerScopeTitle(gestures::MouseButton button, bool chinese, bool disabled)
{
    if (button == gestures::MouseButton::Any)
        return Text::tr("任意按键");
    const QString label = Text::tr("仅%1").arg(qstr(gestures::buttonTitle(button, chinese)));
    return disabled ? Text::tr("%1（未启用）").arg(label) : label;
}

constexpr QLatin1StringView kGroupScopePrefix("group:");

bool hasApp(const gestures::Rule& rule, const std::wstring& app)
{
    return std::ranges::find(rule.apps, app) != rule.apps.end();
}

} // namespace

QString qstr(const std::wstring& text)
{
    return QString::fromStdWString(text);
}

std::wstring wstr(const QString& text)
{
    return text.toStdWString();
}

gestures::Action makeAction(const QString& kind, const QString& value)
{
    if (kind == u"builtin") {
        if (const auto builtin = gestures::builtinById(value.toStdString()))
            return gestures::builtinAction(*builtin);
        return {};
    }
    if (kind == u"keys")
        return gestures::keysAction(wstr(value));
    if (kind == u"open")
        return gestures::openAction(wstr(value));
    if (kind == u"type")
        return gestures::typeAction(wstr(value));
    if (const QStringList words = kind.split(u' '); words.first() == u"run")
        return gestures::runAction(wstr(value), words.contains(u"hidden"_s), words.contains(u"admin"_s));
    return {};
}

QString kindName(gestures::Action::Kind kind)
{
    switch (kind) {
    case gestures::Action::Kind::Nothing: return u"nothing"_s;
    case gestures::Action::Kind::Builtin: return u"builtin"_s;
    case gestures::Action::Kind::Keys: return u"keys"_s;
    case gestures::Action::Kind::Open: return u"open"_s;
    case gestures::Action::Kind::Type: return u"type"_s;
    case gestures::Action::Kind::Run: return u"run"_s;
    case gestures::Action::Kind::Invalid: return u"invalid"_s;
    }
    return u"nothing"_s;
}

QString actionIcon(const gestures::Action& action)
{
    switch (action.kind) {
    case gestures::Action::Kind::Nothing: return u"ph:prohibit"_s;
    case gestures::Action::Kind::Keys: return u"ph:keyboard"_s;
    case gestures::Action::Kind::Open:
        return gestures::placeFor(action.target) ? u"ph:folder-open"_s : u"ph:arrow-square-out"_s;
    case gestures::Action::Kind::Type: return u"ph:text-t"_s;
    case gestures::Action::Kind::Run: return u"ph:terminal-window"_s;
    case gestures::Action::Kind::Invalid: return u"ph:warning"_s;
    case gestures::Action::Kind::Builtin:
        switch (action.builtin) { // those of a category whose icon says little about them
        case gestures::Builtin::Screenshot: return u"ph:camera"_s;
        case gestures::Builtin::PinPicture: return u"ph:push-pin"_s;
        case gestures::Builtin::ReadText: return u"ph:scan"_s;
        // What is done with words: each its own, as on the selection bar.
        case gestures::Builtin::Copy: return u"ph:copy"_s;
        case gestures::Builtin::Cut: return u"ph:scissors"_s;
        case gestures::Builtin::Paste: return u"ph:clipboard"_s;
        case gestures::Builtin::Undo: return u"ph:arrow-counter-clockwise"_s;
        case gestures::Builtin::Redo: return u"ph:arrow-clockwise"_s;
        case gestures::Builtin::SelectAll: return u"ph:selection-all"_s;
        case gestures::Builtin::WebSearch: return u"ph:magnifying-glass"_s;
        case gestures::Builtin::FindInWinShun: return u"ph:file-magnifying-glass"_s;
        case gestures::Builtin::Translate: return u"ph:translate"_s;
        case gestures::Builtin::QrCode: return u"ph:qr-code"_s;
        case gestures::Builtin::ChineseAmount: return u"ph:currency-cny"_s;
        case gestures::Builtin::LeftClick: return u"ph:mouse-left-click"_s;
        case gestures::Builtin::RightClick: return u"ph:mouse-right-click"_s;
        case gestures::Builtin::MiddleClick: return u"ph:mouse-middle-click"_s;
        case gestures::Builtin::WheelUp:
        case gestures::Builtin::WheelDown:
        case gestures::Builtin::ScrollUp:
        case gestures::Builtin::ScrollDown: return u"ph:mouse-scroll"_s;
        default: break;
        }
        switch (gestures::info(action.builtin).category) {
        case gestures::Category::Page: return u"ph:globe"_s;
        case gestures::Category::Tabs: return u"ph:browsers"_s;
        case gestures::Category::Window: return u"ph:app-window"_s;
        case gestures::Category::Text: return u"ph:text-aa"_s;
        case gestures::Category::Mouse: return u"ph:mouse"_s;
        case gestures::Category::WinShun: return u"ph:magnifying-glass"_s;
        case gestures::Category::System: return u"ph:power"_s;
        }
    }
    return u"ph:prohibit"_s;
}

QString builtinNote(gestures::Builtin builtin)
{
    if (builtin == gestures::Builtin::WebSearch)
        return Text::tr("选中网址直接打开");
    if (gestures::takesSelection(builtin))
        return Text::tr("用选中的文字");
    if (gestures::asksFirst(builtin))
        return Text::tr("会先倒数 5 秒，可取消");
    if (builtin == gestures::Builtin::PinPicture)
        return Text::tr("把复制的图钉在屏幕上");
    if (builtin == gestures::Builtin::ReadText)
        return Text::tr("框一下就复制文字");
    if (gestures::info(builtin).category == gestures::Category::Mouse)
        return Text::tr("在起笔的地方");
    return {};
}

// ---- RulesModel ------------------------------------------------------------------------

RulesModel::RulesModel(QObject* parent)
    : QAbstractListModel(parent)
{
}

int RulesModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_rules.size());
}

QHash<int, QByteArray> RulesModel::roleNames() const
{
    return {
        {SourceRowRole, "sourceRow"}, {OnRole, "on"}, {ArrowsRole, "arrows"}, {KeysRole, "keys"}, {DescriptionRole, "description"},
        {WhereRole, "where"}, {WhereTitleRole, "whereTitle"},
        {TriggerButtonRole, "triggerButton"}, {TriggerButtonTitleRole, "triggerButtonTitle"}, {TriggerButtonDisabledRole, "triggerButtonDisabled"},
        {SelectionRole, "selection"}, {AppsRole, "apps"}, {GroupRole, "group"},
        {KindRole, "kind"}, {ActionTitleRole, "actionTitle"}, {ActionNoteRole, "actionNote"}, {ActionIconRole, "actionIcon"},
        {ActionIdRole, "actionId"}, {ActionFlagsRole, "actionFlags"}, {ProvisionalRole, "provisional"}, {NameRole, "name"},
    };
}

QVariant RulesModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(m_rules.size()))
        return {};
    const gestures::Rule& rule = m_rules[static_cast<std::size_t>(index.row())];
    const gestures::Action& action = rule.action;
    const bool key = gestures::triggerKind(rule.on) == gestures::TriggerKind::Key;
    const bool takesWords = gestures::needsWords(action);
    const gestures::MouseButton trigBtn = rule.triggerButton();
    const bool trigDisabled = trigBtn != gestures::MouseButton::Any && !gestures::hasTriggerButton(m_buttons, trigBtn);
    switch (role) {
    case SourceRowRole: return index.row();
    case OnRole: return QString::fromStdString(rule.on);
    case ArrowsRole: {
        if (key)
            return qstr(gestures::triggerTitle(rule.on, m_chinese));
        // The keys held go above it in the tile (KeysRole): long combinations stay legible.
        const auto g = gestures::parseGestureTrigger(shownOn(rule.on));
        return qstr(gestures::gestureBadge(
            g ? gestures::formatGestureTrigger(g->trigger, g->stroke, g->chord, 0, g->chordKey) : rule.on, m_chinese));
    }
    case KeysRole: return qstr(gestures::modifiersTitle(rule.modifiers()));
    case DescriptionRole:
        // A shortcut's section says it is for selected text: only one that is not says so.
        if (key)
            return rule.selection || takesWords ? QString() : Text::tr("不用选中文字");
        return gestureWords(shownOn(rule.on), m_chinese);
    case WhereRole: return static_cast<int>(rule.where);
    case WhereTitleRole:
        return rule.where == gestures::Zone::Anywhere ? Text::tr("任何位置")
                                                      : Text::tr("从%1开始画").arg(qstr(gestures::zoneTitle(rule.where, m_chinese)));
    case TriggerButtonRole: return QString::fromLatin1(gestures::buttonId(trigBtn));
    case TriggerButtonTitleRole: return triggerScopeTitle(trigBtn, m_chinese, trigDisabled);
    case TriggerButtonDisabledRole: return trigDisabled;
    case SelectionRole: return rule.selection;
    case AppsRole: {
        QStringList apps;
        for (const std::wstring& app : rule.apps)
            apps << qstr(app);
        return apps;
    }
    case GroupRole: return QString::fromStdString(rule.group);
    case KindRole: return kindName(action.kind);
    case ActionTitleRole: return qstr(gestures::actionTitle(action, m_chinese));
    case ActionNoteRole:
        if (takesWords)
            return key ? QString() : Text::tr("用选中的文字");
        if (action.kind == gestures::Action::Kind::Builtin) {
            // 在起笔的地方: a corner or a side of the screen has no such place.
            if (gestures::info(action.builtin).category == gestures::Category::Mouse
                && gestures::triggerKind(rule.on) != gestures::TriggerKind::Gesture && gestures::triggerKind(rule.on) != gestures::TriggerKind::Wheel)
                return QString();
            return builtinNote(action.builtin);
        }
        if (action.kind == gestures::Action::Kind::Run && (action.hidden || action.admin))
            return action.hidden && action.admin ? Text::tr("不显示窗口，管理员身份")
                : action.hidden                  ? Text::tr("不显示窗口")
                                                 : Text::tr("管理员身份");
        return QString();
    case ActionIconRole: return actionIcon(action);
    case ActionIdRole:
        return action.kind == gestures::Action::Kind::Builtin ? QString::fromLatin1(gestures::info(action.builtin).id)
            : action.kind == gestures::Action::Kind::Type     ? qstr(action.target)
                                                              : qstr(action.text);
    case ActionFlagsRole: {
        QStringList flags;
        if (action.hidden)
            flags << u"hidden"_s;
        if (action.admin)
            flags << u"admin"_s;
        return flags.join(u' ');
    }
    case ProvisionalRole: return index.row() == m_provisional;
    case NameRole: return qstr(rule.name);
    default: return {};
    }
}

std::vector<gestures::Rule> RulesModel::saved() const
{
    std::vector<gestures::Rule> out;
    for (std::size_t i = 0; i < m_rules.size(); ++i) {
        if (static_cast<int>(i) != m_provisional)
            out.push_back(m_rules[i]);
    }
    return out;
}

void RulesModel::setRules(std::vector<gestures::Rule> rules)
{
    beginResetModel();
    m_rules = std::move(rules);
    m_provisional = -1;
    endResetModel();
}

void RulesModel::setChinese(bool chinese)
{
    if (m_chinese == chinese)
        return;
    m_chinese = chinese;
    if (!m_rules.empty())
        emit dataChanged(index(0), index(static_cast<int>(m_rules.size()) - 1));
}

std::string RulesModel::shownOn(const std::string& on) const
{
    const auto g = gestures::parseGestureTrigger(on);
    const bool hasChord = g && (g->chord != gestures::MouseButton::Any || !g->chordKey.empty());
    if (!hasChord || g->trigger != gestures::MouseButton::Any || m_buttons.size() != 1
        || (g->chord != gestures::MouseButton::Any && m_buttons.front() == g->chord))
        return on;
    return gestures::formatGestureTrigger(m_buttons.front(), g->stroke, g->chord, g->modifiers, g->chordKey);
}

void RulesModel::setButtons(const std::vector<gestures::MouseButton>& buttons)
{
    if (m_buttons == buttons)
        return;
    m_buttons = buttons;
    if (!m_rules.empty())
        emit dataChanged(index(0), index(static_cast<int>(m_rules.size()) - 1));
}

int RulesModel::find(const gestures::Rule& probe) const
{
    for (std::size_t i = 0; i < m_rules.size(); ++i) {
        if (m_rules[i].sameCase(probe))
            return static_cast<int>(i);
    }
    return -1;
}

void RulesModel::move(int from, int to)
{
    const int count = static_cast<int>(m_rules.size());
    if (from < 0 || from >= count || to < 0 || to >= count || from == to)
        return;
    if (!beginMoveRows({}, from, from, {}, to > from ? to + 1 : to))
        return;
    gestures::Rule rule = std::move(m_rules[static_cast<std::size_t>(from)]);
    m_rules.erase(m_rules.begin() + from);
    m_rules.insert(m_rules.begin() + to, std::move(rule));
    if (m_provisional == from) // the row in progress goes with its rule
        m_provisional = to;
    else if (from < m_provisional && to >= m_provisional)
        --m_provisional;
    else if (from > m_provisional && m_provisional >= 0 && to <= m_provisional)
        ++m_provisional;
    endMoveRows();
    emit dataChanged(index(std::min(from, to)), index(std::max(from, to)), {SourceRowRole});
    emit edited();
}

int RulesModel::add(gestures::Rule rule, bool provisional)
{
    discardProvisional();
    const int row = static_cast<int>(m_rules.size());
    beginInsertRows({}, row, row);
    m_rules.push_back(std::move(rule));
    if (provisional)
        m_provisional = row;
    endInsertRows();
    if (!provisional)
        emit edited();
    return row;
}

void RulesModel::changed(int row)
{
    emit dataChanged(index(row), index(row));
}

void RulesModel::setAction(int row, const gestures::Action& action, const std::optional<std::wstring>& name)
{
    if (row < 0 || row >= static_cast<int>(m_rules.size()))
        return;
    gestures::Rule& rule = m_rules[static_cast<std::size_t>(row)];
    const bool wasProvisional = row == m_provisional;
    std::wstring words = name ? gestures::cleanName(*name) : rule.name;
    if (!wasProvisional && rule.action == action && rule.name == words)
        return;
    rule.action = action;
    rule.name = std::move(words);
    m_provisional = wasProvisional ? -1 : m_provisional;
    changed(row);
    emit edited();
}

void RulesModel::setName(int row, const std::wstring& name)
{
    if (row < 0 || row >= static_cast<int>(m_rules.size()))
        return;
    gestures::Rule& rule = m_rules[static_cast<std::size_t>(row)];
    std::wstring words = gestures::cleanName(name);
    if (rule.name == words)
        return;
    rule.name = std::move(words);
    changed(row);
    if (row != m_provisional)
        emit edited();
}

bool RulesModel::setWhere(int row, gestures::Zone zone)
{
    if (row < 0 || row >= static_cast<int>(m_rules.size()))
        return false;
    gestures::Rule probe = m_rules[static_cast<std::size_t>(row)];
    if (probe.where == zone)
        return true;
    probe.where = zone;
    if (const int other = find(probe); other >= 0 && other != row)
        return false;
    m_rules[static_cast<std::size_t>(row)].where = zone;
    changed(row);
    if (row != m_provisional)
        emit edited();
    return true;
}

bool RulesModel::setTriggerButton(int row, gestures::MouseButton button)
{
    if (row < 0 || row >= static_cast<int>(m_rules.size()))
        return false;
    gestures::Rule probe = m_rules[static_cast<std::size_t>(row)];
    const auto parsed = gestures::parseGestureTrigger(probe.on);
    if (!parsed)
        return false;
    if (parsed->trigger == button)
        return true;
    const std::string nextOn = gestures::formatGestureTrigger(button, parsed->stroke, parsed->chord, parsed->modifiers, parsed->chordKey);
    if (nextOn.empty())
        return false;
    probe.on = nextOn;
    if (const int other = find(probe); other >= 0 && other != row)
        return false;
    m_rules[static_cast<std::size_t>(row)].on = nextOn;
    changed(row);
    if (row != m_provisional)
        emit edited();
    return true;
}

void RulesModel::setTrigger(int row, const std::string& on)
{
    if (row < 0 || row >= static_cast<int>(m_rules.size()) || m_rules[static_cast<std::size_t>(row)].on == on)
        return;
    m_rules[static_cast<std::size_t>(row)].on = on;
    changed(row);
    if (row != m_provisional)
        emit edited();
}

void RulesModel::removeAt(int row)
{
    if (row < 0 || row >= static_cast<int>(m_rules.size()))
        return;
    const bool wasProvisional = row == m_provisional;
    beginRemoveRows({}, row, row);
    m_rules.erase(m_rules.begin() + row);
    if (wasProvisional)
        m_provisional = -1;
    else if (m_provisional > row)
        --m_provisional;
    endRemoveRows();
    refreshRowNumbers(row);
    if (!wasProvisional)
        emit edited();
}

// The rows from `first` on moved up or down by one: what a row's buttons hand
// to the editor (sourceRow) is its place in this list, and a view only asks
// again when told the role changed (官网 c9848640: after a delete, the rows
// below deleted the wrong rule, or nothing).
void RulesModel::refreshRowNumbers(int first)
{
    const int last = static_cast<int>(m_rules.size()) - 1;
    if (first <= last)
        emit dataChanged(index(first), index(last), {SourceRowRole});
}

void RulesModel::renumberBar()
{
    int number = 0;
    bool any = false;
    for (std::size_t i = 0; i < m_rules.size(); ++i) {
        if (!gestures::barNumber(m_rules[i].on))
            continue;
        const std::string on = gestures::barTrigger(++number);
        if (m_rules[i].on == on)
            continue;
        m_rules[i].on = on;
        changed(static_cast<int>(i));
        any = true;
    }
    if (any)
        emit edited();
}

int RulesModel::isolate(int row, const std::wstring& app)
{
    if (row < 0 || row >= static_cast<int>(m_rules.size()))
        return row;
    gestures::Rule& rule = m_rules[static_cast<std::size_t>(row)];
    if (rule.apps.size() < 2 || !hasApp(rule, app))
        return row;
    gestures::Rule one = rule;
    one.apps = {app};
    std::erase(rule.apps, app);
    beginInsertRows({}, row + 1, row + 1);
    m_rules.insert(m_rules.begin() + row + 1, std::move(one));
    if (m_provisional > row)
        ++m_provisional;
    endInsertRows();
    refreshRowNumbers(row + 2); // the rows after the new one moved down
    changed(row);
    return row + 1;
}

void RulesModel::removeApp(int row, const std::wstring& app)
{
    if (row < 0 || row >= static_cast<int>(m_rules.size()))
        return;
    gestures::Rule& rule = m_rules[static_cast<std::size_t>(row)];
    if (rule.apps.size() > 1 && hasApp(rule, app)) {
        std::erase(rule.apps, app);
        changed(row);
        emit edited();
        return;
    }
    removeAt(row);
}

void RulesModel::discardProvisional()
{
    if (m_provisional >= 0)
        removeAt(m_provisional);
}

// ---- RulesFilter -----------------------------------------------------------------------

RulesFilter::RulesFilter(QObject* parent)
    : QSortFilterProxyModel(parent)
{
}

void RulesFilter::setMode(int mode)
{
    if (m_mode == mode)
        return;
    beginFilterChange();
    m_mode = mode;
    endFilterChange(Direction::Rows);
    emit modeChanged();
}

void RulesFilter::setApp(const QString& app)
{
    if (m_app == app)
        return;
    beginFilterChange();
    m_app = app;
    endFilterChange(Direction::Rows);
    emit appChanged();
}

int RulesFilter::proxyRow(int sourceRow) const
{
    if (!sourceModel())
        return -1;
    return mapFromSource(sourceModel()->index(sourceRow, 0)).row();
}

bool RulesFilter::filterAcceptsRow(int sourceRow, const QModelIndex&) const
{
    const auto* model = qobject_cast<const RulesModel*>(sourceModel());
    if (!model || sourceRow < 0 || sourceRow >= static_cast<int>(model->rules().size()))
        return false;
    const gestures::Rule& rule = model->rules()[static_cast<std::size_t>(sourceRow)];
    const gestures::TriggerKind kind = gestures::triggerKind(rule.on);
    const bool global = rule.apps.empty() && rule.group.empty();
    if (m_mode == 3)
        return kind == gestures::TriggerKind::Key && global;
    if (m_mode == 4)
        return kind == gestures::TriggerKind::Bar;
    if (kind != gestures::TriggerKind::Gesture)
        return false;
    switch (m_mode) {
    case 0: return !rule.selection && global;
    case 1: return rule.selection && global;
    default:
        if (m_app.startsWith(kGroupScopePrefix))
            return rule.group == m_app.mid(kGroupScopePrefix.size()).toStdString();
        return !m_app.isEmpty() && rule.group.empty() && hasApp(rule, wstr(m_app));
    }
}

} // namespace ws::gestureseditor

#include "moc_RuleModels.cpp"
