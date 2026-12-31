#pragma once

#include "CaptureKeys.h"
#include "Geometry.h"
#include "PinPill.h"
#include "PinTools.h"
#include "PinTranslateChrome.h"
#include "SmartRedact.h"
#include "TranslateOverlay.h"

#include <QColor>
#include <QImage>
#include <QPoint>
#include <QRect>

#include <windows.h>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace ws::capture {

namespace annot { struct Project; }

// What a pin tells its owner about the keyboard and the mouse, for its key
// card (GitHub #343, PinHintPolicy): a button down or let go, a key or the wheel.
enum class PinInput { Press, Release, Key };

// A picture left on the screen ("贴图"): a
// native layered window (WS_EX_LAYERED, one UpdateLayeredWindow of a 32-bit
// premultiplied DIB), not a QQuickWindow. Stage 0 measured a Qt Quick window
// per pin at +13 MB of video memory and +22–37 MB of commit each, the commit
// not given back when it closed (D3D's heaps); a DIB costs the picture's
// pixels and goes away with the window.
//
// It shows the picture where it was taken, at its size in screen pixels:
// 100% is the picture's pixels copied as they are, so a pin over the place
// it came from matches the screen pixel for pixel. A pin made with
// `fitAbout` (a long screenshot, a file, the clipboard's picture) instead
// starts within the work area of the monitor at that point, and one larger
// than 90% of it is shown fitted: its own pixels are kept, so zooming in
// shows detail rather than the blur of a stored fit. Around it a border of one
// logical pixel (neutral grey, the accent while it has the focus) and a soft
// shadow, a light glow in it for dark backgrounds, drawn into the DIB (DWM
// draws none round a layered window). On a
// monitor at another scale the picture keeps its physical size; only the
// border and shadow follow the DPI (WM_DPICHANGED, per-monitor v2, the
// suggested rectangle ignored). Without them (setFramed) the window is the
// picture alone, flush with what is under it; a tile or a tab always has them.
//
// The mouse drags it; the wheel (and + / -) zooms about the cursor through
// zoomSteps() (no larger than kZoomBudget pixels of window); a corner dragged
// zooms freely, the aspect ratio kept; Ctrl+wheel changes the opacity; a
// double click goes back to the size it was pinned at (100%, or the fit);
// the arrow keys move it a pixel (Shift: ten).
// R and Shift+R turn it, H and V flip it (these keys are the user's to change). T picks text out of it (the words
// are read once, then a drag takes the lines it touches and copies them).
// Space, or the middle button, collapses it to a small tile; the menu also
// collapses it to a tab on the top edge of its monitor's work area. While
// collapsed only the picture's PNG bytes and a thumbnail are kept; a click
// opens it again, to the pixel as it was. While the cursor is on it, a round
// close button waits in the corner on the side the cursor came in from (a
// click closes it). Esc closes it at once, Ctrl+C
// copies, Ctrl+S saves; the right button or the menu key asks the owner for
// the menu. Not in the taskbar or Alt+Tab (WS_EX_TOOLWINDOW).
class PinWindow {
public:
    struct Host {
        std::function<void(PinWindow*)> closing; // just before pixels are released on close (for PinHistory #446)
        std::function<void(PinWindow*)> closed; // the window is gone: the owner deletes this later
        std::function<void(PinWindow*, POINT)> menu; // at that point (physical)
        std::function<void(PinWindow*)> copy; // Ctrl+C
        std::function<void(PinWindow*)> save; // Ctrl+S
        std::function<void(PinWindow*)> edit; // E: the editing window on this picture
        std::function<void(PinWindow*)> ocr; // O: the words in this picture
        std::function<void(PinWindow*)> ocrCopy; // Shift+C: read and copy all words in this picture (#423)
        std::function<void(PinWindow*)> formula; // Shift+F / 识别公式
        std::function<void(PinWindow*)> translate; // Shift+T / 翻译
        std::function<void(PinWindow*, const QString& target)> retranslate; // target language changed / retry on bar
        std::function<void(PinWindow*, QPoint screenAnchor)> chooseTranslateTarget; // target dropdown on bar
        std::function<void()> openTranslateSetup; // setup button on error bar
        std::function<void(PinWindow*)> hang; // F4: this picture onto the 晾衣绳
        std::function<void(PinWindow*)> collage; // Alt+D: this picture into the 拼图 window (#802)
        std::function<bool()> dark; // the border's grey
        std::function<QColor()> accent; // a fill that carries white words
        // The 界面风格's (Theme.windowEdge, Theme.controlRadius in logical px);
        // empty or invalid: the grey by `dark`, 4.
        std::function<QColor()> edge;
        std::function<qreal()> pillRadius;
        std::function<void(const QString&)> copyText; // the text picked
        // All the words read (复制全部文字), which the owner may join into paragraphs; empty: copyText.
        std::function<void(const QString&)> copyAllText;
        // Reads the lines of the picture (their corners and characters' places,
        // in its pixels); `done` is called on the GUI thread, once, or never
        // (skipped when `cancelled` turns true). Empty: no text recognition.
        std::function<void(const QImage&, double dpr, std::function<void(QList<RedactLine>)> done,
            std::shared_ptr<const std::atomic<bool>> cancelled)>
            readLines;
        // Whether the OCR reader is installed; empty: assumed available whenever readLines is set.
        std::function<bool()> ocrAvailable;
        // Identifies the active OCR recognition model on disk so cached lines/blocks
        // are invalidated if the user switches OCR language or model (#861).
        std::function<QString()> ocrModelKey;
        // The edge tabs of the other pins on `monitorWork` (physical), so a new one goes beside them.
        std::function<std::vector<QRect>(const PinWindow* self)> takenTabs;
        // Where the pointer is (physical); empty: the system's. A test's own, so that it moves no mouse.
        std::function<QPoint()> cursor;
        std::function<void(PinWindow*)> released; // its picture was let go of (collapsed): memory can go back
        // The key card (#343): the keyboard focus came or went (`fromOwnWindow`:
        // it came back from another window of this program, its menu say);
        // the keys, buttons and wheel on it (moves are not told); ? or F1
        // (when F1 is not one of its keys) to show or hide the card.
        std::function<void(PinWindow*, bool focused, bool fromOwnWindow)> focus;
        std::function<void(PinWindow*, PinInput)> input;
        std::function<void(PinWindow*)> toggleHints;
        // Where or how it shows may have changed (moved, zoomed, turned,
        // collapsed, edited…): told often and cheaply, for what keeps the
        // pins between runs (pinkeep) to look again in a moment.
        std::function<void(PinWindow*)> changed;
    };

