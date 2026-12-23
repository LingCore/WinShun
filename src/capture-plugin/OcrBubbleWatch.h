#pragma once

#include <QObject>
#include <QTimer>

#include <windows.h>

namespace ws::captureplugin {

// Watches for clicks outside an unpinned, non-activating OcrBubble or a
// foreground window switch, and asks to dismiss it immediately (#531).
// Uses an out-of-context WinEvent hook plus a lightweight poll timer ONLY
// while the unpinned card is visible — zero global low-level mouse hooks and
// zero background work when hidden or pinned.
class OcrBubbleWatch : public QObject {
    Q_OBJECT

public:
    explicit OcrBubbleWatch(QObject* parent = nullptr);
    ~OcrBubbleWatch() override;

    void start(HWND bubble);
    void stop();
    bool active() const { return m_active; }

    // Pure decision rules exposed for unit testing.
    static bool shouldDismissOnClick(bool wasDown, bool nowDown, bool insideBubble) noexcept
    {
        return !wasDown && nowDown && !insideBubble;
    }
    static bool shouldDismissOnForeground(HWND bubble, HWND initialForeground, HWND currentForeground) noexcept
    {
        return initialForeground != nullptr && currentForeground != nullptr
            && currentForeground != bubble && currentForeground != initialForeground;
    }

signals:
    void outsideActivated();

private:
    static void CALLBACK foregroundProc(HWINEVENTHOOK, DWORD, HWND hwnd, LONG, LONG, DWORD, DWORD);
    static bool anyMouseButtonDown() noexcept;
    void checkPoll();
    void handleForeground(HWND hwnd);
    void triggerDismiss();

    static inline OcrBubbleWatch* s_active = nullptr;

    HWND m_bubble = nullptr;
    HWND m_initialForeground = nullptr;
    HWINEVENTHOOK m_winEvent = nullptr;
    QTimer m_poll;
    bool m_active = false;
    bool m_wasDown = false;
};

} // namespace ws::captureplugin
