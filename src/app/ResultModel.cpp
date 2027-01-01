#include "ResultModel.h"
#include "FolderSizes.h"
#include "LauncherParts.h"
#include "ResultColumns.h"

#include "AppCatalog.h"
#include "DisplayDiagnostics.h"
#include "Favorites.h"
#include "Elide.h"
#include "FileIndex.h"
#include "FileIconProvider.h"
#include "FuzzyMatch.h"
#include "KeyChord.h"
#include "Kana.h"
#include "MarkPlace.h"
#include "NameFold.h"
#include "ThumbnailProvider.h"
#include "PathText.h"
#include "Pinyin.h"
#include "Query.h"
#include "SwitchBackend.h"
#include "Switches.h"
#include "RunLine.h"
#include "SystemCatalog.h"
#include "TextUtil.h"
#include "WebShortcut.h"
#include "Wtf8.h"
#include "Details.h"
#include "platform/SiteIcons.h"
#include "platform/Shell.h"
#include "KeepAwakeText.h"

#include <QGuiApplication>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QLocale>
#include <QStyleHints>
#include <QTime>

#include <algorithm>
#include <optional>
#include <vector>

#include <windows.h>

using namespace Qt::StringLiterals;

namespace ws {

namespace {

using elide::highlighted;

QString parentFolder(const QString& path)
{
    const qsizetype slash = path.lastIndexOf(u'\\');
    if (slash < 0)
        return {};
    QString folder = path.left(slash);
    if (folder.endsWith(u':'))
        folder += u'\\';
    return folder;
}

void mergeRanges(QList<std::pair<qsizetype, qsizetype>>& ranges)
{
    if (ranges.size() <= 1)
        return;
    std::sort(ranges.begin(), ranges.end());
    QList<std::pair<qsizetype, qsizetype>> merged;
    merged.reserve(ranges.size());
    for (const auto& [start, length] : std::as_const(ranges)) {
        if (length <= 0)
            continue;
        if (!merged.isEmpty() && start <= merged.back().first + merged.back().second) {
            const qsizetype end = std::max(merged.back().first + merged.back().second, start + length);
            merged.back().second = end - merged.back().first;
        } else {
            merged.append({start, length});
        }
    }
    ranges = std::move(merged);
}

struct CompiledHighlightTerm {
    QString term;
    std::string foldedUtf8;
    std::size_t patChars = 0;
    pinyin::Matcher pinyinMatcher;
    bool explicitFuzzy = false;
    bool eligibleAutoFuzzy = false;
    bool canWordInitials = false;
    bool chinese = false;
};

std::vector<CompiledHighlightTerm> compileHighlightTerms(const QStringList& terms, const QStringList& fuzzyTerms, bool chinese)
{
    QStringList longestFirst = terms;
    std::ranges::stable_sort(longestFirst, std::ranges::greater {}, &QString::size);
    std::vector<CompiledHighlightTerm> out;
    out.reserve(static_cast<std::size_t>(longestFirst.size()));
    for (const QString& term : std::as_const(longestFirst)) {
        if (term.isEmpty())
            continue;
        std::string foldedUtf8 = text::foldAscii(wtf8::fromUtf16(wtf8::view(term)));
        const std::size_t patChars = fuzzy::codePointCount(foldedUtf8);
        pinyin::Matcher matcher(foldedUtf8);
        const bool explicitFuzzy = fuzzyTerms.contains(term, Qt::CaseInsensitive);
        const bool eligibleAutoFuzzy = fuzzy::isEligibleAutoTerm(foldedUtf8);
        const bool canWordInitials = term.size() >= 2 && term.size() <= 12;
        out.push_back(CompiledHighlightTerm {
            .term = term,
            .foldedUtf8 = std::move(foldedUtf8),
            .patChars = patChars,
            .pinyinMatcher = std::move(matcher),
            .explicitFuzzy = explicitFuzzy,
            .eligibleAutoFuzzy = eligibleAutoFuzzy,
            .canWordInitials = canWordInitials,
            .chinese = chinese && std::ranges::any_of(term, [](QChar c) { return pinyin::isHan(c.unicode()); }),
        });
    }
    return out;
}

bool passesAutoFuzzyCompiled(const QString& name, const CompiledHighlightTerm& c, std::string& utf8Name)
{
    if (!c.eligibleAutoFuzzy)
        return false;
    if (utf8Name.empty())
        utf8Name = wtf8::fromUtf16(wtf8::view(name));
    const auto score = fuzzy::matchScore(utf8Name, c.foldedUtf8);
    return score && fuzzy::passesAutoThreshold(*score, c.patChars);
}

// Where the terms are in a name: as they are, read as pinyin ("bg" for 报告),
// or as discrete FZF character positions when the row/term matched fuzzily
// (or via word initials such as "hsm" -> HiBit Startup Manager.exe). The
// longest first, so a short word does not take its place (placeToMark).
elide::Ranges compiledNameMatches(const QString& name, const std::vector<CompiledHighlightTerm>& terms,
    bool rowFuzzy = false, bool useFuzzy = true, bool allowInitials = false)
{
    elide::Ranges ranges;
    if (terms.empty() || name.isEmpty())
        return ranges;
    std::string utf8Name;
    const std::u16string_view nameView = wtf8::view(name);
    for (const CompiledHighlightTerm& c : terms) {
        const bool explicitFuzzy = useFuzzy && c.explicitFuzzy;
        const qsizetype i = placeToMark(name, c.term, ranges);
        if (i >= 0 && (explicitFuzzy || !kana::splits(name, i + c.term.size()))) {
            qsizetype end = i + c.term.size();
            while (end < name.size() && name[end].combiningClass() != 0)
                ++end;
            ranges.append({i, end - i});
            continue;
        }
        if (!explicitFuzzy) {
            if (useFuzzy) {
                if (const auto span = namefold::span(name, c.term, c.chinese)) {
                    ranges.append(*span);
                    continue;
                }
            }
            if (c.pinyinMatcher.valid()) {
                if (const auto span = c.pinyinMatcher.findUtf16(nameView)) {
                    ranges.append({static_cast<qsizetype>(span->start), static_cast<qsizetype>(span->length)});
                    continue;
                }
            }
            if (allowInitials && c.canWordInitials) {
                if (utf8Name.empty())
                    utf8Name = wtf8::fromUtf16(nameView);
                if (text::wordInitialsMatch(utf8Name, c.foldedUtf8)) {
                    ranges.append(fuzzy::highlightRanges(name, c.term));
                    continue;
                }
            }
            if (rowFuzzy && passesAutoFuzzyCompiled(name, c, utf8Name))
                ranges.append(fuzzy::highlightRanges(name, c.term));
            continue;
        }
        ranges.append(fuzzy::highlightRanges(name, c.term));
    }
    mergeRanges(ranges);
    return ranges;
}

// Whether a name has a term (see compiledNameMatches).
bool compiledNameHas(const QString& name, const CompiledHighlightTerm& c, bool rowFuzzy, std::string& utf8Name)
{
    const auto pos = name.indexOf(c.term, 0, Qt::CaseInsensitive);
    if (pos >= 0 && (c.explicitFuzzy || !kana::splits(name, pos + c.term.size())))
        return true;
    if (c.explicitFuzzy)
        return !fuzzy::highlightRanges(name, c.term).isEmpty();
    if (namefold::span(name, c.term, c.chinese))
        return true;
    if (c.pinyinMatcher.valid() && c.pinyinMatcher.findUtf16(wtf8::view(name)).has_value())
        return true;
    return rowFuzzy && passesAutoFuzzyCompiled(name, c, utf8Name);
}

// Where the terms a name lacks are in its folder, found there ("弯管机" in
// F:\模型\3轴弯管机模型): as they are, or as pinyin in a folder's name.
elide::Ranges compiledFolderMatches(
    const QString& name, const QString& folder, const std::vector<CompiledHighlightTerm>& terms, bool rowFuzzy = false)
{
    elide::Ranges ranges;
    if (terms.empty() || folder.isEmpty())
        return ranges;
    std::string utf8Name;
    const std::u16string_view all = wtf8::view(folder);
    for (const CompiledHighlightTerm& c : terms) {
        if (compiledNameHas(name, c, rowFuzzy, utf8Name))
            continue;
        bool found = false;
        for (qsizetype i = folder.indexOf(c.term, 0, Qt::CaseInsensitive); i >= 0;
            i = folder.indexOf(c.term, i + c.term.size(), Qt::CaseInsensitive)) {
            if (!c.explicitFuzzy && kana::splits(folder, i + c.term.size()))
                continue;
            ranges.append({i, c.term.size()});
            found = true;
        }
        if (found)
            continue;
        if (const auto span = namefold::span(folder, c.term, c.chinese)) {
            ranges.append(*span);
            continue;
        }
        if (!c.pinyinMatcher.valid())
            continue;
        for (qsizetype from = 0; from < folder.size();) {
            qsizetype to = folder.indexOf(u'\\', from);
            if (to < 0)
                to = folder.size();
            if (const auto span = c.pinyinMatcher.findUtf16(all.substr(from, to - from)))
                ranges.append({from + static_cast<qsizetype>(span->start), static_cast<qsizetype>(span->length)});
            from = to + 1;
        }
    }
    mergeRanges(ranges);
    return ranges;
}

QString formatYmdHm(std::uint32_t secs)
{
    if (knownTime(secs) == 0)
        return {};
    const std::uint64_t ticks = (static_cast<std::uint64_t>(secs) + 11'644'473'600ull) * 10'000'000ull;
    FILETIME ft {static_cast<DWORD>(ticks & 0xFFFF'FFFFu), static_cast<DWORD>(ticks >> 32)};
    SYSTEMTIME utc {};
    SYSTEMTIME local {};
    if (!::FileTimeToSystemTime(&ft, &utc) || !::SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local))
        return QDateTime::fromSecsSinceEpoch(secs).toLocalTime().toString(u"yyyy-MM-dd HH:mm"_s);
    char16_t buf[16];
    const auto put2 = [](char16_t* dst, unsigned v) noexcept {
        dst[0] = static_cast<char16_t>(u'0' + (v / 10) % 10);
        dst[1] = static_cast<char16_t>(u'0' + v % 10);
    };
    const unsigned y = local.wYear;
    buf[0] = static_cast<char16_t>(u'0' + (y / 1000) % 10);
    buf[1] = static_cast<char16_t>(u'0' + (y / 100) % 10);
    buf[2] = static_cast<char16_t>(u'0' + (y / 10) % 10);
    buf[3] = static_cast<char16_t>(u'0' + y % 10);
    buf[4] = u'-';
    put2(buf + 5, local.wMonth);
    buf[7] = u'-';
    put2(buf + 8, local.wDay);
    buf[10] = u' ';
    put2(buf + 11, local.wHour);
    buf[13] = u':';
    put2(buf + 14, local.wMinute);
    return QString(reinterpret_cast<const QChar*>(buf), 16);
}

// A web search's row reads 在 GitHub 中搜索“WinShun”; `words`: where they are in it.
QString webSearchTitle(const SearchResult& r, std::pair<qsizetype, qsizetype>* words = nullptr)
{
    const QString title = ResultModel::tr("在 %1 中搜索“%2”").arg(r.name, r.words);
    if (words)
        *words = {title.lastIndexOf(r.words), r.words.size()};
    return title;
}

// The second line of an app's row: the program it starts, or where it comes
// from. A place's: where in Windows it is, or a tool's command. A web
// shortcut's: the address it opens, and for its site the keyword.
QString appOrigin(const SearchResult& r)
{
    if (r.isWindow())
        return ResultModel::tr("切换到窗口 · %1").arg(r.target.isEmpty()
            ? ResultModel::tr("正在运行") : QFileInfo(r.target).completeBaseName());
    if (r.isSettings())
        return ResultModel::tr("外观、快捷键与插件");
    if (r.isPluginSettings())
        return ResultModel::tr("Win顺 设置 › 插件");
    if (r.isPlace() && !r.origin.isEmpty()) // a page or an option of Win顺's settings (GitHub #601): where it is
        return r.origin;
    if (r.isCommand() && keychord::isCommand(r.target)) // a shortcut to press: which one
        return ResultModel::tr("快捷键 · %1").arg(r.target.mid(keychord::kCommandPrefix.size()));
    if (runline::isPath(r.path)) {
        if (!r.workingDirectory.isEmpty()) {
            const QFileInfo dir(r.workingDirectory);
            const QString where = dir.fileName().isEmpty() ? r.workingDirectory : dir.fileName();
            return r.recent ? ResultModel::tr("在 %1 中运行 · 运行过").arg(where)
                            : ResultModel::tr("在 %1 中运行").arg(where);
        }
        return r.recent ? ResultModel::tr("运行过的命令") : ResultModel::tr("运行命令");
    }
    if (r.isCommand() && isWebAddress(r.target)) // a web favorite (添加网址)
        return ResultModel::tr("网址 · %1").arg(displayWebUrl(r.target));
    if (r.isCommand())
        return ResultModel::tr("自定义命令 · %1").arg(r.words.isEmpty() ? r.target : r.words);
    switch (r.app) {
    case AppKind::Web:
        if (r.suggestion)
            return ResultModel::tr("%1 的搜索建议").arg(r.name);
        if (r.keyword.isEmpty()) // an address typed out (Launcher::webAddressRow)
            return ResultModel::tr("打开网址 · %1").arg(displayWebUrl(r.target));
        return r.words.isEmpty() ? ResultModel::tr("%1 · 关键词 %2").arg(displayWebUrl(r.target), r.keyword)
                                 : displayWebUrl(r.target);
    case AppKind::Store:
        return ResultModel::tr("Microsoft Store 应用");
    case AppKind::System:
        return ResultModel::tr("Windows 系统应用");
    case AppKind::Package:
        return ResultModel::tr("MSIX 应用");
    case AppKind::Setting:
        return ResultModel::tr("Windows 设置");
    case AppKind::ControlPanel:
        return ResultModel::tr("控制面板");
    case AppKind::Security:
        return ResultModel::tr("Windows 安全中心");
    case AppKind::Tool:
        if (r.target == ws::kRestartElevatedCommand) // Win顺's own (GitHub #288): what Enter leads to, not the command
            return ResultModel::tr("Windows 会请你确认一次");
        if (r.target == ws::kClipboardCommand)
            return ResultModel::tr("复制过的文字、图片和文件");
        if (r.target == ws::kGuideCommand)
            return ResultModel::tr("能做什么、怎么做，点一下就试");
        if (r.target == ws::kEmptyRecycleBinCommand)
            return ResultModel::tr("永久删除回收站里的东西 · Windows 会先问一次");
        if (ws::isPowerCommand(r.target)) { // Win顺's own power/session actions (GitHub #428)
            const QStringView action = ws::powerCommandAction(r.target);
            if (action == u"shutdown")
                return ResultModel::tr("关闭电脑 · 需二次确认");
            if (action == u"restart")
                return ResultModel::tr("重新启动电脑 · 需二次确认");
            if (action == u"sleep")
                return ResultModel::tr("进入睡眠状态 · 需二次确认");
            if (action == u"hibernate")
                return ResultModel::tr("进入休眠状态 · 需二次确认");
            if (action == u"signout")
                return ResultModel::tr("退出当前 Windows 账户 · 需二次确认");
            if (action == u"lock")
                return ResultModel::tr("锁定当前 Windows 会话");
        }
        if (r.target.startsWith(u"https://")) // a page of Win顺's own (GitHub #254): where it leads
            return displayWebUrl(r.target);
        return describeCommand(r.target); // "diskmgmt.msc", the folder
    case AppKind::Plugin:
        return r.plugin ? r.plugin->subtitle : QString();
    default:
        return r.target.isEmpty() ? ResultModel::tr("Windows 系统应用") : r.target; // no file: Control Panel, Run, ...
    }
}

// What Switches knows of a row's switch; any other row, and one whose switch
// has no backend yet, is an ordinary place (Unsupported).
SwitchState stateOf(const Switches* switches, const SearchResult& r)
{
    if (switches && !r.switchId.isEmpty())
        return switches->state(r.switchId);
    SwitchState none;
    none.availability = SwitchState::Availability::Unsupported;
    return none;
}

// The second line of a switch's row. Keep awake with an end time counts the
// minutes left as of now, so that the row is right whenever it is drawn.
QString switchNote(const SwitchState& state)
{
    if (state.until.isValid() && state.on == SwitchState::Value::On)
        return KeepAwakeText::noteOf(state.until, QDateTime::currentDateTime());
    return state.note;
}

// "1 小时", "90 分钟", "1 小时 30 分钟".
QString durationText(int minutes)
{
    const int hours = minutes / 60;
    const int rest = minutes % 60;
    if (hours == 0)
        return ResultModel::tr("%n 分钟", nullptr, rest);
    if (rest == 0)
        return ResultModel::tr("%n 小时", nullptr, hours);
    return ResultModel::tr("%1 %2").arg(ResultModel::tr("%n 小时", nullptr, hours), ResultModel::tr("%n 分钟", nullptr, rest));
}

QString clockText(int minutesAfterMidnight)
{
    return QTime(minutesAfterMidnight / 60 % 24, minutesAfterMidnight % 60).toString(u"HH:mm"_s);
}

} // namespace

struct ResultModel::Cache {
    struct Row {
        bool nameReady = false;
        bool folderReady = false;
        elide::Ranges nameRanges;
        elide::Ranges folderRanges;
    };

    std::vector<CompiledHighlightTerm> terms;
    std::vector<Row> rows;

    const elide::Ranges& nameMatchesFor(int row, const SearchResult& r)
    {
        static const elide::Ranges kEmpty;
        if (terms.empty() || row < 0 || static_cast<std::size_t>(row) >= rows.size())
            return kEmpty;
        Row& slot = rows[static_cast<std::size_t>(row)];
        if (!slot.nameReady) {
            slot.nameRanges = compiledNameMatches(r.name, terms, r.fuzzy, true, true);
            slot.nameReady = true;
        }
        return slot.nameRanges;
    }

    const elide::Ranges& folderMatchesFor(int row, const SearchResult& r)
    {
        static const elide::Ranges kEmpty;
        if (terms.empty() || r.isApp() || r.line > 0 || row < 0 || static_cast<std::size_t>(row) >= rows.size())
            return kEmpty;
        Row& slot = rows[static_cast<std::size_t>(row)];
        if (!slot.folderReady) {
            slot.folderRanges = compiledFolderMatches(r.name, parentFolder(r.path), terms, r.fuzzy);
            slot.folderReady = true;
        }
        return slot.folderRanges;
    }
};

ResultModel::ResultModel(QObject* parent)
    : QAbstractListModel(parent)
    , m_cache(std::make_unique<Cache>())
{
    // Store apps' logos come in a light and a dark variant; sites' icons may sit on a plate.
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this] {
        if (!m_items.isEmpty())
            emit dataChanged(index(0), index(count() - 1), {IconRole});
    });
    // A site's icon arrived: its rows trade the browser's for it.
    connect(siteicons::notifier(), &siteicons::Notifier::fetched, this, [this](const QString& site) {
        for (int row = 0; row < count(); ++row) {
            const SearchResult* r = at(row);
            const bool shows = r
                && ((r->isWeb() && siteIconKey(r->icon) == site)
                    || (r->isCommand() && r->icon.isEmpty() && siteIconKey(r->target) == site)
                    || (r->plugin && r->plugin->icon.startsWith(u"site:") && siteIconKey(r->plugin->icon.mid(5)) == site));
            if (shows)
                emit dataChanged(index(row), index(row), {IconRole});
        }
    });
}

ResultModel::~ResultModel() = default;

void ResultModel::setFolderIndex(std::function<std::shared_ptr<FileIndex>()> index)
{
    m_folderSizes = std::make_unique<FolderSizes>(std::move(index));
    connect(m_folderSizes.get(), &FolderSizes::changed, this, [this](const QString& path) {
        for (int row = 0; row < count(); ++row)
            if (m_items[row].isDir && m_items[row].path == path)
                emit dataChanged(this->index(row), this->index(row), {SizeRole});
    });
}

void ResultModel::setFolderSizesEnabled(bool on)
{
    if (on == m_folderSizesEnabled) return;
    m_folderSizesEnabled = on;
    if (m_folderSizes) m_folderSizes->reset();
    if (count()) emit dataChanged(index(0), index(count() - 1), {SizeRole});
}

void ResultModel::setSwitches(Switches* switches)
{
    if (switches == m_switches)
        return;
    if (m_switches)
        disconnect(m_switches, nullptr, this, nullptr);
    m_switches = switches;
    // A switch changed (here, in another program, in Settings): its rows
    // are not new rows, only their switch and second line are.
    if (switches)
        connect(switches, &Switches::changed, this, &ResultModel::switchChanged);
    if (!m_items.isEmpty()) // read before this was set
        emit dataChanged(index(0), index(count() - 1), {SwitchOnRole, SwitchLevelRole, SwitchBusyRole, SwitchNoteRole,
            SwitchErrorRole, SwitchReadyRole, NameRole, NameHtmlRole, FolderRole});
}

void ResultModel::switchChanged(const QString& id)
{
    for (int row = 0; row < count(); ++row) {
        if (m_items[row].switchId == id)
            emit dataChanged(index(row), index(row),
                {SwitchOnRole, SwitchLevelRole, SwitchBusyRole, SwitchNoteRole, SwitchErrorRole, SwitchReadyRole,
                    NameRole, NameHtmlRole, FolderRole});
    }
}

int ResultModel::defaultRow() const
{
    if (const int start = startRow(); start >= 0)
        return start;
    for (int row = 0; row < count(); ++row) {
        if (!m_items[row].statusRow)
            return row;
    }
    return 0; // nothing else listed: the status row itself
}

int ResultModel::startRow() const
{
    if (m_startPath.isEmpty())
        return -1;
    for (int row = 0; row < count(); ++row) {
        if (!m_items[row].statusRow && pathtext::samePath(m_items[row].path, m_startPath))
            return row;
    }
    return -1;
}

QString ResultModel::switchWords(const SearchResult& row, const SwitchIntent& intent, bool title)
{
    using Kind = SwitchIntent::Kind;
    const QString& id = row.switchId;
    const QString& name = row.name;
    // A space between Chinese and a Latin name: "关闭 WLAN", "打开 WLAN 设置"
    // (simplified() takes the extra one out again where English has its own).
    const bool latin = !name.isEmpty() && name.front().script() == QChar::Script_Latin;
    const QString after = latin ? u' ' + name : name;  // after a Chinese verb
    const QString inside = latin ? after + u' ' : name; // between Chinese words
    switch (intent.kind) {
    case Kind::Toggle:
        return title ? name : tr("切换%1").arg(after).simplified();
    case Kind::On:
    case Kind::Off: {
        const bool on = intent.kind == Kind::On;
        if (id == u"theme")
            return title ? (on ? tr("设为深色") : tr("设为浅色")) : (on ? tr("切换到深色") : tr("切换到浅色"));
        if (id == u"hidden-files")
            return on ? tr("显示隐藏的文件") : tr("不显示隐藏的文件");
        if (id == u"file-extensions")
            return on ? tr("显示文件扩展名") : tr("隐藏文件扩展名");
        if (id == u"volume")
            return on ? tr("取消静音") : tr("静音");
        if (id == u"keep-awake")
            return on ? tr("保持唤醒") : tr("结束保持唤醒");
        return (on ? tr("打开%1").arg(after) : tr("关闭%1").arg(after)).simplified();
    }
    case Kind::SetLevel:
    case Kind::LevelOnly: { // a step down, as resolved: the level it reaches
        const int level = std::clamp(intent.value, 0, 100);
        return title ? tr("音量设为 %1%").arg(level) : tr("音量设为 %1").arg(level);
    }
    case Kind::StepLevel:
        return tr("音量 %1").arg(intent.value > 0 ? u"+"_s + QString::number(intent.value) : QString::number(intent.value));
    case Kind::AwakeFor:
        return title ? tr("保持唤醒 %1").arg(durationText(intent.value))
                     : tr("保持唤醒到 %1").arg(QTime::currentTime().addSecs(intent.value * 60).toString(u"HH:mm"_s));
    case Kind::AwakeUntil:
        return tr("保持唤醒到 %1").arg(clockText(intent.value));
    case Kind::OpenSettings:
        return tr("打开%1设置").arg(inside).simplified();
    }
    return name;
}

int ResultModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : count();
}

