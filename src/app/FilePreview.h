#pragma once

#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QImage>
#include <QJsonObject>
#include <QMutex>
#include <QObject>
#include <QPointer>
#include <QQuickImageProvider>
#include <QQuickTextDocument>
#include <QQuickWindow>
#include <QRect>
#include <QSize>
#include <QStringList>
#include <QStringListModel>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QVector>
#include <QtQml/qqmlregistration.h>

#include "ArchiveRows.h"
#include "ContentTable.h"
#include "FrameReveal.h"
#include "HexRows.h"
#include "MarkdownPreview.h"
#include "PdfPageModel.h"
#include "PictureFile.h"
#include "PreviewPlacement.h"
#include "Unc.h"

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

class QQmlEngine;
class QQuickItem;
class QScreen;
class QWindow;
using HWND = struct HWND__*;

namespace ws {

class ComWorker;
class PreviewHost;
namespace plugin {
class Catalog;
}
namespace preview {
struct SpreadsheetProbe;
}
namespace extpreview {
enum class Engine;
}

// A look at a result's file without opening it (Alt+P on a row, 预览 in its
// menu; the forum's #157, #162, #225): QuickLook (QL-Win) or Seer when one of
// them runs in the background and the settings leave it to them (预览方式:
// 自动), else Win顺's own window (PreviewWindow.qml): a picture (Windows
// Imaging Component decodes it, any format Windows reads), a video or a
// sound (played by Windows' media engine, VideoView), the start of a text file (decoded as the content search decodes), a document through
// the preview handler Explorer's preview pane uses (PreviewHost), a PDF none
// of those shows drawn page by page here (PdfPageModel, GitHub #813), else a
// large thumbnail and what is known of the file; a folder, its icon and
// what it holds.
//
// The launcher stays open and keeps the keyboard (the window never takes
// the focus): Alt+P again or the × closes the preview (Esc closes the
// launcher, and the preview comes back with it), the arrows show the next
// row's file in it (follow). Reading the file is never done on the GUI
// thread; a newer request makes an older one's result go unseen.
class FilePreview : public QObject {
    Q_OBJECT
    QML_ELEMENT
    friend struct preview::SpreadsheetProbe;
    QML_UNCREATABLE("Provided by the application")
    Q_PROPERTY(Kind kind READ kind NOTIFY contentChanged FINAL)
    Q_PROPERTY(QString name READ name NOTIFY contentChanged FINAL)
    Q_PROPERTY(QString path READ path NOTIFY contentChanged FINAL)
    Q_PROPERTY(QString iconUrl READ iconUrl NOTIFY contentChanged FINAL)
    // What the file is read from: its path, or the share behind a drive
    // letter this process does not have (GitHub #702).
    Q_PROPERTY(QString source READ source NOTIFY contentChanged FINAL)
    // A line under the name: the type, the size, when written, and per kind
    // the picture's size, the text's encoding ("UTF-8 · 120 行"), …
    Q_PROPERTY(QString summary READ summary NOTIFY contentChanged FINAL)
    Q_PROPERTY(QString narrowSummary READ narrowSummary NOTIFY contentChanged FINAL)
    // Picture: the decoded picture (pixels); Facts: a thumbnail or the icon;
    // Handler: likewise, under the handler's window until that has drawn.
    Q_PROPERTY(QString imageUrl READ imageUrl NOTIFY contentChanged FINAL)
    Q_PROPERTY(QSize imageSize READ imageSize NOTIFY contentChanged FINAL)
    // Text: a line a row, long ones in pieces (lineNumberAt: 0 for a piece
    // that goes on from the row before).
    Q_PROPERTY(QStringListModel* lines READ lines CONSTANT FINAL)
    Q_PROPERTY(int lineCount READ lineCount NOTIFY contentChanged FINAL)
    // Text (GitHub #291): changes with the text, for what QML asks row by
    // row (spansAt, marksAt); the first row with a word searched for in it
    // (-1: none), which the view brings into sight.
    Q_PROPERTY(int revision READ revision NOTIFY contentChanged FINAL)
    Q_PROPERTY(int firstMarkRow READ firstMarkRow NOTIFY contentChanged FINAL)
    // Facts: label, value, label, value …
    Q_PROPERTY(QStringList facts READ facts NOTIFY contentChanged FINAL)
    Q_PROPERTY(QString message READ message NOTIFY contentChanged FINAL) // Message: why nothing shows
    Q_PROPERTY(bool slow READ slow NOTIFY slowChanged FINAL) // Loading for a moment already
    // Loading for seconds (GitHub #307): the place the file is in does not
    // answer (a share gone, a disk asleep, a program holding the read back).
    Q_PROPERTY(bool stalled READ stalled NOTIFY slowChanged FINAL)
    // The window as large as the screen lets it be instead of the size the
    // file would like (enlargedPreview): the key in its header, a double
    // click on the header. Kept from one file to the next, and by whoever
    // owns it from one run to the next.
    Q_PROPERTY(bool enlarged READ enlarged WRITE setEnlarged NOTIFY enlargedChanged FINAL)
    Q_PROPERTY(bool textPicked READ hasSelection NOTIFY selectionChanged FINAL) // the header's 复制
    Q_PROPERTY(bool allTextPicked READ allSelected NOTIFY selectionChanged FINAL)
    Q_PROPERTY(bool hasText READ hasText NOTIFY contentChanged FINAL) // text or Markdown ready to select/copy (GitHub #755)
    // A document shown without its formatting (its text, or only what is
    // known of it): why, which PreviewBody says under it.
    Q_PROPERTY(Plain plain READ plain NOTIFY contentChanged FINAL)
    // Specific reason when plain === HandlerFailed or NoHandler (what failed and what to do).
    Q_PROPERTY(QString plainNote READ plainNote NOTIFY contentChanged FINAL)
    // Export WinShun-diagnostics.zip straight from a failed preview.
    Q_PROPERTY(bool canExportDiagnostics READ canExportDiagnostics NOTIFY diagnosticsChanged FINAL)
    Q_PROPERTY(bool diagnosticsBusy READ diagnosticsBusy NOTIFY diagnosticsChanged FINAL)
    Q_PROPERTY(QString diagnosticsNotice READ diagnosticsNotice NOTIFY diagnosticsChanged FINAL)
    // A Markdown file (GitHub #691): shown laid out unless its user chose
    // the source (toggleMarkdownSource) or words searched for are in it
    // (the source's lines mark them); `markdown`: it can be laid out.
    Q_PROPERTY(bool markdown READ markdown NOTIFY contentChanged FINAL)
    Q_PROPERTY(bool markdownRendered READ markdownRendered NOTIFY contentChanged FINAL)
    Q_PROPERTY(QString markdownText READ markdownText NOTIFY contentChanged FINAL)
    Q_PROPERTY(QUrl markdownBase READ markdownBase NOTIFY contentChanged FINAL) // its folder
    Q_PROPERTY(int markdownBlockCount READ markdownBlockCount NOTIFY contentChanged FINAL)
    Q_PROPERTY(QVariantList markdownHeadings READ markdownHeadings NOTIFY contentChanged FINAL)
    Q_PROPERTY(bool markdownOutline READ markdownOutline NOTIFY markdownOutlineChanged FINAL)
    // Archive (GitHub #739): the tree of what is inside it, a folder a click
    // opens or closes (toggleArchiveFolder); what the archive holds in all
    // ("3 个文件夹，12 个文件 · 解压后 4.1 MB"); and what is not all there is
    // to say of it (cut short, names hidden, a password).
    Q_PROPERTY(QAbstractItemModel* archiveRows READ archiveRows CONSTANT FINAL)
    Q_PROPERTY(QStringList folderThumbnails READ folderThumbnails NOTIFY contentChanged FINAL)
    Q_PROPERTY(QString archiveSummary READ archiveSummary NOTIFY contentChanged FINAL)
    Q_PROPERTY(QString archiveNote READ archiveNote NOTIFY contentChanged FINAL)
    // A picture in the archive, shown where its list was (官网 66d5f578): which
    // of its archivePictureCount (in the list's order; -1: the list shows), its
    // name, its picture once read (else none), or why it cannot be shown.
    Q_PROPERTY(QString archiveDocument READ archiveDocument NOTIFY contentChanged FINAL)
    Q_PROPERTY(int archivePicture READ archivePicture NOTIFY archivePictureChanged FINAL)
    Q_PROPERTY(int archivePictureCount READ archivePictureCount NOTIFY contentChanged FINAL)
    Q_PROPERTY(QString archivePictureName READ archivePictureName NOTIFY archivePictureChanged FINAL)
    Q_PROPERTY(QString archivePictureUrl READ archivePictureUrl NOTIFY archivePictureChanged FINAL)
    Q_PROPERTY(QString archivePictureNote READ archivePictureNote NOTIFY archivePictureChanged FINAL)
    // Pages (GitHub #813): a PDF's, laid out for PdfPreview.qml. `paged`: it is
    // one shown so, or its text in place of them (togglePages).
    Q_PROPERTY(ws::PdfPageModel* pages READ pages CONSTANT FINAL)
    Q_PROPERTY(bool paged READ paged NOTIFY contentChanged FINAL)
    Q_PROPERTY(bool spreadsheet READ spreadsheet NOTIFY contentChanged FINAL)
    Q_PROPERTY(bool tableMode READ tableMode NOTIFY contentChanged FINAL)
    Q_PROPERTY(ws::ContentTableModel* tableModel READ tableModel NOTIFY contentChanged FINAL)
    Q_PROPERTY(QStringList sheetNames READ sheetNames NOTIFY contentChanged FINAL)
    Q_PROPERTY(ws::HexRows* hexRows READ hexRows CONSTANT FINAL)
    Q_PROPERTY(bool hexAvailable READ hexAvailable NOTIFY contentChanged FINAL)
    Q_PROPERTY(bool hexMode READ hexMode NOTIFY contentChanged FINAL)
    // Sidebar page thumbnails for multi-page PDFs (togglePdfThumbnails), kept
    // across previews; auto-hidden when the preview area is too narrow.
    Q_PROPERTY(bool pdfThumbnails READ pdfThumbnails NOTIFY pdfThumbnailsChanged FINAL)
    // Text: the row the view begins at (the page its user was at); -1: the first.
    Q_PROPERTY(int startRow READ startRow NOTIFY contentChanged FINAL)

public:
    // Audio: played as a Video is, its cover (imageUrl, if it has one) and
    // its title, artist and album (facts) where a video's picture would be.
    enum Kind { Loading, Picture, Text, Handler, Facts, Message, Video, Archive, Audio, Pages, Table, Hex };
    Q_ENUM(Kind)
    enum ScrollAction { LineDown, LineUp, PageDown, PageUp, LineLeft, LineRight, Top, Bottom };
    Q_ENUM(ScrollAction)
    enum ZoomAction { ZoomIn = 1, ZoomOut = -1, ZoomReset = 0 };
    Q_ENUM(ZoomAction)
    // Formatted: nothing to say. NoHandler: nothing on this PC draws its
    // kind. HandlerFailed: what does would not, this time. FromInternet:
    // downloaded, so not handed to it until unblocked (showFormatted).
    // StaysLocked: it could not be unblocked.
    enum Plain { Formatted, NoHandler, HandlerFailed, FromInternet, StaysLocked };
    Q_ENUM(Plain)

