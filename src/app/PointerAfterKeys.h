#pragma once

#include <QObject>
#include <QPoint>
#include <QVariant>
#include <QtQml/qqmlregistration.h>

#include <functional>

namespace ws {

// Which row the keys for a row are for (Enter and its kin, Ctrl+C, the menu
// keys, the preview's): the one under the pointer when the mouse moved after
// the keyboard last did, else the keyboard's. The search window, the
// clipboard and the dialog bar keep one each (takePointerRow in Main.qml and
// ClipboardPage.qml, takeTargetRow in DialogBarWindow.qml); the arrows,
// typing, each opening and a list replaced under a pointer that stayed where
// it was call keysMoved.
class PointerAfterKeys : public QObject {
    Q_OBJECT
    QML_ELEMENT

public:
    explicit PointerAfterKeys(QObject* parent = nullptr);

    // From here the pointer has to move again to be the keys' row.
    Q_INVOKABLE void keysMoved();
    // The pointer (global, logical) when it went further than the system's
    // drag distance since keysMoved: a hand on a mouse never holds it quite
    // still. Undefined when it did not.
    Q_INVOKABLE QVariant moved() const;

    // A probe's pointer in place of QCursor::pos; empty: the real one again.
    static void setSource(std::function<QPoint()> source);

signals:
    // keysMoved was called: whatever followed the pointer's row goes back to
    // the keyboard's (the file framed in Explorer, Launcher::pointRow).
    void keysTookOver();

private:
    QPoint m_atKeys;
};

} // namespace ws
