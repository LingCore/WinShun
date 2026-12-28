#include "ContentTable.h"

#include <QSet>
#include <algorithm>
#include <cmath>
#include <unordered_map>

using namespace Qt::StringLiterals;

namespace ws::contenttable {

bool isSpreadsheetSuffix(QStringView suffix)
{
    return suffix == u"xlsx" || suffix == u"xlsm" || suffix == u"xls" || suffix == u"xlt"
        || suffix == u"xltx" || suffix == u"xltm" || suffix == u"et";
}

namespace {

bool isNumericOrDateLike(std::string_view text)
{
    if (text.empty())
        return false;
    int digits = 0;
    int punct = 0;
    int letters = 0;
    for (const unsigned char c : text) {
        if (c >= '0' && c <= '9') {
            ++digits;
        } else if (c == '.' || c == ',' || c == '-' || c == '/' || c == ':' || c == '%'
            || c == '+' || c == '$' || c == ' ' || c == '(' || c == ')') {
            ++punct;
        } else if (c >= 0x80) {
            // CJK or non-ASCII text: allow currency symbol ¥ (0xC2 0xA5) or ￥ (0xEF 0xBF 0xA5),
            // treat all other UTF-8 characters as text labels.
            ++letters;
        } else {
            ++letters;
        }
    }
    return digits > 0 && letters == 0 && (digits + punct == static_cast<int>(text.size()));
}

QChar pickCsvDelimiter(const QString& text)
{
    int commas = 0;
    int tabs = 0;
    int semis = 0;
    int lines = 0;
    bool inQuote = false;
    for (qsizetype i = 0; i < text.size() && lines < 5; ++i) {
        const QChar ch = text[i];
        if (ch == u'"') {
            inQuote = !inQuote;
        } else if (!inQuote) {
            if (ch == u',')
                ++commas;
            else if (ch == u'\t')
                ++tabs;
            else if (ch == u';')
                ++semis;
            else if (ch == u'\n')
                ++lines;
        }
    }
    if (commas > 0)
        return u',';
    if (tabs > 0)
        return u'\t';
    if (semis > 0)
        return u';';
    return u',';
}

QString cleanDelimitedCell(QString value)
{
    for (QChar& ch : value) {
        if (ch == u'\r' || ch == u'\n' || ch == u'\t')
            ch = u' ';
    }
    return value.trimmed();
}

} // namespace

QString excelColumnName(int col)
{
    if (col < 0)
        return {};
    QString out;
    int n = col + 1;
    while (n > 0) {
        --n;
        out.prepend(QChar(u'A' + (n % 26)));
        n /= 26;
    }
    return out;
}

std::shared_ptr<const tableproto::Workbook> parseDelimited(
    const QString& text, bool tsv, bool truncated, const std::function<bool()>& cancel)
{
    auto wb = std::make_shared<tableproto::Workbook>();
    wb->truncated = truncated;
    if (text.isEmpty())
        return wb;

    const QChar delim = tsv ? u'\t' : pickCsvDelimiter(text);
    tableproto::Sheet sheet;

    std::uint32_t totalRows = 0;
    std::uint32_t totalCells = 0;
    std::size_t totalBytes = 0;

    std::uint32_t lineNo = 1;
    std::uint32_t rowStartLine = 1;
    std::uint32_t col = 0;
    bool inQuotes = false;
    bool atFieldStart = true;
    QString field;
    tableproto::Row currentRow;
    currentRow.number = 1;

    const auto finishCell = [&] {
        if (col <= tableproto::kMaxCol) {
            const QString cleaned = cleanDelimitedCell(std::move(field));
            if (!cleaned.isEmpty()) {
                QByteArray utf8 = cleaned.toUtf8();
                currentRow.cells.push_back({static_cast<std::uint16_t>(col), std::string(utf8.constData(), static_cast<std::size_t>(utf8.size()))});
            }
        }
        field.clear();
        ++col;
        atFieldStart = true;
    };

    const auto finishRow = [&] {
        if (!currentRow.cells.empty()) {
            std::size_t rowBytes = 0;
            for (const auto& cell : currentRow.cells)
                rowBytes += cell.text.size();
            if (totalRows + 1 > tableproto::kMaxRows
                || totalCells + currentRow.cells.size() > tableproto::kMaxCells
                || totalBytes + rowBytes > tableproto::kMaxTextBytes) {
                wb->truncated = true;
                currentRow.cells.clear();
                return false;
            }
            const std::uint16_t lastCol = static_cast<std::uint16_t>(currentRow.cells.back().col + 1);
            if (lastCol > sheet.maxCol)
                sheet.maxCol = lastCol;
            ++totalRows;
            totalCells += static_cast<std::uint32_t>(currentRow.cells.size());
            totalBytes += rowBytes;
            currentRow.number = rowStartLine;
            sheet.rows.push_back(std::move(currentRow));
        }
        currentRow = {};
        col = 0;
        atFieldStart = true;
        return true;
    };

    const qsizetype n = text.size();
    for (qsizetype i = 0; i < n; ++i) {
        if ((i & 0x3FFF) == 0 && cancel && cancel())
            return {};
        const QChar ch = text[i];
        if (inQuotes) {
            if (ch == u'"') {
                if (i + 1 < n && text[i + 1] == u'"') {
                    field.append(u'"');
                    ++i;
                } else {
                    inQuotes = false;
                }
            } else {
                if (ch == u'\n')
                    ++lineNo;
                field.append(ch);
            }
            continue;
        }
        if (atFieldStart && ch == u'"' && !tsv) {
            inQuotes = true;
            atFieldStart = false;
            continue;
        }
        if (ch == delim) {
            finishCell();
            continue;
        }
        if (ch == u'\r') {
            if (i + 1 < n && text[i + 1] == u'\n')
                ++i;
            finishCell();
            if (!finishRow())
                break;
            ++lineNo;
            rowStartLine = lineNo;
            continue;
        }
        if (ch == u'\n') {
            finishCell();
            if (!finishRow())
                break;
            ++lineNo;
            rowStartLine = lineNo;
            continue;
        }
        field.append(ch);
        atFieldStart = false;
    }
    if (!wb->truncated && (!field.isEmpty() || !currentRow.cells.empty())) {
        finishCell();
        finishRow();
    }
    if (!sheet.rows.empty())
        wb->sheets.push_back(std::move(sheet));
    return wb;
}

std::uint32_t detectHeaderRow(const tableproto::Sheet& sheet)
{
    if (sheet.rows.size() < 2)
        return 0;
    const std::size_t sampleCount = std::min<std::size_t>(sheet.rows.size(), 12);
    std::size_t maxCols = 0;
    for (std::size_t i = 0; i < sampleCount; ++i)
        maxCols = std::max(maxCols, sheet.rows[i].cells.size());
    if (maxCols < 2)
        return 0;

    const std::size_t minDenseCols = std::max<std::size_t>(2, (maxCols + 1) / 2);
    const std::size_t searchLimit = std::min<std::size_t>(sheet.rows.size() - 1, 10);
    for (std::size_t i = 0; i < searchLimit; ++i) {
        const auto& row = sheet.rows[i];
        if (row.number > 20 || row.cells.size() < minDenseCols)
            continue;
        // Require at least one following data row that overlaps this candidate's columns
        // (avoids promoting scattered sparse notes with no real table underneath).
        QSet<std::uint16_t> candidateCols;
        for (const auto& cell : row.cells)
            candidateCols.insert(cell.col);
        int overlappingRows = 0;
        const std::size_t lookAhead = std::min(sheet.rows.size(), i + 8);
        for (std::size_t j = i + 1; j < lookAhead; ++j) {
            int shared = 0;
            for (const auto& cell : sheet.rows[j].cells) {
                if (candidateCols.contains(cell.col))
                    ++shared;
            }
            if (shared >= 2 || (row.cells.size() == 2 && shared >= 1 && sheet.rows[j].number <= row.number + 5))
                ++overlappingRows;
        }
        if (overlappingRows == 0)
            continue;
        // Skip rows where labels are mostly numeric/date values or duplicated.
        int labelCells = 0;
        bool hasLongProse = false;
        QSet<QString> seen;
        int dupCount = 0;
        for (const auto& cell : row.cells) {
            if (cell.text.size() > 120)
                hasLongProse = true;
            if (!isNumericOrDateLike(cell.text))
                ++labelCells;
            const QString key = QString::fromUtf8(cell.text).toCaseFolded();
            if (seen.contains(key))
                ++dupCount;
            else
                seen.insert(key);
        }
        if (hasLongProse)
            continue;
        const double textRatio = static_cast<double>(labelCells) / static_cast<double>(row.cells.size());
        const double dupRatio = static_cast<double>(dupCount) / static_cast<double>(row.cells.size());
        if (textRatio >= 0.6 && dupRatio < 0.35)
            return row.number;
    }
    return 0;
}

} // namespace ws::contenttable