    struct Item {
        QString path; // the file; a plugin's row with none of its own: that row's (winshun-plugin:…)
        QString name;
        bool isDir = false;
        // A plugin's details in place of a file (GitHub #202): its text, or
        // why there is none (yet).
        std::shared_ptr<const QString> text;
        QString message;
        // The words searched for, marked in a text file's lines (GitHub #291).
        QStringList words;
        QString archiveMember; // path inside path, never used as a file-system path
        int archiveIndex = -1; // known when clicked in the archive list
        bool inPlace() const { return text || !message.isEmpty(); }
        bool same(const Item& other) const
        {
            return path.compare(other.path, Qt::CaseInsensitive) == 0 && text == other.text && message == other.message
                && words == other.words && archiveMember == other.archiveMember && archiveIndex == other.archiveIndex;
        }
    };

    explicit FilePreview(QObject* parent = nullptr);
    ~FilePreview() override;

    // Shown inside another window's page (the search panel's 预览 tab,
    // GitHub #224) rather than a window of its own: never QuickLook or
    // Seer, no window made or placed; a document's handler goes over the
    // area of the page it is given (setHandlerArea), in that page's window.
    // Its pictures under "image://<scheme>/".
    explicit FilePreview(QString imageScheme, bool embedded, QObject* parent = nullptr);

