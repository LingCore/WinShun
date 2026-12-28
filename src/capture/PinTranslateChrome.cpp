#include "PinTranslateChrome.h"

#include <QDebug>
#include <QFont>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>
#include <QPen>

#include <algorithm>
#include <cmath>

namespace ws::capture {

namespace {

const wchar_t* const kBarClass = L"WinShun.PinTranslateBar";
const wchar_t* const kTipClass = L"WinShun.PinTranslateTip";

int px(double logical, double dpr)
{
    return static_cast<int>(std::lround(logical * dpr));
}

QFont uiFont(double logicalPx, double dpr, bool bold = false)
{
    QFont font = QGuiApplication::font();
    font.setPixelSize(std::max(1, px(logicalPx, dpr)));
    font.setBold(bold);
    return font;
}

void drawShadow(QPainter& painter, const QRect& body, qreal radius, int shadow, double dpr, bool dark)
{
    const int drop = std::min(shadow - 1, std::max(1, px(2, dpr)));
    const int rings = std::max(1, shadow - drop);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.setPen(Qt::NoPen);
    const int maxAlpha = dark ? 92 : 52;
    for (int i = rings; i >= 1; --i) {
        const double f = static_cast<double>(rings - i + 1) / (rings + 1);
        painter.setBrush(QColor(0, 0, 0, static_cast<int>(std::lround(maxAlpha * f * f))));
        painter.drawRoundedRect(QRectF(body).adjusted(-i, -i + drop, i, i + drop), radius + i, radius + i);
    }
}

QColor surfaceFill(const TranslateChromeLook& look)
{
    return look.dark ? QColor(32, 34, 40, 246) : QColor(252, 252, 254, 248);
}

QColor surfaceEdge(const TranslateChromeLook& look)
{
    if (look.border.isValid())
        return look.border;
    return look.dark ? QColor(255, 255, 255, 36) : QColor(0, 0, 0, 28);
}

QColor primaryInk(const TranslateChromeLook& look)
{
    return look.dark ? QColor(242, 244, 248) : QColor(26, 28, 34);
}

QColor mutedInk(const TranslateChromeLook& look)
{
    return look.dark ? QColor(166, 172, 184) : QColor(102, 108, 120);
}

QColor accentFill(const TranslateChromeLook& look)
{
    return look.accent.isValid() ? QColor(look.accent.red(), look.accent.green(), look.accent.blue()) : QColor(0x0F, 0x6C, 0xBD);
}

// High-contrast label colour over `fill` (handles bright dark-mode accents like #4CC2FF).
QColor onAccentInk(const QColor& fill)
{
    const int luma = (fill.red() * 299 + fill.green() * 587 + fill.blue() * 114) / 1000;
    return luma >= 165 ? QColor(18, 22, 28) : QColor(Qt::white);
}

} // namespace

QString translateTargetLabel(const QString& code)
{
    const QString c = code.trimmed().toLower();
    if (c.isEmpty() || c == u"auto")
        return PinTranslateBar::tr("自动");
    if (c == u"zh")
        return PinTranslateBar::tr("中文");
    if (c == u"en")
        return PinTranslateBar::tr("英文");
    if (c == u"ja")
        return PinTranslateBar::tr("日文");
    if (c == u"ko")
        return PinTranslateBar::tr("韩文");
    if (c == u"fr")
        return PinTranslateBar::tr("法文");
    if (c == u"de")
        return PinTranslateBar::tr("德文");
    if (c == u"es")
        return PinTranslateBar::tr("西文");
    if (c == u"ru")
        return PinTranslateBar::tr("俄文");
    return c.toUpper();
}

// ---- PinTranslateBar ---------------------------------------------------------------------------

int PinTranslateBar::shadowMargin(double dpr)
{
    return std::max(4, px(8, dpr));
}

std::vector<PinTranslateBar::Button> PinTranslateBar::layoutButtons(const TranslateBarState& state, double dpr,
    QSize& outBodySize, QRect* outStatusRect)
{
    std::vector<Button> buttons;
    const QFont font = uiFont(12.5, dpr);
    const QFontMetrics fm(font);
    const int padOuterX = std::max(4, px(6, dpr));
    const int padOuterY = std::max(3, px(4, dpr));
    const int btnH = std::max(fm.height() + px(8, dpr), px(26, dpr));
    const int btnPadX = std::max(6, px(9, dpr));
    const int segPadX = std::max(6, px(8, dpr));
    const int gap = std::max(2, px(4, dpr));
    const int divGap = std::max(6, px(9, dpr));
    const int chevronW = px(11, dpr);
    int x = padOuterX;

    const auto addButton = [&](TranslateBarAction action, const QString& label, bool active, bool primary,
                               bool segLeft, bool segRight, bool dropdown, bool dividerBefore) {
        if (dividerBefore)
            x += divGap;
        else if (!buttons.empty() && !segRight)
            x += gap;
        const int pad = (segLeft || segRight) ? segPadX : btnPadX;
        const int w = fm.horizontalAdvance(label) + 2 * pad + (dropdown ? chevronW : 0);
        buttons.push_back({action, QRect(x, padOuterY, w, btnH), label, active, primary, segLeft, segRight, dropdown, dividerBefore});
        x += w;
    };

    if (state.mode == TranslateBarState::Mode::Busy) {
        if (state.hasTranslation) {
            addButton(TranslateBarAction::ShowOriginal, PinTranslateBar::tr("原文"), !state.showingTranslation, false, true, false, false, false);
            addButton(TranslateBarAction::ShowTranslation, PinTranslateBar::tr("译文"), state.showingTranslation, false, false, true, false, false);
            x += divGap;
        }
        const QString text = state.statusText.isEmpty() ? PinTranslateBar::tr("正在翻译…") : state.statusText;
        const int dotW = px(14, dpr);
        const int statusW = dotW + fm.horizontalAdvance(text) + px(6, dpr);
        if (outStatusRect)
            *outStatusRect = QRect(x, padOuterY, statusW, btnH);
        x += statusW;
    } else if (state.mode == TranslateBarState::Mode::Error) {
        const QString msg = state.statusText.isEmpty() ? PinTranslateBar::tr("翻译失败") : state.statusText;
        const int maxMsgW = px(220, dpr);
        const int msgW = std::min(maxMsgW, fm.horizontalAdvance(msg) + px(6, dpr));
        if (outStatusRect)
            *outStatusRect = QRect(x + px(4, dpr), padOuterY, msgW, btnH);
        x += msgW + px(6, dpr);
        if (state.errorIsSetup) {
            addButton(TranslateBarAction::Setup, state.errorActionLabel.isEmpty() ? PinTranslateBar::tr("设置翻译…") : state.errorActionLabel,
                false, true, false, false, false, false);
            addButton(TranslateBarAction::Retry, PinTranslateBar::tr("重试"), false, false, false, false, false, false);
        } else {
            addButton(TranslateBarAction::Retry, state.errorActionLabel.isEmpty() ? PinTranslateBar::tr("重试") : state.errorActionLabel,
                false, true, false, false, false, false);
            if (state.errorHasSource)
                addButton(TranslateBarAction::Compare, PinTranslateBar::tr("原文"), false, false, false, false, false, false);
        }
    } else {
        // Ready state: [原文|译文]  [自动 ▾]  |  [复制]  [对照]
        addButton(TranslateBarAction::ShowOriginal, PinTranslateBar::tr("原文"), !state.showingTranslation, false, true, false, false, false);
        addButton(TranslateBarAction::ShowTranslation, PinTranslateBar::tr("译文"), state.showingTranslation, false, false, true, false, false);
        addButton(TranslateBarAction::ChooseTarget, translateTargetLabel(state.targetCode), false, false, false, false, true, false);
        addButton(TranslateBarAction::CopyText, PinTranslateBar::tr("复制"), false, false, false, false, false, true);
        addButton(TranslateBarAction::Compare, PinTranslateBar::tr("对照"), false, false, false, false, false, false);
    }

    outBodySize = QSize(x + padOuterX, btnH + 2 * padOuterY);
    return buttons;
}

QSize PinTranslateBar::barSize(const TranslateBarState& state, double dpr)
{
    QSize body;
    layoutButtons(state, dpr, body);
    return body;
}

QImage PinTranslateBar::picture(const TranslateBarState& state, double dpr, const TranslateChromeLook& look, int hotIndex)
{
    const QSize body = barSize(state, dpr);
    if (body.isEmpty())
        return {};
    const int s = shadowMargin(dpr);
    QImage canvas(body.width() + 2 * s, body.height() + 2 * s, QImage::Format_ARGB32_Premultiplied);
    paint(canvas, state, dpr, look, hotIndex, -1);
    return canvas;
}

void PinTranslateBar::paint(QImage& canvas, const TranslateBarState& state, double dpr, const TranslateChromeLook& look,
    int hotIndex, int pressedIndex)
{
    const int s = shadowMargin(dpr);
    QSize bodySize;
    QRect statusRect;
    const std::vector<Button> buttons = layoutButtons(state, dpr, bodySize, &statusRect);
    const QRect body(s, s, canvas.width() - 2 * s, canvas.height() - 2 * s);
    const qreal outerRadius = look.radius <= 0.0 ? 0.0 : std::clamp((look.radius + 3.0) * dpr, 4.0, body.height() / 2.0);
    const qreal innerRadius = look.radius <= 0.0 ? 0.0 : std::clamp((look.radius + 1.0) * dpr, 3.0, std::max(3.0, outerRadius - px(3, dpr)));
    const int edge = std::max(1, px(1, dpr));
    const qreal half = edge / 2.0;

    canvas.fill(Qt::transparent);
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    drawShadow(painter, body, outerRadius, s, dpr, look.dark);

    // Floating bar background and crisp border.
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.setBrush(surfaceFill(look));
    painter.setPen(Qt::NoPen);
    painter.drawRoundedRect(QRectF(body), outerRadius, outerRadius);

    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(surfaceEdge(look), edge));
    painter.drawRoundedRect(QRectF(body).adjusted(half, half, -half, -half),
        std::max<qreal>(0.0, outerRadius - half), std::max<qreal>(0.0, outerRadius - half));

