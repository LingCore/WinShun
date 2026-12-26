#include "CaptureSettings.h"

#include "FileNameTemplate.h"
#include "HeldFile.h"
#include "HoverMotion.h"
#include "RecordingFolder.h"
#include "ToolbarLayout.h"
#include "platform/HotkeyText.h"
#include "platform/IniStore.h"
#include "platform/Shell.h"

#include <QCoreApplication>
#include <QDir>
#include <QRegularExpression>
#include <QSettings>
#include <QTimer>
#include <QWindow>

#include <algorithm>
#include <utility>
#include <vector>

using namespace Qt::StringLiterals;

namespace ws::captureplugin {

namespace {

// A value that is not there is written, so the file shows what can be set.
template <typename T> T readOrDefault(QSettings& s, const QString& key, const T& fallback)
{
    if (!s.contains(key)) {
        s.setValue(key, fallback);
        return fallback;
    }
    // A number written by hand that is none ("abc", "1h"): the default, not 0.
    if constexpr (std::is_arithmetic_v<T> && !std::is_same_v<T, bool>) {
        QVariant value = s.value(key);
        return value.convert(QMetaType::fromType<T>()) ? value.value<T>() : fallback;
    } else {
        return s.value(key).value<T>();
    }
}

const QStringList& mouseActions()
{
    static const QStringList known {u"none"_s, u"copy"_s, u"copypin"_s, u"save"_s, u"pin"_s, u"ocr"_s, u"ocrcopy"_s,
        u"ocrsearch"_s, u"ocrweb"_s, u"ocrtranslate"_s, u"hang"_s, u"collage"_s, u"cancel"_s};
    return known;
}

// A hand-written "a,b" with no quotes reads back as a list (QSettings splits at commas).
QString listOrText(QSettings& s, const QString& key, const QString& fallback)
{
    const QVariant raw = s.value(key);
    if (raw.metaType().id() == QMetaType::QStringList)
        return raw.toStringList().join(u',');
    return raw.isValid() ? raw.toString() : fallback;
}

QString keySetting(const capture::keys::ActionInfo& a)
{
    return u"Capture/Keys/"_s + QLatin1StringView(a.id);
}

const capture::keys::ActionInfo* actionById(const QString& id)
{
    for (const capture::keys::ActionInfo& a : capture::keys::kActions) {
        if (id == QLatin1StringView(a.id))
            return &a;
    }
    return nullptr;
}

QString settingsTr(const char* text)
{
    return QCoreApplication::translate("ws::captureplugin::CaptureSettings", text);
}

// The plugin's global hotkeys with their names for the user (untranslated),
// in exact registration order (CaptureApp::applyHotkeys): earlier entries keep a duplicated key.
enum class HotkeySlot : std::size_t {
    PrintScreen,
    Capture,
    Pins,
    PinsRestore,
    LastPin,
    Present,
    Ocr,
    OcrTable,
    Translate,
    PinCapture,
    PinGroup,
    CopyCapture,
    PinHistory,
};

std::vector<std::pair<QString, const char*>> ownHotkeys(const CaptureOptions& o)
{
    return {
        {o.printScreen ? u"PrintScreen"_s : QString(), QT_TRANSLATE_NOOP("ws::captureplugin::CaptureSettings", "用 PrtScn 键截图")},
        {o.hotkey, QT_TRANSLATE_NOOP("ws::captureplugin::CaptureSettings", "开始截图")},
        {o.pinsHotkey, QT_TRANSLATE_NOOP("ws::captureplugin::CaptureSettings", "隐藏 / 显示全部贴图")},
        {o.pinsRestoreHotkey, QT_TRANSLATE_NOOP("ws::captureplugin::CaptureSettings", "找回穿透贴图")},
        {o.lastPinHotkey, QT_TRANSLATE_NOOP("ws::captureplugin::CaptureSettings", "贴图")},
        {o.presentHotkey, QT_TRANSLATE_NOOP("ws::captureplugin::CaptureSettings", "演示 / 白板")},
        {o.ocrHotkey, QT_TRANSLATE_NOOP("ws::captureplugin::CaptureSettings", "识别屏幕文字")},
        {o.ocrTableHotkey, QT_TRANSLATE_NOOP("ws::captureplugin::CaptureSettings", "识别屏幕表格")},
        {o.translateHotkey, QT_TRANSLATE_NOOP("ws::captureplugin::CaptureSettings", "截图翻译")},
        {o.pinCaptureHotkey, QT_TRANSLATE_NOOP("ws::captureplugin::CaptureSettings", "截图并直接贴图")},
        {o.pinGroupHotkey, QT_TRANSLATE_NOOP("ws::captureplugin::CaptureSettings", "切换贴图分组")},
        {o.copyCaptureHotkey, QT_TRANSLATE_NOOP("ws::captureplugin::CaptureSettings", "截图并直接复制")},
        {o.pinHistoryHotkey, QT_TRANSLATE_NOOP("ws::captureplugin::CaptureSettings", "打开历史贴图")},
    };
}

bool isWinShiftS(const QString& hotkey)
{
    return !hotkey.isEmpty() && hotkeys::normalized(hotkey) == hotkeys::normalized(u"Win+Shift+S"_s);
}

// Why the hotkey at `own[index]` cannot be registered too: one of those before it
// (registered first, they keep it) is the same key.
QString clashBefore(const std::vector<std::pair<QString, const char*>>& own, std::size_t index)
{
    const QString normal = hotkeys::normalized(own[index].first);
    if (normal.isEmpty())
        return {};
    for (std::size_t i = 0; i < index; ++i) {
        if (!own[i].first.isEmpty() && hotkeys::normalized(own[i].first) == normal)
            return QCoreApplication::translate("ws::captureplugin::CaptureSettings", "和“%1”的快捷键相同，请换一个。")
                .arg(settingsTr(own[i].second));
    }
    return {};
}

} // namespace

QString CaptureOptions::normalizedToolbarHidden(const QString& text)
{
    return capture::toolbar::normalizedHidden(text);
}

QString CaptureOptions::normalizedToolbarOrder(const QString& text)
{
    return capture::toolbar::normalizedOrder(text);
}

QString CaptureOptions::normalizedHoverAnimation(const QString& text)
{
    return capture::hoverSpeedName(capture::hoverSpeedFromName(text));
}

QString CaptureOptions::normalizedPinSource(const QString& text)
{
    const QString source = text.trimmed().toLower();
    if (source == u"screenshots"_s) // 0.99.20's screenshots-only choice now recalls closed pins
        return u"pins"_s;
    return source == u"no_text"_s || source == u"pins"_s ? source : u"all"_s;
}

// Words separated by commas (also the Chinese ones, semicolons, line breaks),
// each trimmed, none empty or twice.
QStringList CaptureOptions::normalizedSmartWords(const QString& text)
{
    static const QRegularExpression separators(u"[,;\\n\\r，、；]"_s);
    QStringList words;
    for (const QString& part : text.split(separators, Qt::SkipEmptyParts)) {
        const QString word = part.trimmed().left(64);
        if (!word.isEmpty() && !words.contains(word, Qt::CaseInsensitive))
            words.append(word);
    }
    return words;
}

CaptureOptions CaptureOptions::load(const QString& file, std::chrono::milliseconds patience)
{
    const CaptureOptions d;
    CaptureOptions o;
    ini::flush(file, std::chrono::seconds(3)); // what save() asked for, read back
    const bool held = fileHeld(QDir::toNativeSeparators(file).toStdWString(), patience);
    QSettings s(file, QSettings::IniFormat);
    if (held || s.status() == QSettings::AccessError) {
        o.unread = true; // and not one key asked of it: readOrDefault writes back those missing, which all are now
        return o;
    }
    o.hotkey = readOrDefault(s, u"Capture/Hotkey"_s, d.hotkey).trimmed();
    o.printScreen = readOrDefault(s, u"Capture/PrintScreen"_s, d.printScreen);
    o.guardedKeys = s.contains(u"Capture/GuardedKeys"_s)
        ? std::clamp(readOrDefault(s, u"Capture/GuardedKeys"_s, d.guardedKeys), 0, 2)
        : readOrDefault(s, u"Capture/PauseInFullScreen"_s, false) ? 2 : d.guardedKeys; // the switch it was
    o.printScreenBefore = readOrDefault(s, u"Capture/PrintScreenBefore"_s, d.printScreenBefore).trimmed();
    o.copyOnSelect = readOrDefault(s, u"Capture/CopyOnSelect"_s, d.copyOnSelect);
    o.keepTool = readOrDefault(s, u"Capture/KeepTool"_s, d.keepTool);
    o.gridLines = readOrDefault(s, u"Capture/GridLines"_s, d.gridLines);
    o.lineWeight = capture::lineWeightName(capture::lineWeightFromName(readOrDefault(s, u"Capture/LineWeight"_s, d.lineWeight)));
    o.windowAction = normalizedWholeAction(readOrDefault(s, u"Capture/WindowAction"_s, d.windowAction));
    o.screenAction = normalizedWholeAction(readOrDefault(s, u"Capture/ScreenAction"_s, d.screenAction));
    o.lastTools = listOrText(s, u"Capture/LastTool"_s, {}).split(u',', Qt::SkipEmptyParts); // one name before #790
    o.magnifier = readOrDefault(s, u"Capture/Magnifier"_s, d.magnifier);
    o.keyHints = readOrDefault(s, u"Capture/KeyHints"_s, d.keyHints);
    o.ocrBubble = readOrDefault(s, u"Capture/OcrBubble"_s, d.ocrBubble);
    o.ocrPicture = readOrDefault(s, u"Capture/OcrPicture"_s, d.ocrPicture);
    const int bubbleSeconds = readOrDefault(s, u"Capture/OcrBubbleSeconds"_s, d.ocrBubbleSeconds);
    o.ocrBubbleSeconds = bubbleSeconds == 0 || bubbleSeconds == 2 || bubbleSeconds == 4 ? bubbleSeconds : d.ocrBubbleSeconds;
    o.ocrMergeLines = readOrDefault(s, u"Capture/OcrMergeLines"_s, d.ocrMergeLines);
    o.ocrAutoCopy = readOrDefault(s, u"Capture/OcrAutoCopy"_s, d.ocrAutoCopy);
    o.line = readOrDefault(s, u"Capture/Line"_s, d.line);
    o.lineAuto = readOrDefault(s, u"Capture/LineAuto"_s, d.lineAuto);
    o.lineEdge = readOrDefault(s, u"Capture/LineEdge"_s, d.lineEdge);
    const QString lineKey = readOrDefault(s, u"Capture/LineKey"_s, d.lineKey).trimmed().toLower();
    o.lineKey = lineKey == u"ctrl" || lineKey == u"shift" ? lineKey : u"none"_s;
    o.linePeek = readOrDefault(s, u"Capture/LinePeek"_s, d.linePeek);
    o.lineZoom = readOrDefault(s, u"Capture/LineZoom"_s, d.lineZoom);
    const int lineCount = readOrDefault(s, u"Capture/LineCount"_s, d.lineCount);
    o.lineCount = lineCount == 6 || lineCount == 12 || lineCount == 20 ? lineCount : d.lineCount;
    const QString lineAction = readOrDefault(s, u"Capture/LineDoubleClick"_s, d.lineDoubleClick).trimmed().toLower();
    o.lineDoubleClick = lineAction == u"pin" || lineAction == u"ocr" ? lineAction : u"edit"_s;
    o.lineStyle = readOrDefault(s, u"Capture/LineStyle"_s, d.lineStyle).trimmed().toLower() == u"twine" ? u"twine"_s : u"glass"_s;
    o.pinOnCopy = readOrDefault(s, u"Capture/PinOnCopy"_s, d.pinOnCopy);
    o.shutterSound = readOrDefault(s, u"Capture/ShutterSound"_s, d.shutterSound);
    const auto mouse = [&](const QString& key, const QString& fallback, bool allowBack) {
        const QString v = readOrDefault(s, key, fallback).trimmed().toLower();
        return mouseActions().contains(v) || (allowBack && v == u"back") ? v : fallback;
    };
    o.mouseDoubleLeft = mouse(u"Capture/MouseDoubleLeft"_s, d.mouseDoubleLeft, false);
    o.mouseRight = mouse(u"Capture/MouseRight"_s, d.mouseRight, true);
    o.mouseMiddle = mouse(u"Capture/MouseMiddle"_s, d.mouseMiddle, false);
    o.mouseBack = mouse(u"Capture/MouseBack"_s, d.mouseBack, false);
    o.mouseForward = mouse(u"Capture/MouseForward"_s, d.mouseForward, false);
    o.toolbarHidden = normalizedToolbarHidden(listOrText(s, u"Capture/ToolbarHidden"_s, d.toolbarHidden));
    o.toolbarOrder = normalizedToolbarOrder(listOrText(s, u"Capture/ToolbarOrder"_s, d.toolbarOrder));
    o.toolbarFamilies = readOrDefault(s, u"Capture/ToolbarFamilies"_s, d.toolbarFamilies);
    o.toolbarFoldSecondRow = readOrDefault(s, u"Capture/ToolbarFoldSecondRow"_s, d.toolbarFoldSecondRow);
    o.annotateStyles = readOrDefault(s, u"Capture/AnnotateStyles"_s, d.annotateStyles).trimmed();
    o.smartPrescan = readOrDefault(s, u"Capture/SmartPrescan"_s, d.smartPrescan);
    o.smartIpMac = readOrDefault(s, u"Capture/SmartIpMac"_s, d.smartIpMac);
    o.smartAllText = readOrDefault(s, u"Capture/SmartAllText"_s, d.smartAllText);
    o.smartWords = normalizedSmartWords(listOrText(s, u"Capture/SmartWords"_s, d.smartWords)).join(u',');
    o.cursor = readOrDefault(s, u"Capture/IncludeCursor"_s, d.cursor);
    o.cornerRadius = std::clamp(readOrDefault(s, u"Capture/CornerRadius"_s, d.cornerRadius), 0, capture::kMaxCornerRadius);
    o.hdrFile = readOrDefault(s, u"Capture/HdrFile"_s, d.hdrFile);
    o.controlsUia = readOrDefault(s, u"Capture/ControlsUia"_s, d.controlsUia);
    o.windowsOnly = readOrDefault(s, u"Capture/WindowsOnly"_s, d.windowsOnly);
    o.hoverAnimation = normalizedHoverAnimation(readOrDefault(s, u"Capture/HoverAnimation"_s, d.hoverAnimation));
    const int seconds = readOrDefault(s, u"Capture/DelaySeconds"_s, d.delay);
    o.delay = seconds == 3 || seconds == 5 || seconds == 10 ? seconds : d.delay;
    o.historyCount = std::clamp(readOrDefault(s, u"Capture/HistoryCount"_s, d.historyCount), 0, 100);
    // capture::colorFormatName's names; one it does not know is hex.
    const QString format = readOrDefault(s, u"Capture/ColorFormat"_s, d.colorFormat).trimmed().toLower();
    o.colorFormat = format == u"rgb" || format == u"hsl" || format == u"hexbare" ? format : u"hex"_s;
    const QString formula = readOrDefault(s, u"Formula/Format"_s, d.formulaFormat).trimmed().toLower();
    o.formulaFormat = formula == u"markdown" || formula == u"word" || formula == u"typst" ? formula : u"latex"_s;
    {
        using namespace capture::collage;
        const QString direction = readOrDefault(s, u"Collage/Direction"_s, QString()).trimmed().toLower();
        o.collage.direction = direction == u"across" ? Direction::Across : Direction::Down;
        const QString align = readOrDefault(s, u"Collage/Align"_s, QString()).trimmed().toLower();
        o.collage.align = align == u"middle" ? Align::Middle : align == u"end" ? Align::End : Align::Start;
        o.collage.gap = std::clamp(readOrDefault(s, u"Collage/Gap"_s, d.collage.gap), 0, kMaxSpace);
        o.collage.margin = std::clamp(readOrDefault(s, u"Collage/Margin"_s, d.collage.margin), 0, kMaxSpace);
        const QString background = readOrDefault(s, u"Collage/Background"_s, QString()).trimmed().toLower();
        o.collage.background = background == u"grey" ? Background::Grey
            : background == u"black"                  ? Background::Black
            : background == u"clear"                  ? Background::Clear
                                                      : Background::White;
    }
    o.sizePresets = capture::sizePresetsText(capture::parseSizePresets(listOrText(s, u"Capture/SizePresets"_s, d.sizePresets)));
    o.pinsHotkey = readOrDefault(s, u"Capture/PinsHotkey"_s, d.pinsHotkey).trimmed();
    o.pinsRestoreHotkey = readOrDefault(s, u"Capture/PinsRestoreHotkey"_s, d.pinsRestoreHotkey).trimmed();
    o.lastPinHotkey = readOrDefault(s, u"Capture/LastPinHotkey"_s, d.lastPinHotkey).trimmed();
    o.presentHotkey = readOrDefault(s, u"Capture/PresentHotkey"_s, d.presentHotkey).trimmed();
    o.ocrHotkey = readOrDefault(s, u"Capture/OcrHotkey"_s, d.ocrHotkey).trimmed();
    o.ocrTableHotkey = readOrDefault(s, u"Capture/OcrTableHotkey"_s, d.ocrTableHotkey).trimmed();
    o.translateHotkey = readOrDefault(s, u"Capture/TranslateHotkey"_s, d.translateHotkey).trimmed();
    o.pinCaptureHotkey = readOrDefault(s, u"Capture/PinCaptureHotkey"_s, d.pinCaptureHotkey).trimmed();
    o.copyCaptureHotkey = readOrDefault(s, u"Capture/CopyCaptureHotkey"_s, d.copyCaptureHotkey).trimmed();
    o.pinGroupHotkey = readOrDefault(s, u"Capture/PinGroupHotkey"_s, d.pinGroupHotkey).trimmed();
    o.pinHistoryHotkey = readOrDefault(s, u"Capture/PinHistoryHotkey"_s, d.pinHistoryHotkey).trimmed();
    capture::PinGroupStore groups;
    groups.loadGroups(listOrText(s, u"Capture/PinGroups"_s, d.pinGroups));
    groups.setActiveStateToken(readOrDefault(s, u"Capture/ActivePinGroup"_s, d.activePinGroup));
    o.pinGroups = groups.serializeGroups();
    o.activePinGroup = groups.activeStateToken();
    o.saveFolder = readOrDefault(s, u"Capture/SaveFolder"_s, d.saveFolder).trimmed();
    o.autoSave = readOrDefault(s, u"Capture/AutoSave"_s, d.autoSave);
    o.saveNameFormat = readOrDefault(s, u"Capture/SaveNameFormat"_s, d.saveNameFormat).trimmed().left(160);
    o.saveFormat = normalizedSaveFormat(readOrDefault(s, u"Capture/SaveFormat"_s, d.saveFormat));
    o.recordingFolder = readOrDefault(s, u"Capture/RecordingFolder"_s, d.recordingFolder).trimmed();
    o.recordingSystemAudio = readOrDefault(s, u"Capture/RecordingSystemAudio"_s, d.recordingSystemAudio);
    o.recordingMicrophone = readOrDefault(s, u"Capture/RecordingMicrophone"_s, d.recordingMicrophone);
    o.recordingQuality = readOrDefault(s, u"Capture/RecordingQuality"_s,
        readOrDefault(s, u"Capture/RecordingHighQuality"_s, false) ? 2 : d.recordingQuality); // the first version's
    if (o.recordingQuality < 0 || o.recordingQuality > 3)
        o.recordingQuality = d.recordingQuality;
    // Before the rate was a choice of its own, 小体积 recorded 15 frames a second: kept for who had chosen it.
    o.recordingFrameRate = readOrDefault(s, u"Capture/RecordingFrameRate"_s, o.recordingQuality == 0 ? 15 : d.recordingFrameRate);
    if (o.recordingFrameRate != 15 && o.recordingFrameRate != 30 && o.recordingFrameRate != 60)
        o.recordingFrameRate = d.recordingFrameRate;
    o.recordingCursor = readOrDefault(s, u"Capture/RecordingCursor"_s, d.recordingCursor);
    o.recordingCountdown = readOrDefault(s, u"Capture/RecordingCountdown"_s, d.recordingCountdown);
    o.recordingClicks = readOrDefault(s, u"Capture/RecordingClicks"_s, d.recordingClicks);
    o.recordingFormat = readOrDefault(s, u"Capture/RecordingFormat"_s, d.recordingFormat);
    if (o.recordingFormat < 0 || o.recordingFormat > 1)
        o.recordingFormat = d.recordingFormat;
    o.recordingKeys = readOrDefault(s, u"Capture/RecordingKeys"_s, d.recordingKeys).trimmed().toLower();
    if (o.recordingKeys != u"shortcuts" && o.recordingKeys != u"all")
        o.recordingKeys = d.recordingKeys;
    o.recordingMouseButtons = readOrDefault(s, u"Capture/RecordingMouseButtons"_s, d.recordingMouseButtons);
    // keycaps::placeName's names (said here again: this file is built without the recorder).
    o.recordingKeysPlace = readOrDefault(s, u"Capture/RecordingKeysPlace"_s, d.recordingKeysPlace).trimmed().toLower();
    if (!QStringList {u"bottom-right"_s, u"bottom-center"_s, u"bottom-left"_s, u"top-left"_s, u"top-center"_s, u"top-right"_s}
             .contains(o.recordingKeysPlace))
        o.recordingKeysPlace = d.recordingKeysPlace;
    o.recordingCursorTrail = readOrDefault(s, u"Capture/RecordingCursorTrail"_s, d.recordingCursorTrail);
    const QString action = readOrDefault(s, u"Capture/PinDoubleClick"_s, d.pinDoubleClick).trimmed().toLower();
    o.pinDoubleClick = action == u"close" || action == u"collapse" || action == u"none" ? action : u"reset"_s;
    o.pinAutoOcr = readOrDefault(s, u"Capture/PinAutoOcr"_s, d.pinAutoOcr);
    o.pinFrame = readOrDefault(s, u"Capture/PinFrame"_s, d.pinFrame);
    o.pinKeep = readOrDefault(s, u"Capture/PinKeep"_s, d.pinKeep);
    o.pinHistoryCount = std::clamp(readOrDefault(s, u"Capture/PinHistoryCount"_s, d.pinHistoryCount), 0, 100);
    const QString order = readOrDefault(s, u"Capture/PinHistoryOrder"_s, d.pinHistoryOrder).trimmed().toLower();
    o.pinHistoryOrder = order == u"created" ? u"created"_s : u"closed"_s;
    o.pinSource = normalizedPinSource(readOrDefault(s, u"Capture/PinSource"_s, d.pinSource));
    // The keys (#187): missing or unreadable, the default; empty, none. One
    // written by hand that the settings window would refuse (a key the capture
    // uses, one an action before it has): the default, or none when that is
    // taken too. Each is checked against those before it only.
    for (const capture::keys::ActionInfo& a : capture::keys::kActions)
        o.keys.set(a.action, {});
    for (const capture::keys::ActionInfo& a : capture::keys::kActions) {
        const QString name = keySetting(a);
        QKeyCombination key = a.key;
        if (s.contains(name))
            key = capture::CaptureKeys::parse(listOrText(s, name, {})).value_or(a.key);
        if (o.keys.problem(a.action, key))
            key = o.keys.problem(a.action, a.key) ? QKeyCombination() : a.key;
        o.keys.set(a.action, key);
    }
    return o;
}

// On ini::write()'s thread: QSettings' sync may wait 30 s for its lock file
// (Win顺 writes capture.ini too, and the welcome screen does).
void CaptureOptions::save(const QString& file) const
{
    if (!unread)
        ini::write(file, [options = *this](QSettings& s) { options.writeTo(s); });
}

void CaptureOptions::writeTo(QSettings& s) const
{
    s.setValue(u"Capture/Hotkey"_s, hotkey);
    s.setValue(u"Capture/PrintScreen"_s, printScreen);
    s.setValue(u"Capture/GuardedKeys"_s, guardedKeys);
    s.setValue(u"Capture/PauseInFullScreen"_s, guardedKeys == 2); // for a version before the three choices
    s.setValue(u"Capture/PrintScreenBefore"_s, printScreenBefore);
    s.setValue(u"Capture/CopyOnSelect"_s, copyOnSelect);
    s.setValue(u"Capture/KeepTool"_s, keepTool);
    s.setValue(u"Capture/GridLines"_s, gridLines);
    s.setValue(u"Capture/LineWeight"_s, lineWeight);
    s.setValue(u"Capture/WindowAction"_s, windowAction);
    s.setValue(u"Capture/ScreenAction"_s, screenAction);
    s.setValue(u"Capture/LastTool"_s, lastTools.join(u','));
    s.setValue(u"Capture/Magnifier"_s, magnifier);
    s.setValue(u"Capture/KeyHints"_s, keyHints);
    s.setValue(u"Capture/OcrBubble"_s, ocrBubble);
    s.setValue(u"Capture/OcrPicture"_s, ocrPicture);
    s.setValue(u"Capture/OcrBubbleSeconds"_s, ocrBubbleSeconds);
    s.setValue(u"Capture/OcrMergeLines"_s, ocrMergeLines);
    s.setValue(u"Capture/OcrAutoCopy"_s, ocrAutoCopy);
    s.setValue(u"Capture/Line"_s, line);
    s.setValue(u"Capture/LineAuto"_s, lineAuto);
    s.setValue(u"Capture/LineEdge"_s, lineEdge);
    s.setValue(u"Capture/LineKey"_s, lineKey);
    s.setValue(u"Capture/LinePeek"_s, linePeek);
    s.setValue(u"Capture/LineZoom"_s, lineZoom);
    s.setValue(u"Capture/LineCount"_s, lineCount);
    s.setValue(u"Capture/LineDoubleClick"_s, lineDoubleClick);
    s.setValue(u"Capture/LineStyle"_s, lineStyle);
    s.setValue(u"Capture/PinOnCopy"_s, pinOnCopy);
    s.setValue(u"Capture/ShutterSound"_s, shutterSound);
    s.setValue(u"Capture/MouseDoubleLeft"_s, mouseDoubleLeft);
    s.setValue(u"Capture/MouseRight"_s, mouseRight);
    s.setValue(u"Capture/MouseMiddle"_s, mouseMiddle);
    s.setValue(u"Capture/MouseBack"_s, mouseBack);
    s.setValue(u"Capture/MouseForward"_s, mouseForward);
    s.setValue(u"Capture/ToolbarHidden"_s, toolbarHidden);
    s.setValue(u"Capture/ToolbarOrder"_s, toolbarOrder);
    s.setValue(u"Capture/ToolbarFamilies"_s, toolbarFamilies);
    s.setValue(u"Capture/ToolbarFoldSecondRow"_s, toolbarFoldSecondRow);
    s.setValue(u"Capture/AnnotateStyles"_s, annotateStyles);
    s.setValue(u"Capture/SmartPrescan"_s, smartPrescan);
    s.setValue(u"Capture/SmartIpMac"_s, smartIpMac);
    s.setValue(u"Capture/SmartAllText"_s, smartAllText);
    s.setValue(u"Capture/SmartWords"_s, smartWords);
    s.setValue(u"Capture/IncludeCursor"_s, cursor);
    s.setValue(u"Capture/CornerRadius"_s, cornerRadius);
    s.setValue(u"Capture/HdrFile"_s, hdrFile);
    s.setValue(u"Capture/ControlsUia"_s, controlsUia);
    s.setValue(u"Capture/WindowsOnly"_s, windowsOnly);
    s.setValue(u"Capture/HoverAnimation"_s, hoverAnimation);
    s.setValue(u"Capture/DelaySeconds"_s, delay);
    s.setValue(u"Capture/HistoryCount"_s, historyCount);
    s.setValue(u"Capture/ColorFormat"_s, colorFormat);
    s.setValue(u"Formula/Format"_s, formulaFormat);
    {
        using namespace capture::collage;
        s.setValue(u"Collage/Direction"_s, collage.direction == Direction::Across ? u"across"_s : u"down"_s);
        s.setValue(u"Collage/Align"_s, collage.align == Align::Middle ? u"middle"_s : collage.align == Align::End ? u"end"_s : u"start"_s);
        s.setValue(u"Collage/Gap"_s, collage.gap);
        s.setValue(u"Collage/Margin"_s, collage.margin);
        s.setValue(u"Collage/Background"_s, collage.background == Background::Grey ? u"grey"_s
                : collage.background == Background::Black                     ? u"black"_s
                : collage.background == Background::Clear                     ? u"clear"_s
                                                                              : u"white"_s);
    }
    s.setValue(u"Capture/SizePresets"_s, sizePresets);
    s.setValue(u"Capture/PinsHotkey"_s, pinsHotkey);
    s.setValue(u"Capture/PinsRestoreHotkey"_s, pinsRestoreHotkey);
    s.setValue(u"Capture/LastPinHotkey"_s, lastPinHotkey);
    s.setValue(u"Capture/PresentHotkey"_s, presentHotkey);
    s.setValue(u"Capture/OcrHotkey"_s, ocrHotkey);
    s.setValue(u"Capture/OcrTableHotkey"_s, ocrTableHotkey);
    s.setValue(u"Capture/TranslateHotkey"_s, translateHotkey);
    s.setValue(u"Capture/PinCaptureHotkey"_s, pinCaptureHotkey);
    s.setValue(u"Capture/CopyCaptureHotkey"_s, copyCaptureHotkey);
    s.setValue(u"Capture/PinGroupHotkey"_s, pinGroupHotkey);
    s.setValue(u"Capture/PinHistoryHotkey"_s, pinHistoryHotkey);
    s.setValue(u"Capture/PinGroups"_s, pinGroups);
    s.setValue(u"Capture/ActivePinGroup"_s, activePinGroup);
    s.setValue(u"Capture/SaveFolder"_s, saveFolder);
    s.setValue(u"Capture/AutoSave"_s, autoSave);
    s.setValue(u"Capture/SaveNameFormat"_s, saveNameFormat);
    s.setValue(u"Capture/SaveFormat"_s, saveFormat);
    s.setValue(u"Capture/RecordingFolder"_s, recordingFolder);
    s.setValue(u"Capture/RecordingSystemAudio"_s, recordingSystemAudio);
    s.setValue(u"Capture/RecordingMicrophone"_s, recordingMicrophone);
    s.setValue(u"Capture/RecordingQuality"_s, recordingQuality);
    s.setValue(u"Capture/RecordingFrameRate"_s, recordingFrameRate);
    s.setValue(u"Capture/RecordingCursor"_s, recordingCursor);
    s.setValue(u"Capture/RecordingCountdown"_s, recordingCountdown);
    s.setValue(u"Capture/RecordingClicks"_s, recordingClicks);
    s.setValue(u"Capture/RecordingFormat"_s, recordingFormat);
    s.setValue(u"Capture/RecordingKeys"_s, recordingKeys);
    s.setValue(u"Capture/RecordingMouseButtons"_s, recordingMouseButtons);
    s.setValue(u"Capture/RecordingKeysPlace"_s, recordingKeysPlace);
    s.setValue(u"Capture/RecordingCursorTrail"_s, recordingCursorTrail);
    s.setValue(u"Capture/PinDoubleClick"_s, pinDoubleClick);
    s.setValue(u"Capture/PinAutoOcr"_s, pinAutoOcr);
    s.setValue(u"Capture/PinFrame"_s, pinFrame);
    s.setValue(u"Capture/PinKeep"_s, pinKeep);
    s.setValue(u"Capture/PinHistoryCount"_s, pinHistoryCount);
    s.setValue(u"Capture/PinHistoryOrder"_s, pinHistoryOrder);
    s.setValue(u"Capture/PinSource"_s, pinSource);
    // Only the keys changed: a default changed later reaches whoever never set one.
    for (const capture::keys::ActionInfo& a : capture::keys::kActions) {
        if (keys.key(a.action) == a.key)
            s.remove(keySetting(a));
        else
            s.setValue(keySetting(a), keys.portable(a.action));
    }
}

CaptureSettings::CaptureSettings(QString file, QObject* parent)
    : QObject(parent)
    , m_file(std::move(file))
    , m_options(CaptureOptions::load(m_file))
{
    if (m_options.unread) {
        qWarning("Screen capture: another program holds the settings file, not read yet; nothing is saved over it");
        readAgain();
    }
}

void CaptureSettings::readAgain()
{
    QTimer::singleShot(std::chrono::seconds(1), this, [this] {
        const CaptureOptions fresh = CaptureOptions::load(m_file, {});
        if (fresh.unread) {
            readAgain();
            return;
        }
        m_options = fresh;
        emit changed();
    });
}

void CaptureSettings::update(const std::function<void(CaptureOptions&)>& change)
{
    CaptureOptions changed = m_options;
    change(changed);
    m_options = changed;
    commit();
}

void CaptureSettings::commit()
{
    m_options.save(m_file);
    emit changed();
}

void CaptureSettings::setMouse(QString& field, const QString& action, bool allowBack)
{
    if (field == action || !(mouseActions().contains(action) || (allowBack && action == u"back")))
        return;
    field = action;
    commit();
}

QString CaptureSettings::captureToolbarOrder() const
{
    return capture::toolbar::joined(capture::toolbar::rowsFrom(m_options.toolbarOrder));
}

void CaptureSettings::resetCaptureToolbar()
{
    if (!captureToolbarChanged())
        return;
    m_options.toolbarOrder.clear();
    m_options.toolbarHidden.clear();
    commit();
}

void CaptureSettings::setCaptureDelay(int seconds)
{
    if (seconds == 3 || seconds == 5 || seconds == 10)
        change(m_options.delay, seconds);
}

void CaptureSettings::setCaptureGuardedKeys(int mode)
{
    if (mode >= 0 && mode <= 2)
        change(m_options.guardedKeys, mode);
}

void CaptureSettings::setCaptureOcrBubbleSeconds(int seconds)
{
    if (seconds == 0 || seconds == 2 || seconds == 4)
        change(m_options.ocrBubbleSeconds, seconds);
}

void CaptureSettings::setCaptureLineDoubleClick(const QString& action)
{
    if (action == u"edit" || action == u"pin" || action == u"ocr")
        change(m_options.lineDoubleClick, action);
}

void CaptureSettings::setCaptureLineKey(const QString& key)
{
    if (key == u"none" || key == u"ctrl" || key == u"shift")
        change(m_options.lineKey, key);
}

void CaptureSettings::setCaptureLineStyle(const QString& style)
{
    if (style == u"glass" || style == u"twine")
        change(m_options.lineStyle, style);
}

void CaptureSettings::setCaptureLineCount(int count)
{
    if (count == 6 || count == 12 || count == 20)
        change(m_options.lineCount, count);
}

QString CaptureOptions::normalizedSaveFormat(const QString& text)
{
    const QString format = text.trimmed().toLower();
    return format == u"jpg" || format == u"webp" ? format : u"png"_s;
}

capture::SavePrefs CaptureOptions::savePrefs() const
{
    return {saveFolder, saveNameFormat,
        saveFormat == u"jpg" ? capture::SaveFormat::Jpeg : saveFormat == u"webp" ? capture::SaveFormat::Webp : capture::SaveFormat::Png};
}

QString CaptureOptions::normalizedWholeAction(const QString& text)
{
    const QString action = text.trimmed().toLower();
    return action == u"save" || action == u"pin" || action == u"none" ? action : u"copy"_s;
}

void CaptureSettings::setCapturePinDoubleClick(const QString& action)
{
    if (action == u"reset" || action == u"close" || action == u"collapse" || action == u"none")
        change(m_options.pinDoubleClick, action);
}

void CaptureSettings::setCapturePinHistoryOrder(const QString& order)
{
    const QString v = order.trimmed().toLower();
    if (v == u"closed" || v == u"created")
        change(m_options.pinHistoryOrder, v);
}

void CaptureSettings::setCapturePinSource(const QString& source)
{
    const QString v = source.trimmed().toLower();
    if (v == u"all" || v == u"no_text" || v == u"pins" || v == u"screenshots")
        change(m_options.pinSource, v == u"screenshots" ? u"pins"_s : v);
}

void CaptureSettings::setProblems(const Problems& p)
{
    if (p == m_problems)
        return;
    m_problems = p;
    emit problemsChanged();
}

void CaptureSettings::setWinShiftS(const QString& state)
{
    if (m_winShiftS == state)
        return;
    m_winShiftS = state;
    emit winShiftSChanged();
}

bool CaptureSettings::winShiftSUsed() const
{
    return std::ranges::any_of(ownHotkeys(m_options), [](const auto& own) { return isWinShiftS(own.first); });
}

void CaptureSettings::giveBackWinShiftS()
{
    for (QString* key : {&m_options.hotkey, &m_options.pinsHotkey, &m_options.pinsRestoreHotkey, &m_options.lastPinHotkey,
             &m_options.presentHotkey, &m_options.ocrHotkey, &m_options.ocrTableHotkey, &m_options.translateHotkey,
             &m_options.pinCaptureHotkey, &m_options.pinGroupHotkey, &m_options.copyCaptureHotkey, &m_options.pinHistoryHotkey}) {
        if (isWinShiftS(*key))
            key->clear();
    }
    commit();
    emit winShiftSAsked(u"give_back"_s);
}

void CaptureSettings::setRecordingHotkey(bool on)
{
    if (m_recordingHotkey == on)
        return;
    m_recordingHotkey = on;
    emit recordingHotkeyChanged();
}

QVariantMap CaptureSettings::captureKeys() const
{
    const capture::CaptureKeys& keys = m_options.keys;
    const capture::CaptureKeys defaults;
    QVariantMap map;
    for (const capture::keys::ActionInfo& a : capture::keys::kActions) {
        map.insert(QString::fromLatin1(a.id), QVariantMap {
            {u"text"_s, keys.text(a.action)},
            {u"changed"_s, keys.key(a.action) != a.key},
            {u"defaultText"_s, defaults.text(a.action)},
            {u"conflict"_s, keys.has(a.action) ? hotkeyConflict(keys.key(a.action), false, a.action) : QString()},
        });
    }
    return map;
}

QString CaptureSettings::setCaptureKey(const QString& id, int key, int modifiers, int scanCode)
{
    const capture::keys::ActionInfo* a = actionById(id);
    if (!a || key == 0 || key == Qt::Key_unknown || capture::keys::isModifierKey(key))
        return {};
    const auto mods = Qt::KeyboardModifiers(modifiers)
        & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier | Qt::KeypadModifier);
    QKeyCombination candidate(mods, Qt::Key(key));
    // The pin window hears keys (PinWindow: virtual keys), so Shift+1 is Shift
    // and 1 there, not "!": the key under the finger, found by its scan code.
    if (a->context == capture::KeyContext::PinWindow && !capture::keys::pinCanHear(key) && scanCode > 0) {
        const UINT vk = ::MapVirtualKeyW(UINT(scanCode) & 0xFF, MAPVK_VSC_TO_VK);
        const QKeyCombination heard = capture::CaptureKeys::fromVirtualKey(vk, mods.testFlag(Qt::ControlModifier),
            mods.testFlag(Qt::ShiftModifier), mods.testFlag(Qt::AltModifier));
        if (heard.key() != Qt::Key_unknown)
            candidate = QKeyCombination(heard.keyboardModifiers() | (mods & Qt::MetaModifier), heard.key());
    }
    if (const auto why = m_options.keys.problem(a->action, candidate))
        return *why;
    if (const QString why = hotkeyConflict(candidate, true, a->action); !why.isEmpty())
        return why;
    setKey(id, [&](capture::KeyAction) { return candidate; });
    return {};
}

