#pragma once

#include "CapturePinHistory.h"
#include "CaptureSettings.h"
#include "GameGuard.h"
#include "HotkeyTiming.h"
#include "PinHistory.h"
#include "PrintScreen.h"
#include "SmartRedact.h"
#include "TranslateOverlay.h"
#include "platform/HotPages.h"
#include "platform/UiStall.h"

#include <QElapsedTimer>
#include <QImage>
#include <QFileSystemWatcher>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QQmlEngine>
#include <QTimer>

#include <windows.h>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <thread>
#include <unordered_map>

class QQuickWindow;

namespace ws {
class IdleTrim;
class PresenterHost;
class RegistryWatch;
class SavedWindowSize;
class ShortcutCapture;
class WindowFrame;
namespace capture {
class Capture;
class CaptureEditor;
class CaptureFormula;
class CaptureOcr;
class PinManager;
class PinWindow;
struct SmartHooks;
namespace recording { class ClickStream; }
} // namespace capture
} // namespace ws

namespace ws::captureplugin {

class CaptureCollage;
class LineHost;
class OcrBubbleWatch;
class Protocol;
class RawClicks;
class RawKeys;

// The screen capture as a plugin of Win顺's (GitHub #138): what App did for
// it up to 0.16 (App::applyCapture and the rest), in a process of its own.
// Its hotkeys and PrtScn are its own; the clipboard history, the search box
// and the web search are Win顺's, asked for through the protocol's tools.
class CaptureApp : public QObject {
    Q_OBJECT
public:
    CaptureApp(Protocol& protocol, QString appDir, QString dataDir, QObject* parent = nullptr);
    ~CaptureApp() override;

    // Once initialize is answered: the settings applied, the hotkeys registered.
    void start(const QJsonObject& appearance, bool hostHotkeys = false);
    QQmlEngine& engine() { return m_qml; }

    // 编辑 on 识别屏幕文字's card (OcrBubble.qml): the words read, in the OCR
    // window, not read again.
    Q_INVOKABLE void editOcrText(const QString& text);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void requested(const QJsonValue& id, const QString& method, const QJsonObject& params);
    void notified(const QString& method, const QJsonObject& params);
    void hostClipboardWrite(const QJsonObject& params);
    void giveMemoryBack();
    void shutdown();

