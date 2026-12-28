#include "PluginUiSpec.h"

#include "Details.h"
#include "ToastPolicy.h"

#include <QDir>
#include <QFileInfo>
#include <QKeySequence>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <limits>

using namespace Qt::StringLiterals;

namespace ws::plugin::ui {

namespace {

bool fail(QString* error, const QString& message)
{
    if (error)
        *error = message;
    return false;
}

QString clipText(const QString& text, qsizetype maxChars)
{
    if (text.size() <= maxChars)
        return text;
    qsizetype keep = maxChars;
    if (keep > 0 && text.at(keep - 1).isHighSurrogate())
        --keep;
    return text.left(keep);
}

QString cleanOneLine(const QString& text, qsizetype maxChars)
{
    return clipText(toastWords(text, true), maxChars);
}

// Preserves newlines and spaces (e.g. code or multiline editor text) while
// stripping NUL and non-newline control characters that break layout or spoof UI.
QString cleanMultiline(const QString& text, qsizetype maxChars)
{
    QString out;
    out.reserve(std::min(text.size(), maxChars));
    for (const char32_t c : text.toUcs4()) {
        if (c == U'\r')
            continue;
        if (c == U'\n' || c == U'\t') {
            out += QChar(static_cast<char16_t>(c));
        } else if (c == 0x200C || c == 0x200D) {
            out += QChar(static_cast<char16_t>(c));
        } else {
            const QChar::Category cat = QChar::category(c);
            if (cat == QChar::Other_Control || cat == QChar::Other_Format)
                continue;
            out += QStringView(QChar::fromUcs4(c));
        }
        if (out.size() >= maxChars)
            break;
    }
    return clipText(out, maxChars);
}

bool isValidPhosphorIcon(QStringView text)
{
    QStringView name;
    if (text.startsWith(u"ph:"))
        name = text.mid(3);
    else if (text.startsWith(u"ph-fill:"))
        name = text.mid(8);
    else
        return false;
    if (name.isEmpty() || name.size() > 64)
        return false;
    for (const QChar c : name) {
        const char16_t u = c.unicode();
        if (!((u >= u'a' && u <= u'z') || (u >= u'0' && u <= u'9') || u == u'-'))
            return false;
    }
    return true;
}

QString normalizeIconGlyph(const QJsonValue& value)
{
    const QString s = value.toString().trimmed();
    return isValidPhosphorIcon(s) ? s : QString();
}

void parseWindowIcon(const QString& raw, const Context& ctx, QString& outSource, QString& outGlyph)
{
    outSource.clear();
    outGlyph.clear();
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty())
        return;
    if (isValidPhosphorIcon(trimmed)) {
        outGlyph = trimmed;
        return;
    }
    const QString image = resolveSafeImage(trimmed, ctx, nullptr);
    if (!image.isEmpty())
        outSource = image;
}

QString pickEnum(const QJsonValue& value, std::initializer_list<QStringView> allowed, QStringView fallback)
{
    const QString s = value.toString().trimmed().toLower();
    for (const QStringView a : allowed) {
        if (s == a)
            return s;
    }
    return fallback.toString();
}

int clampInt(const QJsonValue& value, int fallback, int lo, int hi)
{
    if (!value.isDouble())
        return fallback;
    const double d = value.toDouble();
    if (!std::isfinite(d))
        return fallback;
    return std::clamp(static_cast<int>(std::lround(d)), lo, hi);
}

double finiteDouble(const QJsonValue& value, double fallback)
{
    if (!value.isDouble())
        return fallback;
    const double d = value.toDouble();
    return std::isfinite(d) ? d : fallback;
}

int stepDecimals(double step, double minVal, double maxVal)
{
    auto count = [](double v) {
        QString s = QString::number(v, 'f', 6);
        while (s.endsWith(u'0'))
            s.chop(1);
        const qsizetype dot = s.indexOf(u'.');
        return dot < 0 ? 0 : static_cast<int>(s.size() - dot - 1);
    };
    return std::min(4, std::max({count(step), count(minVal), count(maxVal)}));
}

QJsonArray parseOptions(const QJsonValue& raw, const QString& where, QString* error)
{
    QJsonArray out;
    if (!raw.isArray()) {
        fail(error, where + u" 必须是数组"_s);
        return {};
    }
    const QJsonArray arr = raw.toArray();
    if (arr.size() > kMaxOptions) {
        fail(error, where + u" 最多 %1 个选项"_s.arg(kMaxOptions));
        return {};
    }
    for (const QJsonValue& item : arr) {
        if (item.isString() || item.isDouble() || item.isBool()) {
            const QString val = cleanOneLine(item.toVariant().toString(), kMaxShortTextChars);
            out.append(QJsonObject {{u"value"_s, val}, {u"title"_s, val}});
        } else if (item.isObject()) {
            const QJsonObject o = item.toObject();
            const QString val = cleanOneLine(o.value(u"value"_s).toVariant().toString(), kMaxShortTextChars);
            QString title = cleanOneLine(o.value(u"title"_s).toString(), kMaxShortTextChars);
            if (title.isEmpty())
                title = cleanOneLine(o.value(u"label"_s).toString(), kMaxShortTextChars);
            if (title.isEmpty())
                title = val;
            out.append(QJsonObject {{u"value"_s, val}, {u"title"_s, title}});
        }
    }
    return out;
}

QJsonArray parseExtensions(const QJsonValue& raw)
{
    QJsonArray out;
    if (!raw.isArray())
        return out;
    for (const QJsonValue& v : raw.toArray()) {
        QString ext = v.toString().trimmed().toLower();
        while (ext.startsWith(u'.'))
            ext.remove(0, 1);
        if (ext.isEmpty() || ext.size() > 16)
            continue;
        bool ok = true;
        for (const QChar c : ext) {
            if (!c.isLetterOrNumber() && c != u'_' && c != u'-') {
                ok = false;
                break;
            }
        }
        if (ok && out.size() < 32)
            out.append(ext);
    }
    return out;
}

QJsonArray parseKvItems(const QJsonValue& raw, const QString& where, QString* error)
{
    QJsonArray out;
    if (!raw.isArray()) {
        fail(error, where + u" 必须是数组"_s);
        return {};
    }
    const QJsonArray arr = raw.toArray();
    if (arr.size() > kMaxKvItems) {
        fail(error, where + u" 最多 %1 项"_s.arg(kMaxKvItems));
        return {};
    }
    for (const QJsonValue& v : arr) {
        if (!v.isObject())
            continue;
        const QJsonObject o = v.toObject();
        QJsonObject item;
        item.insert(u"label"_s, cleanOneLine(o.value(u"label"_s).toString(), kMaxShortTextChars));
        item.insert(u"value"_s, cleanMultiline(o.value(u"value"_s).toVariant().toString(), 4096));
        item.insert(u"copyable"_s, o.value(u"copyable"_s).toBool(false));
        item.insert(u"mono"_s, o.value(u"mono"_s).toBool(false));
        item.insert(u"tone"_s, pickEnum(o.value(u"tone"_s), {u"default", u"muted", u"accent", u"ok", u"warn", u"error"}, u"default"));
        out.append(item);
    }
    return out;
}

QJsonArray parseListItems(const QJsonValue& raw, const Context& ctx, const QString& where, QString* error)
{
    QJsonArray out;
    if (raw.isUndefined() || raw.isNull())
        return out;
    if (!raw.isArray()) {
        fail(error, where + u" 必须是数组"_s);
        return {};
    }
    const QJsonArray arr = raw.toArray();
    if (arr.size() > kMaxListItems) {
        fail(error, where + u" 最多 %1 项"_s.arg(kMaxListItems));
        return {};
    }
    int index = 0;
    for (const QJsonValue& v : arr) {
        if (!v.isObject())
            continue;
        const QJsonObject o = v.toObject();
        QJsonObject item;
        QString id = o.value(u"id"_s).toString().trimmed();
        if (id.isEmpty())
            id = u"item-%1"_s.arg(index);
        else
            id = clipText(id, kMaxIdChars);
        item.insert(u"id"_s, id);
        item.insert(u"title"_s, cleanOneLine(o.value(u"title"_s).toString(), kMaxShortTextChars));
        item.insert(u"subtitle"_s, cleanOneLine(o.value(u"subtitle"_s).toString(), kMaxShortTextChars));
        const QString rawIcon = o.value(u"icon"_s).toString().trimmed();
        if (isValidPhosphorIcon(rawIcon))
            item.insert(u"iconGlyph"_s, rawIcon);
        else if (!rawIcon.isEmpty()) {
            const QString img = resolveSafeImage(rawIcon, ctx, nullptr);
            if (!img.isEmpty())
                item.insert(u"iconSource"_s, img);
        }
        item.insert(u"badge"_s, cleanOneLine(o.value(u"badge"_s).toString(), 48));
        item.insert(u"badgeTone"_s, pickEnum(o.value(u"badgeTone"_s), {u"accent", u"muted", u"ok", u"warn", u"error"}, u"accent"));
        if (o.contains(u"data"_s))
            item.insert(u"data"_s, o.value(u"data"_s));
        if (o.value(u"actions"_s).isArray()) {
            QJsonArray actions;
            for (const QJsonValue& av : o.value(u"actions"_s).toArray()) {
                if (!av.isObject() || actions.size() >= kMaxRowActions)
                    break;
                const QJsonObject ao = av.toObject();
                const QString aid = ao.value(u"id"_s).toString().trimmed();
                if (!isValidId(aid))
                    continue;
                QJsonObject act;
                act.insert(u"id"_s, aid);
                act.insert(u"text"_s, cleanOneLine(ao.value(u"text"_s).toString(), 32));
                act.insert(u"icon"_s, normalizeIconGlyph(ao.value(u"icon"_s)));
                act.insert(u"tooltip"_s, cleanOneLine(ao.value(u"tooltip"_s).toString(), 120));
                act.insert(u"danger"_s, ao.value(u"danger"_s).toBool(false));
                actions.append(act);
            }
            if (!actions.isEmpty())
                item.insert(u"actions"_s, actions);
        }
        out.append(item);
        ++index;
    }
    return out;
}

struct ParseState {
    int nodes = 0;
    const Context& ctx;
};

std::optional<QJsonObject> parseNode(const QJsonValue& raw, int depth, ParseState& state, const QString& where, QString* error);

std::optional<QJsonArray> parseNodeList(
    const QJsonValue& raw, int depth, int maxItems, ParseState& state, const QString& where, QString* error)
{
    if (!raw.isArray()) {
        fail(error, where + u" 必须是组件数组"_s);
        return std::nullopt;
    }
    const QJsonArray arr = raw.toArray();
    if (arr.size() > maxItems) {
        fail(error, where + u" 最多 %1 个子项"_s.arg(maxItems));
        return std::nullopt;
    }
    QJsonArray out;
    int idx = 0;
    for (const QJsonValue& item : arr) {
        const auto parsed = parseNode(item, depth, state, u"%1[%2]"_s.arg(where).arg(idx++), error);
        if (!parsed)
            return std::nullopt;
        out.append(*parsed);
    }
    return out;
}

std::optional<QJsonObject> parseButtonNode(const QJsonObject& o, const QString& where, QString* error)
{
    QJsonObject node;
    node.insert(u"type"_s, u"button"_s);
    if (o.contains(u"id"_s) && !o.value(u"id"_s).toString().trimmed().isEmpty()) {
        const QString id = o.value(u"id"_s).toString().trimmed();
        if (!isValidId(id)) {
            fail(error, where + u".id 只能包含字母、数字、.、_ 和 -（最长 64 字符）"_s);
            return std::nullopt;
        }
        node.insert(u"id"_s, id);
    }
    node.insert(u"text"_s, cleanOneLine(o.value(u"text"_s).toString(), 80));
    node.insert(u"icon"_s, normalizeIconGlyph(o.value(u"icon"_s)));
    node.insert(u"variant"_s, pickEnum(o.value(u"variant"_s), {u"default", u"primary", u"danger", u"subtle"}, u"default"));
    node.insert(u"disabled"_s, o.value(u"disabled"_s).toBool(false));
    node.insert(u"visible"_s, o.value(u"visible"_s).toBool(true));
    if (o.contains(u"tabFocus"_s))
        node.insert(u"tabFocus"_s, o.value(u"tabFocus"_s).toBool(true));
    node.insert(u"fill"_s, o.value(u"fill"_s).toBool(false));
    node.insert(u"tooltip"_s, cleanOneLine(o.value(u"tooltip"_s).toString(), 200));
    if (o.contains(u"insertInto"_s) || o.contains(u"insertText"_s)) {
        const auto target = o.value(u"insertInto"_s).toString();
        const auto text = cleanOneLine(o.value(u"insertText"_s).toString(), kMaxShortTextChars);
        if (!isValidId(target) || text.isEmpty()) {
            fail(error, where + u" 插入文字需要 insertInto 和 insertText"_s);
            return std::nullopt;
        }
        node.insert(u"insertInto"_s, target);
        node.insert(u"insertText"_s, text);
    }
    if (o.contains(u"copy"_s) && o.value(u"copy"_s).isString())
        node.insert(u"copy"_s, cleanMultiline(o.value(u"copy"_s).toString(), kMaxLongTextChars));
    if (o.contains(u"copyFrom"_s) && o.value(u"copyFrom"_s).isString()) {
        const QString target = o.value(u"copyFrom"_s).toString().trimmed();
        if (isValidId(target))
            node.insert(u"copyFrom"_s, target);
    }
    if (o.contains(u"openUrl"_s) && o.value(u"openUrl"_s).isString()) {
        const QString url = o.value(u"openUrl"_s).toString().trimmed();
        if (!isSafeExternalUrl(url)) {
            fail(error, where + u".openUrl 只允许 http、https 或 mailto 链接"_s);
            return std::nullopt;
        }
        node.insert(u"openUrl"_s, url);
    }
    if (o.value(u"close"_s).toBool(false))
        node.insert(u"close"_s, true);
    if (node.value(u"text"_s).toString().isEmpty() && node.value(u"icon"_s).toString().isEmpty()) {
        fail(error, where + u" 按钮需要提供 text 或 icon"_s);
        return std::nullopt;
    }
    return node;
}

std::optional<QJsonObject> parseInlineAction(const QJsonValue& raw, const QString& where, QString* error)
{
    if (raw.isUndefined() || raw.isNull())
        return QJsonObject {};
    if (!raw.isObject()) {
        fail(error, where + u" 必须是按钮对象"_s);
        return std::nullopt;
    }
    return parseButtonNode(raw.toObject(), where, error);
}

std::optional<QJsonObject> parseNode(const QJsonValue& raw, int depth, ParseState& state, const QString& where, QString* error)
{
    if (depth > kMaxTreeDepth) {
        fail(error, where + u" 嵌套层级超过上限（%1 层）"_s.arg(kMaxTreeDepth));
        return std::nullopt;
    }
    if (++state.nodes > kMaxNodes) {
        fail(error, u"界面节点总数超过上限（%1 个）"_s.arg(kMaxNodes));
        return std::nullopt;
    }
    if (!raw.isObject()) {
        fail(error, where + u" 必须是组件对象"_s);
        return std::nullopt;
    }
    const QJsonObject o = raw.toObject();
    const QString type = o.value(u"type"_s).toString().trimmed();
    if (type.isEmpty()) {
        fail(error, where + u".type 不能为空"_s);
        return std::nullopt;
    }

    QString id;
    if (o.contains(u"id"_s) && !o.value(u"id"_s).toString().trimmed().isEmpty()) {
        id = o.value(u"id"_s).toString().trimmed();
        if (!isValidId(id)) {
            fail(error, where + u".id 只能包含字母、数字、.、_ 和 -（最长 64 字符）"_s);
            return std::nullopt;
        }
    }

    if (type == u"button")
        return parseButtonNode(o, where, error);

    QJsonObject node;
    node.insert(u"type"_s, type);
    if (!id.isEmpty())
        node.insert(u"id"_s, id);
    node.insert(u"visible"_s, o.value(u"visible"_s).toBool(true));
    if (o.contains(u"tabFocus"_s))
        node.insert(u"tabFocus"_s, o.value(u"tabFocus"_s).toBool(true));
    node.insert(u"fill"_s, o.value(u"fill"_s).toBool(false));
    if (o.contains(u"width"_s))
        node.insert(u"width"_s, clampInt(o.value(u"width"_s), 0, 24, kMaxWindowWidth));
    if (o.contains(u"height"_s))
        node.insert(u"height"_s, clampInt(o.value(u"height"_s), 0, 24, kMaxWindowHeight));

    if (type == u"column" || type == u"row") {
        node.insert(u"spacing"_s, clampInt(o.value(u"spacing"_s), type == u"column" ? 10 : 8, 0, 48));
        node.insert(u"padding"_s, clampInt(o.value(u"padding"_s), 0, 0, 48));
        node.insert(u"align"_s, pickEnum(o.value(u"align"_s), {u"start", u"center", u"end", u"stretch"},
            type == u"column" ? u"stretch" : u"center"));
        if (type == u"row")
            node.insert(u"wrap"_s, o.value(u"wrap"_s).toBool(false));
        const QJsonValue ch = o.contains(u"children"_s) ? o.value(u"children"_s) : QJsonValue(QJsonArray());
        const auto children = parseNodeList(ch, depth + 1, kMaxNodes, state, where + u".children"_s, error);
        if (!children)
            return std::nullopt;
        node.insert(u"children"_s, *children);
        return node;
    }

    if (type == u"card" || type == u"section") {
        node.insert(u"title"_s, cleanOneLine(o.value(u"title"_s).toString(), kMaxTitleChars));
        node.insert(u"subtitle"_s, cleanOneLine(o.value(u"subtitle"_s).toString(), kMaxShortTextChars));
        if (type == u"section")
            node.insert(u"note"_s, cleanOneLine(o.value(u"note"_s).toString(), kMaxShortTextChars));
        node.insert(u"inset"_s, o.value(u"inset"_s).toBool(false));
        node.insert(u"padding"_s, clampInt(o.value(u"padding"_s), 14, 0, 36));
        node.insert(u"spacing"_s, clampInt(o.value(u"spacing"_s), 10, 0, 32));
        const QJsonValue ch = o.contains(u"children"_s) ? o.value(u"children"_s) : QJsonValue(QJsonArray());
        const auto children = parseNodeList(ch, depth + 1, kMaxNodes, state, where + u".children"_s, error);
        if (!children)
            return std::nullopt;
        node.insert(u"children"_s, *children);
        return node;
    }

    if (type == u"split") {
        node.insert(u"orientation"_s, pickEnum(o.value(u"orientation"_s), {u"horizontal", u"vertical"}, u"horizontal"));
        node.insert(u"ratio"_s, std::clamp(finiteDouble(o.value(u"ratio"_s), 0.4), 0.15, 0.85));
        node.insert(u"minFirst"_s, clampInt(o.value(u"minFirst"_s), 180, 80, 900));
        node.insert(u"minSecond"_s, clampInt(o.value(u"minSecond"_s), 220, 80, 900));
        const auto first = parseNode(o.value(u"first"_s), depth + 1, state, where + u".first"_s, error);
        if (!first)
            return std::nullopt;
        const auto second = parseNode(o.value(u"second"_s), depth + 1, state, where + u".second"_s, error);
        if (!second)
            return std::nullopt;
        node.insert(u"first"_s, *first);
        node.insert(u"second"_s, *second);
        return node;
    }

    if (type == u"tabs") {
        if (!o.value(u"tabs"_s).isArray()) {
            fail(error, where + u".tabs 必须是数组"_s);
            return std::nullopt;
        }
        const QJsonArray rawTabs = o.value(u"tabs"_s).toArray();
        if (rawTabs.isEmpty() || rawTabs.size() > kMaxTabs) {
            fail(error, where + u".tabs 需要 1 到 %1 个页签"_s.arg(kMaxTabs));
            return std::nullopt;
        }
        QJsonArray tabs;
        QString firstId;
        int tabIdx = 0;
        for (const QJsonValue& tv : rawTabs) {
            if (!tv.isObject()) {
                fail(error, u"%1.tabs[%2] 必须是对象"_s.arg(where).arg(tabIdx));
                return std::nullopt;
            }
            const QJsonObject to = tv.toObject();
            QString tid = to.value(u"id"_s).toString().trimmed();
            if (tid.isEmpty())
                tid = u"tab-%1"_s.arg(tabIdx);
            else if (!isValidId(tid)) {
                fail(error, u"%1.tabs[%2].id 不合法"_s.arg(where).arg(tabIdx));
                return std::nullopt;
            }
            if (firstId.isEmpty())
                firstId = tid;
            QJsonArray bodyArr;
            const QJsonValue b = to.contains(u"body"_s) ? to.value(u"body"_s) : to.value(u"children"_s);
            if (b.isArray()) {
                const auto parsed = parseNodeList(b, depth + 1, kMaxNodes, state, u"%1.tabs[%2].body"_s.arg(where).arg(tabIdx), error);
                if (!parsed)
                    return std::nullopt;
                bodyArr = *parsed;
            } else if (b.isObject()) {
                const auto parsed = parseNode(b, depth + 1, state, u"%1.tabs[%2].body"_s.arg(where).arg(tabIdx), error);
                if (!parsed)
                    return std::nullopt;
                bodyArr.append(*parsed);
            }
            tabs.append(QJsonObject {{u"id"_s, tid},
                {u"title"_s, cleanOneLine(to.value(u"title"_s).toString(tid), 48)},
                {u"body"_s, bodyArr}});
            ++tabIdx;
        }
        QString current = o.value(u"current"_s).toString().trimmed();
        if (current.isEmpty() && o.value(u"current"_s).isDouble()) {
            const int idx = o.value(u"current"_s).toInt(0);
            if (idx >= 0 && idx < tabs.size())
                current = tabs.at(idx).toObject().value(u"id"_s).toString();
        }
        bool found = false;
        for (const QJsonValue& tv : tabs) {
            if (tv.toObject().value(u"id"_s).toString() == current) {
                found = true;
                break;
            }
        }
        node.insert(u"tabs"_s, tabs);
        node.insert(u"current"_s, found ? current : firstId);
        return node;
    }

    if (type == u"spacer") {
        if (o.contains(u"size"_s))
            node.insert(u"size"_s, clampInt(o.value(u"size"_s), 8, 0, 240));
        return node;
    }

    if (type == u"divider") {
        node.insert(u"orientation"_s, pickEnum(o.value(u"orientation"_s), {u"horizontal", u"vertical"}, u"horizontal"));
        return node;
    }

    if (type == u"text") {
        node.insert(u"text"_s, cleanMultiline(o.value(u"text"_s).toString(), kMaxLongTextChars));
        node.insert(u"variant"_s, pickEnum(o.value(u"variant"_s), {u"display", u"title", u"body", u"caption", u"mono"}, u"body"));
        node.insert(u"tone"_s, pickEnum(o.value(u"tone"_s), {u"default", u"muted", u"faint", u"accent", u"ok", u"warn", u"error"}, u"default"));
        node.insert(u"bold"_s, o.value(u"bold"_s).toBool(false));
        node.insert(u"wrap"_s, o.value(u"wrap"_s).toBool(true));
        node.insert(u"selectable"_s, o.value(u"selectable"_s).toBool(false));
        node.insert(u"maxLines"_s, clampInt(o.value(u"maxLines"_s), 0, 0, 200));
        node.insert(u"align"_s, pickEnum(o.value(u"align"_s), {u"left", u"center", u"right"}, u"left"));
        return node;
    }

    if (type == u"code") {
        node.insert(u"text"_s, cleanMultiline(o.value(u"text"_s).toString(), kMaxLongTextChars));
        node.insert(u"language"_s, cleanOneLine(o.value(u"language"_s).toString(), 24));
        node.insert(u"copyable"_s, o.value(u"copyable"_s).toBool(true));
        node.insert(u"maxHeight"_s, clampInt(o.value(u"maxHeight"_s), 260, 60, 900));
        return node;
    }

    if (type == u"badge") {
        node.insert(u"text"_s, cleanOneLine(o.value(u"text"_s).toString(), 64));
        node.insert(u"tone"_s, pickEnum(o.value(u"tone"_s), {u"accent", u"muted", u"ok", u"warn", u"error"}, u"accent"));
        return node;
    }

    if (type == u"banner") {
        node.insert(u"title"_s, cleanOneLine(o.value(u"title"_s).toString(), kMaxTitleChars));
        node.insert(u"text"_s, cleanMultiline(o.value(u"text"_s).toString(), 2000));
        node.insert(u"tone"_s, pickEnum(o.value(u"tone"_s), {u"info", u"ok", u"warn", u"error"}, u"info"));
        const auto act = parseInlineAction(o.value(u"action"_s), where + u".action"_s, error);
        if (!act)
            return std::nullopt;
        if (!act->isEmpty())
            node.insert(u"action"_s, *act);
        return node;
    }

    if (type == u"progress") {
        node.insert(u"text"_s, cleanOneLine(o.value(u"text"_s).toString(), kMaxShortTextChars));
        const double v = o.contains(u"value"_s) && o.value(u"value"_s).isDouble() ? finiteDouble(o.value(u"value"_s), -1.0) : -1.0;
        node.insert(u"value"_s, v >= 0.0 ? std::clamp(v, 0.0, 1.0) : -1.0);
        node.insert(u"tone"_s, pickEnum(o.value(u"tone"_s), {u"busy", u"ok", u"idle", u"warn", u"error"}, v >= 0.0 ? u"busy" : u"ok"));
        return node;
    }

    if (type == u"kv") {
        const QJsonArray items = parseKvItems(o.value(u"items"_s), where + u".items"_s, error);
        if (error && !error->isEmpty())
            return std::nullopt;
        node.insert(u"items"_s, items);
        return node;
    }

    if (type == u"image") {
        QString imgErr;
        const QString source = resolveSafeImage(o.value(u"source"_s).toString(), state.ctx, &imgErr);
        if (source.isEmpty()) {
            fail(error, where + u".source "_s + (imgErr.isEmpty() ? u"不是有效的本地图片"_s : imgErr));
            return std::nullopt;
        }
        node.insert(u"source"_s, source);
        node.insert(u"alt"_s, cleanOneLine(o.value(u"alt"_s).toString(), 120));
        node.insert(u"fit"_s, pickEnum(o.value(u"fit"_s), {u"contain", u"cover"}, u"contain"));
        node.insert(u"radius"_s, clampInt(o.value(u"radius"_s), 6, 0, 32));
        if (!node.contains(u"height"_s))
            node.insert(u"height"_s, 180);
        return node;
    }

    if (type == u"empty") {
        node.insert(u"icon"_s, normalizeIconGlyph(o.value(u"icon"_s)));
        node.insert(u"title"_s, cleanOneLine(o.value(u"title"_s).toString(), kMaxTitleChars));
        node.insert(u"text"_s, cleanMultiline(o.value(u"text"_s).toString(), 1000));
        const auto act = parseInlineAction(o.value(u"action"_s), where + u".action"_s, error);
        if (!act)
            return std::nullopt;
        if (!act->isEmpty())
            node.insert(u"action"_s, *act);
        return node;
    }

    if (type == u"input") {
        node.insert(u"label"_s, cleanOneLine(o.value(u"label"_s).toString(), kMaxTitleChars));
        node.insert(u"value"_s, cleanOneLine(o.value(u"value"_s).toVariant().toString(), 4096));
        node.insert(u"placeholder"_s, cleanOneLine(o.value(u"placeholder"_s).toString(), kMaxShortTextChars));
        node.insert(u"password"_s, o.value(u"password"_s).toBool(false));
        node.insert(u"clearable"_s, o.value(u"clearable"_s).toBool(false));
        node.insert(u"readOnly"_s, o.value(u"readOnly"_s).toBool(false));
        node.insert(u"error"_s, o.value(u"error"_s).toBool(false));
        node.insert(u"errorText"_s, cleanOneLine(o.value(u"errorText"_s).toString(), kMaxShortTextChars));
        node.insert(u"live"_s, o.value(u"live"_s).toBool(false));
        node.insert(u"disabled"_s, o.value(u"disabled"_s).toBool(false));
        node.insert(u"maxLength"_s, clampInt(o.value(u"maxLength"_s), 4096, 1, 32767));
        return node;
    }

    if (type == u"textarea") {
        node.insert(u"label"_s, cleanOneLine(o.value(u"label"_s).toString(), kMaxTitleChars));
        node.insert(u"value"_s, cleanMultiline(o.value(u"value"_s).toString(), kMaxLongTextChars));
        node.insert(u"placeholder"_s, cleanOneLine(o.value(u"placeholder"_s).toString(), kMaxShortTextChars));
        node.insert(u"mono"_s, o.value(u"mono"_s).toBool(false));
        node.insert(u"readOnly"_s, o.value(u"readOnly"_s).toBool(false));
        node.insert(u"tabMovesFocus"_s, o.value(u"tabMovesFocus"_s).toBool(false));
        node.insert(u"minLines"_s, clampInt(o.value(u"minLines"_s), 4, 2, 30));
        node.insert(u"maxLines"_s, clampInt(o.value(u"maxLines"_s), 12, node.value(u"minLines"_s).toInt(), 60));
        node.insert(u"live"_s, o.value(u"live"_s).toBool(false));
        node.insert(u"disabled"_s, o.value(u"disabled"_s).toBool(false));
        return node;
    }

    if (type == u"toggle" || type == u"checkbox") {
        node.insert(u"label"_s, cleanOneLine(o.value(u"label"_s).toString(), kMaxTitleChars));
        if (type == u"toggle")
            node.insert(u"description"_s, cleanOneLine(o.value(u"description"_s).toString(), kMaxShortTextChars));
        node.insert(u"value"_s, o.value(u"value"_s).toBool(false));
        node.insert(u"disabled"_s, o.value(u"disabled"_s).toBool(false));
        return node;
    }

    if (type == u"choice") {
        const QJsonArray options = parseOptions(o.value(u"options"_s), where + u".options"_s, error);
        if (error && !error->isEmpty())
            return std::nullopt;
        QString val = cleanOneLine(o.value(u"value"_s).toVariant().toString(), kMaxShortTextChars);
        if (val.isEmpty() && !options.isEmpty())
            val = options.first().toObject().value(u"value"_s).toString();
        node.insert(u"label"_s, cleanOneLine(o.value(u"label"_s).toString(), kMaxTitleChars));
        node.insert(u"options"_s, options);
        node.insert(u"value"_s, val);
        node.insert(u"disabled"_s, o.value(u"disabled"_s).toBool(false));
        return node;
    }

    if (type == u"slider") {
        const double minVal = finiteDouble(o.value(u"min"_s), 0.0);
        const double maxVal = finiteDouble(o.value(u"max"_s), 100.0);
        if (!(minVal < maxVal)) {
            fail(error, where + u" 的 min 必须小于 max"_s);
            return std::nullopt;
        }
        const double step = finiteDouble(o.value(u"step"_s), 1.0);
        if (!(step > 0.0 && step <= (maxVal - minVal))) {
            fail(error, where + u" 的 step 必须大于 0 且不超过 max - min"_s);
            return std::nullopt;
        }
        const double val = std::clamp(finiteDouble(o.value(u"value"_s), minVal), minVal, maxVal);
        node.insert(u"label"_s, cleanOneLine(o.value(u"label"_s).toString(), kMaxTitleChars));
        node.insert(u"min"_s, minVal);
        node.insert(u"max"_s, maxVal);
        node.insert(u"step"_s, step);
        node.insert(u"decimals"_s, stepDecimals(step, minVal, maxVal));
        node.insert(u"value"_s, val);
        node.insert(u"unit"_s, cleanOneLine(o.value(u"unit"_s).toString(), 16));
        node.insert(u"editable"_s, o.value(u"editable"_s).toBool(true));
        node.insert(u"live"_s, o.value(u"live"_s).toBool(false));
        node.insert(u"disabled"_s, o.value(u"disabled"_s).toBool(false));
        return node;
    }

    if (type == u"file" || type == u"folder") {
        node.insert(u"label"_s, cleanOneLine(o.value(u"label"_s).toString(), kMaxTitleChars));
        node.insert(u"value"_s, cleanOneLine(o.value(u"value"_s).toString(), 4096));
        node.insert(u"placeholder"_s, cleanOneLine(o.value(u"placeholder"_s).toString(), kMaxShortTextChars));
        node.insert(u"dialogTitle"_s, cleanOneLine(o.value(u"dialogTitle"_s).toString(), kMaxTitleChars));
        node.insert(u"disabled"_s, o.value(u"disabled"_s).toBool(false));
        if (type == u"file")
            node.insert(u"extensions"_s, parseExtensions(o.value(u"extensions"_s)));
        return node;
    }

    if (type == u"settingRow") {
        node.insert(u"title"_s, cleanOneLine(o.value(u"title"_s).toString(), kMaxTitleChars));
        node.insert(u"description"_s, cleanOneLine(o.value(u"description"_s).toString(), kMaxShortTextChars));
        const auto ctrl = parseNode(o.value(u"control"_s), depth + 1, state, where + u".control"_s, error);
        if (!ctrl)
            return std::nullopt;
        node.insert(u"control"_s, *ctrl);
        return node;
    }

    if (type == u"list") {
        const QJsonArray items = parseListItems(o.value(u"items"_s), state.ctx, where + u".items"_s, error);
        if (error && !error->isEmpty())
            return std::nullopt;
        node.insert(u"items"_s, items);
        node.insert(u"selected"_s, clipText(o.value(u"selected"_s).toString().trimmed(), kMaxIdChars));
        node.insert(u"searchable"_s, o.value(u"searchable"_s).toBool(false));
        node.insert(u"searchPlaceholder"_s, cleanOneLine(o.value(u"searchPlaceholder"_s).toString(), 80));
        node.insert(u"emptyText"_s, cleanOneLine(o.value(u"emptyText"_s).toString(), 120));
        if (!node.contains(u"height"_s) && !node.value(u"fill"_s).toBool())
            node.insert(u"height"_s, 240);
        return node;
    }

    fail(error, u"%1.type 不支持组件类型「%2」"_s.arg(where, type));
    return std::nullopt;
}

std::optional<QJsonObject> parseFooter(const QJsonValue& raw, QString* error)
{
    if (raw.isUndefined() || raw.isNull())
        return QJsonObject {};
    if (!raw.isObject()) {
        fail(error, u"footer 必须是对象"_s);
        return std::nullopt;
    }
    const QJsonObject o = raw.toObject();
    QJsonObject out;
    out.insert(u"text"_s, cleanOneLine(o.value(u"text"_s).toString(), kMaxShortTextChars));
    out.insert(u"tone"_s, pickEnum(o.value(u"tone"_s), {u"muted", u"info", u"ok", u"warn", u"error"}, u"muted"));
    QJsonArray actions;
    if (o.contains(u"actions"_s)) {
        if (!o.value(u"actions"_s).isArray()) {
            fail(error, u"footer.actions 必须是按钮数组"_s);
            return std::nullopt;
        }
        const QJsonArray arr = o.value(u"actions"_s).toArray();
        if (arr.size() > kMaxFooterActions) {
            fail(error, u"footer.actions 最多 %1 个按钮"_s.arg(kMaxFooterActions));
            return std::nullopt;
        }
        int idx = 0;
        for (const QJsonValue& v : arr) {
            if (!v.isObject()) {
                fail(error, u"footer.actions[%1] 必须是按钮对象"_s.arg(idx));
                return std::nullopt;
            }
            const auto btn = parseButtonNode(v.toObject(), u"footer.actions[%1]"_s.arg(idx++), error);
            if (!btn)
                return std::nullopt;
            actions.append(*btn);
        }
    }
    out.insert(u"actions"_s, actions);
    return out;
}

std::optional<Notice> parseNotice(const QJsonValue& raw, QString* error)
{
    if (raw.isUndefined() || raw.isNull())
        return std::nullopt;
    Notice n;
    if (raw.isString()) {
        n.text = cleanOneLine(raw.toString(), kMaxShortTextChars);
    } else if (raw.isObject()) {
        const QJsonObject o = raw.toObject();
        n.text = cleanOneLine(o.value(u"text"_s).toString(), kMaxShortTextChars);
        n.tone = pickEnum(o.value(u"tone"_s), {u"info", u"ok", u"warn", u"error"}, u"info");
        n.durationMs = clampInt(o.value(u"durationMs"_s), 2500, 800, 10000);
    } else {
        fail(error, u"notice 必须是字符串或对象"_s);
        return std::nullopt;
    }
    if (n.text.isEmpty())
        return std::nullopt;
    return n;
}

void collectNodeValues(const QJsonObject& node, QJsonObject& out)
{
    const QString type = node.value(u"type"_s).toString();
    const QString id = node.value(u"id"_s).toString();
    if (!id.isEmpty()) {
        if (type == u"input" || type == u"textarea" || type == u"choice" || type == u"file" || type == u"folder")
            out.insert(id, node.value(u"value"_s).toString());
        else if (type == u"toggle" || type == u"checkbox")
            out.insert(id, node.value(u"value"_s).toBool());
        else if (type == u"slider")
            out.insert(id, node.value(u"value"_s).toDouble());
        else if (type == u"tabs")
            out.insert(id, node.value(u"current"_s).toString());
        else if (type == u"list")
            out.insert(id, node.value(u"selected"_s).toString());
    }
    if (node.value(u"children"_s).isArray())
        collectValues(node.value(u"children"_s).toArray(), out);
    if (type == u"split") {
        if (node.value(u"first"_s).isObject())
            collectNodeValues(node.value(u"first"_s).toObject(), out);
        if (node.value(u"second"_s).isObject())
            collectNodeValues(node.value(u"second"_s).toObject(), out);
    } else if (type == u"tabs" && node.value(u"tabs"_s).isArray()) {
        for (const QJsonValue& tv : node.value(u"tabs"_s).toArray()) {
            if (tv.isObject())
                collectValues(tv.toObject().value(u"body"_s).toArray(), out);
        }
    } else if (type == u"settingRow" && node.value(u"control"_s).isObject()) {
        collectNodeValues(node.value(u"control"_s).toObject(), out);
    }
}

void mergeExplicitValues(const QJsonObject& incoming, QJsonObject& target)
{
    for (auto it = incoming.begin(); it != incoming.end(); ++it) {
        if (!isValidId(it.key()))
            continue;
        const QJsonValue& v = it.value();
        if (v.isString())
            target.insert(it.key(), cleanMultiline(v.toString(), kMaxLongTextChars));
        else if (v.isBool())
            target.insert(it.key(), v.toBool());
        else if (v.isDouble() && std::isfinite(v.toDouble()))
            target.insert(it.key(), v.toDouble());
    }
}

bool patchSingleNode(QJsonObject& node, const QJsonObject& fields, const Context& ctx, QJsonObject& values, bool* changed, QString* error)
{
    const QString type = node.value(u"type"_s).toString();
    const QString id = node.value(u"id"_s).toString();
    auto set = [&](const QString& k, const QJsonValue& v) {
        if (node.value(k) != v) {
            node.insert(k, v);
            *changed = true;
        }
    };

    if (fields.contains(u"visible"_s))
        set(u"visible"_s, fields.value(u"visible"_s).toBool(true));
    if (fields.contains(u"tabFocus"_s))
        set(u"tabFocus"_s, fields.value(u"tabFocus"_s).toBool(true));
    if (fields.contains(u"disabled"_s))
        set(u"disabled"_s, fields.value(u"disabled"_s).toBool(false));
    if (fields.contains(u"title"_s))
        set(u"title"_s, cleanOneLine(fields.value(u"title"_s).toString(), kMaxTitleChars));
    if (fields.contains(u"subtitle"_s))
        set(u"subtitle"_s, cleanOneLine(fields.value(u"subtitle"_s).toString(), kMaxShortTextChars));
    if (fields.contains(u"label"_s))
        set(u"label"_s, cleanOneLine(fields.value(u"label"_s).toString(), kMaxTitleChars));
    if (fields.contains(u"description"_s))
        set(u"description"_s, cleanOneLine(fields.value(u"description"_s).toString(), kMaxShortTextChars));
    if (fields.contains(u"placeholder"_s))
        set(u"placeholder"_s, cleanOneLine(fields.value(u"placeholder"_s).toString(), kMaxShortTextChars));
    if (fields.contains(u"tooltip"_s))
        set(u"tooltip"_s, cleanOneLine(fields.value(u"tooltip"_s).toString(), 200));
    if (fields.contains(u"error"_s))
        set(u"error"_s, fields.value(u"error"_s).toBool(false));
    if (fields.contains(u"errorText"_s))
        set(u"errorText"_s, cleanOneLine(fields.value(u"errorText"_s).toString(), kMaxShortTextChars));
    if (fields.contains(u"icon"_s))
        set(u"icon"_s, normalizeIconGlyph(fields.value(u"icon"_s)));
    if (fields.contains(u"text"_s)) {
        const bool longText = type == u"text" || type == u"code" || type == u"banner" || type == u"empty";
        set(u"text"_s, longText ? cleanMultiline(fields.value(u"text"_s).toString(), kMaxLongTextChars)
                                : cleanOneLine(fields.value(u"text"_s).toString(), kMaxShortTextChars));
    }
    if (fields.contains(u"tone"_s)) {
        if (type == u"progress")
            set(u"tone"_s, pickEnum(fields.value(u"tone"_s), {u"busy", u"ok", u"idle", u"warn", u"error"}, u"ok"));
        else if (type == u"banner")
            set(u"tone"_s, pickEnum(fields.value(u"tone"_s), {u"info", u"ok", u"warn", u"error"}, u"info"));
        else if (type == u"badge")
            set(u"tone"_s, pickEnum(fields.value(u"tone"_s), {u"accent", u"muted", u"ok", u"warn", u"error"}, u"accent"));
        else
            set(u"tone"_s, pickEnum(fields.value(u"tone"_s), {u"default", u"muted", u"faint", u"accent", u"ok", u"warn", u"error"}, u"default"));
    }
    if (type == u"button") {
        if (fields.contains(u"variant"_s))
            set(u"variant"_s, pickEnum(fields.value(u"variant"_s), {u"default", u"primary", u"danger", u"subtle"}, u"default"));
        if (fields.contains(u"copy"_s) && fields.value(u"copy"_s).isString())
            set(u"copy"_s, cleanMultiline(fields.value(u"copy"_s).toString(), kMaxLongTextChars));
        if (fields.contains(u"openUrl"_s) && fields.value(u"openUrl"_s).isString()) {
            const QString url = fields.value(u"openUrl"_s).toString().trimmed();
            if (!isSafeExternalUrl(url))
                return fail(error, u"patch.%1.openUrl 只允许 http、https 或 mailto 链接"_s.arg(id));
            set(u"openUrl"_s, url);
        }
    }
    if (type == u"progress" && fields.contains(u"value"_s)) {
        const double v = fields.value(u"value"_s).isDouble() ? finiteDouble(fields.value(u"value"_s), -1.0) : -1.0;
        set(u"value"_s, v >= 0.0 ? std::clamp(v, 0.0, 1.0) : -1.0);
    }
    if (type == u"image" && fields.contains(u"source"_s)) {
        QString imgErr;
        const QString src = resolveSafeImage(fields.value(u"source"_s).toString(), ctx, &imgErr);
        if (src.isEmpty())
            return fail(error, u"patch.%1.source "_s.arg(id) + imgErr);
        set(u"source"_s, src);
    }
    if (type == u"kv" && fields.contains(u"items"_s)) {
        QString kvErr;
        const QJsonArray items = parseKvItems(fields.value(u"items"_s), u"patch.%1.items"_s.arg(id), &kvErr);
        if (!kvErr.isEmpty())
            return fail(error, kvErr);
        set(u"items"_s, items);
    }
    if (type == u"list") {
        if (fields.contains(u"items"_s)) {
            QString listErr;
            const QJsonArray items = parseListItems(fields.value(u"items"_s), ctx, u"patch.%1.items"_s.arg(id), &listErr);
            if (!listErr.isEmpty())
                return fail(error, listErr);
            set(u"items"_s, items);
        }
        if (fields.contains(u"selected"_s)) {
            const QString sel = clipText(fields.value(u"selected"_s).toString().trimmed(), kMaxIdChars);
            set(u"selected"_s, sel);
            if (!id.isEmpty())
                values.insert(id, sel);
        }
        if (fields.contains(u"emptyText"_s))
            set(u"emptyText"_s, cleanOneLine(fields.value(u"emptyText"_s).toString(), 120));
    }
    if (type == u"choice" && fields.contains(u"options"_s)) {
        QString optErr;
        const QJsonArray options = parseOptions(fields.value(u"options"_s), u"patch.%1.options"_s.arg(id), &optErr);
        if (!optErr.isEmpty())
            return fail(error, optErr);
        set(u"options"_s, options);
    }
    if (type == u"tabs" && fields.contains(u"current"_s)) {
        const QString cur = fields.value(u"current"_s).toString().trimmed();
        set(u"current"_s, cur);
        if (!id.isEmpty())
            values.insert(id, cur);
    }
    if (fields.contains(u"value"_s)) {
        if (type == u"input" || type == u"choice" || type == u"file" || type == u"folder") {
            const QString v = cleanOneLine(fields.value(u"value"_s).toVariant().toString(), 4096);
            set(u"value"_s, v);
            if (!id.isEmpty())
                values.insert(id, v);
        } else if (type == u"textarea") {
            const QString v = cleanMultiline(fields.value(u"value"_s).toString(), kMaxLongTextChars);
            set(u"value"_s, v);
            if (!id.isEmpty())
                values.insert(id, v);
        } else if (type == u"toggle" || type == u"checkbox") {
            const bool v = fields.value(u"value"_s).toBool(false);
            set(u"value"_s, v);
            if (!id.isEmpty())
                values.insert(id, v);
        } else if (type == u"slider") {
            const double lo = node.value(u"min"_s).toDouble(0.0);
            const double hi = node.value(u"max"_s).toDouble(100.0);
            const double v = std::clamp(finiteDouble(fields.value(u"value"_s), lo), lo, hi);
            set(u"value"_s, v);
            if (!id.isEmpty())
                values.insert(id, v);
        }
    }
    return true;
}

bool patchNodes(QJsonArray& nodes, const QJsonObject& patch, const Context& ctx, QJsonObject& values, bool* changed, QString* error)
{
    for (qsizetype i = 0; i < nodes.size(); ++i) {
        if (!nodes[i].isObject())
            continue;
        QJsonObject node = nodes[i].toObject();
        bool nodeChanged = false;
        const QString id = node.value(u"id"_s).toString();
        if (!id.isEmpty() && patch.contains(id) && patch.value(id).isObject()) {
            if (!patchSingleNode(node, patch.value(id).toObject(), ctx, values, &nodeChanged, error))
                return false;
        }
        const QString type = node.value(u"type"_s).toString();
        if (node.value(u"children"_s).isArray()) {
            QJsonArray ch = node.value(u"children"_s).toArray();
            bool subChanged = false;
            if (!patchNodes(ch, patch, ctx, values, &subChanged, error))
                return false;
            if (subChanged) {
                node.insert(u"children"_s, ch);
                nodeChanged = true;
            }
        }
        if (type == u"split") {
            for (const QString& side : {u"first"_s, u"second"_s}) {
                if (node.value(side).isObject()) {
                    QJsonArray wrap {node.value(side).toObject()};
                    bool subChanged = false;
                    if (!patchNodes(wrap, patch, ctx, values, &subChanged, error))
                        return false;
                    if (subChanged) {
                        node.insert(side, wrap.first());
                        nodeChanged = true;
                    }
                }
            }
        } else if (type == u"tabs" && node.value(u"tabs"_s).isArray()) {
            QJsonArray tabs = node.value(u"tabs"_s).toArray();
            bool tabsChanged = false;
            for (qsizetype t = 0; t < tabs.size(); ++t) {
                QJsonObject tab = tabs[t].toObject();
                QJsonArray body = tab.value(u"body"_s).toArray();
                bool subChanged = false;
                if (!patchNodes(body, patch, ctx, values, &subChanged, error))
                    return false;
                if (subChanged) {
                    tab.insert(u"body"_s, body);
                    tabs[t] = tab;
                    tabsChanged = true;
                }
            }
            if (tabsChanged) {
                node.insert(u"tabs"_s, tabs);
                nodeChanged = true;
            }
        } else if (type == u"settingRow" && node.value(u"control"_s).isObject()) {
            QJsonArray wrap {node.value(u"control"_s).toObject()};
            bool subChanged = false;
            if (!patchNodes(wrap, patch, ctx, values, &subChanged, error))
                return false;
            if (subChanged) {
                node.insert(u"control"_s, wrap.first());
                nodeChanged = true;
            }
        }
        if (nodeChanged) {
            nodes[i] = node;
            *changed = true;
        }
    }
    return true;
}

} // namespace