    // The app's part: the window (made the first time it is wanted, with
    // its frame ready), the launcher it goes beside, the settings.
    void setWindowFactory(std::function<QQuickWindow*()> factory) { m_makeWindow = std::move(factory); }
    void setLauncherWindow(QWindow* launcher);
    // The launcher went over every other window, or back among them: its
    // window goes with it, beside (or over) the launcher as before.
    void restack();
    // A window of its own with no launcher to go by (空格预览, QuickLook):
    // centred on `screen`, larger than beside the search box, and where its
    // user drags it, then and the next times (setSpot).
    void setStandalone(QScreen* screen);
    // Where its user last put it (spotOf), from an earlier run or said by
    // spotChosen: its middle goes there, on whatever screen it opens.
    void setSpot(std::optional<QPointF> spot) { m_spot = spot; }
    QScreen* screen() const { return m_screen; } // ... that screen
    // 空格预览 固定 (GitHub #691): the window of its own kept at `pane`, its
    // size too whatever the file (where its user moves or sizes it from then
    // on), until unpin() or close().
    void pin(const QRect& pane);
    void unpin();
    void setBuiltInOnly(bool on) { m_builtInOnly = on || m_embedded; } // 预览方式: 内置
    static void setDesignCatalog(plugin::Catalog* catalog);
    void setDark(bool dark);
    // Text files besides the usual ones (the content search's kinds).
    void setTextExtensions(QStringList extensions);