    // ---- what App did ----
    void apply();
    void applyHotkeys();
    void lookAtWinShiftS(); // asked while it matters: a shortcut here is it, or the settings window shows
    void askWinShiftS(const QString& action); // status, take or give_back (Win顺's tool win_shift_s)
    void watchStalls(); // a capture begins: its stalls written down with what they were in
    void printScreenChanged(); // the keyboard settings were written: PrtScn taken again if it went back (#322)
    void reportHotkeyProblems(const CaptureSettings::Problems& problems);
    void applyAppearance(const QJsonObject& appearance);
    // The Theme made, the first time C++ draws by its look (the pins, the
    // countdown, the tray menu): it writes SystemTheme::nativeLook.
    void ensureUiFonts();
    void ensureTheme();
    void reclaimMemory();
    capture::PinManager& pins();
    capture::CaptureEditor* editor();
    PresenterHost& presenter();
    // 晾衣绳 (LineHost): a screenshot copied, saved or pinned hangs at the top of the screen.
    void hangOnLine(const QImage& image, const QByteArray& project);
    void hangByUser(const QImage& image, const QByteArray& project);
    bool lineOn() const;
    void applyLine();
    bool presenterOpen() const;
    void togglePresenter();
    capture::CaptureOcr& captureOcr();
    capture::SmartHooks smartHooks();
    void showCaptureOcr(const QImage& image, double dpr, const QRect& where, const QStringList* texts = nullptr, bool translate = false,
        const QString& translation = {}, bool allowAutoCopy = true);
    void closeCaptureOcr(bool destroy = false);
    // 公式识别 (CaptureFormula, FormulaPanel.qml): as the OCR window, one window beside the picture.
    capture::CaptureFormula& captureFormula();
    void showFormula(const QImage& image, const QRect& where);
    void closeFormula(bool destroy = false);
    // 拼图 (#802; CaptureCollage, CollagePanel.qml): one window, made the
    // first time a picture is sent there (`where`, physical: on its monitor),
    // brought up each time; closed, its pictures go.
    CaptureCollage& collage();
    void addToCollage(const QImage& image, const QRect& where);
    void addFilesToCollage(const QStringList& files); // dropped on it
    void pasteIntoCollage(); // its Ctrl+V
    void saveCollage(const QImage& whole, bool ask);
    void pinCollage(const QImage& whole);
    void closeCollage(bool destroy = false);
    // 截图与贴图历史 overview window (#868, #921, #940, CaptureAppPinHistory.cpp).
    CapturePinHistory& pinHistoryModel();
    void showPinHistory(const QString& initialFilter = {});
    void refreshPinHistoryWindow(bool force = false);
    void fetchClipScreenshots();
    void schedulePinHistoryOcr();
    void stopPinHistoryOcr();
    void pumpPinHistoryOcr();
    void closePinHistory(bool destroy = false);
    static QString linesToOcrText(const QList<capture::RedactLine>& lines);
    void restorePinHistoryFromPanel(quint64 memoryId, const QString& captureHistoryId, qint64 clipId, const QString& filePath);
    void copyPinHistoryFromPanel(quint64 memoryId, const QString& captureHistoryId, qint64 clipId, const QString& filePath);
    void editPinHistoryFromPanel(quint64 memoryId, const QString& captureHistoryId, qint64 clipId, const QString& filePath);
    void removePinHistoryFromPanel(quint64 memoryId, const QString& captureHistoryId, qint64 clipId);
    void clearPinHistoryFromPanel();
    void openScreenshotHistory();
    void openRecordingFolder();
    void openSaveFolder();
    void openFolderOrNotify(const QString& folder, const QString& label);
    // 截图翻译 (GitHub #191): a pin where the picture was taken, its words
    // translated in place once the translation is back (TranslateOverlay).
    // Reuses `prescanned` lines from Capture's smartPrescan when available (0 ms OCR).
    void translateInPlace(const QImage& image, double dpr, const QRect& where,
        const std::optional<QList<capture::RedactLine>>& prescanned = std::nullopt);
    // The same on a pin that is there (its menu's 翻译 / target switch / retry).
    // Reuses cached OCR blocks or already-recognized pin lines when available.
    void translatePin(capture::PinWindow* pin, bool own, const QString& target = {},
        const std::optional<QList<capture::RedactLine>>& prescanned = std::nullopt);
    void translatePinBlocks(capture::PinWindow* pin, int ticket, int revision, const QImage& image,
        const QList<capture::TextBlock>& blocks, const QString& target, QElapsedTimer elapsed);
    // Bubble: 识别屏幕文字's, copied and said in the card by the region.
    enum class OcrThen { Search, Web, Bubble };
    void captureOcrThen(const QImage& image, double dpr, const QRect& where, OcrThen then);
    // 识别屏幕文字 (#198) / 识别屏幕表格 / 截图翻译 (#356): the hotkey, search box, tray menu.
    enum class OcrMode { Read, ReadTable, Translate };
    void startOcr(OcrMode mode = OcrMode::Read, HotkeyTiming timing = {});
    // 截图并直接贴图 (#450): the hotkey, the search box, the tray menu.
    void startPinCapture(HotkeyTiming timing = {});
    // 截图并直接复制 (#612): the same three ways in.
    void startCopyCapture(HotkeyTiming timing = {});
    void startWholeCapture(bool window); // 截当前窗口 / 截当前屏幕, then what the settings say
    void ocrPressed(const QImage& image, double dpr, const QRect& where);
    void readScreenText(const QImage& image, double dpr, const QRect& where);
    void readScreenTable(const QImage& image, double dpr, const QRect& where);
    void copyTable(const QString& text, const QString& html);
    void showOcrBubble(const QString& phase, const QString& words, const QString& detail);
    void placeOcrBubble();
    bool closeOcrBubble(); // whether it was up
    // `window` (logical size) beside `where` (physical, virtual desktop) on its monitor.
    // `picture`: the size of the one an OCR window shows; over it when it is shown as large as it is there.
    void placeNear(QQuickWindow* window, const QRect& where, QSize picture = {});
    void notifySaved(const QString& path, const QString& error, bool toSource = false, bool silent = false);
    void saveToSource(capture::PinWindow* pin, const QImage& image, const QString& path);
    // `slot`: its place among several pinned at once (pinimage::cascaded).
    void pinPicture(const QString& path, bool screenshot, int slot = 0, bool sourceFile = false);
    void hangPicture(const QString& path); // a picture file onto the 晾衣绳 (Explorer's 挂到晾衣绳)
    void pinInTurn(quint64 ticket, QImage image, QPoint origin, QPoint anchor, bool screenshot, QString sourcePath);
    // Clipboard picture first, then copied words (unless pinSource is "no_text"),
    // otherwise recall PinHistory (#446); with pinSource "pins", leave the
    // clipboard alone and recall only pins that were closed (#828, #835).
    void pinCurrentImage();
    // Copied words as a card on the screen (GitHub #388), at the cursor; Ctrl+C on it copies them.
    capture::PinWindow* pinText(const QString& text);
    // PinHistory (#446): record screenshots/pins, update on edit/close, recall on repeated hotkey.
    quint64 recordPinHistory(capture::PinHistoryEntry entry, capture::PinWindow* pin = nullptr);
    void encodeHistoryAsync(quint64 id, quint64 generation, QImage image);
    void onPinClosing(capture::PinWindow* pin);
    void restorePinHistoryEntry(const capture::PinHistoryEntry& entry);
    void pinNextFromHistory(bool clipboardEmpty);
    void loadNextDiskHistory(bool clipboardEmpty);
    void editPicture(qint64 clipId, const QString& file, const QString& projectFile);
    void editFile(const QString& path);
    // A picture another plugin lent through Win顺 (picture_edit): edited, and handed back by its `session`.
    void editFor(const QString& session, const QString& file, const QString& projectFile);
    void handBack(const QString& session, const QImage& image, const QByteArray& project);
    void editPin(capture::PinWindow* pin);
    void showSettings();
    void persistPinGroups();
    void applyPinKeep();
    capture::PinGroupStore effectivePinGroups() const;
    void cyclePinGroup();
    void promptNewPinGroup(capture::PinWindow* moveTarget = nullptr);
    void promptRenamePinGroup(const QString& groupId);
    void ensureGroupPrompt();
    QJsonArray trayMenu() const;
    void menuChosen(const QString& id);
    void prepareWindow(QQuickWindow* window, bool backdrop, std::function<void()> onIdleRelease = {});

private slots:
    void onGroupPromptSubmitted(const QString& name);
    void onGroupPromptCancelled();
    void syncOcrBubbleWatch();
    void keepOcrPictureChoice(); // 原图对照, the OCR window's button: for next time

private:

    // ---- Win顺's side ----
    // Into the clipboard history (copy: and onto the clipboard), as a
    // screenshot when it is one; with its annotations to edit again.
    // `read`: the picture's lines of text if they have been read already (Capture::Callbacks::Read).
    // `quiet`: heard already (shutter()), so Win顺 does not sound the copy too.
    void copyImage(const QImage& image, const QByteArray& project, bool copy, bool screenshot, const QString& imageOrigin = {},
        const std::optional<QList<capture::RedactLine>>& read = {}, bool quiet = false);
    // 截图时响快门声 (GitHub #727): made if wanted; whether it was.
    bool shutter();
    void copyText(const QString& text);
    // A click: `file` selected in its folder (reveal), else `folder` opened;
    // an older host, without reveal, opens `folder` (#194).
    // `silent`: without Windows' notification sound.
    void notify(const QString& title, const QString& text, const QString& folder = {}, const QString& file = {}, bool silent = false);
    void searchText(const QString& text, bool web);

    // ---- hotkeys, on a window of its own ----
    static LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM w, LPARAM l);
    // `listened`: not a hotkey but a press read from the keyboard (RawKeys), in a game with 再按一次.
    void hotkey(int id, HotkeyTiming timing, bool listened = false);
    // "再按一次 … 截图" (KeyAgainHint.qml): a capture hotkey held back in a game until pressed again.
    void showKeyAgainHint(int id);
    bool hideKeyAgainHint(); // whether it was up

