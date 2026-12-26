#pragma once

#include "CaptureKeys.h"
#include "Collage.h"
#include "LineWeight.h"
#include "PinGroups.h"
#include "RoundedCorners.h"
#include "SavePrefs.h"
#include "SizePresets.h"

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <algorithm>
#include <chrono>
#include <functional>

class QSettings;

namespace ws::captureplugin {

// What the screen capture is set to: [Capture] in capture.ini, in the
// plugin's data folder, with the keys WinShun.ini had (Settings::capture*)
// up to 0.16, so moving them over is a copy (MovedPlugins).
struct CaptureOptions {
    bool unread = false; // the file was held by another program (HeldFile.h): the defaults, not saved over it
    QString hotkey; // no default (PixPin and Snipaste have the usual ones): the user records one
    bool printScreen = false; // PrtScn captures too, taken from the Snipping Tool (printscreen::)
    // The capture hotkeys in a game or over a full-screen program (GameGuard.h's GuardedKeys): 0 at once,
    // 1 only pressed again while the hint is up, 2 not at all. The menus' actions always go.
    // Was the switch Capture/PauseInFullScreen: on reads as 2.
    int guardedKeys = 0;
    QString printScreenBefore; // what PrtScn did before, put back when no longer taken
    bool copyOnSelect = false;
    // 截当前窗口 / 截当前屏幕: what is done with the picture at once: copy, save, pin, or none (stay in the capture).
    QString windowAction = QStringLiteral("copy");
    QString screenAction = QStringLiteral("copy");
    bool gridLines = false; // the selection shows lines at its thirds
    QString lineWeight = QStringLiteral("thin"); // the frame round it: thin, medium or thick (capture::LineWeight, #823)
    bool keepTool = false; // a selection made or an editor opened has the annotation tool last in hand on at once
    QStringList lastTools; // that tool (annot::kindName()) and those before it; capture and editor write them, not the settings window
    bool magnifier = true;
    bool keyHints = true; // the shortcut hints in a corner of the capture (CaptureKeyHints.qml)
    bool ocrBubble = true; // 识别屏幕文字 / 识别屏幕表格 / Shift+C says what it copied in a tip card (OcrBubble.qml); off: only failures/fallbacks show
    // How long the OCR tip card stays before auto-hiding when untouched (0: no timer; 2 or 4 seconds; #531).
    int ocrBubbleSeconds = 2;
    // The words read have each paragraph's lines joined (合并换行) before they are shown or copied.
    bool ocrMergeLines = false;
    // Automatically copy recognized text to the clipboard when the OCR window finishes reading.
    bool ocrAutoCopy = false;
    bool ocrPicture = true; // 识别文字's window shows the picture beside its words (the button in its header)
    // 晾衣绳 (Clothesline.h): the screenshots just taken hang at the top of the screen.
    bool line = true;
    // Only what the user sends there hangs (挂到晾衣绳: F4, the toolbar, a pin's
    // menu, Explorer's). On: a screenshot copied, saved or pinned hangs by
    // itself as well, which is every one of them: not unless asked for.
    bool lineAuto = false;
    bool lineEdge = true; // the pointer resting at the top edge brings it down (off the middle: the hanger first)
    QString lineKey = QStringLiteral("none"); // and only while this key is held: none, ctrl or shift
    bool linePeek = true; // it comes down for a moment with each new screenshot
    bool lineZoom = true; // the pointer resting on a picture shows it at its own size (GitHub #596)
    int lineCount = 12; // how many hang besides the kept ones: 6, 12 or 20
    QString lineStyle = QStringLiteral("glass"); // how it looks: glass (玻璃丝) or twine (麻绳木夹)
    QString lineDoubleClick = QStringLiteral("edit"); // a double click on a picture there: edit, pin or ocr
    bool pinOnCopy = false;
    bool shutterSound = false; // 截图时响快门声 (GitHub #727)
    QString mouseDoubleLeft = QStringLiteral("copy");
    QString mouseRight = QStringLiteral("back");
    QString mouseMiddle = QStringLiteral("none");
    QString mouseBack = QStringLiteral("none");
    QString mouseForward = QStringLiteral("none");
    QString toolbarHidden;
    // The toolbar's buttons by row, "pen,rect|ocr" (capture/ToolbarLayout.h); empty: its own order (#579).
    QString toolbarOrder;
    bool toolbarFamilies = false; // 同类按钮合在一起: those of a kind in one place (toolbar::kFamilies, #790)
    bool toolbarFoldSecondRow = false; // 默认收起第二行: second row starts folded and expands on click (#796)
    QString annotateStyles;
    bool smartPrescan = true;
    bool smartIpMac = false;
    bool smartAllText = false;
    QString smartWords;
    bool cursor = false;
    int cornerRadius = 0; // default picture corner radius in pixels (0..kMaxCornerRadius, #855)
    bool hdrFile = false;
    bool controlsUia = true;
    // 只检测窗口 (#360): the hover picks whole windows, not their controls; Tab
    // in a capture switches it, and it is kept as it was left.
    bool windowsOnly = false;
    // Smooth hover outline transition rate (#761): "off", "fast", "normal" or "slow".
    QString hoverAnimation = QStringLiteral("normal");
    int delay = 5;
    // 截图历史: the last captures' whole screens, selection and annotations,
    // for , and . in the overlay (capture::CaptureHistory); 0: none kept.
    int historyCount = 10;
    QString colorFormat = QStringLiteral("hex");
    // What 公式识别's 复制 copies (CaptureFormula::format), kept as it was left.
    QString formulaFormat = QStringLiteral("latex");
    // How 拼图 (#802) lays the pictures out ([Collage]), kept as it was left.
    capture::collage::Layout collage;
    // The sizes and shapes the size panel offers (#308), as capture::parseSizePresets reads them.
    QString sizePresets = capture::kDefaultSizePresets.toString();
    QString pinsHotkey;
    QString pinsRestoreHotkey;
    QString lastPinHotkey;
    QString presentHotkey; // the presenter (#189): open, close; from Through, draw again
    // 识别屏幕文字 (#198): a region picked and its words copied, no picture taken.
    // No default: the user records one.
    QString ocrHotkey;
    // 识别屏幕表格: a region picked and its table copied as TSV+HTML (Excel/WPS), no picture taken.
    QString ocrTableHotkey;
    // 截图翻译 (#356): the same picking, its words translated in place when it ends.
    QString translateHotkey;
    // 截图并直接贴图 (#450): drag or click a window to pin immediately with no toolbar.
    QString pinCaptureHotkey;
    // 截图并直接复制 (#612): the same picking, copied and closed; a key beside
    // the capture's own, which goes on to the toolbar (选好就复制 is for both).
    QString copyCaptureHotkey;
    // 切换贴图分组 (#451): cycle between pin groups.
    QString pinGroupHotkey;
    // 打开历史贴图 (#868): open the pin history overview window (default unset).
    QString pinHistoryHotkey;
    // Custom pin groups serialized as JSON array and active group id ("" = default, "*" = all).
    QString pinGroups;
    QString activePinGroup;
    QString saveFolder;
    // Automatically save a background copy into saveFolder when copying, pinning,
    // hanging on the clothesline, or finishing a long screenshot (#853).
    bool autoSave = false;
    // Custom screenshot filename stem template (#778); empty uses WinShun_{yyyyMMdd}_{HHmmss}.
    QString saveNameFormat;
    // What 保存 writes and 另存为 stands at: png, jpg or webp.
    QString saveFormat = QStringLiteral("png");
    capture::SavePrefs savePrefs() const;
    QString recordingFolder;
    bool recordingSystemAudio = false;
    bool recordingMicrophone = false;
    int recordingQuality = 1; // 0: smaller file, 1: standard, 2: high, 3: ultra (Recorder::Quality)
    int recordingFrameRate = 30; // an MP4's: 15, 30 or 60
    bool recordingCursor = true;
    bool recordingCountdown = true;
    bool recordingClicks = false;
    int recordingFormat = 0; // 0: MP4, 1: GIF
    QString recordingKeys = QStringLiteral("off");
    bool recordingMouseButtons = false;
    // Where the keys and buttons pressed show in the frame (keycaps::placeName): a corner, or the middle of an edge.
    QString recordingKeysPlace = QStringLiteral("bottom-right");
    bool recordingCursorTrail = false; // a line behind the pointer (Recorder::cursorTrail)
    QString pinDoubleClick = QStringLiteral("reset");
    // Quietly OCR pinned pictures in the background so text can be drag-selected directly.
    bool pinAutoOcr = true;
    // The border and shadow round a pin; off: the picture alone (each pin's menu can differ).
    bool pinFrame = true;
    // The pins on the screen come back after Win顺 starts again (GitHub #629,
    // pinkeep): their pictures are kept in the plugin's data. Off: nothing of
    // them is on the disk.
    bool pinKeep = true;
    // 连按贴图键按顺序贴出历史截图/贴图 (#446): 0 disables history cycling (only current/last).
    int pinHistoryCount = 20;
    // "closed": most recently closed or captured first; "created": strictly by capture/creation time.
    QString pinHistoryOrder = QStringLiteral("closed");
    // What the pin hotkey (and tray/cap "Pin") reads:
    // "all": clipboard pictures or text first, then pin history;
    // "no_text": clipboard pictures and pin history, ignoring clipboard text;
    // "pins": leave the clipboard alone and recall only pins that were actually
    // pinned on screen and then closed (#828, #835).
    QString pinSource = QStringLiteral("all");
    // The pin and save keys and the pin window's keys (#187): Capture/Keys/<id>,
    // only those not at their default; an empty value is no key.
    capture::CaptureKeys keys;