void CaptureSettings::clearCaptureKey(const QString& id)
{
    setKey(id, [](capture::KeyAction) { return QKeyCombination(); });
}

void CaptureSettings::resetCaptureKey(const QString& id)
{
    // The default, unless another action has taken it meanwhile: then none.
    setKey(id, [this](capture::KeyAction action) {
        const QKeyCombination fallback = capture::keys::info(action).key;
        return m_options.keys.problem(action, fallback) ? QKeyCombination() : fallback;
    });
}

void CaptureSettings::setKey(const QString& id, const std::function<QKeyCombination(capture::KeyAction)>& key)
{
    const capture::keys::ActionInfo* a = actionById(id);
    if (!a)
        return;
    capture::CaptureKeys keys = m_options.keys;
    keys.set(a->action, key(a->action));
    change(m_options.keys, keys);
}

QString CaptureSettings::hotkeyConflict(QKeyCombination key, bool askSystem, capture::KeyAction action) const
{
    const auto tr = settingsTr;
    const QString normal = hotkeys::normalized(QKeySequence(key).toString(QKeySequence::PortableText));
    if (!normal.isEmpty()) {
        // 贴到屏幕 may share the 贴图 hotkey (#469): pressed while capturing,
        // that hotkey pins the selection itself (CaptureApp, LastPinKey). Its
        // own registration is what the probe below would find: not asked.
        if (action == capture::KeyAction::Pin && !m_options.lastPinHotkey.isEmpty()
            && hotkeys::normalized(m_options.lastPinHotkey) == normal)
            return {};
        for (const auto& [hotkey, name] : ownHotkeys(m_options)) {
            if (!hotkey.isEmpty() && hotkeys::normalized(hotkey) == normal)
                return tr("和“%1”的快捷键相同，按下时会先被它用掉").arg(tr(name));
        }
    }
    if (askSystem && m_probe) {
        if (const auto vk = capture::CaptureKeys::toVirtualKey(key); vk && !m_probe(vk->modifiers, vk->vk))
            return tr("其他程序或 Win顺 已把它设为全局快捷键，按下时这里收不到");
    }
    return {};
}