namespace ws {

int ContentTableModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_entries.size());
}

QHash<int, QByteArray> ContentTableModel::roleNames() const
{
    return {
        {IsSection, "isSection"},
        {SectionTitle, "sectionTitle"},
        {SheetIndex, "sheetIndex"},
        {RowNumber, "rowNumber"},
        {SourceLine, "sourceLine"},
        {Hit, "hit"},
        {Current, "current"},
        {IsHeader, "isHeader"},
        {Location, "location"},
        {Cells, "cells"},
    };
}

QString ContentTableModel::activeSheetName() const
{
    if (!m_workbook || m_activeSheet < 0 || m_activeSheet >= std::ssize(m_workbook->sheets))
        return {};
    return QString::fromUtf8(m_workbook->sheets[m_activeSheet].name);
}

int ContentTableModel::headerRowNumber() const
{
    return static_cast<int>(resolvedHeaderRow(m_activeSheet));
}

bool ContentTableModel::headerPinned() const
{
    return m_headerOverrides.contains(m_activeSheet);
}

void ContentTableModel::clear()
{
    beginResetModel();
    m_workbook.reset();
    m_matches.reset();
    m_activeNeedles.clear();
    m_hasFilterRegex = false;
    m_entries.clear();
    m_columns.clear();
    m_columnsVariant.clear();
    m_totalWidth = 0;
    m_rowGutterWidth = 44;
    m_activeSheet = 0;
    m_detectedHeaders.clear();
    m_headerOverrides.clear();
    m_currentSourceLine = -1;
    m_selectedRow = -1;
    m_selectedCol = -1;
    endResetModel();
    emit layoutChangedSignal();
    emit selectionChanged();
}

std::uint32_t ContentTableModel::resolvedHeaderRow(int sheetIndex) const
{
    if (const auto it = m_headerOverrides.constFind(sheetIndex); it != m_headerOverrides.constEnd())
        return it.value() > 0 ? static_cast<std::uint32_t>(it.value()) : 0u;
    return m_detectedHeaders.value(sheetIndex, 0u);
}

const tableproto::Row* ContentTableModel::findRowByNumber(int sheetIndex, std::uint32_t rowNumber) const
{
    if (!m_workbook || sheetIndex < 0 || sheetIndex >= std::ssize(m_workbook->sheets) || rowNumber == 0)
        return nullptr;
    const auto& rows = m_workbook->sheets[sheetIndex].rows;
    const auto it = std::lower_bound(rows.begin(), rows.end(), rowNumber,
        [](const tableproto::Row& r, std::uint32_t num) { return r.number < num; });
    return it != rows.end() && it->number == rowNumber ? &(*it) : nullptr;
}