    bool isOpen() const { return m_open; }
    // A file shown now would go to QuickLook or Seer (预览方式 自动, one runs).
    bool showsElsewhere() const;
    // Shown in QuickLook or Seer, which the user closed there (its own
    // Space or Esc, a click): no longer open here either. Not every key
    // (Seer is asked through a message), only when it matters: Alt+P, Esc.
    void forgetClosedExternal();
    bool isShowing(const QString& path) const;
    // A file asked for and not on the screen yet. What was there before it
    // stays meanwhile (kind, name and the rest are what is drawn), for a
    // moment: then the window says it is reading (Loading).
    bool reading() const { return m_reading; }
    void show(const Item& item);
    // Open: the current row's file now (none: a row that is not a file).
    void follow(const std::optional<Item>& item);
    // The pointer went on to another row: a followed file's handler that has
    // not started yet waits again (load).
    void postponeHandler();
    Q_INVOKABLE void close();
    // The × in the header: closes, and says so (the launcher then does not
    // bring the preview back the next time it opens).
    Q_INVOKABLE void closeByUser();
    // The window in front belongs to the preview (ours, or the external
    // previewer's): the launcher is not to go for that.
    bool ownsForeground() const;
    bool foregroundIsOurs() const; // ...and it is a window of Win顺's own (handed back to the launcher)
    // That window is the preview's (a click on it is not a click elsewhere).
    bool owns(HWND window) const;
    QQuickWindow* window() const { return m_window; }
    bool cloaked() const { return m_cloaked; }
    bool revealPending() const { return m_reveal.pending(); }
    bool revealTimedOut() const { return m_reveal.timedOut(); }

