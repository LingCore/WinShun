#pragma once

#include <QDateTime>
#include <QSize>
#include <QString>
#include <QStringView>

#include <algorithm>
#include <array>
#include <functional>

namespace ws::capture {

// Default screenshot filename stem template (#778).
inline constexpr QStringView kDefaultSaveNameFormat = u"WinShun_{yyyyMMdd}_{HHmmss}";
inline constexpr int kMaxSaveNameStemLength = 120;

struct SaveNameContext {
    QDateTime when;
    QSize size; // optional image pixels ({w}, {h}); invalid/empty collapses cleanly
    QString app; // optional foreground process stem ({app}); empty collapses cleanly
};

namespace detail {

inline bool isNameSeparator(QChar ch) noexcept
{
    return ch == u'_' || ch == u'-' || ch == u' ';
}

inline bool isForbiddenFileNameChar(QChar ch) noexcept
{
    const ushort u = ch.unicode();
    if (u < 0x20 || u == 0x7F)
        return true;
    switch (u) {
    case u'<':
    case u'>':
    case u':':
    case u'"':
    case u'/':
    case u'\\':
    case u'|':
    case u'?':
    case u'*':
        return true;
    default:
        return false;
    }
}

inline QString sanitizeFileNamePart(QStringView raw)
{
    QString out;
    out.reserve(raw.size());
    for (const QChar ch : raw) {
        const ushort u = ch.unicode();
        if (u < 0x20 || u == 0x7F)
            continue;
        out.append(isForbiddenFileNameChar(ch) ? QChar(u'_') : ch);
    }
    return out.trimmed();
}

inline bool isWindowsReservedName(QStringView stem) noexcept
{
    const qsizetype dot = stem.indexOf(u'.');
    const QStringView head = (dot >= 0 ? stem.left(dot) : stem).trimmed();
    if (head.size() < 3 || head.size() > 4)
        return false;
    static constexpr std::array<QStringView, 22> kReserved {
        u"CON", u"PRN", u"AUX", u"NUL",
        u"COM1", u"COM2", u"COM3", u"COM4", u"COM5", u"COM6", u"COM7", u"COM8", u"COM9",
        u"LPT1", u"LPT2", u"LPT3", u"LPT4", u"LPT5", u"LPT6", u"LPT7", u"LPT8", u"LPT9",
    };
    return std::ranges::any_of(kReserved, [&](QStringView name) {
        return head.compare(name, Qt::CaseInsensitive) == 0;
    });
}

inline QStringView stripKnownImageExtension(QStringView tmpl) noexcept
{
    static constexpr std::array<QStringView, 8> kExts {
        u".png", u".jpg", u".jpeg", u".bmp", u".tif", u".tiff", u".pdf", u".webp",
    };
    for (const QStringView ext : kExts) {
        if (tmpl.size() > ext.size() && tmpl.endsWith(ext, Qt::CaseInsensitive))
            return tmpl.left(tmpl.size() - ext.size());
    }
    return tmpl;
}

inline void trimTrailingDotsAndSpaces(QString& s)
{
    while (!s.isEmpty() && (s.back() == u'.' || s.back().isSpace()))
        s.chop(1);
}

} // namespace detail

// Expand a user-configured screenshot filename template into a safe Windows
// file stem (without extension). Empty or invalid templates fall back to
// kDefaultSaveNameFormat (`WinShun_yyyyMMdd_HHmmss`).
inline QString formatScreenshotStem(QStringView format, const SaveNameContext& ctx)
{
    const QDateTime ts = ctx.when.isValid() ? ctx.when : QDateTime::currentDateTime();
    QStringView tmpl = detail::stripKnownImageExtension(format.trimmed());
    if (tmpl.isEmpty())
        tmpl = kDefaultSaveNameFormat;

    const bool hasSize = ctx.size.width() > 0 && ctx.size.height() > 0;
    const QString appClean = detail::sanitizeFileNamePart(ctx.app);

    QString out;
    out.reserve(tmpl.size() + 24);
    qsizetype i = 0;
    while (i < tmpl.size()) {
        // Collapse combined `{w}x{h}` / `{w}×{h}` cleanly when image size is unavailable.
        if (!hasSize && tmpl.mid(i).startsWith(u"{w}")) {
            const qsizetype afterW = i + 3;
            if (afterW < tmpl.size() && (tmpl[afterW] == u'x' || tmpl[afterW] == u'X' || tmpl[afterW] == QChar(0x00D7))
                && tmpl.mid(afterW + 1).startsWith(u"{h}")) {
                i = afterW + 4;
                if (out.isEmpty()) {
                    if (i < tmpl.size() && detail::isNameSeparator(tmpl[i]))
                        ++i;
                } else if (detail::isNameSeparator(out.back())
                    && (i >= tmpl.size() || detail::isNameSeparator(tmpl[i]))) {
                    out.chop(1);
                }
                continue;
            }
        }

        if (tmpl[i] == u'{') {
            const qsizetype close = tmpl.indexOf(u'}', i + 1);
            if (close > i + 1) {
                const QStringView token = tmpl.mid(i + 1, close - i - 1);
                bool matched = true;
                bool optionalEmpty = false;
                QString value;
                if (token == u"yyyy") {
                    value = ts.toString(QStringLiteral("yyyy"));
                } else if (token == u"yy") {
                    value = ts.toString(QStringLiteral("yy"));
                } else if (token == u"MM") {
                    value = ts.toString(QStringLiteral("MM"));
                } else if (token == u"dd") {
                    value = ts.toString(QStringLiteral("dd"));
                } else if (token == u"HH") {
                    value = ts.toString(QStringLiteral("HH"));
                } else if (token == u"mm") {
                    value = ts.toString(QStringLiteral("mm"));
                } else if (token == u"ss") {
                    value = ts.toString(QStringLiteral("ss"));
                } else if (token == u"yyyyMMdd") {
                    value = ts.toString(QStringLiteral("yyyyMMdd"));
                } else if (token == u"HHmmss") {
                    value = ts.toString(QStringLiteral("HHmmss"));
                } else if (token == u"w") {
                    if (hasSize)
                        value = QString::number(ctx.size.width());
                    else
                        optionalEmpty = true;
                } else if (token == u"h") {
                    if (hasSize)
                        value = QString::number(ctx.size.height());
                    else
                        optionalEmpty = true;
                } else if (token == u"app") {
                    if (!appClean.isEmpty())
                        value = appClean;
                    else
                        optionalEmpty = true;
                } else {
                    matched = false;
                }

                if (matched) {
                    i = close + 1;
                    if (optionalEmpty) {
                        if (out.isEmpty()) {
                            if (i < tmpl.size() && detail::isNameSeparator(tmpl[i]))
                                ++i;
                        } else if (detail::isNameSeparator(out.back())
                            && (i >= tmpl.size() || detail::isNameSeparator(tmpl[i]))) {
                            out.chop(1);
                        }
                    } else {
                        out.append(value);
                    }
                    continue;
                }
            }
        }
        out.append(tmpl[i]);
        ++i;
    }

    QString clean = detail::sanitizeFileNamePart(out);
    detail::trimTrailingDotsAndSpaces(clean);
    if (clean.size() > kMaxSaveNameStemLength) {
        clean.truncate(kMaxSaveNameStemLength);
        detail::trimTrailingDotsAndSpaces(clean);
    }
    if (clean.isEmpty())
        return QStringLiteral("WinShun_") + ts.toString(QStringLiteral("yyyyMMdd_HHmmss"));
    if (detail::isWindowsReservedName(clean))
        clean.prepend(QStringLiteral("WinShun_"));
    return clean;
}

inline QString uniqueScreenshotFileName(QStringView format, const SaveNameContext& ctx,
    const std::function<bool(const QString&)>& taken, QStringView extension = u".png")
{
    const QString stem = formatScreenshotStem(format, ctx);
    QString name = stem + extension;
    for (int n = 1; taken && taken(name) && n < 10000; ++n)
        name = stem + QChar(u'_') + QString::number(n) + extension;
    if (taken && taken(name)) {
        const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss_zzz"));
        name = stem + QChar(u'_') + stamp + extension;
        for (int extra = 1; taken(name) && extra < 1000; ++extra)
            name = stem + QChar(u'_') + stamp + QChar(u'_') + QString::number(extra) + extension;
    }
    return name;
}

} // namespace ws::capture