const SearchResult* ResultModel::at(int row) const
{
    return row >= 0 && row < m_items.size() ? &m_items[row] : nullptr;
}

int ResultModel::indexOf(const QString& path) const
{
    const auto it = std::find_if(m_items.cbegin(), m_items.cend(), [&](const SearchResult& r) { return r.path == path; });
    return it == m_items.cend() ? -1 : static_cast<int>(it - m_items.cbegin());
}

QString ResultModel::iconFor(const SearchResult& r)
{
    if (!r.isWeb() && !r.isApp())
        return r.isDir && !r.icon.isEmpty() ? FileIconProvider::folderIconUrl(r.icon)
                                            : FileIconProvider::iconUrl(r.path, r.isDir);
    const bool dark = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
    if (r.isWindow())
        return r.target.isEmpty() ? FileIconProvider::pluginIconUrl(QString(), u"glyph:U+E8A7"_s, dark)
                                  : FileIconProvider::iconUrl(r.target, false);
    if (r.isSettings())
        return FileIconProvider::pluginIconUrl(QString(), u"glyph:U+E713"_s, dark);
    if (r.isCommand())
        return FileIconProvider::commandIconUrl(r.target, r.workingDirectory, r.icon, dark);
    if (r.isWeb())
        return FileIconProvider::webIconUrl(r.icon.isEmpty() ? r.target : r.icon, dark);
    if (r.isPlugin())
        return FileIconProvider::pluginIconUrl(r.plugin->pluginId, r.plugin->icon, dark);
    if (r.isPlace() && r.icon.startsWith(u"app:")) // the logo of Settings, of Windows Security
        return FileIconProvider::appIconUrl(r.icon.mid(4), true, dark);
    if (r.isPlace())
        return FileIconProvider::placeIconUrl(r.icon, dark);
    if (!isAppLaunchPath(r.path)) // a portable program (#505): its file's
        return FileIconProvider::iconUrl(r.path, false);
    return FileIconProvider::appIconUrl(appIdOf(r.path), r.isPackagedApp(), dark);
}

