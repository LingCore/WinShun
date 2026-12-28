#include "HexRows.h"

#include "Win32Util.h"

#include <windows.h>

#include <algorithm>
#include <array>

using namespace Qt::StringLiterals;

namespace ws {

namespace {

constexpr char16_t kHexDigits[16] {u'0', u'1', u'2', u'3', u'4', u'5', u'6', u'7', u'8', u'9', u'A', u'B', u'C', u'D', u'E', u'F'};
constexpr QChar kNonPrintableDot(0x00B7); // middle dot '·', distinct from literal '.'

void writeOffset(QChar* out, std::uint32_t offset) noexcept
{
    for (int i = 7; i >= 0; --i) {
        out[i] = QChar(kHexDigits[offset & 0xFu]);
        offset >>= 4;
    }
}

void appendSpan(QList<int>& spans, int start, int length, int kind)
{
    if (length <= 0)
        return;
    if (spans.size() >= 3 && spans[spans.size() - 1] == kind
        && spans[spans.size() - 3] + spans[spans.size() - 2] == start) {
        spans[spans.size() - 2] += length;
        return;
    }
    spans << start << length << kind;
}

} // namespace

bool isHexBinarySuffix(QStringView suffix) noexcept
{
    static constexpr std::array<QStringView, 12> kTypes {
        u"bin", u"rom", u"fw", u"img", u"raw", u"uf2", u"dfu", u"eep", u"bit", u"rbf", u"sof", u"pof",
    };
    return std::ranges::any_of(kTypes, [&](QStringView ext) { return suffix.compare(ext, Qt::CaseInsensitive) == 0; });
}

HexReadResult readHexHead(const std::wstring& path, std::size_t maxBytes)
{
    HexReadResult result;
    const win32::UniqueHandle file(::CreateFileW(win32::longPath(path).c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_NO_RECALL, nullptr));
    if (!file.valid()) {
        result.error = ::GetLastError();
        return result;
    }
    LARGE_INTEGER fileSize {};
    if (!::GetFileSizeEx(file.get(), &fileSize)) {
        result.error = ::GetLastError();
        return result;
    }
    result.totalBytes = std::max<qint64>(0, fileSize.QuadPart);
    const std::size_t want = static_cast<std::size_t>(std::min<std::uint64_t>(static_cast<std::uint64_t>(result.totalBytes), maxBytes));
    if (want == 0)
        return result;
    result.bytes.resize(static_cast<qsizetype>(want));
    std::size_t got = 0;
    while (got < want) {
        DWORD n = 0;
        const DWORD ask = static_cast<DWORD>(std::min<std::size_t>(want - got, 1u << 20));
        if (!::ReadFile(file.get(), result.bytes.data() + got, ask, &n, nullptr)) {
            result.error = ::GetLastError();
            result.bytes.clear();
            return result;
        }
        if (n == 0)
            break;
        got += n;
    }
    result.bytes.resize(static_cast<qsizetype>(got));
    if (static_cast<qint64>(got) > result.totalBytes)
        result.totalBytes = static_cast<qint64>(got);
    return result;
}

void HexRows::reset(QByteArray bytes, qint64 totalBytes)
{
    beginResetModel();
    m_bytes = std::move(bytes);
    m_totalBytes = std::max<qint64>(totalBytes, m_bytes.size());
    endResetModel();
    emit contentReset();
}

void HexRows::clear()
{
    if (m_bytes.isEmpty() && m_totalBytes == 0)
        return;
    beginResetModel();
    m_bytes.clear();
    m_bytes.squeeze();
    m_totalBytes = 0;
    endResetModel();
    emit contentReset();
}

void HexRows::setBytesPerRow(int count)
{
    const int normalized = count <= 8 ? 8 : 16;
    if (m_bytesPerRow == normalized)
        return;
    beginResetModel();
    m_bytesPerRow = normalized;
    endResetModel();
    emit layoutChanged();
}

QString HexRows::hexHeader() const
{
    return m_bytesPerRow == 8 ? u"00 01 02 03  04 05 06 07"_s
                              : u"00 01 02 03 04 05 06 07  08 09 0A 0B 0C 0D 0E 0F"_s;
}

int HexRows::rowCount(const QModelIndex& parent) const
{
    if (parent.isValid() || m_bytes.isEmpty())
        return 0;
    return static_cast<int>((m_bytes.size() + m_bytesPerRow - 1) / m_bytesPerRow);
}

QString HexRows::offsetText(int row) const
{
    QString text(offsetChars(), Qt::Uninitialized);
    writeOffset(text.data(), static_cast<std::uint32_t>(row) * static_cast<std::uint32_t>(m_bytesPerRow));
    return text;
}

QString HexRows::hexText(int row) const
{
    const qsizetype start = static_cast<qsizetype>(row) * m_bytesPerRow;
    if (start < 0 || start >= m_bytes.size())
        return {};
    const qsizetype count = std::min<qsizetype>(m_bytesPerRow, m_bytes.size() - start);
    const int half = m_bytesPerRow / 2;
    QString text(hexChars(), u' ');
    QChar* out = text.data();
    const auto* raw = reinterpret_cast<const unsigned char*>(m_bytes.constData() + start);
    for (qsizetype i = 0; i < count; ++i) {
        const qsizetype pos = i * 3 + (i >= half ? 1 : 0);
        out[pos] = QChar(kHexDigits[raw[i] >> 4]);
        out[pos + 1] = QChar(kHexDigits[raw[i] & 0xFu]);
    }
    return text;
}

QString HexRows::asciiText(int row) const
{
    const qsizetype start = static_cast<qsizetype>(row) * m_bytesPerRow;
    if (start < 0 || start >= m_bytes.size())
        return {};
    const qsizetype count = std::min<qsizetype>(m_bytesPerRow, m_bytes.size() - start);
    QString text(count, Qt::Uninitialized);
    QChar* out = text.data();
    const auto* raw = reinterpret_cast<const unsigned char*>(m_bytes.constData() + start);
    for (qsizetype i = 0; i < count; ++i)
        out[i] = raw[i] >= 0x20 && raw[i] <= 0x7E ? QChar(static_cast<char16_t>(raw[i])) : kNonPrintableDot;
    return text;
}

QString HexRows::rowText(int row) const
{
    const qsizetype start = static_cast<qsizetype>(row) * m_bytesPerRow;
    if (row < 0 || start >= m_bytes.size())
        return {};
    const qsizetype count = std::min<qsizetype>(m_bytesPerRow, m_bytes.size() - start);
    const int half = m_bytesPerRow / 2;
    const int asciiAt = asciiStart();
    QString line(asciiAt + count, u' ');
    QChar* out = line.data();
    writeOffset(out, static_cast<std::uint32_t>(start));
    const auto* raw = reinterpret_cast<const unsigned char*>(m_bytes.constData() + start);
    for (qsizetype i = 0; i < count; ++i) {
        const unsigned char b = raw[i];
        const qsizetype hexPos = hexStart() + i * 3 + (i >= half ? 1 : 0);
        out[hexPos] = QChar(kHexDigits[b >> 4]);
        out[hexPos + 1] = QChar(kHexDigits[b & 0xFu]);
        out[asciiAt + i] = b >= 0x20 && b <= 0x7E ? QChar(static_cast<char16_t>(b)) : kNonPrintableDot;
    }
    return line;
}

QList<int> HexRows::spansAt(int row) const
{
    const qsizetype start = static_cast<qsizetype>(row) * m_bytesPerRow;
    if (row < 0 || start >= m_bytes.size())
        return {};
    const qsizetype count = std::min<qsizetype>(m_bytesPerRow, m_bytes.size() - start);
    const int half = m_bytesPerRow / 2;
    const int asciiAt = asciiStart();
    const auto* raw = reinterpret_cast<const unsigned char*>(m_bytes.constData() + start);

    QList<int> spans;
    spans.reserve(18);
    // Offset column: muted (kind 0).
    appendSpan(spans, 0, offsetChars(), 0);
    // Zero bytes in hex column: secondary (kind 1), coalescing contiguous runs.
    int zeroStart = -1;
    int zeroEnd = -1;
    for (qsizetype i = 0; i < count; ++i) {
        const int pos = hexStart() + static_cast<int>(i) * 3 + (i >= half ? 1 : 0);
        if (raw[i] == 0) {
            if (zeroStart < 0)
                zeroStart = pos;
            zeroEnd = pos + 2;
        } else if (zeroStart >= 0) {
            appendSpan(spans, zeroStart, zeroEnd - zeroStart, 1);
            zeroStart = -1;
        }
    }
    if (zeroStart >= 0)
        appendSpan(spans, zeroStart, zeroEnd - zeroStart, 1);
    // ASCII column: printable chars secondary (kind 1), non-printable dots muted (kind 0).
    for (qsizetype i = 0; i < count; ++i) {
        const int kind = raw[i] >= 0x20 && raw[i] <= 0x7E ? 1 : 0;
        appendSpan(spans, asciiAt + static_cast<int>(i), 1, kind);
    }
    return spans;
}

QString HexRows::textRange(int firstRow, int firstPos, int lastRow, int lastPos) const
{
    const int rows = rowCount();
    if (rows == 0)
        return {};
    firstRow = std::clamp(firstRow, 0, rows - 1);
    lastRow = std::clamp(lastRow, 0, rows - 1);
    if (firstRow > lastRow)
        return {};
    QString out;
    out.reserve(static_cast<qsizetype>(lastRow - firstRow + 1) * (asciiStart() + m_bytesPerRow + 1));
    for (int row = firstRow; row <= lastRow; ++row) {
        if (row > firstRow)
            out += u'\n';
        const QString line = rowText(row);
        const int from = row == firstRow ? std::clamp(firstPos, 0, static_cast<int>(line.size())) : 0;
        const int to = row == lastRow ? std::clamp(lastPos, from, static_cast<int>(line.size())) : static_cast<int>(line.size());
        out += QStringView(line).mid(from, to - from);
    }
    return out;
}

QString HexRows::allText() const
{
    const int rows = rowCount();
    if (rows == 0)
        return {};
    const QString last = rowText(rows - 1);
    return textRange(0, 0, rows - 1, static_cast<int>(last.size()));
}

QVariant HexRows::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= rowCount())
        return {};
    switch (role) {
    case RowTextRole: return rowText(index.row());
    case OffsetRole: return offsetText(index.row());
    case HexRole: return hexText(index.row());
    case AsciiRole: return asciiText(index.row());
    default: return {};
    }
}

QHash<int, QByteArray> HexRows::roleNames() const
{
    return {{RowTextRole, "rowText"}, {OffsetRole, "offset"}, {HexRole, "hex"}, {AsciiRole, "ascii"}};
}

} // namespace ws

#include "moc_HexRows.cpp"