    // A pin that comes back as it was when Win顺 last ran (pinkeep): at its
    // place and zoom, made out of sight and without the focus (setShown(true)
    // shows it, once it is collapsed again or in its group).
    struct Kept {
        double zoom = 1.0;
        double fitZoom = 1.0;
        double opacity = 1.0;
        bool topmost = true;
        QPoint scroll;
    };

    // The largest window a zoom may make, in pixels (~96 MB of DIB).
    static constexpr qint64 kZoomBudget = 24'000'000;

    // Shown at once, its picture's top left at `origin` (physical, virtual
    // desktop), with the focus.
    // `fitAbout`: the point (physical) whose monitor the pin starts on, the
    // picture's pixel there kept in place when it is shown fitted; none: as
    // it was taken, at 100% where `origin` says. `framed`: setFramed, from the first frame shown.
    // `kept`: a pin coming back (Kept); `fitAbout` is not looked at then.
    PinWindow(const QImage& image, QPoint origin, Host host, std::optional<QPoint> fitAbout = std::nullopt, bool framed = true,
        std::optional<Kept> kept = std::nullopt);
    ~PinWindow(); // destroys the window if it is still there
    PinWindow(const PinWindow&) = delete;
    PinWindow& operator=(const PinWindow&) = delete;

    HWND hwnd() const { return m_hwnd; }
    // The whole picture (decoded from its PNG bytes while collapsed: a copy).
    QImage image() const;
    // Whether what is under it shows through the picture's clear places (透明底的 PNG;
    // pinPixels). Known while it is in full; a collapsed pin's small form is opaque.
    bool seeThrough() const { return m_image.hasAlphaChannel(); }
    // The picture for what reads or edits it: a see-through one on a page (pinOnPage).
    QImage readableImage() const;
    QRect pictureRect() const; // physical, virtual desktop, as shown (the tile's while collapsed)
    void moveTo(QPoint origin); // the picture's top left, window follows
    QSize imageSize() const { return fullSize(); } // the picture's own pixels, whatever the zoom or form
    // Where the full picture sits (or sat before collapsing), physical virtual desktop.
    QPoint fullOrigin() const { return m_form == PinForm::Full ? m_origin : m_savedOrigin; }
    // Where the full picture's top left is, or goes when a tile or tab is
    // opened (a tile dragged takes the picture with it).
    QPoint openOrigin() const;
    // The zoom in full (kept while collapsed), and the one 复位 goes back to.
    double fullZoom() const { return m_form == PinForm::Full ? m_zoom : m_savedZoom; }
    double pinnedZoom() const { return m_fitZoom; }
    QSize contentSize() const { return zoomedSize(fullSize(), m_zoom); }
    QPoint scrollOffset() const { return m_scroll; }
    QPoint fullScroll() const { return m_form == PinForm::Full ? m_scroll : m_savedScroll; }
    QPoint maxScroll() const;
    bool canScrollX() const { return maxScroll().x() > 0; }
    bool canScrollY() const { return maxScroll().y() > 0; }
    bool canScroll() const { return canScrollX() || canScrollY(); }
    void scrollBy(QPoint delta);
    void scrollTo(QPoint offset);
    double dpr() const { return m_dpi / 96.0; }
    double zoom() const { return m_zoom; }
    double opacity() const { return m_opacity; }
    // 10 %–100 %, from Ctrl+wheel or its menu's 透明度; a full pin says the percent beside it.
    void setOpacity(double opacity);
    bool topmost() const { return m_topmost; }
    bool clickThrough() const { return m_clickThrough; }
    // Taken with the screen capture (copied, it is a screenshot in the
    // history), or a picture pinned from a file or the clipboard history.
    bool screenshot() const { return m_screenshot; }
    void setScreenshot(bool on) { m_screenshot = on; }
    // The annotated picture's editable form (opaque bytes, empty: none),
    // kept for the editing window of stage 4b.
    QByteArray project() const;
    annot::Project editingProject() const;
    void setProject(QByteArray project) { m_project = std::move(project); }
    // A pin of copied words (GitHub #388): what Ctrl+C copies instead of the
    // picture, until it is edited (setPicture); empty: a picture's pin.
    QString copiedText() const;
    void setCopiedText(QString text) { m_copiedText = std::move(text); }
    // Entry id in PinHistory (#446), 0 when untracked.
    quint64 historyId() const { return m_historyId; }
    void setHistoryId(quint64 id) { m_historyId = id; }
    // When removed from PinHistory while still open on screen (#868), do not
    // re-record this pin when the user eventually closes it.
    bool skipHistoryOnClose() const { return m_skipHistoryOnClose; }
    void setSkipHistoryOnClose(bool skip) { m_skipHistoryOnClose = skip; }
    // Original writable image file path (#427), empty for captures/bitmaps/non-writable files.
    const QString& sourcePath() const { return m_sourcePath; }
    void setSourcePath(QString path) { m_sourcePath = std::move(path); }
    // Pin group id (#451): empty string = built-in default group.
    const QString& groupId() const { return m_groupId; }
    void setGroupId(QString id) { m_groupId = std::move(id); }