const QDateTime& ResultModel::cachedNow() const
{
    const std::uint64_t tick = ::GetTickCount64();
    if (!m_cachedNow.isValid() || tick - m_cachedNowTick >= 1000) {
        m_cachedNow = QDateTime::currentDateTime();
        m_cachedNowTick = tick;
    }
    return m_cachedNow;
}

bool ResultModel::canReveal(const SearchResult& r)
{
    if (r.clipId > 0)
        return false; // Ctrl+Enter pins a screenshot.
    if (r.isPlugin())
        return r.plugin && r.plugin->actions.size() < 2 && !plugin::fileOf(r).isEmpty();
    return !r.isApp() || (!r.isWindow() && !r.isPlace() && !r.target.isEmpty());
}

QVariant ResultModel::data(const QModelIndex& index, int role) const
{
    const int row = index.row();
    const SearchResult* r = at(row);
    if (!r)
        return {};
    switch (role) {
    case NameRole:
        if (r->suggestion) // the words alone: five times 在 百度 中搜索“…” would hide them
            return r->words;
        if (const QString title = switchTitle(*r); !title.isEmpty())
            return title;
        return r->isWeb() && !r->words.isEmpty() ? webSearchTitle(*r) : r->name;
    case NameHtmlRole: {
        if (r->suggestion) // what was typed stands out in it, as in a file's name
            return highlighted(r->words, compiledNameMatches(r->words, m_cache->terms, false, false, false),
                m_highlightColor, elide::boldWeight(m_highlightWeight));
        if (const QString title = switchTitle(*r); !title.isEmpty())
            return highlighted(title, compiledNameMatches(title, m_cache->terms, false, false, false),
                m_highlightColor, elide::boldWeight(m_highlightWeight));
        if (r->isWeb() && !r->words.isEmpty()) { // the words stand out, whatever the query's terms
            std::pair<qsizetype, qsizetype> words;
            const QString title = webSearchTitle(*r, &words);
            return highlighted(title, {words}, m_highlightColor, elide::boldWeight(m_highlightWeight));
        }
        const elide::Ranges& cached = m_cache->nameMatchesFor(row, *r);
        // An app the one letter typed brought back (searchApps, GitHub
        // #292): the character that starts with it.
        if (cached.isEmpty() && r->isApp() && m_highlights.size() == 1 && m_highlights.front().size() == 1) {
            const char16_t letter = m_highlights.front().front().toLower().unicode();
            if (const auto span = letter < 0x80 ? pinyin::findInitialUtf16(wtf8::view(r->name), static_cast<char>(letter)) : std::nullopt)
                return highlighted(r->name, {{static_cast<qsizetype>(span->start), static_cast<qsizetype>(span->length)}},
                    m_highlightColor, elide::boldWeight(m_highlightWeight));
        }
        return highlighted(r->name, cached, m_highlightColor, elide::boldWeight(m_highlightWeight));
    }
    case NameMatchesRole: {
        QVariantList out;
        if (r->isApp()) // short names; a web search's title is its own
            return out;
        const elide::Ranges& ranges = m_cache->nameMatchesFor(row, *r);
        out.reserve(ranges.size() * 2);
        for (const auto& [start, length] : ranges)
            out << start << length;
        return out;
    }
    case FolderRole:
        if (!r->switchId.isEmpty()) { // why it failed, or what to know of it, else where it is
            const SwitchState state = stateOf(m_switches, *r);
            if (!state.error.isEmpty())
                return state.error;
            // "音量 30" while muted: Enter brings the sound back too, as the row says.
            if (state.ready() && state.on == SwitchState::Value::Off && m_switches
                && m_switches->resolve(r->switchId, r->intent).kind == SwitchIntent::Kind::SetLevel)
                return state.note.isEmpty() ? tr("已静音，会同时取消静音")
                                            : tr("%1 · 已静音，会同时取消静音").arg(state.note);
            if (const QString note = switchNote(state); !note.isEmpty())
                return note;
        }
        return r->isApp() ? appOrigin(*r) : parentFolder(r->path);
    case PathRole:
        return r->path;
    case WindowResultRole:
        return r->isWindow();
    case TrayResultRole:
        return r->inTray;
    case IsDirRole:
        return r->isDir;
    case IconRole:
        return iconFor(*r);
    case ThumbnailRole:
        if (!m_thumbnails && r->clipId <= 0)
            return QString();
        [[fallthrough]];
    case GalleryThumbnailRole:
        if (r->clipId > 0) // a screenshot (jt): its picture, whatever the option says
            return r->target.isEmpty() ? QString() : ThumbnailProvider::url(r->target, r->modified);
        // A plugin's row that opens a file (图片文字搜索's): that file's
        // picture, as its own row would show (GitHub #448). A mail asks
        // its plugin for what it shows; it keeps the plugin's icon.
        if (r->isPlugin() && !plugin::asksDetails(*r->plugin)) {
            const QString file = plugin::fileOf(*r);
            return file.isEmpty() || r->missing ? QString() : ThumbnailProvider::url(file, r->modified);
        }
        if (r->isApp() || r->isDir || r->offline || r->missing)
            return QString();
        return ThumbnailProvider::url(r->path, r->modified);
    case SnippetHtmlRole:
        if (r->snippet.isEmpty())
            return QString();
        return highlighted(r->snippet, r->snippetMatches, m_highlightColor, elide::boldWeight(m_highlightWeight));
    case LineRole:
        return r->line;
    case LocationRole:
        return location(*r);
    case RecentRole:
        return r->recent;
    case IsAppRole:
        return r->isApp();
    case PlaceRole:
        return r->isPlace();
    case WebRole:
        return r->isWeb();
    case SuggestionRole:
        return r->suggestion;
    case PackagedAppRole:
        return r->isPackagedApp();
    case ElevatableRole:
        return !r->missing && !r->offline && (r->isApp() ? r->elevatable
            : !r->isDir && shell::canRunAsAdministrator(r->path));
    case AdminRunRole:
        return r->runAsAdmin && !r->isCommand() && !r->missing && !r->offline; // a command's row keeps its keyword in view
    case RevealableRole:
        return canReveal(*r);
    case CopyableRole:
        return !r->isApp() || r->hasCopyableTarget() || !plugin::fileOf(*r).isEmpty();
    case SettingsActionRole:
        return r->isSettings() || (r->isPlace() && (r->target == ws::kRestartElevatedCommand || r->target == ws::kClipboardCommand
            || ws::comesWithSwitches(r->target)));
    case SelectedRole:
        return m_selected.contains(r->path);
    case ModifiedRole:
        return r->isApp() && !r->isPlugin() && r->clipId == 0 ? QString() : modifiedText(r->modified, cachedNow(), m_showModifiedTime);
    case ModifiedFullRole:
        return r->isApp() && !r->isPlugin() && r->clipId == 0 ? QString() : modifiedFullText(r->modified);
    case ModifiedDateRole:
        if (r->isApp() && !r->isPlugin() && r->clipId == 0)
            return QString();
        return formatYmdHm(r->modified);
    case SizeRole:
        return sizeCell(*r, true);
    case OfflineRole:
        return r->offline;
    case PluginRole:
        return r->isPlugin();
    case SourceRole:
        return resultSource(*r);
    case PartOfSpeechRole:
        return r->isPlugin() && r->plugin ? r->plugin->partOfSpeech : QString();
    case PresentationRole:
        return r->isPlugin() && r->plugin ? r->plugin->presentation : QString();
    case CreatedDateRole:
        return formatYmdHm(r->created);
    case TypeNameRole:
        return resultType(*r);
    case FolderNameRole:
        return resultFolderName(*r);
    case FavoriteRole:
        return r->favorite;
    case FavoriteKeywordRole:
        return r->favoriteKeyword;
    case FavoriteGroupRole:
        return r->favoriteGroup;
    case MissingRole:
        return r->missing;
    case OpenedRole:
        return !m_opened.isEmpty() && m_opened.contains(r->path.toLower());
    case EmptyRole: // an app's, a place's, a plugin's row has no size: never
        return r->isDir ? r->emptyFolder : r->size == 0 && !r->isApp();
    case FolderMatchesRole: {
        QVariantList out;
        if (r->isApp() || r->line > 0) // a content match has every term in the file
            return out;
        const elide::Ranges& ranges = m_cache->folderMatchesFor(row, *r);
        out.reserve(ranges.size() * 2);
        for (const auto& [start, length] : ranges)
            out << start << length;
        return out;
    }
    case SwitchIdRole:
        return r->switchId;
    case SwitchOnRole:
        return static_cast<int>(stateOf(m_switches, *r).on);
    case SwitchLevelRole:
        return static_cast<int>(stateOf(m_switches, *r).level);
    case SwitchBusyRole:
        return stateOf(m_switches, *r).busy;
    case SwitchNoteRole:
        return switchNote(stateOf(m_switches, *r));
    case SwitchErrorRole:
        return stateOf(m_switches, *r).error;
    case SwitchReadyRole: {
        const auto availability = stateOf(m_switches, *r).availability;
        return availability == SwitchState::Availability::Ready || availability == SwitchState::Availability::Unknown;
    }
    case StatusRowRole:
        return r->statusRow;
    case ElsewhereRole:
        return r->elsewhere;
    case PluginCopiesRole: {
        // Not a row that does something else and has nothing of its own to
        // copy (GitHub #113: 传's 接收 row offered to copy the word 接收).
        if (!r->isPlugin() || !r->plugin)
            return false;
        const PluginRow& p = *r->plugin;
        return !p.copy.isEmpty()
            || (p.valid && p.actions.isEmpty() && p.openKind == PluginRow::OpenKind::None && p.searchQuery.isEmpty() && p.setQuery.isEmpty());
    }
    case PluginFileRole:
        return !plugin::fileOf(*r).isEmpty();
    case FolderAwayRole:
        return r->isPlugin() && r->plugin ? r->plugin->subtitleAway : QString();
    case RenamableRole:
        return launcherparts::renamable(*r);
    case AliasableRole:
        return launcherparts::aliasable(*r);
    case PropertiesAvailableRole:
        return !launcherparts::propertiesPath(*r).isEmpty();
    default:
        return {};
    }
}