bool ContentTableModel::cellMatches(const QString& text) const
{
    if (text.isEmpty())
        return false;
    for (const ContentNeedle& needle : m_activeNeedles) {
        if (needle.regex) {
            if (needle.expression.match(text).hasMatch())
                return true;
        } else if (text.contains(needle.text, Qt::CaseInsensitive)) {
            return true;
        }
    }
    if (m_hasFilterRegex && m_filterRegex.match(text).hasMatch())
        return true;
    return false;
}

QString ContentTableModel::highlightCell(const QString& text, bool* matchedOut) const
{
    if (matchedOut)
        *matchedOut = false;
    if (text.isEmpty())
        return {};
    std::vector<std::pair<qsizetype, qsizetype>> spans;
    const QStringView view(text);
    for (const ContentNeedle& needle : m_activeNeedles) {
        qsizetype at = 0;
        while (at <= view.size()) {
            qsizetype len = needle.text.size();
            if (needle.regex) {
                const auto m = needle.expression.matchView(view, at);
                if (!m.hasMatch())
                    break;
                at = m.capturedStart();
                len = m.capturedLength();
            } else {
                at = view.indexOf(needle.text, at, Qt::CaseInsensitive);
                if (at < 0)
                    break;
            }
            if (len <= 0) {
                ++at;
                continue;
            }
            spans.emplace_back(at, at + len);
            at += len;
        }
    }
    if (m_hasFilterRegex) {
        auto it = m_filterRegex.globalMatchView(view);
        while (it.hasNext()) {
            const auto m = it.next();
            if (m.capturedLength() > 0)
                spans.emplace_back(m.capturedStart(), m.capturedStart() + m.capturedLength());
        }
    }
    if (spans.empty())
        return text.toHtmlEscaped();
    if (matchedOut)
        *matchedOut = true;
    std::ranges::sort(spans);
    QString html;
    html.reserve(text.size() + 32);
    qsizetype pos = 0;
    for (std::size_t i = 0; i < spans.size(); ++i) {
        auto [from, to] = spans[i];
        while (i + 1 < spans.size() && spans[i + 1].first <= to)
            to = std::max(to, spans[++i].second);
        if (from >= to || from < pos)
            continue;
        html += view.mid(pos, from - pos).toString().toHtmlEscaped();
        html += u"<font color=\"%1\">%2%3%4</font>"_s.arg(
            m_color.name(),
            m_bold ? u"<b>"_s : QString(),
            view.mid(from, to - from).toString().toHtmlEscaped(),
            m_bold ? u"</b>"_s : QString());
        pos = to;
    }
    html += view.mid(pos).toString().toHtmlEscaped();
    return html;
}

int ContentTableModel::measureCellWidth(const QString& text) const
{
    // Fast CJK-aware logical pixel width estimate (at 100% fontScale, ~14px body font + 16px padding).
    double units = 0.0;
    const qsizetype limit = std::min<qsizetype>(text.size(), 80);
    for (qsizetype i = 0; i < limit; ++i) {
        const ushort uc = text[i].unicode();
        if (uc >= 0x2E80)
            units += 15.5; // CJK / fullwidth
        else if (uc >= u'A' && uc <= u'Z')
            units += 9.0;
        else
            units += 8.2;
    }
    return static_cast<int>(std::ceil(units)) + 26;
}

void ContentTableModel::previewSheet(std::shared_ptr<const tableproto::Workbook> workbook, int sheet)
{
    assign(std::move(workbook), {}, {}, {}, {}, {}, {}, sheet, true, {}, false, {}, {});
}