bool isValidId(QStringView id) noexcept
{
    if (id.isEmpty() || id.size() > kMaxIdChars)
        return false;
    for (const QChar c : id) {
        const char16_t u = c.unicode();
        if (!((u >= u'a' && u <= u'z') || (u >= u'A' && u <= u'Z') || (u >= u'0' && u <= u'9')
                || u == u'.' || u == u'_' || u == u'-'))
            return false;
    }
    return true;
}

bool isSafeExternalUrl(QStringView raw)
{
    const QString text = raw.toString().trimmed();
    if (text.isEmpty() || text.size() > kMaxUrlChars)
        return false;
    const QUrl url(text, QUrl::StrictMode);
    if (!url.isValid())
        return false;
    const QString scheme = url.scheme().toLower();
    if (scheme == u"http" || scheme == u"https")
        return !url.host().isEmpty();
    return scheme == u"mailto";
}

QString resolveSafeImage(const QString& raw, const Context& ctx, QString* error)
{
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty()) {
        fail(error, u"不能为空"_s);
        return {};
    }
    if (trimmed.startsWith(u"data:"_s, Qt::CaseInsensitive)) {
        if (trimmed.size() > kMaxDataImageChars) {
            fail(error, u"data: 图片超过 512 KB 上限"_s);
            return {};
        }
        static const QRegularExpression re(u"^data:image/(png|jpeg|jpg|webp|gif);base64,[A-Za-z0-9+/=\\r\\n]+$"_s,
            QRegularExpression::CaseInsensitiveOption);
        if (!re.match(trimmed).hasMatch()) {
            fail(error, u"data: 图片仅支持 base64 编码的 png/jpeg/webp/gif"_s);
            return {};
        }
        return trimmed;
    }
    if (trimmed.contains(u"://"_s)) {
        fail(error, u"不允许网络图片或未知协议，只支持插件目录或数据目录内的本地图片"_s);
        return {};
    }
    const auto checkFile = [&](const QString& candidate, const QString& root) -> QString {
        if (root.isEmpty())
            return {};
        const QString real = fileInFolder(candidate, root);
        if (real.isEmpty())
            return {};
        const QFileInfo info(real);
        const QString ext = info.suffix().toLower();
        if (ext != u"png" && ext != u"jpg" && ext != u"jpeg" && ext != u"bmp" && ext != u"webp" && ext != u"gif")
            return {};
        if (info.size() <= 0 || info.size() > kMaxImageBytes)
            return {};
        return QUrl::fromLocalFile(real).toString();
    };

    if (plainFilePath(trimmed)) {
        if (const QString ok = checkFile(trimmed, ctx.dataDir); !ok.isEmpty())
            return ok;
        if (const QString ok = checkFile(trimmed, ctx.pluginDir); !ok.isEmpty())
            return ok;
        fail(error, u"必须是插件目录或数据目录内的普通位图文件（≤ 8 MB，不支持符号链接与 SVG）"_s);
        return {};
    }
    // Relative path: reject drive/root/traversal and resolve inside pluginDir or dataDir.
    if (trimmed.startsWith(u'/') || trimmed.startsWith(u'\\') || trimmed.contains(u':') || trimmed.contains(u".."_s)) {
        fail(error, u"图片路径不合法"_s);
        return {};
    }
    if (!ctx.pluginDir.isEmpty()) {
        if (const QString ok = checkFile(QDir(ctx.pluginDir).filePath(trimmed), ctx.pluginDir); !ok.isEmpty())
            return ok;
    }
    if (!ctx.dataDir.isEmpty()) {
        if (const QString ok = checkFile(QDir(ctx.dataDir).filePath(trimmed), ctx.dataDir); !ok.isEmpty())
            return ok;
    }
    fail(error, u"找不到可用的本地图片（仅支持插件目录或数据目录内的 png/jpg/bmp/webp/gif，≤ 8 MB）"_s);
    return {};
}