QString ResultModel::switchTitle(const SearchResult& r) const
{
    if (r.switchId.isEmpty())
        return {};
    // A switch without a backend yet is a place: its name, as ever.
    if (r.intent.kind != SwitchIntent::Kind::OpenSettings
        && stateOf(m_switches, r).availability == SwitchState::Availability::Unsupported)
        return {};
    const QString title = switchWords(r, r.intent, true);
    return title == r.name ? QString() : title;
}

QHash<int, QByteArray> ResultModel::roleNames() const
{
    return {
        {NameRole, "name"},
        {NameHtmlRole, "nameHtml"},
        {FolderRole, "folder"},
        {PathRole, "path"},
        {IsDirRole, "isDir"},
        {IconRole, "icon"},
        {ThumbnailRole, "thumbnail"},
        {GalleryThumbnailRole, "galleryThumbnail"},
        {SnippetHtmlRole, "snippetHtml"},
        {LineRole, "line"},
        {LocationRole, "location"},
        {RecentRole, "recent"},
        {IsAppRole, "isApp"},
        {PlaceRole, "place"},
        {WebRole, "web"},
        {SuggestionRole, "suggestion"},
        {PackagedAppRole, "packagedApp"},
        {ElevatableRole, "elevatable"},
        {AdminRunRole, "adminRun"},
        {RevealableRole, "revealable"},
        {CopyableRole, "copyable"},
        {SettingsActionRole, "settingsAction"},
        {SelectedRole, "selected"},
        {ModifiedRole, "modified"},
        {ModifiedFullRole, "modifiedFull"},
        {ModifiedDateRole, "modifiedDate"},
        {SizeRole, "size"},
        {CreatedDateRole, "createdDate"},
        {TypeNameRole, "typeName"},
        {FolderNameRole, "folderName"},
        {OfflineRole, "offline"},
        {PluginRole, "plugin"},
        {PluginFileRole, "pluginFile"},
        {SourceRole, "source"},
        {PartOfSpeechRole, "partOfSpeech"},
        {PresentationRole, "presentation"},
        {WindowResultRole, "windowResult"},
        {TrayResultRole, "trayResult"},
        {FavoriteRole, "favorite"},
        {FavoriteKeywordRole, "favoriteKeyword"},
        {FavoriteGroupRole, "favoriteGroup"},
        {MissingRole, "missing"},
        {EmptyRole, "empty"},
        {OpenedRole, "opened"},
        {FolderMatchesRole, "folderMatches"},
        {NameMatchesRole, "nameMatches"},
        {SwitchIdRole, "switchId"},
        {SwitchOnRole, "switchOn"},
        {SwitchLevelRole, "switchLevel"},
        {SwitchBusyRole, "switchBusy"},
        {SwitchNoteRole, "switchNote"},
        {SwitchErrorRole, "switchError"},
        {SwitchReadyRole, "switchReady"},
        {StatusRowRole, "statusRow"},
        {ElsewhereRole, "elsewhere"},
        {PluginCopiesRole, "pluginCopies"},
        {FolderAwayRole, "folderAway"},
        {RenamableRole, "renamable"},
        {AliasableRole, "aliasable"},
        {PropertiesAvailableRole, "propertiesAvailable"},
    };
}

