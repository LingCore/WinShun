#include "CaptureSession.h"
#include "PictureElements.h"
#include "RoundedCorners.h"

#include <QColor>
#include <QDateTime>
#include <QDebug>
#include <QGuiApplication>
#include <QMetaEnum>
#include <QPainter>

#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;

namespace ws::capture {

// ---------------------------------------------------------------------------
// CaptureScreen

CaptureScreen::CaptureScreen(int index, QObject* parent)
    : QObject(parent)
    , m_index(index)
{
}

void CaptureScreen::setGeometry(const QRect& rect, qreal dpr, QSize logicalWindow)
{
    const qreal scaleX = 1.0 / bufferScale(logicalWindow.width(), dpr);
    const qreal scaleY = 1.0 / bufferScale(logicalWindow.height(), dpr);
    if (rect == m_rect && dpr == m_dpr && scaleX == m_scaleX && scaleY == m_scaleY)
        return;
    const QRect beforeToolbar = toolbarBounds();
    const QRect beforeAnnotation = annotationArea();
    m_rect = rect;
    m_dpr = dpr;
    m_scaleX = scaleX;
    m_scaleY = scaleY;
    emit geometryChanged();
    if (toolbarBounds() != beforeToolbar)
        emit toolbarBoundsChanged();
    if (annotationArea() != beforeAnnotation)
        emit changed();
}

void CaptureScreen::setWorkArea(const QRect& rect)
{
    if (rect == m_work)
        return;
    m_work = rect;
    emit geometryChanged();
}

QRect CaptureScreen::workArea() const
{
    const QRect work = m_work.intersected(m_rect).translated(-m_rect.topLeft());
    return work.isEmpty() ? bounds() : work;
}

QRect CaptureScreen::toolbarBounds() const
{
    if (m_toolbarBounds.isEmpty())
        return bounds();
    const QRect free = m_toolbarBounds.intersected(bounds());
    return free.isEmpty() ? bounds() : free;
}

void CaptureScreen::setToolbarBounds(const QRect& rect)
{
    const QRect normalized = rect.isEmpty() ? QRect() : rect.intersected(bounds());
    const QRect next = normalized == bounds() ? QRect() : normalized;
    if (next == m_toolbarBounds)
        return;
    m_toolbarBounds = next;
    emit toolbarBoundsChanged();
}

void CaptureScreen::setImage(const QImage& image)
{
    m_image = image;
    m_loupeImageKey = 0;
    if (image.isNull()) {
        m_loupe = {};
        m_color.clear();
        m_colorText.clear();
    }
    emit imageChanged();
}

void CaptureScreen::setState(const QRect& hover, const QRect& selection, bool dimmed, bool adjusting, bool magnifierShown,
    bool home, const QRect& annotationArea, bool hoverImmediate, bool hoverAdds)
{
    const bool flushHold = hoverImmediate && m_hoverMotion.holding() && hover == m_hover;
    if (!flushHold && hover == m_hover && hoverAdds == m_hoverAdds && selection == m_selection && dimmed == m_dimmed
        && adjusting == m_adjusting && magnifierShown == m_magnifierShown && home == m_home
        && annotationArea == m_annotationArea)
        return;
    const bool hoverChanged = hover != m_hover || flushHold;
    m_hover = hover;
    m_hoverAdds = hoverAdds;
    m_selection = selection;
    m_home = home;
    m_annotationArea = annotationArea;
    m_dimmed = dimmed;
    m_adjusting = adjusting;
    m_magnifierShown = magnifierShown;
    bool visualChanged = false;
    if (hoverChanged)
        visualChanged = m_hoverMotion.setTarget(hover, hoverImmediate);
    emit changed();
    if (visualChanged)
        emit hoverVisualChanged();
}

void CaptureScreen::setHoverSpeed(HoverSpeed speed)
{
    if (m_hoverMotion.setSpeed(speed))
        emit hoverVisualChanged();
}

void CaptureScreen::stepHoverAnimation(double dtSeconds)
{
    // Cap a single frame step so a cold-frame hiccup does not skip the motion.
    if (m_hoverMotion.advance(std::clamp(dtSeconds, 0.0, 0.05)))
        emit hoverVisualChanged();
}

void CaptureScreen::snapHoverAnimation()
{
    if (m_hoverMotion.snapToLatest())
        emit hoverVisualChanged();
}

void CaptureScreen::setMagnifierShown(bool shown)
{
    if (shown == m_magnifierShown)
        return;
    m_magnifierShown = shown;
    emit changed();
}

void CaptureScreen::setCursor(bool here, QPoint at, int shape, qreal brushSize, QRgb brushColor)
{
    if (here == m_cursorHere && at == m_cursor && shape == m_cursorShape && brushSize == m_brushSize
        && brushColor == m_brushColor)
        return;
    m_brushSize = brushSize;
    m_brushColor = brushColor;
    const bool moved = here != m_cursorHere || at != m_cursor;
    const bool wasHere = m_cursorHere;
    m_cursorHere = here;
    m_cursor = at;
    m_cursorShape = shape;
    if (moved) {
        bool visualChanged = false;
        if (!here) {
            m_cursorClock.invalidate();
            m_speedOrigin = {-1, -1};
            m_cursorSpeed = 0.0;
            visualChanged = m_hoverMotion.notePointerMove(0.0, 0.0);
        } else {
            if (wasHere && m_cursorClock.isValid()) {
                const qint64 ns = m_cursorClock.nsecsElapsed();
                if (ns > 150'000'000) {
                    m_cursorSpeed = 0.0;
                    m_speedOrigin = at;
                    visualChanged = m_hoverMotion.notePointerMove(0.0, double(ns) * 1e-9);
                    m_cursorClock.restart();
                } else if (ns >= 4'000'000) { // >= 4 ms window avoids 1000 Hz sub-ms quantization jitter
                    const double dt = double(ns) * 1e-9;
                    // m_scaleX / m_scaleY map physical pixels -> logical units (= 1 / dpr).
                    const double dx = double(at.x() - m_speedOrigin.x()) * (m_scaleX > 0.0 ? double(m_scaleX) : 1.0);
                    const double dy = double(at.y() - m_speedOrigin.y()) * (m_scaleY > 0.0 ? double(m_scaleY) : 1.0);
                    const double inst = std::hypot(dx, dy) / dt;
                    // Time-constant EMA (tau = 20 ms) so speed reacts cleanly across any polling rate.
                    const double alpha = 1.0 - std::exp(-dt / 0.020);
                    m_cursorSpeed = m_cursorSpeed * (1.0 - alpha) + inst * alpha;
                    m_speedOrigin = at;
                    visualChanged = m_hoverMotion.notePointerMove(m_cursorSpeed, dt);
                    m_cursorClock.restart();
                }
            } else {
                m_cursorSpeed = 0.0;
                m_speedOrigin = at;
                m_cursorClock.restart();
            }
        }
        if (visualChanged)
            emit hoverVisualChanged();
    }
    if (moved && here && !m_image.isNull()) {
        const bool inside = at.x() >= 0 && at.y() >= 0 && at.x() < m_image.width() && at.y() < m_image.height();
        m_rgb = inside ? m_image.pixel(at) : 0;
        m_color = inside ? colorHex(m_rgb) : QString();
        m_colorText = inside ? capture::colorText(m_rgb, m_colorFormat) : QString();
    }
    emit cursorChanged();
}

QImage CaptureScreen::loupe() const
{
    if (!m_cursorHere || m_image.isNull())
        return {};
    if (m_loupeAt == m_cursor && m_loupeImageKey == m_image.cacheKey())
        return m_loupe;
    constexpr int half = kLoupeCells / 2;
    QImage image(kLoupeCells, kLoupeCells, QImage::Format_RGB32);
    image.fill(Qt::black);
    for (int y = 0; y < kLoupeCells; ++y) {
        const int sy = m_cursor.y() - half + y;
        if (sy < 0 || sy >= m_image.height())
            continue;
        const auto* in = reinterpret_cast<const QRgb*>(m_image.constScanLine(sy));
        auto* out = reinterpret_cast<QRgb*>(image.scanLine(y));
        for (int x = 0; x < kLoupeCells; ++x) {
            const int sx = m_cursor.x() - half + x;
            if (sx >= 0 && sx < m_image.width())
                out[x] = in[sx] | 0xFF000000u;
        }
    }
    m_loupe = image;
    m_loupeAt = m_cursor;
    m_loupeImageKey = m_image.cacheKey();
    return m_loupe;
}

void CaptureScreen::setColorFormat(ColorFormat format)
{
    if (m_colorFormat == format)
        return;
    m_colorFormat = format;
    if (!m_color.isEmpty()) {
        m_colorText = capture::colorText(m_rgb, format);
        emit cursorChanged();
    }
}

void CaptureScreen::setFlash(const QString& text)
{
    if (text == m_flash)
        return;
    m_flash = text;
    emit flashChanged();
}

void CaptureScreen::setNotice(const QString& text)
{
    if (text == m_notice)
        return;
    m_notice = text;
    emit noticeChanged();
}

QSize CaptureScreen::toPhysical(qreal width, qreal height) const
{
    return QSize(static_cast<int>(std::ceil(width / m_scaleX - 1e-6)), static_cast<int>(std::ceil(height / m_scaleY - 1e-6)));
}

QPointF CaptureScreen::toLogical(QPoint p) const
{
    return QPointF(p.x() * m_scaleX, p.y() * m_scaleY);
}

QPointF CaptureScreen::placeToolbar(const QRect& selection, qreal width, qreal height) const
{
    const int gap = static_cast<int>(std::lround(8 * m_dpr));
    return toLogical(capture::placeToolbar(selection, toPhysical(width, height), toolbarBounds(), gap).topLeft);
}

QPointF CaptureScreen::placeSizeLabel(const QRect& selection, qreal width, qreal height, const QRectF& avoid) const
{
    const int gap = static_cast<int>(std::lround(6 * m_dpr));
    // The window's logical px to the monitor's physical ones, as the selection is.
    const QRect taken = avoid.isEmpty()
        ? QRect()
        : QRectF(avoid.x() / m_scaleX, avoid.y() / m_scaleY, avoid.width() / m_scaleX, avoid.height() / m_scaleY).toAlignedRect();
    return toLogical(capture::placeSizeLabel(selection, toPhysical(width, height), bounds(), gap, taken));
}

QPointF CaptureScreen::placeMagnifier(const QPoint& cursor, qreal width, qreal height) const
{
    const int offset = static_cast<int>(std::lround(20 * m_dpr));
    return toLogical(capture::placeMagnifier(cursor, toPhysical(width, height), bounds(), offset));
}

// ---------------------------------------------------------------------------
// CaptureSession

CaptureSession::CaptureSession(QObject* parent)
    : QObject(parent)
    , m_annot(this)
{
    refreshToolbarRows();
    m_noticeTimer.setSingleShot(true);
    m_noticeTimer.setInterval(2500);
    connect(&m_noticeTimer, &QTimer::timeout, this, [this] {
        for (CaptureScreen* s : m_screens)
            s->setNotice({});
    });
    connect(&m_annot, &AnnotationModel::notice, this, &CaptureSession::showNotice);
    connect(&m_codes, &CodeMarks::changed, this, &CaptureSession::codeMarksChanged);
    connect(&m_codes, &CodeMarks::changed, this, &CaptureSession::refreshCodeButton);
    // The toolbar sets the tool on the model itself, not through publish():
    // a tool chosen counts as input (KeyHintPolicy rule 3).
    connect(&m_annot, &AnnotationModel::toolChanged, this, &CaptureSession::hintInput);
    connect(&m_annot, &AnnotationModel::toolChanged, this, [this] {
        if (m_toolQuiet || !m_annot.active())
            return;
        m_toolArmed = false;
        if (m_annot.erasing())
            return; // no tool to keep for the next capture: the one before stays
        m_handTool = m_annot.tool();
        if (m_handTool < 0)
            return;
        m_lastTool = m_handTool;
        const QString name = annot::kindName(annot::tools()[m_handTool].kind);
        if (m_lastTools.value(0) == name)
            return;
        m_lastTools.removeAll(name);
        m_lastTools.prepend(name);
        emit lastToolsChanged();
    });
    // panelChanged: the tool's width or colour, which its tip at the pointer shows (GitHub #461).
    for (const auto change : {&AnnotationModel::toolChanged, &AnnotationModel::gestureChanged,
             &AnnotationModel::editingChanged, &AnnotationModel::selectionChanged, &AnnotationModel::pickingChanged,
             &AnnotationModel::panelChanged})
        connect(&m_annot, change, this, &CaptureSession::refreshCursor);
    for (const auto change : {&AnnotationModel::gestureChanged, &AnnotationModel::editingChanged,
             &AnnotationModel::numberEditChanged, &AnnotationModel::pickingChanged})
        connect(&m_annot, change, this, &CaptureSession::refreshKeyHints);
    m_hintClock.start();
    m_hintTimer.setSingleShot(true);
    connect(&m_hintTimer, &QTimer::timeout, this, &CaptureSession::refreshKeyHints);
}

QStringList CaptureSession::keyHintRows() const
{
    if (!m_active || m_phase == Phase::Dragging || m_phase == Phase::Adjusting || m_phase == Phase::Annotating)
        return {};
    if (m_annot.active() && (m_annot.gestureActive() || m_annot.pathActive() || m_annot.editingText()
            || m_annot.editingNumber() || m_annot.picking()))
        return {};
    if (m_sizeEditing) // the keys are the panel's
        return {};
    QStringList rows;
    if (quickPicking()) // 识别屏幕文字 / 截图并贴图: picking a region is all there is
        return {u"wheel"_s, u"tab"_s, u"wasd"_s, u"quit"_s};
    if (m_selection.screen < 0) { // a press not yet a drag too: what it was over
        // 选好就复制: the capture ends as the mouse is let go, and no toolbar
        // comes. Said first, to whoever turned it on and then looked for the
        // toolbar (GitHub #589).
        if (m_copyOnSelect)
            rows.append(u"copyOnSelect"_s);
        rows.append({u"wheel"_s, u"tab"_s, u"wasd"_s, u"size"_s});
        if (!m_selectionHistory.empty())
            rows.append(u"recall"_s);
        if (m_historyAvailable)
            rows.append(u"history"_s);
        if (m_ocrAvailable)
            rows.append(u"ocr"_s);
        rows.append(u"quit"_s);
    } else if (m_annot.active() && m_annot.tool() >= 0) {
        // Shift: squares and circles, 15° lines, straight strokes; nothing for text, numbers or redaction.
        const auto kind = annot::tools().value(m_annot.tool()).kind;
        if (kind != annot::Kind::Text && kind != annot::Kind::Number && kind != annot::Kind::Redact)
            rows.append(u"shift"_s);
        // Something is there to line up with (Align.h).
        if (m_annot.hasItems() && (kind == annot::Kind::Rect || kind == annot::Kind::Ellipse || kind == annot::Kind::Spotlight))
            rows.append(u"free"_s);
        rows.append({u"width"_s, u"undo"_s, u"duplicate"_s, u"delete"_s, u"toolOff"_s, u"hide"_s});
    } else if (m_annot.active() && m_annot.erasing()) {
        rows = {u"undo"_s, u"eraserOff"_s, u"hide"_s};
    } else {
        rows = {u"copy"_s};
        if (m_annot.keys().has(KeyAction::Save)) // none when the user cleared it (#187)
            rows.append(u"save"_s);
        if (m_annot.keys().has(KeyAction::Pin))
            rows.append(u"pin"_s);
        if (m_lineAvailable && m_annot.keys().has(KeyAction::Hang))
            rows.append(u"hang"_s);
        rows.append({u"arrows"_s, u"expand"_s, u"size"_s});
        if (m_ocrAvailable)
            rows.append(u"ocr"_s);
        // A long screenshot scrolls one window; no row with both keys cleared (#455).
        if (m_selection.screen != kDesktop && (m_annot.keys().has(KeyAction::Long) || m_annot.keys().has(KeyAction::Record)))
            rows.append(u"long"_s);
        if (m_recalledSelection >= 0)
            rows.append(u"recalled"_s);
    }
    return rows;
}

void CaptureSession::refreshKeyHints()
{
    QStringList rows = keyHintRows();
    const qint64 now = hintNow();
    using Stage = KeyHintPolicy::Stage;
    m_hintPolicy.setStage(!m_active || rows.isEmpty() ? Stage::None
            : m_selection.screen >= 0                ? Stage::Selected
                                                     : Stage::Choosing,
        now);
    m_hintPolicy.tick(now);
    if (const qint64 due = m_hintPolicy.nextDeadline(); due >= 0)
        m_hintTimer.start(static_cast<int>(std::max<qint64>(0, due - now)));
    else
        m_hintTimer.stop();
    const bool shown = m_hintPolicy.shown();
    if (rows == m_keyHints && shown == m_hintsShown)
        return;
    m_keyHints = std::move(rows);
    m_hintsShown = shown;
    emit keyHintsChanged();
}

void CaptureSession::hintInput()
{
    m_hintPolicy.input(hintNow());
    refreshKeyHints();
}

void CaptureSession::setKeys(const CaptureKeys& keys)
{
    m_annot.setKeys(keys);
    refreshKeyHints();
}

void CaptureSession::setKeyHints(bool on)
{
    m_hintPolicy.setEnabled(on);
    refreshKeyHints();
}

void CaptureSession::quietKeyHints()
{
    m_hintPolicy.setQuiet();
    refreshKeyHints();
}

void CaptureSession::setQuickMode(QuickMode mode)
{
    const QuickMode before = std::exchange(m_quickMode, mode);
    if (before == mode)
        return;
    emit quickModeChanged();
    if ((before == QuickMode::Ocr) != (mode == QuickMode::Ocr))
        emit ocrOnlyChanged();
    refreshKeyHints();
}

void CaptureSession::setCopyOnSelect(bool on)
{
    if (std::exchange(m_copyOnSelect, on) != on)
        refreshKeyHints(); // its row says what letting go of the mouse does
}

void CaptureSession::setWindowsOnly(bool on)
{
    if (std::exchange(m_windowsOnly, on) == on)
        return;
    emit windowsOnlyChanged(on);
    // Under the pointer at once, without a move: the window, or its smallest
    // control there, not a level the wheel stepped out to with the other kind.
    if (m_active && m_phase == Phase::Hover && m_cursorScreen >= 0) {
        m_hoverScreen = -1;
        m_hoverAll = false;
        updateHover(m_cursorScreen, m_cursorAt);
        publish();
    }
}

void CaptureSession::setHoverAnimation(HoverSpeed speed)
{
    if (std::exchange(m_hoverSpeed, speed) == speed)
        return;
    for (CaptureScreen* s : m_screens)
        s->setHoverSpeed(speed);
    emit hoverAnimationChanged();
}

void CaptureSession::setHistoryAvailable(bool on)
{
    m_historyAvailable = on;
    refreshKeyHints();
}

void CaptureSession::keepKeyHints(bool on)
{
    // The setting now, for this capture too: 不再显示 hides them, 一直显示 leaves them up.
    m_hintPolicy.keep(on);
    refreshKeyHints();
    emit keyHintsKept(on);
    if (!on && m_active)
        showNotice(tr("已关闭快捷键提示 · 按 ? 临时显示，截图设置里可重新打开"));
}



void CaptureSession::setStyles(const annot::StyleMemory& styles)
{
    m_styles = styles;
    m_stylesChanged = false;
}

annot::StyleMemory CaptureSession::styles() const
{
    return m_annot.active() ? m_annot.styles() : m_styles;
}

bool CaptureSession::stylesChanged() const
{
    return m_stylesChanged || (m_annot.active() && m_annot.stylesChanged());
}

void CaptureSession::setLastTools(const QStringList& names)
{
    const QList<annot::ToolInfo>& tools = annot::tools();
    QStringList known;
    m_lastTool = -1;
    for (const QString& name : names) {
        const auto tool = std::ranges::find_if(tools, [&](const annot::ToolInfo& info) { return annot::kindName(info.kind) == name; });
        if (tool == tools.end() || known.contains(name))
            continue;
        if (known.isEmpty())
            m_lastTool = int(tool - tools.begin());
        known.append(name);
    }
    if (std::exchange(m_lastTools, known) != known)
        emit lastToolsChanged();
}

void CaptureSession::setToolbarHidden(bool hidden)
{
    if (!m_active || m_selection.screen < 0)
        hidden = false;
    if (std::exchange(m_toolbarHidden, hidden) != hidden)
        emit toolbarHiddenChanged();
}

void CaptureSession::setToolHintSeen(bool seen)
{
    if (std::exchange(m_toolHintSeen, seen) != seen)
        emit toolHintSeenChanged();
}

// A word by the selection, for a moment: on the monitor the annotations are
// on, else the one the cursor is on.
void CaptureSession::showNotice(const QString& text)
{
    const int target = m_selection.screen >= 0 ? homeOf(m_selection.screen, m_selection.rect)
        : m_parked                             ? homeOf(m_parkedSelection.screen, m_parkedSelection.rect)
                                               : m_cursorScreen;
    for (CaptureScreen* s : m_screens)
        s->setNotice(s->index() == target ? text : QString());
    m_noticeTimer.start();
    m_switchNotice = false;
}

// The model follows the selection: it begins when a selection is settled,
// moves with it, and ends when the selection goes without annotations.
void CaptureSession::syncAnnotation()
{
    const bool settled = m_selection.screen >= 0
        && (m_phase == Phase::Selected || m_phase == Phase::Annotating || m_phase == Phase::Adjusting);
    if (settled) {
        CaptureScreen* s = screenAt(m_selection.screen);
        if (s && (!m_annot.active() || m_annotScreen != m_selection.screen)) {
            // Onto another monitor or over several (#409, never with annotations):
            // a picture of its own, the tool chosen kept.
            // A selection newly made: the tool last in hand, where the user
            // wants that (m_keepTool); a region picked for one purpose draws nothing.
            const bool fresh = !m_annot.active();
            const int tool = !fresh ? m_annot.tool() : m_keepTool && !quickPicking() ? m_handTool : -1;
            retireAnnotation();
            const CaptureScreen* home = screenAt(homeOf(m_selection.screen, m_selection.rect));
            m_toolQuiet = true;
            m_annot.begin(pictureOf(m_selection.screen), home ? home->dpr() : s->dpr(), m_styles);
            m_annotScreen = m_selection.screen;
            if (tool >= 0)
                m_annot.setTool(tool);
            m_toolQuiet = false;
            if (fresh)
                m_toolArmed = tool >= 0;
        }
        if (m_annot.active())
            m_annot.setSelection(m_selection.rect);
    } else if (m_annot.active() && !m_parked && !m_annot.hasItems() && !(m_phase == Phase::Pressed && m_previous.screen >= 0)) {
        // (A press beside the selection may be a click that only makes it
        // larger: the tool in hand would be put down by it, #776.)
        retireAnnotation();
    }
    // The codes in it are looked for once it holds still; a region picked for one purpose has no use for them.
    if (settled && m_annot.active() && !quickPicking())
        m_codes.watch(m_annot.base(), m_selection.rect);
    else
        m_codes.clear();
}

QVariantList CaptureSession::codeMarks() const
{
    QVariantList marks;
    for (const QrCode& code : m_codes.codes()) {
        marks.append(QVariantMap {{u"x"_s, code.box.x()}, {u"y"_s, code.box.y()}, {u"width"_s, code.box.width()},
            {u"height"_s, code.box.height()}, {u"text"_s, code.text}, {u"link"_s, !qrLink(code.text).isEmpty()}});
    }
    return marks;
}

void CaptureSession::readCode(int index, int modifiers)
{
    const QList<QrCode>& codes = m_codes.codes();
    if (!m_active || index < 0 || index >= codes.size())
        return;
    const QString& text = codes[index].text;
    // Only an explicit Ctrl+click on this mark may bypass the results panel.
    const QString link = modifiers == Qt::ControlModifier ? qrLink(text) : QString();
    m_pickedCode = link.isEmpty() ? text : link;
    finish(link.isEmpty() ? Action::Qr : Action::OpenQrLink);
}

void CaptureSession::retireAnnotation()
{
    if (m_annot.active()) {
        if (m_annot.stylesChanged()) {
            m_styles = m_annot.styles();
            m_stylesChanged = true;
        }
        m_toolQuiet = true;
        m_annot.end();
        m_toolQuiet = false;
    }
    m_annotScreen = -1;
}

void CaptureSession::dropParked()
{
    if (!m_parked)
        return;
    m_parked = false;
    m_parkedSelection = {};
    retireAnnotation();
}

void CaptureSession::begin(std::vector<CaptureScreen*> screens, Windows windows)
{
    m_pendingButton = Qt::NoButton;
    m_screens = std::move(screens);
    m_windows = std::move(windows);
    QRect all;
    for (const CaptureScreen* s : m_screens)
        all |= s->rect();
    m_desktop.m_rect = all;
    m_desktop.m_image = {}; // made from these monitors' pictures when asked for
    m_hoverAll = false;
    m_flyout = {};
    m_phase = Phase::Hover;
    m_releaseClock.invalidate();
    m_grewByClick = false;
    m_wheelExpandSum = 0;
    m_wheelExpandNotched = false;
    m_handTool = m_keepTool ? m_lastTool : -1;
    m_toolArmed = false;
    m_recalledSelection = -1;
    m_selection = {};
    m_previous = {};
    m_pressShift = false;
    m_handle = Handle::None;
    m_spaceHeld = false;
    m_adjustShift = {};
    m_cursorScreen = -1;
    m_cursorCovered = false;
    m_plainScreen = -1;
    setToolsAside(false);
    m_shiftAlone = false;
    m_hoverScreen = -1;
    m_chain.clear();
    m_level = 0;
    m_parked = false;
    m_parkedSelection = {};
    m_annot.end();
    m_annotScreen = -1;
    if (std::exchange(m_sizeEditing, false))
        emit sizeEditingChanged();
    if (std::exchange(m_toolbarSecondRowExpanded, false))
        emit toolbarSecondRowExpandedChanged();
    setRatio({}); // a shape is held for the capture it was chosen in
    setCornerRadius(m_defaultCornerRadius);
    if (std::exchange(m_toolbarHidden, false))
        emit toolbarHiddenChanged();
    m_pickedCode.clear();
    m_hintPolicy.begin(hintNow()); // afresh (rule 8); publish() below sets its stage
    for (CaptureScreen* s : m_screens) {
        s->setHoverSpeed(m_hoverSpeed);
        s->setFlash({});
        s->setNotice({});
        s->setColorFormat(m_colorFormat);
    }
    const bool was = m_active;
    m_active = true;
    publish();
    if (!was)
        emit activeChanged();
    emit selectionChanged();
}

void CaptureSession::replaceShot(Windows windows, int screen, const QRect& rect, const std::optional<annot::Document>& doc)
{
    retireAnnotation();
    if (std::exchange(m_sizeEditing, false))
        emit sizeEditingChanged();
    setRatio({});
    m_recalledSelection = -1;
    m_pendingButton = Qt::NoButton;
    m_wheelExpandSum = 0;
    m_wheelExpandNotched = false;
    m_windows = std::move(windows);
    m_desktop.m_image = {}; // the monitors show other pictures now
    m_hoverAll = false;
    m_flyout = {};
    m_selection = {};
    m_previous = {};
    m_pressShift = false;
    m_handle = Handle::None;
    m_hoverScreen = -1;
    m_chain.clear();
    m_level = 0;
    m_parked = false;
    m_parkedSelection = {};
    m_phase = Phase::Hover;
    if (CaptureScreen* s = screenAt(screen); s && !rect.isEmpty() && s->bounds().contains(rect)) {
        m_selection = {screen, rect};
        m_phase = Phase::Selected;
        if (const QImage picture = pictureOf(screen); doc && !doc->items.isEmpty() && doc->canvas == picture.size()) {
            m_annot.begin(picture, *doc, m_styles);
            m_annotScreen = screen;
        }
        syncAnnotation();
    }
    emit selectionChanged();
    if (m_cursorScreen >= 0) {
        if (m_phase == Phase::Hover)
            updateHover(m_cursorScreen, m_cursorAt);
        updateCursor(m_cursorScreen, m_cursorAt);
    }
    publish();
}

CaptureSession::Kept CaptureSession::kept() const
{
    const Pick& pick = m_parked ? m_parkedSelection : m_selection;
    Kept k {pick.screen, pick.rect, std::nullopt};
    if (m_annot.active() && m_annot.hasItems() && m_annotScreen == pick.screen)
        k.doc = m_annot.committedDocument();
    return k;
}

void CaptureSession::setFlyout(const QRect& rect)
{
    m_flyout = rect;
    if (m_cursorScreen >= 0 && m_phase == Phase::Hover) {
        m_hoverScreen = -1; // picked again with it
        updateHover(m_cursorScreen, m_cursorAt);
        publish();
    }
}

void CaptureSession::refreshHover()
{
    if (m_active && (m_phase == Phase::Hover || shiftPicking()) && m_cursorScreen >= 0) {
        updateHover(m_cursorScreen, m_cursorAt);
        publish();
    }
}

void CaptureSession::setColorFormat(ColorFormat format)
{
    if (std::exchange(m_colorFormat, format) == format)
        return;
    for (CaptureScreen* s : m_screens)
        s->setColorFormat(format);
    emit colorFormatChanged(format);
}

void CaptureSession::setOcrAvailable(bool on)
{
    if (std::exchange(m_ocrAvailable, on) != on)
        emit ocrAvailableChanged();
    refreshKeyHints();
}

void CaptureSession::setLineAvailable(bool on)
{
    if (std::exchange(m_lineAvailable, on) != on)
        emit lineAvailableChanged();
    refreshKeyHints();
}

void CaptureSession::setHiddenButtons(const QStringList& ids)
{
    if (m_hiddenButtons == ids)
        return;
    m_hiddenButtons = ids;
    qInfo() << "Screen capture: toolbar buttons left off:" << ids;
    emit hiddenButtonsChanged();
    refreshToolbarRows();
}

QStringList CaptureSession::toolbarRowsOf(const toolbar::Rows& buttons)
{
    QStringList rows;
    for (const QStringList& row : buttons)
        rows.append(row.join(u','));
    return rows;
}

void CaptureSession::setToolbarOrder(const QString& order)
{
    m_toolbarOrder = order;
    refreshToolbarRows();
}

void CaptureSession::setButtonFamilies(bool together)
{
    m_buttonFamilies = together;
    refreshToolbarRows();
}

void CaptureSession::setToolbarFoldSecondRow(bool folded)
{
    if (m_toolbarFoldSecondRow == folded)
        return;
    m_toolbarFoldSecondRow = folded;
    if (std::exchange(m_toolbarSecondRowExpanded, false))
        emit toolbarSecondRowExpandedChanged();
    emit toolbarFoldSecondRowChanged();
}

void CaptureSession::setToolbarSecondRowExpanded(bool expanded)
{
    if (m_toolbarSecondRowExpanded == expanded)
        return;
    m_toolbarSecondRowExpanded = expanded;
    emit toolbarSecondRowExpandedChanged();
}

void CaptureSession::refreshCodeButton()
{
    const bool code = !m_codes.codes().isEmpty();
    // With the pointer on the toolbar it waits: the buttons beside it would move as they are clicked.
    if (m_codeButton == code || (m_active && m_cursorCovered))
        return;
    m_codeButton = code;
    refreshToolbarRows();
}

void CaptureSession::refreshToolbarRows()
{
    toolbar::Rows buttons = toolbar::rowsFrom(m_toolbarOrder);
    if (!m_codeButton) {
        for (QStringList& row : buttons)
            row.removeAll(u"qr"_s);
    }
    const QStringList rows = toolbarRowsOf(m_buttonFamilies ? toolbar::inFamilies(buttons, m_hiddenButtons) : buttons);
    if (m_toolbarRows == rows)
        return;
    m_toolbarRows = rows;
    qInfo() << "Screen capture: toolbar rows:" << rows;
    emit toolbarRowsChanged();
}

void CaptureSession::end()
{
    m_noticeTimer.stop();
    for (CaptureScreen* s : m_screens) {
        s->setState({}, {}, false, false, false);
        s->setCursor(false, {-1, -1}, Qt::CrossCursor);
        s->setFlash({});
        s->setNotice({});
    }
    retireAnnotation();
    m_parked = false;
    m_parkedSelection = {};
    m_screens.clear();
    m_desktop.m_image = {};
    m_hoverAll = false;
    m_windows = {};
    m_flyout = {};
    m_chain.clear();
    m_selection = {};
    m_previous = {};
    m_pressShift = false;
    m_spaceHeld = false;
    m_adjustShift = {};
    m_phase = Phase::Hover;
    m_wheelExpandSum = 0;
    m_wheelExpandNotched = false;
    if (std::exchange(m_sizeEditing, false))
        emit sizeEditingChanged();
    if (std::exchange(m_toolbarSecondRowExpanded, false))
        emit toolbarSecondRowExpandedChanged();
    setRatio({});
    setCornerRadius(m_defaultCornerRadius);
    const QuickMode previousMode = std::exchange(m_quickMode, QuickMode::None);
    if (previousMode != QuickMode::None) {
        emit quickModeChanged();
        if (previousMode == QuickMode::Ocr)
            emit ocrOnlyChanged();
    }
    if (std::exchange(m_active, false))
        emit activeChanged();
    m_codes.clear(); // and the picture it read, a whole monitor's
    emit selectionChanged();
    refreshKeyHints();
}

CaptureScreen* CaptureSession::screenAt(int index) const
{
    if (index == kDesktop)
        return m_screens.size() > 1 ? &m_desktop : nullptr;
    const auto found = std::ranges::find(m_screens, index, &CaptureScreen::index);
    return found != m_screens.end() ? *found : nullptr;
}

// ---- over several monitors (GitHub #409) ----------------------------------------

QImage CaptureSession::desktopPicture() const
{
    if (m_desktop.m_image.isNull() && m_screens.size() > 1) {
        const QRect all = m_desktop.rect();
        QImage::Format format = QImage::Format_RGB32;
        for (const CaptureScreen* s : m_screens) {
            if (s->hasImage()) {
                format = s->image().format();
                break;
            }
        }
        QImage picture(all.size(), format);
        picture.fill(QColor(Qt::black)); // between monitors of different sizes
        QPainter painter(&picture);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        for (const CaptureScreen* s : m_screens)
            painter.drawImage(s->origin() - all.topLeft(), s->image());
        painter.end();
        m_desktop.m_image = picture;
    }
    return m_desktop.m_image;
}

QImage CaptureSession::pictureOf(int screen) const
{
    if (screen == kDesktop)
        return desktopPicture();
    const CaptureScreen* s = screenAt(screen);
    return s ? s->image() : QImage();
}

QRect CaptureSession::virtualRect(int screen, const QRect& rect) const
{
    const CaptureScreen* s = screenAt(screen);
    return s ? rect.translated(s->origin()) : QRect();
}

int CaptureSession::homeOf(int screen, const QRect& rect) const
{
    if (screen != kDesktop)
        return screenAt(screen) ? screen : -1;
    if (!screenAt(kDesktop))
        return -1;
    // The toolbar goes under the selection, right edges together: on the
    // monitor of that corner; in a gap between monitors, on the one with most of it.
    const QRect global = rect.translated(m_desktop.origin());
    int best = -1;
    qint64 most = 0;
    for (const CaptureScreen* s : m_screens) {
        if (s->rect().contains(global.bottomRight()))
            return s->index();
        const QRect common = s->rect().intersected(global);
        const qint64 area = qint64(std::max(0, common.width())) * std::max(0, common.height());
        if (area > most) {
            most = area;
            best = s->index();
        }
    }
    return best;
}

bool CaptureSession::inSpace(int screen, int space) const
{
    return space >= 0 && screenAt(screen) && (space == screen || (space == kDesktop && screenAt(kDesktop)));
}

QPoint CaptureSession::toSpace(int screen, QPoint p, int space) const
{
    const CaptureScreen* from = screenAt(screen);
    const CaptureScreen* to = screenAt(space);
    return from && to ? p + from->origin() - to->origin() : p;
}

bool CaptureSession::onMonitor(QPoint global) const
{
    return std::ranges::any_of(m_screens, [global](const CaptureScreen* s) { return s->rect().contains(global); });
}

CaptureSession::Pick CaptureSession::fromDesktop(const QRect& rect) const
{
    const QRect global = rect.translated(m_desktop.origin());
    for (const CaptureScreen* s : m_screens) {
        if (s->rect().contains(global))
            return {s->index(), global.translated(-s->origin())};
    }
    return {kDesktop, rect};
}

CaptureSession::Pick CaptureSession::settled(const Pick& pick) const
{
    // Annotations stay on the picture they were drawn on.
    return pick.screen == kDesktop && !hasAnnotations() ? fromDesktop(pick.rect) : pick;
}

CaptureSession::Pick CaptureSession::drawn(int screen, QPoint from, QPoint to, QSize ratio) const
{
    const CaptureScreen* s = screenAt(screen);
    if (const CaptureScreen* desktop = screenAt(kDesktop);
        desktop && !s->bounds().contains(to) && onMonitor(s->origin() + to)) {
        const QPoint shift = s->origin() - desktop->origin();
        return fromDesktop(spanRatio(from + shift, clampTo(kDesktop, to + shift), ratio, desktop->bounds()));
    }
    return {screen, spanRatio(from, clampTo(screen, to), ratio, s->bounds())};
}

QSize CaptureSession::dragRatio(Qt::KeyboardModifiers modifiers, QSize withShift) const
{
    if (!m_ratio.isEmpty())
        return m_ratio;
    return modifiers & Qt::ShiftModifier ? withShift : QSize();
}

void CaptureSession::modifierChanged(Qt::KeyboardModifier modifier, bool down)
{
    if (!screenAt(m_moveScreen))
        return;
    if (m_phase == Phase::Pressed)
        m_moveModifiers.setFlag(modifier, down); // for the release (pointerRelease)
    if (m_phase != Phase::Adjusting
        && !(m_phase == Phase::Dragging && modifier == Qt::ShiftModifier)
        && !(m_phase == Phase::Selected && modifier == Qt::ShiftModifier)) {
        if (modifier == Qt::ShiftModifier && !down)
            setToolsAside(false);
        return;
    }
    // The mouse did not move: where it was without Shift stays.
    const int plainScreen = m_plainScreen;
    const QPoint plainAt = m_plainAt;
    pointerMove(m_moveScreen, m_moveAt, m_moveModifiers.setFlag(modifier, down));
    m_plainScreen = plainScreen;
    m_plainAt = plainAt;
}

void CaptureSession::setToolsAside(bool aside)
{
    if (aside == m_toolsAside)
        return;
    m_toolsAside = aside;
    emit toolsAsideChanged();
}

void CaptureSession::pointerOverTools(int screen, QPoint p, Qt::KeyboardModifiers modifiers)
{
    if (!m_active || m_toolsAside || !screenAt(screen))
        return;
    if (!modifiers.testFlag(Qt::ShiftModifier)) {
        m_plainScreen = screen;
        m_plainAt = p;
        return;
    }
    if (screen == m_plainScreen && (p - m_plainAt).manhattanLength() < dragStart(screen))
        return;
    const bool covered = std::exchange(m_cursorCovered, false);
    if (m_phase != Phase::Selected || !shiftPickingAt(screen, clampTo(screen, p), modifiers)) {
        m_cursorCovered = covered; // no element to add here: the tools stay
        return;
    }
    m_shiftAlone = false; // held to pick, not for the colour's next format
    setToolsAside(true);
    pointerMove(screen, p, modifiers);
}

bool CaptureSession::shiftPickingAt(int screen, QPoint p, Qt::KeyboardModifiers modifiers) const
{
    const bool pressedOverPrevious = m_phase == Phase::Pressed && m_previous.screen >= 0;
    if (m_phase != Phase::Selected && !pressedOverPrevious)
        return false;
    if (!(modifiers & Qt::ShiftModifier))
        return false;
    if (m_sizeEditing || quickPicking() || m_annot.pathActive() || m_annot.editingText() || m_annot.editingNumber())
        return false;
    if (m_cursorCovered || !screenAt(screen))
        return false;
    const Pick& base = pressedOverPrevious ? m_previous : m_selection;
    if (base.screen < 0)
        return false;
    if ((!screenAt(kDesktop) || hasAnnotations()) && !inSpace(screen, base.screen))
        return false;
    if (inSpace(screen, base.screen)
        && handleAt(base.rect, toSpace(screen, p, base.screen), reach(screen)) != Handle::None)
        return false;
    return true;
}

bool CaptureSession::shiftPicking() const
{
    const Qt::KeyboardModifiers mods = (m_phase == Phase::Pressed && m_previous.screen >= 0 && m_pressShift)
        ? (m_moveModifiers | Qt::ShiftModifier)
        : m_moveModifiers;
    return shiftPickingAt(m_cursorScreen, m_cursorAt, mods);
}

void CaptureSession::carryDrag(QPoint delta)
{
    const CaptureScreen* at = screenAt(m_selection.screen);
    if (!at || delta.isNull())
        return;
    // The monitor's own bounds; a box over several is on the desktop, and may go anywhere on it.
    const QRect moved = dragHandle(m_selection.rect, Handle::Move, delta, at->bounds());
    Pick next {m_selection.screen, moved};
    if (m_selection.screen == kDesktop) {
        next = fromDesktop(moved);
        if (homeOf(next.screen, next.rect) < 0)
            return; // all of it between monitors, on none: it stays where it was
    }
    m_pressAt += moved.topLeft() - m_selection.rect.topLeft(); // by what it went, whichever space it is now in
    if (next.screen != m_selection.screen) {
        m_selection = next;
        emit selectionChanged();
    } else {
        m_selection.rect = next.rect;
    }
}

void CaptureSession::carryAdjust(QPoint delta)
{
    const CaptureScreen* start = screenAt(m_startScreen);
    if (!start || delta.isNull())
        return;
    const CaptureScreen* desktop = screenAt(kDesktop);
    if (!desktop || hasAnnotations()) {
        const QRect moved = dragHandle(m_selection.rect, Handle::Move, delta, start->bounds());
        const QPoint step = moved.topLeft() - m_selection.rect.topLeft();
        if (step.isNull())
            return;
        m_adjustShift += step;
        m_pressAt += step;
        m_selection.rect = moved;
        return;
    }
    const CaptureScreen* current = screenAt(m_selection.screen);
    if (!current)
        return;
    const QRect curDesktop = m_selection.rect.translated(current->origin() - desktop->origin());
    const QRect movedDesktop = dragHandle(curDesktop, Handle::Move, delta, desktop->bounds());
    const Pick next = fromDesktop(movedDesktop);
    if (homeOf(next.screen, next.rect) < 0)
        return; // all of it between monitors, on none: it stays where it was
    const QPoint step = movedDesktop.topLeft() - curDesktop.topLeft();
    if (step.isNull())
        return;
    m_adjustShift += step;
    m_pressAt += step;
    if (next.screen != m_selection.screen) {
        m_selection = next;
        emit selectionChanged();
    } else {
        m_selection.rect = next.rect;
    }
}

QRect CaptureSession::hoverRect() const
{
    return m_level < m_chain.size() ? m_chain[m_level] : QRect();
}

QPoint CaptureSession::clampTo(int screen, QPoint p) const
{
    const CaptureScreen* s = screenAt(screen);
    if (!s)
        return p;
    return QPoint(std::clamp(p.x(), 0, std::max(0, s->pixels().width() - 1)),
        std::clamp(p.y(), 0, std::max(0, s->pixels().height() - 1)));
}

int CaptureSession::reach(int screen) const
{
    const CaptureScreen* s = screenAt(screen);
    return static_cast<int>(std::lround(6 * (s ? s->dpr() : 1.0)));
}

int CaptureSession::dragStart(int screen) const
{
    const CaptureScreen* s = screenAt(screen);
    return std::max(2, static_cast<int>(std::lround(3 * (s ? s->dpr() : 1.0))));
}

void CaptureSession::updateHover(int screen, QPoint p)
{
    const CaptureScreen* s = screenAt(screen);
    if (!s)
        return;
    const QPoint origin = s->rect().topLeft();
    // The flyout, when there is one, first: it is over everything listed.
    const std::size_t above = m_flyout.isEmpty() ? 0 : 1;
    std::vector<QRect> tops;
    tops.reserve(m_windows.tops.size() + above);
    if (above)
        tops.push_back(m_flyout.translated(-origin));
    for (const QRect& r : m_windows.tops)
        tops.push_back(r.translated(-origin));
    const auto children = [this, origin, above](std::size_t i) {
        std::vector<QRect> list;
        if (m_windows.children && i >= above) {
            for (const QRect& r : m_windows.children(i - above))
                list.push_back(r.translated(-origin));
        }
        return list;
    };
    // 只检测窗口 (#360): the window itself and the screen; its child windows are
    // not listed, UI Automation is not asked and the picture is not read.
    std::vector<QRect> chain = m_windowsOnly ? hitChain(tops, {}, p, s->bounds()) : hitChain(tops, children, p, s->bounds());
    if (!m_windowsOnly) {
        const auto window = std::ranges::find_if(tops, [&](const QRect& r) { return r.intersected(s->bounds()).contains(p); });
        // UI Automation may know more of the window than its child windows.
        if (m_windows.probe && (m_phase == Phase::Hover || shiftPickingAt(screen, p, m_moveModifiers))
            && window != tops.end()) {
            if (const auto i = static_cast<std::size_t>(window - tops.begin()); i >= above)
                m_windows.probe(i - above, origin + p);
        }
        // And the picture shows what neither of them lists.
        if (m_windows.elements) {
            const QRect area = window != tops.end() ? window->intersected(s->bounds()) : s->bounds();
            std::vector<QRect> seen = m_windows.elements(area.translated(origin), origin + p);
            for (QRect& r : seen)
                r.translate(-origin);
            chain = withElements(std::move(chain), seen, s->dpr());
        }
    }
    // Stepped out with the wheel: stays out while that pick is still there.
    std::size_t level = 0;
    if (screen == m_hoverScreen && m_level > 0 && m_level < m_chain.size()) {
        const auto same = std::ranges::find(chain, m_chain[m_level]);
        if (same != chain.end())
            level = static_cast<std::size_t>(same - chain.begin());
    }
    m_hoverScreen = screen;
    m_chain = std::move(chain);
    m_level = level;
}

// The cursor over `p` of the selection's monitor, once it is settled: the
// selected annotation's handles first, then the selection's own, then what
// the annotations say (the tool's cross, a movable object), else the
// selection's (Move inside it).
int CaptureSession::cursorShapeAt(int screen, QPoint p, bool* tool) const
{
    if (tool)
        *tool = true;
    // In the selection's pixels (the desktop picture's when it is over several monitors).
    const QPoint at = toSpace(screen, p, m_selection.screen);
    const bool annotated = m_annot.active() && m_annotScreen == m_selection.screen;
    if (annotated && (m_annot.gestureActive() || m_annot.onHandle(at)))
        return m_annot.cursorAt(at);
    const Handle handle = handleAt(m_selection.rect, at, reach(screen));
    if (annotated && (handle == Handle::None || handle == Handle::Move)) {
        if (const int shape = m_annot.cursorAt(at); shape >= 0)
            return shape;
    }
    if (tool)
        *tool = false;
    return cursorFor(handle);
}

void CaptureSession::refreshCursor()
{
    if (!m_active || m_cursorCovered || !screenAt(m_cursorScreen))
        return;
    if (m_phase == Phase::Selected || m_phase == Phase::Annotating) {
        QPoint at = m_cursorAt;
        if (m_annot.active() && inSpace(m_cursorScreen, m_annotScreen)) {
            if (const QPoint p = m_annot.pointer(); p.x() >= 0)
                at = toSpace(m_annotScreen, p, m_cursorScreen);
        }
        updateCursor(m_cursorScreen, at);
        refreshMagnifier();
    }
}

void CaptureSession::updateCursor(int screen, QPoint p)
{
    m_cursorScreen = screen;
    m_cursorAt = clampTo(screen, p);
    for (CaptureScreen* s : m_screens) {
        const bool here = s->index() == screen;
        int shape = Qt::CrossCursor;
        // The pen's, the marker's or the brush redaction's tip where a press would draw
        // with it: as wide on the screen as its stroke (image pixels are the screen's here).
        AnnotationModel::BrushTip tip;
        if (here && (m_phase == Phase::Selected || m_phase == Phase::Annotating) && inSpace(screen, m_selection.screen)) {
            bool tool = false;
            shape = cursorShapeAt(screen, m_cursorAt, &tool);
            if (tool && shape == Qt::CrossCursor)
                tip = m_annot.brushTipAt(toSpace(screen, m_cursorAt, m_selection.screen));
        } else if (here && m_phase == Phase::Dragging && m_spaceHeld)
            shape = Qt::SizeAllCursor;
        else if (here && m_phase == Phase::Adjusting)
            shape = m_spaceHeld && m_handle != Handle::Move ? int(Qt::SizeAllCursor) : cursorFor(m_handle);
        s->setCursor(here, here ? m_cursorAt : QPoint(-1, -1), shape,
            tip.width > 0 ? annot::toImagePx(tip.width, m_annot.dpr()) : 0, tip.color);
    }
    // The redaction tool marks the line of text under the pointer (GitHub #129).
    m_annot.pointerAt(m_annot.active() && inSpace(screen, m_annotScreen) ? toSpace(screen, m_cursorAt, m_annotScreen)
                                                                         : QPoint(-1, -1));
}

// The magnifier is for one pixel: an edge to place, a colour to read. So it
// shows while picking, while a selection is drawn or an edge of it dragged,
// and with a selection made over it and its frame (beside it, on the handles
// outside, on the toolbar or on another monitor it was only in the way).
// Not where the pointer is the annotations': a tool on, a stroke or an object
// under way, a text typed, an object under it; there it covered the work, and
// C and a Shift alone, which go with it, were pressed by mistake. Nor while
// the whole selection moves. The eyedropper aims at a pixel: it has it back.
bool CaptureSession::magnifierWanted() const
{
    if (!m_magnifier || m_cursorCovered || m_sizeEditing)
        return false;
    const auto over = [this](const Pick& pick) {
        const CaptureScreen* s = screenAt(m_cursorScreen);
        const int line = std::max(1, static_cast<int>(std::lround(s ? s->dpr() : 1.0)));
        return inSpace(m_cursorScreen, pick.screen)
            && pick.rect.adjusted(-line, -line, line, line).contains(toSpace(m_cursorScreen, m_cursorAt, pick.screen));
    };
    switch (m_phase) {
    case Phase::Hover:
    case Phase::Dragging:
        return true;
    case Phase::Pressed: // beside the selection kept so far: a click keeps it, a drag draws anew
        return m_previous.screen < 0 || over(m_previous);
    case Phase::Adjusting: // a press that has not moved it yet may be a click: no blink
        return m_handle != Handle::Move || (m_selection.screen == m_startScreen && m_selection.rect == m_startRect);
    case Phase::Annotating:
        return false;
    case Phase::Selected:
        break;
    }
    if (!over(m_selection))
        return false;
    if (!m_annot.active() || m_annotScreen != m_selection.screen)
        return true;
    if (m_annot.picking())
        return true;
    if (m_annot.tool() >= 0 || m_annot.erasing() || m_annot.editingText() || m_annot.editingNumber() || m_annot.pathActive())
        return false;
    bool theirs = false; // an object under the pointer, a handle of the selected one
    cursorShapeAt(m_cursorScreen, m_cursorAt, &theirs);
    return !theirs;
}

// The monitor whose magnifier shows a colour to copy (C) and to write another
// way (a Shift alone); null when none does. With the eyedropper on the
// magnifier is its own: a click takes the colour, the keys stay out of it.
CaptureScreen* CaptureSession::colorScreen() const
{
    CaptureScreen* s = screenAt(m_cursorScreen);
    return s && s->magnifierShown() && !(m_annot.active() && m_annot.picking()) ? s : nullptr;
}

// The tools are chosen on the model itself (their keys, the toolbar): no publish() follows.
void CaptureSession::refreshMagnifier()
{
    const bool wanted = magnifierWanted();
    for (CaptureScreen* s : m_screens)
        s->setMagnifierShown(wanted && s->index() == m_cursorScreen);
}

void CaptureSession::publish(bool hoverImmediate)
{
    syncAnnotation();
    const bool pressedOverPrevious = m_phase == Phase::Pressed && m_previous.screen >= 0;
    const Pick shown = pressedOverPrevious ? m_previous : m_selection;
    const bool hovering = (m_phase == Phase::Hover || m_phase == Phase::Pressed) && !pressedOverPrevious;
    const bool addHover = !hovering && shiftPicking();
    const bool adjusting = m_phase == Phase::Dragging || m_phase == Phase::Adjusting;
    const bool magnifier = magnifierWanted();
    const bool hoverAll = hovering && m_hoverAll && screenAt(kDesktop);
    // Its size label and toolbar: on one monitor, also when it is over several (#409).
    const int home = hovering ? (hoverAll ? m_cursorScreen : m_hoverScreen) : homeOf(shown.screen, shown.rect);
    const bool desktopAnnotations = m_annot.active() && m_annotScreen == kDesktop;
    for (CaptureScreen* s : m_screens) {
        const QPoint desktopHere = m_desktop.origin() - s->origin(); // the desktop picture's 0,0 in this monitor's pixels
        const QRect hover = hovering
            ? (hoverAll ? m_desktop.bounds().translated(desktopHere)
                        : s->index() == m_hoverScreen ? hoverRect() : QRect())
            : (addHover && s->index() == m_hoverScreen ? hoverRect() : QRect());
        QRect selection;
        if (shown.screen == kDesktop) {
            // Whole, in this monitor's pixels: the window cuts it at its edges.
            if (const QRect here = shown.rect.translated(desktopHere); here.intersects(s->bounds()))
                selection = here;
        } else if (s->index() == shown.screen) {
            selection = shown.rect;
        }
        s->setState(hover, selection, m_active, adjusting, magnifier && s->index() == m_cursorScreen, s->index() == home,
            desktopAnnotations ? m_desktop.bounds().translated(desktopHere) : QRect(), hoverImmediate, addHover);
    }
    refreshKeyHints();
}

CaptureSession::Pick CaptureSession::hovered() const
{
    if (m_hoverAll && screenAt(kDesktop)) // every monitor at once (#409)
        return {kDesktop, m_desktop.bounds()};
    if (m_hoverScreen >= 0 && m_level < m_chain.size())
        return {m_hoverScreen, m_chain[m_level]};
    if (const CaptureScreen* s = m_cursorScreen >= 0 ? screenAt(m_cursorScreen) : nullptr)
        return {s->index(), s->bounds()};
    if (!m_screens.empty())
        return {m_screens.front()->index(), m_screens.front()->bounds()};
    return {};
}

void CaptureSession::pointerMove(int screen, QPoint p, Qt::KeyboardModifiers modifiers)
{
    if (!m_active || !screenAt(screen))
        return;
    if (m_pendingButton != Qt::NoButton
        && (screen != m_pendingScreen || (p - m_pendingAt).manhattanLength() > dragStart(screen)))
        m_pendingButton = Qt::NoButton; // moved before the release: not a click
    m_moveScreen = screen;
    m_moveAt = p;
    m_moveModifiers = modifiers;
    if (!modifiers.testFlag(Qt::ShiftModifier)) {
        m_plainScreen = screen;
        m_plainAt = p;
    }
    m_cursorCovered = false;
    refreshCodeButton(); // it waited while the pointer was on the toolbar
    // Windows sends moves without a move too (a window shown, a timer):
    // only a real one counts as the user's input for the hints.
    const bool moved = screen != m_cursorScreen || clampTo(screen, p) != m_cursorAt;
    switch (m_phase) {
    case Phase::Hover:
        updateHover(screen, clampTo(screen, p));
        break;
    case Phase::Pressed: {
        // Positions while the button is held come from the window pressed
        // in (Qt grabs the mouse there), beyond its edges too.
        const QPoint here = p + screenAt(screen)->rect().topLeft() - screenAt(m_pressScreen)->rect().topLeft();
        if ((here - m_pressAt).manhattanLength() < dragStart(m_pressScreen)) {
            if (m_previous.screen < 0 || m_pressShift)
                updateHover(screen, clampTo(screen, p));
            break;
        }
        if (m_previous.screen >= 0 && hasAnnotations()) {
            // Annotations stay on the content they were drawn on: no new
            // selection over them; a click or the edge moves the selection.
            m_selection = std::exchange(m_previous, {});
            m_pressShift = false;
            m_phase = Phase::Selected;
            showNotice(tr("已有标注：拖边框调整选区，Esc 放弃标注"));
            break;
        }
        if (m_previous.screen >= 0 && (m_annot.tool() >= 0 || m_annot.erasing())) {
            // Something in hand to draw with, so a drawing begun beside the
            // selection (Shift for a square), not a new selection in its place.
            m_selection = std::exchange(m_previous, {});
            m_pressShift = false;
            m_phase = Phase::Selected;
            showNotice(AnnotationModel::tr("只能在选区里画"));
            break;
        }
        m_phase = Phase::Dragging;
        m_previous = {};
        m_pressShift = false;
        dropParked();
        m_selection = drawn(m_pressScreen, m_pressAt, here, dragRatio(modifiers, QSize(1, 1)));
        m_dragAt = here;
        emit selectionChanged();
        break;
    }
    case Phase::Dragging: {
        // Onto another monitor, it is over both (#409); back, on the one again.
        const QPoint here = p + screenAt(screen)->rect().topLeft() - screenAt(m_pressScreen)->rect().topLeft();
        // Space held: the box goes with the pointer instead of stretching to it.
        if (m_spaceHeld) {
            carryDrag(here - m_dragAt);
            m_dragAt = here;
            break;
        }
        m_dragAt = here;
        // Shift held: a square (ShareX's "proportional resizing", the shapes' own Shift).
        if (const Pick next = drawn(m_pressScreen, m_pressAt, here, dragRatio(modifiers, QSize(1, 1)));
            next.screen != m_selection.screen) {
            m_selection = next;
            emit selectionChanged();
        } else {
            m_selection.rect = next.rect;
        }
        break;
    }
    case Phase::Adjusting: {
        const QPoint here = p + screenAt(screen)->rect().topLeft() - screenAt(m_pressScreen)->rect().topLeft();
        if (m_spaceHeld && m_handle != Handle::Move) {
            carryAdjust(here - m_dragAt);
            m_dragAt = here;
            break;
        }
        m_dragAt = here;
        const QPoint delta = here - m_pressAt;
        const CaptureScreen* start = screenAt(m_startScreen);
        const CaptureScreen* desktop = screenAt(kDesktop);
        // Shift held: the shape it had when the edge or corner was taken hold of.
        // Alt held: symmetric around the selection's middle (#763).
        const bool symmetric = modifiers & Qt::AltModifier;
        const QSize ratio = dragRatio(modifiers, m_startRect.size());
        const auto adjust = [&](const QRect& from, const QRect& bounds) {
            return symmetric ? dragHandleSymmetric(from, m_handle, delta, ratio, bounds)
                             : keepRatio(dragHandle(from, m_handle, delta, bounds), from, m_handle, ratio, bounds);
        };
        Pick next;
        if (!desktop || hasAnnotations()) {
            // Annotations stay on the picture they were drawn on: the selection too.
            next = {m_startScreen, adjust(m_startRect.translated(m_adjustShift), start->bounds())};
        } else {
            // An edge or the whole selection may go onto another monitor (#409).
            const QRect from = m_startRect.translated(m_adjustShift + start->origin() - desktop->origin());
            next = fromDesktop(adjust(from, desktop->bounds()));
            if (homeOf(next.screen, next.rect) < 0)
                break; // all of it between monitors, on none: it stays where it was
        }
        if (next.screen != m_selection.screen) {
            m_selection = next;
            emit selectionChanged();
        } else {
            m_selection.rect = next.rect;
        }
        break;
    }
    case Phase::Annotating:
        m_annot.move(toSpace(screen, p, m_annotScreen), modifiers);
        break;
    case Phase::Selected:
        if (m_annot.pathActive() && inSpace(screen, m_annotScreen)) {
            m_annot.move(toSpace(screen, p, m_annotScreen), modifiers);
        } else if (shiftPickingAt(screen, clampTo(screen, p), modifiers)) {
            m_level = 0;
            m_hoverAll = false;
            updateHover(screen, clampTo(screen, p));
        }
        break;
    }
    updateCursor(screen, p);
    if (moved)
        m_hintPolicy.input(hintNow()); // publish() below shows that
    publish(m_phase != Phase::Hover && m_phase != Phase::Pressed && !shiftPicking());
    if (!modifiers.testFlag(Qt::ShiftModifier))
        setToolsAside(false); // last: the overlay says when they come back under the pointer (mouseLeft)
}

void CaptureSession::pointerPress(int screen, QPoint p, Qt::MouseButton button, Qt::KeyboardModifiers modifiers)
{
    if (!m_active || !screenAt(screen))
        return;
    setSizeEditing(false); // a press on the picture: the panel is done with
    m_hintPolicy.press(); // any button: the hints go at once (KeyHintPolicy rule 2)
    refreshKeyHints();
    m_pendingButton = Qt::NoButton; // another press voids one waiting for its release
    m_shiftAlone = false; // Shift held for the press (a square, a straight line): not a Shift alone
    if (button == Qt::RightButton && m_annot.finishPath()) {
        m_phase = Phase::Selected;
        publish();
        return;
    }
    if (button == Qt::RightButton || button == Qt::MiddleButton || button == Qt::BackButton
        || button == Qt::ForwardButton) {
        mouseButton(button, screen, p);
        return;
    }
    if (button != Qt::LeftButton)
        return;
    p = clampTo(screen, p);
    m_pressScreen = screen;
    m_pressAt = p;
    m_dragAt = p;
    m_spaceHeld = false;
    m_adjustShift = {};
    if (m_phase == Phase::Selected) {
        // Who takes a press, in turn (3.6): a text being typed or a handle of
        // the selected annotation; the selection's own handles; the tools and
        // the annotations under the press; the selection itself (Move); a new
        // selection. Whoever asks first and says yes has it.
        // In the selection's pixels: a monitor's, or the desktop picture's over several (#409).
        const bool onSelection = inSpace(screen, m_selection.screen);
        const QPoint at = toSpace(screen, p, m_selection.screen);
        const bool annotated = m_annot.active() && onSelection && m_annotScreen == m_selection.screen;
        const auto annotating = [this] {
            m_phase = m_annot.gestureActive() ? Phase::Annotating : Phase::Selected;
        };
        if (annotated && m_annot.pressFirst(at, modifiers)) {
            annotating();
            updateCursor(screen, p);
            publish();
            return;
        }
        const Handle handle = onSelection ? handleAt(m_selection.rect, at, reach(screen)) : Handle::None;
        if (handle != Handle::None && handle != Handle::Move) {
            m_phase = Phase::Adjusting;
            m_handle = handle;
            m_startRect = m_selection.rect;
            m_startScreen = m_selection.screen;
        } else if (annotated && m_annot.pressSecond(at, modifiers)) {
            annotating();
            updateCursor(screen, p);
            publish();
            return;
        } else if (handle == Handle::Move) {
            m_phase = Phase::Adjusting;
            m_handle = handle;
            m_startRect = m_selection.rect;
            m_startScreen = m_selection.screen;
        } else {
            // Words being typed are a text on the picture too: committed
            // before the press does anything, wherever it went (they were
            // dropped, the text box never seeing this press).
            if (m_annot.editingText())
                m_annot.commitPending();
            // Outside: a click grows this selection out to the point (Shift+click unions
            // with the detected element under it, #776), a drag draws a new one.
            m_phase = Phase::Pressed;
            m_previous = m_selection;
            m_pressShift = modifiers.testFlag(Qt::ShiftModifier);
            m_moveModifiers = modifiers;
            if (m_pressShift) {
                m_level = 0;
                m_hoverAll = false;
                updateHover(screen, p);
            }
        }
    } else {
        m_phase = Phase::Pressed;
        m_previous = {};
        m_pressShift = false;
        updateHover(screen, p);
        // What Tab said (it switches before a selection) would stand by the selection now.
        if (std::exchange(m_switchNotice, false)) {
            for (CaptureScreen* s : m_screens)
                s->setNotice({});
        }
    }
    updateCursor(screen, p);
    publish();
}

// A click beside the selection (monitor `screen`, its pixel `p`): the edges on
// that side go out to it, onto another monitor too (#409) unless annotations
// hold the selection to its picture.
void CaptureSession::growTo(int screen, QPoint p)
{
    const CaptureScreen* own = screenAt(m_selection.screen);
    const CaptureScreen* desktop = screenAt(kDesktop);
    if (!own || !screenAt(screen))
        return;
    Pick next = m_selection;
    if (!desktop || hasAnnotations()) {
        if (!inSpace(screen, m_selection.screen))
            return;
        next.rect = grownTo(m_selection.rect, toSpace(screen, p, m_selection.screen), m_ratio, own->bounds());
    } else {
        const QRect from = m_selection.rect.translated(own->origin() - desktop->origin());
        next = fromDesktop(grownTo(from, toSpace(screen, p, kDesktop), m_ratio, desktop->bounds()));
        if (homeOf(next.screen, next.rect) < 0)
            return;
    }
    if (next.screen == m_selection.screen && next.rect == m_selection.rect)
        return;
    m_grewByClick = true;
    m_recalledSelection = -1; // no longer the region R brought back
    m_selection = next;
    emit selectionChanged();
}

void CaptureSession::growToElement(int screen, QPoint p)
{
    const CaptureScreen* own = screenAt(m_selection.screen);
    const CaptureScreen* hit = screenAt(screen);
    const CaptureScreen* desktop = screenAt(kDesktop);
    if (!own || !hit)
        return;
    m_level = 0;
    m_hoverAll = false;
    updateHover(screen, p);
    const QRect target = hoverRect();
    if (target.isEmpty()) {
        growTo(screen, p);
        return;
    }
    Pick next = m_selection;
    if (!desktop || hasAnnotations()) {
        if (!inSpace(screen, m_selection.screen))
            return;
        const QRect inSel = target.translated(hit->origin() - own->origin());
        next.rect = (m_selection.rect | inSel).intersected(own->bounds());
    } else {
        const QRect from = m_selection.rect.translated(own->origin() - desktop->origin());
        const QRect add = target.translated(hit->origin() - desktop->origin());
        next = fromDesktop((from | add).intersected(desktop->bounds()));
        if (homeOf(next.screen, next.rect) < 0)
            return;
    }
    if (next.screen == m_selection.screen && next.rect == m_selection.rect)
        return;
    setRatio({}); // unioning a detected element adopts the combined bounds
    m_grewByClick = true;
    m_recalledSelection = -1;
    m_selection = next;
    emit selectionChanged();
}

void CaptureSession::pointerRelease(int screen, QPoint p, Qt::MouseButton button)
{
    if (m_active && button != Qt::LeftButton && button == m_pendingButton) {
        // The button that was pressed at rest is let go of on the capture: now
        // it acts (the release must not reach the window below, which a
        // closed capture would let it).
        m_pendingButton = Qt::NoButton;
        if (buttonMayAct(button))
            perform(m_pendingAct);
        return;
    }
    if (!m_active || button != Qt::LeftButton)
        return;
    m_releaseClock.start();
    m_grewByClick = false;
    m_spaceHeld = false; // the drag is over; the next is stretched until Space is pressed in it again
    m_adjustShift = {};
    switch (m_phase) {
    case Phase::Pressed:
        if (m_previous.screen >= 0) {
            m_selection = std::exchange(m_previous, {});
            m_phase = Phase::Selected;
            if (std::exchange(m_pressShift, false)) {
                growToElement(m_pressScreen, m_pressAt);
                // The next one is often right beside it, where the toolbar would go now.
                setToolsAside(m_moveModifiers.testFlag(Qt::ShiftModifier));
            } else {
                growTo(m_pressScreen, m_pressAt);
            }
            break;
        }
        dropParked();
        setRatio({}); // the window's own shape, not the one held
        m_selection = hovered(); // a click picks the window or control under it
        m_phase = Phase::Selected;
        emit selectionChanged();
        if (const auto action = actionOnSelect()) {
            finish(*action);
            return;
        }
        break;
    case Phase::Dragging:
        m_phase = Phase::Selected;
        if (const auto action = actionOnSelect()) {
            finish(*action);
            return;
        }
        break;
    case Phase::Adjusting:
        m_phase = Phase::Selected;
        m_handle = Handle::None;
        break;
    case Phase::Annotating:
        // The annotations' own pixels, beyond the press screen's edges too (Qt grabs the mouse there).
        m_annot.release(toSpace(screen, p, m_annotScreen)); // a text opens for typing here, when it was only a click
        m_phase = Phase::Selected;
        break;
    case Phase::Hover:
    case Phase::Selected:
        break;
    }
    if (screenAt(screen))
        updateCursor(screen, p);
    publish();
}

void CaptureSession::doubleClick(int screen, QPoint p)
{
    if (!m_active)
        return;
    if (inSpace(screen, m_annotScreen) && m_annot.finishPath()) {
        m_phase = Phase::Selected;
        publish();
        return;
    }
    // With the eraser two quick clicks are two clicks: the second one's press
    // is erasing already, so it goes on to its release.
    if (m_annot.erasing() && m_phase == Phase::Annotating)
        return;
    // A text or a number under it opens for editing; on any annotation it
    // never copies (3.6). On the bare picture it does, with a tool on too:
    // nobody has to put the tool down first.
    // Qt sends the second press of a double click as a press and then this,
    // so a gesture the press began (a move, a stroke) is still open: it was
    // only a click, drop it.
    if (m_phase == Phase::Annotating && m_annot.active() && inSpace(screen, m_annotScreen)) {
        m_annot.cancelGesture();
        m_phase = Phase::Selected;
        publish();
    }
    if (m_annot.active() && inSpace(screen, m_annotScreen) && m_annotScreen == m_selection.screen
        && (m_phase == Phase::Selected || m_phase == Phase::Adjusting)
        && m_annot.doubleClick(toSpace(screen, clampTo(screen, p), m_annotScreen),
            m_actDoubleLeft != MouseAct::None
                && m_selection.rect.contains(toSpace(screen, clampTo(screen, p), m_selection.screen)))) {
        if (m_phase == Phase::Adjusting) {
            m_selection = {m_startScreen, m_startRect}; // the press began a move that did not happen
            m_phase = Phase::Selected;
            publish();
        }
        return;
    }
    // A click beside the selection grew it out to the point, which is on its
    // edge now: a second click there is not a double click on the picture.
    if (std::exchange(m_grewByClick, false)) {
        if (m_phase == Phase::Adjusting) {
            m_selection = {m_startScreen, m_startRect}; // the press began a drag that did not happen
            m_phase = Phase::Selected;
            m_handle = Handle::None;
            publish();
        }
        return;
    }
    // The first click picked (or kept) the selection: the second copies it.
    if (inSpace(screen, m_selection.screen) && m_selection.rect.contains(toSpace(screen, clampTo(screen, p), m_selection.screen))) {
        if (m_phase == Phase::Adjusting) {
            m_selection = {m_startScreen, m_startRect}; // the press began a move that did not happen
            m_phase = Phase::Selected;
        }
        perform(m_actDoubleLeft);
    }
}

void CaptureSession::setMouseActions(const MouseActions& actions)
{
    m_actDoubleLeft = parseMouseAct(actions.doubleLeft, MouseAct::Copy);
    m_actRight = parseMouseAct(actions.right, MouseAct::Back);
    m_actMiddle = parseMouseAct(actions.middle, MouseAct::None);
    m_actBack = parseMouseAct(actions.back, MouseAct::None);
    m_actForward = parseMouseAct(actions.forward, MouseAct::None);
    // "back" is the right button's alone.
    if (m_actDoubleLeft == MouseAct::Back)
        m_actDoubleLeft = MouseAct::Copy;
    for (MouseAct* act : {&m_actMiddle, &m_actBack, &m_actForward}) {
        if (*act == MouseAct::Back)
            *act = MouseAct::None;
    }
}

CaptureSession::MouseAct CaptureSession::parseMouseAct(const QString& name, MouseAct fallback)
{
    static const std::pair<const char16_t*, MouseAct> names[] {{u"none", MouseAct::None}, {u"copy", MouseAct::Copy},
        {u"save", MouseAct::Save}, {u"pin", MouseAct::Pin}, {u"ocr", MouseAct::Ocr}, {u"cancel", MouseAct::Cancel},
        {u"back", MouseAct::Back}, {u"ocrcopy", MouseAct::OcrCopy}, {u"ocrsearch", MouseAct::OcrSearch},
        {u"ocrweb", MouseAct::OcrWeb}, {u"copypin", MouseAct::CopyPin}, {u"ocrtranslate", MouseAct::OcrTranslate},
        {u"hang", MouseAct::Hang}, {u"collage", MouseAct::Collage}};
    for (const auto& [text, act] : names) {
        if (name == QStringView(text))
            return act;
    }
    return fallback;
}

// Whether a button's action from the settings may run now. Before a selection
// it takes what the pointer frames, as Enter and the keys do then (a middle
// button set to 复制并贴图 did nothing over a framed window); not the right
// button, which leaves there, nor in a quick capture, whose action is the left
// button's release. None of these buttons draws, so a tool that is merely on
// does not hold them up: what the user set a button to is what it does, with
// no stepping out of the tool first (finish() keeps the words typed so far).
// Only drawing does: a stroke under way (Phase::Annotating) and a line of
// several points still open.
bool CaptureSession::buttonMayAct(Qt::MouseButton button) const
{
    if (m_phase == Phase::Hover)
        return button != Qt::RightButton && !quickPicking();
    return m_phase == Phase::Selected && m_selection.screen >= 0
        && !(m_annot.active() && (m_annot.gestureActive() || m_annot.pathActive()));
}

// Right, middle and the side buttons. The right button always has a say:
// left as it comes, before a selection or in the middle of drawing, it is
// Esc's step back. An action from the settings runs on a selection, with a
// tool on too, or on the framed window before one, and never in the middle of
// drawing.
void CaptureSession::mouseButton(Qt::MouseButton button, int screen, QPoint p)
{
    const bool atRest = buttonMayAct(button);
    if (button == Qt::RightButton && (!atRest || m_actRight == MouseAct::Back)) {
        back();
        return;
    }
    if (!atRest)
        return;
    // The action waits for the same button's release on the capture (a side
    // button let go of over the window below would go Back in a browser).
    m_pendingAct = button == Qt::RightButton ? m_actRight
        : button == Qt::MiddleButton         ? m_actMiddle
        : button == Qt::BackButton           ? m_actBack
                                             : m_actForward;
    if (m_pendingAct == MouseAct::None)
        return;
    m_pendingButton = button;
    m_pendingScreen = screen;
    m_pendingAt = p;
}

void CaptureSession::perform(MouseAct act)
{
    switch (act) {
    case MouseAct::Copy:
        finish(Action::Copy);
        break;
    case MouseAct::CopyPin:
        finish(Action::CopyPin);
        break;
    case MouseAct::Save:
        finish(Action::Save);
        break;
    case MouseAct::Pin:
        finish(Action::Pin);
        break;
    case MouseAct::Ocr:
        finish(Action::Ocr);
        break;
    case MouseAct::OcrCopy:
        finish(Action::OcrCopy);
        break;
    case MouseAct::OcrSearch:
        finish(Action::OcrSearch);
        break;
    case MouseAct::OcrWeb:
        finish(Action::OcrWeb);
        break;
    case MouseAct::OcrTranslate:
        finish(Action::OcrTranslate);
        break;
    case MouseAct::Hang:
        finish(Action::Hang);
        break;
    case MouseAct::Collage:
        finish(Action::Collage);
        break;
    case MouseAct::Cancel:
        finish(Action::Cancel);
        break;
    case MouseAct::Back:
        back();
        break;
    case MouseAct::None:
        break;
    }
}

void CaptureSession::wheel(int screen, QPoint p, int steps)
{
    if (!m_active || m_phase != Phase::Hover || steps == 0)
        return;
    if (screen != m_hoverScreen)
        updateHover(screen, clampTo(screen, p));
    if (m_chain.empty())
        return;
    const auto last = static_cast<long long>(m_chain.size()) - 1;
    // Past the whole screen, with several monitors: all of them at once (#409).
    const long long top = screenAt(kDesktop) ? last + 1 : last;
    const long long at = std::clamp((m_hoverAll ? last + 1 : static_cast<long long>(m_level)) + steps, 0LL, top);
    m_hoverAll = at > last;
    m_level = static_cast<std::size_t>(std::min(at, last));
    publish();
}

void CaptureSession::wheelAngle(int screen, QPoint p, int angleDelta, qint64 nowMs, Qt::KeyboardModifiers modifiers)
{
    if (!m_active || angleDelta == 0)
        return;
    m_shiftAlone = false;
    hintInput();
    if (!(modifiers & Qt::AltModifier) && m_annot.active() && inSpace(screen, m_annotScreen)
        && m_annotScreen == m_selection.screen && (m_phase == Phase::Selected || m_phase == Phase::Annotating)
        && m_annot.wheel(angleDelta, nowMs)) {
        m_wheelExpandSum = 0;
        m_wheelExpandNotched = false;
        publish();
        return;
    }
    if (m_phase == Phase::Selected && !m_sizeEditing && !quickPicking()
        && !(m_annot.active() && (m_annot.editingText() || m_annot.editingNumber()))) {
        constexpr int kNotch = 120;
        constexpr qint64 kNotchMs = 60;
        constexpr int kMaxNotches = 6;
        if (m_wheelExpandSum != 0 && (angleDelta > 0) != (m_wheelExpandSum > 0))
            m_wheelExpandSum = 0; // turned the other way: start again
        m_wheelExpandSum += angleDelta;
        if (std::abs(m_wheelExpandSum) < kNotch)
            return;
        const int direction = m_wheelExpandSum > 0 ? 1 : -1;
        const bool whole = angleDelta % kNotch == 0;
        const int count = whole ? std::min(std::abs(m_wheelExpandSum) / kNotch, kMaxNotches) : 1;
        m_wheelExpandSum = 0;
        if (!whole && m_wheelExpandNotched && nowMs - m_wheelExpandLastMs < kNotchMs)
            return;
        m_wheelExpandNotched = true;
        m_wheelExpandLastMs = nowMs;
        const int step = (modifiers & Qt::ControlModifier) ? 1 : (modifiers & Qt::ShiftModifier) ? 10 : 4;
        expandSelection(direction * count * step);
        return;
    }
    m_wheelExpandSum = 0;
    m_wheelExpandNotched = false;
    wheel(screen, p, angleDelta > 0 ? 1 : -1);
}

bool CaptureSession::key(int key, Qt::KeyboardModifiers modifiers)
{
    if (!m_active)
        return false;
    const bool ctrl = modifiers & Qt::ControlModifier;
    const bool shift = modifiers & Qt::ShiftModifier;
    const bool busy = m_phase == Phase::Pressed || m_phase == Phase::Dragging || m_phase == Phase::Adjusting
        || m_phase == Phase::Annotating;
    // Shift with no other modifier may be a Shift alone (keyReleased); any other key ends that.
    // Nor is one held for a drag (the selection's square or kept shape, a shape's own).
    m_shiftAlone = key == Qt::Key_Shift && !busy && !(modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier));
    if (key == Qt::Key_Shift)
        modifierChanged(Qt::ShiftModifier, true);
    else if (key == Qt::Key_Alt)
        modifierChanged(Qt::AltModifier, true);
    const bool plain = !(modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier));
    // ? (the / key, with Shift or not) and F1: the key hints, at any time.
    // F1 is often another screenshot tool's hotkey, so ? is the one shown.
    if (plain && (key == Qt::Key_Slash || key == Qt::Key_Question || key == Qt::Key_F1)) {
        if (m_annot.editingText() || m_annot.editingNumber())
            return false; // typed
        m_hintPolicy.toggle();
        refreshKeyHints();
        return true;
    }
    // Any other key (not a modifier alone, which comes before one) is input for the hints.
    if (key != Qt::Key_Shift && key != Qt::Key_Control && key != Qt::Key_Alt && key != Qt::Key_Meta)
        hintInput();
    // Space in a drag or annotation gesture (also a repeat of it, which says it
    // is still down): the box or annotation goes with the pointer.
    if (key == Qt::Key_Space && plain) {
        if (m_phase == Phase::Dragging || (m_phase == Phase::Adjusting && m_handle != Handle::Move)) {
            if (!std::exchange(m_spaceHeld, true) && screenAt(m_cursorScreen))
                updateCursor(m_cursorScreen, m_cursorAt);
            return true;
        }
        if (m_phase == Phase::Annotating && m_annot.setSpaceHeld(true)) {
            refreshCursor();
            return true;
        }
    }
    const bool wasd = key == Qt::Key_W || key == Qt::Key_A || key == Qt::Key_S || key == Qt::Key_D;
    if (quickPicking()) {
        if (m_quickMode != QuickMode::Ocr && m_annot.keys().matches(KeyAction::Cursor, key, modifiers)) {
            if (!busy)
                toggleCursor();
            return true;
        }
        // 识别屏幕文字 (#198) / 截图并贴图 (#450) / 截图并复制 (#612): the pointer
        // (WASD, the arrows), Enter for what is under it, Shift+C as Enter (OCR only),
        // C for the colour the magnifier shows, Esc. Nothing else: R would leave a
        // selection nothing finishes.
        const Action doneAction = quickAction().value_or(Action::Cancel);
        const int step = shift ? 10 : 1;
        switch (key) {
        case Qt::Key_Escape:
            back();
            return true;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            if (!busy && plain)
                finish(doneAction);
            return true;
        case Qt::Key_W:
        case Qt::Key_A:
        case Qt::Key_S:
        case Qt::Key_D:
            if (plain)
                movePointer((key == Qt::Key_A ? -1 : key == Qt::Key_D ? 1 : 0) * step,
                    (key == Qt::Key_W ? -1 : key == Qt::Key_S ? 1 : 0) * step);
            return true;
        case Qt::Key_Left:
        case Qt::Key_Right:
        case Qt::Key_Up:
        case Qt::Key_Down:
            // The pointer as WASD, with a button held too (the drag goes along).
            if (plain && (busy || m_selection.screen < 0))
                movePointer((key == Qt::Key_Left ? -1 : key == Qt::Key_Right ? 1 : 0) * step,
                    (key == Qt::Key_Up ? -1 : key == Qt::Key_Down ? 1 : 0) * step);
            return true;
        case Qt::Key_C:
            if (busy || !plain)
                return true;
            if (shift) {
                if (m_quickMode == QuickMode::Ocr)
                    finish(Action::OcrCopy);
            } else if (CaptureScreen* s = colorScreen(); s && !s->colorText().isEmpty()) {
                emit colorCopied(s->colorText());
                finish(Action::Cancel);
            }
            return true;
        case Qt::Key_Tab: // whole windows only, or their controls too (#360), as in a capture
        case Qt::Key_Backtab:
            switchPicking(plain);
            return true;
        case Qt::Key_Shift:
        case Qt::Key_Control:
        case Qt::Key_Alt:
        case Qt::Key_Meta:
            return false;
        default:
            return true;
        }
    }
    // Crop keys take precedence over the tools' letters in the overlay.
    // The editor keeps its own tool keys; 1 and 3 still select rectangle/arrow here.
    if (plain && (wasd || key == Qt::Key_R)) {
        if (m_annot.editingText() || m_annot.editingNumber())
            return false;
        if (key == Qt::Key_R) {
            if (!busy)
                recallSelection(shift);
            return true;
        }
        // WASD is the mouse pointer in every phase (a pixel, Shift ten); with a
        // button held the system's mouse move it causes carries the drag,
        // the adjustment or the stroke along.
        const int step = shift ? 10 : 1;
        movePointer((key == Qt::Key_A ? -1 : key == Qt::Key_D ? 1 : 0) * step,
            (key == Qt::Key_W ? -1 : key == Qt::Key_S ? 1 : 0) * step);
        return true;
    }
    // F: the size panel, where a size is typed in or picked (#308). Tab is the
    // way to the toolbar's buttons, and no tool has this letter.
    if (key == Qt::Key_F && plain && !shift) {
        if (m_annot.active() && (m_annot.editingText() || m_annot.editingNumber()))
            return false;
        if (resting() && !(m_annot.active() && (m_annot.gestureActive() || m_annot.pathActive())))
            setSizeEditing(true);
        return true;
    }
    // The tools, undo, delete and the arrows on a selected annotation come
    // first; what the model leaves is the selection's and the capture's own.
    if (m_annot.active() && (m_phase == Phase::Selected || m_phase == Phase::Annotating) && key != Qt::Key_Escape
        && m_annot.key(key, modifiers)) {
        publish();
        return true;
    }
    // The pin, save, long screenshot, recording and hang keys, as the user set them
    // (#187, #455; F3, Ctrl+S, Ctrl+L, Ctrl+R, F4 by default). CaptureKeys::problem
    // keeps them off every key below and off the capture's own letters above,
    // so plain S still moves the pointer; a tool's letter given to one of them
    // was left alone by the model above. A letter alone is typed into a text.
    if (const auto action = m_annot.keys().triggered(KeyContext::Capture, key, modifiers)) {
        if (plain && !shift && (m_annot.editingText() || m_annot.editingNumber()))
            return false;
        if (*action == KeyAction::Save && busy)
            return false;
        if (busy)
            return true;
        switch (*action) {
        case KeyAction::Pin: finish(Action::Pin); break;
        case KeyAction::Save: finish(Action::Save); break;
        case KeyAction::Long: act(static_cast<int>(Action::Long)); break;
        case KeyAction::Record: act(static_cast<int>(Action::Record)); break;
        case KeyAction::Hang: finish(Action::Hang); break;
        case KeyAction::Collage: finish(Action::Collage); break;
        case KeyAction::Cursor: toggleCursor(); break;
        default: break;
        }
        return true;
    }
    switch (key) {
    case Qt::Key_Escape:
        back(true);
        return true;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (!busy)
            finish(Action::Copy);
        return true;
    case Qt::Key_H:
        if (ctrl || busy || m_selection.screen < 0)
            return false;
        setToolbarHidden(!m_toolbarHidden);
        return true;
    case Qt::Key_Z:
        // Ctrl+Z after Esc put the annotations down: pick them up again.
        if (ctrl && !shift && m_parked && m_phase == Phase::Hover) {
            m_selection = std::exchange(m_parkedSelection, {});
            m_parked = false;
            m_phase = Phase::Selected;
            for (CaptureScreen* s : m_screens)
                s->setNotice({});
            emit selectionChanged();
            if (m_cursorScreen >= 0)
                updateCursor(m_cursorScreen, m_cursorAt);
            publish();
            return true;
        }
        return false;
    case Qt::Key_C: {
        if (busy)
            return true;
        if (ctrl) {
            finish(Action::Copy);
            return true;
        }
        if (shift) {
            // Shift+C: its words to the clipboard, as in PixPin (识别文字并复制).
            finish(Action::OcrCopy);
            return true;
        }
        // C goes with the magnifier, which shows the colour: copied, and the
        // capture ends, as Ctrl+C ends it with the picture (as in Snipaste and
        // PixPin). Annotations are kept, as when the hotkey ends it.
        CaptureScreen* s = colorScreen();
        if (s && !s->colorText().isEmpty()) {
            emit colorCopied(s->colorText());
            finish(Action::Cancel);
        }
        return true;
    }
    case Qt::Key_Q:
        if (ctrl || shift)
            return false;
        if (!busy)
            act(static_cast<int>(Action::Qr));
        return true;
    case Qt::Key_F:
        // Shift+F: 公式识别 (F alone is the size panel, above).
        if (!plain || !shift)
            return false;
        if (!busy)
            finish(Action::Formula);
        return true;
    case Qt::Key_T:
        // Shift+T: 截图翻译 in place (T alone is the text annotation tool).
        if (!plain || !shift)
            return false;
        if (!busy)
            finish(Action::OcrTranslate);
        return true;
    case Qt::Key_Comma:
    case Qt::Key_Less:
    case Qt::Key_Period:
    case Qt::Key_Greater:
        // The history (PixPin's and Snipaste's keys): not while a text or a stroke is under way.
        if (ctrl || modifiers & Qt::AltModifier)
            return false;
        if (!busy && !(m_annot.active() && (m_annot.gestureActive() || m_annot.editingText() || m_annot.editingNumber())))
            emit historyStep(key == Qt::Key_Comma || key == Qt::Key_Less ? 1 : -1);
        return true;
    case Qt::Key_D:
        if (!ctrl || !shift || modifiers & (Qt::AltModifier | Qt::MetaModifier))
            return false;
        if (!busy)
            act(static_cast<int>(Action::Delay));
        return true;
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
        // Before a selection: whole windows only, or their controls too (#360,
        // Snipaste's key). With one it is the overlay's focus chain, to the toolbar's buttons.
        return switchPicking(plain);
    case Qt::Key_Left:
    case Qt::Key_Right:
    case Qt::Key_Up:
    case Qt::Key_Down: {
        const int dx = key == Qt::Key_Left ? -1 : key == Qt::Key_Right ? 1 : 0;
        const int dy = key == Qt::Key_Up ? -1 : key == Qt::Key_Down ? 1 : 0;
        if (busy) {
            // A button is held (dragging the selection out, an edge, a stroke):
            // nothing to nudge, so the arrows are the pointer as WASD is, a
            // pixel or ten with Shift, and the drag goes along. They did
            // nothing here, while moving the pointer before the press.
            if (plain && !m_annot.editingText() && !m_annot.editingNumber())
                movePointer(dx * (shift ? 10 : 1), dy * (shift ? 10 : 1));
            return true;
        }
        nudgeSelection(dx, dy, shift);
        return true;
    }
    case Qt::Key_Plus:
    case Qt::Key_Equal:
    case Qt::Key_Minus:
    case Qt::Key_Underscore: {
        // Expand or shrink all four edges symmetrically (#763); works even with
        // an annotation tool active (unless typing text or a number).
        if (modifiers & (Qt::AltModifier | Qt::MetaModifier))
            return false;
        if (m_annot.active() && (m_annot.editingText() || m_annot.editingNumber()))
            return false;
        if (busy || m_sizeEditing || m_selection.screen < 0)
            return false;
        const int dir = (key == Qt::Key_Plus || key == Qt::Key_Equal) ? 1 : -1;
        expandSelection(dir * (ctrl ? 1 : 4));
        return true;
    }
    case Qt::Key_Alt:
        return m_phase == Phase::Adjusting;
    default:
        return false;
    }
}