    static CaptureOptions load(const QString& file, std::chrono::milliseconds patience = std::chrono::seconds(3));
    void save(const QString& file) const; // written off the GUI thread (ini::write); load() reads it back
    void writeTo(QSettings& s) const;
    static QString normalizedToolbarHidden(const QString& text);
    static QString normalizedWholeAction(const QString& text); // copy, save, pin or none; anything else is copy
    static QString normalizedSaveFormat(const QString& text); // png, jpg or webp; anything else is png
    static QString normalizedHoverAnimation(const QString& text); // off, fast, normal or slow; anything else is normal
    static QString normalizedPinSource(const QString& text); // all, no_text or pins; legacy screenshots reads as pins; anything else is all
    static QString normalizedToolbarOrder(const QString& text);
    static QStringList normalizedSmartWords(const QString& text);
};

// The options for the settings window (CaptureOptions.qml), with the names
// WinShun's settings editor gave them, so the page reads as it did there.
// Each change is saved at once and told (changed); what went wrong applying
// them (a hotkey taken) comes back from CaptureApp.
class CaptureSettings : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Made by the plugin")
    Q_PROPERTY(QString captureHotkey READ captureHotkey WRITE setCaptureHotkey NOTIFY changed FINAL)
    Q_PROPERTY(bool capturePrintScreen READ capturePrintScreen WRITE setCapturePrintScreen NOTIFY changed FINAL)
    Q_PROPERTY(int captureGuardedKeys READ captureGuardedKeys WRITE setCaptureGuardedKeys NOTIFY changed FINAL)
    Q_PROPERTY(bool captureCopyOnSelect READ captureCopyOnSelect WRITE setCaptureCopyOnSelect NOTIFY changed FINAL)
    Q_PROPERTY(QString captureWindowAction READ captureWindowAction WRITE setCaptureWindowAction NOTIFY changed FINAL)
    Q_PROPERTY(QString captureScreenAction READ captureScreenAction WRITE setCaptureScreenAction NOTIFY changed FINAL)
    Q_PROPERTY(bool captureGridLines READ captureGridLines WRITE setCaptureGridLines NOTIFY changed FINAL)
    Q_PROPERTY(QString captureLineWeight READ captureLineWeight WRITE setCaptureLineWeight NOTIFY changed FINAL)
    Q_PROPERTY(bool captureKeepTool READ captureKeepTool WRITE setCaptureKeepTool NOTIFY changed FINAL)
    Q_PROPERTY(bool captureMagnifier READ captureMagnifier WRITE setCaptureMagnifier NOTIFY changed FINAL)
    Q_PROPERTY(bool captureKeyHints READ captureKeyHints WRITE setCaptureKeyHints NOTIFY changed FINAL)
    Q_PROPERTY(bool captureOcrBubble READ captureOcrBubble WRITE setCaptureOcrBubble NOTIFY changed FINAL)
    Q_PROPERTY(int captureOcrBubbleSeconds READ captureOcrBubbleSeconds WRITE setCaptureOcrBubbleSeconds NOTIFY changed FINAL)
    Q_PROPERTY(bool captureOcrMergeLines READ captureOcrMergeLines WRITE setCaptureOcrMergeLines NOTIFY changed FINAL)
    Q_PROPERTY(bool captureOcrAutoCopy READ captureOcrAutoCopy WRITE setCaptureOcrAutoCopy NOTIFY changed FINAL)
    Q_PROPERTY(bool captureLine READ captureLine WRITE setCaptureLine NOTIFY changed FINAL)
    Q_PROPERTY(bool captureLineAuto READ captureLineAuto WRITE setCaptureLineAuto NOTIFY changed FINAL)
    Q_PROPERTY(bool captureLineEdge READ captureLineEdge WRITE setCaptureLineEdge NOTIFY changed FINAL)
    Q_PROPERTY(QString captureLineKey READ captureLineKey WRITE setCaptureLineKey NOTIFY changed FINAL)
    Q_PROPERTY(bool captureLinePeek READ captureLinePeek WRITE setCaptureLinePeek NOTIFY changed FINAL)
    Q_PROPERTY(bool captureLineZoom READ captureLineZoom WRITE setCaptureLineZoom NOTIFY changed FINAL)
    Q_PROPERTY(int captureLineCount READ captureLineCount WRITE setCaptureLineCount NOTIFY changed FINAL)
    Q_PROPERTY(QString captureLineStyle READ captureLineStyle WRITE setCaptureLineStyle NOTIFY changed FINAL)
    Q_PROPERTY(QString captureLineDoubleClick READ captureLineDoubleClick WRITE setCaptureLineDoubleClick NOTIFY changed FINAL)
    Q_PROPERTY(bool capturePinOnCopy READ capturePinOnCopy WRITE setCapturePinOnCopy NOTIFY changed FINAL)
    Q_PROPERTY(bool captureShutterSound READ captureShutterSound WRITE setCaptureShutterSound NOTIFY changed FINAL)
    Q_PROPERTY(QString captureMouseDoubleLeft READ captureMouseDoubleLeft WRITE setCaptureMouseDoubleLeft NOTIFY changed FINAL)
    Q_PROPERTY(QString captureMouseRight READ captureMouseRight WRITE setCaptureMouseRight NOTIFY changed FINAL)
    Q_PROPERTY(QString captureMouseMiddle READ captureMouseMiddle WRITE setCaptureMouseMiddle NOTIFY changed FINAL)
    Q_PROPERTY(QString captureMouseBack READ captureMouseBack WRITE setCaptureMouseBack NOTIFY changed FINAL)
    Q_PROPERTY(QString captureMouseForward READ captureMouseForward WRITE setCaptureMouseForward NOTIFY changed FINAL)
    Q_PROPERTY(QString captureToolbarHidden READ captureToolbarHidden WRITE setCaptureToolbarHidden NOTIFY changed FINAL)
    // The toolbar's rows as they are now, "rect,…|line,…" (never empty); set, kept only when not its own order (#579).
    Q_PROPERTY(QString captureToolbarOrder READ captureToolbarOrder WRITE setCaptureToolbarOrder NOTIFY changed FINAL)
    Q_PROPERTY(bool captureToolbarFamilies READ captureToolbarFamilies WRITE setCaptureToolbarFamilies NOTIFY changed FINAL)
    Q_PROPERTY(bool captureToolbarFoldSecondRow READ captureToolbarFoldSecondRow WRITE setCaptureToolbarFoldSecondRow NOTIFY changed FINAL)
    Q_PROPERTY(bool captureToolbarChanged READ captureToolbarChanged NOTIFY changed FINAL)
    Q_PROPERTY(bool captureSmartPrescan READ captureSmartPrescan WRITE setCaptureSmartPrescan NOTIFY changed FINAL)
    Q_PROPERTY(bool captureSmartIpMac READ captureSmartIpMac WRITE setCaptureSmartIpMac NOTIFY changed FINAL)
    Q_PROPERTY(bool captureSmartAllText READ captureSmartAllText WRITE setCaptureSmartAllText NOTIFY changed FINAL)
    Q_PROPERTY(QString captureSmartWords READ captureSmartWords WRITE setCaptureSmartWords NOTIFY changed FINAL)
    Q_PROPERTY(bool captureCursor READ captureCursor WRITE setCaptureCursor NOTIFY changed FINAL)
    Q_PROPERTY(int captureCornerRadius READ captureCornerRadius WRITE setCaptureCornerRadius NOTIFY changed FINAL)
    Q_PROPERTY(bool captureHdrFile READ captureHdrFile WRITE setCaptureHdrFile NOTIFY changed FINAL)
    Q_PROPERTY(bool captureControlsUia READ captureControlsUia WRITE setCaptureControlsUia NOTIFY changed FINAL)
    Q_PROPERTY(bool captureWindowsOnly READ captureWindowsOnly WRITE setCaptureWindowsOnly NOTIFY changed FINAL)
    Q_PROPERTY(QString captureHoverAnimation READ captureHoverAnimation WRITE setCaptureHoverAnimation NOTIFY changed FINAL)
    Q_PROPERTY(int captureDelay READ captureDelay WRITE setCaptureDelay NOTIFY changed FINAL)
    Q_PROPERTY(int captureHistoryCount READ captureHistoryCount WRITE setCaptureHistoryCount NOTIFY changed FINAL)
    Q_PROPERTY(QString capturePinsHotkey READ capturePinsHotkey WRITE setCapturePinsHotkey NOTIFY changed FINAL)
    Q_PROPERTY(QString capturePinsRestoreHotkey READ capturePinsRestoreHotkey WRITE setCapturePinsRestoreHotkey NOTIFY changed FINAL)
    Q_PROPERTY(QString captureLastPinHotkey READ captureLastPinHotkey WRITE setCaptureLastPinHotkey NOTIFY changed FINAL)
    Q_PROPERTY(QString capturePresentHotkey READ capturePresentHotkey WRITE setCapturePresentHotkey NOTIFY changed FINAL)
    Q_PROPERTY(QString captureOcrHotkey READ captureOcrHotkey WRITE setCaptureOcrHotkey NOTIFY changed FINAL)
    Q_PROPERTY(QString captureOcrTableHotkey READ captureOcrTableHotkey WRITE setCaptureOcrTableHotkey NOTIFY changed FINAL)
    Q_PROPERTY(QString captureTranslateHotkey READ captureTranslateHotkey WRITE setCaptureTranslateHotkey NOTIFY changed FINAL)
    Q_PROPERTY(QString capturePinCaptureHotkey READ capturePinCaptureHotkey WRITE setCapturePinCaptureHotkey NOTIFY changed FINAL)
    Q_PROPERTY(QString captureCopyCaptureHotkey READ captureCopyCaptureHotkey WRITE setCaptureCopyCaptureHotkey NOTIFY changed FINAL)
    Q_PROPERTY(QString capturePinGroupHotkey READ capturePinGroupHotkey WRITE setCapturePinGroupHotkey NOTIFY changed FINAL)
    Q_PROPERTY(QString capturePinHistoryHotkey READ capturePinHistoryHotkey WRITE setCapturePinHistoryHotkey NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList capturePinGroups READ capturePinGroups NOTIFY changed FINAL)
    Q_PROPERTY(bool capturePinGroupsShowAll READ capturePinGroupsShowAll NOTIFY changed FINAL)
    Q_PROPERTY(QString captureSaveFolder READ captureSaveFolder WRITE setCaptureSaveFolder NOTIFY changed FINAL)
    Q_PROPERTY(bool captureAutoSave READ captureAutoSave WRITE setCaptureAutoSave NOTIFY changed FINAL)
    Q_PROPERTY(QString captureSaveNameFormat READ captureSaveNameFormat WRITE setCaptureSaveNameFormat NOTIFY changed FINAL)
    Q_PROPERTY(QString captureSaveFormat READ captureSaveFormat WRITE setCaptureSaveFormat NOTIFY changed FINAL)
    // The recordings' folder (the recording panel's 保存到 as well); empty is the default one.
    Q_PROPERTY(QString captureRecordingFolder READ captureRecordingFolder WRITE setCaptureRecordingFolder NOTIFY changed FINAL)
    Q_PROPERTY(QString captureRecordingDefaultFolder READ captureRecordingDefaultFolder CONSTANT FINAL)
    Q_PROPERTY(QString capturePinDoubleClick READ capturePinDoubleClick WRITE setCapturePinDoubleClick NOTIFY changed FINAL)
    Q_PROPERTY(bool capturePinAutoOcr READ capturePinAutoOcr WRITE setCapturePinAutoOcr NOTIFY changed FINAL)
    Q_PROPERTY(bool capturePinFrame READ capturePinFrame WRITE setCapturePinFrame NOTIFY changed FINAL)
    Q_PROPERTY(bool capturePinKeep READ capturePinKeep WRITE setCapturePinKeep NOTIFY changed FINAL)
    Q_PROPERTY(int capturePinHistoryCount READ capturePinHistoryCount WRITE setCapturePinHistoryCount NOTIFY changed FINAL)
    Q_PROPERTY(QString capturePinHistoryOrder READ capturePinHistoryOrder WRITE setCapturePinHistoryOrder NOTIFY changed FINAL)
    Q_PROPERTY(QString capturePinSource READ capturePinSource WRITE setCapturePinSource NOTIFY changed FINAL)
    Q_PROPERTY(QString captureHotkeyError READ captureHotkeyError NOTIFY problemsChanged FINAL)
    Q_PROPERTY(QString capturePinsHotkeyError READ capturePinsHotkeyError NOTIFY problemsChanged FINAL)
    Q_PROPERTY(QString capturePinsRestoreHotkeyError READ capturePinsRestoreHotkeyError NOTIFY problemsChanged FINAL)
    Q_PROPERTY(QString captureLastPinHotkeyError READ captureLastPinHotkeyError NOTIFY problemsChanged FINAL)
    Q_PROPERTY(QString capturePresentHotkeyError READ capturePresentHotkeyError NOTIFY problemsChanged FINAL)
    Q_PROPERTY(QString captureOcrHotkeyError READ captureOcrHotkeyError NOTIFY problemsChanged FINAL)
    Q_PROPERTY(QString captureOcrTableHotkeyError READ captureOcrTableHotkeyError NOTIFY problemsChanged FINAL)
    Q_PROPERTY(QString captureTranslateHotkeyError READ captureTranslateHotkeyError NOTIFY problemsChanged FINAL)
    Q_PROPERTY(QString capturePinCaptureHotkeyError READ capturePinCaptureHotkeyError NOTIFY problemsChanged FINAL)
    Q_PROPERTY(QString captureCopyCaptureHotkeyError READ captureCopyCaptureHotkeyError NOTIFY problemsChanged FINAL)
    Q_PROPERTY(QString capturePinGroupHotkeyError READ capturePinGroupHotkeyError NOTIFY problemsChanged FINAL)
    Q_PROPERTY(QString capturePinHistoryHotkeyError READ capturePinHistoryHotkeyError NOTIFY problemsChanged FINAL)
    // Who has Win+Shift+S (GitHub #820), as Win顺 says it: windows, busy, waiting, failed, taken or lent
    // (App::winShiftSState); empty: not asked, or a Win顺 that cannot take it. Whether a shortcut here is that key.
    Q_PROPERTY(QString winShiftS READ winShiftS NOTIFY winShiftSChanged FINAL)
    Q_PROPERTY(bool winShiftSUsed READ winShiftSUsed NOTIFY changed FINAL)
    Q_PROPERTY(QString captureNote READ captureNote NOTIFY problemsChanged FINAL)
    // The keys of the capture and the pin window (#187), by CaptureKeys' ids:
    // {text ("Ctrl+S"; empty: none), changed (not the default), defaultText,
    // conflict (one of the plugin's own hotkeys is the same key now)}.
    Q_PROPERTY(QVariantMap captureKeys READ captureKeys NOTIFY changed FINAL)
    // A hotkey box records: the plugin's hotkeys are let go of meanwhile.
    Q_PROPERTY(bool recordingHotkey READ recordingHotkey WRITE setRecordingHotkey NOTIFY recordingHotkeyChanged FINAL)

public:
    explicit CaptureSettings(QString file, QObject* parent = nullptr);

