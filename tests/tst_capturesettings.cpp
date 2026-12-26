// The screenshot plugin's settings (src/capture-plugin/CaptureSettings,
// capture.ini): what tst_settings checked of [Capture] in WinShun.ini before
// the screenshot became a plugin (GitHub #138). The group keeps its name
// and its keys, so that the settings moved over read as they were.

#include "CaptureSettings.h"
#include "FeatureWords.h"
#include "FileHold.h"
#include "FileNameTemplate.h"
#include "GameGuard.h"
#include "KeyPresses.h"
#include "OcrBubbleWatch.h"
#include "ToolbarLayout.h"
#include "platform/HotkeyText.h"
#include "platform/IniStore.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

#include <optional>
#include <span>
#include <vector>

#include <windows.h>

using namespace Qt::StringLiterals;
using ws::captureplugin::CaptureOptions;
using namespace ws; // GameGuard.h

// The folder dialog of the settings window, not opened here.
namespace ws::shell {
QString pickFolder(HWND, const QString&, const QString&)
{
    return {};
}
} // namespace ws::shell

namespace {

// The file as written: the code under test writes it on ini::write()'s thread.
QString settled(const QString& file)
{
    ws::ini::flush(std::chrono::seconds(10));
    return file;
}

// A value of `key` written by hand, as a line of the file (no quotes).
void writeByHand(const QString& file, const QByteArray& key, const QByteArray& value)
{
    QFile f(settled(file));
    QVERIFY(f.open(QIODevice::ReadOnly));
    QByteArray text = f.readAll();
    f.close();
    const qsizetype at = text.indexOf(key + '=');
    QVERIFY(at >= 0);
    qsizetype end = text.indexOf('\n', at);
    // The line keeps its \r\n: true -> false must change the file's size, as
    // QSettings reads a file again only when its size or time changed, and
    // a save a moment before may have the same time.
    if (end > at && text[end - 1] == '\r')
        --end;
    text.replace(at, end - at, key + '=' + value);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(text);
}

} // namespace

class CaptureSettingsTest : public QObject {
    Q_OBJECT

private slots:
    // Held by another program as it is read: not saved over, and read once it is let go.
    void heldFileIsNotEmpty()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath(u"capture.ini"_s);
        captureplugin::CaptureSettings before(file);
        before.setCaptureHotkey(u"Ctrl+Alt+A"_s);
        writeByHand(file, "Hotkey", "Ctrl+Alt+Shift+A"); // Qt has not read this one yet, as at a start
        FileHold hold(file);
        QVERIFY(hold.held());
        captureplugin::CaptureSettings unread(file);
        hold.let();
        unread.setCaptureKeepTool(!unread.options().keepTool);
        QCOMPARE(CaptureOptions::load(settled(file)).hotkey, u"Ctrl+Alt+Shift+A"_s);
        QTRY_COMPARE_WITH_TIMEOUT(unread.options().hotkey, u"Ctrl+Alt+Shift+A"_s, 10'000);
    }

    // The screenshot's functions found in the search box by their own words
    // (FeatureWords.h): Win顺 asks the plugin only when plugin.json's regex
    // matches, so it lists the same words as the plugin answers to.
    void featureWords()
    {
        QFile file(QStringLiteral(WS_SOURCE_DIR) + u"/src/capture-plugin/package/plugin.json"_s);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject command = QJsonDocument::fromJson(file.readAll()).object().value(u"commands"_s).toArray().first().toObject();
        const QJsonObject trigger = command.value(u"triggers"_s).toArray().first().toObject();
        const QString pattern = trigger.value(u"regex"_s).toString();
        QCOMPARE(pattern, ws::featurewords::pattern());

        const QRegularExpression regex(pattern);
        QVERIFY2(regex.isValid(), qPrintable(regex.errorString()));
        QSet<QString> seen;
        for (const auto& feature : ws::featurewords::kFeatures) {
            for (const QStringView word : feature.words.split(u'|')) {
                const QString asked = word.toString();
                QVERIFY2(!seen.contains(asked), qPrintable(asked)); // one word, one function
                seen.insert(asked);
                QVERIFY2(regex.match(asked).hasMatch(), qPrintable(asked));
                QVERIFY2(regex.match(asked.toUpper()).hasMatch(), qPrintable(asked));
                QCOMPARE(ws::featurewords::itemFor(asked.toUpper()), feature.item.toString());
                QVERIFY2(asked.size() >= trigger.value(u"minLength"_s).toInt() && asked.size() <= trigger.value(u"maxLength"_s).toInt(),
                    qPrintable(asked));
            }
        }
        QCOMPARE(ws::featurewords::itemFor(u" 录屏 "), u"record"_s);
        // Direct searches advertised by the OCR settings and command titles.
        for (const auto word : {u"识别屏幕文字", u"Read text on screen"})
            QCOMPARE(ws::featurewords::itemFor(word), u"ocr"_s);
        for (const auto word : {u"识别屏幕表格", u"Read screen table", u"Read table on screen"})
            QCOMPARE(ws::featurewords::itemFor(word), u"ocrTable"_s);
        // Only a word typed whole: the rest are searches for files.
        for (const QString& other : {u"截图汇总"_s, u"我的录屏"_s, u"贴图素材"_s, u"ocr.py"_s, u"cap"_s, u"截"_s, u""_s}) {
            QVERIFY2(!regex.match(other).hasMatch(), qPrintable(other));
            QVERIFY2(ws::featurewords::itemFor(other).isEmpty(), qPrintable(other));
        }
    }

