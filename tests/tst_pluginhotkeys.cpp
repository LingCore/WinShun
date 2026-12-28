#include "platform/PluginHotkeys.h"
#include "platform/HotkeyText.h"
#include "platform/PlainHotkeys.h"
#include "HotkeyTiming.h"

#include <QCoreApplication>
#include <QScopeGuard>
#include <QTest>

using namespace Qt::StringLiterals;
using ws::PluginHotkeys;

namespace {
bool available(const QString& key)
{
    UINT modifiers = 0, vk = 0;
    ws::hotkeys::parse(key, &modifiers, &vk);
    if (!::RegisterHotKey(nullptr, 0x7101, modifiers, vk))
        return false;
    ::UnregisterHotKey(nullptr, 0x7101);
    return true;
}
QString freeKey()
{
    for (int n = 24; n >= 13; --n) {
        const QString key = u"Ctrl+Alt+Shift+F%1"_s.arg(n);
        if (available(key))
            return key;
    }
    return {};
}
}

class TestPluginHotkeys : public QObject {
    Q_OBJECT
private slots:
    void navigationKeys_data()
    {
        QTest::addColumn<QString>("key");
        QTest::addColumn<QString>("canonical");
        QTest::addColumn<UINT>("virtualKey");
        QTest::newRow("home") << u"Home"_s << u"home"_s << UINT(VK_HOME);
        QTest::newRow("end") << u"End"_s << u"end"_s << UINT(VK_END);
        QTest::newRow("page-up") << u"PageUp"_s << u"pgup"_s << UINT(VK_PRIOR);
        QTest::newRow("pgup") << u"PgUp"_s << u"pgup"_s << UINT(VK_PRIOR);
        QTest::newRow("page-down") << u"PageDown"_s << u"pgdown"_s << UINT(VK_NEXT);
        QTest::newRow("pgdn") << u"PgDn"_s << u"pgdown"_s << UINT(VK_NEXT);
        QTest::newRow("pgdown") << u"PgDown"_s << u"pgdown"_s << UINT(VK_NEXT);
    }

    void navigationKeys()
    {
        QFETCH(QString, key);
        QFETCH(QString, canonical);
        QFETCH(UINT, virtualKey);
        const QString chord = u"Alt+"_s + key;
        QVERIFY(ws::hotkeys::allowed(chord));
        QCOMPARE(ws::hotkeys::normalized(chord), u"alt+"_s + canonical);
        UINT modifiers = 0, vk = 0;
        QVERIFY(ws::hotkeys::parse(chord, &modifiers, &vk));
        QCOMPARE(modifiers, UINT(MOD_ALT | MOD_NOREPEAT));
        QCOMPARE(vk, virtualKey);
        QVERIFY(!ws::hotkeys::allowed(key));
        QVERIFY(!ws::hotkeys::allowed(u"Shift+"_s + key));
    }

    void altHomeRegistersWithWindows()
    {
        const QString key = u"Alt+Home"_s;
        if (!available(key))
            QSKIP("Alt+Home is already registered on this desktop");
        PluginHotkeys registry({});
        QVERIFY(registry.replace(u"capture"_s, {key}).isEmpty());
        QVERIFY(!available(key));
        registry.remove(u"capture"_s);
        QVERIFY(available(key));
    }

    // Before Explorer starts and takes its keys back: gone for whoever had it, there for the next asking.
    void letGoOfAKey()
    {
        const QString key = freeKey();
        if (key.isEmpty() || !available(u"Alt+Home"_s))
            QSKIP("No free shortcut on this desktop");
        PluginHotkeys registry({});
        QVERIFY(registry.replace(u"capture"_s, {key, u"Alt+Home"_s}).isEmpty());
        registry.letGo({key.toLower()});
        QVERIFY(available(key) && !available(u"Alt+Home"_s));
        QVERIFY(registry.holder(key).isEmpty());
        QVERIFY(registry.replace(u"capture"_s, {key, u"Alt+Home"_s}).isEmpty());
        QVERIFY(!available(key));
    }