    const CaptureOptions& options() const { return m_options; }
    // A change made elsewhere (the capture's styles, the recording panel's choices).
    void update(const std::function<void(CaptureOptions&)>& change);
    void setWindow(QObject* window) { m_window = window; }

    QString captureHotkey() const { return m_options.hotkey; }
    void setCaptureHotkey(const QString& v) { change(m_options.hotkey, v.trimmed()); }
    bool capturePrintScreen() const { return m_options.printScreen; }
    void setCapturePrintScreen(bool v) { change(m_options.printScreen, v); }
    int captureGuardedKeys() const { return m_options.guardedKeys; }
    void setCaptureGuardedKeys(int mode);
    bool captureCopyOnSelect() const { return m_options.copyOnSelect; }
    void setCaptureCopyOnSelect(bool v) { change(m_options.copyOnSelect, v); }
    QString captureWindowAction() const { return m_options.windowAction; }
    void setCaptureWindowAction(const QString& v) { change(m_options.windowAction, CaptureOptions::normalizedWholeAction(v)); }
    QString captureScreenAction() const { return m_options.screenAction; }
    void setCaptureScreenAction(const QString& v) { change(m_options.screenAction, CaptureOptions::normalizedWholeAction(v)); }
    bool captureGridLines() const { return m_options.gridLines; }
    void setCaptureGridLines(bool v) { change(m_options.gridLines, v); }
    QString captureLineWeight() const { return m_options.lineWeight; }
    void setCaptureLineWeight(const QString& v) { change(m_options.lineWeight, capture::lineWeightName(capture::lineWeightFromName(v))); }
    bool captureKeepTool() const { return m_options.keepTool; }
    void setCaptureKeepTool(bool v) { change(m_options.keepTool, v); }
    bool captureMagnifier() const { return m_options.magnifier; }
    void setCaptureMagnifier(bool v) { change(m_options.magnifier, v); }
    bool captureKeyHints() const { return m_options.keyHints; }
    void setCaptureKeyHints(bool v) { change(m_options.keyHints, v); }
    bool captureOcrBubble() const { return m_options.ocrBubble; }
    void setCaptureOcrBubble(bool v) { change(m_options.ocrBubble, v); }
    int captureOcrBubbleSeconds() const { return m_options.ocrBubbleSeconds; }
    void setCaptureOcrBubbleSeconds(int seconds);
    bool captureOcrMergeLines() const { return m_options.ocrMergeLines; }
    void setCaptureOcrMergeLines(bool v) { change(m_options.ocrMergeLines, v); }
    bool captureOcrAutoCopy() const { return m_options.ocrAutoCopy; }
    void setCaptureOcrAutoCopy(bool v) { change(m_options.ocrAutoCopy, v); }
    bool captureLine() const { return m_options.line; }
    void setCaptureLine(bool v) { change(m_options.line, v); }
    bool captureLineAuto() const { return m_options.lineAuto; }
    void setCaptureLineAuto(bool v) { change(m_options.lineAuto, v); }
    bool captureLineEdge() const { return m_options.lineEdge; }
    void setCaptureLineEdge(bool v) { change(m_options.lineEdge, v); }
    QString captureLineKey() const { return m_options.lineKey; }
    void setCaptureLineKey(const QString& key);
    bool captureLinePeek() const { return m_options.linePeek; }
    void setCaptureLinePeek(bool v) { change(m_options.linePeek, v); }
    bool captureLineZoom() const { return m_options.lineZoom; }
    void setCaptureLineZoom(bool v) { change(m_options.lineZoom, v); }
    int captureLineCount() const { return m_options.lineCount; }
    void setCaptureLineCount(int count);
    QString captureLineDoubleClick() const { return m_options.lineDoubleClick; }
    void setCaptureLineDoubleClick(const QString& action);
    QString captureLineStyle() const { return m_options.lineStyle; }
    void setCaptureLineStyle(const QString& style);
    bool capturePinOnCopy() const { return m_options.pinOnCopy; }
    void setCapturePinOnCopy(bool v) { change(m_options.pinOnCopy, v); }
    bool captureShutterSound() const { return m_options.shutterSound; }
    void setCaptureShutterSound(bool v)
    {
        const bool turnedOn = v && !m_options.shutterSound;
        change(m_options.shutterSound, v);
        if (turnedOn)
            emit shutterSoundTurnedOn();
    }
    QString captureMouseDoubleLeft() const { return m_options.mouseDoubleLeft; }
    void setCaptureMouseDoubleLeft(const QString& v) { setMouse(m_options.mouseDoubleLeft, v, false); }
    QString captureMouseRight() const { return m_options.mouseRight; }
    void setCaptureMouseRight(const QString& v) { setMouse(m_options.mouseRight, v, true); }
    QString captureMouseMiddle() const { return m_options.mouseMiddle; }
    void setCaptureMouseMiddle(const QString& v) { setMouse(m_options.mouseMiddle, v, false); }
    QString captureMouseBack() const { return m_options.mouseBack; }
    void setCaptureMouseBack(const QString& v) { setMouse(m_options.mouseBack, v, false); }
    QString captureMouseForward() const { return m_options.mouseForward; }
    void setCaptureMouseForward(const QString& v) { setMouse(m_options.mouseForward, v, false); }
    QString captureToolbarHidden() const { return m_options.toolbarHidden; }
    void setCaptureToolbarHidden(const QString& v) { change(m_options.toolbarHidden, CaptureOptions::normalizedToolbarHidden(v)); }
    QString captureToolbarOrder() const;
    void setCaptureToolbarOrder(const QString& v) { change(m_options.toolbarOrder, CaptureOptions::normalizedToolbarOrder(v)); }
    bool captureToolbarFamilies() const { return m_options.toolbarFamilies; }
    void setCaptureToolbarFamilies(bool v) { change(m_options.toolbarFamilies, v); }
    bool captureToolbarFoldSecondRow() const { return m_options.toolbarFoldSecondRow; }
    void setCaptureToolbarFoldSecondRow(bool v) { change(m_options.toolbarFoldSecondRow, v); }
    bool captureToolbarChanged() const { return !m_options.toolbarOrder.isEmpty() || !m_options.toolbarHidden.isEmpty(); }
    Q_INVOKABLE void resetCaptureToolbar(); // every button shown, in the toolbar's own order
    bool captureSmartPrescan() const { return m_options.smartPrescan; }
    void setCaptureSmartPrescan(bool v) { change(m_options.smartPrescan, v); }
    bool captureSmartIpMac() const { return m_options.smartIpMac; }
    void setCaptureSmartIpMac(bool v) { change(m_options.smartIpMac, v); }
    bool captureSmartAllText() const { return m_options.smartAllText; }
    void setCaptureSmartAllText(bool v) { change(m_options.smartAllText, v); }
    QString captureSmartWords() const { return m_options.smartWords; }
    void setCaptureSmartWords(const QString& v) { change(m_options.smartWords, CaptureOptions::normalizedSmartWords(v).join(u',')); }
    bool captureCursor() const { return m_options.cursor; }
    void setCaptureCursor(bool v) { change(m_options.cursor, v); }
    int captureCornerRadius() const { return m_options.cornerRadius; }
    void setCaptureCornerRadius(int pixels) { change(m_options.cornerRadius, std::clamp(pixels, 0, capture::kMaxCornerRadius)); }
    bool captureHdrFile() const { return m_options.hdrFile; }
    void setCaptureHdrFile(bool v) { change(m_options.hdrFile, v); }
    bool captureControlsUia() const { return m_options.controlsUia; }
    void setCaptureControlsUia(bool v) { change(m_options.controlsUia, v); }
    bool captureWindowsOnly() const { return m_options.windowsOnly; }
    void setCaptureWindowsOnly(bool v) { change(m_options.windowsOnly, v); }
    QString captureHoverAnimation() const { return m_options.hoverAnimation; }
    void setCaptureHoverAnimation(const QString& v) { change(m_options.hoverAnimation, CaptureOptions::normalizedHoverAnimation(v)); }
    void setFormulaFormat(const QString& v) { change(m_options.formulaFormat, v); }
    void setOcrPicture(bool v) { change(m_options.ocrPicture, v); }
    int captureDelay() const { return m_options.delay; }
    void setCaptureDelay(int v);
    int captureHistoryCount() const { return m_options.historyCount; }
    void setCaptureHistoryCount(int count) { change(m_options.historyCount, std::clamp(count, 0, 100)); }
    QString capturePinsHotkey() const { return m_options.pinsHotkey; }
    void setCapturePinsHotkey(const QString& v) { change(m_options.pinsHotkey, v.trimmed()); }
    QString capturePinsRestoreHotkey() const { return m_options.pinsRestoreHotkey; }
    void setCapturePinsRestoreHotkey(const QString& v) { change(m_options.pinsRestoreHotkey, v.trimmed()); }
    QString captureLastPinHotkey() const { return m_options.lastPinHotkey; }
    void setCaptureLastPinHotkey(const QString& v) { change(m_options.lastPinHotkey, v.trimmed()); }
    QString capturePresentHotkey() const { return m_options.presentHotkey; }
    void setCapturePresentHotkey(const QString& v) { change(m_options.presentHotkey, v.trimmed()); }
    QString captureOcrHotkey() const { return m_options.ocrHotkey; }
    void setCaptureOcrHotkey(const QString& v) { change(m_options.ocrHotkey, v.trimmed()); }
    QString captureOcrTableHotkey() const { return m_options.ocrTableHotkey; }
    void setCaptureOcrTableHotkey(const QString& v) { change(m_options.ocrTableHotkey, v.trimmed()); }
    QString captureTranslateHotkey() const { return m_options.translateHotkey; }
    void setCaptureTranslateHotkey(const QString& v) { change(m_options.translateHotkey, v.trimmed()); }
    QString capturePinCaptureHotkey() const { return m_options.pinCaptureHotkey; }
    void setCapturePinCaptureHotkey(const QString& v) { change(m_options.pinCaptureHotkey, v.trimmed()); }
    QString captureCopyCaptureHotkey() const { return m_options.copyCaptureHotkey; }
    void setCaptureCopyCaptureHotkey(const QString& v) { change(m_options.copyCaptureHotkey, v.trimmed()); }
    QString capturePinGroupHotkey() const { return m_options.pinGroupHotkey; }
    void setCapturePinGroupHotkey(const QString& v) { change(m_options.pinGroupHotkey, v.trimmed()); }
    QString capturePinHistoryHotkey() const { return m_options.pinHistoryHotkey; }
    void setCapturePinHistoryHotkey(const QString& v) { change(m_options.pinHistoryHotkey, v.trimmed()); }
    QVariantList capturePinGroups() const;
    bool capturePinGroupsShowAll() const { return m_options.activePinGroup == capture::PinGroupStore::kAllGroupsToken; }
    Q_INVOKABLE QString addPinGroup(const QString& name);
    Q_INVOKABLE QString renamePinGroup(const QString& id, const QString& name);
    Q_INVOKABLE void removePinGroup(const QString& id);
    Q_INVOKABLE void selectPinGroup(const QString& id);
    Q_INVOKABLE QString suggestedPinGroupName() const;
    QString captureSaveFolder() const { return m_options.saveFolder; }
    void setCaptureSaveFolder(const QString& v) { change(m_options.saveFolder, v.trimmed()); }
    bool captureAutoSave() const { return m_options.autoSave; }
    void setCaptureAutoSave(bool v) { change(m_options.autoSave, v); }
    QString captureSaveNameFormat() const { return m_options.saveNameFormat; }
    void setCaptureSaveNameFormat(const QString& v) { change(m_options.saveNameFormat, v.trimmed().left(160)); }
    QString captureSaveFormat() const { return m_options.saveFormat; }
    void setCaptureSaveFormat(const QString& v) { change(m_options.saveFormat, CaptureOptions::normalizedSaveFormat(v)); }
    // The name `format` gives a picture saved as `saveFormat`.
    Q_INVOKABLE QString previewSaveName(const QString& format, const QString& saveFormat) const;
    QString captureRecordingFolder() const { return m_options.recordingFolder; }
    void setCaptureRecordingFolder(const QString& v) { change(m_options.recordingFolder, v.trimmed()); }
    QString captureRecordingDefaultFolder() const;
    QString capturePinDoubleClick() const { return m_options.pinDoubleClick; }
    void setCapturePinDoubleClick(const QString& v);
    bool capturePinAutoOcr() const { return m_options.pinAutoOcr; }
    void setCapturePinAutoOcr(bool v) { change(m_options.pinAutoOcr, v); }
    bool capturePinFrame() const { return m_options.pinFrame; }
    void setCapturePinFrame(bool v) { change(m_options.pinFrame, v); }
    bool capturePinKeep() const { return m_options.pinKeep; }
    void setCapturePinKeep(bool v) { change(m_options.pinKeep, v); }
    int capturePinHistoryCount() const { return m_options.pinHistoryCount; }
    void setCapturePinHistoryCount(int count) { change(m_options.pinHistoryCount, std::clamp(count, 0, 100)); }
    QString capturePinHistoryOrder() const { return m_options.pinHistoryOrder; }
    void setCapturePinHistoryOrder(const QString& v);
    QString capturePinSource() const { return m_options.pinSource; }
    void setCapturePinSource(const QString& v);

