#pragma once

#include <QImage>
#include <QObject>
#include <QPointF>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include "OcrTextMap.h"
#include "SmartRedact.h"
#include "platform/OcrTable.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>

namespace ws::capture {

// The words in a capture or a pin ("识别文字"), for the OCR window
// (OcrPanel.qml): read by PaddleOcr (PP-OCRv6 tiny, the clipboard's reader)
// on a thread of its own below normal priority, the window up at once
// saying so meanwhile. The reader stays loaded for a minute after the last
// picture (loading it takes ~0.1 s, keeping it ~40 MB), then goes.
//
// Text captured at 100% or 125% is made twice as large first (ocrUpscale);
// PaddleOcr itself pads thin strips and shrinks very wide pictures.
//
// One window, one picture at a time: a new one replaces what is shown and
// a result for an older one is dropped.
//
// The window shows the picture beside its words (`picture`), and the two go
// together (OcrTextMap): what is selected in the words is marked on the
// picture (selectionBoxes), a drag over the picture selects the words under
// it (positionAt). The window says what the words are now (wordsEdited), so
// that they keep their places while they are edited.
//
// The same thread and the same reader also do smart redaction's scans
// (scan()): the lines of a picture with each character's place, for the
// capture and the editing window. A scan waits for no window and a window
// for no scan, except that the one running finishes first.
//
// A reading nobody waits for any more (the capture copied or given up, its
// selection changed, the pin or the window closed, a newer picture) stops at
// its next step, a strip looked at or a batch of lines read (GitHub #808).
class CaptureOcr : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by the application")

    Q_PROPERTY(bool busy READ busy NOTIFY changed FINAL)
    Q_PROPERTY(QString text READ text NOTIFY changed FINAL) // the lines read, one per line
    Q_PROPERTY(QString message READ message NOTIFY changed FINAL) // none found, failed: why
    Q_PROPERTY(int round READ round NOTIFY changed FINAL) // counts up with each picture: the field takes the new text
    // The window's title when the text is not read from a picture's words (二维码); empty: 识别文字.
    Q_PROPERTY(QString title READ title NOTIFY changed FINAL)
    // The text as a web address (http or https) to offer 打开链接 for; empty when it is not one.
    Q_PROPERTY(QString link READ link NOTIFY changed FINAL)
    // The words read as a table (ocrTable), tab between cells, a line a row,
    // as Excel and WPS paste them into cells; empty when they are not one.
    Q_PROPERTY(QString table READ table NOTIFY changed FINAL)
    Q_PROPERTY(bool needsPackage READ needsPackage NOTIFY changed FINAL)
    // The words may well be wrong: another language's, most likely (PaddleOcr::unsure). 识别语言 is offered with them.
    Q_PROPERTY(bool unsure READ unsure NOTIFY changed FINAL)
    // Non-empty ("latin", "korean", …) when a built-in non-Chinese language model
    // read the current picture, so OcrPanel can highlight the language state and
    // offer one-click switch back to Chinese/English (#861).
    Q_PROPERTY(QString activeLanguage READ activeLanguage NOTIFY changed FINAL)
    Q_PROPERTY(QString activeLanguageName READ activeLanguageName NOTIFY changed FINAL)
    // [Capture] OcrMergeLines: the window shows the words read with each paragraph's lines joined (合并换行 lit).
    Q_PROPERTY(bool mergeLinesByDefault READ mergeLinesByDefault NOTIFY mergeLinesByDefaultChanged FINAL)
    // [Capture] OcrAutoCopy: copies recognized text to the clipboard automatically once read() succeeds.
    Q_PROPERTY(bool autoCopy READ autoCopy NOTIFY autoCopyChanged FINAL)
    // True for the current round when done() auto-copied the recognized text.
    Q_PROPERTY(bool autoCopied READ autoCopied NOTIFY changed FINAL)
    // The picture the words are read from, for the window to show beside
    // them; null when they are from no picture (二维码, words read before).
    // With a signal of its own: the window lets it go when it closes.
    Q_PROPERTY(QImage picture READ picture NOTIFY pictureChanged FINAL)
    Q_PROPERTY(QSize pictureSize READ pictureSize NOTIFY pictureChanged FINAL) // its pixels
    // The words have places in the picture (no picture, none found: false).
    Q_PROPERTY(bool placed READ placed NOTIFY changed FINAL)
    // 翻译 (GitHub #191): the words' translation, under them in the same
    // window. With a signal of its own: changed() puts the words read back
    // into the field, over what the user edited there.
    Q_PROPERTY(bool translating READ translating NOTIFY translationChanged FINAL)
    Q_PROPERTY(QString translation READ translation NOTIFY translationChanged FINAL)
    Q_PROPERTY(QString translationNote READ translationNote NOTIFY translationChanged FINAL) // none: why
    // What is to be set up before there can be one: "service" (the translate
    // plugin has no service or key), "plugin" (it is not installed or off); else empty.
    Q_PROPERTY(QString translationNeeds READ translationNeeds NOTIFY translationChanged FINAL)
    Q_PROPERTY(bool translationShown READ translationShown NOTIFY translationChanged FINAL)

public:
    explicit CaptureOcr(QObject* parent = nullptr);
    ~CaptureOcr() override;