    Kind kind() const { return m_kind; }
    QString name() const { return m_shown.name; }
    QString path() const { return m_shown.archiveMember.isEmpty() ? m_shown.path : QString(); }
    QString iconUrl() const;
    QString source() const { return m_source; }
    // Why a file's attributes cannot be read (Windows' `error`), as the window
    // says it.
    static QString unreadable(unsigned long error, unsigned driveType, bool elevated, const QString& path);
    QString summary() const { return m_summary; }
    QString narrowSummary() const { return m_textSummary.isEmpty() ? m_summary : m_textSummary; }
    QString imageUrl() const { return m_imageUrl; }
    QSize imageSize() const { return m_imageSize; }
    QStringListModel* lines() { return &m_lines; }
    int lineCount() const { return m_lineCount; }
    Q_INVOKABLE int lineNumberAt(int row) const { return row >= 0 && row < m_lineNumbers.size() ? m_lineNumbers[row] : 0; }
    Q_INVOKABLE QString lineAt(int row) const { return m_lines.stringList().value(row); }
    // A row's colours (start, length, syntax::Kind …) and where the words
    // searched for are in it (start, length …): LineHighlighter draws them.
    Q_INVOKABLE QList<int> spansAt(int row) const { return m_spans.value(row); }
    Q_INVOKABLE QList<int> marksAt(int row) const { return m_marks.value(row); }
    int revision() const { return m_revision; }
    int firstMarkRow() const { return m_firstMarkRow; }
    // The text picked with the mouse, from a position in a row to one in a
    // later row (the window draws it); selectedText: as in the file, pieces
    // of one long line joined again. Gone with the content.
    Q_INVOKABLE void setSelection(int fromRow, int fromPos, int toRow, int toPos);
    Q_INVOKABLE QString selectedText() const;
    Q_INVOKABLE QString allText() const;
    Q_INVOKABLE void copySelection() const; // to the clipboard; nothing picked: nothing
    Q_INVOKABLE bool copyAllText() const; // all loaded text/Markdown to the clipboard (GitHub #755)
    Q_INVOKABLE bool selectAll(); // selects all loaded text/Markdown (GitHub #755)
    bool canScroll() const
    {
        return m_open && (m_kind == Handler || m_kind == Text || m_kind == Hex || m_kind == Archive || m_kind == Picture || m_kind == Pages || m_kind == Table);
    }
    bool canZoom() const { return m_open && (m_kind == Picture || m_kind == Pages); }
    Q_INVOKABLE bool scroll(ScrollAction action); // scroll/page preview content without taking focus (#795)
    Q_INVOKABLE bool zoom(ZoomAction action); // zoom previewed picture or pages (#795)
    Q_INVOKABLE void markTextInteracted() { m_textInteracted = true; }
    Q_INVOKABLE void setPointerInText(bool inside) { m_pointerInText = inside; }
    Q_INVOKABLE bool textInteracted() const { return m_textInteracted || m_pointerInText || hasSelection(); }
    void clearTextInteracted() { m_textInteracted = false; }
    bool hasText() const { return (m_kind == Text && m_lines.rowCount() > 0) || (m_kind == Hex && m_hex.rowCount() > 0); }
    bool hasSelection() const { return !m_picked.isEmpty() || m_selFromRow != m_selToRow || m_selFromPos != m_selToPos; }
    bool allSelected() const;
    bool markdown() const { return m_kind == Text && !m_markdownDoc.blocks.empty() && m_firstMarkRow < 0; }
    bool markdownRendered() const { return markdown() && !s_markdownSource; }
    QString markdownText() const { return markdownRendered() ? m_markdownDoc.cleaned : QString(); }
    QUrl markdownBase() const { return m_markdownBase; }
    int markdownBlockCount() const { return markdownRendered() ? static_cast<int>(m_markdownDoc.blocks.size()) : 0; }
    QVariantList markdownHeadings() const;
    bool markdownOutline() const { return s_markdownOutline; }
    Q_INVOKABLE void toggleMarkdownOutline();
    static void setMarkdownOutline(bool on, std::function<void(bool)> keep);
    Q_INVOKABLE int markdownBlockKind(int index) const;
    Q_INVOKABLE QString markdownBlockText(int index) const;
    Q_INVOKABLE QList<int> markdownBlockSpans(int index) const;
    Q_INVOKABLE QUrl markdownBlockImageUrl(int index) const;
    Q_INVOKABLE QSize markdownBlockImageSize(int index) const;
    Q_INVOKABLE qreal markdownBlockTopGap(int index) const;
    Q_INVOKABLE qreal markdownBlockBottomGap(int index) const;
    // The source instead, or laid out again: every preview's from then on.
    Q_INVOKABLE void toggleMarkdownSource();
    // Kept by the app: what was chosen last, and where a new choice goes.
    static void setMarkdownSource(bool source, std::function<void(bool)> keep);
    // The words picked in the laid out view (Ctrl+C and the header's 复制).
    Q_INVOKABLE void setPickedText(const QString& text);
    Q_INVOKABLE void setMarkdownSelection(int fromBlock, int fromPos, int toBlock, int toPos,
        const QString& firstText = {}, const QString& lastText = {});
    Q_INVOKABLE bool styleMarkdownBlock(QQuickTextDocument* document, qreal width, const QColor& link, const QColor& code,
        const QColor& rule, const QColor& page, qreal line) const;
    Q_INVOKABLE void resizeMarkdownBlockImages(QQuickTextDocument* document, qreal width) const;
    Q_INVOKABLE void styleMarkdown(QQuickTextDocument* document, qreal width, const QColor& link, const QColor& code,
        const QColor& rule, const QColor& page, qreal line) const;
    // A link clicked in it: a web or mail address is opened, nothing else.
    Q_INVOKABLE void openLink(const QString& link) const;
    QAbstractItemModel* archiveRows() { return &m_archive; }
    QStringList folderThumbnails() const { return m_folderThumbnails; }
    QString archiveSummary() const { return m_archiveSummary; }
    QString archiveNote() const { return m_archiveNote; }
    Q_INVOKABLE void toggleArchiveFolder(int row) { m_archive.toggle(row); }
    QString archiveDocument() const { return m_archiveDocument; }
    Q_INVOKABLE void openArchiveDocument(int document);
    Q_INVOKABLE void closeArchiveDocument();
    int archivePicture() const { return m_archivePicture; }
    int archivePictureCount() const { return static_cast<int>(m_archivePictures.size()); }
    QString archivePictureName() const;
    QString archivePictureUrl() const { return m_archivePictureUrl; }
    QString archivePictureNote() const { return m_archivePictureNote; }
    // Picture `picture` of the archive (ArchiveRows' picture role) taken out
    // in the document reader's process and shown; the list again; the one
    // before (-1) or after (1), as far as there is one.
    Q_INVOKABLE void openArchivePicture(int picture);
    Q_INVOKABLE void closeArchivePicture();
    Q_INVOKABLE void stepArchivePicture(int delta);
    PdfPageModel* pages() { return &m_pages; }
    bool paged() const { return (m_kind == Pages || m_pagesAsText) && m_archiveDocument.isEmpty() && m_shown.archiveMember.isEmpty(); }
    bool pdfThumbnails() const { return s_pdfThumbnails; }
    Q_INVOKABLE void togglePdfThumbnails();
    static void setPdfThumbnails(bool on, std::function<void(bool)> keep);
    int startRow() const { return m_startRow; }
    // A PDF's text instead of its pages (to pick and copy), from the page it
    // is at; or its pages again, at that one. For as long as it is the file shown.
    Q_INVOKABLE void togglePages();
    bool spreadsheet() const { return m_spreadsheet; }
    bool tableMode() const { return m_tableMode; }
    ContentTableModel* tableModel() const { return m_table.get(); }
    QStringList sheetNames() const;
    Q_INVOKABLE void toggleTable();
    Q_INVOKABLE void showSheet(int sheet);
    Q_INVOKABLE void copyTableRow(int row, bool withHeader) const;
    Q_INVOKABLE void copyTableColumn(int column) const;
    HexRows* hexRows() { return &m_hex; }
    bool hexAvailable() const { return m_hexAvailable; }
    bool hexMode() const { return m_hexMode; }
    Q_INVOKABLE void toggleHex();
    Q_INVOKABLE QString hexRowAt(int row) const { return m_hex.rowText(row); }
    Q_INVOKABLE QList<int> hexSpansAt(int row) const { return m_hex.spansAt(row); }
    QStringList facts() const { return m_facts; }
    QString message() const { return m_message; }
    bool slow() const { return m_slow; }
    bool stalled() const { return m_stalled; }
    bool enlarged() const { return m_enlarged; }
    void setEnlarged(bool on);
    Q_INVOKABLE void toggleEnlarged() { setEnlarged(!m_enlarged); }
    // What the window has under the content (空格预览's hint, logical px): a
    // window sized to a file (placeCentred) is that much taller.
    Q_INVOKABLE void setFooterHeight(int height) { m_footerHeight = height; }
    // The size its user dragged the window to at an edge (GitHub #186; kept
    // by the window's owner, SavedWindowSize): the window's for every file
    // from then on, as much of it as there is room for beside the launcher,
    // in place of the size each file would like. Empty: none. Enlarged still
    // goes over it, and comes back to it.
    void setUserSize(QSize size);
    QSize userSize() const { return m_userSize; }