    QString captureHotkeyError() const { return m_problems.hotkey; }
    QString capturePinsHotkeyError() const { return m_problems.pinsHotkey; }
    QString capturePinsRestoreHotkeyError() const { return m_problems.pinsRestoreHotkey; }
    QString captureLastPinHotkeyError() const { return m_problems.lastPinHotkey; }
    QString capturePresentHotkeyError() const { return m_problems.presentHotkey; }
    QString captureOcrHotkeyError() const { return m_problems.ocrHotkey; }
    QString captureOcrTableHotkeyError() const { return m_problems.ocrTableHotkey; }
    QString captureTranslateHotkeyError() const { return m_problems.translateHotkey; }
    QString capturePinCaptureHotkeyError() const { return m_problems.pinCaptureHotkey; }
    QString captureCopyCaptureHotkeyError() const { return m_problems.copyCaptureHotkey; }
    QString capturePinGroupHotkeyError() const { return m_problems.pinGroupHotkey; }
    QString capturePinHistoryHotkeyError() const { return m_problems.pinHistoryHotkey; }
    QString winShiftS() const { return m_winShiftS; }
    void setWinShiftS(const QString& state);
    bool winShiftSUsed() const;
    Q_INVOKABLE void takeWinShiftS() { emit winShiftSAsked(QStringLiteral("take")); }
    Q_INVOKABLE void giveBackWinShiftS(); // no shortcut here is that key any more
    QString captureNote() const { return m_problems.note; }
    // Why each hotkey is not the plugin's now, in words for the user (empty:
    // it is), and a note under 用 PrtScn 键截图.
    struct Problems {
        QString hotkey, pinsHotkey, pinsRestoreHotkey, lastPinHotkey, presentHotkey, ocrHotkey, ocrTableHotkey, translateHotkey,
            pinCaptureHotkey, copyCaptureHotkey, pinGroupHotkey, pinHistoryHotkey, note;
        friend bool operator==(const Problems&, const Problems&) = default;
    };
    const Problems& problems() const { return m_problems; }
    // Self-clash checks in registration order: earlier hotkeys keep a duplicated key.
    QString captureHotkeyClash() const;
    QString pinsHotkeyClash() const;
    QString pinsRestoreHotkeyClash() const;
    QString lastPinHotkeyClash() const;
    QString presentHotkeyClash() const;
    // The 识别屏幕文字 hotkey is one of the plugin's other hotkeys (or PrtScn,
    // taken): why it cannot be registered too, in words; empty when not.
    // The other one keeps the key (it was there first).
    QString ocrHotkeyClash() const;
    // The same for 识别屏幕表格.
    QString ocrTableHotkeyClash() const;
    // The same for 截图翻译 (#356), registered after all the others, 识别屏幕文字 too.
    QString translateHotkeyClash() const;
    // The same for 截图并直接贴图 (#450), registered after the others.
    QString pinCaptureHotkeyClash() const;
    // The same for 切换贴图分组 (#451), registered after the others.
    QString pinGroupHotkeyClash() const;
    // The same for 截图并直接复制 (#612).
    QString copyCaptureHotkeyClash() const;
    // The same for 打开历史贴图 (#868), the last one registered.
    QString pinHistoryHotkeyClash() const;
    void setProblems(const Problems& problems);