void ContentTableModel::assign(std::shared_ptr<const tableproto::Workbook> workbook,
    std::shared_ptr<const contentdetails::Matches> matches,
    const std::vector<int>& docLines,
    const std::vector<int>& visibleMatches,
    const std::vector<ContentNeedle>& needles,
    const std::vector<bool>& enabled,
    const contentdetails::Filter& filter,
    int sheetFilter,
    bool textView,
    QColor color,
    bool bold,
    const QHash<int, int>& headerOverrides,
    const QHash<int, int>& userColWidths)
{
    beginResetModel();
    m_workbook = std::move(workbook);
    m_matches = std::move(matches);
    m_sheetFilter = sheetFilter;
    m_textView = textView;
    m_color = color;
    m_bold = bold;
    m_headerOverrides = headerOverrides;
    m_userColWidths = userColWidths;
    m_entries.clear();
    m_columns.clear();
    m_columnsVariant.clear();
    m_detectedHeaders.clear();
    m_activeNeedles.clear();
    m_hasFilterRegex = false;
    m_totalWidth = 0;
    m_rowGutterWidth = 44;
    m_selectedRow = -1;
    m_selectedCol = -1;

    if (!m_workbook || m_workbook->sheets.empty()) {
        endResetModel();
        emit layoutChangedSignal();
        emit selectionChanged();
        return;
    }

    for (std::size_t i = 0; i < needles.size(); ++i) {
        if (!needles[i].text.isEmpty() && (i >= enabled.size() || enabled[i]))
            m_activeNeedles.push_back(needles[i]);
    }
    if (!filter.text.isEmpty() && filter.enabled) {
        const QString pattern = filter.regex ? filter.text : QRegularExpression::escape(filter.text);
        const QString boundary = filter.wholeWord
            ? u"(?<![\\p{L}\\p{N}_])(?:%1)(?![\\p{L}\\p{N}_])"_s.arg(pattern)
            : pattern;
        m_filterRegex = QRegularExpression(u"(*LIMIT_MATCH=10000)(*LIMIT_DEPTH=100)"_s + boundary,
            QRegularExpression::UseUnicodePropertiesOption
                | (filter.matchCase ? QRegularExpression::NoPatternOption : QRegularExpression::CaseInsensitiveOption));
        m_hasFilterRegex = m_filterRegex.isValid();
    }

    // Detect smart header row per sheet.
    for (int s = 0; s < std::ssize(m_workbook->sheets); ++s)
        m_detectedHeaders.insert(s, contenttable::detectHeaderRow(m_workbook->sheets[s]));

    // Map Document sheet indices <-> Workbook sheet indices cleanly (handles chart sheets too).
    const contentdetails::Document* doc = m_matches ? m_matches->document.get() : nullptr;
    std::vector<int> docToWb;
    std::vector<int> wbToDoc(m_workbook->sheets.size(), -1);
    if (doc && !doc->sheets.isEmpty()) {
        docToWb.assign(doc->sheets.size(), -1);
        for (int ds = 0; ds < doc->sheets.size(); ++ds) {
            if (ds < std::ssize(m_workbook->sheets)
                && (QString::fromUtf8(m_workbook->sheets[ds].name) == doc->sheets[ds]
                    || m_workbook->sheets[ds].name.empty())) {
                docToWb[ds] = ds;
                wbToDoc[ds] = ds;
                continue;
            }
            for (int wsIdx = 0; wsIdx < std::ssize(m_workbook->sheets); ++wsIdx) {
                if (wbToDoc[wsIdx] < 0 && QString::fromUtf8(m_workbook->sheets[wsIdx].name) == doc->sheets[ds]) {
                    docToWb[ds] = wsIdx;
                    wbToDoc[wsIdx] = ds;
                    break;
                }
            }
        }
    } else if (!m_workbook->sheets.empty()) {
        wbToDoc[0] = 0;
    }

    const auto mapDocSheet = [&](std::uint16_t docSheet) -> int {
        if (docSheet == doctext::Place::kNoSheet)
            return 0;
        if (docSheet < docToWb.size() && docToWb[docSheet] >= 0)
            return docToWb[docSheet];
        return docSheet < m_workbook->sheets.size() ? static_cast<int>(docSheet) : -1;
    };

    // Build set of matched doc lines for quick hit lookup.
    std::vector<bool> lineIsHit;
    if (doc && m_matches) {
        lineIsHit.assign(doc->lines.size(), false);
        for (const int idx : visibleMatches) {
            if (idx >= 0 && idx < std::ssize(m_matches->items)) {
                const int ln = m_matches->items[idx].line;
                if (ln >= 0 && ln < std::ssize(lineIsHit))
                    lineIsHit[ln] = true;
            }
        }
    }

    // Build reverse lookup (wbSheet, rowNumber) -> docLine for Text mode hit highlighting & navigation.
    std::unordered_map<std::uint64_t, int> rowKeyToDocLine;
    if (doc && m_textView) {
        rowKeyToDocLine.reserve(doc->lines.size());
        for (int ln = 0; ln < std::ssize(doc->lines); ++ln) {
            const auto& line = doc->lines[ln];
            const int wbSheet = mapDocSheet(line.sheet);
            if (wbSheet < 0)
                continue;
            const std::uint32_t num = line.kind == doctext::PlaceKind::Row || line.kind == doctext::PlaceKind::None
                ? line.number : static_cast<std::uint32_t>(ln + 1);
            const std::uint64_t key = (static_cast<std::uint64_t>(static_cast<std::uint32_t>(wbSheet)) << 32) | num;
            rowKeyToDocLine.try_emplace(key, ln);
        }
    }

    const auto findWbRowIdx = [&](int wbSheet, std::uint32_t rowNum) -> int {
        if (wbSheet < 0 || wbSheet >= std::ssize(m_workbook->sheets))
            return -1;
        const auto& rows = m_workbook->sheets[wbSheet].rows;
        const auto it = std::lower_bound(rows.begin(), rows.end(), rowNum,
            [](const tableproto::Row& r, std::uint32_t num) { return r.number < num; });
        return it != rows.end() && it->number == rowNum ? static_cast<int>(it - rows.begin()) : -1;
    };

    const bool multiSheetAll = (m_sheetFilter < 0 && m_workbook->sheets.size() > 1);
    std::uint32_t maxRowNumber = 0;

    if (!m_textView && doc) {
        int lastSheet = -1;
        for (const int lineIdx : docLines) {
            if (lineIdx < 0 || lineIdx >= std::ssize(doc->lines))
                continue;
            const auto& line = doc->lines[lineIdx];
            const int wbSheet = mapDocSheet(line.sheet);
            if (wbSheet < 0 || wbSheet >= std::ssize(m_workbook->sheets))
                continue;
            const std::uint32_t rowNum = line.kind == doctext::PlaceKind::Row || line.kind == doctext::PlaceKind::None
                ? line.number : static_cast<std::uint32_t>(lineIdx + 1);
            const int wbRowIdx = findWbRowIdx(wbSheet, rowNum);
            if (wbRowIdx < 0)
                continue;
            const bool isHitRow = lineIdx < std::ssize(lineIsHit) && lineIsHit[lineIdx];
            const bool isHdrRow = (rowNum == resolvedHeaderRow(wbSheet));
            // In Hits mode, skip a non-matching context row that is already pinned in the sticky header.
            if (isHdrRow && !isHitRow)
                continue;
            if (multiSheetAll && wbSheet != lastSheet) {
                Entry sec;
                sec.isSection = true;
                sec.sheetIndex = wbSheet;
                const QString name = QString::fromUtf8(m_workbook->sheets[wbSheet].name);
                const int ds = wbSheet < std::ssize(wbToDoc) ? wbToDoc[wbSheet] : wbSheet;
                const qint64 cnt = (m_matches && ds >= 0 && ds < std::ssize(m_matches->sheetCounts))
                    ? m_matches->sheetCounts[ds] : 0;
                sec.sectionTitle = cnt > 0
                    ? ContentTableModel::tr("%1 · %2 处匹配").arg(name).arg(cnt)
                    : name;
                m_entries.push_back(std::move(sec));
                lastSheet = wbSheet;
            }
            Entry e;
            e.sheetIndex = wbSheet;
            e.rowNumber = rowNum;
            e.wbRowIndex = wbRowIdx;
            e.sourceLine = lineIdx;
            e.hit = isHitRow;
            e.isHeader = isHdrRow;
            maxRowNumber = std::max(maxRowNumber, rowNum);
            m_entries.push_back(std::move(e));
        }
    } else {
        int startSheet = 0;
        int endSheet = static_cast<int>(m_workbook->sheets.size()) - 1;
        if (m_sheetFilter >= 0) {
            const int mapped = mapDocSheet(static_cast<std::uint16_t>(m_sheetFilter));
            if (mapped >= 0 && mapped < std::ssize(m_workbook->sheets)) {
                startSheet = mapped;
                endSheet = mapped;
            } else {
                startSheet = 1;
                endSheet = 0;
            }
        }
        for (int s = startSheet; s <= endSheet; ++s) {
            const auto& sheet = m_workbook->sheets[s];
            if (sheet.rows.empty())
                continue;
            if (multiSheetAll) {
                Entry sec;
                sec.isSection = true;
                sec.sheetIndex = s;
                const QString name = QString::fromUtf8(sheet.name);
                const int ds = s < std::ssize(wbToDoc) ? wbToDoc[s] : s;
                const qint64 cnt = (m_matches && ds >= 0 && ds < std::ssize(m_matches->sheetCounts))
                    ? m_matches->sheetCounts[ds] : 0;
                sec.sectionTitle = cnt > 0
                    ? ContentTableModel::tr("%1 · %2 处匹配 · %3 行").arg(name).arg(cnt).arg(sheet.rows.size())
                    : ContentTableModel::tr("%1 · %2 行").arg(name).arg(sheet.rows.size());
                m_entries.push_back(std::move(sec));
            }
            const std::uint32_t hdr = resolvedHeaderRow(s);
            for (int r = 0; r < std::ssize(sheet.rows); ++r) {
                const auto& row = sheet.rows[r];
                const std::uint64_t key = (static_cast<std::uint64_t>(static_cast<std::uint32_t>(s)) << 32) | row.number;
                const auto it = rowKeyToDocLine.find(key);
                const int ln = it != rowKeyToDocLine.end() ? it->second : -1;
                Entry e;
                e.sheetIndex = s;
                e.rowNumber = row.number;
                e.wbRowIndex = r;
                e.sourceLine = ln;
                e.hit = (ln >= 0 && ln < std::ssize(lineIsHit) && lineIsHit[ln]);
                e.isHeader = (row.number == hdr);
                maxRowNumber = std::max(maxRowNumber, row.number);
                m_entries.push_back(std::move(e));
            }
        }
    }

    // Choose initial active sheet for sticky header.
    if (m_sheetFilter >= 0) {
        const int mapped = mapDocSheet(static_cast<std::uint16_t>(m_sheetFilter));
        m_activeSheet = (mapped >= 0 && mapped < std::ssize(m_workbook->sheets)) ? mapped : 0;
    } else {
        m_activeSheet = 0;
        for (const Entry& e : m_entries) {
            if (!e.isSection) {
                m_activeSheet = e.sheetIndex;
                break;
            }
        }
    }

    // Row gutter width scales smoothly with row-number digits.
    const int digits = maxRowNumber >= 100000 ? 6 : maxRowNumber >= 10000 ? 5 : maxRowNumber >= 1000 ? 4 : 3;
    m_rowGutterWidth = 18 + digits * 8;

    // Collect active non-empty columns across visible rows + active header row (auto-pruning empty spacer cols!).
    std::vector<bool> colUsed;
    std::vector<bool> colMatched;
    std::vector<int> colSuggestedWidth;
    const auto ensureColCap = [&](std::uint16_t c) {
        if (c >= colUsed.size()) {
            const std::size_t sz = static_cast<std::size_t>(c) + 1;
            colUsed.resize(sz, false);
            colMatched.resize(sz, false);
            colSuggestedWidth.resize(sz, 76);
        }
    };

    // Include active sheet's header columns even if empty in the hit subset.
    if (const tableproto::Row* hdrRow = findRowByNumber(m_activeSheet, resolvedHeaderRow(m_activeSheet))) {
        for (const auto& cell : hdrRow->cells) {
            ensureColCap(cell.col);
            colUsed[cell.col] = true;
            const QString t = QString::fromUtf8(cell.text);
            colSuggestedWidth[cell.col] = std::max(colSuggestedWidth[cell.col], std::min(220, measureCellWidth(t) + 12));
        }
    }

    int sampledWidthRows = 0;
    int scannedMatchRows = 0;
    for (const Entry& e : m_entries) {
        if (e.isSection)
            continue;
        const auto& row = m_workbook->sheets[e.sheetIndex].rows[e.wbRowIndex];
        const bool measureWidth = sampledWidthRows < 80;
        if (measureWidth)
            ++sampledWidthRows;
        const bool scanMatch = e.hit && scannedMatchRows < 2000;
        if (scanMatch)
            ++scannedMatchRows;
        for (const auto& cell : row.cells) {
            ensureColCap(cell.col);
            colUsed[cell.col] = true;
            if (measureWidth || scanMatch) {
                const QString t = QString::fromUtf8(cell.text);
                if (measureWidth)
                    colSuggestedWidth[cell.col] = std::max(colSuggestedWidth[cell.col], std::min(240, measureCellWidth(t)));
                if (scanMatch && !colMatched[cell.col] && cellMatches(t))
                    colMatched[cell.col] = true;
            }
        }
    }

    // Fallback when filtered view is empty: show active sheet's columns so header stays sensible.
    if (colUsed.empty() && m_activeSheet >= 0 && m_activeSheet < std::ssize(m_workbook->sheets)) {
        const auto& sheet = m_workbook->sheets[m_activeSheet];
        const std::size_t n = std::min<std::size_t>(sheet.rows.size(), 20);
        for (std::size_t r = 0; r < n; ++r) {
            for (const auto& cell : sheet.rows[r].cells) {
                ensureColCap(cell.col);
                colUsed[cell.col] = true;
                colSuggestedWidth[cell.col] = std::max(colSuggestedWidth[cell.col],
                    std::min(220, measureCellWidth(QString::fromUtf8(cell.text))));
            }
        }
    }

    m_columns.clear();
    for (std::size_t c = 0; c < colUsed.size(); ++c) {
        if (!colUsed[c])
            continue;
        ColumnInfo info;
        info.rawCol = static_cast<std::uint16_t>(c);
        info.letter = contenttable::excelColumnName(static_cast<int>(c));
        const int overrideWidth = m_userColWidths.value(static_cast<int>(c), 0);
        info.width = overrideWidth > 0 ? std::clamp(overrideWidth, 48, 600) : std::clamp(colSuggestedWidth[c], 72, 240);
        info.hasMatch = colMatched[c];
        m_columns.push_back(std::move(info));
    }

    refreshHeaderTitles();
    rebuildColumnsMetadata();
    endResetModel();
    emit layoutChangedSignal();
    emit selectionChanged();
}