    // Checks the shared component first, then a legacy/offline copy next to
    // WinShun.exe (setProgramFolder). Nothing is loaded by this check.
    static bool available();
    static void setProgramFolder(const QString& folder) { s_programFolder = folder; }
    static QString programFolder();

    // Reads `image`, taken on a monitor at `dpr` (its text's size);
    // `thenTranslate`: and asks for the words' translation once they are read.
    // `translation`: the words' translation is this already (a pin of 截图翻译
    // asked for its words): shown under them once they are read, nothing asked for.
    // `allowAutoCopy`: false when reopening already-copied text (e.g. OcrBubble's 编辑).
    void read(const QImage& image, double dpr, bool thenTranslate = false, const QString& translation = {}, bool allowAutoCopy = true);
    // Plain text read without touching the OCR window or running table
    // structure detection (slanet-plus.onnx): used by quick OCR copy/search.
    // Single-slot: a newer readText() supersedes any pending one.
    void readText(const QImage& image, double dpr, std::function<void(QString text, QString error)> done);
    // One-shot table recognition without opening the OCR window: copies TSV +
    // HTML straight to the clipboard (or reports fallback plain text when no
    // table structure is detected). Shares the single OCR worker thread.
    struct TableResult {
        QString text;
        QString tableText;
        QString tableHtml;
        int rows = 0;
        int cols = 0;
        QString error;
        bool unsure = false;
    };
    void readTable(const QImage& image, double dpr, std::function<void(TableResult)> done);
    void retry(); // continue the original picture after an OCR package is installed
    void discardPending()
    {
        if (!m_pendingImage.isNull()) {
            m_pendingImage = {};
            emit changed();
        }
    }
    bool needsPackage() const { return !m_pendingImage.isNull(); }
    bool unsure() const { return m_unsure; }
    bool textUnsure() const { return m_textUnsure; } // the same of readText()'s and readTable()'s words, as `done` is called
    QString activeLanguage() const { return m_activeLanguage; }
    QString activeLanguageName() const { return languageLabel(m_activeLanguage); }
    QString textActiveLanguage() const { return m_textActiveLanguage; }
    QString textActiveLanguageName() const { return languageLabel(m_textActiveLanguage); }
    static QString languageLabel(const QString& id);
    Q_INVOKABLE void setupRecognition() { emit setupRequested(); }
    // 识别语言: where another language's reading model is picked, in Win顺's settings.
    Q_INVOKABLE void chooseLanguage() { emit languageRequested(); }
    // Removes the active non-Chinese language model on the worker thread and
    // immediately re-reads the current picture with the default Chinese/English model (#861).
    Q_INVOKABLE void restoreDefaultLanguage();

    // The lines of `image` with their corners and characters' places, in its
    // own pixels (SmartRedact.h); queued independently of smart redaction so
    // multiple pins can scan without dropping one another. `done` is called on
    // the GUI thread unless `cancelled` turns true first. Nothing the picture
    // says is kept or logged.
    void scan(const QImage& image, double dpr, std::function<void(QList<RedactLine>)> done,
        std::shared_ptr<const std::atomic<bool>> cancelled = {});
    // Crop and grayscale conversion run on the reader thread, too (single-slot
    // smart redaction: a newer scan() or cancelScan() drops the previous one).
    void scan(const QImage& image, const QRect& region, double dpr, std::function<void(RedactScan)> done);
    void cancelScan();

    // The window shows `texts` (one per line) under `title`, no reading: the QR
    // codes found in a selection; none found: `none` says so. A link is offered
    // as 打开链接 and never opened by itself.
    void showTexts(const QStringList& texts, const QString& title, const QString& none);
    // The window shows words read before (识别屏幕文字's 编辑, #198): as a reading's, no link offered.
    void showText(const QString& text, const QString& table = {}, const QString& tableHtml = {});