QString ResultModel::sizeCell(const SearchResult& r, bool work) const
{
    // A folder's: as the sort by size found it (GitHub #701), else worked
    // out for the panel's rows.
    if (r.isDir && !r.offline && !r.missing) {
        if (r.size >= 0)
            return FolderSizes::estimateText(static_cast<std::uint64_t>(r.size));
        if (work && m_folderSizesEnabled && m_folderSizes)
            return m_folderSizes->text(r.path);
    }
    return (r.isApp() && !r.isPlugin()) || r.isDir || r.size < 0 ? QString() : sizeText(static_cast<std::uint64_t>(r.size));
}

qreal ResultModel::widestText(const QString& column, const QFont& font, int maxRows) const
{
    const QFontMetricsF metrics(font);
    const auto role = [&]() -> std::optional<int> {
        if (column == u"name")
            return NameRole;
        if (column == u"path")
            return FolderRole;
        if (column == u"modified")
            return ModifiedDateRole;
        if (column == u"created")
            return CreatedDateRole;
        if (column == u"type")
            return TypeNameRole;
        if (column == u"folder")
            return FolderNameRole;
        if (column == u"source")
            return SourceRole;
        return std::nullopt;
    }();
    constexpr qreal kLocationGap = 8; // PanelRow.qml: between a match's place ("第 3 行") and its line
    // The words found are drawn bold where the style's match weight is: wider than the same characters plain.
    QFont matched = font;
    matched.setBold(elide::boldWeight(m_highlightWeight));
    const QFontMetricsF strong(matched);
    const auto boldExtra = [&](const QString& text, auto&& ranges) {
        qreal extra = 0;
        for (const auto& [start, length] : ranges) {
            if (start >= 0 && length > 0 && start + length <= text.size()) {
                const QString part = text.mid(start, length);
                extra += std::max<qreal>(0, strong.horizontalAdvance(part) - metrics.horizontalAdvance(part));
            }
        }
        return extra;
    };
    qreal widest = 0;
    const int rows = std::min(count(), maxRows);
    for (int i = 0; i < rows; ++i) {
        const SearchResult* r = at(i);
        qreal width = 0;
        if (role) {
            const QModelIndex row = index(i);
            const QString text = data(row, *role).toString();
            width = metrics.horizontalAdvance(text);
            if (*role == NameRole && !r->isApp())
                width += boldExtra(text, m_cache->nameMatchesFor(i, *r));
            else if (*role == FolderRole)
                width += boldExtra(text, m_cache->folderMatchesFor(i, *r));
        } else if (column == u"size")
            width = metrics.horizontalAdvance(sizeCell(*r, false)); // folders not worked out yet are left out: nothing here starts that work
        else if (column == u"match") {
            const QString where = location(*r);
            width = metrics.horizontalAdvance(r->snippet) + boldExtra(r->snippet, r->snippetMatches)
                + (where.isEmpty() ? 0 : metrics.horizontalAdvance(where) + kLocationGap);
        }
        widest = std::max(widest, width);
    }
    return widest;
}