    const QColor accent = accentFill(look);
    const QColor ink = primaryInk(look);
    const QColor muted = mutedInk(look);
    const QColor hoverBg = look.dark ? QColor(255, 255, 255, 22) : QColor(0, 0, 0, 14);
    const QColor pressBg = look.dark ? QColor(255, 255, 255, 36) : QColor(0, 0, 0, 24);
    const QColor segTrack = look.dark ? QColor(255, 255, 255, 14) : QColor(0, 0, 0, 10);

    // Draw the segmented control track behind [原文 | 译文].
    if (buttons.size() >= 2 && buttons[0].segmentedLeft && buttons[1].segmentedRight) {
        const QRect track = buttons[0].rect.united(buttons[1].rect).translated(body.topLeft());
        painter.setPen(Qt::NoPen);
        painter.setBrush(segTrack);
        painter.drawRoundedRect(QRectF(track), innerRadius, innerRadius);
    }

    const QFont font = uiFont(12.5, dpr);
    const QFont boldFont = uiFont(12.5, dpr, true);
    const QFontMetrics fm(font);

    for (std::size_t i = 0; i < buttons.size(); ++i) {
        const Button& b = buttons[i];
        const QRect r = b.rect.translated(body.topLeft());
        const bool isHot = static_cast<int>(i) == hotIndex;
        const bool isPressed = static_cast<int>(i) == pressedIndex;

        if (b.dividerBefore) {
            const int divX = r.left() - std::max(3, px(4.5, dpr));
            const int insetY = px(5, dpr);
            painter.setPen(QPen(look.dark ? QColor(255, 255, 255, 28) : QColor(0, 0, 0, 22), edge));
            painter.drawLine(QPointF(divX, r.top() + insetY), QPointF(divX, r.bottom() - insetY));
        }

        if (b.active || b.primary) {
            QColor fill = accent;
            if (isPressed)
                fill = fill.darker(115);
            else if (isHot)
                fill = fill.lighter(108);
            painter.setPen(Qt::NoPen);
            painter.setBrush(fill);
            painter.drawRoundedRect(QRectF(r), innerRadius, innerRadius);
        } else if (isPressed || isHot) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(isPressed ? pressBg : hoverBg);
            painter.drawRoundedRect(QRectF(r), innerRadius, innerRadius);
        }