    // A new picture where this one is (the editing window's 完成): the top
    // left and the zoom stay, the window follows the new size. A null picture
    // changes nothing. A collapsed pin opens first.
    void setPicture(const QImage& image, QByteArray project);
    // 截图翻译 (GitHub #191). The picture with its words translated takes
    // the place of the one shown, which becomes the other side: Tab, or the
    // menu, turns the pin over (showOtherSide), as often as wanted. `words`:
    // the translation as text, for the menu's 复制译文. Only for a picture of
    // the size shown, in full and not changed since `revision` was read
    // (turned, flipped, edited: revision() counts those); else nothing
    // happens. Turning, flipping or editing afterwards leaves one side only.
    bool setTranslation(const QImage& translated, const QString& words, int revision);
    // Modern in-place translation flow:
    //  1) setTranslating() shows a sleek busy status on the floating bar.
    //  2) setTranslationPending() caches the OCR lines/blocks (zero re-OCR on
    //     flip or language switch) and paints shimmering skeletons over the blocks.
    //  3) setTranslationLayout() updates the vector layout (supports progressive
    //     partial updates while remaining blocks are still pending) and populates
    //     the selectable text layer directly (zero re-OCR on translated side).
    //  4) setTranslationError() keeps the pin alive and shows an inline Retry /
    //     Setup action right on the floating bar.
    void setTranslating(const QString& statusText, const QString& targetCode = {});
    bool setTranslationPending(const QList<RedactLine>& originalLines, const QList<TextBlock>& blocks,
        const QString& targetCode, const QString& statusText, int revision, const QString& modelKey = {});
    bool setTranslationLayout(const TranslatedLayout& layout, const QString& targetCode, const QString& busyProgress,
        int revision);
    void setTranslationError(const QString& message, const QString& actionLabel, bool isSetup, int revision,
        bool hasSource = true);
    int revision() const { return m_revision; }
    bool hasOtherSide() const { return !m_other.isNull() || !m_translateLayout.isEmpty(); }
    bool translationShown() const { return m_translationShown; }
    bool translateActive() const { return m_translateActive; }
    const QList<TextBlock>& translateBlocks() const { return m_translateBlocks; }
    const QString& translateModelKey() const { return m_translateModelKey; }
    const QString& translateTarget() const { return m_translateTarget; }
    const TranslatedLayout& translateLayout() const { return m_translateLayout; }
    // Translated text of the block under `screenPoint` (physical), or empty.
    QString blockTranslationAt(QPoint screenPoint) const;
    // The picture as it was taken, whichever side shows: what its words are read from.
    QImage originalImage() const;
    QImage readableOriginal() const { return pinOnPage(originalImage()); }
    // Its translation, whichever side shows; null: it has one side.
    // For live vector layouts, rendered lazily on demand so normal display keeps
    // only one full bitmap in memory instead of two.
    QImage translatedImage() const;
    const QString& translatedWords() const { return m_translatedWords; }
    void showOtherSide();
    // A word in the floating status pill beside the picture; `stay`: until the next one (正在翻译…), else for a moment.
    void note(const QString& text, bool stay = false);
    // Out of sight while it is edited, and back (it keeps its place).
    void setShown(bool shown);
    // Out of sight for 隐藏全部贴图, and back; independent of setShown.
    void setAllHidden(bool hidden);
    // Out of sight because another pin group is active (#451); independent of setShown and setAllHidden.
    bool groupHidden() const { return m_groupHidden; }
    void setGroupHidden(bool hidden);
    // Out of sight by itself (隐藏, 隐藏其他, GitHub #806), until PinManager::showPutAway.
    bool putAway() const { return m_putAway; }
    void setPutAway(bool away);
    void restyle(); // PinManager::restyle
    bool visibleNow() const { return m_shown && !m_allHidden && !m_groupHidden && !m_putAway; }