std::optional<WindowSpec> parseOpen(const QJsonObject& arguments, const Context& ctx, QString* error)
{
    WindowSpec spec;
    const QString id = arguments.value(u"id"_s).toString(u"main"_s).trimmed();
    if (!isValidId(id)) {
        fail(error, u"id 只能包含字母、数字、.、_ 和 -（最长 64 字符）"_s);
        return std::nullopt;
    }
    spec.id = id;
    spec.title = cleanOneLine(arguments.value(u"title"_s).toString(), kMaxTitleChars);
    if (spec.title.isEmpty()) {
        fail(error, u"title 不能为空"_s);
        return std::nullopt;
    }
    spec.subtitle = cleanOneLine(arguments.value(u"subtitle"_s).toString(), 160);
    if (arguments.contains(u"icon"_s))
        parseWindowIcon(arguments.value(u"icon"_s).toString(), ctx, spec.iconSource, spec.iconGlyph);

    spec.hasExplicitSize = arguments.contains(u"width"_s) || arguments.contains(u"height"_s);
    spec.width = clampInt(arguments.value(u"width"_s), kDefaultWidth, kMinWindowWidth, kMaxWindowWidth);
    spec.height = clampInt(arguments.value(u"height"_s), kDefaultHeight, kMinWindowHeight, kMaxWindowHeight);
    spec.minWidth = clampInt(arguments.value(u"minWidth"_s), std::min(spec.width, 400), kMinWindowWidth, spec.width);
    spec.minHeight = clampInt(arguments.value(u"minHeight"_s), std::min(spec.height, 260), kMinWindowHeight, spec.height);
    spec.resizable = arguments.value(u"resizable"_s).toBool(true);
    spec.rememberSize = arguments.value(u"rememberSize"_s).toBool(true);
    spec.closeOnEscape = arguments.value(u"closeOnEscape"_s).toBool(true);
    spec.closeOnCtrlD = arguments.value(u"closeOnCtrlD"_s).toBool(false);
    spec.collapsible = arguments.value(u"collapsible"_s).toBool(false);
    spec.collapsed = spec.collapsible && arguments.value(u"collapsed"_s).toBool(false);
    spec.hasAlwaysOnTop = arguments.contains(u"alwaysOnTop"_s);
    spec.alwaysOnTop = arguments.value(u"alwaysOnTop"_s).toBool(false);
    spec.toggleTopmostOnCtrlT = arguments.value(u"toggleTopmostOnCtrlT"_s).toBool(false);
    if (spec.collapsible) {
        spec.collapsedHeight = clampInt(arguments.value(u"collapsedHeight"_s), 48, kMinCollapsedWindowHeight, 96);
    }
    spec.scrollable = arguments.value(u"scrollable"_s).toBool(true);
    spec.padding = clampInt(arguments.value(u"padding"_s), 16, 0, 32);

    QSet<QString> actionIds;
    if (arguments.contains(u"titleBarActions"_s)) {
        const QJsonValue rawActions = arguments.value(u"titleBarActions"_s);
        if (!rawActions.isArray() || rawActions.toArray().size() > kMaxTitleBarActions) {
            fail(error, u"titleBarActions 必须是最多 %1 个按钮的数组"_s.arg(kMaxTitleBarActions));
            return std::nullopt;
        }
        const QJsonArray actions = rawActions.toArray();
        int actionWidth = 0;
        for (qsizetype i = 0; i < actions.size(); ++i) {
            const QJsonValue rawAction = actions.at(i);
            if (!rawAction.isObject()) {
                fail(error, u"titleBarActions[%1] 必须是按钮对象"_s.arg(i));
                return std::nullopt;
            }
            const QJsonObject action = rawAction.toObject();
            const QString actionId = action.value(u"id"_s).toString().trimmed();
            const QString icon = normalizeIconGlyph(action.value(u"icon"_s));
            const QString text = cleanOneLine(action.value(u"text"_s).toString(), 80);
            if (!isValidId(actionId) || actionIds.contains(actionId) || (icon.isEmpty() && text.isEmpty())) {
                fail(error, u"titleBarActions[%1] 需要唯一且合法的 id 和 text 或 icon"_s.arg(i));
                return std::nullopt;
            }
            actionIds.insert(actionId);
            // Leave space for the host identity and native caption controls, even on a narrow tool window.
            actionWidth += icon.isEmpty() ? 66 : 34;
            spec.titleBarActions.append(QJsonObject {
                {u"id"_s, actionId},
                {u"icon"_s, icon},
                {u"text"_s, text},
                {u"tooltip"_s, cleanOneLine(action.value(u"tooltip"_s).toString(), 200)},
            });
        }
        spec.minWidth = std::max(spec.minWidth, kMinWindowWidth + actionWidth);
        spec.width = std::max(spec.width, spec.minWidth);
    }

    spec.closeOnTitleBarMiddleClick = arguments.value(u"closeOnTitleBarMiddleClick"_s).toBool(false);
    if (arguments.contains(u"titleBarDoubleClickAction"_s)) {
        const QString actionId = arguments.value(u"titleBarDoubleClickAction"_s).toString();
        if (!actionIds.contains(actionId)) {
            fail(error, u"titleBarDoubleClickAction 必须引用已声明的标题栏动作"_s);
            return std::nullopt;
        }
        spec.titleBarDoubleClickAction = actionId;
    }

    if (arguments.contains(u"shortcuts"_s)) {
        const QJsonValue rawShortcuts = arguments.value(u"shortcuts"_s);
        if (!rawShortcuts.isArray() || rawShortcuts.toArray().size() > kMaxShortcuts) {
            fail(error, u"shortcuts 必须是最多 %1 项的数组"_s.arg(kMaxShortcuts));
            return std::nullopt;
        }
        QSet<QString> sequences {u"Alt+F4"_s};
        if (spec.closeOnCtrlD)
            sequences.insert(u"Ctrl+D"_s);
        if (spec.toggleTopmostOnCtrlT)
            sequences.insert(u"Ctrl+T"_s);
        QSet<QString> ids;
        for (qsizetype i = 0; i < rawShortcuts.toArray().size(); ++i) {
            const QJsonValue rawShortcut = rawShortcuts.toArray().at(i);
            if (!rawShortcut.isObject()) {
                fail(error, u"shortcuts[%1] 必须是对象"_s.arg(i));
                return std::nullopt;
            }
            const QJsonObject shortcut = rawShortcut.toObject();
            const QString shortcutId = shortcut.value(u"id"_s).toString().trimmed();
            const QString raw = shortcut.value(u"sequence"_s).toString().trimmed();
            const auto parsed = raw.size() <= 40 ? QKeySequence::fromString(raw, QKeySequence::PortableText) : QKeySequence();
            const QString sequence = parsed.toString(QKeySequence::PortableText);
            const QKeyCombination chord = parsed.isEmpty() ? QKeyCombination() : parsed[0];
            const auto key = chord.key();
            const bool functionKey = key >= Qt::Key_F1 && key <= Qt::Key_F12;
            if (!isValidId(shortcutId) || parsed.count() != 1 || sequence.isEmpty() || key == Qt::Key_unknown
                || key == Qt::Key_Tab || key == Qt::Key_Backtab || key == Qt::Key_Escape
                || (!functionKey && !(chord.keyboardModifiers() & (Qt::ControlModifier | Qt::AltModifier)))
                || ids.contains(shortcutId) || sequences.contains(sequence)) {
                fail(error, u"shortcuts[%1] 需要唯一且合法的 id 和 sequence"_s.arg(i));
                return std::nullopt;
            }
            ids.insert(shortcutId);
            sequences.insert(sequence);
            spec.shortcuts.append(QJsonObject {{u"id"_s, shortcutId}, {u"sequence"_s, sequence}});
        }
    }

    ParseState state {0, ctx};
    if (arguments.contains(u"toolbar"_s) && !arguments.value(u"toolbar"_s).isNull()) {
        const auto tb = parseNodeList(arguments.value(u"toolbar"_s), 1, kMaxToolbarNodes, state, u"toolbar"_s, error);
        if (!tb)
            return std::nullopt;
        spec.toolbar = *tb;
    }

    const QJsonValue bodyVal = arguments.value(u"body"_s);
    if (bodyVal.isArray()) {
        const auto b = parseNodeList(bodyVal, 1, kMaxNodes, state, u"body"_s, error);
        if (!b)
            return std::nullopt;
        spec.body = *b;
    } else if (bodyVal.isObject()) {
        const auto single = parseNode(bodyVal, 1, state, u"body"_s, error);
        if (!single)
            return std::nullopt;
        spec.body.append(*single);
    } else {
        fail(error, u"body 必须是组件对象或组件数组"_s);
        return std::nullopt;
    }

    if (arguments.contains(u"footer"_s)) {
        const auto f = parseFooter(arguments.value(u"footer"_s), error);
        if (!f)
            return std::nullopt;
        spec.footer = *f;
    }

    collectValues(spec.toolbar, spec.values);
    collectValues(spec.body, spec.values);
    if (arguments.value(u"values"_s).isObject())
        mergeExplicitValues(arguments.value(u"values"_s).toObject(), spec.values);

    const QString focus = arguments.value(u"focus"_s).toString().trimmed();
    if (!focus.isEmpty() && isValidId(focus))
        spec.focus = focus;
    return spec;
}

