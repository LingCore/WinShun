#include "ClipboardKeys.h"
#include "Settings.h"
#include "platform/IniStore.h"

#include <QFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>

using namespace ws;
using namespace Qt::StringLiterals;

namespace {

QKeyCombination combo(Qt::KeyboardModifiers mods, Qt::Key key)
{
    return QKeyCombination(mods, key);
}

QString settled(const QString& file)
{
    ws::ini::flush(std::chrono::seconds(10));
    return file;
}

} // namespace

class TestClipboardKeys : public QObject {
    Q_OBJECT

private slots:
    void defaultsAndMetadata()
    {
        const ClipboardKeys k;
        QCOMPARE(k.key(ClipKeyAction::ToggleWindowPin), combo(Qt::ControlModifier, Qt::Key_T));
        QCOMPARE(k.key(ClipKeyAction::TogglePreview), combo(Qt::AltModifier, Qt::Key_P));
        QCOMPARE(k.key(ClipKeyAction::FindGroup), combo(Qt::ControlModifier, Qt::Key_G));
        QCOMPARE(k.key(ClipKeyAction::PinImage), combo({}, Qt::Key_F3));
        QCOMPARE(k.key(ClipKeyAction::Pin), combo(Qt::ControlModifier, Qt::Key_P));
        QCOMPARE(k.key(ClipKeyAction::Edit), combo(Qt::ControlModifier, Qt::Key_E));
        QCOMPARE(k.key(ClipKeyAction::SaveFiles), combo(Qt::ControlModifier, Qt::Key_S));
        QVERIFY(!k.has(ClipKeyAction::EditNote));
        QVERIFY(!k.has(ClipKeyAction::Mask));
        QCOMPARE(ClipboardKeys::defaults(), k);

        for (std::size_t i = 0; i < clipkeys::kCount; ++i) {
            QCOMPARE(static_cast<std::size_t>(clipkeys::kActions[i].action), i);
            const auto* found = clipkeys::byId(QString::fromLatin1(clipkeys::kActions[i].id));
            QVERIFY(found != nullptr);
            QCOMPARE(found->action, clipkeys::kActions[i].action);
            if (k.has(clipkeys::kActions[i].action)) {
                QVERIFY(!k.problem(clipkeys::kActions[i].action, k.key(clipkeys::kActions[i].action)).has_value());
                QVERIFY(ClipboardKeys::toVirtualKey(k.key(clipkeys::kActions[i].action)).has_value());
            }
        }
        QCOMPARE(clipkeys::byId(u"NonExistent"_s), nullptr);
    }

    void portableAndParseRoundTrip()
    {
        const ClipboardKeys defaults;
        for (const clipkeys::ActionInfo& a : clipkeys::kActions) {
            const QString text = defaults.portable(a.action);
            const auto parsed = ClipboardKeys::parse(text);
            QVERIFY2(parsed.has_value(), qPrintable(text));
            QCOMPARE(*parsed, a.key);
        }

        // Empty string clears cleanly.
        const auto cleared = ClipboardKeys::parse(u"   "_s);
        QVERIFY(cleared.has_value());
        QCOMPARE(cleared->key(), Qt::Key_unknown);

        // Shifted symbols fold back to their unshifted base key.
        QCOMPARE(ClipboardKeys::parse(u"Ctrl+Shift+!"_s),
            std::optional(combo(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_1)));
        QCOMPARE(ClipboardKeys::parse(u"Ctrl+,"_s),
            std::optional(combo(Qt::ControlModifier, Qt::Key_Comma)));
        QCOMPARE(ClipboardKeys::parse(u"Ctrl+Alt+P"_s),
            std::optional(combo(Qt::ControlModifier | Qt::AltModifier, Qt::Key_P)));

        // Garbage and multi-chord sequences are rejected.
        QVERIFY(!ClipboardKeys::parse(u"nonsense"_s).has_value());
        QVERIFY(!ClipboardKeys::parse(u"Ctrl+Banana"_s).has_value());
        QVERIFY(!ClipboardKeys::parse(u"Ctrl+A, Ctrl+B"_s).has_value());
    }