bool CaptureSession::switchPicking(bool plain)
{
    // The size panel (F) moves between its fields with Tab.
    if (m_selection.screen >= 0 || m_sizeEditing || !plain || m_annot.editingText() || m_annot.editingNumber())
        return false;
    // Resting only: with a button held the press keeps what it picked.
    if (m_phase == Phase::Hover) {
        setWindowsOnly(!m_windowsOnly);
        showNotice(m_windowsOnly ? tr("只检测窗口 · Tab 切换") : tr("检测界面元素 · Tab 切换"));
        m_switchNotice = true;
    }
    return true;
}

void CaptureSession::movePointer(int dx, int dy)
{
    // m_cursorAt follows every pointer move, in the held-button phases too.
    if (const CaptureScreen* cursorScreen = screenAt(m_cursorScreen))
        emit cursorMoveRequested(cursorScreen->origin() + clampTo(m_cursorScreen, m_cursorAt + QPoint(dx, dy)));
}

void CaptureSession::nudgeSelection(int dx, int dy, bool shift)
{
    if (CaptureScreen* s = screenAt(m_selection.screen)) {
        // A pixel at a time within its monitor (or the desktop when it is over several).
        const QRect moved = shift ? nudgeRatio(m_selection.rect, dx, dy, m_ratio, s->bounds())
                                   : nudge(m_selection.rect, dx, dy, false, s->bounds());
        if (moved != m_selection.rect) {
            if (const Pick next = settled({m_selection.screen, moved}); homeOf(next.screen, next.rect) >= 0)
                m_selection = next;
            emit selectionChanged();
            publish();
        }
    } else {
        // Nothing selected: the cursor itself, for the magnifier, a pixel or
        // ten with Shift as WASD moves it.
        const int step = shift ? 10 : 1;
        movePointer(dx * step, dy * step);
    }
}