void ContentTableModel::refreshHeaderTitles()
{
    for (auto& col : m_columns)
        col.title.clear();
    const tableproto::Row* hdrRow = findRowByNumber(m_activeSheet, resolvedHeaderRow(m_activeSheet));
    if (!hdrRow)
        return;
    std::size_t hIdx = 0;
    for (auto& col : m_columns) {
        while (hIdx < hdrRow->cells.size() && hdrRow->cells[hIdx].col < col.rawCol)
            ++hIdx;
        if (hIdx < hdrRow->cells.size() && hdrRow->cells[hIdx].col == col.rawCol)
            col.title = QString::fromUtf8(hdrRow->cells[hIdx].text);
    }
}

void ContentTableModel::rebuildColumnsMetadata()
{
    m_columnsVariant.clear();
    m_columnsVariant.reserve(static_cast<qsizetype>(m_columns.size()));
    int x = 0;
    for (int i = 0; i < std::ssize(m_columns); ++i) {
        m_columns[i].x = x;
        m_columnsVariant.append(QVariantMap {
            {u"col"_s, i},
            {u"rawCol"_s, static_cast<int>(m_columns[i].rawCol)},
            {u"letter"_s, m_columns[i].letter},
            {u"title"_s, m_columns[i].title},
            {u"width"_s, m_columns[i].width},
            {u"x"_s, x},
            {u"hasMatch"_s, m_columns[i].hasMatch},
        });
        x += m_columns[i].width;
    }
    m_totalWidth = x;
}

