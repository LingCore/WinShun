#pragma once

#include <QAbstractNativeEventFilter>
#include <QObject>
#include <QPointer>
#include <QWindow>
#include <QtQml/qqmlregistration.h>

namespace ws {

namespace openingkeys {

// Whether a window message means its user began to type: a key newly pressed
// (not the repeat of one held since before). `vk` is the key itself, also when an input method took it
// (OpeningKeys reads it from the scan code); `held`, the modifiers down
// besides it. Not typing: `trigger` (Qt::Key_Control, Key_Alt or Key_Shift;
// 0 for none) pressed by itself, which is the tap that asks for the letters.
bool typing(unsigned message, unsigned vk, bool repeat, int trigger, Qt::KeyboardModifiers held) noexcept;

} // namespace openingkeys

// The keys a window of Win顺's gets while it waits to open with its letters
// (NumberHints, 自动直达延迟; PR #541). Qt tells of no key an input method
// takes (VK_PROCESSKEY is dropped), and of a composition only once it has
// text to show in the box, which an input method that draws its own never
// sends: the letters came over the candidates and the box went read-only.
// So the window's own messages are watched, on the GUI thread, while
// `active`: typed() for each key message that openingkeys::typing tells. (Qt
// hands a filter the key messages as its event loop takes them from the
// queue, where the keyboard's are posted. WM_IME_STARTCOMPOSITION is sent to
// the window instead and reaches no filter of the application: the key
// before it is what tells, and a composition begun without a key, by a click
// or by voice, ends the wait as a click or as text in the box does.) Nothing is
// taken from the window, and nothing is seen while the keys are routed to it
// from another program (those come as Qt's key events).
class OpeningKeys : public QObject, public QAbstractNativeEventFilter {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QWindow* window READ window WRITE setWindow NOTIFY windowChanged FINAL)
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged FINAL)
    Q_PROPERTY(int trigger READ trigger WRITE setTrigger NOTIFY triggerChanged FINAL)

public:
    explicit OpeningKeys(QObject* parent = nullptr);
    ~OpeningKeys() override;

    QWindow* window() const { return m_window; }
    void setWindow(QWindow* window);
    bool active() const { return m_active; }
    void setActive(bool active);
    int trigger() const { return m_trigger; }
    void setTrigger(int trigger);

    bool nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) override;

signals:
    void windowChanged();
    void activeChanged();
    void triggerChanged();
    void typed();

private:
    QPointer<QWindow> m_window;
    bool m_active = false;
    int m_trigger = 0;
};

} // namespace ws