bool CaptureSession::expandSelection(int delta)
{
    if (!m_active || m_phase != Phase::Selected || m_sizeEditing || delta == 0 || quickPicking())
        return false;
    CaptureScreen* s = screenAt(m_selection.screen);
    if (!s)
        return false;
    const QRect expanded = expandRect(m_selection.rect, delta, m_ratio, s->bounds());
    if (expanded == m_selection.rect)
        return false;
    const Pick next = settled({m_selection.screen, expanded});
    if (homeOf(next.screen, next.rect) < 0)
        return false;
    m_recalledSelection = -1; // no longer the exact region R brought back
    m_grewByClick = false;
    m_selection = next;
    emit selectionChanged();
    if (m_cursorScreen >= 0)
        updateCursor(m_cursorScreen, m_cursorAt);
    publish();
    return true;
}

void CaptureSession::rememberSelection(const QRect& rect)
{
    if (rect.isEmpty())
        return;
    std::erase(m_selectionHistory, rect);
    m_selectionHistory.insert(m_selectionHistory.begin(), rect);
    if (m_selectionHistory.size() > kSelectionHistoryLimit)
        m_selectionHistory.resize(kSelectionHistoryLimit);
    m_recalledSelection = -1;
    emit selectionHistoryChanged();
    emit selectionChanged();
    refreshKeyHints();
}