    void matchesAndTriggered()
    {
        ClipboardKeys k;
        QVERIFY(k.matches(ClipKeyAction::PinImage, Qt::Key_F3, {}));
        QVERIFY(!k.matches(ClipKeyAction::PinImage, Qt::Key_F3, Qt::ShiftModifier));
        QCOMPARE(k.triggered(Qt::Key_T, Qt::ControlModifier), std::optional(ClipKeyAction::ToggleWindowPin));
        QCOMPARE(k.triggered(Qt::Key_P, Qt::AltModifier), std::optional(ClipKeyAction::TogglePreview));
        QCOMPARE(k.triggered(Qt::Key_F3, {}), std::optional(ClipKeyAction::PinImage));
        QVERIFY(!k.triggered(Qt::Key_N, Qt::ControlModifier).has_value());

        // Shifted digit/punctuation arrives as Key_Exclam / Key_Question from active Qt windows.
        k.set(ClipKeyAction::EditNote, combo(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_1));
        k.set(ClipKeyAction::Mask, combo(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_Slash));
        QVERIFY(k.matches(ClipKeyAction::EditNote, Qt::Key_Exclam, Qt::ControlModifier | Qt::ShiftModifier));
        QVERIFY(k.matches(ClipKeyAction::EditNote, Qt::Key_1, Qt::ControlModifier | Qt::ShiftModifier));
        QVERIFY(k.matches(ClipKeyAction::Mask, Qt::Key_Question, Qt::ControlModifier | Qt::ShiftModifier));
        QCOMPARE(k.triggered(Qt::Key_Question, Qt::ControlModifier | Qt::ShiftModifier), std::optional(ClipKeyAction::Mask));

        // Clearing disables matching and text output.
        k.set(ClipKeyAction::PinImage, {});
        QVERIFY(!k.has(ClipKeyAction::PinImage));
        QVERIFY(k.text(ClipKeyAction::PinImage).isEmpty());
        QVERIFY(k.portable(ClipKeyAction::PinImage).isEmpty());
        QVERIFY(!k.matches(ClipKeyAction::PinImage, Qt::Key_F3, {}));
    }

    void validationRules_data()
    {
        QTest::addColumn<int>("mods");
        QTest::addColumn<int>("key");
        QTest::addColumn<QString>("numberKeys");
        QTest::addColumn<bool>("ok");

        const auto row = [](const char* name, Qt::KeyboardModifiers m, Qt::Key k, const QString& nums, bool ok) {
            QTest::newRow(name) << int(m) << int(k) << nums << ok;
        };

        // Bare typing and Shift+letter search the clipboard -> refused.
        row("bare letter", {}, Qt::Key_Q, u"alt"_s, false);
        row("bare digit", {}, Qt::Key_5, u"alt"_s, false);
        row("shift letter", Qt::ShiftModifier, Qt::Key_Q, u"alt"_s, false);
        row("bare comma", {}, Qt::Key_Comma, u"alt"_s, false);

        // Unsupported or reserved keys.
        row("win chord", Qt::MetaModifier | Qt::ControlModifier, Qt::Key_Q, u"alt"_s, false);
        row("print screen", {}, Qt::Key_Print, u"alt"_s, false);
        row("modifier only", Qt::ControlModifier, Qt::Key_Control, u"alt"_s, false);
        row("esc", {}, Qt::Key_Escape, u"alt"_s, false);
        row("enter", {}, Qt::Key_Return, u"alt"_s, false);
        row("tab", {}, Qt::Key_Tab, u"alt"_s, false);
        row("space", {}, Qt::Key_Space, u"alt"_s, false);
        row("delete", {}, Qt::Key_Delete, u"alt"_s, false);
        row("backspace", {}, Qt::Key_Backspace, u"alt"_s, false);
        row("arrow", Qt::ControlModifier, Qt::Key_Down, u"alt"_s, false);
        row("ctrl plus", Qt::ControlModifier, Qt::Key_Plus, u"alt"_s, false);
        row("ctrl equal", Qt::ControlModifier, Qt::Key_Equal, u"alt"_s, false);
        row("ctrl minus", Qt::ControlModifier, Qt::Key_Minus, u"alt"_s, false);
        row("ctrl zero", Qt::ControlModifier, Qt::Key_0, u"alt"_s, false);
        row("f10", {}, Qt::Key_F10, u"alt"_s, false);
        row("shift f10", Qt::ShiftModifier, Qt::Key_F10, u"alt"_s, false);
        row("alt f4", Qt::AltModifier, Qt::Key_F4, u"alt"_s, false);
        row("ctrl a", Qt::ControlModifier, Qt::Key_A, u"alt"_s, false);
        row("ctrl c", Qt::ControlModifier, Qt::Key_C, u"alt"_s, false);
        row("ctrl v", Qt::ControlModifier, Qt::Key_V, u"alt"_s, false);
        row("ctrl x", Qt::ControlModifier, Qt::Key_X, u"alt"_s, false);
        row("ctrl z", Qt::ControlModifier, Qt::Key_Z, u"alt"_s, false);
        row("ctrl y", Qt::ControlModifier, Qt::Key_Y, u"alt"_s, false);

        // Number-paste key clashes depend on clipboardNumberKeys.
        row("alt 1 with alt nums", Qt::AltModifier, Qt::Key_1, u"alt"_s, false);
        row("alt shift 1 with alt nums", Qt::AltModifier | Qt::ShiftModifier, Qt::Key_1, u"alt"_s, false);
        row("ctrl 1 with alt nums", Qt::ControlModifier, Qt::Key_1, u"alt"_s, true);
        row("ctrl 1 with ctrl nums", Qt::ControlModifier, Qt::Key_1, u"ctrl"_s, false);
        row("alt 1 with ctrl nums", Qt::AltModifier, Qt::Key_1, u"ctrl"_s, true);
        row("alt 1 with off nums", Qt::AltModifier, Qt::Key_1, u"off"_s, true);
        row("ctrl 1 with off nums", Qt::ControlModifier, Qt::Key_1, u"off"_s, true);
        row("ctrl alt 1 with alt nums", Qt::ControlModifier | Qt::AltModifier, Qt::Key_1, u"alt"_s, true);

        // Allowed chords: Ctrl/Alt + letter/digit/OEM, Shift variants, F1..F24.
        row("f2", {}, Qt::Key_F2, u"alt"_s, true);
        row("shift f3", Qt::ShiftModifier, Qt::Key_F3, u"alt"_s, true);
        row("ctrl f10", Qt::ControlModifier, Qt::Key_F10, u"alt"_s, true);
        row("alt q", Qt::AltModifier, Qt::Key_Q, u"alt"_s, true);
        row("ctrl q", Qt::ControlModifier, Qt::Key_Q, u"alt"_s, true);
        row("ctrl shift c", Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_C, u"alt"_s, true);
        row("ctrl alt p", Qt::ControlModifier | Qt::AltModifier, Qt::Key_P, u"alt"_s, true);
        row("ctrl comma", Qt::ControlModifier, Qt::Key_Comma, u"alt"_s, true);
        row("ctrl slash", Qt::ControlModifier, Qt::Key_Slash, u"alt"_s, true);
        row("alt backtick", Qt::AltModifier, Qt::Key_QuoteLeft, u"alt"_s, true);
    }