QString ResultModel::pathAt(int row) const
{
    const SearchResult* r = at(row);
    return r ? r->path : QString();
}

QStringList ResultModel::copyTexts() const
{
    constexpr int kRows = 64;
    QStringList texts;
    const int rows = std::min<int>(rowCount(), kRows);
    for (int i = 0; i < rows; ++i) {
        const SearchResult* r = at(i);
        const PluginRow* p = r && r->isPlugin() ? r->plugin.operator->() : nullptr;
        const bool copiesTitle = p && p->valid && p->openKind == PluginRow::OpenKind::None && p->searchQuery.isEmpty()
                                 && p->setQuery.isEmpty() && !p->copy.isEmpty();
        texts.push_back(copiesTitle ? r->name : QString());
    }
    return texts;
}

QString ResultModel::elidedHtml(
    const QString& text, const QVariantList& matches, qreal width, const QFont& font, const QColor& color, int weight)
{
    elide::Ranges ranges;
    if (!matches.isEmpty()) {
        ranges.reserve(matches.size() / 2);
        for (qsizetype i = 0; i + 1 < matches.size(); i += 2) {
            const qsizetype start = matches[i].toLongLong();
            const qsizetype length = matches[i + 1].toLongLong();
            if (start >= 0 && length > 0 && start + length <= text.size())
                ranges.append({start, length});
        }
    }
    if (!ranges.isEmpty())
        diagnostics::watchHighlightFont(font); // GitHub #70: the highlights drawn as other characters
    return elide::shortenedHtml(text, std::move(ranges), width, font, color, elide::boldWeight(weight));
}

