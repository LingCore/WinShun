#include "Settings.h"
#include "platform/IniStore.h"
#include "OpeningKeys.h"
#include "platform/NumberKeys.h"

#include <QGuiApplication>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QQmlComponent>
#include <QQmlEngine>
#include <qqml.h>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

#include <functional>
#include <tuple>

using namespace Qt::StringLiterals;

// The file as written: Settings::save() writes it on ini::write()'s thread.
QString settled(const QString& file)
{
    ws::ini::flush(std::chrono::seconds(10));
    return file;
}

class NumberHintsTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // NumberHints.qml is loaded from the source folder: its C++ part by hand.
        qmlRegisterType<ws::OpeningKeys>("WinShun", 1, 0, "OpeningKeys");
        const QUrl qmlDir = QUrl::fromLocalFile(QStringLiteral(WINSHUN_TEST_SOURCE) + u"/../src/app/qml/"_s);
        qmlRegisterSingletonType(qmlDir.resolved(QUrl(u"SearchKeys.qml"_s)), "WinShun", 1, 0, "SearchKeys");
    }

    void fileSizeSettings()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        QCOMPARE(ws::Settings::defaults().showFileSize, false);
        settings.load();
        QCOMPARE(settings.showFileSize, false);
        for (const bool enabled : {true, false}) {
            settings.showFileSize = enabled;
            settings.showModified = !enabled; // independent preferences survive a reload
            settings.save();
            ws::Settings read;
            read.load();
            QCOMPARE(read.showFileSize, enabled);
            QCOMPARE(read.showModified, !enabled);
        }
        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        ini.remove(u"Results/ShowFileSize"_s);
        ini.sync();
        settings.load();
        QCOMPARE(settings.showFileSize, false);
    }

    void favoriteFolderTabSettings()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        QCOMPARE(ws::Settings::defaults().tabEntersFavoriteFolder, false);
        settings.load();
        QCOMPARE(settings.tabEntersFavoriteFolder, false);
        for (const bool enabled : {true, false}) {
            settings.tabEntersFavoriteFolder = enabled;
            settings.save();
            ws::Settings read;
            read.load();
            QCOMPARE(read.tabEntersFavoriteFolder, enabled);
        }
        // An upgraded profile without this preference gets the consistent default.
        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        ini.remove(u"Results/TabEntersFavoriteFolder"_s);
        ini.sync();
        settings.load();
        QCOMPARE(settings.tabEntersFavoriteFolder, false);
    }

    void globalQuickPasteSettings()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.clipboardQuickPaste, u"off"_s);
        for (const QString mode : {u"ctrl"_s, u"alt"_s, u"off"_s}) {
            settings.clipboardQuickPaste = mode;
            settings.save();
            ws::Settings read;
            read.load();
            QCOMPARE(read.clipboardQuickPaste, mode);
            QCOMPARE(read.clipboardNumberKeys, u"alt"_s); // panel shortcut stays independent
        }
        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        ini.setValue(u"Clipboard/QuickPaste"_s, u" CTRL "_s);
        ini.sync();
        settings.load();
        QCOMPARE(settings.clipboardQuickPaste, u"ctrl"_s);
        ini.setValue(u"Clipboard/QuickPaste"_s, u"invalid"_s);
        ini.sync();
        settings.load();
        QCOMPARE(settings.clipboardQuickPaste, u"off"_s);
    }

    // 字母直达 (GitHub #175): the key tapped by itself turns the letters on and
    // off; a hold, a chord, a tap while it is off or while nobody listens do not.
    void letterTap()
    {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import WinShun
            import "../src/app/qml"
            Item {
                width: 200; height: 60
                property alias hints: hints
                property alias field: field
                property alias reader: reader
                NumberHints { id: hints; listening: true; key: Qt.Key_Control; mode: "always" }
                Item {
                    id: reader
                    property int offset: -2
                    Keys.onPressed: event => offset = hints.offsetOf(event)
                }
                TextInput {
                    id: field
                    anchors.fill: parent
                    focus: true
                    readOnly: hints.jumping
                    Keys.onPressed: event => hints.press(event)
                    Keys.onReleased: event => hints.release(event)
                }
            }
        )", QUrl::fromLocalFile(QStringLiteral(WINSHUN_TEST_SOURCE) + u"/hints.qml"_s));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        QQuickWindow window;
        qobject_cast<QQuickItem*>(root.get())->setParentItem(window.contentItem());
        auto* hints = root->property("hints").value<QObject*>();
        auto* field = root->property("field").value<QObject*>();
        const auto send = [&](QEvent::Type type, int code, Qt::KeyboardModifiers modifiers = Qt::ControlModifier, bool repeat = false) {
            QKeyEvent event(type, code, modifiers, {}, repeat);
            QCoreApplication::sendEvent(field, &event); // Qt events only
        };
        const auto tap = [&](int waitMs = 30) {
            send(QEvent::KeyPress, Qt::Key_Control);
            QTest::qWait(waitMs);
            send(QEvent::KeyRelease, Qt::Key_Control, Qt::NoModifier);
        };
        const auto jumping = [&] { return hints->property("jumping").toBool(); };
        const auto letter = [&](int offset) {
            QString out;
            QMetaObject::invokeMethod(hints, "letterOf", Q_RETURN_ARG(QString, out), Q_ARG(int, offset));
            return out;
        };
        // A real key event, with Qt's key and the key's place (its scan code; 0: a key made up in Qt).
        const auto offset = [&](int key, quint32 scanCode = 0, Qt::KeyboardModifiers modifiers = {}) {
            auto* reader = root->property("reader").value<QObject*>();
            reader->setProperty("offset", -2);
            QKeyEvent event(QEvent::KeyPress, key, modifiers, scanCode, 0, 0);
            QCoreApplication::sendEvent(reader, &event);
            return reader->property("offset").toInt();
        };
        // Off (the default): a tap is nothing.
        tap();
        QVERIFY(!jumping());
        QVERIFY(hints->property("shown").toBool());
        hints->setProperty("jumpEnabled", true);
        QCOMPARE(letter(0), QString()); // no letters until the tap
        tap();
        QVERIFY(jumping());
        QVERIFY(!hints->property("shown").toBool()); // the letters are in the numbers' place
        QVERIFY(field->property("readOnly").toBool()); // no input method takes the letters
        // The home row first; 26 rows, each key its own row.
        QCOMPARE(letter(0), u"A"_s);
        QCOMPARE(letter(1), u"S"_s);
        QCOMPARE(letter(9), u"Q"_s);
        QCOMPARE(letter(25), u"M"_s);
        QCOMPARE(letter(26), QString());
        QCOMPARE(letter(-1), QString());
        QCOMPARE(offset(Qt::Key_A), 0);
        QCOMPARE(offset(Qt::Key_F), 3);
        QCOMPARE(offset(Qt::Key_M), 25);
        QCOMPARE(offset(Qt::Key_1), -1);
        QCOMPARE(offset(Qt::Key_Escape), -1);
        QSet<int> rows;
        for (int key = Qt::Key_A; key <= Qt::Key_Z; ++key)
            rows.insert(offset(key));
        QCOMPARE(rows.size(), 26);
        // The tap again: off.
        tap();
        QVERIFY(!jumping());
        QVERIFY(hints->property("shown").toBool());
        // Held longer than a tap: not one.
        tap(450);
        QVERIFY(!jumping());
        // A chord (Ctrl+C), or another modifier with it: not a tap.
        send(QEvent::KeyPress, Qt::Key_Control);
        send(QEvent::KeyPress, Qt::Key_C);
        send(QEvent::KeyRelease, Qt::Key_C);
        send(QEvent::KeyRelease, Qt::Key_Control, Qt::NoModifier);
        QVERIFY(!jumping());
        send(QEvent::KeyPress, Qt::Key_Control, Qt::ControlModifier | Qt::ShiftModifier);
        send(QEvent::KeyRelease, Qt::Key_Control, Qt::ShiftModifier);
        QVERIFY(!jumping());
        // A release whose press was not seen here (the second of a double tap that opened the window): not one.
        send(QEvent::KeyRelease, Qt::Key_Control, Qt::NoModifier);
        QVERIFY(!jumping());
        // Auto-repeat of a held key does not arm it again.
        send(QEvent::KeyPress, Qt::Key_Control);
        QTest::qWait(400);
        send(QEvent::KeyPress, Qt::Key_Control, Qt::ControlModifier, true);
        send(QEvent::KeyRelease, Qt::Key_Control, Qt::NoModifier);
        QVERIFY(!jumping());
        // On, then nobody listens (the window hidden, a menu open): off, and a tap then is nothing.
        tap();
        QVERIFY(jumping());
        hints->setProperty("listening", false);
        QVERIFY(!jumping());
        tap();
        QVERIFY(!jumping());
        hints->setProperty("listening", true);
        // The setting turned off while they show: gone.
        tap();
        QVERIFY(jumping());
        hints->setProperty("jumpEnabled", false);
        QVERIFY(!jumping());
        // No number keys at all: Ctrl is the key.
        hints->setProperty("key", -1);
        hints->setProperty("jumpEnabled", true);
        tap();
        QVERIFY(jumping());
        // With Alt as the number key, Alt is.
        hints->setProperty("key", int(Qt::Key_Alt));
        QVERIFY(!jumping());
        tap();
        QVERIFY(!jumping());
        send(QEvent::KeyPress, Qt::Key_Alt, Qt::AltModifier);
        send(QEvent::KeyRelease, Qt::Key_Alt, Qt::NoModifier);
        QVERIFY(jumping());

        // GitHub #357: the key chosen, whatever the number keys use.
        hints->setProperty("trigger", u"shift"_s);
        QVERIFY(!jumping());
        send(QEvent::KeyPress, Qt::Key_Alt, Qt::AltModifier);
        send(QEvent::KeyRelease, Qt::Key_Alt, Qt::NoModifier);
        QVERIFY(!jumping()); // Alt is no longer it
        send(QEvent::KeyPress, Qt::Key_Shift, Qt::ShiftModifier);
        send(QEvent::KeyRelease, Qt::Key_Shift, Qt::NoModifier);
        QVERIFY(jumping());
        send(QEvent::KeyPress, Qt::Key_Shift, Qt::ShiftModifier);
        send(QEvent::KeyRelease, Qt::Key_Shift, Qt::NoModifier);
        QVERIFY(!jumping());
        hints->setProperty("trigger", u"ctrl"_s);
        tap();
        QVERIFY(jumping());
        // The letters chosen, digits among them, in their order; a digit by its
        // place on the keyboard: Shift+1 ("!") and the number pad's 1 are 1.
        hints->setProperty("letters", u"QWERT12"_s);
        QVERIFY(!jumping()); // other letters: those shown are gone
        tap();
        QCOMPARE(letter(0), u"Q"_s);
        QCOMPARE(letter(5), u"1"_s);
        QCOMPARE(letter(7), QString());
        QCOMPARE(offset(Qt::Key_Q, 0x10), 0);
        QCOMPARE(offset(Qt::Key_Q, 0x10, Qt::ShiftModifier), 0);
        QCOMPARE(offset(Qt::Key_1, 0x02), 5);
        QCOMPARE(offset(Qt::Key_Exclam, 0x02, Qt::ShiftModifier), 5);
        QCOMPARE(offset(Qt::Key_1, 0x4F, Qt::KeypadModifier), 5);
        QCOMPARE(offset(Qt::Key_2), 6); // no place: Qt's
        QCOMPARE(offset(Qt::Key_A, 0x1E), -1); // not one of them
        QCOMPARE(offset(Qt::Key_Minus, 0x0C), -1); // beside the digits
        QCOMPARE(offset(Qt::Key_Escape, 0x01), -1);
        // Shift+letter picks a row: the letters go to its buttons; the tap leaves.
        QMetaObject::invokeMethod(hints, "pick");
        QVERIFY(!jumping());
        QVERIFY(hints->property("picking").toBool());
        QVERIFY(!hints->property("shown").toBool());
        QCOMPARE(letter(0), QString()); // none on the rows
        tap();
        QVERIFY(!hints->property("picking").toBool());
        QVERIFY(!jumping()); // out, not back to the rows' letters
        QMetaObject::invokeMethod(hints, "pick");
        hints->setProperty("listening", false);
        QVERIFY(!hints->property("picking").toBool());
    }

    // When number keys are off and 字母直达 is on, `mode` ("always" | "held" | "off")
    // controls passive letter preview while typing; tapping the jump key still arms
    // jumping (high-contrast keycaps, search input read-only) so typing vs jump mode
    // stays unmistakable.
    void letterPreviewWhenNumberKeysOff()
    {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import WinShun
            import "../src/app/qml"
            Item {
                width: 200; height: 60
                property alias hints: hints
                property alias field: field
                NumberHints {
                    id: hints
                    listening: true
                    key: -1
                    mode: "always"
                    jumpEnabled: true
                }
                TextInput {
                    id: field
                    anchors.fill: parent
                    focus: true
                    readOnly: hints.jumping
                    Keys.onPressed: event => hints.press(event)
                    Keys.onReleased: event => hints.release(event)
                }
            }
        )", QUrl::fromLocalFile(QStringLiteral(WINSHUN_TEST_SOURCE) + u"/hints-preview.qml"_s));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        QQuickWindow window;
        qobject_cast<QQuickItem*>(root.get())->setParentItem(window.contentItem());
        auto* hints = root->property("hints").value<QObject*>();
        auto* field = root->property("field").value<QObject*>();
        const auto send = [&](QEvent::Type type, int code, Qt::KeyboardModifiers modifiers) {
            QKeyEvent event(type, code, modifiers);
            QCoreApplication::sendEvent(field, &event);
        };
        const auto tap = [&](int code, Qt::KeyboardModifiers mod, int waitMs = 30) {
            send(QEvent::KeyPress, code, mod);
            QTest::qWait(waitMs);
            send(QEvent::KeyRelease, code, Qt::NoModifier);
        };
        const auto letter = [&](int offset) {
            QString out;
            QMetaObject::invokeMethod(hints, "letterOf", Q_RETURN_ARG(QString, out), Q_ARG(int, offset));
            return out;
        };

        // 1. "always" mode with number keys off: passive preview active, input still editable.
        QVERIFY(hints->property("shown").toBool());
        QVERIFY(hints->property("letterPreview").toBool());
        QVERIFY(hints->property("lettersShown").toBool());
        QVERIFY(!hints->property("jumping").toBool());
        QVERIFY(!field->property("readOnly").toBool());
        QCOMPARE(hints->property("jumpKeyName").toString(), u"Ctrl"_s);
        QCOMPARE(letter(0), u"A"_s);
        QCOMPARE(letter(1), u"S"_s);
        QCOMPARE(letter(9), u"Q"_s);

        // Tap Ctrl: arms jumping (read-only) while keeping hintOpacity warm (no blink on cancel).
        tap(Qt::Key_Control, Qt::ControlModifier);
        QVERIFY(hints->property("jumping").toBool());
        QVERIFY(!hints->property("shown").toBool());
        QVERIFY(!hints->property("letterPreview").toBool());
        QVERIFY(hints->property("lettersShown").toBool());
        QVERIFY(field->property("readOnly").toBool());
        QCOMPARE(hints->property("hintOpacity").toReal(), 1.0);
        QCOMPARE(letter(0), u"A"_s);

        // Tap Ctrl again: cancels back to passive preview with zero blink.
        tap(Qt::Key_Control, Qt::ControlModifier);
        QVERIFY(!hints->property("jumping").toBool());
        QVERIFY(hints->property("shown").toBool());
        QVERIFY(hints->property("letterPreview").toBool());
        QVERIFY(!field->property("readOnly").toBool());
        QCOMPARE(hints->property("hintOpacity").toReal(), 1.0);
        QCOMPARE(letter(0), u"A"_s);

        // Picking action buttons clears row letters immediately; leaving restores passive preview.
        QMetaObject::invokeMethod(hints, "pick");
        QVERIFY(hints->property("picking").toBool());
        QVERIFY(!hints->property("lettersShown").toBool());
        QCOMPARE(letter(0), QString());
        QMetaObject::invokeMethod(hints, "leave");
        QVERIFY(hints->property("letterPreview").toBool());
        QCOMPARE(letter(0), u"A"_s);

        // 2. "held" mode with number keys off (including Shift trigger): silent at rest,
        // holding >=180 ms previews letters, holding >350 ms releases cleanly without arming,
        // typing a Shift+A chord cancels the hold without flashing, quick tap arms.
        hints->setProperty("mode", u"held"_s);
        QTRY_COMPARE_WITH_TIMEOUT(hints->property("hintOpacity").toReal(), 0.0, 200);
        QVERIFY(!hints->property("letterPreview").toBool());
        QCOMPARE(letter(0), QString());

        hints->setProperty("trigger", u"shift"_s);
        QCOMPARE(hints->property("jumpKeyName").toString(), u"Shift"_s);
        send(QEvent::KeyPress, Qt::Key_Shift, Qt::ShiftModifier);
        send(QEvent::KeyPress, Qt::Key_A, Qt::ShiftModifier);
        QTest::qWait(220);
        QVERIFY(!hints->property("letterPreview").toBool()); // typing Shift+A never flashes preview
        send(QEvent::KeyRelease, Qt::Key_A, Qt::ShiftModifier);
        send(QEvent::KeyRelease, Qt::Key_Shift, Qt::NoModifier);
        QVERIFY(!hints->property("jumping").toBool());

        send(QEvent::KeyPress, Qt::Key_Shift, Qt::ShiftModifier);
        QTest::qWait(220);
        QVERIFY(hints->property("shown").toBool());
        QVERIFY(hints->property("letterPreview").toBool());
        QCOMPARE(letter(0), u"A"_s);
        QTest::qWait(200); // total hold > 350 ms: not a tap
        send(QEvent::KeyRelease, Qt::Key_Shift, Qt::NoModifier);
        QVERIFY(!hints->property("jumping").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(hints->property("hintOpacity").toReal(), 0.0, 200);
        QVERIFY(!hints->property("letterPreview").toBool());
        QCOMPARE(letter(0), QString());

        tap(Qt::Key_Shift, Qt::ShiftModifier);
        QVERIFY(hints->property("jumping").toBool());
        QCOMPARE(letter(0), u"A"_s);
        QMetaObject::invokeMethod(hints, "leave");
        QVERIFY(!hints->property("lettersShown").toBool());
        QCOMPARE(letter(0), QString());

        // 3. "off" mode with number keys off: no passive preview even when held, tap still arms.
        hints->setProperty("trigger", u"auto"_s);
        hints->setProperty("mode", u"off"_s);
        send(QEvent::KeyPress, Qt::Key_Control, Qt::ControlModifier);
        QTest::qWait(220);
        QVERIFY(!hints->property("letterPreview").toBool());
        QCOMPARE(letter(0), QString());
        QTest::qWait(200);
        send(QEvent::KeyRelease, Qt::Key_Control, Qt::NoModifier);
        QVERIFY(!hints->property("jumping").toBool());
        tap(Qt::Key_Control, Qt::ControlModifier);
        QVERIFY(hints->property("jumping").toBool());
        QCOMPARE(letter(0), u"A"_s);
        QMetaObject::invokeMethod(hints, "leave");
        QVERIFY(!hints->property("lettersShown").toBool());
        QCOMPARE(letter(0), QString());

        // 4. Number keys enabled again: numbers keep priority at rest (no passive letters).
        hints->setProperty("mode", u"always"_s);
        hints->setProperty("key", int(Qt::Key_Control));
        QVERIFY(hints->property("shown").toBool());
        QVERIFY(!hints->property("letterPreview").toBool());
        QCOMPARE(letter(0), QString());
        tap(Qt::Key_Control, Qt::ControlModifier);
        QVERIFY(hints->property("jumping").toBool());
        QCOMPARE(letter(0), u"A"_s);
    }

    // 打开即直达 (GitHub #494, #508): opened() brings the letters once the panel
    // takes keys with rows to put them on; words typed first, a list without
    // letters, the setting off or the keys gone before the rows came: not.
    // The panels' own wiring is tst_letterjumpopen's.
    void letterJumpOnOpen()
    {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import WinShun
            import "../src/app/qml"
            Item {
                width: 200; height: 60
                property alias hints: hints
                property alias field: field
                NumberHints { id: hints; key: Qt.Key_Control; jumpEnabled: true; startOnOpen: true }
                TextInput {
                    id: field
                    anchors.fill: parent
                    focus: true
                    Keys.onPressed: event => hints.press(event)
                    Keys.onReleased: event => hints.release(event)
                }
            }
        )", QUrl::fromLocalFile(QStringLiteral(WINSHUN_TEST_SOURCE) + u"/hints-open.qml"_s));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        QQuickWindow window;
        qobject_cast<QQuickItem*>(root.get())->setParentItem(window.contentItem());
        auto* hints = root->property("hints").value<QObject*>();
        auto* field = root->property("field").value<QObject*>();
        const auto send = [&](QEvent::Type type, int code, Qt::KeyboardModifiers modifiers = {}) {
            QKeyEvent event(type, code, modifiers);
            QCoreApplication::sendEvent(field, &event);
        };
        const auto tap = [&] {
            send(QEvent::KeyPress, Qt::Key_Control, Qt::ControlModifier);
            send(QEvent::KeyRelease, Qt::Key_Control);
        };
        const auto set = [&](const char* name, bool value) { hints->setProperty(name, value); };
        const auto is = [&](const char* name) { return hints->property(name).toBool(); };
        const auto open = [&] { return QMetaObject::invokeMethod(hints, "opened"); };

        // Shown before it takes keys (the launcher comes up cloaked, then active).
        QVERIFY(open());
        QVERIFY(!is("jumping"));
        QVERIFY(is("openPending"));
        set("listening", true);
        QVERIFY(is("jumping"));
        QVERIFY(is("jumpedOnOpen")); // Esc closes the panel
        QVERIFY(!is("openPending"));
        // A tap puts them away, and one more brings them back as a tap's: Esc only leaves.
        tap();
        QVERIFY(!is("jumping"));
        QVERIFY(!is("jumpedOnOpen"));
        tap();
        QVERIFY(is("jumping"));
        QVERIFY(!is("jumpedOnOpen"));
        // Keys lost and back (a menu, another window): not again until the next opening.
        set("listening", false);
        QVERIFY(!is("jumping"));
        set("listening", true);
        QVERIFY(!is("jumping"));
        // Opened again while taking keys: at once, whatever the last opening became.
        QVERIFY(open());
        QVERIFY(is("jumping"));
        QVERIFY(is("jumpedOnOpen"));

        // A direct-jump trigger during the wait enters immediately, even before rows arrive.
        set("hasRows", false);
        QVERIFY(open());
        QVERIFY(!is("jumping"));
        QVERIFY(is("openPending"));
        send(QEvent::KeyPress, Qt::Key_Control, Qt::ControlModifier);
        QVERIFY(is("openPending"));
        send(QEvent::KeyRelease, Qt::Key_Control);
        QVERIFY(!is("openPending") && is("jumping"));
        set("hasRows", true);
        QVERIFY(is("jumping"));
        QVERIFY(!is("jumpedOnOpen"));

        // A key typed before they come is a word: the panel opens as ever.
        set("hasRows", false);
        QVERIFY(open());
        send(QEvent::KeyPress, Qt::Key_A);
        send(QEvent::KeyRelease, Qt::Key_A);
        QVERIFY(!is("openPending"));
        set("hasRows", true);
        QVERIFY(!is("jumping"));

        // Words in the box meanwhile (startOnOpen bound to an empty box), even
        // ones an input method put there without a key event.
        set("hasRows", false);
        QVERIFY(open());
        set("startOnOpen", false);
        set("startOnOpen", true);
        set("hasRows", true);
        QVERIFY(!is("jumping"));

        // Gone from the front before the rows came (a click elsewhere): not at the next focus.
        set("hasRows", false);
        QVERIFY(open());
        set("listening", false);
        QVERIFY(!is("openPending"));
        set("listening", true);
        set("hasRows", true);
        QVERIFY(!is("jumping"));
        // ... while the wait for the front itself goes on until it is there.
        set("listening", false);
        set("hasRows", false);
        QVERIFY(open());
        set("listening", true);
        QVERIFY(is("openPending"));
        set("hasRows", true);
        QVERIFY(is("jumping"));

        // A list without letters (the grid, the panel, a group looked for): as ever, also once it has them.
        set("jumpEnabled", false);
        QVERIFY(open());
        QVERIFY(!is("openPending"));
        set("jumpEnabled", true);
        QVERIFY(!is("jumping"));
        set("listening", false);
        set("jumpEnabled", false);
        QVERIFY(open());
        set("listening", true);
        QVERIFY(!is("openPending"));
        set("jumpEnabled", true);
        QVERIFY(!is("jumping"));

        // Off: nothing.
        set("startOnOpen", false);
        QVERIFY(open());
        QVERIFY(!is("jumping"));
        QVERIFY(!is("openPending"));
    }

    void letterJumpOpenDelay()
    {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(
            "import QtQuick\nimport \"../src/app/qml\"\n"
            "Item { width: 200; height: 60; property alias hints: hints; property alias field: field;"
            " NumberHints { id: hints; key: Qt.Key_Control; jumpEnabled: hasRows || openPending; startOnOpen: true }"
            " TextInput { id: field; focus: true; readOnly: hints.jumping;"
            " Keys.onPressed: event => hints.press(event); Keys.onReleased: event => hints.release(event) } }",
            QUrl::fromLocalFile(QStringLiteral(WINSHUN_TEST_SOURCE) + u"/hints-open-delay.qml"_s));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        QQuickWindow window;
        qobject_cast<QQuickItem*>(root.get())->setParentItem(window.contentItem());
        auto* hints = root->property("hints").value<QObject*>();
        auto* field = root->property("field").value<QObject*>();
        QVERIFY(hints && field);
        const auto is = [&](const char* name) { return hints->property(name).toBool(); };
        const auto invoke = [&](const char* name) { return QMetaObject::invokeMethod(hints, name); };
        const auto prepare = [&](int delay, bool listening = true, bool rows = true) {
            QMetaObject::invokeMethod(hints, "closed");
            hints->setProperty("openDelayMs", delay);
            hints->setProperty("listening", listening);
            hints->setProperty("hasRows", rows);
            hints->setProperty("startOnOpen", true);
            hints->setProperty("composing", false);
            return QMetaObject::invokeMethod(hints, "opened");
        };
        const auto send = [&](QEvent::Type type, int key, Qt::KeyboardModifiers modifiers = {}, bool repeat = false) {
            QKeyEvent event(type, key, modifiers, {}, repeat);
            QCoreApplication::sendEvent(field, &event);
        };
        const auto tap = [&] {
            send(QEvent::KeyPress, Qt::Key_Control, Qt::ControlModifier);
            send(QEvent::KeyRelease, Qt::Key_Control);
        };

        // Even a ready, focused panel stays in input mode until it is actually presented.
        QVERIFY(prepare(1000));
        QTest::qWait(100);
        QVERIFY(is("openPending"));
        QVERIFY(!is("jumping") && !is("openDelayElapsed"));
        QElapsedTimer elapsed;
        elapsed.start();
        QVERIFY(invoke("presented"));
        QTest::qWait(100);
        QVERIFY(!is("jumping"));
        QTRY_VERIFY_WITH_TIMEOUT(is("jumping"), 2000);
        QVERIFY(elapsed.elapsed() >= 950);
        QVERIFY(is("jumpedOnOpen"));

        // Neither waiting for focus nor late rows restarts the presentation deadline.
        QVERIFY(prepare(80, false));
        QVERIFY(invoke("presented"));
        QTRY_VERIFY_WITH_TIMEOUT(is("openDelayElapsed"), 1000);
        QVERIFY(!is("jumping"));
        hints->setProperty("listening", true);
        QVERIFY(is("jumping"));
        QVERIFY(prepare(80, true, false));
        QVERIFY(invoke("presented"));
        QTRY_VERIFY_WITH_TIMEOUT(is("openDelayElapsed"), 1000);
        QVERIFY(!is("jumping"));
        hints->setProperty("hasRows", true);
        QVERIFY(is("jumping"));

        // Moving key routing before the native window is revealed does not consume its wait.
        QVERIFY(prepare(80));
        hints->setProperty("listening", false);
        hints->setProperty("listening", true);
        QVERIFY(is("openPending") && !is("openPresented"));
        QVERIFY(invoke("presented"));
        QVERIFY(!is("jumping"));
        QTRY_VERIFY_WITH_TIMEOUT(is("jumping"), 1000);

        // Typing cancels this opening, including after the query is cleared again.
        QVERIFY(prepare(80));
        QVERIFY(invoke("presented"));
        send(QEvent::KeyPress, Qt::Key_A);
        send(QEvent::KeyRelease, Qt::Key_A);
        QVERIFY(!is("openPending"));
        QTest::qWait(150);
        QVERIFY(!is("jumping"));
        hints->setProperty("startOnOpen", false);
        hints->setProperty("startOnOpen", true);
        QTest::qWait(100);
        QVERIFY(!is("jumping"));

        // The valid direct-jump trigger still enters jump mode; other keys cancel.
        QVERIFY(prepare(200));
        QVERIFY(invoke("presented"));
        send(QEvent::KeyPress, Qt::Key_Control, Qt::ControlModifier);
        QVERIFY(is("openPending"));
        send(QEvent::KeyRelease, Qt::Key_Control);
        QVERIFY(is("jumping") && !is("openPending"));
        QVERIFY(prepare(200));
        QVERIFY(invoke("presented"));
        send(QEvent::KeyPress, Qt::Key_Control, Qt::ControlModifier, true);
        QVERIFY(is("openPending")); // held opener repeat is ignored
        send(QEvent::KeyRelease, Qt::Key_Control);
        send(QEvent::KeyPress, Qt::Key_Shift, Qt::ShiftModifier);
        QVERIFY(!is("openPending"));
        QTest::qWait(220);
        QVERIFY(!is("jumping"));

        // IME composition and text inserted without a key event also choose search.
        QVERIFY(prepare(80));
        QVERIFY(invoke("presented"));
        hints->setProperty("composing", true);
        hints->setProperty("composing", false);
        QTest::qWait(150);
        QVERIFY(!is("jumping") && !is("openPending"));
        QVERIFY(prepare(80));
        QVERIFY(invoke("presented"));
        hints->setProperty("startOnOpen", false);
        hints->setProperty("startOnOpen", true);
        QTest::qWait(150);
        QVERIFY(!is("jumping"));

        // A manual tap wins immediately and the old deadline cannot toggle it later.
        QVERIFY(prepare(150));
        QVERIFY(invoke("presented"));
        tap();
        QVERIFY(is("jumping") && !is("jumpedOnOpen"));
        QVERIFY(!is("openPending"));
        tap();
        QTest::qWait(200);
        QVERIFY(!is("jumping"));

        // As in the dialog bar, pending alone can make an unopened list eligible.
        QVERIFY(prepare(150, true, false));
        QVERIFY(invoke("presented"));
        tap();
        QVERIFY(!is("jumping") && !is("openPending"));
        hints->setProperty("hasRows", true);
        QTest::qWait(200);
        QVERIFY(!is("jumping"));

        QVERIFY(prepare(80));
        QVERIFY(invoke("presented"));
        hints->setProperty("listening", false);
        hints->setProperty("listening", true);
        QTest::qWait(150);
        QVERIFY(!is("jumping") && !is("openPending"));
        QVERIFY(prepare(80));
        QVERIFY(invoke("presented"));
        QVERIFY(invoke("closed"));
        QTest::qWait(150);
        QVERIFY(!is("jumping") && !is("openPending"));

        // A fresh showing gets its own wait; a duplicate presentation cannot restart it.
        QVERIFY(prepare(80));
        QVERIFY(!is("openPresented") && !is("openDelayElapsed"));
        QVERIFY(invoke("presented"));
        QTRY_VERIFY_WITH_TIMEOUT(is("jumping"), 1000);
        QVERIFY(invoke("presented"));
        QVERIFY(is("jumping"));
        // Presented again in the middle of the wait (a second reveal of the
        // same opening): the letters still come at the first deadline (about
        // 600 ms), not 600 ms after the second (1000 ms or more).
        QVERIFY(prepare(600));
        QElapsedTimer sincePresented;
        QVERIFY(invoke("presented"));
        sincePresented.start();
        QTest::qWait(400);
        QVERIFY(is("openPending") && !is("jumping"));
        QVERIFY(invoke("presented"));
        QTRY_VERIFY_WITH_TIMEOUT(is("jumping"), 2000);
        QVERIFY2(sincePresented.elapsed() < 900, qPrintable(u"the letters came %1 ms after the first presentation"_s.arg(sincePresented.elapsed())));
        QVERIFY(prepare(0));
        QVERIFY(is("jumping")); // old profiles keep immediate entry without a presentation hook
    }

    void letterJumpSetting()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(!settings.letterJump); // a tap of Ctrl means nothing until asked for
        QVERIFY(!settings.letterJumpLauncherOnOpen);
        QVERIFY(!settings.letterJumpDialogBarOnOpen);
        QVERIFY(!settings.letterJumpClipboardOnOpen);
        settings.letterJump = true;
        settings.letterJumpLauncherOnOpen = true;
        settings.letterJumpDialogBarOnOpen = false;
        settings.letterJumpClipboardOnOpen = true;
        settings.save();
        ws::Settings read;
        read.load();
        QVERIFY(read.letterJump);
        QVERIFY(read.letterJumpLauncherOnOpen);
        QVERIFY(!read.letterJumpDialogBarOnOpen);
        QVERIFY(read.letterJumpClipboardOnOpen);
        QCOMPARE(read.numberHints, u"always"_s);
        QCOMPARE(read.letterJumpKey, u"auto"_s);
        QCOMPARE(read.letterJumpKeys, ws::Settings::defaultJumpKeys());

        // GitHub #357: the key and the letters kept; letters cleaned up.
        QCOMPARE(ws::Settings::normalizedJumpKeys(u"qwe rt!1q2"_s), u"QWERT12"_s);
        QCOMPARE(ws::Settings::normalizedJumpKeys(u"  "_s), ws::Settings::defaultJumpKeys());
        QCOMPARE(ws::Settings::normalizedJumpKeys(u"字母"_s), ws::Settings::defaultJumpKeys());
        read.letterJumpKey = u"shift"_s;
        read.letterJumpKeys = u"QWERTASDFGZXCVB12345"_s;
        read.save();
        ws::Settings again;
        again.load();
        QCOMPARE(again.letterJumpKey, u"shift"_s);
        QCOMPARE(again.letterJumpKeys, u"QWERTASDFGZXCVB12345"_s);
        {
            QSettings raw(settled(ws::Settings::filePath()), QSettings::IniFormat);
            raw.setValue(u"Results/LetterJumpKey"_s, u"win"_s);
            raw.setValue(u"Results/LetterJumpKeys"_s, u"aab3"_s);
        }
        ws::Settings odd;
        odd.load();
        QCOMPARE(odd.letterJumpKey, u"auto"_s);
        QCOMPARE(odd.letterJumpKeys, u"AB3"_s);
        {
            QSettings raw(settled(ws::Settings::filePath()), QSettings::IniFormat);
            raw.remove(u"Results/LetterJumpLauncherOnOpen"_s);
            raw.remove(u"Results/LetterJumpDialogBarOnOpen"_s);
            raw.remove(u"Results/LetterJumpClipboardOnOpen"_s);
            raw.sync();
        }
        ws::Settings oldProfile;
        oldProfile.load();
        QVERIFY(!oldProfile.letterJumpLauncherOnOpen);
        QVERIFY(!oldProfile.letterJumpDialogBarOnOpen);
        QVERIFY(!oldProfile.letterJumpClipboardOnOpen);
    }

    void settings()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.numberHints, u"always"_s);
        for (const QString mode : {u"held"_s, u"always"_s, u"off"_s}) {
            settings.numberHints = mode;
            settings.save();
            ws::Settings read;
            read.load();
            QCOMPARE(read.numberHints, mode);
            QCOMPARE(read.numberKeys, u"ctrl"_s);
            QCOMPARE(read.clipboardNumberKeys, u"alt"_s);
        }
        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        ini.setValue(u"Results/NumberHints"_s, u"invalid"_s);
        ini.sync();
        settings.load();
        QCOMPARE(settings.numberHints, u"always"_s);
        ini.setValue(u"Results/NumberHints"_s, u" ALWAYS "_s);
        ini.sync();
        settings.load();
        QCOMPARE(settings.numberHints, u"always"_s);
    }

    // Off for a new install; an older ini without the key keeps it on (off
    // would clear its index). Written either way, so it holds next time.
    void contentIndexDefault()
    {
        const auto loaded = [](const std::function<void(QSettings&)>& write) {
            QTemporaryDir profile;
            ws::Settings::useProfile(profile.path());
            {
                QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
                write(ini);
            }
            ws::Settings settings;
            settings.load();
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            const QString stored
                = ini.contains(u"Content/Index"_s) ? ini.value(u"Content/Index"_s).toString() : u"missing"_s;
            ws::Settings again;
            again.load();
            return std::tuple {settings.contentIndex, stored, again.contentIndex};
        };
        QCOMPARE(ws::Settings::defaults().contentIndex, false);
        const auto fresh = loaded([](QSettings&) {});
        QCOMPARE(fresh, std::tuple(false, u"false"_s, false));
        const auto older = loaded([](QSettings& ini) { ini.setValue(u"Content/DefaultsVersion"_s, 3); });
        QCOMPARE(older, std::tuple(true, u"true"_s, true));
        const auto off = loaded([](QSettings& ini) { ini.setValue(u"Content/Index"_s, false); });
        QCOMPARE(off, std::tuple(false, u"false"_s, false));
        const auto on = loaded([](QSettings& ini) { ini.setValue(u"Content/Index"_s, true); });
        QCOMPARE(on, std::tuple(true, u"true"_s, true));
    }

    // The content index's 暂停 holds across restarts, and goes with the index
    // it held: turned off (cleared), the index is read at once when on again.
    void contentIndexPausedFollowsIndex()
    {
        const auto loaded = [](bool index, bool paused) {
            QTemporaryDir profile;
            ws::Settings::useProfile(profile.path());
            {
                QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
                ini.setValue(u"Content/Index"_s, index);
                ini.setValue(u"Content/IndexPaused"_s, paused);
            }
            ws::Settings settings;
            settings.load();
            return settings.contentIndexPaused;
        };
        QCOMPARE(ws::Settings::defaults().contentIndexPaused, false);
        QCOMPARE(loaded(true, true), true);
        QCOMPARE(loaded(true, false), false);
        QCOMPARE(loaded(false, true), false); // edited by hand: no 暂停 without an index

        QTemporaryDir profile;
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        settings.contentIndex = true;
        settings.contentIndexPaused = true;
        settings.settle();
        QVERIFY(settings.contentIndexPaused);
        settings.save();
        ws::Settings again;
        again.load();
        QVERIFY(again.contentIndexPaused);
        settings.contentIndex = false;
        settings.settle();
        QVERIFY(!settings.contentIndexPaused);
        settings.contentIndex = true;
        settings.contentIndexPaused = true;
        settings.contentSearch = false; // no content search: no index either
        settings.settle();
        QVERIFY(!settings.contentIndexPaused);
    }

    // The clipboard window's layout by the caret (GitHub #38): at first
    // turned over above it, the search box by it; "far" read however it was
    // written, anything else back to "near".
    void clipboardLayout()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.clipboardFlipAbove, true);
        QCOMPARE(settings.clipboardSearchBoxSide, u"near"_s);
        QCOMPARE(settings.clipboardHoldToStep, false); // GitHub #107: off at first
        QCOMPARE(settings.clipboardPasteElevated, true); // GitHub #277: on at first
        settings.clipboardHoldToStep = true;
        settings.clipboardPasteElevated = false;
        settings.clipboardFlipAbove = false;
        settings.clipboardSearchBoxSide = u"far"_s;
        settings.save();
        ws::Settings read;
        read.load();
        QCOMPARE(read.clipboardFlipAbove, false);
        QCOMPARE(read.clipboardSearchBoxSide, u"far"_s);
        QCOMPARE(read.clipboardHoldToStep, true);
        QCOMPARE(read.clipboardPasteElevated, false);
        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        QCOMPARE(ini.value(u"Clipboard/HoldToStep"_s).toBool(), true);
        QCOMPARE(ini.value(u"Clipboard/FlipAbove"_s).toBool(), false);
        ini.setValue(u"Clipboard/SearchBoxSide"_s, u" FAR "_s);
        ini.sync();
        read.load();
        QCOMPARE(read.clipboardSearchBoxSide, u"far"_s);
        ini.setValue(u"Clipboard/SearchBoxSide"_s, u"left"_s);
        ini.sync();
        read.load();
        QCOMPARE(read.clipboardSearchBoxSide, u"near"_s);
        QCOMPARE(read.clipboardFlipAbove, false);
    }

    void keys_data()
    {
        QTest::addColumn<int>("key");
        QTest::newRow("Ctrl in launcher input") << int(Qt::Key_Control);
        QTest::newRow("Alt in clipboard input") << int(Qt::Key_Alt);
    }

    void keys()
    {
        QFETCH(int, key);
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import WinShun
            import "../src/app/qml"
            Item {
                width: 200; height: 60
                property alias hints: hints
                property alias field: field
                NumberHints { id: hints; listening: true }
                TextInput {
                    id: field
                    anchors.fill: parent
                    focus: true
                    Keys.onPressed: event => hints.press(event)
                    Keys.onReleased: event => hints.release(event)
                }
            }
        )", QUrl::fromLocalFile(QStringLiteral(WINSHUN_TEST_SOURCE) + u"/hints.qml"_s));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        QQuickWindow window;
        auto* item = qobject_cast<QQuickItem*>(root.get());
        item->setParentItem(window.contentItem());
        auto* hints = root->property("hints").value<QObject*>();
        auto* field = root->property("field").value<QObject*>();
        QVERIFY(hints);
        hints->setProperty("key", key);
        const auto send = [&](QEvent::Type type, int code, bool repeat = false) {
            const auto modifier = key == Qt::Key_Control ? Qt::ControlModifier : Qt::AltModifier;
            QKeyEvent event(type, code, modifier, {}, repeat);
            // Qt events only: never send a system chord to another app's hotkey.
            QCoreApplication::sendEvent(field, &event);
        };
        const auto shown = [&] { return hints->property("shown").toBool(); };
        QVERIFY(!shown());
        QElapsedTimer elapsed;
        elapsed.start();
        send(QEvent::KeyPress, key);
        QTest::qWait(120);
        QVERIFY(!shown());
        while (!shown() && elapsed.elapsed() < 300)
            QTest::qWait(5);
        QVERIFY(shown());
        qInfo("Hint became ready at %lld ms", elapsed.elapsed());
        QVERIFY(elapsed.elapsed() >= 150);
        QTRY_COMPARE_WITH_TIMEOUT(hints->property("hintOpacity").toReal(), 1.0, 200);
        send(QEvent::KeyRelease, key);
        QVERIFY(!shown());
        QTRY_COMPARE_WITH_TIMEOUT(hints->property("hintOpacity").toReal(), 0.0, 100);

        // Two quick taps, and a quick chord followed by a long modifier hold.
        for (int i = 0; i < 2; ++i) {
            send(QEvent::KeyPress, key);
            QTest::qWait(40);
            send(QEvent::KeyRelease, key);
            QTest::qWait(40);
            QVERIFY(!shown());
        }
        send(QEvent::KeyPress, key);
        send(QEvent::KeyPress, Qt::Key_C);
        QTest::qWait(220);
        QVERIFY(!shown());
        send(QEvent::KeyRelease, key);

        send(QEvent::KeyPress, key);
        QTest::qWait(100);
        send(QEvent::KeyPress, key, true);
        QTest::qWait(110);
        QVERIFY(shown()); // auto-repeat must not restart the delay
        hints->setProperty("listening", false);
        QVERIFY(!shown());
        hints->setProperty("listening", true);
        QTest::qWait(220);
        QVERIFY(!shown()); // no stuck hold after focus loss or hiding

        hints->setProperty("mode", u"always"_s);
        QVERIFY(shown());
        hints->setProperty("key", -1);
        QVERIFY(!shown());
        hints->setProperty("key", key);
        QVERIFY(shown());
        hints->setProperty("mode", u"off"_s);
        send(QEvent::KeyPress, key);
        QTest::qWait(220);
        QVERIFY(!shown());

        hints->setProperty("mode", u"held"_s);
        send(QEvent::KeyPress, key);
        QTest::qWait(80);
        hints->setProperty("listening", false);
        hints->setProperty("listening", true);
        QTest::qWait(220);
        QVERIFY(!shown()); // losing focus during the delay also cancels it
        send(QEvent::KeyPress, key);
        hints->setProperty("key", key == Qt::Key_Control ? Qt::Key_Alt : Qt::Key_Control);
        QTest::qWait(220);
        QVERIFY(!shown());
    }

    // Which of a window's messages mean typing while an opening waits (PR #541).
    void openingKeysTellTyping()
    {
        using ws::openingkeys::typing;
        QVERIFY(typing(WM_KEYDOWN, 'N', false, Qt::Key_Control, Qt::NoModifier));
        QVERIFY(!typing(WM_KEYDOWN, 'N', true, Qt::Key_Control, Qt::NoModifier)); // held since before the wait
        QVERIFY(!typing(WM_KEYUP, 'N', false, Qt::Key_Control, Qt::NoModifier));
        QVERIFY(!typing(WM_CHAR, 'N', false, Qt::Key_Control, Qt::NoModifier));
        // The jump key by itself is the tap that asks for the letters; with another modifier it is a chord.
        QVERIFY(!typing(WM_KEYDOWN, VK_CONTROL, false, Qt::Key_Control, Qt::NoModifier));
        QVERIFY(!typing(WM_KEYDOWN, VK_RCONTROL, false, Qt::Key_Control, Qt::NoModifier));
        QVERIFY(typing(WM_KEYDOWN, VK_CONTROL, false, Qt::Key_Control, Qt::ShiftModifier));
        QVERIFY(!typing(WM_SYSKEYDOWN, VK_MENU, false, Qt::Key_Alt, Qt::NoModifier));
        QVERIFY(!typing(WM_KEYDOWN, VK_LSHIFT, false, Qt::Key_Shift, Qt::NoModifier));
        // Any other modifier may be the input method's switch (Shift: Chinese and English).
        QVERIFY(typing(WM_KEYDOWN, VK_SHIFT, false, Qt::Key_Control, Qt::NoModifier));
        QVERIFY(typing(WM_KEYDOWN, VK_CONTROL, false, 0, Qt::NoModifier)); // no letters here: no tap to spare
    }

    // The keys an input method takes never come as Qt's key events: the wait
    // is ended by the window's own messages (OpeningKeys in NumberHints).
    void inputMethodKeysEndTheWait()
    {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(
            "import QtQuick\nimport \"../src/app/qml\"\n"
            "Item { width: 200; height: 60; property alias hints: hints;"
            " NumberHints { id: hints; key: Qt.Key_Control; jumpEnabled: true; startOnOpen: true; listening: true } }",
            QUrl::fromLocalFile(QStringLiteral(WINSHUN_TEST_SOURCE) + u"/hints-opening-keys.qml"_s));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        QQuickWindow window;
        window.create(); // never shown: the messages below are sent to it
        qobject_cast<QQuickItem*>(root.get())->setParentItem(window.contentItem());
        auto* hints = root->property("hints").value<QObject*>();
        QVERIFY(hints);
        const HWND hwnd = reinterpret_cast<HWND>(window.winId());
        const auto is = [&](const char* name) { return hints->property(name).toBool(); };
        const auto waiting = [&] {
            QMetaObject::invokeMethod(hints, "closed");
            hints->setProperty("openDelayMs", 400);
            return QMetaObject::invokeMethod(hints, "opened") && QMetaObject::invokeMethod(hints, "presented")
                && is("openPending") && !is("jumping");
        };
        const auto keyDown = [&](UINT message, WPARAM vk, UINT scan, bool repeat) {
            // Posted, as the keyboard's are: Qt's event loop hands them to the filter.
            ::PostMessageW(hwnd, message, vk, LPARAM(1) | (LPARAM(scan) << 16) | (repeat ? LPARAM(1) << 30 : 0));
            QCoreApplication::processEvents();
        };
        const UINT scanN = ::MapVirtualKeyW('N', MAPVK_VK_TO_VSC);
        const UINT scanCtrl = ::MapVirtualKeyW(VK_CONTROL, MAPVK_VK_TO_VSC);

        QVERIFY(waiting());
        keyDown(WM_KEYDOWN, VK_PROCESSKEY, scanN, true); // the opener's key still held: its repeats
        QVERIFY(is("openPending"));
        keyDown(WM_KEYDOWN, VK_PROCESSKEY, scanN, false); // "n" into the input method's own candidate window
        QVERIFY(!is("openPending"));
        QTest::qWait(450);
        QVERIFY(!is("jumping")); // the letters do not come over the candidates

        QVERIFY(waiting());
        keyDown(WM_KEYDOWN, VK_PROCESSKEY, scanCtrl, false); // the jump key, should an input method take it
        keyDown(WM_KEYDOWN, VK_CONTROL, scanCtrl, false);
        QVERIFY(is("openPending")); // the tap is NumberHints' own to judge
        keyDown(WM_KEYDOWN, VK_SHIFT, ::MapVirtualKeyW(VK_SHIFT, MAPVK_VK_TO_VSC), false); // Chinese / English
        QVERIFY(!is("openPending"));

        // Another window's keys are not this one's; and nothing is watched once the wait is over.
        QVERIFY(waiting());
        QQuickWindow other;
        other.create();
        ::PostMessageW(reinterpret_cast<HWND>(other.winId()), WM_KEYDOWN, 'N', LPARAM(1) | (LPARAM(scanN) << 16));
        QCoreApplication::processEvents();
        QVERIFY(is("openPending"));
        QTRY_VERIFY_WITH_TIMEOUT(is("jumping"), 2000);
        keyDown(WM_KEYDOWN, VK_PROCESSKEY, scanN, false);
        QVERIFY(is("jumping"));
    }

    // The digits the hook takes before other programs' global hotkeys
    // (GitHub #175): its modifier alone, Shift or not; never AltGr, Win or
    // a bare digit (an input method's candidates).
    void takenDigit()
    {
        using ws::numberkeys::Modifier;
        using ws::numberkeys::takenDigit;
        constexpr unsigned digits = 1u << 3 | 1u << 5;
        static_assert(takenDigit('5', Qt::ControlModifier, Modifier::Ctrl, digits) == 5);
        QCOMPARE(takenDigit('3', Qt::ControlModifier, Modifier::Ctrl, digits), 3);
        QCOMPARE(takenDigit('3', Qt::ControlModifier | Qt::ShiftModifier, Modifier::Ctrl, digits), 0); // not probed
        QCOMPARE(takenDigit('5', Qt::AltModifier, Modifier::Alt, digits), 5);
        QCOMPARE(takenDigit('4', Qt::ControlModifier, Modifier::Ctrl, digits), 0); // nobody else holds it
        QCOMPARE(takenDigit('5', Qt::AltModifier, Modifier::Ctrl, digits), 0); // the other modifier
        QCOMPARE(takenDigit('5', Qt::ControlModifier | Qt::AltModifier, Modifier::Ctrl, digits), 0); // AltGr
        QCOMPARE(takenDigit('5', Qt::ControlModifier | Qt::MetaModifier, Modifier::Ctrl, digits), 0); // Win
        QCOMPARE(takenDigit('5', Qt::NoModifier, Modifier::Ctrl, digits), 0); // typed
        QCOMPARE(takenDigit('5', Qt::ShiftModifier, Modifier::Ctrl, digits), 0);
        QCOMPARE(takenDigit('0', Qt::ControlModifier, Modifier::Ctrl, ~0u), 0);
        QCOMPARE(takenDigit('A', Qt::ControlModifier, Modifier::Ctrl, ~0u), 0);
        QCOMPARE(takenDigit(VK_NUMPAD5, Qt::ControlModifier, Modifier::Ctrl, ~0u), 0);
    }

    // The clipboard's number keys follow the rows in view (GitHub #175), as
    // the search list's do: mixed row heights, scrolled, upside down.
    void shownRows()
    {
        QQmlEngine engine;
        const auto make = [&](const char* direction) {
            QQmlComponent component(&engine);
            component.setData(QByteArray(R"(
                import QtQuick
                import "../src/app/qml"
                ListView {
                    id: list
                    width: 200; height: 200
                    topMargin: 4; bottomMargin: 4
                    verticalLayoutDirection: ListView.)") + direction + R"(
                    model: 30
                    // Every fourth row is a picture row, three times as tall.
                    delegate: Item { required property int index; width: 200; height: index % 4 === 3 ? 60 : 20 }
                    property alias rows: rows
                    ShownRows { id: rows; view: list }
                }
            )", QUrl::fromLocalFile(QStringLiteral(WINSHUN_TEST_SOURCE) + u"/rows.qml"_s));
            std::unique_ptr<QObject> made(component.create());
            if (!made)
                qWarning().noquote() << component.errorString();
            return made;
        };
        std::unique_ptr<QObject> root = make("TopToBottom");
        QVERIFY(root);
        QObject* rows = root->property("rows").value<QObject*>();
        QVERIFY(rows);
        const auto first = [&] { return rows->property("first").toInt(); };
        const auto last = [&] { return rows->property("last").toInt(); };
        const auto rowOf = [&](int number) {
            int row = -2;
            QMetaObject::invokeMethod(rows, "rowOf", Q_RETURN_ARG(int, row), Q_ARG(int, number));
            return row;
        };
        const auto numberOf = [&](int index) {
            int number = -2;
            QMetaObject::invokeMethod(rows, "numberOf", Q_RETURN_ARG(int, number), Q_ARG(int, index));
            return number;
        };
        // Rows 0-2 at 0-60, 3 at 60-120, 4-6 at 120-180, 7 at 180-240: at
        // rest (contentY -4) 0…6 are in view, 7 is not half in view.
        QTRY_COMPARE(first(), 0);
        QCOMPARE(last(), 6);
        QCOMPARE(rowOf(1), 0);
        QCOMPARE(rowOf(7), 6);
        QCOMPARE(rowOf(8), -1);
        QCOMPARE(numberOf(3), 4);

        // Scrolled by half a short row and a bit: row 0 is out, 1 is the first.
        root->setProperty("contentY", 11);
        QCOMPARE(first(), 1);
        QCOMPARE(rowOf(1), 1);
        QCOMPARE(numberOf(1), 1);
        QCOMPARE(numberOf(0), 0);
        QCOMPARE(last(), 7); // 180-240 against 11-211: 31 of 60 in view

        // Into the tall row: less than half of it in view, the next one counts.
        root->setProperty("contentY", 95);
        QCOMPARE(first(), 4);
        QCOMPARE(rowOf(1), 4);
        // At most nine.
        root->setProperty("contentY", 240);
        QCOMPARE(first(), 8);
        QVERIFY(last() - first() <= 8);
        QCOMPARE(rowOf(last() - first() + 1), last());
        QCOMPARE(rowOf(last() - first() + 2), -1);

        // Upside down: the first row at the bottom, the numbers going up.
        root = make("BottomToTop");
        QVERIFY(root);
        rows = root->property("rows").value<QObject*>();
        QTRY_COMPARE(first(), 0);
        QCOMPARE(last(), 6);
        QVERIFY(root->property("contentY").toReal() < 0); // the rows go up from 0
        root->setProperty("contentY", root->property("contentY").toReal() - 15); // with or without its margin, under half of row 0 left
        QCOMPARE(first(), 1);
        QCOMPARE(rowOf(1), 1);

        // Not followed while no number shows (ShownRows.tracking): nothing is
        // worked out as the list scrolls, and a key still picks the row that
        // number would show.
        QList<int> tracked;
        for (int number = 1; number <= 10; ++number)
            tracked.append(rowOf(number));
        rows->setProperty("tracking", false);
        QCOMPARE(first(), -1);
        QCOMPARE(numberOf(1), 0);
        for (int number = 1; number <= 10; ++number)
            QCOMPARE(rowOf(number), tracked[number - 1]);
        root->setProperty("contentY", root->property("contentY").toReal() - 20); // scrolled meanwhile
        QCOMPARE(first(), -1);
        const int firstNow = rowOf(1);
        rows->setProperty("tracking", true);
        QCOMPARE(first(), firstNow);

        // Nothing to number.
        root->setProperty("model", 0);
        QCOMPARE(first(), -1);
        QCOMPARE(rowOf(1), -1);
        QCOMPARE(numberOf(0), 0);

        // GitHub #846: on a huge list (50,000 rows), firstShown() must stay O(1)
        // even when indexAt() misses at the viewport edge or no item is half
        // shown, instead of scanning linearly from 0 to count-1.
        {
            QQmlComponent huge(&engine);
            huge.setData(QByteArray(
                "import QtQuick\n"
                "import \"../src/app/qml\"\n"
                "ListView {\n"
                "    id: list\n"
                "    width: 200; height: 15\n"
                "    model: 50000\n"
                "    delegate: Item { width: 200; height: 40 }\n"
                "    property alias rows: rows\n"
                "    ShownRows { id: rows; view: list }\n"
                "}\n"),
                QUrl::fromLocalFile(QStringLiteral(WINSHUN_TEST_SOURCE) + u"/rows-huge.qml"_s));
            std::unique_ptr<QObject> hugeRoot(huge.create());
            QVERIFY2(hugeRoot != nullptr, qPrintable(huge.errorString()));
            QObject* hugeRows = hugeRoot->property("rows").value<QObject*>();
            QVERIFY(hugeRows != nullptr);
            QMetaObject::invokeMethod(hugeRoot.get(), "forceLayout");
            QElapsedTimer timer;
            timer.start();
            for (int i = 0; i < 20; ++i)
                QMetaObject::invokeMethod(hugeRows, "recompute", Q_ARG(bool, true));
            QCOMPARE(hugeRows->property("first").toInt(), -1);
            // Also test empty viewport (contentY far outside items so every indexAt misses).
            hugeRoot->setProperty("height", 480);
            hugeRoot->setProperty("contentY", -2000);
            for (int i = 0; i < 20; ++i)
                QMetaObject::invokeMethod(hugeRows, "recompute", Q_ARG(bool, true));
            QCOMPARE(hugeRows->property("first").toInt(), -1);
            QVERIFY2(timer.elapsed() < 100,
                qPrintable(u"ShownRows::recompute(true) x40 on 50,000 rows took %1 ms"_s.arg(timer.elapsed())));
        }
    }

    // GitHub #936: hiding the clipboard search box enables bare 1–9 pasting;
    // NumberHints.forceShow exposes row numbers in the default "held" mode
    // while still respecting "off" and letter-jump mode, and SearchKeys.digitOf
    // maps 1–9 across main row, keypad, US shifted symbols, and non-US scan codes.
    void forceShowAndDirectDigits()
    {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import WinShun
            import "../src/app/qml"
            Item {
                width: 200; height: 60
                property alias hints: hints
                property alias reader: reader
                NumberHints { id: hints; listening: true; key: Qt.Key_Alt; mode: "held" }
                Item {
                    id: reader
                    property int digit: -1
                    Keys.onPressed: event => digit = SearchKeys.digitOf(event)
                }
            }
        )", QUrl::fromLocalFile(QStringLiteral(WINSHUN_TEST_SOURCE) + u"/direct-digits.qml"_s));
        std::unique_ptr<QObject> root(component.create());
        QVERIFY2(root, qPrintable(component.errorString()));
        auto* hints = root->property("hints").value<QObject*>();
        auto* reader = root->property("reader").value<QObject*>();

        // Default "held" mode: hidden until held, shown immediately when forceShow is on.
        QVERIFY(!hints->property("shown").toBool());
        hints->setProperty("forceShow", true);
        QVERIFY(hints->property("shown").toBool());
        // "off" still hides hints even with forceShow.
        hints->setProperty("mode", u"off"_s);
        QVERIFY(!hints->property("shown").toBool());
        // "always" stays shown.
        hints->setProperty("mode", u"always"_s);
        QVERIFY(hints->property("shown").toBool());
        // Back to "held": letter-jump armed yields to letters.
        hints->setProperty("mode", u"held"_s);
        hints->setProperty("jumpEnabled", true);
        hints->setProperty("jumping", true);
        QVERIFY(!hints->property("shown").toBool());
        hints->setProperty("jumping", false);
        QVERIFY(hints->property("shown").toBool());
        // Number keys turned off (-1): forceShow does not invent numbers.
        hints->setProperty("key", -1);
        QVERIFY(!hints->property("shown").toBool());

        const auto digitOf = [&](int key, Qt::KeyboardModifiers modifiers = {}, quint32 scanCode = 0) {
            reader->setProperty("digit", -1);
            QKeyEvent event(QEvent::KeyPress, key, modifiers, scanCode, 0, 0);
            QCoreApplication::sendEvent(reader, &event);
            return reader->property("digit").toInt();
        };
        // Main row and keypad 1–9.
        for (int n = 1; n <= 9; ++n) {
            QCOMPARE(digitOf(Qt::Key_0 + n), n);
            QCOMPARE(digitOf(Qt::Key_0 + n, Qt::KeypadModifier), n);
        }
        // US shifted digit symbols (even with scanCode 0, as in synthetic events).
        const int shifted[] {Qt::Key_Exclam, Qt::Key_At, Qt::Key_NumberSign, Qt::Key_Dollar,
            Qt::Key_Percent, Qt::Key_AsciiCircum, Qt::Key_Ampersand, Qt::Key_Asterisk, Qt::Key_ParenLeft};
        for (int i = 0; i < 9; ++i)
            QCOMPARE(digitOf(shifted[i], Qt::ShiftModifier), i + 1);
        // Non-US shifted symbol resolved by top-row scan codes 2–10.
        QCOMPARE(digitOf(Qt::Key_section, Qt::ShiftModifier, 4), 3);
        QCOMPARE(digitOf(Qt::Key_QuoteDbl, Qt::ShiftModifier, 3), 2);
        // Non-digits rejected (0, letters, shifted 0, unshifted symbol on scan code 2).
        QCOMPARE(digitOf(Qt::Key_0), 0);
        QCOMPARE(digitOf(Qt::Key_ParenRight, Qt::ShiftModifier, 11), 0);
        QCOMPARE(digitOf(Qt::Key_A), 0);
        QCOMPARE(digitOf(Qt::Key_Exclam, Qt::NoModifier, 2), 0);
    }
};

QTEST_MAIN(NumberHintsTest)
#include "tst_numberhints.moc"