std::optional<UpdateSpec> parseUpdate(const QJsonObject& arguments, const Context& ctx, QString* error)
{
    UpdateSpec u;
    const QString id = arguments.value(u"id"_s).toString(u"main"_s).trimmed();
    if (!isValidId(id)) {
        fail(error, u"id 不合法"_s);
        return std::nullopt;
    }
    u.id = id;
    if (arguments.contains(u"title"_s)) {
        const QString t = cleanOneLine(arguments.value(u"title"_s).toString(), kMaxTitleChars);
        if (t.isEmpty()) {
            fail(error, u"title 不能为空"_s);
            return std::nullopt;
        }
        u.title = t;
    }
    if (arguments.contains(u"subtitle"_s))
        u.subtitle = cleanOneLine(arguments.value(u"subtitle"_s).toString(), 160);
    if (arguments.contains(u"icon"_s)) {
        u.hasIcon = true;
        parseWindowIcon(arguments.value(u"icon"_s).toString(), ctx, u.iconSource, u.iconGlyph);
    }
    if (arguments.contains(u"collapsed"_s))
        u.collapsed = arguments.value(u"collapsed"_s).toBool(false);
    if (arguments.contains(u"alwaysOnTop"_s))
        u.alwaysOnTop = arguments.value(u"alwaysOnTop"_s).toBool(false);
    if (arguments.contains(u"scrollable"_s))
        u.scrollable = arguments.value(u"scrollable"_s).toBool(true);

    ParseState state {0, ctx};
    if (arguments.contains(u"toolbar"_s)) {
        if (arguments.value(u"toolbar"_s).isNull()) {
            u.toolbar = QJsonArray {};
        } else {
            const auto tb = parseNodeList(arguments.value(u"toolbar"_s), 1, kMaxToolbarNodes, state, u"toolbar"_s, error);
            if (!tb)
                return std::nullopt;
            u.toolbar = *tb;
        }
    }
    if (arguments.contains(u"body"_s)) {
        const QJsonValue b = arguments.value(u"body"_s);
        if (b.isArray()) {
            const auto parsed = parseNodeList(b, 1, kMaxNodes, state, u"body"_s, error);
            if (!parsed)
                return std::nullopt;
            u.body = *parsed;
        } else if (b.isObject()) {
            const auto single = parseNode(b, 1, state, u"body"_s, error);
            if (!single)
                return std::nullopt;
            u.body = QJsonArray {*single};
        } else {
            fail(error, u"body 必须是组件对象或组件数组"_s);
            return std::nullopt;
        }
    }
    if (arguments.contains(u"footer"_s)) {
        if (arguments.value(u"footer"_s).isNull()) {
            u.clearFooter = true;
        } else {
            const auto f = parseFooter(arguments.value(u"footer"_s), error);
            if (!f)
                return std::nullopt;
            u.footer = *f;
        }
    }
    if (arguments.contains(u"patch"_s)) {
        if (!arguments.value(u"patch"_s).isObject()) {
            fail(error, u"patch 必须是对象（按控件 id 映射属性）"_s);
            return std::nullopt;
        }
        const QJsonObject rawPatch = arguments.value(u"patch"_s).toObject();
        for (auto it = rawPatch.begin(); it != rawPatch.end(); ++it) {
            if (!isValidId(it.key()) || !it.value().isObject())
                continue;
            u.patch.insert(it.key(), it.value().toObject());
        }
    }
    if (arguments.value(u"values"_s).isObject())
        mergeExplicitValues(arguments.value(u"values"_s).toObject(), u.values);
    if (arguments.contains(u"notice"_s)) {
        QString nErr;
        u.notice = parseNotice(arguments.value(u"notice"_s), &nErr);
        if (!nErr.isEmpty()) {
            fail(error, nErr);
            return std::nullopt;
        }
    }
    const QString focus = arguments.value(u"focus"_s).toString().trimmed();
    if (!focus.isEmpty() && isValidId(focus))
        u.focus = focus;
    u.activate = arguments.value(u"activate"_s).toBool(false);
    return u;
}