bool CaptureSession::selectGlobal(const QRect& global)
{
    if (!m_active || m_phase != Phase::Hover || global.isEmpty())
        return false;
    std::vector<QRect> monitors;
    for (const CaptureScreen* s : m_screens)
        monitors.push_back(s->rect());
    const auto on = lastSelectionOn(global, monitors);
    if (!on)
        return false;
    setRatio({});
    m_selection = {m_screens[static_cast<std::size_t>(on->monitor)]->index(), on->rect};
    m_previous = {};
    m_pressShift = false;
    m_phase = Phase::Selected;
    emit selectionChanged();
    if (m_cursorScreen >= 0)
        updateCursor(m_cursorScreen, m_cursorAt);
    publish();
    return true;
}

void CaptureSession::recallSelection(bool previous)
{
    if (hasAnnotations() && !m_parked) {
        showNotice(tr("先完成或放弃标注，再恢复选区"));
        return;
    }
    std::vector<QRect> monitors;
    for (const CaptureScreen* s : m_screens)
        monitors.push_back(s->rect());
    const int count = selectionHistoryCount();
    for (int step = 1; step <= count; ++step) {
        const int at = m_recalledSelection < 0 ? step - 1
            : (m_recalledSelection + (previous ? -step : step) + count) % count;
        const QRect remembered = m_selectionHistory[static_cast<std::size_t>(at)];
        std::optional<Pick> pick;
        // One over several monitors (#409) comes back over them while they are where they were.
        if (const CaptureScreen* desktop = screenAt(kDesktop); desktop && desktop->rect().contains(remembered)) {
            if (const Pick whole = fromDesktop(remembered.translated(-desktop->origin())); homeOf(whole.screen, whole.rect) >= 0)
                pick = whole;
        }
        if (!pick) {
            if (const auto last = lastSelectionOn(remembered, monitors))
                pick = Pick {m_screens[static_cast<std::size_t>(last->monitor)]->index(), last->rect};
        }
        if (!pick)
            continue; // Its monitor may have been disconnected; try the next region.
        dropParked();
        retireAnnotation();
        setRatio({}); // the region as it was
        m_recalledSelection = at;
        m_selection = *pick;
        m_previous = {};
        m_pressShift = false;
        m_phase = Phase::Selected;
        emit selectionChanged();
        if (m_cursorScreen >= 0)
            updateCursor(m_cursorScreen, m_cursorAt);
        publish();
        for (CaptureScreen* s : m_screens)
            s->setNotice({}); // The persistent keyboard strip shows the index, away from the size label.
        return;
    }
    showNotice(count == 0 ? tr("还没有最近选区，完成一次截图后即可恢复") : tr("最近选区所在的显示器已断开"));
}

