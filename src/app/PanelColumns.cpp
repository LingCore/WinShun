#include "PanelColumns.h"

#include "platform/IniStore.h"

#include <QSet>
#include <QSettings>

#include <algorithm>
#include <array>

using namespace Qt::StringLiterals;

namespace ws {
namespace {
struct Definition {
    const char* id;
    const char* title;
    int width;
    int minimum;
    int sort; // ws::SortKey; 0: no order of its own (a click on its header sorts nothing)
    bool contentOnly = false; // only the 内容 list has it
};
constexpr std::array kColumns {
    Definition {"name", QT_TRANSLATE_NOOP("ws::PanelColumns", "名称"), 280, 120, 1},
    Definition {"path", QT_TRANSLATE_NOOP("ws::PanelColumns", "路径"), 288, 120, 2},
    Definition {"match", QT_TRANSLATE_NOOP("ws::PanelColumns", "匹配内容"), 240, 120, 0, true},
    Definition {"size", QT_TRANSLATE_NOOP("ws::PanelColumns", "大小"), 96, 72, 3},
    Definition {"modified", QT_TRANSLATE_NOOP("ws::PanelColumns", "修改时间"), 168, 128, 4},
    Definition {"type", QT_TRANSLATE_NOOP("ws::PanelColumns", "类型"), 100, 72, 5},
    Definition {"created", QT_TRANSLATE_NOOP("ws::PanelColumns", "创建时间"), 168, 128, 6},
    Definition {"folder", QT_TRANSLATE_NOOP("ws::PanelColumns", "所在文件夹"), 160, 100, 7},
    Definition {"source", QT_TRANSLATE_NOOP("ws::PanelColumns", "来源"), 140, 100, 8},
};
// What a list that was never set up shows, in this order: where the file is stays in the same place in
// every list, the line found comes after it.
constexpr std::array kDefaultColumns {"name", "path", "match", "size", "modified"};
// Saved with the columns: lists written before 匹配内容 existed lack it, and get it once, after the
// path; one without it written since is the user's choice.
constexpr auto kRevisionKey = "Panel/ColumnsRevision";
constexpr int kRevision = 2;

const Definition* definition(const QString& id)
{
    const auto found = std::find_if(
        kColumns.begin(), kColumns.end(), [&](const auto& column) { return id == QLatin1StringView(column.id); });
    return found == kColumns.end() ? nullptr : &*found;
}
} // namespace

PanelColumns::PanelColumns(QObject* parent)
    : QObject(parent)
{
    reset();
}

void PanelColumns::load(const QString& settingsFile)
{
    m_settingsFile = settingsFile;
    ini::flush(settingsFile, std::chrono::seconds(3)); // what save() asked for, read back
    const auto read = [&](const QString& key, const QVariant& fallback) {
        return QSettings(settingsFile, QSettings::IniFormat).value(key, fallback);
    };
    const QString saved = read(u"Panel/Columns"_s, {}).toString();
    if (saved.isEmpty())
        return;
    QList<Column> columns;
    QSet<QString> seen;
    for (const QString& part : saved.split(u',')) {
        const QString id = part.section(u':', 0, 0).trimmed();
        const auto* spec = definition(id);
        if (!spec || seen.contains(id))
            continue;
        bool ok = false;
        const int width = part.section(u':', 1, 1).toInt(&ok);
        columns.append({id, ok ? std::clamp(width, spec->minimum, 2000) : spec->width});
        seen.insert(id);
    }
    if (columns.isEmpty())
        return;
    if (!seen.contains(u"name"_s))
        columns.prepend({u"name"_s, kColumns[0].width});
    if (read(QString::fromLatin1(kRevisionKey), 1).toInt() < kRevision && !seen.contains(u"match"_s)) {
        const auto after = [&](const QString& id) {
            return std::find_if(columns.begin(), columns.end(), [&](const auto& c) { return c.id == id; });
        };
        auto place = after(u"path"_s);
        if (place == columns.end())
            place = after(u"name"_s); // always there (prepended above)
        columns.insert(place + 1, {u"match"_s, definition(u"match"_s)->width});
    }
    m_columns = std::move(columns);
    emit changed();
}

QList<qsizetype> PanelColumns::shown() const
{
    QList<qsizetype> places;
    for (qsizetype i = 0; i < m_columns.size(); ++i) {
        if (m_content || !definition(m_columns[i].id)->contentOnly)
            places.append(i);
    }
    return places;
}

void PanelColumns::setContentScope(bool content)
{
    if (m_content == content)
        return;
    m_content = content;
    emit changed();
}

QVariantList PanelColumns::visibleColumns() const
{
    QVariantList columns;
    for (const qsizetype place : shown()) {
        const auto& column = m_columns[place];
        const auto& spec = *definition(column.id);
        columns.append(QVariantMap {{u"id"_s, column.id}, {u"title"_s, tr(spec.title)}, {u"width"_s, column.width},
            {u"minimum"_s, spec.minimum}, {u"sort"_s, spec.sort}});
    }
    return columns;
}

QVariantList PanelColumns::availableColumns() const
{
    QVariantList columns;
    for (const auto& spec : kColumns) {
        if (spec.contentOnly && !m_content)
            continue;
        const QString id = QString::fromLatin1(spec.id);
        const bool visible = std::any_of(m_columns.begin(), m_columns.end(), [&](const auto& c) { return c.id == id; });
        columns.append(QVariantMap {{u"id"_s, id}, {u"title"_s, tr(spec.title)}, {u"visible"_s, visible}});
    }
    return columns;
}

void PanelColumns::toggle(const QString& id)
{
    const auto* spec = definition(id);
    if (!spec || id == u"name")
        return;
    const auto found = std::find_if(m_columns.begin(), m_columns.end(), [&](const auto& c) { return c.id == id; });
    if (found == m_columns.end())
        m_columns.append({id, spec->width});
    else
        m_columns.erase(found);
    save();
}

void PanelColumns::move(int from, int to)
{
    const QList<qsizetype> places = shown();
    if (from < 0 || to < 0 || from >= places.size() || to >= places.size() || from == to)
        return;
    m_columns.move(places[from], places[to]);
    save();
}

void PanelColumns::resize(const QString& id, int width)
{
    const auto* spec = definition(id);
    if (!spec)
        return;
    for (auto& column : m_columns) {
        if (column.id == id) {
            const int fitted = std::clamp(width, spec->minimum, 2000);
            if (column.width != fitted) { // a separator let go where it was, or a double click on one already fitted
                column.width = fitted;
                save();
            }
            return;
        }
    }
}

void PanelColumns::reset()
{
    m_columns.clear();
    for (const char* id : kDefaultColumns)
        m_columns.append({QString::fromLatin1(id), definition(QString::fromLatin1(id))->width});
    save();
}

void PanelColumns::save()
{
    if (!m_settingsFile.isEmpty()) {
        QStringList parts;
        for (const auto& column : m_columns)
            parts.append(column.id + u':' + QString::number(column.width));
        // Off the GUI thread: QSettings' sync may wait 30 s for its lock file.
        ini::write(m_settingsFile, [columns = parts.join(u',')](QSettings& s) {
            s.setValue(u"Panel/Columns"_s, columns);
            s.setValue(QLatin1StringView(kRevisionKey), kRevision);
        });
    }
    emit changed();
}

} // namespace ws

#include "moc_PanelColumns.cpp"