    void setTopmost(bool on);
    // 边框和阴影: the border and the shadow round the picture in full, or the
    // picture alone. It stays where it is.
    bool framed() const { return m_framed; }
    void setFramed(bool on);
    // The window on the screen (physical): the picture and what is drawn round it.
    QRect windowRect() const;
    // The mouse goes through it to what is under it (WS_EX_TRANSPARENT).
    // Back by turning it off in its menu, the tray's 取消所有贴图的穿透, the
    // restore hotkey, or by holding Ctrl with the cursor over it (updateReachable).
    void setClickThrough(bool on);
    // What a double click does while it is in full and no text is picked.
    void setDoubleClick(PinDoubleClick action) { m_doubleClick = action; }
    // The keys the window answers to (#187); the arrows and + / - stay fixed.
    void setKeys(const CaptureKeys& keys) { m_keys = keys; }
    // The owner's watcher calls this while any pin is click-through: a pin
    // set to click through takes the mouse while `ctrlDown` with `cursor`
    // (physical) over its picture, and lets it go again after (not while it
    // is dragged or `menuUp`). Returns true when that changed.
    bool updateReachable(bool ctrlDown, QPoint cursor, bool menuUp);
    bool reachable() const { return m_reachable; }
    bool dragging() const { return m_dragging; }
    void close(); // the window destroyed, its pixels let go of at once