        painter.setFont((b.active || b.primary) ? boldFont : font);
        painter.setPen((b.active || b.primary) ? onAccentInk(accent) : (b.segmentedLeft || b.segmentedRight ? muted : ink));
        if (b.dropdown) {
            const int chevW = px(10, dpr);
            const QRect textRect(r.left() + px(7, dpr), r.top(), r.width() - px(7, dpr) - chevW - px(4, dpr), r.height());
            painter.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft, b.label);
            // Crisp downward chevron.
            const qreal cx = r.right() - px(8, dpr);
            const qreal cy = r.center().y() + 0.5;
            const qreal arm = std::max(2.5, 3.0 * dpr);
            QPainterPath chev;
            chev.moveTo(cx - arm, cy - arm * 0.45);
            chev.lineTo(cx, cy + arm * 0.55);
            chev.lineTo(cx + arm, cy - arm * 0.45);
            painter.setPen(QPen(muted, std::max(1.0, 1.3 * dpr), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(chev);
        } else {
            painter.drawText(r, Qt::AlignCenter, b.label);
        }
    }

    if (!statusRect.isEmpty()) {
        const QRect sr = statusRect.translated(body.topLeft());
        painter.setFont(font);
        if (state.mode == TranslateBarState::Mode::Busy) {
            // Subtle accent indicator dot + busy progress text.
            const qreal dotR = std::max(2.5, 3.2 * dpr);
            painter.setPen(Qt::NoPen);
            painter.setBrush(accent);
            painter.drawEllipse(QPointF(sr.left() + dotR + px(3, dpr), sr.center().y() + 0.5), dotR, dotR);
            const QRect textR(sr.left() + px(14, dpr), sr.top(), sr.width() - px(14, dpr), sr.height());
            painter.setPen(ink);
            painter.drawText(textR, Qt::AlignVCenter | Qt::AlignLeft,
                state.statusText.isEmpty() ? PinTranslateBar::tr("正在翻译…") : state.statusText);
        } else if (state.mode == TranslateBarState::Mode::Error) {
            painter.setPen(look.dark ? QColor(255, 168, 158) : QColor(186, 42, 34));
            const QString shown = fm.elidedText(state.statusText.isEmpty() ? PinTranslateBar::tr("翻译失败") : state.statusText,
                Qt::ElideRight, sr.width());
            painter.drawText(sr, Qt::AlignVCenter | Qt::AlignLeft, shown);
        }
    }
}

PinTranslateBar::~PinTranslateBar()
{
    destroy();
}