    bool recordingHotkey() const { return m_recordingHotkey; }
    void setRecordingHotkey(bool on);

    // start: the folder the dialog opens in (none, or one that is gone: where it was last).
    Q_INVOKABLE QString pickFolder(const QString& title, const QString& start = {});
    Q_INVOKABLE void openSaveFolder() { emit openSaveFolderRequested(); }
    Q_INVOKABLE void openRecordingFolder() { emit openRecordingFolderRequested(); }

    QVariantMap captureKeys() const;
    // A key pressed in a key box (HotkeyRecorder's keyMode): taken, and
    // nothing said; or refused, and why in words for the user. scanCode
    // finds the key under a shifted digit for the pin window, which hears keys, not characters.
    Q_INVOKABLE QString setCaptureKey(const QString& id, int key, int modifiers, int scanCode = 0);
    Q_INVOKABLE void clearCaptureKey(const QString& id);
    Q_INVOKABLE void resetCaptureKey(const QString& id);
    // Whether no program holds this key as a global hotkey (RegisterHotKey's
    // modifiers and virtual key): the plugin asks the system (CaptureApp).
    // None set: not asked.
    void setHotkeyProbe(std::function<bool(unsigned modifiers, unsigned vk)> probe) { m_probe = std::move(probe); }
    // Why `key` would never reach the capture or a pin: one of the plugin's
    // own hotkeys is the same key, or (askSystem) another program's or
    // Win顺's global hotkey holds it. Empty: none.
    QString hotkeyConflict(QKeyCombination key, bool askSystem, capture::KeyAction action) const;

signals:
    void changed();
    void problemsChanged();
    void winShiftSChanged();
    void winShiftSAsked(const QString& action); // take, give_back
    void recordingHotkeyChanged();
    void shutterSoundTurnedOn(); // to be heard once
    void openSaveFolderRequested();
    void openRecordingFolderRequested();

private:
    template <typename T> void change(T& field, const T& value)
    {
        if (field == value)
            return;
        field = value;
        commit();
    }
    void setMouse(QString& field, const QString& action, bool allowBack);
    void setKey(const QString& id, const std::function<QKeyCombination(capture::KeyAction)>& key);
    void commit();
    void readAgain(); // while m_options.unread

    const QString m_file;
    CaptureOptions m_options;
    Problems m_problems;
    QString m_winShiftS;
    bool m_recordingHotkey = false;
    QObject* m_window = nullptr;
    std::function<bool(unsigned, unsigned)> m_probe;
};

} // namespace ws::captureplugin