QVariant ContentTableModel::data(const QModelIndex& index, int role) const
{
    if (!m_workbook || !index.isValid() || index.row() < 0 || index.row() >= std::ssize(m_entries))
        return {};
    const Entry& e = m_entries[index.row()];
    switch (role) {
    case IsSection: return e.isSection;
    case SectionTitle: return e.sectionTitle;
    case SheetIndex: return e.sheetIndex;
    case RowNumber: return static_cast<int>(e.rowNumber);
    case SourceLine: return e.sourceLine;
    case Hit: return e.hit;
    case Current: return !e.isSection && e.sourceLine >= 0 && e.sourceLine == m_currentSourceLine;
    case IsHeader: return e.isHeader;
    case Location: {
        if (e.isSection)
            return e.sectionTitle;
        const QString sheetName = (e.sheetIndex >= 0 && e.sheetIndex < std::ssize(m_workbook->sheets))
            ? QString::fromUtf8(m_workbook->sheets[e.sheetIndex].name)
            : QString();
        return sheetName.isEmpty()
            ? ContentTableModel::tr("第 %1 行").arg(e.rowNumber)
            : ContentTableModel::tr("%1 · 第 %2 行").arg(sheetName).arg(e.rowNumber);
    }
    case Cells: {
        if (e.isSection || e.wbRowIndex < 0)
            return QVariantList {};
        const auto& row = m_workbook->sheets[e.sheetIndex].rows[e.wbRowIndex];
        QVariantList out;
        out.reserve(static_cast<qsizetype>(m_columns.size()));
        std::size_t cellIdx = 0;
        for (int c = 0; c < std::ssize(m_columns); ++c) {
            const std::uint16_t wantCol = m_columns[c].rawCol;
            while (cellIdx < row.cells.size() && row.cells[cellIdx].col < wantCol)
                ++cellIdx;
            if (cellIdx < row.cells.size() && row.cells[cellIdx].col == wantCol) {
                const QString text = QString::fromUtf8(row.cells[cellIdx].text);
                bool cellHit = false;
                const QString html = (e.hit || m_textView) ? highlightCell(text, &cellHit) : text.toHtmlEscaped();
                out.append(QVariantMap {
                    {u"text"_s, text},
                    {u"html"_s, html},
                    {u"hit"_s, cellHit},
                    {u"rawCol"_s, static_cast<int>(wantCol)},
                });
            } else {
                out.append(QVariantMap {
                    {u"text"_s, QString()},
                    {u"html"_s, QString()},
                    {u"hit"_s, false},
                    {u"rawCol"_s, static_cast<int>(wantCol)},
                });
            }
        }
        return out;
    }
    default:
        return {};
    }
}