QString ResultModel::highlightedHtml(const QString& text, const QVariantList& matches, const QColor& color, int weight)
{
    elide::Ranges ranges;
    if (!matches.isEmpty()) {
        ranges.reserve(matches.size() / 2);
        for (qsizetype i = 0; i + 1 < matches.size(); i += 2) {
            const qsizetype start = matches[i].toLongLong();
            const qsizetype length = matches[i + 1].toLongLong();
            if (start >= 0 && length > 0 && start + length <= text.size())
                ranges.append({start, length});
        }
    }
    return elide::highlighted(text, std::move(ranges), color, elide::boldWeight(weight));
}

void ResultModel::assign(SearchResults items, QStringList highlights, QStringList fuzzyHighlights, bool matchChineseVariants)
{
    if (m_folderSizes && !m_sizesKept) m_folderSizes->reset();
    m_cachedNow = QDateTime::currentDateTime();
    m_cachedNowTick = ::GetTickCount64();
    const int oldCount = count();
    const int newCount = static_cast<int>(items.size());
    const int common = std::min(oldCount, newCount);

    const bool highlightsChanged = highlights != m_highlights || fuzzyHighlights != m_fuzzyHighlights
        || m_matchChineseVariants != matchChineseVariants;
    if (highlightsChanged) {
        m_highlights = std::move(highlights);
        m_fuzzyHighlights = std::move(fuzzyHighlights);
        m_matchChineseVariants = matchChineseVariants;
        m_cache->terms = compileHighlightTerms(m_highlights, m_fuzzyHighlights, m_matchChineseVariants);
    }

    // Rows present before and after: overwrite only those whose item changed.
    // Rows whose item stayed identical only emit the roles that depend on the
    // new highlights (or folder sizes), keeping the remaining ~46 delegate
    // bindings untouched while typing.
    std::vector<std::uint8_t> itemChanged(static_cast<std::size_t>(common), 0);
    bool anyItemChanged = false;
    for (int i = 0; i < common; ++i) {
        if (m_items[i] == items[i]) {
            if (highlightsChanged) {
                m_cache->rows[static_cast<std::size_t>(i)].nameReady = false;
                m_cache->rows[static_cast<std::size_t>(i)].folderReady = false;
            }
            continue;
        }
        m_items[i] = std::move(items[i]);
        m_cache->rows[static_cast<std::size_t>(i)] = {};
        itemChanged[static_cast<std::size_t>(i)] = 1;
        anyItemChanged = true;
    }
    if (anyItemChanged) {
        for (int i = 0; i < common;) {
            if (!itemChanged[static_cast<std::size_t>(i)]) {
                ++i;
                continue;
            }
            int end = i;
            while (end + 1 < common && itemChanged[static_cast<std::size_t>(end + 1)])
                ++end;
            emit dataChanged(index(i), index(end));
            i = end + 1;
        }
    }
    if (common > 0 && (highlightsChanged || m_folderSizesEnabled)) {
        QList<int> roles;
        if (highlightsChanged)
            roles = {NameHtmlRole, NameMatchesRole, FolderMatchesRole};
        if (m_folderSizesEnabled)
            roles.append(SizeRole);
        for (int i = 0; i < common;) {
            if (itemChanged[static_cast<std::size_t>(i)]) {
                ++i;
                continue;
            }
            int end = i;
            while (end + 1 < common && !itemChanged[static_cast<std::size_t>(end + 1)])
                ++end;
            emit dataChanged(index(i), index(end), roles);
            i = end + 1;
        }
    }

    if (newCount > oldCount) {
        beginInsertRows({}, oldCount, newCount - 1);
        for (int i = oldCount; i < newCount; ++i)
            m_items.append(std::move(items[i]));
        m_cache->rows.resize(static_cast<std::size_t>(newCount));
        endInsertRows();
    } else if (newCount < oldCount) {
        beginRemoveRows({}, newCount, oldCount - 1);
        m_items.resize(newCount);
        m_cache->rows.resize(static_cast<std::size_t>(newCount));
        endRemoveRows();
    }
    if (newCount != oldCount)
        emit countChanged();
    keepSelectionInList();
    findElsewhere();
}

bool ResultModel::setInTray(const QSet<QString>& paths)
{
    bool changed = false;
    for (int i = 0; i < count(); ++i) {
        SearchResult& r = m_items[i];
        if (!r.isProgram())
            continue;
        const bool want = !r.missing && !r.runAsAdmin && paths.contains(r.path);
        if (r.inTray == want)
            continue;
        r.inTray = want;
        emit dataChanged(index(i), index(i), {TrayResultRole});
        changed = true;
    }
    return changed;
}

void ResultModel::update(int row, const SearchResult& item)
{
    if (row < 0 || row >= count() || m_items[row] == item)
        return;
    m_items[row] = item;
    m_cache->rows[static_cast<std::size_t>(row)] = {};
    emit dataChanged(index(row), index(row));
    findElsewhere();
}

void ResultModel::append(const SearchResults& items)
{
    if (items.isEmpty())
        return;
    beginInsertRows({}, count(), count() + static_cast<int>(items.size()) - 1);
    m_items.append(items);
    m_cache->rows.resize(static_cast<std::size_t>(m_items.size()));
    endInsertRows();
    emit countChanged();
    findElsewhere();
}

void ResultModel::insert(int row, const SearchResult& item)
{
    row = std::clamp(row, 0, count());
    beginInsertRows({}, row, row);
    m_items.insert(row, item);
    m_cache->rows.insert(m_cache->rows.begin() + row, Cache::Row {});
    endInsertRows();
    emit countChanged();
    findElsewhere();
}

bool ResultModel::remove(const QString& path)
{
    const int row = indexOf(path);
    if (row < 0)
        return false;
    beginRemoveRows({}, row, row);
    m_items.removeAt(row);
    m_cache->rows.erase(m_cache->rows.begin() + row);
    endRemoveRows();
    emit countChanged();
    keepSelectionInList();
    findElsewhere();
    return true;
}

void ResultModel::removeRange(int row, int rows)
{
    rows = std::min(rows, count() - row);
    if (row < 0 || rows <= 0)
        return;
    beginRemoveRows({}, row, row + rows - 1);
    m_items.remove(row, rows);
    m_cache->rows.erase(m_cache->rows.begin() + row, m_cache->rows.begin() + row + rows);
    endRemoveRows();
    emit countChanged();
    keepSelectionInList();
    findElsewhere();
}

// The rows not in the folder typed in come last (SearchEngine::Request::
// currentFolder): the first of them is where they start. A few hundred rows
// at most, looked through after each change.
void ResultModel::findElsewhere()
{
    const SearchResults& items = std::as_const(m_items);
    const auto it = std::ranges::find_if(items, [](const SearchResult& r) { return r.elsewhere; });
    const int row = it == items.cend() ? -1 : static_cast<int>(it - items.cbegin());
    if (row == m_elsewhereRow)
        return;
    m_elsewhereRow = row;
    emit elsewhereRowChanged();
}