    Protocol& m_protocol;
    const QString m_appDir;
    const QString m_dataDir;
    QFileSystemWatcher m_ocrWatcher;
    CaptureSettings m_settings;
    QQmlEngine m_qml;
    HWND m_window = nullptr;
    std::unique_ptr<IdleTrim> m_idleTrim;
    // The pages a capture needs, read back ahead at the next one (HotPages).
    std::shared_ptr<HotPages> m_hotPages = std::make_shared<HotPages>();
    bool m_recordPages = false; // this capture is the first since the working set was emptied
    // While a capture is up: what this thread and the others were in when it stopped answering.
    std::unique_ptr<UiStallWatch> m_stallWatch;
    std::unique_ptr<capture::Capture> m_capture;
    std::unique_ptr<capture::PinManager> m_pins;
    std::unique_ptr<capture::CaptureEditor> m_editor;
    std::unique_ptr<PresenterHost> m_presenter;
    std::unique_ptr<LineHost> m_line;
    std::unique_ptr<WindowFrame> m_editFrame;
    QPointer<QQuickWindow> m_editWindow;
    std::unique_ptr<WindowFrame> m_pinBarFrame;
    QPointer<QQuickWindow> m_pinBarWindow;
    std::unique_ptr<capture::CaptureOcr> m_captureOcr;
    int m_quickOcrTicket = 0; // the latest quick OCR request
    int m_translateTicket = 0; // monotonic ticket across per-pin translations
    std::unordered_map<const capture::PinWindow*, int> m_pinTranslateTickets;
    std::map<QString, std::function<void(const QString&)>> m_translationPreviews;
    std::unordered_map<const capture::PinWindow*, std::shared_ptr<std::atomic<bool>>> m_pinTranslateCancels;
    QRect m_quickOcrWhere; // the region read, physical: the card goes by it
    QImage m_quickOcrImage; // held only while OcrBubble is visible so 编辑 opens OcrPanel with the original picture
    double m_quickOcrDpr = 1.0;
    std::unique_ptr<WindowFrame> m_bubbleFrame;
    QPointer<QQuickWindow> m_bubbleWindow;
    std::unique_ptr<OcrBubbleWatch> m_bubbleWatch;
    std::unique_ptr<WindowFrame> m_keyHintFrame;
    QPointer<QQuickWindow> m_keyHintWindow;
    QTimer m_keyHintTimer; // the hint goes when the second press no longer counts
    KeyAgain m_keyAgain; // the capture hotkey waited for a second time (GameGuard.h)
    bool m_bubbleMoved = false;
    bool m_placingBubble = false;
    std::unique_ptr<WindowFrame> m_ocrFrame;
    QPointer<QQuickWindow> m_ocrWindow;
    QRect m_ocrWhere; // the picture it stands beside
    QPoint m_ocrPlaced; // where that put it: moved since, it stays
    bool m_ocrPlacePending = false; // placed again once its words (its height) are read
    bool m_resumeOcr = false; // the original picture waits while the settings window installs OCR
    std::unique_ptr<capture::CaptureFormula> m_captureFormula;
    std::unique_ptr<WindowFrame> m_formulaFrame;
    QPointer<QQuickWindow> m_formulaWindow;
    std::unique_ptr<CaptureCollage> m_collage;
    std::unique_ptr<WindowFrame> m_collageFrame;
    QPointer<QQuickWindow> m_collageWindow;
    QTimer m_collageKeep; // its layout written down once the user has stopped changing it
    std::unique_ptr<CapturePinHistory> m_pinHistoryModel;
    std::vector<CapturePinHistory::ClipScreenshot> m_clipScreenshots;
    std::vector<CapturePinHistory::ImageOcr> m_clipImageOcr;
    QHash<QString, QString> m_pinHistoryOcrCache; // cacheKey -> simplified OCR text while running (#940)
    std::shared_ptr<std::atomic<bool>> m_pinHistoryOcrCancel;
    QString m_pinHistoryOcrInFlight;
    QTimer m_clipShotRetryTimer;
    int m_clipShotRetries = 0;
    bool m_clipShotsPending = false;
    quint64 m_clipShotFetchGen = 0;
    std::unique_ptr<WindowFrame> m_pinHistoryFrame;
    QPointer<QQuickWindow> m_pinHistoryWindow;
    std::unique_ptr<WindowFrame> m_settingsFrame;
    QPointer<QQuickWindow> m_settingsWindow;
    QPointer<SavedWindowSize> m_settingsSize; // owned by m_settingsWindow (state.ini [SettingsWindow])
    std::unique_ptr<WindowFrame> m_groupPromptFrame;
    QPointer<QQuickWindow> m_groupPromptWindow;
    QString m_groupPromptRenameId;
    capture::PinWindow* m_groupPromptMovePin = nullptr;
    bool m_persistingPinGroups = false;
    std::optional<bool> m_pinKeepLooked; // applyPinKeep: the folder was looked at for this setting
    std::unique_ptr<RawClicks> m_clicks; // while a recording shows the clicks
    QStringList m_reportedHotkeys; // what Win顺 was told it holds (applyHotkeys)
    std::optional<QString> m_reportedCaptureKey; // and as the command "capture"'s own
    bool m_hostHotkeys = false;
    quint64 m_hotkeyRevision = 0;
    std::unique_ptr<ShortcutCapture> m_keyCapture; // while the settings window records a shortcut
    QTimer m_winShiftSPoll; // while Win顺 restarts Explorer for it
    QTimer m_guardWatch; // 再按一次, 不响应: whether a game is in front, while either is the choice (applyHotkeys)
    bool m_keysLetGo = false; // the capture hotkeys (with 不响应 also the pins', the presenter's keys alone) are not held now: the game in front gets those keys
    bool m_presenterSeen = false; // whether the presenter was open as the keys were last applied (the presenter's key stays held while it is)
    std::unique_ptr<RawKeys> m_rawKeys; // 再按一次 with the keys let go: their presses, heard without holding them
    std::unique_ptr<RegistryWatch> m_printScreenWatch; // while PrtScn is wanted; gone before the value is put back
    printscreen::RetakeLimit m_retakes;
    bool m_retakesStopped = false; // another program keeps putting the value back: until the next apply()
    std::jthread m_pinSaver;
    // The history pictures being edited: what Win顺 handed over for them.
    struct HistoryPicture {
        QString file;
        QByteArray project;
    };
    std::map<qint64, HistoryPicture> m_history;
    quint64 m_nextOut = 1;
    QTimer m_applyLater;
    bool m_started = false;
    bool m_pinPending = false;
    // Picture files read side by side, pinned in the order asked for (pinInTurn).
    struct ReadPin {
        QImage image; // null: it could not be read
        QPoint origin;
        QPoint anchor;
        bool screenshot = false;
        QString sourcePath;
    };
    std::map<quint64, ReadPin> m_pinsRead;
    quint64 m_pinTicket = 0; // the next one asked for
    quint64 m_pinTurn = 0; // the next one to go on the screen
    capture::PinHistory m_pinHistory;
    quint32 m_lastPinnedClipboardSeq = 0;
    // A copy of Win顺's on its way to the clipboard: its file, its encoding, its
    // write. A pin that comes meanwhile reads the clipboard once it is there
    // (pinimage::awaitClipboardWrite), not the picture before it.
    struct HostClipboardWrite {
        std::atomic<bool> writing {false};
        std::atomic<qint64> begunMs {0};
    };
    std::shared_ptr<HostClipboardWrite> m_hostClipboardWrite = std::make_shared<HostClipboardWrite>();
    bool m_historyLoading = false;
    QStringList m_diskHistoryTried;
    std::jthread m_historyEncoder;
    QString m_uiFont; // the family of Win顺's words (its look's resolvedUiFont): copied words pinned
    bool m_fontsLoaded = false; // ensureUiFonts
    bool m_themeMade = false; // ensureTheme
};

} // namespace ws::captureplugin