void CaptureSession::back(bool leave)
{
    if (quickPicking()) { // 识别屏幕文字 / 截图并贴图: nothing to step back to
        finish(Action::Cancel);
        return;
    }
    if (m_sizeEditing) { // the panel first
        setSizeEditing(false);
        return;
    }
    // In steps (3.6): a text under way is kept and closed, a gesture under
    // way is dropped; only then the selection and its annotations. Esc takes
    // these steps while there is something to lose; a selection with nothing
    // drawn in it has nothing, and Esc ends the capture there as the
    // toolbar's 取消 does (GitHub #580; PixPin, Snipaste and the system's own
    // tool leave at one Esc). The right button still goes back to picking.
    // The tool we put in the user's hand (m_keepTool), nothing drawn with it:
    // that is still a bare selection, and Esc does not stop to put it down.
    const bool exitTool = !(m_toolArmed && !m_annot.hasItems());
    if (m_annot.active() && (m_phase == Phase::Selected || m_phase == Phase::Annotating) && m_annot.escape(exitTool)) {
        if (m_phase == Phase::Annotating)
            m_phase = Phase::Selected;
        if (m_cursorScreen >= 0)
            updateCursor(m_cursorScreen, m_cursorAt);
        publish();
        return;
    }
    switch (m_phase) {
    case Phase::Annotating:
        m_phase = Phase::Selected;
        break;
    case Phase::Pressed:
    case Phase::Dragging:
    case Phase::Adjusting:
        // A drag let go of: back to how it was before the press.
        if (m_phase == Phase::Adjusting)
            m_selection = {m_startScreen, m_startRect};
        else if (m_previous.screen >= 0)
            m_selection = std::exchange(m_previous, {});
        else
            m_selection = {};
        m_pressShift = false;
        m_spaceHeld = false;
        m_adjustShift = {};
        m_phase = m_selection.screen >= 0 ? Phase::Selected : Phase::Hover;
        break;
    case Phase::Selected:
        m_recalledSelection = -1;
        if (m_annot.active() && m_annot.hasItems()) {
            // The selection and its annotations are put down together; Ctrl+Z
            // brings them back as they were.
            m_parked = true;
            m_parkedSelection = m_selection;
            m_annot.setTool(-1);
            m_selection = {};
            m_phase = Phase::Hover;
            showNotice(tr("已放弃这次的标注 · Ctrl+Z 恢复"));
        } else if (leave) {
            finish(Action::Cancel);
            return;
        } else {
            m_selection = {};
            m_phase = Phase::Hover;
            // Picking again, a maximized window under the pointer lights its whole
            // monitor, as before the capture, while another stays dark: taken
            // for gone, with that one left behind. Only the right button comes
            // here (Esc leaves).
            showNotice(tr("已取消选区 · 再点一次右键退出截图"));
        }
        if (m_cursorScreen >= 0)
            updateHover(m_cursorScreen, m_cursorAt);
        break;
    case Phase::Hover:
        finish(Action::Cancel);
        return;
    }
    emit selectionChanged();
    if (m_cursorScreen >= 0)
        updateCursor(m_cursorScreen, m_cursorAt);
    publish();
}