    Q_INVOKABLE void openFile(); // 打开 in the header: as Enter on the row
    Plain plain() const { return m_plain; }
    QString plainNote() const { return m_plainNote; }
    bool canExportDiagnostics() const { return static_cast<bool>(s_exportDiagnostics); }
    bool diagnosticsBusy() const { return m_diagnosticsBusy; }
    QString diagnosticsNotice() const { return m_diagnosticsNotice; }
    Q_INVOKABLE void exportDiagnostics();
    static void setDiagnosticsExporter(std::function<void(std::function<void(const QString& error)>)> exporter);
    static QJsonObject diagnosticStatus();
    // The button under it: the downloaded file unblocked and drawn, or the
    // handler that failed asked once more.
    Q_INVOKABLE void showFormatted();
    // The content area, where a preview handler draws (PreviewBody.qml).
    Q_INVOKABLE void setHandlerArea(QQuickItem* area);
    // Detached HoverTip host for header buttons above a native PreviewHost (#833).
    Q_INVOKABLE QRectF screenArea(QPointF globalPos) const;
    Q_INVOKABLE void prepareMenuWindow(QWindow* menu) const;
    // The window holding the area moved: the handler's window goes along.
    void placeHandler();
    // Where a handler draws on the screen now (physical), if one does.
    std::optional<QRect> handlerRect() const;

    // Gives `engine` its pictures, "image://<scheme>/<n>" (the picture, or the
    // thumbnail, of the file shown) and "image://<scheme>-pages/…" (a PDF's
    // pages), in place of another preview's by that name.
    void addImageProviders(QQmlEngine* engine);

