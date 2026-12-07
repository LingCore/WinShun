#include "SecretText.h"

#include <QRegularExpression>

#include <algorithm>
#include <array>

using namespace Qt::StringLiterals;

namespace ws::secrets {

namespace {

// Each with the key in its first group. A prefix counts only at the start
// of a word, so that "task-…" is not "sk-…".
const std::array<QRegularExpression, 5>& patterns()
{
    static const std::array<QRegularExpression, 5> all {
        // Services' keys, known by how they begin.
        QRegularExpression(uR"((?<![A-Za-z0-9_-])()"
                           uR"(sk-(?:ant-|proj-|or-v1-|svcacct-)?[A-Za-z0-9_-]{20,})"
                           uR"(|gh[pousr]_[A-Za-z0-9]{36,})"
                           uR"(|github_pat_[A-Za-z0-9_]{40,})"
                           uR"(|glpat-[A-Za-z0-9_-]{20,})"
                           uR"(|(?:AKIA|ASIA)[0-9A-Z]{16})"
                           uR"(|AIza[0-9A-Za-z_-]{35})"
                           uR"(|xox[abprs]-[A-Za-z0-9-]{10,})"
                           uR"(|hf_[A-Za-z0-9]{30,})"
                           uR"(|npm_[A-Za-z0-9]{36})"
                           uR"(|pypi-[A-Za-z0-9_-]{50,})"
                           uR"(|SG\.[A-Za-z0-9_-]{22}\.[A-Za-z0-9_-]{43})"
                           uR"(|[sr]k_(?:live|test)_[A-Za-z0-9]{20,})"
                           uR"(|ya29\.[A-Za-z0-9_-]{20,})"
                           uR"(|dop_v1_[a-f0-9]{64})"
                           uR"(|shp(?:at|ca|pa|ss)_[a-fA-F0-9]{32})"
                           uR"()(?![A-Za-z0-9_-]))"_s),
        // A JWT: three parts, the first two JSON in base64.
        QRegularExpression(uR"((?<![A-Za-z0-9_-])(eyJ[A-Za-z0-9_-]{8,}\.eyJ[A-Za-z0-9_-]{8,}\.[A-Za-z0-9_-]{8,}))"_s),
        // A private key: what is between its two lines.
        QRegularExpression(uR"(-----BEGIN [A-Z ]*PRIVATE KEY-----\s*([A-Za-z0-9+/=\s]{40,}?)\s*-----END [A-Z ]*PRIVATE KEY-----)"_s),
        // An Authorization header's token.
        QRegularExpression(uR"(\bBearer\s+([A-Za-z0-9._~+/=-]{20,}))"_s),
        // NAME=value, "name": "value": a name that says what it is, and a
        // value that is a key by its look (one word, long, with a digit;
        // not a call, a path, an address or a sentence).
        QRegularExpression(uR"((?:api[_-]?key|apikey|secret|token|passwd|password|access[_-]?key|private[_-]?key|密钥|令牌|密码))"
                           uR"([A-Za-z0-9_.-]*["']?\s*[:=：]\s*["']?((?![./~])(?=[A-Za-z0-9_+/=.~-]*[0-9])[A-Za-z0-9_+/=.~-]{16,})(?![A-Za-z0-9_(]))"_s,
            QRegularExpression::CaseInsensitiveOption),
    };
    return all;
}

} // namespace

QList<Span> find(QStringView text)
{
    QList<Span> found;
    if (text.size() < 16 || text.size() > kLongestText)
        return found;
    for (const QRegularExpression& pattern : patterns()) {
        for (auto it = pattern.globalMatchView(text); it.hasNext();) {
            const QRegularExpressionMatch match = it.next();
            if (match.capturedLength(1) > 0)
                found.append({match.capturedStart(1), match.capturedLength(1)});
        }
    }
    // One found twice (a key that is also a NAME's value): the longer stays.
    std::ranges::sort(found, [](const Span& a, const Span& b) {
        return a.start != b.start ? a.start < b.start : a.length > b.length;
    });
    QList<Span> apart;
    for (const Span& span : std::as_const(found)) {
        if (!apart.isEmpty() && span.start < apart.back().start + apart.back().length) {
            apart.back().length = std::max(apart.back().length, span.start + span.length - apart.back().start);
            continue;
        }
        apart.append(span);
    }
    return apart;
}

QString veiled(QStringView text)
{
    const QList<Span> spans = find(text);
    if (spans.isEmpty())
        return text.toString();
    constexpr qsizetype kept = 4;
    const QString dots(6, QChar(0x2022));
    QString out;
    qsizetype at = 0;
    for (const Span& span : spans) {
        out += text.sliced(at, span.start - at);
        const QStringView secret = text.sliced(span.start, span.length);
        // Short of three times what is kept, the two ends would be most of it.
        if (secret.size() >= 3 * kept)
            out += secret.first(kept) + dots + secret.last(kept);
        else
            out += dots;
        at = span.start + span.length;
    }
    out += text.sliced(at);
    return out;
}

} // namespace ws::secrets
