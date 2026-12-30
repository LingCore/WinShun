#pragma once

#include "FrameReveal.h"

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QQuickWindow>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

#include <chrono>

namespace ws {

// A popup window (a menu, a tip) is seen only once it has drawn a frame for
// this showing: shown cloaked (DWM keeps it off the screen) and revealed with
// that frame. Never white, as a window drawing for the first time is while it
// sets up its graphics device (a second or more on some PCs, with the whole
// menu blank meanwhile); nor as it looked when last hidden (another row's
// entries, at another size) for the frame before the new one.
//
// prewarm() draws it once ahead, unseen, then hides it again: the first time
// it is shown is then as quick as any other.
class PopupReveal : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QQuickWindow* window READ window WRITE setWindow NOTIFY windowChanged FINAL)
    Q_PROPERTY(bool prewarming READ prewarming NOTIFY prewarmingChanged FINAL)

public:
    explicit PopupReveal(QObject* parent = nullptr);
    ~PopupReveal() override;

    QQuickWindow* window() const { return m_window; }
    void setWindow(QQuickWindow* window);
    bool prewarming() const { return m_prewarming; }
    // How long a frame is waited for before the window is seen all the same.
    void setWait(std::chrono::milliseconds wait);
    void setReleaseDelay(std::chrono::milliseconds delay) { m_idleRelease.setInterval(delay); }

    // Shown, seen with its first frame. Already up, simply shown where it is.
    Q_INVOKABLE void show();
    // Shown unseen, without taking the focus, until its first frame is drawn,
    // then hidden. Nothing when it is up.
    Q_INVOKABLE void prewarm();

signals:
    void windowChanged();
    void prewarmingChanged();

private:
    void begin();
    void revealed();
    void uncloak();
    void setPrewarming(bool on);

    QPointer<QQuickWindow> m_window;
    FrameReveal m_reveal;
    QTimer m_idleTrim;
    QTimer m_idleRelease;
    std::chrono::milliseconds m_wait;
    QElapsedTimer m_shown; // since this showing (or drawing ahead) began
    bool m_firstFrame = false; // it sets up its graphics for it
    bool m_cloaked = false;
    bool m_prewarming = false;
};

} // namespace ws