    void pauseHotkeysInFullScreen()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        auto options = CaptureOptions::load(file);
        QCOMPARE(options.guardedKeys, 0);
        for (const int mode : {1, 2, 0}) {
            options.guardedKeys = mode;
            options.hotkey = u"Ctrl+Alt+F8"_s;
            options.save(file);
            const auto back = CaptureOptions::load(file);
            QCOMPARE(back.guardedKeys, mode);
            QCOMPARE(back.hotkey, options.hotkey);
        }
        // The switch it was (全屏时不响应截图快捷键): on reads as 不响应, off as 直接截图.
        for (const bool paused : {true, false}) {
            const QString old = dir.filePath(paused ? u"old-on.ini"_s : u"old-off.ini"_s);
            {
                QSettings ini(old, QSettings::IniFormat);
                ini.setValue(u"Capture/PauseInFullScreen"_s, paused);
            }
            QCOMPARE(CaptureOptions::load(old).guardedKeys, paused ? 2 : 0);
        }
        {
            QSettings ini(file, QSettings::IniFormat);
            ini.setValue(u"Capture/GuardedKeys"_s, 7);
        }
        QCOMPARE(CaptureOptions::load(file).guardedKeys, 2); // out of range: the nearest
    }

    // 再按一次: the same key again while the hint is up, and only in a game or over a full-screen program.
    void guardedKeyPressedAgain()
    {
        ForegroundFacts game;
        game.program = u"Game.exe"_s;
        game.exclusiveFullScreen = true;
        ForegroundFacts video;
        video.program = u"Player.exe"_s;
        video.coversMonitor = true;
        ForegroundFacts editor;
        editor.program = u"Code.exe"_s;
        QVERIFY(shortcutGuarded(game) && shortcutGuarded(video) && !shortcutGuarded(editor));
        QVERIFY(!shortcutGuarded(ForegroundFacts {})); // the desktop, our own windows
        QVERIFY(!keyAgainHintShown(game) && keyAgainHintShown(video));

        KeyAgain waited;
        QCOMPARE(guardedKeyPress(GuardedKeys::Go, true, 1, 0, waited), KeyVerdict::Go);
        QCOMPARE(guardedKeyPress(GuardedKeys::Ignore, true, 1, 0, waited), KeyVerdict::Ignore);
        QCOMPARE(guardedKeyPress(GuardedKeys::Ignore, false, 1, 0, waited), KeyVerdict::Go);
        QCOMPARE(guardedKeyPress(GuardedKeys::Again, false, 1, 0, waited), KeyVerdict::Go);

        QCOMPARE(guardedKeyPress(GuardedKeys::Again, true, 1, 1000, waited), KeyVerdict::Hint);
        QCOMPARE(guardedKeyPress(GuardedKeys::Again, true, 1, 1000 + kKeyAgainMs, waited), KeyVerdict::Go);
        QCOMPARE(guardedKeyPress(GuardedKeys::Again, true, 1, 3000, waited), KeyVerdict::Hint); // each capture asks anew
        QCOMPARE(guardedKeyPress(GuardedKeys::Again, true, 1, 3001 + kKeyAgainMs, waited), KeyVerdict::Hint); // too late
        QCOMPARE(guardedKeyPress(GuardedKeys::Again, true, 2, 3002 + kKeyAgainMs, waited), KeyVerdict::Hint); // another key
        QCOMPARE(guardedKeyPress(GuardedKeys::Again, true, 2, 3003 + kKeyAgainMs, waited), KeyVerdict::Go);
        // Out of the game in between: the next press there goes at once, and nothing is left waiting.
        QCOMPARE(guardedKeyPress(GuardedKeys::Again, true, 1, 9000, waited), KeyVerdict::Hint);
        QCOMPARE(guardedKeyPress(GuardedKeys::Again, false, 1, 9100, waited), KeyVerdict::Go);
        QCOMPARE(guardedKeyPress(GuardedKeys::Again, true, 1, 9200, waited), KeyVerdict::Hint);
    }

    // A key held as a hotkey never reaches the game, whatever is done with the
    // press. In a game the keys are let go of for 再按一次 as for 不响应 (the
    // game hears the first press; GitHub #676), not for 直接截图, which takes
    // every one. Only 再按一次 listens for the presses it gave up, and not
    // over a program of higher integrity, whose keys no raw input of ours sees
    // (UIPI): there the key stays held, as before.
    void guardedKeysAreLetGoInAGame()
    {
        QVERIFY(guardedKeysLetGo(GuardedKeys::Ignore, true, false));
        QVERIFY(guardedKeysLetGo(GuardedKeys::Ignore, true, true)); // nothing is listened for: any program's key is let go
        QVERIFY(!guardedKeysLetGo(GuardedKeys::Ignore, false, false));
        QVERIFY(guardedKeysLetGo(GuardedKeys::Again, true, false));
        QVERIFY(!guardedKeysLetGo(GuardedKeys::Again, true, true)); // unheard there: held, the hint on the first press
        QVERIFY(!guardedKeysLetGo(GuardedKeys::Again, false, false));
        QVERIFY(!guardedKeysLetGo(GuardedKeys::Go, true, false));

        QVERIFY(guardedKeysListened(GuardedKeys::Again, true));
        QVERIFY(!guardedKeysListened(GuardedKeys::Again, false));
        QVERIFY(!guardedKeysListened(GuardedKeys::Ignore, true));
        QVERIFY(!guardedKeysListened(GuardedKeys::Go, true));
    }

    // The keys heard instead of held: the key and exactly its modifiers, as a
    // hotkey is taken (the modifier bits are RegisterHotKey's).
    void listenedKeysAreTheHotkeysChords()
    {
        constexpr unsigned alt = MOD_ALT, control = MOD_CONTROL, shift = MOD_SHIFT, win = MOD_WIN;
        const std::vector<ListenedKey> keys {
            {1, control | alt | MOD_NOREPEAT, 'A'}, // as hotkeys::parse hands them over
            {2, 0, VK_SNAPSHOT},
            {3, win | shift, 'S'},
            {4, shift, 'A'},
        };
        const auto pressed = [&keys](unsigned vk, unsigned held) { return listenedKeyPressed(keys, vk, held).value_or(-1); };
        QCOMPARE(pressed('A', control | alt), 1);
        QCOMPARE(pressed('A', control), -1); // a modifier short
        QCOMPARE(pressed('A', control | alt | shift), -1); // one too many
        QCOMPARE(pressed('A', 0), -1);
        QCOMPARE(pressed('A', shift), 4); // the same key with its own
        QCOMPARE(pressed(VK_SNAPSHOT, 0), 2);
        QCOMPARE(pressed(VK_SNAPSHOT, alt), -1);
        QCOMPARE(pressed('S', win | shift), 3);
        QCOMPARE(pressed('B', control | alt), -1);
        QVERIFY(!listenedKeyPressed(std::span<const ListenedKey>(), 'A', 0));

        QVERIFY(isListenedKey(keys, 'A'));
        QVERIFY(isListenedKey(keys, VK_SNAPSHOT));
        QVERIFY(!isListenedKey(keys, VK_CONTROL)); // a modifier is never the key
        QVERIFY(!isListenedKey(std::span<const ListenedKey>(), 'A'));

        // What hotkeys::parse says of the shortcuts the settings take.
        struct Shortcut {
            QString text;
            unsigned held;
            UINT vk;
        };
        for (const Shortcut& shortcut : {Shortcut {u"Ctrl+Alt+A"_s, control | alt, 'A'}, Shortcut {u"PrintScreen"_s, 0, VK_SNAPSHOT},
                 Shortcut {u"Win+Shift+S"_s, win | shift, 'S'}, Shortcut {u"F12"_s, 0, VK_F12}}) {
            UINT modifiers = 0, vk = 0;
            QVERIFY2(ws::hotkeys::parse(shortcut.text, &modifiers, &vk), qPrintable(shortcut.text));
            const std::vector<ListenedKey> one {{9, modifiers, vk}};
            QCOMPARE(listenedKeyPressed(one, shortcut.vk, shortcut.held).value_or(-1), 9);
        }
    }

    // A key held down repeats: only its first press is one, so the second
    // press 再按一次 waits for is never the first one's repeat (RawKeys feeds
    // this the keyboard's events).
    void aHeldListenedKeyIsOnePress()
    {
        KeyPresses presses;
        QVERIFY(presses.down('A', 1000)); // pressed
        QVERIFY(!presses.down('A', 1500)); // the keyboard repeats it ...
        QVERIFY(!presses.down('A', 1530));
        QVERIFY(!presses.down('A', 1560));
        presses.up('A');
        QVERIFY(presses.down('A', 1700)); // ... and a tap after it let go is another
        presses.up('A');
        QVERIFY(presses.down('B', 1750)); // another key
        QVERIFY(presses.down('A', 1800)); // its own press, B still down
        // A release nobody heard: down again long after the last event is a new press.
        QVERIFY(presses.down('A', 1800 + KeyPresses::kLostReleaseMs + 1));
    }

    // 不响应 gives back more than the keys that start a capture: a pins' or
    // the presenter's key that is one key alone (F3, Pause) is a key a game
    // uses too. With Ctrl, Alt, Shift or Win it is not, and stays. Not the
    // presenter's while it is open: from "Through" (the game in front) it is
    // the way back to drawing.
    void pinsAndPresenterKeysAloneAreLetGoInAGame()
    {
        // What starts a capture: whatever the key is.
        QVERIFY(keyLetGoInGame(GameKey::StartsCapture, true, false));
        QVERIFY(keyLetGoInGame(GameKey::StartsCapture, false, false));
        // The pins': when alone.
        QVERIFY(keyLetGoInGame(GameKey::Pins, true, false));
        QVERIFY(!keyLetGoInGame(GameKey::Pins, false, false));
        QVERIFY(keyLetGoInGame(GameKey::Pins, true, true)); // an open presenter changes nothing here
        // The presenter's: alone, and not while it is open.
        QVERIFY(keyLetGoInGame(GameKey::Presenter, true, false));
        QVERIFY(!keyLetGoInGame(GameKey::Presenter, true, true));
        QVERIFY(!keyLetGoInGame(GameKey::Presenter, false, false));
        QVERIFY(!keyLetGoInGame(GameKey::Presenter, false, true));
    }

    // GitHub #83: the recording's options and the folders, defaults and a round trip.
    void recordingAndFolders()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        const CaptureOptions fresh = CaptureOptions::load(file);
        QVERIFY(fresh.lastPinHotkey.isEmpty());
        QVERIFY(fresh.saveFolder.isEmpty());
        QVERIFY(fresh.recordingFolder.isEmpty());
        QVERIFY(!fresh.recordingSystemAudio && !fresh.recordingMicrophone);
        QCOMPARE(fresh.recordingQuality, 1);
        QCOMPARE(fresh.recordingFrameRate, 30);
        QVERIFY(fresh.recordingCursor && fresh.recordingCountdown);
        QVERIFY(!fresh.recordingClicks);
        QCOMPARE(fresh.recordingFormat, 0);

        CaptureOptions o = fresh;
        o.lastPinHotkey = u"Ctrl+Alt+F8"_s;
        o.saveFolder = dir.filePath(u"截图 文件夹"_s);
        o.recordingFolder = dir.filePath(u"录屏"_s);
        o.recordingSystemAudio = true;
        o.recordingMicrophone = true;
        o.recordingQuality = 3;
        o.recordingFrameRate = 60;
        o.recordingCursor = false;
        o.recordingCountdown = false;
        o.recordingClicks = true;
        o.recordingFormat = 1;
        o.save(file);
        const CaptureOptions back = CaptureOptions::load(file);
        QCOMPARE(back.lastPinHotkey, o.lastPinHotkey);
        QCOMPARE(back.saveFolder, o.saveFolder);
        QCOMPARE(back.recordingFolder, o.recordingFolder);
        QVERIFY(back.recordingSystemAudio && back.recordingMicrophone);
        QCOMPARE(back.recordingQuality, 3);
        QCOMPARE(back.recordingFrameRate, 60);
        QVERIFY(!back.recordingCursor && !back.recordingCountdown);
        QVERIFY(back.recordingClicks);
        QCOMPARE(back.recordingFormat, 1);

        {
            QSettings ini(settled(file), QSettings::IniFormat);
            ini.remove(u"Capture/RecordingQuality"_s);
            ini.setValue(u"Capture/RecordingHighQuality"_s, true); // the first version's preference
        }
        QCOMPARE(CaptureOptions::load(file).recordingQuality, 2);
        {
            // Saved before the rate was a choice: 小体积 was 15 frames a second, the others 30.
            QSettings ini(settled(file), QSettings::IniFormat);
            ini.setValue(u"Capture/RecordingQuality"_s, 0);
            ini.remove(u"Capture/RecordingFrameRate"_s);
        }
        QCOMPARE(CaptureOptions::load(file).recordingFrameRate, 15);
        {
            QSettings ini(settled(file), QSettings::IniFormat);
            ini.setValue(u"Capture/RecordingQuality"_s, 2);
            ini.remove(u"Capture/RecordingFrameRate"_s);
        }
        QCOMPARE(CaptureOptions::load(file).recordingFrameRate, 30);
        {
            QSettings ini(settled(file), QSettings::IniFormat);
            ini.setValue(u"Capture/RecordingQuality"_s, 99);
            ini.setValue(u"Capture/RecordingFrameRate"_s, 24);
            ini.setValue(u"Capture/RecordingFormat"_s, 99);
        }
        const CaptureOptions odd = CaptureOptions::load(file);
        QCOMPARE(odd.recordingQuality, 1);
        QCOMPARE(odd.recordingFrameRate, 30);
        QCOMPARE(odd.recordingFormat, 0);
    }

    // The key hints in a corner of the capture: on by default, the switch
    // (and the panel's 不再显示, through the same setter) saved at once.
    void keyHints()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        QVERIFY(CaptureOptions::load(file).keyHints);
        ws::captureplugin::CaptureSettings settings(file);
        QVERIFY(settings.captureKeyHints());
        QSignalSpy changed(&settings, &ws::captureplugin::CaptureSettings::changed);
        settings.setCaptureKeyHints(false);
        QCOMPARE(changed.count(), 1);
        QVERIFY(!CaptureOptions::load(file).keyHints);
        settings.setCaptureKeyHints(false);
        QCOMPARE(changed.count(), 1); // the same again: nothing
        settings.setCaptureKeyHints(true);
        QVERIFY(CaptureOptions::load(file).keyHints);
        writeByHand(file, "KeyHints", "false");
        QVERIFY(!CaptureOptions::load(file).keyHints);
    }

    // 框选时只检测窗口 (#360): off by default; the switch and Tab in a capture
    // (through the same setter) saved at once, for the next capture.
    void windowsOnly()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        QVERIFY(!CaptureOptions::load(file).windowsOnly);
        ws::captureplugin::CaptureSettings settings(file);
        QVERIFY(!settings.captureWindowsOnly());
        QSignalSpy changed(&settings, &ws::captureplugin::CaptureSettings::changed);
        settings.setCaptureWindowsOnly(true);
        QCOMPARE(changed.count(), 1);
        QVERIFY(CaptureOptions::load(file).windowsOnly);
        settings.setCaptureWindowsOnly(true);
        QCOMPARE(changed.count(), 1); // the same again: nothing
        settings.setProperty("captureWindowsOnly", false); // as the switch sets it
        QCOMPARE(changed.count(), 2);
        QVERIFY(!CaptureOptions::load(file).windowsOnly);
        writeByHand(file, "WindowsOnly", "true");
        QVERIFY(CaptureOptions::load(file).windowsOnly);
    }

    // 贴图后自动识别文字: on by default, saved at once, respects manual INI edit.
    void pinAutoOcr()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        QVERIFY(CaptureOptions::load(file).pinAutoOcr);
        ws::captureplugin::CaptureSettings settings(file);
        QVERIFY(settings.capturePinAutoOcr());
        QSignalSpy changed(&settings, &ws::captureplugin::CaptureSettings::changed);
        settings.setCapturePinAutoOcr(false);
        QCOMPARE(changed.count(), 1);
        QVERIFY(!CaptureOptions::load(file).pinAutoOcr);
        settings.setCapturePinAutoOcr(false);
        QCOMPARE(changed.count(), 1);
        settings.setProperty("capturePinAutoOcr", true);
        QCOMPARE(changed.count(), 2);
        QVERIFY(CaptureOptions::load(file).pinAutoOcr);
        writeByHand(file, "PinAutoOcr", "false");
        QVERIFY(!CaptureOptions::load(file).pinAutoOcr);
    }

    // 贴图带边框和阴影 (on) and 识别出的文字自动合并换行 (off): saved at once, read back.
    void pinFrameAndOcrMergeLines()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        QVERIFY(CaptureOptions::load(file).pinFrame);
        QVERIFY(!CaptureOptions::load(file).ocrMergeLines);
        ws::captureplugin::CaptureSettings settings(file);
        QVERIFY(settings.capturePinFrame() && !settings.captureOcrMergeLines());
        QSignalSpy changed(&settings, &ws::captureplugin::CaptureSettings::changed);
        settings.setCapturePinFrame(false);
        settings.setProperty("captureOcrMergeLines", true);
        QCOMPARE(changed.count(), 2);
        settings.setCapturePinFrame(false);
        QCOMPARE(changed.count(), 2);
        QVERIFY(!CaptureOptions::load(file).pinFrame);
        QVERIFY(CaptureOptions::load(file).ocrMergeLines);
        writeByHand(file, "PinFrame", "true");
        writeByHand(file, "OcrMergeLines", "false");
        QVERIFY(CaptureOptions::load(file).pinFrame);
        QVERIFY(!CaptureOptions::load(file).ocrMergeLines);
    }

    // 识别文字后自动复制 (off by default): saved at once, read back, no redundant signal.
    void ocrAutoCopy()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        QVERIFY(!CaptureOptions::load(file).ocrAutoCopy);
        ws::captureplugin::CaptureSettings settings(file);
        QVERIFY(!settings.captureOcrAutoCopy());
        QSignalSpy changed(&settings, &ws::captureplugin::CaptureSettings::changed);
        settings.setProperty("captureOcrAutoCopy", true);
        QCOMPARE(changed.count(), 1);
        QVERIFY(settings.captureOcrAutoCopy());
        QVERIFY(CaptureOptions::load(file).ocrAutoCopy);
        settings.setCaptureOcrAutoCopy(true);
        QCOMPARE(changed.count(), 1);
        writeByHand(file, "OcrAutoCopy", "false");
        QVERIFY(!CaptureOptions::load(file).ocrAutoCopy);
    }

    // 重启后恢复贴图 (#629, on) and where a recording's keys show (#628, the
    // bottom right): read back, and a place that is none is the default.
    void pinKeepAndRecordingKeysPlace()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        QVERIFY(CaptureOptions::load(file).pinKeep);
        QCOMPARE(CaptureOptions::load(file).recordingKeysPlace, u"bottom-right"_s);
        ws::captureplugin::CaptureSettings settings(file);
        QVERIFY(settings.capturePinKeep());
        QSignalSpy changed(&settings, &ws::captureplugin::CaptureSettings::changed);
        settings.setCapturePinKeep(false);
        settings.setCapturePinKeep(false);
        QCOMPARE(changed.count(), 1);
        QVERIFY(!CaptureOptions::load(file).pinKeep);
        settings.update([](CaptureOptions& next) { next.recordingKeysPlace = u"top-center"_s; });
        QCOMPARE(CaptureOptions::load(file).recordingKeysPlace, u"top-center"_s);
        writeByHand(file, "PinKeep", "true");
        writeByHand(file, "RecordingKeysPlace", " Top-Left ");
        QVERIFY(CaptureOptions::load(file).pinKeep);
        QCOMPARE(CaptureOptions::load(file).recordingKeysPlace, u"top-left"_s);
        writeByHand(file, "RecordingKeysPlace", "middle");
        QCOMPARE(CaptureOptions::load(file).recordingKeysPlace, u"bottom-right"_s);
    }

    // The capture's and the pins' keys (#187), Capture/Keys/<id>: missing is
    // the default, empty is none, garbage (or a key the rules refuse) is the
    // default; only the keys changed are written, and a reset removes one.
    void keysStorage()
    {
        using ws::capture::KeyAction;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        const auto keyIn = [&](const QString& id) { return QSettings(settled(file), QSettings::IniFormat).value(u"Capture/Keys/"_s + id); };
        const auto has = [&](const QString& id) { return QSettings(settled(file), QSettings::IniFormat).contains(u"Capture/Keys/"_s + id); };

        CaptureOptions options = CaptureOptions::load(file);
        QCOMPARE(options.keys, ws::capture::CaptureKeys::defaults());
        options.save(file);
        QVERIFY(!has(u"Pin"_s)); // defaults are not written

        options.keys.set(KeyAction::Pin, QKeyCombination(Qt::Key_F6));
        options.keys.set(KeyAction::Save, QKeyCombination(Qt::ControlModifier, Qt::Key_Comma)); // a comma in the INI
        options.keys.set(KeyAction::PinRotateLeft, QKeyCombination());
        options.keys.set(KeyAction::PinClose, QKeyCombination(Qt::ShiftModifier, Qt::Key_R)); // freed from 向左转 above
        options.save(file);
        QCOMPARE(keyIn(u"Pin"_s).toString(), u"F6"_s);
        QCOMPARE(keyIn(u"PinRotateLeft"_s).toString(), QString());
        QVERIFY(has(u"PinRotateLeft"_s));
        QVERIFY(!has(u"PinCopy"_s));
        const CaptureOptions back = CaptureOptions::load(file);
        QCOMPARE(back.keys.key(KeyAction::Pin), QKeyCombination(Qt::Key_F6));
        QCOMPARE(back.keys.key(KeyAction::Save), QKeyCombination(Qt::ControlModifier, Qt::Key_Comma));
        QCOMPARE(back.keys.key(KeyAction::PinClose), QKeyCombination(Qt::ShiftModifier, Qt::Key_R));
        QVERIFY(!back.keys.has(KeyAction::PinRotateLeft));
        QCOMPARE(back.keys, options.keys);

        // By hand: unquoted Ctrl+, (a list to QSettings), garbage, a key the capture uses, two on one key.
        {
            QSettings s(settled(file), QSettings::IniFormat);
            s.setValue(u"Capture/Keys/PinCopy"_s, u"Ctrl+Shift+Alt+Nonsense"_s);
            s.setValue(u"Capture/Keys/PinSave"_s, u"Up"_s); // the pin's own (moves it)
            s.setValue(u"Capture/Keys/PinTextPick"_s, u"F4"_s);
            s.setValue(u"Capture/Keys/PinFlipVertical"_s, u"F4"_s); // twice: the first keeps it
        }
        writeByHand(file, "Keys\\Save", "Ctrl+,");
        const CaptureOptions hand = CaptureOptions::load(file);
        QCOMPARE(hand.keys.key(KeyAction::Save), QKeyCombination(Qt::ControlModifier, Qt::Key_Comma));
        QCOMPARE(hand.keys.key(KeyAction::PinCopy), QKeyCombination(Qt::ControlModifier, Qt::Key_C));
        QCOMPARE(hand.keys.key(KeyAction::PinSave), QKeyCombination(Qt::ControlModifier, Qt::Key_S));
        QCOMPARE(hand.keys.key(KeyAction::PinTextPick), QKeyCombination(Qt::Key_F4));
        QCOMPARE(hand.keys.key(KeyAction::PinFlipVertical), QKeyCombination(Qt::Key_V));
        QVERIFY(!hand.keys.has(KeyAction::PinHang)); // its F4 was given away above: the user's choice stays
    }

    // The settings window's side: a key box's key taken or refused (and then
    // not stored), cleared, reset; each change told once. The plugin's own
    // hotkeys and (through the probe) other programs' are refused too.
    void keysFromTheSettingsWindow()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        ws::captureplugin::CaptureSettings settings(file);
        QSignalSpy changed(&settings, &ws::captureplugin::CaptureSettings::changed);
        const auto text = [&](const char* id) { return settings.captureKeys().value(QLatin1StringView(id)).toMap().value(u"text"_s).toString(); };
        const auto entry = [&](const char* id) { return settings.captureKeys().value(QLatin1StringView(id)).toMap(); };
        QCOMPARE(settings.captureKeys().size(), qsizetype(ws::capture::keys::kCount));
        QCOMPARE(text("Pin"), u"F3"_s);
        QVERIFY(!entry("Pin").value(u"changed"_s).toBool());

        // Refused: a letter the capture needs (S, the pointer), an arrow in a pin, a key another action has.
        QVERIFY(!settings.setCaptureKey(u"Save"_s, Qt::Key_S, 0).isEmpty());
        QVERIFY(!settings.setCaptureKey(u"PinCopy"_s, Qt::Key_Left, 0).isEmpty());
        QVERIFY(settings.setCaptureKey(u"PinCopy"_s, Qt::Key_T, 0).contains(u"选取文字"_s));
        QCOMPARE(changed.count(), 0);
        QCOMPARE(text("Save"), u"Ctrl+S"_s);

        // GitHub #455: a letter alone for the long screenshot, and back.
        QCOMPARE(text("Long"), u"Ctrl+L"_s);
        QVERIFY(settings.setCaptureKey(u"Long"_s, Qt::Key_L, 0).isEmpty());
        QCOMPARE(text("Long"), u"L"_s);
        QVERIFY(entry("Long").value(u"changed"_s).toBool());
        settings.resetCaptureKey(u"Long"_s);
        QCOMPARE(text("Long"), u"Ctrl+L"_s);
        changed.clear();

        // Taken: stored at once, told once.
        QVERIFY(settings.setCaptureKey(u"Save"_s, Qt::Key_S, int(Qt::ControlModifier | Qt::ShiftModifier)).isEmpty());
        QCOMPARE(changed.count(), 1);
        QCOMPARE(text("Save"), u"Ctrl+Shift+S"_s);
        QVERIFY(entry("Save").value(u"changed"_s).toBool());
        QCOMPARE(entry("Save").value(u"defaultText"_s).toString(), u"Ctrl+S"_s);
        QCOMPARE(CaptureOptions::load(file).keys.key(ws::capture::KeyAction::Save),
            QKeyCombination(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_S));

        // A modifier alone is no key; an unknown id nothing.
        QVERIFY(settings.setCaptureKey(u"Save"_s, Qt::Key_Control, int(Qt::ControlModifier)).isEmpty());
        QVERIFY(settings.setCaptureKey(u"Nothing"_s, Qt::Key_F5, 0).isEmpty());
        QCOMPARE(changed.count(), 1);

        // Cleared, then reset: none, then the default again (removed from the file).
        settings.clearCaptureKey(u"Pin"_s);
        QCOMPARE(changed.count(), 2);
        QCOMPARE(text("Pin"), QString());
        QVERIFY(!CaptureOptions::load(file).keys.has(ws::capture::KeyAction::Pin));
        settings.clearCaptureKey(u"Pin"_s);
        QCOMPARE(changed.count(), 2); // the same again: nothing
        settings.resetCaptureKey(u"Pin"_s);
        QCOMPARE(text("Pin"), u"F3"_s);
        QVERIFY(!QSettings(settled(file), QSettings::IniFormat).contains(u"Capture/Keys/Pin"_s));
        // A default another action took meanwhile: reset to none.
        QVERIFY(settings.setCaptureKey(u"PinTextPick"_s, Qt::Key_C, int(Qt::ControlModifier)).contains(u"复制"_s));
        settings.clearCaptureKey(u"PinCopy"_s);
        QVERIFY(settings.setCaptureKey(u"PinTextPick"_s, Qt::Key_C, int(Qt::ControlModifier)).isEmpty());
        settings.resetCaptureKey(u"PinCopy"_s);
        QCOMPARE(text("PinCopy"), QString());

        // The plugin's own hotkeys: refused by name, and shown as a conflict once one is set later.
        settings.setCaptureHotkey(u"Ctrl+Alt+A"_s);
        QVERIFY(settings.setCaptureKey(u"Pin"_s, Qt::Key_A, int(Qt::ControlModifier | Qt::AltModifier)).contains(u"开始截图"_s));
        QVERIFY(settings.setCaptureKey(u"Pin"_s, Qt::Key_F6, 0).isEmpty());
        QVERIFY(entry("Pin").value(u"conflict"_s).toString().isEmpty());
        settings.setCapturePresentHotkey(u"F6"_s);
        QVERIFY(entry("Pin").value(u"conflict"_s).toString().contains(u"演示"_s));

        // Other programs' (the probe): asked with RegisterHotKey's modifiers and key.
        unsigned askedModifiers = 0;
        unsigned askedKey = 0;
        settings.setHotkeyProbe([&](unsigned modifiers, unsigned vk) {
            askedModifiers = modifiers;
            askedKey = vk;
            return vk != 0x77; // F8 is held
        });
        QVERIFY(!settings.setCaptureKey(u"PinCollapse"_s, Qt::Key_F8, 0).isEmpty());
        QCOMPARE(askedKey, 0x77u);
        QVERIFY(settings.setCaptureKey(u"PinCollapse"_s, Qt::Key_K, int(Qt::ControlModifier | Qt::ShiftModifier)).isEmpty());
        QCOMPARE(askedModifiers, 2u | 4u); // MOD_CONTROL | MOD_SHIFT
        QCOMPARE(askedKey, unsigned('K'));
        QCOMPARE(text("PinCollapse"), u"Ctrl+Shift+K"_s);

        // #469: 贴到屏幕 may be the 贴图 hotkey (that hotkey pins the selection
        // while capturing), its own registration not asked about; any other key
        // still is, and another action's capture key on it is still refused.
        settings.setCaptureLastPinHotkey(u"F9"_s);
        askedKey = 0;
        QVERIFY(settings.setCaptureKey(u"Pin"_s, Qt::Key_F9, 0).isEmpty());
        QCOMPARE(askedKey, 0u);
        QCOMPARE(text("Pin"), u"F9"_s);
        QVERIFY(entry("Pin").value(u"conflict"_s).toString().isEmpty());
        QVERIFY(!settings.setCaptureKey(u"Save"_s, Qt::Key_F9, 0).isEmpty());
        settings.setCaptureKey(u"Pin"_s, Qt::Key_F12, 0);
        QVERIFY(settings.setCaptureKey(u"Save"_s, Qt::Key_F9, 0).contains(u"贴图"_s));
        settings.setCaptureLastPinHotkey(u"F10"_s); // set in the other order: no conflict either
        QVERIFY(settings.setCaptureKey(u"Pin"_s, Qt::Key_F11, 0).isEmpty());
        settings.setCaptureLastPinHotkey(u"F11"_s);
        QVERIFY(entry("Pin").value(u"conflict"_s).toString().isEmpty());

        // A pin hears keys, not characters: Shift+1 typed as "!" is Shift+1 there (the scan code says which key).
        QVERIFY(settings.setCaptureKey(u"PinFlipVertical"_s, Qt::Key_Exclam, int(Qt::ShiftModifier), 0x02).isEmpty());
        QCOMPARE(text("PinFlipVertical"), u"Shift+1"_s);
    }

    // 识别屏幕文字's hotkey (#198), Capture/OcrHotkey: none by default, kept
    // trimmed across a save; the same key as another of the plugin's hotkeys
    // is said (that one keeps it), and a capture or pin key on it is refused
    // or shown as a conflict, as for the others.
    void ocrHotkey()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        QVERIFY(CaptureOptions::load(file).ocrHotkey.isEmpty());
        QVERIFY(QSettings(settled(file), QSettings::IniFormat).contains(u"Capture/OcrHotkey"_s)); // written, so the file shows it

        ws::captureplugin::CaptureSettings settings(file);
        QSignalSpy changed(&settings, &ws::captureplugin::CaptureSettings::changed);
        QVERIFY(settings.ocrHotkeyClash().isEmpty()); // none set
        settings.setCaptureOcrHotkey(u" Ctrl+Alt+T "_s);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(settings.captureOcrHotkey(), u"Ctrl+Alt+T"_s);
        QCOMPARE(CaptureOptions::load(file).ocrHotkey, u"Ctrl+Alt+T"_s);
        settings.setCaptureOcrHotkey(u"Ctrl+Alt+T"_s);
        QCOMPARE(changed.count(), 1); // the same again: nothing
        QVERIFY(settings.ocrHotkeyClash().isEmpty());

        // The same key as the screenshot's (written another way), as PrtScn once it is taken.
        settings.setCaptureHotkey(u"Alt+Ctrl+T"_s);
        QVERIFY(settings.ocrHotkeyClash().contains(u"开始截图"_s));
        settings.setCaptureHotkey(u"F1"_s);
        QVERIFY(settings.ocrHotkeyClash().isEmpty());
        settings.setCaptureOcrHotkey(u"PrintScreen"_s);
        QVERIFY(settings.ocrHotkeyClash().isEmpty());
        settings.setCapturePrintScreen(true);
        QVERIFY(settings.ocrHotkeyClash().contains(u"PrtScn"_s));
        settings.setCapturePrintScreen(false);
        settings.setCapturePresentHotkey(u"F7"_s);
        settings.setCaptureOcrHotkey(u"F7"_s);
        QVERIFY(settings.ocrHotkeyClash().contains(u"演示"_s));
        settings.setCaptureOcrHotkey(u"F8"_s);

        // The capture's and the pins' keys: refused on it, a conflict once it is set later.
        QVERIFY(settings.setCaptureKey(u"Pin"_s, Qt::Key_F8, 0).contains(u"识别屏幕文字"_s));
        QVERIFY(settings.setCaptureKey(u"Pin"_s, Qt::Key_F9, 0).isEmpty());
        const auto conflict = [&] { return settings.captureKeys().value(u"Pin"_s).toMap().value(u"conflict"_s).toString(); };
        QVERIFY(conflict().isEmpty());
        settings.setCaptureOcrHotkey(u"F9"_s);
        QVERIFY(conflict().contains(u"识别屏幕文字"_s));
        settings.setCaptureOcrHotkey({});
        QVERIFY(conflict().isEmpty());
        QVERIFY(CaptureOptions::load(file).ocrHotkey.isEmpty());
    }

    // 截图翻译's hotkey (#356), Capture/TranslateHotkey: as 识别屏幕文字's, and
    // registered after it, so it is the one that gives way to the same key; the
    // 识别屏幕文字 key does not give way to it.
    void translateHotkey()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        QVERIFY(CaptureOptions::load(file).translateHotkey.isEmpty());
        QVERIFY(QSettings(settled(file), QSettings::IniFormat).contains(u"Capture/TranslateHotkey"_s));

        ws::captureplugin::CaptureSettings settings(file);
        QSignalSpy changed(&settings, &ws::captureplugin::CaptureSettings::changed);
        QVERIFY(settings.translateHotkeyClash().isEmpty()); // none set
        settings.setCaptureTranslateHotkey(u" Ctrl+Alt+Y "_s);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(settings.captureTranslateHotkey(), u"Ctrl+Alt+Y"_s);
        QCOMPARE(CaptureOptions::load(file).translateHotkey, u"Ctrl+Alt+Y"_s);
        settings.setCaptureTranslateHotkey(u"Ctrl+Alt+Y"_s);
        QCOMPARE(changed.count(), 1); // the same again: nothing
        QVERIFY(settings.translateHotkeyClash().isEmpty());

        // The same key as any other of the plugin's: said here (the other keeps it), written another way too.
        settings.setCaptureHotkey(u"Alt+Ctrl+Y"_s);
        QVERIFY(settings.translateHotkeyClash().contains(u"开始截图"_s));
        settings.setCaptureHotkey(u"F1"_s);
        QVERIFY(settings.translateHotkeyClash().isEmpty());
        settings.setCaptureOcrHotkey(u"Ctrl+Alt+Y"_s);
        QVERIFY(settings.translateHotkeyClash().contains(u"识别屏幕文字"_s));
        QVERIFY(settings.ocrHotkeyClash().isEmpty()); // it was there first
        settings.setCaptureOcrHotkey({});
        settings.setCapturePrintScreen(true);
        settings.setCaptureTranslateHotkey(u"PrintScreen"_s);
        QVERIFY(settings.translateHotkeyClash().contains(u"PrtScn"_s));
        settings.setCapturePrintScreen(false);
        settings.setCapturePresentHotkey(u"F7"_s);
        settings.setCaptureTranslateHotkey(u"F7"_s);
        QVERIFY(settings.translateHotkeyClash().contains(u"演示"_s));
        settings.setCaptureTranslateHotkey(u"F8"_s);

        // The capture's and the pins' keys: refused on it, a conflict once it is set later.
        QVERIFY(settings.setCaptureKey(u"Pin"_s, Qt::Key_F8, 0).contains(u"截图翻译"_s));
        QVERIFY(settings.setCaptureKey(u"Pin"_s, Qt::Key_F9, 0).isEmpty());
        const auto conflict = [&] { return settings.captureKeys().value(u"Pin"_s).toMap().value(u"conflict"_s).toString(); };
        QVERIFY(conflict().isEmpty());
        settings.setCaptureTranslateHotkey(u"F9"_s);
        QVERIFY(conflict().contains(u"截图翻译"_s));
        settings.setCaptureTranslateHotkey({});
        QVERIFY(conflict().isEmpty());
        QVERIFY(CaptureOptions::load(file).translateHotkey.isEmpty());
    }

    // 截图并直接贴图's hotkey (#450), Capture/PinCaptureHotkey: empty by default,
    // trimmed on save, clashes against earlier hotkeys, and blocks capture/pin keys.
    void pinCaptureHotkey()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        QVERIFY(CaptureOptions::load(file).pinCaptureHotkey.isEmpty());
        QVERIFY(QSettings(settled(file), QSettings::IniFormat).contains(u"Capture/PinCaptureHotkey"_s));

        ws::captureplugin::CaptureSettings settings(file);
        QSignalSpy changed(&settings, &ws::captureplugin::CaptureSettings::changed);
        QVERIFY(settings.pinCaptureHotkeyClash().isEmpty());
        settings.setCapturePinCaptureHotkey(u" Ctrl+Alt+P "_s);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(settings.capturePinCaptureHotkey(), u"Ctrl+Alt+P"_s);
        QCOMPARE(CaptureOptions::load(file).pinCaptureHotkey, u"Ctrl+Alt+P"_s);
        settings.setCapturePinCaptureHotkey(u"Ctrl+Alt+P"_s);
        QCOMPARE(changed.count(), 1);
        QVERIFY(settings.pinCaptureHotkeyClash().isEmpty());

        settings.setCaptureHotkey(u"Alt+Ctrl+P"_s);
        QVERIFY(settings.pinCaptureHotkeyClash().contains(u"开始截图"_s));
        settings.setCaptureHotkey(u"F1"_s);
        QVERIFY(settings.pinCaptureHotkeyClash().isEmpty());
        settings.setCaptureTranslateHotkey(u"Ctrl+Alt+P"_s);
        QVERIFY(settings.pinCaptureHotkeyClash().contains(u"截图翻译"_s));
        QVERIFY(settings.translateHotkeyClash().isEmpty());
        settings.setCaptureTranslateHotkey({});
        settings.setCapturePinCaptureHotkey(u"F8"_s);

        QVERIFY(settings.setCaptureKey(u"Pin"_s, Qt::Key_F8, 0).contains(u"截图并直接贴图"_s));
        QVERIFY(settings.setCaptureKey(u"Pin"_s, Qt::Key_F9, 0).isEmpty());
        const auto conflict = [&] { return settings.captureKeys().value(u"Pin"_s).toMap().value(u"conflict"_s).toString(); };
        QVERIFY(conflict().isEmpty());
        settings.setCapturePinCaptureHotkey(u"F9"_s);
        QVERIFY(conflict().contains(u"截图并直接贴图"_s));
        settings.setCapturePinCaptureHotkey({});
        QVERIFY(conflict().isEmpty());
        QVERIFY(CaptureOptions::load(file).pinCaptureHotkey.isEmpty());
    }

    // 截图并直接复制's hotkey (#612), Capture/CopyCaptureHotkey: none by default,
    // trimmed, kept; the last of the plugin's hotkeys registered, so a key
    // another of them has stays that one's, and a key of the capture that is
    // the same is told so.
    void copyCaptureHotkey()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        QVERIFY(CaptureOptions::load(file).copyCaptureHotkey.isEmpty());
        QVERIFY(QSettings(settled(file), QSettings::IniFormat).contains(u"Capture/CopyCaptureHotkey"_s));

        ws::captureplugin::CaptureSettings settings(file);
        QSignalSpy changed(&settings, &ws::captureplugin::CaptureSettings::changed);
        QVERIFY(settings.copyCaptureHotkeyClash().isEmpty());
        settings.setCaptureCopyCaptureHotkey(u" F2 "_s);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(settings.captureCopyCaptureHotkey(), u"F2"_s);
        QCOMPARE(CaptureOptions::load(file).copyCaptureHotkey, u"F2"_s);
        QVERIFY(settings.copyCaptureHotkeyClash().isEmpty());

        // The capture's own key, or 截图并直接贴图's: theirs, and this row says whose.
        settings.setCaptureHotkey(u"F2"_s);
        QVERIFY(settings.copyCaptureHotkeyClash().contains(u"开始截图"_s));
        settings.setCaptureHotkey(u"F1"_s);
        settings.setCapturePinCaptureHotkey(u"F2"_s);
        QVERIFY(settings.copyCaptureHotkeyClash().contains(u"截图并直接贴图"_s));
        QVERIFY(settings.pinCaptureHotkeyClash().isEmpty());
        settings.setCapturePinCaptureHotkey({});
        QVERIFY(settings.copyCaptureHotkeyClash().isEmpty());

        QVERIFY(settings.setCaptureKey(u"Pin"_s, Qt::Key_F2, 0).contains(u"截图并直接复制"_s));

        // What went wrong registering it is this row's alone.
        QSignalSpy problems(&settings, &ws::captureplugin::CaptureSettings::problemsChanged);
        ws::captureplugin::CaptureSettings::Problems said = settings.problems();
        said.copyCaptureHotkey = u"taken"_s;
        settings.setProblems(said);
        QCOMPARE(problems.count(), 1);
        QCOMPARE(settings.captureCopyCaptureHotkeyError(), u"taken"_s);
        QVERIFY(settings.capturePinCaptureHotkeyError().isEmpty());
        settings.setProblems(said);
        QCOMPARE(problems.count(), 1);

        settings.setCaptureCopyCaptureHotkey({});
        QVERIFY(CaptureOptions::load(file).copyCaptureHotkey.isEmpty());
    }

    // 贴图历史记录保留张数与恢复顺序 (#446): defaults (20, "closed"), clamping, validation.
    void pinHistorySettings()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        const CaptureOptions fresh = CaptureOptions::load(file);
        QCOMPARE(fresh.pinHistoryCount, 20);
        QCOMPARE(fresh.pinHistoryOrder, u"closed"_s);
        QCOMPARE(fresh.pinSource, u"all"_s);

        ws::captureplugin::CaptureSettings settings(file);
        QCOMPARE(settings.capturePinHistoryCount(), 20);
        QCOMPARE(settings.capturePinHistoryOrder(), u"closed"_s);
        QCOMPARE(settings.capturePinSource(), u"all"_s);
        settings.setCapturePinHistoryCount(50);
        settings.setCapturePinHistoryOrder(u"created"_s);
        settings.setCapturePinSource(u"no_text"_s);
        QCOMPARE(CaptureOptions::load(file).pinHistoryCount, 50);
        QCOMPARE(CaptureOptions::load(file).pinHistoryOrder, u"created"_s);
        QCOMPARE(CaptureOptions::load(file).pinSource, u"no_text"_s);
        settings.setCapturePinSource(u"pins"_s);
        QCOMPARE(CaptureOptions::load(file).pinSource, u"pins"_s);
        QCOMPARE(settings.capturePinSource(), u"pins"_s);
        // 0.99.20 wrote "screenshots"; it migrates to closed pins only.
        settings.setCapturePinSource(u"screenshots"_s);
        QCOMPARE(CaptureOptions::load(file).pinSource, u"pins"_s);
        QCOMPARE(settings.capturePinSource(), u"pins"_s);

        // Out-of-range counts clamp; unknown order or source names are rejected / fall back.
        settings.setCapturePinHistoryCount(999);
        QCOMPARE(settings.capturePinHistoryCount(), 100);
        settings.setCapturePinHistoryCount(-5);
        QCOMPARE(settings.capturePinHistoryCount(), 0);
        settings.setCapturePinHistoryOrder(u"invalid"_s);
        QCOMPARE(settings.capturePinHistoryOrder(), u"created"_s); // unchanged
        settings.setCapturePinSource(u"invalid"_s);
        QCOMPARE(settings.capturePinSource(), u"pins"_s); // unchanged

        {
            QSettings ini(settled(file), QSettings::IniFormat);
            ini.setValue(u"Capture/PinHistoryCount"_s, 250);
            ini.setValue(u"Capture/PinHistoryOrder"_s, u"bogus"_s);
            ini.setValue(u"Capture/PinSource"_s, u"bogus"_s);
        }
        const CaptureOptions loaded = CaptureOptions::load(file);
        QCOMPARE(loaded.pinHistoryCount, 100);
        QCOMPARE(loaded.pinHistoryOrder, u"closed"_s);
        QCOMPARE(loaded.pinSource, u"all"_s);

        {
            QSettings ini(settled(file), QSettings::IniFormat);
            ini.setValue(u"Capture/PinSource"_s, u" SCREENSHOTS "_s);
        }
        QCOMPARE(CaptureOptions::load(file).pinSource, u"pins"_s);
    }

    // The mouse buttons (#46): the old behaviour by default, kept across a
    // save, and a name not known (or "back" on a button that cannot step
    // back) falls to the default.
    void mouseActions()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        const CaptureOptions fresh = CaptureOptions::load(file);
        QCOMPARE(fresh.mouseDoubleLeft, u"copy"_s);
        QCOMPARE(fresh.mouseRight, u"back"_s);
        QCOMPARE(fresh.mouseMiddle, u"none"_s);
        QCOMPARE(fresh.mouseBack, u"none"_s);
        QCOMPARE(fresh.mouseForward, u"none"_s);
        QVERIFY(!fresh.pinOnCopy);

        CaptureOptions o = fresh;
        o.mouseDoubleLeft = u"save"_s;
        o.mouseRight = u"cancel"_s;
        o.mouseMiddle = u"copypin"_s;
        o.pinOnCopy = true;
        o.mouseBack = u"ocr"_s;
        o.mouseForward = u"copy"_s;
        o.save(file);
        const CaptureOptions back = CaptureOptions::load(file);
        QCOMPARE(back.mouseDoubleLeft, u"save"_s);
        QCOMPARE(back.mouseRight, u"cancel"_s);
        QCOMPARE(back.mouseMiddle, u"copypin"_s);
        QVERIFY(back.pinOnCopy);
        QCOMPARE(back.mouseBack, u"ocr"_s);
        QCOMPARE(back.mouseForward, u"copy"_s);

        {
            QSettings ini(settled(file), QSettings::IniFormat);
            ini.setValue(u"Capture/MouseDoubleLeft"_s, u"back"_s);
            ini.setValue(u"Capture/MouseRight"_s, u"Back"_s);
            ini.setValue(u"Capture/MouseMiddle"_s, u"nonsense"_s);
        }
        const CaptureOptions odd = CaptureOptions::load(file);
        QCOMPARE(odd.mouseDoubleLeft, u"copy"_s);
        QCOMPARE(odd.mouseRight, u"back"_s);
        QCOMPARE(odd.mouseMiddle, u"none"_s);
    }

    // The toolbar's buttons put in another order (#579): kept as "row|row",
    // nothing kept for the toolbar's own order, and whatever a hand wrote
    // comes out with every button once.
    void toolbarOrder()
    {
        namespace toolbar = ws::capture::toolbar;
        const toolbar::Rows own = toolbar::defaultRows();
        QCOMPARE(own[0], (QStringList {u"rect"_s, u"ellipse"_s, u"arrow"_s, u"pen"_s, u"text"_s, u"number"_s, u"mosaic"_s,
                             u"eraser"_s, u"undo"_s, u"redo"_s, u"round"_s, u"pin"_s, u"hang"_s, u"save"_s, u"cancel"_s,
                             u"copy"_s}));
        QCOMPARE(own[1], (QStringList {u"line"_s, u"marker"_s, u"spotlight"_s, u"ocr"_s, u"table"_s, u"formula"_s,
                             u"translate"_s, u"qr"_s, u"long"_s, u"record"_s, u"delay"_s, u"cursor"_s, u"collage"_s, u"help"_s}));
        QCOMPARE(toolbar::rowsFrom({}), own);
        QCOMPARE(CaptureOptions::normalizedToolbarOrder({}), QString());
        QCOMPARE(CaptureOptions::normalizedToolbarOrder(toolbar::joined(own)), QString()); // its own order: nothing to keep

        // 复制 first, 长截图 brought up into the first row: the rest stay as they were.
        toolbar::Rows moved = own;
        moved[0].removeAll(u"copy"_s);
        moved[0].prepend(u"copy"_s);
        moved[1].removeAll(u"long"_s);
        moved[0].append(u"long"_s);
        const QString text = toolbar::joined(moved);
        QCOMPARE(CaptureOptions::normalizedToolbarOrder(text), text);
        QCOMPARE(toolbar::rowsFrom(text), moved);

        // By hand: only what was named is placed, in that order; unknown ids
        // and repeats go, a third row joins the second, and the buttons not
        // named follow in the rows they have by themselves.
        const toolbar::Rows typed = toolbar::rowsFrom(u" Copy , pen,bogus,copy | ocr | rect, ocr "_s);
        QCOMPARE(typed[0].first(2), (QStringList {u"copy"_s, u"pen"_s}));
        QCOMPARE(typed[1].first(3), (QStringList {u"ocr"_s, u"table"_s, u"rect"_s}));
        QStringList all = typed[0] + typed[1];
        QCOMPARE(all.size(), qsizetype(toolbar::kButtons.size()));
        QCOMPARE(all.removeDuplicates(), 0);
        QVERIFY(typed[0].indexOf(u"ellipse"_s) > 1 && typed[1].contains(u"help"_s) && !typed[0].contains(u"rect"_s));
        // An order saved before 识别表格 had a button (#645): it comes after
        // 识别文字, in the row that one was moved to, not at an end.
        toolbar::Rows older = own;
        older[1].removeAll(u"table"_s);
        older[1].removeAll(u"ocr"_s);
        older[0].insert(1, u"ocr"_s);
        const toolbar::Rows updated = toolbar::rowsFrom(toolbar::joined(older));
        QCOMPARE(updated[0].mid(1, 2), (QStringList {u"ocr"_s, u"table"_s}));
        QVERIFY(!updated[1].contains(u"table"_s));
        // One saved before the eraser: it comes after 打码, in the row that one is in.
        toolbar::Rows before = own;
        before[0].removeAll(u"eraser"_s);
        before[0].removeAll(u"mosaic"_s);
        before[1].prepend(u"mosaic"_s);
        QCOMPARE(toolbar::rowsFrom(toolbar::joined(before))[1].first(2), (QStringList {u"mosaic"_s, u"eraser"_s}));
        // One saved before the cursor toggle (#758): it comes after 延时, in the row that one is in.
        toolbar::Rows beforeCursor = own;
        beforeCursor[1].removeAll(u"cursor"_s);
        beforeCursor[1].removeAll(u"delay"_s);
        beforeCursor[0].prepend(u"delay"_s);
        QCOMPARE(toolbar::rowsFrom(toolbar::joined(beforeCursor))[0].first(2), (QStringList {u"delay"_s, u"cursor"_s}));
        // Where the user put it since is where it stays.
        toolbar::Rows apart = own;
        apart[1].removeAll(u"table"_s);
        apart[0].prepend(u"table"_s);
        QCOMPARE(toolbar::rowsFrom(toolbar::joined(apart)), apart);
        // Everything in one row is an order too; the other row is then empty.
        const QString oneRow = (own[0] + own[1]).join(u',') + u'|';
        QCOMPARE(CaptureOptions::normalizedToolbarOrder(oneRow), oneRow);
        QVERIFY(toolbar::rowsFrom(oneRow)[1].isEmpty());

        // Saved and read back; written by hand with no quotes, the commas make it a list to QSettings.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        CaptureOptions o = CaptureOptions::load(file);
        o.toolbarOrder = text;
        o.save(file);
        QCOMPARE(CaptureOptions::load(file).toolbarOrder, text);
        writeByHand(file, "ToolbarOrder", "copy,pen|ocr");
        const toolbar::Rows read = toolbar::rowsFrom(CaptureOptions::load(file).toolbarOrder);
        QCOMPARE(read[0].first(2), (QStringList {u"copy"_s, u"pen"_s}));
        QCOMPARE(read[1].first(), u"ocr"_s);
    }

    // 同类按钮合在一起 (GitHub #790): each family is one place, the first of
    // it in the user's own order; a button left off is none of it.
    void toolbarFamilies()
    {
        namespace toolbar = ws::capture::toolbar;
        const toolbar::Rows own = toolbar::inFamilies(toolbar::defaultRows(), {});
        QCOMPARE(own[0], (QStringList {u"rect+ellipse"_s, u"arrow+line"_s, u"pen+marker"_s, u"text"_s, u"number"_s, u"mosaic"_s,
                             u"eraser"_s, u"undo"_s, u"redo"_s, u"round"_s, u"pin"_s, u"hang"_s, u"save"_s, u"cancel"_s, u"copy"_s}));
        QCOMPARE(own[1], (QStringList {u"spotlight"_s, u"ocr+table+formula+qr"_s, u"translate"_s, u"long"_s, u"record"_s, u"delay"_s,
                             u"cursor"_s, u"collage"_s, u"help"_s}));
        // 二维码 first in the first row, the line before the arrow, and 椭圆, 表格 left off.
        const toolbar::Rows moved = toolbar::inFamilies(toolbar::rowsFrom(u"qr,line,pen|ocr,arrow"_s), {u"ellipse"_s, u"table"_s});
        QCOMPARE(moved[0].first(3), (QStringList {u"qr+ocr+formula"_s, u"line+arrow"_s, u"pen+marker"_s}));
        QVERIFY(moved[0].contains(u"rect"_s) && moved[0].contains(u"ellipse"_s) && moved[1].contains(u"table"_s)); // the toolbar leaves those two off itself
        // Every button is there once.
        for (const toolbar::Rows& rows : {own, moved}) {
            QStringList all = (rows[0] + rows[1]).join(u'+').split(u'+');
            QCOMPARE(all.size(), qsizetype(toolbar::kButtons.size()));
            QCOMPARE(all.removeDuplicates(), 0);
        }
    }

    // The OCR choices of the mouse buttons and the toolbar's buttons left
    // off (#57), stage 7's options and smart redaction's.
    void toolbarStageSevenAndRedaction()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        const CaptureOptions fresh = CaptureOptions::load(file);
        QVERIFY(fresh.toolbarHidden.isEmpty()); // all shown
        QVERIFY(fresh.toolbarOrder.isEmpty()); // in the toolbar's own order
        QVERIFY(!fresh.toolbarFamilies); // each button in a place of its own
        QVERIFY(!fresh.toolbarFoldSecondRow); // both rows shown by default

        CaptureOptions o = fresh;
        o.mouseDoubleLeft = u"ocrcopy"_s;
        o.mouseMiddle = u"ocrsearch"_s;
        o.mouseBack = u"ocrweb"_s;
        o.toolbarHidden = u"pin,redo,help"_s;
        o.save(file);
        QCOMPARE(QSettings(settled(file), QSettings::IniFormat).value(u"Capture/ToolbarHidden"_s).toString(), u"pin,redo,help"_s);
        const CaptureOptions back = CaptureOptions::load(file);
        QCOMPARE(back.mouseDoubleLeft, u"ocrcopy"_s);
        QCOMPARE(back.mouseMiddle, u"ocrsearch"_s);
        QCOMPARE(back.mouseBack, u"ocrweb"_s);
        QCOMPARE(back.toolbarHidden, u"redo,pin,help"_s); // the toolbar's order

        // Unknown ids, repeats, case and blanks are cleaned on the way in.
        QCOMPARE(CaptureOptions::normalizedToolbarHidden(u" Cancel, OCR ,nonsense,cancel,,undo "_s), u"undo,cancel,ocr"_s);
        QCOMPARE(CaptureOptions::normalizedToolbarHidden(u"nothing"_s), QString());
        // A tool can be left off as well (#579): its key still picks it.
        QCOMPARE(CaptureOptions::normalizedToolbarHidden(u"spotlight,rect"_s), u"rect,spotlight"_s);
        {
            QSettings ini(settled(file), QSettings::IniFormat);
            ini.setValue(u"Capture/ToolbarHidden"_s, u"copy,save,bogus,copy"_s);
            ini.setValue(u"Capture/MouseRight"_s, u"ocrweb"_s);
        }
        const CaptureOptions odd = CaptureOptions::load(file);
        QCOMPARE(odd.toolbarHidden, u"save,copy"_s);
        QCOMPARE(odd.mouseRight, u"ocrweb"_s);
        // Written by hand with no quotes, "ocr,undo" is a list to QSettings: still read.
        writeByHand(file, "ToolbarHidden", "ocr,undo");
        CaptureOptions typed = CaptureOptions::load(file);
        QCOMPARE(typed.toolbarHidden, u"undo,ocr"_s);

        QVERIFY(!typed.cursor && typed.controlsUia && typed.delay == 5);
        QVERIFY(!typed.keepTool && typed.lastTools.isEmpty()); // 选好区域后直接拿起上次的工具: off, no tool yet
        QVERIFY(!typed.gridLines);
        QCOMPARE(typed.lineWeight, u"thin"_s);
        QCOMPARE(typed.windowAction, u"copy"_s); // 截当前窗口 / 截当前屏幕: copied at once
        QCOMPARE(typed.screenAction, u"copy"_s);
        QCOMPARE(CaptureOptions::normalizedWholeAction(u" Pin "_s), u"pin"_s);
        QCOMPARE(CaptureOptions::normalizedWholeAction(u"none"_s), u"none"_s);
        QCOMPARE(CaptureOptions::normalizedWholeAction(u"something"_s), u"copy"_s);
        typed.windowAction = u"none"_s;
        typed.screenAction = u"save"_s;
        typed.gridLines = true;
        typed.lineWeight = u"thick"_s;
        typed.keepTool = true;
        typed.lastTools = {u"arrow"_s, u"rect"_s};
        typed.toolbarFamilies = true;
        typed.toolbarFoldSecondRow = true;
        QCOMPARE(typed.colorFormat, u"hex"_s);
        QVERIFY(typed.pinsHotkey.isEmpty() && typed.pinsRestoreHotkey.isEmpty());
        QCOMPARE(typed.pinDoubleClick, u"reset"_s);
        typed.cursor = true;
        typed.controlsUia = false;
        typed.delay = 10;
        typed.colorFormat = u"hsl"_s;
        typed.pinsHotkey = u"Ctrl+Alt+H"_s;
        typed.pinsRestoreHotkey = u"Ctrl+Alt+J"_s;
        typed.pinDoubleClick = u"close"_s;
        typed.save(file);
        const CaptureOptions seven = CaptureOptions::load(file);
        QVERIFY(seven.cursor && !seven.controlsUia);
        QVERIFY(seven.keepTool && seven.gridLines);
        QCOMPARE(seven.lineWeight, u"thick"_s);
        QCOMPARE(seven.windowAction, u"none"_s);
        QCOMPARE(seven.screenAction, u"save"_s);
        QCOMPARE(seven.lastTools, (QStringList {u"arrow"_s, u"rect"_s}));
        QVERIFY(seven.toolbarFamilies);
        QVERIFY(seven.toolbarFoldSecondRow);
        QCOMPARE(seven.delay, 10);
        QCOMPARE(seven.colorFormat, u"hsl"_s);
        QCOMPARE(seven.pinsHotkey, u"Ctrl+Alt+H"_s);
        QCOMPARE(seven.pinsRestoreHotkey, u"Ctrl+Alt+J"_s);
        QCOMPARE(seven.pinDoubleClick, u"close"_s);
        {
            QSettings ini(settled(file), QSettings::IniFormat);
            ini.setValue(u"Capture/DelaySeconds"_s, 7);
            ini.setValue(u"Capture/ColorFormat"_s, u"cmyk"_s);
            ini.setValue(u"Capture/PinDoubleClick"_s, u"explode"_s);
        }
        const CaptureOptions odd7 = CaptureOptions::load(file);
        QCOMPARE(odd7.delay, 5);
        QCOMPARE(odd7.colorFormat, u"hex"_s);
        {
            QSettings ini(settled(file), QSettings::IniFormat);
            ini.setValue(u"Capture/ColorFormat"_s, u" HexBare "_s); // HEX without the #
        }
        QCOMPARE(CaptureOptions::load(file).colorFormat, u"hexbare"_s);
        QCOMPARE(odd7.pinDoubleClick, u"reset"_s);

        QVERIFY(typed.smartPrescan && !typed.smartIpMac && !typed.smartAllText);
        QVERIFY(typed.smartWords.isEmpty());
        typed.smartPrescan = false;
        typed.smartWords = u"Atlas,客户甲"_s;
        typed.save(file);
        const CaptureOptions words = CaptureOptions::load(file);
        QVERIFY(!words.smartPrescan);
        QCOMPARE(words.smartWords, u"Atlas,客户甲"_s);
        writeByHand(file, "SmartWords", "Atlas, Beta;Atlas");
        QCOMPARE(CaptureOptions::load(file).smartWords, u"Atlas,Beta"_s);
        QCOMPARE(CaptureOptions::normalizedSmartWords(u"a，b、c；d\n e ,a"_s), (QStringList {u"a"_s, u"b"_s, u"c"_s, u"d"_s, u"e"_s}));
    }

    // Pin groups and group cycle hotkey (#451): INI round-trip (with commas in JSON),
    // add/rename/remove/select Q_INVOKABLEs, and hotkey clash detection.
    void pinGroupSettings()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        ws::captureplugin::CaptureSettings settings(file);

        QCOMPARE(settings.capturePinGroups().size(), 1);
        QVERIFY(!settings.capturePinGroupsShowAll());
        QVERIFY(settings.capturePinGroupHotkey().isEmpty());

        QVERIFY(settings.addPinGroup(u"工作"_s).isEmpty());
        QVERIFY(settings.addPinGroup(u"设计参考"_s).isEmpty());
        QVERIFY(!settings.addPinGroup(u"工作"_s).isEmpty()); // duplicate refused
        QCOMPARE(settings.capturePinGroups().size(), 3);

        const QString workId = settings.capturePinGroups().at(1).toMap().value(u"id"_s).toString();
        QVERIFY(!workId.isEmpty());
        QVERIFY(settings.renamePinGroup(workId, u"日常工作"_s).isEmpty());
        settings.selectPinGroup(workId);
        settings.setCapturePinGroupHotkey(u"Ctrl+Alt+G"_s);

        // Reload from capture.ini: JSON with commas survives QSettings::IniFormat cleanly.
        const CaptureOptions reloaded = CaptureOptions::load(file);
        QCOMPARE(reloaded.pinGroupHotkey, u"Ctrl+Alt+G"_s);
        QCOMPARE(reloaded.activePinGroup, workId);
        ws::capture::PinGroupStore store;
        store.loadGroups(reloaded.pinGroups);
        QCOMPARE(store.customGroups().size(), std::size_t {2});
        QCOMPARE(store.nameOf(workId), u"日常工作"_s);

        // Show-all token persists cleanly.
        settings.selectPinGroup(u"*"_s);
        QVERIFY(settings.capturePinGroupsShowAll());
        QCOMPARE(CaptureOptions::load(file).activePinGroup, u"*"_s);

        // Removing a group persists and resets if active.
        settings.selectPinGroup(workId);
        settings.removePinGroup(workId);
        QCOMPARE(settings.capturePinGroups().size(), 2);
        QCOMPARE(CaptureOptions::load(file).activePinGroup, QString());

        // Hotkey clash detection with existing hotkeys.
        settings.setCaptureLastPinHotkey(u"Ctrl+Alt+G"_s);
        QVERIFY(!settings.pinGroupHotkeyClash().isEmpty());
        settings.setCapturePinGroupHotkey(u"Ctrl+Alt+Shift+G"_s);
        QVERIFY(settings.pinGroupHotkeyClash().isEmpty());

        // Pin history window hotkey (#868): persists cleanly and detects self-clashes.
        settings.setCapturePinHistoryHotkey(u"Ctrl+Alt+H"_s);
        QCOMPARE(CaptureOptions::load(file).pinHistoryHotkey, u"Ctrl+Alt+H"_s);
        QVERIFY(settings.pinHistoryHotkeyClash().isEmpty());
        settings.setCapturePinHistoryHotkey(u"Ctrl+Alt+G"_s);
        QVERIFY(!settings.pinHistoryHotkeyClash().isEmpty());
        settings.setCapturePinHistoryHotkey(u"Ctrl+Alt+H"_s);
        QVERIFY(settings.pinHistoryHotkeyClash().isEmpty());
    }

    // OCR result card settings & dismissal rules (#531): show switch, auto-hide
    // duration (0 / 2 / 4 seconds, default 2), INI round-trip, and outside-click /
    // foreground-change decision helpers.
    // 晾衣绳 ([Capture] Line, LineEdge, LinePeek, LineCount): on by default,
    // 12 pictures; only 6, 12 and 20 are counts.
    void lineOptions()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        const CaptureOptions fresh = CaptureOptions::load(file);
        QVERIFY(fresh.line && fresh.lineEdge && fresh.linePeek);
        QVERIFY(!fresh.lineAuto); // only what the user sends there hangs, unless they ask for every screenshot
        QVERIFY(fresh.lineZoom); // a picture rested on is shown larger (GitHub #596), unless turned off
        QCOMPARE(fresh.lineCount, 12);

        ws::captureplugin::CaptureSettings settings(file);
        QSignalSpy changed(&settings, &ws::captureplugin::CaptureSettings::changed);
        settings.setCaptureLineCount(20);
        settings.setCaptureLineCount(7); // not a count: ignored
        QCOMPARE(changed.count(), 1);
        QCOMPARE(settings.captureLineCount(), 20);
        settings.setCaptureLineEdge(false);
        settings.setCaptureLinePeek(false);
        settings.setCaptureLine(false);
        QCOMPARE(changed.count(), 4);
        settings.setCaptureLineZoom(false);
        QCOMPARE(changed.count(), 5);
        const CaptureOptions saved = CaptureOptions::load(file);
        QVERIFY(!saved.line && !saved.lineEdge && !saved.linePeek && !saved.lineZoom);
        QCOMPARE(saved.lineCount, 20);

        {
            QSettings ini(settled(file), QSettings::IniFormat);
            ini.setValue(u"Capture/LineCount"_s, 500);
        }
        QCOMPARE(CaptureOptions::load(file).lineCount, 12);

        // A double click on a picture: the editing window unless chosen otherwise.
        QCOMPARE(fresh.lineDoubleClick, u"edit"_s);
        settings.setCaptureLineDoubleClick(u"pin"_s);
        settings.setCaptureLineDoubleClick(u"delete"_s); // not a choice: ignored
        QCOMPARE(CaptureOptions::load(file).lineDoubleClick, u"pin"_s);
        {
            QSettings ini(settled(file), QSettings::IniFormat);
            ini.setValue(u"Capture/LineDoubleClick"_s, u"whatever"_s);
        }
        QCOMPARE(CaptureOptions::load(file).lineDoubleClick, u"edit"_s);

        // Every screenshot copied, saved or pinned as well ([Capture] LineAuto on): kept, when asked for.
        {
            const QString own = dir.filePath(u"auto.ini"_s);
            ws::captureplugin::CaptureSettings picked(own);
            QSignalSpy told(&picked, &ws::captureplugin::CaptureSettings::changed);
            picked.setCaptureLineAuto(true);
            picked.setCaptureLineAuto(true);
            QCOMPARE(told.count(), 1);
            const CaptureOptions kept = CaptureOptions::load(own);
            QVERIFY(kept.line && kept.lineAuto);
            // 挂到晾衣绳 is a mouse button's choice as well, and has its keys.
            picked.setCaptureMouseMiddle(u"hang"_s);
            QCOMPARE(CaptureOptions::load(own).mouseMiddle, u"hang"_s);
            QCOMPARE(kept.keys.text(ws::capture::KeyAction::Hang), u"F4"_s);
            QCOMPARE(kept.keys.text(ws::capture::KeyAction::PinHang), u"F4"_s);
        }
        // A key the user gave to another action before 挂到晾衣绳 existed: theirs stays, the new one has none.
        {
            const QString own = dir.filePath(u"taken.ini"_s);
            {
                QSettings ini(own, QSettings::IniFormat);
                ini.setValue(u"Capture/Keys/Pin"_s, u"F4"_s);
            }
            const CaptureOptions taken = CaptureOptions::load(own);
            QCOMPARE(taken.keys.text(ws::capture::KeyAction::Pin), u"F4"_s);
            QVERIFY(!taken.keys.has(ws::capture::KeyAction::Hang));
        }

        // How it looks: 玻璃丝 unless 麻绳木夹 is chosen.
        // The key held for the top edge ([Capture] LineKey): none unless chosen.
        QCOMPARE(fresh.lineKey, u"none"_s);
        settings.setCaptureLineKey(u"ctrl"_s);
        settings.setCaptureLineKey(u"alt"_s); // not a choice (letting go of it opens a menu): ignored
        QCOMPARE(CaptureOptions::load(file).lineKey, u"ctrl"_s);
        {
            QSettings ini(settled(file), QSettings::IniFormat);
            ini.setValue(u"Capture/LineKey"_s, u" Shift "_s);
        }
        QCOMPARE(CaptureOptions::load(file).lineKey, u"shift"_s);
        {
            QSettings ini(settled(file), QSettings::IniFormat);
            ini.setValue(u"Capture/LineKey"_s, u"whatever"_s);
        }
        QCOMPARE(CaptureOptions::load(file).lineKey, u"none"_s);

        QCOMPARE(fresh.lineStyle, u"glass"_s);
        settings.setCaptureLineStyle(u"twine"_s);
        settings.setCaptureLineStyle(u"film"_s); // not a choice: ignored
        QCOMPARE(CaptureOptions::load(file).lineStyle, u"twine"_s);
        {
            QSettings ini(settled(file), QSettings::IniFormat);
            ini.setValue(u"Capture/LineStyle"_s, u"whatever"_s);
        }
        QCOMPARE(CaptureOptions::load(file).lineStyle, u"glass"_s);
    }

    void ocrBubbleOptions()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        const CaptureOptions fresh = CaptureOptions::load(file);
        QVERIFY(fresh.ocrBubble);
        QCOMPARE(fresh.ocrBubbleSeconds, 2);

        ws::captureplugin::CaptureSettings settings(file);
        QVERIFY(settings.captureOcrBubble());
        QCOMPARE(settings.captureOcrBubbleSeconds(), 2);
        QSignalSpy changed(&settings, &ws::captureplugin::CaptureSettings::changed);

        settings.setCaptureOcrBubbleSeconds(4);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(settings.captureOcrBubbleSeconds(), 4);
        QCOMPARE(CaptureOptions::load(file).ocrBubbleSeconds, 4);

        settings.setCaptureOcrBubbleSeconds(4); // no-op
        QCOMPARE(changed.count(), 1);
        settings.setCaptureOcrBubbleSeconds(9); // invalid ignored
        QCOMPARE(changed.count(), 1);
        QCOMPARE(settings.captureOcrBubbleSeconds(), 4);

        settings.setCaptureOcrBubbleSeconds(0); // never auto-hide until outside click / close
        QCOMPARE(changed.count(), 2);
        QCOMPARE(CaptureOptions::load(file).ocrBubbleSeconds, 0);

        settings.setCaptureOcrBubble(false);
        QCOMPARE(changed.count(), 3);
        QVERIFY(!CaptureOptions::load(file).ocrBubble);

        // Read screen table hotkey: persisted independently and clash-checked against ocrHotkey.
        QVERIFY(settings.captureOcrTableHotkey().isEmpty());
        settings.setCaptureOcrHotkey(u"Ctrl+Alt+O"_s);
        settings.setCaptureOcrTableHotkey(u"Ctrl+Alt+O"_s);
        QCOMPARE(CaptureOptions::load(file).ocrTableHotkey, u"Ctrl+Alt+O"_s);
        QVERIFY(!settings.ocrTableHotkeyClash().isEmpty());
        settings.setCaptureOcrTableHotkey(u"Ctrl+Alt+B"_s);
        QVERIFY(settings.ocrTableHotkeyClash().isEmpty());
        QCOMPARE(CaptureOptions::load(file).ocrTableHotkey, u"Ctrl+Alt+B"_s);

        {
            QSettings ini(settled(file), QSettings::IniFormat);
            ini.setValue(u"Capture/OcrBubbleSeconds"_s, 99);
        }
        QCOMPARE(CaptureOptions::load(file).ocrBubbleSeconds, 2);

        // Outside-click rising edge and foreground switch rules.
        using W = ws::captureplugin::OcrBubbleWatch;
        QVERIFY(W::shouldDismissOnClick(false, true, false));
        QVERIFY(!W::shouldDismissOnClick(true, true, false));   // held drag/button: no repeat fire
        QVERIFY(!W::shouldDismissOnClick(false, false, false)); // no click
        QVERIFY(!W::shouldDismissOnClick(false, true, true));   // click inside bubble (pin/edit/drag)

        const HWND bubble = reinterpret_cast<HWND>(std::uintptr_t {0x100});
        const HWND appA = reinterpret_cast<HWND>(std::uintptr_t {0x200});
        const HWND appB = reinterpret_cast<HWND>(std::uintptr_t {0x300});
        QVERIFY(!W::shouldDismissOnForeground(bubble, appA, nullptr));
        QVERIFY(!W::shouldDismissOnForeground(bubble, appA, bubble));
        QVERIFY(!W::shouldDismissOnForeground(bubble, appA, appA));
        QVERIFY(!W::shouldDismissOnForeground(bubble, nullptr, appA));
        QVERIFY(W::shouldDismissOnForeground(bubble, appA, appB));
    }

    // 选区边框粗细 (GitHub #823): three that differ at every scaling, the handles still seen on the thickest.
    void selectionLineWeights()
    {
        using namespace ws::capture;
        for (const double dpr : {1.0, 1.25, 1.5, 1.75, 2.0, 3.0}) {
            const int thin = selectionLine(dpr), medium = selectionLine(dpr, LineWeight::Medium), thick = selectionLine(dpr, LineWeight::Thick);
            QVERIFY(thin < medium && medium < thick);
            for (const LineWeight weight : {LineWeight::Thin, LineWeight::Medium, LineWeight::Thick}) {
                const int side = selectionHandle(dpr, weight);
                QVERIFY(side % 2 == 1 && side / 2 > selectionLine(dpr, weight));
                QCOMPARE(lineWeightFromName(lineWeightName(weight)), weight);
            }
        }
        QCOMPARE(lineWeightFromName(u"bogus"_s), LineWeight::Thin);
    }

    // Win+Shift+S (GitHub #820) given back to Windows: no shortcut is that key any more, the others stay.
    void winShiftSGivenBack()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath(u"capture.ini"_s);
        ws::captureplugin::CaptureSettings settings(file);
        QVERIFY(!settings.winShiftSUsed());
        settings.setCaptureHotkey(u"Win+Shift+S"_s);
        settings.setCaptureOcrHotkey(u"Ctrl+Alt+O"_s);
        QVERIFY(settings.winShiftSUsed());
        QSignalSpy asked(&settings, &ws::captureplugin::CaptureSettings::winShiftSAsked);
        settings.giveBackWinShiftS();
        QCOMPARE(asked.size(), 1);
        QCOMPARE(asked.first().first().toString(), u"give_back"_s);
        QVERIFY(!settings.winShiftSUsed());
        QVERIFY(CaptureOptions::load(file).hotkey.isEmpty());
        QCOMPARE(CaptureOptions::load(file).ocrHotkey, u"Ctrl+Alt+O"_s);
    }

    // GitHub #761: hover outline transition speed setting and normalization.
    void hoverAnimationOption()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);

        QCOMPARE(CaptureOptions::load(file).hoverAnimation, u"normal"_s);
        QCOMPARE(CaptureOptions::normalizedHoverAnimation(u" FAST "_s), u"fast"_s);
        QCOMPARE(CaptureOptions::normalizedHoverAnimation(u"bogus"_s), u"normal"_s);

        ws::captureplugin::CaptureSettings settings(file);
        QCOMPARE(settings.captureHoverAnimation(), u"normal"_s);
        QSignalSpy changed(&settings, &ws::captureplugin::CaptureSettings::changed);

        settings.setCaptureHoverAnimation(u"fast"_s);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(CaptureOptions::load(file).hoverAnimation, u"fast"_s);

        settings.setCaptureHoverAnimation(u"slow"_s);
        QCOMPARE(changed.count(), 2);
        QCOMPARE(CaptureOptions::load(file).hoverAnimation, u"slow"_s);

        settings.setCaptureHoverAnimation(u"off"_s);
        QCOMPARE(changed.count(), 3);
        QCOMPARE(CaptureOptions::load(file).hoverAnimation, u"off"_s);

        settings.setCaptureHoverAnimation(u"off"_s); // no-op
        QCOMPARE(changed.count(), 3);

        {
            QSettings ini(settled(file), QSettings::IniFormat);
            ini.setValue(u"Capture/HoverAnimation"_s, u"warp"_s);
        }
        QCOMPARE(CaptureOptions::load(file).hoverAnimation, u"normal"_s);
    }

    // GitHub #778: custom screenshot filename template formatting, sanitization and persistence.
    void saveNameFormatAndTemplate()
    {
        using ws::capture::formatScreenshotStem;
        using ws::capture::uniqueScreenshotFileName;
        const QDateTime when(QDate(2026, 10, 19), QTime(9, 5, 7));

        // Default when empty
        QCOMPARE(formatScreenshotStem({}, {when, QSize(800, 600), u"Chrome"_s}), u"WinShun_20261019_090507"_s);
        // All placeholders expanded cleanly
        QCOMPARE(formatScreenshotStem(u"shot_{yyyy}-{MM}-{dd}_{HH}{mm}{ss}_{w}x{h}_{app}"_s,
                     {when, QSize(1920, 1080), u"WeChat"_s}),
            u"shot_2026-10-19_090507_1920x1080_WeChat"_s);
        QCOMPARE(formatScreenshotStem(u"{yy}{MM}{dd}_{HHmmss}.png"_s, {when, {}, {}}), u"261019_090507"_s);
        // Empty optional tokens collapse adjacent separators cleanly
        QCOMPARE(formatScreenshotStem(u"WinShun_{app}_{yyyyMMdd}_{HHmmss}"_s, {when, {}, {}}),
            u"WinShun_20261019_090507"_s);
        QCOMPARE(formatScreenshotStem(u"{app}_{yyyyMMdd}"_s, {when, {}, {}}), u"20261019"_s);
        QCOMPARE(formatScreenshotStem(u"WinShun_{w}x{h}_{HHmmss}"_s, {when, {}, {}}), u"WinShun_090507"_s);
        // Forbidden Windows chars sanitized; reserved DOS names prefixed; all-dots falls back
        QCOMPARE(formatScreenshotStem(u"a<b>c:d/e\\f|g?h*i"_s, {when, {}, {}}), u"a_b_c_d_e_f_g_h_i"_s);
        QCOMPARE(formatScreenshotStem(u"CON"_s, {when, {}, {}}), u"WinShun_CON"_s);
        QCOMPARE(formatScreenshotStem(u"nul.txt"_s, {when, {}, {}}), u"WinShun_nul.txt"_s);
        QCOMPARE(formatScreenshotStem(u"..."_s, {when, {}, {}}), u"WinShun_20261019_090507"_s);
        // Collision suffix preserves custom stem
        const QStringList taken {u"cap_Chrome_20261019.png"_s};
        QCOMPARE(uniqueScreenshotFileName(u"cap_{app}_{yyyyMMdd}"_s, {when, QSize(100, 100), u"Chrome"_s},
                     [&](const QString& n) { return taken.contains(n); }),
            u"cap_Chrome_20261019_1.png"_s);

        // #786 #9: past 9999 collisions, falls back to millisecond timestamp instead of overwriting _9999.
        const QString overflowName = uniqueScreenshotFileName(u"fixed"_s, {when, {}, {}},
            [](const QString& n) { return n == u"fixed.png" || (n.startsWith(u"fixed_") && n.size() <= 14); });
        QVERIFY(overflowName != u"fixed_9999.png");
        QVERIFY(overflowName.startsWith(u"fixed_"));
        QVERIFY(overflowName.endsWith(u".png"));

        // INI round-trip & preview
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        QCOMPARE(CaptureOptions::load(file).saveNameFormat, QString());

        ws::captureplugin::CaptureSettings settings(file);
        QCOMPARE(settings.captureSaveNameFormat(), QString());
        QVERIFY(settings.previewSaveName(u"bug_{w}x{h}_{app}"_s, u"png"_s).endsWith(u"bug_1920x1080_Chrome.png"_s));

        QSignalSpy changed(&settings, &ws::captureplugin::CaptureSettings::changed);
        settings.setCaptureSaveNameFormat(u"  proj_{yyyy}-{MM}-{dd}_{HHmmss}  "_s);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(CaptureOptions::load(file).saveNameFormat, u"proj_{yyyy}-{MM}-{dd}_{HHmmss}"_s);
    }

    // What 保存 writes: kept, a word it does not know is PNG, and a picture
    // past what the file can hold is one too.
    void saveFormatChosenOnceForAll()
    {
        using namespace ws::capture;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        QCOMPARE(CaptureOptions::load(file).savePrefs().format, SaveFormat::Png);
        ws::captureplugin::CaptureSettings settings(file);
        settings.setCaptureSaveFormat(u"webp"_s);
        QCOMPARE(CaptureOptions::load(file).savePrefs().format, SaveFormat::Webp);
        QVERIFY(settings.previewSaveName(u"a"_s, settings.captureSaveFormat()).endsWith(u"a.webp"_s));
        settings.setCaptureSaveFormat(u"jpg"_s);
        QCOMPARE(CaptureOptions::load(file).savePrefs().format, SaveFormat::Jpeg);
        settings.setCaptureSaveFormat(u"heic"_s);
        QCOMPARE(CaptureOptions::load(file).savePrefs().format, SaveFormat::Png);

        QCOMPARE(fittingFormat(SaveFormat::Webp, {1200, 16383}), SaveFormat::Webp);
        QCOMPARE(fittingFormat(SaveFormat::Webp, {1200, 16384}), SaveFormat::Png);
        QCOMPARE(fittingFormat(SaveFormat::Jpeg, {1200, 65535}), SaveFormat::Jpeg);
        QCOMPARE(fittingFormat(SaveFormat::Jpeg, {65536, 1200}), SaveFormat::Png);
        QCOMPARE(fittingFormat(SaveFormat::Pdf, {1200, 90000}), SaveFormat::Pdf);
    }

    // #786 #10: first 6 global hotkeys also detect self-clashes in exact registration order.
    void firstSixHotkeysSelfClashInRegistrationOrder()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        ws::captureplugin::CaptureSettings settings(dir.filePath(u"capture.ini"_s));
        settings.setCapturePrintScreen(true);
        settings.setCaptureHotkey(u"PrintScreen"_s);
        QVERIFY(settings.captureHotkeyClash().contains(u"PrtScn"_s));

        settings.setCaptureHotkey(u"Ctrl+Alt+A"_s);
        settings.setCapturePinsHotkey(u"Ctrl+Alt+A"_s);
        QVERIFY(settings.captureHotkeyClash().isEmpty());
        QVERIFY(settings.pinsHotkeyClash().contains(u"开始截图"_s));

        settings.setCapturePinsRestoreHotkey(u"Ctrl+Alt+A"_s);
        QVERIFY(settings.pinsRestoreHotkeyClash().contains(u"开始截图"_s));

        settings.setCapturePinsHotkey(u"Ctrl+Alt+P"_s);
        settings.setCaptureLastPinHotkey(u"Ctrl+Alt+P"_s);
        QVERIFY(settings.pinsHotkeyClash().isEmpty());
        QVERIFY(settings.lastPinHotkeyClash().contains(u"隐藏 / 显示全部贴图"_s));

        settings.setCapturePresentHotkey(u"Ctrl+Alt+P"_s);
        QVERIFY(settings.presentHotkeyClash().contains(u"隐藏 / 显示全部贴图"_s));
    }

    // GitHub #855: default screenshot corner radius persists and clamps out-of-range values.
    void defaultCornerRadiusPersistsAndClamps()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        QCOMPARE(CaptureOptions::load(file).cornerRadius, 0);

        ws::captureplugin::CaptureSettings settings(file);
        QCOMPARE(settings.captureCornerRadius(), 0);
        QSignalSpy changed(&settings, &ws::captureplugin::CaptureSettings::changed);
        settings.setCaptureCornerRadius(12);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(CaptureOptions::load(file).cornerRadius, 12);

        // Clamps above max and below zero both via setter and hand-edited INI.
        settings.setCaptureCornerRadius(999);
        QCOMPARE(settings.captureCornerRadius(), ws::capture::kMaxCornerRadius);
        settings.setCaptureCornerRadius(-5);
        QCOMPARE(settings.captureCornerRadius(), 0);
        QCOMPARE(CaptureOptions::load(file).cornerRadius, 0); // flush async write before raw QSettings edits

        {
            QSettings raw(file, QSettings::IniFormat);
            raw.setValue(u"Capture/CornerRadius"_s, 200);
            raw.sync();
        }
        QCOMPARE(CaptureOptions::load(file).cornerRadius, ws::capture::kMaxCornerRadius);
        {
            QSettings raw(file, QSettings::IniFormat);
            raw.setValue(u"Capture/CornerRadius"_s, -10);
            raw.sync();
        }
        QCOMPARE(CaptureOptions::load(file).cornerRadius, 0);
    }

    // GitHub #853: automatic screenshot saving defaults to off and persists cleanly.
    void autoSavePersists()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"capture.ini"_s);
        QCOMPARE(CaptureOptions::load(file).autoSave, false);

        ws::captureplugin::CaptureSettings settings(file);
        QCOMPARE(settings.captureAutoSave(), false);
        QSignalSpy changed(&settings, &ws::captureplugin::CaptureSettings::changed);
        settings.setCaptureAutoSave(true);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(settings.captureAutoSave(), true);
        QCOMPARE(CaptureOptions::load(file).autoSave, true);

        settings.setCaptureAutoSave(true); // no-op: no extra signal
        QCOMPARE(changed.count(), 1);

        settings.setCaptureAutoSave(false);
        QCOMPARE(changed.count(), 2);
        QCOMPARE(CaptureOptions::load(file).autoSave, false);
    }
};

QTEST_GUILESS_MAIN(CaptureSettingsTest)
#include "tst_capturesettings.moc"