std::optional<CaptureSession::Action> CaptureSession::quickAction() const
{
    switch (m_quickMode) {
    case QuickMode::Ocr:
        return Action::OcrCopy;
    case QuickMode::Pin:
        return Action::Pin;
    case QuickMode::Copy:
        return Action::Copy;
    case QuickMode::Record:
        return Action::Record;
    case QuickMode::Long:
        return Action::Long;
    case QuickMode::None:
        break;
    }
    return std::nullopt;
}

std::optional<CaptureSession::Action> CaptureSession::actionOnSelect() const
{
    if (const auto action = quickAction())
        return action;
    return m_copyOnSelect ? std::optional(Action::Copy) : std::nullopt;
}

void CaptureSession::finish(Action action)
{
    if (action == Action::Copy && m_pinOnCopy)
        action = Action::CopyPin;
    // The line is off: said, and the capture goes on (its button is not there
    // then; a key or a mouse button set to it still is).
    if (action == Action::Hang && !m_lineAvailable) {
        showNotice(tr("截图晾衣绳已关闭，在截图设置里打开后才能挂"));
        return;
    }
    if (action == Action::Record && m_recordingActive) {
        showNotice(tr("正在录屏，请先结束当前录屏"));
        return;
    }
    // A save folder chosen: Save (button, key, mouse) goes straight into it,
    // as before 0.18; 另存为… asks. Past here Save means the picker (#194).
    if (action == Action::Save && saveDirect())
        action = Action::SavePrevious;
    else if (action == Action::SaveAs)
        action = Action::Save;
    if (m_annot.active())
        m_annot.commitPending(); // the words typed so far are part of the picture
    if (std::exchange(m_sizeEditing, false))
        emit sizeEditingChanged();
    if (std::exchange(m_toolbarSecondRowExpanded, false))
        emit toolbarSecondRowExpandedChanged();
    Pick pick;
    if (action != Action::Cancel && action != Action::Delay)
        pick = m_selection.screen >= 0 ? m_selection : hovered();
    if (action != Action::Cancel && action != Action::Delay && (pick.screen < 0 || pick.rect.isEmpty()))
        action = Action::Cancel;
    // 长截图 and 录屏 follow one window, on one monitor, and need some room.
    if (action == Action::Long || action == Action::Record) {
        const bool record = action == Action::Record;
        const bool spans = pick.screen == kDesktop;
        if (spans || pick.rect.width() < kLongMinimum || pick.rect.height() < kLongMinimum) {
            if (quickPicking()) { // picked for this alone, with no toolbar to go on with: pick again
                m_selection = {};
                m_phase = Phase::Hover;
                if (m_cursorScreen >= 0)
                    updateHover(m_cursorScreen, m_cursorAt);
                emit selectionChanged();
                publish();
            }
            showNotice(spans ? (record ? tr("选区跨了多个屏幕，不能录屏") : tr("选区跨了多个屏幕，不能长截图"))
                             : (record ? tr("选区太小，不能录屏") : tr("选区太小，不能长截图")));
            return;
        }
    }
    // Save / SavePdf first ask for a destination. The controller remembers its region
    // only once the picker is accepted; cancelling keeps this capture intact.
    if (const CaptureScreen* s = screenAt(pick.screen); s && action != Action::Cancel && action != Action::Delay
        && action != Action::Save && action != Action::SavePdf)
        rememberSelection(pick.rect.translated(s->origin()));
    emit finished(action, pick.screen, pick.rect);
}