    // For the checks: called on the reading thread with each file's path
    // before it is read (one that does not return is a place that does not
    // answer).
    static void setReadProbe(std::function<void(const QString& path)> probe);
    // For the checks: the drive letters as this process has them.
    void setDrives(unc::DiskProbe drives) { m_drives = std::move(drives); }
    // For the checks: put the preview in a specific plain-reason state to verify layout.
    void setPlainForCheck(Plain plain, const QString& note);

signals:
    void contentChanged();
    void pdfThumbnailsChanged();
    void markdownOutlineChanged();
    void archivePictureChanged();
    void diagnosticsChanged();
    void slowChanged();
    void enlargedChanged();
    void selectionChanged(); // text picked, or none any more (hasSelection)
    void selectAllRequested(); // PreviewBody selects every row or the rendered Markdown (GitHub #755)
    void scrollRequested(int action); // PreviewBody scrolls/pages text, Markdown, archive or zoomed picture (#795)
    void zoomRequested(int action); // PreviewBody zooms picture or pages (#795)
    void closedByUser();
    void openRequested(const QString& path); // 打开: the launcher opens it, as Enter would
    void spotChosen(const QPointF& spot); // its user moved 空格预览's window there

private:
    struct Loaded; // what the worker found out
    struct Lane; // a thread files are read on, and what it is at
    class Images;

    QString textRange(int firstRow, int firstPos, int lastRow, int lastPos) const;
    enum class LoadMode { Default, Follow, Table, LeaveTable, Hex, LeaveHex, ArchiveDocument }; // Follow: a handler waits until the row stayed
    void load(const Item& item, LoadMode mode = LoadMode::Default);
    void clearTable();
    void showReading(); // nothing of the file yet: its name, and that it is being read
    void apply(quint64 generation, std::shared_ptr<Loaded> loaded);
    void showWindow(QSize wanted); // logical
    void revealWindow();
    void uncloakWindow();
    void placeAgain(); // the window, if it is up: its size or its place is another now
    bool overlapsLauncher() const;
    QRect placeBeside(QSize wanted); // the window's place by the launcher (logical)
    QRect placeCentred(QSize wanted); // ... with none (setStandalone)
    void noteMoved(); // moved or sized by its user since it was last placed there
    void startHandlerOnceStayed(quint64 generation, const QUuid& handler);
    void startHandler(quint64 generation, const QUuid& handler);
    void handlerFailed(quint64 generation);
    bool screenRect(QQuickItem* item, int* left, int* top, int* right, int* bottom) const; // physical
    void showExternal(const Item& item);
    void setWaiting(bool slow, bool stalled = false);
    static QString openPages(Loaded& loaded, const std::wstring& path, const QStringList& words, int at, qreal width, qreal dpr,
        bool widthIsWindow, bool showThumbs, const std::function<bool()>& stale,
        const std::string& member = {}, std::uint32_t index = 0); // on the reading thread
    void closePages();
    Lane* laneForNext();

    std::function<QQuickWindow*()> m_makeWindow;
    QPointer<QQuickWindow> m_window;
    FrameReveal m_reveal; // shown cloaked until a frame of this opening is drawn (GitHub #844)
    bool m_cloaked = false;
    QPointer<QWindow> m_launcher;
    QPointer<QQuickItem> m_handlerArea;
    const QString m_imageScheme = QStringLiteral("preview");
    const bool m_embedded = false;
    bool m_builtInOnly = false;
    bool m_dark = false;
    QStringList m_textExtensions;
    unc::DiskProbe m_drives = unc::DiskProbe::windows(); // setDrives

    bool m_open = false;
    std::optional<extpreview::Engine> m_external; // open in QuickLook or Seer
    QElapsedTimer m_externalSince; // its window comes a moment after it is asked
    Item m_item; // the file asked for
    Item m_shown; // the one drawn: m_item's once it is read (reading)
    QString m_source; // source()
    QString m_folderIcon; // desktop.ini folder icon spec (GitHub #780)
    bool m_reading = false;
    std::atomic<quint64> m_generation {0};
    QDeadlineTimer m_handlerNotBefore; // load(followed): when its handler may start (expired: at once)
    // The threads files are read on, never deleted: a shell call may still
    // be running at exit. One for all, until a file keeps it (laneForNext).
    std::vector<Lane*> m_lanes;
    Lane* m_lane = nullptr; // the one the next file goes to
    std::unique_ptr<PreviewHost> m_host;
    std::shared_ptr<Images> m_images;
    std::shared_ptr<PdfPageRenderer> m_pageRenderer;
    PdfPageModel m_pages;
    QString m_pagesTextFor; // togglePages: the file whose text is shown
    int m_pagesAt = 0; // ... the page it was at then (from 0)
    bool m_pagesAsText = false; // ... and it is shown now
    bool m_spreadsheet = false;
    bool m_tableMode = false; // also true when reading the cells failed, to allow switching back
    std::shared_ptr<const tableproto::Workbook> m_workbook;
    std::unique_ptr<ContentTableModel> m_table;
    HexRows m_hex;
    bool m_hexAvailable = false;
    bool m_hexMode = false;
    struct HexSide;
    std::shared_ptr<const HexSide> m_hexFacts;
    std::shared_ptr<const HexSide> m_hexView;
    bool m_keepPlace = false; // ... in the window as it is: the button stays under the pointer
    int m_startRow = -1;

