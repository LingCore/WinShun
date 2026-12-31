#pragma once

#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QQuickWindow>
#include <QTimer>

#include <atomic>
#include <chrono>
#include <functional>

#include <windows.h>

namespace ws {

// The passive bar waits for a painted frame before appearing.
// Kept apart from searching so the native visibility can be tested.
class DialogBarVisibility : public QObject {
public:
    void setWindow(QQuickWindow* window);
    void setOnRevealed(std::function<void(qint64 ms, bool timedOut)> onRevealed) { m_onRevealed = std::move(onRevealed); }
    // On top by `dialog` (win::followDialog). elevated: of higher integrity than ours.
    void show(HWND dialog = nullptr, bool elevated = false);
    void hide();
    bool isRevealed() const;
    QJsonObject openingState() const;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void reveal(quint64 generation, bool timedOut);
    void cancel();

    QPointer<QQuickWindow> m_window;
    std::atomic<quint64> m_pending {0}; // cleared only on the GUI thread, after revealing
    std::atomic<quint64> m_synchronized {0}; // the opening this frame was painted for
    quint64 m_generation = 0;
    std::chrono::steady_clock::time_point m_shownAt {};
    std::function<void(qint64 ms, bool timedOut)> m_onRevealed;
    QTimer m_timeout;
};

} // namespace ws