    void validationRules()
    {
        QFETCH(int, mods);
        QFETCH(int, key);
        QFETCH(QString, numberKeys);
        QFETCH(bool, ok);

        const ClipboardKeys defaults;
        const auto why = defaults.problem(ClipKeyAction::EditNote,
            QKeyCombination(Qt::KeyboardModifiers(mods), Qt::Key(key)), numberKeys);
        QCOMPARE(!why.has_value(), ok);
    }

    void duplicateDetection()
    {
        const ClipboardKeys k;
        const auto clash = k.problem(ClipKeyAction::EditNote, combo({}, Qt::Key_F3));
        QVERIFY(clash.has_value());
        QVERIFY(clash->contains(u"贴到屏幕"_s));
        // Same key on the same action is allowed.
        QVERIFY(!k.problem(ClipKeyAction::PinImage, combo({}, Qt::Key_F3)).has_value());
        // Clearing is always allowed.
        QVERIFY(!k.problem(ClipKeyAction::PinImage, {}).has_value());
    }

    void virtualKeysMapping()
    {
        const auto f3 = ClipboardKeys::toVirtualKey(combo({}, Qt::Key_F3));
        QVERIFY(f3.has_value());
        QCOMPARE(f3->modifiers, 0u);
        QCOMPARE(f3->vk, 0x72u);
        QCOMPARE(f3->qtModifiers, Qt::NoModifier);

        const auto ctrlShiftSlash = ClipboardKeys::toVirtualKey(
            combo(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_Question));
        QVERIFY(ctrlShiftSlash.has_value());
        QCOMPARE(ctrlShiftSlash->modifiers, 2u | 4u);
        QCOMPARE(ctrlShiftSlash->vk, clipkeys::kVkOem2);
        QCOMPARE(ctrlShiftSlash->qtModifiers, Qt::ControlModifier | Qt::ShiftModifier);

        const auto altComma = ClipboardKeys::toVirtualKey(combo(Qt::AltModifier, Qt::Key_Comma));
        QVERIFY(altComma.has_value());
        QCOMPARE(altComma->modifiers, 1u);
        QCOMPARE(altComma->vk, clipkeys::kVkOemComma);

        QVERIFY(!ClipboardKeys::toVirtualKey(combo({}, Qt::Key_Space)).has_value());
    }