void PinTranslateBar::setCallbacks(ActionCallback onAction, HoverCallback onHover)
{
    m_onAction = std::move(onAction);
    m_onHover = std::move(onHover);
}

void PinTranslateBar::destroy()
{
    if (m_hwnd) {
        ::SetWindowLongPtrW(m_hwnd, GWLP_USERDATA, 0);
        ::DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    m_owner = nullptr;
    m_body = {};
    m_windowRect = {};
    m_buttons.clear();
    m_hot = -1;
    m_pressed = -1;
    m_hovered = false;
    m_trackingLeave = false;
    m_alpha = 0;
    releaseSurface();
}

void PinTranslateBar::releaseSurface()
{
    if (m_dc) {
        ::SelectObject(m_dc, m_oldBitmap);
        ::DeleteObject(m_bitmap);
        ::DeleteDC(m_dc);
        m_dc = nullptr;
        m_bitmap = nullptr;
        m_oldBitmap = nullptr;
    }
    m_bits = nullptr;
    m_dibSize = {};
}

bool PinTranslateBar::ensureWindow(HWND owner, bool topmost)
{
    if (m_hwnd && m_owner == owner)
        return true;
    if (m_hwnd)
        destroy();
    if (!owner)
        return false;
    static const bool registered = [] {
        WNDCLASSEXW wc {sizeof wc};
        wc.lpfnWndProc = &PinTranslateBar::proc;
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kBarClass;
        return ::RegisterClassExW(&wc) != 0;
    }();
    Q_UNUSED(registered);
    const DPI_AWARENESS_CONTEXT previous = ::SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const DWORD exStyle = WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | (topmost ? WS_EX_TOPMOST : 0);
    m_hwnd = ::CreateWindowExW(exStyle, kBarClass, L"Win顺 截图翻译栏", WS_POPUP, 0, 0, 1, 1,
        owner, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    if (previous)
        ::SetThreadDpiAwarenessContext(previous);
    if (!m_hwnd) {
        qWarning() << "Screen capture: no translate bar window, error" << ::GetLastError();
        return false;
    }
    m_owner = owner;
    ::SetWindowLongPtrW(m_hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    return true;
}

bool PinTranslateBar::ensureSurface(QSize windowSize)
{
    if (m_dc && m_dibSize == windowSize)
        return true;
    if (m_dc) {
        ::SelectObject(m_dc, m_oldBitmap);
        ::DeleteObject(m_bitmap);
        m_bitmap = nullptr;
        m_oldBitmap = nullptr;
    } else {
        m_dc = ::CreateCompatibleDC(nullptr);
        if (!m_dc)
            return false;
    }
    BITMAPINFO info {};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = windowSize.width();
    info.bmiHeader.biHeight = -windowSize.height();
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    m_bitmap = ::CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!m_bitmap) {
        ::DeleteDC(m_dc);
        m_dc = nullptr;
        m_bits = nullptr;
        m_dibSize = {};
        return false;
    }
    m_oldBitmap = ::SelectObject(m_dc, m_bitmap);
    m_bits = static_cast<uchar*>(bits);
    m_dibSize = windowSize;
    return true;
}

void PinTranslateBar::show(HWND owner, bool topmost, const TranslateBarState& state, const QRect& body, double dpr,
    const TranslateChromeLook& look, int alpha)
{
    const int clampedAlpha = std::clamp(alpha, 0, 255);
    if (!owner || body.isEmpty() || clampedAlpha <= 0) {
        hide();
        return;
    }
    if (!ensureWindow(owner, topmost))
        return;
    const int s = shadowMargin(dpr);
    const QRect windowRect = body.adjusted(-s, -s, s, s);
    const bool needsPaint = !m_dc || m_dibSize != windowRect.size() || m_state != state
        || std::abs(m_dpr - dpr) > 1e-6 || m_look != look;
    if (needsPaint) {
        if (!ensureSurface(windowRect.size())) {
            hide();
            return;
        }
        m_state = state;
        m_dpr = dpr;
        m_look = look;
        QSize dummy;
        m_buttons = layoutButtons(m_state, m_dpr, dummy);
        if (m_hot >= static_cast<int>(m_buttons.size()))
            m_hot = -1;
        if (m_pressed >= static_cast<int>(m_buttons.size()))
            m_pressed = -1;
        QImage canvas(m_bits, m_dibSize.width(), m_dibSize.height(), m_dibSize.width() * 4,
            QImage::Format_ARGB32_Premultiplied);
        paint(canvas, m_state, m_dpr, m_look, m_hot, m_pressed);
    }
    const bool wasVisible = visible();
    const bool moved = windowRect.topLeft() != m_windowRect.topLeft();
    const bool alphaChanged = clampedAlpha != m_alpha;
    m_body = body;
    m_windowRect = windowRect;
    if (needsPaint || alphaChanged || !wasVisible) {
        present(clampedAlpha);
    } else if (moved) {
        ::SetWindowPos(m_hwnd, nullptr, m_windowRect.x(), m_windowRect.y(), 0, 0,
            SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (!wasVisible) {
        ::ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
        syncZOrder(owner, topmost);
    }
}

void PinTranslateBar::setAlpha(int alpha)
{
    const int clamped = std::clamp(alpha, 0, 255);
    if (clamped <= 0) {
        hide();
        return;
    }
    if (!visible() || !m_dc || clamped == m_alpha)
        return;
    present(clamped);
}

void PinTranslateBar::setTopmost(HWND owner, bool topmost)
{
    if (!m_hwnd || !owner)
        return;
    syncZOrder(owner, topmost);
}

void PinTranslateBar::syncZOrder(HWND owner, bool topmost)
{
    if (!m_hwnd || !owner)
        return;
    if (topmost) {
        ::SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        return;
    }
    HWND insertAfter = ::GetWindow(owner, GW_HWNDPREV);
    while (insertAfter == m_hwnd)
        insertAfter = ::GetWindow(insertAfter, GW_HWNDPREV);
    if (!insertAfter || (::GetWindowLongPtrW(insertAfter, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0)
        insertAfter = HWND_NOTOPMOST;
    ::SetWindowPos(m_hwnd, insertAfter, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void PinTranslateBar::repaint()
{
    if (!m_dc || m_dibSize.isEmpty() || !visible())
        return;
    QImage canvas(m_bits, m_dibSize.width(), m_dibSize.height(), m_dibSize.width() * 4,
        QImage::Format_ARGB32_Premultiplied);
    paint(canvas, m_state, m_dpr, m_look, m_hot, m_pressed);
    present(m_alpha);
}

void PinTranslateBar::present(int alpha)
{
    if (!m_hwnd || !m_dc)
        return;
    m_alpha = std::clamp(alpha, 0, 255);
    POINT to {m_windowRect.x(), m_windowRect.y()};
    SIZE size {m_windowRect.width(), m_windowRect.height()};
    POINT from {0, 0};
    BLENDFUNCTION blend {AC_SRC_OVER, 0, static_cast<BYTE>(m_alpha), AC_SRC_ALPHA};
    if (!::UpdateLayeredWindow(m_hwnd, nullptr, &to, &size, m_dc, &from, 0, &blend, ULW_ALPHA))
        qWarning() << "Screen capture: translate bar UpdateLayeredWindow failed, error" << ::GetLastError();
}

void PinTranslateBar::hide()
{
    m_body = {};
    m_alpha = 0;
    m_hot = -1;
    m_pressed = -1;
    m_hovered = false;
    m_trackingLeave = false;
    if (m_hwnd && ::IsWindowVisible(m_hwnd))
        ::ShowWindow(m_hwnd, SW_HIDE);
    releaseSurface(); // free DIB memory immediately while hidden
}

bool PinTranslateBar::visible() const
{
    return m_hwnd && ::IsWindowVisible(m_hwnd);
}

int PinTranslateBar::hitButton(QPoint clientPos) const
{
    const int s = shadowMargin(m_dpr > 0 ? m_dpr : 1.0);
    const QPoint bodyPos = clientPos - QPoint(s, s);
    for (std::size_t i = 0; i < m_buttons.size(); ++i) {
        if (m_buttons[i].rect.contains(bodyPos))
            return static_cast<int>(i);
    }
    return -1;
}

LRESULT CALLBACK PinTranslateBar::proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    auto* self = reinterpret_cast<PinTranslateBar*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self)
        return ::DefWindowProcW(hwnd, message, wParam, lParam);
    return self->handle(message, wParam, lParam);
}

LRESULT PinTranslateBar::handle(UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_NCHITTEST: {
        POINT pt {static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        return m_body.contains(QPoint(pt.x, pt.y)) ? HTCLIENT : HTTRANSPARENT;
    }
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) {
            ::SetCursor(::LoadCursorW(nullptr, m_hot >= 0 ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_MOUSEMOVE: {
        if (!m_trackingLeave) {
            TRACKMOUSEEVENT tme {sizeof tme, TME_LEAVE, m_hwnd, 0};
            m_trackingLeave = ::TrackMouseEvent(&tme) != 0;
        }
        if (!m_hovered) {
            m_hovered = true;
            if (m_onHover)
                m_onHover(true);
        }
        const QPoint pt(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
        const int nextHot = hitButton(pt);
        if (nextHot != m_hot) {
            m_hot = nextHot;
            repaint();
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        m_trackingLeave = false;
        if (m_hot != -1 || m_pressed != -1) {
            m_hot = -1;
            m_pressed = -1;
            repaint();
        }
        if (m_hovered) {
            m_hovered = false;
            if (m_onHover)
                m_onHover(false);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        const QPoint pt(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
        m_pressed = hitButton(pt);
        m_hot = m_pressed;
        if (m_pressed >= 0) {
            ::SetCapture(m_hwnd);
            repaint();
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        const int pressed = std::exchange(m_pressed, -1);
        if (::GetCapture() == m_hwnd)
            ::ReleaseCapture();
        const QPoint pt(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
        const int up = hitButton(pt);
        m_hot = up;
        repaint();
        if (pressed >= 0 && pressed == up && pressed < static_cast<int>(m_buttons.size()) && m_onAction) {
            const Button& btn = m_buttons[static_cast<std::size_t>(pressed)];
            const QPoint anchor(m_body.left() + btn.rect.left(), m_body.top() + btn.rect.bottom() + px(4, m_dpr));
            m_onAction(btn.action, anchor);
        }
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (m_pressed != -1) {
            m_pressed = -1;
            repaint();
        }
        return 0;
    case WM_NCDESTROY:
        ::SetWindowLongPtrW(m_hwnd, GWLP_USERDATA, 0);
        m_hwnd = nullptr;
        m_owner = nullptr;
        m_body = {};
        m_alpha = 0;
        m_hovered = false;
        break;
    default:
        break;
    }
    return ::DefWindowProcW(m_hwnd, message, wParam, lParam);
}

// ---- PinTranslateTip ---------------------------------------------------------------------------

int PinTranslateTip::shadowMargin(double dpr)
{
    return std::max(5, px(9, dpr));
}

QSize PinTranslateTip::tipSize(const QString& original, const QString& translated, double dpr, int maxLogicalWidth)
{
    if (original.isEmpty() && translated.isEmpty())
        return {};
    const int padX = std::max(8, px(12, dpr));
    const int padY = std::max(6, px(10, dpr));
    const int maxTextW = std::max(px(140, dpr), px(maxLogicalWidth, dpr) - 2 * padX);
    const QFont tagFont = uiFont(10.5, dpr, true);
    const QFont origFont = uiFont(12.0, dpr);
    const QFont transFont = uiFont(13.0, dpr);
    const QFontMetrics fmTag(tagFont);
    const QFontMetrics fmOrig(origFont);
    const QFontMetrics fmTrans(transFont);

    const int maxOrigH = fmOrig.lineSpacing() * 4;
    const int maxTransH = fmTrans.lineSpacing() * 6;
    const QRect origBox = original.isEmpty()
        ? QRect()
        : fmOrig.boundingRect(QRect(0, 0, maxTextW, maxOrigH), Qt::TextWordWrap | Qt::AlignLeft, original);
    const QRect transBox = translated.isEmpty()
        ? QRect()
        : fmTrans.boundingRect(QRect(0, 0, maxTextW, maxTransH), Qt::TextWordWrap | Qt::AlignLeft, translated);

    const int contentW = std::clamp(std::max({origBox.width(), transBox.width(), px(110, dpr)}), px(110, dpr), maxTextW);
    int h = padY;
    if (!original.isEmpty())
        h += fmTag.height() + px(2, dpr) + std::min(origBox.height(), maxOrigH);
    if (!original.isEmpty() && !translated.isEmpty())
        h += px(13, dpr); // divider + breathing room
    if (!translated.isEmpty())
        h += fmTag.height() + px(2, dpr) + std::min(transBox.height(), maxTransH);
    h += padY;
    return QSize(contentW + 2 * padX, h);
}

QImage PinTranslateTip::picture(const QString& original, const QString& translated, double dpr,
    const TranslateChromeLook& look, int maxLogicalWidth)
{
    const QSize body = tipSize(original, translated, dpr, maxLogicalWidth);
    if (body.isEmpty())
        return {};
    const int s = shadowMargin(dpr);
    QImage canvas(body.width() + 2 * s, body.height() + 2 * s, QImage::Format_ARGB32_Premultiplied);
    paint(canvas, original, translated, dpr, look);
    return canvas;
}

void PinTranslateTip::paint(QImage& canvas, const QString& original, const QString& translated, double dpr,
    const TranslateChromeLook& look)
{
    const int s = shadowMargin(dpr);
    const QRect body(s, s, canvas.width() - 2 * s, canvas.height() - 2 * s);
    const qreal radius = look.radius <= 0.0 ? 0.0 : std::clamp((look.radius + 4.0) * dpr, 4.0, 12.0 * dpr);
    const int edge = std::max(1, px(1, dpr));
    const qreal half = edge / 2.0;

    canvas.fill(Qt::transparent);
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    drawShadow(painter, body, radius, s, dpr, look.dark);

    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.setBrush(surfaceFill(look));
    painter.setPen(Qt::NoPen);
    painter.drawRoundedRect(QRectF(body), radius, radius);

    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(surfaceEdge(look), edge));
    painter.drawRoundedRect(QRectF(body).adjusted(half, half, -half, -half),
        std::max<qreal>(0.0, radius - half), std::max<qreal>(0.0, radius - half));

    const int padX = std::max(8, px(12, dpr));
    const int padY = std::max(6, px(10, dpr));
    const int contentW = body.width() - 2 * padX;
    const QFont tagFont = uiFont(10.5, dpr, true);
    const QFont origFont = uiFont(12.0, dpr);
    const QFont transFont = uiFont(13.0, dpr);
    const QFontMetrics fmTag(tagFont);
    const QFontMetrics fmOrig(origFont);
    const QFontMetrics fmTrans(transFont);

    int y = body.top() + padY;
    if (!original.isEmpty()) {
        painter.setFont(tagFont);
        painter.setPen(mutedInk(look));
        painter.drawText(QRect(body.left() + padX, y, contentW, fmTag.height()), Qt::AlignLeft | Qt::AlignVCenter, PinTranslateBar::tr("原文"));
        y += fmTag.height() + px(2, dpr);

        const int maxOrigH = fmOrig.lineSpacing() * 4;
        const int origH = std::min(fmOrig.boundingRect(QRect(0, 0, contentW, maxOrigH), Qt::TextWordWrap | Qt::AlignLeft, original).height(),
            maxOrigH);
        painter.setFont(origFont);
        painter.setPen(mutedInk(look));
        painter.drawText(QRect(body.left() + padX, y, contentW, origH), Qt::TextWordWrap | Qt::AlignLeft | Qt::AlignTop, original);
        y += origH;
    }

    if (!original.isEmpty() && !translated.isEmpty()) {
        y += px(6, dpr);
        painter.setPen(QPen(look.dark ? QColor(255, 255, 255, 24) : QColor(0, 0, 0, 18), edge));
        painter.drawLine(QPointF(body.left() + padX, y), QPointF(body.right() - padX, y));
        y += px(7, dpr);
    }

    if (!translated.isEmpty()) {
        painter.setFont(tagFont);
        painter.setPen(accentFill(look));
        painter.drawText(QRect(body.left() + padX, y, contentW, fmTag.height()), Qt::AlignLeft | Qt::AlignVCenter, PinTranslateBar::tr("译文"));
        y += fmTag.height() + px(2, dpr);

        const int remainH = std::max(fmTrans.height(), body.bottom() - padY - y + 1);
        painter.setFont(transFont);
        painter.setPen(primaryInk(look));
        painter.drawText(QRect(body.left() + padX, y, contentW, remainH), Qt::TextWordWrap | Qt::AlignLeft | Qt::AlignTop, translated);
    }
}

PinTranslateTip::~PinTranslateTip()
{
    destroy();
}

void PinTranslateTip::destroy()
{
    if (m_hwnd) {
        ::SetWindowLongPtrW(m_hwnd, GWLP_USERDATA, 0);
        ::DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    m_owner = nullptr;
    m_body = {};
    m_windowRect = {};
    m_original.clear();
    m_translated.clear();
    m_alpha = 0;
    releaseSurface();
}

void PinTranslateTip::releaseSurface()
{
    if (m_dc) {
        ::SelectObject(m_dc, m_oldBitmap);
        ::DeleteObject(m_bitmap);
        ::DeleteDC(m_dc);
        m_dc = nullptr;
        m_bitmap = nullptr;
        m_oldBitmap = nullptr;
    }
    m_bits = nullptr;
    m_dibSize = {};
}

bool PinTranslateTip::ensureWindow(HWND owner, bool topmost)
{
    if (m_hwnd && m_owner == owner)
        return true;
    if (m_hwnd)
        destroy();
    if (!owner)
        return false;
    static const bool registered = [] {
        WNDCLASSEXW wc {sizeof wc};
        wc.lpfnWndProc = &PinTranslateTip::proc;
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kTipClass;
        return ::RegisterClassExW(&wc) != 0;
    }();
    Q_UNUSED(registered);
    const DPI_AWARENESS_CONTEXT previous = ::SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const DWORD exStyle = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE
        | (topmost ? WS_EX_TOPMOST : 0);
    m_hwnd = ::CreateWindowExW(exStyle, kTipClass, L"Win顺 译文对照提示", WS_POPUP, 0, 0, 1, 1,
        owner, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    if (previous)
        ::SetThreadDpiAwarenessContext(previous);
    if (!m_hwnd)
        return false;
    m_owner = owner;
    ::SetWindowLongPtrW(m_hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    return true;
}

bool PinTranslateTip::ensureSurface(QSize windowSize)
{
    if (m_dc && m_dibSize == windowSize)
        return true;
    if (m_dc) {
        ::SelectObject(m_dc, m_oldBitmap);
        ::DeleteObject(m_bitmap);
        m_bitmap = nullptr;
        m_oldBitmap = nullptr;
    } else {
        m_dc = ::CreateCompatibleDC(nullptr);
        if (!m_dc)
            return false;
    }
    BITMAPINFO info {};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = windowSize.width();
    info.bmiHeader.biHeight = -windowSize.height();
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    m_bitmap = ::CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!m_bitmap) {
        ::DeleteDC(m_dc);
        m_dc = nullptr;
        m_bits = nullptr;
        m_dibSize = {};
        return false;
    }
    m_oldBitmap = ::SelectObject(m_dc, m_bitmap);
    m_bits = static_cast<uchar*>(bits);
    m_dibSize = windowSize;
    return true;
}

void PinTranslateTip::show(HWND owner, bool topmost, const QString& original, const QString& translated,
    const QRect& blockScreenRect, const QRect& bounds, const QRect& avoid, double dpr,
    const TranslateChromeLook& look, int alpha)
{
    const int clampedAlpha = std::clamp(alpha, 0, 255);
    if (!owner || (original.isEmpty() && translated.isEmpty()) || blockScreenRect.isEmpty() || clampedAlpha <= 0) {
        hide();
        return;
    }
    const QSize size = tipSize(original, translated, dpr);
    if (size.isEmpty()) {
        hide();
        return;
    }
    const int gap = std::max(4, px(8, dpr));
    const QRect area = bounds.isEmpty() ? blockScreenRect.adjusted(-400, -400, 400, 400) : bounds;
    const int x = std::clamp(blockScreenRect.left(), area.left(), std::max(area.left(), area.right() - size.width() + 1));
    int y = blockScreenRect.bottom() + gap;
    const QRect below(x, y, size.width(), size.height());
    const bool belowBlocked = below.bottom() > area.bottom() || (!avoid.isEmpty() && below.intersects(avoid));
    if (belowBlocked) {
        const int aboveY = blockScreenRect.top() - gap - size.height();
        if (aboveY >= area.top())
            y = aboveY;
        else
            y = std::clamp(y, area.top(), std::max(area.top(), area.bottom() - size.height() + 1));
    }
    const QRect body(x, y, size.width(), size.height());
    if (!ensureWindow(owner, topmost))
        return;
    const int s = shadowMargin(dpr);
    const QRect windowRect = body.adjusted(-s, -s, s, s);
    const bool needsPaint = !m_dc || m_dibSize != windowRect.size() || m_original != original
        || m_translated != translated || std::abs(m_dpr - dpr) > 1e-6 || m_look != look;
    if (needsPaint) {
        if (!ensureSurface(windowRect.size())) {
            hide();
            return;
        }
        QImage canvas(m_bits, m_dibSize.width(), m_dibSize.height(), m_dibSize.width() * 4,
            QImage::Format_ARGB32_Premultiplied);
        paint(canvas, original, translated, dpr, look);
        m_original = original;
        m_translated = translated;
        m_dpr = dpr;
        m_look = look;
    }
    const bool wasVisible = visible();
    const bool moved = windowRect.topLeft() != m_windowRect.topLeft();
    m_body = body;
    m_windowRect = windowRect;
    if (needsPaint || clampedAlpha != m_alpha || !wasVisible) {
        present(clampedAlpha);
    } else if (moved) {
        ::SetWindowPos(m_hwnd, nullptr, m_windowRect.x(), m_windowRect.y(), 0, 0,
            SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (!wasVisible) {
        ::ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
        syncZOrder(owner, topmost);
    }
}

void PinTranslateTip::setTopmost(HWND owner, bool topmost)
{
    if (!m_hwnd || !owner)
        return;
    syncZOrder(owner, topmost);
}

void PinTranslateTip::syncZOrder(HWND owner, bool topmost)
{
    if (!m_hwnd || !owner)
        return;
    if (topmost) {
        ::SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        return;
    }
    HWND insertAfter = ::GetWindow(owner, GW_HWNDPREV);
    while (insertAfter == m_hwnd)
        insertAfter = ::GetWindow(insertAfter, GW_HWNDPREV);
    if (!insertAfter || (::GetWindowLongPtrW(insertAfter, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0)
        insertAfter = HWND_NOTOPMOST;
    ::SetWindowPos(m_hwnd, insertAfter, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void PinTranslateTip::present(int alpha)
{
    if (!m_hwnd || !m_dc)
        return;
    m_alpha = std::clamp(alpha, 0, 255);
    POINT to {m_windowRect.x(), m_windowRect.y()};
    SIZE size {m_windowRect.width(), m_windowRect.height()};
    POINT from {0, 0};
    BLENDFUNCTION blend {AC_SRC_OVER, 0, static_cast<BYTE>(m_alpha), AC_SRC_ALPHA};
    ::UpdateLayeredWindow(m_hwnd, nullptr, &to, &size, m_dc, &from, 0, &blend, ULW_ALPHA);
}

void PinTranslateTip::hide()
{
    m_body = {};
    m_alpha = 0;
    if (m_hwnd && ::IsWindowVisible(m_hwnd))
        ::ShowWindow(m_hwnd, SW_HIDE);
    releaseSurface(); // free DIB memory immediately while hidden
}

bool PinTranslateTip::visible() const
{
    return m_hwnd && ::IsWindowVisible(m_hwnd);
}

LRESULT CALLBACK PinTranslateTip::proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_MOUSEACTIVATE)
        return MA_NOACTIVATE;
    if (message == WM_NCHITTEST)
        return HTTRANSPARENT;
    if (message == WM_NCDESTROY) {
        if (auto* self = reinterpret_cast<PinTranslateTip*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA))) {
            ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            self->m_hwnd = nullptr;
            self->m_owner = nullptr;
            self->m_body = {};
            self->m_alpha = 0;
        }
    }
    return ::DefWindowProcW(hwnd, message, wParam, lParam);
}

} // namespace ws::capture