    QImage picture() const { return m_picture; }
    QSize pictureSize() const { return m_picture.size(); }
    // The window closed: the picture's memory goes, a reading still under way
    // stops, the words stay as they are.
    void releasePicture();
    bool placed() const { return !m_map.isEmpty(); }
    // The words in the window as they are now, after each change to them.
    Q_INVOKABLE void wordsEdited(const QString& words) { m_map.edited(words); }
    // Where characters [from, to) of the words as they are now stand in the
    // picture: a rect each (the picture's pixels), a line's part after another.
    Q_INVOKABLE QVariantList selectionBoxes(int from, int to) const;
    // The place in the words nearest `point` of the picture (its pixels), as
    // a click in a text editor puts its cursor; -1 when they have no places.
    Q_INVOKABLE int positionAt(QPointF point) const { return m_map.positionAt(point); }
    // Whether `point` of the picture is on words, within `padding` of its pixels.
    Q_INVOKABLE bool wordsAt(QPointF point, double padding) const { return m_map.textAt(point, padding); }

    bool busy() const { return m_busy; }
    QString text() const { return m_text; }
    QString message() const { return m_message; }
    int round() const { return m_round; }
    QString title() const { return m_title; }
    QString link() const { return m_link; }
    bool mergeLinesByDefault() const { return m_mergeLinesByDefault; }
    void setMergeLinesByDefault(bool on)
    {
        if (m_mergeLinesByDefault != on) {
            m_mergeLinesByDefault = on;
            emit mergeLinesByDefaultChanged();
        }
    }
    bool autoCopy() const { return m_autoCopy; }
    void setAutoCopy(bool on)
    {
        if (m_autoCopy != on) {
            m_autoCopy = on;
            emit autoCopyChanged();
        }
    }
    bool autoCopied() const { return m_autoCopied; }
    QString table() const { return m_table; }
    // The same table for the programs that take one with its merged cells
    // (Excel, WPS, Word): <table> with rowspan and colspan (OcrTable::html).
    QString tableHtml() const { return m_tableHtml; }

    Q_INVOKABLE void copyAll(const QString& text) { emit copyRequested(text); }
    Q_INVOKABLE void copyTable() { if (!m_table.isEmpty()) emit copyTableRequested(m_table, m_tableHtml); }
    // The text (the selection, else all of it) as one line, for the search box.
    Q_INVOKABLE void search(const QString& text);
    // Send the full selection. Both OCR entry points prepare it in webQuery().
    Q_INVOKABLE void webSearch(const QString& text);
    // Asks for the translation of the text (the selection, else all of it),
    // its lines put together as paragraphs (ocrParagraphs), up to
    // kMaxTranslate characters: translateRequested() with a ticket, answered
    // by setTranslation(). A newer request, or a new picture, drops the answer
    // to an older one.
    Q_INVOKABLE void translate(const QString& text);
    static constexpr int kMaxTranslate = 3000;
    enum class Translated { Done, Failed, NoService, NoPlugin, PluginOff };
    // `text`: the translation (Done; empty: nothing to show, the part closes), or why not (Failed).
    void setTranslation(int ticket, Translated outcome, const QString& text);
    Q_INVOKABLE void setupTranslation() { emit translationSetupRequested(); }
    // The translation's part closed again (its ✕): the window is the words' alone, an answer on its way dropped.
    Q_INVOKABLE void closeTranslation() { clearTranslation(); }