QString CaptureSettings::captureHotkeyClash() const
{
    return clashBefore(ownHotkeys(m_options), static_cast<std::size_t>(HotkeySlot::Capture));
}

QString CaptureSettings::pinsHotkeyClash() const
{
    return clashBefore(ownHotkeys(m_options), static_cast<std::size_t>(HotkeySlot::Pins));
}

QString CaptureSettings::pinsRestoreHotkeyClash() const
{
    return clashBefore(ownHotkeys(m_options), static_cast<std::size_t>(HotkeySlot::PinsRestore));
}

QString CaptureSettings::lastPinHotkeyClash() const
{
    return clashBefore(ownHotkeys(m_options), static_cast<std::size_t>(HotkeySlot::LastPin));
}

QString CaptureSettings::presentHotkeyClash() const
{
    return clashBefore(ownHotkeys(m_options), static_cast<std::size_t>(HotkeySlot::Present));
}

QString CaptureSettings::ocrHotkeyClash() const
{
    return clashBefore(ownHotkeys(m_options), static_cast<std::size_t>(HotkeySlot::Ocr));
}

QString CaptureSettings::ocrTableHotkeyClash() const
{
    return clashBefore(ownHotkeys(m_options), static_cast<std::size_t>(HotkeySlot::OcrTable));
}