    void validate()
    {
        QVERIFY(PluginHotkeys::valid({u"F1"_s, u"Ctrl+Alt+Z"_s, u"PrintScreen"_s, u"A"_s}));
        QVERIFY(!PluginHotkeys::valid(QStringList(33, u"F1"_s)));
        QVERIFY(!PluginHotkeys::valid({QString(65, u'F')}));
        QVERIFY(PluginHotkeys::allowed(u"F1"_s));
        QVERIFY(PluginHotkeys::allowed(u"Ctrl+Alt+Z"_s));
        QVERIFY(PluginHotkeys::allowed(u"PrintScreen"_s));
        QVERIFY(!PluginHotkeys::allowed(u"A"_s));
        QVERIFY(!PluginHotkeys::allowed(u"Ctrl+A+B"_s));
        // Shift alone with a key that types (GitHub #294; Shift+A for the capture), not one that edits.
        for (const QString& key : {u"Shift+Space"_s, u"Shift+A"_s, u"shift + z"_s, u"Shift+1"_s, u"Shift+`"_s})
            QVERIFY2(PluginHotkeys::allowed(key), qPrintable(key));
        for (const QString& key : {u"Shift+Enter"_s, u"Shift+Tab"_s, u"Shift+Home"_s, u"Shift+PgDown"_s, u"Shift+PrintScreen"_s,
                 u"Shift"_s, u"Shift+A+B"_s, u"1"_s, u"`"_s, u"Space"_s})
            QVERIFY2(!PluginHotkeys::allowed(key), qPrintable(key));
        UINT modifiers = 0, vk = 0;
        QVERIFY(ws::hotkeys::parse(u"Shift+A"_s, &modifiers, &vk));
        QCOMPARE(modifiers, UINT(MOD_SHIFT | MOD_NOREPEAT));
        QCOMPARE(vk, UINT('A'));
    }

    // The keys beside the letters (Ctrl+] and the like): people choose them
    // because no other program takes them (3ds Max has Ctrl+`, an editor has
    // Ctrl+], a player has F1). Each one is the same virtual key the
    // keyboard sends, whatever the layout puts on it.
    void punctuationKeys_data()
    {
        QTest::addColumn<QString>("key");
        QTest::addColumn<UINT>("virtualKey");
        QTest::addColumn<bool>("withShiftAlone");
        QTest::newRow("backquote") << u"`"_s << UINT(VK_OEM_3) << true; // Shift+` was allowed before (#294)
        QTest::newRow("minus") << u"-"_s << UINT(VK_OEM_MINUS) << false;
        QTest::newRow("equal") << u"="_s << UINT(VK_OEM_PLUS) << false;
        QTest::newRow("bracket-left") << u"["_s << UINT(VK_OEM_4) << false;
        QTest::newRow("bracket-right") << u"]"_s << UINT(VK_OEM_6) << false;
        QTest::newRow("backslash") << u"\\"_s << UINT(VK_OEM_5) << false;
        QTest::newRow("semicolon") << u";"_s << UINT(VK_OEM_1) << false;
        QTest::newRow("apostrophe") << u"'"_s << UINT(VK_OEM_7) << false;
        QTest::newRow("comma") << u","_s << UINT(VK_OEM_COMMA) << false;
        QTest::newRow("period") << u"."_s << UINT(VK_OEM_PERIOD) << false;
        QTest::newRow("slash") << u"/"_s << UINT(VK_OEM_2) << false;
    }

    void punctuationKeys()
    {
        QFETCH(QString, key);
        QFETCH(UINT, virtualKey);
        QFETCH(bool, withShiftAlone);
        struct Modifier {
            QString name;
            UINT flag;
        };
        for (const Modifier& modifier : {Modifier {u"Ctrl"_s, MOD_CONTROL}, Modifier {u"Alt"_s, MOD_ALT}, Modifier {u"Win"_s, MOD_WIN}}) {
            const QString chord = modifier.name + u'+' + key;
            QVERIFY2(ws::hotkeys::allowed(chord), qPrintable(chord));
            QVERIFY2(PluginHotkeys::allowed(chord), qPrintable(chord));
            QCOMPARE(ws::hotkeys::normalized(chord), modifier.name.toLower() + u'+' + key);
            UINT modifiers = 0, vk = 0;
            QVERIFY2(ws::hotkeys::parse(chord, &modifiers, &vk), qPrintable(chord));
            QCOMPARE(modifiers, UINT(modifier.flag | MOD_NOREPEAT));
            QCOMPARE(vk, virtualKey);
        }
        QVERIFY(ws::hotkeys::allowed(u"Ctrl+Shift+"_s + key));
        QCOMPARE(ws::hotkeys::normalized(u"Shift+Ctrl+"_s + key), u"ctrl+shift+"_s + key); // spelled in one order
        QVERIFY(!ws::hotkeys::allowed(key)); // a key that types, alone, would take it from every program
        // Shift alone makes the character typed with it (Shift+, is 《 in Chinese input): not given away but for ` (#294).
        QCOMPARE(ws::hotkeys::allowed(u"Shift+"_s + key), withShiftAlone);
        QVERIFY(ws::hotkeys::normalized(u"Ctrl+"_s + key + u"+A"_s).isEmpty()); // two keys
    }