    // ---- turning and flipping (the annotations of a turned picture are gone) ----
    void rotate(bool clockwise);
    void flip(bool horizontal);

    // ---- collapsing ----
    PinForm form() const { return m_form; }
    void collapse(PinForm to); // Tile or Edge
    void expand();
    // The PNG bytes kept while collapsed (empty while they are being made, or when in full).
    QByteArray packed() const;
    // The tab on the top edge, when it is one.
    std::optional<QRect> edgeTab() const;
    // A tab put back where it was along its edge (a pin coming back), clear of the other tabs.
    void placeTab(QPoint topLeft);

    // ---- picking text ----
    bool autoOcr() const { return m_autoOcr; }
    bool autoOcrPending() const { return m_autoScan; }
    void setAutoOcr(bool on); // quietly reads lines for direct mouse selection and instant copy-all
    // Supplies already-known lines (copied-text card layout or capture prescan) without re-running OCR.
    void setRecognizedLines(QList<RedactLine> lines, bool announce = false);
    bool hasRecognizedLines() const { return m_readState == ReadState::Ready; }
    const QList<RedactLine>& recognizedLines() const { return m_lines; }
    const QString& recognizedModelKey() const { return m_readModelKey; }
    int recognizedLineCount() const { return static_cast<int>(m_lines.size()); }
    bool textMode() const { return m_textMode; }
    bool canPickText() const { return m_host.readLines != nullptr; }
    void beginTextPick(); // explicit box-select mode (reuses cached lines if already read)
    void endTextPick();
    void clearSelection(); // clears direct text highlight without closing the pin
    void selectAllText(); // highlights all recognized lines (Ctrl+A)
    bool hasPickedText() const { return !m_picked.isEmpty(); }
    QString pickedText() const; // the lines picked now
    bool copyPickedText(); // copies pickedText() and shows confirmation pill
    enum class TextMark { Highlight, Underline, Wave };
    bool canMarkText() const;
    bool markPickedText(TextMark style);
    bool canUndoTextMark(bool redo = false) const;
    void undoTextMark(bool redo = false);
    // Copies all recognized text directly from cached lines (or runs/joins a scan);
    // returns false only when OCR is unavailable/unwired so the caller can show OCR setup.
    bool copyAllRecognizedText();
    void showCopiedAllPill();
    // The pill saying what the pick is doing: 255 while shown, 0 once it has
    // faded out (GitHub #258). For tests.
    int textHintAlpha() const { return m_pillAlpha; }
    QString textPillText() const;
    // The status/hint pill's alpha (255 while shown, 0 when hidden) and the
    // floating pills' body rects (physical, virtual desktop; empty when hidden). For tests.
    int hintAlpha() const { return m_hintAlpha; }
    QString hintText() const { return m_hint; }
    QRect hintPillRect() const { return m_hintPill.rect(); }
    QRect textPillRect() const { return m_textPill.rect(); }
    HWND hintPillHwnd() const { return m_hintPill.hwnd(); }
    HWND textPillHwnd() const { return m_textPill.hwnd(); }
    // The close button shown while the cursor is on it (physical, virtual desktop); empty: none now.
    QRect closeButton() const;
    // The ⋯ button beside it, which opens the menu the right button does; empty: none now.
    QRect menuButton() const;

private:
    enum class ReadState { Unread, Reading, Ready };
    enum class PillKind { None, AutoReady, Reading, PickHint, SelectionHint, Copied, CopiedAll, NoText };
    struct EncodeJob {
        std::atomic<bool> cancelled {false};
        QByteArray bytes;
    };