QString CaptureSettings::translateHotkeyClash() const
{
    return clashBefore(ownHotkeys(m_options), static_cast<std::size_t>(HotkeySlot::Translate));
}

QString CaptureSettings::pinCaptureHotkeyClash() const
{
    return clashBefore(ownHotkeys(m_options), static_cast<std::size_t>(HotkeySlot::PinCapture));
}

QString CaptureSettings::pinGroupHotkeyClash() const
{
    return clashBefore(ownHotkeys(m_options), static_cast<std::size_t>(HotkeySlot::PinGroup));
}

QString CaptureSettings::copyCaptureHotkeyClash() const
{
    return clashBefore(ownHotkeys(m_options), static_cast<std::size_t>(HotkeySlot::CopyCapture));
}

QString CaptureSettings::pinHistoryHotkeyClash() const
{
    return clashBefore(ownHotkeys(m_options), static_cast<std::size_t>(HotkeySlot::PinHistory));
}

QVariantList CaptureSettings::capturePinGroups() const
{
    capture::PinGroupStore store;
    store.loadGroups(m_options.pinGroups);
    store.setActiveStateToken(m_options.activePinGroup);
    QVariantList list;
    for (const capture::PinGroup& g : store.groups()) {
        list.append(QVariantMap {
            {u"id"_s, g.id},
            {u"name"_s, g.name},
            {u"builtin"_s, g.id.isEmpty()},
            {u"active"_s, !store.showingAll() && store.activeGroupId() == g.id},
        });
    }
    return list;
}

