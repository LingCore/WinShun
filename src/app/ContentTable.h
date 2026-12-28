#pragma once

#include "ContentDetails.h"
#include "ContentPattern.h"
#include "TableProtocol.h"

#include <QAbstractListModel>
#include <QColor>
#include <QHash>
#include <QRegularExpression>
#include <QString>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace ws::contenttable {

bool isSpreadsheetSuffix(QStringView suffix);

// 0 -> "A", 25 -> "Z", 26 -> "AA".
QString excelColumnName(int col);

// RFC-4180 delimited parser (CSV / TSV) producing a single-sheet sparse Workbook
// from already-decoded file text (no IPC needed for plain-text tables).
std::shared_ptr<const tableproto::Workbook> parseDelimited(
    const QString& text, bool tsv, bool truncated, const std::function<bool()>& cancel = {});

// Heuristic header-row detector for a sheet: skips single-cell title banners
// and picks the first dense, predominantly text-label row; returns its 1-based
// row number, or 0 when no reliable header row is found.
std::uint32_t detectHeaderRow(const tableproto::Sheet& sheet);

} // namespace ws::contenttable

namespace ws {

// Virtualized row model for structured spreadsheet / CSV previews in ContentPane.
// Holds sparse row references and formats cell HTML on demand for visible rows.
class ContentTableModel final : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by ContentPane")
    Q_PROPERTY(QVariantList columns READ columns NOTIFY layoutChangedSignal FINAL)
    Q_PROPERTY(int totalWidth READ totalWidth NOTIFY layoutChangedSignal FINAL)
    Q_PROPERTY(int rowGutterWidth READ rowGutterWidth NOTIFY layoutChangedSignal FINAL)
    Q_PROPERTY(int activeSheet READ activeSheet NOTIFY layoutChangedSignal FINAL)
    Q_PROPERTY(QString activeSheetName READ activeSheetName NOTIFY layoutChangedSignal FINAL)
    Q_PROPERTY(int headerRowNumber READ headerRowNumber NOTIFY layoutChangedSignal FINAL)
    Q_PROPERTY(bool headerPinned READ headerPinned NOTIFY layoutChangedSignal FINAL)
    Q_PROPERTY(int selectedRow READ selectedRow NOTIFY selectionChanged FINAL)
    Q_PROPERTY(int selectedCol READ selectedCol NOTIFY selectionChanged FINAL)

public:
    enum Role {
        IsSection = Qt::UserRole + 1,
        SectionTitle,
        SheetIndex,
        RowNumber,
        SourceLine,
        Hit,
        Current,
        IsHeader,
        Location,
        Cells,
    };

    explicit ContentTableModel(QObject* parent = nullptr) : QAbstractListModel(parent) { }

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    QVariantList columns() const { return m_columnsVariant; }
    int totalWidth() const { return m_totalWidth; }
    int rowGutterWidth() const { return m_rowGutterWidth; }
    int activeSheet() const { return m_activeSheet; }
    QString activeSheetName() const;
    int headerRowNumber() const;
    bool headerPinned() const;
    int selectedRow() const { return m_selectedRow; }
    int selectedCol() const { return m_selectedCol; }

    void clear();
    void previewSheet(std::shared_ptr<const tableproto::Workbook> workbook, int sheet);
    void assign(std::shared_ptr<const tableproto::Workbook> workbook,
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
        const QHash<int, int>& userColWidths);

    void setCurrent(int sourceLine);
    int indexOfSourceLine(int sourceLine) const;
    int firstMatchedColumnAt(int modelRow) const;
    int sourceLineAt(int modelRow) const;
    int sheetAt(int modelRow) const;
    int rowNumberAt(int modelRow) const;
    bool isSectionAt(int modelRow) const;
    Q_INVOKABLE QString cellTextAt(int modelRow, int displayCol) const;
    QString columnLetterAt(int displayCol) const;
    int rawColumnAt(int displayCol) const;
    int columnX(int displayCol) const;
    int columnWidth(int displayCol) const;

    // Lossless TSV export preserving every active column (empty cells stay '\t').
    QString formatTsv(bool includeHeader, int singleModelRow = -1, int* copiedRowsOut = nullptr) const;
    // All non-empty values in one display column across displayed data rows.
    QString formatColumnValues(int displayCol, int* copiedItemsOut = nullptr) const;

    Q_INVOKABLE void resizeColumn(int displayCol, int width);
    Q_INVOKABLE void autoFitColumn(int displayCol);
    Q_INVOKABLE void setVisibleSheet(int sheetIndex);
    Q_INVOKABLE void setSelection(int modelRow, int displayCol);

signals:
    void layoutChangedSignal();
    void selectionChanged();
    void columnWidthEdited(int rawCol, int width);

private:
    struct Entry {
        bool isSection = false;
        int sheetIndex = 0; // index in m_workbook->sheets
        std::uint32_t rowNumber = 0; // 1-based real sheet row number
        int wbRowIndex = -1; // index in m_workbook->sheets[sheetIndex].rows
        int sourceLine = -1; // index in Document::lines (-1 when not mapped)
        bool hit = false;
        bool isHeader = false;
        QString sectionTitle;
    };
    struct ColumnInfo {
        std::uint16_t rawCol = 0;
        QString letter;
        QString title;
        int width = 100;
        int x = 0;
        bool hasMatch = false;
    };

    void rebuildColumnsMetadata();
    void refreshHeaderTitles();
    std::uint32_t resolvedHeaderRow(int sheetIndex) const;
    const tableproto::Row* findRowByNumber(int sheetIndex, std::uint32_t rowNumber) const;
    QString highlightCell(const QString& text, bool* matchedOut) const;
    bool cellMatches(const QString& text) const;
    int measureCellWidth(const QString& text) const;

    std::shared_ptr<const tableproto::Workbook> m_workbook;
    std::shared_ptr<const contentdetails::Matches> m_matches;
    std::vector<ContentNeedle> m_activeNeedles;
    QRegularExpression m_filterRegex;
    bool m_hasFilterRegex = false;
    QColor m_color;
    bool m_bold = true;
    int m_sheetFilter = -1;
    bool m_textView = false;

    std::vector<Entry> m_entries;
    std::vector<ColumnInfo> m_columns;
    QVariantList m_columnsVariant;
    int m_totalWidth = 0;
    int m_rowGutterWidth = 44;
    int m_activeSheet = 0;
    QHash<int, std::uint32_t> m_detectedHeaders;
    QHash<int, int> m_headerOverrides;
    QHash<int, int> m_userColWidths;
    int m_currentSourceLine = -1;
    int m_selectedRow = -1;
    int m_selectedCol = -1;
};

} // namespace ws