    void settingsIniRoundTripAndRecovery()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        Settings::useProfile(profile.path());
        const QString iniPath = Settings::filePath();
        const auto hasKey = [&](const QString& id) {
            return QSettings(settled(iniPath), QSettings::IniFormat).contains(u"Clipboard/Keys/"_s + id);
        };

        Settings s;
        s.load();
        QCOMPARE(s.clipboardKeys, ClipboardKeys::defaults());
        QVERIFY(s.saveChecked());
        QVERIFY(!hasKey(u"PinImage"_s));
        QVERIFY(!hasKey(u"EditNote"_s));

        // Customize, clear a default, and bind a comma shortcut.
        s.clipboardKeys.set(ClipKeyAction::PinImage, combo(Qt::AltModifier, Qt::Key_Q));
        s.clipboardKeys.set(ClipKeyAction::ToggleWindowPin, {});
        s.clipboardKeys.set(ClipKeyAction::EditNote, combo(Qt::ControlModifier, Qt::Key_Comma));
        s.clipboardKeys.set(ClipKeyAction::Mask, combo(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_M));
        QVERIFY(s.saveChecked());
        QVERIFY(hasKey(u"PinImage"_s));
        QVERIFY(hasKey(u"ToggleWindowPin"_s));
        QVERIFY(hasKey(u"EditNote"_s));
        QVERIFY(hasKey(u"Mask"_s));
        QVERIFY(!hasKey(u"SaveFiles"_s)); // untouched default stays omitted

        Settings loaded;
        loaded.load();
        QCOMPARE(loaded.clipboardKeys, s.clipboardKeys);
        QCOMPARE(loaded.clipboardKeys.key(ClipKeyAction::PinImage), combo(Qt::AltModifier, Qt::Key_Q));
        QVERIFY(!loaded.clipboardKeys.has(ClipKeyAction::ToggleWindowPin));
        QCOMPARE(loaded.clipboardKeys.key(ClipKeyAction::EditNote), combo(Qt::ControlModifier, Qt::Key_Comma));
        QCOMPARE(loaded.clipboardKeys.key(ClipKeyAction::Mask),
            combo(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_M));

        // Hand-edited INI: unquoted Ctrl+, (QSettings reads as QStringList), garbage, reserved key, and duplicates.
        {
            QFile f(settled(iniPath));
            QVERIFY(f.open(QIODevice::ReadOnly));
            QByteArray bytes = f.readAll();
            f.close();
            bytes.replace("\"Ctrl+,\"", "Ctrl+,");
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(bytes);
        }
        {
            QSettings raw(settled(iniPath), QSettings::IniFormat);
            raw.setValue(u"Clipboard/Keys/Edit"_s, u"Ctrl+Bogus"_s); // invalid -> falls back to default Ctrl+E
            raw.setValue(u"Clipboard/Keys/SaveFiles"_s, u"Ctrl+C"_s); // reserved -> falls back to default Ctrl+S
            raw.setValue(u"Clipboard/Keys/Pin"_s, u"Alt+Q"_s); // clashes with PinImage -> falls back to default Ctrl+P
        }
        Settings recovered;
        recovered.load();
        QCOMPARE(recovered.clipboardKeys.key(ClipKeyAction::EditNote), combo(Qt::ControlModifier, Qt::Key_Comma));
        QCOMPARE(recovered.clipboardKeys.key(ClipKeyAction::PinImage), combo(Qt::AltModifier, Qt::Key_Q));
        QCOMPARE(recovered.clipboardKeys.key(ClipKeyAction::Edit), combo(Qt::ControlModifier, Qt::Key_E));
        QCOMPARE(recovered.clipboardKeys.key(ClipKeyAction::SaveFiles), combo(Qt::ControlModifier, Qt::Key_S));
        QCOMPARE(recovered.clipboardKeys.key(ClipKeyAction::Pin), combo(Qt::ControlModifier, Qt::Key_P));
        QCOMPARE(recovered.clipboardKeys.key(ClipKeyAction::TypeText), QKeyCombination());
        QCOMPARE(recovered.clipboardTypeTextPaste, false);

        // TypeText shortcut & clipboardTypeTextPaste persist cleanly (#624).
        recovered.clipboardTypeTextPaste = true;
        recovered.clipboardKeys.set(ClipKeyAction::TypeText, combo(Qt::AltModifier, Qt::Key_T));
        recovered.save();
        Settings reloaded;
        reloaded.load();
        QVERIFY(reloaded.clipboardTypeTextPaste);
        QCOMPARE(reloaded.clipboardKeys.key(ClipKeyAction::TypeText), combo(Qt::AltModifier, Qt::Key_T));
    }
};

QTEST_GUILESS_MAIN(TestClipboardKeys)
#include "tst_clipboardkeys.moc"