    bool translating() const { return m_translating; }
    QString translation() const { return m_translation; }
    QString translationNote() const { return m_translationNote; }
    QString translationNeeds() const { return m_translationNeeds; }
    bool translationShown() const { return m_translating || !m_translation.isEmpty() || !m_translationNote.isEmpty(); }
    // Lines as words, trimmed, cut at what a search box takes; empty when no words.
    static QString oneLine(const QString& text);
    struct WebQuery {
        QString text;
        bool truncated = false;
    };
    static WebQuery webQuery(const QString& text);
    // Joins soft-wrapped OCR lines into readable paragraphs while preserving
    // sentence-ending breaks, blank-line paragraph gaps, and list items.
    Q_INVOKABLE static QString mergeLines(const QString& text);
    // Recognized web address (with scheme added when omitted, e.g. "BG4JTS.github.io/ohmy-tab"),
    // or empty when `text` is not a direct web address.
    Q_INVOKABLE static QString webAddress(const QString& text);
    Q_INVOKABLE void close() { emit closeRequested(); }
    Q_INVOKABLE void openLink(const QString& url) { emit openLinkRequested(url); }

signals:
    void changed();
    void mergeLinesByDefaultChanged();
    void autoCopyChanged();
    void pictureChanged();
    void copyRequested(const QString& text);
    // The table as text (tabs between cells) and as HTML: both go to the clipboard.
    void copyTableRequested(const QString& text, const QString& html);
    void searchRequested(const QString& query);
    void webSearchRequested(const QString& query);
    void translationChanged();
    void translateRequested(const QString& text, int ticket);
    void translationSetupRequested();
    void closeRequested();
    void openLinkRequested(const QString& url);
    void setupRequested();
    void languageRequested();
    // Emitted after the idle OCR reader is unloaded (~30 s) so the host can
    // return reclaimed pages to Windows.
    void modelUnloaded();

private:
    static inline QString s_programFolder;
    // Set, by the GUI thread, once nobody waits for the reading any more.
    using Unwanted = std::shared_ptr<std::atomic<bool>>;
    struct Job {
        int round = 0;
        QImage image;
        double scale = 1.0;
        Unwanted unwanted;
    };
    struct TextJob {
        int ticket = 0;
        QImage image;
        double scale = 1.0;
        bool table = false;
        Unwanted unwanted;
    };
    struct ScanJob {
        int ticket = 0;
        QImage image;
        QRect region;
        double dpr = 1.0;
        bool grayscale = true;
        Unwanted unwanted;
    };
    struct LineJob {
        int ticket = 0;
        QImage image;
        double dpr = 1.0;
        std::shared_ptr<const std::atomic<bool>> cancelled;
    };
    struct LineCallback {
        std::function<void(QList<RedactLine>)> done;
        std::shared_ptr<const std::atomic<bool>> cancelled;
    };
    void enqueueScan(const QImage& image, const QRect& region, double dpr, bool grayscale, std::function<void(RedactScan)> done);
    void work(const std::stop_token& stop);
    void done(int round, const QString& text, const OcrTable& table, const QString& error, const QList<OcrTextMap::Run>& runs,
        bool unsure, const QString& activeLanguage);
    void setPicture(const QImage& picture);
    void textDone(int ticket, const QString& text, const QString& error, bool unsure = false, const QString& activeLanguage = {});
    void tableDone(int ticket, TableResult result, const QString& activeLanguage = {});
    void defaultLanguageRestored(bool ok);
    void clearTranslation();
    void scanDone(int ticket, RedactScan scan);
    void lineScanDone(int ticket, QList<RedactLine> lines);

    bool m_busy = false;
    bool m_unsure = false;
    bool m_textUnsure = false;
    QString m_activeLanguage;
    QString m_textActiveLanguage;
    QString m_text;
    QString m_message;
    QString m_title;
    QString m_link;
    bool m_mergeLinesByDefault = false;
    bool m_autoCopy = false;
    bool m_allowAutoCopy = false;
    bool m_autoCopied = false;
    bool m_pendingAllowAutoCopy = true;
    bool m_restoreAllowAutoCopy = true;
    QString m_table;
    QString m_tableHtml;
    int m_round = 0;
    QImage m_pendingImage;
    double m_pendingDpr = 1;
    QImage m_picture;
    double m_pictureDpr = 1;
    OcrTextMap m_map;
    bool m_thenTranslate = false;
    bool m_restoreThenTranslate = false; // re-translate after switching back to default OCR language
    QString m_knownTranslation; // read(): shown with the words once read
    bool m_translating = false;
    int m_translateTicket = 0;
    QString m_translation;
    QString m_translationNote;
    QString m_translationNeeds;

    std::mutex m_mutex;
    std::condition_variable_any m_wake;
    std::optional<Job> m_job;
    std::optional<TextJob> m_textJob;
    std::optional<ScanJob> m_scan;
    std::deque<LineJob> m_lineQueue;
    bool m_restoreDefaultRequested = false;
    // Those of the last reading of each kind asked for (the GUI thread's).
    Unwanted m_jobUnwanted;
    Unwanted m_textUnwanted;
    Unwanted m_scanUnwanted;
    int m_textTicket = 0;
    std::function<void(QString, QString)> m_textDone;
    std::function<void(TableResult)> m_tableDone;
    int m_scanTicket = 0; // the GUI thread's: the scan whose result is wanted
    std::function<void(RedactScan)> m_scanDone;
    int m_lineTicket = 0;
    std::unordered_map<int, LineCallback> m_lineDone;
    std::jthread m_thread; // last: started once the rest is there
};

} // namespace ws::capture