bool applyUpdate(WindowSpec& spec, const UpdateSpec& update, const Context& ctx, bool* structureChanged, QString* error)
{
    if (update.collapsed.has_value() && !spec.collapsible) {
        fail(error, u"此窗口未启用折叠"_s);
        return false;
    }
    bool changed = false;
    if (update.title)
        spec.title = *update.title;
    if (update.subtitle)
        spec.subtitle = *update.subtitle;
    if (update.hasIcon) {
        spec.iconSource = update.iconSource;
        spec.iconGlyph = update.iconGlyph;
    }
    if (update.collapsed)
        spec.collapsed = *update.collapsed;
    if (update.alwaysOnTop) {
        spec.alwaysOnTop = *update.alwaysOnTop;
        spec.hasAlwaysOnTop = true;
    }
    if (update.scrollable)
        spec.scrollable = *update.scrollable;
    if (update.toolbar) {
        spec.toolbar = *update.toolbar;
        changed = true;
    }
    if (update.body) {
        spec.body = *update.body;
        changed = true;
        // Refresh defaults for newly introduced controls while preserving existing values.
        QJsonObject fresh;
        collectValues(spec.toolbar, fresh);
        collectValues(spec.body, fresh);
        for (auto it = spec.values.begin(); it != spec.values.end(); ++it) {
            if (fresh.contains(it.key()))
                fresh.insert(it.key(), it.value());
        }
        spec.values = std::move(fresh);
    }
    if (update.clearFooter) {
        spec.footer = {};
    } else if (update.footer) {
        spec.footer = *update.footer;
    }
    if (!update.patch.isEmpty()) {
        if (!patchNodes(spec.toolbar, update.patch, ctx, spec.values, &changed, error))
            return false;
        if (!patchNodes(spec.body, update.patch, ctx, spec.values, &changed, error))
            return false;
        if (spec.footer.value(u"actions"_s).isArray()) {
            QJsonArray actions = spec.footer.value(u"actions"_s).toArray();
            bool footerChanged = false;
            if (!patchNodes(actions, update.patch, ctx, spec.values, &footerChanged, error))
                return false;
            if (footerChanged)
                spec.footer.insert(u"actions"_s, actions);
        }
    }
    if (!update.values.isEmpty())
        mergeExplicitValues(update.values, spec.values);
    if (structureChanged)
        *structureChanged = changed;
    return true;
}

void collectValues(const QJsonArray& nodes, QJsonObject& out)
{
    for (const QJsonValue& v : nodes) {
        if (v.isObject())
            collectNodeValues(v.toObject(), out);
    }
}

} // namespace ws::plugin::ui
