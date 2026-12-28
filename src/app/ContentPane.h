#pragma once

#include "ContentDetails.h"
#include "ContentReport.h"
#include "ContentTable.h"
#include "FilePreview.h"
#include "SearchEngine.h"

#include <QAbstractListModel>
#include <QColor>
#include <QPointer>
#include <QTimer>
#include <QVariantList>
#include <QWindow>
#include <QtQml/qqmlregistration.h>
#include <atomic>
#include <functional>
#include <memory>

class QQuickItem;
namespace ws {
class ComWorker;
class IndexService;

class ContentLines final : public QAbstractListModel {
    Q_OBJECT
public:
    enum Role { Value = Qt::UserRole + 1, Html, Location, Heading, Hit, Current, SourceLine, Number };
    explicit ContentLines(QObject* parent = nullptr) : QAbstractListModel(parent) { }
    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    void assign(std::shared_ptr<const contentdetails::Matches> matches, std::vector<int> rows,
        std::vector<int> visibleMatches, QColor color, bool bold,
        std::shared_ptr<const std::vector<contentdetails::Match>> refinements = {});
    void setCurrent(int sourceLine);
    int indexOf(int sourceLine) const;
    int sourceLineAt(int row) const { return row >= 0 && row < std::ssize(m_rows) ? m_rows[row] : -1; }
    QString plainText() const;
    static QString location(const contentdetails::Document& doc, int line);
private:
    std::shared_ptr<const contentdetails::Matches> m_matches;
    std::vector<int> m_rows;
    std::vector<int> m_visibleMatches;
    std::shared_ptr<const std::vector<contentdetails::Match>> m_refinements;
    QColor m_color;
    bool m_bold = true;
    int m_current = -1;
};

// The panel's optional details. The two workers own their caches/extractor;
// ordinary searches never acquire this data or wait for these tasks.
class ContentPane final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by the launcher")
    Q_PROPERTY(bool opened READ opened WRITE setOpened NOTIFY preferencesChanged FINAL)
    Q_PROPERTY(int preferredWidth READ preferredWidth WRITE setPreferredWidth NOTIFY preferencesChanged FINAL)
    Q_PROPERTY(int preferredHeight READ preferredHeight WRITE setPreferredHeight NOTIFY preferencesChanged FINAL)
    Q_PROPERTY(QString layout READ layout WRITE setLayout NOTIFY preferencesChanged FINAL)
    Q_PROPERTY(bool focused READ focused WRITE setFocused NOTIFY preferencesChanged FINAL)
    Q_PROPERTY(int fontScale READ fontScale WRITE setFontScale NOTIFY preferencesChanged FINAL)
    Q_PROPERTY(bool tabular READ tabular NOTIFY changed FINAL)
    Q_PROPERTY(bool hasTable READ hasTable NOTIFY changed FINAL)
    Q_PROPERTY(bool tableMode READ tableMode WRITE setTableMode NOTIFY preferencesChanged FINAL)
    Q_PROPERTY(bool copyWithHeader READ copyWithHeader WRITE setCopyWithHeader NOTIFY preferencesChanged FINAL)
    Q_PROPERTY(QString copyFeedback READ copyFeedback NOTIFY copyFeedbackChanged FINAL)
    Q_PROPERTY(bool wordWrap READ wordWrap WRITE setWordWrap NOTIFY changed FINAL)
    Q_PROPERTY(int tab READ tab WRITE setTab NOTIFY preferencesChanged FINAL)
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged FINAL)
    Q_PROPERTY(bool busy READ busy NOTIFY changed FINAL)
    Q_PROPERTY(QString path READ path NOTIFY changed FINAL)
    Q_PROPERTY(QString title READ title NOTIFY changed FINAL)
    Q_PROPERTY(QString message READ message NOTIFY changed FINAL)
    Q_PROPERTY(QString matchStatus READ matchStatus NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList terms READ terms NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList sheets READ sheets NOTIFY changed FINAL)
    Q_PROPERTY(int sheet READ sheet WRITE setSheet NOTIFY changed FINAL)
    Q_PROPERTY(int context READ context WRITE setContext NOTIFY changed FINAL)
    Q_PROPERTY(QAbstractItemModel* hits READ hits CONSTANT FINAL)
    Q_PROPERTY(QAbstractItemModel* textLines READ textLines CONSTANT FINAL)
    Q_PROPERTY(ws::ContentTableModel* hitTable READ hitTable CONSTANT FINAL)
    Q_PROPERTY(ws::ContentTableModel* textTable READ textTable CONSTANT FINAL)
    Q_PROPERTY(QString summary READ summary NOTIFY summaryChanged FINAL)
    Q_PROPERTY(QVariantList groups READ groups NOTIFY summaryChanged FINAL)
    Q_PROPERTY(bool reporting READ reporting NOTIFY reportChanged FINAL)
    Q_PROPERTY(bool reportReady READ reportReady NOTIFY reportChanged FINAL)
    Q_PROPERTY(QString reportStatus READ reportStatus NOTIFY reportChanged FINAL)
    Q_PROPERTY(QString reportPreview READ reportPreview NOTIFY reportChanged FINAL)
    Q_PROPERTY(QVariantMap reportOptions READ reportOptions NOTIFY reportChanged FINAL)
    // The 预览 tab's: what the launcher's own preview shows, here in the
    // page (a picture, text, a document's handler, or what is known; GitHub #224).
    Q_PROPERTY(ws::FilePreview* filePreview READ filePreview CONSTANT FINAL)
    Q_PROPERTY(QColor highlightColor READ highlightColor WRITE setHighlightColor NOTIFY changed FINAL)
    // The style's match weight (Theme.matchWeight): bold from DemiBold up.
    Q_PROPERTY(int highlightWeight READ highlightWeight WRITE setHighlightWeight NOTIFY changed FINAL)
    Q_PROPERTY(QString filterText READ filterText NOTIFY changed FINAL)
    Q_PROPERTY(bool matchCase READ matchCase NOTIFY changed FINAL)
    Q_PROPERTY(bool wholeWord READ wholeWord NOTIFY changed FINAL)
    Q_PROPERTY(bool regex READ regex NOTIFY changed FINAL)