void ContentTableModel::setCurrent(int sourceLine)
{
    const int before = indexOfSourceLine(m_currentSourceLine);
    m_currentSourceLine = sourceLine;
    const int after = indexOfSourceLine(m_currentSourceLine);
    if (before >= 0)
        emit dataChanged(index(before), index(before), {Current});
    if (after >= 0) {
        emit dataChanged(index(after), index(after), {Current});
        // Update dynamic sticky header to the navigated row's sheet in multi-sheet mode.
        if (m_entries[after].sheetIndex != m_activeSheet)
            setVisibleSheet(m_entries[after].sheetIndex);
    }
}

int ContentTableModel::indexOfSourceLine(int sourceLine) const
{
    if (sourceLine < 0)
        return -1;
    for (int i = 0; i < std::ssize(m_entries); ++i) {
        if (!m_entries[i].isSection && m_entries[i].sourceLine == sourceLine)
            return i;
    }
    return -1;
}

int ContentTableModel::firstMatchedColumnAt(int modelRow) const
{
    if (!m_workbook || modelRow < 0 || modelRow >= std::ssize(m_entries))
        return -1;
    const Entry& e = m_entries[modelRow];
    if (e.isSection || e.wbRowIndex < 0)
        return -1;
    const auto& row = m_workbook->sheets[e.sheetIndex].rows[e.wbRowIndex];
    std::size_t cellIdx = 0;
    for (int c = 0; c < std::ssize(m_columns); ++c) {
        const std::uint16_t wantCol = m_columns[c].rawCol;
        while (cellIdx < row.cells.size() && row.cells[cellIdx].col < wantCol)
            ++cellIdx;
        if (cellIdx < row.cells.size() && row.cells[cellIdx].col == wantCol) {
            if (cellMatches(QString::fromUtf8(row.cells[cellIdx].text)))
                return c;
        }
    }
    return -1;
}

int ContentTableModel::sourceLineAt(int modelRow) const
{
    if (modelRow < 0 || modelRow >= std::ssize(m_entries) || m_entries[modelRow].isSection)
        return -1;
    return m_entries[modelRow].sourceLine;
}

int ContentTableModel::sheetAt(int modelRow) const
{
    if (modelRow < 0 || modelRow >= std::ssize(m_entries))
        return -1;
    return m_entries[modelRow].sheetIndex;
}

int ContentTableModel::rowNumberAt(int modelRow) const
{
    if (modelRow < 0 || modelRow >= std::ssize(m_entries) || m_entries[modelRow].isSection)
        return 0;
    return static_cast<int>(m_entries[modelRow].rowNumber);
}

bool ContentTableModel::isSectionAt(int modelRow) const
{
    return modelRow >= 0 && modelRow < std::ssize(m_entries) && m_entries[modelRow].isSection;
}

QString ContentTableModel::cellTextAt(int modelRow, int displayCol) const
{
    if (!m_workbook || modelRow < 0 || modelRow >= std::ssize(m_entries)
        || displayCol < 0 || displayCol >= std::ssize(m_columns))
        return {};
    const Entry& e = m_entries[modelRow];
    if (e.isSection || e.wbRowIndex < 0)
        return {};
    const std::uint16_t rawCol = m_columns[displayCol].rawCol;
    const auto& cells = m_workbook->sheets[e.sheetIndex].rows[e.wbRowIndex].cells;
    const auto it = std::lower_bound(cells.begin(), cells.end(), rawCol,
        [](const tableproto::Cell& c, std::uint16_t target) { return c.col < target; });
    return it != cells.end() && it->col == rawCol ? QString::fromUtf8(it->text) : QString();
}

QString ContentTableModel::columnLetterAt(int displayCol) const
{
    if (displayCol < 0 || displayCol >= std::ssize(m_columns))
        return {};
    return m_columns[displayCol].letter;
}

int ContentTableModel::rawColumnAt(int displayCol) const
{
    if (displayCol < 0 || displayCol >= std::ssize(m_columns))
        return -1;
    return static_cast<int>(m_columns[displayCol].rawCol);
}

int ContentTableModel::columnX(int displayCol) const
{
    if (displayCol < 0 || displayCol >= std::ssize(m_columns))
        return 0;
    return m_columns[displayCol].x;
}

int ContentTableModel::columnWidth(int displayCol) const
{
    if (displayCol < 0 || displayCol >= std::ssize(m_columns))
        return 0;
    return m_columns[displayCol].width;
}