    // Only a hotkey of Shift and a key leaves the program in front with a
    // Shift pressed alone (an input method's switch): that one is masked.
    void shiftAloneIsMasked()
    {
        using ws::plainkeys::shiftAlone;
        QVERIFY(shiftAlone(MOD_SHIFT));
        QVERIFY(shiftAlone(MOD_SHIFT | MOD_NOREPEAT));
        for (const UINT modifiers : {UINT(0), UINT(MOD_CONTROL), UINT(MOD_ALT), UINT(MOD_WIN), UINT(MOD_CONTROL | MOD_SHIFT),
                 UINT(MOD_ALT | MOD_SHIFT), UINT(MOD_WIN | MOD_SHIFT)})
            QVERIFY2(!shiftAlone(modifiers), qPrintable(QString::number(modifiers)));
    }

    // One key edited by hand into something not allowed costs that key only.
    void disallowedKeyLeavesTheOthers()
    {
        const QString key = freeKey();
        QVERIFY(!key.isEmpty());
        PluginHotkeys registry({});
        const QJsonObject errors = registry.replace(u"capture"_s, {u"Shift+Enter"_s, key});
        QCOMPARE(errors.size(), 1);
        QCOMPARE(errors.value(u"Shift+Enter"_s).toInt(), ERROR_INVALID_PARAMETER);
        QVERIFY(!available(key));
        registry.remove(u"capture"_s);
        QVERIFY(available(key));
    }

    // The same key twice: no error under the spelling of the one holding it.
    void repeatedKey()
    {
        const QString key = freeKey();
        QVERIFY(!key.isEmpty());
        PluginHotkeys registry({});
        QVERIFY(registry.replace(u"capture"_s, {key, key}).isEmpty());
        QVERIFY(!available(key));
        const QJsonObject errors = registry.replace(u"capture"_s, {key, key.toLower()});
        QCOMPARE(errors.size(), 1);
        QCOMPARE(errors.value(key.toLower()).toInt(), ERROR_HOTKEY_ALREADY_REGISTERED);
        QVERIFY(!available(key));
    }

    void ownershipAndConflict()
    {
        const QString key = freeKey();
        QVERIFY(!key.isEmpty());
        PluginHotkeys registry({});
        QVERIFY(registry.replace(u"first"_s, {key}).isEmpty());
        QVERIFY(!available(key));
        QVERIFY(registry.replace(u"first"_s, {key.toLower()}).isEmpty());
        QCOMPARE(registry.replace(u"second"_s, {key}).value(key).toInt(), ERROR_HOTKEY_ALREADY_REGISTERED);
        QCOMPARE(registry.holder(key.toLower()), u"first"_s); // who to name in that error
        registry.remove(u"second"_s);
        QVERIFY(!available(key));
        QVERIFY(registry.replace(u"first"_s, QStringList(33, u"A"_s)).contains(u"invalid"_s));
        QVERIFY(!available(key)); // malformed requests preserve the last working shortcut
        registry.remove(u"first"_s);
        QVERIFY(registry.holder(key).isEmpty());
        QVERIFY(available(key));
        QVERIFY(registry.replace(u"second"_s, {key}).isEmpty());
    }

    void replacementAndQueuedPress()
    {
        const QString first = freeKey();
        QVERIFY(!first.isEmpty());
        int calls = 0;
        QString lastOwner, lastKey;
        quint64 pressed = 0;
        PluginHotkeys registry([&](const QString& owner, const QString& key, quint64 at) {
            ++calls; lastOwner = owner; lastKey = key;
            pressed = at;
        });
        QVERIFY(registry.replace(u"capture"_s, {first}).isEmpty());
        const HWND window = ::FindWindowExW(HWND_MESSAGE, nullptr, L"WinShun.PluginHotkeys", nullptr);
        QVERIFY(window);
        // IDs are monotonic. A queued press of the old shortcut must not fire
        // after recording, rebinding, a crash or switching plugin ownership.
        QVERIFY(::PostMessageW(window, WM_HOTKEY, 1, 0));
        registry.remove(u"capture"_s);
        QVERIFY(registry.replace(u"other"_s, {first}).isEmpty());
        QCoreApplication::processEvents();
        QCOMPARE(calls, 0);
        const auto before = ::GetTickCount64();
        QVERIFY(::PostMessageW(window, WM_HOTKEY, 2, 0));
        const auto after = ::GetTickCount64();
        ::Sleep(50); // the host is busy: dispatch time must not replace the press
        QTRY_COMPARE(calls, 1);
        QVERIFY(pressed >= before && pressed <= after);
        QCOMPARE(lastOwner, u"other"_s);
        QCOMPARE(lastKey, first);
    }