public:
    // What the details are of: a file's row, or a plugin's (GitHub #202).
    struct Subject {
        QString key; // the row: a file's path, a plugin row's (winshun-plugin:…); empty: none
        QString file; // what is read: the file's path, the file a plugin's row opens or names
        QString title; // the header; empty: the file's name
        // A plugin's details as text, in place of a file; `cut`: only the
        // start of what it gave (plugin::kMaxDetailsText).
        std::shared_ptr<const QString> text;
        bool cut = false;
        QString message; // nothing to read, and why (still asked for: `waiting`)
        bool waiting = false;
        friend bool operator==(const Subject&, const Subject&) = default;
    };
    explicit ContentPane(IndexService* index, QObject* parent = nullptr);
    ~ContentPane() override;
    void loadPreferences(const QString& file);
    void update(SearchEngine::Request request, const QString& words, const QString& key,
        SearchResults files, SearchResults selected, const Subject& current,
        int scanned, int total, bool complete, bool searching, const ContentLeftOut& leftOut, int pluginRows = 0);
    static constexpr int PreviewTab = 3; // the tabs: 摘要, 匹配, 文本, 预览, 报告
    bool opened() const { return m_opened; }
    void setOpened(bool value);
    int preferredWidth() const { return m_width; }
    void setPreferredWidth(int value);
    int preferredHeight() const { return m_height; }
    void setPreferredHeight(int value);
    QString layout() const { return m_layout; }
    void setLayout(const QString& value);
    Q_INVOKABLE void toggleLayout();
    bool focused() const { return m_focused; }
    void setFocused(bool value);
    Q_INVOKABLE void toggleFocused();
    int fontScale() const { return m_fontScale; }
    void setFontScale(int value);
    Q_INVOKABLE void adjustFontScale(int delta);
    bool tabular() const;
    bool hasTable() const;
    bool tableMode() const { return m_tableMode; }
    void setTableMode(bool value);
    Q_INVOKABLE void toggleTableMode();
    bool copyWithHeader() const { return m_copyWithHeader; }
    void setCopyWithHeader(bool value);
    QString copyFeedback() const { return m_copyFeedback; }
    // What is copied goes here in place of the clipboard: a test's must not cost the user what they copied.
    void setCopier(std::function<void(const QString&)> copier) { m_copier = std::move(copier); }
    bool wordWrap() const;
    void setWordWrap(bool value);
    int tab() const { return m_tab; }
    void setTab(int value);
    bool active() const { return m_active; }
    void setActive(bool value);
    bool busy() const { return m_busy; }
    QString path() const { return m_path; }
    QString title() const;
    QString message() const { return m_message; }
    QString matchStatus() const;
    QVariantList terms() const;
    QVariantList sheets() const;
    int sheet() const { return m_sheet; }
    void setSheet(int value);
    int context() const { return m_context; }
    void setContext(int value);
    QAbstractItemModel* hits() { return &m_hits; }
    QAbstractItemModel* textLines() { return &m_text; }
    ContentTableModel* hitTable() { return &m_hitTable; }
    ContentTableModel* textTable() { return &m_textTable; }
    QString summary() const { return m_summary; }
    QVariantList groups() const { auto out = m_countGroups; out.append(m_groups); return out; }
    bool reporting() const { return m_reporting; }
    bool reportReady() const { return bool(m_report); }
    QString reportStatus() const { return m_reportStatus; }
    QString reportPreview() const { return m_reportPreview; }
    std::shared_ptr<const contentreport::Report> reportSnapshot() const { return m_report; }
    QVariantMap reportOptions() const;
    FilePreview* filePreview() const { return m_filePreview.get(); }
    void setResultPreview(bool enabled, std::optional<FilePreview::Item> item = std::nullopt);
    bool isPreviewingResult(const QString& path) const;
    // Text files besides the usual ones, shown as text (the content search's kinds).
    void setTextExtensions(const QStringList& extensions);
    // Shows a file's matches, text or preview now (a plugin's details are asked for then).
    bool showsDetails() const { return m_active && m_opened && m_tab >= 1 && m_tab <= 3; }
    QColor highlightColor() const { return m_color; }
    QString filterText() const { return m_filter.text; }
    bool matchCase() const { return m_filter.matchCase; }
    bool wholeWord() const { return m_filter.wholeWord; }
    bool regex() const { return m_filter.regex; }
    void setHighlightColor(const QColor& color);
    int highlightWeight() const { return m_weight; }
    void setHighlightWeight(int weight);
    Q_INVOKABLE void setFilter(const QString& text, bool matchCase, bool wholeWord, bool regex);
    Q_INVOKABLE void toggleTerm(int index);
    Q_INVOKABLE void nextMatch(int delta);
    Q_INVOKABLE void activateLine(int row, bool textView = false);
    Q_INVOKABLE void selectLine(int row, bool textView = false);
    Q_INVOKABLE void openCurrent();
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void copyText(bool matchesOnly);
    Q_INVOKABLE void copyTableCell(int row, int col, bool textView = false);
    Q_INVOKABLE void copyTableRow(int row, bool textView = false, bool withHeader = false);
    Q_INVOKABLE void copyTableColumn(int col, bool textView = false);
    Q_INVOKABLE void setTableHeaderRow(int sheetIndex, int rowNumber);
    Q_INVOKABLE void selectTableCell(int row, int col, bool textView = false);
    Q_INVOKABLE void activateTableRow(int row, bool textView = false);
    Q_INVOKABLE void prepareReport(bool selectedOnly, bool allFiles, bool includeFiles, bool includeMatches, bool context);
    Q_INVOKABLE void setReportOptions(int scope, bool includeFiles, bool includeMatches, bool context);
    Q_INVOKABLE void cancelReport();
    Q_INVOKABLE void copyReport();
    Q_INVOKABLE void saveReport(int format);
    Q_INVOKABLE void printReport();
    // Called only by the preview tab: its page, while it is there.
    Q_INVOKABLE void setPreviewArea(QQuickItem* area, bool dark);
    Q_INVOKABLE void movePreview();
    void closePreview();
    // Lets go of the decoded text and tables of files no longer on show (a
    // file's bytes are on disk): the app giving memory back, or the pane's
    // tab moving away from the details' ones.
    void releaseMemory();
    // The 预览 tab is on show (the page laid out, its window visible).
    bool previewShown() const;
    bool ownsForeground() const;
    std::optional<QRect> previewRect() const;
    bool modalOperation() const { return m_dialogOpen; }
    void setWindow(QWindow* window) { m_window = window; }
    void setContentIndexEnabled(bool enabled) { m_indexEnabled = enabled; }