QString ContentTableModel::formatTsv(bool includeHeader, int singleModelRow, int* copiedRowsOut) const
{
    if (copiedRowsOut)
        *copiedRowsOut = 0;
    if (!m_workbook || m_columns.empty())
        return {};

    const auto rowToTsv = [&](const tableproto::Row& row) -> QString {
        QStringList fields;
        fields.reserve(static_cast<qsizetype>(m_columns.size()));
        std::size_t cellIdx = 0;
        for (const auto& col : m_columns) {
            while (cellIdx < row.cells.size() && row.cells[cellIdx].col < col.rawCol)
                ++cellIdx;
            if (cellIdx < row.cells.size() && row.cells[cellIdx].col == col.rawCol) {
                QString val = QString::fromUtf8(row.cells[cellIdx].text);
                val.replace(u'\t', u' ');
                val.replace(u'\n', u' ');
                fields.append(val);
            } else {
                fields.append(QString());
            }
        }
        return fields.join(u'\t');
    };

    QString out;
    int copiedDataRows = 0;

    if (singleModelRow >= 0) {
        if (singleModelRow >= std::ssize(m_entries) || m_entries[singleModelRow].isSection)
            return {};
        const Entry& e = m_entries[singleModelRow];
        const std::uint32_t hdrNum = includeHeader ? resolvedHeaderRow(e.sheetIndex) : 0u;
        if (hdrNum > 0 && hdrNum != e.rowNumber) {
            if (const auto* hdrRow = findRowByNumber(e.sheetIndex, hdrNum))
                out += rowToTsv(*hdrRow) + u'\n';
        }
        out += rowToTsv(m_workbook->sheets[e.sheetIndex].rows[e.wbRowIndex]) + u'\n';
        if (copiedRowsOut)
            *copiedRowsOut = 1;
        return out;
    }

    // Check whether exported rows span multiple distinct sheets.
    QSet<int> sheetsSeen;
    for (const Entry& e : m_entries) {
        if (!e.isSection)
            sheetsSeen.insert(e.sheetIndex);
    }
    const bool multiSheet = sheetsSeen.size() > 1;
    int lastSheet = -1;
    for (const Entry& e : m_entries) {
        if (e.isSection || e.wbRowIndex < 0)
            continue;
        if (e.sheetIndex != lastSheet) {
            lastSheet = e.sheetIndex;
            const std::uint32_t hdrNum = includeHeader ? resolvedHeaderRow(e.sheetIndex) : 0u;
            if (hdrNum > 0 && hdrNum != e.rowNumber) {
                if (const auto* hdrRow = findRowByNumber(e.sheetIndex, hdrNum)) {
                    if (multiSheet)
                        out += ContentTableModel::tr("工作表") + u'\t' + ContentTableModel::tr("行号") + u'\t';
                    out += rowToTsv(*hdrRow) + u'\n';
                }
            }
        }
        if (multiSheet) {
            out += QString::fromUtf8(m_workbook->sheets[e.sheetIndex].name) + u'\t'
                + QString::number(e.rowNumber) + u'\t';
        }
        out += rowToTsv(m_workbook->sheets[e.sheetIndex].rows[e.wbRowIndex]) + u'\n';
        ++copiedDataRows;
    }
    if (copiedRowsOut)
        *copiedRowsOut = copiedDataRows;
    return out;
}

QString ContentTableModel::formatColumnValues(int displayCol, int* copiedItemsOut) const
{
    if (copiedItemsOut)
        *copiedItemsOut = 0;
    if (!m_workbook || displayCol < 0 || displayCol >= std::ssize(m_columns))
        return {};
    const std::uint16_t rawCol = m_columns[displayCol].rawCol;
    QStringList out;
    for (const Entry& e : m_entries) {
        if (e.isSection || e.wbRowIndex < 0 || e.isHeader)
            continue;
        const auto& cells = m_workbook->sheets[e.sheetIndex].rows[e.wbRowIndex].cells;
        const auto it = std::lower_bound(cells.begin(), cells.end(), rawCol,
            [](const tableproto::Cell& c, std::uint16_t target) { return c.col < target; });
        if (it != cells.end() && it->col == rawCol) {
            const QString text = QString::fromUtf8(it->text);
            if (!text.isEmpty())
                out.append(text);
        }
    }
    if (copiedItemsOut)
        *copiedItemsOut = static_cast<int>(out.size());
    return out.isEmpty() ? QString() : out.join(u'\n') + u'\n';
}

void ContentTableModel::resizeColumn(int displayCol, int width)
{
    if (displayCol < 0 || displayCol >= std::ssize(m_columns))
        return;
    const int clamped = std::clamp(width, 48, 600);
    if (m_columns[displayCol].width == clamped)
        return;
    m_columns[displayCol].width = clamped;
    m_userColWidths.insert(static_cast<int>(m_columns[displayCol].rawCol), clamped);
    rebuildColumnsMetadata();
    emit layoutChangedSignal();
    emit columnWidthEdited(static_cast<int>(m_columns[displayCol].rawCol), clamped);
}

void ContentTableModel::autoFitColumn(int displayCol)
{
    if (!m_workbook || displayCol < 0 || displayCol >= std::ssize(m_columns))
        return;
    const std::uint16_t rawCol = m_columns[displayCol].rawCol;
    int best = std::max(72, measureCellWidth(m_columns[displayCol].title) + 18);
    int checked = 0;
    for (const Entry& e : m_entries) {
        if (e.isSection || e.wbRowIndex < 0)
            continue;
        const auto& cells = m_workbook->sheets[e.sheetIndex].rows[e.wbRowIndex].cells;
        const auto it = std::lower_bound(cells.begin(), cells.end(), rawCol,
            [](const tableproto::Cell& c, std::uint16_t target) { return c.col < target; });
        if (it != cells.end() && it->col == rawCol)
            best = std::max(best, measureCellWidth(QString::fromUtf8(it->text)));
        if (++checked >= 500)
            break;
    }
    resizeColumn(displayCol, std::clamp(best, 64, 420));
}

void ContentTableModel::setVisibleSheet(int sheetIndex)
{
    if (!m_workbook || sheetIndex < 0 || sheetIndex >= std::ssize(m_workbook->sheets) || m_activeSheet == sheetIndex)
        return;
    m_activeSheet = sheetIndex;
    refreshHeaderTitles();
    rebuildColumnsMetadata();
    emit layoutChangedSignal();
}

void ContentTableModel::setSelection(int modelRow, int displayCol)
{
    if (m_selectedRow == modelRow && m_selectedCol == displayCol)
        return;
    m_selectedRow = modelRow;
    m_selectedCol = displayCol;
    emit selectionChanged();
}

} // namespace ws

#include "moc_ContentTable.cpp"