    void hotkeyToFirstFrame()
    {
        using ws::HotkeyTiming;
        constexpr qint64 sent = 0x1'0000'0008;
        const auto params = HotkeyTiming::notification(u"F4"_s, sent - 120, sent);
        QCOMPARE(params.value(u"key"_s).toString(), u"F4"_s);
        QJsonObject details;
        HotkeyTiming::received(params, sent + 35).report(details, sent + 55, 80);
        QCOMPARE(details.value(u"host_queue_ms"_s).toInteger(), 120);
        QCOMPARE(details.value(u"delivery_ms"_s).toInteger(), 35);
        QCOMPARE(details.value(u"prepare_ms"_s).toInteger(), 20);
        QCOMPARE(details.value(u"hotkey_to_overlay_ms"_s).toInteger(), 255);
        QVERIFY(!details.contains(u"key"_s));

        details = {};
        HotkeyTiming::received({}, sent).report(details, sent + 5, 80); // old host
        QVERIFY(!details.contains(u"hotkey_to_overlay_ms"_s));
        HotkeyTiming::received(params, sent - 1).report(details, sent + 5, 80); // out of order
        QVERIFY(!details.contains(u"delivery_ms"_s));
        HotkeyTiming::received(params, sent).report(details, sent + 5, -1); // cancelled before reveal
        QVERIFY(!details.contains(u"hotkey_to_overlay_ms"_s));

        details = {};
        HotkeyTiming::local(0xfffffff0, sent).report(details, sent + 5, 80);
        QCOMPARE(details.value(u"local_queue_ms"_s).toInteger(), 24);
        QCOMPARE(details.value(u"hotkey_to_overlay_ms"_s).toInteger(), 109);
        QVERIFY(!details.contains(u"host_queue_ms"_s));
    }

    void destructorReleasesKeys()
    {
        const QString key = freeKey();
        QVERIFY(!key.isEmpty());
        {
            PluginHotkeys registry({});
            QVERIFY(registry.replace(u"capture"_s, {key}).isEmpty());
            QVERIFY(!available(key));
        }
        QVERIFY(available(key));
    }

    // Recording a shortcut in settings suspends held plugin hotkeys so the user
    // can press them into the recorder, then resumes them cleanly (reporting
    // any conflict that appeared while suspended).
    void suspendAndResume()
    {
        const QString first = freeKey();
        QVERIFY(!first.isEmpty());
        int calls = 0;
        PluginHotkeys registry([&](const QString&, const QString&, quint64) { ++calls; });
        QVERIFY(registry.replace(u"topmost"_s, {first}).isEmpty());
        QVERIFY(!available(first));
        QVERIFY(!registry.suspended());

        // Suspending frees the shortcut in Windows and ignores stale WM_HOTKEY.
        QVERIFY(registry.setSuspended(true).empty());
        QVERIFY(registry.suspended());
        QVERIFY(available(first));
        const HWND window = ::FindWindowExW(HWND_MESSAGE, nullptr, L"WinShun.PluginHotkeys", nullptr);
        QVERIFY(window);
        QVERIFY(::PostMessageW(window, WM_HOTKEY, 1, 0));
        QCoreApplication::processEvents();
        QCOMPARE(calls, 0);

        // Resuming takes the shortcut back without error.
        QVERIFY(registry.setSuspended(false).empty());
        QVERIFY(!registry.suspended());
        QVERIFY(!available(first));

        // If another holder grabs the key while suspended, resume reports 1409.
        QVERIFY(registry.setSuspended(true).empty());
        UINT modifiers = 0, vk = 0;
        ws::hotkeys::parse(first, &modifiers, &vk);
        QVERIFY(::RegisterHotKey(nullptr, 0x7102, modifiers, vk));
        const auto releaseOther = qScopeGuard([] { ::UnregisterHotKey(nullptr, 0x7102); });
        const auto failed = registry.setSuspended(false);
        QVERIFY(failed.contains(u"topmost"_s));
        QCOMPARE(failed.at(u"topmost"_s).value(first).toInt(), int(ERROR_HOTKEY_ALREADY_REGISTERED));

        // Replacing while suspended defers Windows registration until resume.
        const QString second = freeKey();
        QVERIFY(!second.isEmpty());
        QVERIFY(registry.setSuspended(true).empty());
        QVERIFY(registry.replace(u"topmost"_s, {second}).isEmpty());
        QVERIFY(available(second));
        QVERIFY(registry.setSuspended(false).empty());
        QVERIFY(!available(second));
    }
};

QTEST_GUILESS_MAIN(TestPluginHotkeys)
#include "tst_pluginhotkeys.moc"