// ---- the size panel (#308) ------------------------------------------------------

void CaptureSession::setSizeEditing(bool on)
{
    // With no selection it opens by the pointer, so there must be one on a monitor.
    on = on && m_active && !quickPicking() && (m_selection.screen >= 0 || m_cursorScreen >= 0);
    if (std::exchange(m_sizeEditing, on) == on)
        return;
    emit sizeEditingChanged();
    if (m_active)
        publish(); // the magnifier and the hints give way, and come back
}

void CaptureSession::setRatio(QSize ratio)
{
    if (ratio.isEmpty())
        ratio = {};
    if (std::exchange(m_ratio, ratio) != ratio)
        emit ratioChanged();
}

bool CaptureSession::roundsPicture(Action action)
{
    switch (action) {
    case Action::Copy:
    case Action::CopyPin:
    case Action::Save:
    case Action::SaveAs:
    case Action::SavePrevious:
    case Action::SavePdf:
    case Action::Pin:
    case Action::Hang:
    case Action::Collage:
        return true;
    default:
        return false;
    }
}

bool CaptureSession::autoSavesPicture(Action action, bool ocrOnly)
{
    if (ocrOnly)
        return false;
    switch (action) {
    case Action::Copy:
    case Action::CopyPin:
    case Action::Pin:
    case Action::Hang:
        return true;
    default:
        return false;
    }
}