    struct PendingFailure {
        int step = 0;
        long error = 0;
        unsigned detail = 0;
        bool viaHelper = false;
        QUuid handler;
        bool recorded = false;
    };
    void clearDiagnosticsNotice();

    Kind m_kind = Loading;
    Plain m_plain = Formatted;
    QString m_plainNote;
    bool m_diagnosticsBusy = false;
    QString m_diagnosticsNotice;
    static inline std::function<void(std::function<void(const QString& error)>)> s_exportDiagnostics;
    QString m_summary;
    QString m_textSummary;
    QString m_imageUrl;
    QSize m_imageSize;
    QStringListModel m_lines;
    QVector<int> m_lineNumbers;
    QVector<QList<int>> m_spans; // by row; shorter than the rows when the last ones have none
    QVector<QList<int>> m_marks;
    int m_revision = 0;
    int m_firstMarkRow = -1;
    int m_selFromRow = 0, m_selFromPos = 0, m_selToRow = 0, m_selToPos = 0; // empty when equal
    int m_lineCount = 0;
    int m_textRows = 0;
    markdownpreview::Document m_markdownDoc; // virtualized blocks prepared on the worker thread
    QUrl m_markdownBase;
    QString m_picked; // setPickedText
    bool m_allPicked = false; // Markdown rendered selectAll() selected the whole document
    bool m_selectingAll = false; // re-entrancy guard during selectAll()
    bool m_textInteracted = false; // clicked or selected in the text/Markdown body (for Ctrl+A)
    bool m_pointerInText = false; // pointer currently over the text/Markdown body
    static inline bool s_markdownSource = false;
    static inline std::function<void(bool)> s_keepMarkdownSource;
    static inline bool s_pdfThumbnails = true;
    static inline std::function<void(bool)> s_keepPdfThumbnails;
    static inline bool s_markdownOutline = true;
    static inline std::function<void(bool)> s_keepMarkdownOutline;
    static inline std::vector<FilePreview*> s_instances; // GUI-thread registry for shared toggle broadcasts
    PreviewSide m_side = PreviewSide::None; // placeBeside's side; None: not chosen yet
    QRect m_sideArea; // reset the side only when the monitor/work area changes
    bool m_overLauncher = false; // overlap at the last restack
    bool m_enlarged = false;
    bool m_standalone = false;
    QPointer<QScreen> m_screen; // setStandalone
    QRect m_placed; // where placeCentred put it last
    std::optional<QPoint> m_keptAt; // its middle while it stays open: moved there, or unpinned there
    std::optional<QPointF> m_spot; // setSpot
    std::optional<QRect> m_pane; // pinned: where it stays
    int m_footerHeight = 0; // setFooterHeight
    QSize m_userSize; // setUserSize; empty: none
    QStringList m_facts;
    QString m_message;
    ArchiveRows m_archive;
    QStringList m_folderThumbnails;
    QString m_archiveSummary;
    QString m_archiveNote;
    // Pictures and documents in the archive, kept in separate lists: the
    // member's path and index as listed, and its name.
    struct ArchiveEntry {
        std::string member;
        std::uint32_t index = 0;
        QString name;
    };
    std::wstring m_archivePath; // the archive they are in, as it was read
    QList<ArchiveEntry> m_archivePictures;
    QList<ArchiveEntry> m_archiveDocuments;
    QString m_archiveDocument; // nonempty while looking inside a list row
    QString m_archiveOuterSummary;
    QString m_archiveOuterShortSummary;
    int m_archivePicture = -1; // shown; -1: the list
    QString m_archivePictureUrl;
    QString m_archivePictureNote;
    std::atomic<quint64> m_pictureGeneration {0}; // the picture asked for last
    bool m_slow = false;
    bool m_stalled = false;
    QTimer m_slowTimer; // Loading: slow after a moment, stalled after seconds
    QTimer m_relayout; // the launcher moved or changed size: placed again
    QTimer m_externalCheck; // Seer asked: did it show anything? (GitHub #131)
    QString m_noHandlerFor; // the file shown, its handler having failed: its text or facts instead
    std::optional<PendingFailure> m_failedHandler;
};

} // namespace ws
