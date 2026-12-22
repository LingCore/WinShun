// Part of --preview-capture-settings: Win+Shift+S (GitHub #820), each thing its shortcut's
// row says, at the window's narrowest (win-shift-s-*.png); the button asks Win顺, and giving
// back takes the key off the row. The window is left at its narrowest.
#include "CapturePreview.h"
#include "CaptureSettings.h"

#include <QQuickItem>
#include <QQuickWindow>

using namespace Qt::StringLiterals;

namespace ws::captureplugin::preview {

bool checkWinShiftS(QQuickWindow* window, CaptureSettings& editor, const std::function<void()>& settle,
    const std::function<bool(const QString& name)>& save)
{
    bool ok = true;
    QString asked;
    const auto listening = QObject::connect(&editor, &CaptureSettings::winShiftSAsked, &editor, [&](const QString& action) { asked = action; });
    const auto shownButton = [&]() -> QQuickItem* {
        for (QQuickItem* button : window->findChildren<QQuickItem*>(u"captureWinShiftSButton"_s))
            if (button->isVisible())
                return button;
        return nullptr;
    };
    CaptureSettings::Problems taken;
    taken.hotkey = u"被占用"_s;
    editor.setCaptureHotkey(u"Win+Shift+S"_s);
    window->resize(window->minimumWidth(), 640);
    for (const QString& state : {u"windows"_s, u"failed"_s, u"busy"_s, u"waiting"_s, u"lent"_s, u"taken"_s}) {
        const bool held = state == u"lent" || state == u"taken";
        editor.setProblems(held ? CaptureSettings::Problems() : taken);
        editor.setWinShiftS(state);
        settle();
        QQuickItem* button = shownButton();
        asked.clear();
        bool right = (button != nullptr) == (state != u"busy" && state != u"taken");
        if (button && state != u"lent") {
            QMetaObject::invokeMethod(button, "clicked");
            right = right && asked == u"take";
        }
        right = save(u"win-shift-s-%1.png"_s.arg(state)) && right;
        note(u"winShiftS %1: %2"_s.arg(state, right ? u"ok"_s : u"WRONG"_s));
        ok = ok && right;
    }
    editor.setWinShiftS(u"lent"_s);
    settle();
    if (QQuickItem* button = shownButton())
        QMetaObject::invokeMethod(button, "clicked");
    settle();
    const bool back = asked == u"give_back" && editor.captureHotkey().isEmpty() && shownButton(); // "unused" now
    note(u"winShiftS given back: %1"_s.arg(back ? u"ok"_s : u"WRONG"_s));
    ok = ok && back;
    editor.setWinShiftS({});
    QObject::disconnect(listening);
    return ok;
}

} // namespace ws::captureplugin::preview