QString CaptureSettings::addPinGroup(const QString& name)
{
    capture::PinGroupStore store;
    store.loadGroups(m_options.pinGroups);
    store.setActiveStateToken(m_options.activePinGroup);
    QString error;
    if (!store.createGroup(name, &error))
        return error;
    m_options.pinGroups = store.serializeGroups();
    commit();
    return {};
}

QString CaptureSettings::renamePinGroup(const QString& id, const QString& name)
{
    capture::PinGroupStore store;
    store.loadGroups(m_options.pinGroups);
    store.setActiveStateToken(m_options.activePinGroup);
    QString error;
    if (!store.renameGroup(id, name, &error))
        return error;
    m_options.pinGroups = store.serializeGroups();
    commit();
    return {};
}

void CaptureSettings::removePinGroup(const QString& id)
{
    capture::PinGroupStore store;
    store.loadGroups(m_options.pinGroups);
    store.setActiveStateToken(m_options.activePinGroup);
    if (!store.deleteGroup(id))
        return;
    m_options.pinGroups = store.serializeGroups();
    m_options.activePinGroup = store.activeStateToken();
    commit();
}

void CaptureSettings::selectPinGroup(const QString& id)
{
    capture::PinGroupStore store;
    store.loadGroups(m_options.pinGroups);
    store.setActiveStateToken(id);
    change(m_options.activePinGroup, store.activeStateToken());
}

QString CaptureSettings::suggestedPinGroupName() const
{
    capture::PinGroupStore store;
    store.loadGroups(m_options.pinGroups);
    return store.suggestedNewName();
}

QString CaptureSettings::captureRecordingDefaultFolder() const { return capture::defaultRecordingFolder(); }

QString CaptureSettings::previewSaveName(const QString& format, const QString& saveFormat) const
{
    return capture::formatScreenshotStem(format, {QDateTime::currentDateTime(), QSize(1920, 1080), u"Chrome"_s})
        + u'.' + CaptureOptions::normalizedSaveFormat(saveFormat);
}

QString CaptureSettings::pickFolder(const QString& title, const QString& start)
{
    auto* window = qobject_cast<QWindow*>(m_window);
    return shell::pickFolder(window ? reinterpret_cast<HWND>(window->winId()) : nullptr, title, start);
}

} // namespace ws::captureplugin

#include "moc_CaptureSettings.cpp"