void CaptureSession::setDefaultCornerRadius(int pixels)
{
    m_defaultCornerRadius = std::clamp(pixels, 0, kMaxCornerRadius);
    if (!m_active)
        setCornerRadius(m_defaultCornerRadius);
}

void CaptureSession::setCornerRadius(int pixels)
{
    pixels = std::clamp(pixels, 0, kMaxCornerRadius);
    if (std::exchange(m_cornerRadius, pixels) != pixels)
        emit cornerRadiusChanged();
}

void CaptureSession::stepCornerRadius()
{
    setCornerRadius(nextCornerRadius(m_cornerRadius));
}

void CaptureSession::setCursorState(bool available, bool shown)
{
    const bool effShown = available && shown;
    if (std::exchange(m_cursorAvailable, available) != available)
        emit cursorAvailableChanged();
    if (std::exchange(m_cursorShown, effShown) != effShown)
        emit cursorShownChanged();
}

void CaptureSession::toggleCursor()
{
    if (!m_cursorAvailable)
        return;
    emit cursorToggleRequested(!m_cursorShown);
}

void CaptureSession::pictureUpdated(int screenIndex, const QRect& changed)
{
    m_desktop.m_image = {};
    if (m_annot.active()) {
        if (m_selection.screen == screenIndex) {
            m_annot.replaceBase(pictureOf(screenIndex), changed);
        } else if (m_selection.screen == kDesktop) {
            QRect desktopChanged;
            if (CaptureScreen* s = screenAt(screenIndex); s && !changed.isEmpty())
                desktopChanged = changed.translated(s->origin() - m_desktop.origin());
            m_annot.replaceBase(pictureOf(kDesktop), desktopChanged);
        }
    }
    if (m_cursorScreen == screenIndex)
        updateCursor(m_cursorScreen, m_cursorAt);
}

void CaptureSession::setSizePresets(std::vector<SizePreset> presets)
{
    if (presets.size() > kSizePresetLimit)
        presets.resize(kSizePresetLimit);
    if (presets == m_sizePresets)
        return;
    m_sizePresets = std::move(presets);
    emit sizePresetsChanged();
}

QVariantList CaptureSession::sizePresetList() const
{
    QVariantList list;
    for (const SizePreset& preset : m_sizePresets) {
        list.append(QVariantMap {
            {u"label"_s, (preset.ratio ? tr("%1 : %2") : tr("%1 × %2")).arg(preset.size.width()).arg(preset.size.height())},
            {u"ratio"_s, preset.ratio},
            {u"width"_s, preset.size.width()},
            {u"height"_s, preset.size.height()},
        });
    }
    return list;
}

void CaptureSession::placeSize(QSize size)
{
    if (!m_active || quickPicking() || !resting())
        return;
    if (CaptureScreen* s = screenAt(m_selection.screen)) {
        const QRect sized = resized(m_selection.rect, size, s->bounds());
        if (sized == m_selection.rect)
            return;
        m_selection = settled({m_selection.screen, sized}); // smaller, it may fit on one monitor again (#409)
        m_recalledSelection = -1;
    } else if (CaptureScreen* under = screenAt(m_cursorScreen)) {
        // None yet: one of that size about the pointer, to be dragged into place.
        dropParked();
        m_selection = {m_cursorScreen, sizedAround(m_cursorAt, size, under->bounds())};
        m_previous = {};
        m_pressShift = false;
        m_phase = Phase::Selected;
    } else {
        return;
    }
    emit selectionChanged();
    if (m_cursorScreen >= 0)
        updateCursor(m_cursorScreen, m_cursorAt);
    publish();
}

void CaptureSession::setSize(int width, int height, int lead)
{
    const CaptureScreen* s = screenAt(m_selection.screen >= 0 ? m_selection.screen : m_cursorScreen);
    if (!s || width < 1 || height < 1)
        return;
    placeSize(ratioSize(QSize(width, height), m_ratio, lead == Qt::Vertical ? Qt::Vertical : Qt::Horizontal, s->pixels()));
}

void CaptureSession::lockRatio(int width, int height)
{
    setRatio(QSize(width, height));
}

void CaptureSession::applySizePreset(int index)
{
    if (!m_active || index < 0 || index >= static_cast<int>(m_sizePresets.size()))
        return;
    const SizePreset preset = m_sizePresets[static_cast<std::size_t>(index)];
    if (!preset.ratio) {
        if (ratioLocked())
            setRatio(preset.size); // still held, to the shape just chosen
        placeSize(preset.size);
        return;
    }
    setRatio(preset.size);
    if (m_selection.screen >= 0)
        setSize(m_selection.rect.width(), m_selection.rect.height(), Qt::Horizontal);
    else
        showNotice(tr("已锁定比例 %1 : %2 · 拖动框选").arg(preset.size.width()).arg(preset.size.height()));
}

void CaptureSession::addSizePreset(int width, int height)
{
    const SizePreset preset {QSize(width, height), false};
    if (width < 1 || height < 1 || width > SizePreset::kMost || height > SizePreset::kMost || sizePresetsFull()
        || std::ranges::find(m_sizePresets, preset) != m_sizePresets.end())
        return;
    m_sizePresets.push_back(preset);
    emit sizePresetsChanged();
    emit sizePresetsEdited();
}

void CaptureSession::removeSizePreset(int index)
{
    if (index < 0 || index >= static_cast<int>(m_sizePresets.size()))
        return;
    m_sizePresets.erase(m_sizePresets.begin() + index);
    emit sizePresetsChanged();
    emit sizePresetsEdited();
}

void CaptureSession::mouseMoved(int screen, qreal x, qreal y)
{
    if (const CaptureScreen* s = screenAt(screen))
        pointerMove(screen, QPoint(toPhysical(x, s->dpr()), toPhysical(y, s->dpr())), QGuiApplication::keyboardModifiers());
}

void CaptureSession::mousePressed(int screen, qreal x, qreal y, int button)
{
    if (const CaptureScreen* s = screenAt(screen)) {
        pointerPress(screen, QPoint(toPhysical(x, s->dpr()), toPhysical(y, s->dpr())), static_cast<Qt::MouseButton>(button),
            QGuiApplication::keyboardModifiers());
    }
}

void CaptureSession::mouseReleased(int screen, qreal x, qreal y, int button)
{
    if (const CaptureScreen* s = screenAt(screen))
        pointerRelease(screen, QPoint(toPhysical(x, s->dpr()), toPhysical(y, s->dpr())), static_cast<Qt::MouseButton>(button));
}

void CaptureSession::mouseDoubleClicked(int screen, qreal x, qreal y)
{
    if (const CaptureScreen* s = screenAt(screen))
        doubleClick(screen, QPoint(toPhysical(x, s->dpr()), toPhysical(y, s->dpr())));
}

void CaptureSession::mouseLeft(int screen)
{
    // With a button held the picture keeps the mouse (and its moves) beyond its edges.
    if (!m_active || screen != m_cursorScreen || (m_phase != Phase::Hover && m_phase != Phase::Selected))
        return;
    if (m_toolsAside)
        return; // onto tools that are gone by now: Qt tells them of the pointer before it tells the picture
    m_cursorCovered = true;
    m_annot.pointerAt(QPoint(-1, -1));
    publish();
}

void CaptureSession::mouseOverTools(int screen, qreal x, qreal y)
{
    if (const CaptureScreen* s = screenAt(screen))
        pointerOverTools(screen, QPoint(toPhysical(x, s->dpr()), toPhysical(y, s->dpr())), QGuiApplication::keyboardModifiers());
}

void CaptureSession::wheeled(int screen, qreal x, qreal y, int angleDeltaY, int angleDeltaX, int modifiers)
{
    const CaptureScreen* s = screenAt(screen);
    const Qt::KeyboardModifiers mods(modifiers);
    // Qt turns Alt+wheel sideways (the vertical delta comes as angleDeltaX), and
    // some drivers/devices do the same for Shift+wheel.
    const int delta = angleDeltaY != 0 ? angleDeltaY
        : (mods & (Qt::AltModifier | Qt::ShiftModifier)) ? angleDeltaX : 0;
    if (!s || delta == 0)
        return;
    wheelAngle(screen, QPoint(toPhysical(x, s->dpr()), toPhysical(y, s->dpr())), delta, QDateTime::currentMSecsSinceEpoch(), mods);
}

bool CaptureSession::keyPressed(int key, int modifiers, bool autoRepeat)
{
    if (m_active && key == Qt::Key_R && autoRepeat
        && !(modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)))
        return true; // One press recalls one region; WASD still repeats while held.
    if (m_active && autoRepeat && (key == Qt::Key_Tab || key == Qt::Key_Backtab) && m_selection.screen < 0 && !m_sizeEditing)
        return true; // one press, one switch of what the hover picks (with a selection: the focus chain's)
    return this->key(key, Qt::KeyboardModifiers(modifiers));
}

void CaptureSession::keyReleased(int key)
{
    // Shift alone, as in PixPin and Snipaste: the colour's next format (HEX,
    // RGB, HSL), kept for the next capture; only where the magnifier shows it.
    // Space let go: resume stretching/resizing the selection or annotation from where it was carried.
    if (m_active && key == Qt::Key_Space) {
        if (std::exchange(m_spaceHeld, false)) {
            if ((m_phase == Phase::Dragging || m_phase == Phase::Adjusting) && screenAt(m_moveScreen))
                pointerMove(m_moveScreen, m_moveAt, m_moveModifiers);
            else if (screenAt(m_cursorScreen))
                updateCursor(m_cursorScreen, m_cursorAt);
            return;
        }
        if (m_annot.setSpaceHeld(false)) {
            refreshCursor();
            publish();
            return;
        }
    }
    if (m_active && key == Qt::Key_Alt) {
        modifierChanged(Qt::AltModifier, false);
        return;
    }
    if (!m_active || key != Qt::Key_Shift)
        return;
    modifierChanged(Qt::ShiftModifier, false);
    if (!std::exchange(m_shiftAlone, false))
        return;
    CaptureScreen* s = colorScreen();
    if ((m_phase != Phase::Hover && m_phase != Phase::Selected) || !s)
        return;
    setColorFormat(nextColorFormat(m_colorFormat));
    s->setFlash(tr("颜色格式：%1").arg(m_colorFormat == ColorFormat::HexBare ? tr("HEX 不带 #")
                                                                           : colorFormatName(m_colorFormat).toUpper()));
}

void CaptureSession::pinByHotkey()
{
    if (!m_active)
        return;
    // Mid-drag or mid-stroke the key is held back, as the 贴到屏幕 key is.
    if (m_phase == Phase::Pressed || m_phase == Phase::Dragging || m_phase == Phase::Adjusting
        || m_phase == Phase::Annotating)
        return;
    finish(Action::Pin);
}

void CaptureSession::act(int action)
{
    if (!m_active || !QMetaEnum::fromType<Action>().valueToKey(action))
        return;
    // 长截图 and 录屏: their picture is the screen's, so annotations would be lost.
    if ((action == static_cast<int>(Action::Long) || action == static_cast<int>(Action::Record)) && hasAnnotations()) {
        showNotice(tr("先完成或放弃标注"));
        return;
    }
    finish(static_cast<Action>(action));
}

} // namespace ws::capture

#include "moc_CaptureSession.cpp"