    static LRESULT CALLBACK proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT handle(UINT message, WPARAM wParam, LPARAM lParam);
    void render(); // the whole window: shadow, border, picture
    void paintBorder(); // the border alone (the focus came or went)
    QColor borderColor() const;
    PinFrame::Corners displayedCorners(const QSize& pictureSize, const QSize& content) const;
    void present(); // the DIB onto the screen, at the opacity
    void setZoom(double zoom, QPoint cursor);
    void releasePixels();
    void applyClickThrough(); // WS_EX_TRANSPARENT = click-through and not reachable
    void applyVisibility();
    void settleEdgeTab(); // a dragged tab let go of: clear of the other pins' tabs
    void updateFrame(); // m_frame for the DPI, the form and m_framed
    QSize fullSize() const;
    const QImage& shownImage() const; // what the window draws at the zoom shown: the picture, or the thumbnail
    double shownZoom() const { return m_form == PinForm::Full ? m_zoom : 1.0; }
    int leastAlpha() const; // of a see-through picture's clear places at m_opacity (copySeeThrough)
    QRect workArea() const; // of the monitor nearest to the picture
    QRect workAreaAt(QPoint point) const; // of the monitor nearest to a point
    QRect monitorAreaAt(QPoint point) const; // full monitor bounds nearest to a point
    QRect pillBounds() const; // work area for floating pills (monitor bounds if the picture sits outside rcWork)
    // Into the work area of the monitor at `anchor`, shown fitted
    // (m_fitZoom) when larger than 90% of it; before the window is made, so
    // it is made on that monitor. Long pictures open readable at their short
    // side's fit inside a scrollable viewport instead of a thin strip.
    void fitToWorkArea(QPoint anchor);
    QSize viewportLimit() const;
    void updateViewportBase(QPoint anchor);
    void clampScroll();
    double minZoom() const; // the smallest step, or the fitted zoom below it
    double maxAllowedZoom() const;
    void drawTextLayer(QImage& canvas, const QRect& picture);
    struct Marks;
    std::unique_ptr<Marks> m_marks[2]; // original and translation have different text geometry
    QImage rawPicture() const;
    QImage rawTranslation() const;
    QImage markedPicture(QImage picture, bool translated) const;
    void marksChanged();
    void drawScrollbars(QImage& canvas, const QRect& window);
    int hitScrollbar(QPoint cursor) const; // 0: none, 1: vertical, 2: horizontal
    void updateScrollHover(QPoint cursor);
    void dragScrollbar(QPoint cursor);
    void showHint(const QString& text, qint64 holdMs, bool stay = false); // (re)starts the moment (caller syncs pills)
    void clearHint();
    void forgetOtherSide(); // the picture is another now: one side, the next revision
    void showPill(PillKind kind); // the text pill: (re)starts its moment (caller syncs pills)
    void clearPill();
    void dismissAutoReadyPill();
    qint64 pillHoldMs() const;
    void scheduleHintTimer(); // wakes only when a hold expires or a fade ticks
    void hintTick(); // the moments' timer: fades the hint and the pill out
    void syncPills(); // positions, paints or hides the floating pills outside the picture
    TranslateChromeLook translateChromeLook() const;
    bool wantsTranslateBar() const;
    void syncTranslateChrome();
    void updateTranslateHover(QPoint cursor);
    void hideTranslateTip();
    void showTranslateTipFor(int blockIndex);
    void handleTranslateBarAction(TranslateBarAction action, QPoint screenAnchor);
    void syncShimmerTimer();
    void shimmerTick();
    void startReadLines(bool background);
    void maybeStartAutoOcr();
    void cancelPendingScan();
    void resetTextInteraction();
    void copyAllWords(const QString& all); // through Host::copyAllText, else copyText
    void invalidateLines();
    bool ocrAvailable() const;
    bool canDirectSelect() const;
    double textHitPadding() const;
    bool hitText(QPoint screen) const;
    void refreshCursor();
    void updatePicked(QPoint cursor);
    void updatePickedFlow(QPoint cursor);
    void finishEncode(const EncodeJob* job);
    QPoint toImage(QPoint screen) const; // a screen point in the picture's pixels
    QPointF toImageF(QPoint screen) const;