int ResultModel::removeAll(const QSet<QString>& paths)
{
    int removed = 0;
    // From the end, one run of adjacent rows at a time.
    for (int row = count() - 1; row >= 0;) {
        if (!paths.contains(m_items[row].path)) {
            --row;
            continue;
        }
        int start = row;
        while (start > 0 && paths.contains(m_items[start - 1].path))
            --start;
        beginRemoveRows({}, start, row);
        m_items.remove(start, row - start + 1);
        m_cache->rows.erase(m_cache->rows.begin() + start, m_cache->rows.begin() + row + 1);
        endRemoveRows();
        removed += row - start + 1;
        row = start - 1;
    }
    if (removed > 0) {
        emit countChanged();
        keepSelectionInList();
        findElsewhere();
    }
    return removed;
}

void ResultModel::clear()
{
    assign({}, {});
}

void ResultModel::retranslate()
{
    if (!m_items.isEmpty()) // a web search's title and a content match's place ("第 2 页") too
        emit dataChanged(index(0), index(count() - 1),
            {FolderRole, NameRole, NameHtmlRole, LocationRole, ModifiedRole, ModifiedFullRole});
}

// Briefly, as a mail list dates its mail: the time today and yesterday, the
// day of the week within the last week, the day this year, else the date.
void ResultModel::setShowModifiedTime(bool on)
{
    if (m_showModifiedTime == on)
        return;
    m_showModifiedTime = on;
    if (count() > 0)
        emit dataChanged(index(0), index(count() - 1), {ModifiedRole});
}

QString ResultModel::modifiedText(std::uint32_t modified, const QDateTime& now, bool withTime)
{
    if (knownTime(modified) == 0)
        return {}; // 1970-01-01 and the like: not a time anyone wrote it
    const QLocale locale;
    const QDateTime when = QDateTime::fromSecsSinceEpoch(modified).toLocalTime();
    const QDate day = when.date();
    const qint64 daysAgo = day.daysTo(now.date());
    if (daysAgo < 0)
        return locale.toString(when, QLocale::ShortFormat); // ahead of the clock: no guessing
    if (daysAgo < 7) {
        const QString time = locale.toString(when.time(), QLocale::ShortFormat);
        if (daysAgo == 0)
            return tr("今天 %1").arg(time);
        if (daysAgo == 1)
            return tr("昨天 %1").arg(time);
        return locale.dayName(day.dayOfWeek(), QLocale::ShortFormat) + u' ' + time;
    }
    const QString time = withTime ? u' ' + locale.toString(when.time(), QLocale::ShortFormat) : QString();
    //: A date this year, as QLocale::toString formats it: "Oct 3"
    if (day.year() == now.date().year())
        return locale.toString(day, tr("M月d日")) + time;
    //: An earlier date, as QLocale::toString formats it: "Mar 5, 2024"
    return locale.toString(day, tr("yyyy年M月d日")) + time;
}

QString ResultModel::modifiedFullText(std::uint32_t modified)
{
    if (knownTime(modified) == 0)
        return {};
    const QDateTime when = QDateTime::fromSecsSinceEpoch(modified).toLocalTime();
    //: When a file was last written, in full, as QLocale::toString formats it: "Oct 3, 2026, 14:32"
    return tr("修改于 %1").arg(QLocale().toString(when, tr("yyyy年M月d日 HH:mm")));
}

QString ResultModel::location(const SearchResult& r)
{
    using Where = SearchResult::Where;
    switch (r.where) {
    case Where::Line:
        return r.line > 0 ? tr("第 %1 行").arg(r.line) : QString();
    case Where::Document:
        return {};
    case Where::Page:
        return tr("第 %1 页").arg(r.placeNumber);
    case Where::Slide:
        return tr("第 %1 张幻灯片").arg(r.placeNumber);
    case Where::Row: {
        constexpr qsizetype kSheetChars = 12; // a long sheet name would squeeze the snippet
        const QString sheet = r.sheet.size() > kSheetChars ? r.sheet.left(kSheetChars - 1) + u'…' : r.sheet;
        return sheet.isEmpty() ? tr("第 %1 行").arg(r.placeNumber) : tr("%1 第 %2 行").arg(sheet).arg(r.placeNumber);
    }
    }
    return {};
}

bool ResultModel::isSelected(int row) const
{
    const SearchResult* r = at(row);
    return r && m_selected.contains(r->path);
}

void ResultModel::markOpened(const QString& path)
{
    const QString key = path.toLower();
    if (key.isEmpty() || m_opened.contains(key))
        return;
    m_opened.insert(key);
    for (int row = 0; row < count(); ++row) { // a content search lists a file once a line
        if (m_items[row].path.compare(path, Qt::CaseInsensitive) == 0)
            emit dataChanged(index(row), index(row), {OpenedRole});
    }
}

void ResultModel::clearOpened()
{
    if (m_opened.isEmpty())
        return;
    const QSet<QString> were = std::exchange(m_opened, {});
    for (int row = 0; row < count(); ++row) {
        if (were.contains(m_items[row].path.toLower()))
            emit dataChanged(index(row), index(row), {OpenedRole});
    }
}

void ResultModel::setSelection(QSet<QString> paths)
{
    QSet<QString> inList;
    for (const SearchResult& r : std::as_const(m_items)) {
        if (paths.contains(r.path))
            inList.insert(r.path);
    }
    if (inList == m_selected)
        return;
    std::swap(m_selected, inList); // inList: the old selection now
    for (int row = 0; row < count(); ++row) {
        const QString& path = m_items[row].path;
        if (m_selected.contains(path) != inList.contains(path))
            emit dataChanged(index(row), index(row), {SelectedRole});
    }
    emit selectionChanged();
}

SearchResults ResultModel::selection() const
{
    SearchResults items;
    QSet<QString> seen;
    for (const SearchResult& r : m_items) {
        if (m_selected.contains(r.path) && !seen.contains(r.path)) {
            seen.insert(r.path);
            items.append(r);
        }
    }
    return items;
}

void ResultModel::keepSelectionInList()
{
    if (m_selected.isEmpty())
        return;
    QSet<QString> inList;
    for (const SearchResult& r : std::as_const(m_items)) {
        if (m_selected.contains(r.path))
            inList.insert(r.path);
    }
    if (inList.size() == m_selected.size())
        return;
    m_selected = std::move(inList); // rows that went away need no dataChanged
    emit selectionChanged();
}

void ResultModel::setHighlightColor(const QColor& color)
{
    if (color == m_highlightColor)
        return;
    m_highlightColor = color;
    emit highlightColorChanged();
    if (!m_items.isEmpty()) // a web search's title too, and where content matches are
        emit dataChanged(index(0), index(count() - 1), {NameHtmlRole, SnippetHtmlRole});
}

void ResultModel::setHighlightWeight(int weight)
{
    if (weight == m_highlightWeight)
        return;
    m_highlightWeight = weight;
    emit highlightColorChanged();
    if (!m_items.isEmpty())
        emit dataChanged(index(0), index(count() - 1), {NameHtmlRole, SnippetHtmlRole});
}

void ResultModel::setThumbnails(bool on)
{
    if (on == m_thumbnails)
        return;
    m_thumbnails = on;
    if (!m_items.isEmpty())
        emit dataChanged(index(0), index(count() - 1), {ThumbnailRole});
}

} // namespace ws

#include "moc_ResultModel.cpp"
