#pragma once

#include <QColor>
#include <QCoreApplication>
#include <QImage>
#include <QPoint>
#include <QRect>
#include <QSize>
#include <QString>

#include <windows.h>

#include <functional>
#include <vector>

namespace ws::capture {

// Theme colours for the translation floating bar and hover comparison card.
struct TranslateChromeLook {
    bool dark = false;
    QColor accent {0x0F, 0x6C, 0xBD};
    QColor border; // optional theme edge colour
    qreal radius = 6.0; // logical px (0 for square corners)

    bool operator==(const TranslateChromeLook&) const = default;
};

// Actions fired from the interactive floating bar owned by a translated PinWindow.
enum class TranslateBarAction {
    ShowOriginal,
    ShowTranslation,
    ChooseTarget, // opens target-language popup at the button's screen anchor
    CopyText,
    Compare, // opens 原文和译文 window
    Retry,
    Setup, // opens translate plugin settings / library
};

// Current visual state shown on PinTranslateBar.
struct TranslateBarState {
    enum class Mode { Ready, Busy, Error };
    Mode mode = Mode::Ready;
    bool showingTranslation = true;
    bool hasTranslation = false; // allows toggling 原文/译文 even while partial blocks are still arriving
    QString targetCode; // "" or "auto", "zh", "en", "ja", "ko", "fr", "de", "es", "ru"
    QString statusText; // busy progress ("正在翻译 3/8…") or concise error reason
    QString errorActionLabel; // "设置翻译…" / "安装翻译插件…" / "重试"
    bool errorIsSetup = false;
    bool errorHasSource = true; // false when OCR found no text (no 原文 button to show)

    bool operator==(const TranslateBarState&) const = default;
};

// Localized short label for a target language code ("auto" -> "自动", "zh" -> "中文", ...).
QString translateTargetLabel(const QString& code);

// Lightweight native layered interactive floating toolbar owned by a PinWindow.
// Floats cleanly below (or above) the pin using placePinPill so even tiny pins
// stay unobstructed; zero QQuickWindow overhead and never steals window focus.
class PinTranslateBar {
    Q_DECLARE_TR_FUNCTIONS(ws::capture::PinTranslateBar)
public:
    using ActionCallback = std::function<void(TranslateBarAction action, QPoint screenAnchor)>;
    using HoverCallback = std::function<void(bool hovered)>;

    PinTranslateBar() = default;
    ~PinTranslateBar();
    PinTranslateBar(const PinTranslateBar&) = delete;
    PinTranslateBar& operator=(const PinTranslateBar&) = delete;

    void setCallbacks(ActionCallback onAction, HoverCallback onHover);

    void show(HWND owner, bool topmost, const TranslateBarState& state, const QRect& body, double dpr,
        const TranslateChromeLook& look, int alpha);
    void setAlpha(int alpha);
    void setTopmost(HWND owner, bool topmost);
    void hide();
    void destroy();

    bool visible() const;
    bool hovered() const { return m_hovered; }
    HWND hwnd() const { return m_hwnd; }
    QRect rect() const { return visible() ? m_body : QRect(); } // physical body without shadow

    static QSize barSize(const TranslateBarState& state, double dpr);
    static int shadowMargin(double dpr);
    static QImage picture(const TranslateBarState& state, double dpr, const TranslateChromeLook& look, int hotIndex = -1);

private:
    struct Button {
        TranslateBarAction action;
        QRect rect; // relative to body (physical px)
        QString label;
        bool active = false;
        bool primary = false;
        bool segmentedLeft = false;
        bool segmentedRight = false;
        bool dropdown = false;
        bool dividerBefore = false;
    };

    static std::vector<Button> layoutButtons(const TranslateBarState& state, double dpr, QSize& outBodySize,
        QRect* outStatusRect = nullptr);
    static void paint(QImage& canvas, const TranslateBarState& state, double dpr, const TranslateChromeLook& look,
        int hotIndex, int pressedIndex);
    static LRESULT CALLBACK proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT handle(UINT message, WPARAM wParam, LPARAM lParam);

    bool ensureWindow(HWND owner, bool topmost);
    bool ensureSurface(QSize windowSize);
    void releaseSurface();
    void syncZOrder(HWND owner, bool topmost);
    void repaint();
    void present(int alpha);
    int hitButton(QPoint clientPos) const;

    HWND m_hwnd = nullptr;
    HWND m_owner = nullptr;
    QRect m_body;
    QRect m_windowRect;
    TranslateBarState m_state;
    double m_dpr = 0.0;
    TranslateChromeLook m_look;
    int m_alpha = 0;
    std::vector<Button> m_buttons;
    int m_hot = -1;
    int m_pressed = -1;
    bool m_hovered = false;
    bool m_trackingLeave = false;

    ActionCallback m_onAction;
    HoverCallback m_onHover;

    HDC m_dc = nullptr;
    HBITMAP m_bitmap = nullptr;
    HGDIOBJ m_oldBitmap = nullptr;
    uchar* m_bits = nullptr;
    QSize m_dibSize;
};

// Lightweight native click-through tooltip card shown when hovering a translated
// block on a PinWindow: displays the original source text and full untruncated
// translation cleanly without leaving the image.
class PinTranslateTip {
public:
    PinTranslateTip() = default;
    ~PinTranslateTip();
    PinTranslateTip(const PinTranslateTip&) = delete;
    PinTranslateTip& operator=(const PinTranslateTip&) = delete;

    void show(HWND owner, bool topmost, const QString& original, const QString& translated, const QRect& blockScreenRect,
        const QRect& bounds, const QRect& avoid, double dpr, const TranslateChromeLook& look, int alpha = 255);
    void setTopmost(HWND owner, bool topmost);
    void hide();
    void destroy();

    bool visible() const;
    QRect rect() const { return visible() ? m_body : QRect(); }

    static QSize tipSize(const QString& original, const QString& translated, double dpr, int maxLogicalWidth = 340);
    static QImage picture(const QString& original, const QString& translated, double dpr, const TranslateChromeLook& look,
        int maxLogicalWidth = 340);

private:
    static int shadowMargin(double dpr);
    static void paint(QImage& canvas, const QString& original, const QString& translated, double dpr,
        const TranslateChromeLook& look);
    static LRESULT CALLBACK proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

    bool ensureWindow(HWND owner, bool topmost);
    bool ensureSurface(QSize windowSize);
    void releaseSurface();
    void syncZOrder(HWND owner, bool topmost);
    void present(int alpha);

    HWND m_hwnd = nullptr;
    HWND m_owner = nullptr;
    QRect m_body;
    QRect m_windowRect;
    QString m_original;
    QString m_translated;
    double m_dpr = 0.0;
    TranslateChromeLook m_look;
    int m_alpha = 0;

    HDC m_dc = nullptr;
    HBITMAP m_bitmap = nullptr;
    HGDIOBJ m_oldBitmap = nullptr;
    uchar* m_bits = nullptr;
    QSize m_dibSize;
};

} // namespace ws::capture