    HWND m_hwnd = nullptr;
    Host m_host;
    // pinPixels(): Format_RGB32, alpha forced opaque when drawn, or
    // Format_ARGB32_Premultiplied for a see-through picture; null while collapsed and packed.
    QImage m_image;
    QImage m_scaled; // the picture at m_zoom when that is not 1
    QSize m_imageSize; // the picture's size, whether or not m_image is there
    int m_cornerRadius = 0; // detected symmetric rounded-corner radius of m_image (0 for opaque or arbitrary see-through)
    int m_otherCornerRadius = 0; // m_other's corner radius when swapped across translation
    QPoint m_origin; // the picture's top left, physical (the tile's while collapsed)
    double m_zoom = 1.0;
    double m_fitZoom = 1.0; // the zoom it was pinned at: below 1 for a picture shown fitted (复位 goes back to it)
    double m_wholeFitZoom = 1.0; // zoom that shows the entire image in 90% of work area (floor for zooming out)
    bool m_fittedCap = false; // true: default viewport cap is 90% of work area; false: monitor bounds (1:1 capture)
    QSize m_baseViewportCap; // default max viewport size, physical px
    QSize m_customViewportCap; // set when the user drags a corner on a scrollable pin
    QPoint m_scroll; // top-left of viewport inside zoomed content, physical px (>= 0)
    int m_scrollHot = 0; // 0: none, 1: vertical bar, 2: horizontal bar
    int m_scrollDrag = 0; // active scrollbar drag (1: vertical, 2: horizontal)
    int m_scrollGrab = 0; // cursor offset from thumb start when drag began
    bool m_scrollHintShown = false; // opening or first zoom-into-scroll hint already shown
    bool m_altWheeled = false; // Alt+wheel used: swallow SC_KEYMENU on Alt release
    bool m_scrollResize = false; // corner drag is resizing the viewport rather than zooming
    double m_opacity = 1.0;
    UINT m_dpi = 96;
    PinFrame m_frame;
    bool m_framed = true;
    bool m_bareForSeeThrough = false; // not framed only because its picture is see-through (the constructor)
    bool m_topmost = true;
    bool m_clickThrough = false;
    bool m_reachable = false; // click-through, but Ctrl is held over it
    bool m_screenshot = true;
    QString m_copiedText; // copiedText()
    quint64 m_historyId = 0; // PinHistory entry id (#446)
    bool m_skipHistoryOnClose = false;
    QString m_sourcePath; // original writable image file path (#427)
    QString m_groupId; // pin group id (#451), empty = default group
    bool m_shown = true;
    bool m_allHidden = false;
    bool m_groupHidden = false;
    bool m_putAway = false;
    QByteArray m_project;
    QImage m_other; // legacy/PinKeep other side bitmap; stays null for live vector translations (lazy m_bakedTranslation saves a full bitmap)
    mutable QImage m_bakedTranslation; // lazily rasterized 1x translated image on copy/save/PinKeep/collapse
    QString m_translatedWords;
    bool m_translationShown = false;
    bool m_translateActive = false;
    QString m_translateTarget;
    QString m_translateModelKey;
    QList<TextBlock> m_translateBlocks;
    TranslatedLayout m_translateLayout;
    TranslateBarState m_translateBarState;
    PinTranslateBar m_translateBar;
    PinTranslateTip m_translateTip;
    bool m_translateBarGrace = false;
    int m_hoveredTranslateBlock = -1;
    int m_pendingTipBlock = -1;
    double m_shimmerPhase = 0.0;
    int m_revision = 0;
    bool m_hintStays = false;
    bool m_dragging = false;
    bool m_panning = false;
    bool m_middleDown = false;
    QPoint m_grab; // the cursor less m_origin at the press
    QPoint m_panStartScroll; // m_scroll at the pan press
    int m_wheel = 0; // wheel delta not yet a whole notch (touchpads)
    // "150%", "透明度 80%", "正在翻译…", "Tab 看原文" in a floating pill beside the picture (#164, #191).
    QString m_hint;
    qint64 m_hintSince = 0; // steady clock, ms
    qint64 m_hintHoldMs = 900;
    int m_hintAlpha = 0; // 0: hidden
    // The text pill (floats beside the bottom edge): auto-ready, reading, pick/selection hint, or copy feedback.
    // Fades out after a moment (GitHub #258); hidden while a drag is under way.
    PillKind m_pillKind = PillKind::None;
    qint64 m_pillSince = 0;
    int m_pillAlpha = 0;
    PinPill m_hintPill;
    PinPill m_textPill;
    // The close button while the cursor is on the picture: in the corner on
    // the side it came in from (None: not shown), lit while the cursor is on
    // it, pressed while the left button went down on it.
    void drawCloseButton(QImage& canvas, const QRect& button);
    void updateCloseHover(QPoint cursor); // the cursor moved: which corner, lit or not
    bool m_tracking = false; // TrackMouseEvent asked for WM_MOUSELEAVE
    Corner m_closeCorner = Corner::None;
    bool m_closeHot = false;
    bool m_closePressed = false;
    // The ⋯ button beside it: lit and pressed as the close button is.
    void drawMenuButton(QImage& canvas, const QRect& button);
    bool m_menuHot = false;
    bool m_menuPressed = false;
    // Dragging a corner: which, and the picture as it was at the press.
    Corner m_corner = Corner::None;
    QRect m_resizeStart;
    // Collapsed: its form, the thumbnail, where it was in full, the encode.
    PinForm m_form = PinForm::Full;
    PinDoubleClick m_doubleClick = PinDoubleClick::Reset;
    CaptureKeys m_keys;
    bool m_clickOpened = false; // this click opened a tile or tab: its double click does nothing more
    bool m_swallowUp = false; // a double click collapsed it: its button up must not open it again
    QImage m_thumb;
    QByteArray m_png;
    QPoint m_savedOrigin;
    double m_savedZoom = 1.0;
    QPoint m_savedScroll;
    QSize m_savedViewportCap;
    QPoint m_tileAtCollapse;
    QPoint m_press; // where the left button went down (a click on a tile opens it)
    bool m_moved = false;
    std::shared_ptr<EncodeJob> m_encode;
    // Picking text & cached OCR layer.
    bool m_autoOcr = false;
    bool m_textMode = false; // explicit box-select mode (T)
    bool m_autoScan = false; // current scan started silently in background
    bool m_copyAllWhenReady = false; // Shift+C asked while scan was in flight
    ReadState m_readState = ReadState::Unread;
    QList<RedactLine> m_lines;
    QString m_readModelKey;
    ReadState m_otherReadState = ReadState::Unread;
    QList<RedactLine> m_otherLines;
    QString m_otherReadModelKey;
    QList<PickedLine> m_picked;
    bool m_picking = false; // a drag under way
    bool m_pickDirect = false; // direct flowing drag on text (not explicit box mode)
    bool m_pickDragged = false; // direct drag moved past threshold
    QPoint m_pickStart; // screen, physical
    QRect m_pickBand; // the drag, in picture pixels (explicit box mode)
    std::shared_ptr<std::atomic<bool>> m_scanCancel;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true); // the reading's answer finds this pin gone
    // The DIB the window is drawn from, selected into m_dc.
    HDC m_dc = nullptr;
    HBITMAP m_bitmap = nullptr;
    HGDIOBJ m_oldBitmap = nullptr;
    uchar* m_bits = nullptr;
    QSize m_dibSize;
};

} // namespace ws::capture