signals:
    void preferencesChanged();
    void activeChanged();
    void changed();
    void summaryChanged();
    void reportChanged();
    void copyFeedbackChanged();
    void positionRequested(int hitRow, int textRow);
    void tableCellRequested(int hitRow, int textRow, int hitCol, int textCol);
    // `key`: the Subject's, whose row it is (a plugin's opens as its permissions allow).
    void openRequested(const QString& key, const QString& path, int line);
private:
    struct Worker;
    void schedule();
    void load();
    void releaseDetailsCache();
    void releaseReportCache();
    void showRows();
    void flashCopyFeedback(const QString& text);
    void copyOut(const QString& text);
    void savePreferences();
    void buildReport(SearchResults files, bool full, bool complete, bool includeFiles, bool includeMatches, bool context);
    void startPreview();
    IndexService* m_index;
    QString m_stateFile;
    bool m_opened = true;
    bool m_active = false;
    int m_width = 420;
    int m_height = 420;
    QString m_layout = QStringLiteral("right");
    bool m_focused = false;
    int m_fontScale = 100;
    bool m_wrapText = true;
    bool m_wrapTable = false;
    bool m_tableMode = true;
    bool m_copyWithHeader = true;
    std::function<void(const QString&)> m_copier;
    QString m_copyFeedback;
    QTimer m_copyFeedbackTimer;
    int m_tab = 1;
    int m_sheet = -1;
    int m_context = 1;
    bool m_busy = false;
    QString m_path, m_message, m_key;
    Subject m_subject; // m_path: its file
    QStringList m_terms; // the texts of m_needles
    std::vector<ContentNeedle> m_needles; // what the search looks for (ContentPattern)
    std::vector<bool> m_enabled;
    contentdetails::Filter m_filter;
    ContentLines m_hits, m_text;
    ContentTableModel m_hitTable, m_textTable;
    std::shared_ptr<const tableproto::Workbook> m_workbook;
    QHash<int, int> m_headerOverrides;
    QHash<int, int> m_userColWidths;
    std::shared_ptr<const contentdetails::Matches> m_matches;
    contentdetails::Rows m_rows;
    int m_current = -1;
    QColor m_color;
    int m_weight = 700; // QFont::Bold
    QTimer m_debounce;
    SearchEngine::Request m_request;
    SearchResults m_files, m_selected;
    QString m_summary;
    QVariantList m_groups;
    QVariantList m_countGroups;
    ContentLeftOut m_auditLeftOut;
    std::vector<ContentNeedle> m_auditNeedles;
    bool m_snapshotComplete = false;
    bool m_indexEnabled = false;
    bool m_dialogOpen = false;
    QPointer<QWindow> m_window;
    bool m_reporting = false;
    QString m_reportStatus, m_reportPreview;
    QVariantMap m_reportOptions;
    std::shared_ptr<const contentreport::Report> m_report;
    std::unique_ptr<SearchEngine> m_audit;
    quint64 m_auditId = 0;
    SearchResults m_auditFiles;
    std::shared_ptr<Worker> m_detailState, m_reportState;
    std::unique_ptr<FilePreview> m_filePreview;
    bool m_resultPreview = false;
    std::optional<FilePreview::Item> m_previewItem;
    QPointer<QQuickItem> m_previewArea;
    bool m_dark = false;
    // Last: destroyed before the states and models tasks may use.
    std::unique_ptr<ComWorker> m_detailWorker, m_reportWorker;
};
} // namespace ws
