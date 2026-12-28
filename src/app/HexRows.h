#pragma once

#include <QAbstractListModel>
#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringView>
#include <QtQml/qqmlregistration.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace ws {

// Raw binary preview (GitHub #895): the first 256 KB of a binary file formatted
// lazily on demand into offset + grouped hex + ASCII rows. Only the raw bytes
// stay in memory (<= 256 KB), never pre-allocated QString rows, and the file
// handle is closed immediately after reading so builds and flashers are never
// blocked.
inline constexpr std::size_t kHexPreviewBytes = 256u << 10;

// Extensions that represent raw binary / firmware / memory dumps and open
// directly in hex view rather than the generic file-info card.
bool isHexBinarySuffix(QStringView suffix) noexcept;

struct HexReadResult {
    QByteArray bytes;
    qint64 totalBytes = 0;
    unsigned long error = 0; // Win32 error; 0 on success

    bool ok() const noexcept { return error == 0; }
    bool truncated() const noexcept { return bytes.size() < totalBytes; }
};

// Reads up to `maxBytes` from `path` with full sharing and closes the handle
// before returning. Never recalls cloud-only files.
HexReadResult readHexHead(const std::wstring& path, std::size_t maxBytes = kHexPreviewBytes);

class HexRows : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by FilePreview")
    Q_PROPERTY(int bytesPerRow READ bytesPerRow WRITE setBytesPerRow NOTIFY layoutChanged FINAL)
    Q_PROPERTY(int byteCount READ byteCount NOTIFY contentReset FINAL)
    Q_PROPERTY(qint64 totalBytes READ totalBytes NOTIFY contentReset FINAL)
    Q_PROPERTY(bool truncated READ truncated NOTIFY contentReset FINAL)
    Q_PROPERTY(QString hexHeader READ hexHeader NOTIFY layoutChanged FINAL)
    Q_PROPERTY(int offsetChars READ offsetChars CONSTANT FINAL)
    Q_PROPERTY(int hexStart READ hexStart CONSTANT FINAL)
    Q_PROPERTY(int asciiStart READ asciiStart NOTIFY layoutChanged FINAL)

public:
    enum Role { RowTextRole = Qt::UserRole + 1, OffsetRole, HexRole, AsciiRole };

    explicit HexRows(QObject* parent = nullptr)
        : QAbstractListModel(parent)
    {
    }

    void reset(QByteArray bytes, qint64 totalBytes);
    void clear();

    int bytesPerRow() const noexcept { return m_bytesPerRow; }
    void setBytesPerRow(int count);

    int byteCount() const noexcept { return static_cast<int>(m_bytes.size()); }
    qint64 totalBytes() const noexcept { return m_totalBytes; }
    bool truncated() const noexcept { return m_bytes.size() < m_totalBytes; }

    static constexpr int offsetChars() noexcept { return 8; }
    static constexpr int hexStart() noexcept { return 10; } // 8 offset + 2 spaces
    int hexChars() const noexcept { return m_bytesPerRow * 3; } // 48 for 16 bytes, 24 for 8 bytes
    int asciiStart() const noexcept { return hexStart() + hexChars() + 2; } // 60 for 16 bytes, 36 for 8 bytes

    QString hexHeader() const;

    // One formatted line: "00000000  00 01 ... 07  08 ... 0F  ················".
    Q_INVOKABLE QString rowText(int row) const;
    // LineHighlighter spans (start, length, kind):
    //   kind 0 = muted (offset column, non-printable '·' dots in ASCII)
    //   kind 1 = secondary (00 hex bytes, printable ASCII characters)
    // Non-zero hex bytes remain in the default primary text colour.
    Q_INVOKABLE QList<int> spansAt(int row) const;

    QString textRange(int firstRow, int firstPos, int lastRow, int lastPos) const;
    QString allText() const;

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

signals:
    void layoutChanged();
    void contentReset();

private:
    QString offsetText(int row) const;
    QString hexText(int row) const;
    QString asciiText(int row) const;

    QByteArray m_bytes;
    qint64 m_totalBytes = 0;
    int m_bytesPerRow = 16;
};

} // namespace ws
